#!/usr/bin/env python3
"""Reproduce the post-DRAG reboot: drum track on the SEQ page with LEN 64, repeated horizontal drags.
Read-only apart from LEN (restored at the end). Prints whether a boot banner was seen after each drag."""
import sys
import time

sys.path.insert(0, ".superpowers/sdd/2026-12-04-5d1a-grid")
import task2_dev as d  # noqa: E402

BOOT = "boot.esp32p4"
rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 8
len64 = (sys.argv[3] if len(sys.argv) > 3 else "64") == "64"


reboots = 0
try:
    d.cmd("SYNC MODE")
    d.cmd("STATE SNAP")
    assert "selected_track=3" in d.cmd("STATE SNAP"), "需要鼓轨为选中轨"
    d.cmd("STORE AUTO OFF")
    d.cmd("PARAM 29 " + ("64" if len64 else "16"))
    for i in range(rounds):
        d.cmd("UI seq")
        time.sleep(0.3)
        t = d.cmd(f"UI DRAG 1100 420 260 420 12", settle=0.9)
        time.sleep(0.8)
        extra = d.ser.read(65536).decode("utf-8", "replace")
        booted = BOOT in t or BOOT in extra
        reboots += booted
        print(f"round {i + 1}: reboot={booted}")
        if booted:
            open("firmware/build/verify/task-2-drag-reboot-boot.log", "w").write(extra)
            time.sleep(9)
            d.ser.reset_input_buffer()
            d.cmd("SYNC MODE")
            d.cmd("PARAM 29 " + ("64" if len64 else "16"))
        t2 = d.cmd("UI DRAG 260 420 1100 420 12", settle=0.9)
        time.sleep(0.8)
        extra = d.ser.read(65536).decode("utf-8", "replace")
        booted = BOOT in t2 or BOOT in extra
        reboots += booted
        print(f"round {i + 1} (back): reboot={booted}")
        if booted:
            open("firmware/build/verify/task-2-drag-reboot-boot.log", "w").write(extra)
            time.sleep(9)
            d.ser.reset_input_buffer()
            d.cmd("SYNC MODE")
            d.cmd("PARAM 29 " + ("64" if len64 else "16"))
finally:
    try:
        d.ser.reset_input_buffer()
        d.cmd("PARAM 29 16")
        d.cmd("UI play")
        d.cmd("STORE LIVEHASH")
        d.cmd("STORE PROJ ERASE 3")
        d.cmd("STORE AUTO ON")
    except Exception as e:  # noqa: BLE001
        print("cleanup failed", e)
print(f"reboots={reboots}")
