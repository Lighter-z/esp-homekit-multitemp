import os

for root, dirs, files in os.walk("显示屏资料"):
    if "SPI" in root and "C51" in root:
        for f in files:
            if f.endswith(".c"):
                path = os.path.join(root, f)
                with open(path, "r", encoding="gbk", errors="ignore") as fp:
                    text = fp.read()
                idx = text.find("TFT_SEND_CMD")
                if idx != -1:
                    print("--- TFT_SEND_CMD & DATA ---")
                    print(text[idx-200:idx+800])

