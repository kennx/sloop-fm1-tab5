#!/usr/bin/env python3
"""screenshot_matrix.py — 全页面截屏矩阵 + 联系表（spec 2026-11-24 §A4）

矩阵 = 15 页 × 关键状态（默认 / 编辑中 / 播放中 / 引擎·预备 / SELFTEST 结果行 / FM-1 链路），
定义在 MATRIX 表。每个条目：页、状态名、到达该状态的 console 命令序列、壳锚点
（`shell_anchors(page)`：壳底/播放键/⋮/标题文本/主次状态区）+ 3–5 个页内像素锚点
（类别名 → 主题色，随 `STATE SNAP set_palette=` 选档；开局归一到 palette 5 = SLOOP GO 深色）。
`default` 条目另做一次**页菜单**截屏（`<page>-menu.png`）：菜单打开时选中行必须是该页
（`menu_anchors(page)` 按页名给行 y），标题长度带与选中行共同判别「标题 = 该页 title」。

DEVICE 页（5B-3）两条目按**硬件条件**分：`device-connected` 需 FM-1 已接、`device-no-link` 需 FM-1
未接——各自的置态宏先读 `FM1 STATUS`，条件不符即整条 **SKIP**（stdout 一行 `[SKIP] …`、transcript
注记、CSV `verdict=SKIP`、无 PNG、不进联系表），矩阵继续、退出码不因 SKIP 变红；**SKIP 不是通过**：
收口必须两种条件各跑一遍 `--pages device`，把两帧都收齐。

复用（不复制）：`inject.py` 的 `Session`（命令 / 断言 / esptool 复位）与页表、页面几何，
`screenshot.py` 的 `read_frame` / 解码（与 `Session.capture` 同一条读取路径）。

产物（默认 $SLOOP_TAB5_PROJECT/build/verify/matrix-<时间戳>/，--out 覆盖父目录）:
    <page>-<state>.png      每条目一张（1280×720 RGB）；default 条目另出 <page>-menu.png（页菜单）
    matrix.csv              页 / 状态 / 置态命令 / 逐锚点读数 / 判定 / PNG / 重试次数
                            （commands 只含到达该状态的命令；条目后的还原动作不在此列）
    sheet-<page>.png        每页一张联系表（4 列 ≤5 行，格标 `<page> <state>`）
    sheet-all.png           每页首个状态，6×3
    matrix.log              串口原始回显（只有 `# [inject] ...` 工具注记，前缀沿用 Session）

锚点（anchor）三种写法:
    (x, y, 类别[, 容差])                       点探针：该像素 ≈ 主题色（默认容差 16）
    (x0, y0, x1, y1, 类别, 最少像素数[, 容差]) 区域探针：框内 ≥N 个像素 ≈ 主题色
    callable(ctx) → 上述元组或 None            ctx = STATE SNAP 的 focus_track / focus_step /
                                              window_start / window_len；None = 不适用（记 n/a）
    ClassCount(框, 类别, PRESENT, 最少像素数)   第四种：框内该类别的像素数 **≥ N**（存在）
    ClassCount(框, 类别, ABSENT)                或 **== 0**（缺席）——区域探针只有下限，这一种用来做
                                              「同一位置、停止帧缺席 / 播放帧存在」的状态对照
    ClassCount(框, 类别, BAND, 下界, 容差, 上界) 或 **lo ≤ n ≤ hi**（带内，上下都判）——与真实文字同色、
                                              只能按墨量区分的行（DEVICE 未接帧的 `-` 行：设备实测 4 px；
                                              空行 0 与真实文字行 ≥415 都不命中，带取 inject.DEV_DASH_INK）
类别: accent panel panel_hi panel_sel bg text text_dim error track0..track3

播放态条目必须有能区分「播放中」与「停止」的锚点（静态家具不算）：TRANSPORT 的状态行在播放时是 UI_TEXT、
停止时是 UI_TEXT_DIM（无工具结果时），取其 text 像素「播放 ≥ N / 停止 == 0」。

幂等（可重复运行；**工作工程不写 flash，但不是「全程不写 flash」**）:
    前提：`STATE SNAP rec` 必须是 off（走带会录 take）——否则在改动任何状态之前拒绝运行。
    FM6P 四条都由 `@fm6` 宏保证选中轨引擎是 FM6（5E-4 Task 19/20：页重做成库条 + 算法图 +
    六张算子卡；`default/ops/lfo/alg` 四态；锁定页拒绝由 `synth` 场景覆盖）。
    `sample default/files/chop` 不依赖引擎（空源列表 / 文件行 / 波形），引擎值只作可见性区分。
    写 flash 的只有三处（外加可选的 fixture 上传）：① 非 palette 5 设备上强制 SLOOP GO 深色、theme-on 设备上先关
    theme——各置一次 settings dirty，1s 存储任务的静默窗口把 `OBJ_SETTINGS` 写一次（收尾还原
    palette/theme 时至多再一次）；② SELFTEST 条目——chip worker 自检前落盘一次；③ `sample files/chop`
    首次在 `/storage/in` 缺 fixture 时用 `FS PUT` 写入三份 WAV（大小相同则跳过，只碰测试目录、不碰工程/
    设置对象）；④ 上述之外的路径不写（`STORE AUTO OFF` 包住全程，palette 已是 5 且 theme 已关的设备上
    一次都不写）。
    开头记录起点（页 / 选中轨 / 步窗 / palette·theme / autosave 开关 / 四轨引擎·预置 / LIVEHASH）→
    `STORE AUTO OFF` → 停走带 → `UI WINDOW 0 16` + 选轨 0；
    条目内 TAP 改过的参数逐个 `PARAM` 写回，换过引擎的轨 = `ENG TRACK` 回原引擎·预置 + 71 参数
    整份 `PARAM BATCH` 回写（读回核对）。
    **每个条目之后都核对 `LIVEHASH` == 归一起点**（先选回轨 0：song.sel 也是哈希的一部分；无例外）。
    截屏传输失败 ⇒ esptool 复位后整轮重跑；重跑**不重新拍快照**——复位后的 LIVEHASH 必须仍是首轮
    起点，否则终止并报告为 **reboot discarded unsaved edits**（与「漂移」分开：这里是复位把上一轮
    未落盘的改动丢了，不是还原漏项；收口与漂移相同——不还原、autosave 保持 OFF）。
    **唯一的收口路径**（正常结束 / 命令失败 / 其它异常 / Ctrl-C 都走 close_bracket）：
      - 正常：还原选轨 / 步窗 / 页 / palette·theme，核对 LIVEHASH == 起点 ⇒ autosave 回到**原来的**开关；
      - 异常：尽力执行登记的还原，再同样核对；相等 ⇒ autosave 照常恢复；
      - **漂移**（某条目后或收尾核对 LIVEHASH ≠ 起点）：不再做任何还原、不碰 flash，
        打印 `ABORT: hash drift … — autosave left OFF; reboot the device to recover from flash` 并非零退出
        ——让 flash 里的 autosave 副本保持最后一次正确的写入，复位即从它恢复；
      - **复位丢失**（重跑起点的 LIVEHASH ≠ 首轮起点）：不是漂移——上一轮在复位前的改动没落盘；
        同样不还原、不碰 flash，打印 `ABORT: reboot discarded unsaved edits …` 并非零退出；
      - 核对不了（设备无响应）：同样留在 OFF。
    这是对「还原漏项」的闸门（首版曾因空参数向量把一条轨的参数重置成预置默认，靠读 flash 的 autosave
    旧副本才恢复）。`--inject-drift`（隐藏参数，**仅测试用**）在第一条目后不登记还原地改写轨 0 的
    一个参数，用来验证漂移终止路径；跑完须手动 `PARAM 1 <原值>` + `STORE AUTO ON`。

用法:
    python3 scripts/screenshot_matrix.py PORT [--out DIR] [--pages a,b,…] [--retry N]
    python3 scripts/screenshot_matrix.py --selftest       # 离线自测（无设备）
退出码: 0 = 全部 PNG 解码为 1280×720 RGB、命令回显全部匹配、锚点全部命中、每条目后 LIVEHASH 不变、
起点还原；1 = 任一断言/锚点未过、命令失败、哈希漂移或复位丢失；130 = Ctrl-C。
像素锚点只是抽检；**人眼复核联系表是外部门禁**。
依赖: pyserial + Pillow。
"""
import argparse
import csv
import os
import re
import sys
import tempfile
import time
from datetime import datetime
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS_DIR))
sys.path.insert(0, str(SCRIPTS_DIR / "inject"))
import screenshot as shot  # noqa: E402
import inject  # noqa: E402

W, H = 1280, 720
TOL = 16                      # 默认容差（与 inject 的探针同口径，容忍 RGB565 位扩展）
PRESENT, ABSENT, BAND = "present", "absent", "band"   # ClassCount 的三种判定（存在 ≥N / 缺席 ==0 / 带内 lo..hi）
TABCAT = inject.SHELL_H       # 页面区起点 = 壳高 72（theme.h UI_TAB_BAR_H）
PAGES = {name: pid for pid, name in inject.NAV_ORDER}   # 页名 → 页 id（inject 的扁平页表）
MENU_ORDER = tuple(inject.MENU_ORDER)                # 页菜单序 = TAB 轮转 = ui_menu.h
MENU_TITLES = dict(zip(MENU_ORDER, inject.MENU_TITLES))
PAGE_NAME = dict(inject.NAV_ORDER)                   # 页 id → 页名
PARAMS = 71                   # 上游 P_COUNT（三条合成轨的 p[] 长度）
BATCH_PAIRS = 14              # PARAM BATCH 每命令的对数：esp_console max_cmdline_args=32 含命令名，
                              # 15 对（32 个词）实测被拒（设备 matrix-20261125-112557 的用法行回显）
ENGINE_FM6 = 9
MATRIX_PNG = "{page}-{state}.png"
CSV_NAME = "matrix.csv"
SETTLE_S = 0.25               # 置态后、SCR 前的稳定等待（≥ 若干个 30ms UI 拍）
ARMED_TIMEOUT_S = 3.0         # TOOLS 预备窗口 ≈1.5s（ui.arm_t=90 拍）的 2 倍
SELFTEST_TIMEOUT_S = 180.0    # 全量自检实测约 157–165s
SHEET_COLS, ALL_COLS = 4, 6
SELFTEST_CASES = 182


def png_name(entry) -> str:
    return MATRIX_PNG.format(page=entry["page"], state=entry["state"])


# ---------------------------------------------------------------- 主题色 ---
# 锚点颜色只有一个来源：`scripts/theme_colors.json`（`gen-theme-colors.py` 从
# `theme_derive.h` 生成，值 = rgb565 量化后回展的屏幕实测像素）。矩阵按设备当前
# `STATE SNAP set_palette=` 选档；开局归一到 SLOOP GO 深色（palette 5）。
PROBE_PALETTE = inject.PALETTE_INDEX[inject.DEFAULT_PALETTE]


def theme_pixels(palette: int) -> dict:
    """该档 palette 的锚点类别色（bg / panel / … / track0..3）。"""
    return inject.theme_categories(inject.PALETTE_NAMES[palette])


def _count_class(img, box, want, tol):
    """框内 ≈ want（逐通道差 ≤ tol）的像素数；返回 (像素数, 最近的像素色)。"""
    x0, y0, x1, y1 = box
    n, best = 0, None
    for count, rgb in (img.crop((x0, y0, x1, y1)).getcolors(1 << 20) or []):
        d = max(abs(rgb[i] - want[i]) for i in range(3))
        if d <= tol:
            n += count
        if best is None or d < best[0]:
            best = (d, rgb)
    return n, (best[1] if best else None)


class ClassCount:
    """第四种锚点：框内某类别的像素数——PRESENT 要求 ≥ min_count，ABSENT 要求 == 0，
    BAND 要求 min_count ≤ n ≤ max_count（上下都判：空行与满行都不命中，用于「只画了一个 `-`」
    这类与真实文字同色、只能按墨量区分的行）。
    rect 可为 callable(ctx) → (x0, y0, x1, y1) 或 None（不适用）。本类可调用：返回自己的框
    （供 check_anchor / 自测解析），类别色与容差同区域探针。"""

    def __init__(self, rect, cls: str, sense: str, min_count: int = 1, tol: int = TOL,
                 max_count: int = None):
        assert sense in (PRESENT, ABSENT, BAND)
        assert min_count > 0
        assert sense != BAND or max_count >= min_count, "BAND 锚点必须给 max_count ≥ min_count"
        self.rect, self.cls, self.sense, self.min_count, self.tol = rect, cls, sense, min_count, tol
        self.max_count = max_count

    def __call__(self, ctx):
        return self.rect(ctx) if callable(self.rect) else self.rect


class AnyInk:
    """框内**多个类别合计**的像素数 ≥ min_count（DSYN 横幅：dirty = accent、stored = green，
    两态都算「横幅在」；单类 ClassCount 会把另一态判成缺失）。"""

    def __init__(self, rect, classes: tuple, sense: str, min_count: int, tol: int = TOL):
        assert sense == PRESENT
        assert min_count > 0
        self.rect, self.classes, self.sense, self.min_count, self.tol = rect, tuple(classes), sense, min_count, tol

    def __call__(self, ctx):
        return self.rect(ctx) if callable(self.rect) else self.rect


class TextAnchor:
    """盒内文本像素锚点（5F-3 Task 9）：框内多类别合计 ≥ min_count，且盒右侧 12px
    内**没有**同类墨量（文本存在且不越界/不贴边）。颜色可随状态变（选中轨 = trackN、
    成功 = track1、错误 = error），故 classes 是元组。"""

    TAIL = 12

    def __init__(self, rect, classes: tuple = ("text",), min_count: int = 20, tol: int = TOL):
        assert min_count > 0
        self.rect, self.classes, self.min_count, self.tol = rect, tuple(classes), min_count, tol

    def __call__(self, ctx):
        return self.rect(ctx) if callable(self.rect) else self.rect

    def tail(self, box):
        x0, y0, x1, y1 = box
        return (max(x0, x1 - self.TAIL), y0, x1, y1)


def check_anchor(img, anchor, pixels: dict, ctx: dict):
    """返回 (ok, 摘要)；anchor 解析为 None 时返回 (None, "n/a")。"""
    if isinstance(anchor, ClassCount):
        box = anchor(ctx)
        if box is None:
            return None, "n/a"
        n, got = _count_class(img, box, pixels[anchor.cls], anchor.tol)
        if anchor.sense == PRESENT:
            ok = n >= anchor.min_count
            want = f"≥{anchor.min_count}"
        elif anchor.sense == ABSENT:
            ok, want = n == 0, "=0"
        else:
            ok = anchor.min_count <= n <= anchor.max_count
            want = f"{anchor.min_count}..{anchor.max_count}"
        return ok, (f"count{box} {anchor.cls} {anchor.sense} 命中 {n}（{want}）"
                    f" 最近 {got} 期望 {pixels[anchor.cls]}")
    if isinstance(anchor, AnyInk):
        box = anchor(ctx)
        if box is None:
            return None, "n/a"
        n = sum(_count_class(img, box, pixels[c], anchor.tol)[0] for c in anchor.classes)
        return (n >= anchor.min_count,
                f"count{box} {'+'.join(anchor.classes)} PRESENT 命中 {n}（≥{anchor.min_count}）")
    if isinstance(anchor, TextAnchor):
        box = anchor(ctx)
        if box is None:
            return None, "n/a"
        n = sum(_count_class(img, box, pixels[c], anchor.tol)[0] for c in anchor.classes)
        tail = anchor.tail(box)
        tn = sum(_count_class(img, tail, pixels[c], anchor.tol)[0] for c in anchor.classes)
        return (n >= anchor.min_count and tn == 0,
                f"text{box} {'+'.join(anchor.classes)} 墨量 {n}（≥{anchor.min_count}）"
                f" 右{anchor.TAIL}px {tn}（=0）")
    a = anchor(ctx) if callable(anchor) else anchor
    if a is None:
        return None, "n/a"
    if len(a) >= 6:
        x0, y0, x1, y1, cls, min_count = a[:6]
        tol = a[6] if len(a) > 6 else TOL
        want = pixels[cls]
        n, got = _count_class(img, (x0, y0, x1, y1), want, tol)
        return n >= min_count, (f"region({x0},{y0},{x1},{y1}) {cls} 命中 {n}（≥{min_count}）"
                                f" 最近 {got} 期望 {want}")
    x, y, cls = a[:3]
    tol = a[3] if len(a) > 3 else TOL
    got = img.getpixel((x, y))
    want = pixels[cls]
    d = max(abs(got[i] - want[i]) for i in range(3))
    return d <= tol, f"({x},{y}) {cls} 实测 {got} 期望 {want}（容差 {tol}）"


# ---------------------------------------------------------------- 锚点几何 ---
# 全部由 inject 的页面几何常量派生（与各页 *_xy / *_probe 同源），不另抄坐标。

# 壳（spec §7.1）：y∈[0,72) 是单条壳，页面区从 y=72 起（各页锚点 y ≥ TABCAT）。
SHELL_BASE = (620, 4)             # 壳底（UI_PANEL）
SHELL_BOTTOM = (620, TABCAT - 2)  # 壳底缘（仍在壳内）
SHELL_PLAY_BG = (16, 20)          # 播放/停止键底（UI_PANEL_HI）
SHELL_MENU_BG = (70, 20)          # ⋮ 按钮底（UI_PANEL_HI）
TITLE_CHAR_ADV = 13               # Montserrat 20 大写字的平均步进（像素；ui.c 壳标题字体）
TITLE_TAIL_SLACK = 60             # 标题右端余量（字形宽度差的容差）
SHELL_ANCHOR_COUNT = 9            # shell_anchors 的锚点数（自测用它区分页内锚点）


def title_boxes(page: str) -> tuple:
    """标题框内的「字区」与「尾部（应为空）」两个矩形：字区按标题长度给宽度。"""
    x0, y0, x1, y1 = inject.SHELL_TITLE_BOX
    right = min(x1, x0 + TITLE_CHAR_ADV * len(MENU_TITLES[page]) + TITLE_TAIL_SLACK)
    return (x0, y0, right, y1), (right, y0, x1, y1)


def shell_anchors(page: str) -> list:
    """壳锚点（spec §7.1，每个矩阵条目都带）：壳底/底缘、播放键、⋮、标题文本区、
    主/次状态区。

    「标题 = 该页 title」按**像素存在**判：字区（标题长度 × 平均步进 + 余量）里 text 墨量
    ≥ 12×len(title)（空标题 / `?` 即失败），且字区右侧到标题框右端**没有** text 墨
    （标题比该页名字长会穿出字区）。同长度的页（LIVE/SONG/DSYN/FM6P 等）由
    `menu_anchors(page)` 的选中行判别（default 条目的菜单截屏）。"""
    title = MENU_TITLES[page]
    ink_box, tail_box = title_boxes(page)
    return [
        (*SHELL_BASE, "panel"),
        (*SHELL_BOTTOM, "panel"),
        (*SHELL_PLAY_BG, "panel_hi"),
        (*SHELL_MENU_BG, "panel_hi"),
        (*inject.SHELL_MENU_BTN, "text", 6, 16),
        (*ink_box, "text", 12 * len(title), 16),
        ClassCount(tail_box, "text", ABSENT, 1),
        AnyInk(inject.SHELL_PRIMARY_BOX, ("text", "text_dim", "accent", "error"), PRESENT, 60),
        AnyInk(inject.SHELL_SECONDARY_BOX, ("text", "text_dim", "accent"), PRESENT, 40),
    ]


def menu_anchors(page: str) -> list:
    """页菜单打开时的锚点（按页名）：选中行 = 该页在菜单里的行号（panel_sel 底 +
    左侧 accent 条）、下一行是未选中行底、分隔带是 panel_hi。行号来自 inject.menu_row_xy
    同源的几何；`UI MENU` 的 sel 文本断言在运行器里另做。"""
    idx = MENU_ORDER.index(page)
    row_y = inject.MENU_Y + inject.MENU_ROW_H * idx
    other = 0 if idx != 0 else 1
    other_y = inject.MENU_Y + inject.MENU_ROW_H * other
    return [
        ClassCount((inject.MENU_X + 3, row_y + 3, inject.MENU_X + inject.MENU_W - 3,
                    row_y + inject.MENU_ROW_H - 3), "panel_sel", PRESENT, 5000),
        (inject.MENU_X + 5, row_y + inject.MENU_ROW_H // 2, "accent"),
        (inject.MENU_X + inject.MENU_W - 24, other_y + inject.MENU_ROW_H // 2, "panel"),
        (inject.MENU_X + 60, inject.MENU_SEP_Y + 1, "panel_hi"),
    ]


def knob_box(y1: int, y2: int, cls: str, min_count: int, tol: int = TOL):
    """旋钮 0 的文本行（knob.c 的 KNOB_*_Y 相对旋钮对象左上角）。"""
    x, y = inject.param_knob_xy(0)
    return (x - 66, y - 80 + y1, x + 66, y - 80 + y2, cls, min_count, tol)


def _device_dash_row(row: str) -> ClassCount:
    """DEVICE 未接帧的 `-` 行：UI_TEXT 像素数须落在 inject.DEV_DASH_INK 带内。"""
    lo, hi = inject.DEV_DASH_INK
    return ClassCount(inject.device_row_box(row, False), "text", BAND, lo, TOL, hi)


KNOB0_VALUE = knob_box(64, 94, "text", 30)        # 焦点槽的数值 = UI_TEXT
SOUND_ROW_Y = inject.SOUND_ROW_Y                         # 76：SOUND 页眉两行的屏幕 y
SOUND_ROW_BG = (16 + 3, SOUND_ROW_Y + 4, "panel_hi", 10)   # 页眉行底色（行对象不建时该点是 bg）
SOUND_ENGINE_NAME = (16 + 130, SOUND_ROW_Y + 4, 16 + 288 - 54, SOUND_ROW_Y + 32, "accent", 12, 24)
SOUND_PRESET_NAME = (320 + 130, SOUND_ROW_Y + 4, 320 + 384 - 54, SOUND_ROW_Y + 32, "accent", 12, 24)
SOUND_COLLAPSE_MASK = (1 << inject.SOUND_CARD_ENV) | (1 << 12)       # Envelope + Texture：scroll_max 1,688
SOUND_SCROLL_END = inject.sound_scroll_max(0)                        # 全展开：1,932
SOUND_PICK_NAMES = ("ANALOG", "DIGITAL")                            # chip 几何只需前两个名字
SOUND_PICK_CHIP0 = inject.sound_chip_xy(SOUND_PICK_NAMES, 0)
SOUND_PICK_CHIP0_BOX = (SOUND_PICK_CHIP0[0] - 20, SOUND_PICK_CHIP0[1] - 16,
                        SOUND_PICK_CHIP0[0] + 20, SOUND_PICK_CHIP0[1] + 16, "accent", 200, 24)
SOUND_PICK_Y0 = TABCAT + inject.SOUND_PICK_Y + inject.SOUND_PICK_LIST_Y_SYNTH
SOUND_PICK_ENGINE_TEXT = (inject.SOUND_PICK_LIST_X + 12, SOUND_PICK_Y0 + 4,
                          inject.SOUND_PICK_LIST_X + 200, SOUND_PICK_Y0 + inject.SOUND_PICK_ROW_H - 2,
                          "accent", 20, 24)
SOUND_PICK_PRESET_TEXT = (inject.SOUND_PICK_LIST_X + 12, SOUND_PICK_Y0 + 4,
                          inject.SOUND_PICK_LIST_X + 500, SOUND_PICK_Y0 + 320, "accent", 20, 24)
SOUND_STATES = ("default", "scrolled", "picker-engine", "picker-preset", "drum", "collapsed")
# DSYN 页（5E-3 Task 15）三态锚点：几何取 inject 的 DSYN_* 宏（与 page_dsyn.c / dsyn_layout.c 同源）。
# 横幅用 AnyInk：dirty = accent、stored = green 两态都算「横幅在」；Swift = 卡片标题墨量。
def _dsyn_card_title(card: int) -> ClassCount:
    title, x, y, w, h, cols, n = inject.DSYN_CARDS[card]
    return ClassCount((x + 8, TABCAT + y + 4, x + 168, TABCAT + y + 26), "text", PRESENT, 40)


def _dsyn_focus(flat: int, cls: str):
    return (*inject.dsyn_focus_probe(flat), cls)


DSYN_BANNER = AnyInk(inject.DSYN_BANNER_BOX, ("accent", "track1"), PRESENT, 100)
DSYN_STORE = ClassCount(inject.DSYN_STORE_BOX, "accent", PRESENT, 500)
# FM6P 页（5E-4 Task 19/20）四态锚点：库条选中轨 chip（accent）/槽 chip（panel_hi）、
# 算法图的载波方框（accent 墨量）、算子卡选中边框、LFO/PEG 标题墨量、LFO 焦点框。
FM6P_TRACK0_CHIP = (inject.FM6P_LIB[0] + inject.FM6P_LIB_TRACK_X + 6,
                    inject.FM6P_LIB[1] + inject.FM6P_LIB_ROW1_Y + inject.FM6P_LIB_BTN_H // 2 + TABCAT)
FM6P_DIAG_BOX = (inject.FM6P_VOICE[0] + inject.FM6P_DIAG_X,
                 TABCAT + inject.FM6P_VOICE[1] + inject.FM6P_DIAG_Y,
                 inject.FM6P_VOICE[0] + inject.FM6P_DIAG_X + inject.FM6P_DIAG_W,
                 TABCAT + inject.FM6P_VOICE[1] + inject.FM6P_DIAG_Y + inject.FM6P_DIAG_H)
FM6P_DIAG_INK = ClassCount(FM6P_DIAG_BOX, "accent", PRESENT, 50)
FM6P_LFO_TITLE = ClassCount((inject.FM6P_LFO_X + 10, TABCAT + inject.FM6P_LFO_Y + 2,
                             inject.FM6P_LFO_X + 180, TABCAT + inject.FM6P_LFO_Y + 24),
                            "text", PRESENT, 10)
FM6P_PEG_TITLE = ClassCount((inject.FM6P_PEG_X + 10, TABCAT + inject.FM6P_PEG_Y + 2,
                             inject.FM6P_PEG_X + 180, TABCAT + inject.FM6P_PEG_Y + 24),
                            "text", PRESENT, 10)
FM6P_ALG_MENU_BOX = (inject.FM6P_ALG_MENU_X, TABCAT + inject.FM6P_ALG_MENU_Y,
                     inject.FM6P_ALG_MENU_X + 8 * inject.FM6P_ALG_MENU_CELL_W,
                     TABCAT + inject.FM6P_ALG_MENU_Y + 4 * inject.FM6P_ALG_MENU_CELL_H)
FM6P_ALG_SELECTED = ClassCount(FM6P_ALG_MENU_BOX, "accent", PRESENT, 500)
FM6P_ALG_TITLE = ClassCount((inject.FM6P_MENU_X + 20, TABCAT + inject.FM6P_MENU_Y + 4,
                             inject.FM6P_MENU_X + 460, TABCAT + inject.FM6P_MENU_Y + 28),
                            "text", PRESENT, 20)
FM6P_ALG_CELLS = ClassCount(FM6P_ALG_MENU_BOX, "panel", PRESENT, 1000)


def _fm6p_focus(flat: int, cls: str):
    x, y, w, h = inject.fm6p_knob_rect(flat)
    return (x + 3, TABCAT + y + h // 2, cls)


SAMPLE_STATES = ("default", "files", "chop")
MIXER_STATES = ("default", "muted", "editing")
DSYN_STATES = ("default", "noise", "lanes")
FM6P_STATES = ("default", "ops", "lfo", "alg")
PATTERNS_STATES = ("default", "drums")
MIXER_STRIP_X0 = inject.MIXER_STRIP_X0
MIXER_STRIP_W = inject.MIXER_STRIP_W
MIXER_STRIP_PITCH = inject.MIXER_STRIP_PITCH


def _mixer_box(k: int, y0: int, y1: int) -> tuple:
    x = MIXER_STRIP_X0 + k * MIXER_STRIP_PITCH
    return (x, y0, x + MIXER_STRIP_W, y1)


def _mixer_btn_box(k: int, b: int) -> tuple:
    """按钮矩形（MUTE/SOLO/EDIT 各 88×44，含圆角外的底色判定用整框）。"""
    x, y = inject.mixer_btn_xy(k, b)
    return (x - 44, y - 22, x + 44, y + 22)


def _mixer_btn_text_box(k: int, b: int) -> tuple:
    """按钮内框（避开圆角外的页面底色）：文案的像素判定用。"""
    x0, y0, x1, y1 = _mixer_btn_box(k, b)
    return (x0 + 8, y0 + 6, x1 - 8, y1 - 6)


def _mixer_title(k: int, cls: str, sense: str = PRESENT, n: int = 100) -> ClassCount:
    """标题行文字类像素（选中轨 = 轨色 / 未选中 = UI_TEXT）。"""
    return ClassCount(_mixer_box(k, 112, 148), cls, sense, n)


def _mixer_level_text() -> ClassCount:
    """电平读数行（14pt 等宽居中数字）= UI_TEXT；14pt 的精确色像素比旧 16pt 少（3 位数
    实测 19），阈值取 15——仍能区分「有读数」与空行（0），不是语义放宽。"""
    x0 = MIXER_STRIP_X0
    return ClassCount((x0 + 90, 152, x0 + MIXER_STRIP_W - 90, 176), "text", PRESENT, 15)


def sound_ring_anchor(card: int, slot: int, cls: str, collapsed: int = 0, scroll: int = 0) -> tuple:
    """与 inject.sound_ring_probe 同一点：135° 环起点，避开名称字形与数值弧的 rounded 起点帽。"""
    rect = inject.sound_slot_rect(collapsed, scroll, card, slot)
    cx, cy = inject.sound_slot_xy(rect)
    return (cx - 31, cy + 31, cls, 16)


# Samples 页（5E-2 Task 10/11）锚点：几何全部取 inject 的 `SAMPLE_*` 宏（与 page_sample_layout.h 同源）。
SAMPLE_HEADER_SLOT = (inject.SAMPLE_SLOT_X + 8, TABCAT + inject.SAMPLE_HEADER_Y + 4,
                      inject.SAMPLE_SLOT_X + inject.SAMPLE_SLOT_W - 8,
                      TABCAT + inject.SAMPLE_HEADER_Y + inject.SAMPLE_HEADER_H - 4, "panel_hi", 200)
SAMPLE_FILES_CHIP = (inject.SAMPLE_FILES_X + 4, TABCAT + inject.SAMPLE_MODE_Y + 4,
                     inject.SAMPLE_FILES_X + inject.SAMPLE_MODE_W - 4,
                     TABCAT + inject.SAMPLE_MODE_Y + inject.SAMPLE_MODE_H - 4, "accent", 500)
SAMPLE_CHOP_CHIP = (inject.SAMPLE_CHOP_X + 4, TABCAT + inject.SAMPLE_MODE_Y + 4,
                    inject.SAMPLE_CHOP_X + inject.SAMPLE_MODE_W - 4,
                    TABCAT + inject.SAMPLE_MODE_Y + inject.SAMPLE_MODE_H - 4, "accent", 500)
SAMPLE_EMPTY_HINT = (inject.SAMPLE_CARD_X + 40, TABCAT + inject.SAMPLE_FILE_ROW_Y + 20,
                     inject.SAMPLE_CARD_X + inject.SAMPLE_CARD_W - 40,
                     TABCAT + inject.SAMPLE_FILE_ROW_Y + 60, "text_dim", 40)
SAMPLE_CARD_BG = (inject.SAMPLE_CARD_X + 4, TABCAT + inject.SAMPLE_CARD_Y + 8, "panel", 10)
SAMPLE_FILE_ROW = ClassCount(inject.sample_ui_file_row_box(0), "panel_sel", PRESENT, 100)
SAMPLE_FILE_NAME = (inject.SAMPLE_COL_NAME_X, TABCAT + inject.SAMPLE_FILE_ROW_Y,
                    inject.SAMPLE_COL_NAME_X + inject.SAMPLE_COL_NAME_W,
                    TABCAT + inject.SAMPLE_FILE_ROW_Y + inject.SAMPLE_FILE_ROW_H, "text", 30)
# 播放标记是 14pt 等宽的 ">"（不是旧 16pt 的粗箭头）：精确 accent 像素实测 3，
# 阈值取 2（仍与空行 0 区分；阈值随 Task 9 字体度量重标）。
SAMPLE_PLAY_GLYPH = (inject.SAMPLE_COL_PLAY_X, TABCAT + inject.SAMPLE_FILE_ROW_Y,
                     inject.SAMPLE_COL_PLAY_X + inject.SAMPLE_COL_PLAY_W,
                     TABCAT + inject.SAMPLE_FILE_ROW_Y + inject.SAMPLE_FILE_ROW_H, "accent", 2)
SAMPLE_USAGE_BAR = (inject.SAMPLE_USAGE_X, TABCAT + inject.SAMPLE_USAGE_Y,
                    inject.SAMPLE_USAGE_X + inject.SAMPLE_USAGE_W,
                    TABCAT + inject.SAMPLE_USAGE_Y + inject.SAMPLE_USAGE_H, "accent", 1000)
SAMPLE_WAVE_PEAKS = (inject.SAMPLE_WAVE_X, TABCAT + inject.SAMPLE_WAVE_Y,
                     inject.SAMPLE_WAVE_X + inject.SAMPLE_WAVE_W,
                     TABCAT + inject.SAMPLE_WAVE_Y + inject.SAMPLE_WAVE_H, "text_dim", 100)
SAMPLE_SELECTED_CHOP = (inject.SAMPLE_WAVE_X + 6, TABCAT + inject.SAMPLE_WAVE_Y + 12,
                        inject.SAMPLE_WAVE_X + inject.SAMPLE_WAVE_W // 8,
                        TABCAT + inject.SAMPLE_WAVE_Y + inject.SAMPLE_WAVE_H - 12, "panel_sel", 100)
SAMPLE_MARK = (inject.SAMPLE_WAVE_X + 1, TABCAT + inject.SAMPLE_WAVE_Y + 80, "accent", 8)
SAMPLE_PAD = lambda i, cls: ClassCount(  # noqa: E731
    (inject.SAMPLE_PAD_X0 + i * inject.SAMPLE_PAD_PITCH + 4,
     TABCAT + inject.SAMPLE_PAD_Y + 4,
     inject.SAMPLE_PAD_X0 + i * inject.SAMPLE_PAD_PITCH + inject.SAMPLE_PAD_W - 4,
     TABCAT + inject.SAMPLE_PAD_Y + inject.SAMPLE_PAD_H - 4), cls, PRESENT, 400)
TOOLS_FILL = lambda i: (inject.TOOLS_CHIP[i][0] - 150, inject.TOOLS_CHIP[i][1] - 52)  # noqa: E731
# LIVE 工具条 PLAY 按钮（page_live.c 的 LIVE_PLAY_X=16 / LIVE_TB_BTN_Y=14 / 88×40）：播放 =
# UI_ACCENT 实色（文字 UI_BG）、停止 = accent 41% 混 panel 的底色（page_live.c live_draw_toolbar）。
# 播放态条目 = 该框的 accent 计数 PRESENT，default 同框 ABSENT（状态对照锚点，见 _check_state_contrast）。
LIVE_PLAY_BOX = (16, TABCAT + 14, 16 + 88, TABCAT + 14 + 40)


def live_play_accent(sense: str):
    return ClassCount(LIVE_PLAY_BOX, "accent", sense, 400 if sense == PRESENT else 1)


def E(page: str, state: str, setup: list, specific: list, post: tuple = ()) -> dict:
    return {"page": page, "state": state, "setup": list(setup),
            "anchors": shell_anchors(page) + list(specific), "post": list(post)}


def _page_cmd(page: str) -> tuple:
    return (f"UI {page}", rf"UI page={page} \({PAGES[page]}\)")


DEV_PAGE_BOX = (0, TABCAT, W, TABCAT + len(inject.DEV_ROW) * inject.DEV_ROW_H)   # DEVICE 页 8 行的页面区

# RECORDER（5E-6 Task 31/32）：四态锚点。几何取 page_recorder_layout.h 的屏幕绝对坐标
# （与 inject.REC_* 同源）。recording = 红 Stop / 红计时 / 红 REC 徽章；test = Test chip
# accent 实色 / 状态行 INPUT TEST（UI_TEXT_DIM）/ Spectrum 卡标题；no-link = NO FM-1 黄徽章 /
# Rec 按钮灰（accent 缺席）/ 标题。default 条目在 MATRIX 里单独定义（任一徽章在场）。
# 页名在壳里（5F-4 Task 11 删除页内 `RECORDER` 标题）：页眉左侧改为 Rec 按钮实色
# （idle = accent，见下方 `ClassCount((24, 96, 144, 136), "accent", …)`）。
RECORDER_HEADER_GAP = ClassCount((424, 96, 992, 136), "bg", PRESENT, 20000)
RECORDER_STATUS = ClassCount((24, 648, 1256, 680), "text_dim", PRESENT, 40)
RECORDER_SPECTRUM_TITLE = ClassCount((36, 402, 548, 428), "text", PRESENT, 40)


# ---------------------------------------------------------------- 矩阵定义 ---
# setup / post 的每一项: "console 命令" | ("console 命令", 期望正则) | "@宏"（见 MACROS）。
# 顺序即执行顺序（页按 NAV_ORDER）；SYSTEM 的 selftest 放最后——worker 收尾把 AUTO 打开。
MATRIX = [
    # MIXER（5B-2）：默认 / 静音 / 编辑中三态。default = 归一选轨 0（标题轨色 + EDITING）；
    # muted = 轨 1 MUTE（UI_ERROR 底 + MUTED 深色文案）且轨 2 SOLO（UI_ACCENT 底）；
    # editing = 选轨 3（标题橙 + EDITING 移到第 3 条）。条带几何与 inject.mixer_* 同源
    # （page_mixer.c 宏）。
    E("mixer", "default", [_page_cmd("mixer"), "@mixer_default"], [
        _mixer_title(0, "track0"), _mixer_level_text(),
        TextAnchor(_mixer_box(0, 112, 148), ("track0",), 100),   # 通道名文本存在且不贴右缘
        (*inject.mixer_fader_xy(0, inject.MIXER_TRACK_BOTTOM - 6), "accent", 16),
        (*inject.mixer_fader_xy(0, inject.MIXER_TRACK_TOP + 10), "panel_hi", 10)]),
    E("mixer", "muted", [_page_cmd("mixer"), "@mixer_muted"], [
        _mixer_title(0, "track0"),
        ClassCount(_mixer_btn_box(1, 0), "error", PRESENT, 500),
        # MUTED 文案（深色 UI_BG）：取按钮内框避开圆角外的页面底色
        ClassCount(_mixer_btn_text_box(1, 0), "bg", PRESENT, 40),
        # 同一帧的 SOLO 强调色底（轨 2）
        ClassCount(_mixer_btn_box(2, 1), "accent", PRESENT, 500)]),
    E("mixer", "editing", [_page_cmd("mixer"), "@mixer_editing"], [
        _mixer_title(3, "track3"), _mixer_title(0, "track0", ABSENT, 20),
        ClassCount(_mixer_btn_box(3, 2), "text", PRESENT, 20)]),
    # SOUND 卡片仪表盘：六态均由独立宏置态；锚点与 sound 场景共用布局/环带几何。
    E("sound", "default", ["@track0", _page_cmd("sound"), "@sound_default"], [
        SOUND_ROW_BG, (*inject.sound_card_probe(0, 0, 0), "panel", 10), sound_ring_anchor(0, 0, "panel_hi"),
        TextAnchor((inject.SOUND_VIEW_X + 12, 152 + 8, inject.SOUND_VIEW_X + 616 - 32, 152 + 27),
                   ("text",), 30)]),   # 卡标题 "Global"（16→14 档）在盒内且不贴右缘
    E("sound", "scrolled", ["@track0", _page_cmd("sound"), "@sound_scrolled"], [
        (*inject.sound_card_probe(0, SOUND_SCROLL_END, 12), "panel", 10),
        (*inject.sound_gap_probe(0, SOUND_SCROLL_END, 12), "bg", 10),
        (16, TABCAT + 46, 1088, TABCAT + 72, "text_dim", 24, 40)]),
    E("sound", "picker-engine", ["@track0", _page_cmd("sound"), "@sound_picker_engine"], [
        (inject.SOUND_PICK_X, 420, "panel_hi", 10), SOUND_PICK_CHIP0_BOX,
        (*inject.sound_chip_probe(SOUND_PICK_NAMES, 1), "panel_hi", 10), SOUND_PICK_ENGINE_TEXT]),
    E("sound", "picker-preset", ["@track0", _page_cmd("sound"), "@sound_picker_preset"], [
        (inject.SOUND_PICK_X, 420, "panel_hi", 10), SOUND_PICK_CHIP0_BOX, SOUND_PICK_PRESET_TEXT]),
    E("sound", "drum", ["@track0", _page_cmd("sound"), "@sound_drum"], [
        (320, SOUND_ROW_Y + 4, 1080, SOUND_ROW_Y + 32, "error", 200, 16),
        (*inject.sound_sel_xy(3), "panel_sel", 10), sound_ring_anchor(inject.SOUND_CARD_ENV, 0, "panel")]),
    E("sound", "collapsed", ["@track0", _page_cmd("sound"), "@sound_collapsed"], [
        (*inject.sound_card_probe(SOUND_COLLAPSE_MASK, 0, inject.SOUND_CARD_ENV), "panel", 10),
        (*inject.sound_gap_probe(SOUND_COLLAPSE_MASK, 0, inject.SOUND_CARD_ENGINE), "bg", 10),
        sound_ring_anchor(inject.SOUND_CARD_ENGINE, 0, "panel_hi", SOUND_COLLAPSE_MASK)]),
    E("tools", "default", [_page_cmd("tools")], [
        (*TOOLS_FILL(0), "panel_hi"), (*inject.TOOLS_STATUS_BOX, "text_dim", 40),
        TextAnchor((408, TABCAT + 120, 408 + 360, TABCAT + 260), ("text",), 100)]),  # INIT SOUND（28pt）
    E("tools", "armed", [_page_cmd("tools"), "@armed"], [
        (*TOOLS_FILL(0), "accent"), (*TOOLS_FILL(1), "panel_hi"), (*inject.TOOLS_STATUS_BOX, "accent", 40)],
       post=("@armed_timeout",)),           # 截屏后等窗口过期，再点一次证明「未执行」
    # SAMPLE（5E-2 Task 10 独立页 / Task 11 三态）：default = 空源列表 + files 模式；files = Open/Pick 三份
    # fixture 后的文件行（行选中底 / 文件名 / 用量条）；chop = 同一批源 + Equal 8 标记（波形 / 选中 chop /
    # 标记线 / 键垫）。状态用 `UI SAMPLE …` 与页面动作同一路径，不写槽、不改引擎。
    E("sample", "default", ["@track0", _page_cmd("sample"), "@sample_clear"], [
        SAMPLE_HEADER_SLOT, SAMPLE_FILES_CHIP, SAMPLE_EMPTY_HINT, SAMPLE_CARD_BG,
        TextAnchor((inject.SAMPLE_SLOT_X, TABCAT + inject.SAMPLE_HEADER_Y,
                    inject.SAMPLE_SLOT_X + inject.SAMPLE_SLOT_W,
                    TABCAT + inject.SAMPLE_HEADER_Y + inject.SAMPLE_HEADER_H), ("text",), 100)]),
    E("sample", "files", ["@track0", _page_cmd("sample"), "@sample_files"], [
        SAMPLE_HEADER_SLOT, SAMPLE_FILES_CHIP, SAMPLE_FILE_ROW, SAMPLE_FILE_NAME,
        SAMPLE_PLAY_GLYPH, SAMPLE_USAGE_BAR]),
    E("sample", "chop", ["@track0", _page_cmd("sample"), "@sample_chop"], [
        SAMPLE_CHOP_CHIP, SAMPLE_WAVE_PEAKS, SAMPLE_SELECTED_CHOP, SAMPLE_MARK,
        SAMPLE_PAD(0, "accent"), SAMPLE_PAD(1, "panel_hi")]),
    # DSYN（5E-3 Task 15）：三态 = 默认（kit 0 / lane 0 / WAVE 焦点）/ NOISE 卡（焦点挪到 NOISE）/
    # lane 5（LOW TOM）+ OUTPUT 卡焦点。置态只用 `UI DSYN KIT/LANE/PAGE`（纯 UI 选择，不写引擎、
    # 不分 LOCAL/COMPANION）；锚点覆盖四张卡的标题墨量、16 垫两端（选中 accent / 未选中 panel_hi）、
    # Store 实色按钮、横幅墨量（dirty accent / stored green 都算在场）与焦点框 accent/panel 对照。
    E("dsyn", "default", [_page_cmd("dsyn"), "@dsyn_default"], [
        (*inject.dsyn_kit_chip_probe(0), "panel_hi"),
        (*inject.dsyn_lane_probe(0), "accent"), (*inject.dsyn_lane_probe(15), "panel_hi"),
        DSYN_STORE, DSYN_BANNER,
        _dsyn_card_title(0), _dsyn_card_title(1), _dsyn_card_title(2), _dsyn_card_title(3),
        TextAnchor((16 + 112, TABCAT + 44 + 30, 16 + 112 + 180, TABCAT + 44 + 62),
                   ("text",), 100),   # "Use on drum track"（16→14 档）
        _dsyn_focus(0, "accent"), _dsyn_focus(11, "panel")]),
    E("dsyn", "noise", [_page_cmd("dsyn"), "@dsyn_noise"], [
        (*inject.dsyn_kit_chip_probe(0), "panel_hi"), (*inject.dsyn_lane_probe(0), "accent"),
        DSYN_BANNER, _dsyn_card_title(1),
        _dsyn_focus(11, "accent"), _dsyn_focus(0, "panel")]),
    E("dsyn", "lanes", [_page_cmd("dsyn"), "@dsyn_lanes"], [
        (*inject.dsyn_lane_probe(5), "accent"), (*inject.dsyn_lane_probe(0), "panel_hi"),
        (*inject.dsyn_lane_probe(15), "panel_hi"), DSYN_BANNER, _dsyn_card_title(3),
        _dsyn_focus(23, "accent"), _dsyn_focus(0, "panel")],
       post=[("UI DSYN LANE 0", r"UI DSYN kit=0 lane=0")]),
    # FM6P（5E-4 Task 19/20）：四态 = 默认（Live 芯片/库条/算法图/OP1 卡/LFO/PEG）/
    # 选中 OP3 卡（边框 + 卡首槽焦点）/ LFO 焦点（焦点框挪到 LFO 首槽）/ ALG 选择器（选中算法格）。
    # 置态只用 `UI FM6P`（页内量）与 TAP 打开 ALG 菜单；不写 patch、不改引擎（@fm6 只在需要时换引擎并登记还原）。
    E("fm6p", "default", ["@fm6", _page_cmd("fm6p")], [
        (*FM6P_TRACK0_CHIP, "accent"), (*inject.FM6P_SLOT_PROBE, "panel_hi"),
        (*inject.FM6P_OP1_BORDER_PROBE, "accent"), FM6P_DIAG_INK,
        # 页名在壳里（5F-4 Task 11 删标题）：Live 芯片左移到 x=16（accent 实色），
        # 标题原占位（184..992）必须是纯底 —— 防重复标题回归。
        ClassCount((16, TABCAT + 4, 88, TABCAT + 32), "accent", PRESENT, 600),
        ClassCount((184, TABCAT + 4, 992, TABCAT + 32), "bg", PRESENT, 20000),
        FM6P_LFO_TITLE, FM6P_PEG_TITLE]),
    E("fm6p", "ops", ["@fm6", _page_cmd("fm6p"),
                      ("UI FM6P OP 2", r"UI FM6P track=\d+ slot=\d+ op=2 focus=42 live=\d")], [
        (*inject.FM6P_OP3_BORDER_PROBE, "accent"), _fm6p_focus(42, "accent"),
        (*inject.FM6P_OP1_BORDER_PROBE, "panel"), FM6P_DIAG_INK]),
    E("fm6p", "lfo", ["@fm6", _page_cmd("fm6p"),
                      ("UI FM6P FOCUS 129", r"UI FM6P track=\d+ slot=\d+ op=\d+ focus=129 live=\d")], [
        _fm6p_focus(129, "accent"), _fm6p_focus(136, "panel_hi"),
        FM6P_LFO_TITLE, FM6P_PEG_TITLE]),
    E("fm6p", "alg", ["@fm6", _page_cmd("fm6p"),
                      ("TAP %d %d" % inject.fm6p_alg_pick_xy(),
                       r"-> FM6P track=\d+ slot=\d+ op=\d+ select")], [
        FM6P_ALG_SELECTED, FM6P_ALG_TITLE, FM6P_ALG_CELLS],
       post=("@fm6_alg_close",)),
    # SEQ（5D-1a Task 2 骨架；5D-1b Task 4 起）：default = 选轨 0（合成轨）⇒ 钢琴卷帘（行高 / 滚量随轨内音符
    # 变，不取音符条与键列音名作锚点——那些由 seq 场景 ⓪b 的受控种子覆盖）。锚点几何与 page_seq.c 的宏同源
    # （控制条按钮 y=18 高 32、LIVE x=368 宽 88、格宽 64、lane 列 64、表头 26、控制条两行 108）：LIVE 芯片内角
    # （accent）、CLEAR 芯片内角（panel_hi）、-12 启用态（panel_hi；合成轨的卷帘移调，Task 8 起按现状）、
    # 步号表头两组的交替底（panel / panel_hi）、粘性键列角格（panel）、第二行工具行底（panel，x=640 在 `STEP n`
    # 按钮 512..600 之外）；`STEP n` 的下半 (564,168) 两张条目各取一个锚点（启用未选中 = panel_hi；字靠上，内角压在字形上）。
    # 5E-5 Task 25：`SAVE` 按钮（x 904..960）在两种轨型上都有 ⇒ 各加一个 panel_hi 锚点；`STEP n` 与 `ROT`
    # 之间的缝随宽度收紧变成 600..608。
    # seq drum（Task 5，LOCAL）：选中鼓轨、步 1 KICK = HARD（轨色不透明）、步 2 SNARE / 步 3 HAT 亮（SOFT，不取锚点：
    # 透明度混色不在主题色表里）、空格 = 组交替底、光标在步 3 ⇒ 表头选中底（panel_sel）、lane 名列灰字。
    E("seq", "drum", ["@seq_drum"], [
        (*inject.seq_cell_xy(0, inject.SEQ_KICK), "track3"),
        (*inject.seq_cell_xy(3, inject.SEQ_KICK), "panel"),
        (inject.SEQ_LANE_W + 2 * inject.SEQ_CW + 6, TABCAT + inject.SEQ_BAR_H + 8, "panel_sel"),
        (inject.SEQ_BTN_X0 + 10, TABCAT + 18 + 8, "accent"),
        (inject.SEQ_TOOL_X0 + 512 + 36, TABCAT + inject.SEQ_BAR_ROW1_H + 4 + 24, "panel_hi"),  # 第二行 `STEP n`（鼓轨唯一按钮；启用未选中；字靠上 ⇒ 取下半）
        (*inject.seq_tool_xy(inject.SEQ_SAVE), "panel_hi"),                        # 5E-5 Task 25：SAVE（两种轨型都有）
        (2, TABCAT + inject.SEQ_BAR_H + inject.SEQ_HDR_H, 58, TABCAT + 720 - TABCAT - 8, "text_dim", 60)]),
    E("seq", "default", ["@track0", _page_cmd("seq")], [
        (368 + 10, TABCAT + 18 + 8, "accent"),
        (368 + 88 + 8 + 10, TABCAT + 18 + 8, "panel_hi"),
        # (658,98) 原为 "bg"（-12 禁用态）：5D-1b 起 ±12 在合成轨 = 卷帘移调，已启用 ⇒ 次级按钮底（原写 bg 时该点是禁用态底）
        (368 + 88 + 8 + 96 + 8 + 72 + 8 + 10, TABCAT + 18 + 8, "panel_hi"),
        (inject.SEQ_LANE_W + 6, TABCAT + inject.SEQ_BAR_H + 8, "panel"),
        (inject.SEQ_LANE_W + 4 * inject.SEQ_CW + 6, TABCAT + inject.SEQ_BAR_H + 8, "panel_hi"),
        (8, TABCAT + inject.SEQ_BAR_H + 4, "panel"),
        (604, TABCAT + 68 + 20, "panel"),   # STEP（止于 600）与 ROT（起于 608）之间的 8px 缝；612 会落进 ROT
        (inject.SEQ_TOOL_X0 + 512 + 36, TABCAT + inject.SEQ_BAR_ROW1_H + 4 + 24, "panel_hi"),  # 第二行 `STEP n`（启用未选中；字靠上 ⇒ 取下半）
        (*inject.seq_tool_xy(inject.SEQ_SAVE), "panel_hi"),                      # 5E-5 Task 25：SAVE（两种轨型都有）
        TextAnchor((464, TABCAT + 18, 560, TABCAT + 50), ("text",), 30)]),       # CLEAR 按钮文本（盒内且不贴右缘）
    # LIVE（5D-2 Task 4 注册的页；Task 6 退役 PLAY/TRANSPORT 后由它承接走带两态）。
    # 坐标取 page_live.c 的宏：PLAY (16,14,88,40)、STOP (112,14,88,40)、MIX 卡 (16,76,648,564)、
    # FX 卡 (676,76,588,564)、卡间缝 664..676。播放态 = 工具条 PLAY 实色（accent）对 default 的
    # 同框 ABSENT 对照；post @stop 把播放收口（条目之后的 LIVEHASH 核对要求状态可复现）。
    E("live", "default", [_page_cmd("live")], [
        (112 + 20, TABCAT + 14 + 20, "panel_hi"),                                  # STOP 按钮底
        (16 + 4, TABCAT + 76 + 200, "panel"),                                      # MIX 卡左侧内边距
        (676 + 4, TABCAT + 76 + 200, "panel"),                                     # FX 卡左侧内边距
        (16 + 648 + 6, TABCAT + 76 + 200, "bg"),                                   # 两卡之间的页面底
        live_play_accent(ABSENT)]),                                                # 停止：PLAY 不是实色
    E("live", "playing", ["@play", "@playing"], [
        (112 + 20, TABCAT + 14 + 20, "panel_hi"),                                  # STOP 按钮底（不随播放变）
        live_play_accent(PRESENT)],                                                # 播放：PLAY 实色
       post=("@stop",)),
    # PATTERNS（5E-5 Task 24）：两个入口 = 钢琴 / 鼓。kind chip 是自绘控件，置态走 TAP（与页面
    # 回调同一动作）；锚点取 chip 填充、首行行底、缩略图墨量与 Load 按钮。种子由 Task 22 保证。
    E("patterns", "default", [_page_cmd("patterns"),
                              ("TAP %d %d" % inject.PAT_CHIP_PIANO,
                               r"-> PATTERNS kind=piano row=- select")], [
        (*inject.PAT_CHIP_PIANO_PROBE, "accent", 10), (*inject.PAT_CHIP_DRUMS_PROBE, "panel_hi", 10),
        (24, TABCAT + 56 + 8, "panel", 8),
        ClassCount((16 + 8, TABCAT + 56 + 8, 16 + 8 + 208, TABCAT + 56 + 62), "accent", PRESENT, 40),
        # 页名在壳里（5F-4 Task 11 删标题）：chip 左移到 x=24；标题原占位（384..780）
        # 必须是纯底 —— 防重复标题回归。
        ClassCount((384, TABCAT + 4, 780, TABCAT + 40), "bg", PRESENT, 12000),
        (*inject.PAT_LOAD, "panel_hi", 10)]),
    E("patterns", "drums", [_page_cmd("patterns"),
                            ("TAP %d %d" % inject.PAT_CHIP_DRUMS,
                             r"-> PATTERNS kind=drum row=- select")], [
        (*inject.PAT_CHIP_PIANO_PROBE, "panel_hi", 10), (*inject.PAT_CHIP_DRUMS_PROBE, "accent", 10),
        (24, TABCAT + 56 + 8, "panel", 8),
        ClassCount((16 + 8, TABCAT + 56 + 8, 16 + 8 + 208, TABCAT + 56 + 62), "track3", PRESENT, 40),
        (*inject.PAT_LOAD, "panel_hi", 10)]),
    # RECORDER（5E-6 Task 31；第 9 组 REC 单页）：default + Task 32 的 recording/test/no-link。
    # 锚点 = 页眉空带纯底（标题已删）、Rec 按钮的 accent 实色、右上状态徽章（READY 绿 / NO FM-1
    # 黄 / NO SD 灰，三态合计）、Test chip 未选中底、Compressor 卡标题文本。
    E("recorder", "default", ["@recorder_connected", _page_cmd("recorder")], [
        RECORDER_HEADER_GAP,
        ClassCount((24, 96, 144, 136), "accent", PRESENT, 2000),
        AnyInk(inject.REC_BADGE_BOX, ("track1", "accent", "text_dim"), PRESENT, 2000),
        # 徽章底为状态色、文字是 UI_BG；左右各内缩 8px（圆角外露出的页面 bg 不算文本）
        TextAnchor((inject.REC_BADGE_BOX[0] + 8, inject.REC_BADGE_BOX[1],
                    inject.REC_BADGE_BOX[2] - 8, inject.REC_BADGE_BOX[3]), ("bg",), 30),
        TextAnchor((24, 682, 1256, 720), ("text_dim",), 80),    # 底部 "REC -> /sdcard/REC …"（最长左对齐行）
        (276 + 6, 96 + 6, "panel_hi", 10),          # Test chip 左上内缘（避开居中文字）
        ClassCount((24, 192, 724, 218), "text", PRESENT, 60)]),
    # recording（Task 32）：页内 TAP Rec 起录（同页按钮变红 Stop）；因 SCR 与 SD 写盘并发会超时，
    # 宏在起录后 quiesce UI + REC STOP（红帧冻结），post 删文件并恢复 UI。
    # 锚点 = 红 Stop 实色 ≥2,000 px、红计时文本、红 REC 徽章；@recorder_connected 先按链路
    # 条件 Skip（未接 FM-1 时这三条与 test 都是 SKIP，不是通过）。
    E("recorder", "recording", ["@recorder_connected", _page_cmd("recorder"), "@recorder_rec_start"], [
        ClassCount((24, 96, 144, 136), "error", PRESENT, 2000),
        ClassCount((160, 96, 260, 136), "error", PRESENT, 20),
        ClassCount(inject.REC_BADGE_BOX, "error", PRESENT, 2000),
        RECORDER_HEADER_GAP], post=("@recorder_stop_delete",)),
    # test（Task 32）：监听开 ⇒ Test chip accent 实色、状态行 INPUT TEST、Spectrum 卡标题。
    # 若入口已监听，宏先关再开，保证状态行是 INPUT TEST（与截屏同源）。
    E("recorder", "test", ["@recorder_connected", _page_cmd("recorder"), "@recorder_test_on"], [
        ClassCount((276, 96, 416, 136), "accent", PRESENT, 2000),
        RECORDER_STATUS, RECORDER_SPECTRUM_TITLE, RECORDER_HEADER_GAP], post=("@recorder_test_off",)),
    # no-link（Task 32）：链路条件宏先读 FM1 STATUS，非 link=none 即整条 SKIP。
    # 锚点 = NO FM-1 黄徽章（accent）、Rec 按钮 accent 缺席（禁用灰底）、页眉空带纯底。
    E("recorder", "no-link", ["@recorder_no_link", _page_cmd("recorder")], [
        ClassCount(inject.REC_BADGE_BOX, "accent", PRESENT, 2000),
        ClassCount((24, 96, 144, 136), "accent", ABSENT),
        RECORDER_HEADER_GAP]),
    # SONG（5D-3 Task 2 起单对象自绘的编排编辑器）：section 卡 A 选中底 / STORE chip /
    # 编排卡 1 选中底（卡内左上内缘）/ 状态行两行文本。
    E("song", "default", [_page_cmd("song")], [
        (inject.SONG_CARD_X0 + 20, TABCAT + inject.SONG_CARD_Y + 12, "panel_sel", 14),
        (inject.SONG_SEC_X0 + 20, TABCAT + inject.SONG_SEC_Y + 6, "panel_hi", 14),
        (inject.SONG_ENTRY_X0 + 20, TABCAT + inject.SONG_EDITOR_Y + 20, "panel_sel", 14),
        (16, TABCAT + 8, 1260, TABCAT + 56, "text", 40)]),
    E("projects", "default", [_page_cmd("projects")], [
        (inject.PROJ_CARD_X0 + 40, TABCAT + inject.PROJ_CARD_Y + 200, "panel", 8),
        (*inject.proj_btn_probe(0, 0), "track1"), (*inject.FILE_STATUS_BOX, "text_dim", 20)]),
    E("presets", "default", [_page_cmd("presets")], [
        (*inject.pre_btn_probe(0), "accent"), (*inject.pre_btn_probe(1), "track1"),
        # 槽格中心在 14pt 等宽下会压到文本；改用内缩 8px 的区域计数（底色仍占绝大多数）
        ClassCount((inject.PRE_CELL_X0 + 8, TABCAT + inject.PRE_CELL_Y0 + 8,
                    inject.PRE_CELL_X0 + inject.PRE_CELL_W - 8,
                    TABCAT + inject.PRE_CELL_Y0 + inject.PRE_CELL_H - 8), "panel_sel", PRESENT, 500),
        ClassCount((inject.PRE_CELL_X0 + inject.PRE_CELL_PITCH_X + 8, TABCAT + inject.PRE_CELL_Y0 + 8,
                    inject.PRE_CELL_X0 + inject.PRE_CELL_PITCH_X + inject.PRE_CELL_W - 8,
                    TABCAT + inject.PRE_CELL_Y0 + inject.PRE_CELL_H - 8), "panel", PRESENT, 500),
        TextAnchor((inject.PRE_CELL_X0, TABCAT + inject.PRE_CELL_Y0,
                    inject.PRE_CELL_X0 + inject.PRE_CELL_W,
                    TABCAT + inject.PRE_CELL_Y0 + inject.PRE_CELL_H), ("text", "text_dim"), 20)]),
    E("system", "default", [_page_cmd("system")], [
        (24 + 420 - 20, TABCAT + inject.SYS_ROW_Y[0] + 4, "panel"),           # COLOR 行底（右端）
        (304 + 20, TABCAT + inject.SYS_ROW_Y[1] + 4, "panel_hi"),             # ZOOM chip 底
        (24 + 140 - 20, TABCAT + inject.SYS_ROW_Y[8] + 4, "panel")]),         # SELFTEST chip 底
    E("system", "selftest", ["@selftest"], [   # 收尾把 AUTO 打开：post 里关回去，括号保持闭合
        (24, 672, 700, 712, "accent", 40),                                     # PASS 结果行
        (24 + 140 - 20, TABCAT + inject.SYS_ROW_Y[8] + 4, "panel")], post=("@auto_off",)),
    # DEVICE（5B-3）：FM-1 链路状态只读页，两条目按硬件条件分（置态宏先读 FM1 STATUS，条件不符
    # 整条 SKIP，见模块 docstring）。锚点：色点 + 行 0 文字（已接 = accent / 未接 = text_dim）、
    # 行文字、TAB5 行（text_dim）、升级行缺席（页面区无 error 像素：proto=12 与未接都不需要升级；
    # 接着老固件 FM-1 时该锚点会红——那正是要人看见的状态）。
    # 未接帧的 `-` 行画在 UI_TEXT（与真实文字同色），只能按墨量判：BAND 锚点取 inject.DEV_DASH_INK
    # 带内（设备实测 `-` 4 px、真实文字行 ≥415 px、空行 0），空行与满行都不命中。
    E("device", "connected", ["@device_connected", _page_cmd("device")], [
        (*inject.device_dot_xy(), "accent"), (*inject.device_row_box("link", False, 400), "accent", 80),
        (*inject.device_row_box("proto", False), "text", 40), (*inject.device_row_box("stats", False), "text", 40),
        (*inject.device_row_box("tab5", False), "text_dim", 40), ClassCount(DEV_PAGE_BOX, "error", ABSENT)]),
    E("device", "no-link", ["@device_no_link", _page_cmd("device")],
      [(*inject.device_dot_xy(), "text_dim"), (*inject.device_row_box("link", False, 400), "text_dim", 80)]
      + [_device_dash_row(row) for row in inject.DEV_DASH_ROWS]              # 四个 `-` 行：墨量带
      + [(*inject.device_row_box("tab5", False), "text_dim", 40), ClassCount(DEV_PAGE_BOX, "error", ABSENT)]),
]


# ---------------------------------------------------------------- 联系表 ---

def _draw_text2(sheet, xy, text: str, fill=(255, 255, 255)) -> None:
    """Pillow 默认点阵字体放大 ×2（NEAREST，任意 Pillow 版本可用）。"""
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.load_default()
    x0, y0, x1, y1 = font.getbbox(text)
    mask = Image.new("L", (max(1, x1 - x0), max(1, y1 - y0)), 0)
    ImageDraw.Draw(mask).text((-x0, -y0), text, font=font, fill=255)
    mask = mask.resize((mask.width * 2, mask.height * 2), Image.NEAREST)
    sheet.paste(fill, (xy[0], xy[1]), mask)


SHEET_LABEL_H, SHEET_GAP, SHEET_PAD = 24, 8, 8


def sheet_size(n: int, cols: int, thumb_w: int) -> tuple:
    """联系表的像素尺寸：每格 = 缩略图（1280×720 等比）+ 格标行。"""
    rows = -(-n // cols)
    return (2 * SHEET_PAD + cols * (thumb_w + SHEET_GAP) - SHEET_GAP,
            2 * SHEET_PAD + rows * (thumb_w * H // W + SHEET_LABEL_H + SHEET_GAP) - SHEET_GAP)


def build_sheet(entries: list, img_dir: Path, out_path: Path, cols: int, thumb_w: int) -> None:
    """把 entries 的 PNG 缩略拼成一张联系表；每格上方标 `<page> <state>`。"""
    from PIL import Image
    inject.require_deps()
    rows = -(-len(entries) // cols)
    thumb_h = thumb_w * H // W
    label_h, gap, pad = SHEET_LABEL_H, SHEET_GAP, SHEET_PAD
    sheet = Image.new("RGB", sheet_size(len(entries), cols, thumb_w), (0, 0, 0))
    for i, e in enumerate(entries):
        r, c = divmod(i, cols)
        x, y = pad + c * (thumb_w + gap), pad + r * (thumb_h + label_h + gap)
        with Image.open(img_dir / png_name(e)) as src:
            img = src.convert("RGB")
            if img.size != (W, H):
                raise ValueError(f"{png_name(e)} 尺寸 {img.size} ≠ {W}×{H}")
            sheet.paste(img.resize((thumb_w, thumb_h), Image.LANCZOS), (x, y + label_h))
        _draw_text2(sheet, (x, y + 4), f"{e['page']} {e['state']}")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_path)


def make_sheets(entries: list, img_dir: Path, out_dir: Path) -> list:
    outs = []
    for page in MENU_ORDER:
        items = page_entries_of(entries, page)
        if items:
            p = out_dir / f"sheet-{page}.png"
            build_sheet(items, img_dir, p, SHEET_COLS, 320)
            outs.append(p)
    firsts = first_entries_of(entries)
    p = out_dir / "sheet-all.png"
    build_sheet(firsts, img_dir, p, ALL_COLS, 208)
    return outs + [p]


def page_entries_of(entries: list, page: str) -> list:
    return [e for e in entries if e["page"] == page]


def page_entries(page: str) -> list:
    return page_entries_of(MATRIX, page)


def first_entries_of(entries: list) -> list:
    """entries 中每页的首个条目，页顺序按 NAV_ORDER。"""
    out = []
    for _, name in inject.NAV_ORDER:
        hit = [e for e in entries if e["page"] == name]
        if hit:
            out.append(hit[0])
    return out



# ---------------------------------------------------------------- 运行器 ---

SAMPLE_CTX = {"focus_track": 0, "focus_step": 5, "window_start": 0, "window_len": 16}


def _ints(text: str, start: str) -> dict:
    """以 start 开头的那一行里的 `key=整数` 字段。"""
    for line in text.splitlines():
        if line.startswith(start):
            return {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)\b", line)}
    raise inject.InjectError(f"回显缺少 `{start}` 行：{text.strip()[:200]!r}")


class Restart(Exception):
    """截屏传输失败已复位设备——矩阵从头重跑（复位后页面/走带状态已回基线）。"""


class Skip(Exception):
    """条目的**硬件前提**不满足（device-connected 需 FM-1 已接 / device-no-link 需未接）：置态宏
    在改动任何状态之前抛出，整条跳过——大声报告（stdout + transcript）、CSV verdict=SKIP、无 PNG、
    不进联系表；矩阵继续、退出码不变红。SKIP **不是通过**：另一条件的帧由操作员换条件后补跑。"""


class HashDrift(Exception):
    """工程哈希（LIVEHASH）离开了起点且原因未知：工作工程已被改写——立即终止，不再叠加，
    也不再做任何还原（含还挂着的还原动作：可能把事情弄得更糟），autosave 保持 OFF
    （见 close_bracket；复位重跑时同样先清空还原动作）。"""


class RebootLost(Exception):
    """复位重跑起点的 LIVEHASH ≠ 首轮起点：**不是漂移**——复位把上一轮在复位前未落盘的改动
    丢了（原因已知，不指向还原漏项）。收口与漂移相同：不还原、不碰 flash、autosave 保持 OFF
    （flash 里的 autosave 副本是最后一次写入，复位即从它恢复）。"""


class Refuse(Exception):
    """运行前提不满足（如录音未关）：在改动任何状态之前拒绝运行。"""


class Runner:
    def __init__(self, s: inject.Session, out_dir: Path, inject_drift: bool = False):
        self.s = s
        self.out_dir = out_dir
        self.inject_drift = inject_drift   # 测试钩子（--inject-drift）
        self.rec = "?"          # 最近一次 STATE SNAP 的 rec 状态
        self.trace = []        # 当前条目实际发出的命令（CSV 的 commands 列）
        self.undo = []         # 条目内还原动作（LIFO，截屏后执行）
        self.state = {}        # 最近一次 STATE SNAP
        self.snapshot = {}     # 起点快照（bracket_begin）
        self.rows = []
        self.skipped = []      # 本轮 SKIP 的条目键 "<page>-<state>"（硬件前提不满足；复位重跑时清空）
        self.retries = 0
        self.hash0 = 0

    def run(self, line: str, pattern: str = None, timeout: float = None) -> None:
        self.trace.append(line)
        self.s.cmd(line, timeout=timeout)
        if pattern is not None:
            self.s.expect(pattern, line)

    def snap(self) -> None:
        """只读 STATE SNAP（不进 commands 列）。"""
        self.s.cmd("STATE SNAP")
        self.state = _ints(self.s.last, "STATE SNAP page=")
        m = re.search(r"\brec=(\w+)", self.s.last)
        self.rec = m.group(1) if m else "?"

    def step(self, item) -> None:
        if isinstance(item, str) and item.startswith("@"):
            MACROS[item[1:]](self)
        elif isinstance(item, tuple):
            self.run(item[0], item[1])
        else:
            self.run(item)


def select_track(r: Runner, track: int) -> None:
    inject.select_track(r.s, track)
    r.trace.append(f"select_track({track})")


def read_vector(r: Runner, track: int) -> dict:
    """轨 track 的 71 个参数真值（`PARAM <id>` 只读，先选中该轨）；该轨上无描述符的 id 跳过。
    读不到任何一项即报错：空向量会让随后的还原变成「只换回引擎、参数留在预置默认」。"""
    s = r.s
    select_track(r, track)
    out = {}
    r.trace.append(f"PARAM 0..{PARAMS - 1}（读轨 {track} 的参数向量，供条目后还原）")
    for pid in range(PARAMS):
        s.cmd(f"PARAM {pid}")
        m = re.search(rf"PARAM track={track} id={pid} value=(-?\d+)", s.last)
        if m:
            out[pid] = int(m.group(1))
    if len(out) != PARAMS:
        raise inject.InjectError(f"轨 {track} 的参数向量只读到 {len(out)}/{PARAMS} 项，拒绝换引擎")
    return out


def restore_engine(r: Runner, track: int, engine: int, preset: int, vec: dict) -> None:
    """`ENG TRACK` 回原引擎·预置，再把 71 参数整份写回（BATCH 的 applied 是读回值）。"""
    s = r.s
    select_track(r, track)
    r.run(f"ENG TRACK {track} {engine} {preset}",
          rf"ENG TRACK k={track} engine={engine} preset={preset} OK")
    ids = sorted(vec)
    for i in range(0, len(ids), BATCH_PAIRS):
        chunk = ids[i:i + BATCH_PAIRS]
        r.run("PARAM BATCH " + " ".join(f"{pid} {vec[pid]}" for pid in chunk))
        got = {int(a): int(b) for a, b in
               re.findall(r" id=(\d+) value=-?\d+ applied=(-?\d+)", s.last)}
        bad = [pid for pid in chunk if got.get(pid) != vec[pid]]
        (s.ok if not bad else s.fail)(
            f"轨 {track} 参数向量回写 {len(chunk) - len(bad)}/{len(chunk)}" + (f"；不符 {bad}" if bad else ""))


def macro_seq_drum(r: Runner) -> None:
    """SEQ 鼓格态（5D-1a Task 5，LOCAL）：选中鼓轨 → 点亮步 1 KICK / 步 2 SNARE / 步 3 HAT（已亮的格只在力度上造态）
    → 步 1 长按上拖 30px ⇒ HARD、步 3 长按下拖 30px ⇒ SOFT（档序 GHOST SOFT NORM HARD）。条目后三格各一条
    `SEQ APPLY DSTEP` 写回原值（条目后的 LIVEHASH 核对证明）。鼓轨 LEN < 3 ⇒ Skip（三格不在 LEN 内）。"""
    s = r.s
    select_track(r, 3)
    s.cmd("ENG SNAP")
    m = re.search(r"trk k=3 .*?\blen=(\d+)", s.last)
    if m is None or int(m.group(1)) < 3:
        raise Skip(f"鼓轨 LEN={m.group(1) if m else '?'} < 3（三格不在 LEN 内）")
    r.run("UI seq", r"UI page=seq \(20\)")
    orig = inject.local_drum_steps(s)[:3]
    r.trace.append("SEQ DSTEP（步 1..3 原值，供条目后还原）")
    # 5E-5 Task 25：力度拖动的起点必须是 NORM（上拖一档 = HARD / 下拖一档 = SOFT）。入口 lvl 可能是
    # 上一轮遗留的任意档；直接 TAP「已亮的格」不会改力度 ⇒ 先把目标 lane 归一到 NORM（其余 lane 原样）。
    for i, lane in enumerate((inject.SEQ_KICK, inject.SEQ_SNARE, inject.SEQ_HAT)):
        st = orig[i]
        on = st["on"] | (1 << lane)
        lvl = list(st["lvl"])
        lvl[lane] = 0
        r.run(f"SEQ APPLY DSTEP {i} {on} {inject._pack2(lvl)} {inject._pack2(st['rat'])}",
              r"^SEQ APPLY DSTEP applied=1 ")
        r.undo.append(lambda rr, i=i, st=orig[i]: rr.run(
            f"SEQ APPLY DSTEP {i} {st['on']} {inject._pack2(st['lvl'])} {inject._pack2(st['rat'])}",
            r"^SEQ APPLY DSTEP applied=1 "))
    for i, lane, dy, tag in ((0, inject.SEQ_KICK, -30, "HARD"), (2, inject.SEQ_HAT, 30, "SOFT")):
        x, y = inject.seq_cell_xy(i, lane)
        r.trace.append(f"UI DRAG {x} {y} {x} {y + dy} 3 450（长按力度 ⇒ {tag}）")
        inject.ui_drag(s, x, y, x, y + dy, 3, hold=inject.UI_DRAG_HOLD_MS, label=f"seq drum：步 {i + 1} 力度 {tag}")
    time.sleep(SETTLE_S)


def macro_track0(r: Runner) -> None:
    select_track(r, 0)


def ensure_engine(r: Runner, engine: int) -> int:
    """返回一条引擎 == engine 的合成轨并选中它；没有就换轨 0..2 中第一条非 FM6 轨
    （原轨若是有 live patch 编辑的 FM6，换引擎会丢编辑）并登记整份还原。"""
    s = r.s
    for k in range(3):
        if r.snapshot["eng"][k][0] == engine:
            track, switch = k, False
            break
    else:
        cand = [k for k in range(3) if r.snapshot["eng"][k][0] != ENGINE_FM6]
        if not cand:
            raise inject.InjectError("三条合成轨都是 FM6：换引擎会丢 live patch 编辑，拒绝执行")
        track, switch = cand[0], True
    if switch:
        vec = read_vector(r, track)
        old = r.snapshot["eng"][track]
        r.run(f"ENG TRACK {track} {engine} 0", rf"ENG TRACK k={track} engine={engine} preset=0 OK")
        r.undo.append(lambda rr: restore_engine(rr, track, old[0], old[1], vec))
    select_track(r, track)
    r.trace.append(f"ensure_engine({engine}) → track {track}{'（换引擎，条目后还原）' if switch else ''}")
    return track


def macro_fm6(r: Runner) -> None:
    """FM6P 置态前提：选中一条引擎 == FM6 的合成轨，并把页内选择器对齐（track/OP0/FOCUS0/Live）。"""
    track = ensure_engine(r, ENGINE_FM6)
    r.run(f"UI FM6P TRACK {track}", rf"UI FM6P track={track} slot=\d+ op=\d+ focus=\d+ live=\d")
    r.run("UI FM6P OP 0", rf"UI FM6P track={track} slot=\d+ op=0 focus=0 live=\d")
    r.run("UI FM6P FOCUS 0", rf"UI FM6P track={track} slot=\d+ op=0 focus=0 live=\d")
    r.run("UI FM6P MODE live", rf"UI FM6P track={track} slot=\d+ op=0 focus=0 live=1")


def macro_fm6_alg_close(r: Runner) -> None:
    """关闭 ALG 全页选择器：点菜单外的页面区（`page_fm6p_tap` 清 menu_mode 后回 TAP miss）。"""
    r.s.cmd("TAP 16 700")
    r.trace.append("TAP 16 700（关闭 ALG 菜单）")
    time.sleep(SETTLE_S)


def macro_sample_clear(r: Runner) -> None:
    """Samples 页空态：清源列表 + Files 模式（页面局部态，不在 LIVEHASH 里）。"""
    r.run("UI SAMPLE CLEAR", r"^UI SAMPLE clear ok")
    r.run("UI SAMPLE MODE files", r"^UI SAMPLE mode=files")


def _dsyn_state(r: Runner, kit: int, lane: int, page: int) -> None:
    """DSYN 三态的共同置态：kit/lane 写状态层、PAGE 把焦点挪到该卡首旋钮（都不写引擎）。"""
    r.run(f"UI DSYN KIT {kit}", rf"UI DSYN kit={kit} lane=\d+ page=\d+")
    r.run(f"UI DSYN LANE {lane}", rf"UI DSYN kit={kit} lane={lane} page=\d+")
    r.run(f"UI DSYN PAGE {page}", rf"UI DSYN kit={kit} lane={lane} page={page}")


def macro_dsyn_default(r: Runner) -> None:
    _dsyn_state(r, 0, 0, 0)


def macro_dsyn_noise(r: Runner) -> None:
    _dsyn_state(r, 0, 0, 1)


def macro_dsyn_lanes(r: Runner) -> None:
    _dsyn_state(r, 0, 5, 3)


def macro_sample_files(r: Runner) -> None:
    """3 份 fixture 上传到 /storage/in → CLEAR/MODE files/OPEN/PICK（同一页面动作路径）。"""
    inject.load_sample_sources(r.s)
    r.trace.append("ensure_sample_fixtures + UI SAMPLE CLEAR/MODE files/OPEN/PICK ×3")


def macro_sample_chop(r: Runner) -> None:
    """同一批源 + Chop 模式 + Grid/Equal 归一 + Equal（8 等分）⇒ 8 个标记 / 8 个键垫。"""
    inject.load_sample_sources(r.s)
    r.run("UI SAMPLE MODE chop", r"^UI SAMPLE mode=chop")
    inject.sample_normalize_chop(r.s, "sample-chop")
    r.run("UI SAMPLE MARK equal", r"^UI SAMPLE mark equal ok")
    r.trace.append("load_sample_sources + MODE chop + Grid/Equal 归一 + MARK equal（8 标记）")


def macro_play(r: Runner) -> None:
    r.run("UI live", r"UI page=live \(21\)")
    r.run("TAP %d %d" % inject.LIVE_PLAY, r"-> LIVE play")
    inject.wait_playing(r.s, 1, "起播")


def macro_playing(r: Runner) -> None:
    r.snap()
    (r.s.ok if r.state.get("playing") == 1 else r.s.fail)(f"截屏前 playing={r.state.get('playing')}（期望 1）")


def macro_stop(r: Runner) -> None:
    inject.ensure_stopped(r.s)
    r.trace.append("ensure_stopped（UI live + TAP STOP）")


def macro_armed(r: Runner) -> None:
    r.trace.append("STORE LIVEHASH")
    h0 = inject.live_hash(r.s)
    r.trace.append("TAP %d %d" % inject.TOOLS_CHIP[0])
    armed, st = inject.tools_tap(r.s, 0)
    (r.s.ok if armed is True and st == "AGAIN TO CONFIRM" else r.s.fail)(
        f"TOOLS CLRSEQ 只预备：armed={armed} status={st!r}")
    r.armed_hash = h0


def macro_armed_timeout(r: Runner) -> None:
    """截屏（17s 级传输）早已越过 1.5s 预备窗口；这里再等一拍，然后**再点一次 CLRSEQ**：
    仍回 `armed` 才证明上一次按下已过期（窗口未过期时第二次点同一张会执行），最后以
    LIVEHASH 不变收口。等待取窗口的 2 倍：UI 拍若被拖慢，过早的第二次按下会真的清轨。"""
    time.sleep(ARMED_TIMEOUT_S)
    h1 = inject.live_hash(r.s)
    (r.s.ok if h1 == r.armed_hash else r.s.fail)(
        f"预备超时未执行：LIVEHASH {h1:08X} == {r.armed_hash:08X}")
    armed, st = inject.tools_tap(r.s, 0)
    (r.s.ok if armed is True and st == "AGAIN TO CONFIRM" else r.s.fail)(
        f"再次点 CLRSEQ 仍是预备（上一次已过期）：armed={armed} status={st!r}")
    time.sleep(ARMED_TIMEOUT_S)
    h2 = inject.live_hash(r.s)
    (r.s.ok if h2 == r.armed_hash else r.s.fail)(
        f"第二次预备也已过期：LIVEHASH {h2:08X} == {r.armed_hash:08X}")


def macro_auto_off(r: Runner) -> None:
    r.run("STORE AUTO OFF", r"STORE AUTO off")


def sound_reset(r: Runner) -> None:
    """SOUND 六态的共同起点：选择器关、13 卡全展开、滚动 0、焦点在全局 BPM。"""
    r.run("UI sound", r"UI page=sound \(6\)")       # ensure_engine/select_track 会经 MIXER 选轨
    if inject.sound_pick_status(r.s)["open"]:
        r.run("KEY 0x00 down")
        r.run("KEY 0x00 up")
        r.run("UI SOUND PICK", r"UI SOUND PICK open=0")
    collapsed = inject.sound_stats(r.s)["collapsed"]
    for card in range(len(inject.SOUND_CARD_SLOTS)):
        if collapsed >> card & 1:
            r.run(f"UI SOUND CARDTOGGLE {card}", rf"UI SOUND CARDTOGGLE card={card} collapsed=0")
    r.run("UI SOUND SCROLL 0", r"UI SOUND SCROLL y=0 max=\d+")
    r.run("UI SOUND FOCUS 0", r"UI SOUND FOCUS flat=0 ")


def macro_sound_default(r: Runner) -> None:
    # 卡片视口顶随 FM6 银行行下移 48px（page_layout.h 的 SOUND_VIEW_Y_BANK）：镜像按「无银行行」
    # 算，条目必须落在非 FM6 合成轨上（ensure_engine 会换轨/换引擎并在条目后还原）。
    ensure_engine(r, 0)
    sound_reset(r)


def macro_sound_scrolled(r: Runner) -> None:
    ensure_engine(r, 0)
    sound_reset(r)
    r.run("UI SOUND SCROLL 99999", rf"UI SOUND SCROLL y={SOUND_SCROLL_END} max={SOUND_SCROLL_END}")


def macro_sound_collapsed(r: Runner) -> None:
    ensure_engine(r, 0)
    sound_reset(r)
    for card in (inject.SOUND_CARD_ENV, 12):
        r.run(f"UI SOUND CARDTOGGLE {card}", rf"UI SOUND CARDTOGGLE card={card} collapsed=1")
    r.run("UI SOUND STATS", rf"UI SOUND STATS cards=13 slots=\d+ "
          rf"scroll_max={inject.sound_scroll_max(SOUND_COLLAPSE_MASK)} collapsed=0x{SOUND_COLLAPSE_MASK:04X}")


def macro_sound_picker_engine(r: Runner) -> None:
    ensure_engine(r, 0)
    sound_reset(r)
    r.run("TAP %d %d" % inject.SOUND_NAME_ROW0, r"-> SOUND pick open row=0")
    r.run("UI SOUND PICK", r"UI SOUND PICK open=1 row=0 engine=0 highlight=0 rows=12")


def macro_sound_picker_preset(r: Runner) -> None:
    ensure_engine(r, 0)
    sound_reset(r)
    r.run("TAP %d %d" % inject.SOUND_NAME_ROW1, r"-> SOUND pick open row=1")
    r.run("UI SOUND PICK", r"UI SOUND PICK open=1 row=1 engine=0 highlight=0 rows=22")


def macro_sound_drum(r: Runner) -> None:
    select_track(r, 3)
    sound_reset(r)
    flat = inject.SOUND_CARD_BASE[1] + 4       # Master / FILT：鼓轨可编辑槽，作焦点对照
    r.run(f"UI SOUND FOCUS {flat}", rf"UI SOUND FOCUS flat={flat} ")
    r.run("UI SOUND STATS", r"UI SOUND STATS cards=13 slots=101 scroll_max=\d+ collapsed=0x0000")


def macro_selftest(r: Runner) -> None:
    """SYSTEM 页的 SELFTEST chip（plan Task 8 Step 1 的「SELFTEST PASS 结果行」）：本 boot 已有
    结果则直接截缓存行；否则点 chip 走 worker 全路径（RESET FIRST 时先 `SYS SELFTEST ARM`）。"""
    s = r.s
    r.run("UI system", r"UI page=system \(14\)")
    r.snap()
    if r.state.get("selftest_done") != 1:
        inject.sys_tap(s, 8)
        r.trace.append("TAP <SELFTEST chip>")
        st = re.search(r'-> SYS SELFTEST status="([^"]*)"', s.last)
        if st and st.group(1) == "RESET FIRST":
            r.run("SYS SELFTEST ARM", "SYS SELFTEST ARMED")
            inject.sys_tap(s, 8)
            r.trace.append("TAP <SELFTEST chip>")
            st = re.search(r'-> SYS SELFTEST status="([^"]*)"', s.last)
        status = st.group(1) if st else None
        (s.ok if status == "SELFTEST RUNNING" else s.fail)(
            f"SELFTEST chip 起跑：status={status!r}")
        deadline = time.monotonic() + SELFTEST_TIMEOUT_S
        while time.monotonic() < deadline:
            r.snap()
            if r.state.get("selftest_done") == 1:
                break
            time.sleep(0.5)
        else:
            s.fail(f"SELFTEST chip 超时（{SELFTEST_TIMEOUT_S:.0f}s 内无结果）")
    r.snap()
    ran, failed = r.state.get("selftest_ran", -1), r.state.get("selftest_failed", -1)
    (s.ok if ran == SELFTEST_CASES and failed == 0 else s.fail)(
        f"SYSTEM 状态行数据 SELFTEST {ran - failed}/{ran}")
    r.run("ENG AUDIO", r"ENG AUDIO streaming=1")


MIXER_PROBE_LEVEL = 64    # 帧锚点前提：轨道上段是 PANEL_HI、底段是 ACCENT（电平须在带中）


def _mixer_level(r: Runner, track: int) -> int:
    r.s.cmd(f"UI MIXER LEVEL {track}")
    m = re.search(rf"UI MIXER LEVEL track={track} value=(\d+)", r.s.last)
    if m is None:
        raise inject.InjectError(f"UI MIXER LEVEL {track} 回显异常：{r.s.last.strip()!r}")
    return int(m.group(1))


def _mixer_probe_level(r: Runner, track: int) -> None:
    """把轨 track 的电平固定成 MIXER_PROBE_LEVEL（`PARAM 0` 只写选中轨），条目后还原。

    旧帧假设入口电平在带中：电平贴近端点时「上段 PANEL_HI」「底段 ACCENT」两个锚点会
    落在滑块/空白上（muted 条目也共用同一前提）。"""
    old = _mixer_level(r, track)
    if old == MIXER_PROBE_LEVEL:
        return
    select_track(r, track)
    r.trace.append(f"PARAM 0 {MIXER_PROBE_LEVEL}（电平探针归一，条目后还原 {old}）")
    r.run(f"PARAM 0 {MIXER_PROBE_LEVEL}",
          rf"PARAM track={track} id=0 value={MIXER_PROBE_LEVEL} applied={MIXER_PROBE_LEVEL} ")

    def restore(rr: Runner) -> None:
        select_track(rr, track)
        rr.run(f"PARAM 0 {old}", rf"PARAM track={track} id=0 value={old} applied={old} ")

    r.undo.append(restore)


def macro_mixer_default(r: Runner) -> None:
    """归一选轨 0（条带标题色 / EDITING 的判定前提）+ 电平探针归一。"""
    select_track(r, 0)
    r.run("UI mixer", r"UI page=mixer \(1\)")
    _mixer_probe_level(r, 0)
    time.sleep(0.15)


def _mixer_flag_state(r: Runner, track: int, what: str) -> int:
    r.s.cmd("ENG SNAP")
    m = re.search(rf"ENG SNAP trk k={track} .* {what}=(\d)", r.s.last)
    if m is None:
        raise inject.InjectError(f"ENG SNAP 缺轨 {track} 的 {what}：{r.s.last.strip()[:160]!r}")
    return int(m.group(1))


def _mixer_flag_restore(r: Runner, track: int, what: str, b: int) -> None:
    if _mixer_flag_state(r, track, what) != 0:
        r.run("TAP %d %d" % inject.mixer_btn_xy(track, b),
              rf"-> MIXER {what} track={track} value=0")


def macro_mixer_muted(r: Runner) -> None:
    """轨 1 静音（MUTE = UI_ERROR 底 + MUTED 文案）+ 轨 2 独奏（SOLO = UI_ACCENT 底）：
    同一帧覆盖两种按钮样式；已开的那项不动，条目后把本次翻开的 TAP 回去。电平探针与
    default 同一前提（带中电平），这里同样归一。"""
    s = r.s
    r.run("UI mixer", r"UI page=mixer \(1\)")
    _mixer_probe_level(r, 0)
    if _mixer_flag_state(r, 1, "mute") == 0:
        r.run("TAP %d %d" % inject.mixer_btn_xy(1, 0), r"-> MIXER mute track=1 value=1")
        r.undo.append(lambda rr: _mixer_flag_restore(rr, 1, "mute", 0))
    if _mixer_flag_state(r, 2, "solo") == 0:
        r.run("TAP %d %d" % inject.mixer_btn_xy(2, 1), r"-> MIXER solo track=2 value=1")
        r.undo.append(lambda rr: _mixer_flag_restore(rr, 2, "solo", 1))
    time.sleep(0.15)


def macro_mixer_editing(r: Runner) -> None:
    """标题行 TAP 选轨 3：标题换轨色（橙）、EDITING 移到第 3 条（选轨由条目收口归零）。"""
    r.run("TAP %d %d" % inject.mixer_title_xy(3), r"-> TRACKS select track=3 CMD_SELECT_TRACK")
    r.run("UI", r"UI page=mixer \(1\)")
    time.sleep(0.15)


def fm1_link(r: Runner) -> str:
    """`FM1 STATUS` 的链路状态：ready / none / no_host（回显异常即 InjectError）。"""
    r.s.cmd("FM1 STATUS")
    m = re.search(r"^FM1 STATUS (?:ERR (\w+)|link=(\w+))", r.s.last, re.MULTILINE)
    if m is None:
        raise inject.InjectError(f"FM1 STATUS 回显异常：{r.s.last.strip()!r}")
    return m.group(1) or m.group(2)


def macro_device_connected(r: Runner) -> None:
    """DEVICE 已接帧的前提：FM-1 在链（否则 Skip，不切页、不改状态）。"""
    link = fm1_link(r)
    if link != "ready":
        raise Skip(f"needs link=ready（got {link}: none = detached or link not established）")


def macro_device_no_link(r: Runner) -> None:
    """DEVICE 未接帧的前提：FM-1 不在链（否则 Skip，不切页、不改状态）。"""
    link = fm1_link(r)
    if link != "none":
        raise Skip(f"needs link=none（got {link}: FM-1 attached）")


def macro_recorder_connected(r: Runner) -> None:
    """RECORDER 已接帧的前提：FM-1 在链 + UAC 已开 + SD 已挂载（缺任一 ⇒ Skip，不是通过）。

    矩阵在硬复位后立刻跑条目：SD 是惰性挂载，页面只读 `sloop_fs_ready` 不会触发挂载，
    不先 `FS SD MOUNT` 的话 `recorder default` 的 Rec 是禁用灰底（徽章 NO SD）。
    UAC 流在 USB 枚举后稍晚才 ready，这里轮询 `REC INFO uac`（≤5s）。"""
    link = fm1_link(r)
    if link != "ready":
        raise Skip(f"needs link=ready（got {link}: RECORDER needs FM-1 UAC）")
    r.run("FS SD MOUNT", r"^FS SD MOUNT ok")
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        info = inject.rec_info(r.s)
        if info["uac"] == 1:
            return
        time.sleep(0.1)
    raise Skip("needs uac=1（5s 内 REC INFO 未 ready：FM-1 UAC 流未开）")


def macro_recorder_no_link(r: Runner) -> None:
    """RECORDER no-link 帧的前提：FM-1 不在链（否则 Skip，不切页、不改状态）。"""
    link = fm1_link(r)
    if link != "none":
        raise Skip(f"needs link=none（got {link}: FM-1 attached）")


def macro_recorder_rec_start(r: Runner) -> None:
    """页内 TAP Rec 起录；`REC INFO recording=1` 才算成功（TAP 行本身在失败时也回 action=rec）。

    实机实测：录音/SD 写盘同时进行时，`SCR` 的 1.8 MB 帧流会在尾部超时（3 次复位重试
    都失败）——即使监听已关。因此这里先 `UI QUIESCE on` 冻结 30ms UI 定时器，再用
    console `REC STOP` 结束录音（TAP 在静默期被丢弃，页内 Stop 在这里不可用）；截屏拿到
    的是停止前的红 Stop/计时/REC 徽章帧，`SCR` 期间已无 SD 写入。post 负责删文件并恢复
    UI（`UI QUIESCE off`）。"""
    s = r.s
    r.run("TAP %d %d" % inject.REC_BTN, r'-> REC action=rec status="')
    info = inject.rec_info(s)
    if info["recording"] != 1:
        raise inject.InjectError(
            f"recorder-recording：TAP Rec 后 recording={info['recording']}（file={info['file']}）")
    if info["file"] == "-":
        raise inject.InjectError("recorder-recording：REC INFO file=-（没有 take 路径）")
    r.run("REC MONITOR off", r"^REC MONITOR off\r?$")
    time.sleep(1.5)      # 让计时器走到 00:01（红字），并让写盘任务进入稳态
    # 录音 + SD 写盘时 LVGL 锁等待可达 4s+（实测 4.6s）：默认 3s 读超时会在回显前放弃，整轮 ABORT。
    # 固件侧的 quiesce 取锁只有 1s（`UI QUIESCE on ERR lock_timeout quiesced=0`：输入静默已回滚、
    # UI 仍在跑）——这是锁饥饿的瞬时现象，5F-3 全量门禁实测一次（recorder 单页复跑不复现）；
    # 与 `inject.rec_page_take` 的 TAP Stop 同一处理：只读式重发同一条命令，仍要求最终
    # `quiesced=1` 才继续（断言不放宽）。
    for attempt in range(3):
        r.trace.append("UI QUIESCE on")
        r.s.cmd("UI QUIESCE on", timeout=12.0)
        if re.search(r"^UI QUIESCE on quiesced=1", r.s.last, re.MULTILINE):
            r.s.ok("UI QUIESCE on")
            break
        if "lock_timeout" not in r.s.last or attempt == 2:
            r.s.expect(r"^UI QUIESCE on quiesced=1", "UI QUIESCE on")
            break
        r.s.ser.note(f"UI QUIESCE on 撞 LVGL 锁超时（第 {attempt + 1} 次）——重试")
        time.sleep(0.5)
    r.run("REC STOP", r"^REC STOP frames=")
    info = inject.rec_info(s)
    if info["recording"] != 0:
        raise inject.InjectError("recorder-recording：REC STOP 后 recording 仍为 1")


def macro_recorder_stop_delete(r: Runner) -> None:
    """截屏后删除本次 take 并恢复 UI 定时器（录音已在 setup 的 quiesce 后 REC STOP）。"""
    s = r.s
    info = inject.rec_info(s)
    if info["recording"]:
        r.run("REC STOP", r"^REC STOP frames=")
        info = inject.rec_info(s)
    if info["recording"]:
        raise inject.InjectError("recorder-recording：REC STOP 后 recording 仍为 1")
    if info["file"] != "-":
        inject.rec_delete(s, info["file"], "recorder-recording：删除条目 take 文件")
    r.run("UI QUIESCE off", r"^UI QUIESCE off quiesced=0", timeout=12.0)


def macro_recorder_test_on(r: Runner) -> None:
    """开监听（入口已开则先关再开），保证页面状态行是 INPUT TEST（截屏锚点）。"""
    s = r.s
    info = inject.rec_info(s)
    if info["monitoring"]:
        r.run("TAP %d %d" % inject.REC_TEST, r"-> REC action=test on=0")
    r.run("TAP %d %d" % inject.REC_TEST, r"-> REC action=test on=1")
    info = inject.rec_info(s)
    if info["monitoring"] != 1:
        raise inject.InjectError("recorder-test：TAP Test 后 monitoring != 1")


def macro_recorder_test_off(r: Runner) -> None:
    """条目后关监听（任务要求 post = 关监听；不改工程/不写 flash）。"""
    s = r.s
    info = inject.rec_info(s)
    if info["monitoring"]:
        r.run("REC MONITOR off", r"^REC MONITOR off\r?$")


MACROS = {
    "track0": macro_track0, "fm6": macro_fm6, "fm6_alg_close": macro_fm6_alg_close,
    "sample_clear": macro_sample_clear, "sample_files": macro_sample_files,
    "sample_chop": macro_sample_chop,
    "dsyn_default": macro_dsyn_default, "dsyn_noise": macro_dsyn_noise, "dsyn_lanes": macro_dsyn_lanes,
    "seq_drum": macro_seq_drum,
    "mixer_default": macro_mixer_default, "mixer_muted": macro_mixer_muted,
    "mixer_editing": macro_mixer_editing,
    "device_connected": macro_device_connected, "device_no_link": macro_device_no_link,
    "recorder_connected": macro_recorder_connected, "recorder_no_link": macro_recorder_no_link,
    "recorder_rec_start": macro_recorder_rec_start, "recorder_stop_delete": macro_recorder_stop_delete,
    "recorder_test_on": macro_recorder_test_on, "recorder_test_off": macro_recorder_test_off,
    "play": macro_play, "playing": macro_playing, "stop": macro_stop,
    "armed": macro_armed, "armed_timeout": macro_armed_timeout, "selftest": macro_selftest,
    "auto_off": macro_auto_off, "sound_default": macro_sound_default,
    "sound_scrolled": macro_sound_scrolled, "sound_collapsed": macro_sound_collapsed,
    "sound_picker_engine": macro_sound_picker_engine, "sound_picker_preset": macro_sound_picker_preset,
    "sound_drum": macro_sound_drum,
}


def capture(r: Runner, entry: dict, name: str = None):
    """SCR → PNG（screenshot.py 的读取/解码路径）；传输失败复位后整轮重跑。
    起帧前经 `Session.scr_wait_clean` 等 settings 延迟写落盘（DI-74 排查口径，≤3s；根因已修）。
    `name` 覆盖默认的 `<page>-<state>.png`（default 条目的页菜单帧）。"""
    s = r.s
    out = r.out_dir / (name or png_name(entry))
    time.sleep(SETTLE_S)
    s.scr_wait_clean(out.name)
    s.ser.note(f"SCR 截屏 -> {out.name}")
    s.ser.write(b"SCR\n")
    s.ser.flush()
    try:
        w, h, fmt, data = shot.read_frame(s.ser, 30.0, lambda on: setattr(s.ser, "silent", on))
    except shot.FirmwareError as e:
        raise inject.InjectError(f"截屏 {out.name} 失败: {e}") from None
    except shot.TransferError as e:
        if r.retries >= s.retries:
            fail_path = shot.save_fail_evidence(str(out), e.partial, e, r.retries + 1)
            s.ser.note(f"截屏 {out.name} 失败（重试耗尽）；证据 {fail_path.name}")
            s.ser.close()
            shot.best_effort_reset(s.port, inject.BAUD)
            raise inject.InjectError(f"截屏 {out.name} 失败（已复位重试 {r.retries} 次）: {e}\n"
                                     f"证据: {fail_path}") from None
        r.retries += 1
        s.ser.note(f"截屏 {out.name} 传输失败（{e}）；esptool 复位后矩阵重跑"
                   f"（第 {r.retries}/{s.retries} 次重试）")
        s.reboot()
        raise Restart(f"截屏 {out.name} 传输失败，设备已复位") from None
    img = shot.rgb565_to_rgb(data, w, h) if fmt == "rgb565" else shot.rgb888_to_rgb(data, w, h)
    img.save(out)
    print(f"  [SHOT] {out}  ({w}x{h} {fmt})")
    return img, out


def check_menu_overlay(r: Runner, entry: dict, ctx: dict, pixels: dict) -> None:
    """default 条目的**页菜单**断言（5F Task 4B）：`UI MENU OPEN` 后选中行必须是当前页
    （`UI MENU` 的 sel 文本 + 菜单像素锚点按页名的行 y），打开菜单不改页；截屏
    `<page>-menu.png` 后关闭。菜单浮层是瞬态，不算 MATRIX 条目。"""
    page = entry["page"]
    if page not in MENU_ORDER:
        return
    idx = MENU_ORDER.index(page)
    s = r.s
    s.cmd("UI MENU OPEN")
    st = inject.menu_stat(s)
    (s.ok if st["open"] == 1 and st["sel"] == idx and st["page"] == page else s.fail)(
        f"{page}-menu: UI MENU 选中行 = 当前页（open={st['open']} sel={st['sel']} "
        f"page={st['page']}，期望 1/{idx}/{page}）")
    s.cmd("UI")
    s.expect(rf"UI page={page} \({PAGES[page]}\)", f"{page}-menu: 打开菜单不改页")
    img, out = capture(r, entry, f"{page}-menu.png")
    for a in menu_anchors(page):
        ok, msg = check_anchor(img, a, pixels, {**ctx, "menu_open": True})
        (s.ok if ok else s.fail)(f"{out.name}: {msg}")
    inject.menu_close(s, f"{page}-menu: UI MENU CLOSE")
    s.cmd("UI")
    s.expect(rf"UI page={page} \({PAGES[page]}\)", f"{page}-menu: 关闭菜单不改页")


def run_entry(r: Runner, entry: dict) -> None:
    s = r.s
    r.entry, r.trace, r.undo = entry, [], []
    s.ser.note(f"条目 {entry['page']}-{entry['state']}")
    for item in entry["setup"]:
        r.step(item)
    r.snap()
    ctx = {k: r.state.get(k, 0) for k in SAMPLE_CTX}
    (s.ok if r.state.get("page") == PAGES[entry["page"]] else s.fail)(
        f"{entry['page']}-{entry['state']}: 落地页 page={r.state.get('page')}（期望 {PAGES[entry['page']]}）")
    img, out = capture(r, entry)
    decoded = img.size == (W, H) and img.mode == "RGB"
    (s.ok if decoded else s.fail)(
        f"{out.name} 解码 size={img.size} mode={img.mode}（期望 1280×720 RGB）")
    pixels = theme_pixels(r.state.get("set_palette", PROBE_PALETTE))
    checks = []
    for a in entry["anchors"]:
        ok, msg = check_anchor(img, a, pixels, ctx)
        checks.append((ok, msg))
        if ok is None:
            print(f"  [n/a] {out.name}: {msg}")
        else:
            (s.ok if ok else s.fail)(f"{out.name}: {msg}")
    commands = " | ".join(r.trace)          # 只记到达状态的命令；post 与还原动作不进 CSV
    if entry["state"] == "default":
        check_menu_overlay(r, entry, ctx, pixels)
    for item in entry["post"]:
        r.step(item)
    for undo in reversed(r.undo):
        undo(r)
    r.undo = []
    r.snap()
    if r.state.get("selected_track") != 0:          # song.sel 是哈希的一部分：先回到归一选轨
        select_track(r, 0)
    h1 = inject.live_hash(s)
    if h1 != r.hash0:
        s.fail(f"{out.name}: 条目后 LIVEHASH {h1:08X} ≠ 归一起点 {r.hash0:08X}")
        raise HashDrift(f"{entry['page']}-{entry['state']} 条目后 LIVEHASH {h1:08X} ≠ {r.hash0:08X}")
    s.ok(f"{out.name}: 条目后 LIVEHASH {h1:08X} == 归一起点 {r.hash0:08X}")
    if r.inject_drift and not r.rows:            # 第一条目之后、第二条目之前
        inject_drift(r)
    row = {"page": entry["page"], "state": entry["state"], "commands": commands}
    for i, (ok, msg) in enumerate(checks):
        row[f"a{i + 1}_ok"] = {True: "pass", False: "FAIL", None: "n/a"}[ok]
        row[f"a{i + 1}_reading"] = msg
    row["anchors"] = len(checks)
    row["png"] = out.name
    row["retries"] = r.retries
    row["verdict"] = "PASS" if decoded and all(c[0] is not False for c in checks) else "FAIL"
    r.rows.append(row)


def run_entries(r: Runner, entries: list) -> None:
    """逐条目执行；Skip（硬件前提不满足）记一行 verdict=SKIP 并大声报告，矩阵继续。"""
    for e in entries:
        try:
            run_entry(r, e)
        except Skip as ex:
            key = f"{e['page']}-{e['state']}"
            r.rows.append({"page": e["page"], "state": e["state"], "commands": " | ".join(r.trace),
                           "anchors": 0, "png": "", "retries": r.retries, "verdict": "SKIP"})
            r.skipped.append(key)
            msg = f"[SKIP] {key}: {ex} — 条目未验证（硬件前提不满足；不是通过）"
            print(msg)
            r.s.ser.note(msg)


def inject_drift(r: Runner) -> None:
    """测试钩子（`--inject-drift`，仅用于验证漂移终止路径）：第一条目通过之后，不登记还原地
    改写轨 0 的一个参数 ⇒ 下一条目的哈希核对必须判漂移并终止。"""
    s = r.s
    s.cmd("PARAM 1")
    m = re.search(r"value=(-?\d+) min=(-?\d+) max=(-?\d+)", s.last)
    if m is None:
        raise inject.InjectError(f"--inject-drift: PARAM 1 回显缺少 value/min/max：{s.last.strip()[:200]!r}")
    old, lo, hi = (int(x) for x in m.groups())
    new = old + 1 if old < hi else old - 1
    s.cmd(f"PARAM 1 {new}")
    s.ser.note(f"[inject-drift] 测试注入：轨 0 PARAM 1 {old} → {new}（未登记还原；手动恢复 = 选轨 0 后 PARAM 1 {old}）")
    print(f"  [inject-drift] 测试注入：轨 0 PARAM 1 {old} → {new}（下一条目应判漂移并终止；"
          f"手动恢复 = 选轨 0 后 `PARAM 1 {old}` + `STORE AUTO ON`）")


def _engines(s: inject.Session) -> dict:
    s.cmd("ENG SNAP")
    return {int(k): (int(e), int(p)) for k, e, p in
            re.findall(r"ENG SNAP trk k=(\d) engine=(\d+) preset=(\d+)", s.last)}


def bracket_begin(r: Runner) -> None:
    """进入归一括号。首轮：先记起点（什么都不改之前），再 AUTO OFF / 停走带 / 归一；
    复位重跑（Restart）之后：**不重新拍快照**——设备已从 flash 恢复，工程哈希必须仍是首轮
    起点，否则按 RebootLost 终止（复位把上一轮未落盘的改动丢了；与漂移 HashDrift 分开报告）。"""
    s = r.s
    if r.snapshot:
        h = inject.live_hash(s)
        if h != r.snapshot["hash"]:
            raise RebootLost(f"复位后 LIVEHASH {h:08X} ≠ 首轮起点 {r.snapshot['hash']:08X}")
        r.run("STORE AUTO OFF", r"STORE AUTO off")      # 开机默认 on
    else:
        r.snap()
        if r.rec != "off":
            raise Refuse(f"STATE SNAP rec={r.rec}（期望 off）：走带会录下一轨 take，拒绝运行；先停录音再试")
        s.cmd("STORE STATS")
        m = re.search(r"autosave=(\d)", s.last)
        if m is None:
            raise inject.InjectError(f"STORE STATS 回显缺少 autosave=：{s.last.strip()[:200]!r}")
        r.snapshot = {"page": r.state["page"], "track": r.state["selected_track"],
                      "window": (r.state["window_start"], r.state["window_len"]),
                      "palette": r.state["set_palette"], "theme_on": r.state["set_theme"],
                      "autosave": int(m.group(1))}
        r.snapshot["eng"] = _engines(s)
        r.snapshot["hash"] = inject.live_hash(s)
        r.run("STORE AUTO OFF", r"STORE AUTO off")
        s.ser.note(f"起点：page={PAGE_NAME[r.snapshot['page']]} track={r.snapshot['track']} "
                   f"window={r.snapshot['window']} palette={r.snapshot['palette']} "
                   f"theme_on={r.snapshot['theme_on']} autosave={r.snapshot['autosave']} "
                   f"eng={r.snapshot['eng']} hash={r.snapshot['hash']:08X}")
    inject.ensure_stopped(s)
    set_probe_palette(r)
    inject.ensure_window(s, 0, 16)
    select_track(r, 0)
    h0 = inject.live_hash(s)                 # 归一（选轨 0）后的基线：逐条目核对的参照
    if r.hash0 and h0 != r.hash0:
        raise RebootLost(f"复位并归一后 LIVEHASH {h0:08X} ≠ 首轮归一起点 {r.hash0:08X}")
    r.hash0 = h0


def set_probe_palette(r: Runner) -> None:
    """开局归一到 SLOOP GO 深色（palette 5、theme_on 0）：写命令与 INFO 读回走
    `inject.set_palette`（已在该档时不发写命令），随后等 UI 投影（`STATE SNAP`）采纳——
    锚点的像素期望值与设备实际绘制必须同一档。"""
    inject.set_palette(r.s, inject.DEFAULT_PALETTE)
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        r.snap()
        if (r.state.get("set_palette"), r.state.get("set_theme")) == (PROBE_PALETTE, 0):
            return
        time.sleep(0.05)
    r.s.fail(f"主题未生效（set_palette={r.state.get('set_palette')} "
             f"set_theme={r.state.get('set_theme')}，期望 {PROBE_PALETTE}/0）")


def set_setting(r: Runner, field: str, value: int) -> None:
    r.run(f"STORE SETTINGS SET {field} {value}", rf"STORE SETTINGS SET {field}={value} dirty=")
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        r.snap()
        if r.state.get(f"set_{field}") == value:
            return
        time.sleep(0.05)
    r.s.fail(f"settings {field} 未生效（set_{field}={r.state.get(f'set_{field}')}，期望 {value}）")


DRIFT_MSG = "ABORT: hash drift ({why}) — autosave left OFF; reboot the device to recover from flash"
UNVERIFIED_MSG = ("ABORT: cannot verify the working project ({why}) — autosave left OFF; "
                  "reboot the device to recover from flash")
REBOOT_LOST_MSG = ("ABORT: reboot discarded unsaved edits ({why}) — 不是还原漏项：上一轮在复位前的"
                   "改动未落盘，已随复位消失；autosave left OFF; reboot the device to recover from flash")
PREBOOT_REBOOT_LOST_MSG = ("ABORT: reboot discarded unsaved edits ({why}) — 不是还原漏项：上一轮在复位前的"
                           "改动未落盘，已随复位消失；autosave unchanged (bracket not entered); "
                           "reboot the device to recover from flash")


def close_bracket(r: Runner, drift: str | None, error: str | None, lost: str | None = None) -> tuple:
    """**唯一的收口路径**：正常结束、InjectError、其它异常、Ctrl-C 都到这里。返回 (是否已核对还原, 结论行)。

    已知漂移（drift）或复位丢失（lost）⇒ 不做任何还原（含还挂着的还原动作：可能把事情弄得更糟）、
    不碰 flash，autosave 保持 OFF；否则：
    1. 还挂着的还原动作（条目中途异常时）尽力执行；
    2. 还原选轨 / 步窗 / 页 / palette·theme，再以 LIVEHASH 对照起点：
       相等 ⇒ autosave 回到**原来的**开关状态（不一定是 on）；不等 ⇒ 按漂移处理；
       核对不了（设备无响应）⇒ 同样留在 OFF。"""
    s = r.s
    if not r.snapshot:
        if lost is not None:
            msg = PREBOOT_REBOOT_LOST_MSG.format(why=lost)
            s.ser.note(msg)
            return False, msg
        return True, "未进入归一括号（运行前提不满足或设备未就绪）：没有改动任何状态，autosave 未动"
    snap = r.snapshot
    s.ser.note(f"收尾：drift={drift!r} error={error!r}")
    unverified = None
    if drift is None and lost is None:
        while r.undo:
            try:
                r.undo.pop()(r)
            except inject.InjectError as e:
                s.fail(f"还原动作失败: {e}")
        try:
            inject.ensure_stopped(s)
            if snap["palette"] != PROBE_PALETTE:
                set_setting(r, "palette", snap["palette"])
            if snap["theme_on"] != 0:
                set_setting(r, "theme_on", snap["theme_on"])
            select_track(r, snap["track"])
            inject.ensure_window(s, *snap["window"])
            r.run(f"UI {PAGE_NAME[snap['page']]}", rf"UI page={PAGE_NAME[snap['page']]} \({snap['page']}\)")
            eng = _engines(s)
            (s.ok if eng == snap["eng"] else s.fail)(f"四轨引擎·预置回到起点：{eng}（期望 {snap['eng']}）")
            r.snap()
            got = (r.state.get("selected_track"), (r.state.get("window_start"), r.state.get("window_len")),
                   r.state.get("page"), r.state.get("set_palette"), r.state.get("set_theme"))
            want = (snap["track"], snap["window"], snap["page"], snap["palette"], snap["theme_on"])
            (s.ok if got == want else s.fail)(f"选轨/步窗/页/palette/theme 回到起点：{got}（期望 {want}）")
            h1 = inject.live_hash(s)
            (s.ok if h1 == snap["hash"] else s.fail)(
                f"LIVEHASH {h1:08X} == 起点 {snap['hash']:08X}")
            if h1 != snap["hash"]:
                drift = f"收尾核对：LIVEHASH {h1:08X} ≠ 起点 {snap['hash']:08X}"
        except inject.InjectError as e:
            unverified = f"{e}"
            if error is None:
                error = f"收尾还原/核对未完成：{e}"
    if lost is not None or drift is not None or unverified is not None:
        try:
            s.cmd("STORE AUTO OFF")           # 不写 flash
        except (inject.InjectError, OSError):
            pass
        template = (REBOOT_LOST_MSG if lost is not None else
                    DRIFT_MSG if drift is not None else UNVERIFIED_MSG)
        msg = template.format(why=lost or drift or unverified)
        s.ser.note(msg)
        return False, (msg + f"；选轨/步窗/页未还原（仍为归一值）；已出的 PNG 与 matrix.csv 在 {r.out_dir}")
    want_auto = "on" if snap["autosave"] else "off"
    r.run(f"STORE AUTO {want_auto}", rf"STORE AUTO {want_auto}")
    tail = f"工作工程已核对回到起点（LIVEHASH {snap['hash']:08X}）；autosave 回到原来的 {want_auto}"
    s.ser.note(f"收尾完成：{tail}")
    return True, tail


def write_csv(rows: list, path: Path) -> None:
    n = max((int(k[1:-3]) for row in rows for k in row if k.startswith("a") and k.endswith("_ok")),
            default=0)
    fields = ["page", "state", "commands"] + [f"a{i}_ok" for i in range(1, n + 1)] + \
             [f"a{i}_reading" for i in range(1, n + 1)] + ["anchors", "png", "retries", "verdict"]
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)


def run_matrix(port: str, out_root: Path, pages: set, retries: int, inject_drift: bool = False) -> int:
    inject.require_deps()
    entries = [e for e in MATRIX if not pages or e["page"] in pages]
    stamp = f"{datetime.now():%Y%m%d-%H%M%S}"
    out_dir = out_root / f"matrix-{stamp}"
    out_dir.mkdir(parents=True, exist_ok=True)
    s = inject.Session(port, out_dir / "matrix.log", out_dir, stamp, "matrix", retries=retries)
    print(f"== screenshot_matrix @ {port}")
    print(f"   产物目录: {out_dir}")
    r = Runner(s, out_dir, inject_drift)
    drift = lost = error = None
    interrupted = complete = False
    try:
        s.wait_ready()
        # 清掉 DSYN/FM6P 选择器与 TRANSPORT 状态色等 UI 局部缓存；先证明复位没有丢工程编辑。
        # 在首次 bracket_begin/AUTO OFF 之前执行：若 hash 变了，close_bracket 不会写任何状态。
        entry_hash = inject.live_hash(s)
        s.reboot()
        boot_hash = inject.live_hash(s)
        if boot_hash != entry_hash:
            raise RebootLost(f"启动归一复位丢弃未落盘编辑：{entry_hash:08X} → {boot_hash:08X}")
        s.ser.note(f"启动归一：硬复位前后 LIVEHASH 相同（{boot_hash:08X}），UI 局部态回默认值")
        run_no = 0
        while True:
            r.rows = []
            r.skipped = []
            try:
                bracket_begin(r)
                run_entries(r, entries)
                complete = True
                break
            except Restart as e:
                if run_no >= retries:
                    raise inject.InjectError(f"复位重跑次数耗尽（{retries}）: {e}") from None
                run_no += 1
                r.undo = []      # 复位前的还原动作已无意义：设备已从 flash 恢复，不能拿旧快照去写未知状态
                print(f"  [RETRY] {e}（{run_no}/{retries}），矩阵从头重跑")
    except HashDrift as e:
        drift = str(e)
    except RebootLost as e:
        lost = str(e)
    except Refuse as e:
        error = str(e)
    except inject.InjectError as e:
        error = str(e)
    except KeyboardInterrupt:
        interrupted = True
    finally:
        # 每一种终止都走同一条收口路径；收尾自身出错也不能漏关串口
        try:
            restored, closing = close_bracket(r, drift, error, lost)
        except Exception as e:  # noqa: BLE001
            restored, closing = False, f"收尾异常: {e!r}；autosave 可能仍是 OFF"
            error = error or f"收尾异常: {e!r}"
        finally:
            s.ser.close()
        if r.rows:
            write_csv(r.rows, out_dir / CSV_NAME)
        n_png = sum(1 for row in r.rows if row["verdict"] != "SKIP")
        print(f"[INFO] PNG {n_png}/{len(entries)} 张（SKIP {len(r.skipped)} 条：{r.skipped or '无'}）；"
              f"锚点 {sum(int(row['anchors']) for row in r.rows)} 个；截屏复位重试 {r.retries} 次")
        print(f"[INFO] {closing}")
    sheets = []
    if complete and restored and error is None:
        sheets = make_sheets([e for e in entries if f"{e['page']}-{e['state']}" not in r.skipped],
                             out_dir, out_dir)
        print(f"[INFO] 联系表 {len(sheets)} 张")
    where = f"（{out_dir}）"
    if interrupted:
        print(f"[ABORT] 用户中断：{closing}；已出的 PNG 与 matrix.csv 在 {out_dir}")
        return 130
    if not restored:
        print(closing)
        return 1
    if error is not None:
        print(f"[FAIL] screenshot_matrix: {error}；{closing}；已出的 PNG 与 matrix.csv 在 {out_dir}")
        return 1
    if s.failures:
        print(f"[FAIL] screenshot_matrix: {s.failures} 项断言/锚点未通过（见上与 {out_dir}）")
        return 1
    if not complete:
        print(f"[FAIL] screenshot_matrix: 矩阵未完整执行；{closing}")
        return 1
    print(f"[PASS] screenshot_matrix: {n_png} 条目全部解码、锚点命中、每条目后 LIVEHASH 不变、起点还原"
          + (f"；**SKIP {len(r.skipped)} 条未验证**（硬件前提不满足，换条件后补跑）：{r.skipped}" if r.skipped else "")
          + where)
    return 0


def main() -> None:
    ap = argparse.ArgumentParser(description="Tab5 全页面截屏矩阵 + 联系表", allow_abbrev=False)
    ap.add_argument("port", nargs="?", default=None, help="串口设备，如 /dev/ttyACM0（--selftest 时省略）")
    ap.add_argument("--out", default=None, help="产物父目录（默认 $SLOOP_TAB5_PROJECT/build/verify/）")
    ap.add_argument("--selftest", action="store_true", help="离线自测：矩阵完整性 + 占位 PNG 拼联系表，无需设备")
    ap.add_argument("--pages", default=None, metavar="a,b,…", help="只跑这些页的条目（逗号分隔的页名）")
    ap.add_argument("--retry", type=int, default=shot.DEFAULT_RETRIES, metavar="N",
                    help="截屏传输失败时经 esptool 复位后整轮重跑的次数")
    ap.add_argument("--inject-drift", action="store_true", help=argparse.SUPPRESS)   # 测试钩子，见 inject_drift()
    args = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)      # 重定向到文件时也逐行可见（后台运行）
    if args.selftest:
        try:
            run_selftest()
        except AssertionError as e:
            sys.exit(f"selftest FAILED: {e}")
        print("screenshot_matrix selftest OK")
        return
    if not args.port:
        ap.error("缺少串口参数 PORT（或使用 --selftest）")
    if args.retry < 0:
        ap.error("--retry 不能为负")
    pages = None
    if args.pages:
        pages = {p.strip() for p in args.pages.split(",") if p.strip()}
        unknown = sorted(pages - set(PAGES))
        if unknown:
            ap.error(f"--pages 含未知页名 {unknown}（可选：{[n for _, n in inject.NAV_ORDER]}）")
    out_root = Path(args.out) if args.out else Path(
        os.environ.get("SLOOP_TAB5_PROJECT") or str(SCRIPTS_DIR.parent / "firmware")) / "build" / "verify"
    sys.exit(run_matrix(args.port, out_root, pages, args.retry, args.inject_drift))


# ---------------------------------------------------------------------------
# 离线自测
# ---------------------------------------------------------------------------

def _check_matrix() -> None:
    seen = set()
    for e in MATRIX:
        key = (e["page"], e["state"])
        assert key not in seen, f"MATRIX 的 (page,state) 重复：{key}"
        seen.add(key)
        assert e["page"] in PAGES, f"未知页名 {e['page']!r}"
        assert len(e["anchors"]) >= 3, f"{key} 的锚点不足 3 个（{len(e['anchors'])}）"
        for a in e["anchors"]:
            res = a(SAMPLE_CTX) if callable(a) else a
            assert res is not None, f"{key} 的锚点在样例 ctx 下不适用（自测要求可解析）"
            if isinstance(a, AnyInk):
                assert len(res) == 4 and 0 <= res[0] < res[2] <= W and 0 <= res[1] < res[3] <= H, \
                    f"{key} 的 AnyInk 框不合法/越界：{res}"
                for c in a.classes:
                    assert c in theme_pixels(PROBE_PALETTE), f"{key} 的 AnyInk 类别未知：{c!r}"
                continue
            if isinstance(a, TextAnchor):
                assert len(res) == 4 and 0 <= res[0] < res[2] <= W and 0 <= res[1] < res[3] <= H, \
                    f"{key} 的 TextAnchor 框不合法/越界：{res}"
                assert a.tail(res)[0] < res[2], f"{key} 的 TextAnchor 尾部区退化：{res}"
                for c in a.classes:
                    assert c in theme_pixels(PROBE_PALETTE), f"{key} 的 TextAnchor 类别未知：{c!r}"
                continue
            if isinstance(a, ClassCount):
                assert len(res) == 4 and 0 <= res[0] < res[2] <= W and 0 <= res[1] < res[3] <= H, \
                    f"{key} 的 ClassCount 框不合法/越界：{res}"
                assert a.cls in theme_pixels(PROBE_PALETTE), f"{key} 的 ClassCount 类别未知：{a.cls!r}"
                continue
            assert len(res) in (3, 4, 6, 7), f"{key} 的锚点元组长度 {len(res)} 不合法：{res}"
            xs, ys = ((res[0], res[2]), (res[1], res[3])) if len(res) >= 6 else ((res[0],), (res[1],))
            assert all(0 <= x < W for x in xs) and all(0 <= y < H for y in ys), \
                f"{key} 的锚点越界：{res}"
            if len(res) >= 6:
                assert res[0] < res[2] and res[1] < res[3] and res[5] > 0, f"{key} 的区域锚点退化：{res}"
            else:
                assert len(res) == 3 or res[3] > 0, f"{key} 的点锚点容差非法：{res}"
            cls = res[4] if len(res) >= 6 else res[2]
            assert cls in theme_pixels(PROBE_PALETTE), f"{key} 的锚点类别未知：{cls!r}"
    assert {e["page"] for e in MATRIX} == set(PAGES), f"MATRIX 没有覆盖全部 {len(PAGES)} 页（{len({e['page'] for e in MATRIX})} 页有条目）"
    for page in PAGES:
        if page == "device":   # 无 default 态：两条目按 FM-1 链路条件分（置态宏条件不符即 SKIP）
            assert {e["state"] for e in MATRIX if e["page"] == "device"} == {"connected", "no-link"}, \
                "device 条目应为 connected / no-link 两条（按硬件条件分）"
            continue
        if page == "recorder":   # default + recording/test（link=ready）+ no-link（link=none）
            assert {e["state"] for e in MATRIX if e["page"] == "recorder"} == \
                {"default", "recording", "test", "no-link"}, "recorder 条目应为 default/recording/test/no-link"
            continue
        assert any(e["page"] == page and e["state"] == "default" for e in MATRIX), \
            f"{page} 缺少 default 条目"
    assert len(MATRIX) == len(seen)
    # 5D-1b 旧 STEP 页退役后 28；5D-2 Task 4 注册 LIVE 后补 `live default` = 29；
    # 5D-2 Task 6 退役 PLAY 1 + TRANSPORT 2、补 `live playing` 1 ⇒ 27 条目 / 13 页；
    # 5E-2 Task 11 把 SAMPLE 的 `default` + `usr` 换成 `default/files/chop` 三态 ⇒ 28 条目；
    # 5E-3 Task 15 把 DSYN 的 `default` 换成 `default/noise/lanes` 三态 ⇒ 30 条目；
    # 5E-4 Task 20 把 FM6P 的 `default`+`engine` 换成 `default/ops/lfo/alg` 四态 ⇒ 32 条目；
    # 5E-5 Task 24 追加 PATTERNS 的 `default/drums` 两态 ⇒ 34 条目 / 14 页；
    # 5E-6 Task 31 追加 RECORDER 的 `default` 一态 ⇒ 35 条目 / 15 页；
    # 5E-6 Task 32 追加 RECORDER 的 `recording/test`（link=ready）与 `no-link`（link=none）
    # ⇒ 38 条目 / 15 页（no-link 在已接设备上 SKIP，不是通过）。
    assert len(MATRIX) == 38, (f"5E-6 Task 32 后 38 条目：{len(MATRIX)}")
    for e in MATRIX:
        for item in e["setup"] + e["post"]:
            name = item[1:] if isinstance(item, str) and item.startswith("@") else None
            assert name is None or name in MACROS, f"{(e['page'], e['state'])} 引用了未定义的宏 @{name}"
    for e in MATRIX:
        if e["page"] == "device":
            assert e["setup"][0] == f"@device_{e['state'].replace('-', '_')}", \
                "device 条目的第一项必须是链路条件宏（先于切页）"
        if e["page"] == "recorder" and e["state"] in ("recording", "test", "no-link"):
            want = "@recorder_no_link" if e["state"] == "no-link" else "@recorder_connected"
            assert e["setup"][0] == want, f"recorder-{e['state']} 的第一项必须是 {want}（先于切页）"
    required = ({(p, "default") for p in PAGES if p != "device"} | {("sound", state) for state in SOUND_STATES}
                | {("mixer", state) for state in MIXER_STATES}
                | {("sample", state) for state in SAMPLE_STATES}
                | {("dsyn", state) for state in DSYN_STATES}
                | {("fm6p", state) for state in FM6P_STATES}
                | {("patterns", state) for state in PATTERNS_STATES}
                | {("recorder", state) for state in ("recording", "test", "no-link")}
                | {("live", "playing"), ("tools", "armed"), ("seq", "drum")}
                | {("device", "connected"), ("device", "no-link")})
    have = {(e["page"], e["state"]) for e in MATRIX}
    assert required <= have, f"MATRIX 缺少派单要求的状态：{sorted(required - have)}"
    for page in PAGES:
        n = len(page_entries(page))
        assert n <= SHEET_COLS * 5, f"{page} 的 {n} 个条目超过一张联系表的 {SHEET_COLS * 5} 格"
    assert len(first_entries_of(MATRIX)) == len(PAGES) <= ALL_COLS * 3, "sheet-all 应为每页一格（6×3）"
    # 壳锚点固定 9 个（shell_anchors），页内锚点必须在页面区 y ≥ TABCAT=72（壳不是页面 hit-test）
    for e in MATRIX:
        assert len(shell_anchors(e["page"])) == SHELL_ANCHOR_COUNT, \
            f"{(e['page'], e['state'])} 的壳锚点数 {len(shell_anchors(e['page']))} ≠ {SHELL_ANCHOR_COUNT}"
        assert len(e["anchors"]) > SHELL_ANCHOR_COUNT, f"{e['page']}-{e['state']} 缺少页内锚点"
        for a in e["anchors"][SHELL_ANCHOR_COUNT:]:
            res = a(SAMPLE_CTX) if callable(a) else a
            y1 = res[3] if len(res) >= 6 else res[1]
            assert y1 >= TABCAT, f"{e['page']}-{e['state']} 的页内锚点侵入壳：{res}"


def _check_theme() -> None:
    """主题色唯一来源 = `scripts/theme_colors.json`（`gen-theme-colors.py --check` 对 C 表
    验漂移）。这里只验：7 档齐全、类别集合一致、inject 的常量/类别名都从同一份 JSON 取，
    以及主题表的三条语义事实（色阶档 accent 取第 5 档 ⇒ 与轨 2 不同色；MONO 的 accent
    就是轨 2 色；SLOOP GO 深色的 accent 与轨 1 同色）。"""
    names = inject.PALETTE_NAMES
    assert len(names) == 7 and set(names) == set(inject.PALETTE_INDEX), names
    assert inject.PALETTE_INDEX[inject.DEFAULT_PALETTE] == PROBE_PALETTE == 5, \
        "默认 palette 应为 5（SLOOP GO 深色）"
    base = set(theme_pixels(PROBE_PALETTE))
    assert base == {"bg", "panel", "panel_hi", "panel_sel", "text", "text_dim", "accent",
                    "error", "track0", "track1", "track2", "track3"}, base
    for idx, name in enumerate(names):
        px = theme_pixels(idx)
        assert set(px) == base, f"palette {idx}（{name}）的类别集合不一致：{sorted(set(px) ^ base)}"
        assert px == inject.theme_categories(name), f"palette {idx}（{name}）的类别色与 inject 不一致"
    for idx in range(4):                       # GREEN/AMBER/CYAN/RED：accent = 色阶第 5 档
        assert theme_pixels(idx)["accent"] != theme_pixels(idx)["track2"], \
            f"palette {idx} 的 accent 不应等于轨 2 色（色阶 accent 取第 5 档）"
    assert theme_pixels(inject.PALETTE_INDEX["mono"])["accent"] == \
        theme_pixels(inject.PALETTE_INDEX["mono"])["track2"], "MONO 的 accent = UI_ACCENT = 轨 2 色"
    go = theme_pixels(PROBE_PALETTE)
    assert go["accent"] == go["track1"], "SLOOP GO 深色的 accent 与轨 1 同色"
    for cls, const in (("accent", inject.C_ACCENT), ("panel", inject.C_PANEL),
                       ("panel_hi", inject.C_PANEL_HI), ("panel_sel", inject.C_PANEL_SEL),
                       ("text", inject.C_TEXT), ("text_dim", inject.C_TEXT_DIM),
                       ("error", inject.C_ERROR), ("bg", inject.C_BG), ("track0", inject.C_BLUE),
                       ("track1", inject.C_GREEN), ("track2", inject.colors()["YELLOW"]),
                       ("track3", inject.C_ORANGE)):
        assert go[cls] == const, f"探针常量 {cls} = {const} ≠ JSON 的 {go[cls]}"


def _src_define_int(path: Path, name: str) -> int:
    """固件头文件的 `#define`（一层别名；去行内注释）——壳/菜单几何的源码级交叉校验。"""
    text = path.read_text(encoding="utf-8")
    m = re.search(rf"^#define\s+{name}\s+(\S.*?)\s*$", text, re.MULTILINE)
    assert m is not None, f"{path.name} 缺少 #define {name}"
    val = re.sub(r"/\*.*?\*/|//.*$", "", m.group(1)).strip()
    return int(val) if val.isdigit() else _src_define_int(path, val)


def _check_shell_geometry() -> None:
    """壳/菜单几何与页序的源码级交叉校验（5F Task 4B）：matrix 的锚点由 inject 常量派生，
    inject 常量必须等于 `theme.h` / `shell_menu.h` / `ui_menu.h`，否则锚点会静默测错对象。"""
    root = Path(__file__).resolve().parent.parent
    theme = root / "firmware/components/sloop_ui/src/theme.h"
    shell = root / "firmware/components/sloop_ui/src/shell_menu.h"
    ui_menu = root / "firmware/components/sloop_ui/src/ui_menu.h"
    rows = re.findall(r'X\(APP_PAGE_\w+,\s*"([^"]+)",\s*"([^"]+)"\)', ui_menu.read_text(encoding="utf-8"))
    assert len(rows) == 15 and tuple(cmd for _, cmd in rows) == MENU_ORDER, \
        f"MENU_ORDER 与 ui_menu.h 的 15 页序不一致：{MENU_ORDER}"
    assert tuple(name for name, _ in rows) == tuple(MENU_TITLES[p] for p in MENU_ORDER), \
        "MENU_TITLES 与 ui_menu.h 的菜单全名不一致"
    assert TABCAT == inject.SHELL_H == _src_define_int(theme, "UI_TAB_BAR_H") == 72, \
        "页面区起点 TABCAT 必须等于壳高 72"
    x, y = _src_define_int(theme, "UI_SHELL_TITLE_X"), _src_define_int(theme, "UI_SHELL_TITLE_Y")
    assert inject.SHELL_TITLE_BOX == (
        x, y, x + _src_define_int(theme, "UI_SHELL_TITLE_W"),
        y + _src_define_int(theme, "UI_SHELL_TITLE_H")), "标题框 ≠ theme.h UI_SHELL_TITLE_*"
    sx, sw = _src_define_int(theme, "UI_SHELL_STATUS_X"), _src_define_int(theme, "UI_SHELL_STATUS_W")
    for name, box, cls in (("PRIMARY", inject.SHELL_PRIMARY_BOX, "primary"),
                           ("SECONDARY", inject.SHELL_SECONDARY_BOX, "secondary")):
        yy = _src_define_int(theme, f"UI_SHELL_{name}_Y")
        hh = _src_define_int(theme, f"UI_SHELL_{name}_H")
        assert box == (sx, yy, sx + sw, yy + hh), f"{cls} 状态框 ≠ theme.h UI_SHELL_{name}_*"
    assert (inject.MENU_X, inject.MENU_Y, inject.MENU_W, inject.MENU_ROW_H) == (
        _src_define_int(shell, "SHELL_MENU_X"), _src_define_int(shell, "SHELL_MENU_Y"),
        _src_define_int(shell, "SHELL_MENU_W"), _src_define_int(shell, "SHELL_MENU_ROW_H")), \
        "菜单面板几何 ≠ shell_menu.h"
    sep_y = _src_define_int(shell, "SHELL_MENU_Y") + \
        _src_define_int(shell, "SHELL_MENU_ROW_H") * len(rows)
    assert inject.MENU_SEP_Y == sep_y and inject.MENU_ITEM_COUNT == len(rows) + 2, \
        "菜单分隔带/项数 ≠ shell_menu.h 的 15 页行 + Undo/Redo"
    # 每个页名的菜单选中行都在面板内、且在分隔带之上（painting/hit 同一几何）
    for i, page in enumerate(MENU_ORDER):
        row_y = inject.MENU_Y + inject.MENU_ROW_H * i
        assert row_y + inject.MENU_ROW_H <= inject.MENU_SEP_Y, f"{page} 的菜单行压到分隔带"
        assert menu_anchors(page)[0](SAMPLE_CTX) == (
            inject.MENU_X + 3, row_y + 3, inject.MENU_X + inject.MENU_W - 3,
            row_y + inject.MENU_ROW_H - 3), f"{page} 的菜单行锚点 y 与页序不一致"
    print("  [selftest] 壳/菜单几何 = theme.h / shell_menu.h / ui_menu.h（15 页序逐项）")


def _check_text_anchors() -> None:
    """TextAnchor 的判别力（合成帧）：盒内左半有墨 ⇒ 通过；墨贴右缘 12px ⇒ 失败。"""
    from PIL import Image, ImageDraw
    px = theme_pixels(PROBE_PALETTE)
    anchor = TextAnchor((100, 100, 300, 130), ("text", "accent"), 50)
    img = Image.new("RGB", (W, H), px["bg"])
    ok, msg = check_anchor(img, anchor, px, SAMPLE_CTX)
    assert ok is False, f"空盒不应命中 TextAnchor：{msg}"
    d = ImageDraw.Draw(img)
    d.rectangle((104, 106, 180, 124), fill=px["text"])          # 盒内文本
    ok, msg = check_anchor(img, anchor, px, SAMPLE_CTX)
    assert ok is True, f"盒内文本应命中：{msg}"
    d.rectangle((294, 106, 298, 124), fill=px["accent"])        # 右缘 12px 内的墨
    ok, msg = check_anchor(img, anchor, px, SAMPLE_CTX)
    assert ok is False, f"文本贴右缘必须失败：{msg}"
    print("  [selftest] TextAnchor：空盒失败 / 盒内文本通过 / 右缘 12px 墨量失败")


def _check_title_anchors() -> None:
    """标题锚点的判别力（合成帧）：字区有墨 ⇒ 通过；墨穿到尾部 ⇒ 失败；长标题的尾部起点右移。"""
    from PIL import Image, ImageDraw
    px = theme_pixels(PROBE_PALETTE)
    ink, tail = shell_anchors("seq")[5], shell_anchors("seq")[6]
    assert ink[4] == "text" and len(ink) >= 6 and isinstance(tail, ClassCount) and tail.sense == ABSENT
    img = Image.new("RGB", (W, H), px["bg"])
    ok, _ = check_anchor(img, ink, px, SAMPLE_CTX)
    assert ok is False, "空标题帧不应命中「标题存在」锚点"
    d = ImageDraw.Draw(img)
    x0, y0, x1, y1 = ink[:4]
    d.rectangle((x0 + 2, y0 + 6, min(x1 - 2, x0 + 120), y0 + 20), fill=px["text"])
    ok, msg = check_anchor(img, ink, px, SAMPLE_CTX)
    assert ok is True, f"字区有墨应命中：{msg}"
    ok, msg = check_anchor(img, tail, px, SAMPLE_CTX)
    assert ok is True, f"尾部留空应通过：{msg}"
    tx0, ty0, tx1, ty1 = tail(SAMPLE_CTX)
    d.rectangle((tx0 + 2, ty0 + 6, tx0 + 30, ty0 + 20), fill=px["text"])
    ok, msg = check_anchor(img, tail, px, SAMPLE_CTX)
    assert ok is False, f"标题穿出字区尾部必须失败：{msg}"
    assert title_boxes("recorder")[1][0] > title_boxes("seq")[1][0], \
        "长标题的尾部起点应右移（按页名判别标题长度）"
    print("  [selftest] 标题锚点：空标题失败 / 有墨通过 / 穿出尾部失败 / 长度随页名")


def _check_anchor_checker() -> None:
    from PIL import Image, ImageDraw
    px = theme_pixels(PROBE_PALETTE)
    img = Image.new("RGB", (W, H), px["bg"])
    d = ImageDraw.Draw(img)
    d.rectangle((100, 100, 200, 150), fill=px["accent"])
    d.rectangle((400, 100, 420, 120), fill=px["error"])
    ok, msg = check_anchor(img, (150, 120, "accent"), px, SAMPLE_CTX)
    assert ok is True, f"accent 点应命中：{msg}"
    ok, msg = check_anchor(img, (150, 120, "error"), px, SAMPLE_CTX)
    assert ok is False, "error 点不应命中 accent 像素"
    ok, msg = check_anchor(img, (100, 100, 200, 150, "accent", 5000), px, SAMPLE_CTX)
    assert ok is True, f"accent 区域计数不足：{msg}"
    ok, msg = check_anchor(img, (100, 100, 200, 150, "error", 1), px, SAMPLE_CTX)
    assert ok is False, "区域内没有 error 像素却判命中"
    # AnyInk：两个类别的像素合计（DSYN 横幅 accent/green 两态都算在场）
    img2 = Image.new("RGB", (W, H), px["bg"])
    d2 = ImageDraw.Draw(img2)
    d2.rectangle((100, 100, 120, 120), fill=px["accent"])
    # SLOOP GO 深色里 accent 与轨 1 同色，不能用 track1 当「另一类」：取轨 2（≠ accent）。
    d2.rectangle((140, 100, 160, 120), fill=px["track2"])
    ok, msg = check_anchor(img2, AnyInk((90, 90, 170, 130), ("accent", "track2"), PRESENT, 800), px,
                           SAMPLE_CTX)
    assert ok is True, f"AnyInk 两类合计应命中：{msg}"
    ok, msg = check_anchor(img2, AnyInk((90, 90, 170, 130), ("accent", "error"), PRESENT, 800), px,
                           SAMPLE_CTX)
    assert ok is False, f"AnyInk 只命中一类且不足阈值时应不命中：{msg}"
    ok, msg = check_anchor(img, lambda c: None, px, SAMPLE_CTX)
    assert ok is None and msg == "n/a", "None 锚点应记 n/a"
    ok, msg = check_anchor(img, lambda c: (410, 110, c["cls"]), px, {**SAMPLE_CTX, "cls": "error"})
    assert ok is True, f"ctx 锚点应解析到 error 块：{msg}"
    ok, msg = check_anchor(img, (1279, 719, "bg"), px, SAMPLE_CTX)
    assert ok is True, "右下角 bg 像素应命中"
    # BAND：DEVICE 未接帧的 `-` 行——空行（0）与满行（≥300）都不命中，4×1 连字符（设备实测形状）命中
    dash = _device_dash_row("product")
    box = dash(SAMPLE_CTX)
    img = Image.new("RGB", (W, H), px["bg"])
    d = ImageDraw.Draw(img)
    ok, msg = check_anchor(img, dash, px, SAMPLE_CTX)
    assert ok is False, f"空行不应被判成 `-` 行：{msg}"
    d.rectangle((box[0] + 1, box[1] + 18, box[0] + 4, box[1] + 18), fill=px["text"])
    ok, msg = check_anchor(img, dash, px, SAMPLE_CTX)
    assert ok is True, f"4 px 连字符应命中 BAND：{msg}"
    d.rectangle((box[0], box[1], box[0] + 300, box[1] + 30), fill=px["text"])
    ok, msg = check_anchor(img, dash, px, SAMPLE_CTX)
    assert ok is False, f"满行文字不应被判成 `-` 行：{msg}"
    # 已晋升的未接设备帧（若在工作树里）：四个 `-` 行命中；同帧的真实文字行（stats）与空行按同一带判不命中
    base = Path(__file__).resolve().parent.parent / "docs/dev/verify/5-pb3-2026-12-02"
    replayed = 0
    for sub in sorted(base.glob("task-7-fix-matrix-*/device-no-link.png")):
        im = Image.open(sub).convert("RGB")
        for row in inject.DEV_DASH_ROWS:
            ok, msg = check_anchor(im, _device_dash_row(row), px, SAMPLE_CTX)
            assert ok is True, f"设备帧复判失败 {sub.name} 行 {row}：{msg}"
        stats = _device_dash_row("stats")
        ok, msg = check_anchor(im, stats, px, SAMPLE_CTX)
        assert ok is False, f"设备帧复判无判别力 {sub.name}：真实文字行 stats 也被判成 `-`：{msg}"
        y_empty = inject.device_row_box("tab5", False)[3]
        n, _ = _count_class(im, (0, y_empty, W, y_empty + inject.DEV_ROW_H), px["text"], TOL)
        assert n < inject.DEV_DASH_INK[0], f"设备帧 TAB5 之后的空行不应有 text 墨：{n}"
        replayed += 1
    print(f"  [selftest] BAND 锚点三向判定；未接设备帧离线复判 device-no-link.png × {replayed}")


def _check_state_contrast() -> None:
    """播放态条目必须带「状态」锚点，且与同页停止帧构成显式对照（R16）。"""
    by = {(e["page"], e["state"]): e for e in MATRIX}
    n_pairs = 0
    for (page, state), e in by.items():
        if state != "playing":
            continue
        stop = by[(page, "default")]
        present = [a for a in e["anchors"] if isinstance(a, ClassCount) and a.sense == PRESENT]
        absent = [a for a in stop["anchors"] if isinstance(a, ClassCount) and a.sense == ABSENT]
        assert present, f"{page}-playing 没有 PRESENT 锚点（播放态必须有状态证据）"
        for a in present:
            box, cls = a(SAMPLE_CTX), a.cls
            assert any(b(SAMPLE_CTX) == box and b.cls == cls for b in absent), \
                f"{page}: PRESENT {box} {cls} 在 default 条目里没有同框同类的 ABSENT 对照"
            n_pairs += 1
    assert n_pairs >= 1, "状态对照不足（LIVE 的 PLAY 实色至少一组）"
    px = theme_pixels(PROBE_PALETTE)
    from PIL import Image, ImageDraw
    # LIVE 工具条 PLAY：播放 = accent 实色；停止 = accent 41% 混 panel（非 accent）
    img = Image.new("RGB", (W, H), px["bg"])
    d = ImageDraw.Draw(img)
    d.rectangle(LIVE_PLAY_BOX, fill=px["panel_hi"])
    ok, _ = check_anchor(img, live_play_accent(ABSENT), px, SAMPLE_CTX)
    assert ok is True, "停止的 PLAY（非实色）应判 accent 缺席"
    d.rectangle(LIVE_PLAY_BOX, fill=px["accent"])
    ok, msg = check_anchor(img, live_play_accent(PRESENT), px, SAMPLE_CTX)
    assert ok is True, f"播放的 PLAY（accent 实色）应命中：{msg}"
    print(f"  [selftest] 状态对照 {n_pairs} 组")


def _placeholder(entry: dict, path: Path) -> None:
    from PIL import Image, ImageDraw
    px = theme_pixels(PROBE_PALETTE)
    img = Image.new("RGB", (W, H), px["bg"])
    d = ImageDraw.Draw(img)
    d.rectangle((16, TABCAT, W - 16, H - 16), fill=px["panel_hi"])
    d.rectangle((0, 0, 300, TABCAT - 4), fill=px["accent"])
    d.text((40, 200), f"{entry['page']} {entry['state']}", fill=px["text"])
    img.save(path)


def _check_sheets() -> None:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        for e in MATRIX:
            _placeholder(e, tmp / png_name(e))
        sheets = make_sheets(MATRIX, tmp, tmp)
        from PIL import Image
        expect = [f"sheet-{p}.png" for p in MENU_ORDER if page_entries(p)] + ["sheet-all.png"]
        assert [p.name for p in sheets] == expect, f"联系表清单不符：{[p.name for p in sheets]}"
        for p in sheets:
            with Image.open(p) as im:
                cols = ALL_COLS if p.name == "sheet-all.png" else SHEET_COLS
                items = (first_entries_of(MATRIX) if cols == ALL_COLS
                         else page_entries(p.stem.split("-", 1)[1]))
                thumb_w = 208 if cols == ALL_COLS else 320
                assert im.size == sheet_size(len(items), cols, thumb_w), \
                    f"{p.name} 尺寸 {im.size} ≠ {sheet_size(len(items), cols, thumb_w)}"
                assert len(items) <= cols * (3 if cols == ALL_COLS else 5), f"{p.name} 超出格数上限"
                assert im.convert("RGB").getpixel((0, 0)) == (0, 0, 0), f"{p.name} 底色"
                # 格标已画：第一格标签区有非底色像素
                strip = im.convert("RGB").crop((8, 8, 8 + thumb_w, 8 + 24))
                assert any(c != (0, 0, 0) for _, c in strip.getcolors(1 << 20)), f"{p.name} 未画格标"
        with Image.open(tmp / png_name(MATRIX[0])) as im:
            im.resize((64, 36)).save(tmp / png_name(MATRIX[0]))      # 尺寸不符的占位图
        try:
            build_sheet([MATRIX[0]], tmp, tmp / "x.png", 4, 320)
        except ValueError as e:
            assert "尺寸" in str(e), f"尺寸不符应报 ValueError：{e}"
        else:
            raise AssertionError("占位 PNG 尺寸不符时 build_sheet 未报错")


def _check_csv() -> None:
    rows = [{"page": "play", "state": "default", "commands": "UI play", "a1_ok": "pass",
             "a1_reading": "(x,y) accent", "anchors": 5, "png": "play-default.png", "retries": 0,
             "verdict": "PASS"}]
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / CSV_NAME
        write_csv(rows, p)
        with p.open(encoding="utf-8") as f:
            got = list(csv.DictReader(f))
        assert len(got) == 1 and got[0]["verdict"] == "PASS" and got[0]["a1_ok"] == "pass", \
            "matrix.csv 往返不符"
        assert list(got[0])[:3] == ["page", "state", "commands"], "CSV 列顺序"
        # SKIP 行与 PASS 行同表写出：缺的锚点列留空、verdict=SKIP、png 空（见 run_entries）
        rows.append({"page": "device", "state": "no-link", "commands": "", "anchors": 0, "png": "",
                     "retries": 0, "verdict": "SKIP"})
        write_csv(rows, p)
        with p.open(encoding="utf-8") as f:
            got = list(csv.DictReader(f))
        assert [r["verdict"] for r in got] == ["PASS", "SKIP"] and got[1]["png"] == "" and got[1]["a1_ok"] == "", \
            "SKIP 行的 CSV 往返不符"


def _check_skip() -> None:
    """device 两条目的硬件前提：宏读 FM1 STATUS，条件不符抛 Skip；run_entries 把它记成
    verdict=SKIP 的一行并大声报告（stdout + transcript），不中断、不算通过。"""
    notes = []

    class Ser:
        def note(self, text):
            notes.append(text)

    class FakeS:
        def __init__(self, reply):
            self.ser, self.last, self.reply = Ser(), "", reply

        def cmd(self, _line):
            self.last = self.reply

    class FakeRunner:
        def __init__(self, reply):
            self.rows, self.skipped, self.trace, self.retries = [], [], [], 0
            self.s = FakeS(reply)

        def step(self, item):       # Runner.step 的宏分支：本测只会走到链路条件宏
            assert isinstance(item, str) and item.startswith("@"), item
            MACROS[item[1:]](self)

    dev = [e for e in MATRIX if e["page"] == "device"]
    assert [e["state"] for e in dev] == ["connected", "no-link"]
    replies = {"ready": "FM1 STATUS link=ready vid=0x1209\r\nsloop> ",
               "none": "FM1 STATUS link=none vid=0x0000\r\nsloop> ",
               "no_host": "FM1 STATUS ERR no_host\r\nsloop> "}
    checks = (("device_connected", "needs link=ready"), ("device_no_link", "needs link=none"))
    for link, reply in replies.items():
        for name, want in checks:
            want_pass = link == want.split()[-1].split("=")[-1]
            try:
                MACROS[name](FakeRunner(reply))
            except Skip as ex:
                assert not want_pass and str(ex).startswith(want), str(ex)
            else:
                assert want_pass, f"link={link} 时 @{name} 应 Skip"
        # recorder 的已接宏还会挂载 SD / 轮询 UAC（FakeRunner 不模拟）；这里只验它的
        # 链路前提在条件不符时先抛 Skip（成功路径由设备矩阵覆盖）。
        if link != "ready":
            try:
                MACROS["recorder_connected"](FakeRunner(reply))
            except Skip as ex:
                assert str(ex).startswith("needs link=ready"), str(ex)
            else:
                raise AssertionError("link != ready 时 @recorder_connected 应 Skip")
        if link != "none":
            try:
                MACROS["recorder_no_link"](FakeRunner(reply))
            except Skip as ex:
                assert str(ex).startswith("needs link=none"), str(ex)
            else:
                raise AssertionError("FM-1 已接时 @recorder_no_link 应 Skip")
    # run_entries：宏抛 Skip ⇒ 每条一行 verdict=SKIP（png 空、锚点 0）、键入 r.skipped、注记入
    # transcript；循环不中断（两条都 Skip ⇒ 两行）
    r = FakeRunner(replies["ready"])
    run_entries(r, [dev[1], dev[1]])
    assert r.skipped == ["device-no-link"] * 2, r.skipped
    assert [row["verdict"] for row in r.rows] == ["SKIP"] * 2 and all(row["png"] == "" and row["anchors"] == 0
                                                                    for row in r.rows), r.rows
    skip_notes = [n for n in notes if n.startswith("[SKIP]")]
    assert len(skip_notes) == 2 and all("不是通过" in n for n in skip_notes), notes
    print("[PASS] device 条目的链路前提：条件不符 ⇒ Skip ⇒ verdict=SKIP 行 + 大声注记，矩阵继续")


def _check_abort_messages() -> None:
    """复位丢失（RebootLost）/ 漂移（HashDrift）两种终止的收口（终审 C6）：都不还原、都只发
    `STORE AUTO OFF`、都回 False，只有文案不同——复位丢失不得被叫成「漂移」。"""
    class _Ser:
        def __init__(self):
            self.notes = []

        def note(self, text):
            self.notes.append(text)

    class _S:
        def __init__(self):
            self.ser = _Ser()
            self.cmds = []
            self.failures = 0

        def cmd(self, c):
            self.cmds.append(c)

        def ok(self, text):
            pass

        def fail(self, text):
            self.failures += 1

    for kw, head, other in ((dict(lost="复位后 LIVEHASH 00000002 ≠ 首轮起点 00000001"),
                             "ABORT: reboot discarded unsaved edits", "hash drift"),
                            (dict(drift="x-default 条目后 LIVEHASH 00000002 ≠ 00000001"),
                             "ABORT: hash drift", "reboot discarded")):
        r = Runner.__new__(Runner)
        r.s = _S()
        r.undo = []
        r.out_dir = Path(".")
        r.snapshot = {"autosave": 1, "palette": 4, "theme_on": 0, "page": 0, "track": 0,
                      "window": (0, 16), "eng": {}, "hash": 1}
        restored, closing = close_bracket(r, kw.get("drift"), None, kw.get("lost"))
        assert restored is False and r.s.cmds == ["STORE AUTO OFF"], (kw, restored, r.s.cmds)
        assert closing.startswith(head) and other not in closing, closing
        assert r.s.ser.notes and r.s.ser.notes[-1].startswith(head), r.s.ser.notes
    print("自测：复位丢失 / 漂移两种终止的文案与收口动作                            ok")


def _check_startup_reboot_lost() -> None:
    """启动复位丢编辑发生在 bracket 之前，也必须让 run_matrix 失败且绝不跑条目。"""
    made = []

    class _Ser:
        def __init__(self):
            self.notes = []

        def note(self, text):
            self.notes.append(text)

        def close(self):
            pass

    class _Session:
        def __init__(self, *args, **kwargs):
            self.ser = _Ser()
            self.failures = 0
            self.last = ""
            self.reboots = 0
            made.append(self)

        def wait_ready(self):
            pass

        def reboot(self):
            self.reboots += 1

    saved = inject.Session, inject.live_hash, inject.require_deps
    hashes = iter((0x1234, 0x5678))
    try:
        inject.Session = _Session
        inject.live_hash = lambda _s: next(hashes)
        inject.require_deps = lambda: None
        with tempfile.TemporaryDirectory() as td:
            rc = run_matrix("offline-startup", Path(td), {"play"}, 0)
        assert rc != 0, "启动 RebootLost 被无快照的 close_bracket 误判为 PASS"
        assert len(made) == 1 and made[0].reboots == 1
        message = made[0].ser.notes[-1]
        assert "autosave left OFF" not in message and "autosave unchanged" in message, message
        assert not list(Path(td).glob("matrix-*/matrix.csv")), "启动失败不应生成矩阵结果"
    finally:
        inject.Session, inject.live_hash, inject.require_deps = saved
    print("自测：启动复位丢失在 bracket 前发生时 run_matrix 非零退出              ok")


def run_selftest() -> None:
    _check_matrix()
    _check_theme()
    _check_shell_geometry()
    _check_title_anchors()
    _check_text_anchors()
    _check_anchor_checker()
    _check_state_contrast()
    _check_sheets()
    _check_csv()
    _check_skip()
    _check_startup_reboot_lost()
    _check_abort_messages()
    print(f"自测断言全部通过（MATRIX {len(MATRIX)} 条目 / {len(PAGES)} 页：唯一性、页名、宏名全部可解析、派单要求的状态齐全、锚点 ≥3 且在 1280×720 内、"
          f"壳锚点 9 个且页内锚点 y≥72、每页 ≤{SHEET_COLS * 5} 格；主题色唯一来源 theme_colors.json（7 档、inject 常量同源）；"
          f"壳/菜单几何 = theme.h/shell_menu.h/ui_menu.h；标题长度带判别；点/区域/ctx/ClassCount 锚点判定与播放态状态对照；"
          f"device/recorder 条目的链路前提宏（条件不符 ⇒ Skip ⇒ verdict=SKIP，不算通过）；"
          f"bracket 前启动复位丢失非零退出；复位丢失 / 漂移两种终止的文案与收口动作；"
          f"占位 PNG → {len([p for p in MENU_ORDER if page_entries(p)]) + 1} 张联系表（按页）；CSV 往返）")


if __name__ == "__main__":
    main()
