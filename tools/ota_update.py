#!/usr/bin/env python3
"""ESP-12F (ESP8266) 局域网 WebOTA 远程升级脚本（零第三方依赖）。"""

import argparse
import http.client
import os
import sys
import time
import uuid
from urllib.parse import urlparse

DEFAULT_FIRMWARE = os.path.abspath(
    os.path.join(os.path.dirname(__file__), "..", ".pio", "build", "esp12e", "firmware.bin")
)


def normalize_host(raw_input: str) -> tuple[str, int]:
    """清洗用户输入的 IP / URL，返回 (host, port)。"""
    text = raw_input.strip()
    if not text:
        raise ValueError("设备 IP 不能为空")
    if "://" not in text:
        text = "http://" + text
    parsed = urlparse(text)
    host = parsed.hostname or ""
    if not host:
        raise ValueError(f"无法解析设备地址: {raw_input}")
    port = parsed.port or 80
    return host, port


def check_device_online(host: str, port: int, timeout: float = 3.0) -> bool:
    """升级前检查设备 Web 服务是否可达。"""
    conn = None
    try:
        conn = http.client.HTTPConnection(host, port, timeout=timeout)
        conn.request("GET", "/")
        resp = conn.getresponse()
        resp.read()
        return resp.status == 200
    except OSError:
        return False
    finally:
        if conn is not None:
            conn.close()


def upload_firmware_ota(host: str, port: int, firmware_path: str, timeout: float = 45.0) -> bool:
    """通过 multipart/form-data 向 ESP8266 /update 接口上传固件并显示进度。"""
    file_size = os.path.getsize(firmware_path)
    filename = os.path.basename(firmware_path)
    boundary = f"----WebKitFormBoundary{uuid.uuid4().hex[:16]}"

    header_part = (
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="firmware"; filename="{filename}"\r\n'
        f"Content-Type: application/octet-stream\r\n\r\n"
    ).encode("utf-8")
    footer_part = f"\r\n--{boundary}--\r\n".encode("utf-8")
    total_len = len(header_part) + file_size + len(footer_part)

    conn = http.client.HTTPConnection(host, port, timeout=timeout)
    try:
        conn.putrequest("POST", "/update")
        conn.putheader("Host", f"{host}:{port}" if port != 80 else host)
        conn.putheader("Content-Type", f"multipart/form-data; boundary={boundary}")
        conn.putheader("Content-Length", str(total_len))
        conn.putheader("Connection", "close")
        conn.endheaders()

        conn.send(header_part)

        sent = 0
        chunk_size = 16384
        with open(firmware_path, "rb") as fp:
            while True:
                chunk = fp.read(chunk_size)
                if not chunk:
                    break
                conn.send(chunk)
                sent += len(chunk)
                pct = int(sent * 100 / file_size) if file_size > 0 else 100
                bar_len = 25
                filled = int(bar_len * pct / 100)
                bar = "█" * filled + "░" * (bar_len - filled)
                print(f"\r[*] 上传进度: [{bar}] {pct:3d}% ({sent}/{file_size} 字节)", end="", flush=True)

        conn.send(footer_part)
        print()

        resp = conn.getresponse()
        body = resp.read().decode("utf-8", errors="replace").strip()
        if resp.status == 200:
            print(f"[SUCCESS] 🎉 固件推送成功！设备响应: {body}")
            return True
        print(f"[ERROR] 服务器返回异常状态码 {resp.status}: {body[:200]}")
        return False
    except OSError as exc:
        print(f"\n[ERROR] OTA 上传连接失败: {exc}")
        return False
    finally:
        conn.close()


def wait_for_reboot(host: str, port: int, max_wait_sec: int = 25) -> bool:
    """等待设备重启并恢复 Web 服务在线。"""
    print(f"[*] 正在等待设备 ({host}) 重启上线...", end="", flush=True)
    time.sleep(5)
    deadline = time.time() + max_wait_sec
    while time.time() < deadline:
        if check_device_online(host, port, timeout=2.0):
            print(" ✅ 设备已重新上线！")
            return True
        print(".", end="", flush=True)
        time.sleep(2)
    print("\n[!] 等待设备上线超时，请检查路由器/屏幕确认新 IP 或运行状态。")
    return False


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")

    parser = argparse.ArgumentParser(description="ESP-12F 局域网 WebOTA 远程升级工具")
    parser.add_argument("ip", nargs="?", help="目标设备 IP 地址（如 192.168.123.36）")
    parser.add_argument("--bin", dest="firmware", default=DEFAULT_FIRMWARE, help="自定义固件 .bin 路径")
    parser.add_argument("--no-wait", action="store_true", help="上传成功后不等待重启确认")
    args = parser.parse_args()

    firmware_path = os.path.abspath(args.firmware)
    if not os.path.isfile(firmware_path):
        print(f"[ERROR] 未找到固件文件: {firmware_path}")
        print("请先执行 pio run 编译生成 firmware.bin！")
        return 1

    raw_ip = args.ip
    if not raw_ip:
        try:
            raw_ip = input("请输入目标设备 IP 地址 (例如 192.168.123.36): ").strip()
        except (EOFError, KeyboardInterrupt):
            print("\n已取消操作。")
            return 1

    try:
        host, port = normalize_host(raw_ip)
    except ValueError as exc:
        print(f"[ERROR] {exc}")
        return 1

    print("=" * 65)
    print("🚀 ESP8266 局域网远程 WebOTA 升级工具")
    print(f"[*] 目标设备: http://{host}:{port}/update" if port != 80 else f"[*] 目标设备: http://{host}/update")
    print(f"[*] 固件文件: {firmware_path} ({os.path.getsize(firmware_path)} 字节)")
    print("=" * 65)

    if not check_device_online(host, port):
        print(f"[!] 警告：当前无法访问 http://{host}/ ，请确认设备与电脑在同一局域网内。")
        return 1

    print("[*] 设备在线，开始推送固件...")
    if not upload_firmware_ota(host, port, firmware_path):
        return 1

    if not args.no_wait:
        wait_for_reboot(host, port)
    return 0


if __name__ == "__main__":
    sys.exit(main())
