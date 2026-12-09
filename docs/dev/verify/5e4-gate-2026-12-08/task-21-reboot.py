#!/usr/bin/env python3
"""5E-4 Task 21：场景之间的 esptool 硬复位 + 30s 静置（不写 flash）。

用法: python3 docs/dev/verify/5e4-gate-2026-12-08/task-21-reboot.py /dev/ttyACM0 LOGPATH LABEL
启动日志（含 `App version:` 与 `main stack hwm=`）写进 LOGPATH，随后静置 30s 再退出。
"""
import importlib.util
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
spec = importlib.util.spec_from_file_location("inject", ROOT / "scripts" / "inject" / "inject.py")
inject = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inject)

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
LOG = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).with_suffix(".log")
LABEL = sys.argv[3] if len(sys.argv) > 3 else time.strftime("%Y%m%d-%H%M%S")

s = inject.Session(PORT, LOG, LOG.parent, LABEL, "task-21-reboot")
s.reboot()
print(f"APP VERSION: {s.boot_version()}")
print("settle 30s")
time.sleep(30)
print("REBOOT OK")
