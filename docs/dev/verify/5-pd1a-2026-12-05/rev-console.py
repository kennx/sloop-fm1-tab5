"""只读 console 查询：python3 rev-console.py "CMD" ["CMD" …]（LOAD 版加 --load 3 见下）。"""
import sys, time
sys.path.insert(0, "scripts/inject")
import inject
from pathlib import Path
stamp = f"{inject.datetime.now():%Y%m%d-%H%M%S}"
out = Path("firmware/build/verify")
s = inject.Session("/dev/ttyACM0", out / f"rev-console-{stamp}.log", out, stamp, "rev-console", timeout=5.0)
s.wait_ready()
for c in sys.argv[1:]:
    s.cmd(c)
    print(f"--- {c}\n{s.last.strip()[:1800]}")
s.ser.close()
