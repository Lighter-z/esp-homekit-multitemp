import os

for root, dirs, files in os.walk("显示屏资料"):
    for f in files:
        if f.endswith(".ino"):
            path = os.path.join(root, f)
            with open(path, "r", encoding="gbk", errors="ignore") as fp:
                text = fp.read()
            idx = text.find("TFT_Init(void)")
            print("=== TFT_Init in ino ===")
            print(text[idx:idx+2500])

