import sys
import os
import requests

def upload_firmware(ip):
    firmware_path = os.path.join(os.path.dirname(__file__), "..", ".pio", "build", "esp12e", "firmware.bin")
    firmware_path = os.path.abspath(firmware_path)
    if not os.path.exists(firmware_path):
        print(f"[ERROR] 未找到固件文件: {firmware_path}")
        return False
    
    url = f"http://{ip}/update"
    print(f"[OTA] 正在通过 WebOTA 上传固件至: {url}")
    print(f"[OTA] 固件文件: {firmware_path} ({os.path.getsize(firmware_path)} bytes)")

    try:
        with open(firmware_path, "rb") as f:
            files = {"firmware": ("firmware.bin", f, "application/octet-stream")}
            resp = requests.post(url, files=files, timeout=30)
            if resp.status_code == 200:
                print("[SUCCESS] 固件推送成功！ESP-12F 设备正在重启...")
                print(resp.text[:200])
                return True
            else:
                print(f"[WARNING] 服务器返回状态码: {resp.status_code}")
                print(resp.text[:200])
                return False
    except Exception as e:
        print(f"[ERROR] 上传失败: {e}")
        return False

if __name__ == "__main__":
    if len(sys.argv) > 1:
        target_ip = sys.argv[1]
        upload_firmware(target_ip)
    else:
        print("用法: python scratch/ota_upload.py <设备IP>")
