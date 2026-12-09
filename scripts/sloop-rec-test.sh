#!/usr/bin/env bash
# sloop-rec-test.sh — sloop_rec 采集环 / 分数步长 SRC host 单测（gcc；AGENTS.md §5.5）
#
# 编译 firmware/components/sloop_rec/src/{ring.c,src.c} 与 test/{ring_test.c,src_test.c}
# （纯 C，无 FreeRTOS/USB/IDF 依赖），运行并打印 PASS/FAIL；失败退出码非 0。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/sloop_rec"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_DIR="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}/sloop-rec-test"
RING_BIN="$BUILD_DIR/ring_test"
SRC_BIN="$BUILD_DIR/src_test"
NAME_BIN="$BUILD_DIR/name_test"

mkdir -p "$BUILD_DIR"

read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    "$COMPONENT_DIR/test/ring_test.c" \
    "$COMPONENT_DIR/src/ring.c" \
    -o "$RING_BIN"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    "$COMPONENT_DIR/test/src_test.c" \
    "$COMPONENT_DIR/src/src.c" \
    -lm \
    -o "$SRC_BIN"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    "$COMPONENT_DIR/test/name_test.c" \
    "$COMPONENT_DIR/src/name.c" \
    -o "$NAME_BIN"

echo "== sloop_rec ring host test"
if "$RING_BIN"; then
    echo "SLOOP REC RING PASSED"
else
    echo "SLOOP REC RING FAILED"
    exit 1
fi
echo "== sloop_rec src host test"
if "$SRC_BIN"; then
    echo "SLOOP REC SRC PASSED"
else
    echo "SLOOP REC SRC FAILED"
    exit 1
fi
echo "== sloop_rec name host test"
if "$NAME_BIN"; then
    echo "SLOOP REC NAME PASSED"
else
    echo "SLOOP REC NAME FAILED"
    exit 1
fi
echo "SLOOP REC TEST PASSED"
