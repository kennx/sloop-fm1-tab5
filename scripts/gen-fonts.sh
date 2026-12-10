#!/usr/bin/env bash
# gen-fonts.sh — 生成 JetBrains Mono 三档 LVGL 位图字体（5F-3；AGENTS.md §5.1）
#
# 唯一来源是随 Sloop Go 参考副本入库的 TTF（不复制第二份）：
#   third_party/sloop-fm1-go/fonts/JetBrainsMono.ttf（SHA256 固定，见 docs/dev/upstream-licenses.md）
# 输出 firmware/components/sloop_ui/src/fonts/jbmono_{14,20,28}.c（入库；构建不依赖 node）。
#
# 用法:
#   scripts/gen-fonts.sh           # 重新生成并覆盖入库文件
#   scripts/gen-fonts.sh --check   # 生成到临时目录，与入库文件逐字节 cmp；漂移 rc 1
#
# 生成期依赖 node/npx（`npx --yes lv_font_conv@1.5.3`，首次需要网络）；构建期不需要。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
TTF="$REPO_ROOT/third_party/sloop-fm1-go/fonts/JetBrainsMono.ttf"
OUT_DIR="$REPO_ROOT/firmware/components/sloop_ui/src/fonts"
TTF_SHA256="662a196d58f1183bf2d77428b6d5283fe3f45161ab021bea4036bc98e5cac016"
LV_FONT_CONV=(npx --yes lv_font_conv@1.5.3)
SIZES=(14 20 28)
RANGES=(-r 0x20-0x7E)
SYMBOLS=(--symbols '·…°±×→←↑↓▶■⋮●‹›▸▾–—')

die() { echo "错误: $*" >&2; exit 1; }

CHECK=0
for arg in "$@"; do
    case "$arg" in
        --check) CHECK=1 ;;
        -h|--help) sed -n '2,13p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) die "未知参数: $arg（用法: gen-fonts.sh [--check]）" ;;
    esac
done

command -v npx >/dev/null 2>&1 || die "未找到 npx（需要 node；首次生成还需网络下载 lv_font_conv@1.5.3）"
[ -f "$TTF" ] || die "缺少字体源文件: $TTF"
command -v sha256sum >/dev/null 2>&1 || die "未找到 sha256sum"

actual="$(sha256sum "$TTF" | awk '{print $1}')"
if [ "$actual" != "$TTF_SHA256" ]; then
    die "TTF SHA256 不符: 实际 $actual，期望 $TTF_SHA256（$TTF）"
fi

mkdir -p "$OUT_DIR"
# 临时目录与 OUT_DIR 同深（都在 src/ 下）：生成器把 argv 抄进输出头注释，
# 只有 --font 相对路径与 -o 文件名完全一致，--check 的逐字节 cmp 才有意义。
TMP_DIR="$(mktemp -d "$OUT_DIR/../.fontcheck.XXXXXX")"
cleanup() { rm -rf "$TMP_DIR"; }
trap cleanup EXIT

# 从 src/fonts 与 src/.fontcheck.XXXX 到仓库根都是 5 级（生成的 Opts 注释因此一致）。
FONT_REL="../../../../../third_party/sloop-fm1-go/fonts/JetBrainsMono.ttf"

for size in "${SIZES[@]}"; do
    name="jbmono_$size"
    (
        cd "$TMP_DIR"
        "${LV_FONT_CONV[@]}" \
            --font "$FONT_REL" \
            --size "$size" \
            --bpp 4 \
            --format lvgl \
            --lv-include lvgl.h \
            --lv-font-name "$name" \
            --lv-fallback lv_font_montserrat_16 \
            --no-compress \
            "${RANGES[@]}" \
            "${SYMBOLS[@]}" \
            -o "$name.c"
    ) || die "npx lv_font_conv@1.5.3 失败（首次运行需要网络；已固定版本 1.5.3）"
done

if (( CHECK )); then
    rc=0
    for size in "${SIZES[@]}"; do
        name="jbmono_$size"
        if [ ! -f "$OUT_DIR/$name.c" ]; then
            echo "MISSING $OUT_DIR/$name.c" >&2
            rc=1
        elif ! cmp -s "$TMP_DIR/$name.c" "$OUT_DIR/$name.c"; then
            echo "DRIFT   $OUT_DIR/$name.c（重新运行 scripts/gen-fonts.sh）" >&2
            rc=1
        else
            echo "OK      $name.c ($(wc -c <"$OUT_DIR/$name.c") B)"
        fi
    done
    if (( rc == 0 )); then
        echo "FONTS CHECK OK（3/3 与生成器逐字节一致）"
    else
        echo "FONTS CHECK FAILED" >&2
    fi
    exit "$rc"
fi

for size in "${SIZES[@]}"; do
    name="jbmono_$size"
    mv -f "$TMP_DIR/$name.c" "$OUT_DIR/$name.c"
    echo "生成 $OUT_DIR/$name.c ($(wc -c <"$OUT_DIR/$name.c") B)"
done
echo "FONTS GENERATED（jbmono_14/20/28）"
