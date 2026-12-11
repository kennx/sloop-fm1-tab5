# 5G Task 0：文本垂直居中像素门禁 + 5F 基线（先红）

> 阶段：5G-1（审计工具 + 基线）· 日期：2026-12-11 · 分支：`feat/phase5g`
> 门禁工具：`scripts/ui-center-check.py`（新） · 规格：`docs/superpowers/specs/2026-12-11-phase5g-ui-text-vcenter-design.md` §8
> 计划：`docs/superpowers/plans/2026-12-11-5g-ui-text-vcenter.md` Task 0

## 1. 结论

| 门禁 | 命令 | 结果 |
|---|---|---|
| 自测先红（骨架） | `python3 scripts/ui-center-check.py --selftest` | rc 2，`--selftest not implemented`（`task-0-selftest-red.log`） |
| 自测后绿 | 同上 | rc 0，8/8 PASS |
| 5F 基线（必须红） | `python3 scripts/ui-center-check.py docs/dev/verify/5-pg-20261211/baseline` | rc 1：109 框 / 60 PASS / **49 FAIL**（`task-0-center-baseline.out`） |
| 基线 JSON | `python3 scripts/ui-center-check.py --json …/baseline` | rc 1，109 条可解析数组（`task-0-center-baseline.json`） |
| 缺页自检 | `python3 scripts/ui-center-check.py --require-all …/baseline` | rc 1（仅因 FAIL），**0 个 MISSING PAGE**（15 页齐全；`menu` 非基线必需） |
| 基线帧完整性 | `cd docs/dev/verify/5-pg-20261211 && sha256sum -c SHA256SUMS` | 15/15 OK |
| 菜单帧（同一 5F 固件） | `python3 scripts/ui-center-check.py …/5-pf4-20261210/task-11-matrix/presets-menu.png` | rc 0，`menu` 3/3 PASS |

基线是**预期的红**：5F 最终固件尚未做 5G 的文本居中修复。Task 1–4 修完后，同一注册表对 5G 最终帧必须 rc 0。

## 2. 基线来源与锁定

- 帧：`docs/dev/verify/5-pf4-20261210/task-11-*.png`（15 张，1280×720 RGB），来自 **5F 最终固件 `976337c`**；逐字节复制到 `baseline/`，文件名保持 `task-11-<page>.png`。
- `SHA256SUMS` 15 行与 `5-pf4-20261210/SHA256SUMS` 对应行一致（已逐行核对）。
- 原始盲扫记录：`vcenter-audit.txt`（`/tmp/opencode-5f/vcenter-audit.txt` 晋升；仅用于建表，不作为门禁）。
- 矩阵 `default` 帧命名 `<page>-default.png`；门禁同时接受基线命名 `task-11-<page>.png`。`live-default.png` 与基线逐像素一致（Task 0 校正 2 已实测）。

## 3. 注册表（112 条 / 16 页）

| 页 | 条数 | 页 | 条数 |
|---|---:|---|---:|
| seq | 22 | live | 5 |
| patterns | 5 | song | 4 |
| sound | 8 | mixer | 12 |
| sample | 8 | dsyn | 18 |
| fm6p | 4 | tools | 6 |
| projects | 3 | presets | 5 |
| system | 3 | device | 3 |
| recorder | 3 | menu | 3 |

合计 **112** 条；15 个注册页每页 ≥3，`menu` 3 条。脚本每次运行先自检：总数 <80 或任一页 <3 ⇒ rc 2。

注册表覆盖计划 §Task 0 Step 4 的离群样本：SEQ 控制条 5（default 帧无 `SEND`；它只在播放态出现）、工具 14、lane 名 2（16px 行盒，0 偏差对照）、步号表头 1（单格，见 §9）；MIXER 12；SOUND 状态/轨 chip/± 8；TOOLS 3 大 chip + 3 动作；SYSTEM 行/按钮/开关 3；FM6P 4；DEVICE 芯片 + 2 文本行；PRESETS 2 两行卡 + 3 按钮；SAMPLE 4 张 204×60 卡 + 4 个含降部芯片；DSYN 16 鼓垫 + 2 头部；LIVE/PATTERNS/SONG/RECORDER/PROJECTS 各 3–5 条 0 偏差对照。

## 4. 基线 FAIL 分布（49/109）

| 页 | total | pass | fail | 典型 |
|---|---:|---:|---:|---|
| seq | 22 | 2 | 20 | 控制条/工具 3/19 对期望 11/11；表头 3/13 对 8/8（差 8..10）；lane 名 2 条 PASS |
| mixer | 12 | 12 | 0 | 实测 15/19 对期望 17/17（各差 2，容差内）；Task 1 后收敛到 17/17 |
| sound | 8 | 7 | 1 | 状态条/轨 chip 实测 9/13（各差 2，容差内）；`+` 偏移 −4/−3 |
| tools | 6 | 3 | 3 | `CLEAR SEQ`/`INIT SOUND`/`NEW` 首行偏 3；`QNT ON`/`MODE FREE`/`START NOTE` 在容差内 |
| system | 3 | 2 | 1 | `LIGHTS`/`SELFTEST` 各差 1；开关 `OFF` 偏 3 |
| fm6p | 4 | 4 | 0 | 全部在容差内（实测 8/12 对期望 10/10 等） |
| device | 3 | 3 | 0 | 实测 24/29 等对期望 26/27（各差 2，容差内） |
| presets | 5 | 3 | 2 | 两行卡 20/26 对期望 23/23（top 差 3）；按钮 14/16 对 15/15 在容差内 |
| sample | 8 | 4 | 4 | 204×60 两行卡首行 10/20 对期望 17/20（top 差 7）；4 个降部芯片 11/8 对 11/8 PASS |
| dsyn | 18 | 2 | 16 | 16 鼓垫全部 10/42 对 27/27；头部 2 条在容差内 |
| song | 4 | 2 | 2 | 卡 21/23 对期望 24/24（top 差 3）；按钮 PASS |
| live / patterns / projects / recorder | 16 | 16 | 0 | 0 偏差对照 |

FAIL 页分布：`seq(20) dsyn(16) sample(4) tools(3) song(2) presets(2) sound(1) system(1)`；其余页全 PASS。判定原因：全部 `expected offset`（`actual top/bot` 与字体表行盒期望各差 >2px）。

## 5. SAMPLE 定性（`+3` 与 204×60）

- **`Play on` 32px：PASS（linebox）**。基线实测 top=11 / bot=8；jbmono_14 行高 16、`base_line` 3、大写/升部 `box_h` 10 ⇒ 行盒顶 8 + ink 偏移 3 = 11；`y` 降部把末 ink 底推到行盒 23 ⇒ 期望 bot=8，实测 8（0 差）。这是 D1 行盒定义的正确结果，**不是缺陷、不下移**。
- 同类含降部的 `Open`（p）、`Equal`（q）、`1 chop = 1 key`（p）同样登记 `linebox` 并 PASS（均为 11/8）。
- **4 张 204×60 引擎卡登记为整卡两行 `linebox`，基线 FAIL（首行 top 17 期望 / 10 实测）**。源码实际是两条独立单行 `stext()`（标签 `y+6,h18`、数值 `y+28,h22`），不是单个两行文本块；整卡两行期望来自 spec §2.1/§7.4 的“两行槽卡”一致性目标（Task 4 决定是否合并为真实两行盒）。此项是**一致性目标红**，不是测错位置：卡的矩形/底色与帧一致，失败点就是行盒位置。

## 6. 与计划/任务书的偏差（均已在本文件说明）

1. **两个对话框（SEQ Store / 步编辑）未登记**：`docs/dev/verify/5-pf4-20261210/` 没有 5F 最终固件、对话框打开的基线帧；按“坐标从基线帧抄录、不以源码猜”的校正，Task 0 不编造对话框坐标。Task 2 打开对话框截屏后补登记（届时仍按本工具口径）。
2. **72px 壳未单列条目**：任务书校正 3 将页集合限定为 15 页 + `menu`；壳标题/主/次状态与播放键已在源码用同一公式（spec §7.5），Task 1/4 以逐像素 diff 复核，避免每页重复登记同一壳。
3. **`menu` 坐标来自同一 5F 固件的 `task-11-matrix/presets-menu.png`**（基线目录无菜单帧）；`--require-all` 只要求 15 页，`menu` 缺失不报错；菜单帧显式输入时 3/3 PASS。
4. **SEQ `SEND` 未登记**：default 帧控制条只有 5 个按钮；`SEND` 属播放态。
5. **DEVICE 文本行底色是 `(0,0,0)`**（页面底），不是其他页的 `(8,12,8)`；注册表按帧实测写入，否则会误报 `BOX DRIFT`。
6. **额外登记 2 条 DEVICE 文本行 / 2 条 SEQ lane 名**：DEVICE 原计划 1 条，为满足“每页 ≥3”补两行；SEQ lane 名作为 0 偏差对照（16px 行盒），审计中的 “lane/表头” 34px 样本实为步号表头组，已 FAIL 覆盖。
7. **自测红灯日志保留**：`task-0-selftest-red.log`（rc 2）；任务书要求“先红后绿的日志可看出”。
8. **注册表 112 条**（计划下限 ≥80）：多出的主要是 DSYN 16 鼓垫全登记、MIXER 12 全登记、LIVE/PATTERNS/SONG/RECORDER/PROJECTS 的 0 偏差对照。

## 7. 工具口径摘要

- 盒校验：矩形内主色（众数）与注册 `bg` 差 >8/通道 ⇒ `BOX DRIFT`。
- ink：向内缩 2px；与 `bg` 的 RGB 距离和 >90；丢弃与 inset 边界连通的边框/圆角伪影。
- 判定（`center` 与 `linebox` **同一口径**）：`y_off=(box_h−lines×line_height)/2`（下限 0）；首行期望 ink 顶 = `y_off + ink_top_rel`；末行期望留白 = `box_h − (y_off+(lines−1)×line_height+ink_bot_rel)`；实测 `top`/`bottom` **各自**与期望差 ≤1 才 PASS（Task 23 由 2px 收紧到 1px，见 §10）。`|top−bottom|`（输出里的 `d`）只作显示：降部字形（如 `Q` 的尾巴、`y/p/q`）ink 天然不对称，由字体表解释，不作为判据。字体度量只读 `firmware/components/sloop_ui/src/fonts/jbmono_{14,20,28}.c`。
- 依赖：Python 标准库 + Pillow；无 numpy/cv2/scipy。运行不需要设备。

## 8. 文件

| 文件 | 说明 |
|---|---|
| `baseline/task-11-<page>.png` | 15 张 5F 基线帧（`SHA256SUMS` 锁定） |
| `SHA256SUMS` | `sha256sum baseline/task-11-*.png`，15 行 |
| `vcenter-audit.txt` | 原始盲扫记录（仅建表参考） |
| `task-0-center-baseline.out` | 基线门禁原始输出（rc 1，49 FAIL） |
| `task-0-center-baseline.json` | 同一次运行的 JSON（109 条） |
| `task-0-selftest-red.log` | 骨架阶段 `--selftest` rc 2 证据 |
| `task-22-seq.png` / `task-22-seq-center.out` | Task 22 回归帧（Task 1 后 `screenshot_matrix.py --pages seq` 的 `seq-default`，晋升）与门禁输出：rc 0，22 框 PASS（`Q` 11/8、表头 `10` 8/8） |
| `task-23-store-dialog.png` / `task-23-stepdlg-synth.png` / `task-23-stepdlg-drum.png` | Task 23 真机对话框帧（`seq.sh` 的 `dialog` / `stepdlg-synth` / `stepdlg-drum`，2026-12-11 07:41 运行） |
| `task-23-seq-center.out` | 同上 3 帧的 10 个文本盒实测（行盒期望 vs 实测，最大 \|Δ\|=0） |
| `README.md` | 本文件 |

## 9. Task 22 校正（门禁自身误判，不改固件）

对 5G Task 1 后的 `seq-default` 帧实跑暴露两处门禁自身问题，本任务修正后重跑基线：

1. **降部字形误判（`|top−bottom|` 判据）**：`SEQ "Q"` 的 expected 与 actual 完全一致（11/8），旧判据只看 `|top−bottom|` ⇒ 误报 `+3 FAIL`。现 `center` 与 `linebox` 统一为「actual 的 top/bot 各自等于 expected（字体表行盒位置）±2」，`d` 只作显示；容差未放宽。
2. **步号表头注册项本身错**：原 `x=128 192x34 "2 3 4 5"` 与 `x=576 256x34 "9 10 11 12"` 跨 4 格且 `h=34`（文字盒实为 `SEQ_HDR_H=26`），基线帧与矩阵 default 帧选中步不同 ⇒ 框内底色混合/漂移（`BOX DRIFT`）。改为**单格**：步 10（0 基 index 9），`x=640 y=180 64x26 label="10"`，`src=page_seq.c:SEQ_HDR_H`；两帧该格底色均为 `(8,12,8)`。基线帧实测 `3/13`（顶部对齐）⇒ FAIL；Task 1 后帧 `8/8` ⇒ PASS。另一条删除（同一绘制路径已覆盖）。
3. **注册表 113 → 112 条（seq 23 → 22）**；`--selftest` 6 → 8 例（新增「降部字形 PASS」「expected 不匹配 FAIL」）。
4. **基线 FAIL 72 → 49**：判据换成「actual vs expected ±2」后，旧 `|d|>2` 把「实测 2px 偏移」（d=4）判红的条目（MIXER 12、SOUND 状态条/轨 chip 6、TOOLS `MODE FREE`/`START NOTE`、DEVICE 3、FM6P 2、SYSTEM `LIGHTS`/`SELFTEST` 等）落在 ±2 容差内；反过来 SOUND `+` 按钮（实测 13/13 对期望 17/16）成为新的红。基线仍 **rc 1**（seq 20、dsyn 16、sample 4、tools 3、song 2、presets 2、sound 1、system 1 = 49），先红后绿的语义不变；FAIL 数按实测记录。
5. 回归验证：`--selftest` rc 0（8/8）；基线 rc 1（49 FAIL）；Task 1 后 SEQ 帧（`task-22-seq.png`，矩阵 `--pages seq` 的 `seq-default`）rc 0、22 框 PASS（`Q` 与表头 10 均 PASS，0 FAIL；`task-22-seq-center.out`）。

## 10. Task 23：门禁容差 2px → 1px（收紧，不是放宽）

`scripts/ui-center-check.py` 的 `CENTER_TOL` / `LINEBOX_TOL` 同时改为 **1**（spec §8.2 同步）。理由：期望值由**同一字体表**推导，正确的整数布局应与期望一致或最多差 ±1（字形抗锯齿/取整）；±2 会把「整体偏移 2px」当成正确（如基线 MIXER 15/19 对 17/17），门禁失去意义。

| 项 | 命令 | 结果 |
|---|---|---|
| 自测 | `python3 scripts/ui-center-check.py --selftest` | rc 0，**8/8 PASS**（合成图未改，最紧的用例恰为 0 偏差） |
| 5F 基线（仍须红） | `python3 scripts/ui-center-check.py docs/dev/verify/5-pg-20261211/baseline` | rc 1，109 框 / 32 PASS / **77 FAIL** |
| Task 1 后 SEQ 帧 | `python3 scripts/ui-center-check.py /tmp/5g-seq-now*/matrix-*` | rc 0，25 框（seq 22 + menu 3）/ 0 FAIL |
| 5F 菜单帧 | `python3 scripts/ui-center-check.py docs/dev/verify/5-pf4-20261210/task-12-matrix-run2/matrix-20261210-190938/presets-menu.png` | rc 0，3/3 PASS（实测 8/12 对期望 9/11，各差 1） |

新基线 FAIL 分布（相对 §4 的 49）：`seq 20`（不变）、`mixer 12`、`sound 8`、`tools 6`、`dsyn 18`、`sample 4`、`device 3`、`presets 2`、`song 2`、`fm6p 1`、`system 1`；LIVE/PATTERNS/PROJECTS/RECORDER 仍 0。原先「实测与期望各差 2px」被 ±2 放行的条目按公式回到 FAIL，这就是收紧的预期结果；未删条目、未改坐标、未改期望。

## 11. Task 23：SEQ 两个对话框真机实测（10 盒，最大 \|Δ\|=0）

帧来自 2026-12-11 07:41 的 `seq.sh`（`dialog` / `stepdlg-synth` / `stepdlg-drum`），用与门禁相同的 ink 口径（PIL，向内缩 2px、与盒内主色 RGB 距离和 >90），期望 = 行盒公式（jbmono_14 行高 16；按钮盒高按源码矩形）。原始读数见 `task-23-seq-center.out`。

| 盒 | 帧 | 盒 (w×h) | expected top/bot | actual top/bot | Δ |
|---|---|---|---:|---:|---:|
| 标题 `UNSENT STORE DRAFTS` | store | 620×32 | 11 / 11 | 11 / 11 | 0 / 0 |
| `SEND ALL` | store | 184×44 | 17 / 17 | 17 / 17 | 0 / 0 |
| `DISCARD` | store | 184×44 | 17 / 17 | 17 / 17 | 0 / 0 |
| `CANCEL`（焦点） | store | 184×44 | 17 / 17 | 17 / 17 | 0 / 0 |
| 标题 `STEP 5` | stepdlg-synth | 200×32 | 11 / 11 | 11 / 11 | 0 / 0 |
| `LENGTH` | stepdlg-synth | 96×32 | 11 / 11 | 11 / 11 | 0 / 0 |
| `ACCENT` | stepdlg-synth | 88×32 | 11 / 11 | 11 / 11 | 0 / 0 |
| 标题 `STEP 5` | stepdlg-drum | 200×32 | 11 / 11 | 11 / 11 | 0 / 0 |
| `KICK` lane 名 | stepdlg-drum | 150×24 | 7 / 7 | 7 / 7 | 0 / 0 |
| `ON` | stepdlg-drum | 64×24 | 7 / 7 | 7 / 7 | 0 / 0 |

全部 ≤1px ⇒ **不改固件**（Task 1 的 `seq_draw_text` 居中已覆盖两个对话框的标题 / 行标签 / 芯片文本）。

`seq.sh` 本轮 rc 0；`WARN=1` 是 ⑨a2 的「轨 1 当前 16 步内没有空步 ⇒ SKIP 加/删点按」（设备数据前提，不是断言失败）。同轮修正两处**注入侧**假红（不改断言）：⑥ `-12` 按钮底探针在文本居中后落在字形上，改取同一按钮左缘空白；⑨a2 的空步候选限定在轨 1 当前 LEN 内（此前轨 1 满时取到第 17 步，在 16 步卷帘外 ⇒ TAP miss）。

## 12. Task 26：5G 全量收口

> 2026-12-11 · 分支 `feat/phase5g` · 最终固件源码 `9014caa`（本轮由 `3a18620` 工作树构建，
> `firmware/` 与 `9014caa` 相同）· 设备 `/dev/ttyACM0`（FM-1 在链，`link=ready` proto 12）
> 门禁命令与判据见 `docs/dev/reference/verification-gates.md`；本文只登记读数与证据。

### 12.1 构建 / 烧录 / 启动

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 构建（清理后） | `scripts/build.sh --clean` | rc 0；`warning:` **0**；仅 §5.5 已豁免的 kconfig CMake 提示对 | `task-26-build-clean.log` |
| 构建（第二遍） | `scripts/build.sh` | rc 0；`warning:` **0**；无 CMake 提示 | `task-26-build-2.log` |
| 烧录 | `scripts/flash.sh` | rc 0；**3× `Hash of data verified`**（bootloader / partition-table / app 2,408,784 B） | `task-26-flash.log` |
| 启动 | esptool 硬复位 + 18 s 捕获 | 无 `fatal`/`abort`/`backtrace`/`panic`；`main stack hwm=720`；`usb_fm1` 识别 VID 0x1209 PID 0x0001，`fm1_session` INFO proto 12 | `task-26-boot.{log,out}` |

### 12.2 16 条注入场景（各前置 esptool 硬复位）

| 场景 | rc | PASS/FAIL/WARN | 场景 | rc | PASS/FAIL/WARN |
|---|---|---|---|---|---|
| live | 0 | 400 / 0 / 0 | sync | **0（第 3 轮）** | 258 / 0 / 3 SKIP |
| mixer | 0 | 302 / 0 / 0 | seq | 0 | 1315 / 0 / 1 SKIP |
| nav | 0 | 187 / 0 / 0 | step_edit | 0 | 382 / 0 / 0（⑦ WAITING_OPERATOR） |
| params | 0 | 379 / 0 / 0 | patterns | 0 | 88 / 0 / 0 |
| store | 0 | 923 / 0 / 0 | sequence | 0 | 537 / 0 / 0 |
| song | 0 | 485 / 0 / 0 | synth | 0 | 795 / 0 / 0 |
| sys | 0 | 364 / 0 / 0 | sound | 0 | 429 / 0 / 0 |
| device | 0 | 156 / 0 / 0 | recorder | 0 | 108 / 0 / 0 |

**16/16 rc 0、0 FAIL**；`LIVEHASH` 入口==出口（LOCAL 页 `2B3FB20F`、Store/Song 工程 `C015403D`）。
既有口径：`sync` ⑩b/⑩c 三段 section/chain/拔插为 `WAITING_OPERATOR`（3 SKIP），`step_edit` ⑦ 为
`WAITING_OPERATOR`，`seq` ⑨a2「轨 1 无空步」为设备数据前提 SKIP，`synth` 为 1 个 spec 明示 defer SKIP（DX7 SysEx 文件卡）。

**`sync` 首两轮红（既有 DI-96 漂移，非本阶段回归）**：run1 ⑩k `FM1 TRACKSTEP 1`「响应未匹配」
（`task-26-scen-sync-run1-fail.{out,log}`），run2 ⑩j `SYNC STATS timed_out 0→1`
（`task-26-scen-sync-run2-fail.{out,log}`）；两轮的所有还原断言均 PASS、`LIVEHASH` 均回入口。
run3 全绿。失败证据保留，断言未放宽。

### 12.3 截屏矩阵与居中门禁

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out /tmp/5g-final` | rc 0；**36 PASS / 0 FAIL / 2 SKIP**（`recorder-no-link`、`device-no-link`，需拔 FM-1）；**496 锚点**；PNG 36/38；联系表 16；复位重试 0；每条目后 `LIVEHASH 2B3FB20F` 不变、起点还原 | `task-26-matrix.out`、`final/`（PNG + `matrix.csv` + `matrix.log` + sheet） |
| 任务书预登记的 `seq-default (70,188)` | 同上 | **本轮 PASS**：实测 `(8,12,8)` = 期望 `panel`；5F 基线帧该像素为 `(32,36,32)`（focused 列），本轮矩阵焦点列不在该点。若将来复现属既有状态口径，不落成坐标/容差修改 | `task-26-matrix.out` |
| 居中门禁（原始矩阵目录） | `python3 scripts/ui-center-check.py --require-all /tmp/5g-final/matrix-20261211-115834` | rc 1：**状态口径差异，不是几何回归** —— `patterns` 2 条 kind chip 底色互换（default 选 Piano，基线为 Drums）、`sound` 2 条轨 chip（default 选中轨 2）、`sample` 2 条 CHOP 专有芯片（default 为 Files）、`dsyn` 1 条状态行（default 为空）、`device` 无 `default` 帧 ⇒ `MISSING PAGE`；其余 104 框 PASS | `task-26-gate-raw.out` |
| 居中门禁（状态对齐帧） | `python3 scripts/ui-center-check.py --require-all /tmp/5g-final/gate` | **rc 0；pages=16 boxes=112 pass=112 fail=0** | `task-26-gate-final.{out,json}` |

状态对齐 = 与 Task 25 相同口径（**只换同状态帧，不改坐标/容差**）：`patterns-default ← patterns-drums`、
`sample-default ← sample-chop`、`device-default ← device-connected`；`sound`（轨 1 选中）与
`dsyn`（状态行有 ink）为设备现抓（palette 5），帧晋升为 `task-26-gate-sound-default.png` /
`task-26-gate-dsyn-default.png`。`dsyn` 的编辑用 `DSYN SET 0 0 0 1`（写入同值、只置 DIRTY），
抓帧后 `DSYN GET` 逐字节不变、`LIVEHASH 2B3FB20F` 不变。

### 12.4 自检 / 堆 / 描述符 / 工具 / host

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 设备自检 ×2 | `python3 scripts/device-selftest.py` | **182/182 ×2**；`identical=182 mismatch=0 health_fail=0 checks=7 deterministic=1` | `task-26-selftest-1.out` / `-2.out` |
| 内部堆泄漏 | `python3 scripts/selftest-heap.py` | PASS：run1 −268B、run2 **−36B**（≤1,024）；收尾 **66,915B**（≥61,440） | `task-26-heap.out` |
| 描述符抽样 | `python3 scripts/desc-check.py` | `passed=10/10 live=2/2 negative=7/7 result=PASS` | `task-26-desc.out` |
| 文本居中自测 | `python3 scripts/ui-center-check.py --selftest` | rc 0（8/8） | `task-26-tool-ui-center-selftest.log` |
| 字体度量 | `python3 scripts/font-metrics.py` | rc 0（22 label，FAIL=0） | `task-26-tool-font-metrics.log` |
| 字体逐字节 | `scripts/gen-fonts.sh --check` | rc 0（3/3） | `task-26-tool-gen-fonts.log` |
| 主题色同源 | `python3 scripts/gen-theme-colors.py --check` | rc 0（7 档） | `task-26-tool-gen-theme.log` |
| 矩阵自测 | `python3 scripts/screenshot_matrix.py --selftest` | rc 0（38 条目 / 15 页） | `task-26-tool-matrix-selftest.log` |
| soak 自测 | `python3 scripts/soak-selftest.py` | rc 0 | `task-26-tool-soak-selftest.log` |
| host 14 项 | `scripts/{host,seq,state,knob,sound,seq-notes,synth,media,sloop-rec,editor-proto,usb-fm1,fm1-ctrl,fm1-state,fm1-sync}-test.sh` | **14/14 rc 0** | `task-26-host-*.log` |

### 12.5 `UI MEM`（`UI seq` → `UI MEM`）

`pool_used=9920 pool_free=53408 pool_total=63328 registered=15 built=1 failed=0 sum_est=99840
reserve=-36512 page=seq lvgl_stack_free=4872`；`SEQ delta=1220` ⇒ **base = 9920 − 1220 = 8700B**。

`registered=15`、`sum_est=99840`、`built=1` 与 5F 一致；`base` 比 5F 收口的 9,400B 低 **700B**（>128B）。
解释（不伪造）：`base = pool_used − 页 delta` 两项都是 LVGL 池的实时记账；本会话页 delta=1,220B，
而 Task 24 为 1,192B、Task 25 为 1,072–1,084B，5F 自身 `page=seq` 读数 9,328–9,580B。文本 API 不建对象、
各页 `est`/`registered` 未变，差值是跨会话池碎片/取整的噪声，不是本阶段回归。
证据 `task-26-uimem.out`。

### 12.6 人眼清单

`human-checklist.md`（27 条，全部 `[人测]`）：逐页看按钮/芯片/槽卡/表头/lane 名/鼓垫文字上下留白、
SEQ 工具栏、两个对话框、⋮ 菜单。**不计机器 PASS，交付操作员。**
