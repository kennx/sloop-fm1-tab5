#!/usr/bin/env python3
"""ui-center-check.py — 文本垂直居中像素门禁（5G Task 0）

注册表驱动：每条 = 页 / 矩形 / 基线帧实测底色 / 标签 / 字体 / 行数 / 判定模式 / 来源。
判定口径（spec §8.2）：

- 盒校验：矩形内主色与注册底色差 >8/通道 ⇒ `BOX DRIFT`（布局改动后仍测旧位置）。
- ink：向内缩 2px 排圆角，与底色 RGB 距离和 >90 的像素；丢弃与 inset 边界连通的
  边框/圆角伪影；按空行切行。
- 判定（`center` 与 `linebox` 同一口径）：由生成字体 C 的 `line_height/base_line/glyph
  box_h,ofs_y` 推出首/末 ink 期望位置，实测 top/bottom **各自**与期望差 ≤1；`|top−bottom|`
  只作显示（降部字形 ink 天然不对称，由字体表解释）。

字体度量只读 `firmware/components/sloop_ui/src/fonts/jbmono_{14,20,28}.c`（与
`scripts/font-metrics.py` 同一先例，不另抄字号/行高）。无 numpy/cv2/scipy 依赖。

用法:
    python3 scripts/ui-center-check.py [--selftest] [--json] [--baseline DIR]
                                       [--state NAME] [--require-all] [PNG_OR_DIR …]
退出码:
    0 = 全部 PASS；1 = 有 FAIL / --require-all 缺页 / 盒漂移；2 = 用法、注册表或解码错误。
"""
import argparse
import json
import re
import sys
from collections import Counter, deque
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
FONT_DIR = ROOT / "firmware/components/sloop_ui/src/fonts"

# 15 个注册页（菜单帧另行登记，不算缺页）
REQUIRED_PAGES = (
    "seq", "live", "patterns", "song", "sound", "mixer", "sample", "dsyn",
    "fm6p", "tools", "projects", "presets", "system", "device", "recorder",
)
ALL_PAGES = REQUIRED_PAGES + ("menu",)

FONT_FILES = {
    "jbmono_14": FONT_DIR / "jbmono_14.c",
    "jbmono_20": FONT_DIR / "jbmono_20.c",
    "jbmono_28": FONT_DIR / "jbmono_28.c",
}

BOX_DRIFT_TOL = 8
INK_DIST = 90
INSET = 2
CENTER_TOL = 1
LINEBOX_TOL = 1

# ---------------------------------------------------------------------------
# 注册表：坐标从 5F 最终固件基线帧（docs/dev/verify/5-pg-20261211/baseline/
# task-11-<page>.png）抄录；菜单行取同一固件的 task-11-matrix/presets-menu.png。
# src 写固件宏或文件:行，便于回查。
# 字段: (page, x, y, w, h, bg, label, font, lines, mode, src)
# mode: center（单行）/ linebox（多行）；两者都按行盒算期望，center 仅为可读性标注
# ---------------------------------------------------------------------------
REGISTRY = [
    # ---- SEQ：控制条（5 条；SEND 只在播放态出现，不在 default 帧） ----
    ("seq", 368, 90, 88, 32, (24, 204, 112), "LIVE", "jbmono_14", 1, "center", "page_seq.c:SEQ_BAR_BTN_H"),
    ("seq", 464, 90, 96, 32, (24, 24, 24), "CLEAR", "jbmono_14", 1, "center", "page_seq.c:SEQ_BAR_BTN_H"),
    ("seq", 568, 90, 72, 32, (24, 24, 24), "FIT", "jbmono_14", 1, "center", "page_seq.c:SEQ_BAR_BTN_H"),
    ("seq", 648, 90, 64, 32, (24, 24, 24), "-12", "jbmono_14", 1, "center", "page_seq.c:SEQ_BAR_BTN_H"),
    ("seq", 720, 90, 64, 32, (24, 24, 24), "+12", "jbmono_14", 1, "center", "page_seq.c:SEQ_BAR_BTN_H"),
    # ---- SEQ：第二行工具（14 条） ----
    ("seq", 16, 144, 64, 32, (24, 24, 24), "SEL", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 88, 144, 64, 32, (0, 0, 0), "DEL", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 160, 144, 72, 32, (24, 24, 24), "LEN 1", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 240, 144, 64, 32, (24, 24, 24), "Q", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 312, 144, 56, 32, (24, 24, 24), "TIE", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 376, 144, 56, 32, (24, 24, 24), "R-", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 440, 144, 56, 32, (24, 24, 24), "R+", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 504, 144, 88, 32, (24, 24, 24), "STEP 1", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 600, 144, 56, 32, (24, 24, 24), "ROT", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 664, 144, 48, 32, (24, 24, 24), "x2", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 720, 144, 48, 32, (24, 24, 24), "/2", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 776, 144, 56, 32, (24, 24, 24), "UNDO", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 840, 144, 56, 32, (24, 24, 24), "REDO", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    ("seq", 904, 144, 56, 32, (24, 24, 24), "SAVE", "jbmono_14", 1, "center", "page_seq_roll.c:k_tool_w"),
    # ---- SEQ：lane 名（rh=16 行盒，已居中对照）与步号表头（交替底组） ----
    ("seq", 6, 263, 48, 16, (8, 12, 8), "C4", "jbmono_14", 1, "center", "page_seq_roll.c:draw_keys"),
    ("seq", 6, 455, 48, 16, (8, 12, 8), "C3", "jbmono_14", 1, "center", "page_seq_roll.c:draw_keys"),
    # 步号表头取单格（步 10）：网格 64px 宽、SEQ_HDR_H=26；基线帧与矩阵 default 帧该格底色一致
    ("seq", 640, 180, 64, 26, (8, 12, 8), "10", "jbmono_14", 1, "center", "page_seq.c:SEQ_HDR_H"),
    # ---- MIXER：12 个 MUTE/SOLO/EDIT ----
    ("mixer", 24, 608, 88, 44, (24, 24, 24), "MUTE", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 128, 608, 88, 44, (24, 24, 24), "SOLO", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 232, 608, 88, 44, (24, 24, 24), "EDITING", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 336, 608, 88, 44, (24, 24, 24), "MUTE", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 440, 608, 88, 44, (24, 24, 24), "SOLO", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 544, 608, 88, 44, (24, 24, 24), "EDIT", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 648, 608, 88, 44, (24, 24, 24), "MUTE", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 752, 608, 88, 44, (24, 24, 24), "SOLO", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 856, 608, 88, 44, (24, 24, 24), "EDIT", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 960, 608, 88, 44, (24, 24, 24), "MUTE", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 1064, 608, 88, 44, (24, 24, 24), "SOLO", "jbmono_14", 1, "center", "page_mixer.c:180"),
    ("mixer", 1168, 608, 88, 44, (24, 24, 24), "EDIT", "jbmono_14", 1, "center", "page_mixer.c:180"),
    # ---- SOUND：状态条 + 轨 chip + ± 按钮 ----
    ("sound", 16, 76, 288, 32, (24, 24, 24), "ENGINE FM6", "jbmono_14", 1, "center", "page_sound.c:draw_text"),
    ("sound", 320, 76, 384, 32, (24, 24, 24), "PRESET TIME EP", "jbmono_14", 1, "center", "page_sound.c:draw_text"),
    ("sound", 962, 76, 72, 32, (32, 36, 32), "1", "jbmono_14", 1, "center", "page_sound.c:336"),
    ("sound", 1038, 76, 72, 32, (8, 12, 8), "2", "jbmono_14", 1, "center", "page_sound.c:336"),
    ("sound", 1114, 76, 72, 32, (8, 12, 8), "3", "jbmono_14", 1, "center", "page_sound.c:336"),
    ("sound", 1190, 76, 72, 32, (8, 12, 8), "4", "jbmono_14", 1, "center", "page_sound.c:336"),
    ("sound", 1096, 112, 80, 40, (24, 24, 24), "-", "jbmono_28", 1, "center", "page_params.c:889"),
    ("sound", 1184, 112, 80, 40, (24, 24, 24), "+", "jbmono_28", 1, "center", "page_params.c:889"),
    # ---- TOOLS：3 张大 chip + 3 个动作 ----
    ("tools", 24, 192, 360, 140, (24, 24, 24), "CLEAR SEQ", "jbmono_28", 1, "center", "page_tools.c:126"),
    ("tools", 408, 192, 360, 140, (24, 24, 24), "INIT SOUND", "jbmono_28", 1, "center", "page_tools.c:126"),
    ("tools", 792, 192, 360, 140, (24, 24, 24), "NEW", "jbmono_28", 1, "center", "page_tools.c:126"),
    ("tools", 24, 428, 180, 56, (24, 24, 24), "QNT ON", "jbmono_14", 1, "center", "page_tools.c:223"),
    ("tools", 216, 428, 180, 56, (24, 24, 24), "MODE FREE", "jbmono_14", 1, "center", "page_tools.c:223"),
    ("tools", 408, 428, 180, 56, (24, 24, 24), "START NOTE", "jbmono_14", 1, "center", "page_tools.c:223"),
    # ---- SYSTEM：行 + 按钮 + 小 chip ----
    ("system", 24, 246, 420, 44, (8, 12, 8), "LIGHTS", "jbmono_20", 1, "center", "page_system.c:131"),
    ("system", 24, 582, 140, 44, (8, 12, 8), "SELFTEST", "jbmono_20", 1, "center", "page_system.c:140"),
    ("system", 304, 148, 140, 30, (24, 24, 24), "OFF", "jbmono_20", 1, "center", "page_system.c:140"),
    # ---- FM6P：槽字段 + Init 按钮 + 已居中对照 ----
    ("fm6p", 75, 241, 248, 30, (24, 24, 24), "FI", "jbmono_14", 1, "center", "page_fm6p.c:354"),
    ("fm6p", 21, 289, 78, 30, (24, 24, 24), "Init", "jbmono_14", 1, "center", "page_fm6p.c:354"),
    ("fm6p", 80, 136, 100, 30, (24, 204, 112), "1 - FM6", "jbmono_14", 1, "center", "page_fm6p.c:354"),
    ("fm6p", 552, 136, 140, 30, (24, 204, 112), "Read from track", "jbmono_14", 1, "center", "page_fm6p.c:354"),
    # ---- DEVICE：状态芯片 + 两行文本行（36px 行） ----
    ("device", 960, 580, 296, 63, (24, 204, 112), "COMPANION", "jbmono_14", 1, "center", "page_device.c:248"),
    ("device", 16, 108, 600, 36, (0, 0, 0), "Felucca 1209:0001", "jbmono_14", 1, "center", "page_device.c:172"),
    ("device", 16, 180, 600, 36, (0, 0, 0), "FELUCCA SLOOP 2.8.5", "jbmono_14", 1, "center", "page_device.c:172"),
    # ---- PRESETS：两行槽卡（linebox）+ 动作按钮 ----
    ("presets", 182, 160, 144, 72, (8, 12, 8), "U02\nEMPTY", "jbmono_14", 2, "linebox", "page_presets.c:117"),
    ("presets", 334, 160, 144, 72, (8, 12, 8), "U03\nEMPTY", "jbmono_14", 2, "linebox", "page_presets.c:117"),
    ("presets", 24, 532, 100, 40, (24, 204, 112), "LOAD", "jbmono_14", 1, "center", "page_presets.c:139"),
    ("presets", 140, 532, 100, 40, (24, 204, 112), "SAVE", "jbmono_14", 1, "center", "page_presets.c:139"),
    ("presets", 256, 532, 100, 40, (248, 96, 24), "ERASE", "jbmono_14", 1, "center", "page_presets.c:139"),
    # ---- SAMPLE：4 张 204x60 引擎卡（两行一致性目标）+ 含降部的 32px 芯片 ----
    ("sample", 16, 118, 204, 60, (32, 36, 32), "SET\n--", "jbmono_14", 2, "linebox", "page_sample.c:draw_engine"),
    ("sample", 224, 118, 204, 60, (24, 24, 24), "TUNE\n--", "jbmono_14", 2, "linebox", "page_sample.c:draw_engine"),
    ("sample", 432, 118, 204, 60, (24, 24, 24), "BITS\n--", "jbmono_14", 2, "linebox", "page_sample.c:draw_engine"),
    ("sample", 640, 118, 204, 60, (24, 24, 24), "LOOP\n--", "jbmono_14", 2, "linebox", "page_sample.c:draw_engine"),
    ("sample", 544, 76, 64, 32, (0, 0, 0), "Play on", "jbmono_14", 1, "linebox", "page_sample_layout.h:SAMPLE_PLAYON_LABEL"),
    ("sample", 32, 192, 108, 32, (24, 24, 24), "Open", "jbmono_14", 1, "linebox", "page_sample_layout.h:SAMPLE_OPEN"),
    ("sample", 422, 516, 60, 32, (24, 24, 24), "Equal", "jbmono_14", 1, "linebox", "page_sample.c:chop row"),
    ("sample", 36, 556, 140, 32, (24, 24, 24), "1 chop = 1 key", "jbmono_14", 1, "linebox", "page_sample.c:chop row"),
    # ---- DSYN：16 个鼓垫 + 头部 2 条 ----
    ("dsyn", 16, 648, 74, 64, (24, 204, 112), "KICK", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 95, 649, 72, 62, (24, 24, 24), "SNARE", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 173, 649, 72, 62, (24, 24, 24), "CLAP", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 251, 649, 72, 62, (24, 24, 24), "HAT", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 329, 649, 72, 62, (24, 24, 24), "OPEN HAT", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 407, 649, 72, 62, (24, 24, 24), "LOW TOM", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 485, 649, 72, 62, (24, 24, 24), "HI TOM", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 563, 649, 72, 62, (24, 24, 24), "CRASH", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 641, 649, 72, 62, (24, 24, 24), "RIDE", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 719, 649, 72, 62, (24, 24, 24), "SHAKER", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 797, 649, 72, 62, (24, 24, 24), "CONGA", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 875, 649, 72, 62, (24, 24, 24), "RIM", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 953, 649, 72, 62, (24, 24, 24), "COWBELL", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 1031, 649, 72, 62, (24, 24, 24), "CLAVE", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 1109, 649, 72, 62, (24, 24, 24), "KICK 2", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 1187, 649, 72, 62, (24, 24, 24), "SNARE 2", "jbmono_14", 1, "center", "page_dsyn.c:pads_draw"),
    ("dsyn", 120, 76, 170, 32, (0, 0, 0), "808", "jbmono_14", 1, "center", "page_dsyn.c:930"),
    ("dsyn", 524, 76, 740, 32, (0, 0, 0), "EDIT OK DIRTY", "jbmono_14", 1, "center", "page_dsyn.c:943"),
    # ---- LIVE：0 偏差对照（按钮 + 打击垫） ----
    ("live", 16, 86, 88, 40, (16, 44, 24), "PLAY", "jbmono_14", 1, "center", "page_live.c:843"),
    ("live", 112, 86, 88, 40, (24, 24, 24), "STOP", "jbmono_14", 1, "center", "page_live.c:843"),
    ("live", 25, 191, 119, 66, (16, 28, 48), "STU", "jbmono_14", 1, "center", "page_live.c:843"),
    ("live", 25, 561, 119, 66, (48, 24, 8), "MUTE", "jbmono_14", 1, "center", "page_live.c:843"),
    ("live", 685, 179, 87, 116, (16, 44, 24), "LOOP 4", "jbmono_14", 1, "center", "page_live.c:843"),
    # ---- PATTERNS：chip 与动作按钮 ----
    ("patterns", 24, 80, 160, 32, (24, 24, 24), "Piano roll", "jbmono_14", 1, "center", "page_patterns.c:474"),
    ("patterns", 196, 80, 160, 32, (24, 204, 112), "Drums", "jbmono_14", 1, "center", "page_patterns.c:474"),
    ("patterns", 928, 145, 96, 36, (24, 24, 24), "Load", "jbmono_14", 1, "center", "page_patterns.c:474"),
    ("patterns", 1032, 145, 96, 36, (24, 24, 24), "Rename", "jbmono_14", 1, "center", "page_patterns.c:474"),
    ("patterns", 1136, 145, 96, 36, (24, 24, 24), "Delete", "jbmono_14", 1, "center", "page_patterns.c:474"),
    # ---- SONG：卡与按钮（0 偏差对照） ----
    ("song", 18, 138, 296, 58, (32, 36, 32), "A EMPTY >", "jbmono_20", 1, "center", "page_song.c:157"),
    ("song", 328, 136, 300, 62, (8, 12, 8), "B EMPTY", "jbmono_20", 1, "center", "page_song.c:157"),
    ("song", 16, 206, 140, 40, (24, 24, 24), "STORE", "jbmono_14", 1, "center", "page_song.c:157"),
    ("song", 360, 642, 140, 44, (24, 24, 24), "LOOP OFF", "jbmono_14", 1, "center", "page_song.c:157"),
    # ---- RECORDER：按钮/行/小 chip（0 偏差对照） ----
    ("recorder", 276, 96, 140, 40, (24, 24, 24), "Test", "jbmono_14", 1, "center", "page_recorder.c:483"),
    ("recorder", 24, 144, 220, 40, (24, 24, 24), "NAME FM1", "jbmono_14", 1, "center", "page_recorder.c:483"),
    ("recorder", 660, 194, 56, 22, (24, 24, 24), "ON", "jbmono_14", 1, "center", "page_recorder.c:483"),
    # ---- PROJECTS：动作按钮（0 偏差对照） ----
    ("projects", 122, 342, 100, 40, (24, 204, 112), "SAVE", "jbmono_14", 1, "center", "page_projects.c:131"),
    ("projects", 122, 406, 100, 40, (24, 204, 112), "LOAD", "jbmono_14", 1, "center", "page_projects.c:131"),
    ("projects", 122, 470, 100, 40, (248, 96, 24), "ERASE", "jbmono_14", 1, "center", "page_projects.c:131"),
    # ---- MENU：⋮ 页菜单 3 行（坐标同 5F 固件 presets-menu.png；非基线必需） ----
    ("menu", 130, 572, 390, 34, (8, 12, 8), "RECORDER", "jbmono_20", 1, "linebox", "shell_menu.c:62"),
    ("menu", 130, 492, 390, 34, (8, 12, 8), "SYSTEM", "jbmono_20", 1, "linebox", "shell_menu.c:62"),
    ("menu", 130, 532, 390, 34, (8, 12, 8), "DEVICE", "jbmono_20", 1, "linebox", "shell_menu.c:62"),
]


# ---------------------------------------------------------------------------
# 字体表（只读生成字体 C）
# ---------------------------------------------------------------------------
GLYPH_RE = re.compile(
    r"\{\.bitmap_index\s*=\s*\d+,\s*\.adv_w\s*=\s*\d+,\s*\.box_w\s*=\s*\d+,\s*"
    r"\.box_h\s*=\s*(\d+),\s*\.ofs_x\s*=\s*-?\d+,\s*\.ofs_y\s*=\s*(-?\d+)\}"
)


def load_font(name):
    path = FONT_FILES[name]
    if not path.is_file():
        raise SystemExit(f"ui-center: 缺少字体源 {path}")
    text = path.read_text(encoding="utf-8")
    m_lh = re.search(r"\.line_height\s*=\s*(\d+)", text)
    m_bl = re.search(r"\.base_line\s*=\s*(\d+)", text)
    if not m_lh or not m_bl:
        raise SystemExit(f"ui-center: {path} 缺 line_height/base_line")
    glyphs = GLYPH_RE.findall(text)
    if len(glyphs) < 96:
        raise SystemExit(f"ui-center: {path} 的 glyph_dsc 条目不足（{len(glyphs)}）")
    return {
        "line_height": int(m_lh.group(1)),
        "base_line": int(m_bl.group(1)),
        "glyphs": glyphs,  # [0] reserved, [1] = 0x20
    }


def glyph_metrics(font, ch):
    """返回 (ink_top_rel, ink_bottom_rel)，相对行盒顶，bottom 为开区间。"""
    lh = font["line_height"]
    bl = font["base_line"]
    idx = ord(ch) - 0x20 + 1
    if not (1 <= idx < len(font["glyphs"])):
        raise SystemExit(f"ui-center: 字体缺字符 {ch!r} (U+{ord(ch):04X})")
    box_h, ofs_y = (int(v) for v in font["glyphs"][idx])
    top = lh - bl - box_h - ofs_y
    bottom = top + box_h
    return top, bottom


def text_ink_metrics(font, text):
    """单行文本的 ink 上下沿（相对行盒顶，bottom 开区间）。"""
    tops = []
    bots = []
    for ch in text:
        if ch == " ":
            continue
        top, bot = glyph_metrics(font, ch)
        tops.append(top)
        bots.append(bot)
    if not tops:
        top, bot = glyph_metrics(font, " ")
        return top, bot
    return min(tops), max(bots)


def expected_linebox(font, label, box_h, lines):
    lh = font["line_height"]
    rows = label.split("\n")
    first = rows[0] if rows else " "
    last = rows[-1] if rows else " "
    first_top, _ = text_ink_metrics(font, first)
    _, last_bot = text_ink_metrics(font, last)
    text_h = lines * lh
    y_off = max(0, (box_h - text_h) // 2)
    exp_top = y_off + first_top
    exp_bot = box_h - (y_off + (lines - 1) * lh + last_bot)
    return exp_top, exp_bot


# ---------------------------------------------------------------------------
# 像素检测
# ---------------------------------------------------------------------------
def crop_pixels(img, rect, inset):
    x, y, w, h = rect
    x0, y0 = x + inset, y + inset
    x1, y1 = x + w - inset, y + h - inset
    if x1 <= x0 or y1 <= y0:
        raise ValueError("rect too small")
    crop = img.crop((x0, y0, x1, y1)).convert("RGB")
    getter = getattr(crop, "get_flattened_data", None) or crop.getdata
    return list(getter()), x1 - x0, y1 - y0


def dominant_color(pixels):
    return Counter(pixels).most_common(1)[0][0]


def ink_mask(pixels, w, h, bg):
    mask = [bytearray(w) for _ in range(h)]
    br, bgc, bb = bg
    for i, (r, g, b) in enumerate(pixels):
        if abs(r - br) + abs(g - bgc) + abs(b - bb) > INK_DIST:
            mask[i // w][i % w] = 1
    # 丢弃与 inset 边界连通的边框/圆角伪影（文本不贴边）
    seen = [bytearray(w) for _ in range(h)]
    q = deque()
    for yy in (0, h - 1):
        for xx in range(w):
            if mask[yy][xx] and not seen[yy][xx]:
                seen[yy][xx] = 1
                q.append((yy, xx))
    for xx in (0, w - 1):
        for yy in range(h):
            if mask[yy][xx] and not seen[yy][xx]:
                seen[yy][xx] = 1
                q.append((yy, xx))
    while q:
        yy, xx = q.popleft()
        for ny, nx in ((yy - 1, xx), (yy + 1, xx), (yy, xx - 1), (yy, xx + 1)):
            if 0 <= ny < h and 0 <= nx < w and mask[ny][nx] and not seen[ny][nx]:
                seen[ny][nx] = 1
                q.append((ny, nx))
    ys = []
    xs = []
    for yy in range(h):
        row = mask[yy]
        for xx in range(w):
            if row[xx] and not seen[yy][xx]:
                ys.append(yy)
                xs.append(xx)
    if not ys:
        return None
    return min(xs), min(ys), max(xs), max(ys)


def measure_box(img, rect, bg):
    """返回 (top, bottom, ink_bbox, found_bg)。top/bottom 相对整盒（含 inset）。"""
    x, y, w, h = rect
    pixels, pw, ph = crop_pixels(img, rect, INSET)
    found = dominant_color(pixels)
    mask = ink_mask(pixels, pw, ph, bg)
    if mask is None:
        return None, None, None, found
    x0, y0, x1, y1 = mask
    top = INSET + y0
    bottom = (h - INSET) - (y1 + 1)
    return top, bottom, (x + INSET + x0, y + INSET + y0, x + INSET + x1, y + INSET + y1), found


def color_drift(found, bg):
    return max(abs(int(found[i]) - int(bg[i])) for i in range(3))


def judge(img, entry, fonts, metrics_override=None):
    page, x, y, w, h, bg, label, font_name, lines, mode, src = entry
    row = {
        "page": page,
        "rect": [x, y, w, h],
        "bg": list(bg),
        "label": label,
        "font": font_name,
        "lines": lines,
        "mode": mode,
        "src": src,
    }
    try:
        top, bottom, bbox, found = measure_box(img, (x, y, w, h), bg)
    except ValueError:
        row.update(verdict="FAIL", reason="BAD RECT")
        return row

    row["found_bg"] = list(found)
    if color_drift(found, bg) > BOX_DRIFT_TOL:
        row.update(expected_top=None, expected_bottom=None, actual_top=None,
                   actual_bottom=None, d=None, verdict="FAIL", reason="BOX DRIFT")
        return row
    if top is None:
        row.update(expected_top=None, expected_bottom=None, actual_top=None,
                   actual_bottom=None, d=None, verdict="FAIL", reason="NO INK")
        return row

    if metrics_override is not None:
        lh, first_top, first_bot, last_top, last_bot = metrics_override(label, lines)
        exp_top, exp_bot = linebox_from_parts(lh, h, lines, first_top, last_bot)
    else:
        font = fonts[font_name]
        exp_top, exp_bot = expected_linebox(font, label, h, lines)

    d = top - bottom
    if mode in ("center", "linebox"):
        tol = CENTER_TOL if mode == "center" else LINEBOX_TOL
        ok = abs(top - exp_top) <= tol and abs(bottom - exp_bot) <= tol
        reason = "" if ok else "expected offset"
    else:
        ok = False
        reason = f"unknown mode {mode}"

    row.update(expected_top=exp_top, expected_bottom=exp_bot, actual_top=top,
               actual_bottom=bottom, d=d, ink_bbox=list(bbox),
               verdict="PASS" if ok else "FAIL", reason=reason)
    return row


def linebox_from_parts(lh, box_h, lines, first_top, last_bot):
    y_off = max(0, (box_h - lines * lh) // 2)
    return y_off + first_top, box_h - (y_off + (lines - 1) * lh + last_bot)


# ---------------------------------------------------------------------------
# 输入解析
# ---------------------------------------------------------------------------
def parse_name(path):
    stem = path.stem
    m = re.match(r"task-\d+-(.+)$", stem)
    if m:
        return m.group(1), "default"
    if "-" not in stem:
        return stem, "default"
    page, state = stem.rsplit("-", 1)
    if state.lower() == "menu":
        return "menu", state
    return page, state


def state_key(page, state):
    return (page, "menu" if page == "menu" or state.lower() == "menu" else "default")


def collect_inputs(paths, state_filter):
    files = []
    for raw in paths:
        p = Path(raw)
        if p.is_dir():
            files.extend(sorted(p.glob("*.png")))
        elif p.is_file():
            files.append(p)
        else:
            raise SystemExit(f"ui-center: 输入不存在: {p}")

    # 同页多帧：默认只取 default；--state 指定状态；菜单帧归 page=menu
    chosen = {}
    for p in files:
        page, state = parse_name(p)
        if page not in ALL_PAGES:
            continue
        if state_filter is not None:
            if state.lower() != state_filter.lower():
                continue
        elif state.lower() == "menu":
            pass  # 菜单帧单独归 menu，不取 default 规则
        elif state.lower() != "default":
            continue
        key = state_key(page, state)
        if key in chosen:
            chosen[key] = chosen[key]  # 保留首个（菜单 15 帧任取一帧，几何相同）
            continue
        chosen[key] = p
    return chosen


# ---------------------------------------------------------------------------
# 注册表自检与输出
# ---------------------------------------------------------------------------
def registry_summary():
    counts = Counter(e[0] for e in REGISTRY)
    return counts


def check_registry():
    counts = registry_summary()
    errors = []
    if len(REGISTRY) < 80:
        errors.append(f"注册表仅 {len(REGISTRY)} 条（下限 80）")
    for page in ALL_PAGES:
        if counts.get(page, 0) < 3:
            errors.append(f"页 {page} 仅 {counts.get(page, 0)} 条（下限 3）")
    for e in REGISTRY:
        page, x, y, w, h, bg, label, font, lines, mode, src = e
        if lines < 1 or label.count("\n") + 1 != lines:
            errors.append(f"{page} {label!r}: lines={lines} 与标签行数不符")
        if mode not in ("center", "linebox"):
            errors.append(f"{page} {label!r}: 未知 mode={mode}")
        if font not in FONT_FILES:
            errors.append(f"{page} {label!r}: 未知字体 {font}")
    return counts, errors


def print_row(row):
    x, y, w, h = row["rect"]
    head = f'  {row["page"]:<9} x={x} y={y} {w}x{h}  label="{row["label"]}"'
    if row["reason"] == "MISSING PAGE":
        print(f"{head}  MISSING PAGE  FAIL")
        return
    if row["reason"] == "BOX DRIFT":
        print(f'{head}  BOX DRIFT bg={tuple(row["bg"])} found={tuple(row["found_bg"])}  FAIL')
        return
    if row["reason"] == "NO INK":
        print(f"{head}  NO INK  FAIL")
        return
    if row["reason"] == "BAD RECT":
        print(f"{head}  BAD RECT  FAIL")
        return
    exp_t, exp_b, act_t, act_b, d = (row["expected_top"], row["expected_bottom"],
                                     row["actual_top"], row["actual_bottom"], row["d"])
    line = (f"{head}  expected top={exp_t} bot={exp_b}"
            f"  actual top={act_t} bot={act_b}  d={d:+d}")
    if row["verdict"] == "FAIL":
        line += f"  FAIL ({row['reason']})"
    else:
        line += "  PASS"
    print(line)


USAGE = "python3 scripts/ui-center-check.py [--selftest] [--json] [--baseline DIR] [--state NAME] [--require-all] [PNG_OR_DIR ...]"


# ---------------------------------------------------------------------------
# 自测（PIL 合成盒，不依赖设备）
# ---------------------------------------------------------------------------
def _mk_image(w=64, h=64, rect=(0, 0, 32, 32), bg=(24, 24, 24), page_bg=(8, 12, 8),
              border=None, radius=0):
    from PIL import ImageDraw

    img = Image.new("RGB", (w, h), page_bg)
    d = ImageDraw.Draw(img)
    x, y, rw, rh = rect
    if radius:
        d.rounded_rectangle([x, y, x + rw - 1, y + rh - 1], radius=radius, fill=bg,
                            outline=border, width=1 if border else 0)
    else:
        d.rectangle([x, y, x + rw - 1, y + rh - 1], fill=bg)
        if border:
            d.rectangle([x, y, x + rw - 1, y + rh - 1], outline=border, width=1)
    return img


def _ink_block(img, x, y0, y1, color=(230, 230, 230)):
    from PIL import ImageDraw

    d = ImageDraw.Draw(img)
    d.rectangle([x, y0, x + 16, y1], fill=color)


def _selftest_metrics(label, lines):
    # 注入固定字体度量：行高 16，行内 ink 0..10（用于合成用例 3/4 的行盒期望）
    return 16, 0, 10, 0, 10


def _selftest_metrics_single(label, lines):
    # jbmono_14 实际 ink 相对行盒顶：3..13（32px 盒 ⇒ 期望 top=11 bot=11）
    return 16, 3, 13, 3, 13


def _selftest_metrics_descender(label, lines):
    # 降部字形（如 Q 的尾巴）：ink 3..16 ⇒ 32px 盒期望 top=11 bot=8（不对称是字体的
    # 事实，不是缺陷）
    return 16, 3, 16, 3, 16


def run_selftest():
    cases = []

    def case(name, expect_verdict, img, entry, expect_reason=None, metrics=None):
        row = judge(img, entry, {}, metrics_override=metrics or _selftest_metrics)
        ok = row["verdict"] == expect_verdict
        if expect_reason:
            ok = ok and row["reason"] == expect_reason
        cases.append((name, ok, row))

    base = ("selftest", 0, 0, 32, 32, (24, 24, 24), "X", "selftest", 1, "center", "selftest")
    single = _selftest_metrics_single
    # 1. 32px 盒，ink 行 11..20（10px）⇒ PASS（期望 top=11 bot=11）
    img = _mk_image()
    _ink_block(img, 8, 11, 20)
    case("1 centered 32px ink 11..20", "PASS", img, base, metrics=single)
    # 2. 32px 盒，ink 行 3..12 ⇒ FAIL（顶部对齐）
    img = _mk_image()
    _ink_block(img, 8, 3, 12)
    case("2 top-aligned 32px ink 3..12", "FAIL", img, base, metrics=single)
    # 3. 72px 盒，两行 ink（20..29、36..45）⇒ PASS（linebox）
    lb72 = ("selftest", 0, 0, 32, 72, (24, 24, 24), "A\nB", "selftest", 2, "linebox", "selftest")
    img = Image.new("RGB", (64, 96), (8, 12, 8))
    from PIL import ImageDraw
    ImageDraw.Draw(img).rectangle([0, 0, 31, 71], fill=(24, 24, 24))
    _ink_block(img, 8, 20, 29)
    _ink_block(img, 8, 36, 45)
    case("3 centered two lines 20..29/36..45", "PASS", img, lb72)
    # 4. 72px 盒，两行 ink（10..19、26..35）⇒ FAIL（顶部对齐）
    img = Image.new("RGB", (64, 96), (8, 12, 8))
    ImageDraw.Draw(img).rectangle([0, 0, 31, 71], fill=(24, 24, 24))
    _ink_block(img, 8, 10, 19)
    _ink_block(img, 8, 26, 35)
    case("4 top-aligned two lines 10..19/26..35", "FAIL", img, lb72)
    # 5. 32px 盒 + 1px 边框/圆角伪影 ⇒ 忽略边框后 PASS
    img = _mk_image(rect=(0, 0, 32, 32), border=(240, 240, 240), radius=6)
    _ink_block(img, 8, 11, 20, color=(200, 200, 200))
    case("5 border/rounded artifact ignored", "PASS", img, base, metrics=single)
    # 6. 盒内主色与注册底色差 >8/通道 ⇒ BOX DRIFT FAIL
    img = _mk_image(rect=(0, 0, 32, 32), bg=(36, 36, 36))
    _ink_block(img, 8, 11, 20)
    case("6 box fill drift", "FAIL", img, base, expect_reason="BOX DRIFT", metrics=single)
    # 7. 降部字形（SEQ "Q" 回归）：ink 11..23，实际 top=11 bot=8，与字体表期望一致 ⇒ PASS
    img = _mk_image()
    _ink_block(img, 8, 11, 23)
    case("7 descender glyph ink 11..23 (d=+3)", "PASS", img, base,
         metrics=_selftest_metrics_descender)
    # 8. 同一 ink，但字体表期望 11/11（无降部）⇒ 实测 bottom 差 3 ⇒ FAIL
    img = _mk_image()
    _ink_block(img, 8, 11, 23)
    case("8 descender ink vs expected 11/11", "FAIL", img, base,
         expect_reason="expected offset", metrics=single)

    failed = 0
    for name, ok, row in cases:
        print(f"selftest {name}: {'PASS' if ok else 'FAIL'}"
              f" (verdict={row['verdict']}, reason={row['reason'] or '-'})")
        failed += 0 if ok else 1
    print(f"selftest: {len(cases) - failed}/{len(cases)} PASS")
    return 1 if failed else 0


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------
def main(argv=None):
    ap = argparse.ArgumentParser(
        description="文本垂直居中像素门禁（注册表驱动）",
        usage=USAGE,
    )
    ap.add_argument("--selftest", action="store_true", help="PIL 合成图离线自测")
    ap.add_argument("--json", action="store_true", help="输出机器可读 JSON 数组")
    ap.add_argument("--baseline", metavar="DIR",
                    help="基线模式：等价于 --require-all DIR")
    ap.add_argument("--state", metavar="NAME", help="选择同页多帧中的指定状态")
    ap.add_argument("--require-all", action="store_true", help="注册页缺页 = FAIL")
    ap.add_argument("paths", nargs="*", help="PNG 文件或目录")
    args = ap.parse_args(argv)

    if args.selftest:
        return run_selftest()

    counts, errors = check_registry()
    if errors:
        for e in errors:
            print(f"ui-center: registry ERROR: {e}", file=sys.stderr)
        return 2

    paths = list(args.paths)
    if args.baseline:
        paths.append(args.baseline)
        args.require_all = True
    if not paths:
        print(f"usage: {USAGE}", file=sys.stderr)
        return 2

    try:
        chosen = collect_inputs(paths, args.state)
    except SystemExit as e:
        print(e, file=sys.stderr)
        return 2

    fonts = {name: load_font(name) for name in FONT_FILES}

    rows = []
    for page in ALL_PAGES:
        key = (page, "menu" if page == "menu" else "default")
        path = chosen.get(key)
        if path is None:
            if args.require_all and page in REQUIRED_PAGES:
                rows.append({"page": page, "label": "(page)", "rect": [0, 0, 0, 0],
                             "verdict": "FAIL", "reason": "MISSING PAGE"})
            elif page in REQUIRED_PAGES:
                print(f"ui-center: WARN missing page: {page}", file=sys.stderr)
            continue
        with Image.open(path) as im:
            if im.size != (1280, 720) or im.mode != "RGB":
                print(f"ui-center: {path} 不是 1280x720 RGB（{im.size} {im.mode}）",
                      file=sys.stderr)
                return 2
            img = im.convert("RGB").copy()
        for entry in REGISTRY:
            if entry[0] != page:
                continue
            rows.append(judge(img, entry, fonts))

    pages_seen = len({r["page"] for r in rows if r.get("rect") != [0, 0, 0, 0]})
    passes = sum(1 for r in rows if r["verdict"] == "PASS")
    fails = len(rows) - passes

    if args.json:
        print(json.dumps(rows, ensure_ascii=False, indent=2))
    else:
        dist = " ".join(f"{p}={counts.get(p, 0)}" for p in ALL_PAGES)
        print(f"ui-center: registry boxes={len(REGISTRY)} pages={len(ALL_PAGES)} ({dist})")
        print(f"ui-center: pages={pages_seen} boxes={len(rows)} pass={passes} fail={fails}")
        for r in rows:
            print_row(r)
        if fails:
            print("ui-center: FAIL (exit 1)")
        else:
            print("ui-center: PASS (exit 0)")

    return 1 if fails else 0


if __name__ == "__main__":
    raise SystemExit(main())
