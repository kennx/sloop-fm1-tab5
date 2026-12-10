# 5F-1 子阶段门禁（Task 4B：soak / 截屏矩阵 / 参考文档改写）

- 日期：2026-12-10
- 分支：`feat/phase5f`（不合 `main`）
- 设备：Tab5 `/dev/ttyACM0`，FM-1 已接（`link=ready`，协议 v12），SD 已插
- 规格：`docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md` §7.1（菜单 `x=124..524`）/ §8.3 / §10.2
- 计划：`docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md` Task 4（后半）

## 1. 门禁 → 命令 → 结论

| # | 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|---|
| 1 | 构建（清理后） | `scripts/build.sh --clean` | rc 0，`warning:` 0 | `task-4-build-clean.log` |
| 2 | 构建（第二遍） | `scripts/build.sh` | rc 0，`warning:` 0（§5.5 的 kconfig 提示对未出现） | `task-4-build.log` |
| 3 | 烧录 | `scripts/flash.sh` | rc 0，3× `Hash of data verified.` | `task-4-flash.log` |
| 4 | host `knob` | `scripts/knob-test.sh` | rc 0；34 passed / 0 failed（含 `k=17` 页菜单 17 行矩形/命中/环绕/初值/Ctrl+TAB）+ view 2 passed | `task-4-host-knob.out` |
| 5 | host `sound` | `scripts/sound-test.sh` | rc 0；4 passed / 0 failed | `task-4-host-sound.out` |
| 6 | host `state` | `scripts/state-test.sh` | rc 0；71 passed / 0 failed | `task-4-host-state.out` |
| 7 | 设备导航 | `bash scripts/inject/nav.sh /dev/ttyACM0` | rc 0；**187 PASS / 0 FAIL**，末行 `WARN=0`；`LIVEHASH FA778AC7` 入口==出口；⑩ 单页作用域全矩阵 210/210 对；⑨ 壳/菜单像素全绿 | `task-4-nav.out` + 7 张 `inject-nav-…png` |
| 8 | 稳定性 soak | 硬复位 + 35s 后 `python3 scripts/soak.py /dev/ttyACM0 --duration 300 --interval 60` | rc 0；6 采样 / 1405 PASS / 0 FAIL；`internal_free` 66,695→66,471B、`internal_min` **62,624B ≥ 61,440B**；`xrun=0`；`duty_window` 最大 32.36%（上限 40%）；池往返 **Δ−12B / 单次最小 −40B**（≤128B） | `task-4-soak-pass.log` + `task-4-soak-pass.summary.txt` |
| 9 | 截屏矩阵（抽 3 页） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages seq,mixer,presets` | rc 0；6 条目 / 85 锚点 / **201 PASS / 0 FAIL**；每条目后 `LIVEHASH 1F7468F2` 不变、起点还原；另出 3 张 `<page>-menu.png`（菜单选中行/accent 条/未选中行/分隔带） | `task-4-matrix/`（PNG、`matrix.csv`、`matrix.log`、按页联系表） |
| 10 | 工具自测 `soak` | `python3 scripts/soak-selftest.py` | rc 0；源码级解析 `ui_menu.h`/`theme.h`/`shell_menu.h` + `console.c` 的 `UI MEM` 首行 | `task-4-selftest-soak.out` |
| 11 | 工具自测 `matrix` | `python3 scripts/screenshot_matrix.py --selftest` | rc 0；MATRIX 38 条目 / 15 页、壳 9 锚点、每页联系表、标题长度带判别 | `task-4-selftest-matrix.out` |
| 12 | 工具自测 `snapshot` | `python3 scripts/inject/snapshot-selftest.py` | rc 0；末行 `snapshot selftest OK` | `task-4-selftest-snapshot.out` |

## 2. 本任务改了什么

- `scripts/soak.py`：删组语义（`GROUP_PAGES`/`GROUPS`/`POOL_RT_REP`），改 `MENU_ORDER`（= `inject.NAV_ORDER`）
  + 代表页集合 + 最坏页对 `presets↔fm6p`；每轮一半 `UI <页名>` 直切、一半 `UI MENU OPEN → SEL <i> → KEY 0x3D`
  （`cycle()` 返回本轮精确 KEY 事件数，菜单路径 down/up 计入 `KEY STATS` 期望）；每次切页断言 `UI MEM`
  首行 `built=1 page=<页名>`；池往返 = 菜单开合 ×3 + 页往返，首末/单次下降 ≤128B；`--save-window` 与结论字段不变。
- `scripts/soak-selftest.py`：恢复源码级交叉校验（解析 `UI_MENU_LIST` 15 项顺序与 console 页名、`app_page_t`
  页 id、`theme.h` 壳几何、`shell_menu.h` 菜单几何、`console.c` 的 `UI MEM` 首行格式且无 GROUP 行），并保留
  soak 内部表一致性与 `switch()` 的 built=0 判别力；`rg "ui_nav|UI_GROUP_LIST" scripts/` 为 0。
- `scripts/screenshot_matrix.py`：`tab_anchors()` → `shell_anchors(page)`（壳底/底缘、播放键、⋮、标题文本区
  + 标题长度带、主/次状态区）；`GROUP_PAGES`/`GROUP_OF` 删除；联系表按页；`default` 条目另做一次页菜单截屏
  （`menu_anchors(page)` 按页名给选中行）；`--selftest` 改页断言与壳/菜单几何源码级校验；`len(MATRIX)==38` 不变。
- 参考文档：`docs/dev/reference/{scripts,verification-gates,console-and-injection}.md` 的导航/soak/矩阵段去组，
  补 `UI MENU` 逐字回显与 `UI MEM` 单页作用域口径。

## 3. 偏差与说明

- **soak 首跑一次 `xrun=1`**：硬复位后 30s 起的冒烟（`soak-summary-20261210-085354.txt`）在 t=1s 已是累计
  `xrun=1`（音频自启动计数，非增量）；按 §5.5 的「复位后不要立刻起跑」口径，再硬复位 + 35s 重跑即 `xrun=0`，
  通过轮为 `task-4-soak-pass.*`。首跑摘要保留为 `task-4-soak-xrun-fail.summary.txt`（失败证据不删）。
- **矩阵首跑 6 个锚点红**：⋮ 三点墨量实测 12 px，脚本把区域锚点参数误写成「阈值 16 / 容差 6」；改为
  「阈值 6 / 容差 16」（与 nav ⑨ 同口径）后重跑全绿。上表第 9 项是修正后的正式轮。
- **工具自测与设备证据分离**：`soak-selftest` 的源码级校验不依赖设备；设备轮次记录实际命令与读数。
- 深色/默认 palette 归一不在本任务（5F-2 Task 6）；矩阵仍按现行口径把 palette 归一到 4。

## 4. 证据清单

- `task-4-build-clean.log` / `task-4-build.log` / `task-4-flash.log`
- `task-4-host-{knob,sound,state}.out`
- `task-4-nav.out` + `inject-nav-20261210-083727-nav-{01-shell,04-panic-final,05-tab3-final,06-menu,07-tab-cycle,09-playing,09-shell}.png`
- `task-4-soak-pass.log` / `task-4-soak-pass.summary.txt` / `task-4-soak-xrun-fail.summary.txt`
- `task-4-matrix/`：`matrix.csv`、`matrix.log`、`{seq-drum,seq-default,seq-menu,mixer-default,mixer-muted,mixer-editing,mixer-menu,presets-default,presets-menu}.png`、`sheet-{seq,mixer,presets,all}.png`
- `task-4-selftest-{soak,matrix,snapshot}.out`
- `SHA256SUMS`（上述文件逐项）

> 人眼目检：`seq-default.png` / `mixer-default.png` / `presets-default.png` / `presets-menu.png` 已逐张读取检查
> ——壳（▶/⋮/标题/双行状态）与页面区无花屏、撕裂、错位或缺色；菜单 15 页 + Undo/Redo 完整、PRESETS 行选中。

## 5. Task 6B 复跑（UI MEM 组断言 → 单页口径，2026-12-10）

- 分支：`feat/phase5f`；设备：Tab5 `/dev/ttyACM0`，FM-1 已接（`link=ready`，协议 v12），SD 已插。
- 固件：`scripts/build.sh` rc 0 → `scripts/flash.sh` rc 0（`Hash of data verified`），未改固件。
- 脚本：`scripts/inject/inject.py` 的 `mem["groups"]`/`head["group"]` 断言全部改为单页作用域
  （当前页 `built` / `delta>0` / `est` 不变；源页/兄弟页 `unbuilt`；`build_ms` 改读页行；
  `UI MEM` 解析器删除组行）；`scripts/soak-selftest.py` 的 GROUP 行缺席检查改为正则。
  `rg 'groups"\]|\["group"\]|UI MEM GROUP' scripts/` = **0**。

| 场景 | 命令 | PASS / FAIL / WARN | 结论 |
|---|---|---|---|
| device | `scripts/inject/device.sh /dev/ttyACM0` | 141 / 3 / 0 | FAIL：仅 `UI TAB/SUB` 已删（见下） |
| params | `scripts/inject/params.sh /dev/ttyACM0` | 379 / 0 / 0 | PASS |
| song | `scripts/inject/song.sh /dev/ttyACM0` | 477 / 4 / 0 | FAIL：仅 `UI TAB/SUB` 已删（见下） |
| store | `scripts/inject/store.sh /dev/ttyACM0` | 928 / 0 / 1 | PASS（WARN=DI-68 LIVEHASH 残余漂移） |
| synth | `scripts/inject/synth.sh /dev/ttyACM0` | 791 / 1 / 0 | FAIL：横幅 accent 像素（与组无关，见下） |
| sys | `scripts/inject/sys.sh /dev/ttyACM0` | 353 / 3 / 0 | FAIL：仅 `UI TAB/SUB` 已删（见下） |
| nav（回归） | `scripts/inject/nav.sh /dev/ttyACM0` | 192 / 0 / 0 | PASS；⑩ 单页全矩阵 210/210 |
| mixer（回归） | `scripts/inject/mixer.sh /dev/ttyACM0` | 307 / 0 / 0 | PASS |
| sound（回归） | `scripts/inject/sound.sh /dev/ttyACM0` | 428 / 0 / 0 | PASS |

### 5.1 残留红（与 `UI MEM` 组断言无关，本任务未改判据）

- **`UI TAB/SUB` 已由 5F Task 3（D6）删除**：device ③、song ①/⑨、sys ② 仍按旧组签/子签断言，
  设备统一回 `UI ERR tab_removed`（非零）。
  - device：`UI TAB SYS` / `UI SUB 1` / `UI SUB 2` → 均为 `UI ERR tab_removed`。
  - song：`UI TAB song` / `UI SUB 0` / `UI TAB FILE` / `FILE 组两页（PRESETS）` → `UI ERR tab_removed`。
  - sys：`UI TAB sys` / `UI SUB 0` / `UI SUB 2` → `UI ERR tab_removed`。
- **synth ② 横幅「不再有 accent 字」**：`sloop_go_dark` 默认 palette 下 `UI_ACCENT == TRACK1`
  （24,204,112），「Stored」绿字与 accent 同色，旧判据（accent 像素 <10）恒红；实测 225 px，
  与 `② 横幅 Stored on the FM-1（绿字）` 的 225 px 同源。证据：`task-6b-synth-dsyn-store-stored.png`。
  该口径属 5F-2 默认 palette 归一（readme §3 已注明不在 5F-1 任务内）。
- `step_edit` ⑦ 仍为操作员待办，本任务未跑、不计 PASS。

### 5.2 证据

- `task-6b-{device,params,song,store,synth,sys,nav,mixer,sound}.log`（串口原始 transcript）
- `task-6b-{device,params,song,store,synth,sys,nav,mixer,sound}.out`（脚本 PASS/FAIL 摘要）
- `task-6b-synth-dsyn-store-stored.png`（synth ② 残留红的帧）

## 6. Task 6C 复跑（最后四处旧导航断言 + synth 横幅判别力，2026-12-10）

- 分支：`feat/phase5f`；设备：Tab5 `/dev/ttyACM0`，FM-1 已接（`link=ready`，协议 v12），SD 已插。
- 固件：**未改**、未重烧（沿用 5F-1 Task 4B/6B 的构建）；本任务只改 `scripts/inject/inject.py`。
- 导航：`device` / `song` / `sys` 的四处 `UI TAB/SUB` 旧断言改为菜单语义（`menu_land_check`：
  `UI MENU OPEN` 17 项 → 选中行 → `KEY 0x3D` 落页 → 菜单关闭 → `UI MENU SEL 17` 越界令牌），
  并各自保留/新增 `UI MEM built=1 page=<页名>`。`nav` ⑥ 的「恒回 `tab_removed`」组按任务保留。
  `rg "UI TAB|UI SUB" scripts/inject/inject.py` 只剩 nav 的那组断言与其 docstring。
- synth 横幅：`sloop_go_dark` 下 `UI_ACCENT == 轨 1（#1ECC70）`，旧判据（`C_ACCENT` 像素缺席）
  失去判别力。子检前后用 R23 helper 临时归一 `palette=MONO`（accent=黄 / 轨 1=绿）：
  同一横幅判 `MONO` 的 `GREEN` 存在（240 px）与 `ACCENT` 缺席（0 px），随后还原入口档并
  **`persist=True` 落盘**——场景在子检后立刻硬复位，不落盘会把 MONO 带回下一次启动
  （首轮实测：复位后 ④ 的 accent 锚点全成 MONO 黄）。容差与阈值未动。
- 时序去抖（偏差，见 §6.1）：`① ①b 前重传` 的 `TAP Play on 1` 在 `SMP JOB state=ok` 后
  立即点击，页面下一拍才把状态行写成 `IMPORT OK`，会把刚写的 `PLAY ON 1` 覆盖；
  在 `wait_sample_job` 后补 2 个 UI tick 再点击。断言文本不变。

| 场景 | 命令 | PASS / FAIL / WARN | 结论 |
|---|---|---|---|
| device | `scripts/inject/device.sh /dev/ttyACM0` | 155 / 0 / 0 | PASS |
| song | `scripts/inject/song.sh /dev/ttyACM0` | 490 / 0 / 0 | PASS |
| sys | `scripts/inject/sys.sh /dev/ttyACM0` | 369 / 0 / 0 | PASS |
| synth | `scripts/inject/synth.sh /dev/ttyACM0` | 798 / 0 / 0 | PASS（§6 横幅子检 240 px / 0 px） |
| store（回归） | `scripts/inject/store.sh /dev/ttyACM0` | 928 / 0 / 0 | PASS；本轮 DI-68 残余漂移未出现（WARN 只在出现时记录，非放宽） |

### 6.1 偏差与说明

- `synth` 首跑 10 红：MONO 子检后只改了 RAM 调色板，紧接着的硬复位把 1s 静默窗口写下的
  MONO 带回启动，后续 ④ 像素锚点全按 SLOOP GO 深色期望而实测 MONO 黄。改为还原时
  `persist=True` 即全绿（`task-6c-synth.log` 为最终绿轮）。
- `①b 前提` 的 `Play on 1` 在两次复跑中命中同一条状态行竞态（回显
  `status="IMPORT OK"`）；按上条加 2 tick 等待后稳定（不删/不放宽断言）。
- `step_edit` ⑦ 仍为操作员待办，本任务未跑、不计 PASS。

### 6.2 证据

- `task-6c-{device,song,sys,synth,store}.log`（串口原始 transcript）
- `task-6c-{device,song,sys,synth,store}.out`（脚本 PASS/FAIL 摘要）
- `task-6c-synth-dsyn-store-stored-mono.png`（MONO 档横幅：绿字存在、accent 缺席）
