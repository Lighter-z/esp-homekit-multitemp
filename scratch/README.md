# Scratch 辅助开发与调试工具集说明文档

本目录（`homekit_esp/scratch/`）存放了本项目在开发、调试、3.2寸彩色大屏驱动逆向、串口固件烧录以及局域网 WebOTA 升级过程中编写的各类自动化脚本与工具。这些脚本独立于 ESP8266 固件核心代码，不参与最终固件的编译。

---

## 一、局域网 WebOTA 升级工具

| 脚本文件 | 用途说明 | 使用示例 |
| :--- | :--- | :--- |
| **`ota_upload.py`** | **【核心日常工具】** 一键将编译好的固件通过 HTTP POST 推送到目标 ESP8266 的 `/update` 接口，并自动触发设备重启生效。 | `python scratch/ota_upload.py 192.168.123.36` |
| **`retry_ota.py`** | 带超时保护与自动重试机制的 WebOTA 推送脚本，适合网络信号较弱时使用。 | `python scratch/retry_ota.py 192.168.123.36` |
| **`loop_upload.py`** | 轮询等待设备上线（Ping/HTTP 探测），一旦发现设备在局域网内就绪立即推送固件。 | `python scratch/loop_upload.py 192.168.123.36` |

---

## 二、串口有线烧录与监控工具

用于新芯片初次烧录或固件严重损坏导致 WiFi/OTA 无法连线时的有线刷机与串口调试：

| 脚本文件 | 用途说明 | 使用场景 / 命令示例 |
| :--- | :--- | :--- |
| **`auto_flash.py`** | 自动调用 `esptool.exe` 向指定 COM 口（默认 COM4）烧录固件，并在烧录完成后自动打开串口监听。 | `python scratch/auto_flash.py` |
| **`watch_and_flash.py`** | 连续多轮重试等待 ESP8266 进入下载模式。提示用户按住 `FLASH` 键并点按 `RST` 键，检测到握手成功立刻烧录。 | `python scratch/watch_and_flash.py` |
| **`flash_no_reset.py`** | 使用 `--before no_reset --after no_reset` 参数直刷 Flash，适用于部分串口转接板硬件 DTR/RTS 连线冲突的情况。 | `python scratch/flash_no_reset.py` |
| **`read_serial.ps1`** | 基于 PowerShell 的轻量级串口日志接收器（波特率 115200），方便无需额外串口助手直接在终端观察开机输出。 | `powershell -File scratch/read_serial.ps1` |

---

## 三、3.2寸 ST7789 屏幕初始化逆向与排查工具

本项目使用的 3.2 寸 TFT-T032-C40-11-ALL-ST7789T3 屏幕属于定制时序屏，前期在调试黑屏、背光与花屏问题时，利用以下脚本深度分析了厂家提供的原厂资料（Keil C51/STM32 源码与原理图）：

| 脚本文件 | 用途说明 |
| :--- | :--- |
| **`dump_official_init.py`** | 从厂家官方 C51 示例工程中精准截取提取 `TFT_Init()` 原生初始化命令与数据序列。 |
| **`compare_ino.py`** | 比对标准开源 Adafruit ST7789 库与原厂工程在命令集（如 0x36 扫描方向、0x3A 颜色格式、0xB2 门控极性等）上的差异。 |
| **`parse_cmd.py`** | 自动提取和格式化显示屏驱动源码中的 16 进制控制指令集。 |
| **`parse_init.py`** | 解析官方初始化序列中的每条指令时延（delayMicroseconds/delay）与发送次序。 |
| **`parse_h1.py`** | 提取分析厂家工程头文件中的 GPIO 映射与控制时序宏定义。 |
| **`find_q1.py`** | 检索原厂原理图与工程中关于三极管 Q1（背光驱动）的电路连接信息。 |
| **`parse_q1.py`** | 解析背光驱动三极管基极在不同单片机工程中的控制极性与驱动脚。 |
| **`parse_bl.py`** | 专门分析背光控制引脚（BL / LED 控制脚）的高低电平使能状态。 |
| **`inspect_schematic.py`** | 扫描电路图设计文档中的引脚复用与总线接线方式。 |
| **`search_datasheet.py`** | 检索并比对 ST7789 驱动芯片与屏幕玻璃原厂规格书中的电气参数。 |

---

## 四、常用开发与升级流程

1. **编译固件**：
   ```bash
   pio run
   ```
2. **局域网无线升级（推荐）**：
   ```bash
   python scratch/ota_upload.py 192.168.123.36
   ```
3. **有线串口重新刷机（按住 FLASH 键并点按 RST）**：
   ```bash
   python scratch/watch_and_flash.py
   ```
