#!/usr/bin/env python3
"""Post-run restore readings: STORE LIVEHASH / ENG MEM / FM1 STATUS / SYNC MODE (raw echo, with
timestamps) -> restore.txt, compared against the sweep entry readings (LIVEHASH, mode). Read-only;
closes the port in every path."""
import re, sys, time
from pathlib import Path
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402
PORT = "/dev/ttyACM0"
OUT = Path(__file__).resolve().parent
entry_files = sorted(OUT.glob("run*-entry.txt"))
stamp = time.strftime("%Y%m%d-%H%M%S")
s = inject.Session(PORT, OUT / "restore-transcript.log", OUT, stamp, "restore", retries=0)
out = [f"# {time.strftime('%Y-%m-%d %H:%M:%S')} post-run readings (after sweep + matrix + selftest-heap); read-only"]
try:
    s.wait_ready()
    for c in ("STORE LIVEHASH", "ENG MEM", "FM1 STATUS", "SYNC MODE", "SYNC SNAP", "UI", "ENG SNAP"):
        s.cmd(c)
        for ln in s.last.splitlines():
            if ln.startswith(("LIVEHASH", "ENG MEM internal", "FM1 STATUS link", "SYNC MODE mode", "SYNC SNAP sel", "SYNC SNAP loads", "UI page=", "ENG SNAP playing", "ENG SNAP sel")):
                out.append(ln.strip())
finally:
    s.ser.close()
entry_hash = mode = None
for ef in entry_files:
    t = ef.read_text()
    h = re.search(r"^LIVEHASH (\w+)", t, re.M)
    m = re.search(r"^SYNC MODE mode=(\w+)", t, re.M)
    out.append(f"# entry {ef.name}: LIVEHASH={h.group(1) if h else 'missing'} SYNC MODE={m.group(1) if m else 'missing'}")
    if entry_hash is None and h:
        entry_hash, mode = h.group(1), (m.group(1) if m else None)
now = re.search(r"^LIVEHASH (\w+)", "\n".join(out), re.M)
now_mode = re.search(r"^SYNC MODE mode=(\w+)", "\n".join(out), re.M)
ok_hash = bool(now and now.group(1) == entry_hash)
ok_mode = bool(now_mode and now_mode.group(1) == "local")
out.append(f"# verdict: LIVEHASH {'==' if ok_hash else '!='} entry ({entry_hash}); SYNC MODE {'==' if ok_mode else '!='} local")
(OUT / "restore.txt").write_text("\n".join(out) + "\n")
print("\n".join(out))
sys.exit(0 if ok_hash and ok_mode else 1)
