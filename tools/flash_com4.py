import sys
import os
import time
import subprocess

PYTHON_PATH = r"C:\Users\666\AppData\Roaming\uv\envs\default\Scripts\python.exe"
ESPTOOL_PATH = r"C:\Users\666\.platformio\packages\tool-esptoolpy\esptool.py"
FIRMWARE_BIN = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".pio", "build", "esp12e", "firmware.bin"))
COM_PORT = "COM4"

print("=" * 65)
print("🚀 ESP8266 COM4 串口自动下载监听工具")
print(f"[*] 目标端口: {COM_PORT}")
print(f"[*] 固件文件: {FIRMWARE_BIN} ({os.path.getsize(FIRMWARE_BIN)} 字节)")
print("=" * 65)
print("👉 【操作提示】：请先按住板子上的 FLASH 键(GPIO0)，然后点按一下 RST 键，")
print("   然后再松开 FLASH 键，芯片即可进入下载模式。正在持续等待握手...\n")

for attempt in range(1, 31):
    print(f"[{attempt:02d}/30] 正在尝试连接 {COM_PORT}...", end="", flush=True)
    cmd = [
        PYTHON_PATH,
        ESPTOOL_PATH,
        "--chip", "esp8266",
        "--port", COM_PORT,
        "--baud", "460800",
        "--before", "default_reset",
        "--after", "hard_reset",
        "write_flash",
        "0x0", FIRMWARE_BIN
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode == 0:
        print("\n\n" + "=" * 65)
        print("🎉🎉🎉 恭喜！固件已成功通过 COM4 烧录到 ESP-12F！")
        print("=" * 65)
        print(res.stdout)
        sys.exit(0)
    else:
        # 如果是常见的连接超时，继续提示
        if "Timed out" in res.stderr or "Timed out" in res.stdout or "Invalid head" in res.stderr:
            print(" ❌ 未检测到下载模式 (等待握手)")
        else:
            err = (res.stderr.strip() or res.stdout.strip())[-150:]
            print(f" ❌ {err}")
    time.sleep(1.2)

print("\n[-] 尝试次数已用尽，未检测到 ESP8266 进入下载模式。")
print("请检查：1. USB数据线与杜邦线接线（TX->RX, RX->TX, GND相连）；2. 是否成功按住FLASH点按RST。")
sys.exit(1)
