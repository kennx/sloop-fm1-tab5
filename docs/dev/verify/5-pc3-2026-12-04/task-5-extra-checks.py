#!/usr/bin/env python3
"""5C-3 review fix wave Task 5 extra device checks (one-off; kept with the evidence):

  M6: Sym+enter with the Sound picker open cancels the picker only (mode stays LOCAL).
  M1: in COMPANION, a local-only command (`UI WINDOW`) does not wipe the `edit_rejected` hint
      (SOUND hint row keeps its UI_ERROR pixels); ends in LOCAL with the entry LIVEHASH.

Usage: python3 task-5-extra-checks.py [PORT]
"""
import re, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
OUT = Path(__file__).resolve().parent
stamp = time.strftime("%Y%m%d-%H%M%S")
s = inject.Session(PORT, OUT / f"task-5-extra-checks-{stamp}.log", OUT, stamp, "task-5-extra", retries=0)


def ok(cond: bool, label: str) -> None:
    (s.ok if cond else s.fail)(label)


try:
    s.wait_ready()
    h0 = inject.live_hash(s)
    s.cmd("SYNC MODE")
    if not re.search(r"SYNC MODE mode=local", s.last):
        s.cmd("SYNC MODE local")

    # ---------- M6：选择器打开时 Sym+enter 只关选择器 ----------
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "M6 前提：UI sound")
    s.cmd("TAP %d %d" % inject.SOUND_NAME_ROW0)
    s.expect(r"-> SOUND pick open row=0", "M6 前提：引擎选择器已打开")
    s.cmd("KEY 0x30 down")
    s.cmd("KEY 0x3D down")
    s.cmd("KEY 0x3D up")
    s.cmd("KEY 0x30 up")
    s.cmd("SYNC MODE")
    m = re.search(r"SYNC MODE mode=(\w+)", s.last)
    ok(m is not None and m.group(1) == "local", f"M6：Sym+enter 未切换模式（mode={m.group(1) if m else '?'}）")
    s.cmd("UI SOUND PICK")
    ok(re.search(r"UI SOUND PICK open=0", s.last) is not None, "M6：选择器已被 ESC 同规则关闭")

    # ---------- M1：COMPANION 下本地类命令不清拒绝提示 ----------
    s.cmd("SYNC MODE companion")
    s.expect(r"^SYNC MODE mode=companion valid=1 stale=0", "M1 前提：SYNC MODE companion")
    s.cmd("UI step")
    s.expect(r"UI page=step \(2\)", "M1 前提：UI step")
    x, y = inject.step_cell_xy(0, 0)
    s.cmd(f"TAP {x} {y}")
    s.expect(r"-> STEP track=0 step=0 CMD_TOGGLE_STEP", "M1 前提：STEP 格 TAP 被拒（CMD_TOGGLE_STEP）")
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "M1 前提：UI sound")
    time.sleep(0.3)
    img = s.capture("task-5-m1-hint-before")
    n1 = inject.count_region(img, inject.SOUND_HINT_BOX, inject.C_ERROR, 16)
    ok(n1 >= 20, f"M1：拒绝提示可见（UI_ERROR 像素 {n1} ≥ 20）")
    s.cmd("UI WINDOW 0 16")  # CMD_SET_WINDOW：联动下本地执行、不经执行端
    s.expect(r"^UI WINDOW bank=0 start=0 len=16", "M1：本地类命令 UI WINDOW 已执行")
    time.sleep(0.3)
    img = s.capture("task-5-m1-hint-after-window")
    n2 = inject.count_region(img, inject.SOUND_HINT_BOX, inject.C_ERROR, 16)
    ok(n2 >= 20, f"M1：提示未被本地类命令抹掉（UI_ERROR 像素 {n2} ≥ 20）")

    s.cmd("SYNC MODE local")
    s.expect(r"^SYNC MODE mode=local", "收口：SYNC MODE local")
    h1 = inject.live_hash(s)
    ok(h1 == h0, f"收口：LIVEHASH 入口 {h0:08X} == 出口 {h1:08X}")
finally:
    s.ser.close()
sys.exit(1 if s.failures else 0)
