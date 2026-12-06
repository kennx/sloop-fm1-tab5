# 5D-1b 证据（2026-12-05）：钢琴卷帘（Task 6a + 6b）

分支 `feat/phase5d1b`。Tab5 `/dev/ttyACM0`，FM-1 已接。**视觉结论：未目检**——实现会话没有读图能力，
下列 PNG 只有像素探针（脚本断言）与一次 PIL 的像素范围扫描，按 AGENTS.md §5.4 仍欠一次人工目检。

## 卷帘截屏（Task 6 评审 Important 5：待用户目检）

来源：`bash scripts/inject/seq.sh` 最终一轮（同一 boot 的第二次运行，`inject-seq-20261205-185129.log`，
862 PASS / 0 FAIL；同 boot 第一次 857 PASS / 0 FAIL）。SHA256 见 `SHA256SUMS`。

| 文件 | 应看到 | 目检要点 |
|---|---|---|
| `inject-seq-20261205-185129-roll.png` | 空轨卷帘：键列（黑键行更深、C 行音名）、步号表头、4 步粗线 | 无花屏 / 错位；键列与表头不随内容滚走 |
| `…-roll-tap.png` | 4 步长音 + TIE 线 + 键盘光标描边 + 第二行工具条（LEN 4 / Q / TIE 开） | 音符条轨色、TIE 线比轨色深、提示区 `STEP 3 C4 ADD` |
| `…-roll-sel.png` | 选择态：选中的音 2px 白描边、SEL 强调色、DEL 可用 | 描边在音身内侧；未选中的音无描边 |
| `…-roll-drag.png` | `UI DRAG … latch` 的移动预览：音符画在落点 (16,60) 且偏暗，原位 (14,62) 空 | 落点是轨色的 80% 亮度；原位是行底；没有残影 |
| `…-roll-marquee.png` | 长按空格拖出的框选矩形：强调色 15% 底 + 2px 描边，碰到的音带选中描边 | 矩形两角 = 按下点与手指；描边连续 |
| `…-roll-rejected.png` | 载荷池被占满时拖动被拒：第二行右侧 `STEP EDIT: NOT SENT`（UI_ERROR） | 步数据没变（音符仍在原位） |

## 命令

```
bash scripts/build.sh && bash scripts/build.sh      # 第二遍 0 警告
bash scripts/knob-test.sh && bash scripts/seq-notes-test.sh
bash scripts/flash.sh
bash scripts/inject/seq.sh && bash scripts/inject/seq.sh   # 同一 boot 连跑两次，均须 exit 0
```

## 整步写命令（Task 2）：设备核对 transcript

`task-2-stepwrite-device-transcript.txt`（SHA256 见 `SHA256SUMS`）是 Task 2 的 LOCAL 设备核对——2026-12-06（Task 9a 清单 20）从
`.superpowers/sdd/2026-12-05-5d1b-piano-roll-step-dialog/task-2-report.md` §3 原样晋升（该目录不入库；当时的原始串口日志落在
`/tmp`、未留存，这里保留的是报告里逐字节粘贴的回显摘录，省略项见文件首段）。内容：`ENG STEP 1 5` 休止空步 → 放 micro / fill
探针 → `SEQ APPLY STEPWRITE 1 5 1 60 0 0 0 0 0 96` ⇒ 读回 `n=1 note=60 … vel=96 time=0`、micro=-5 / fill=2 保留；`SYNC STATS`
整行前后逐字节相同（LOCAL 下没有请求入队）；解析层拒绝 5 例（鼓轨 / 步号越界 / n=5 / time=3 / 音高 128）；还原后 11 字段与
写前存值相等，`STEPWRITE DEVICE CHECK: PASS`。固件 `c053bc1` 与最终 HEAD `e7dab6c` 各烧一次、结果相同。**2026-12-06 起的差别**：
整批校验由 `sloop_step_batch_valid` 共用（LOCAL 也拒 note / vel > 127），console 的 flags 只收 0..3（见 `docs/dev/reference/verification-gates.md`
的整步写行）。

## Task 9a：评审延迟小项的设备复验（2026-12-06）

固件 `b09a690..048ad00`（功能提交至 `c2bf9fc`，其后只有注释与用例；设备所烧 = `048ad00`）+ 脚本（`inject.py` 的
Task 9a 改动，随本目录同批提交）。Tab5 `/dev/ttyACM0`，FM-1 已接；每条场景前硬复位（`esptool … flash_id` + 35 s）。SHA256 见 `SHA256SUMS`。

| 文件 | 内容 | 结果 |
|---|---|---|
| `task-9a-host-summary.txt` | `state` / `fm1-sync` / `fm1-state` / `fm1-ctrl` / `knob` / `seq-notes` 六套 host 单测 | 全部 rc 0（state 65/65、fm1-sync 42/42） |
| `task-9a-build-1.log` | 全部固件改动后的构建 | exit 0，0 警告 |
| `task-9a-build-2.log` / `task-9a-build-3.log` | 最终树（含 `console.c` 文件头注释）再构建两遍 | 均 exit 0，0 警告 |
| `task-9a-synth.log` + `-stdout.txt` | `bash scripts/inject/synth.sh`：①b 新增 PANIC 用例（del 按着时 PANIC，再按 backspace ⇒ `oct=1`） | **960 PASS / 0 FAIL / 0 WARN**，rc 0，`LIVEHASH` 入口==出口 |
| `task-9a-seq-run1-flake.log` + `-stdout.txt` | `seq.sh` 首轮：⑨c 释放池之后一次 `FM1 STEPDUMP 0` 请求超时（`FM1 STEPDUMP ERR timeout`，DI-96 ②）⇒ 场景中断；**⑦ 收口新增的场景级窗口如实记到 `timed_out +1`**；收口还原全部通过 | 855 PASS / 2 FAIL，rc 1（失败证据，按 §5.4 晋升） |
| `task-9a-seq.log` + `-stdout.txt` | 硬复位后重跑：⑨a2 零位移拷贝拖（前后 `FM1 STEPDUMP 0` 逐项一致）、⓪ 计数基线 + ⑦ 场景级窗口（`timed_out +0`、`dropped +256 − ⑨c FLUSH 256 = 0`）、⑩a 滚动锁改用 `UI DRAG` 竖拖（`sy 1015 → 959`、sx 不变、不写步） | **1119 PASS / 0 FAIL / 0 WARN**，rc 0，`LIVEHASH D30D28C6 == D30D28C6` |

本轮 `seq.sh` 产生的 PNG（`roll-*` / `stepdlg-*` / `drum-grid` 等）与 Task 8 的同名截图是同一画面（本轮没有渲染改动），未重复入库；
**视觉结论仍为未目检**（无读图能力）。

## 键盘八度移转（Task 7，DI-53）

来源：`bash scripts/inject/synth.sh` 的 ①b 段，最终一轮 `task-7-synth-octave.log`（原始串口回显，
**938 PASS / 0 FAIL**、rc 0、`LIVEHASH 入口 B2ECDF17 == 出口 B2ECDF17`；stdout 见
`task-7-synth-octave-stdout.txt`）。固件 `0714f6a` + `acf0db6`（设备所烧即此二者之和），脚本 = `a21084b` +
`3d6748c`（上钳位序列的期望值、入口八度读数两处脚本侧修正；复跑时设备上的脚本即此版本）。首跑 `inject-synth-20261205-193452`
是 **924 PASS / 10 FAIL**：10 条全是脚本期望写错（从 −3 起步的 `backspace` 连按却按 0 起步写了期望），
固件回显本身正确（`oct=-2 … 3, 3`），修正脚本后整场景复跑；首跑的日志未晋升。
**视觉结论：未目检**（实现会话没有读图能力）——下表三张 PNG 只有脚本像素探针 + 一次字形位图核对。

| 文件 | 应看到 | 目检要点 |
|---|---|---|
| `task-7-synth-oct-0.png` | Sequencer 卷帘（轨 0，oct 0，FIT 后的默认滚量）：键列右缘的黄色音域括号在视口下沿附近（像素 y 206..470 = 音高 64..48 的 17 行，音高 72..65 的行卷在视口上方，下端横线在 y 462..463）；状态行 `LEN 16 \| drafts 0 \| queue 0` | 括号是 3px 竖线贴在键列右缘分隔线左侧、不压 C 行音名；下端有一小段向左的横线 |
| `task-7-synth-oct-m2.png` | oct −2，括号滚到视口中间：像素 y 245..644 = 音高 48..24 共 25 行，两端横线在 y 252..253 / 636..637；状态行末尾 `… \| OCT -2` | 括号上下各一段横线、长度 = 25 行 × 16px = 400px；状态行右贴、右端与 oct 0 对齐 |
| `task-7-synth-oct-p2.png` | oct +2：屏幕位置同 −2（都是括号居中），但滚量 1225 → 457（差 768px = 48 行）；状态行末尾 `… \| OCT +2` | 与 −2 图逐像素对比：键列括号位置相同、C 行音名差 4 个八度（C2↔C6 一带） |

**KEY 回显格式的回归**：`KEY … oct=` 对所有场景生效，`key()` 辅助（行尾锚定）只有 `seq` / `sync` 两个场景在用。
FM-1 已接，补跑 `bash scripts/inject/seq.sh`：**857 PASS / 0 FAIL / 0 WARN**、rc 0、`LIVEHASH 入口 B2ECDF17 ==
出口 B2ECDF17`（`task-7-seq-keyecho-regression.log` 原始回显 + `-stdout.txt`）。`sync.sh` 未跑（含操作员在环段）。

位图核对（`sum(rgb) > 300` 的墨迹，状态行最后三个字形）：oct 0 = `e` `0`；−2 = `T` `-` `2`；+2 = `T` `+` `2`。
状态行墨迹左缘：oct 0 x=1055，−2 x=990，+2 x=987。

命令：

```
bash scripts/knob-test.sh            # 17 passed
bash scripts/build.sh && bash scripts/flash.sh
bash scripts/inject/synth.sh         # exit 0
bash scripts/inject/seq.sh           # KEY 回显格式回归，exit 0
```

## 步编辑对话框（Task 8）

来源：`bash scripts/inject/seq.sh` 的 ⑩ 段，每次硬复位后各跑一遍、共两遍 exit 0（见 `docs/dev/verification-log.md`
的 Task 8 行：PASS 数与 transcript）。SHA256 见 `SHA256SUMS`。**视觉结论：未目检**（实现会话没有读图能力），只有脚本
的像素探针（ACCENT 选中 / C4 键轨色 / C#4 黑键底 / 卡片面板底 / 锁行 × / 鼓步 ON·SOFT 选中 / BELL 行 / 锁选择器
标题与首条 / 选择器盖住合成卡片）。

| 文件 | 应看到 | 目检要点 |
|---|---|---|
| `inject-seq-20261205-223834-stepdlg-synth.png` | 合成步对话框（步 5：`STEP 5` 标题 + `<` `>` `X`；LENGTH 1；ACCENT 选中；NUDGE 0；FILL ALWAYS 选中；钢琴 C3..B4，C4 轨色；`LOCKS` + `+ LOCK`），整页压暗，控制条第二行右侧提示 `ACCENT ON` | 卡片落在视口内（上下各留 30）、芯片里的字**靠上**（`seq_draw_text` 的既有行为：16pt 字形占 32px 芯片的上 ~14 行，下半空）——是否接受或改为垂直居中，由目检决定 |
| `inject-seq-20261205-223834-stepdlg-lockpick.png` | 合成卡片之上盖着锁选择器：`LOCK PARAM` 标题、右对齐说明、3 列 × 14 行「参数名 值」，ATK 一行强调色（该步已锁） | 选择器不超出合成卡片、底下的合成卡片被盖住 |
| `inject-seq-20261205-223834-stepdlg-drum.png` | 鼓步对话框（步 5）：16 行 lane × `ON` / `NORM GHOST SOFT HARD` / `x1..x4`，KICK 行 ON 与 SOFT 选中 | 第 16 行（BELL）在卡片内；未开 lane 的 LVL / RAT 是暗字 |

## 键盘八度移转：评审修复（Task 7 复审）

固件 `a78ef13`（设备所烧）+ 脚本 `18e28d7`，在 `dd304c3`（含 Task 8）之上；硬复位（`esptool … flash_id` + 35 s）
后烧录再跑。**视觉结论：未目检**（无读图能力，只有脚本像素探针）。

- `task-7-rev-synth.log` + `task-7-rev-synth-stdout.txt`：`bash scripts/inject/synth.sh` **951 PASS / 0 FAIL / 0 WARN**、
  rc 0、`LIVEHASH 入口 D30D28C6 == 出口 D30D28C6`。
- `task-7-rev-synth-oct-{0,m2,p2}.png`：同上一节三张（括号与状态行），这一轮重拍。
- `task-7-rev-synth-oct-drum0.png` / `-drum-p2.png`：**鼓轨**页 oct 0 / +2——状态行墨迹左缘 1055 → 987
  （` | OCT +2`），键列不画括号。
- 挂音子步改在低八度（评审 Important 1），transcript 节选（原始回显；两条 `ENG SNAP` 请求行略）：

```
KEY 0x42 down z elapsed_us=142 oct=-3
STATE SNAP … last_note=12 …
KEY 0x2D down
KEY 0x2D down backspace elapsed_us=19 oct=-2
KEY 0x2D up
KEY 0x2D up backspace elapsed_us=19 oct=-2
ENG SNAP trk k=0 … voices=1
KEY 0x42 up
KEY 0x42 up z elapsed_us=76 oct=-2
ENG SNAP trk k=0 … voices=0
ENG SNAP trk k=0 … voices=0
KEY 0x2D down
KEY 0x2D down backspace elapsed_us=27 oct=-1
KEY 0x2D up
KEY 0x2D up backspace elapsed_us=19 oct=-1
KEY 0x2D down
KEY 0x2D down backspace elapsed_us=19 oct=0
KEY 0x2D up
```

- `task-7-rev-seq-task8-seg10-fail.log` + `-stdout.txt`：`bash scripts/inject/seq.sh` **1090 PASS / 11 FAIL**、rc 1、
  LIVEHASH 入口==出口。11 条全在 Task 8 的 ⑩a 后半 / ⑩b：① `SEQ NOTES` 期望按加入顺序 `(48)(60)(64)`，设备回
  `(60)(64)(48)`；② `KEY 0x2D down … oct=0`——步编辑对话框开着时八度键被模态闸吞掉；③ ACCENT 芯片选中的像素探针
  `(512,258)` 实测 `UI_PANEL_HI`；④ ⑩b（COMPANION）鼓步对话框 / 锁表满 / FM1 DRUMSTEP。
  **订正（Task 8 续做，`a14e68b` 起）**：当时写的「`dispatch` 的放行名单在 `dd304c3` 与本次修复之后逐字相同」已过期——
  Task 8 续做按控制器裁决把八度键 `del` / `backspace` 加进了模态闸的放行名单（② 由此转绿）。① 的设备回显是
  **槽位序**（旧槽在前、新音追加），不是音高序；③ 是探针落在字的抗锯齿边上；三条与 ④ 都在 Task 8 续做里改脚本期望后转绿，
  最终 `seq.sh` 1102 PASS / 0 FAIL（见 verification-log 的 Task 8 行）。本节的 11 FAIL 记录保留为当时的证据。

## Task 9b：卷帘版 `step_edit.sh`（2026-12-06，`d893a23`）

- `task-9b-step-edit-run1.log` / `-stdout.txt`：硬复位 + 35 s 后 `bash scripts/inject/step_edit.sh /dev/ttyACM0`
  **355 PASS / 0 FAIL / 0 WARN**、rc 0、`LIVEHASH D30D28C6 == D30D28C6`，末行
  `1 段操作员待办未执行（WAITING_OPERATOR…）` = ⑦ STEP_CHANGED 刷新（console 没有绕过执行端直写 FM-1 步的命令；
  待操作员在 FM-1 面板上改一步后核对，不是通过）。
- `task-9b-step-edit-run2.log` / `-stdout.txt`：再次硬复位后的第二遍，**355 PASS / 0 FAIL / 0 WARN**、rc 0、`LIVEHASH` 入口==出口。
- `task-9b-seq-run1-flake.log` / `-stdout.txt`：硬复位后首轮 `bash scripts/inject/seq.sh` **1117 PASS / 1 FAIL**、rc 1——`⑦ 收口：全场景无窗外回执超时 / 丢弃（timed_out +1 …）`：④ SEND 的 64 条排空期间一条请求回执超时后重试成功（`retried=1`、`results_ok` 齐全），DI-96 ② 的又一次复现；同轮四轨 STEPDUMP == 捕获、`LIVEHASH` 入口==出口。
- `task-9b-seq.log` / `task-9b-seq-stdout.txt`：再次硬复位后复跑 `bash scripts/inject/seq.sh` **1119 PASS / 0 FAIL**、rc 0、`LIVEHASH D30D28C6 == D30D28C6`——共用件重构（`roll_tap_echo` / `seq_tool_tap` / `roll_cycle_tool` / `roll_expect_*` / `seq_notes_is` / `roll_playhead_round` / `fm1_dump_locked`）没有改变 `seq` 的行为。
- 两遍的 transcript 里 `Guru` / `abort()` / `Backtrace` / `assert failed` 命中 0；FM-1 四轨步 + extras 与参数 / 电平 / 选中轨在
  ⑧ 收口逐项 == 写前捕获（`fm1-orig-<时间戳>.txt` 留在 `firmware/build/verify/`，未入库）。
- 段落读数摘录（run1）：⑤b 擦一根音 ⇒ `enqueued +1 results_fail +0`、无匹配 ⇒ `enqueued 10 → 10`；⑥b SEND ⇒ `enqueued +64`；
  ⑥c `SYNC SIMRELOAD track=0 reload=0x01` 后 TAP SEND 回 `SEQ send track=0 confirm hint="DEVICE RELOADED SINCE THE
  DRAFT: SEND OVERWRITE"`——提示被 `SEQ_TEXT_LEN`(48) 的邮箱缓冲截掉词尾（屏幕状态行同源；固件既有行为，本场景按实际
  落下的整条比对，未改固件）。
- **PNG 未目检**（实现会话无读图能力，只有像素探针）。逐图应看的内容：

| 文件（run1 的帧） | 应有的画面 | 目检关注点 |
|---|---|---|
| `task-9b-step-edit-run1-roll-add.png` | ① 合成轨 0 卷帘（LEN 16，行高 16，可见 C3..G4）：步 3–6 一条 4 步的 C4 音（蓝、圆角、两端细把手），其后第 7 步起行底；光标描边在步 11 × C4；键列 C 行音名；第二行工具条 `♪ 4` | 音符条两端把手与圆角是否自然；光标描边是否压住行线 |
| `task-9b-step-edit-run1-roll-len8.png` | ② LEN 8：表头只有 8 列，第 9 列起没有表头底；步 8 一个 1 步的 C4 音；键列 + 8 列之外的整片是页面底 | LEN < 一屏时右侧留白的观感（卷帘只画到 LEN） |
| `task-9b-step-edit-run1-roll-len32.png` | ② LEN 32 滚到右端（滚量 832，行高 44）：x=96 的表头 = 步 14，步 31 上 C4 + D4 两根 2 步的音 | 粗行高下和弦两行之间的分隔、末两列贴右缘 |
| `task-9b-step-edit-run1-roll-span.png` | ③ 步 1–4 一条带白色重音亮条的 C4 长条（TIE 链）；步 5 的 E4 + G4 和弦；步 9 的 C5 单音；步 13–14 的 G3 滑音条（无亮条） | 长条跨步界处是否连续、亮条只在顶部一行 |
| `task-9b-step-edit-run1-stepdlg-slide.png` | ③ 步 13 的步对话框：`LENGTH 2`、SLIDE 与 `FILL`（FILL ONLY）芯片强调色、ACCENT 未选、NUDGE −3、G3 键轨色、整页压暗 | 芯片里的字靠上（既有行为）；NUDGE 数值是否可读 |
| `task-9b-step-edit-run1-roll-play.png` | ④ 走带中：表头播放头列强调色，该列整列 20% 着色压在音符与行底上 | 着色是否盖住音符颜色 |
| `task-9b-step-edit-run1-roll-erase.png` | ⑤a LOCAL：步 5 只剩 C4（F4 行回黑键底），步 7 仍是 D4 + D5 | 被擦的行没有残留 |
| `task-9b-step-edit-run1-roll-erase-fm1.png` | ⑤b COMPANION（FM-1 选中 T0，行高 44）：步 5 只剩 C4；控制条第一行 `T1 …`、LIVE 芯片 | 与 LOCAL 同一画法；第一行轨名 / 模式芯片 |
| `task-9b-step-edit-run1-roll-store.png` | ⑥b Store（Late）：控制条多出 SEND 芯片、LIVE 芯片强调色；步 4 的 E4（设备）与步 10 的 C4（草稿）都画成轨色 | 草稿音与设备音是否应区分（目前同色） |
| `task-9b-step-edit-run1-reload-confirm.png` | ⑥c 重载确认对话框：标题 `DEVICE RELOADED SINCE THE DRAFT` + 说明，三个选项 `SEND` / `DISCARD` / `CANCEL`，焦点在 CANCEL | 标题与说明两行是否完整不被截断 |
| `task-9b-step-edit-run1-roll-reload.png` | ⑥c DISCARD 后：设备上的四个音（步 4 E4、步 10 C4、步 13 E4、步 14 C4），步 16 无音，光标描边在步 16 × C4，仍在 Store | 被丢弃的草稿位没有残影 |
