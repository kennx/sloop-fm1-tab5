#!/usr/bin/env bash
# song.sh — SONG 编排编辑器注入（5D-3 Task 3 起两模式）：LOCAL 段落卡 STORE/LOAD/JUMP/ERASE、
# 编排编辑（SELECT/◀/▶/X/section/BARS/TIMES/LOOP/ADD + 钳位）、折叠/展开与 READ/SEND、
# 走带守卫、chain、SONG 模式/REC、SONG↔SEQ/SEQ↔SONG 池往返；COMPANION 用 FM-1 真值覆盖
# `SYNC SONG` == `FM1 BKGET 1` 的 48..83、编辑→SEND（48..83 等于编辑、其余字节逐字节不变）、
# READ 还原、播放中 SEND 的 rc 3 与缓冲保留、chain/SONG 模式/SONG REC 往返。
# 用法: bash scripts/inject/song.sh [PORT]   （PORT 缺省自动探测 ttyACM*；需接 FM-1）
#
# 断言与截屏都在 scripts/inject/inject.py 的 run_song 里；本脚本只是入口。
# 本场景**破坏性**：临时占用入口为空的一个 section 槽与歌曲顺序；⓪ 捕获入口编排，
# 收尾（含异常）恢复入口编排——不写默认 A4/B4/C4/D4。可重复运行。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/inject-song-<时间戳>.log + PNG。
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario song --port "$PORT"
