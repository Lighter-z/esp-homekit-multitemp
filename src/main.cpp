#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPUpdateServer.h>
#include <WiFiManager.h>
#include <ArduinoOTA.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <arduino_homekit_server.h>

// ======================== 硬件引脚分配 ========================
// 1. DS18B20 单总线引脚
const int PIN_ONEWIRE_12 = 12; // GPIO12: 第一路 DS18B20 (最多挂 4 个)
const int PIN_ONEWIRE_13 = 13; // GPIO13: 第二路 DS18B20 (最多挂 4 个)

// 2. 3.2寸 ST7789 SPI 屏幕引脚与方向定义 (240x320 / 横屏 320x240)
const int TFT_DC         = 4;  // GPIO4:  屏幕 DC (命令/数据选择, 板载丝印 D2)
const int TFT_MOSI       = 5;  // GPIO5:  屏幕 SDA (SPI 数据输入, 板载丝印 D1)
const int TFT_SCLK       = 14; // GPIO14: 屏幕 SCL (SPI 时钟, 板载丝印 D5)
const int TFT_RST        = -1; // 屏幕 RES: 硬件已直连 3.3V (不使用 GPIO，改用软件复位 0x01)
const int TFT_CS         = 2;  // GPIO2:  屏幕 CS (片选控制, 板载丝印 D4 / 蓝灯引脚)

// 屏幕旋转方向配置: 1=横屏标准方向, 3=横屏反向(旋转180°), 0/2=竖屏
#define TFT_ROTATION     1

// 实例化 ST7789 驱动对象
Adafruit_ST7789 tft = Adafruit_ST7789(TFT_CS, TFT_DC, TFT_MOSI, TFT_SCLK, TFT_RST);

// 引用外部 my_accessory.c 中声明的 HomeKit 属性与函数
extern "C" homekit_server_config_t config;
extern "C" homekit_characteristic_t *cha_temps[8];
extern "C" homekit_characteristic_t *cha_names[8];
extern "C" void init_homekit_temperature_services(int count);
extern "C" void set_homekit_sensor_name(int index, const char *name);

// 实例化 OneWire 与 DallasTemperature
OneWire oneWire12(PIN_ONEWIRE_12);
DallasTemperature ds12(&oneWire12);

OneWire oneWire13(PIN_ONEWIRE_13);
DallasTemperature ds13(&oneWire13);

// 传感器元数据结构体
struct SensorMetadata {
    uint8_t pin;             // 12 或 13
    uint8_t indexOnBus;      // 在该引脚总线上的内部索引
    DeviceAddress address;   // 64 位全球唯一 ROM 芯片硬件地址
    float currentTemp;       // 最近一次读取的有效温度 (摄氏度)
    char name[32];           // 探头展示名称
};

SensorMetadata activeSensors[8];
int totalActiveSensors = 0;

// Web 服务器与本地 WebOTA
ESP8266WebServer httpServer(80);
ESP8266HTTPUpdateServer httpUpdater;

// 将 64 位 ROM 芯片地址格式化为十六进制字符串
String formatDeviceAddress(DeviceAddress addr) {
    String str = "";
    for (uint8_t i = 0; i < 8; i++) {
        if (addr[i] < 16) str += "0";
        str += String(addr[i], HEX);
        if (i < 7) str += ":";
    }
    str.toUpperCase();
    return str;
}

// ======================== 屏幕颜色常量与 3.2寸专属电荷泵配置 ========================
// 自定义 16-bit 565 颜色常量
#define COLOR_BLACK     0x0000
#define COLOR_NAVY      0x000F
#define COLOR_DARKGREY  0x52AA
#define COLOR_WHITE     0xFFFF
#define COLOR_CYAN      0x07FF
#define COLOR_GREEN     0x07E0
#define COLOR_RED       0xF800

// 安全分块清屏/填色函数：在软件模拟 SPI 模式下，单次 fillScreen 耗时过长会导致 Soft WDT 超时
// 此处按 20 行分块填充，每块主动喂狗 (ESP.wdtFeed) 与让出 CPU (yield)，彻底杜绝看门狗崩溃
void safeFillScreen(uint16_t color) {
    for (int y = 0; y < 240; y += 20) {
        tft.fillRect(0, y, 320, 20, color);
        ESP.wdtFeed();
        yield();
    }
}

// 安全延时函数：延时期间定期喂狗与让出 CPU
void safeDelay(unsigned long ms) {
    unsigned long start = millis();
    while (millis() - start < ms) {
        ESP.wdtFeed();
        yield();
        delay(10);
    }
}

// ======================== 1:1 纯净移植官方 T032-C40-11-SPI.ino 底层驱动 ========================
inline void official_sck_0() { digitalWrite(TFT_SCLK, LOW); }
inline void official_sck_1() { digitalWrite(TFT_SCLK, HIGH); }
inline void official_sda_0() { digitalWrite(TFT_MOSI, LOW); }
inline void official_sda_1() { digitalWrite(TFT_MOSI, HIGH); }
inline void official_rst_0() { digitalWrite(TFT_RST, LOW); }
inline void official_rst_1() { digitalWrite(TFT_RST, HIGH); }
inline void official_dc_0()  { digitalWrite(TFT_DC, LOW); }
inline void official_dc_1()  { digitalWrite(TFT_DC, HIGH); }
inline void official_cs_0()  { if (TFT_CS >= 0) digitalWrite(TFT_CS, LOW); }
inline void official_cs_1()  { if (TFT_CS >= 0) digitalWrite(TFT_CS, HIGH); }

// 纯正官方字节发送（带 2us 微秒延时，严格匹配 125kHz Arduino 标准时钟，抗干扰极佳）
void official_send(uint8_t byte) {
    for (uint8_t i = 0; i < 8; i++) {
        official_sck_0();
        delayMicroseconds(2);
        if (byte & 0x80) official_sda_1();
        else official_sda_0();
        byte <<= 1;
        delayMicroseconds(2);
        official_sck_1();
        delayMicroseconds(2);
    }
    official_sck_0();
    delayMicroseconds(2);
}

// 官方发命令：严格 CS=0 -> DC=0 -> Send -> CS=1
void official_send_cmd(uint8_t cmd) {
    official_cs_0();
    official_dc_0();
    official_send(cmd);
    official_cs_1();
}

// 官方发数据：严格 CS=0 -> DC=1 -> Send -> CS=1 -> DC=0
void official_send_data(uint8_t data) {
    official_cs_0();
    official_dc_1();
    official_send(data);
    official_cs_1();
    official_dc_0();
}

// 官方设置显存视窗
void official_set_add(uint16_t x, uint16_t y, uint16_t x_end, uint16_t y_end) {
    official_send_cmd(0x2A);
    official_send_data(x >> 8);
    official_send_data(x & 0xFF);
    official_send_data(x_end >> 8);
    official_send_data(x_end & 0xFF);

    official_send_cmd(0x2B);
    official_send_data(y >> 8);
    official_send_data(y & 0xFF);
    official_send_data(y_end >> 8);
    official_send_data(y_end & 0xFF);

    official_send_cmd(0x2C);
}

// 官方纯净清屏填充（逐行喂狗防看门狗复位）
void official_clear(uint16_t color) {
    official_set_add(0, 0, 319, 239);
    uint8_t hi = color >> 8;
    uint8_t lo = color & 0xFF;
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 320; x++) {
            official_send_data(hi);
            official_send_data(lo);
        }
        ESP.wdtFeed();
        yield();
    }
}

// 1:1 官方 TFT_Init 完整初始化流程
void official_tft_init() {
    Serial.println("[Official-ST7789] 1. 初始化 GPIO 引脚输出 (CS=GPIO2, DC=GPIO4, SDA=GPIO5, SCL=GPIO14)...");
    pinMode(TFT_DC, OUTPUT);
    pinMode(TFT_MOSI, OUTPUT);
    pinMode(TFT_SCLK, OUTPUT);
    if (TFT_CS >= 0) {
        pinMode(TFT_CS, OUTPUT);
        digitalWrite(TFT_CS, HIGH); // CS 默认拉高空闲
    }

    official_sck_0();
    official_sda_0();
    official_dc_0();

    if (TFT_RST >= 0) {
        Serial.println("[Official-ST7789] 2. 执行 GPIO 硬件复位脉冲...");
        pinMode(TFT_RST, OUTPUT);
        official_rst_0();
        delay(100);
        official_rst_1();
        delay(150);
    } else {
        Serial.println("[Official-ST7789] 2. RES 直连 3.3V，执行 0x01 软件复位命令...");
        official_send_cmd(0x01); // Software Reset
        delay(150);
    }

    Serial.println("[Official-ST7789] 3. 逐一写入官方全套寄存器序列...");
    official_send_cmd(0x3A); // 65k mode
    official_send_data(0x05);

    official_send_cmd(0xC5); // VCOM
    official_send_data(0x1A);

    official_send_cmd(0x36); // 显示方向 (横屏设为 0xA0)
    official_send_data(0xA0);

    // Porch Setting
    official_send_cmd(0xB2);
    official_send_data(0x05);
    official_send_data(0x05);
    official_send_data(0x00);
    official_send_data(0x33);
    official_send_data(0x33);

    // Gate Control
    official_send_cmd(0xB7);
    official_send_data(0x05);

    // VCOM Setting
    official_send_cmd(0xBB);
    official_send_data(0x3F);

    // LCM Control
    official_send_cmd(0xC0);
    official_send_data(0x2C);

    // VDV and VRH Command Enable
    official_send_cmd(0xC2);
    official_send_data(0x01);

    // VRH Set
    official_send_cmd(0xC3);
    official_send_data(0x0F);

    // VDV Set
    official_send_cmd(0xC4);
    official_send_data(0x20);

    // Frame Rate Control
    official_send_cmd(0xC6);
    official_send_data(0x01);

    // Power Control 1
    official_send_cmd(0xD0);
    official_send_data(0xA4);
    official_send_data(0xA1);

    // Power Control 2
    official_send_cmd(0xE8);
    official_send_data(0x03);

    // Equalize Time Control
    official_send_cmd(0xE9);
    official_send_data(0x09);
    official_send_data(0x09);
    official_send_data(0x08);

    // Positive Voltage Gamma Setting
    official_send_cmd(0xE0);
    const uint8_t gamma_p[] = {0xD0, 0x05, 0x09, 0x09, 0x08, 0x14, 0x28, 0x33, 0x3F, 0x07, 0x13, 0x14, 0x28, 0x30};
    for (uint8_t b : gamma_p) official_send_data(b);

    // Negative Voltage Gamma Setting
    official_send_cmd(0xE1);
    const uint8_t gamma_n[] = {0xD0, 0x05, 0x09, 0x09, 0x08, 0x03, 0x24, 0x32, 0x32, 0x3B, 0x14, 0x13, 0x28, 0x2F};
    for (uint8_t b : gamma_n) official_send_data(b);

    official_send_cmd(0x20); // 正显 (INVOFF)
    official_send_cmd(0x11); // Exit Sleep
    delay(120);
    official_send_cmd(0x29); // Display on
    delay(20);

    Serial.println("[Official-ST7789] 初始化序列完成！执行红绿蓝纯净自检...");
}

// 统一自检入口
void runScreenHardwareTest() {
    official_tft_init();
    Serial.println("[Test] 正在刷红屏...");
    official_clear(0xF800); // 纯红
    delay(500);
    Serial.println("[Test] 正在刷绿屏...");
    official_clear(0x07E0); // 纯绿
    delay(500);
    Serial.println("[Test] 正在刷蓝屏...");
    official_clear(0x001F); // 纯蓝
    delay(500);
    Serial.println("[Test] 正在刷黑屏...");
    official_clear(0x0000); // 纯黑
    delay(200);
    Serial.println("[Test] 官方驱动三原色自检全部完成！");
}

// ======================== 屏幕界面绘制 (320x240 横屏 两列四行) ========================
// 绘制两列四行的静态背景线与标签 (320x240 分辨率)
void drawScreenLayout() {
    safeFillScreen(COLOR_BLACK);

    // 顶部状态条背景 (高 26 像素)
    tft.fillRect(0, 0, 320, 26, COLOR_NAVY);
    tft.setTextColor(COLOR_WHITE, COLOR_NAVY);
    tft.setTextSize(2);
    tft.setCursor(8, 5);
    if (WiFi.status() == WL_CONNECTED) {
        tft.print(WiFi.localIP().toString());
    } else {
        tft.print("ESP-HomeKit-Temp");
    }

    tft.setCursor(205, 5);
    tft.printf("Sensors: %d", totalActiveSensors);

    // 顶部状态栏底部分割线
    tft.drawFastHLine(0, 26, 320, COLOR_DARKGREY);

    // 中间两列分割竖线 (x=159, 从 y=26 到 239)
    tft.drawFastVLine(159, 26, 214, COLOR_DARKGREY);

    // 4 行的分割横线 (每行约 53 像素)
    for (int r = 1; r < 4; r++) {
        int y = 26 + r * 53;
        tft.drawFastHLine(0, y, 320, COLOR_DARKGREY);
    }
}

// 刷新指定序号 (1~8) 的温度数值
// 槽位 1~4 在左列，槽位 5~8 在右列 (每列宽 160，每行高 53)
void updateScreenSlot(int slotIndex, float temp, bool isOnline) {
    if (slotIndex < 0 || slotIndex >= 8) return;

    int col = (slotIndex < 4) ? 0 : 1; // 0=左列 (槽位1~4), 1=右列 (槽位5~8)
    int row = (slotIndex < 4) ? slotIndex : (slotIndex - 4); // 0~3 行

    int xBase = (col == 0) ? 0 : 160;
    int yBase = 26 + row * 53;

    // 第一行：打印序号标签 (例如 #1 或 #5)
    tft.setTextSize(2);
    tft.setTextColor(COLOR_CYAN, COLOR_BLACK);
    tft.setCursor(xBase + 8, yBase + 18);
    tft.printf("#%d", slotIndex + 1);

    // 第二行：打印温度数值 (TextSize=3 大字号覆写刷新，零闪烁)
    tft.setTextSize(3);
    tft.setCursor(xBase + 46, yBase + 14);
    if (isOnline && temp > -50.0 && temp < 125.0) {
        tft.setTextColor(COLOR_GREEN, COLOR_BLACK);
        tft.printf("%5.1fC", temp);
    } else {
        tft.setTextColor(COLOR_DARKGREY, COLOR_BLACK);
        tft.print(" --.-C");
    }
}

// 刷新全部 8 个槽位
void refreshAllScreenSlots() {
    for (int i = 0; i < 8; i++) {
        if (i < totalActiveSensors) {
            updateScreenSlot(i, activeSensors[i].currentTemp, true);
        } else {
            updateScreenSlot(i, 0.0, false);
        }
    }
}

// ======================== 自动扫描与探测 ========================
void scanAndRegisterSensors() {
    Serial.println("\n[DS18B20] 开始扫描单总线温度传感器...");
    
    ds12.begin();
    ds13.begin();
    ds12.setWaitForConversion(true);
    ds13.setWaitForConversion(true);

    int count12 = ds12.getDeviceCount();
    int count13 = ds13.getDeviceCount();
    
    if (count12 > 4) count12 = 4;
    if (count13 > 4) count13 = 4;

    totalActiveSensors = 0;

    Serial.printf("[DS18B20] GPIO12 检测到 %d 个探头\n", count12);
    for (int i = 0; i < count12; i++) {
        SensorMetadata &s = activeSensors[totalActiveSensors];
        s.pin = 12;
        s.indexOnBus = i;
        ds12.getAddress(s.address, i);
        ds12.setResolution(s.address, 11); // 11位精度 (0.125°C分辨率)
        s.currentTemp = 0.0;
        snprintf(s.name, sizeof(s.name), "温度 %d (IO12)", totalActiveSensors + 1);
        Serial.printf("  -> 探头 %d [GPIO12] ROM: %s\n", totalActiveSensors + 1, formatDeviceAddress(s.address).c_str());
        totalActiveSensors++;
    }

    Serial.printf("[DS18B20] GPIO13 检测到 %d 个探头\n", count13);
    for (int i = 0; i < count13; i++) {
        SensorMetadata &s = activeSensors[totalActiveSensors];
        s.pin = 13;
        s.indexOnBus = i;
        ds13.getAddress(s.address, i);
        ds13.setResolution(s.address, 11);
        s.currentTemp = 0.0;
        snprintf(s.name, sizeof(s.name), "温度 %d (IO13)", totalActiveSensors + 1);
        Serial.printf("  -> 探头 %d [GPIO13] ROM: %s\n", totalActiveSensors + 1, formatDeviceAddress(s.address).c_str());
        totalActiveSensors++;
    }

    Serial.printf("[DS18B20] 扫描完成！共计有效注册传感器: %d 个\n", totalActiveSensors);

    // 动态组装 HomeKit 服务树：检测到几个就暴露几个
    init_homekit_temperature_services(totalActiveSensors);

    // 动态设置传感器展示名称
    for (int i = 0; i < (totalActiveSensors > 0 ? totalActiveSensors : 1); i++) {
        if (totalActiveSensors > 0) {
            set_homekit_sensor_name(i, activeSensors[i].name);
        } else {
            set_homekit_sensor_name(0, "无传感器探头");
        }
    }
}

// ======================== 读取传感器与推送 ========================
void readAndNotifyTemperatures() {
    if (totalActiveSensors <= 0) {
        refreshAllScreenSlots();
        return;
    }

    ds12.requestTemperatures();
    ds13.requestTemperatures();

    for (int i = 0; i < totalActiveSensors; i++) {
        SensorMetadata &s = activeSensors[i];
        float t = (s.pin == 12) ? ds12.getTempC(s.address) : ds13.getTempC(s.address);

        if (t > -50.0 && t < 125.0 && t != 85.0) {
            s.currentTemp = t;
            cha_temps[i]->value.float_value = t;
            homekit_characteristic_notify(cha_temps[i], cha_temps[i]->value);
            updateScreenSlot(i, t, true);
            Serial.printf("[Temp] %s: %.2f °C\n", s.name, t);
        } else {
            updateScreenSlot(i, 0.0, false);
            Serial.printf("[Temp Warning] %s 读取异常\n", s.name);
        }
    }

    // 其余未接探头的槽位显示 --.-
    for (int i = totalActiveSensors; i < 8; i++) {
        updateScreenSlot(i, 0.0, false);
    }
}

// ======================== Web 状态仪表盘 ========================
void handleRoot() {
    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>ESP-12F 温度监测仪</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='4'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:15px;text-align:center;}";
    html += ".card{background:white;max-width:500px;margin:15px auto;padding:20px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h1{font-size:20px;color:#222;margin-bottom:5px;}p.sub{color:#888;font-size:13px;margin-top:0;}";
    html += ".sensor-box{background:#f8f9fa;border:1px solid #e9ecef;border-radius:8px;padding:12px;margin:10px 0;text-align:left;}";
    html += ".sensor-name{font-weight:bold;color:#333;font-size:16px;}";
    html += ".sensor-temp{float:right;font-size:22px;font-weight:bold;color:#007aff;}";
    html += ".sensor-addr{font-size:12px;color:#999;font-family:monospace;margin-top:4px;}";
    html += ".btn{display:inline-block;padding:10px 18px;margin:8px 4px;font-size:14px;text-decoration:none;border-radius:6px;color:white;background:#007aff;}";
    html += ".btn-ota{background:#34c759;}.btn-reset{background:#ff3b30;}</style></head><body>";
    
    html += "<div class='card'><h1>🌡️ DS18B20 温度监测器</h1>";
    html += "<p class='sub'>在线探头总数: <b>" + String(totalActiveSensors) + "</b> 个 | IP: " + WiFi.localIP().toString() + "</p>";

    if (totalActiveSensors == 0) {
        html += "<div class='sensor-box' style='color:#e67e22;'>⚠️ 当前未检测到任何 DS18B20 探头，请检查 GPIO12/13 接线与 4.7kΩ 上拉电阻！</div>";
    } else {
        for (int i = 0; i < totalActiveSensors; i++) {
            SensorMetadata &s = activeSensors[i];
            html += "<div class='sensor-box'>";
            html += "<span class='sensor-temp'>" + String(s.currentTemp, 1) + " ℃</span>";
            html += "<div class='sensor-name'>[" + String(i + 1) + "] " + String(s.name) + "</div>";
            html += "<div class='sensor-addr'>ROM: " + formatDeviceAddress(s.address) + "</div>";
            html += "</div>";
        }
    }

    html += "<hr style='border:0;border-top:1px solid #eee;margin:15px 0;'>";
    html += "<a class='btn' style='background:#9c27b0;' href='/screen-test'>🖥️ 触发屏幕硬件自检 (红绿蓝轮播)</a>";
    html += "<a class='btn btn-ota' href='/update'>🚀 局域网 WebOTA 升级固件</a>";
    html += "<a class='btn btn-reset' href='/reset' onclick='return confirm(\"确认要清除网络与配对配置并重新配网吗？\");'>🔄 重新配网</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);
}

void handleScreenTest() {
    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>屏幕硬件引脚自检</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:15px;text-align:center;}";
    html += ".card{background:white;max-width:500px;margin:15px auto;padding:20px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "table{width:100%;border-collapse:collapse;margin:15px 0;text-align:left;}th,td{padding:8px;border-bottom:1px solid #eee;}th{background:#f8f9fa;}";
    html += ".btn{display:inline-block;padding:10px 18px;margin:8px 4px;font-size:14px;text-decoration:none;border-radius:6px;color:white;background:#007aff;}";
    html += "</style></head><body>";
    html += "<div class='card'><h2>🖥️ 3.2寸 ST7789 硬件自检完成</h2>";
    html += "<p style='color:#2e7d32;font-weight:bold;'>已向屏幕重新执行硬件复位并注入官方 3.2寸全套电荷泵参数！</p>";
    html += "<p>请观察屏幕是否已出现【红 ➡️ 绿 ➡️ 蓝 ➡️ 黑】全屏轮播自检！</p>";
    html += "<table><tr><th>屏幕引脚</th><th>ESP-12F GPIO</th><th>电气状态/功能</th></tr>";
    html += "<tr><td>PIN 1 (GND)</td><td>GND</td><td>电源地</td></tr>";
    html += "<tr><td>PIN 2 (VCC)</td><td>5V / 3.3V</td><td>主供电</td></tr>";
    html += "<tr><td>PIN 3 (SCL)</td><td>GPIO14</td><td>SPI 时钟 (正常)</td></tr>";
    html += "<tr><td>PIN 4 (SDA)</td><td>GPIO5</td><td>SPI 数据 (正常)</td></tr>";
    html += "<tr><td>PIN 5 (RES)</td><td>GPIO16</td><td>硬件复位 (已触发重置)</td></tr>";
    html += "<tr><td>PIN 6 (DC)</td><td>GPIO4</td><td>数据/命令 (正常)</td></tr>";
    html += "<tr><td>PIN 7 (CS)</td><td>GND</td><td>片选接地常开</td></tr>";
    html += "<tr><td>PIN 8 (BL)</td><td>3.3V</td><td>背光供电 (高电平开启)</td></tr>";
    html += "</table>";
    html += "<a class='btn' href='/screen-test'>🔄 再次触发红绿蓝自检</a>";
    html += "<a class='btn' style='background:#607d8b;' href='/'>⬅️ 返回监控首页</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);

    // 触发硬件自检
    runScreenHardwareTest();
    drawScreenLayout();
    refreshAllScreenSlots();
}

void handleResetConfig() {
    httpServer.send(200, "text/html", "<h2>已清除配置，正在重启重新配网...</h2>");
    delay(1000);
    homekit_storage_reset();
    WiFiManager wm;
    wm.resetSettings();
    ESP.restart();
}

// ======================== 主程序 Setup ========================
void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("\n\n==============================================");
    Serial.println("  ESP-12F Multi-DS18B20 with ST7789 Display   ");
    Serial.println("==============================================");

    // 1. 初始化 3.2寸 ST7789 屏幕 (240x320 -> 横屏 320x240)
    Serial.println("[ST7789] 正在初始化屏幕 (3.2寸 240x320, RESET: GPIO16)...");
    tft.init(240, 320);
    tft.setRotation(TFT_ROTATION);
    tft.invertDisplay(false); // 匹配芯片手册 0x20 (INVOFF) 正常显示，防止黑白反转
    
    // 执行官方 3.2寸专属寄存器初始化与红绿蓝三原色轮播自检
    runScreenHardwareTest();
    safeFillScreen(COLOR_BLACK);
    tft.setTextWrap(false);
    
    // 开机显示初始提示 (320x240 居中)
    tft.setTextColor(COLOR_WHITE, COLOR_BLACK);
    tft.setTextSize(2);
    tft.setCursor(55, 110);
    tft.print("System Starting...");

    // 2. 扫描 DS18B20 传感器
    scanAndRegisterSensors();

    // 3. 绘制两列四行固定布局
    drawScreenLayout();
    refreshAllScreenSlots();

    // 4. AP 自动配网流程 (WiFiManager)
    WiFiManager wifiManager;
    wifiManager.setConfigPortalTimeout(180);
    
    Serial.println("[WiFi] 正在连接已保存的 Wi-Fi...");
    if (!wifiManager.autoConnect("ESP-HomeKit-Temp")) {
        Serial.println("[WiFi] 配网超时或失败，正在重启...");
        delay(2000);
        ESP.restart();
    }
    Serial.printf("[WiFi] 成功连接！IP 地址: %s\n", WiFi.localIP().toString().c_str());

    // 刷新屏幕顶部状态栏的 IP 地址
    drawScreenLayout();
    refreshAllScreenSlots();

    // 5. 启动局域网 WebOTA 服务与状态后台
    httpUpdater.setup(&httpServer, "/update");
    httpServer.on("/", handleRoot);
    httpServer.on("/screen-test", handleScreenTest);
    httpServer.on("/reset", handleResetConfig);
    httpServer.begin();
    Serial.printf("[WebOTA] 本地网页升级后台已启动 -> http://%s/update\n", WiFi.localIP().toString().c_str());

    // 6. 启动 ArduinoOTA 命令行推送支持
    ArduinoOTA.setHostname("esp12f-temp-monitor");
    ArduinoOTA.begin();

    // 7. 启动 HomeKit 核心服务
    arduino_homekit_setup(&config);
    Serial.println("[HomeKit] 温度传感器 HomeKit 服务启动就绪！");

    // 启动后立即读取并更新一次温度
    readAndNotifyTemperatures();
}

// ======================== 主循环 Loop ========================
void loop() {
    // 1. 驱动 HomeKit 协议栈通信
    arduino_homekit_loop();

    // 2. 处理 Web 服务器与本地 WebOTA 请求
    httpServer.handleClient();
    ArduinoOTA.handle();

    // 3. 定时每 4 秒轮询一次所有探头并刷新屏幕与 HomeKit
    static unsigned long lastTempReadTime = 0;
    if (millis() - lastTempReadTime >= 4000) {
        lastTempReadTime = millis();
        readAndNotifyTemperatures();
    }
}
