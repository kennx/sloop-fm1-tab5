#!/usr/bin/env python3
"""5D-1a Task 4 设备核对：两模式映射 + Now/Late/SEND（Sequencer 页控制条）。**首次向 FM-1 写步数据**——写前捕获
（四轨 64 步 + micro/fill/锁的直接读数 + 参数 / 电平 / LIVE）落 `firmware/build/verify/fm1-orig-<时间戳>.txt`
并复制进证据目录；收口经 companion 执行端还原并逐项核对；任何异常先还原再退出（try/finally）。

真值 = `FM1 STEPDUMP <t>` / `FM1 DRUMSTEP <i>`（FM-1 的直接读数）；Tab5 侧 = `SYNC STEPS <i>` / `SYNC DRAFT` /
`SYNC STATS`。期望值由本地模型（与捕获同形的 Python dict）按手势语义推出来，再与真值逐字段比。
段：⓪ 入口 → ① 写前捕获 → ② COMPANION、FM-1 选鼓轨 → ③ Now：点格 / 拖画 / 力度 / 键盘 ENTER ⇒ DRUM_STEP 写
→ ④ micro / fill / lock 立即下发（`SEQ APPLY` 经状态层）→ ⑤ PLAY / STOP / PLAYBUTTON ⇒ LIVE op 1 →
⑥ Store：点格只进草稿（FM-1 不变、不入队）⇒ SEND ⇒ 正好 64 条 ⇒ FM-1 == 草稿 → ⑦ Store→Live 对话框三选项
（CANCEL 触摸 / CANCEL 键盘 / DISCARD / SEND ALL）→ ⑧ CLEAR 两段式（Now 下发 / Store 只清草稿）→ ⑨ FIT / −12 禁用
→ ⑩ 旧 STEP 页在 COMPANION 下仍被拒（sync ⑥ 不变量）→ ⑪ FM-1 还原并逐项核对 → ⑫ LOCAL：STORE 芯片不可用、
Tab5 入口还原（LIVEHASH 入口==出口）。
用法: python3 task-4-device.py PORT OUT_DIR
"""
import re
import shutil
import sys
import time
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[4] / "scripts"
sys.path.insert(0, str(SCRIPTS / "inject"))
import inject  # noqa: E402

BUILD_VERIFY = Path(__file__).resolve().parents[4] / "firmware/build/verify"
K_LEFT, K_RIGHT, K_ENTER = 0x4A, 0x4C, 0x3D
KICK, SNARE, HAT = 0, 2, 4
CW, RH = 64, 34
BAR_Y = 106                       # 控制条按钮中心（页面区 y 18..50 + 页签 72）
DLG_Y = 72 + 351 + 22             # 对话框按钮中心（SEQ_DLG_BTN_Y + 22）
DLG_X = [472, 672, 872]           # SEND ALL / DISCARD / CANCEL（宽 184）
CHIP = (412, BAR_Y)               # LIVE/STORE 芯片中心（368..456）
LIVE, SEND, CLEAR, FIT, TR_DOWN, TR_UP = range(6)
K_BTN_W = [88, 80, 96, 72, 64, 64]


def cell(step: int, lane: int, dy: int = 0) -> tuple:
    return (96 + CW * step, 183 + RH * lane + dy)


def hdr(step: int) -> tuple:
    return (96 + CW * step, 153)


def bar_xy(late: bool, btn: int) -> tuple:
    """控制条按钮中心：page_seq.c 的 k_btn_w / SEQ_BTN_X0=368 / 间隙 8；SEND 只在 Store 下占位。"""
    x = 368
    for i in range(btn):
        if i == SEND and not late:
            continue
        x += K_BTN_W[i] + 8
    assert btn != SEND or late
    return (x + K_BTN_W[btn] // 2, BAR_Y)


def stats(s) -> dict:
    st = inject.sync_wait_queue(s, timeout=30.0)   # 等队列排空再取统计（SEND 的 64 条 ≈0.2 s）
    s.cmd("SYNC STATS")
    m = re.search(r"results_ok=(\d+) results_fail=(\d+)", s.last)
    st["ok"], st["fail"] = int(m.group(1)), int(m.group(2))
    return st


def delta(a: dict, b: dict, k: str) -> int:
    return b[k] - a[k]


def wait_steps(s, track: int, label: str) -> None:
    def head() -> str:
        s.cmd("SYNC STEPS")
        return s.last
    got = inject.sync_wait(head, lambda t: re.search(rf"^SYNC STEPS valid=1 current=1 track={track} ", t, re.M) is not None,
                           inject.SYNC_RELOAD_S)
    (s.ok if re.search(rf"^SYNC STEPS valid=1 current=1 track={track} ", got, re.M) else s.fail)(
        f"{label}：步数据区 = 轨 {track} 的有效数据")


def dump_model(dump: dict) -> dict:
    return {"track": dump["track"], "drum": dump["drum"], "steps": [dict(x) for x in dump["steps"]],
            "micro": list(dump["micro"]), "fill": list(dump["fill"]), "locks": list(dump["locks"])}


def toggle(model: dict, step: int, lane: int) -> None:
    """点格 / ENTER：开 ⇒ 该 lane lvl=NORM、rat=x1；关 ⇒ 只清 on 位。"""
    st = model["steps"][step]
    if (st["on"] >> lane) & 1:
        st["on"] &= ~(1 << lane)
    else:
        st["on"] |= 1 << lane
        st["lvl"][lane] = 0
        st["rat"][lane] = 0


def empty_cells(model: dict, lane: int, lo: int, hi: int, n: int) -> list:
    return [i for i in range(lo, hi) if not (model["steps"][i]["on"] >> lane) & 1][:n]


def pick(cells: list, what: str) -> list:
    if len(cells) < 1:
        raise inject.InjectError(f"{what}：没有可用的空格")
    return cells


def empty_cell(model: dict, lo: int, hi: int, what: str) -> tuple:
    """任意 lane 的第一个空格（步 lo..hi−1，lane 从 0 起）：本机图案哪条 lane 有空格不预设。"""
    for lane in range(16):
        c = empty_cells(model, lane, lo, hi, 1)
        if c:
            return (c[0], lane)
    raise inject.InjectError(f"{what}：16 条 lane 在步 {lo + 1}..{hi} 内都没有空格")


def two_empty_cells(model: dict, lo: int, hi: int, what: str) -> list:
    """两个不同 lane 上的空格（优先不同 lane；不够时同一 lane 的两格）。"""
    out = []
    for lane in range(16):
        for c in empty_cells(model, lane, lo, hi, 1):
            if all(l != lane for _, l in out):
                out.append((c, lane))
    if len(out) >= 2:
        return out[:2]
    for lane in range(16):
        for c in empty_cells(model, lane, lo, hi, 2):
            if (c, lane) not in out:
                out.append((c, lane))
    if len(out) < 2:
        raise inject.InjectError(f"{what}：凑不出两个空格（{out}）")
    return out[:2]


def draft_step(s, idx: int) -> dict:
    """`SYNC DRAFT 3 <idx>` 的草稿步（`SYNC DRAFT idx=… on=… lvl=… rat=… micro=… fill=…`）。"""
    s.cmd(f"SYNC DRAFT 3 {idx}")
    d = inject._fm1_dump_steps(inject._sync_step_line(s.last, "SYNC DRAFT "))
    if len(d) != 1:
        raise inject.InjectError(f"SYNC DRAFT 3 {idx} 回显异常：{s.last.strip()[-160:]!r}")
    return d[0]


def extras_row(s, name: str) -> list:
    """`SYNC MICRO` / `SYNC FILL` 的 64 个值：与头字段同行（`SYNC <name> valid=… sel=3 v,v,…`）。"""
    s.cmd(f"SYNC {name}")
    m = re.search(rf"^SYNC {name} .*? sel=\d+ ((?:-?\d+,)*-?\d+)\r?$", s.last, re.M)
    if m is None:
        raise inject.InjectError(f"SYNC {name} 回显异常：{s.last.strip()[-160:]!r}")
    return [int(v) for v in m.group(1).split(",")]


def key(s, code: int, ev: str, seq: str = None, label: str = "", seq_re: bool = False) -> None:
    r"""KEY 注入；seq = 期望的提示文本（字面量，自动转义）或——seq_re=True——提示的正则（如 lane 名用 \S+）。"""
    s.cmd(f"KEY 0x{code:02X} {ev}")
    tail = rf"KEY 0x{code:02X} {ev} \S+ elapsed_us=\d+" + (rf' seq="{seq if seq_re else re.escape(seq)}"' if seq else "")
    name = label or f"KEY 0x{code:02X} {ev}" + (f' seq="{seq}"' if seq else "")
    if not re.search(tail, s.last, re.MULTILINE):
        # 调试：把真实响应尾部带进 FAIL 行（5D-1a Task 4 复跑定位 ENTER 回显失配用）
        name += f" | last={s.last[-160:]!r} pat={tail!r}"
    s.expect(tail, name)


def tap(s, xy: tuple, pattern: str, label: str) -> None:
    s.cmd(f"TAP {xy[0]} {xy[1]}")
    s.expect(pattern, label)


def apply(s, line: str, label: str) -> None:
    s.cmd(f"SEQ APPLY {line}")
    s.expect(r"^SEQ APPLY \S+ applied=1 ", label)


def same(s, label: str, want: dict, got: dict) -> None:
    bad = inject.fm1_stepdump_diff(want, got)
    (s.ok if not bad else s.fail)(f"{label}（64 步 × on/lvl/rat + micro 64 + fill 64 + 锁表）" +
                                  ("" if not bad else f" 不符 {bad[:5]}"))


def main() -> int:
    port, out = sys.argv[1], Path(sys.argv[2])
    BUILD_VERIFY.mkdir(parents=True, exist_ok=True)
    # 每次运行一份带时间戳的 transcript / stdout（只增不改：崩溃的那一 run 也留档）
    stamp = time.strftime("%Y%m%d-%H%M%S")
    s = inject.Session(port, out / f"task-4-device-{stamp}.transcript.log", out, f"task-4-{stamp}", "task-4", timeout=8.0)
    print(f"transcript: task-4-device-{stamp}.transcript.log")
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
    cap = None
    palette_entry = inject.palette_normalise(s)
    inject.store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO OFF\r?$", "⓪ STORE AUTO OFF（本场景免自动存档）")
    print(f"  [读数] 入口：页 {entry_page[0]}、选中轨 {entry_sel}、autosave={auto0}、LIVEHASH={entry_hash:08X}")

    def restore() -> None:
        """收口：FM-1 经执行端还原并逐项核对；Tab5 回入口态。每一步各自兜住异常——一步失败不跳过后面的还原。"""
        def step(name, fn):
            try:
                fn()
            except inject.InjectError as e:
                s.fail(f"收口·{name}未完成：{e}" + (" —— FM-1 若未还原，先按捕获文件手动还原再允许任何重跑"
                                                  if cap is not None and "FM-1" in name else ""))

        def fm1_side():
            m = inject.sync_wait(lambda: inject.sync_mode(s), lambda x: x["valid"] == 1 and x["stale"] == 0,
                                 inject.SYNC_LINK_S)
            if not (m["valid"] == 1 and m["stale"] == 0):
                raise inject.InjectError(f"FM-1 链路/快照不可用（{m}）——无法还原！先按 {cap['path'].name} 手动还原")
            s.cmd("SYNC MODE companion")
            s.expect(r"^SYNC MODE mode=companion", "收口：进入 COMPANION")
            s.cmd("SEQ APPLY STOP")   # 场景若在走带中中断：先停（已停时 op 1 arg 0 无害）
            s.expect(r"^SEQ APPLY STOP applied=1 ", "收口：FM-1 停走带")
            apply(s, "MODE 2", "收口：丢弃草稿并回 Now")
            bad = inject.fm1_restore_steps(s, cap["dump"][3], "收口")
            (s.ok if not bad else s.fail)("收口：FM-1 鼓轨步 + micro / fill / 锁已按捕获还原并逐项核对" +
                                          ("" if not bad else f" 不符 {bad[:6]}"))
            for k in range(4):
                bad = inject.fm1_stepdump_diff(cap["dump"][k], inject.fm1_stepdump(s, k))
                (s.ok if not bad else s.fail)(f"收口：FM-1 T{k} 步 / extras == 写前捕获" +
                                              ("" if not bad else f" 不符 {bad[:5]}"))
            if inject.sync_live(s)["sel"] != cap["sel"]:
                inject.sync_device_select(s, cap["sel"])
            bad = inject.fm1_diff(s, cap)
            (s.ok if not bad else s.fail)("收口：FM-1 参数 / 电平 / mute·solo / 选中轨 == 写前捕获" +
                                          ("" if not bad else f" 不符 {bad[:5]}"))

        if cap is not None:
            step("FM-1 还原与核对", fm1_side)
            step("捕获文件晋升", lambda: shutil.copyfile(cap["path"], out / f"task-4-fm1-orig-{s.stamp}.txt"))
        if s.resets != resets0:
            s.ser.note("收口：本轮发生截屏复位（Tab5 已从 flash 恢复）——跳过 Tab5 入口还原与 LIVEHASH 自证")
            return

        def tab5_local():
            s.cmd("SYNC MODE")
            if re.search(r"mode=companion", s.last):
                s.cmd("SYNC MODE local")
                s.expect(r"SYNC MODE mode=local", "收口：回 LOCAL")

        def tab5_local_chip():
            s.cmd("UI seq")
            s.expect(r"UI page=seq \(20\)", "⑫ LOCAL 下 UI seq")
            time.sleep(inject.UI_TICK_S * 3)
            tap(s, CHIP, rf'TAP {CHIP[0]},{CHIP[1]} page=20 -> SEQ mode live ERR local_only '
                         r'hint="STORE NEEDS COMPANION MODE"', "⑫ LOCAL：TAP LIVE 芯片 ⇒ 不可用、仍是 Live")
            (s.ok if inject.sync_draft(s)["late"] == 0 else s.fail)("⑫ LOCAL 下 Now/Late 恒为 Now")

        def tab5_entry():
            s.cmd("STATE SNAP")
            if s.snap_int(r"selected_track=(\d+)") != entry_sel:
                inject.select_track(s, entry_sel)
            s.cmd(f"UI {entry_page[0]}")
            s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "收口：回入口页")
            exit_hash = inject.live_hash(s)
            (s.ok if exit_hash == entry_hash else s.fail)(
                f"收口：LIVEHASH 入口 {entry_hash:08X} == 出口 {exit_hash:08X}")

        step("Tab5 回 LOCAL", tab5_local)
        step("LOCAL 芯片", tab5_local_chip)
        step("Tab5 入口还原", tab5_entry)
        try:
            inject.palette_restore(s, palette_entry)
            inject.store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF",
                             r"^STORE AUTO (?:on|off)\r?$", "收口：autosave 回入口开关")
        except inject.InjectError as e:
            s.ser.note(f"收口 autosave / 调色板未恢复：{e}")

    try:
        # ---------- ⓪ 入口 + ① 写前捕获（第一条写之前落盘）----------
        inject.sync_wait(lambda: inject.sync_mode(s), lambda m: m["valid"] == 1 and m["stale"] == 0, 20.0)
        cap = inject.fm1_capture(s, BUILD_VERIFY / f"fm1-orig-{s.stamp}.txt", steps=True)
        d3 = cap["dump"][3]
        print(f"  [读数] FM-1 选中轨 T{cap['sel'] + 1}；鼓轨非空步 "
              f"{[i + 1 for i, st in enumerate(d3['steps']) if st['on']]}；锁 {d3['locks']}；"
              f"micro 非零 {[i for i, v in enumerate(d3['micro']) if v]}；fill 非零 {[i for i, v in enumerate(d3['fill']) if v]}")
        s.ok(f"① 写前捕获已落盘 {cap['path'].name}（FM1 INFO / SYNC LIVE·SNAP·STEPS 0..63·MICRO·FILL·LOCKS·DRAFT / "
             f"FM1 STEPDUMP 0..3 / TRACKDUMP·TRACKMIX ×4 / GET scope1×50 · scope0×71）")

        # ---------- ② COMPANION + FM-1 选鼓轨 ----------
        s.cmd("SYNC MODE companion")
        s.expect(r"^SYNC MODE mode=companion valid=1 stale=0", "② SYNC MODE companion")
        if cap["sel"] != 3:
            inject.sync_device_select(s, 3)
        wait_steps(s, 3, "②")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "② UI seq")
        pre = inject.fm1_stepdump(s, 3)
        same(s, "② 入口：FM-1 鼓轨 == 写前捕获", cap["dump"][3], pre)
        s.cmd("SYNC LIVE")
        dlen = int(re.search(r"^SYNC LIVE T3 step=\d+ len=(\d+)", s.last, re.M).group(1))
        model = dump_model(pre)
        hi = min(dlen, 12)
        (s.ok if dlen >= 8 else s.fail)(f"② FM-1 鼓轨 LEN={dlen}（脚本在步 1..{hi} 内编辑）")
        dr = inject.sync_draft(s)
        (s.ok if dr["late"] == 0 and dr["mask"] == 0 else s.fail)(f"② 入口：Now、无草稿 {dr}")

        # ---------- ③ Now：点格 / 拖画 / 力度 / 键盘 ENTER ⇒ DRUM_STEP 写 ----------
        st0 = stats(s)
        ev0 = inject.fm1_events(s)
        sa = pick(empty_cells(model, KICK, 0, hi, 1), "③ 点格")[0]
        toggle(model, sa, KICK)
        x, y = cell(sa, KICK)
        tap(s, (x, y), rf"TAP {x},{y} page=20 -> SEQ drum step={sa + 1} lane={KICK + 1} bit=1 CMD_DRUM_STEP_WRITE "
                       rf'mask=0x{model["steps"][sa]["on"]:04X} hint="STEP {sa + 1} KICK ON"', "③ TAP 空格 ⇒ 开（Now）")
        st1 = stats(s)
        (s.ok if delta(st0, st1, "enqueued") == 1 and delta(st0, st1, "ok") == 1 and st1["queue"] == 0 else s.fail)(
            f"③ 一条 DRUM_STEP 入队并回执：enqueued {st0['enqueued']}→{st1['enqueued']} results_ok {st0['ok']}→{st1['ok']}")
        s.cmd(f"SYNC STEPS {sa}")
        s.expect(rf"^SYNC STEPS idx={sa} on=0x{model['steps'][sa]['on']:04X} ", "③ Tab5 步数据区 = 写后值")
        d = inject.fm1_drum_step(s, sa)
        (s.ok if d["on"] == model["steps"][sa]["on"] and d["lvl"] == model["steps"][sa]["lvl"] else s.fail)(
            f"③ FM-1 直接读 DRUMSTEP {sa}：on={d['on']:04X}（期望 {model['steps'][sa]['on']:04X}）lvl={d['lvl'][:5]}")
        toggle(model, sa, KICK)
        tap(s, (x, y), rf'bit=0 CMD_DRUM_STEP_WRITE mask=0x{model["steps"][sa]["on"]:04X} hint="STEP {sa + 1} KICK OFF"',
            "③ 再点 ⇒ 关")
        # 拖画：长按空格起手，横向拖过三格 ⇒ 三格都开（已亮的不动；只在进入新格时写）
        # 拖画：起手格必须空（长按亮格起手是力度拖动）；路径上的其余格亮不着、空的置 on
        plane, pa = None, None
        for lane in range(16):
            c = [a for a in range(0, hi - 2) if not (model["steps"][a]["on"] >> lane) & 1]
            if c:
                plane, pa = lane, c[0]
                break
        if plane is None:
            raise inject.InjectError("③ 拖画：16 条 lane 在步 1..%d 内都没有空格" % (hi - 2))
        touched = [i for i in range(pa, pa + 3) if not (model["steps"][i]["on"] >> plane) & 1]
        st1 = stats(s)
        for i in range(pa, pa + 3):
            st = model["steps"][i]
            if not (st["on"] >> plane) & 1:
                st["on"] |= 1 << plane
                st["lvl"][plane] = 0
                st["rat"][plane] = 0
        inject.ui_drag(s, *cell(pa, plane), *cell(pa + 2, plane), 6, hold=450,
                       label=f"③ 长按拖画 lane {plane}：(S{pa + 1})→(S{pa + 3})")
        st2 = stats(s)
        (s.ok if delta(st1, st2, "enqueued") == len(touched) and delta(st1, st2, "coalesced") == 0 else s.fail)(
            f"③ 拖画 {len(touched)} 格 ⇒ {len(touched)} 条 DRUM_STEP（保序不合并）：enqueued +{delta(st1, st2, 'enqueued')} "
            f"coalesced +{delta(st1, st2, 'coalesced')}")
        # 力度：长按亮格上拖 30px：NORM → HARD
        la = pa
        x, y = cell(la, plane)
        inject.ui_drag(s, x, y, x, y - 30, 3, hold=450, label=f"③ 长按亮格 (S{la + 1}, lane {plane}) 上拖 30px")
        model["steps"][la]["lvl"][plane] = 3
        st3 = stats(s)
        (s.ok if delta(st2, st3, "enqueued") == 1 else s.fail)("③ 力度换一档 ⇒ 一条 DRUM_STEP")
        # 键盘 ENTER：光标在 (S{la},HAT)，切两次
        toggle(model, la, plane)
        key(s, K_ENTER, "down", rf"STEP {la + 1} \S+ OFF", "③ ENTER ⇒ 光标格关", seq_re=True)
        key(s, K_ENTER, "up")
        toggle(model, la, plane)
        key(s, K_ENTER, "down", rf"STEP {la + 1} \S+ ON", "③ ENTER ⇒ 再开（NORM）", seq_re=True)
        key(s, K_ENTER, "up")
        st4 = stats(s)
        (s.ok if delta(st3, st4, "enqueued") == 2 else s.fail)("③ 两次 ENTER ⇒ 两条 DRUM_STEP")
        time.sleep(inject.UI_TICK_S * 2)
        now = inject.fm1_stepdump(s, 3)
        same(s, "③ Now 编辑后：FM-1 鼓轨 == 模型", model, now)
        inject.fm1_steps_equal_source(s, 3, now, "③ Tab5 步数据区", s.ok, s.fail)
        ev1 = inject.fm1_events(s)
        (s.ok if ev1["step_changed"] == ev0["step_changed"] else s.warn)(
            f"③ 自源步写不产生 STEP_CHANGED push（{ev0['step_changed']}→{ev1['step_changed']}）")
        (s.ok if st4["timed_out"] == 0 and st4["dropped"] == 0 and st4["fail"] == 0 else s.fail)(
            f"③ 无超时 / 丢弃 / 失败回执：timed_out={st4['timed_out']} dropped={st4['dropped']} results_fail={st4['fail']}")

        # ---------- ④ micro / fill / lock：两种模式都立即下发 ----------
        st5 = stats(s)
        n_req = 0
        mi = next((i for i in range(hi) if model["micro"][i] == 0), None)
        if mi is not None:
            apply(s, f"MICRO 3 {mi} 7", "④ SEQ APPLY MICRO 3（经状态层）")
            n_req += 1
            stats(s)
            s.cmd(f"FM1 STEPDUMP 3")
            got = inject.fm1_stepdump_parse(s.last, 3)
            (s.ok if got["micro"][mi] == 7 else s.fail)(f"④ FM-1 micro[{mi}]={got['micro'][mi]}（期望 7）")
            row = extras_row(s, "MICRO")
            (s.ok if row[mi] == 7 else s.fail)(f"④ Tab5 步数据区 micro[{mi}]={row[mi]}（期望 7：回显回灌）")
            model["micro"] = got["micro"]
        fi = next((i for i in range(hi) if model["fill"][i] == 0), None)
        if fi is not None:
            apply(s, f"FILL 3 {fi} 2", "④ SEQ APPLY FILL 3")
            n_req += 1
            stats(s)
            row = extras_row(s, "FILL")
            (s.ok if row[fi] == 2 else s.fail)(f"④ Tab5 fill[{fi}]={row[fi]}（期望 2）")
            s.cmd("FM1 STEPDUMP 3")
            got = inject.fm1_stepdump_parse(s.last, 3)
            (s.ok if got["fill"][fi] == 2 else s.fail)(f"④ FM-1 fill[{fi}]={got['fill'][fi]}（期望 2）")
            model["fill"] = got["fill"]
        lk = (2, 39, 3)   # 步 3 / P_PAN(39，可锁) / 值 3
        if not any(l[0] == lk[0] and l[1] == lk[1] for l in model["locks"]):
            apply(s, f"LOCK 3 {lk[0]} {lk[1]} {lk[2]}", "④ SEQ APPLY LOCK 3（LOCK_SET）")
            n_req += 1
            st7 = stats(s)
            (s.ok if delta(st5, st7, "enqueued") == n_req and st7["fail"] == 0 else s.fail)(
                f"④ micro / fill / lock 共 {n_req} 条写请求、全部成功回执（enqueued +{delta(st5, st7, 'enqueued')}）")
            inject.sync_wait(lambda: (s.cmd("SYNC LOCKS"), s.last)[1],
                             lambda t: re.search(rf"^SYNC LOCKS \d+ step={lk[0]} param={lk[1]} val={lk[2]}\r?$", t, re.M) is not None,
                             inject.SYNC_RELOAD_S)
            s.cmd("SYNC LOCKS")
            has = re.search(rf"^SYNC LOCKS \d+ step={lk[0]} param={lk[1]} val={lk[2]}\r?$", s.last, re.M) is not None
            (s.ok if has else s.fail)("④ Tab5 锁表含自源锁（rc 0 ⇒ 回执后重读 extras）")
            s.cmd("FM1 STEPDUMP 3")
            got = inject.fm1_stepdump_parse(s.last, 3)
            (s.ok if lk in [tuple(x) for x in got["locks"]] else s.fail)(f"④ FM-1 锁表 {got['locks']} 含 {lk}")
            model["locks"] = got["locks"]
            s.cmd("SEQ APPLY LOCK 3 2 39 3")
            s.expect(r"^SEQ APPLY LOCK applied=1 seq=1 ", "④ 锁写受理 ⇒ seq_status=OK")
        same(s, "④ extras 写后：FM-1 鼓轨（步 + extras）== 模型", model, inject.fm1_stepdump(s, 3))

        # ---------- ⑤ PLAY / STOP / PLAYBUTTON ⇒ LIVE op 1 ----------
        st8 = stats(s)
        apply(s, "PLAY", "⑤ SEQ APPLY PLAY")
        lv = inject.sync_wait(lambda: inject.sync_live(s), lambda l: l["playing"] == 1, 4.0)
        (s.ok if lv["playing"] == 1 else s.fail)(f"⑤ PLAY ⇒ SYNC LIVE playing={lv['playing']}")
        st9 = stats(s)
        (s.ok if delta(st8, st9, "enqueued") == 1 and delta(st8, st9, "retried") == 0 else s.fail)(
            "⑤ PLAY = 一条 LIVE op 1（NO_RETRY：retried +0）")
        apply(s, "STOP", "⑤ SEQ APPLY STOP")
        lv = inject.sync_wait(lambda: inject.sync_live(s), lambda l: l["playing"] == 0, 4.0)
        (s.ok if lv["playing"] == 0 else s.fail)(f"⑤ STOP ⇒ playing={lv['playing']}")
        apply(s, "PLAYBUTTON 1", "⑤ SEQ APPLY PLAYBUTTON 1（同面板 PLAY 键）")
        lv = inject.sync_wait(lambda: inject.sync_live(s), lambda l: l["playing"] == 1, 4.0)
        (s.ok if lv["playing"] == 1 else s.fail)(f"⑤ PLAY BUTTON ⇒ playing={lv['playing']}")
        apply(s, "STOP", "⑤ SEQ APPLY STOP")
        lv = inject.sync_wait(lambda: inject.sync_live(s), lambda l: l["playing"] == 0, 4.0)
        (s.ok if lv["playing"] == 0 else s.fail)("⑤ 再 STOP ⇒ playing=0")
        st10 = stats(s)
        (s.ok if delta(st9, st10, "enqueued") == 3 else s.fail)("⑤ STOP + PLAYBUTTON + STOP = 三条 LIVE op 1")
        after_now = inject.fm1_stepdump(s, 3)
        same(s, "⑤ 走带往返不改步数据", model, after_now)

        # ---------- ⑥ Store：步编辑只进草稿 ⇒ SEND ⇒ 正好 64 条 ----------
        tap(s, CHIP, rf'TAP {CHIP[0]},{CHIP[1]} page=20 -> SEQ mode store hint="STORE: EDITS WAIT FOR SEND"',
            "⑥ TAP LIVE 芯片 ⇒ Store")
        dr = inject.sync_wait(lambda: inject.sync_draft(s), lambda q: q["late"] == 1, 2.0)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0 else s.fail)(f"⑥ Now/Late = Late、尚无草稿 {dr}")
        time.sleep(inject.UI_TICK_S * 3)
        img = s.capture("store-empty")
        s.probe(img, "⑥ 芯片底色 UI_ACCENT", 374, BAR_Y, inject.C_YELLOW)
        n = inject.count_region(img, (368, 90, 456, 122), inject.C_BG, 16)
        (s.ok if n >= 20 else s.fail)(f"⑥ 芯片文字（UI_BG 压在强调色上）像素 {n}（阈值 ≥20）")
        n = inject.count_region(img, (bar_xy(True, SEND)[0] - 40, 90, bar_xy(True, SEND)[0] + 40, 122), inject.C_PANEL_HI, 16)
        (s.ok if n >= 200 else s.fail)(f"⑥ Store 下 SEND 按钮出现（UI_PANEL_HI 像素 {n} ≥200）")
        n = inject.count_region(img, (660, 90, 724, 122), inject.C_PANEL_HI, 16)
        (s.ok if n >= 200 else s.fail)(f"⑥ Store 下其后的按钮右移：FIT 落在 x=660..724（UI_PANEL_HI 像素 {n} ≥200）")
        st11 = stats(s)
        draft = dump_model(after_now)
        edited = []
        for c, lane in two_empty_cells(draft, 0, hi, "⑥ Store 点格"):
            toggle(draft, c, lane)
            edited.append((c, lane))
        i, lane = edited[0]
        x, y = cell(i, lane)
        tap(s, (x, y), rf"TAP {x},{y} page=20 -> SEQ drum step={i + 1} lane={lane + 1} bit=1 CMD_DRUM_STEP_WRITE "
                       rf'mask=0x{draft["steps"][i]["on"]:04X} hint="STEP {i + 1} \w+ ON"', "⑥ Store TAP 空格 ⇒ 开")
        dr = inject.sync_wait(lambda: inject.sync_draft(s), lambda q: q["mask"] == 0x08, 2.0)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 and dr["tracks"] == [3] else s.fail)(f"⑥ 草稿：轨 3 有草稿 {dr}")
        ds = draft_step(s, i)
        (s.ok if ds["on"] == draft["steps"][i]["on"] else s.fail)(
            f"⑥ SYNC DRAFT 3 {i}：on={ds['on']:04X}（草稿 = 新值 {draft['steps'][i]['on']:04X}）")
        s.cmd(f"SYNC STEPS {i}")
        s.expect(rf"^SYNC STEPS idx={i} on=0x{after_now['steps'][i]['on']:04X} ", "⑥ Tab5 步数据区仍是设备值（没变）")
        d = inject.fm1_drum_step(s, i)
        (s.ok if d["on"] == after_now["steps"][i]["on"] else s.fail)(f"⑥ FM-1 DRUMSTEP {i} 未变（on={d['on']:04X}）")
        st12 = stats(s)
        (s.ok if delta(st11, st12, "enqueued") == 0 else s.fail)(
            f"⑥ Store 下步编辑不入队：enqueued {st11['enqueued']}→{st12['enqueued']}")
        i2, lane2 = edited[1]
        x, y = cell(i2, lane2)
        s.cmd(f"TAP {x} {y}")
        s.expect(rf"-> SEQ drum step={i2 + 1} lane={lane2 + 1} bit=1 ", "⑥ Store TAP 第二格")
        s.cmd(f"TAP {x} {y}")
        s.expect(rf"-> SEQ drum step={i2 + 1} lane={lane2 + 1} bit=0 ", "⑥ Store 再点 ⇒ 关（草稿里）")
        key(s, K_ENTER, "down", rf"STEP {i2 + 1} \w+ ON", "⑥ Store 下键盘 ENTER ⇒ 开", seq_re=True)
        key(s, K_ENTER, "up")
        st13 = stats(s)
        (s.ok if delta(st11, st13, "enqueued") == 0 else s.fail)("⑥ 四次草稿编辑后 enqueued 仍 +0")
        time.sleep(2.6)   # 等提示（≈2.4 s）过去，状态行回到 `LEN | drafts | queue`
        time.sleep(inject.UI_TICK_S * 2)
        img = s.capture("store-draft")
        s.probe(img, "⑥ 网格显示草稿：亮格（轨色 80%）", x, y, (184, 88, 24))
        s.probe_region(img, "⑥ 状态行（`LEN n | drafts 3 | queue n`，UI_TEXT_DIM）", (900, 90, 1264, 122),
                       inject.C_TEXT_DIM, tol=16, min_count=20)
        # micro 在 Store 下仍立即下发（不进草稿）
        mi2 = next((k for k in range(hi) if draft["micro"][k] == 0), None)
        if mi2 is not None:
            apply(s, f"MICRO 3 {mi2} 5", "⑥ Store 下 SEQ APPLY MICRO")
            st14 = stats(s)
            (s.ok if delta(st13, st14, "enqueued") == 1 else s.fail)("⑥ Store 下 micro 立即入队（不进草稿）")
            draft["micro"][mi2] = 5
            s.cmd("FM1 STEPDUMP 3")
            got = inject.fm1_stepdump_parse(s.last, 3)
            (s.ok if got["micro"][mi2] == 5 else s.fail)(f"⑥ Store 下 FM-1 micro[{mi2}]={got['micro'][mi2]}（期望 5）")
            draft["micro"] = got["micro"]
        # SEND：选中轨的草稿整份
        st15 = stats(s)
        sx = bar_xy(True, SEND)[0]
        tap(s, (sx, BAR_Y), rf'TAP {sx},{BAR_Y} page=20 -> SEQ send track=3 hint="SEND TRACK 4: SENT"', "⑥ TAP SEND")
        st16 = stats(s)
        (s.ok if delta(st15, st16, "enqueued") == 64 and delta(st15, st16, "coalesced") == 0 and st16["queue"] == 0
         else s.fail)(f"⑥ SEND ⇒ 正好 64 条、不合并：enqueued {st15['enqueued']}→{st16['enqueued']} "
                      f"coalesced +{delta(st15, st16, 'coalesced')} queue={st16['queue']}")
        (s.ok if delta(st15, st16, "ok") == 64 and delta(st15, st16, "fail") == 0 else s.fail)(
            f"⑥ 64 份成功回执：results_ok +{delta(st15, st16, 'ok')} results_fail +{delta(st15, st16, 'fail')}")
        dr = inject.sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0 else s.fail)(f"⑥ SEND 后草稿清空、仍在 Store：{dr}")
        sent = inject.fm1_stepdump(s, 3)
        same(s, "⑥ SEND 后：FM-1 鼓轨 == 草稿", draft, sent)
        inject.fm1_steps_equal_source(s, 3, sent, "⑥ SEND 后 Tab5 步数据区", s.ok, s.fail)

        # ---------- ⑦ Store → Live 且有草稿：对话框 ----------
        def redraft(tag: str, base: dict) -> dict:
            """在 Store 下改两格（草稿），返回草稿模型；FM-1 此时应仍是 base。"""
            m = dump_model(base)
            cells = []
            for c, lane in two_empty_cells(m, 0, hi, f"{tag} 点格"):
                toggle(m, c, lane)
                cells.append((c, lane))
            for ci, cl in cells:
                xx, yy = cell(ci, cl)
                s.cmd(f"TAP {xx} {yy}")
                s.expect(rf"-> SEQ drum step={ci + 1} lane={cl + 1} bit=1 ", f"{tag} TAP (S{ci + 1})")
            return m

        chip = bar_xy(True, LIVE)
        redraft("⑦a", sent)
        tap(s, chip, rf"TAP {chip[0]},{chip[1]} page=20 -> SEQ mode dialog", "⑦a TAP STORE 芯片（有草稿）⇒ 弹对话框")
        dr = inject.sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 else s.fail)(f"⑦a 仍在 Store、草稿还在：{dr}")
        time.sleep(inject.UI_TICK_S * 3)
        img = s.capture("dialog")
        s.probe(img, "⑦a 对话框面板（UI_PANEL）", 400, 72 + 283 + 150 - 12, inject.C_PANEL, tol=8)
        n_can = inject.count_region(img, (DLG_X[2] - 92, DLG_Y - 22, DLG_X[2] + 92, DLG_Y + 22), inject.C_YELLOW, 16)
        n_snd = inject.count_region(img, (DLG_X[0] - 92, DLG_Y - 22, DLG_X[0] + 92, DLG_Y + 22), inject.C_PANEL_HI, 16)
        n_snd_y = inject.count_region(img, (DLG_X[0] - 92, DLG_Y - 22, DLG_X[0] + 92, DLG_Y + 22), inject.C_YELLOW, 16)
        (s.ok if n_can >= 300 else s.fail)(f"⑦a 焦点在 CANCEL（强调色像素 {n_can} ≥300）")
        (s.ok if n_snd >= 300 and n_snd_y < 50 else s.fail)(
            f"⑦a SEND ALL 无焦点（UI_PANEL_HI {n_snd} ≥300、强调色 {n_snd_y} <50）")
        # 模态：对话框开着时点格 / 控制条都不响应
        st17 = stats(s)
        s.cmd(f"TAP {cell(0, KICK)[0]} {cell(0, KICK)[1]}")
        s.expect(r"^TAP miss ", "⑦a 对话框开着：点格 miss（模态）")
        s.cmd(f"TAP {bar_xy(True, CLEAR)[0]} {BAR_Y}")
        s.expect(r"^TAP miss ", "⑦a 对话框开着：点 CLEAR miss（模态）")
        st18 = stats(s)
        dr = inject.sync_draft(s)
        (s.ok if delta(st17, st18, "enqueued") == 0 and dr["mask"] == 0x08 else s.fail)("⑦a 模态期间不入队、草稿不变")
        # CANCEL（触摸）
        tap(s, (DLG_X[2], DLG_Y), rf'TAP {DLG_X[2]},{DLG_Y} page=20 -> SEQ dialog cancel hint="STORE: DRAFTS KEPT"',
            "⑦a TAP CANCEL")
        dr = inject.sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 else s.fail)(f"⑦a CANCEL 后：仍在 Store、草稿还在 {dr}")
        same(s, "⑦a FM-1 未变（草稿没发）", sent, inject.fm1_stepdump(s, 3))
        # CANCEL（键盘）：←/→ 移动焦点（环绕）、ENTER 选中
        tap(s, chip, rf"TAP {chip[0]},{chip[1]} page=20 -> SEQ mode dialog", "⑦b 再弹对话框")
        for code, ev, seq in ((K_LEFT, "down", "DISCARD ?"), (K_LEFT, "up", None), (K_LEFT, "down", "SEND ALL ?"),
                              (K_LEFT, "up", None), (K_RIGHT, "down", "DISCARD ?"), (K_RIGHT, "up", None),
                              (K_RIGHT, "down", "CANCEL"), (K_RIGHT, "up", None)):
            key(s, code, ev, seq)
        s.ok("⑦b ←/→ 在三个选项间环绕移动焦点（提示与屏幕同源）")
        key(s, K_ENTER, "down", "STORE: DRAFTS KEPT", "⑦b ENTER ⇒ CANCEL")
        key(s, K_ENTER, "up")
        dr = inject.sync_draft(s)
        (s.ok if dr["late"] == 1 and dr["mask"] == 0x08 else s.fail)(f"⑦b 键盘 CANCEL 后：仍在 Store {dr}")
        # DISCARD（触摸）：草稿丢弃、回 Now、步数据区整轨重读、FM-1 不变
        s.cmd("SYNC STEPS")
        loads0 = int(re.search(r" loads=(\d+)", s.last).group(1))
        tap(s, chip, rf"TAP {chip[0]},{chip[1]} page=20 -> SEQ mode dialog", "⑦c 再弹对话框")
        tap(s, (DLG_X[1], DLG_Y), rf'TAP {DLG_X[1]},{DLG_Y} page=20 -> SEQ dialog discard hint="DRAFTS DISCARDED"',
            "⑦c TAP DISCARD")
        dr = inject.sync_wait(lambda: inject.sync_draft(s), lambda q: q["late"] == 0 and q["mask"] == 0, 2.0)
        (s.ok if dr["late"] == 0 and dr["mask"] == 0 else s.fail)(f"⑦c DISCARD 后：Now、无草稿 {dr}")

        def loads() -> int:
            s.cmd("SYNC STEPS")
            return int(re.search(r" loads=(\d+)", s.last).group(1))
        inject.sync_wait(loads, lambda v: v > loads0, inject.SYNC_RELOAD_S)
        (s.ok if loads() > loads0 else s.fail)(f"⑦c 丢弃草稿后步数据区整轨重读一次（loads {loads0}→{loads()}）")
        same(s, "⑦c FM-1 未变（草稿已丢弃）", sent, inject.fm1_stepdump(s, 3))
        time.sleep(inject.UI_TICK_S * 3)
        img = s.capture("after-discard")
        s.probe(img, "⑦c 芯片底色仍 UI_ACCENT（LIVE）", 374, BAR_Y, inject.C_YELLOW)
        n = inject.count_region(img, (660, 90, 724, 122), inject.C_PANEL_HI, 16)
        (s.ok if n < 50 else s.fail)(f"⑦c 回 Live：SEND 消失、按钮左移（x=660..724 不再是按钮，UI_PANEL_HI 像素 {n} <50）")
        # SEND ALL（触摸）：全部草稿发出后回 Now
        tap(s, bar_xy(False, LIVE), rf'TAP {bar_xy(False, LIVE)[0]},{BAR_Y} page=20 -> SEQ mode store', "⑦d 回 Store")
        m7 = redraft("⑦d", sent)
        tap(s, chip, rf"TAP {chip[0]},{chip[1]} page=20 -> SEQ mode dialog", "⑦d 弹对话框")
        st19 = stats(s)
        tap(s, (DLG_X[0], DLG_Y), rf'TAP {DLG_X[0]},{DLG_Y} page=20 -> SEQ dialog send_all hint="SEND ALL: SENT"',
            "⑦d TAP SEND ALL")
        st20 = stats(s)
        dr = inject.sync_draft(s)
        (s.ok if dr["late"] == 0 and dr["mask"] == 0 else s.fail)(f"⑦d SEND ALL 后：Now、无草稿 {dr}")
        (s.ok if delta(st19, st20, "enqueued") == 64 and delta(st19, st20, "coalesced") == 0 else s.fail)(
            f"⑦d SEND ALL ⇒ 正好 64 条（enqueued +{delta(st19, st20, 'enqueued')}）")
        sent = inject.fm1_stepdump(s, 3)
        same(s, "⑦d SEND ALL 后：FM-1 鼓轨 == 草稿", m7, sent)

        # ---------- ⑧ CLEAR：两段式 ----------
        active = [i for i in range(dlen) if sent["steps"][i]["on"]]
        (s.ok if active else s.fail)(f"⑧ 清空前 LEN {dlen} 内非空步 {[i + 1 for i in active]}")
        st21 = stats(s)
        cx = bar_xy(False, CLEAR)[0]
        tap(s, (cx, BAR_Y), rf'TAP {cx},{BAR_Y} page=20 -> SEQ clear track=3 hint="CLEAR PATTERN\? TAP AGAIN"',
            "⑧ Now：TAP CLEAR ⇒ 武装")
        same(s, "⑧ 第一次点：FM-1 未变", sent, inject.fm1_stepdump(s, 3))
        (s.ok if stats(s)["enqueued"] == st21["enqueued"] else s.fail)("⑧ 第一次点不入队")
        tap(s, (cx, BAR_Y), rf'TAP {cx},{BAR_Y} page=20 -> SEQ clear track=3 cleared hint="PATTERN CLEARED"',
            "⑧ Now：再点 ⇒ 清")
        st22 = stats(s)
        (s.ok if delta(st21, st22, "enqueued") == len(active) and delta(st21, st22, "fail") == 0 else s.fail)(
            f"⑧ CLEAR ⇒ LEN 内非空步各一条空步写：enqueued +{delta(st21, st22, 'enqueued')}（期望 {len(active)}）")
        cleared = dump_model(sent)
        for k in range(dlen):
            cleared["steps"][k] = dict(cleared["steps"][k], on=0, lvl=[0] * 16, rat=[0] * 16)
        got = inject.fm1_stepdump(s, 3)
        same(s, "⑧ 清空后：FM-1 LEN 内全空、LEN 之外与 extras 不动", cleared, got)
        # Store 下 CLEAR：只清草稿、不发
        tap(s, bar_xy(False, LIVE), rf'TAP {bar_xy(False, LIVE)[0]},{BAR_Y} page=20 -> SEQ mode store', "⑧ 回 Store")
        draft = dump_model(got)
        ci, clane = empty_cell(draft, 1, hi, "⑧ Store 点亮")
        toggle(draft, ci, clane)
        x, y = cell(ci, clane)
        tap(s, (x, y), rf"TAP {x},{y} page=20 -> SEQ drum step={ci + 1} lane={clane + 1} bit=1 ", "⑧ Store 下点亮一格（草稿）")
        st23 = stats(s)
        cx = bar_xy(True, CLEAR)[0]
        tap(s, (cx, BAR_Y), rf'TAP {cx},{BAR_Y} page=20 -> SEQ clear track=3 hint="CLEAR DRAFT\? TAP AGAIN"',
            "⑧ Store：TAP CLEAR ⇒ 武装")
        tap(s, (cx, BAR_Y), rf'TAP {cx},{BAR_Y} page=20 -> SEQ clear track=3 cleared '
                           r'hint="DRAFT CLEARED \(NOT SENT\)"', "⑧ Store：再点 ⇒ 只清草稿")
        st24 = stats(s)
        (s.ok if delta(st23, st24, "enqueued") == 0 else s.fail)("⑧ Store 下 CLEAR 不入队")
        s.cmd("SYNC DRAFT")
        s.expect(r"^SYNC DRAFT late=1 mask=0x08 sel=3\r?\n(?:.*\n)*?SYNC DRAFT T3 track=3 nstep=64 active=0 ",
                 "⑧ 草稿已空（仍是有草稿的轨）")
        same(s, "⑧ Store CLEAR 后 FM-1 未变", got, inject.fm1_stepdump(s, 3))
        apply(s, "MODE 2", "⑧ 丢弃草稿回 Now")
        inject.sync_wait(lambda: inject.sync_draft(s), lambda q: q["late"] == 0 and q["mask"] == 0, 2.0)

        # ---------- ⑨ FIT / −12 +12 禁用 ----------
        for btn, name in ((TR_DOWN, "-12"), (TR_UP, "+12")):
            bx = bar_xy(False, btn)[0]
            tap(s, (bx, BAR_Y), rf"TAP {bx},{BAR_Y} page=20 -> SEQ {re.escape(name)} ERR disabled", f"⑨ TAP {name} ⇒ 禁用态")
        fit = bar_xy(False, FIT)[0]
        if dlen * CW > 1216:
            inject.ui_drag(s, 1100, 420, 260, 420, 12, label="⑨ 普通拖动横滚")
            s.cmd(f"TAP {hdr(0)[0]} {hdr(0)[1]}")
            m = re.search(r"-> SEQ header step=(\d+) ", s.last)
            (s.ok if m and int(m.group(1)) > 1 else s.fail)(f"⑨ 滚动后 x=96 ⇒ 表头步 {m.group(1) if m else '?'}（> 1）")
            time.sleep(inject.UI_TICK_S * 2)
            tap(s, (fit, BAR_Y), rf'TAP {fit},{BAR_Y} page=20 -> SEQ fit hint="FIT"', "⑨ TAP FIT")
            time.sleep(inject.UI_TICK_S * 3)
            tap(s, hdr(0), r"TAP 96,153 page=20 -> SEQ header step=1 ", "⑨ FIT 后 x=96 ⇒ 步 1（横滚归零）")
        else:
            tap(s, (fit, BAR_Y), rf'TAP {fit},{BAR_Y} page=20 -> SEQ fit hint="FIT"', "⑨ TAP FIT")
            s.ser.note(f"⑨ FM-1 鼓轨 LEN {dlen} × 64px ≤ 视口宽：本机无法横滚，FIT 只核对回显")
        same(s, "⑨ FIT / 禁用按钮不改步数据", cleared, inject.fm1_stepdump(s, 3))

        # ---------- ⑩ 旧 STEP 页在 COMPANION 下仍被拒（sync ⑥ 不变量）----------
        s.cmd("UI step")
        s.expect(r"UI page=step \(2\)", "⑩ UI step")
        s.cmd("STATE SNAP")
        step0 = s.snap_int(r"window_start=(\d+)")
        before_step = inject.eng_step(s, 0, step0)
        st25 = stats(s)
        sx, sy = inject.step_cell_xy(0, 0)
        s.cmd(f"TAP {sx} {sy}")
        s.expect(r"-> STEP track=0 step=0 CMD_TOGGLE_STEP", "⑩ 旧 STEP 页 TAP 格（CMD_TOGGLE_STEP）")
        (s.ok if inject.eng_step(s, 0, step0) == before_step else s.fail)("⑩ 本地 ENG STEP 不变")
        (s.ok if stats(s)["enqueued"] == st25["enqueued"] else s.fail)(
            f"⑩ 旧页的步编辑不下发：enqueued 仍 {st25['enqueued']}")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "⑩ 回 SEQ 页")
        same(s, "⑩ FM-1 鼓轨未变", cleared, inject.fm1_stepdump(s, 3))
        for k in (0, 1, 2):
            same(s, f"⑩ FM-1 合成轨 T{k} 未变", cap["dump"][k], inject.fm1_stepdump(s, k))

    except inject.InjectError as e:
        s.fail(f"场景中断：{e}")
    finally:
        try:
            restore()
        except Exception as e:  # noqa: BLE001 — 还原自身出错也要走到下面的汇总
            s.fail(f"还原异常：{e!r}")
        if s.resets != resets0:
            s.ser.note("本轮发生截屏复位")
        failed = s.failures > 0
        print(f"\n{'FAIL' if failed else 'PASS'}: task-4 device — {len(s.pass_log)} PASS / {s.failures} FAIL"
              f"（警告 {s.warnings}）")
        s.ser.note(f"task-4 device: {len(s.pass_log)} PASS / {s.failures} FAIL")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
