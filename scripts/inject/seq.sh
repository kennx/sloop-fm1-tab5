#!/usr/bin/env bash
# seq.sh — Sequencer 页注入（5D-1a Task 5，page_seq.c；**需要 FM-1 已接**，否则入口即报错退出）
#   ⓪ 前提：FM-1 link=ready proto=12；入口归一 LOCAL + 停走带；Tab5 入口快照（页 / 选中轨 / autosave / LIVEHASH）；
#      **写前步级捕获** `build/verify/fm1-orig-<时间戳>.txt`（FM1 STEPDUMP 0..3 四轨 64 步 + micro/fill/锁 + TRACKDUMP·
#      TRACKMIX ×4 + GET scope1×50 · scope0×71，逐条带时间戳）——第一条写之前落盘；`STORE AUTO OFF`；本地选中轨归 0 后重拍基线
#   ① 页结构与池：`UI MEM page id=20 title=SEQ est=1536`、delta ≤ est、build_ms ≤100；SYNTH→SEQ 与 SEQ→FILE（最紧）
#      的构建日志 `池剩余 ≥ 4,096`；热身后 SEQ↔PRESETS 10 次往返 pool_free 首末差 ≤128B
#   ⓪b 卷帘渲染（5D-1b Task 4；合成轨 0，LOCAL；工作工程快照 `STORE PROJ SAVE 3` 从本段开括号）：`SEQ APPLY STEPWRITE` 种子 ⇒
#      `SEQ NOTES` ⇒ TAP FIT（行高 / 滚量）⇒ **选择态**下音符 / 把手区 / 空格的 TAP 回显（6a 起非选择态的点按会写步）、键列 / 表头 ⇒
#      `roll` / `roll-play` 截屏 + 像素探针 ⇒ `UI SCROLL` 往返
#   ⑧ LOCAL 卷帘点按 / 工具条 / 键盘（5D-1b Task 6a；合成轨 0；真值 `ENG STEP` NOTE+TIE 与 `SEQ NOTES`，页内态读 `UI ROLL`）：
#      清轨 → 离开 SEQ 组 → 回来 `SEQ NOTES n=0` ⇒ FIT ⇒ 工具态归一 ⇒ ♪ / Q / TIE 循环 ⇒ 点空格加 4 步音（`roll-tap` 截屏：音符条 / TIE 线 /
#      光标描边 / 工具条按钮）⇒ 点音符删整音、♪ 跟着音长走 ⇒ ↑/↓ 音高光标 + ENTER 加删 + 127↔0 环绕带出视口 ⇒ R−/R+ 换行高（居中、
#      钳位、命中跟随）⇒ SEL 选择态 / 选中描边（`roll-sel`）/ DEL ⇒ `UI CLICK` 加删、拖动与长按不算点击 ⇒ 第 5 个音高 `MAX 4`
#      （`roll-max4`）
#   ⑧h LOCAL 卷帘拖动（5D-1b Task 6b）：拖右缘时值 / 拖音身移动 / 拖左缘起点（`ENG STEP` + `SEQ NOTES`）、`UI DRAG … latch` 的
#      预览截屏 `roll-drag`、长按框选截屏 `roll-marquee` + DEL、LOCAL/COMPANION 轨 B 同坐标种子 +
#      保持按下群移后经 Ctrl+2 换轨再 UI UP 的可鉴别释放守卫、
#      Q 的施加、±12（有选择 / 无选择）、空格拖动 = 容器横滚
#   ② LOCAL 鼓格（真值 `SEQ DSTEP`）：表头 / lane 名 / 键盘 ←→↑↓ 环绕、点格、拖画（`UI DRAG … hold=450`）、力度四档、
#      ENTER；LEN 64 横滚后 x=96 的表头与格命中同一列 ⇒ FIT；CLEAR 两段式；截屏 seq default / drum-grid
#   ③ COMPANION 鼓轨（真值 `FM1 DRUMSTEP` / `FM1 STEPDUMP` + `SYNC STEPS`）：同一套手势 ⇒ `SYNC STATS enqueued` +N、
#      coalesced +0；micro / fill 经 `SEQ APPLY` 立即下发；PLAY/STOP ⇒ `SYNC LIVE playing` 跟随（LIVE op 1）
#   ④ Store：点格只进草稿（不入队、FM-1 不变、`SYNC DRAFT` = 新值）⇒ SEND ⇒ 正好 64 条 ⇒ FM-1 == 草稿；
#      Store→Live 对话框：模态（触摸 + 键盘：SEL 1 / 空格 / Sym+enter 被吞）、CANCEL（触摸 + 键盘）、DISCARD、SEND ALL
#   ⑤ 拒绝：`SEQ APPLY STEPEDIT … SPAN`（执行端未映射）⇒ applied=0、不入队、Sound 提示行 `NOT AVAILABLE IN COMPANION`
#   ⑨ COMPANION 卷帘（FM-1 选合成轨 0；真值 `FM1 TRACKSTEP` + `SYNC STEPS`）：Now 下同一串手势、±12、Store 只进草稿 ⇒ SEND ⇒
#      设备 == 草稿、载荷池被占满（`SYNC HOLD` + 256 条别轨步写）时手势整组被拒（`roll-rejected`）⇒ FLUSH；T0 按捕获还原
#   ⑩ 步编辑对话框（5D-1b Task 8；Sloop Go 的 StepEditor / DrumStepEditor）：⑩a LOCAL 合成轨 0——第二行 `STEP n` 打开光标步 ⇒
#      LENGTH / ACCENT·SLIDE / 屏上钢琴 C3..B4 / NUDGE·FILL / `+ LOCK` ⇒ 锁选择器（截屏 `stepdlg-lockpick`）⇒ 加锁·删锁 ⇒
#      REST·TIE ⇒ 截屏 `stepdlg-synth` + 像素探针 ⇒ 键盘 ←/→ / 空格被吞 / esc ⇒ 实体琴键 = 切换音高（不发 NOTE_ON）⇒ 鼓轨的
#      鼓步对话框 ON·LVL·RAT（`SEQ DSTEP`，截屏 `stepdlg-drum`）；⑩b COMPANION（FM-1 选 T0）——CLEAR 后同一串编辑即时下发
#      （`FM1 TRACKSTEP` / `SYNC MICRO`·`FILL`·`LOCKS`）、console 预置锁表到 24 条 ⇒ `LOCK TABLE FULL`、鼓步对话框
#      （`FM1 DRUMSTEP`），收尾 T0 步 + micro / fill / 锁按写前捕获还原
#   ⑪ pattern 工具并入第二行（5D-2 Task 5；TRANSPORT 的 ROT / LEN x2·÷2 / UNDO / REDO）：COMPANION（FM-1 T0——清轨 +
#      三音种子 ⇒ ROT（`FM1 TRACKSTEP` 直读）、LEN ×2/÷2（`SYNC LIVE` 轨 LEN）、UNDO/REDO 往返 == 写前 / 转后；收尾按
#      捕获还原）+ LOCAL（合成轨 0：`ENG STEP` + `ENG SNAP` len；鼓轨 ROT = `SEQ DSTEP`）+ 第二行两轨型截屏 / 像素探针
#   ⑥ 截屏：seq default / drum-grid / store-draft / dialog / sound-rejected + 像素探针
#   ⑦ 还原：FM-1 鼓轨经执行端 `fm1_restore_steps` 逐项核对（四轨 STEPDUMP + 参数 / 电平 / mute·solo / 选中轨）、Now/Late 回 Now；
#      本地鼓轨（64 步 + LEN）经入口工程快照 `STORE PROJ LOAD 3` 还原（LIVEHASH 逐位 == 快照、鼓步 == 入口）；选中轨 / 页 /
#      autosave 回入口；runner 级 LIVEHASH 入口==出口
# 用法: bash scripts/inject/seq.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 硬规则（spec §5）：写 FM-1 前先捕获；脚本崩溃后先按 fm1-orig-<时间戳>.txt 还原再允许任何重跑。try/finally 对断言
#   未过 / InjectError / 截屏复位重跑都先还原 FM-1；截屏复位后 Tab5 入口快照作废（主循环重跑重拍）。LIVE op 只用 1（PLAY/STOP）。
# 断言与截屏都在 scripts/inject/inject.py 的 run_seq 里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/fm1-orig-<时间戳>.txt、inject-seq-<时间戳>.log + PNG
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario seq --port "$PORT"
