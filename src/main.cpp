#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPUpdateServer.h>
#include <WiFiManager.h>
#include <ArduinoOTA.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <arduino_homekit_server.h>

// ======================== 硬件引脚分配 ========================
const int PIN_ONEWIRE_12 = 12; // GPIO12: 第一路 DS18B20 单总线 (最多挂 4 个)
const int PIN_ONEWIRE_13 = 13; // GPIO13: 第二路 DS18B20 单总线 (最多挂 4 个)
const int PIN_LED        = 2;  // GPIO2:  板载状态指示灯 (低电平点亮)
const int PIN_BUTTON     = 0;  // GPIO0:  物理轻触按键 (长按6秒重置网络)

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

// 将 64 位 ROM 芯片地址格式化为十六进制字符串 (如 28-FF-64-1E-...)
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

// ======================== 自动扫描与探测 ========================
void scanAndRegisterSensors() {
    Serial.println("\n[DS18B20] 开始扫描单总线温度传感器...");
    
    ds12.begin();
    ds13.begin();
    ds12.setWaitForConversion(true);
    ds13.setWaitForConversion(true);

    int count12 = ds12.getDeviceCount();
    int count13 = ds13.getDeviceCount();
    
    // 强制限制每路引脚最多取 4 个
    if (count12 > 4) count12 = 4;
    if (count13 > 4) count13 = 4;

    totalActiveSensors = 0;

    Serial.printf("[DS18B20] GPIO12 检测到 %d 个探头\n", count12);
    for (int i = 0; i < count12; i++) {
        SensorMetadata &s = activeSensors[totalActiveSensors];
        s.pin = 12;
        s.indexOnBus = i;
        ds12.getAddress(s.address, i);
        ds12.setResolution(s.address, 11); // 11位精度 (0.125°C分辨率，转换时间约375ms)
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

    // 动态组装 HomeKit 服务树
    // 当检测到 2 个就暴露 2 个温度服务，检测到 3 个就暴露 3 个温度服务
    init_homekit_temperature_services(totalActiveSensors);

    // 为每个暴露的温度服务命名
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
    if (totalActiveSensors <= 0) return;

    // 触发温度转换
    ds12.requestTemperatures();
    ds13.requestTemperatures();

    // 板载指示灯微闪一下示意采集心跳
    digitalWrite(PIN_LED, LOW);

    for (int i = 0; i < totalActiveSensors; i++) {
        SensorMetadata &s = activeSensors[i];
        float t = (s.pin == 12) ? ds12.getTempC(s.address) : ds13.getTempC(s.address);

        // 过滤掉无效值 (DEVICE_DISCONNECTED_C = -127.0 或通电初值 85.0)
        if (t > -50.0 && t < 125.0 && t != 85.0) {
            s.currentTemp = t;
            cha_temps[i]->value.float_value = t;
            // 实时通知苹果家庭 App
            homekit_characteristic_notify(cha_temps[i], cha_temps[i]->value);
            Serial.printf("[Temp] %s: %.2f °C\n", s.name, t);
        } else {
            Serial.printf("[Temp Warning] %s 读取异常: %.2f °C\n", s.name, t);
        }
    }

    digitalWrite(PIN_LED, HIGH);
}

// ======================== Web 状态仪表盘 ========================
void handleRoot() {
    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>ESP-12F 温度监测仪</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='4'>"; // 每4秒自动刷新网页查看最新温度
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:15px;text-align:center;}";
    html += ".card{background:white;max-width:500px;margin:15px auto;padding:20px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h1{font-size:20px;color:#222;margin-bottom:5px;}p.sub{color:#888;font-size:13px;margin-top:0;}";
    html += ".sensor-box{background:#f8f9fa;border:1px solid #e9ecef;border-radius:8px;padding:12px;margin:10px 0;text-align:left;}";
    html += ".sensor-name{font-weight:bold;color:#333;font-size:16px;}";
    html += ".sensor-temp{float:right;font-size:22px;font-weight:bold;color:#007aff;}";
    html += ".sensor-addr{font-size:12px;color:#999;font-family:monospace;margin-top:4px;}";
    html += ".btn{display:inline-block;padding:10px 18px;margin:8px 4px;font-size:14px;text-decoration:none;border-radius:6px;color:white;background:#007aff;}";
    html += ".btn-ota{background:#34c759;}.btn-reset{background:#ff3b30;}</style></head><body>";
    
    html += "<div class='card'><h1>🌡️  DS18B20 温度监测器</h1>";
    html += "<p class='sub'>在线探头总数: <b>" + String(totalActiveSensors) + "</b> 个 | IP: " + WiFi.localIP().toString() + "</p>";

    if (totalActiveSensors == 0) {
        html += "<div class='sensor-box' style='color:#e67e22;'>⚠️ 当前未检测到任何 DS18B20 探头，请检查 GPIO12/13 接线与 4.7kΩ 上拉电阻！</div>";
    } else {
        for (int i = 0; i < totalActiveSensors; i++) {
            SensorMetadata &s = activeSensors[i];
            html += "<div class='sensor-box'>";
            html += "<span class='sensor-temp'>" + String(s.currentTemp, 1) + " ℃</span>";
            html += "<div class='sensor-name'>" + String(s.name) + "</div>";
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
    httpServer.send(200, "text/html", "<h2>已清除网络与配对配置，正在重启重新配网...</h2>");
    delay(1000);
    homekit_storage_reset(); // 清除 HomeKit 配对缓存
    WiFiManager wm;
    wm.resetSettings();      // 清除 Wi-Fi
    ESP.restart();
}

// ======================== 主程序 Setup ========================
void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("\n\n==============================================");
    Serial.println("  ESP-12F Multi-DS18B20 HomeKit Controller    ");
    Serial.println("==============================================");

    pinMode(PIN_LED, OUTPUT);
    pinMode(PIN_BUTTON, INPUT_PULLUP);
    digitalWrite(PIN_LED, HIGH); // 灭灯

    // 1. 扫描两条总线并动态确定注册数量与 HomeKit 服务树
    scanAndRegisterSensors();

    // 2. AP 自动配网流程 (WiFiManager)
    WiFiManager wifiManager;
    wifiManager.setConfigPortalTimeout(180);
    
    Serial.println("[WiFi] 正在连接已保存的 Wi-Fi...");
    if (!wifiManager.autoConnect("ESP-HomeKit-Temp")) {
        Serial.println("[WiFi] 配网超时或失败，正在重启...");
        delay(2000);
        ESP.restart();
    }
    Serial.printf("[WiFi] 成功连接！IP 地址: %s\n", WiFi.localIP().toString().c_str());

    // 3. 启动局域网 WebOTA 服务与状态后台
    httpUpdater.setup(&httpServer, "/update");
    httpServer.on("/", handleRoot);
    httpServer.on("/reset", handleResetConfig);
    httpServer.begin();
    Serial.printf("[WebOTA] 本地网页升级后台已启动 -> http://%s/update\n", WiFi.localIP().toString().c_str());

    // 4. 启动 ArduinoOTA 命令行推送支持
    ArduinoOTA.setHostname("esp12f-temp-monitor");
    ArduinoOTA.begin();

    // 5. 启动 HomeKit 核心服务
    arduino_homekit_setup(&config);
    Serial.println("[HomeKit] 温度传感器 HomeKit 服务启动就绪！");

    // 启动后立即采集一次初值
    readAndNotifyTemperatures();
}

// ======================== 主循环 Loop ========================
void loop() {
    // 1. 驱动 HomeKit 协议栈通信
    arduino_homekit_loop();

    // 2. 处理 Web 服务器与本地 WebOTA 请求
    httpServer.handleClient();
    ArduinoOTA.handle();

    // 3. 定时每 4 秒轮询一次所有探头并向苹果家庭推送最新温度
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
