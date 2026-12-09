#!/usr/bin/env python3
"""Task 21 诊断（非门禁）：FM6P 页的 `UI DRAG` 物理触摸路径是否仍崩。

门禁场景（Task 20 起）用 TAP + 键盘路径，不声称 DRAG 已验证。本探针只做一次
选择器 invalidate + 旋钮环带拖动 + 页切换，确认设备是否仍存活；崩溃则记为已知缺陷。
"""
import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
spec = importlib.util.spec_from_file_location("inject", ROOT / "scripts" / "inject" / "inject.py")
inject = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inject)

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
HERE = Path(__file__).resolve().parent
LOG = HERE / "task-21-fm6p-drag-probe.log"

s = inject.Session(PORT, LOG, HERE, "task21-drag", "fm6p-drag-probe")
s.wait_ready(20.0)


def cmd(text):
    r = s.cmd(text)
    print(f"----- {text}\n{r}", end="" if r.endswith("\n") else "\n")
    return r


cmd("UI fm6p")
cmd("UI FM6P TRACK 0")
cmd("UI FM6P OP 1")
# 算子卡 0 / 第 0 槽圆心（页面区 42,330 + 页签 72）环带横拖
cmd("UI DRAG 53 402 31 402 6")
cmd("UI FM6P FOCUS 21")
cmd("UI FM6P INFO")
cmd("UI mixer")
cmd("UI fm6p")
cmd("UI MEM")
print("DRAG PROBE SURVIVED")
