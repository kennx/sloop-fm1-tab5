#!/usr/bin/env python3
"""5E-2 Task 12 设备读数：逐页 `UI MEM` 预算 + 组 Σest + ENG MEM / FM1 STATUS（只读）。

用法: python3 docs/dev/verify/5e2-gate-2026-12-08/task-12-readouts.py /dev/ttyACM0 [LABEL]
把原始回显写进同目录 task-12-readouts-<label>.log，逐页断言 0 < delta ≤ est。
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
LOG = HERE / f"task-12-readouts-{LABEL}.log"

PAGES = ("mixer", "sound", "tools", "sample", "dsyn", "fm6p", "seq", "live",
         "song", "projects", "presets", "system", "device")
SAMPLE_EST = 8192
SYNTH_SUM_EST = 22528
SUM_EST = 82944

s = inject.Session(PORT, LOG, HERE, LABEL, "task-12-readouts")
s.wait_ready(20.0)
fail = []


def cmd(text):
    resp = s.cmd(text)
    print(f"----- {text}")
    print(resp, end="" if resp.endswith("\n") else "\n")
    return resp


eng = cmd("ENG MEM")
mem_eng = re.search(r"ENG MEM internal_free=(\d+) internal_min=(\d+) psram_free=(\d+)", eng)
if not mem_eng:
    fail.append("ENG MEM 缺少字段")
else:
    internal_free, internal_min, psram_free = map(int, mem_eng.groups())
    print(f"[check] internal_free={internal_free} internal_min={internal_min} psram_free={psram_free}")
    if internal_min < 61440:
        fail.append(f"internal_min {internal_min} < 61440")
    if psram_free <= 0:
        fail.append(f"psram_free {psram_free} <= 0")

status = cmd("FM1 STATUS")
if not re.search(r"FM1 STATUS link=ready", status):
    fail.append("FM1 STATUS link != ready")

seen = {}
for name in PAGES:
    echo = cmd(f"UI {name}")
    if not re.search(rf"UI page={name} \(\d+\)", echo):
        fail.append(f"UI {name} 未落页：{echo.strip()[-80:]!r}")
        continue
    inject.param_mem(s)
    cur = next((l for l in s.last.splitlines() if f"title={name.upper()} " in l), "")
    m = re.search(r"UI MEM page id=(\d+) title=(\S+) state=(\w+) est=(\d+) delta=(-?\d+)", cur)
    if m is None:
        fail.append(f"{name}: UI MEM 页行缺失")
        continue
    seen[name] = (int(m.group(1)), m.group(2), m.group(3), int(m.group(4)), int(m.group(5)))
    pid, title, state, est, delta = seen[name]
    print(f"[check] {name}: id={pid} title={title} state={state} est={est} delta={delta}")
    if state != "built":
        fail.append(f"{name}: state={state}")
    if not (0 < delta <= est):
        fail.append(f"{name}: delta {delta} 不在 0..{est}")

if seen.get("sample", (0, "", "", 0, 0))[3] != SAMPLE_EST:
    fail.append(f"sample est {seen.get('sample', (0, '', '', 0, 0))[3]} != {SAMPLE_EST}")

mem = inject.param_mem(s)
head, groups = mem["head"], mem["groups"]
print(f"[check] head: registered={head['registered']} sum_est={head['sum_est']} "
      f"pool_free={head['free']} group={head['group']} lvgl_stack_free={head['lvgl_stack_free']}")
if head["registered"] != len(PAGES):
    fail.append(f"registered {head['registered']} != {len(PAGES)}")
if head["sum_est"] != SUM_EST:
    fail.append(f"sum_est {head['sum_est']} != {SUM_EST}")
if groups["SYNTH"]["sum_est"] != SYNTH_SUM_EST:
    fail.append(f"GROUP SYNTH sum_est {groups['SYNTH']['sum_est']} != {SYNTH_SUM_EST}")
if len(groups) != 8:
    fail.append(f"group count {len(groups)} != 8")

print("READOUT " + ("PASS" if not fail else "FAIL " + "; ".join(fail)))
sys.exit(0 if not fail else 1)
