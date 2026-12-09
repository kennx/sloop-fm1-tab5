#!/usr/bin/env bash
# patterns.sh — MIDI pattern 库注入（5E-5 Task 25；**需要 FM-1 已接**——⑥ 的 COMPANION 段会经执行端写 FM-1 的 T0）
#   ⓪ 前提：FM-1 link=ready proto=12；入口归一 LOCAL + 停走带；Tab5 入口快照（页 / 选中轨 / autosave / LIVEHASH）；
#      **写前步级捕获** `build/verify/fm1-orig-<时间戳>.txt`（fm1_capture(steps=True)：四轨 64 步 + micro/fill/锁 +
#      TRACKDUMP·TRACKMIX ×4 + GET scope1×50 · scope0×71，逐条带时间戳）——第一条写之前落盘；`STORE AUTO OFF`；
#      工作工程快照 `STORE PROJ SAVE 3`
#   ① 种子幂等：`FS LS /midi` 有 `.seeded` 标记、8 首种子各一次；`PAT LIST piano|drum` 各 4 首 `bad=0`；重列不变
#   ② 列表 / 改名 / 删除：`PAT SAVE` 副本 ⇒ 列表首项 ⇒ `PAT RENAME` 新名在 / 旧名消失 ⇒ `PAT DELETE` 回 4 首
#   ③ 载入钢琴：LEN 64 + 清轨 ⇒ `PAT LOAD piano <FUNK BASS>` ⇒ `SEQ NOTES` 四段平铺（32 条）、`ENG STEP` NOTE/TIE、
#      `dropped=0`；LEN 16 ⇒ 64 步 PAD ⇒ LEN 撑到 64、音符表 = clip
#   ④ 载入鼓：`PAT LOAD drum <JUNGLE>` ⇒ `SEQ DSTEP` 的 on/lvl/rat；lvl 不变且 rat=x3 的 lane 保留 rat；
#      再以四档 lvl（45/70/127/100 的逆映射）存 / 清 / 载回，lvl 档 1/2/3/0 往返
#   ⑤ 坏文件：`FS PUT` 非 SMF 到 `/midi/piano/bad.mid` ⇒ `PAT LIST` 跳过（`bad=1`、总数不变）、其它文件仍可载入；
#      `FS RM` 后 `bad=0`
#   ⑥ COMPANION：FM-1 T0 选轨 ⇒ `PAT LOAD piano` 经 `CMD_STEP_WRITE` 下发（`SYNC STATS enqueued` 增加）、
#      `FM1 TRACKSTEP` 与 clip 一致 ⇒ 按写前捕获还原 T0（必要时写回 LEN）、选中轨回入口
#   ⑦ 收尾：测试 pattern / 坏文件删除；`STORE PROJ LOAD 3` 回入口工程（LIVEHASH 入口==出口）；autosave 回入口
# 用法: bash scripts/inject/patterns.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 硬规则（spec §5）：写 FM-1 前先捕获；脚本崩溃后先按 fm1-orig-<时间戳>.txt 还原再允许任何重跑。
# 断言与截屏都在 scripts/inject/inject.py 的 run_patterns 里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/fm1-orig-<时间戳>.txt、inject-patterns-<时间戳>.log
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario patterns --port "$PORT"
