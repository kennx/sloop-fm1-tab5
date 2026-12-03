#!/usr/bin/env bash
# fm1-sync-test.sh — fm1_sync 翻译与乐观更新 host 单测（纯 C，无 FreeRTOS/USB/IDF 依赖）
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/fm1_sync"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_DIR="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}/fm1-sync-test"
BIN="$BUILD_DIR/fm1_sync_test"

mkdir -p "$BUILD_DIR"
read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    -I "$COMPONENT_DIR/include" \
    -I "$COMPONENT_DIR/../sloop_state/include" \
    -I "$COMPONENT_DIR/../sloop_core/include" \
    -I "$COMPONENT_DIR/../sloop_state/test/stub" \
    -I "$COMPONENT_DIR/../fm1_ctrl/include" \
    -I "$COMPONENT_DIR/../fm1_state/include" \
    -I "$COMPONENT_DIR/../editor_proto/include" \
    "$COMPONENT_DIR/test/fm1_sync_test.c" \
    "$COMPONENT_DIR/src/fm1_sync.c" \
    -o "$BIN"

echo "== fm1_sync host test"
if "$BIN"; then
    echo "FM1 SYNC TEST PASSED"
else
    echo "FM1 SYNC TEST FAILED"
    exit 1
fi
