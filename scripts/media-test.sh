#!/usr/bin/env bash
# media-test.sh — sloop_media WAV / resample / normalize / IMA / Chop / slot / SMF
#                 / 压限器 / 频谱 / WAV 头 host 门禁（gcc；AGENTS.md §5.5）
#
# 先用 scripts/gen_media_fixtures.py（sampleio.py 为 oracle）生成 fixture 与期望字节，
# 再编译 firmware/components/sloop_media/src/{wav,resample,adpcm,chop,slot,smf,dyn,spec,wav_write}.c
# 与 test/media_test.c（纯 C，无 IDF/FreeRTOS/LVGL），运行并打印 PASS/FAIL；任一路径失败退出码非 0。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
COMPONENT_DIR="$REPO_ROOT/firmware/components/sloop_media"
PROJECT_DIR="${SLOOP_TAB5_PROJECT:-$REPO_ROOT/firmware}"
BUILD_ROOT="${SLOOP_TAB5_BUILD:-$PROJECT_DIR/build}"
FIXTURE_DIR="$BUILD_ROOT/verify/media-fixtures"
BUILD_DIR="$BUILD_ROOT/media-test"
BIN="$BUILD_DIR/media_test"

python3 "$SCRIPT_DIR/gen_media_fixtures.py" --out "$FIXTURE_DIR"

PATTERN_DIR="$REPO_ROOT/firmware/components/sloop_patterns"

mkdir -p "$BUILD_DIR"
read -r -a CC_CMD <<< "${CC:-gcc}"
"${CC_CMD[@]}" -std=c11 -O2 -Wall -Wextra \
    -I "$COMPONENT_DIR/include" \
    -I "$PATTERN_DIR/include" \
    -I "$PATTERN_DIR/src" \
    "$COMPONENT_DIR/test/media_test.c" \
    "$COMPONENT_DIR/src/wav.c" \
    "$COMPONENT_DIR/src/resample.c" \
    "$COMPONENT_DIR/src/adpcm.c" \
    "$COMPONENT_DIR/src/chop.c" \
    "$COMPONENT_DIR/src/slot.c" \
    "$COMPONENT_DIR/src/smf.c" \
    "$COMPONENT_DIR/src/dyn.c" \
    "$COMPONENT_DIR/src/spec.c" \
    "$COMPONENT_DIR/src/wav_write.c" \
    "$PATTERN_DIR/src/pattern_name.c" \
    "$PATTERN_DIR/src/pattern_seed.c" \
    -lm -o "$BIN"

echo "== sloop_media host test"
if "$BIN" "$FIXTURE_DIR"; then
    echo "MEDIA TEST PASSED"
else
    echo "MEDIA TEST FAILED"
    exit 1
fi
