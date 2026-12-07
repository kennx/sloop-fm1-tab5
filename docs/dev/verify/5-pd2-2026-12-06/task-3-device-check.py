#!/usr/bin/env python3
"""5D-2 Task 3 device check: LOCAL Live adapters through the console (no FM-1 traffic)."""
import re
import sys
import time
from datetime import datetime
from pathlib import Path

import serial

PORT = "/dev/ttyACM0"
BAUD = 115200
OUT = Path(sys.argv[1])
OUT.parent.mkdir(parents=True, exist_ok=True)

ser = serial.Serial(PORT, BAUD, timeout=0.05)
log = bytearray()
fails = []


def rd(timeout=2.0, prompts=1):
    buf = bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        k = ser.in_waiting
        if not k:
            time.sleep(0.0005)
            continue
        buf.extend(ser.read(k))
        if buf.count(b"sloop>") >= prompts:
            break
    log.extend(buf)
    return buf.decode(errors="replace")


def wait_ready(timeout=30.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        ser.write(b"\n")
        ser.flush()
        if b"sloop>" in rd(1.0).encode():
            return True
    return False


def cmd(line, timeout=2.0):
    ser.reset_input_buffer()
    ser.write((line + "\n").encode())
    ser.flush()
    return rd(timeout)


def check(label, cond, detail=""):
    print(("  [PASS] " if cond else "  [FAIL] ") + label + ("" if cond else f"  ({detail})"))
    if not cond:
        fails.append(label)


def num(text, pattern):
    m = re.search(pattern, text, re.M)
    return int(m.group(1)) if m else None


print("== wait console")
if not wait_ready():
    print("console not ready")
    sys.exit(2)

print("== boot log tail (fatal/abort scan)")
boot = cmd("ENG INFO")
print(boot.strip())
check("引擎已初始化", "ENG INFO init=ESP_OK" in boot, boot)

mode = cmd("SYNC MODE")
print(mode.strip())
check("LOCAL 模式（不下发 FM-1）", "mode=local" in mode or "LOCAL" in mode, mode)

live = cmd("ENG LIVE")
print(live.strip())
check("ENG LIVE 基线 punch=-1", "punch=-1" in live, live)
base_master = num(live, r"master=(\d+)")

print("== FX（punch-in 垫，LIVE op 3 → midi_fx 同一路径）")
r = cmd("SEQ APPLY FX 4 1")
print(r.strip())
check("FX 4 on 受理", "SEQ APPLY FX applied=1" in r, r)
r = cmd("ENG LIVE")
print(r.strip())
check("FX 4 生效（punch=4）", "punch=4" in r, r)
r = cmd("SEQ APPLY FX 4 0")
print(r.strip())
check("FX 4 off 受理", "SEQ APPLY FX applied=1" in r, r)
r = cmd("ENG LIVE")
print(r.strip())
check("松开后无 punch（punch=-1）", "punch=-1" in r, r)

print("== THROW（op 10 → thr_ed）")
r = cmd("SEQ APPLY THROW 3")
print(r.strip())
check("THROW 3 受理", "SEQ APPLY THROW applied=1" in r, r)
r = cmd("ENG LIVE")
print(r.strip())
check("throws=3", "throws=3" in r, r)
r = cmd("SEQ APPLY THROW 0")
print(r.strip())
r = cmd("ENG LIVE")
print(r.strip())
check("throws=0", "throws=0" in r, r)

print("== MASTER（op 11 → song.master_q12）")
r = cmd("SEQ APPLY MASTER 64")
print(r.strip())
check("MASTER 64 受理", "SEQ APPLY MASTER applied=1" in r, r)
r = cmd("ENG LIVE")
print(r.strip())
check("master=65（电平 + 1 编码）", "master=65" in r, r)
r = cmd("SEQ APPLY MASTER 126")
print(r.strip())
r = cmd("ENG LIVE")
print(r.strip())
check("master=127（顶端）", "master=127" in r, r)
r = cmd("SEQ APPLY MASTER 127")
print(r.strip())
check("MASTER 127（交还旋钮）受理", "SEQ APPLY MASTER applied=1" in r, r)
r = cmd("ENG LIVE")
print(r.strip())
check("master=0（编码归 0）", "master=0" in r, r)
# 收尾：把引擎 master 增益拉回满（song.master_q12 不持久化，但本会话里的 0 是静音）
r = cmd("SEQ APPLY MASTER 126")
print(r.strip())
check("收尾：master 拉回满（126 → 编码 127）", "SEQ APPLY MASTER applied=1" in r, r)
r = cmd("ENG LIVE")
print(r.strip())
check("收尾后端到端电平不是 0", "master=127" in r, r)

print("== DRUM TUNE（op 12 → drum_tune[]，经工程捕获的 LIVEHASH 证明落地）")
h0 = cmd("STORE LIVEHASH")
print(h0.strip())
r = cmd("SEQ APPLY DRUMTUNE 5 9")
print(r.strip())
check("DRUMTUNE 5 9 受理", "SEQ APPLY DRUMTUNE applied=1" in r, r)
h1 = cmd("STORE LIVEHASH")
print(h1.strip())
check("TUNE 改了工程捕获态（hash 变）", h0.strip() != h1.strip(), h0 + "|" + h1)
r = cmd("SEQ APPLY DRUMTUNE 5 8")
print(r.strip())
h2 = cmd("STORE LIVEHASH")
print(h2.strip())
check("TUNE 归 0 后 hash 回到原值", h2.strip() == h0.strip(), h2)
r = cmd("SEQ APPLY DRUMDECAY 6 2")
print(r.strip())
check("DRUMDECAY 6 2 受理", "SEQ APPLY DRUMDECAY applied=1" in r, r)
h3 = cmd("STORE LIVEHASH")
print(h3.strip())
check("DECAY 改了工程捕获态（hash 变）", h3.strip() != h2.strip(), h3)
cmd("SEQ APPLY DRUMDECAY 6 4")
h4 = cmd("STORE LIVEHASH")
print(h4.strip())
check("DECAY 归 0 后 hash 回到原值", h4.strip() == h2.strip(), h4)

print("== ERASE（op 7 → erase_now：清掉一步的音符）")
r = cmd("SEQ APPLY TOGGLE 0 3")
print(r.strip())
r = cmd("ENG STEP 0 3")
print(r.strip())
note = num(r, r"note=(\d+)")
check("夹具：第 3 步有音符", note not in (None, 0), r)
if note:
    r = cmd(f"SEQ APPLY LIVEERASE 0 {note} 1")
    print(r.strip())
    check("LIVEERASE 受理", "SEQ APPLY LIVEERASE applied=1" in r, r)
    r = cmd("ENG STEP 0 3")
    print(r.strip())
    check("第 3 步被清空（n=0）", num(r, r"n=(\d+)") == 0, r)
    cmd(f"SEQ APPLY LIVEERASE 0 {note} 0")

print("== ROLL（op 6 → roll_start/roll_end：起一个声音）")
r = cmd("ENG SNAP")
v0 = num(r, r"ENG SNAP trk k=2 .*voices=(\d+)")
r = cmd("SEQ APPLY ROLL 2 64 1 1")
print(r.strip())
check("ROLL 受理（按下）", "SEQ APPLY ROLL applied=1" in r, r)
r = cmd("ENG SNAP")
v1 = num(r, r"ENG SNAP trk k=2 .*voices=(\d+)")
print(f"  voices track2: before={v0} after={v1}")
check("ROLL 起了一个声部", v1 is not None and v0 is not None and v1 > v0, f"{v0} -> {v1}")
r = cmd("SEQ APPLY ROLL 2 64 1 0")
print(r.strip())
check("ROLL 受理（松开）", "SEQ APPLY ROLL applied=1" in r, r)
time.sleep(0.5)
r = cmd("ENG SNAP")
v2 = num(r, r"ENG SNAP trk k=2 .*voices=(\d+)")
print(f"  voices track2 after release={v2}")
check("松开后声部释放", v2 == v0, f"{v0} -> {v2}")

print("== 参数越界（解析层拒绝，不进状态层）")
r = cmd("SEQ APPLY FX 27 1")
print(r.strip())
check("FX 27 被拒（用法行）", "用法" in r, r)
r = cmd("SEQ APPLY MASTER 128")
print(r.strip())
check("MASTER 128 被拒（用法行）", "用法" in r, r)
r = cmd("SEQ APPLY DRUMTUNE 0 16")
print(r.strip())
check("DRUMTUNE 16 被拒（用法行）", "用法" in r, r)

live = cmd("ENG LIVE")
print(live.strip())

ser.close()
OUT.write_text("".join([
    "# 5D-2 Task 3 device check (LOCAL): console transcript, raw\n",
    "# port %s at %s\n" % (PORT, datetime.now().isoformat(timespec="seconds")),
    log.decode(errors="replace"),
]))
print()
print("LOG", OUT)
print("RESULT", "PASS" if not fails else "FAIL %d: %s" % (len(fails), fails))
sys.exit(0 if not fails else 1)
