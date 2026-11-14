import os
import re

dir_path = "显示屏资料"
for f in os.listdir(dir_path):
    if f.endswith(".pdf") and "原理图" in f:
        path = os.path.join(dir_path, f)
        with open(path, "rb") as fp:
            data = fp.read()
        
        # 匹配所有 Td 或 Tm 定位后的文本
        # 形如: x y Td (text) Tj  或者 x y ... Tm (text) Tj
        matches = re.findall(rb'([0-9\.\-]+)\s+([0-9\.\-]+)\s+T[dm]\s*\(([^\(\)]*)\)\s*Tj', data)
        print("Matches count:", len(matches))
        items = []
        for m in matches:
            x = float(m[0])
            y = float(m[1])
            text = m[2].decode('latin1', errors='ignore')
            items.append((x, y, text))
        
        # 找 x 在 680~780, y 在 620~750
        print("=== Circuit around Q1 ===")
        for x, y, text in items:
            if 650 <= x <= 800 and 600 <= y <= 750:
                print(f"x={x:.1f}, y={y:.1f} -> {text}")
