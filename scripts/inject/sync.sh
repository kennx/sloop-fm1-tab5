#!/usr/bin/env bash
# sync.sh — 双模式 / 编辑下发注入（5C-3 Task 4，ADR-014；需要 FM-1 已接到 USB-A 口，否则入口即报错退出）
#   ⓪ 前提（只读）：FM-1 link=ready proto=12；入口归一 LOCAL + 停走带；Tab5 入口快照（页 / 选中轨 / autosave /
#      ENG SNAP / LIVEHASH）；**写前捕获** `build/verify/fm1-orig-<时间戳>.txt`（FM1 INFO / TRACKDUMP ×4 / TRACKMIX ×4 /
#      GET 1 0..49 / GET 0 0..70，逐条带时间戳）——第一条写之前落盘；`STORE AUTO OFF`；本地选中轨归 0
#   ① `SYNC MODE companion` ⇒ ENG OUT muted=1、本地 ENG SNAP 冻结且 playing=0；`SYNC MODE local` ⇒ muted=0、
#      ENG SNAP / LIVEHASH == 入口；Device 页 LOCAL 截屏（按钮 / MODE 行 / `FM-1 CONNECTED - SWITCH?`）
#   ② 下发全部经 companion 执行端（不发 FM1 SET / SYNC ENQUE）：Mixer 标题 TAP 选轨、`PARAM GLOBAL 0` BPM、Sound 槽
#      拖动 ATK、`PARAM BATCH`、Mixer MUTE / SOLO、鼓轨推子 → G_DRLVL——每项 FM1 GET / TRACKMIX / SYNC LIVE 读回；
#      SYNC STATS enqueued/acked 前进、0 超时 0 丢弃；Tab5 ENG SNAP 不变
#   ③ 乐观更新：`SYNC HOLD on` 扣住队列 ⇒ 拖动后 SYNC SNAP 立即显示新值而 FM1 GET 仍旧值 ⇒ HOLD off ⇒ 到达
#   ④ 选择器换引擎 / 预置 ⇒ FM1 EVENTS reload 递增、SYNC SNAP 跟随（RELOAD push + loads）
#   ⑤ 合并：HOLD 下 5 条同参数编辑（`PARAM GLOBAL 1` G_SWING——fm1_ctrl 只对瞬时 SET 合并，TRACK_PARAM 保序）⇒ coalesced ≥ 1、队列只剩合并后一条、FM-1 终值 == 最后一次编辑
#   ⑥ 拒绝：TOOLS 页 INIT SOUND 两段式确认后的执行（CMD_TOOLS，联动下无执行端映射；5D-1b 旧 STEP 页
#      退役后接替原「STEP 格 TAP」不变量）⇒ Tab5 ENG SNAP / LIVEHASH 不变、不入队、FM-1 四轨不变；
#      Sound 页提示行 `NOT AVAILABLE IN COMPANION`（UI_ERROR = edit_rejected）
#   ⑦ **[操作员]** FM-1 拧旋钮 ⇒ FM1 EVENTS changed ≥ 1 + SYNC SNAP PUSH last 与 FM1 GET 一致（轮询 60s）；拔线 ⇒
#      SYNC SNAP stale=1、模式保持、队列清空（dropped_on_disconnect 计入被扣住的待发项）、Device 页
#      `FM-1 NOT CONNECTED`（UI_ERROR）、断线期间编辑被拒（轮询 60s）；重插 ⇒ valid=1 重载、新编辑到达（轮询 120s）。
#      无操作员时每段打印 `[操作员待办]`（stdout 醒目框 + transcript 注记），**不计入 PASS/FAIL**，末行单列 pending 数
#   ⑩ 联动映射（5D-1b Task 5，ADR-014 A.9；跑在 ⑥ 之后、⑦ 之前）：`SEQ APPLY` 经执行端发出 section / chain / SONG 模式 /
#      REC / SONG REC / undo·redo / TRANSPOSE ±12——SECTION ERASE 被拒不入队、CHAIN BEGIN 与**设备无链时**的 CANCEL /
#      COMMIT n=0 本地态不入队（有链时 CANCEL / COMMIT n=0 = 一条 LIVE op 9 [9, 0] 停链：只在设备有链时发，本机无链 ⇒
#      不发、记待办）；SONG 模式 / SONG REC 各开 → 关并读回；REC 只断言线上事实、op 4 回执的 flags2 记进 transcript、
#      armed 位待操作员对照；±12 前后 `FM1 STEPDUMP 1` 逐项一致；`SYNC SIMRELOAD 1` + Store 草稿 ⇒ TAP SEND 出重载确认
#      对话框（CANCEL 留草稿、SEND 确认 ⇒ 64 条）；SEND ALL（两轨草稿 → Store 切 Live 的对话框 → SEND ALL ⇒ 正好 128 条、
#      `FM1 TRACKSTEP` 直读 == 草稿）。**section LOAD / STORE 不在无人值守下做**（控制器裁决：会改写 FM-1 工作图案与
#      undo 栈；真机确认待操作员在场）⇒ 记 WARN「SKIP」；全程 `SYNC STATS` 无超时无丢弃，走带 / 选中轨 / 模式回入口
#   ⑧ 截屏（COMPANION）：Device 页（MODE 行强调色、按钮文案变为 LOCAL、无 SWITCH? 提示）+ Sound 页（BPM 槽 = FM-1 值）
#   ⑨ 还原：引擎/预置/kit 经选择器、参数经 PARAM RAW、电平 / mute / solo / 选中轨经 Mixer / PARAM GLOBAL（全部经执行端）
#      ⇒ SYNC LOAD 后对捕获逐项核对（4×TRACKDUMP 71 参数 + TRACKMIX×4 + LIVE + GET scope1×50 + GET scope0×71）；
#      SYNC MODE local ⇒ ENG SNAP / LIVEHASH == 入口、本地选中轨 / 页 / autosave 回入口
# 用法: bash scripts/inject/sync.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 硬规则（spec §5）：写 FM-1 前先捕获；脚本崩溃后先按 fm1-orig-<时间戳>.txt 还原再允许任何重跑。try/finally 对断言
#   未过 / InjectError / 截屏复位重跑都先还原 FM-1；截屏复位后 Tab5 入口快照作废（主循环重跑重拍）。
# 断言与截屏都在 scripts/inject/inject.py 的 sync 场景里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/fm1-orig-<时间戳>.txt、inject-sync-<时间戳>.log
#   （inject-sync-<时间戳>-{device-local,device-companion,sound-companion,sound-rejected[,device-stale]}.png）
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario sync --port "$PORT"
