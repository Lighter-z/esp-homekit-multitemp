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
#include <Adafruit_ST7735.h>
#include <arduino_homekit_server.h>

// ======================== 硬件引脚分配 ========================
// 1. DS18B20 单总线引脚
const int PIN_ONEWIRE_12 = 12; // GPIO12: 第一路 DS18B20 (最多挂 4 个)
const int PIN_ONEWIRE_13 = 13; // GPIO13: 第二路 DS18B20 (最多挂 4 个)

// 2. 状态与按键引脚
const int PIN_LED        = 2;  // GPIO2:  板载指示灯 (低电平点亮)
const int PIN_BUTTON     = 0;  // GPIO0:  物理轻触按键 (长按6秒重置网络)

// 3. 1.44寸 ST7735S SPI 屏幕引脚与方向定义 (128x128)
const int TFT_DC         = 4;  // GPIO4:  屏幕 A0 / DC (数据/命令选择)
const int TFT_MOSI       = 5;  // GPIO5:  屏幕 SDA (SPI 数据输入)
const int TFT_SCLK       = 14; // GPIO14: 屏幕 SCL (SPI 时钟)
const int TFT_RST        = 16; // GPIO16: 屏幕 RESET (硬件复位)
const int TFT_CS         = -1; // 屏幕 CS: 建议直接接 GND (常选通)

// 屏幕旋转方向配置: 0=正向(排针朝下), 1=横向90°, 2=倒向180°(排针朝上), 3=横向270°
#define TFT_ROTATION     0

// 实例化 ST7735 驱动对象
Adafruit_ST7735 tft = Adafruit_ST7735(TFT_CS, TFT_DC, TFT_MOSI, TFT_SCLK, TFT_RST);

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

// 按键长按与消抖状态机
unsigned long btnPressStartTime = 0;
bool btnLastState = HIGH;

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

// ======================== 屏幕界面绘制 (128x128 两列四行) ========================
// 自定义 16-bit 565 颜色常量
#define COLOR_BLACK     0x0000
#define COLOR_NAVY      0x000F
#define COLOR_DARKGREY  0x52AA
#define COLOR_WHITE     0xFFFF
#define COLOR_CYAN      0x07FF
#define COLOR_GREEN     0x07E0
#define COLOR_RED       0xF800

// 绘制两列四行的静态背景线与标签 (128x128 分辨率)
void drawScreenLayout() {
    tft.fillScreen(COLOR_BLACK);

    // 顶部状态条背景 (高 16 像素)
    tft.fillRect(0, 0, 128, 16, COLOR_NAVY);
    tft.setTextColor(COLOR_WHITE, COLOR_NAVY);
    tft.setTextSize(1);
    tft.setCursor(4, 4);
    if (WiFi.status() == WL_CONNECTED) {
        tft.print(WiFi.localIP().toString());
    } else {
        tft.print("DS18B20 Monitor");
    }

    // 中间两列分割竖线 (x=63, 从 y=16 到 127)
    tft.drawFastVLine(63, 16, 112, COLOR_DARKGREY);

    // 4 行的分割横线 (每行约 28 像素)
    for (int r = 1; r < 4; r++) {
        int y = 16 + r * 28 - 1;
        tft.drawFastHLine(0, y, 128, COLOR_DARKGREY);
    }
}

// 刷新指定序号 (1~8) 的温度数值
// 槽位 1~4 在左列，槽位 5~8 在右列 (每列宽 64，每行高 28)
void updateScreenSlot(int slotIndex, float temp, bool isOnline) {
    if (slotIndex < 0 || slotIndex >= 8) return;

    int col = (slotIndex < 4) ? 0 : 1; // 0=左列 (槽位1~4), 1=右列 (槽位5~8)
    int row = (slotIndex < 4) ? slotIndex : (slotIndex - 4); // 0~3 行

    int xBase = (col == 0) ? 2 : 66;
    int yBase = 16 + row * 28;

    // 第一行：打印序号标签 (例如 #1 或 #5)
    tft.setTextSize(1);
    tft.setTextColor(COLOR_CYAN, COLOR_BLACK);
    tft.setCursor(xBase + 2, yBase + 4);
    tft.printf("#%d", slotIndex + 1);

    // 第二行：打印温度数值 (覆写刷新，零闪烁)
    tft.setCursor(xBase + 2, yBase + 15);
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

    digitalWrite(PIN_LED, LOW); // 采集闪灯示意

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

    digitalWrite(PIN_LED, HIGH);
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
    html += "<a class='btn btn-ota' href='/update'>🚀 局域网 WebOTA 升级固件</a>";
    html += "<a class='btn btn-reset' href='/reset' onclick='return confirm(\"确认要清除网络与配对配置并重新配网吗？\");'>🔄 重新配网</a>";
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

    pinMode(PIN_LED, OUTPUT);
    pinMode(PIN_BUTTON, INPUT_PULLUP);
    digitalWrite(PIN_LED, HIGH);

    // 1. 初始化 1.44寸 ST7735S 屏幕 (128x128)
    Serial.println("[ST7735] 正在初始化屏幕 (1.44寸 128x128, RESET: GPIO16)...");
    tft.initR(INITR_144GREENTAB);
    tft.setRotation(TFT_ROTATION);
    tft.fillScreen(COLOR_BLACK);
    tft.setTextWrap(false);
    
    // 开机显示初始提示 (居中)
    tft.setTextColor(COLOR_WHITE, COLOR_BLACK);
    tft.setTextSize(1);
    tft.setCursor(14, 56);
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

    // 4. 物理按键长按 6 秒重置检测
    bool btnCurrent = digitalRead(PIN_BUTTON);
    if (btnLastState == HIGH && btnCurrent == LOW) {
        btnPressStartTime = millis();
    } else if (btnCurrent == LOW) {
        if (millis() - btnPressStartTime >= 6000) {
            Serial.println("[Button] 长按超过 6 秒，清除配置重启进入 AP 配网...");
            tft.fillScreen(COLOR_BLACK);
            tft.setTextColor(COLOR_RED, COLOR_BLACK);
            tft.setTextSize(1);
            tft.setCursor(28, 56);
            tft.print("Resetting...");
            for (int i = 0; i < 5; i++) {
                digitalWrite(PIN_LED, LOW); delay(80);
                digitalWrite(PIN_LED, HIGH); delay(80);
            }
            homekit_storage_reset();
            WiFiManager wm;
            wm.resetSettings();
            ESP.restart();
        }
    }
    btnLastState = btnCurrent;
}
