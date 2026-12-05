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

## 步编辑对话框（Task 8；未完成设备门禁）

来源：`bash scripts/inject/seq.sh` 的 ⑩a 段（运行 `inject-seq-20261205-205932.log`，到锁选择器截屏为止的 ⑩a 断言全部 PASS，
随后因脚本读 `PARAM 1` 的回显形态写错而中断——已修，见提交 `test(scripts): ⑩a 的只读 PARAM 回显没有 applied 字段`）。
**`stepdlg-synth` / `stepdlg-drum` 两帧尚未在场景里产出**（中断点在它们之前）；三次运行里只有这一次走到 ⑩，
另两次分别停在脚本缺陷（`SEQ_TOOL_W` 缺第 8 项）与 ⑨ 段的 FM-1 请求超时（同一 boot 第三次运行）。⇒ **⑩b（COMPANION）
与 ⑩a 的后半段在设备上尚未验证**，`seq.sh` ×2 未通过。

| 文件 | 应看到 | 目检要点 |
|---|---|---|
| `inject-seq-20261205-205932-stepdlg-lockpick.png` | 合成步对话框（步 5：`STEP 5` 标题、LENGTH 1、ACCENT 选中、NUDGE 0、FILL ALWAYS、钢琴 C3..B4）之上盖着锁选择器卡片：`LOCK PARAM` 标题、右对齐说明、3 列 × 14 行的「参数名 值」，ATK 一行强调色（该步已锁） | 卡片落在视口内（上下各留 30）、底下的整页压暗、控制条第二行右侧的提示仍可读、选择器不超出合成卡片 |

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
  LIVEHASH 入口==出口。11 条全在 Task 8 的 ⑩a 后半 / ⑩b：① `SEQ NOTES` 期望按加入顺序 `(48)(60)(64)`，设备按
  音高序回 `(60)(64)(48)`；② `KEY 0x2D down … oct=0`——步编辑对话框开着时八度键被模态闸吞掉（Task 7 的既有
  行为，Task 8 的脚本期望它照常生效）；③ ACCENT 芯片选中的像素探针 `(512,258)` 实测 `UI_PANEL_HI`；
  ④ ⑩b（COMPANION）鼓步对话框 / 锁表满 / FM1 DRUMSTEP。`dispatch` 的放行名单在 `dd304c3` 与本次修复之后
  逐字相同（`git diff dd304c3 HEAD -- …/input.c` 只改了 `act_octave` 与 panic）。
