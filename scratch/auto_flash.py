import sys
import os
import time
import subprocess
import serial

sys.stdout.reconfigure(encoding='utf-8')

COM_PORT = "COM4"
BAUD_RATE = 115200
ESPTOOL_PATH = r"D:\softwarre\miniconda3\Scripts\esptool.exe"
FIRMWARE_BIN = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".pio", "build", "esp12e", "firmware.bin"))

print("=" * 60)
print(f"[*] ESP8266 串口固件直刷监测工具")
print(f"[*] 目标串口: {COM_PORT}")
print(f"[*] 固件文件: {FIRMWARE_BIN} ({os.path.getsize(FIRMWARE_BIN)} bytes)")
print("=" * 60)

def try_esptool():
    print(f"\n[+] 正在尝试通过 esptool 向 {COM_PORT} 烧录固件...")
    cmd = [
        ESPTOOL_PATH,
        "--chip", "esp8266",
        "--port", COM_PORT,
        "--baud", "460800",
        "write_flash",
        "0x0", FIRMWARE_BIN
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode == 0:
        print("[SUCCESS] 🎉 串口固件烧录成功！")
        print(res.stdout)
        return True
    else:
        print(f"[-] 握手未响应:\n{res.stderr.strip() or res.stdout.strip()[:200]}")
        return False

# 先试一次 esptool
if try_esptool():
    sys.exit(0)

# 如果没响应，打开串口持续监听并指导
print(f"[!] 目前 ESP8266 尚未进入下载模式。正在监听 {COM_PORT} ...")
try:
    s = serial.Serial(COM_PORT, BAUD_RATE, timeout=0.5)
except Exception as e:
    print(f"[ERROR] 无法打开 {COM_PORT}: {e}")
    sys.exit(1)

start_time = time.time()
in_download_mode = False

while time.time() - start_time < 30:
    line = s.readline().decode('utf-8', errors='ignore').strip()
    if line:
        if "boot mode:(3,7)" in line:
            print(f"[提示] 检测到单片机重启，当前状态: boot mode:(3,7) -> 仍为运行模式！")
            print(f"      【关键操作】：请保持 GPIO0 短接到 GND，并按一下 RST 按钮（或拔插一次电源）！")
        elif "boot mode:(1," in line:
            print(f"[发现] 🎉 成功捕获到 boot mode:(1,x) -> 单片机已成功进入 UART 烧录模式！")
            in_download_mode = True
            break
        elif "ST7789" in line:
            print(f"[运行中] {line}")

s.close()

if in_download_mode:
    time.sleep(0.3)
    if try_esptool():
        sys.exit(0)
    else:
        print("[!] 烧录失败，请检查连接。")
else:
    print("\n[-] 监听超时，未检测到进入 boot mode:(1,x)。")
