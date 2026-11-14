import os
import sys
import subprocess

PYTHON_PATH = r"D:\softwarre\miniconda3\python.exe"
FIRMWARE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".pio", "build", "esp12e", "firmware.bin"))

cmd = [
    PYTHON_PATH,
    "-m", "esptool",
    "--port", "COM4",
    "--baud", "115200",
    "--before", "no_reset",
    "--after", "no_reset",
    "--no-stub",
    "write-flash",
    "-fm", "dout",
    "-fs", "4MB",
    "-ff", "40m",
    "0x0", FIRMWARE
]

print("Executing:", " ".join(cmd))
res = subprocess.run(cmd)
sys.exit(res.returncode)

