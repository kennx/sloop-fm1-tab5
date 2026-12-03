#!/usr/bin/env python3
"""5C-4 closeout sweep: hard reset + 30s -> entry readings -> the 13 inject scenarios in the anchored
order -> per-scenario stdout + newest inject transcript + fm1-orig capture copied next to this file.

Usage: sweep-driver.py [RUN_LABEL]      (default run1; a rerun uses run2 and keeps run1's files)

Hard stop: a crash/reboot signature in a scenario's stdout or transcript ends the sweep at once
(summary marked HARD_STOP, exit 2). Assertion FAILs do not stop the sweep (readings are wanted in full).
"""
import re, shutil, subprocess, sys, time
from pathlib import Path
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402
PORT = "/dev/ttyACM0"
OUT = Path(__file__).resolve().parent
LABEL = sys.argv[1] if len(sys.argv) > 1 else "run1"
ORDER = ["sound", "mixer", "device", "sync", "nav", "params", "store", "song", "sys", "sequence", "synth", "step_edit", "transport"]
# 3rd argument: comma list of scenarios to run (resume without reset, same order); default = all 13
ONLY = sys.argv[2].split(",") if len(sys.argv) > 2 else ORDER
RESUME = ONLY != ORDER
# task_wdt is deliberately NOT a crash signature: DI-64 (print-only report during ENG SELFTEST,
# CONFIG_ESP_TASK_WDT_PANIC unset, no reboot). A real WDT panic still shows as Rebooting/Backtrace.
CRASH = re.compile(r"Guru Meditation|Backtrace:|abort\(\) was called|Rebooting\.\.\.|panic'ed|StoreProhibited|LoadProhibited|Interrupt wdt")
stamp = time.strftime("%Y%m%d-%H%M%S")
BVERIFY = ROOT / "firmware" / "build" / "verify"
for d in (OUT, BVERIFY):
    if d.exists():
        d.mkdir(parents=True, exist_ok=True)
before = {p.name: p.stat().st_mtime for p in BVERIFY.glob("*")}

# ---- reset + entry readings (skipped on resume: the anchored reset happened at the start of the run)
if RESUME:
    with (OUT / f"{LABEL}-sweep-summary.txt").open("a") as fh:
        fh.write(f"# {time.strftime('%Y-%m-%d %H:%M:%S')} resume after a host-side stop (driver v1 matched the "
                 "# DI-64 task_wdt print-only report in the sys transcript; no device reboot, sys ended rc 0 / "
                 "# LIVEHASH entry==exit); continuing in the anchored order without a new reset: " + ",".join(ONLY) + "\n")
else:
    boot_ver, boot_hwm = "", ""
    entry_log = OUT / f"{LABEL}-entry-transcript.log"
    s = inject.Session(PORT, entry_log, OUT, stamp, "sweep-entry", retries=0)
    try:
        s.wait_ready()
        s.reboot()
        boot_ver = s.boot_version()
        m_hwm = re.search(r"main stack hwm=(\d+) bytes", getattr(s, "boot_text", ""))
        boot_hwm = m_hwm.group(1) if m_hwm else "missing"
    finally:
        s.ser.close()
    time.sleep(30)
    s = inject.Session(PORT, entry_log, OUT, stamp, "sweep-entry", retries=0)
    lines = [f"# {time.strftime('%Y-%m-%d %H:%M:%S')} hard reset + 30s settle, entry readings ({LABEL})",
             f"# boot: App version={boot_ver!r} main stack hwm={boot_hwm}"]
    try:
        s.wait_ready()
        for c in ("STORE LIVEHASH", "ENG MEM", "FM1 STATUS", "SYNC MODE", "ENG SNAP", "STATE SNAP", "UI"):
            s.cmd(c)
            for ln in s.last.splitlines():
                if ln.startswith(("LIVEHASH", "ENG MEM internal", "FM1 STATUS", "SYNC MODE", "ENG SNAP playing", "ENG SNAP sel", "STATE SNAP page", "STATE SNAP mode", "UI page=")):
                    lines.append(ln.strip())
    finally:
        s.ser.close()
    (OUT / f"{LABEL}-entry.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines), flush=True)


# ---- scenarios
summary = (OUT / f"{LABEL}-sweep-summary.txt").read_text().splitlines() if RESUME else []
hard_stop = None
for name in ONLY:
    t0 = time.monotonic()
    out_path = OUT / f"{LABEL}-{name}-stdout.log"
    with open(out_path, "wb") as fh:
        rc = subprocess.call(["bash", str(ROOT / "scripts" / "inject" / f"{name}.sh"), PORT], stdout=fh, stderr=subprocess.STDOUT, cwd=str(ROOT))
    text = out_path.read_text(errors="replace")
    npass = len(re.findall(r"^\s*\[PASS\]", text, re.M)) - (1 if re.search(r"^\[PASS\] " + name + ":", text, re.M) else 0)
    nfail = len(re.findall(r"^\s*\[FAIL\]", text, re.M))
    nwarn = len(re.findall(r"^\s*\[WARN\]", text, re.M))
    nretry = len(re.findall(r"^\s*\[RETRY\]", text, re.M))
    m = re.search(r"LIVEHASH (?:入口 \w+ == 出口 \w+|残余漂移（DI-68）：入口 \w+ != 出口 \w+|入口 \w+ != 出口 \w+)", text)
    pend = re.search(r"(\d+) 段操作员待办未执行", text)
    crash = CRASH.findall(text)
    new = [p for p in BVERIFY.glob(f"inject-{name}-*.log") if p.name not in before or p.stat().st_mtime != before[p.name]]
    new.sort(key=lambda p: p.stat().st_mtime)
    transcript = ""
    if new:
        transcript = str(new[-1])
        shutil.copy(new[-1], OUT / f"{LABEL}-{name}-transcript.log")
        crash += CRASH.findall(new[-1].read_text(errors="replace"))
        for png in sorted(p for p in BVERIFY.glob(f"inject-{name}-*.png") if p.stat().st_mtime >= before.get(p.name, 0)):
            shutil.copy(png, OUT / f"{LABEL}-{png.name}")
    orig = sorted(p for p in BVERIFY.glob("fm1-orig-*.txt") if p.stat().st_mtime >= before.get(p.name, 0))
    for p in orig:
        shutil.copy(p, OUT / p.name)
    pool = [ln.strip() for ln in text.splitlines() if "[FAIL]" in ln and ("pool" in ln.lower() or "池" in ln)]
    row = (f"{name:<9} rc={rc} PASS={npass} FAIL={nfail} WARN={nwarn} RETRY={nretry}"
           + (f" PENDING={pend.group(1)}" if pend else "")
           + f" elapsed={int(time.monotonic() - t0)}s crash_sig={len(crash)}"
           + f" | {m.group(0) if m else 'LIVEHASH 行缺失'}"
           + (f" | transcript={Path(transcript).name}" if transcript else "")
           + (f" | fm1-orig={[p.name for p in orig]}" if orig else ""))
    summary.append(row)
    print(row, flush=True)
    for ln in pool:
        print(f"    pool-fail: {ln}", flush=True)
    rows = [r for r in summary if " rc=" in r]
    mark = "done" if len(rows) == len(ORDER) else f"in progress ({len(rows)}/{len(ORDER)} scenarios)"
    (OUT / f"{LABEL}-sweep-summary.txt").write_text("\n".join(summary) + f"\n# {time.strftime('%Y-%m-%d %H:%M:%S')} sweep {LABEL} {mark}\n")
    if crash:
        hard_stop = f"{name}: crash signature {crash[:3]}"
        print(f"HARD_STOP {hard_stop}", flush=True)
        (OUT / f"{LABEL}-sweep-summary.txt").write_text("\n".join(summary) + f"\n# HARD_STOP {time.strftime('%Y-%m-%d %H:%M:%S')} {hard_stop}\n")
        sys.exit(2)
print("SWEEP DONE " + LABEL, flush=True)
sys.exit(0 if all(re.search(r"rc=0 ", r) and "FAIL=0 " in r for r in rows) else 1)
