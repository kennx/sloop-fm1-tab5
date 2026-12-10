#!/usr/bin/env bash
# device.sh — DEVICE 页注入（5B-3）：FM-1 链路状态只读页的投影对照 / 池 / TAP miss / 导航 / 像素
#   ① 自动判定链路条件（`FM1 STATUS link=ready|none`，两种条件各跑一遍）：`UI DEVICE`（精确大写
#      = 只读投影）逐字段 == `FM1 STATUS` / `FM1 INFO` / `FM1 EVENTS`（rx/tx 是保活计数器，只要求
#      落在投影前后两次读数之间）；已接 ⇒ info_valid=1、version 前缀 `FELUCCA SLOOP 2.`、proto=12、
#      watch_on=1；未接 ⇒ info_valid=0、`-` 行、协议字段全 0；升级行判据只与 need_upgrade 的协议项同源（不含版本前缀，5C 跟进）
#   ② `UI MEM page id=19 title=DEVICE est=3072 delta ≤ est build_ms ≤100`、Σest 103,424、
#      registered=15（5F 单页作用域；无 group=/GROUP 行）、`SEQ → DEVICE` 有序对池剩余 ≥4,096；
#      `UI seq ↔ UI device` 往返（热身 2 组后 10 次，|Δ| ≤128B、单次 ≤128B；判据对池历史敏感，见 DI-71/DI-72）
#   ③ TAP 色点 / 行文字 / 页面中部 / 右下 / 四角 ⇒ `TAP miss … page=19`，STATE/ENG 快照与投影
#      不变；`UI device` / `UI system` 同页重入不重建；`UI Device`（非精确大写）仍是切页；
#      菜单落页（`UI MENU` 选 DEVICE 行 + ENTER，即 `menu_go`）落在 DEVICE
#   ④ 截屏 + 像素锚点：色点（已接 = 强调色 / 未接 = 次级文本色）、行文字（未接的 `-` 行与真实文字同色，
#      按 C_TEXT 墨量带 2..64 px 判，同一帧的真实文字行 / 空行自证判别力）、升级行仅在需要时出现
#      （proto=12 / 未接 ⇒ 整页无 UI_ERROR 像素、TAB5 行之后为页面底色）
# 用法: bash scripts/inject/device.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 只读场景：不改工程、不动 autosave、不写 flash；入口快照（页 / 选中轨 / autosave）在 finally 还原，
#   runner 级 `LIVEHASH` 入口==出口。调色板入口归一为 MONO 由 runner 负责（R23）。
# 断言与截屏都在 scripts/inject/inject.py 的 device 场景里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/inject-device-<时间戳>.{log,png}
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario device --port "$PORT"
