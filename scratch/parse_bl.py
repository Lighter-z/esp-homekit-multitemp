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
        
        near = [it for it in items if 550 <= it[0] <= 650 and 1050 <= it[1] <= 1200]
        for y, x, text in sorted(near, key=lambda item: (-item[0], item[1])):
            print(f"y={y:.1f}, x={x:.1f} -> {text}")
