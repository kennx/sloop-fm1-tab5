#!/usr/bin/env python3
"""DI-74 复现探针：只发 `AUD VOL 70`（不起 SCR、不轮询），原始读串口 15s，看 main 任务是否在下一次
10s 唤醒时以「stack overflow in task main」崩溃。退出码：0 = 未崩；1 = 捕获到 panic/重启文本。
用法：di74-probe.py PORT OUT_PREFIX
根因（2026-12-03）：console 任务首次执行浮点（AUD VOL → esp_codec_dev_set_out_vol → _get_vol_db）触发
IDF 惰性 FPU 换主，port 在**前一个 FPU 持有者 main** 的栈底切出 132B FPU 保存区并把 main TCB->pxStack
推进 132B；main 栈高水位恰为 132B（< 132 + 16B 金丝雀窗），推进后的 pxStack[0..3] 落在真实帧数据上
⇒ vTaskSwitchContext 的 taskCHECK_FOR_STACK_OVERFLOW 误报。"""
import re, sys, time
import serial

PORT, OUT = sys.argv[1], sys.argv[2]
sys.path.insert(0, "/home/kenn/projects/sloop-fm1-tab5/scripts")
import screenshot as shot  # noqa: E402

binf = open(OUT + ".bin", "wb"); txt = open(OUT + ".txt", "a"); t0 = time.monotonic()

def note(s):
    line = f"# [+{time.monotonic()-t0:7.3f}s] {s}"
    print(line, end=""); txt.write(line)

def drain(dur):
    end = time.monotonic() + dur; buf = bytearray()
    while time.monotonic() < end:
        d = ser.read(4096)
        if d: buf.extend(d); binf.write(d); binf.flush()
    return bytes(buf)

def cmd(line, wait=0.3):
    ser.reset_input_buffer(); ser.write((line + "\n").encode()); ser.flush(); return drain(wait)

crashed = False
try:
    shot.reset_device(PORT, 115200, on_chunk=lambda d: (binf.write(d), binf.flush()))
    ser = serial.Serial(PORT, 115200, timeout=0.05)
    note("reset; waiting 30s\n"); boot = drain(30.0)
    m = re.search(rb"App version:\s+(\S+)", open(OUT + ".bin", "rb").read())
    note(f"app version={m.group(1).decode() if m else None}\n")
    cmd("STORE AUTO OFF")
    cmd("AUD VOL 70", 0.3); note("sent AUD VOL 70; raw capture 15s (no SCR)\n")
    b = drain(15.0)
    crashed = b"stack overflow" in b or b"ESP-ROM" in b or b"Guru Meditation" in b
    note(f"result: crash={crashed} bytes={len(b)}\n")
finally:
    note("end\n"); binf.close(); txt.close()
sys.exit(1 if crashed else 0)
