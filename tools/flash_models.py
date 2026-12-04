"""Write ESP-SR's speech models into the robot's "model" partition. Once.

    pip install esptool
    python tools/flash_models.py               # finds the port itself
    python tools/flash_models.py --port COM5   # or say which
    python tools/flash_models.py --16mb        # for an N16R8 board

The models (the English command recogniser, plus the "Hi ESP" wake word as a
backup) come prebuilt with Arduino-ESP32 as srmodels.bin. PlatformIO downloads
it with the framework the first time you build; this finds it and flashes it.
The firmware cannot hear anything until this has been done.
"""
import argparse
import glob
import os
import subprocess
import sys

OFFSET = {False: 0x420000, True: 0xC10000}     # partitions_8MB.csv / _16MB.csv


def find():
    roots = [os.path.expanduser("~/.platformio/packages")]
    pats = ["framework-arduinoespressif32-libs/esp32s3/esp_sr/srmodels.bin",
            "framework-arduinoespressif32*/tools/esp32-arduino-libs/esp32s3/esp_sr/srmodels.bin",
            "framework-arduinoespressif32*/**/esp32s3/**/srmodels.bin"]
    for r in roots:
        for p in pats:
            hits = glob.glob(os.path.join(r, p), recursive=True)
            if hits:
                return hits[0]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--16mb", dest="big", action="store_true")
    ap.add_argument("--file", help="srmodels.bin, if it is not found automatically")
    a = ap.parse_args()
    path = a.file or find()
    if not path:
        sys.exit("srmodels.bin not found. Build the firmware once (pio run) so PlatformIO "
                 "downloads the framework, or pass --file.")
    size = os.path.getsize(path)
    if size > 0x3E0000:
        sys.exit("%s is %d bytes, bigger than the model partition" % (path, size))
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32s3"]
    if a.port:
        cmd += ["--port", a.port]
    cmd += ["write_flash", hex(OFFSET[a.big]), path]
    print("flashing %s (%d KB) to %s" % (path, size // 1024, hex(OFFSET[a.big])))
    subprocess.run(cmd, check=True)


if __name__ == "__main__":
    main()
