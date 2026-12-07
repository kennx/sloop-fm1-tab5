#!/usr/bin/env bash
# usb-fm1-test.sh — usb_fm1 的两套 host 单测（gcc；AGENTS.md §5.5）
#
# 1) midi_stream：USB-MIDI 事件包 ⇄ SysEx 帧（test/midi_stream_test.c；事件包约定取自上游 firmware/src/usb.c）。
# 2) fm1_session（5D-0 Task 2）：src/fm1_session.c 原样编译——ESP-IDF / FreeRTOS 头由 test/stub/ 顶替，传输由
#    test/fm1_session_test.c 的假 usb_fm1_send_frame 顶替；覆盖步 / 锁 / 微调 / 填充 / 通用 LIVE / 备份请求的帧构造与
#    回显核对，外加既有请求的帧形状回归。
# 两个二进制各自运行并打印 PASS/FAIL；任一路径失败退出码非 0。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/usb_fm1"
PROTO_DIR="$REPO_ROOT/firmware/components/editor_proto"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_DIR="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}/usb-fm1-test"

mkdir -p "$BUILD_DIR"

read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    -I "$COMPONENT_DIR/src" \
    -I "$PROTO_DIR/include" \
    "$COMPONENT_DIR/test/midi_stream_test.c" \
    "$COMPONENT_DIR/src/midi_stream.c" \
    -o "$BUILD_DIR/midi_stream_test"

# -Wno-unused-parameter 同 ESP-IDF 的默认编译选项（on_frame / on_link 的 user 形参是回调签名带来的）
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter \
    -I "$COMPONENT_DIR/include" \
    -I "$COMPONENT_DIR/test/stub" \
    -I "$PROTO_DIR/include" \
    "$COMPONENT_DIR/test/fm1_session_test.c" \
    "$COMPONENT_DIR/src/fm1_session.c" \
    "$PROTO_DIR/src/editor_proto.c" \
    -o "$BUILD_DIR/fm1_session_test"

rc=0
if "$BUILD_DIR/midi_stream_test"; then
    echo "USB FM1 TEST PASSED"
else
    echo "USB FM1 TEST FAILED"
    rc=1
fi

echo "== fm1_session host test"
if "$BUILD_DIR/fm1_session_test"; then
    echo "FM1 SESSION TEST PASSED"
else
    echo "FM1 SESSION TEST FAILED"
    rc=1
fi
exit "$rc"
