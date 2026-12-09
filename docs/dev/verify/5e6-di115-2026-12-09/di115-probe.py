#!/usr/bin/env python3
"""DI-115 分段探针：定位渲染占用从 9.4% 涨到 31% 的时段。

用法: python3 /tmp/opencode-5e/di115-probe.py /dev/ttyACM0
分六段，每段 20s；每段取 ENG PERF 首末，算区间 us_mean / duty_mean / xrun 增量。
"""
import importlib.util
import re
import sys
import time
from datetime import datetime
from pathlib import Path

ROOT = Path("/home/kenn/projects/sloop-fm1-tab5")
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
spec = importlib.util.spec_from_file_location("inject", ROOT / "scripts" / "inject" / "inject.py")
inject = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inject)

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
LABEL = datetime.now().strftime("%Y%m%d-%H%M%S")
OUT = Path("/tmp/opencode-5e")
LOG = OUT / f"di115-probe-{LABEL}.log"

PAGES = {"seq": 20, "live": 21, "mixer": 1, "song": 11, "patterns": 22, "sample": 8,
         "dsyn": 12, "fm6p": 13, "projects": 9, "presets": 10, "system": 14,
         "device": 19, "sound": 6, "tools": 18}

s = inject.Session(PORT, LOG, OUT, LABEL, "di115-probe", timeout=3.0)


def kv(line):
    return {k: v for k, v in re.findall(r"(\w+)=([\d.]+)", line)}


def perf():
    resp = s.cmd("ENG PERF")
    line = next((ln for ln in resp.splitlines() if "render_blocks=" in ln), "")
    d = kv(line)
    return {"blocks": int(d["render_blocks"]), "us": float(d["render_mean_us"]),
            "duty": float(d["duty_mean"]), "xrun": int(d["xrun"]),
            "max": int(d["render_max_us"]), "budget": 5804}


def mem():
    s.cmd("ENG MEM")
    d = kv(s.last)
    return int(d["internal_free"]), int(d["internal_min"])


def switch(page):
    s.cmd(f"UI {page}")
    if f"page={page}" not in s.last:
        print(f"  !! UI {page} -> {s.last.strip()}")


def delta(a, b):
    db = b["blocks"] - a["blocks"]
    if db <= 0:
        return float("nan"), float("nan"), 0
    us = (b["us"] * b["blocks"] - a["us"] * a["blocks"]) / db
    duty = (b["duty"] * b["blocks"] - a["duty"] * a["blocks"]) / db
    return us, duty, b["xrun"] - a["xrun"]


def phase(name, seconds=20, action=None):
    a = perf()
    m0 = mem()
    t0 = time.monotonic()
    n = 0
    while time.monotonic() - t0 < seconds:
        if action:
            action(n)
        n += 1
        time.sleep(0.4 if action else 1.0)
    b = perf()
    m1 = mem()
    us, duty, dx = delta(a, b)
    print(f"{name:<34} us_mean={us:7.0f} duty={duty:6.2f}% xrun+{dx:<4} "
          f"internal_free {m0[0]}->{m1[0]} min={m1[1]} cycles={n}")
    return {"name": name, "us": us, "duty": duty, "xrun": dx, "min": m1[1], "free": m1[0]}


s.wait_ready(20.0)
s.cmd("ENG AUDIO")
print(s.last.strip())
s.cmd("UI seq")
s.cmd("STATE SNAP")
print("state:", s.last.strip())

rows = []
rows.append(phase("A idle (stopped, seq)"))
switch("live")
s.cmd("TAP %d %d" % inject.LIVE_PLAY)
s.expect(r"-> LIVE play", "PLAY")
time.sleep(1.0)
switch("seq")
rows.append(phase("B playing (seq, no input)"))
rows.append(phase("C playing + cross-group switch", action=lambda n: switch(
    ("mixer", "song", "patterns", "seq")[n % 4])))
switch("seq")
rows.append(phase("D playing (seq again)", seconds=10))
rows.append(phase("E playing + same-group subpage", action=lambda n: switch(
    ("seq", "live")[n % 2])))
switch("live")
s.cmd("TAP %d %d" % inject.LIVE_STOP)
s.cmd("STATE SNAP")
print("stopped:", s.last.strip())
switch("seq")
rows.append(phase("F stopped + cross-group switch", action=lambda n: switch(
    ("mixer", "song", "patterns", "seq")[n % 4])))

print("\n== 汇总")
for r in rows:
    print(f"{r['name']:<34} us_mode={r['us']:7.0f} duty={r['duty']:6.2f}% xrun+{r['xrun']:<4} "
          f"internal_min={r['min']}")
print("log:", LOG)
