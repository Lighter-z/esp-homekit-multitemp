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
#include <Fonts/FreeSansBold9pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <arduino_homekit_server.h>
#include <LittleFS.h>
#include <vector>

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
    uint8_t slot;            // 绑定的显示槽位编号 (1~8, 对应 A1~A8)
    bool online;             // 最近一次采样是否有效在线
    DeviceAddress address;   // 64 位全球唯一 ROM 芯片硬件地址
    float rawTemp;           // 最近一次读取的有效原始温度 (摄氏度)
    float currentTemp;       // 加上 offset 后的有效最终温度 (摄氏度)
    float offset;            // 独立校准偏差补偿 (支持正负数，默认 0.0)
    float min1;              // 阈值1下限 (默认 10.0 ℃)
    float max1;              // 阈值1上限 (默认 30.0 ℃)
    float min2;              // 阈值2下限 (默认 0.0 ℃)
    float max2;              // 阈值2上限 (默认 40.0 ℃)
    char name[32];           // 探头展示名称
};

// 获取探头报警等级: 0=正常(绿), 1=超出阈值1但未超阈值2(橙), 2=超出阈值2(红)
int getSensorAlertLevel(const SensorMetadata &s) {
    float t = s.currentTemp;
    if (t < -50.0 || t > 125.0) return 0; // 离线或无效
    if (t < s.min2 || t > s.max2) {
        return 2; // 超出阈值2 -> 红色严重报警
    }
    if (t < s.min1 || t > s.max1) {
        return 1; // 超出阈值1但不超出阈值2 -> 橙色预警
    }
    return 0; // 正常 -> 绿色
}

SensorMetadata activeSensors[8];
int totalActiveSensors = 0;

// 温度采集周期 (探头读取与大屏刷新，毫秒)，默认 3000ms
unsigned long tempSampleIntervalMs = 3000;

// 温度上报周期 (HomeKit 推送通知，毫秒)，默认 5000ms
unsigned long tempReportIntervalMs = 5000;

// 屏幕显示主题: 0=☀️ 明亮白昼模式(白底高透 · 更亮，默认), 1=🌙 荧光深色模式(黑底提亮)
int screenTheme = 0;

// 屏幕显示方向: 0=纵向正向, 1=横向正向(默认), 2=纵向反向180°, 3=横向反向180°
int screenRotation = TFT_ROTATION;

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

// ======================== 探头独立温度偏差校准与双套报警阈值存储 (LittleFS 掉电持久化) ========================
void loadSensorOffsets() {
    if (!LittleFS.begin()) {
        Serial.println("[FS] 挂载 LittleFS 失败，正在格式化...");
        LittleFS.format();
        LittleFS.begin();
    }
    File f = LittleFS.open("/offsets.txt", "r");
    if (!f) {
        Serial.println("[Calib] 未找到配置文件 /offsets.txt，所有探头使用默认值 (偏差 0.0, 阈值1 10~30℃, 阈值2 0~40℃)");
        return;
    }
    Serial.println("[Calib] 正在加载探头校准偏差与两套温控阈值配置文件...");
    while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.length() < 10) continue;
        int sep1 = line.indexOf(' ');
        if (sep1 > 0) {
            String rom = line.substring(0, sep1);
            rom.trim();
            rom.toUpperCase();
            String rest = line.substring(sep1 + 1);
            rest.trim();

            float offset = 0.0;
            float min1 = 10.0;
            float max1 = 30.0;
            float min2 = 0.0;
            float max2 = 40.0;

            std::vector<String> tokens;
            int start = 0;
            while (start < (int)rest.length()) {
                int nextSpace = rest.indexOf(' ', start);
                if (nextSpace == -1) {
                    tokens.push_back(rest.substring(start));
                    break;
                } else {
                    tokens.push_back(rest.substring(start, nextSpace));
                    start = nextSpace + 1;
                    while (start < (int)rest.length() && rest[start] == ' ') start++;
                }
            }

            if (tokens.size() >= 1) offset = tokens[0].toFloat();
            if (tokens.size() == 3) {
                // 兼容旧版单一阈值: offset, minTemp, maxTemp
                min1 = tokens[1].toFloat();
                max1 = tokens[2].toFloat();
                min2 = min1 - 10.0;
                max2 = max1 + 10.0;
            } else if (tokens.size() >= 5) {
                // 新版双套阈值: offset, min1, max1, min2, max2
                min1 = tokens[1].toFloat();
                max1 = tokens[2].toFloat();
                min2 = tokens[3].toFloat();
                max2 = tokens[4].toFloat();
            }

            for (int i = 0; i < totalActiveSensors; i++) {
                if (formatDeviceAddress(activeSensors[i].address) == rom) {
                    activeSensors[i].offset = offset;
                    activeSensors[i].min1 = min1;
                    activeSensors[i].max1 = max1;
                    activeSensors[i].min2 = min2;
                    activeSensors[i].max2 = max2;
                    Serial.printf("  -> [Calib] 探头 %d (%s) 设定: 偏差 %+.1f ℃, 阈值1 [%.1f~%.1f ℃], 阈值2 [%.1f~%.1f ℃]\n", 
                                  i + 1, rom.c_str(), offset, min1, max1, min2, max2);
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
        f.printf("%s %.2f %.1f %.1f %.1f %.1f\n", 
                 formatDeviceAddress(activeSensors[i].address).c_str(), 
                 activeSensors[i].offset, 
                 activeSensors[i].min1, 
                 activeSensors[i].max1,
                 activeSensors[i].min2, 
                 activeSensors[i].max2);
    }
    f.close();
    Serial.println("[Calib] 探头两套温控阈值与偏差配置已成功写入 LittleFS 保存！");
}

// ======================== 探头槽位编号 (A1~A8) 持久化与映射 ========================
void loadSensorSlots() {
    if (!LittleFS.begin()) {
        LittleFS.begin();
    }
    File f = LittleFS.open("/slots.txt", "r");
    bool used[9] = {false};

    if (f) {
        Serial.println("[Slots] 正在加载探头槽位编号配置 /slots.txt...");
        while (f.available()) {
            String line = f.readStringUntil('\n');
            line.trim();
            if (line.length() < 10) continue;
            int sep = line.indexOf(' ');
            if (sep > 0) {
                String rom = line.substring(0, sep);
                rom.trim();
                rom.toUpperCase();
                int slot = line.substring(sep + 1).toInt();
                if (slot >= 1 && slot <= 8 && !used[slot]) {
                    for (int i = 0; i < totalActiveSensors; i++) {
                        if (formatDeviceAddress(activeSensors[i].address) == rom && activeSensors[i].slot == 0) {
                            activeSensors[i].slot = (uint8_t)slot;
                            used[slot] = true;
                            Serial.printf("  -> [Slots] ROM %s 绑定至 A%d\n", rom.c_str(), slot);
                            break;
                        }
                    }
                }
            }
        }
        f.close();
    } else {
        Serial.println("[Slots] 未找到 /slots.txt，将按检测顺序自动分配 A1~A8");
    }

    // 为未配置的新探头顺延分配最小空闲槽位
    for (int i = 0; i < totalActiveSensors; i++) {
        if (activeSensors[i].slot == 0) {
            for (int s = 1; s <= 8; s++) {
                if (!used[s]) {
                    activeSensors[i].slot = (uint8_t)s;
                    used[s] = true;
                    break;
                }
            }
        }
    }

    // 按 slot 从小到大排序，保证 Web 卡片与 HomeKit 服务树严格按 A1~A8 顺序挂载
    for (int i = 0; i < totalActiveSensors - 1; i++) {
        for (int j = i + 1; j < totalActiveSensors; j++) {
            if (activeSensors[j].slot < activeSensors[i].slot) {
                SensorMetadata tmp = activeSensors[i];
                activeSensors[i] = activeSensors[j];
                activeSensors[j] = tmp;
            }
        }
    }
}

void saveSensorSlots() {
    File f = LittleFS.open("/slots.txt", "w");
    if (!f) {
        Serial.println("[Slots] 打开 /slots.txt 写入失败！");
        return;
    }
    for (int i = 0; i < totalActiveSensors; i++) {
        f.printf("%s %u\n", formatDeviceAddress(activeSensors[i].address).c_str(), activeSensors[i].slot);
    }
    f.close();
    Serial.println("[Slots] 探头槽位编号配置已成功写入 LittleFS！");
}

// 根据屏幕槽位索引 (0~7，对应 A1~A8) 查找绑定的传感器下标，未占用返回 -1
int findSensorBySlotIndex(int slotIndex) {
    uint8_t targetSlot = (uint8_t)(slotIndex + 1);
    for (int i = 0; i < totalActiveSensors; i++) {
        if (activeSensors[i].slot == targetSlot) {
            return i;
        }
    }
    return -1;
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
            } else if (line.startsWith("theme=")) {
                int val = line.substring(6).toInt();
                if (val == 0 || val == 1) screenTheme = val;
            } else if (line.startsWith("rotation=")) {
                int val = line.substring(9).toInt();
                if (val >= 0 && val <= 3) screenRotation = val;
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
        Serial.printf("[Config] 成功加载配置 -> 采样采集: %lu ms, HomeKit上报: %lu ms, 主题: %d, 方向: %d\n", tempSampleIntervalMs, tempReportIntervalMs, screenTheme, screenRotation);
    } else {
        Serial.printf("[Config] 未找到 /config.txt，使用默认配置 -> 采样: %lu ms, 上报: %lu ms, 主题: %d, 方向: %d\n", tempSampleIntervalMs, tempReportIntervalMs, screenTheme, screenRotation);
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
    f.printf("theme=%d\n", screenTheme);
    f.printf("rotation=%d\n", screenRotation);
    f.close();
    Serial.printf("[Config] 全局配置已持久化至 LittleFS -> 采样: %lu ms, 上报: %lu ms, 主题: %d, 方向: %d\n", tempSampleIntervalMs, tempReportIntervalMs, screenTheme, screenRotation);
}

// ======================== 屏幕颜色常量与 3.2寸专属电荷泵配置 ========================
// 自定义 16-bit 565 颜色常量
#define COLOR_BLACK     0x0000
#define COLOR_NAVY      0x000F
#define COLOR_DARKGREY  0x52AA
#define COLOR_WHITE     0xFFFF
#define COLOR_CYAN      0x07FF
#define COLOR_GREEN     0x07E0
#define COLOR_ORANGE    0xFD20
#define COLOR_RED       0xF800

// 屏幕主题调色板结构体
struct ScreenPalette {
    uint16_t bg;          // 主背景色
    uint16_t headerBg;    // 顶部状态栏背景色
    uint16_t headerText;  // 顶部状态栏文字色
    uint16_t gridLine;    // 网格分割线颜色
    uint16_t slotIndex;   // 槽位编号颜色 (#1~#8)
    uint16_t tempNormal;  // 正常温度字体颜色 (绿色)
    uint16_t tempOrange;  // 预警温度字体颜色 (橙色)
    uint16_t tempRed;     // 报警温度字体颜色 (红色)
    uint16_t tempOffline; // 离线/空槽字体颜色 (--.-C)
};

// 根据当前 screenTheme 返回对应高亮度调色板
ScreenPalette getScreenPalette() {
    if (screenTheme == 1) {
        // 🌙 荧光深色模式：黑底搭配高透光荧光字体与亮蓝顶栏
        return {
            COLOR_BLACK, // 纯黑背景
            0x03DF,      // 亮海蓝顶栏 (比深藏青明显更亮)
            COLOR_WHITE, // 纯白顶栏字
            0x8410,      // 亮银灰网格线
            0x7FFF,      // 亮水青序号
            0x57EA,      // 荧光亮绿 (增加R/B通道大幅提高透光亮度)
            0xFE20,      // 亮金橙
            0xFA28,      // 高亮绯红
            0x8410       // 亮银灰空槽
        };
    }
    // ☀️ 明亮白昼模式 (默认)：纯白全透亮底，全屏释放 100% 背光，搭配高对比深彩字
    return {
        COLOR_WHITE, // 纯白主背景 (整屏透光，视觉亮度最大化)
        0x03DF,      // 亮苹果蓝顶栏
        COLOR_WHITE, // 纯白顶栏字
        0xBDF7,      // 清爽银灰分割线
        0x02BF,      // 鲜明宝石蓝序号
        0x0460,      // 高对比深翠绿 (白底极清晰)
        0xF400,      // 浓郁深橙 (与红、绿清晰区分)
        0xE000,      // 醒目大红
        0xBDF7       // 浅银灰空槽
    };
}

// 安全分块清屏/填色函数：自动适配当前横/竖屏宽高，每 20 行喂狗防看门狗崩溃
void safeFillScreen(uint16_t color) {
    int w = tft.width();
    int h = tft.height();
    for (int y = 0; y < h; y += 20) {
        int sliceH = (y + 20 <= h) ? 20 : (h - y);
        tft.fillRect(0, y, w, sliceH, color);
        ESP.wdtFeed();
        yield();
    }
}

// 判断当前屏幕是否为纵向显示 (0 或 2)
bool isPortraitRotation() {
    return (screenRotation == 0 || screenRotation == 2);
}

// 将 screenRotation 应用到 ST7789 硬件寄存器并确保正显
void applyScreenRotation() {
    tft.setRotation(screenRotation & 3);
    tft.invertDisplay(false); // 匹配芯片手册 0x20 (INVOFF) 正常显示，防止黑白反转
}

// 获取方向文字描述
const char* getRotationName(int rot) {
    switch (rot) {
        case 0: return "纵向 - 正向 (240×320)";
        case 1: return "横向 - 正向 (320×240)";
        case 2: return "纵向 - 反向180° (240×320)";
        case 3: return "横向 - 反向180° (320×240)";
        default: return "横向 - 正向 (320×240)";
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

// ======================== 屏幕界面绘制 (横/竖屏自适应两列四排布局) ========================
// 屏幕局部刷新防闪烁缓存
static char lastRenderedText[8][12] = {""};
static uint16_t lastRenderedColor[8] = {0};
static int lastRenderedRot = -1;
static int lastRenderedTheme = -1;

// 根据当前横/竖屏方向绘制静态背景线与顶部状态栏 (均采用 2列 x 4排 网格)
void drawScreenLayout() {
    ScreenPalette pal = getScreenPalette();
    tft.setFont(NULL); // 复位为默认内置字体，防止自定义字体干扰顶栏尺寸
    safeFillScreen(pal.bg);

    int w = tft.width();
    int h = tft.height();
    bool portrait = isPortraitRotation();
    int headerH = portrait ? 40 : 26;
    int midX    = portrait ? 119 : 159;
    int rowH    = portrait ? 70 : 53;

    // 顶部状态栏背景与文字
    tft.fillRect(0, 0, w, headerH, pal.headerBg);
    tft.setTextColor(pal.headerText, pal.headerBg);
    tft.setTextSize(2);
    tft.setCursor(portrait ? 8 : 6, portrait ? 3 : 5);
    if (WiFi.status() == WL_CONNECTED) {
        tft.print(WiFi.localIP().toString());
    } else {
        tft.print("ESP-HomeKit-Temp");
    }

    tft.setCursor(portrait ? 8 : 185, portrait ? 22 : 5);
    tft.printf("Sensors: %d", totalActiveSensors);

    // 顶栏底边分割线、两列中间分割竖线、4排分割横线
    tft.drawFastHLine(0, headerH, w, pal.gridLine);
    tft.drawFastVLine(midX, headerH, h - headerH, pal.gridLine);
    for (int r = 1; r < 4; r++) {
        tft.drawFastHLine(0, headerH + r * rowH, w, pal.gridLine);
    }

    // 预先绘制 8 个精巧清晰加粗节点标识 (A1 ~ A8，FreeSansBold9pt7b，高约 13px) 并清空局部渲染缓存
    tft.setFont(&FreeSansBold9pt7b);
    tft.setTextSize(1);
    tft.setTextColor(pal.slotIndex);
    for (int i = 0; i < 8; i++) {
        int col = (i < 4) ? 0 : 1;
        int row = (i < 4) ? i : (i - 4);
        int xLabel = portrait ? ((col == 0 ? 0 : 120) + 6) : ((col == 0 ? 0 : 160) + 4);
        int yLabel = portrait ? (40 + row * 70 + 16) : (26 + row * 53 + 17);
        tft.setCursor(xLabel, yLabel);
        tft.printf("A%d", i + 1);
        lastRenderedText[i][0] = '\0';
        lastRenderedColor[i] = 0;
    }
    tft.setFont(NULL);
    lastRenderedRot = screenRotation;
    lastRenderedTheme = screenTheme;
}

// 刷新指定槽位 (A1~A8) 的特大号温度数值 (FreeSansBold24pt7b)，仅在变化时局部擦除重绘
void updateScreenSlot(int slotIndex, float temp, bool isOnline) {
    if (slotIndex < 0 || slotIndex >= 8) return;

    ScreenPalette pal = getScreenPalette();
    bool portrait = isPortraitRotation();
    bool validTemp = (isOnline && temp > -50.0 && temp < 125.0);

    uint16_t textColor = pal.tempOffline;
    char tempStr[12];
    if (validTemp) {
        snprintf(tempStr, sizeof(tempStr), "%.1f", temp);
        textColor = pal.tempNormal;
        int sensorIdx = findSensorBySlotIndex(slotIndex);
        if (sensorIdx >= 0) {
            int level = getSensorAlertLevel(activeSensors[sensorIdx]);
            if (level == 2) textColor = pal.tempRed;
            else if (level == 1) textColor = pal.tempOrange;
        }
    } else {
        snprintf(tempStr, sizeof(tempStr), "--.-");
    }

    // 若数值、颜色、方向与主题均未变化，直接跳过避免软件 SPI 闪烁
    if (strcmp(lastRenderedText[slotIndex], tempStr) == 0 &&
        lastRenderedColor[slotIndex] == textColor &&
        lastRenderedRot == screenRotation &&
        lastRenderedTheme == screenTheme) {
        return;
    }

    int col = (slotIndex < 4) ? 0 : 1; // 0=左列 (A1~A4), 1=右列 (A5~A8)
    int row = (slotIndex < 4) ? slotIndex : (slotIndex - 4); // 0~3 排

    // 确定局部擦除框与主数字基线坐标 (严格避开边框线与左上角 A1~A8 角标)
    int clearX, clearY, clearW, clearH, baselineY;
    if (portrait) {
        int xBase = (col == 0) ? 0 : 120;
        int yBase = 40 + row * 70;
        clearX = xBase + 2;
        clearY = yBase + 19;
        clearW = 115;
        clearH = 48;
        baselineY = yBase + 59;
    } else {
        int xBase = (col == 0) ? 0 : 160;
        int yBase = 26 + row * 53;
        clearX = xBase + 29;
        clearY = yBase + 3;
        clearW = 128;
        clearH = 47;
        baselineY = yBase + 44;
    }

    // 1. 局部擦除旧温度区域并喂狗
    tft.fillRect(clearX, clearY, clearW, clearH, pal.bg);
    ESP.wdtFeed();
    yield();

    // 2. 测量 24pt 特大粗体数字真实宽度，计算水平居中坐标
    tft.setFont(&FreeSansBold24pt7b);
    tft.setTextSize(1);
    int16_t bx = 0, by = 0;
    uint16_t bw = 0, bh = 0;
    tft.getTextBounds(tempStr, 0, 0, &bx, &by, &bw, &bh);

    bool compactUnit = ((int)bw > (clearW - 22));
    int unitW = compactUnit ? 12 : 20;
    int totalW = (int)bw + unitW;
    int startX = clearX + (clearW - totalW) / 2 - bx;
    if (startX < clearX) startX = clearX;

    // 3. 打印特大号温度数值
    tft.setTextColor(textColor);
    tft.setCursor(startX, baselineY);
    tft.print(tempStr);

    // 4. 在数字右侧绘制精致 °C 温度单位符号
    int endX = tft.getCursorX();
    if (compactUnit) {
        tft.drawCircle(endX + 2, baselineY - 26, 2, textColor);
        tft.setFont(NULL);
        tft.setTextSize(1);
        tft.setCursor(endX + 5, baselineY - 8);
        tft.print("C");
    } else {
        tft.drawCircle(endX + 4, baselineY - 25, 3, textColor);
        tft.drawCircle(endX + 4, baselineY - 25, 2, textColor);
        tft.setFont(&FreeSansBold9pt7b);
        tft.setTextSize(1);
        tft.setCursor(endX + 8, baselineY);
        tft.print("C");
    }

    // 5. 复位回默认字体并更新局部渲染缓存
    tft.setFont(NULL);
    snprintf(lastRenderedText[slotIndex], sizeof(lastRenderedText[slotIndex]), "%s", tempStr);
    lastRenderedColor[slotIndex] = textColor;
    lastRenderedRot = screenRotation;
    lastRenderedTheme = screenTheme;
}

// 刷新全部 8 个槽位
void refreshAllScreenSlots() {
    for (int slotIdx = 0; slotIdx < 8; slotIdx++) {
        int sIdx = findSensorBySlotIndex(slotIdx);
        if (sIdx >= 0 && activeSensors[sIdx].online) {
            updateScreenSlot(slotIdx, activeSensors[sIdx].currentTemp, true);
        } else {
            updateScreenSlot(slotIdx, 0.0, false);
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
        s.slot = 0;
        s.online = false;
        ds12.getAddress(s.address, i);
        ds12.setResolution(s.address, 11); // 11位精度 (0.125°C分辨率)
        s.rawTemp = 0.0;
        s.currentTemp = 0.0;
        s.offset = 0.0;
        s.min1 = 10.0;
        s.max1 = 30.0;
        s.min2 = 0.0;
        s.max2 = 40.0;
        snprintf(s.name, sizeof(s.name), "温度 %d (IO12)", totalActiveSensors + 1);
        Serial.printf("  -> 探头 %d [GPIO12] ROM: %s\n", totalActiveSensors + 1, formatDeviceAddress(s.address).c_str());
        totalActiveSensors++;
    }

    Serial.printf("[DS18B20] GPIO13 检测到 %d 个探头\n", count13);
    for (int i = 0; i < count13; i++) {
        SensorMetadata &s = activeSensors[totalActiveSensors];
        s.pin = 13;
        s.indexOnBus = i;
        s.slot = 0;
        s.online = false;
        ds13.getAddress(s.address, i);
        ds13.setResolution(s.address, 11);
        s.rawTemp = 0.0;
        s.currentTemp = 0.0;
        s.offset = 0.0;
        s.min1 = 10.0;
        s.max1 = 30.0;
        s.min2 = 0.0;
        s.max2 = 40.0;
        snprintf(s.name, sizeof(s.name), "温度 %d (IO13)", totalActiveSensors + 1);
        Serial.printf("  -> 探头 %d [GPIO13] ROM: %s\n", totalActiveSensors + 1, formatDeviceAddress(s.address).c_str());
        totalActiveSensors++;
    }

    Serial.printf("[DS18B20] 扫描完成！共计有效注册传感器: %d 个\n", totalActiveSensors);

    // 加载与 ROM 绑定的自定义槽位编号 (A1~A8) 并按槽位升序排列
    loadSensorSlots();
    for (int i = 0; i < totalActiveSensors; i++) {
        snprintf(activeSensors[i].name, sizeof(activeSensors[i].name), "A%d 温度 (IO%d)", activeSensors[i].slot, activeSensors[i].pin);
    }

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

    bool slotOccupied[8] = {false};
    for (int i = 0; i < totalActiveSensors; i++) {
        SensorMetadata &s = activeSensors[i];
        int slotIdx = (int)s.slot - 1;
        if (slotIdx >= 0 && slotIdx < 8) slotOccupied[slotIdx] = true;

        float raw_t = (s.pin == 12) ? ds12.getTempC(s.address) : ds13.getTempC(s.address);

        if (raw_t > -50.0 && raw_t < 125.0 && raw_t != 85.0) {
            s.rawTemp = raw_t;
            float final_t = raw_t + s.offset;
            s.currentTemp = final_t;
            s.online = true;
            updateScreenSlot(slotIdx, final_t, true);
            Serial.printf("[Sample] %s: 原始 %.2f °C, 偏差 %+.1f °C -> 呈现 %.2f °C\n", s.name, raw_t, s.offset, final_t);
        } else {
            s.online = false;
            updateScreenSlot(slotIdx, 0.0, false);
            Serial.printf("[Temp Warning] %s 读取异常\n", s.name);
        }
    }

    // 其余未被占用的槽位显示 --.-
    for (int slotIdx = 0; slotIdx < 8; slotIdx++) {
        if (!slotOccupied[slotIdx]) {
            updateScreenSlot(slotIdx, 0.0, false);
        }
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

// ======================== Web 状态仪表盘 (流式分块传输，杜绝内存碎片) ========================
void handleRoot() {
    httpServer.setContentLength(CONTENT_LENGTH_UNKNOWN);
    httpServer.send(200, "text/html", "");

    // 1. 发送 HTML 头部、样式与运行时间计时脚本 (彻底取消页面自动刷新，防止表单输入丢失)
    String chunk = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>ESP-12F 温度监测仪</title>";
    chunk += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    chunk += "<style>";
    chunk += "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,Arial,sans-serif;background:#f0f2f5;padding:15px;margin:0;text-align:center;}";
    chunk += ".card{background:white;max-width:540px;margin:10px auto;padding:18px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);box-sizing:border-box;}";
    chunk += "h1{font-size:20px;color:#222;margin:5px 0;}p.sub{color:#888;font-size:13px;margin:4px 0 12px 0;}";
    chunk += ".sbox{background:#f8f9fa;border:1.5px solid #e9ecef;border-radius:10px;padding:12px 14px;margin:10px 0;text-align:left;box-sizing:border-box;}";
    chunk += ".sbox.alert-orange{background:#fffdf5;border-color:#ff9500;}";
    chunk += ".sbox.alert-red{background:#fff5f5;border-color:#ff3b30;}";
    chunk += ".sb-header{display:flex;justify-content:space-between;align-items:center;margin-bottom:6px;}";
    chunk += ".sname{font-weight:bold;color:#222;font-size:15px;}";
    chunk += ".stemp-box{display:flex;align-items:center;gap:6px;}";
    chunk += ".stemp{font-size:22px;font-weight:bold;line-height:1;}";
    chunk += ".badge{display:inline-block;padding:2px 6px;border-radius:4px;font-size:11px;font-weight:bold;color:white;white-space:nowrap;}";
    chunk += ".badge-green{background:#34c759;}.badge-orange{background:#ff9500;}.badge-red{background:#ff3b30;}";
    chunk += ".sinfo{display:flex;justify-content:space-between;flex-wrap:wrap;font-size:11px;color:#666;line-height:1.5;gap:4px;}";
    chunk += ".sthreshold{font-size:11px;color:#555;margin-top:6px;padding-top:6px;border-top:1px dashed #e5e5e5;display:flex;justify-content:space-between;flex-wrap:wrap;gap:4px;}";
    chunk += ".btn{display:inline-block;padding:9px 16px;margin:6px 4px;font-size:13px;text-decoration:none;border-radius:6px;color:white;background:#007aff;}";
    chunk += ".btn-ota{background:#34c759;}.btn-reset{background:#ff3b30;}";
    chunk += ".tin{padding:4px 2px;border:1px solid #ccc;border-radius:4px;text-align:center;font-size:12px;box-sizing:border-box;}";
    chunk += "</style>";
    chunk += "<script>";
    chunk += "var upSec=" + String(millis() / 1000) + ";";
    chunk += "function fmtUp(s){var d=Math.floor(s/86400),h=Math.floor((s%86400)/3600),m=Math.floor((s%3600)/60),sec=s%60;";
    chunk += "if(d>0)return d+'天 '+(h<10?'0':'')+h+'小时 '+(m<10?'0':'')+m+'分 '+(sec<10?'0':'')+sec+'秒';";
    chunk += "if(h>0)return h+'小时 '+(m<10?'0':'')+m+'分 '+(sec<10?'0':'')+sec+'秒';";
    chunk += "return m+'分 '+(sec<10?'0':'')+sec+'秒';}";
    chunk += "setInterval(function(){upSec++;var el=document.getElementById('uptime-box');if(el)el.innerText=fmtUp(upSec);},1000);";
    chunk += "</script></head><body><div class='card'>";
    httpServer.sendContent(chunk);

    // 2. 发送标题、探头统计、累计运行时间与 HomeKit 配对码卡片
    chunk = "<h1>🌡️ DS18B20 温度监测器</h1>";
    chunk += "<p class='sub'>在线探头: <b>" + String(totalActiveSensors) + "</b> 个 | IP: " + WiFi.localIP().toString();
    chunk += " <a href='/' style='display:inline-block;padding:2px 8px;font-size:11px;background:#007aff;color:white;text-decoration:none;border-radius:4px;margin-left:4px;vertical-align:middle;'>🔄 刷新数据</a></p>";
    chunk += "<div style='background:#f4f6f8;border:1px solid #e1e4e8;border-radius:8px;padding:10px 14px;margin:12px 0;text-align:left;display:flex;justify-content:space-between;align-items:center;'>";
    chunk += "<div><div style='font-size:13px;font-weight:bold;color:#333;'>⏱️ 系统累计运行时间</div>";
    chunk += "<div style='font-size:11px;color:#888;margin-top:2px;'>硬件上电开始累计，断电重启后自动清零</div></div>";
    chunk += "<div style='font-size:14px;font-weight:bold;color:#007aff;font-family:monospace;' id='uptime-box'>" + getFormattedUptime() + "</div>";
    chunk += "</div>";
    chunk += "<div style='background:#fef5f7;border:1.5px solid #ff2d55;border-radius:10px;padding:14px;margin:12px 0;text-align:center;'>";
    chunk += "<div style='font-size:13px;font-weight:bold;color:#ff2d55;'>🍎 Apple HomeKit 专属设备配对码</div>";
    chunk += "<div style='font-size:28px;font-weight:bold;color:#1c1c1e;letter-spacing:3px;margin:6px 0;font-family:monospace;'>" + String(deviceHomeKitPassword) + "</div>";
    chunk += "<div style='font-size:12px;color:#555;'>配件名称: <b>" + String(deviceAccessoryName) + "</b> | 硬件 ChipID: <b>0x" + String(deviceChipHex) + "</b></div>";
    chunk += "<div style='font-size:11px;color:#888;margin-top:4px;'>打开 iPhone/iPad【家庭】App ➡️ 添加配件 ➡️ 更多选项 ➡️ 输入此码即可配对</div>";
    chunk += "</div>";
    httpServer.sendContent(chunk);

    // 3. 发送实时探头独立状态卡片 (根据阈值等级区分绿、橙、红)
    if (totalActiveSensors == 0) {
        httpServer.sendContent("<div class='sbox' style='color:#e67e22;'>⚠️ 当前未检测到任何 DS18B20 探头，请检查 GPIO12/13 接线与 4.7kΩ 上拉电阻！</div>");
    } else {
        for (int i = 0; i < totalActiveSensors; i++) {
            SensorMetadata &s = activeSensors[i];
            char offsetStr[16];
            snprintf(offsetStr, sizeof(offsetStr), "%+.1f", s.offset);
            int level = getSensorAlertLevel(s);

            String boxClass = "sbox";
            String tempColor = "#34c759";
            String badgeHtml = "<span class='badge badge-green'>正常</span>";
            if (level == 2) {
                boxClass = "sbox alert-red";
                tempColor = "#ff3b30";
                badgeHtml = "<span class='badge badge-red'>🚨 超阈值2报警</span>";
            } else if (level == 1) {
                boxClass = "sbox alert-orange";
                tempColor = "#ff9500";
                badgeHtml = "<span class='badge badge-orange'>⚠️ 超阈值1预警</span>";
            }

            chunk = "<div class='" + boxClass + "'>";
            chunk += "<div class='sb-header'>";
            chunk += "<div class='sname'>[A" + String(s.slot) + "] " + String(s.name) + "</div>";
            chunk += "<div class='stemp-box'><span class='stemp' style='color:" + tempColor + ";'>" + String(s.currentTemp, 1) + " ℃</span> " + badgeHtml + "</div>";
            chunk += "</div>";
            chunk += "<div class='sinfo'>";
            chunk += "<div>ROM: " + formatDeviceAddress(s.address) + "</div>";
            chunk += "<div>原始: " + String(s.rawTemp, 1) + " ℃ (偏差: " + String(offsetStr) + " ℃)</div>";
            chunk += "</div>";
            chunk += "<div class='sthreshold'>";
            chunk += "<div>阈值1 (橙色): <b>" + String(s.min1, 1) + " ~ " + String(s.max1, 1) + " ℃</b></div>";
            chunk += "<div>阈值2 (红色): <b>" + String(s.min2, 1) + " ~ " + String(s.max2, 1) + " ℃</b></div>";
            chunk += "</div></div>";
            httpServer.sendContent(chunk);
        }

        // 4. 发送探头参数配置卡片 (偏差补偿与两套温控阈值表格)
        chunk = "<div style='background:#fdfaf2;border:1.5px solid #ff9500;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>";
        chunk += "<div style='font-size:14px;font-weight:bold;color:#d97706;margin-bottom:8px;'>⚙️ 探头参数配置 (偏差补偿 & 双套温控阈值)</div>";
        chunk += "<form method='POST' action='/calibrate'>";
        chunk += "<div style='overflow-x:auto;-webkit-overflow-scrolling:touch;'>";
        chunk += "<table style='width:100%;border-collapse:collapse;font-size:12px;min-width:390px;text-align:center;'>";
        chunk += "<tr style='background:#f4f5f7;color:#555;font-weight:bold;height:30px;border-bottom:1px solid #ddd;'>";
        chunk += "<th style='padding:4px;'>探头</th><th style='padding:4px;'>实时</th><th style='padding:4px;'>偏差(℃)</th>";
        chunk += "<th colspan='2' style='background:#fff9eb;color:#d97706;border-left:1px solid #e0e0e0;border-right:1px solid #e0e0e0;'>阈值1 (橙色)</th>";
        chunk += "<th colspan='2' style='background:#fef2f2;color:#dc2626;'>阈值2 (红色)</th></tr>";
        chunk += "<tr style='background:#fafafa;color:#888;font-size:11px;height:24px;border-bottom:1px solid #eee;'>";
        chunk += "<td></td><td></td><td></td>";
        chunk += "<td style='border-left:1px solid #e0e0e0;'>下限</td><td style='border-right:1px solid #e0e0e0;'>上限</td>";
        chunk += "<td>下限</td><td>上限</td></tr>";
        httpServer.sendContent(chunk);

        for (int i = 0; i < totalActiveSensors; i++) {
            SensorMetadata &s = activeSensors[i];
            char offsetVal[16], min1Val[16], max1Val[16], min2Val[16], max2Val[16];
            snprintf(offsetVal, sizeof(offsetVal), "%.1f", s.offset);
            snprintf(min1Val, sizeof(min1Val), "%.1f", s.min1);
            snprintf(max1Val, sizeof(max1Val), "%.1f", s.max1);
            snprintf(min2Val, sizeof(min2Val), "%.1f", s.min2);
            snprintf(max2Val, sizeof(max2Val), "%.1f", s.max2);
            int level = getSensorAlertLevel(s);
            String tempColor = (level == 2) ? "#ff3b30" : ((level == 1) ? "#ff9500" : "#34c759");

            chunk = "<tr style='border-bottom:1px solid #f0f0f0;height:38px;'>";
            chunk += "<td style='white-space:nowrap;'><b>A" + String(s.slot) + "</b></td>";
            chunk += "<td><span style='color:" + tempColor + ";font-weight:bold;'>" + String(s.currentTemp, 1) + "</span></td>";
            chunk += "<td><input type='number' step='0.1' min='-30.0' max='30.0' name='offset_" + String(i) + "' value='" + String(offsetVal) + "' class='tin' style='width:46px;'></td>";
            chunk += "<td style='border-left:1px solid #e0e0e0;'><input type='number' step='0.5' min='-40.0' max='120.0' name='min1_" + String(i) + "' value='" + String(min1Val) + "' class='tin' style='width:42px;'></td>";
            chunk += "<td style='border-right:1px solid #e0e0e0;'><input type='number' step='0.5' min='-40.0' max='120.0' name='max1_" + String(i) + "' value='" + String(max1Val) + "' class='tin' style='width:42px;'></td>";
            chunk += "<td><input type='number' step='0.5' min='-40.0' max='120.0' name='min2_" + String(i) + "' value='" + String(min2Val) + "' class='tin' style='width:42px;'></td>";
            chunk += "<td><input type='number' step='0.5' min='-40.0' max='120.0' name='max2_" + String(i) + "' value='" + String(max2Val) + "' class='tin' style='width:42px;'></td>";
            chunk += "</tr>";
            httpServer.sendContent(chunk);
        }

        chunk = "</table></div>";
        chunk += "<button type='submit' class='btn' style='background:#ff9500;width:100%;margin-top:12px;padding:10px;font-size:14px;border:none;cursor:pointer;'>💾 保存探头偏差与双套温控阈值 (掉电保存)</button>";
        chunk += "<div style='font-size:11px;color:#666;margin-top:8px;line-height:1.6;'>";
        chunk += "💡 <b>3.2寸屏幕变色规则说明</b>：<br>";
        chunk += "• <b style='color:#34c759;'>正常 (绿色)</b>：温度在 <b>[阈值1下限 ~ 阈值1上限]</b> 范围内；<br>";
        chunk += "• <b style='color:#ff9500;'>预警 (橙色)</b>：温度超出阈值1范围，但未超出阈值2范围；<br>";
        chunk += "• <b style='color:#ff3b30;'>严重报警 (红色)</b>：温度超出阈值2范围 (低于阈值2下限 或 高于阈值2上限)；<br>";
        chunk += "• 参数与探头 64位 ROM 硬件芯片码永久绑定，掉电不丢失。";
        chunk += "</div></form></div>";
        httpServer.sendContent(chunk);

        // 4.5 发送传感器槽位编号排序卡片 (A1~A8 自由指定)
        chunk = "<div style='background:#f2fbf7;border:1.5px solid #34c759;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>";
        chunk += "<div style='font-size:14px;font-weight:bold;color:#1b873f;margin-bottom:8px;'>🔢 传感器槽位编号设置 (A1 ~ A8)</div>";
        chunk += "<form method='POST' action='/set-slots' onsubmit='return checkSlotDup();'>";
        chunk += "<div style='overflow-x:auto;-webkit-overflow-scrolling:touch;'>";
        chunk += "<table style='width:100%;border-collapse:collapse;font-size:12px;text-align:center;'>";
        chunk += "<tr style='background:#e9f7ef;color:#333;font-weight:bold;height:28px;border-bottom:1px solid #ccebd8;'>";
        chunk += "<th>当前</th><th>总线</th><th>实时温度</th><th>ROM 后4位</th><th>目标编号</th></tr>";
        httpServer.sendContent(chunk);

        for (int i = 0; i < totalActiveSensors; i++) {
            SensorMetadata &s = activeSensors[i];
            String romFull = formatDeviceAddress(s.address);
            String romTail = romFull.length() >= 5 ? romFull.substring(romFull.length() - 5) : romFull;
            chunk = "<tr style='border-bottom:1px solid #e6f4ec;height:36px;'>";
            chunk += "<td><b>A" + String(s.slot) + "</b></td>";
            chunk += "<td>IO" + String(s.pin) + "</td>";
            chunk += "<td style='font-weight:bold;color:#007aff;'>" + String(s.currentTemp, 1) + " ℃</td>";
            chunk += "<td style='font-family:monospace;color:#666;'>" + romTail + "</td>";
            chunk += "<td><select name='slot_" + String(i) + "' class='tin' style='width:64px;font-weight:bold;'>";
            for (int opt = 1; opt <= 8; opt++) {
                chunk += "<option value='" + String(opt) + "'" + String(s.slot == opt ? " selected" : "") + ">A" + String(opt) + "</option>";
            }
            chunk += "</select></td></tr>";
            httpServer.sendContent(chunk);
        }

        chunk = "</table></div>";
        chunk += "<button type='submit' class='btn' style='background:#34c759;width:100%;margin-top:12px;padding:10px;font-size:14px;border:none;cursor:pointer;'>💾 保存编号排序并重启生效 (掉电保存)</button>";
        chunk += "<div style='font-size:11px;color:#555;margin-top:8px;line-height:1.5;'>";
        chunk += "💡 提示：用手捏住某个探头观察实时温度升高即可识别对应探头；每个编号不可重复，保存后设备将自动重启约 3 秒使屏幕、Web 与 HomeKit 完全同步。";
        chunk += "</div></form>";
        chunk += "<script>function checkSlotDup(){var sels=document.querySelectorAll('select[name^=\"slot_\"]');var seen={};for(var i=0;i<sels.length;i++){var v=sels[i].value;if(seen[v]){alert('存在重复的编号 A'+v+'，请为每个传感器选择不同的编号！');return false;}seen[v]=true;}return true;}</script>";
        chunk += "</div>";
        httpServer.sendContent(chunk);
    }

    // 5. 发送采集周期与上报周期分别设置卡片
    chunk = "<div style='background:#f0f8ff;border:1.5px solid #007aff;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>";
    chunk += "<div style='font-size:14px;font-weight:bold;color:#007aff;margin-bottom:8px;'>⏱️ 采集与上报周期分别设置</div>";
    chunk += "<form method='POST' action='/set-interval'>";
    chunk += "<div style='display:flex;justify-content:space-between;align-items:center;margin:10px 0;'>";
    chunk += "<div><div style='font-size:13px;font-weight:bold;color:#333;'>1. 探头采集周期 (屏幕刷新):</div>";
    chunk += "<div style='font-size:11px;color:#888;'>DS18B20 测温转换与 3.2寸屏刷新周期</div></div>";
    chunk += "<div><input type='number' name='sample_interval' min='1000' max='60000' step='500' value='" + String(tempSampleIntervalMs) + "' class='tin' style='width:80px;font-weight:bold;font-size:14px;'>";
    chunk += "<span style='font-size:13px;color:#666;'> ms</span></div>";
    chunk += "</div>";
    chunk += "<div style='display:flex;justify-content:space-between;align-items:center;margin:12px 0 10px 0;'>";
    chunk += "<div><div style='font-size:13px;font-weight:bold;color:#333;'>2. HomeKit 上报周期 (App 同步):</div>";
    chunk += "<div style='font-size:11px;color:#888;'>向苹果【家庭】App 及 Siri 推送通知周期</div></div>";
    chunk += "<div><input type='number' name='report_interval' min='1000' max='60000' step='500' value='" + String(tempReportIntervalMs) + "' class='tin' style='width:80px;font-weight:bold;font-size:14px;'>";
    chunk += "<span style='font-size:13px;color:#666;'> ms</span></div>";
    chunk += "</div>";
    chunk += "<button type='submit' class='btn' style='background:#007aff;width:100%;margin-top:8px;padding:10px;font-size:14px;border:none;cursor:pointer;'>💾 保存双周期设置并即刻生效 (掉电保存)</button>";
    chunk += "<div style='font-size:11px;color:#555;margin-top:10px;line-height:1.6;background:#e8f2fc;padding:8px;border-radius:6px;'>";
    chunk += "<b>📌 限制条件与设置建议：</b><br>";
    chunk += "• <b>下限限制</b>：两者均不得低于 <b>1000 ms (1秒)</b>。低于1秒会导致 DS18B20 芯片自发热，测温严重失准！<br>";
    chunk += "• <b>上限限制</b>：两者均不得超过 <b>60000 ms (60秒)</b>。<br>";
    chunk += "• <b>匹配建议</b>：建议 <b>上报周期 ≥ 采集周期</b>（例如采集设 3000ms，上报设 5000ms）。采集保证本地屏幕灵敏更新，上报避免向 HomeKit 重复广播相同读数。";
    chunk += "</div></form></div>";
    httpServer.sendContent(chunk);

    // 6. 发送 3.2寸大屏显示设置卡片 (显示方向自适应 & 色彩主题亮度)
    chunk = "<div style='background:#f6f5ff;border:1.5px solid #5856d6;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>";
    chunk += "<div style='font-size:14px;font-weight:bold;color:#5856d6;margin-bottom:8px;'>📺 3.2寸大屏显示设置 (方向 & 亮度主题)</div>";
    chunk += "<div style='font-size:12px;color:#555;margin-bottom:6px;'>当前方向：<b>" + String(getRotationName(screenRotation)) + "</b></div>";
    chunk += "<form method='POST' action='/set-rotation' style='display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-bottom:12px;'>";
    chunk += "<button type='submit' name='rotation' value='1' class='btn' style='margin:0;padding:8px 4px;font-size:12px;border:none;cursor:pointer;background:" + String(screenRotation == 1 ? "#5856d6" : "#a5a4e8") + ";'>↔️ 横向 - 正向</button>";
    chunk += "<button type='submit' name='rotation' value='3' class='btn' style='margin:0;padding:8px 4px;font-size:12px;border:none;cursor:pointer;background:" + String(screenRotation == 3 ? "#5856d6" : "#a5a4e8") + ";'>🔄 横向 - 反向180°</button>";
    chunk += "<button type='submit' name='rotation' value='0' class='btn' style='margin:0;padding:8px 4px;font-size:12px;border:none;cursor:pointer;background:" + String(screenRotation == 0 ? "#5856d6" : "#a5a4e8") + ";'>↕️ 纵向 - 正向</button>";
    chunk += "<button type='submit' name='rotation' value='2' class='btn' style='margin:0;padding:8px 4px;font-size:12px;border:none;cursor:pointer;background:" + String(screenRotation == 2 ? "#5856d6" : "#a5a4e8") + ";'>🔁 纵向 - 反向180°</button>";
    chunk += "</form>";
    chunk += "<div style='font-size:12px;color:#555;margin-bottom:6px;padding-top:10px;border-top:1px dashed #d8d6f5;'>当前主题：<b>" + String(screenTheme == 0 ? "☀️ 明亮白昼模式 (白底全透 · 更亮)" : "🌙 荧光深色模式 (黑底提亮)") + "</b></div>";
    chunk += "<form method='POST' action='/set-theme' style='display:flex;gap:8px;'>";
    chunk += "<button type='submit' name='theme' value='0' class='btn' style='flex:1;margin:0;padding:8px 4px;font-size:12px;border:none;cursor:pointer;background:" + String(screenTheme == 0 ? "#5856d6" : "#a5a4e8") + ";'>☀️ 明亮白底 (最亮)</button>";
    chunk += "<button type='submit' name='theme' value='1' class='btn' style='flex:1;margin:0;padding:8px 4px;font-size:12px;border:none;cursor:pointer;background:" + String(screenTheme == 1 ? "#5856d6" : "#a5a4e8") + ";'>🌙 荧光深色 (提亮)</button>";
    chunk += "</form></div>";
    httpServer.sendContent(chunk);

    // 7. 发送底部升级与配网按钮，并结束分块传输
    chunk = "<hr style='border:0;border-top:1px solid #eee;margin:15px 0;'>";
    chunk += "<a class='btn btn-ota' href='/update'>🚀 局域网 WebOTA 升级固件</a>";
    chunk += "<a class='btn btn-reset' href='/reset' onclick='return confirm(\"确认要清除网络与配对配置并重新配网吗？\");'>🔄 重新配网</a>";
    chunk += "</div></body></html>";
    httpServer.sendContent(chunk);
    httpServer.sendContent(""); // 结束分块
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

// 接收并保存探头参数 (偏差补偿与两套温控上下限阈值)
void handleCalibrate() {
    if (httpServer.method() != HTTP_POST) {
        httpServer.send(405, "text/plain", "Method Not Allowed");
        return;
    }

    for (int i = 0; i < totalActiveSensors; i++) {
        String pOffset = "offset_" + String(i);
        String pMin1 = "min1_" + String(i);
        String pMax1 = "max1_" + String(i);
        String pMin2 = "min2_" + String(i);
        String pMax2 = "max2_" + String(i);

        if (httpServer.hasArg(pOffset)) {
            float val = httpServer.arg(pOffset).toFloat();
            if (val >= -30.0 && val <= 30.0) {
                activeSensors[i].offset = val;
            }
        }
        if (httpServer.hasArg(pMin1)) {
            float val = httpServer.arg(pMin1).toFloat();
            if (val >= -50.0 && val <= 125.0) {
                activeSensors[i].min1 = val;
            }
        }
        if (httpServer.hasArg(pMax1)) {
            float val = httpServer.arg(pMax1).toFloat();
            if (val >= -50.0 && val <= 125.0) {
                activeSensors[i].max1 = val;
            }
        }
        if (httpServer.hasArg(pMin2)) {
            float val = httpServer.arg(pMin2).toFloat();
            if (val >= -50.0 && val <= 125.0) {
                activeSensors[i].min2 = val;
            }
        }
        if (httpServer.hasArg(pMax2)) {
            float val = httpServer.arg(pMax2).toFloat();
            if (val >= -50.0 && val <= 125.0) {
                activeSensors[i].max2 = val;
            }
        }
        Serial.printf("[Config] 探头 %d (%s) 设定 -> 偏差: %+.1f ℃, 阈值1: [%.1f ~ %.1f ℃], 阈值2: [%.1f ~ %.1f ℃]\n",
                      i + 1, activeSensors[i].name, activeSensors[i].offset, activeSensors[i].min1, activeSensors[i].max1, activeSensors[i].min2, activeSensors[i].max2);
    }

    // 永久写入 LittleFS Flash 文件系统
    saveSensorOffsets();

    // 立即刷新一次温度与界面 (重新计算颜色并刷屏)
    readAndNotifyTemperatures();

    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>保存成功</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='2;url=/'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:30px;text-align:center;}";
    html += ".card{background:white;max-width:420px;margin:20px auto;padding:25px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h2{color:#34c759;margin-bottom:10px;}</style></head><body>";
    html += "<div class='card'><h2>✅ 探头参数配置已成功保存！</h2>";
    html += "<p>偏差补偿与双套温控报警阈值已永久存入 Flash，3.2寸大屏显示颜色与 HomeKit 已即刻同步更新。</p>";
    html += "<p style='color:#888;font-size:13px;'>2 秒后自动返回首页...</p>";
    html += "<a href='/' style='display:inline-block;padding:8px 16px;background:#007aff;color:white;text-decoration:none;border-radius:6px;'>立即返回</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);
}

// 接收并保存传感器槽位编号 (A1~A8)，校验无重复后写入 Flash 并自动重启生效
void handleSetSlots() {
    if (httpServer.method() != HTTP_POST) {
        httpServer.send(405, "text/plain", "Method Not Allowed");
        return;
    }

    uint8_t newSlots[8] = {0};
    bool used[9] = {false};
    for (int i = 0; i < totalActiveSensors; i++) {
        String argName = "slot_" + String(i);
        if (!httpServer.hasArg(argName)) {
            httpServer.send(200, "text/html", "<h3>⚠️ 参数缺失，请返回重试！</h3><a href='/'>返回</a>");
            return;
        }
        int val = httpServer.arg(argName).toInt();
        if (val < 1 || val > 8 || used[val]) {
            httpServer.send(200, "text/html", "<h3>⚠️ 编号无效或存在重复（A1~A8 不可重复），请返回重新选择！</h3><a href='/'>返回</a>");
            return;
        }
        used[val] = true;
        newSlots[i] = (uint8_t)val;
    }

    for (int i = 0; i < totalActiveSensors; i++) {
        activeSensors[i].slot = newSlots[i];
    }
    saveSensorSlots();

    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>编号已保存</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='4;url=/'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:30px;text-align:center;}";
    html += ".card{background:white;max-width:420px;margin:20px auto;padding:25px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h2{color:#34c759;margin-bottom:10px;}</style></head><body>";
    html += "<div class='card'><h2>✅ 传感器编号已保存！</h2>";
    html += "<p>配置已绑定至 64 位 ROM 并写入 Flash，设备正在自动重启以同步 3.2寸屏幕、Web 后台与 HomeKit 服务...</p>";
    html += "<p style='color:#888;font-size:13px;'>约 4 秒后将自动返回首页</p>";
    html += "<a href='/' style='display:inline-block;padding:8px 16px;background:#007aff;color:white;text-decoration:none;border-radius:6px;'>立即返回</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);
    delay(400);
    ESP.restart();
}

// 接收并切换 3.2寸屏幕显示主题
void handleSetTheme() {
    if (httpServer.method() != HTTP_POST) {
        httpServer.send(405, "text/plain", "Method Not Allowed");
        return;
    }

    if (httpServer.hasArg("theme")) {
        int val = httpServer.arg("theme").toInt();
        if (val == 0 || val == 1) {
            screenTheme = val;
            saveGlobalConfig();
            drawScreenLayout();
            refreshAllScreenSlots();
            Serial.printf("[Theme] Web 端已切换屏幕主题为: %s\n", screenTheme == 0 ? "☀️ 明亮白底" : "🌙 荧光深色");
        }
    }

    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>主题切换成功</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='1;url=/'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:30px;text-align:center;}";
    html += ".card{background:white;max-width:420px;margin:20px auto;padding:25px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h2{color:#5856d6;margin-bottom:10px;}</style></head><body>";
    html += "<div class='card'><h2>🎨 屏幕主题已即时切换！</h2>";
    html += "<p>当前已启用：<b>" + String(screenTheme == 0 ? "☀️ 明亮白昼模式 (白底高透)" : "🌙 荧光深色模式 (黑底提亮)") + "</b></p>";
    html += "<p style='color:#888;font-size:13px;'>配置已存入 Flash，1 秒后自动返回首页...</p>";
    html += "<a href='/' style='display:inline-block;padding:8px 16px;background:#5856d6;color:white;text-decoration:none;border-radius:6px;'>立即返回</a>";
    html += "</div></body></html>";
    httpServer.send(200, "text/html", html);
}

// 接收并切换 3.2寸屏幕显示方向 (自动适配横屏/竖屏 UI 布局)
void handleSetRotation() {
    if (httpServer.method() != HTTP_POST) {
        httpServer.send(405, "text/plain", "Method Not Allowed");
        return;
    }

    if (httpServer.hasArg("rotation")) {
        int val = httpServer.arg("rotation").toInt();
        if (val >= 0 && val <= 3) {
            screenRotation = val;
            saveGlobalConfig();
            applyScreenRotation();
            drawScreenLayout();
            refreshAllScreenSlots();
            Serial.printf("[Rotation] Web 端已切换屏幕方向为: %s\n", getRotationName(screenRotation));
        }
    }

    String html = "<!DOCTYPE html><html><head><meta charset='utf-8'><title>方向切换成功</title>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<meta http-equiv='refresh' content='1;url=/'>";
    html += "<style>body{font-family:Arial,sans-serif;background:#f0f2f5;padding:30px;text-align:center;}";
    html += ".card{background:white;max-width:420px;margin:20px auto;padding:25px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);}";
    html += "h2{color:#5856d6;margin-bottom:10px;}</style></head><body>";
    html += "<div class='card'><h2>📺 屏幕显示方向已更新！</h2>";
    html += "<p>当前方向：<b>" + String(getRotationName(screenRotation)) + "</b><br>UI 布局与字体大小已自动适配调整。</p>";
    html += "<p style='color:#888;font-size:13px;'>配置已存入 Flash，1 秒后自动返回首页...</p>";
    html += "<a href='/' style='display:inline-block;padding:8px 16px;background:#5856d6;color:white;text-decoration:none;border-radius:6px;'>立即返回</a>";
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

    // 提前加载全局配置 (包含屏幕色彩主题与周期设置)
    loadGlobalConfig();
    ScreenPalette initPal = getScreenPalette();

    // 1. 初始化 3.2寸 ST7789 屏幕并应用持久化的方向与亮度主题
    Serial.println("[ST7789] 正在初始化屏幕 (3.2寸 240x320, CS: GPIO0/D3)...");
    tft.init(240, 320);
    official_tft_init();
    applyScreenRotation();
    safeFillScreen(initPal.bg);
    tft.setTextWrap(false);
    
    // 开机显示初始提示 (根据当前横/竖屏自适应居中)
    tft.setTextColor((screenTheme == 0) ? COLOR_BLACK : COLOR_WHITE, initPal.bg);
    tft.setTextSize(2);
    tft.setCursor((tft.width() - 18 * 12) / 2, tft.height() / 2 - 8);
    tft.print("System Starting...");

    // 2. 扫描 DS18B20 传感器并加载历史校准配置
    scanAndRegisterSensors();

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
    httpServer.on("/set-slots", handleSetSlots);
    httpServer.on("/set-interval", handleSetInterval);
    httpServer.on("/set-theme", handleSetTheme);
    httpServer.on("/set-rotation", handleSetRotation);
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
