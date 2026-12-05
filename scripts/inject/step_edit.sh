#!/usr/bin/env bash
# step_edit.sh — 卷帘版步编辑（5D-1b Task 9b：旧 STEP 页 ②a–②g 的重写；两模式）：
#   ⓪ 前提：FM-1 link=ready proto=12；入口归一 LOCAL + 停走带；Tab5 入口快照（页 / 选中轨 / 步窗 / autosave / LIVEHASH）；
#      **写前步级捕获** `build/verify/fm1-orig-<时间戳>.txt`（FM1 STEPDUMP 0..3 四轨 64 步 + micro/fill/锁 + TRACKDUMP·
#      TRACKMIX ×4 + GET scope1×50 · scope0×71，逐条带时间戳）——第一条写之前落盘；`STORE AUTO OFF`；工作工程快照 `STORE PROJ SAVE 3`
#   ① 默认窗口加删（LOCAL）：键列 / 表头点选、♪ 4 点加（NOTE + 3×TIE）与点音符删、键盘 ←→↑↓ + ENTER 加删、`STEP n` 对话框
#      （真值 `ENG STEP` + `SEQ NOTES`；截屏 roll-add）
#   ② LEN 8 / 32：列数 / 横滚上限、末步的 ♪ 4 截断成 1、改 LEN 后 FIT、`UI SCROLL` 到晚步（截屏 roll-len8 / roll-len32）
#   ③ 深步态：TIE 长条 / 重音亮条 / 和弦的像素判据（roll-span）；SLIDE·NUDGE·FILL 经步对话框回显读数（stepdlg-slide）
#   ④ 播放头列（roll-play）
#   ⑤ Aa + a–g 按音名擦除光标步：⑤a LOCAL（`ENG STEP`，截屏 roll-erase）；⑤b COMPANION（`FM1 TRACKSTEP` / `FM1 DRUMSTEP`
#      直读 + 入队计数，截屏 roll-erase-fm1；T0 捕获带写不回内容 ⇒ SKIP + WARN）
#   ⑥ COMPANION 两模式：Now 即时下发 / Late 只进草稿（roll-store）⇒ SEND / `SYNC SIMRELOAD` 后 SEND 的重载确认
#      （SEND / DISCARD / CANCEL；reload-confirm、roll-reload）
#   ⑦ STEP_CHANGED 刷新：操作员待办（WAITING_OPERATOR，不计 PASS/FAIL）
#   ⑧ 收尾：FM-1 四轨步 + extras + 参数 / 电平 / 选中轨按捕获逐项核对；工程快照 `STORE PROJ LOAD 3`（LIVEHASH 入口==出口）
# 用法: bash scripts/inject/step_edit.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 破坏性、自归一：占用诊断工程槽 3 与 FM-1 T0 的步数据（写前捕获 + 收尾还原）。
# 硬规则（spec §5）：写 FM-1 前先捕获；脚本崩溃后先按 fm1-orig-<时间戳>.txt 还原再允许任何重跑。try/finally 对断言
#   未过 / InjectError / 截屏复位重跑都先还原 FM-1；截屏复位后 Tab5 入口快照作废（主循环重跑重拍）。LIVE op 只用 1（PLAY/STOP）。
# 断言与截屏都在 scripts/inject/inject.py 的 run_step_edit 里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/fm1-orig-<时间戳>.txt、inject-step_edit-<时间戳>.log + PNG
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario step_edit --port "$PORT"
