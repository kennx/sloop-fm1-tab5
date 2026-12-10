#!/usr/bin/env python3
"""soak-selftest.py — `scripts/soak.py` 的窗口前「停止 → 排空 dirty → 取基线」顺序、
dirty 解析与页表/壳几何的 host 单测（无设备、无串口）。

背景（Task 12 终审 I）：`sloop_store_sections_tick()` 在 `song.playing || transport_req ||
!audio_quiet()` 时直接跳过，走带中调用 `wait_dirty_clear()` 只会空等到超时（假 FAIL）。
本测试用假 Session 证明：
  1. 源码顺序：`save_window` 里 `inject.ensure_stopped` → `wait_dirty_clear` →
     `perf_counters`（基线）；
  2. 运行时顺序（假 Session 记录命令）：`--section-capture` 的播放中 STORE → STOP →
     第一个 `SEQ SECTION` 轮询 → `STORE PROJ SAVE 0`；
  3. `wait_dirty_clear` 的解析/超时/`expect_dirty` 语义（回显畸形即 fail，不死循环）；
  4. `ENG POWER` 采样列（P4-F Task 9）：ok / ina=err / 行缺失三种回显的解析、摘要的
     记录行（min/max 与有效次数），且 `verdict()` 不因功耗/温度列产生判定问题（仅记录）；
  5. `duty_window` 的相邻计数差分：启动累计尖峰可过，稳态窗口越上限仍失败；
  6. **源码级页表/几何交叉校验（5F Task 4B）**：解析固件 `ui_menu.h` 的 `UI_MENU_LIST`
     （15 项顺序 + 菜单全名 + console 页名）、`sloop_state.h` 的 `app_page_t` 页 id、
     `theme.h` 的壳几何与 `shell_menu.h` 的菜单几何，逐项比对 soak 的 `MENU_ORDER` /
     `PAGES` / 代表页集合 / 菜单行数，以及 `console.c` 的 `UI MEM` 首行格式（无 GROUP 行）——
     不是脚本内部自洽。

用法: python3 scripts/soak-selftest.py    （退出码 0 = 全过）
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import soak  # noqa: E402

FAILS = []
ROOT = Path(soak.__file__).resolve().parent.parent
UI_MENU_H = ROOT / "firmware/components/sloop_ui/src/ui_menu.h"
THEME_H = ROOT / "firmware/components/sloop_ui/src/theme.h"
SHELL_MENU_H = ROOT / "firmware/components/sloop_ui/src/shell_menu.h"
SLOOP_STATE_H = ROOT / "firmware/components/sloop_state/include/sloop_state.h"
CONSOLE_C = ROOT / "firmware/main/console.c"
PAGE_NAMES = {pid: name for pid, name in soak.NAV_ORDER}


def check(ok: bool, what: str) -> None:
    print(f"  {'[PASS]' if ok else '[FAIL]'} {what}")
    if not ok:
        FAILS.append(what)


class FakeSer:
    def __init__(self):
        self.notes = []

    def note(self, text: str) -> None:
        self.notes.append(text)


class FakeSession:
    """最小 Session 替身：按命令给出回显；记录命令序、playing 与 dirty 演化。"""

    def __init__(self):
        self.last = ""
        self.failures = 0
        self.cmds = []
        self.ser = FakeSer()
        self.playing = True
        self.page = 20
        self.built = 1
        self.dirty_sec = 0
        self.dirty_song = 0
        self._stopped_polls = 0
        self.bad_dirty = False
        self.power = "ENG POWER vbus_mv=918 shunt_uv=-5 cur_ma=-1 temp_c=27.1 ina=ok"

    # ---- Session 接口 ----
    def cmd(self, line: str, timeout: float = None) -> str:
        self.cmds.append(line)
        if line == "STORE AUTO OFF":
            self.last = "STORE AUTO off\nsloop>"
        elif line == "UI MEM":
            self.last = (f"UI MEM pool_used=18500 pool_free=44620 pool_total=63120 registered=15 "
                         f"built={self.built} failed=0 sum_est=99840 reserve=-36720 "
                         f"page={PAGE_NAMES.get(self.page, '-')} lvgl_stack_free=5000\nsloop>")
        elif line == "SEQ SECTION A STORE":
            self.dirty_sec = 1
            self.last = "SEQ SECTION A STORE OK\nsloop>"
        elif line == "SEQ SECTION":
            if self.bad_dirty:
                self.last = "SEQ ERR invalid\nsloop>"
            else:
                if self.playing:
                    d = 1 if self.dirty_sec else 0      # 播放中 tick 不写
                else:
                    self._stopped_polls += 1
                    if self.dirty_sec and self._stopped_polls >= 2:
                        self.dirty_sec = 0              # 停止后 1s 任务落盘
                    d = self.dirty_sec
                self.last = (f"SEQ SECTION ready=0x03 live=A dirty={d} index=0 bar=0\n"
                             "sloop>")
        elif line == "STORE SONG":
            self.last = (f"STORE SONG count=1 loop=0 dirty={self.dirty_song}\n"
                         "SONG 0 scene=0 bars=4\nsloop>")
        elif line == "STATE SNAP":
            self.last = (f"STATE SNAP page={self.page} focus_track=0 focus_step=0 layer_held=0x00 "
                         f"selected_track=0 last_note=0 bpm=120 playing={1 if self.playing else 0} "
                         "window_bank=0 window_start=0 window_len=16 seq_status=0 rec=off\n"
                         "sloop>")
        elif line.startswith(f"TAP {soak.inject.LIVE_STOP[0]} {soak.inject.LIVE_STOP[1]}"):
            self.playing = False
            self.last = (f"TAP {soak.inject.LIVE_STOP[0]},{soak.inject.LIVE_STOP[1]} page=21 "
                         "-> LIVE stop\nsloop>")
        elif line.startswith(f"TAP {soak.inject.LIVE_PLAY[0]} {soak.inject.LIVE_PLAY[1]}"):
            self.playing = True
            self.last = (f"TAP {soak.inject.LIVE_PLAY[0]},{soak.inject.LIVE_PLAY[1]} page=21 "
                         "-> LIVE play\nsloop>")
        elif line == "UI live":
            self.page = 21
            self.last = "UI page=live (21)\nsloop>"
        elif line == "UI seq":
            self.page = 20
            self.last = "UI page=seq (20)\nsloop>"
        elif line == "STORE PROJ SAVE 0":
            self.last = "PROJ 0 SAVED hash=DEADBEEF\nsloop>"
        elif line == "STORE PROJ LOAD 0":
            self.last = "PROJ 0 LOADED hash=DEADBEEF\nsloop>"
        elif line == "ENG PERF":
            self.last = ("ENG PERF streaming=1 xrun=0 audio_stack_free=3128 render_blocks=1 "
                         "render_mean_us=700 duty_mean=1.0% duty_max=2.0%\nsloop>")
        elif line == "STORE AUTO ON":
            self.last = "STORE AUTO on\nsloop>"
        elif line == "ENG POWER":
            self.last = f"{self.power}\nsloop>"
        elif line == "SYNC MODE":
            self.last = ("SYNC MODE mode=local valid=1 stale=0 queue=0\n"
                         "sloop>")
        else:
            self.last = "sloop>"
        return self.last

    def expect(self, pattern: str, label: str = "") -> None:
        if re.search(pattern, self.last, re.MULTILINE) is None:
            self.fail(f"expect 未匹配：{label or pattern}（{self.last!r}）")

    def snap_int(self, pattern: str) -> int:
        m = re.search(pattern, self.last, re.MULTILINE)
        if m is None:
            raise RuntimeError(f"snap_int 缺少 {pattern!r}: {self.last!r}")
        return int(m.group(1))

    def expect_int(self, pattern: str, value: int, label: str) -> None:
        m = re.search(pattern, self.last, re.MULTILINE)
        if m is None or int(m.group(1)) != value:
            self.fail(f"expect_int 未匹配：{label}（期望 {value}，{self.last!r}）")

    def ok(self, text: str) -> None:
        pass

    def fail(self, text: str) -> None:
        self.failures += 1
        print(f"     [fake FAIL] {text}")


def fake_sleep(_seconds: float) -> None:   # 不真的等窗口/dirty 轮询
    return None


def test_source_order() -> None:
    src = Path(soak.__file__).read_text()
    body = src[src.index("def save_window("):src.index("def cycle(", src.index("def save_window("))]
    i_stop = body.index("inject.ensure_stopped(s)")
    i_wait = body.index("wait_dirty_clear(s")
    i_base = body.index("perf_counters(s)")
    check(i_stop < i_wait < i_base,
          f"save_window 源码顺序 stop({i_stop}) < wait_dirty_clear({i_wait}) < 基线({i_base})")


def test_save_window_order(section_capture: bool) -> None:
    s = FakeSession()
    real_sleep = soak.time.sleep
    soak.time.sleep = fake_sleep
    try:
        win = soak.save_window(s, 0, lambda: {"t": 0}, section_capture)
    finally:
        soak.time.sleep = real_sleep
    cmds = s.cmds
    stop_i = cmds.index(f"TAP {soak.inject.LIVE_STOP[0]} {soak.inject.LIVE_STOP[1]}")
    dirty_i = next(i for i, c in enumerate(cmds) if c == "SEQ SECTION" and i > stop_i)
    save_i = cmds.index("STORE PROJ SAVE 0")
    tag = "--section-capture" if section_capture else "默认"
    check(stop_i < dirty_i < save_i,
          f"{tag}：STOP({stop_i}) < dirty 轮询({dirty_i}) < SAVE({save_i})")
    if section_capture:
        cap_i = cmds.index("SEQ SECTION A STORE")
        check(cap_i < stop_i, f"{tag}：播放中 STORE section A({cap_i}) 在 STOP({stop_i}) 之前")
        check(s.dirty_sec == 0 and s._stopped_polls >= 2,
              f"{tag}：停止后轮询 {s._stopped_polls} 次把 dirty 排空（期望 ≥2）")
    check(s.failures == 0 and win["delta"] == 0,
          f"{tag}：save_window 全断言通过（failures={s.failures}, xrun 增量={win['delta']}）")


def test_wait_dirty_clear() -> None:
    # 1) normal: 1,1,0 → True（且观察到 dirty=1）
    s = FakeSession()
    s.playing = False
    s.dirty_sec = 1
    real_sleep = soak.time.sleep
    soak.time.sleep = fake_sleep
    try:
        check(soak.wait_dirty_clear(s, timeout=1.0), "dirty 1→0：返回 True")
        check(s.failures == 0, "dirty 1→0：无 fail")
    finally:
        soak.time.sleep = real_sleep
    # 2) expect_dirty=True 但一直 0 → False + fail
    s = FakeSession()
    s.playing = False
    check(not soak.wait_dirty_clear(s, timeout=1.0, expect_dirty=True),
          "expect_dirty 但恒 0：返回 False")
    check(s.failures == 1, "expect_dirty 但恒 0：记 1 次 fail")
    # 3) 回显畸形 → False + fail（不死循环/不误判为干净）
    s = FakeSession()
    s.playing = False
    s.bad_dirty = True
    check(not soak.wait_dirty_clear(s, timeout=1.0), "dirty 回显畸形：返回 False")
    check(s.failures >= 1, "dirty 回显畸形：记 fail")
    # 4) 超时（恒 dirty=1）→ False + fail
    s = FakeSession()
    s.playing = False
    s.dirty_sec = 1
    s._stopped_polls = -10**6          # 让假 tick 永远不落盘
    check(not soak.wait_dirty_clear(s, timeout=0.05), "恒 dirty=1：超时返回 False")
    check(s.failures == 1, "恒 dirty=1：记 1 次 fail")


def test_power_columns() -> None:
    import tempfile
    rows, sessions = [], []

    def sampled(power: str = None) -> dict:
        s = FakeSession()
        if power is not None:
            s.power = power                       # 旧固件没有 POWER 时回显的是用法行
        sessions.append(s)
        return soak.sample(s)
    rows.append(sampled())                         # 首行 = 正常读数
    check(rows[0]["vbus_mv"] == 918 and rows[0]["shunt_uv"] == -5 and rows[0]["cur_ma"] == -1
          and rows[0]["temp_c"] == 27.1 and rows[0]["ina"] == "ok",
          f"ENG POWER ok 行入采样列：{ {k: rows[0][k] for k in soak.POWER_COLS} }")
    rows.append(sampled("ENG POWER vbus_mv=na shunt_uv=na cur_ma=na temp_c=na ina=err"))
    check(all(rows[1][k] is None for k in soak.POWER_COLS[:4]) and rows[1]["ina"] == "err",
          "ina=err 行：四个读数列为 None、ina=err")
    rows.append(sampled("用法: ENG INFO|SNAP|…"))
    check(all(rows[2][k] is None for k in soak.POWER_COLS), "行缺失/畸形：五列全 None（不判失败）")
    for i, r in enumerate(rows):
        r["t"] = i * 60
    lines = soak.power_record(rows)
    text = "\n".join(lines)
    check(len(lines) == 2 and "功耗记录（仅记录，不设门禁）" in lines[0]
          and "温度记录（仅记录，不设门禁）" in lines[1], "两条记录行且标明「仅记录，不设门禁」")
    check("ina=ok 1/3 次" in text and "vbus_mv 918..918 mV（1/3 次有效）" in text
          and "shunt_uv -5..-5 µV（1/3 次有效）" in text and "cur_ma -1..-1 mA（1/3 次有效）" in text,
          f"功耗记录：min/max 与有效次数 → {lines[0]}")
    check("temp_c 27.1..27.1 ℃（1/3 次有效），首 27.1 → 末 27.1" in text, f"温度记录：首末 → {lines[1]}")
    check(all(s.failures == 0 for s in sessions), "soak.sample 的既有断言（playing=1）不受 ENG POWER 影响")
    # 假 Session 不回 ENG MEM / KEY STATS / UI MEM：核心列补成合格值，只留功耗/温度列不合格
    for i, r in enumerate(rows):
        r.update(internal_free=70000, internal_min=69000, streaming="1", xrun=0,
                 audio_stack_free=3128, render_blocks=(i + 1) * 100)
    with tempfile.TemporaryDirectory() as d:
        log = Path(d) / "soak.log"
        log.write_text("sloop> ENG POWER vbus_mv=na ina=err\nsloop>")
        problems = soak.verdict(rows, log, 100.0, 100.0)
        check(problems == [], f"verdict 不因功耗/温度列产生判定问题（实际 {problems}）")
        rows[1]["streaming"] = "0"
        problems = soak.verdict(rows, log, 100.0, 100.0)
        check(len(problems) == 1, f"对照：streaming=0 仍判 1 项（实际 {problems}）")
    s = FakeSession()
    s.power = "ENG POWER vbus_mv=na shunt_uv=na cur_ma=na temp_c=na ina=err"
    lines = soak.power_record([dict(t=0, **soak.parse_power(s.cmd("ENG POWER")))])
    check("vbus_mv na（0/1 次有效）" in lines[0] and "temp_c na（0/1 次有效）" in lines[1],
          f"全程无有效读数：记录行回 na → {lines}")


def _src_menu_rows() -> list:
    """`ui_menu.h` 的 UI_MENU_LIST → [(符号, 菜单全名, console 页名)]（源码是唯一来源）。"""
    text = UI_MENU_H.read_text(encoding="utf-8")
    rows = re.findall(r'X\((APP_PAGE_\w+),\s*"([^"]+)",\s*"([^"]+)"\)', text)
    if not rows:
        raise AssertionError("ui_menu.h 未解析到 UI_MENU_LIST 行（页序表改名？）")
    return rows


def _src_page_ids() -> dict:
    """`sloop_state.h` 的 app_page_t 枚举里每个符号的隐式 id。"""
    text = SLOOP_STATE_H.read_text(encoding="utf-8")
    body = text[text.index("APP_PAGE_PLAY"):]
    tail = body.index("APP_PAGE_RECORDER") + len("APP_PAGE_RECORDER")
    body = body[:body.index(",", tail) + 1]
    return {sym: i for i, sym in enumerate(re.findall(r"\b(APP_PAGE_\w+)\s*,", body))}


def _src_define(path: Path, name: str) -> str:
    """头文件里的 `#define <name> <值>`（值原样返回，调用方负责解析/比较）。"""
    m = re.search(rf"^#define\s+{name}\s+(\S.*?)\s*$", path.read_text(encoding="utf-8"), re.MULTILINE)
    if m is None:
        raise AssertionError(f"{path.name} 缺少 #define {name}")
    return re.sub(r"/\*.*?\*/|//.*$", "", m.group(1)).strip()


def _src_define_int(path: Path, name: str) -> int:
    val = _src_define(path, name)
    if val.isdigit():
        return int(val)
    # 一层别名（如 UI_SHELL_H → UI_TAB_BAR_H）
    return _src_define_int(path, val)


def test_tables() -> None:
    """源码级交叉校验（5F Task 4B）：页序/页 id/壳与菜单几何/`UI MEM` 格式逐项比对
    固件源码，不是只做脚本内部自洽。"""
    rows = _src_menu_rows()
    ids = _src_page_ids()
    src = [(ids[sym], cmd, name) for sym, name, cmd in rows
           if sym in ids]
    check(len(rows) == 15 and len(src) == 15,
          f"ui_menu.h 的 UI_MENU_LIST = 15 项且符号都在 app_page_t 里（{len(src)}/15）")
    check(tuple(cmd for _, cmd, _ in src) == soak.MENU_ORDER,
          "MENU_ORDER == ui_menu.h 的 console 页名顺序（SEQ→…→RECORDER）")
    check(tuple(name for _, _, name in src) == soak.inject.MENU_TITLES,
          "inject.MENU_TITLES == ui_menu.h 的菜单全名")
    check([(pid, cmd) for pid, cmd, _ in src] == [(pid, name) for pid, name in soak.NAV_ORDER],
          "NAV_ORDER == ui_menu.h 页序（页 id 来自 sloop_state.h 枚举）")
    check(soak.NAV_ORDER == soak.inject.NAV_ORDER and soak.MENU_ORDER == soak.inject.MENU_ORDER,
          "soak 的 NAV_ORDER / MENU_ORDER 与 inject 同一张表")
    check(soak.PAGES == {cmd: pid for pid, cmd, _ in src},
          "PAGES 的页名/页 id = ui_menu.h + app_page_t（15 项逐项一致）")
    check(len(set(soak.PAGES.values())) == 15 and len(set(soak.PAGES)) == 15,
          "15 页且页 id / 页名都不重复")
    check(soak.POOL_RT_ROUNDS == 10 and soak.POOL_RT_NOISE == 128,
          "池往返轮数 10 与容差 128B 不放宽")
    check(len(set(soak.POOL_RT_PAGES)) == len(soak.POOL_RT_PAGES)
          and set(soak.POOL_RT_PAGES) <= set(soak.MENU_ORDER),
          "代表页集合是 MENU_ORDER 内不重复的页名（不再是组语义）")
    check(soak.POOL_RT_WORST_PAIR == ("presets", "fm6p")
          and set(soak.POOL_RT_WORST_PAIR) <= set(soak.MENU_ORDER),
          "最坏页对 = presets↔fm6p（spec §8.2 的 12,800 + 10,240 对值）")
    check(soak.POOL_RT_MENU_CYCLES >= 1 and soak.MENU_ROW_H == soak.inject.MENU_ROW_H
          and soak.MENU_ITEM_COUNT == soak.inject.MENU_ITEM_COUNT,
          f"每轮菜单开合 ×{soak.POOL_RT_MENU_CYCLES}；soak 的菜单行高/项数 = inject")

    fix = soak.inject
    check(fix.SHELL_H == _src_define_int(THEME_H, "UI_TAB_BAR_H") == 72
          and fix.SHELL_H == _src_define_int(THEME_H, "UI_SHELL_H"),
          "壳高 SHELL_H == theme.h UI_TAB_BAR_H == UI_SHELL_H == 72（页面区 y≥72）")
    w, h, y = (fix.SHELL_MENU_BTN[2] - fix.SHELL_MENU_BTN[0],
               fix.SHELL_MENU_BTN[3] - fix.SHELL_MENU_BTN[1],
               fix.SHELL_MENU_BTN[1])
    check((w, h, y) == (_src_define_int(THEME_H, "UI_SHELL_BTN_W"),
                        _src_define_int(THEME_H, "UI_SHELL_BTN_H"),
                        _src_define_int(THEME_H, "UI_SHELL_BTN_Y")),
          "壳按钮 48×48 / y=12 == theme.h UI_SHELL_BTN_*")
    play_x = _src_define_int(THEME_H, "UI_SHELL_PLAY_X")
    menu_x = _src_define_int(THEME_H, "UI_SHELL_MENU_X")
    check(fix.SHELL_PLAY_BTN == (play_x, y, play_x + w, y + h)
          and fix.SHELL_MENU_BTN == (menu_x, y, menu_x + w, y + h),
          "播放键/⋮ 矩形 == theme.h 的 PLAY_X / MENU_X + 按钮尺寸")
    tx = _src_define_int(THEME_H, "UI_SHELL_TITLE_X")
    ty = _src_define_int(THEME_H, "UI_SHELL_TITLE_Y")
    check(fix.SHELL_TITLE_BOX == (tx, ty, tx + _src_define_int(THEME_H, "UI_SHELL_TITLE_W"),
                                  ty + _src_define_int(THEME_H, "UI_SHELL_TITLE_H")),
          "标题框 == theme.h UI_SHELL_TITLE_X/Y/W/H")
    sx = _src_define_int(THEME_H, "UI_SHELL_STATUS_X")
    sw = _src_define_int(THEME_H, "UI_SHELL_STATUS_W")
    check(fix.SHELL_PRIMARY_BOX == (sx, _src_define_int(THEME_H, "UI_SHELL_PRIMARY_Y"), sx + sw,
                                    _src_define_int(THEME_H, "UI_SHELL_PRIMARY_Y")
                                    + _src_define_int(THEME_H, "UI_SHELL_PRIMARY_H"))
          and fix.SHELL_SECONDARY_BOX == (sx, _src_define_int(THEME_H, "UI_SHELL_SECONDARY_Y"),
                                          sx + sw,
                                          _src_define_int(THEME_H, "UI_SHELL_SECONDARY_Y")
                                          + _src_define_int(THEME_H, "UI_SHELL_SECONDARY_H")),
          "主/次状态框 == theme.h UI_SHELL_STATUS_* + PRIMARY/SECONDARY_*")

    mx, my = _src_define_int(SHELL_MENU_H, "SHELL_MENU_X"), _src_define_int(SHELL_MENU_H, "SHELL_MENU_Y")
    mw, rh = _src_define_int(SHELL_MENU_H, "SHELL_MENU_W"), _src_define_int(SHELL_MENU_H, "SHELL_MENU_ROW_H")
    sep_h = _src_define_int(SHELL_MENU_H, "SHELL_MENU_SEP_H")
    check((fix.MENU_X, fix.MENU_Y, fix.MENU_W, fix.MENU_ROW_H) == (mx, my, mw, rh),
          "菜单面板 x/y/w/行高 == shell_menu.h（x=124 / y=8 / w=400 / 40）")
    check(fix.MENU_SEP_Y == my + rh * len(rows)
          and fix.MENU_UNDO_Y == fix.MENU_SEP_Y + sep_h
          and fix.MENU_REDO_Y == fix.MENU_UNDO_Y + rh,
          "分隔带 y=608 / Undo 612 / Redo 652 == shell_menu.h 的行几何")
    check(fix.MENU_ITEM_COUNT == len(rows) + 2 == 17,
          "菜单项数 = 15 页行 + Undo/Redo = 17（shell_menu.h 的 UI_MENU_COUNT + 2）")

    console = CONSOLE_C.read_text(encoding="utf-8")
    head_fmt = re.search(r'"UI MEM pool_used=.*?\\n"', console)
    check(head_fmt is not None
          and " built=%u " in head_fmt.group(0) and " page=%s " in head_fmt.group(0)
          and "group=" not in head_fmt.group(0),
          "console.c 的 UI MEM 首行有 built=/page=、无 group=")
    check(not re.search(r"UI MEM G\w+ built=", console),
          "console.c 不再打印 UI MEM 的分组汇总行（组口径已删）")
    sample = ("UI MEM pool_used=18500 pool_free=44620 pool_total=63120 registered=15 built=1 "
              "failed=0 sum_est=99840 reserve=-36720 page=seq lvgl_stack_free=5000")
    m = soak.UI_MEM_HEAD.search(sample)
    check(m is not None and (int(m.group(1)), m.group(2)) == (1, "seq")
          and soak.UI_MEM_HEAD.search(sample.replace("page=seq", "page=-")).group(2) == "-",
          "soak 的 UI MEM 首行解析：built=1 / page=<页名|->")


def test_ui_mem_switch() -> None:
    """switch() 的单页作用域断言：直切回显页 + `UI MEM built=1 page=<页名>`；built=0 必须 fail。"""
    s = FakeSession()
    s.page = 20
    check(soak.switch(s, "seq") == 0 and s.failures == 0,
          "switch(seq) 直切：UI MEM built=1/page=seq 通过")
    s = FakeSession()
    s.page = 20
    s.built = 0
    soak.switch(s, "seq")
    check(s.failures == 1, "switch(seq) 在 built=0 时记 fail（单页作用域断言有判别力）")
    s = FakeSession()
    s.page = 20
    soak.switch(s, "seq")
    s.cmd("UI MEM")
    check(soak.kv_int(s.last).get("pool_free") == 44620,
          "ui_pool_free 读数取自 UI MEM 首行（池往返测量口径不变）")


def test_windowed_duty() -> None:
    import tempfile

    def rows_for(samples):
        rows = []
        for i, (duty, blocks) in enumerate(samples):
            rows.append({"t": i * 60, "internal_free": 70000, "internal_min": 69000,
                         "streaming": "1", "xrun": 0, "audio_stack_free": 3128,
                         "duty_mean": duty, "render_blocks": blocks})
        return rows

    with tempfile.TemporaryDirectory() as td:
        log = Path(td) / "soak.log"
        log.write_text("clean\n")
        startup = rows_for(((20.40, 10), (17.26, 1100), (13.84, 2100)))
        problems = soak.verdict(startup, log, 120.0, 120.0)
        check(not problems, f"启动尖峰只影响累计均值；健康相邻窗口应通过（实际 {problems}）")
        # 5E-6 DI-115：上限从「2×静默基线 18.88%」重标定为内容相关的 40%——
        # 3–4 个 FM6 声部的稳态实测 23–27%（全静音时 9.6%）。
        content = rows_for(((0.0, 100), (10.0, 200), (50.0 / 3.0, 300)))
        problems = soak.verdict(content, log, 120.0, 120.0)
        check(not problems, f"有内容播放的稳态窗口 30% 在上限内（实际 {problems}）")
        steady = rows_for(((0.0, 100), (10.0, 200), (70.0 / 3.0, 300)))
        problems = soak.verdict(steady, log, 120.0, 120.0)
        check(any("duty_window" in p and "50.00%" in p for p in problems),
              f"累计低于上限但两个稳态窗口均 50% 必须失败（实际 {problems}）")


def main() -> int:
    print("== soak-selftest（无设备）")
    test_tables()
    test_ui_mem_switch()
    test_source_order()
    test_save_window_order(False)
    test_save_window_order(True)
    test_wait_dirty_clear()
    test_power_columns()
    test_windowed_duty()
    print(f"\n结果: {'PASS' if not FAILS else 'FAIL (%d)' % len(FAILS)}")
    return 0 if not FAILS else 1


if __name__ == "__main__":
    sys.exit(main())
