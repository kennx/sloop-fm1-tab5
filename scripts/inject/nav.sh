#!/usr/bin/env bash
# nav.sh — 导航回归注入（5F-1 起：顶部单条壳 + ⋮ 页菜单 + 单页作用域；阶段 4 路由重构最易静默破坏）
#   ① 壳内 TAP 一律 miss（标题区/播放键/⋮/主状态区）：壳不是页面 hit-test，壳与菜单只走
#      `UI CLICK`（物理 pointer 路径）/ `UI MENU` / `KEY`；STATE/ENG 快照逐字段不变
#   ② （并入对照组）Sequencer 页鼓格 TAP 编辑 lane（回显 `-> SEQ drum … CMD_DRUM_STEP_WRITE`、
#      `SEQ DSTEP` 原始位图只翻该位；工程快照包住）
#   ③ 同一 30ms 拍内 KEY tab + KEY PANIC → PANIC 撤销待切页，无回跳
#   ④ 同一 30ms 拍内 3 次 KEY tab → 只前进一页（ADR-006「一拍一页」；TAB 顺序 = 菜单页序）
#   ⑤ 单页作用域（spec §7.4）：跨页后源页 unbuilt、落地页 built=1、build_ms 在预算内；
#      同页重入不重建（delta/build_ms 不变）
#   ⑥ 手指/命令导航：⋮ 经 `UI CLICK 88 36` 开、菜单行点选落页（先关菜单再切页）、面板外点
#      只关菜单不改页、分隔带点不关闭、⋮ 再点关闭；`UI MENU OPEN/CLOSE/SEL/NEXT/PREV` 的
#      合法/越界/未开错误令牌；`UI TAB`/`UI SUB` 恒回 `UI ERR tab_removed`；同拍 tab 排队时
#      菜单落页胜出、待切页丢弃（R30）；`menu_go` 帮助器（OPEN→SEL→ENTER）另有独立断言
#   ⑦ TAB 按菜单页序走完 15 页回卷：SEQ→LIVE→PATTERNS→SONG→SOUND→MIXER→SAMPLE→DSYN→
#      FM6P→TOOLS→PROJECTS→PRESETS→SYSTEM→DEVICE→RECORDER→SEQ；ESC 回 SEQ；菜单打开时
#      TAB = 关菜单 + 轮转一页（异步切页用 STATE SNAP 轮询等落地）；
#      `UI MEM` registered=15 / Σest 99,840 / 无 GROUP 行
#   ⑧ 页往返不泄漏（R34）：SEQ↔MIXER ×10 的 UI MEM pool_free 首末差 ≤ 128B 且无逐次下降
#   ⑨ 壳/菜单像素：壳底、播放键 ▶→■（`KEY 0x4D` 触发走带）、⋮、标题文本区、主/次状态文本区、
#      菜单面板底色 + 分隔带 + 选中行强调色（旧组签/子签锚点已随机制删除）
#   ⑩ 单页作用域全矩阵（spec §7.4）：15×14 有序对 `UI <页名>`，每个落地页断言 built=1、
#      page=<页名>、pool_free ≥ 4,096、源页 unbuilt、构建日志峰值池剩余 ≥ 4,096；
#      记录最坏对；收尾 `lvgl_stack_free ≥ 2,048`
# 用法: bash scripts/inject/nav.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 断言与截屏都在 scripts/inject/inject.py 的 nav 场景里；本脚本只是入口。
# 同拍语义的注入方法（批写 + 拍相位锚点 + 批内 UI 自证）见 inject.py 的 run_nav 注释。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/inject-nav-<时间戳>.log + PNG。
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario nav --port "$PORT"
