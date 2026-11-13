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
#include <LittleFS.h>

// ======================== 硬件引脚分配 ========================
// 1. DS18B20 单总线引脚
const int PIN_ONEWIRE_12 = 12; // GPIO12: 第一路 DS18B20 (最多挂 4 个)
const int PIN_ONEWIRE_13 = 13; // GPIO13: 第二路 DS18B20 (最多挂 4 个)

// 2. 3.2寸 ST7789 SPI 屏幕引脚与方向定义 (240x320 / 横屏 320x240)
const int TFT_DC         = 4;  // GPIO4:  屏幕 DC (命令/数据选择, 板载丝印 D2)
const int TFT_MOSI       = 5;  // GPIO5:  屏幕 SDA (SPI 数据输入, 板载丝印 D1)
const int TFT_SCLK       = 14; // GPIO14: 屏幕 SCL (SPI 时钟, 板载丝印 D5)
const int TFT_RST        = -1; // 屏幕 RES: 硬件已直连 3.3V (不使用 GPIO，改用软件复位 0x01)
const int TFT_CS         = 0;  // GPIO0:  屏幕 CS (片选控制, 板载丝印 D3)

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
extern "C" void set_homekit_device_identity(const char *name, const char *serial, const char *password);

// 芯片专属全球唯一属性（自动根据硬件 Chip ID 计算）
char deviceChipHex[12] = "000000";
char deviceHomeKitPassword[16] = "021-82-017";
char deviceAccessoryName[32] = "温度监测器";
char deviceSerialNumber[32] = "ESP12F-TEMP-01";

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
    float rawTemp;           // 最近一次读取的有效原始温度 (摄氏度)
    float currentTemp;       // 加上 offset 后的有效最终温度 (摄氏度)
    float offset;            // 独立校准偏差补偿 (支持正负数，默认 0.0)
    char name[32];           // 探头展示名称
};

SensorMetadata activeSensors[8];
int totalActiveSensors = 0;

// 温度采集周期 (探头读取与大屏刷新，毫秒)，默认 3000ms
unsigned long tempSampleIntervalMs = 3000;

// 温度上报周期 (HomeKit 推送通知，毫秒)，默认 5000ms
unsigned long tempReportIntervalMs = 5000;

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

// ======================== 探头独立温度偏差校准存储 (LittleFS 掉电持久化) ========================
void loadSensorOffsets() {
    if (!LittleFS.begin()) {
        Serial.println("[FS] 挂载 LittleFS 失败，正在格式化...");
        LittleFS.format();
        LittleFS.begin();
    }
    File f = LittleFS.open("/offsets.txt", "r");
    if (!f) {
        Serial.println("[Calib] 未找到校准文件 /offsets.txt，所有探头使用默认偏差 0.0 ℃");
        return;
    }
    Serial.println("[Calib] 正在加载探头校准配置文件...");
    while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.length() < 10) continue;
        int sep = line.indexOf(' ');
        if (sep > 0) {
            String rom = line.substring(0, sep);
            rom.trim();
            rom.toUpperCase();
            float offset = line.substring(sep + 1).toFloat();
            for (int i = 0; i < totalActiveSensors; i++) {
                if (formatDeviceAddress(activeSensors[i].address) == rom) {
                    activeSensors[i].offset = offset;
                    Serial.printf("  -> [Calib] 探头 %d (%s) 成功匹配设定偏差: %+.1f ℃\n", i + 1, rom.c_str(), offset);
                }
            }
        }
    }
    f.close();
}

void saveSensorOffsets() {
    File f = LittleFS.open("/offsets.txt", "w");
    if (!f) {
        Serial.println("[Calib] 打开 /offsets.txt 写入失败！");
        return;
    }
    for (int i = 0; i < totalActiveSensors; i++) {
        f.printf("%s %.2f\n", formatDeviceAddress(activeSensors[i].address).c_str(), activeSensors[i].offset);
    }
    f.close();
    Serial.println("[Calib] 探头温度偏差校准值已成功写入 LittleFS 保存！");
}

// 格式化硬件从上电开始的累计运行时间 (断电后硬件清零)
String getFormattedUptime() {
    unsigned long totalSec = millis() / 1000;
    unsigned long days = totalSec / 86400;
    unsigned int hours = (totalSec % 86400) / 3600;
    unsigned int minutes = (totalSec % 3600) / 60;
    unsigned int seconds = totalSec % 60;
    char buf[64];
    if (days > 0) {
        snprintf(buf, sizeof(buf), "%lu天 %02u小时 %02u分 %02u秒", days, hours, minutes, seconds);
    } else if (hours > 0) {
        snprintf(buf, sizeof(buf), "%u小时 %02u分 %02u秒", hours, minutes, seconds);
    } else {
        snprintf(buf, sizeof(buf), "%u分 %02u秒", minutes, seconds);
    }
    return String(buf);
}

// ======================== 全局采集与上报周期配置存储 (LittleFS 掉电持久化) ========================
void loadGlobalConfig() {
    if (!LittleFS.begin()) {
        LittleFS.begin();
    }
    File f = LittleFS.open("/config.txt", "r");
    if (f) {
        while (f.available()) {
            String line = f.readStringUntil('\n');
            line.trim();
            if (line.startsWith("sample=")) {
                long val = line.substring(7).toInt();
                if (val >= 1000 && val <= 60000) tempSampleIntervalMs = val;
            } else if (line.startsWith("report=")) {
                long val = line.substring(7).toInt();
                if (val >= 1000 && val <= 60000) tempReportIntervalMs = val;
            } else if (line.length() > 0 && isDigit(line[0])) {
                // 向下兼容旧版单一数值格式
                long val = line.toInt();
                if (val >= 1000 && val <= 60000) {
                    tempSampleIntervalMs = val;
                    tempReportIntervalMs = val;
                }
            }
        }
        f.close();
        Serial.printf("[Config] 成功加载配置 -> 采样采集: %lu ms, HomeKit上报: %lu ms\n", tempSampleIntervalMs, tempReportIntervalMs);
    } else {
        Serial.printf("[Config] 未找到 /config.txt，使用默认周期 -> 采样: %lu ms, 上报: %lu ms\n", tempSampleIntervalMs, tempReportIntervalMs);
    }
}

void saveGlobalConfig() {
    File f = LittleFS.open("/config.txt", "w");
    if (!f) {
        Serial.println("[Config] 打开 /config.txt 写入失败！");
        return;
    }
    f.printf("sample=%lu\n", tempSampleIntervalMs);
    f.printf("report=%lu\n", tempReportIntervalMs);
    f.close();
    Serial.printf("[Config] 周期配置已持久化至 LittleFS -> 采样: %lu ms, 上报: %lu ms\n", tempSampleIntervalMs, tempReportIntervalMs);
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
    Serial.printf("[Official-ST7789] 1. 初始化 GPIO 输出 (CS=GPIO%d, DC=GPIO%d, SDA=GPIO%d, SCL=GPIO%d)...\n", TFT_CS, TFT_DC, TFT_MOSI, TFT_SCLK);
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

    Serial.println("[Official-ST7789] 官方 3.2寸专属寄存器初始化完成！");
}

// ======================== 屏幕界面绘制 (320x240 横屏 两列四行) ========================
// 绘制两列四行的静态背景线与标签 (320x240 分辨率)
void drawScreenLayout() {
    safeFillScreen(COLOR_BLACK);

    // 顶部状态条背景 (高 26 像素)
    tft.fillRect(0, 0, 320, 26, COLOR_NAVY);
    tft.setTextColor(COLOR_WHITE, COLOR_NAVY);
    tft.setTextSize(2);
    tft.setCursor(6, 5);
    if (WiFi.status() == WL_CONNECTED) {
        tft.print(WiFi.localIP().toString());
    } else {
        tft.print("ESP-HomeKit-Temp");
    }

    tft.setCursor(185, 5);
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
        s.rawTemp = 0.0;
        s.currentTemp = 0.0;
        s.offset = 0.0;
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
        s.rawTemp = 0.0;
        s.currentTemp = 0.0;
        s.offset = 0.0;
        snprintf(s.name, sizeof(s.name), "温度 %d (IO13)", totalActiveSensors + 1);
        Serial.printf("  -> 探头 %d [GPIO13] ROM: %s\n", totalActiveSensors + 1, formatDeviceAddress(s.address).c_str());
        totalActiveSensors++;
    }

    Serial.printf("[DS18B20] 扫描完成！共计有效注册传感器: %d 个\n", totalActiveSensors);

    // 从 LittleFS 加载与芯片 ROM 绑定的历史校准偏差值
    loadSensorOffsets();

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
// 1. 读取 DS18B20 探头温度并刷新 3.2寸本地大屏 (按 tempSampleIntervalMs 独立周期触发)
void sampleTemperatures() {
    if (totalActiveSensors <= 0) {
        refreshAllScreenSlots();
        return;
    }

    ds12.requestTemperatures();
    ds13.requestTemperatures();

    for (int i = 0; i < totalActiveSensors; i++) {
        SensorMetadata &s = activeSensors[i];
        float raw_t = (s.pin == 12) ? ds12.getTempC(s.address) : ds13.getTempC(s.address);

        if (raw_t > -50.0 && raw_t < 125.0 && raw_t != 85.0) {
            s.rawTemp = raw_t;
            float final_t = raw_t + s.offset;
            s.currentTemp = final_t;
            updateScreenSlot(i, final_t, true);
            Serial.printf("[Sample] %s: 原始 %.2f °C, 偏差 %+.1f °C -> 呈现 %.2f °C\n", s.name, raw_t, s.offset, final_t);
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

// 2. 向 Apple HomeKit 推送最新温度通知 (按 tempReportIntervalMs 独立周期触发)
void reportHomeKitTemperatures() {
    if (totalActiveSensors <= 0) return;

    for (int i = 0; i < totalActiveSensors; i++) {
        SensorMetadata &s = activeSensors[i];
        if (s.rawTemp > -50.0 && s.rawTemp < 125.0 && s.rawTemp != 85.0) {
            cha_temps[i]->value.float_value = s.currentTemp;
            homekit_characteristic_notify(cha_temps[i], cha_temps[i]->value);
            Serial.printf("[HomeKit Report] %s: 上报 %.2f °C\n", s.name, s.currentTemp);
        }
    }
}

// 组合函数：同时执行采集与上报 (开机初始与校准保存后立即生效)
void readAndNotifyTemperatures() {
    sampleTemperatures();
    reportHomeKitTemperatures();
}

// ======================== Web 状态仪表盘 ========================
void handleRoot() {
    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>ESP-12F 温度监测仪</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:15px;text-align:center;}";
    html += ".card{background:white;max-width:500px;margin:15px auto;padding:20px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h1{font-size:20px;color:#222;margin-bottom:5px;}p.sub{color:#888;font-size:13px;margin-top:0;}";
    html += ".sensor-box{background:#f8f9fa;border:1px solid #e9ecef;border-radius:8px;padding:12px;margin:10px 0;text-align:left;}";
    html += ".sensor-name{font-weight:bold;color:#333;font-size:16px;}";
    html += ".sensor-temp{float:right;font-size:22px;font-weight:bold;color:#007aff;}";
    html += ".sensor-addr{font-size:12px;color:#999;font-family:monospace;margin-top:4px;}";
    html += ".btn{display:inline-block;padding:10px 18px;margin:8px 4px;font-size:14px;text-decoration:none;border-radius:6px;color:white;background:#007aff;}";
    html += ".btn-ota{background:#34c759;}.btn-reset{background:#ff3b30;}</style>";
    
    // JS 实时递增运行时间与根据采集周期自动刷新页面
    html += "<script>";
    html += "var upSec=" + String(millis() / 1000) + ";";
    html += "function fmtUp(s){var d=Math.floor(s/86400),h=Math.floor((s%86400)/3600),m=Math.floor((s%3600)/60),sec=s%60;";
    html += "if(d>0)return d+'天 '+(h<10?'0':'')+h+'小时 '+(m<10?'0':'')+m+'分 '+(sec<10?'0':'')+sec+'秒';";
    html += "if(h>0)return h+'小时 '+(m<10?'0':'')+m+'分 '+(sec<10?'0':'')+sec+'秒';";
    html += "return m+'分 '+(sec<10?'0':'')+sec+'秒';}";
    html += "setInterval(function(){upSec++;var el=document.getElementById('uptime-box');if(el)el.innerText=fmtUp(upSec);},1000);";
    html += "var rInt=" + String(tempSampleIntervalMs) + ";";
    html += "setInterval(function(){var a=document.activeElement;if(!a||a.tagName!=='INPUT'){location.reload();}},Math.max(3000,rInt));";
    html += "</script>";
    html += "</head><body>";
    
    html += "<div class='card'><h1>🌡️ DS18B20 温度监测器</h1>";
    html += "<p class='sub'>在线探头总数: <b>" + String(totalActiveSensors) + "</b> 个 | IP: " + WiFi.localIP().toString() + "</p>";

    // 运行时间卡片 (上电开始累计，断电清零)
    html += "<div style='background:#f4f6f8;border:1px solid #e1e4e8;border-radius:8px;padding:10px 14px;margin:12px 0;text-align:left;display:flex;justify-content:space-between;align-items:center;'>";
    html += "<div><div style='font-size:13px;font-weight:bold;color:#333;'>⏱️ 系统累计运行时间</div>";
    html += "<div style='font-size:11px;color:#888;margin-top:2px;'>硬件上电开始累计，断电重启后自动清零</div></div>";
    html += "<div style='font-size:14px;font-weight:bold;color:#007aff;font-family:monospace;' id='uptime-box'>" + getFormattedUptime() + "</div>";
    html += "</div>";

    // 醒目的 Apple HomeKit 专属配对码展示卡片
    html += "<div style='background:#fef5f7;border:1.5px solid #ff2d55;border-radius:10px;padding:14px;margin:12px 0;text-align:center;'>";
    html += "<div style='font-size:13px;font-weight:bold;color:#ff2d55;'>🍎 Apple HomeKit 专属设备配对码</div>";
    html += "<div style='font-size:28px;font-weight:bold;color:#1c1c1e;letter-spacing:3px;margin:6px 0;font-family:monospace;'>" + String(deviceHomeKitPassword) + "</div>";
    html += "<div style='font-size:12px;color:#555;'>配件名称: <b>" + String(deviceAccessoryName) + "</b> | 硬件 ChipID: <b>0x" + String(deviceChipHex) + "</b></div>";
    html += "<div style='font-size:11px;color:#888;margin-top:4px;'>打开 iPhone/iPad【家庭】App ➡️ 添加配件 ➡️ 更多选项 ➡️ 输入此码即可配对</div>";
    html += "</div>";

    if (totalActiveSensors == 0) {
        html += "<div class='sensor-box' style='color:#e67e22;'>⚠️ 当前未检测到任何 DS18B20 探头，请检查 GPIO12/13 接线与 4.7kΩ 上拉电阻！</div>";
    } else {
        for (int i = 0; i < totalActiveSensors; i++) {
            SensorMetadata &s = activeSensors[i];
            char offsetStr[16];
            snprintf(offsetStr, sizeof(offsetStr), "%+.1f", s.offset);
            html += "<div class='sensor-box'>";
            html += "<div style='float:right;text-align:right;'>";
            html += "<span class='sensor-temp'>" + String(s.currentTemp, 1) + " ℃</span>";
            html += "<div style='font-size:12px;color:#888;margin-top:2px;'>原始: " + String(s.rawTemp, 1) + " ℃ (偏差: " + String(offsetStr) + " ℃)</div>";
            html += "</div>";
            html += "<div class='sensor-name'>[" + String(i + 1) + "] " + String(s.name) + "</div>";
            html += "<div class='sensor-addr'>ROM: " + formatDeviceAddress(s.address) + "</div>";
            html += "</div>";
        }

        // 独立正负温度偏差校准表单卡片
        html += "<div style='background:#fdfaf2;border:1.5px solid #ff9500;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>";
        html += "<div style='font-size:14px;font-weight:bold;color:#ff9500;margin-bottom:8px;'>⚖️ 探头温度偏差校准 (支持正负数)</div>";
        html += "<form method='POST' action='/calibrate'>";
        html += "<table style='width:100%;border-collapse:collapse;font-size:13px;'>";
        html += "<tr style='border-bottom:1px solid #eee;color:#888;height:28px;'><th>探头</th><th>原始温度</th><th>设定偏差(℃)</th></tr>";
        for (int i = 0; i < totalActiveSensors; i++) {
            SensorMetadata &s = activeSensors[i];
            char offsetVal[16];
            snprintf(offsetVal, sizeof(offsetVal), "%.1f", s.offset);
            html += "<tr style='border-bottom:1px solid #f2f2f2;height:38px;'>";
            html += "<td><b>[" + String(i + 1) + "]</b> " + String(s.name) + "</td>";
            html += "<td>" + String(s.rawTemp, 1) + " ℃</td>";
            html += "<td><input type='number' step='0.1' min='-30.0' max='30.0' name='offset_" + String(i) + "' value='" + String(offsetVal) + "' style='width:75px;padding:4px 6px;border:1px solid #ccc;border-radius:4px;text-align:center;'> ℃</td>";
            html += "</tr>";
        }
        html += "</table>";
        html += "<button type='submit' class='btn' style='background:#ff9500;width:100%;margin-top:12px;padding:10px;font-size:14px;border:none;cursor:pointer;'>💾 保存校准偏差并即刻生效 (掉电保存)</button>";
        html += "<div style='font-size:11px;color:#999;margin-top:6px;text-align:center;'>💡 偏高填负数(如 -1.5)，偏低填正数(如 +3.6)，自动与 64位 ROM 永久绑定</div>";
        html += "</form>";
        html += "</div>";
    }

    // 采集周期与上报周期分别设置卡片
    html += "<div style='background:#f0f8ff;border:1.5px solid #007aff;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>";
    html += "<div style='font-size:14px;font-weight:bold;color:#007aff;margin-bottom:8px;'>⏱️ 采集与上报周期分别设置</div>";
    html += "<form method='POST' action='/set-interval'>";
    
    html += "<div style='display:flex;justify-content:space-between;align-items:center;margin:10px 0;'>";
    html += "<div><div style='font-size:13px;font-weight:bold;color:#333;'>1. 探头采集周期 (屏幕刷新):</div>";
    html += "<div style='font-size:11px;color:#888;'>DS18B20 测温转换与 3.2寸屏刷新周期</div></div>";
    html += "<div><input type='number' name='sample_interval' min='1000' max='60000' step='500' value='" + String(tempSampleIntervalMs) + "' style='width:85px;padding:5px 6px;border:1px solid #ccc;border-radius:4px;text-align:center;font-weight:bold;font-size:14px;'>";
    html += "<span style='font-size:13px;color:#666;'> ms</span></div>";
    html += "</div>";

    html += "<div style='display:flex;justify-content:space-between;align-items:center;margin:12px 0 10px 0;'>";
    html += "<div><div style='font-size:13px;font-weight:bold;color:#333;'>2. HomeKit 上报周期 (App 同步):</div>";
    html += "<div style='font-size:11px;color:#888;'>向苹果【家庭】App 及 Siri 推送通知周期</div></div>";
    html += "<div><input type='number' name='report_interval' min='1000' max='60000' step='500' value='" + String(tempReportIntervalMs) + "' style='width:85px;padding:5px 6px;border:1px solid #ccc;border-radius:4px;text-align:center;font-weight:bold;font-size:14px;'>";
    html += "<span style='font-size:13px;color:#666;'> ms</span></div>";
    html += "</div>";

    html += "<button type='submit' class='btn' style='background:#007aff;width:100%;margin-top:8px;padding:10px;font-size:14px;border:none;cursor:pointer;'>💾 保存双周期设置并即刻生效 (掉电保存)</button>";
    html += "<div style='font-size:11px;color:#555;margin-top:10px;line-height:1.6;background:#e8f2fc;padding:8px;border-radius:6px;'>";
    html += "<b>📌 限制条件与设置建议：</b><br>";
    html += "• <b>下限限制</b>：两者均不得低于 <b>1000 ms (1秒)</b>。低于1秒会导致 DS18B20 芯片自发热，测温严重失准！<br>";
    html += "• <b>上限限制</b>：两者均不得超过 <b>60000 ms (60秒)</b>。<br>";
    html += "• <b>匹配建议</b>：建议 <b>上报周期 ≥ 采集周期</b>（例如采集设 3000ms，上报设 5000ms）。采集保证本地屏幕灵敏更新，上报避免向 HomeKit 重复广播相同读数。";
    html += "</div>";
    html += "</form>";
    html += "</div>";

    html += "<hr style='border:0;border-top:1px solid #eee;margin:15px 0;'>";
    html += "<a class='btn btn-ota' href='/update'>🚀 局域网 WebOTA 升级固件</a>";
    html += "<a class='btn btn-reset' href='/reset' onclick='return confirm(\"确认要清除网络与配对配置并重新配网吗？\");'>🔄 重新配网</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);
}

// 接收并设置全局采集与上报周期
void handleSetInterval() {
    if (httpServer.method() != HTTP_POST) {
        httpServer.send(405, "text/plain", "Method Not Allowed");
        return;
    }

    bool updated = false;
    if (httpServer.hasArg("sample_interval")) {
        long sVal = httpServer.arg("sample_interval").toInt();
        if (sVal >= 1000 && sVal <= 60000) {
            tempSampleIntervalMs = sVal;
            updated = true;
        }
    }
    if (httpServer.hasArg("report_interval")) {
        long rVal = httpServer.arg("report_interval").toInt();
        if (rVal >= 1000 && rVal <= 60000) {
            tempReportIntervalMs = rVal;
            updated = true;
        }
    }
    // 兼容旧参数名 interval
    if (httpServer.hasArg("interval")) {
        long val = httpServer.arg("interval").toInt();
        if (val >= 1000 && val <= 60000) {
            tempSampleIntervalMs = val;
            tempReportIntervalMs = val;
            updated = true;
        }
    }

    if (!updated) {
        httpServer.send(200, "text/html", "<h3>⚠️ 设置失败：周期必须在 1000 ~ 60000 ms 之间！</h3><a href='/'>返回</a>");
        return;
    }

    saveGlobalConfig();
    Serial.printf("[Config] Web 端已更新周期配置 -> 采集: %lu ms, 上报: %lu ms\n", tempSampleIntervalMs, tempReportIntervalMs);

    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>设置成功</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='2;url=/'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:30px;text-align:center;}";
    html += ".card{background:white;max-width:420px;margin:20px auto;padding:25px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h2{color:#007aff;margin-bottom:10px;}</style></head><body>";
    html += "<div class='card'><h2>⏱️ 采集与上报周期已更新！</h2>";
    html += "<p>• 探头采集/大屏刷新: <b>" + String(tempSampleIntervalMs) + " ms</b> (" + String((float)tempSampleIntervalMs / 1000.0, 1) + " 秒)<br>";
    html += "• HomeKit 推送上报: <b>" + String(tempReportIntervalMs) + " ms</b> (" + String((float)tempReportIntervalMs / 1000.0, 1) + " 秒)</p>";
    html += "<p style='color:#888;font-size:13px;'>已持久化存入 Flash，2 秒后自动返回首页...</p>";
    html += "<a href='/' style='display:inline-block;padding:8px 16px;background:#007aff;color:white;text-decoration:none;border-radius:6px;'>立即返回</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);
}

// 接收并保存探头偏差校准值
void handleCalibrate() {
    if (httpServer.method() != HTTP_POST) {
        httpServer.send(405, "text/plain", "Method Not Allowed");
        return;
    }

    for (int i = 0; i < totalActiveSensors; i++) {
        String paramName = "offset_" + String(i);
        if (httpServer.hasArg(paramName)) {
            float val = httpServer.arg(paramName).toFloat();
            if (val >= -30.0 && val <= 30.0) {
                activeSensors[i].offset = val;
                Serial.printf("[Calib] 收到探头 %d (%s) 设定偏差: %+.1f ℃\n", i + 1, activeSensors[i].name, val);
            }
        }
    }

    // 永久写入 LittleFS Flash 文件系统
    saveSensorOffsets();

    // 立即刷新一次温度与界面
    readAndNotifyTemperatures();

    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>保存成功</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='2;url=/'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:30px;text-align:center;}";
    html += ".card{background:white;max-width:420px;margin:20px auto;padding:25px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h2{color:#34c759;margin-bottom:10px;}</style></head><body>";
    html += "<div class='card'><h2>✅ 校准值已成功保存！</h2>";
    html += "<p>探头偏差补偿已永久存入 Flash，并已即刻同步至 3.2寸大屏与 Apple HomeKit。</p>";
    html += "<p style='color:#888;font-size:13px;'>2 秒后自动返回首页...</p>";
    html += "<a href='/' style='display:inline-block;padding:8px 16px;background:#007aff;color:white;text-decoration:none;border-radius:6px;'>立即返回</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);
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

    // 0. 读取芯片全球唯一硬件 ChipID 并生成专属 HomeKit 配对码与身份
    uint32_t chipId = ESP.getChipId();
    snprintf(deviceChipHex, sizeof(deviceChipHex), "%06X", chipId);
    
    // 黄金分割乘法散列计算唯一、确定且符合 Apple 规范的 8 位 HomeKit 密码 (DDD-DD-DDD 格式)
    uint32_t val = (uint32_t)(((uint64_t)chipId * 2654435761ULL + 1234567ULL) % 90000000ULL + 10000000ULL);
    if (val == 12345678 || val == 87654321 || val == 11111111 || val == 22222222) {
        val += 111;
    }
    snprintf(deviceHomeKitPassword, sizeof(deviceHomeKitPassword), "%03u-%02u-%03u", 
             val / 100000, (val / 1000) % 100, val % 1000);

    snprintf(deviceAccessoryName, sizeof(deviceAccessoryName), "温度监测器-%04X", chipId & 0xFFFF);
    snprintf(deviceSerialNumber, sizeof(deviceSerialNumber), "ESP12F-%04X", chipId & 0xFFFF);

    set_homekit_device_identity(deviceAccessoryName, deviceSerialNumber, deviceHomeKitPassword);

    Serial.printf("[Identity] 芯片唯一 ChipID: 0x%s\n", deviceChipHex);
    Serial.printf("[HomeKit] 本机专属配件名称: %s\n", deviceAccessoryName);
    Serial.printf("[HomeKit] 本机专属配对码:   %s\n", deviceHomeKitPassword);

    // 1. 初始化 3.2寸 ST7789 屏幕 (240x320 -> 横屏 320x240)
    Serial.println("[ST7789] 正在初始化屏幕 (3.2寸 240x320, CS: GPIO0/D3)...");
    tft.init(240, 320);
    tft.setRotation(TFT_ROTATION);
    tft.invertDisplay(false); // 匹配芯片手册 0x20 (INVOFF) 正常显示，防止黑白反转
    
    // 执行官方 3.2寸专属寄存器初始化并进入黑屏
    official_tft_init();
    safeFillScreen(COLOR_BLACK);
    tft.setTextWrap(false);
    
    // 开机显示初始提示 (320x240 居中)
    tft.setTextColor(COLOR_WHITE, COLOR_BLACK);
    tft.setTextSize(2);
    tft.setCursor(55, 110);
    tft.print("System Starting...");

    // 2. 扫描 DS18B20 传感器并加载历史配置
    scanAndRegisterSensors();
    loadGlobalConfig();

    // 3. 绘制两列四行固定布局
    drawScreenLayout();
    refreshAllScreenSlots();

    // 4. AP 自动配网流程 (WiFiManager)
    WiFiManager wifiManager;
    wifiManager.setConfigPortalTimeout(180);
    
    char apName[32];
    snprintf(apName, sizeof(apName), "ESP-HomeKit-%04X", chipId & 0xFFFF);
    Serial.printf("[WiFi] 正在连接已保存的 Wi-Fi (备用配网 AP: %s)...\n", apName);
    if (!wifiManager.autoConnect(apName)) {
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
    httpServer.on("/calibrate", handleCalibrate);
    httpServer.on("/set-interval", handleSetInterval);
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

    // 3. 定时按设定的采集周期轮询探头并刷新本地 3.2寸屏幕
    static unsigned long lastSampleTime = 0;
    if (millis() - lastSampleTime >= tempSampleIntervalMs) {
        lastSampleTime = millis();
        sampleTemperatures();
    }

    // 4. 定时按设定的上报周期向 Apple HomeKit 推送最新温度通知
    static unsigned long lastReportTime = 0;
    if (millis() - lastReportTime >= tempReportIntervalMs) {
        lastReportTime = millis();
        reportHomeKitTemperatures();
    }
}
