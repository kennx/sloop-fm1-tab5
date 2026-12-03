#!/usr/bin/env python3
"""DI-74 探针：TAP COLOR(GREEN) 后不起 SCR，看设备是否在 main 的 10s 唤醒时崩；
再在 GREEN 调色板下起一次 SCR（原始读，不静默——panic 文本可见）。原始字节逐行带时间戳写 transcript。"""
import re, sys, time
import serial

PORT = sys.argv[1]
OUT = sys.argv[2]
sys.path.insert(0, "/home/kenn/projects/sloop-fm1-tab5/scripts")
import screenshot as shot  # noqa: E402

log = open(OUT, "ab")
t0 = time.monotonic()
ser = serial.Serial(PORT, 115200, timeout=0.05)

def note(s):
    line = f"# [probe +{time.monotonic()-t0:7.3f}s] {s}\n"
    log.write(line.encode()); log.flush(); print(line, end="")

def drain(dur, tag=False):
    end = time.monotonic() + dur
    buf = bytearray(); last_data = time.monotonic(); flagged = False
    while time.monotonic() < end:
        d = ser.read(4096)
        now = time.monotonic()
        if d:
            if tag and now - last_data > 0.5:
                note(f"GAP {now-last_data:.2f}s before byte offset {len(buf)} (t=+{now-t0:.3f}s; SCR started +{scr_t:.3f}s)")
            if not flagged and (b"stack overflow" in bytes(buf[-64:]) + d or b"ESP-ROM" in bytes(buf[-64:]) + d):
                flagged = True
                note(f"panic/boot text at byte offset ~{len(buf)} t=+{now-t0:.3f}s (SCR started +{scr_t:.3f}s)")
            buf.extend(d); log.write(d); log.flush()
            last_data = now
    return bytes(buf)

def cmd(line, wait=0.4):
    ser.reset_input_buffer()
    ser.write((line + "\n").encode()); ser.flush()
    return drain(wait)

ser.close()
shot.reset_device(PORT, 115200, on_chunk=lambda d: (log.write(d), log.flush()))
ser = serial.Serial(PORT, 115200, timeout=0.05)
note("reset; waiting 30s")
drain(30.0)
note("baseline")
b = cmd("STATE SNAP", 0.6)
m = re.search(rb"set_dirty=(\d) set_nvs=(\d)", b)
note(f"STATE SNAP dirty/nvs={m.groups() if m else None}")
cmd("STORE AUTO OFF")
for c in ("AUD VOL 70",):
    cmd(c, 0.3)
cmd("UI system", 1.0)
note("TAP then poll STATE SNAP until dirty=0 (harness-like), SCR immediately")
b = cmd("TAP 423 126", 0.5)
note(f"TAP echo: {b[-200:]!r}")
twait = time.monotonic(); polls = 0
while True:
    b = cmd("STATE SNAP", 0.25); polls += 1
    m = re.search(rb"set_dirty=(\d) set_nvs=(\d)", b)
    if m and m.group(1) == b"0":
        break
    if time.monotonic() - twait > 10:
        break
note(f"dirty=0 after {time.monotonic()-twait:.2f}s / {polls} polls (nvs={m.group(2) if m else None})")
cmd("STORE SETTINGS INFO", 0.4)
note("now SCR on GREEN palette (raw read, NOT silent; 40s cap)")
scr_t = time.monotonic()
ser.write(b"SCR\n"); ser.flush()
b = drain(40.0, tag=True)
crash = b"stack overflow" in b or b"ESP-ROM" in b
note(f"SCR result: bytes={len(b)} got_ok={b'SCR OK' in b} crash_text={crash}")
m = re.search(rb"SCR (\d+) (\d+) rgb565 (\d+)", b)
if m:
    note(f"frame header {m.groups()}")
b = cmd("STATE SNAP", 0.6)
note(f"post-SCR STATE SNAP responsive={b'sloop>' in b}")
ser.close(); log.close()
