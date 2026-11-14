import os
import glob
import re

dir_path = "显示屏资料"
files = os.listdir(dir_path)
print("Files in 显示屏资料:", files)

pdf_file = None
for f in files:
    if f.endswith(".pdf") and "原理图" in f:
        pdf_file = os.path.join(dir_path, f)
        break

if pdf_file:
    print("Found schematic PDF:", pdf_file)
    with open(pdf_file, "rb") as fp:
        data = fp.read()
    
    # 查找所有文本对象
    # PDF 中文本一般在 BT ... ET 之间，文本在 (xxx) Tj 或 [ (xxx) ] TJ
    matches = re.findall(rb'\(([^\(\)]{1,100})\)\s*T[jm]', data)
    print("Extracted strings count:", len(matches))
    for m in matches:
        s = m.decode('latin1', errors='ignore')
        # 过滤一些明显的引脚名、芯片名等
        if any(k in s.upper() for k in ['BL', 'LED', 'VCC', 'GND', 'RES', 'RST', 'DC', 'SDA', 'SCL', 'SCK', 'CS', 'ST7789', 'Q1', 'R1', 'R2']):
            print("Pin/Part match:", s)
        elif len(s.strip()) > 1:
            print("Text:", s)

