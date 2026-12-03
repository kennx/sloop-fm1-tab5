#!/usr/bin/env python3
"""Clean boot capture after flash: esptool hard reset (no flash write) -> raw boot transcript ->
clean-boot.txt with the gate lines (App version / main stack hwm / UI 就绪 / 初载完成) and a
fatal/abort/backtrace scan of the whole boot. Wait for the FM-1 initial load so ⓪ of sync.sh
does not race it. Closes the port in every path."""
import re, sys, time
from pathlib import Path
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402
PORT = "/dev/ttyACM0"
EXPECTED = "879d192"
OUT = Path(__file__).resolve().parent
stamp = time.strftime("%Y%m%d-%H%M%S")
s = inject.Session(PORT, OUT / "clean-boot-transcript.log", OUT, stamp, "boot", retries=0)
try:
    s.wait_ready()
    s.reboot()
    time.sleep(12)
    k = s.ser.in_waiting
    if k:
        s.ser.raw(s.ser.read(k))
    s.wait_ready()
    tail = ""
    for c in ("ENG MEM", "FM1 STATUS", "SYNC MODE", "SYNC SNAP", "UI", "STORE LIVEHASH"):
        s.cmd(c)
        tail += s.last + "\n"
finally:
    s.ser.close()
text = (OUT / "clean-boot-transcript.log").read_text(errors="replace")
lines = [f"# {time.strftime('%Y-%m-%d %H:%M:%S')} clean boot after flash (esptool hard_reset, no flash write)"]
for ln in text.splitlines():
    if re.search(r"rst:|App version|main stack hwm|UI 就绪|初载完成|fm1_state 工作壳就绪|Held|Free heap|CPU", ln):
        lines.append(ln.strip())
for c in ("ENG MEM internal", "FM1 STATUS", "SYNC MODE", "SYNC SNAP sel", "SYNC SNAP loads", "UI page=", "LIVEHASH"):
    for ln in tail.splitlines():
        if ln.startswith(c):
            lines.append("post: " + ln.strip())
crash = re.findall(r"Guru Meditation|Backtrace:|abort\(\) was called|Rebooting\.\.\.|panic'ed|StoreProhibited|LoadProhibited|Interrupt wdt|task_wdt", text)
ver = re.search(r"App version:\s+(\S+)", text)
hwm = re.search(r"main stack hwm=(\d+) bytes", text)
lines.append(f"crash_signatures={crash}")
lines.append(f"App version={'OK' if ver and ver.group(1) == EXPECTED else 'MISMATCH'} {ver.group(1) if ver else 'missing'} (expected {EXPECTED})")
lines.append(f"main stack hwm={hwm.group(1) if hwm else 'missing'} (gate >= 512)")
(OUT / "clean-boot.txt").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
sys.exit(0 if not crash and ver and ver.group(1) == EXPECTED and hwm and int(hwm.group(1)) >= 512 else 1)
