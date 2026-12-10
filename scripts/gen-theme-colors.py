#!/usr/bin/env python3
"""gen-theme-colors.py — 从固件色表生成像素探针的颜色源（5F Task 6）

唯一真值是 `firmware/components/sloop_ui/src/theme_derive.h`：本脚本解析其中的
FM-1 五条 rgb888 色阶（`ui_palette_rgb`）、`ui_theme_fixed` / `ui_theme_derive_mono` /
`ui_theme_derive_sloop_go` 的常量与 `ui_theme_derive_ramp` 的 tint 基色，按 C 的派生
顺序算出每档 palette 的 `ui_theme_t`（rgb888），再按帧缓冲的 rgb565 量化口径

    量化  v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    回展  r = ((v >> 11) & 31) << 3,  g = ((v >> 5) & 63) << 2,  b = (v & 31) << 3

得到屏幕实测像素值（与 `scripts/screenshot.py` 的 rgb565→rgb888 解码完全一致），写成
入库的 `scripts/theme_colors.json`。`inject.py` / `screenshot_matrix.py` 只读这份 JSON，
不再手抄颜色三元组。

用法:
    python3 scripts/gen-theme-colors.py            # 重新生成 scripts/theme_colors.json
    python3 scripts/gen-theme-colors.py --check    # 重新生成并与入库 JSON 逐项比对（rc 1 = 漂移）
退出码: 0 = 生成/比对一致；1 = 解析失败或 JSON 漂移（打印首个差异项）。
"""
import argparse
import json
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
HEADER = REPO / "firmware/components/sloop_ui/src/theme_derive.h"
OUT_JSON = REPO / "scripts/theme_colors.json"

# palette 档号 → JSON 键。与 C `ui_theme_derive_palette` 的分支一一对应。
PALETTE_ORDER = ("green", "amber", "cyan", "red", "mono", "sloop_go_dark", "sloop_go_light")


class ParseError(RuntimeError):
    pass


def _body(text: str, func: str) -> str:
    """取 `static inline void <func>(...) {` 的函数体（花括号配平；表里的嵌套花括号不切错）。"""
    m = re.search(rf"static inline void\s+{func}\s*\(", text)
    if m is None:
        raise ParseError(f"缺少函数 {func}()")
    start = text.index("{", m.end())
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start + 1:i]
    raise ParseError(f"{func}() 的花括号不配平")


def _out_assigns(body: str) -> dict:
    """`out->k = 0xNNNNNN;` 形式的直接赋值（`out->track[i] = …` 不匹配）。"""
    return {m.group(1): int(m.group(2), 0)
            for m in re.finditer(r"out->(\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)\s*;", body)}


def _tracks(body: str) -> tuple:
    m = re.search(r"static const uint32_t\s+tracks\[4\]\s*=\s*\{([^}]*)\}", body)
    if m is None:
        raise ParseError("缺少 static const uint32_t tracks[4] = {…}")
    vals = tuple(int(x, 0) for x in re.findall(r"0x[0-9A-Fa-f]+|\d+", m.group(1)))
    if len(vals) != 4:
        raise ParseError(f"tracks[4] 解析出 {len(vals)} 项")
    return vals


def _uint8_table(body: str, shape: str) -> tuple:
    """`static const uint8_t <shape> = {…}` 的数值（形状由调用方校验）。"""
    m = re.search(rf"static const uint8_t\s+{re.escape(shape)}\s*=\s*\{{(.*?)\}}\s*;", body, re.S)
    if m is None:
        raise ParseError(f"缺少 static const uint8_t {shape} = {{…}}")
    return tuple(int(x) for x in re.findall(r"\d+", m.group(1)))


def _triples(values: tuple, count: int) -> tuple:
    if len(values) != count * 3:
        raise ParseError(f"期望 {count} 个 rgb 三元组，解析出 {len(values)} 个分量")
    return tuple(tuple(values[i * 3:i * 3 + 3]) for i in range(count))


def _quantise(rgb) -> list:
    r, g, b = _rgb888(rgb)
    v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return [((v >> 11) & 31) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3]


def _rgb888(value) -> tuple:
    if isinstance(value, int):
        return ((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF)
    return tuple(int(v) for v in value)


def _cdiv(a: int, b: int) -> int:
    """C 的整数除法（向零截断）；Python `//` 是向下取整，负数会差 1。"""
    return a // b if a >= 0 else -((-a) // b)


def _clamp(v: int) -> int:
    return 0 if v < 0 else 255 if v > 255 else v


def _tint(base: int, colour, mono) -> tuple:
    """ui_tint_channel / ui_tint_grey 的逐通道镜像。"""
    return tuple(_clamp(((base >> (16 - 8 * i)) & 0xFF) + _cdiv(colour[i] - mono[i], 2))
                 for i in range(3))


def parse_header(text: str = None) -> dict:
    """解析 theme_derive.h → {palette 名: {bg,panel,…,track[4]}}（rgb888，量化前）。"""
    text = HEADER.read_text(encoding="utf-8") if text is None else text

    # 五条 rgb888 色阶 + (交叉校验) 对应的 rgb565 表：两者必须互相量化一致。
    m = re.search(r"ui_palette_rgb\[5\]\[5\]\[3\]\s*=\s*\{(.*?)\n\};", text, re.S)
    if m is None:
        raise ParseError("缺少 ui_palette_rgb[5][5][3]")
    ramps = _triples(tuple(int(x) for x in re.findall(r"\d+", m.group(1))), 25)
    m = re.search(r"ui_palette_ramps\[5\]\[5\]\s*=\s*\{(.*?)\n\};", text, re.S)
    if m is None:
        raise ParseError("缺少 ui_palette_ramps[5][5]")
    words = [((int(a) >> 3) << 11) | ((int(b) >> 2) << 5) | (int(c) >> 3) for a, b, c in re.findall(
        r"UI_RGB565\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\)", m.group(1))]
    if len(words) != 25:
        raise ParseError(f"ui_palette_ramps 解析出 {len(words)} 档（期望 25）")
    for idx, rgb in enumerate(ramps):
        q565 = ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3)
        if words[idx] != q565:
            raise ParseError(f"ui_palette_ramps[{idx // 5}][{idx % 5}] 与 ui_palette_rgb 不一致")

    fixed = _out_assigns(_body(text, "ui_theme_fixed"))
    fixed_tracks = _tracks(_body(text, "ui_theme_fixed"))
    for k in ("bg", "text", "error"):
        if k not in fixed:
            raise ParseError(f"ui_theme_fixed 缺少 out->{k}")

    mono = _out_assigns(_body(text, "ui_theme_derive_mono"))

    go_body = _body(text, "ui_theme_derive_sloop_go")
    parts = go_body.split("} else {")
    if len(parts) != 2:
        raise ParseError("ui_theme_derive_sloop_go 不是 if (!light) {…} else {…} 两分支")
    go = {}
    for name, seg in (("sloop_go_dark", parts[0]), ("sloop_go_light", parts[1])):
        go[name] = {**_out_assigns(seg), "track": _tracks(seg)}
        missing = {"bg", "panel", "panel_hi", "panel_sel", "text", "text_dim", "accent", "error",
                   "track"} - set(go[name])
        if missing:
            raise ParseError(f"{name} 缺少字段 {sorted(missing)}")

    ramp_body = _body(text, "ui_theme_derive_ramp")
    mono_ramp = _triples(_uint8_table(ramp_body, "mono[5][3]"), 5)
    mono_sel_m = re.search(r"static const uint8_t\s+mono_sel\[3\]\s*=\s*\{([^}]*)\}", ramp_body)
    if mono_sel_m is None:
        raise ParseError("ui_theme_derive_ramp 缺少 mono_sel[3]")
    mono_sel = tuple(int(x) for x in re.findall(r"\d+", mono_sel_m.group(1)))
    if len(mono_sel) != 3:
        raise ParseError("mono_sel[3] 解析数量不符")
    tints = {}
    for m in re.finditer(
            r"out->(panel|panel_hi|panel_sel|text_dim)\s*=\s*ui_tint_grey\("
            r"(0x[0-9A-Fa-f]+|\d+),\s*(c|sel)(?:\[(\d)\])?,\s*(mono|mono_sel)(?:\[(\d)\])?\)",
            ramp_body):
        field, base, src_name, src_idx, mono_name, mono_idx = m.groups()
        tints[field] = (int(base, 0), src_name, int(src_idx) if src_idx is not None else None,
                        mono_name, int(mono_idx) if mono_idx is not None else None)
    if set(tints) != {"panel", "panel_hi", "panel_sel", "text_dim"}:
        raise ParseError(f"ui_theme_derive_ramp 的 tint 字段不全：{sorted(tints)}")
    accent_m = re.search(r"out->accent\s*=\s*ui_rgb888\(c\[(\d)\]\)", ramp_body)
    if accent_m is None:
        raise ParseError("ui_theme_derive_ramp 缺少 out->accent = ui_rgb888(c[n])")

    # ui_theme_derive_palette 的分支必须与 PALETTE_ORDER 的档号一致（漂移即查错表）。
    dp_body = _body(text, "ui_theme_derive_palette")
    m_ge = re.search(r"if\s*\(\s*palette\s*>=?\s*(\d+)u\s*\)", dp_body)
    m_eq = re.search(r"if\s*\(\s*palette\s*==\s*(\d+)u\s*\)", dp_body)
    if m_ge is None or m_eq is None or not re.search(r"palette\s*==\s*6u", dp_body):
        raise ParseError("ui_theme_derive_palette 的分支形状变了（期望 >=5 → SLOOP GO、==4 → MONO）")
    if (int(m_ge.group(1)), int(m_eq.group(1))) != (5, 4):
        raise ParseError(f"palette 档号映射变了：MONO={m_eq.group(1)} / SLOOP GO 起={m_ge.group(1)}"
                         f"（PALETTE_ORDER 假设 4 / 5）")

    palettes = {}
    for i, name in enumerate(PALETTE_ORDER[:4]):
        c = ramps[i * 5:(i + 1) * 5]
        src = {"c": c, "sel": tuple(_cdiv(c[1][j] + c[2][j], 2) for j in range(3))}
        th = {"bg": fixed["bg"], "text": fixed["text"], "error": fixed["error"]}
        for field, (base, src_name, src_idx, mono_name, mono_idx) in tints.items():
            colour = src[src_name] if src_idx is None else src[src_name][src_idx]
            mono_ref = mono_sel if mono_name == "mono_sel" else mono_ramp[mono_idx]
            th[field] = _tint(base, colour, mono_ref)
        th["accent"] = c[int(accent_m.group(1))]
        th["track"] = list(fixed_tracks)
        palettes[name] = th
    mono_theme = {"bg": fixed["bg"], "text": fixed["text"], "error": fixed["error"],
                  "track": list(fixed_tracks), **mono}
    missing = {"bg", "panel", "panel_hi", "panel_sel", "text", "text_dim", "accent", "error",
               "track"} - set(mono_theme)
    if missing:
        raise ParseError(f"ui_theme_derive_mono 缺少字段 {sorted(missing)}")
    palettes["mono"] = mono_theme
    palettes.update(go)
    return palettes


def build() -> dict:
    palettes = parse_header()
    out = {}
    for name in PALETTE_ORDER:
        th = palettes[name]
        out[name] = {"bg": _quantise(th["bg"]), "panel": _quantise(th["panel"]),
                     "panel_hi": _quantise(th["panel_hi"]),
                     "panel_sel": _quantise(th["panel_sel"]),
                     "text": _quantise(th["text"]), "text_dim": _quantise(th["text_dim"]),
                     "accent": _quantise(th["accent"]), "error": _quantise(th["error"]),
                     "track": [_quantise(t) for t in th["track"]]}
    return {
        "source": "firmware/components/sloop_ui/src/theme_derive.h",
        "quantisation": "rgb565 ((r>>3)<<11)|((g>>2)<<5)|(b>>3), expanded <<3 / <<2 "
                        "(= scripts/screenshot.py decode)",
        "palettes": out,
    }


def _diff(want: dict, got: dict) -> str:
    for name in want["palettes"]:
        if name not in got.get("palettes", {}):
            return f"入库 JSON 缺少 palette {name!r}"
        for key, value in want["palettes"][name].items():
            other = got["palettes"][name].get(key)
            if other != value:
                return f"palettes.{name}.{key}: C 表 {value} ≠ JSON {other}"
    for name in got.get("palettes", {}):
        if name not in want["palettes"]:
            return f"入库 JSON 多出 palette {name!r}"
    return "JSON 与生成结果还有未逐项列出的差异" if want != got else ""


def main() -> None:
    ap = argparse.ArgumentParser(description="从 theme_derive.h 生成像素探针颜色表")
    ap.add_argument("--check", action="store_true", help="与入库 theme_colors.json 比对（不写文件）")
    args = ap.parse_args()
    try:
        data = build()
    except (ParseError, OSError) as e:
        sys.exit(f"[FAIL] 解析 {HEADER.relative_to(REPO)}: {e}")
    text = json.dumps(data, indent=2, ensure_ascii=False) + "\n"
    if args.check:
        if not OUT_JSON.exists():
            sys.exit(f"[FAIL] 缺少 {OUT_JSON.relative_to(REPO)}（先运行 gen-theme-colors.py）")
        got = json.loads(OUT_JSON.read_text(encoding="utf-8"))
        diff = _diff(data, got)
        if diff:
            sys.exit(f"[FAIL] {OUT_JSON.relative_to(REPO)} 与 C 表漂移：{diff}")
        print(f"[PASS] theme_colors.json 与 theme_derive.h 一致（{len(data['palettes'])} 档）")
        return
    OUT_JSON.write_text(text, encoding="utf-8")
    print(f"[PASS] 写入 {OUT_JSON.relative_to(REPO)}（{len(data['palettes'])} 档）")


if __name__ == "__main__":
    main()
