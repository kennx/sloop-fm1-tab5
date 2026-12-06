#!/usr/bin/env bash
# live.sh — LIVE 页注入（5D-2 Task 6b；**需要 FM-1 已接**，否则入口即报错退出）
#   ⓪ 前提：FM-1 link=ready proto=12；停走带；模式归 LOCAL；STORE AUTO OFF；工作工程快照（诊断槽 3）+
#      **FM-1 写前捕获**（fm1-orig-<时间戳>.txt：四轨 STEPDUMP + TRACKDUMP/TRACKMIX/GET/LIVE，逐条带时间戳）
#   ① LOCAL 结构：UI live（id 21）/ 页 est 1,024 / SEQ 组 built=2 Σ est
#   ② LOCAL 工具条：PLAY/STOP、BPM tap、MST 标签（交还旋钮）+ 滑条、CPU N/A；混音卡 STU（46/48/45 推满→还原）、
#      DST（33）、鼓轨 REV/DLY（全局 26/32）、MUTE/SOLO、FILL 按住 / 下一小节、REV/ECHO THROW
#   ③ LOCAL 27 垫逐个按住/松开（ENG LIVE punch）、四组色相像素探针 + 按下实色（截屏 live-default / live-pressed）
#   ④ 释放路径：垫按住时 tab 离页 ⇒ up 已发；STU 按住时切 COMPANION ⇒ 在旧执行端还原
#   ⑤ COMPANION 工具条/混音卡：BPM/MST/CPU/MUTE/SOLO/FILL/THROW/27 垫（SYNC LIVE 字段）、离页释放
#   ⑥ COMPANION 原始 MIDI 录音：播放中 REC + KEY 音符 ⇒ STOP ⇒ FM1 TRACKSTEP 出现对应音高（写前捕获可保真才做，
#      否则 fail-closed SKIP + WARN）
#   ⑦ 收口：FM-1 按捕获逐项还原（sync_restore_fm1 + fm1_restore_synth）、LOCAL 工作工程 LOAD（LIVEHASH 逐位）、
#      模式/页/选中轨/autosave 回入口
# 用法: bash scripts/inject/live.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 硬规则（spec §5）：写 FM-1 前先捕获；脚本崩溃后先按 fm1-orig-<时间戳>.txt 还原再允许任何重跑。
# 断言与截屏都在 scripts/inject/inject.py 的 live 场景里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/fm1-orig-<时间戳>.txt、inject-live-<时间戳>.log +
#   inject-live-<时间戳>-{live-default,live-pressed}.png
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario live --port "$PORT"
