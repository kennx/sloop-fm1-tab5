#!/usr/bin/env python3
"""Task 2 device helper: raw console lines + screenshots + pixel probes (read-only toward the FM-1)."""
import subprocess
import sys
import time

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
OUT = sys.argv[2] if len(sys.argv) > 2 else "firmware/build/verify"
ser = serial.Serial(PORT, 115200, timeout=0.05)


def cmd(line, settle=0.35):
    ser.reset_input_buffer()
    ser.write((line + "\n").encode())
    ser.flush()
    buf = b""
    quiet = 0.0
    t0 = time.monotonic()
    while time.monotonic() - t0 < 6.0:
        chunk = ser.read(4096)
        if chunk:
            buf += chunk
            quiet = 0.0
        else:
            quiet += 0.05
            if quiet >= settle:
                break
    text = buf.decode("utf-8", "replace")
    print(f"$ {line}\n{text}", end="")
    return text


def shot(name):
    path = f"{OUT}/{name}.png"
    r = subprocess.run(["python3", "scripts/screenshot.py", PORT, path], capture_output=True, text=True)
    print(f"[shot] {name} rc={r.returncode} {r.stdout.strip()[-120:]} {r.stderr.strip()[-200:]}")
    return path


def probe(path, *pts):
    from PIL import Image
    im = Image.open(path).convert("RGB")
    for p in pts:
        x, y = p[0], p[1]
        print(f"[probe] {name_of(path)} ({x},{y}) = {im.getpixel((x, y))}" + (f"  # {p[2]}" if len(p) > 2 else ""))


def name_of(path):
    return path.rsplit("/", 1)[-1]


def mem_lines(text, *keys):
    for ln in text.splitlines():
        if any(k in ln for k in keys):
            print("   " + ln.strip())


if __name__ == "__main__":
    for line in sys.argv[3:]:
        if line.startswith("@shot:"):
            shot(line[6:])
        elif line.startswith("@sleep:"):
            time.sleep(float(line[7:]))
        else:
            cmd(line)
