#!/usr/bin/env python3
"""5D-1a Task 1 设备只读核对（注入原语 + view 步读口）；不写 FM-1。

固件含 TEMP 诊断（`UI STEPV <track> <idx>` = view 步读口转储、`UI TMPEV on|off|read` = 给活动屏的全部对象挂
LVGL 事件计数），提交前删除。步骤：
  0 复位取启动日志 → ① FM-1 写前捕获 → ② Device 页 `UI LPRESS 1108 611 600`（模式按钮长按）→ 读模式
  → ③ 若切到了 COMPANION：在 COMPANION 下核对 view 步读口 == `SYNC STEPS/MICRO/FILL/LOCKS` → 点按钮切回 LOCAL
  → ④ Device 页 `UI DRAG`（按钮 → 空白）不切模式 → ⑤ LOCAL 下 view 步读口 == `ENG STEP` / `SEQ DSTEP` /
  `SEQ LOCK LIST` → ⑥ SOUND 仪表盘上 DRAG 真的滚动（PRESSING 路径）→ ⑦ FM-1 事后捕获逐项核对。
用法: python3 task-1-device.py PORT OUT_DIR
"""
import re
import sys
import time
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[4] / "scripts"
sys.path.insert(0, str(SCRIPTS / "inject"))
import inject  # noqa: E402

MODE_BTN = (1108, 611)
EMPTY = (300, 300)
SAMPLE_IDX = (0, 1, 3, 4, 7, 8, 15, 16, 17, 31, 32, 33, 47, 48, 62, 63)


def main() -> int:
    port, out = sys.argv[1], Path(sys.argv[2])
    s = inject.Session(port, out / "task-1-tempfw-device.transcript.log", out, "5d1a-task1", "5d1a-task1", timeout=8.0)
    s.wait_ready()

    # 0 启动日志（含 BSP 批次探测行）
    s.reboot()
    (out / "task-1-tempfw-boot.log").write_text(s.boot_text)
    board = re.search(r"Discovered board version .*", s.boot_text)
    (s.ok if board else s.fail)(f"启动日志：{board.group(0) if board else '无 Discovered board version 行'}")
    (s.ok if re.search(r"App version:\s+\S+", s.boot_text) else s.fail)(
        f"App version: {s.boot_version()}")
    (s.ok if not re.search(r"Guru Meditation|abort\(\) was called|Backtrace:", s.boot_text) else s.fail)(
        "启动日志无 fatal / abort / backtrace")
    s.cmd("UI")
    entry_page = re.search(r"UI page=(\w+) \(\d+\)", s.last).group(1)
    print(f"  [读数] 入口页 {entry_page}")

    # ① FM-1 写前捕获
    deadline = time.monotonic() + 15
    while True:
        s.cmd("FM1 STATUS")
        if re.search(r"^FM1 STATUS link=ready .*info=yes", s.last, re.MULTILINE):
            break
        if time.monotonic() > deadline:
            s.fail(f"FM-1 链路未就绪：{s.last.strip()[-120:]!r}")
            return 1
        time.sleep(0.5)
    orig = inject.fm1_capture(s, out / "task-1-tempfw-fm1-pre.txt")
    s.ok(f"FM-1 写前捕获 {orig['path'].name}：sel={orig['sel']} mix={orig['mix']}")

    s.cmd("UI device")
    s.expect(r"UI page=device \(19\)", "切到 Device 页")
    s.cmd("UI STEPV 0 0")
    temp = "UISTEPV track=0 idx=0 " in s.last  # TEMP 诊断在（带 TEMP 的固件）才做步读口 / 事件计数核对
    print(f"  [读数] TEMP 诊断（UI STEPV / UI TMPEV）：{'在' if temp else '不在（最终固件）'}")
    before = inject.sync_mode(s)
    if before["mode"] != "local":  # 上一轮中断留下的模式：先归一到开机态（只动 Tab5 本地）
        s.cmd("SYNC MODE local")
        s.expect(r"SYNC MODE mode=local", "入口模式归一到 local")
        before = inject.sync_mode(s)
    s.ok(f"入口模式 {before}")

    # ② 长按模式按钮
    if temp:
        s.cmd("UI TMPEV on")
        s.expect(r"UITMPEV on ok", "挂事件计数")
    inject.ui_lpress(s, *MODE_BTN, 600, label="UI LPRESS 模式按钮 600ms")
    if temp:
        s.cmd("UI TMPEV")
        s.expect(r"UITMPEV PRESSED=1 PRESSING=2 LONG_PRESSED=1 LONG_PRESSED_REPEAT=0 RELEASED=1 SHORT_CLICKED=0 CLICKED=1 ",
                 "长按 600ms ⇒ PRESSED=1 PRESSING=2 LONG_PRESSED=1 RELEASED=1 SHORT_CLICKED=0 CLICKED=1")
        s.note_ev = s.last.strip()
    after_l = inject.sync_mode(s)
    if temp:
        print(f"  [读数] LPRESS 600ms 事件：{s.note_ev.splitlines()[-2] if 'sloop>' in s.note_ev else s.note_ev}")
    print(f"  [读数] LPRESS 后模式：{after_l}")
    s.cmd("STATE SNAP")
    page_after = re.search(r"STATE SNAP page=(\d+)", s.last)
    toggled = after_l["mode"] != before["mode"]
    (s.ok if page_after and page_after.group(1) == "19" else s.fail)("LPRESS 后仍在 Device 页")

    def check_stepview(mode: str, sel: int) -> None:
        """view 步读口对照（TEMP `UI STEPV`）：COMPANION 用 SYNC STEPS/MICRO/FILL/LOCKS，LOCAL 用 ENG STEP /
        SEQ DSTEP / SEQ LOCK LIST。"""
        n_cmp = 0
        for track in range(4):
            s.cmd(f"UI STEPV {track} 0")
            m = re.search(r"UISTEPV track=(\d+) idx=0 mode=(\w+) valid=(\d) len=(\d+) ", s.last)
            if m is None:
                s.fail(f"UISTEPV track={track} 无回显：{s.last.strip()[-120:]!r}")
                continue
            valid, length = int(m.group(3)), int(m.group(4))
            if mode == "companion":
                want_valid = 1 if track == sel else 0
                (s.ok if valid == want_valid else s.fail)(
                    f"[{mode}] steps_valid(track={track}) = {valid}（期望 {want_valid}）")
                s.cmd("SYNC LIVE")
                lm = re.search(r"^SYNC LIVE T%d step=\d+ len=(\d+)" % track, s.last, re.MULTILINE)
                want_len = int(lm.group(1)) if lm else -1
                (s.ok if length == want_len else s.fail)(
                    f"[{mode}] seq_len(track={track}) = {length}（SYNC LIVE len={want_len}）")
                if track == sel:
                    s.cmd("SYNC STEPS")
                    print(f"  [读数] [companion] {s.last.strip().splitlines()[0]}")
            else:
                s.cmd("ENG SNAP")
                em = re.search(r"^ENG SNAP trk k=%d .*?len=(\d+)" % track, s.last, re.MULTILINE)
                (s.ok if valid == 1 and em and length == int(em.group(1)) else s.fail)(
                    f"[{mode}] LOCAL steps_valid={valid} seq_len={length}（ENG SNAP len={em.group(1) if em else '?'}）")
            if mode == "companion" and track != sel:
                s.cmd(f"UI STEPV {track} 3")
                if re.search(r"UISTEPV track=%d idx=3 .*step=0 micro=0\(0\) fill=0\(0{32}\) locks=0" % track, s.last):
                    s.ok(f"[{mode}] 非选中轨 track={track}：step/micro/fill/locks 全部不可用（step=0）")
                else:
                    s.fail(f"[{mode}] 非选中轨 track={track} 读口未回 false/0：{s.last.strip()[-160:]!r}")
                continue
            for idx in SAMPLE_IDX:
                s.cmd(f"UI STEPV {track} {idx}")
                line = re.search(r"^UISTEPV track=%d idx=%d (.*)$" % (track, idx), s.last, re.MULTILINE)
                if line is None:
                    s.fail(f"UISTEPV track={track} idx={idx} 无回显")
                    continue
                got = line.group(1)
                micro = re.search(r"micro=(-?\d+)\((\d)\)", got)
                fillm = re.search(r"fill=(\d)\(([0-9A-F]{32})\)", got)
                if mode == "companion":
                    s.cmd(f"SYNC STEPS {idx}")
                    t = re.search(r"SYNC STEPS idx=%d (.*)" % idx, s.last)
                    s.cmd("SYNC MICRO")
                    tm = re.search(r"^SYNC MICRO valid=1 current=1 track=\d+ sel=\d+ ([\d,-]+)", s.last, re.MULTILINE)
                    micros = tm.group(1).split(",") if tm else []
                    s.cmd("SYNC FILL")
                    tf = re.search(r"^SYNC FILL valid=1 current=1 track=\d+ sel=\d+ ([\d,]+)", s.last, re.MULTILINE)
                    fills = tf.group(1).split(",") if tf else []
                    want_micro, want_fill = int(micros[idx]), int(fills[idx])
                    cond = int(fillm.group(2)[2 * (idx // 4):2 * (idx // 4) + 2], 16) >> (2 * (idx % 4)) & 3
                    (s.ok if micro and int(micro.group(1)) == want_micro else s.fail)(
                        f"[{mode}] T{track} micro[{idx}] = {micro.group(1) if micro else '?'}（SYNC {want_micro}）")
                    (s.ok if fillm and cond == want_fill else s.fail)(
                        f"[{mode}] T{track} fill[{idx}] = {cond}（SYNC {want_fill}）")
                    if track == 3:
                        d = re.search(r"on=0x([0-9A-F]{4}) lvl=([\d,]+) rat=([\d,]+)", t.group(1) if t else "")
                        v = re.search(r"drum on=([0-9A-F]{4}) lvl=([0-9A-F,]+) rat=([0-9A-F,]+)", got)
                        lv = [int(x) for x in d.group(2).split(",")]
                        ra = [int(x) for x in d.group(3).split(",")]
                        packed = lambda a: ",".join(f"{(a[4 * b] | a[4 * b + 1] << 2 | a[4 * b + 2] << 4 | a[4 * b + 3] << 6):02X}" for b in range(4))  # noqa: E731
                        same = d and v and int(d.group(1), 16) == int(v.group(1), 16) and \
                            v.group(2) == packed(lv) and v.group(3) == packed(ra)
                        (s.ok if same else s.fail)(f"[{mode}] T3 鼓步[{idx}] on/lvl/rat == SYNC STEPS")
                    else:
                        v = re.search(r"synth n=(\d+) note=([\d,]+) time=(\d+) flags=(\d+) vel=(\d+) lvl=(\d+) rat=(\d+)", got)
                        tt = re.search(r"n=(\d+) note=([\d,]+) time=(\d+) flags=(\d+) vel=(\d+) lvl=([\d,]+) rat=([\d,]+)", t.group(1) if t else "")
                        unpk = lambda x: sum(int(a) << (2 * i) for i, a in enumerate(x.split(",")))  # noqa: E731
                        same = v and tt and v.groups()[:5] == tt.groups()[:5] and int(v.group(6)) == unpk(tt.group(6)) \
                            and int(v.group(7)) == unpk(tt.group(7))
                        (s.ok if same else s.fail)(f"[{mode}] T{track} 合成步[{idx}] == SYNC STEPS")
                else:
                    if track == 3:
                        s.cmd(f"SEQ DSTEP {idx}")
                        d = re.search(r"SEQ DSTEP step=%d on=([0-9A-F]{2}),([0-9A-F]{2}) lvl=([0-9A-F]{2}(?:,[0-9A-F]{2}){3}) "
                                      r"rat=([0-9A-F]{2}(?:,[0-9A-F]{2}){3})" % idx, s.last)
                        v = re.search(r"drum on=([0-9A-F]{4}) lvl=([0-9A-F,]+) rat=([0-9A-F,]+)", got)
                        same = d and v and int(v.group(1), 16) == (int(d.group(2), 16) << 8) | int(d.group(1), 16) \
                            and v.group(2).lower() == d.group(3).lower() and v.group(3).lower() == d.group(4).lower()
                        (s.ok if same else s.fail)(f"[{mode}] T3 鼓步[{idx}] == SEQ DSTEP")
                    else:
                        t = inject.eng_step(s, track, idx)
                        v = re.search(r"synth n=(\d+) note=([\d,]+) time=(\d+) flags=(\d+) vel=(\d+) lvl=(\d+) rat=(\d+)", got)
                        same = v and (int(v.group(1)), v.group(2), int(v.group(3)), int(v.group(4)), int(v.group(5)),
                                      int(v.group(6)), int(v.group(7))) == \
                            (t["n"], f"{t['note0']},{t['note1']},{t['note2']},{t['note3']}", t["time"], t["flags"],
                             t["vel"], t["lvl"], t["rat"])
                        (s.ok if same else s.fail)(f"[{mode}] T{track} 合成步[{idx}] == ENG STEP")
                        (s.ok if micro and int(micro.group(1)) == t["micro"] else s.fail)(
                            f"[{mode}] T{track} micro[{idx}] = {micro.group(1) if micro else '?'}（ENG {t['micro']}）")
                        cond = int(fillm.group(2)[2 * (idx // 4):2 * (idx // 4) + 2], 16) >> (2 * (idx % 4)) & 3
                        (s.ok if cond == t["fill"] else s.fail)(
                            f"[{mode}] T{track} fill[{idx}] = {cond}（ENG {t['fill']}）")
                n_cmp += 1
            s.cmd(f"UI STEPV {track} 0")
            lk = re.findall(r" (\d+):(-?\d+):(-?\d+)", re.search(r"locks=(\d+)(.*)", s.last).group(2))
            if mode == "companion":
                s.cmd("SYNC LOCKS")
                want = sorted((int(a), int(b), int(c)) for a, b, c in
                              re.findall(r"^SYNC LOCKS \d+ step=(\d+) param=(\d+) val=(-?\d+)", s.last, re.MULTILINE))
            else:
                _, want = inject.seq_locks(s, track)
                want = sorted(want)
            (s.ok if sorted(tuple(int(x) for x in l) for l in lk) == want else s.fail)(
                f"[{mode}] T{track} 锁表 {len(lk)} 条 == 真值 {len(want)} 条")
        print(f"  [读数] [{mode}] 步对照 {n_cmp} 步/轨 × 4 轨（抽样下标 {SAMPLE_IDX}）")

    # ③ COMPANION 下的读口核对（LPRESS 切过去就直接用；否则经 SYNC MODE 切，事后切回）
    switched_by_cmd = False
    if not toggled:
        s.cmd("SYNC MODE companion")
        s.expect(r"SYNC MODE mode=companion", "SYNC MODE companion（只读初载）")
        switched_by_cmd = True
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        st = inject.sync_mode(s)
        s.cmd("SYNC STEPS 0")
        if st["valid"] == 1 and re.search(r"SYNC STEPS valid=1 current=1 ", s.last):
            break
        time.sleep(0.3)
    live = inject.sync_live(s)
    s.ok(f"COMPANION 快照 valid={st['valid']} steps current=1 sel={live['sel']}")
    if temp:
        check_stepview("companion", live["sel"])
    # 切回 LOCAL：LPRESS 切过去的用一次 `UI CLICK`（走同一按钮），SYN C MODE 切的用 SYNC MODE
    if switched_by_cmd:
        s.cmd("SYNC MODE local")
        s.expect(r"SYNC MODE mode=local", "SYNC MODE local 还原")
    else:
        inject.mixer_click(s, MODE_BTN, "UI CLICK 模式按钮切回")
        s.cmd("SYNC MODE")
        s.expect(r"SYNC MODE mode=local", "LPRESS 切过去后 UI CLICK 切回 LOCAL")
    if temp:
        s.cmd("UI TMPEV off")
        s.expect(r"UITMPEV off ok", "摘事件计数")
        check_stepview("local", -1)  # ⑤ LOCAL 读口核对

    # ④ DRAG（按钮 → 空白）不切模式
    if temp:
        s.cmd("UI TMPEV on")
        s.expect(r"UITMPEV on ok", "挂事件计数（DRAG）")
    inject.ui_drag(s, *MODE_BTN, *EMPTY, 8, label="UI DRAG 模式按钮 → 空白")
    if temp:
        s.cmd("UI TMPEV")
        s.note_ev = s.last.strip()
        s.expect(r"UITMPEV PRESSED=1 PRESSING=9 LONG_PRESSED=0 LONG_PRESSED_REPEAT=0 RELEASED=1 SHORT_CLICKED=1 CLICKED=1 "
                 r"PRESS_LOST=0", "DRAG ⇒ PRESSED=1 PRESSING=9(1+8 段) LONG_PRESSED=0 RELEASED=1 CLICKED=1 PRESS_LOST=0")
    after_d = inject.sync_mode(s)
    if temp:
        print(f"  [读数] DRAG 事件：{s.note_ev.splitlines()[-2] if 'sloop>' in s.note_ev else s.note_ev}")
    (s.ok if after_d["mode"] == before["mode"] else s.fail)(f"DRAG 后模式不变：{after_d}")
    # ④b 空白区长按：overlay 收到 PRESSED / LONG_PRESSED / CLICKED，但页面动作不触发（模式、STATE 不变）
    s.cmd("STATE SNAP")
    snap0 = s.last
    if temp:
        s.cmd("UI TMPEV")
    inject.ui_lpress(s, *EMPTY, 600, label="UI LPRESS 空白区 600ms")
    if temp:
        s.cmd("UI TMPEV")
        s.note_ev = s.last.strip()
        s.expect(r"UITMPEV PRESSED=1 PRESSING=2 LONG_PRESSED=1 LONG_PRESSED_REPEAT=0 RELEASED=1 SHORT_CLICKED=0 CLICKED=1 "
                 r"PRESS_LOST=0", "空白区长按 ⇒ PRESSED=1 LONG_PRESSED=1 CLICKED=1（发给了 overlay）")
        print(f"  [读数] 空白区 LPRESS 事件：{s.note_ev.splitlines()[-2] if 'sloop>' in s.note_ev else s.note_ev}")
    s.cmd("STATE SNAP")
    (s.ok if s.last == snap0 else s.fail)("空白区 LPRESS 后 STATE SNAP 逐字不变")
    after_e = inject.sync_mode(s)
    (s.ok if after_e["mode"] == before["mode"] else s.fail)(f"空白区 LPRESS 后模式不变：{after_e}")
    if temp:
        s.cmd("UI TMPEV off")

    # ⑥ SOUND 仪表盘上 DRAG 真的滚动
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "切到 SOUND 页")
    y0, ymax = inject.sound_scroll(s)
    if ymax <= y0:
        s.warn(f"SOUND 仪表盘不可滚动（y={y0} max={ymax}），跳过拖动滚动核对")
    else:
        s.cmd("UI SOUND SCROLL 0")
        if temp:
            s.cmd("UI TMPEV on")
            s.expect(r"UITMPEV on ok", "挂事件计数（SOUND）")
        inject.ui_drag(s, 640, 600, 640, 160, 16, label="UI DRAG 上滑 440px")
        y1, _ = inject.sound_scroll(s)
        (s.ok if y1 > y0 else s.fail)(f"DRAG 上滑 ⇒ SOUND SCROLL y {y0} → {y1}（max {ymax}）")
        if temp:
            s.cmd("UI TMPEV")
            print(f"  [读数] SOUND DRAG 事件：{s.last.strip().splitlines()[-2] if 'sloop>' in s.last else s.last.strip()}")
            s.cmd("UI TMPEV off")
        s.cmd("UI SOUND SCROLL 0")
        s.expect(r"UI SOUND SCROLL y=0 ", "滚动量复位")
    s.cmd("UI device")
    s.expect(r"UI page=device \(19\)", "回到 Device 页")
    s.cmd(f"UI {entry_page}")
    s.expect(rf"UI page={entry_page} \(\d+\)", f"回到入口页 {entry_page}")
    (s.ok if inject.sync_mode(s)["mode"] == before["mode"] else s.fail)("收口：模式 == 入口")

    # ⑦ FM-1 事后捕获：FM-1 侧（TRACKDUMP ×4 + TRACKMIX ×4 + GET 1 ×50 + GET 0 ×71 = 542 行）与写前捕获逐行比对。
    # 不用 fm1_diff：LOCAL 下开机后快照未装载（`SYNC LIVE valid=0`），它读到的 sel=0 不是 FM-1 的真值。
    post = inject.fm1_capture(s, out / "task-1-tempfw-fm1-post.txt")
    fm1_side = lambda path: [l for l in path.read_text().split("\n")  # noqa: E731
                             if re.match(r"^(FM1 TRACKDUMP|FM1 TRACKMIX|FM1 GET|P\d+=)", l)]
    pre_lines, post_lines = fm1_side(orig["path"]), fm1_side(post["path"])
    (s.ok if pre_lines == post_lines and len(post_lines) == 542 else s.fail)(
        f"FM-1 事后逐行比对：{len(post_lines)} 行 {'一致' if pre_lines == post_lines else '有差异'}"
        + ("" if pre_lines == post_lines else f" {[(x, y) for x, y in zip(pre_lines, post_lines) if x != y][:3]}"))
    print(f"  [读数] DRAG 后模式：{after_d['mode']}（入口 {before['mode']}）")
    print(f"  [读数] FM-1 选中轨（事后捕获头）：{post['path'].read_text().splitlines()[1][:40]}")
    print(f"  [读数] LPRESS 是否切换模式：{'是（LVGL 长按后松手照发 CLICKED，预期行为）' if toggled else '否'}")
    print(f"TASK1 DEVICE {'PASS' if s.failures == 0 else 'FAIL'} fail={s.failures} warn={s.warnings}")
    s.ser.close()
    return 0 if s.failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
