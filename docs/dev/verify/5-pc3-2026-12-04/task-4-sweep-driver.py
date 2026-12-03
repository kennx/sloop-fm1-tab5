#!/usr/bin/env python3
"""5C-3 Task 4 LOCAL sweep driver (one-off; kept with the evidence): hard reset + 30s -> entry readings ->
12 scenarios (sound first) -> summary. Stdout per scenario + newest inject transcript copied next to it."""
import re, shutil, subprocess, sys, time
from pathlib import Path
ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402
PORT = "/dev/ttyACM0"
OUT = Path(__file__).resolve().parent
ORDER = ["sound", "mixer", "device", "nav", "params", "store", "song", "sys", "sequence", "synth", "step_edit", "transport"]
stamp = time.strftime("%Y%m%d-%H%M%S")
# ---- reset + entry readings
s = inject.Session(PORT, OUT / f"task-4-sweep-entry-transcript.log", OUT, stamp, "sweep-entry", retries=0)
try:
    s.wait_ready()
    s.reboot()
finally:
    s.ser.close()
time.sleep(30)
s = inject.Session(PORT, OUT / "task-4-sweep-entry-transcript.log", OUT, stamp, "sweep-entry", retries=0)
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
(OUT / "task-4-sweep-entry.txt").write_text("\n".join(lines) + "\n")
print("\n".join(lines), flush=True)
# ---- scenarios
summary, rcs = [], []
for name in ORDER:
    t0 = time.monotonic()
    out_path = OUT / f"task-4-{name}-stdout.log"
    with open(out_path, "wb") as fh:
        rc = subprocess.call(["bash", str(ROOT / "scripts" / "inject" / f"{name}.sh"), PORT], stdout=fh, stderr=subprocess.STDOUT, cwd=str(ROOT))
    text = out_path.read_text(errors="replace")
    npass, nfail, nwarn = len(re.findall(r"^\s*\[PASS\]", text, re.M)), len(re.findall(r"^\s*\[FAIL\]", text, re.M)), len(re.findall(r"^\s*\[WARN\]", text, re.M))
    m = re.search(r"LIVEHASH (?:入口 \w+ == 出口 \w+|残余漂移（DI-68）：入口 \w+ != 出口 \w+)", text)
    logs = sorted((ROOT / "firmware" / "build" / "verify").glob(f"inject-{name}-*.log"), key=lambda p: p.stat().st_mtime)
    if logs:
        shutil.copy(logs[-1], OUT / f"task-4-{name}-transcript.log")
    crash = len(re.findall(r"Guru Meditation|Backtrace:|abort\(\) was called|Rebooting\.\.\.", text))
    summary.append(f"{name:<10} rc={rc} PASS={npass} FAIL={nfail} WARN={nwarn} elapsed={int(time.monotonic() - t0)}s crash_sig={crash} | {m.group(0) if m else 'LIVEHASH 行缺失'}")
    rcs.append(f"{name} rc={rc}")
    print(summary[-1], flush=True)
    (OUT / "task-4-sweep-summary.txt").write_text("\n".join(summary) + f"\n# {time.strftime('%Y-%m-%d %H:%M:%S')} sweep done\n")
    (OUT / "task-4-sweep-rc.txt").write_text("\n".join(rcs) + "\n")
print("SWEEP DONE", flush=True)
