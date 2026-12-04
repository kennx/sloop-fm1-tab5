#!/usr/bin/env python3
"""5D-1a Task 3 设备核对：Sequencer 页鼓格手势与键盘（LOCAL 编辑；COMPANION 惰性）。对 FM-1 只读。

真值 = `SEQ DSTEP <step>`（on 位图 + lvl/rat）；像素探针假定 MONO（入口归一，收口还原）。工作工程在
诊断槽 3 拍快照、收口 LOAD（LIVEHASH 入口==出口）；autosave 场景内关、收口回入口值。
段：⓪ 入口 → ① TAP 点格切换 → ② UI CLICK（物理触摸 CLICKED 链）→ ③ 表头 / lane 名 / 键盘光标与
ENTER → ④ 长按拖画 → ⑤ 长按力度拖动 → ⑥ 长按不动 = 不改 → ⑦ 截屏 A + 像素 → ⑧ 普通拖动 = 横滚、
命中含滚动偏移、光标滚进视口（LEN 64）→ ⑨ 截屏 B（四档力度）→ ⑩ COMPANION 惰性 → 收口。
用法: python3 task-3-device.py PORT OUT_DIR
"""
import re
import sys
import time
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[4] / "scripts"
sys.path.insert(0, str(SCRIPTS / "inject"))
import inject  # noqa: E402

TICK = inject.UI_TICK_S
K_UP, K_ENTER, K_LEFT, K_DOWN, K_RIGHT = 0x3B, 0x3D, 0x4A, 0x4B, 0x4C
# 屏幕坐标 = 页面区坐标 + 72：表头 y 140..165，格 (step, lane) = x 64+64·step .. +63，y 166+34·lane .. +33
CW, RH = 64, 34


def cell(step: int, lane: int, dy: int = 0) -> tuple:
    return (96 + CW * step, 183 + RH * lane + dy)


def hdr(step: int) -> tuple:
    return (96 + CW * step, 153)


def lane_xy(lane: int) -> tuple:
    return (20, 183 + RH * lane)


def on_of(d: dict, lane: int) -> int:
    return (d["on"] >> lane) & 1


def lvl_of(d: dict, lane: int) -> int:
    return inject.dstep_bits(d["lvl"], lane)


def all_steps(s) -> list:
    return [inject.seq_dstep(s, i) for i in range(64)]


def key(s, code: int, ev: str, seq: str = None, label: str = "") -> None:
    s.cmd(f"KEY 0x{code:02X} {ev}")
    tail = rf'KEY 0x{code:02X} {ev} \S+ elapsed_us=\d+' + (rf' seq="{seq}"' if seq else "")
    s.expect(tail, label or f"KEY 0x{code:02X} {ev}" + (f' seq="{seq}"' if seq else ""))


def tap(s, xy: tuple, pattern: str, label: str) -> None:
    s.cmd(f"TAP {xy[0]} {xy[1]}")
    s.expect(pattern, label)


def wait_companion(s) -> None:
    inject.sync_wait(lambda: inject.sync_mode(s), lambda m: m["mode"] == "companion" and m["valid"] == 1
                     and m["stale"] == 0, 8.0)
    m = inject.sync_mode(s)
    (s.ok if m["mode"] == "companion" and m["valid"] == 1 else s.fail)(f"SYNC MODE companion ⇒ {m}")


def main() -> int:
    port, out = sys.argv[1], Path(sys.argv[2])
    s = inject.Session(port, out / "task-3-device.transcript.log", out, "5d1a-task3", "5d1a-task3", timeout=8.0)
    s.pass_log = []
    _ok = s.ok
    s.ok = lambda text: (s.pass_log.append(text), _ok(text))  # PASS 计数（Session 只计 FAIL）
    s.wait_ready()
    s.cmd("UI")
    entry_page = re.search(r"UI page=(\w+) \((\d+)\)", s.last).groups()
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    inject.ensure_stopped(s)
    entry_hash = inject.live_hash(s)
    resets0 = s.resets
    failed = False
    palette_entry = inject.palette_normalise(s)
    inject.store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO OFF\r?$", "⓪ STORE AUTO OFF（本场景免自动存档）")
    print(f"  [读数] 入口：页 {entry_page[0]}、选中轨 {entry_sel}、autosave={auto0}、LIVEHASH={entry_hash:08X}")

    def restore() -> None:
        try:
            s.cmd("SYNC MODE")
            if re.search(r"mode=companion", s.last):
                s.cmd("SYNC MODE local")
                s.expect(r"SYNC MODE mode=local", "收口：回 LOCAL")
        except inject.InjectError as e:
            s.ser.note(f"task3 收口回 LOCAL 失败：{e}")
        if s.resets != resets0:
            s.ser.note("task3 收口：本轮发生截屏复位——跳过还原，重跑会重新拍入口快照")
            return
        if "task3" in s.snapshots:
            try:
                inject.proj_snapshot_close(s, "task3", 3, "收口")
            except inject.InjectError as e:
                s.ser.note(f"task3 收口 LOAD 未完成：{e}")
                s.fail(f"收口 LOAD 未完成：{e}")
        try:
            inject.palette_restore(s, palette_entry)
        finally:
            try:
                if entry_sel != 3:
                    inject.select_track(s, entry_sel)
                s.cmd(f"UI {entry_page[0]}")
                s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "收口：回入口页")
            finally:
                try:
                    inject.store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF",
                                     r"^STORE AUTO (?:on|off)\r?$", "收口：autosave 回入口开关")
                except inject.InjectError as e:
                    s.ser.note(f"task3 收口 autosave 未恢复：{e}")

    try:
        inject.proj_snapshot_open(s, "task3", 3, "⓪ 工作工程快照")
        if entry_sel != 3:
            inject.select_track(s, 3)
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⓪ UI seq")
        s.cmd("ENG SNAP")
        len0 = int(re.search(r"trk k=3 .* len=(\d+)", s.last).group(1))
        hits = [i + 1 for i, d in enumerate(all_steps(s)) if d["on"]]
        print(f"  [读数] 鼓轨入口 LEN {len0}；入口有击打的步：{hits}")
        base = all_steps(s)
        (s.ok if len0 == 16 else s.fail)(f"⓪ 鼓轨入口 LEN=16（本脚本的坐标按 LEN 16 推导）")
        for st in (0, 1, 2, 3, 4, 5, 6, 15, 20, 30):
            (s.ok if base[st]["on"] == 0 else s.fail)(f"⓪ 步 {st + 1} 入口为空（脚本假定）")

        # ---------- ① TAP 点格 = 切换 ----------
        tap(s, cell(0, 0), r'TAP 96,183 page=20 -> SEQ drum step=1 lane=1 bit=1 CMD_DRUM_STEP_WRITE '
                           r'mask=0x0001 hint="STEP 1 KICK ON"', "① TAP 格 (S1, KICK) ⇒ 开")
        d = inject.seq_dstep(s, 0)
        (s.ok if d["on"] == 0x0001 and lvl_of(d, 0) == 0 and inject.dstep_bits(d["rat"], 0) == 0
         else s.fail)(f"① 真值 SEQ DSTEP 0：on={d['on']:04X} lvl(KICK)={lvl_of(d, 0)} rat={inject.dstep_bits(d['rat'], 0)}")
        s.cmd("STATE SNAP")
        s.expect(r"seq_status=1", "① STATE SNAP seq_status=1 (OK)")
        tap(s, cell(0, 0), r'TAP 96,183 page=20 -> SEQ drum step=1 lane=1 bit=0 CMD_DRUM_STEP_WRITE '
                           r'mask=0x0000 hint="STEP 1 KICK OFF"', "① 再点 ⇒ 关")
        (s.ok if inject.seq_dstep(s, 0)["on"] == 0 else s.fail)("① 真值：步 1 关")
        tap(s, cell(0, 0), r'bit=1 CMD_DRUM_STEP_WRITE mask=0x0001', "① ① 第三点 ⇒ 开（留在开）")

        # ---------- ② UI CLICK：物理触摸 CLICKED 链 ----------
        s.cmd(f"UI CLICK {cell(1, 0)[0]} {cell(1, 0)[1]}")
        s.expect(rf"UI CLICK x={cell(1, 0)[0]} y={cell(1, 0)[1]}", "② UI CLICK 格 (S2, KICK)")
        (s.ok if inject.seq_dstep(s, 1)["on"] == 0x0001 else s.fail)("② 真值：S2 KICK 开")
        s.cmd(f"UI CLICK {cell(1, 0)[0]} {cell(1, 0)[1]}")
        (s.ok if inject.seq_dstep(s, 1)["on"] == 0 else s.fail)("② 再点 ⇒ 关")

        # ---------- ③ 表头 / lane 名 / 键盘 ----------
        tap(s, hdr(3), r"TAP 288,153 page=20 -> SEQ header step=4", "③ TAP 表头步 4 ⇒ 选中步")
        tap(s, lane_xy(2), r"TAP 20,251 page=20 -> SEQ lane=3", "③ TAP lane 名 SNARE ⇒ 选中 lane")
        (s.ok if inject.seq_dstep(s, 3)["on"] == 0 else s.fail)("③ 表头 / lane 名不写引擎")
        key(s, K_DOWN, "down", "STEP 4 CLAP OFF", "③ ↓ ⇒ lane CLAP（光标提示）")
        key(s, K_DOWN, "up")
        key(s, K_ENTER, "down", "STEP 4 CLAP ON", "③ ENTER ⇒ 光标格开")
        key(s, K_ENTER, "up")
        d = inject.seq_dstep(s, 3)
        (s.ok if d["on"] == 0x0008 else s.fail)(f"③ 真值 SEQ DSTEP 3：on={d['on']:04X}（期望 0008 = CLAP）")
        key(s, K_UP, "down", "STEP 4 SNARE OFF", "③ ↑ ⇒ lane SNARE")
        key(s, K_UP, "up")
        key(s, K_ENTER, "down", "STEP 4 SNARE ON", "③ ENTER ⇒ SNARE 开")
        key(s, K_ENTER, "up")
        key(s, K_ENTER, "down", "STEP 4 SNARE OFF", "③ ENTER ⇒ SNARE 关")
        key(s, K_ENTER, "up")
        d = inject.seq_dstep(s, 3)
        (s.ok if d["on"] == 0x0008 else s.fail)(f"③ 真值：步 4 on={d['on']:04X}（只有 CLAP）")
        key(s, K_LEFT, "down", "STEP 3 SNARE OFF", "③ ← ⇒ 步 3")
        key(s, K_LEFT, "up")
        key(s, K_RIGHT, "down", "STEP 4 SNARE OFF", "③ → ⇒ 步 4")
        key(s, K_RIGHT, "up")
        for want in ("STEP 3 SNARE OFF", "STEP 2 SNARE OFF", "STEP 1 SNARE OFF", "STEP 16 SNARE OFF"):
            key(s, K_LEFT, "down", want, f"③ ← 环绕：{want}")
            key(s, K_LEFT, "up")
        key(s, K_UP, "down", "STEP 16 KICK2 OFF", "③ ↑ ⇒ lane KICK2")
        key(s, K_UP, "up")
        key(s, K_UP, "down", "STEP 16 KICK OFF", "③ ↑ ⇒ lane KICK")
        key(s, K_UP, "up")
        key(s, K_UP, "down", "STEP 16 BELL OFF", "③ ↑ 从 lane 0 环绕到 BELL")
        key(s, K_UP, "up")

        # ---------- ④ 长按空格 + 拖画（进入新格即置 on，不插值） ----------
        x0, y0 = cell(4, 4)
        x1, _ = cell(6, 4)
        inject.ui_drag(s, x0, y0, x1, y0, 6, hold=450, label="④ 长按 (S5, HAT) 拖到 (S7, HAT)")
        for st in (4, 5, 6):
            d = inject.seq_dstep(s, st)
            (s.ok if on_of(d, 4) == 1 and lvl_of(d, 4) == 0 else s.fail)(
                f"④ 真值 SEQ DSTEP {st}：HAT on={on_of(d, 4)} lvl={lvl_of(d, 4)}")
        (s.ok if inject.seq_dstep(s, 7)["on"] == 0 else s.fail)("④ 终点格 (S8) 未进入 ⇒ 不写")
        # 回拖不擦（拖画只置 on）
        inject.ui_drag(s, cell(7, 4)[0] - 8, y0, cell(5, 4)[0], y0, 3, hold=450, label="④ 长按 (S8) 回拖到 (S6)")
        (s.ok if all(inject.seq_dstep(s, st)["on"] & 0x0010 for st in (5, 6, 7)) else s.fail)(
            "④ 回拖：S6/S7 保持 on、S8 置 on（拖画不擦）")

        # ---------- ⑤ 长按亮格 + 上下拖 = 力度（每档 30px；档序 GHOST→SOFT→NORM→HARD） ----------
        x, y = cell(4, 4)
        inject.ui_drag(s, x, y, x, y - 30, 3, hold=450, label="⑤ 长按 (S5, HAT) 上拖 30px")
        (s.ok if lvl_of(inject.seq_dstep(s, 4), 4) == 3 else s.fail)(
            f"⑤ 真值：NORM 上拖 30 ⇒ HARD（lvl={lvl_of(inject.seq_dstep(s, 4), 4)}）")
        inject.ui_drag(s, x, y, x, y + 60, 4, hold=450, label="⑤ 长按下拖 60px")
        (s.ok if lvl_of(inject.seq_dstep(s, 4), 4) == 2 else s.fail)(
            f"⑤ 真值：HARD 下拖 60 ⇒ SOFT（lvl={lvl_of(inject.seq_dstep(s, 4), 4)}）")
        inject.ui_drag(s, x, y, x, y + 30, 3, hold=450, label="⑤ 长按下拖 30px")
        (s.ok if lvl_of(inject.seq_dstep(s, 4), 4) == 1 else s.fail)(
            f"⑤ 真值：SOFT 下拖 30 ⇒ GHOST（lvl={lvl_of(inject.seq_dstep(s, 4), 4)}）")
        inject.ui_drag(s, x, y, x, y + 90, 5, hold=450, label="⑤ GHOST 再下拖 90px（钳在 GHOST）")
        (s.ok if lvl_of(inject.seq_dstep(s, 4), 4) == 1 else s.fail)("⑤ 真值：GHOST 下拖 ⇒ 仍 GHOST（钳位）")
        inject.ui_drag(s, x, y, x, y - 10, 2, hold=450, label="⑤ 上拖 10px（不足一档）")
        (s.ok if lvl_of(inject.seq_dstep(s, 4), 4) == 1 else s.fail)("⑤ 真值：不足 30px 不换档")
        inject.ui_drag(s, x, y, x, y - 90, 5, hold=450, label="⑤ 上拖 90px")
        (s.ok if lvl_of(inject.seq_dstep(s, 4), 4) == 3 else s.fail)(
            f"⑤ 真值：GHOST 上拖 90 ⇒ HARD（lvl={lvl_of(inject.seq_dstep(s, 4), 4)}）")
        d4 = inject.seq_dstep(s, 4)
        (s.ok if on_of(d4, 4) == 1 and inject.dstep_bits(d4["rat"], 4) == 0 and d4["on"] == 0x0010
         else s.fail)(f"⑤ 力度拖动不动 on/rat：on={d4['on']:04X} rat={inject.dstep_bits(d4['rat'], 4)}")
        # 给截屏 B 备两档：S6 GHOST、S7 SOFT
        inject.ui_drag(s, cell(5, 4)[0], y, cell(5, 4)[0], y + 60, 4, hold=450, label="⑤ (S6, HAT) 下拖 60 ⇒ GHOST")
        inject.ui_drag(s, cell(6, 4)[0], y, cell(6, 4)[0], y + 30, 3, hold=450, label="⑤ (S7, HAT) 下拖 30 ⇒ SOFT")
        lv = [lvl_of(inject.seq_dstep(s, st), 4) for st in (4, 5, 6)]
        (s.ok if lv == [3, 1, 2] else s.fail)(f"⑤ 截屏前真值 S5/S6/S7 HAT lvl = {lv}（期望 HARD/GHOST/SOFT）")

        # ---------- ⑥ 长按不动 = 不改（力度拖动零档 = 无写，也不是点击） ----------
        before = all_steps(s)
        inject.ui_lpress(s, x, y, 600, label="⑥ 长按亮格 (S5, HAT) 600ms 不动")
        inject.ui_lpress(s, cell(8, 8)[0], cell(8, 8)[1], 600, label="⑥ 长按空格 (S9, OPEN) 600ms 不动（拖画首格置 on）")
        after = all_steps(s)
        diff = [i for i in range(64) if (before[i]["on"], before[i]["lvl"]) != (after[i]["on"], after[i]["lvl"])]
        (s.ok if diff == [8] and on_of(after[8], 8) == 1 else s.fail)(
            f"⑥ 长按不动：亮格不变、空格只有首格置 on（变化步 {[i + 1 for i in diff]}）")

        # ---------- ⑦ 截屏 A：点亮 / 光标 / 选中表头 / 状态行提示 ----------
        tap(s, cell(0, 0), r'TAP 96,183 page=20 -> SEQ drum step=1 lane=1 bit=0 .* hint="STEP 1 KICK OFF"',
            "⑦ 再点 S1 ⇒ 关")
        # 点格会把光标带到该格：截屏前再把光标放回 S4 × SNARE
        tap(s, hdr(3), r"TAP 288,153 page=20 -> SEQ header step=4", "⑦ TAP 表头步 4")
        tap(s, lane_xy(2), r"TAP 20,251 page=20 -> SEQ lane=3", "⑦ TAP lane SNARE")
        time.sleep(0.1)
        img = s.capture("taps")
        s.probe(img, "⑦ S8 HAT NORM 亮格（轨色 80%）", *cell(7, 4), (184, 88, 24))
        s.probe(img, "⑦ S1 KICK 已关 = 组底色", *cell(0, 0), inject.C_PANEL)
        s.probe(img, "⑦ S3 KICK 空格 = 组底色", *cell(2, 0), inject.C_PANEL)
        s.probe(img, "⑦ S5 HAT HARD 亮格（轨色 100%）", *cell(4, 4), inject.C_ORANGE)
        s.probe(img, "⑦ 表头步 4 = 选中底", hdr(3)[0] - 24, 142, inject.C_PANEL_SEL, tol=8)
        s.probe(img, "⑦ 表头步 1 = 普通组底", hdr(0)[0] - 24, 142, inject.C_PANEL, tol=8)
        s.probe(img, "⑦ 光标描边（S4 × SNARE，格上缘 2px 白）", cell(3, 2)[0], cell(3, 2)[1] - 17 + 1,
                inject.C_TEXT)
        s.probe(img, "⑦ 非光标亮格上缘 = 格间缝（页面底）", cell(1, 0)[0], cell(1, 0)[1] - 17 + 1, inject.C_BG)
        s.probe_region(img, "⑦ 状态行提示文字（UI_TEXT 墨点）", (900, 72 + 18, 1264, 72 + 50), inject.C_TEXT,
                       tol=16, min_count=40)
        n_err = inject.count_region(img, (900, 72 + 18, 1264, 72 + 50), inject.C_ERROR, 16)
        (s.ok if n_err == 0 else s.fail)(f"⑦ 状态行错误色像素 {n_err}（期望 0）")

        # ---------- ⑧ 普通拖动 = 横滚；命中含滚动偏移；光标滚进视口（LEN 64） ----------
        s.cmd("SEQ PATTERN LENGTH 3 1")
        s.expect(r"SEQ PATTERN LENGTH track=3 arg=1 OK", "⑧ LEN ×2")
        s.cmd("SEQ PATTERN LENGTH 3 1")
        s.expect(r"SEQ PATTERN LENGTH track=3 arg=1 OK", "⑧ LEN ×2 ⇒ 64")
        s.cmd("ENG SNAP")
        s.expect(r"trk k=3 .* len=64 ", "⑧ 鼓轨 LEN 64")
        pre = all_steps(s)
        inject.ui_drag(s, 1100, 420, 260, 420, 12, label="⑧ 普通拖动（长按前）1100→260")
        scrolled = all_steps(s)
        (s.ok if scrolled == pre else s.fail)("⑧ 普通拖动只滚屏：64 步逐字节不变")
        # 滚动 840px 后屏幕 x=504 ⇒ 列 (504−64+840)/64 = 20 ⇒ 步 21
        want20 = scrolled[20]["on"] | 0x0004  # LEN ×2 把 S5..S7 的 HAT 复制到了 S21..S23
        tap(s, (504, 183 + RH * 2),
            rf"TAP 504,251 page=20 -> SEQ drum step=21 lane=3 bit=1 CMD_DRUM_STEP_WRITE mask=0x{want20:04X} ",
            "⑧ 滚动后 TAP (504,251) ⇒ 步 21 SNARE（命中含滚动偏移）")
        (s.ok if inject.seq_dstep(s, 20)["on"] == want20 else s.fail)(
            f"⑧ 真值 SEQ DSTEP 20：on={inject.seq_dstep(s, 20)['on']:04X}（期望 {want20:04X}）")
        now = all_steps(s)
        changed = [i + 1 for i in range(64) if scrolled[i] != now[i]]
        (s.ok if changed == [21] else s.fail)(f"⑧ 滚动态下只改了步 21（变化步 {changed}）")
        inject.ui_drag(s, 260, 420, 1100, 420, 12, label="⑧ 拖回最左")
        tap(s, hdr(0), r"TAP 96,153 page=20 -> SEQ header step=1", "⑧ TAP 表头步 1（滚回 0 后 x=96 ⇒ 列 0）")
        (s.ok if inject.seq_dstep(s, 0)["on"] == scrolled[0]["on"] else s.fail)("⑧ 表头 TAP 不写引擎")
        n_keys = 0
        for _ in range(3):  # 3 批 × 5 键 + 末批 4 键 = 19；小批次免得一行被别的输出插断
            lines = [f"KEY 0x{K_RIGHT:02X} {ev}" for _ in range(5) for ev in ("down", "up")]
            s.cmd_batch(lines, timeout=8.0)
            n_keys += len(re.findall(r"KEY 0x4C down right", s.last))  # 回显行（输入回显里还有一份 "KEY 0x4C down"）
        s.cmd_batch([f"KEY 0x{K_RIGHT:02X} {ev}" for _ in range(4) for ev in ("down", "up")], timeout=8.0)
        n_keys += len(re.findall(r"KEY 0x4C down right", s.last))
        (s.ok if n_keys == 19 else s.fail)(f"⑧ → ×19（光标到步 20，列右缘 1280 超出视口）回显 {n_keys}/19")
        time.sleep(0.3)  # 等 30ms UI 拍落地（滚进视口在 update 里做；TAP 自己不触发 update）
        # 滚进视口 64px 后屏幕 x=96 ⇒ 列 (96−64+64)/64 = 1 ⇒ 步 2；没滚的话是步 1
        s.cmd(f"TAP 96 183")
        s.expect(r"TAP 96,183 page=20 -> SEQ drum step=2 lane=1 ", "⑧ 光标滚进视口后 x=96 ⇒ 步 2（滚动 64px）")
        (s.ok if inject.seq_dstep(s, 1)["on"] == 0x0001 and inject.seq_dstep(s, 0)["on"] == scrolled[0]["on"]
         else s.fail)("⑧ 真值：步 2 KICK 开、步 1 未动（没滚的话点到的是步 1）")

        # ---------- ⑨ 截屏 B：四档力度（滚回 0） ----------
        inject.ui_drag(s, 1100, 420, 1100 - 64, 420, 2, label="⑨ 拖回最左（滚 64 → 0）")
        s.cmd("SEQ PATTERN LENGTH 3 -1")
        s.expect(r"SEQ PATTERN LENGTH track=3 arg=-1 OK", "⑨ LEN ÷2")
        s.cmd("SEQ PATTERN LENGTH 3 -1")
        s.expect(r"SEQ PATTERN LENGTH track=3 arg=-1 OK", "⑨ LEN ÷2 ⇒ 16")
        s.cmd("ENG SNAP")
        s.expect(r"trk k=3 .* len=16 ", "⑨ 鼓轨 LEN 回 16")
        inject.ui_drag(s, 1100, 420, 1100 - 64, 420, 2, label="⑨ 拖回最左")
        tap(s, hdr(0), r"TAP 96,153 page=20 -> SEQ header step=1", "⑨ LEN 16、滚动 0：x=96 ⇒ 表头步 1")
        time.sleep(0.1)
        img = s.capture("levels")
        s.probe(img, "⑨ S5 HAT HARD", *cell(4, 4), inject.C_ORANGE)
        s.probe(img, "⑨ S6 HAT GHOST（40%）", *cell(5, 4), (104, 61, 29))
        s.probe(img, "⑨ S7 HAT SOFT（60%）", *cell(6, 4), (144, 75, 27))
        s.probe(img, "⑨ S8 HAT NORM", *cell(7, 4), (184, 88, 24))

        # ---------- ⑩ COMPANION：鼓格惰性（对 FM-1 只读） ----------
        fm_pre = inject.fm1_capture(s, out / "task-3-fm1-pre.txt")
        print(f"  [读数] FM-1 选中轨 T{fm_pre['sel'] + 1}（COMPANION 下 SEQ 页显示的是它）")
        s.cmd("SYNC MODE companion")
        s.expect(r"SYNC MODE mode=companion", "⑩ SYNC MODE companion")
        wait_companion(s)
        local_pre = all_steps(s)
        st0 = inject.sync_stats(s)
        ev0 = inject.fm1_events(s)
        drum_view = fm_pre["sel"] == 3
        if drum_view:
            tap(s, cell(2, 0), r'TAP 160,183 page=20 -> SEQ drum step=3 lane=1 bit=0 ERR rejected mask=0x0000 '
                               r'hint="NOT AVAILABLE IN COMPANION"', "⑩ COMPANION TAP 格 ⇒ 被拒")
        else:
            # 合成轨：格没有手势（卷帘 5D-1b）⇒ miss，同样不发任何命令
            tap(s, cell(2, 0), r"TAP miss 224,183 page=20", "⑩ COMPANION（FM-1 在合成轨）TAP 格 ⇒ miss")
        s.cmd("UI CLICK 160 183")
        s.expect(r"UI CLICK x=160 y=183", "⑩ COMPANION UI CLICK 格（物理触摸链）")
        (s.ok if all_steps(s) == local_pre else s.fail)("⑩ COMPANION：本地 64 步逐字节不变")
        key(s, K_ENTER, "down", "NOT AVAILABLE IN COMPANION" if drum_view else None,
            "⑩ COMPANION ENTER ⇒ 拒绝提示")
        key(s, K_ENTER, "up")
        inject.ui_lpress(s, cell(1, 0)[0], cell(1, 0)[1], 600, label="⑩ COMPANION 长按格")
        inject.ui_drag(s, cell(1, 0)[0], cell(1, 0)[1], cell(1, 0)[0], cell(1, 0)[1] - 60, 3, hold=450,
                       label="⑩ COMPANION 长按拖动")
        time.sleep(0.1)
        (s.ok if all_steps(s) == local_pre else s.fail)("⑩ COMPANION：TAP / CLICK / ENTER / 长按 / 长按拖动后本地 64 步不变")
        st1 = inject.sync_wait_queue(s)
        (s.ok if st1["enqueued"] == st0["enqueued"] else s.fail)(
            f"⑩ SYNC STATS enqueued {st0['enqueued']} == {st1['enqueued']}（没有向 FM-1 入队）")
        ev1 = inject.fm1_events(s)
        (s.ok if (ev1["changed"], ev1["reload"], ev1["step_changed"]) == (ev0["changed"], ev0["reload"], ev0["step_changed"])
         else s.fail)(f"⑩ FM1 EVENTS changed/reload/step_changed {ev0} → {ev1}")
        img = s.capture("companion")
        if drum_view:
            s.probe_region(img, "⑩ 状态行拒绝提示（UI_ERROR 墨点）", (900, 72 + 18, 1264, 72 + 50), inject.C_ERROR,
                           tol=16, min_count=40)
        s.cmd("SYNC MODE local")
        s.expect(r"SYNC MODE mode=local", "⑩ SYNC MODE local")
        time.sleep(0.3)
        bad = inject.fm1_diff(s, fm_pre)
        (s.ok if not bad else s.fail)("⑩ FM-1 事后逐项核对 == 事前捕获" + ("" if not bad else f"（不符 {bad}）"))
    except inject.InjectError as e:
        s.ser.note(f"task3 异常终止: {e}")
        print(f"[FAIL] task3: {e}")
        failed = True
    finally:
        restore()
        s.ser.close()
    n_pass = sum(1 for line in s.pass_log if line)
    print(f"[{'PASS' if not s.failures and not failed else 'FAIL'}] task3: {n_pass} PASS / {s.failures} FAIL")
    return 1 if s.failures or failed else 0


if __name__ == "__main__":
    sys.exit(main())
