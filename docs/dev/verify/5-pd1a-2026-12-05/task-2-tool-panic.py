#!/usr/bin/env python3
"""Capture the panic text of the SEQ-page drag reboot: raw serial reader (no input flush), then
UI step / UI transport / UI seq (LEN 64) / UI DRAG. Everything received goes to the transcript."""
import sys
import threading
import time

import serial

PORT = sys.argv[1]
OUT = sys.argv[2]
LEN64 = (sys.argv[3] if len(sys.argv) > 3 else "64")
ser = serial.Serial(PORT, 115200, timeout=0.02)
buf = bytearray()
stop = False


def reader():
    while not stop:
        chunk = ser.read(8192)
        if chunk:
            buf.extend(chunk)


t = threading.Thread(target=reader, daemon=True)
t.start()


def send(line, wait=0.4):
    global buf
    n0 = len(buf)
    ser.write((line + "\n").encode())
    ser.flush()
    time.sleep(wait)
    return bytes(buf[n0:]).decode("utf-8", "replace")


try:
    send("")
    time.sleep(0.5)
    print(send("SYNC MODE"), end="")
    print(send("STORE AUTO OFF"), end="")
    print(send("PARAM 29 " + LEN64), end="")
    print(send("UI step", 0.6), end="")
    print(send("UI transport", 0.6), end="")
    print(send("UI seq", 0.8), end="")
    print(send("UI MEM", 0.6), end="")
    print(send("UI DRAG 1100 420 260 420 12", 3.0), end="")
    time.sleep(6.0)
    text = bytes(buf).decode("utf-8", "replace")
    print("\n===== tail =====")
    idx = text.find("UI DRAG x1=")
    print(text[idx:idx + 6000] if idx >= 0 else text[-6000:])
finally:
    stop = True
    time.sleep(0.1)
    open(OUT, "wb").write(bytes(buf))
    ser.close()
