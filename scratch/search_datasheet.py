import os
import zlib
import re

dir_path = "显示屏资料"
pdf_path = None
for f in os.listdir(dir_path):
    if f.endswith(".pdf") and "ST7789" in f:
        pdf_path = os.path.join(dir_path, f)
        break

with open(pdf_path, "rb") as fp:
    data = fp.read()

streams = re.findall(rb'stream[\r\n]+(.*?)[\r\n]+endstream', data, re.DOTALL)
for idx, s in enumerate(streams):
    try:
        decomp = zlib.decompress(s)
        if b'4-line serial interface' in decomp.lower() or b'4-line serial' in decomp.lower():
            txt = re.sub(rb'[^a-zA-Z0-9\s\.,\-_/:\(\)]', b' ', decomp).decode('latin1')
            print(f"--- Stream {idx} ---")
            print(txt[:1000])
    except:
        pass
