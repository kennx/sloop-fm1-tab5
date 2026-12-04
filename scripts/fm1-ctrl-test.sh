#!/usr/bin/env bash
# fm1-ctrl-test.sh — fm1_ctrl 同步请求队列内核 host 单测（gcc；AGENTS.md §5.5）
#
# 编译 firmware/components/fm1_ctrl/src/{fm1_ctrl.c,fm1_ctrl_payload.c} 与 test/fm1_ctrl_test.c（纯 C，无
# FreeRTOS/USB/IDF 依赖；只依赖同样纯 C 的 editor_proto 的类型），运行并打印 PASS/FAIL；任一路径失败退出码非 0。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/fm1_ctrl"
PROTO_DIR="$REPO_ROOT/firmware/components/editor_proto"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_DIR="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}/fm1-ctrl-test"
BIN="$BUILD_DIR/fm1_ctrl_test"

mkdir -p "$BUILD_DIR"

read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    -I "$COMPONENT_DIR/include" \
    -I "$PROTO_DIR/include" \
    "$COMPONENT_DIR/test/fm1_ctrl_test.c" \
    "$COMPONENT_DIR/src/fm1_ctrl.c" \
    "$COMPONENT_DIR/src/fm1_ctrl_payload.c" \
    -o "$BIN"

echo "== fm1_ctrl queue host test"
if "$BIN"; then
    echo "FM1 CTRL TEST PASSED"
else
    echo "FM1 CTRL TEST FAILED"
    exit 1
fi
