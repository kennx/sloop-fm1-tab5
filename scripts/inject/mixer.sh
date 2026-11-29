#!/usr/bin/env bash
# mixer.sh — MIXER 注入（5B-2，取代退役的 TRACKS 场景）：`UI MEM` 池水位（est 10,240）、
#   四轨推子顶/中/底与边距钳位（`TAP` + `UI MIXER LEVEL` 直读 + `ENG SNAP trk`）、MUTE/SOLO
#   翻转（`TAP`，console 无 MUTE/SOLO 命令）、标题行选轨留页、EDIT/ENTER 进 SOUND（已选中轨的
#   EDIT 回 miss）、键盘 ←/→ 环绕与 ↑/↓ ±1 钳位、GLO/SEL 层键（Alt+1..4 / Alt+5..8 / Ctrl+1..4）、
#   `SEQ → MIXER` 过渡峰值与 `STEP ↔ MIXER` 往返（热身 2 组）、3 张截屏像素抽检
#   （场景逻辑 = inject.py 的 run_mixer）
# 用法: bash scripts/inject/mixer.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 改动面：四轨 level / mute / solo、选中轨（标题 TAP / Ctrl+1..4）、当前页；场景内 `STORE AUTO OFF`，
#   入口快照在归一**之前**拍，`try/finally` 还原并断言四轨回入口值、`LIVEHASH` 入口==出口。
#   不动步 / lane / bank / 用户预置，不写 flash。
# 断言与截屏都在 scripts/inject/inject.py 的 mixer 场景里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/inject-mixer-<时间戳>.log + PNG
#   （inject-mixer-<时间戳>-{default,muted,editing}.png 三张；muted 帧同时含轨 2 的 SOLO 强调色）。
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario mixer --port "$PORT"
