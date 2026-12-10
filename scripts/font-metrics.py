#!/usr/bin/env python3
"""font-metrics.py — JetBrains Mono 三档字体的关键 label 宽度门禁（5F-3 / Task 9）

等宽字体的文本宽度 = 字符数 × adv_w/16（`adv_w` 是 LVGL 生成 C 里的 1/16 px 单位）。
本脚本直接读 `firmware/components/sloop_ui/src/fonts/jbmono_{14,20,28}.c` 的 `adv_w`，
不另抄字号/步进；盒宽从各页 `*_layout.h` / `page_*.c` 的宏按同一表达式求值（`#define`
一层别名 + 四则运算），不靠目测。

输出 `label / 字号 / 文本 / 需求宽 / 盒宽 / PASS|FAIL`；任一 FAIL 退出码 1。
`--json` 输出机器可读数组（仍按同一判据）。

用法:
    python3 scripts/font-metrics.py [--json]
退出码: 0 = 全部关键 label 放得下；1 = 任一 FAIL / 字体或来源缺失。
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "firmware/components/sloop_ui/src"
FONT_DIR = SRC / "fonts"

# 盒宽/表达式来源（同源固件宏；页面文件与 *_layout.h 都在这里）
SOURCE_FILES = [
    SRC / "theme.h",
    SRC / "shell_menu.h",
    SRC / "ui_menu.h",
    SRC / "page_mixer.c",
    SRC / "page_seq.c",
    SRC / "page_seq_roll.h",
    SRC / "page_seq_roll.c",
    SRC / "page_sample_layout.h",
    SRC / "dsyn_layout.h",
    SRC / "page_fm6p_layout.h",
    SRC / "page_patterns_layout.h",
    SRC / "page_recorder_layout.h",
    SRC / "page_sound.c",
    SRC / "page_tools.c",
]

# label 表：每页 1–3 条，覆盖壳/菜单/最长页名、窄按钮、状态行与 20/28 档最紧项。
# box 是宏表达式；literal 条目在 box_source 里写明来自哪个数组常量（数组不能进 #define）。
LABELS = [
    # 壳 / 菜单
    ("shell/title", 20, "RECORDER", "UI_SHELL_TITLE_W", "theme.h"),
    ("shell/primary", 14, "FM1 READY v12", "UI_SHELL_STATUS_W", "theme.h"),
    ("menu/row", 20, "RECORDER",
     "SHELL_MENU_W - (SHELL_MENU_TEXT_X - SHELL_MENU_X) - SHELL_MENU_TEXT_INSET",
     "shell_menu.h"),
    # MIXER
    ("mixer/title", 20, "1 DIGITAL", "MIXER_STRIP_W", "page_mixer.c"),
    ("mixer/button", 14, "EDITING", "MIXER_BTN_W", "page_mixer.c"),
    # SEQ（按钮宽来自数组常量 k_btn_w / k_tool_w）
    ("seq/button", 14, "-12", "64", "page_seq.c k_btn_w[4]"),
    ("seq/tool", 14, "STEP 64", "88", "page_seq_roll.c k_tool_w[7]"),
    # SAMPLE
    ("sample/slot", 14, "U4 v SNARE 2 4z", "SAMPLE_SLOT_W", "page_sample_layout.h"),
    ("sample/row", 14, "SNARE_02.WAV", "SAMPLE_COL_NAME_W", "page_sample_layout.h"),
    # DSYN
    ("dsyn/title", 20, "Drum synth", "DSYN_TITLE_W", "dsyn_layout.h"),
    ("dsyn/kit", 14, "TECHNO 1", "DSYN_NAME_W", "dsyn_layout.h"),
    ("dsyn/use", 14, "Use on drum track", "DSYN_USE_W", "dsyn_layout.h"),
    ("dsyn/status", 14, "STOP BEFORE STORE DIRTY", "DSYN_STATUS_W", "dsyn_layout.h"),
    # FM6P
    ("fm6p/title", 20, "FM6 patches", "FM6P_TITLE_W", "page_fm6p_layout.h"),
    ("fm6p/track", 14, "1 - DIGITAL", "FM6P_LIB_TRACK_W", "page_fm6p_layout.h"),
    ("fm6p/status", 14, "LOADED B27: INIT VOICE", "FM6P_STATUS_W", "page_fm6p_layout.h"),
    # PATTERNS
    ("patterns/title", 28, "MIDI patterns", "PAT_TITLE_W", "page_patterns_layout.h"),
    ("patterns/row", 20, "PATTERN 32 STEPS 128 BPM", "PAT_NAME_W", "page_patterns_layout.h"),
    ("patterns/status", 14, "BANK 3 / 8 patterns", "PAT_STATUS_W", "page_patterns_layout.h"),
    # RECORDER
    ("recorder/title", 20, "RECORDER", "REC_TITLE_W", "page_recorder_layout.h"),
    ("recorder/badge", 14, "NO FM-1", "REC_BADGE_W", "page_recorder_layout.h"),
    ("recorder/info", 14, "WAV  44.1k  16 bit  2 ch  SD  ~10.6 MB/min", "REC_INFO_W",
     "page_recorder_layout.h"),
    # TOOLS（28 档最紧项）
    ("tools/chip", 28, "INIT SOUND", "TOOLS_CHIP_W", "page_tools.c"),
]

TOKEN_RE = re.compile(r"\s*(\d+[uUlL]*|[A-Za-z_]\w*|[-+*/()])")


def parse_font(size):
    """读生成 C 的 adv_w：ASCII 0x20..0x7E → 每字符像素宽。"""
    path = FONT_DIR / f"jbmono_{size}.c"
    if not path.is_file():
        raise SystemExit(f"缺少字体源: {path}")
    adv = [int(m) for m in re.findall(r"\.adv_w\s*=\s*(\d+)", path.read_text(encoding="utf-8"))]
    if len(adv) < 96:
        raise SystemExit(f"{path} 的 adv_w 条目不足（{len(adv)}）")
    widths = {}
    for code in range(0x20, 0x7F):
        widths[chr(code)] = adv[code - 0x20 + 1] / 16.0
    return widths


def macro_table():
    """收集对象宏的原始表达式（函数宏/多行/字符串统统跳过）。"""
    defs = {}
    for path in SOURCE_FILES:
        if not path.is_file():
            raise SystemExit(f"缺少宏来源: {path}")
        for line in path.read_text(encoding="utf-8").splitlines():
            m = re.match(r"^\s*#\s*define\s+([A-Za-z_]\w*)\s+(.+?)\s*$", line)
            if not m:
                continue
            name, value = m.group(1), m.group(2)
            if value.startswith("(") and name + "(" in line.split(value, 1)[0]:
                continue  # 函数宏
            value = re.sub(r"/\*.*?\*/|//.*$", "", value).strip()
            if not value or value.endswith("\\"):
                continue
            defs.setdefault(name, value)
    return defs


def eval_expr(expr, defs, stack=()):
    """四则运算 + 宏别名递归求值；不可求值返回 None。"""
    tokens = []
    pos = 0
    while pos < len(expr):
        m = TOKEN_RE.match(expr, pos)
        if not m:
            return None
        tokens.append(m.group(1))
        pos = m.end()
    idx = 0

    def factor():
        nonlocal idx
        if idx >= len(tokens):
            raise ValueError
        tok = tokens[idx]
        idx += 1
        if tok == "-":
            return -factor()
        if tok == "(":
            val = add()
            if idx >= len(tokens) or tokens[idx] != ")":
                raise ValueError
            idx += 1
            return val
        if tok[0].isdigit():
            return int(re.sub(r"[uUlL]+$", "", tok))
        if re.match(r"^[A-Za-z_]\w*$", tok):
            if tok in stack or tok not in defs:
                raise ValueError
            val = eval_expr(defs[tok], defs, stack + (tok,))
            if val is None:
                raise ValueError
            return val
        raise ValueError

    def term():
        nonlocal idx
        val = factor()
        while idx < len(tokens) and tokens[idx] in ("*", "/"):
            op = tokens[idx]
            idx += 1
            rhs = factor()
            if op == "*":
                val *= rhs
            else:
                if rhs == 0:
                    raise ValueError
                val //= rhs
        return val

    def add():
        nonlocal idx
        val = term()
        while idx < len(tokens) and tokens[idx] in ("+", "-"):
            op = tokens[idx]
            idx += 1
            rhs = term()
            val = val + rhs if op == "+" else val - rhs
        return val

    try:
        val = add()
    except (ValueError, RecursionError):
        return None
    return val if idx == len(tokens) else None


def main():
    ap = argparse.ArgumentParser(description="JetBrains Mono 关键 label 宽度门禁")
    ap.add_argument("--json", action="store_true", help="输出 JSON 数组")
    args = ap.parse_args()

    fonts = {s: parse_font(s) for s in (14, 20, 28)}
    defs = macro_table()

    rows = []
    failed = 0
    for label, size, text, box_expr, source in LABELS:
        box = eval_expr(box_expr, defs)
        if box is None:
            print(f"ERROR {label}: 无法从 {source} 求值盒宽 {box_expr}", file=sys.stderr)
            return 1
        widths = fonts[size]
        missing = sorted({c for c in text if c not in widths})
        if missing:
            print(f"ERROR {label}: 字体 jbmono_{size} 缺字符 {missing!r}", file=sys.stderr)
            return 1
        need = sum(widths[c] for c in text)
        ok = need <= box + 1e-9
        failed += 0 if ok else 1
        rows.append({
            "label": label,
            "size": size,
            "text": text,
            "need_px": round(need, 1),
            "box_px": box,
            "verdict": "PASS" if ok else "FAIL",
            "box_source": source,
        })

    if args.json:
        print(json.dumps(rows, ensure_ascii=False, indent=2))
    else:
        print(f"{'label':18} {'px':>3} {'text':40} {'need':>7} {'box':>6}  verdict")
        for r in rows:
            print(f"{r['label']:18} {r['size']:>3} {r['text']:40} "
                  f"{r['need_px']:>7.1f} {r['box_px']:>6}  {r['verdict']}")
        print(f"labels={len(rows)} FAIL={failed}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
