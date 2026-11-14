import os
import re

dir_path = "显示屏资料"
for f in os.listdir(dir_path):
    if f.endswith(".pdf") and "原理图" in f:
        path = os.path.join(dir_path, f)
        with open(path, "rb") as fp:
            data = fp.read()
        
        matches = re.findall(rb'([0-9\.\-]+)\s+([0-9\.\-]+)\s+([0-9\.\-]+)\s+([0-9\.\-]+)\s+([0-9\.\-]+)\s+([0-9\.\-]+)\s+Tm\s*\(([^\(\)]*)\)\s*Tj', data)
        items = []
        for m in matches:
            x = float(m[4])
            y = float(m[5])
            text = m[6].decode('latin1', errors='ignore')
            items.append((y, x, text))
        
        # 打印 y 在 700 到 850, x 在 900 到 1200 区域的文本
        print("=== Pin Header Area ===")
        header_items = [it for it in items if 700 <= it[0] <= 850 and 950 <= it[1] <= 1200]
        for y, x, text in sorted(header_items, key=lambda item: (item[1], -item[0])):
            print(f"x={x:.1f}, y={y:.1f} -> {text}")
