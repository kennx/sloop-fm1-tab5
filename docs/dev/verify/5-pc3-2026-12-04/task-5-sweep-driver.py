#!/usr/bin/env python3
"""5C-3 review fix wave Task 5: hard reset + 30s -> entry readings -> LOCAL sound/mixer/device/nav -> summary.
Stdout per scenario + newest inject transcript copied next to it (one-off; kept with the evidence)."""
import re, shutil, subprocess, sys, time
from pathlib import Path
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402
PORT = "/dev/ttyACM0"
OUT = Path(__file__).resolve().parent
ORDER = ["sound", "mixer", "device", "nav"]
stamp = time.strftime("%Y%m%d-%H%M%S")
# ---- reset + entry readings
s = inject.Session(PORT, OUT / "task-5-sweep-entry-transcript.log", OUT, stamp, "sweep-entry", retries=0)
try:
    s.wait_ready()
    s.reboot()
finally:
    s.ser.close()
time.sleep(30)
s = inject.Session(PORT, OUT / "task-5-sweep-entry-transcript.log", OUT, stamp, "sweep-entry", retries=0)
lines = [f"# {time.strftime('%Y-%m-%d %H:%M:%S')} hard reset + 30s settle, entry readings"]
try:
    s.wait_ready()
    for c in ("STORE LIVEHASH", "ENG MEM", "FM1 STATUS", "ENG SNAP", "STATE SNAP", "STORE PRESET LIST", "STORE STATS"):
        s.cmd(c)
        for ln in s.last.splitlines():
            if ln.startswith(("LIVEHASH", "ENG MEM internal", "FM1 STATUS", "ENG SNAP playing", "STATE SNAP page", "PRESET COUNT", "STORE STATS")):
                lines.append(ln.strip())
finally:
    s.ser.close()
(OUT / "task-5-sweep-entry.txt").write_text("\n".join(lines) + "\n")
print("\n".join(lines), flush=True)
# ---- scenarios
summary, rcs = [], []
for name in ORDER:
    t0 = time.monotonic()
    out_path = OUT / f"task-5-{name}-stdout.log"
    with open(out_path, "wb") as fh:
        rc = subprocess.call(["bash", str(ROOT / "scripts" / "inject" / f"{name}.sh"), PORT], stdout=fh, stderr=subprocess.STDOUT, cwd=str(ROOT))
    text = out_path.read_text(errors="replace")
    npass = len(re.findall(r"^\s*\[PASS\]", text, re.M))
    nfail = len(re.findall(r"^\s*\[FAIL\]", text, re.M))
    nwarn = len(re.findall(r"^\s*\[WARN\]", text, re.M))
    m = re.search(r"LIVEHASH (?:入口 \w+ == 出口 \w+|残余漂移（DI-68）：入口 \w+ != 出口 \w+)", text)
    logs = sorted((ROOT / "firmware" / "build" / "verify").glob(f"inject-{name}-*.log"), key=lambda p: p.stat().st_mtime)
    if logs:
        shutil.copy(logs[-1], OUT / f"task-5-{name}-transcript.log")
    crash = len(re.findall(r"Guru Meditation|Backtrace:|abort\(\) was called|Rebooting\.\.\.", text))
    summary.append(f"{name:<7} rc={rc} PASS={npass} FAIL={nfail} WARN={nwarn} elapsed={int(time.monotonic() - t0)}s crash_sig={crash} | {m.group(0) if m else 'LIVEHASH 行缺失'}")
    rcs.append(f"{name} rc={rc}")
    print(summary[-1], flush=True)
    (OUT / "task-5-sweep-summary.txt").write_text("\n".join(summary) + f"\n# {time.strftime('%Y-%m-%d %H:%M:%S')} sweep done\n")
    (OUT / "task-5-sweep-rc.txt").write_text("\n".join(rcs) + "\n")
print("SWEEP DONE", flush=True)
