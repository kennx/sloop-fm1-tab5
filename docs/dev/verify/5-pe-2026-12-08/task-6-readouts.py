#!/usr/bin/env python3
"""5E-1 Task 6 设备读数：ENG MEM / UI MEM / FM1 STATUS（只读）。

用法: python3 docs/dev/verify/5-pe-2026-12-08/task-6-readouts.py /dev/ttyACM0 [LABEL]
把原始回显写进同目录 task-6-readouts-<label>.log 并断言内部堆下限与页表。
"""
import importlib.util
import re
import sys
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
spec = importlib.util.spec_from_file_location("inject", ROOT / "scripts" / "inject" / "inject.py")
inject = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inject)

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
LABEL = sys.argv[2] if len(sys.argv) > 2 else datetime.now().strftime("%Y%m%d-%H%M%S")
HERE = Path(__file__).resolve().parent
LOG = HERE / f"task-6-readouts-{LABEL}.log"

s = inject.Session(PORT, LOG, HERE, LABEL, "task-6-readouts")
s.wait_ready(20.0)
out = {}
for cmd in ("ENG MEM", "UI MEM", "FM1 STATUS"):
    resp = s.cmd(cmd)
    out[cmd] = resp
    print(f"----- {cmd}")
    print(resp, end="" if resp.endswith("\n") else "\n")

fail = []
mem = re.search(r"ENG MEM internal_free=(\d+) internal_min=(\d+) psram_free=(\d+)", out["ENG MEM"])
if not mem:
    fail.append("ENG MEM 缺少字段")
else:
    internal_free, internal_min, psram_free = map(int, mem.groups())
    print(f"[check] internal_free={internal_free} internal_min={internal_min} psram_free={psram_free}")
    if internal_min < 61440:
        fail.append(f"internal_min {internal_min} < 61440")
    if psram_free <= 0:
        fail.append(f"psram_free {psram_free} <= 0")
reg = re.search(r"registered=(\d+)", out["UI MEM"])
if not reg or int(reg.group(1)) != 13:
    fail.append(f"registered != 13 ({reg.group(1) if reg else 'missing'})")
groups = re.findall(r"GROUP (\w+) ", out["UI MEM"])
print(f"[check] groups={len(groups)} {groups}")
if len(groups) != 8:
    fail.append(f"group count {len(groups)} != 8")
if not re.search(r"FM1 STATUS link=ready", out["FM1 STATUS"]):
    fail.append("FM1 STATUS link != ready")
print("READOUT " + ("PASS" if not fail else "FAIL " + "; ".join(fail)))
sys.exit(0 if not fail else 1)
