import sys
import os
import time
import subprocess

COM_PORT = "COM4"
FIRMWARE_BIN = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".pio", "build", "esp12e", "firmware.bin"))
PYTHON_PATH = r"D:\softwarre\miniconda3\python.exe"

print("=" * 60)
print(f"[*] 循环监听并烧录 COM4 (持续 3 分钟)...")
print(f"[*] 固件: {FIRMWARE_BIN}")
print("=" * 60)

start = time.time()
attempt = 0

while time.time() - start < 180:
    attempt += 1
    cmd = [
        PYTHON_PATH,
        "-m", "esptool",
        "--chip", "esp8266",
        "--port", COM_PORT,
        "--baud", "115200",
        "--before", "default_reset",
        "--after", "hard_reset",
        "write_flash",
        "0x0", FIRMWARE_BIN
    ]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode == 0:
        print("\n" + "=" * 60)
        print("🎉🎉🎉 烧录成功！新芯片固件已完整写入！")
        print("=" * 60)
        print(p.stdout)
        sys.exit(0)
    else:
        # 每隔 3 秒打印一次心跳
        if attempt % 3 == 0:
            print(f"[{int(time.time() - start)}s] 仍在持续等待芯片响应... (若未连接请对调 TX/RX 或将 GPIO0 接地按 RST)")
    time.sleep(1)

print("\n[-] 监听已达 3 分钟超时。")
sys.exit(1)

