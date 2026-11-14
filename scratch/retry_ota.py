import time
import requests
import os

ip = "192.168.123.221"
url = f"http://{ip}/update"
firmware_path = os.path.abspath(".pio/build/esp12e/firmware.bin")

print(f"Waiting for {url} to become ready...")
for attempt in range(120):
    try:
        with open(firmware_path, "rb") as f:
            files = {"firmware": ("firmware.bin", f, "application/octet-stream")}
            resp = requests.post(url, files=files, timeout=4)
            if resp.status_code == 200:
                print(f"[SUCCESS] Uploaded at attempt {attempt}!")
                print(resp.text[:200])
                break
    except Exception as e:
        if attempt % 10 == 0:
            print(f"Attempt {attempt}: {e}")
        time.sleep(0.3)

