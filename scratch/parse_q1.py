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
        
        for y, x, text in items:
            if 'Q1' in text or '3R3' in text:
                print(f"Target found at y={y:.1f}, x={x:.1f}: {text}")
                # 打印其方圆 50 像素内的所有文本
                for y2, x2, t2 in items:
                    if abs(y2 - y) < 40 and abs(x2 - x) < 100:
                        print(f"   nearby: y={y2:.1f}, x={x2:.1f} -> {t2}")

