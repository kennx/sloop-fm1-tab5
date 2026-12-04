#!/usr/bin/env python3
"""Frequency repro of the post-DRAG reboot: SEQ page (drum track, LEN 64): loop {SCR, DRAG left, DRAG right}.
A boot banner in the serial stream after a DRAG counts as a reboot. LEN/autosave restored at exit."""
import subprocess
import sys
import time

sys.path.insert(0, ".superpowers/sdd/2026-12-04-5d1a-grid")
import task2_dev as d  # noqa: E402

BOOT = "boot.esp32p4"
OUT = "firmware/build/verify"
rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 15
scr_each = (sys.argv[3] if len(sys.argv) > 3 else "scr") == "scr"


def drag(line):
    t = d.cmd(line, settle=0.9)
    time.sleep(0.8)
    extra = d.ser.read(200000).decode("utf-8", "replace")
    return t + extra


def alive():
    d.ser.reset_input_buffer()
    t = d.cmd("UI", settle=0.4)
    return "UI page=" in t


reboots = []
try:
    d.cmd("SYNC MODE")
    d.cmd("STATE SNAP")
    assert "selected_track=3" in d.cmd("STATE SNAP"), "需要鼓轨为选中轨"
    d.cmd("STORE AUTO OFF")
    d.cmd("PARAM 29 64")
    with_siblings = len(sys.argv) > 4 and sys.argv[4] == "siblings"
    for i in range(rounds):
        if with_siblings:
            d.cmd("UI step")
            d.cmd("UI transport")
        d.cmd("UI seq")
        time.sleep(0.2)
        mem = d.cmd("UI MEM", settle=0.3)
        free = [ln for ln in mem.splitlines() if "pool_free=" in ln]
        print("   " + (free[0][:90] if free else "no mem line"))
        if scr_each:
            d.ser.reset_input_buffer()
            r = subprocess.run(["python3", "scripts/screenshot.py", d.PORT, f"{OUT}/task-2-drag-loop.png"],
                               capture_output=True, text=True)
            time.sleep(0.2)
        out = drag("UI DRAG 1100 420 260 420 12")
        boot = BOOT in out
        out += drag("UI DRAG 260 420 1100 420 12") if not boot else ""
        boot = boot or BOOT in out
        reboots.append(boot)
        print(f"round {i + 1}: reboot={boot} scr_rc={r.returncode if scr_each else '-'}")
        if boot or not alive():
            open(f"{OUT}/task-2-drag-loop-boot.log", "w").write(out)
            time.sleep(10)
            d.ser.reset_input_buffer()
            d.cmd("SYNC MODE")
            d.cmd("STORE AUTO OFF")
            d.cmd("PARAM 29 64")
finally:
    try:
        time.sleep(0.5)
        d.ser.reset_input_buffer()
        if not alive():
            time.sleep(10)
            d.ser.reset_input_buffer()
        d.cmd("PARAM 29 16")
        d.cmd("UI play")
        d.cmd("STORE LIVEHASH")
        d.cmd("STORE PROJ ERASE 3")
        d.cmd("STORE AUTO ON")
    except Exception as e:  # noqa: BLE001
        print("cleanup failed", e)
print(f"reboots={sum(reboots)}/{len(reboots)}")
