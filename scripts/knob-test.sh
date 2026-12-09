#!/usr/bin/env bash
# knob-test.sh — sloop_ui 旋钮纯函数 host 单测（gcc；AGENTS.md §5.5）
#
# 编译 firmware/components/sloop_ui/src/knob_math.c、page_layout.c（纯数据布局表）、
# test/knob_test.c 与纯头文件几何（无 LVGL/FreeRTOS），运行并打印 PASS/FAIL；任一路径失败
# 退出码非 0。依赖上游生成表 third_party/sloop-fm1/build/gen/felucca_tables.h（scripts/host-test.sh 生成）。
# -lm：page_recorder_layout.h 的 ZOOM 对数域拖动用 pow（与固件的 libm 同一实现）。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/sloop_ui"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_DIR="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}/knob-test"
BIN="$BUILD_DIR/knob_test"
VIEW_BIN="$BUILD_DIR/view_test"
TABLES_DIR="$REPO_ROOT/third_party/sloop-fm1/build/gen"

if [ ! -f "$TABLES_DIR/felucca_tables.h" ]; then
    echo "缺少 $TABLES_DIR/felucca_tables.h；先运行 scripts/host-test.sh（生成上游表头）" >&2
    exit 1
fi

mkdir -p "$BUILD_DIR"

read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    -I "$COMPONENT_DIR/src" \
    -I "$COMPONENT_DIR/include" \
    -I "$COMPONENT_DIR/../sloop_core/include" \
    -I "$COMPONENT_DIR/../sloop_state/include" \
    -I "$COMPONENT_DIR/test/stub" \
    -I "$TABLES_DIR" \
    "$COMPONENT_DIR/test/knob_test.c" \
    "$COMPONENT_DIR/src/knob_math.c" \
    "$COMPONENT_DIR/src/page_layout.c" \
    "$COMPONENT_DIR/src/dsyn_layout.c" \
    "$COMPONENT_DIR/src/fm6_alg_layout.c" \
    "$COMPONENT_DIR/src/page_fm6p_layout.c" \
    "$COMPONENT_DIR/src/song_editor.c" \
    -lm \
    -o "$BIN"

echo "== sloop_ui knob math host test"
if "$BIN"; then
    echo "KNOB TEST PASSED"
else
    echo "KNOB TEST FAILED"
    exit 1
fi

# SONG 读口的执行端分叉（LOCAL 存储 / COMPANION fm1_state）：view.c 以 HOST_TEST 编译，
# --gc-sections 丢掉与这几个 getter 无关的页读函数，替身只提供它们碰到的符号。
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra -DHOST_TEST -ffunction-sections -fdata-sections \
    -Wl,--gc-sections \
    -I "$COMPONENT_DIR/src" \
    -I "$COMPONENT_DIR/include" \
    -I "$COMPONENT_DIR/../sloop_core/include" \
    -I "$COMPONENT_DIR/../sloop_state/include" \
    -I "$COMPONENT_DIR/../fm1_state/include" \
    -I "$COMPONENT_DIR/../fm1_ctrl/include" \
    -I "$COMPONENT_DIR/../editor_proto/include" \
    -I "$COMPONENT_DIR/test/stub" \
    -I "$TABLES_DIR" \
    "$COMPONENT_DIR/test/view_test.c" \
    "$COMPONENT_DIR/src/view.c" \
    -o "$VIEW_BIN"

echo "== sloop_ui SONG view host test"
if "$VIEW_BIN"; then
    echo "VIEW TEST PASSED"
else
    echo "VIEW TEST FAILED"
    exit 1
fi
