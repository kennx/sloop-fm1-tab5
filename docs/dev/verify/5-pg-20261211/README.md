# 5G Task 0：文本垂直居中像素门禁 + 5F 基线（先红）

> 阶段：5G-1（审计工具 + 基线）· 日期：2026-12-11 · 分支：`feat/phase5g`
> 门禁工具：`scripts/ui-center-check.py`（新） · 规格：`docs/superpowers/specs/2026-12-11-phase5g-ui-text-vcenter-design.md` §8
> 计划：`docs/superpowers/plans/2026-12-11-5g-ui-text-vcenter.md` Task 0

## 1. 结论

| 门禁 | 命令 | 结果 |
|---|---|---|
| 自测先红（骨架） | `python3 scripts/ui-center-check.py --selftest` | rc 2，`--selftest not implemented`（`task-0-selftest-red.log`） |
| 自测后绿 | 同上 | rc 0，6/6 PASS |
| 5F 基线（必须红） | `python3 scripts/ui-center-check.py docs/dev/verify/5-pg-20261211/baseline` | rc 1：110 框 / 38 PASS / **72 FAIL**（`task-0-center-baseline.out`） |
| 基线 JSON | `python3 scripts/ui-center-check.py --json …/baseline` | rc 1，110 条可解析数组（`task-0-center-baseline.json`） |
| 缺页自检 | `python3 scripts/ui-center-check.py --require-all …/baseline` | rc 1（仅因 FAIL），**0 个 MISSING PAGE**（15 页齐全；`menu` 非基线必需） |
| 基线帧完整性 | `cd docs/dev/verify/5-pg-20261211 && sha256sum -c SHA256SUMS` | 15/15 OK |
| 菜单帧（同一 5F 固件） | `python3 scripts/ui-center-check.py …/5-pf4-20261210/task-11-matrix/presets-menu.png` | rc 0，`menu` 3/3 PASS |

基线是**预期的红**：5F 最终固件尚未做 5G 的文本居中修复。Task 1–4 修完后，同一注册表对 5G 最终帧必须 rc 0。

## 2. 基线来源与锁定

- 帧：`docs/dev/verify/5-pf4-20261210/task-11-*.png`（15 张，1280×720 RGB），来自 **5F 最终固件 `976337c`**；逐字节复制到 `baseline/`，文件名保持 `task-11-<page>.png`。
- `SHA256SUMS` 15 行与 `5-pf4-20261210/SHA256SUMS` 对应行一致（已逐行核对）。
- 原始盲扫记录：`vcenter-audit.txt`（`/tmp/opencode-5f/vcenter-audit.txt` 晋升；仅用于建表，不作为门禁）。
- 矩阵 `default` 帧命名 `<page>-default.png`；门禁同时接受基线命名 `task-11-<page>.png`。`live-default.png` 与基线逐像素一致（Task 0 校正 2 已实测）。

## 3. 注册表（113 条 / 16 页）

| 页 | 条数 | 页 | 条数 |
|---|---:|---|---:|
| seq | 23 | live | 5 |
| patterns | 5 | song | 4 |
| sound | 8 | mixer | 12 |
| sample | 8 | dsyn | 18 |
| fm6p | 4 | tools | 6 |
| projects | 3 | presets | 5 |
| system | 3 | device | 3 |
| recorder | 3 | menu | 3 |

合计 **113** 条；15 个注册页每页 ≥3，`menu` 3 条。脚本每次运行先自检：总数 <80 或任一页 <3 ⇒ rc 2。

注册表覆盖计划 §Task 0 Step 4 的离群样本：SEQ 控制条 5（default 帧无 `SEND`；它只在播放态出现）、工具 14、lane 名 2（16px 行盒，0 偏差对照）、步号表头 2；MIXER 12；SOUND 状态/轨 chip/± 8；TOOLS 3 大 chip + 3 动作；SYSTEM 行/按钮/开关 3；FM6P 4；DEVICE 芯片 + 2 文本行；PRESETS 2 两行卡 + 3 按钮；SAMPLE 4 张 204×60 卡 + 4 个含降部芯片；DSYN 16 鼓垫 + 2 头部；LIVE/PATTERNS/SONG/RECORDER/PROJECTS 各 3–5 条 0 偏差对照。

## 4. 基线 FAIL 分布（72/110）

| 页 | total | pass | fail | 典型 |
|---|---:|---:|---:|---|
| seq | 23 | 2 | 21 | 控制条/工具 −16，表头 −18；lane 名 2 条 PASS |
| mixer | 12 | 0 | 12 | 全部 −4 |
| sound | 8 | 2 | 6 | 状态条/轨 chip −4；± 按钮 PASS |
| tools | 6 | 2 | 4 | `INIT SOUND`/`NEW` −7，`MODE FREE`/`START NOTE` −4；`CLEAR SEQ` d=−2 PASS |
| system | 3 | 1 | 2 | 行/按钮 −4；开关 PASS |
| fm6p | 4 | 2 | 2 | 槽字段/Init −3..−4 |
| device | 3 | 0 | 3 | 芯片 −5，文本行 −4 |
| presets | 5 | 3 | 2 | 两行卡 linebox −3/+3；按钮 PASS |
| sample | 8 | 4 | 4 | 204×60 两行卡 linebox 首行 −7；4 个降部芯片 PASS |
| dsyn | 18 | 2 | 16 | 16 鼓垫全部 −32；头部 2 条 PASS |
| live / patterns / song / recorder / projects | 20 | 20 | 0 | 0 偏差对照 |

FAIL 页分布：`seq(21) dsyn(16) mixer(12) sound(6) tools(4) sample(4) device(3) fm6p(2) system(2) presets(2)`；`live/patterns/song/recorder/projects` 全 PASS。判定原因：`|d|>2` 66 条、`linebox offset` 6 条。

## 5. SAMPLE 定性（`+3` 与 204×60）

- **`Play on` 32px：PASS（linebox）**。基线实测 top=11 / bot=8；jbmono_14 行高 16、`base_line` 3、大写/升部 `box_h` 10 ⇒ 行盒顶 8 + ink 偏移 3 = 11；`y` 降部把末 ink 底推到行盒 23 ⇒ 期望 bot=9，实测 8（差 1，≤2）。这是 D1 行盒定义的正确结果，**不是缺陷、不下移**。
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
8. **注册表 113 条**（计划下限 ≥80）：多出的主要是 DSYN 16 鼓垫全登记、MIXER 12 全登记、LIVE/PATTERNS/SONG/RECORDER/PROJECTS 的 0 偏差对照。

## 7. 工具口径摘要

- 盒校验：矩形内主色（众数）与注册 `bg` 差 >8/通道 ⇒ `BOX DRIFT`。
- ink：向内缩 2px；与 `bg` 的 RGB 距离和 >90；丢弃与 inset 边界连通的边框/圆角伪影。
- 单行 `center`：`|top−bottom| ≤ 2`。
- 多行/降部 `linebox`：`y_off=(box_h−lines×line_height)/2`（下限 0）；首行期望 ink 顶 = `y_off + ink_top_rel`；末行期望留白 = `box_h − (y_off+(lines−1)×line_height+ink_bot_rel)`；实测各差 ≤2。字体度量只读 `firmware/components/sloop_ui/src/fonts/jbmono_{14,20,28}.c`。
- 依赖：Python 标准库 + Pillow；无 numpy/cv2/scipy。运行不需要设备。

## 8. 文件

| 文件 | 说明 |
|---|---|
| `baseline/task-11-<page>.png` | 15 张 5F 基线帧（`SHA256SUMS` 锁定） |
| `SHA256SUMS` | `sha256sum baseline/task-11-*.png`，15 行 |
| `vcenter-audit.txt` | 原始盲扫记录（仅建表参考） |
| `task-0-center-baseline.out` | 基线门禁原始输出（rc 1，72 FAIL） |
| `task-0-center-baseline.json` | 同一次运行的 JSON（110 条） |
| `task-0-selftest-red.log` | 骨架阶段 `--selftest` rc 2 证据 |
| `README.md` | 本文件 |
