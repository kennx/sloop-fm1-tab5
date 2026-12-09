#!/usr/bin/env bash
# fm1-state-test.sh — fm1_state 设备快照纯函数 host 单测（gcc；AGENTS.md §5.5）
#
# 编译 firmware/components/fm1_state/src/fm1_state.c、fm1_song.c、fm1_smp.c、editor_proto 的 editor_proto.c 与
# test/fm1_state_test.c（纯 C，无 FreeRTOS/USB/IDF 依赖；帧按上游布局构造后走与固件相同的解析路径），
# 运行并打印 PASS/FAIL；任一路径失败退出码非 0。测试用 pthread 做一次「写入中取副本」的一致性压测。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/fm1_state"
UPSTREAM_SRC_DIR="$REPO_ROOT/third_party/sloop-fm1/firmware/src"
UPSTREAM_HAL_DIR="$REPO_ROOT/third_party/sloop-fm1/firmware/hal"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_DIR="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}/fm1-state-test"
BIN="$BUILD_DIR/fm1_state_test"

mkdir -p "$BUILD_DIR"

read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra -pthread \
    -I "$COMPONENT_DIR/include" \
    -I "$COMPONENT_DIR/../editor_proto/include" \
    -I "$COMPONENT_DIR/../fm1_ctrl/include" \
    -I "$COMPONENT_DIR/../sloop_core/include" \
    -I "$COMPONENT_DIR/../sloop_state/test/stub" \
    -I "$UPSTREAM_SRC_DIR" \
    -I "$UPSTREAM_HAL_DIR" \
    "$COMPONENT_DIR/test/fm1_state_test.c" \
    "$COMPONENT_DIR/src/fm1_state.c" \
    "$COMPONENT_DIR/src/fm1_song.c" \
    "$COMPONENT_DIR/src/fm1_smp.c" \
    "$COMPONENT_DIR/src/fm1_dsyn.c" \
    "$COMPONENT_DIR/src/fm1_fm6.c" \
    "$COMPONENT_DIR/test/fm6_pack_host.c" \
    "$COMPONENT_DIR/src/fm1_draft.c" \
    "$COMPONENT_DIR/../editor_proto/src/editor_proto.c" \
    -o "$BIN"

echo "== fm1_state snapshot host test"
if "$BIN"; then
    echo "FM1 STATE TEST PASSED"
else
    echo "FM1 STATE TEST FAILED"
    exit 1
fi
