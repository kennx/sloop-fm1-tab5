#!/usr/bin/env bash
# seq-notes-test.sh — sloop_ui 钢琴卷帘音符模型纯函数 host 单测（gcc；AGENTS.md §5.5）
#
# 编译 firmware/components/sloop_ui/src/seq_notes.c（步数组 ⇄ 音符表的纯函数；只用 view.h 的
# sloop_ui_step_t 形状，不依赖 LVGL/FreeRTOS）与 test/seq_notes_test.c，运行并打印 PASS/FAIL；
# 任一路径失败退出码非 0。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/sloop_ui"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_DIR="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}/seq-notes-test"
BIN="$BUILD_DIR/seq_notes_test"

mkdir -p "$BUILD_DIR"

read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    -I "$COMPONENT_DIR/src" \
    -I "$COMPONENT_DIR/include" \
    -I "$COMPONENT_DIR/../sloop_core/include" \
    -I "$COMPONENT_DIR/../sloop_state/include" \
    -I "$COMPONENT_DIR/../sloop_media/include" \
    -I "$COMPONENT_DIR/test/stub" \
    "$COMPONENT_DIR/test/seq_notes_test.c" \
    "$COMPONENT_DIR/src/seq_notes.c" \
    "$COMPONENT_DIR/src/pattern_model.c" \
    -o "$BIN"

echo "== sloop_ui seq notes host test"
if "$BIN"; then
    echo "SEQ NOTES TEST PASSED"
else
    echo "SEQ NOTES TEST FAILED"
    exit 1
fi
