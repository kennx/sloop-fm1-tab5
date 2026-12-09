#!/usr/bin/env python3
"""5E-5 Task 26：`SEQ NOTES` 在「拖动中换轨」同一批里读回 n=0 的定位探针。

背景：`seq.sh` ⑧h-5b（LOCAL）在 `Ctrl+2` 换轨与松手之间同一批读 `SEQ NOTES`，本轮得到 n=0
（松手后 n=1 = 轨 1 的种子音）。本探针分别测「无拖动换轨」「拖动中换轨」两种批，并在同一批里
同时读 `ENG STEP`（引擎单步读口），用于判定 n=0 是引擎数据、视图读口还是页面模型的瞬态。

用法: python3 docs/dev/verify/5e5-gate-2026-12-09/task-26-seq-notes-probe.py /dev/ttyACM0
"""
import importlib.util
import sys
import time
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
spec = importlib.util.spec_from_file_location("inject", ROOT / "scripts" / "inject" / "inject.py")
inject = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inject)

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
LABEL = datetime.now().strftime("%Y%m%d-%H%M%S")
HERE = Path(__file__).resolve().parent
LOG = HERE / f"task-26-seq-notes-probe-{LABEL}.log"

s = inject.Session(PORT, LOG, HERE, LABEL, "task-26-seq-notes-probe")
s.wait_ready(20.0)


def cmd(text):
    resp = s.cmd(text)
    print(f"----- {text}\n{resp}", end="" if resp.endswith("\n") else "\n")
    return resp


def hash_now():
    return inject.livehash(s) if hasattr(inject, "livehash") else cmd("STORE LIVEHASH").strip()


def prep_view(notes):
    """把行高与滚量摆到 roll_fit(notes) 的几何（与场景 ⑧/⑨ 的 FIT 口径一致）。"""
    target_rh = inject.roll_fit(notes)[0]
    for _ in range(4):
        R = inject.ui_roll(s)
        if R["rh"] == target_rh:
            break
        cmd("TAP 404 160")
        time.sleep(0.1)
    rh, sx, sy = inject.roll_fit(notes)
    cmd(f"UI SCROLL {sx} {sy}")
    return inject.ui_roll(s)


hash0 = cmd("STORE LIVEHASH").strip().splitlines()[-1]
cmd("STORE AUTO OFF")
cmd("SEQ APPLY STOP")
cmd("UI seq")
cmd("STORE PROJ SAVE 3")
try:
    # 轨 1 种子步（与 seq.sh ⑧h-5b 同坐标）
    inject.pattern_clear(s, 1, "probe：清轨 1")
    inject.seq_apply(s, "STEPWRITE 1 4 1 60 0 0 0 0 0 100", "probe：轨 1 种子 (4,60)")
    cmd("ENG STEP 1 4")

    # A：无拖动，Ctrl+2 换轨后同批读 SEQ NOTES
    print("=== A 无拖动换轨 ===")
    cmd("KEY 0x40 down")
    cmd("KEY 0x01 down")
    cmd("KEY 0x01 up")
    cmd("KEY 0x40 up")
    time.sleep(0.3)
    cmd("SEQ NOTES")
    cmd("ENG STEP 1 4")
    cmd("KEY 0x40 down")
    cmd("KEY 0x02 down")
    cmd("KEY 0x02 up")
    cmd("KEY 0x40 up")
    resp = s.cmd_batch(["KEY 0x40 down", "KEY 0x02 down", "KEY 0x02 up", "KEY 0x40 up",
                        "STATE SNAP", "SEQ NOTES", "ENG STEP 1 4", "UI ROLL"])
    print(f"----- <batch A: Ctrl+2 → SEQ NOTES / ENG STEP / UI ROLL>\n{resp}")
    time.sleep(0.3)
    cmd("SEQ NOTES")
    cmd("ENG STEP 1 4")
    cmd("UI ROLL")

    # B：拖动中换轨（复现 ⑧h-5b）：先回轨 0 并在 (4,60) 播种
    print("=== B 拖动中换轨 ===")
    cmd("KEY 0x40 down")
    cmd("KEY 0x01 down")
    cmd("KEY 0x01 up")
    cmd("KEY 0x40 up")
    time.sleep(0.3)
    inject.pattern_clear(s, 0, "probe：清轨 0")
    inject.seq_apply(s, "STEPWRITE 0 4 1 60 0 0 0 0 0 100", "probe：轨 0 种子 (4,60)")
    cmd("UI seq")
    time.sleep(0.3)
    cmd("TAP 48 160")  # SEQ tool sel on
    R = prep_view([(4, 1, 60)])
    print(f"[probe] UI ROLL {R}")
    inject.ui_down(s, *inject.roll_cell_xy(R, 4, 60), label="probe：点种子音")
    inject.ui_move(s, *inject.roll_cell_xy(R, 6, 62), label="probe：拖 2 步、上 2 行")
    print(f"[probe] mid-drag UI ROLL {inject.ui_roll(s)}")
    cmd("SEQ NOTES")  # 拖动中、换轨前（轨 0）
    cmd("ENG STEP 0 4")
    resp = s.cmd_batch(["KEY 0x40 down", "KEY 0x02 down", "KEY 0x02 up", "KEY 0x40 up",
                        "STATE SNAP", "SEQ NOTES", "SEQ NOTES", "ENG STEP 1 4", "ENG STEP 0 4", "UI ROLL"])
    print(f"----- <batch B: Ctrl+2 → SEQ NOTES ×2 / ENG STEP 1 4 / ENG STEP 0 4 / UI ROLL>\n{resp}")
    cmd("UI UP")
    time.sleep(0.3)
    cmd("SEQ NOTES")
    cmd("ENG STEP 1 4")
    cmd("ENG STEP 0 4")

    # C：忠实复现 ⑧h-5b 的手势（两个选择 + 组移 drag=4），重复三次
    for i in range(3):
        print(f"=== C{i}: 拖动（组移，两个选择）中换轨 ===")
        cmd("KEY 0x40 down")
        cmd("KEY 0x01 down")
        cmd("KEY 0x01 up")
        cmd("KEY 0x40 up")
        time.sleep(0.3)
        inject.pattern_clear(s, 1, f"probe C{i}：清轨 1")
        inject.seq_apply(s, "STEPWRITE 1 4 1 60 0 0 0 0 0 100", f"probe C{i}：轨 1 种子")
        inject.pattern_clear(s, 0, f"probe C{i}：清轨 0")
        inject.seq_apply(s, "STEPWRITE 0 4 1 60 0 0 0 0 0 100", f"probe C{i}：轨 0 音 A")
        inject.seq_apply(s, "STEPWRITE 0 10 1 55 0 0 0 0 0 100", f"probe C{i}：轨 0 音 B")
        cmd("UI seq")
        time.sleep(0.3)
        cmd("TAP 48 160")  # SEL 开
        time.sleep(0.1)
        R = prep_view([(4, 1, 60), (10, 1, 55)])
        print(f"[probe C{i}] UI ROLL {R}")
        inject.ui_down(s, *inject.roll_cell_xy(R, 4, 60), label=f"probe C{i}：点音 A")
        inject.ui_up(s, label=f"probe C{i}：松开 A")
        time.sleep(0.1)
        inject.ui_down(s, *inject.roll_cell_xy(R, 10, 55), label=f"probe C{i}：点音 B")
        inject.ui_up(s, label=f"probe C{i}：松开 B")
        time.sleep(0.1)
        print(f"[probe C{i}] 选择后 UI ROLL {inject.ui_roll(s)}")
        inject.ui_down(s, *inject.roll_cell_xy(R, 4, 60), label=f"probe C{i}：在 A 上按下")
        inject.ui_move(s, *inject.roll_cell_xy(R, 6, 62), label=f"probe C{i}：拖 2 步、上 2 行")
        print(f"[probe C{i}] mid-drag UI ROLL {inject.ui_roll(s)}")
        resp = s.cmd_batch(["KEY 0x40 down", "KEY 0x02 down", "KEY 0x02 up", "KEY 0x40 up",
                            "STATE SNAP", "SEQ NOTES", "SEQ NOTES", "ENG STEP 1 4", "ENG STEP 0 4",
                            "UI ROLL"])
        print(f"----- <batch C{i}: Ctrl+2 → STATE / SEQ NOTES ×2 / ENG STEP 1 4 / ENG STEP 0 4 / UI ROLL>\n{resp}")
        cmd("UI UP")
        time.sleep(0.3)
        cmd("SEQ NOTES")
        cmd("ENG STEP 1 4")
        cmd("TAP 48 160")  # SEL 关（下一次循环再开）
        time.sleep(0.1)

finally:
    cmd("SEQ APPLY STOP")
    cmd("KEY 0x40 down")
    cmd("KEY 0x01 down")
    cmd("KEY 0x01 up")
    cmd("KEY 0x40 up")
    cmd("STORE PROJ LOAD 3")
    cmd("STORE AUTO ON")
    cmd("UI seq")
    hash1 = cmd("STORE LIVEHASH").strip().splitlines()[-1]
    print(f"[probe] LIVEHASH 入口 {hash0} / 出口 {hash1}（相等 = 工作工程已还原）")
print("PROBE DONE")
