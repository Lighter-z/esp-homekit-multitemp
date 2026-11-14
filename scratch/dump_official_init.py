import os

dir_path = "显示屏资料"
c_file = None
for root, dirs, files in os.walk(dir_path):
    if "SPI" in root and "C51" in root:
        for f in files:
            if f.endswith(".c"):
                c_file = os.path.join(root, f)
                break

with open(c_file, "r", encoding="gbk", errors="ignore") as fp:
    text = fp.read()

idx1 = text.find("TFT_Init(void)")
idx2 = text.find("void display_char16_16")

print("=== OFFICIAL INIT CODE ===")
print(text[idx1:idx2])

