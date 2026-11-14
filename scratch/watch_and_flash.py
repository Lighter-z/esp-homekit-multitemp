import sys
import os
import time
import subprocess

COM_PORT = "COM4"
FIRMWARE_BIN = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".pio", "build", "esp12e", "firmware.bin"))
ESPTOOL_PATH = r"C:\Users\666\.platformio\packages\tool-esptoolpy\esptool.py"
PYTHON_PATH = r"D:\softwarre\miniconda3\python.exe"

print("=" * 60)
print(f"[*] 准备向 {COM_PORT} 自动烧录固件...")
print(f"[*] 固件路径: {FIRMWARE_BIN}")
print("=" * 60)

for attempt in range(1, 20):
    print(f"\n[尝试 {attempt}/20] 正在等待 ESP8266 握手 (请按住 FLASH 键并点按 RST)...")
    cmd = [
        PYTHON_PATH,
        ESPTOOL_PATH,
        "--chip", "esp8266",
        "--port", COM_PORT,
        "--baud", "115200",
        "--before", "default_reset",
        "--after", "hard_reset",
        "write_flash",
        "0x0", FIRMWARE_BIN
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode == 0:
        print("\n" + "=" * 60)
        print("🎉🎉🎉 恭喜！ESP8266 固件已成功通过 COM4 写入 Flash！")
        print("=" * 60)
        print(res.stdout)
        sys.exit(0)
    else:
        # 打印简短信息
        if "Timed out" in res.stderr or "Timed out" in res.stdout:
            print("[-] 等待超时 (未检测到下载模式)")
        else:
            print(f"[-] 响应: {res.stderr.strip()[:100]}")
    time.sleep(1)

print("\n[-] 尝试次数已用尽，请检查接线后重试。")
sys.exit(1)

