#!/usr/bin/env python3
"""5E-5 Task 26 设备读数：逐页 `UI MEM` 预算 + 组 Σest + 有序对过渡 + 往返 + ENG MEM / FM1 STATUS。

用法: python3 docs/dev/verify/5e5-gate-2026-12-09/task-26-readouts.py /dev/ttyACM0 [LABEL]
把原始回显写进同目录 task-26-readouts-<label>.log，逐页断言 0 < delta ≤ est。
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
LOG = HERE / f"task-26-readouts-{LABEL}.log"

PAGES = {"mixer": 1, "sound": 6, "tools": 18, "sample": 8, "dsyn": 12, "fm6p": 13,
         "seq": 20, "live": 21, "patterns": 22, "song": 11, "projects": 9, "presets": 10,
         "system": 14, "device": 19}
PATTERNS_EST = 4096
SUM_EST = 91648
SEQ_SUM_EST = 6656
SYNTH_SUM_EST = 27136
POOL_FLOOR = 4096
ROUNDTRIP_TRIPS = 10
ROUNDTRIP_NOISE = 128
INTERNAL_MIN_FLOOR = 61440

s = inject.Session(PORT, LOG, HERE, LABEL, "task-26-readouts")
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
    if internal_min < INTERNAL_MIN_FLOOR:
        fail.append(f"internal_min {internal_min} < {INTERNAL_MIN_FLOOR}")
    if psram_free <= 0:
        fail.append(f"psram_free {psram_free} <= 0")

status = cmd("FM1 STATUS")
if not re.search(r"FM1 STATUS link=ready", status):
    fail.append("FM1 STATUS link != ready")

seen = {}
for name, pid in PAGES.items():
    echo = cmd(f"UI {name}")
    if not re.search(rf"UI page={name} \(\d+\)", echo):
        fail.append(f"UI {name} 未落页：{echo.strip()[-80:]!r}")
        continue
    inject.param_mem(s)
    cur = next((l for l in s.last.splitlines() if f"UI MEM page id={pid} " in l), "")
    m = re.search(r"UI MEM page id=(\d+) title=(\S+) state=(\w+) est=(\d+) delta=(-?\d+)", cur)
    if m is None:
        fail.append(f"{name}: UI MEM 页行缺失")
        continue
    seen[name] = (int(m.group(1)), m.group(2), m.group(3), int(m.group(4)), int(m.group(5)))
    pid_, title, state, est, delta = seen[name]
    print(f"[check] {name}: id={pid_} title={title} state={state} est={est} delta={delta}")
    if state != "built":
        fail.append(f"{name}: state={state}")
    if not (0 < delta <= est):
        fail.append(f"{name}: delta {delta} 不在 0..{est}")

if seen.get("patterns", (0, "", "", 0, 0))[3] != PATTERNS_EST:
    fail.append(f"patterns est {seen.get('patterns', (0, '', '', 0, 0))[3]} != {PATTERNS_EST}")

mem = inject.param_mem(s)
head, groups = mem["head"], mem["groups"]
print(f"[check] head: registered={head['registered']} sum_est={head['sum_est']} "
      f"pool_free={head['free']} group={head['group']} lvgl_stack_free={head['lvgl_stack_free']}")
if head["registered"] != len(PAGES):
    fail.append(f"registered {head['registered']} != {len(PAGES)}")
if head["sum_est"] != SUM_EST:
    fail.append(f"sum_est {head['sum_est']} != {SUM_EST}")
if groups["SEQ"]["sum_est"] != SEQ_SUM_EST:
    fail.append(f"GROUP SEQ sum_est {groups['SEQ']['sum_est']} != {SEQ_SUM_EST}")
if groups["SYNTH"]["sum_est"] != SYNTH_SUM_EST:
    fail.append(f"GROUP SYNTH sum_est {groups['SYNTH']['sum_est']} != {SYNTH_SUM_EST}")
if len(groups) != 8:
    fail.append(f"group count {len(groups)} != 8")

# 有序对 PATTERNS 全建 → PRESETS：构建日志「池剩余」≥ 4,096
for p in ("seq", "live", "patterns"):
    cmd(f"UI {p}")
resp = cmd("UI presets")
m = re.search(r"页面构建 page=(\w+)\((\d+)\) 池增量=(-?\d+)B 预算=(\d+)B 池剩余=(-?\d+)B", resp)
if m is None or m.group(1).lower() != "presets":
    fail.append("SEQ 全建 → PRESETS 构建日志缺失（池剩余不可测）")
else:
    free = int(m.group(5))
    print(f"[check] SEQ 全建 → PRESETS 池剩余={free}B（≥{POOL_FLOOR:,}）")
    if free < POOL_FLOOR:
        fail.append(f"SEQ 全建 → PRESETS 池剩余 {free} < {POOL_FLOOR}")

# 组往返泄漏：MIXER↔SEQ ×10（热身 2 组后取起点）；首末差 ≤ 128B
cmd("UI seq")
cmd("UI mixer")
cmd("UI seq")
cmd("UI mixer")
free0 = inject.param_mem(s)["head"]["free"]
trips = []
for _ in range(ROUNDTRIP_TRIPS):
    cmd("UI seq")
    cmd("UI mixer")
    trips.append(inject.param_mem(s)["head"]["free"])
print(f"[check] MIXER↔SEQ 往返 pool_free：起点 {free0} → {trips}")
if abs(trips[-1] - free0) > ROUNDTRIP_NOISE:
    fail.append(f"组往返 pool_free 变化 {free0}→{trips[-1]}（> {ROUNDTRIP_NOISE}B）")

print("READOUT " + ("PASS" if not fail else "FAIL " + "; ".join(fail)))
sys.exit(0 if not fail else 1)
