# 阶段 5F（新壳 + 主题 + 字体）实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
> 子代理驱动、**无 worktree**、每任务 push；分支 `feat/phase5f`（从 `dev` 拉，只合回 `dev`，不合 `main`）。
> **状态：已收口（机器侧，2026-12-10）**；复选框按证据回填，未命中项见文末「回填缺口」。
> **复选框回填（2026-12-10）**：Task 0–16 按 docs/dev/verify/5-pf* 与 git log 的证据回填；未命中项见文末「回填缺口」。

**Goal:** 把 5B–5E 挂在旧两行页签条上的 15 页一次性换到 Sloop Go 式单条 72px 壳：左上播放/停止 + `⋮` 页菜单、页标题、右侧链路/执行端/队列状态；生命周期改单页作用域；默认换 SLOOP GO 深/浅主题与 JetBrains Mono 三档字体；页眉做审计与局部归一，机器门禁沿用 5E-7 全量口径。

**Architecture:** 新纯数据表 `ui_menu.h` 成为「菜单顺序 = TAB 轮转」的唯一来源（`UI MEM` 逐页行按注册序保持不变）；`ui.c` 用 6 个壳对象替换 17 个页签对象；菜单是打开即建、关闭即删的单对象自绘浮层；`show_page()` 改为「建目标 → 切 → 销毁其它所有已建页」；主题在 `theme_derive.h` 新增 SLOOP GO 两档、`palette` 扩到 0..6；字体由 `scripts/gen-fonts.sh` 用固定版本 `lv_font_conv` 生成 C 源入库，`lv_font_montserrat_16` 只作 `LV_SYMBOL_*` fallback。

**Tech Stack:** ESP-IDF 5.5.5 / LVGL 9 / 既有 `sloop_ui`、`sloop_state`、`sloop_store`、`fm1_ctrl`；`npx lv_font_conv@1.5.3`（仅生成期）；Pillow/pyserial（脚本）。

**Spec:** `docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`（D1–D10、布局、预算、验证）；ADR-018 `docs/design/018-shell-menu-single-page-scope.md`（架构决策；实测数字待回填）。

**分支与基线：** `dev` HEAD = `b2f4e23`（2026-12-10，工作树干净）；`feat/phase5f` 从它拉出。

## Global Constraints

- **只改该改的**：页面数据边界不变（只认 AppState + EditCmd）；不 include 引擎私有头、不拼 SysEx、不做文件 I/O。
- **坐标不动**：页面区原点 y=72；15 页页内布局与既有 TAP 坐标不动；§7.2 的页眉横移是唯一例外，且需与脚本同 Task 更新。
- **池预算**：单页不变量 `base + est(源页) + est(目标页) + 4,096 ≤ 63,120`；最大不同页对 23,040B；est 只降不升；壳/菜单 est 各 ≤2,048B（⚠️ 5F-1 实测回填）。
- **页 id / 页名不变**：`APP_STATE_PAGES=24`、15 个注册页、`UI <页名>`/别名/`UI ERR` 令牌不变；页 id 不重编号。
- **`TAP` y<72 仍 miss**：壳与菜单只经 `UI MENU`、`UI CLICK`、`KEY` 注入；不得把壳塞进页面 hit-test。
- **AGENTS.md ≤32,768B**：本阶段落新目录/脚本时先腾字节再改 §3/§5.1；每次编辑后 `wc -c AGENTS.md`。
- **提交格式 AGENTS §7.2**：`<type>(<模块路径>): <中文祈使摘要>`；body 只含 `[Motivation]/[Change_Set]/[Impact_AST]/[Infra_State]`；代码与文档按逻辑单元分提。
- **无人值守纪律**：不物理拔插 USB、不按 FM-1 面板；需要人手的 Step 标 `[人测]`，只计 pending，不计 PASS。
- **旧断言不先删**：先让固件新入口（`UI MENU`）可用，再改 `inject.py`，再 `nav.sh`/`soak.py`/矩阵；每个子阶段末尾有独立门禁 Task。
- **构建不依赖 node**：生成的字体 C 入库；`scripts/gen-fonts.sh` 只在需要重生成/校验时用 node。

## Review Focus

1. **单页作用域的最坏页对**：PRESETS 12,800 + FM6P 10,240；期望切页日志 `池剩余 ≥4,096`、`UI MEM built=1`、72 对全矩阵通过。（Task 3/4）
2. **菜单浮层泄漏/遮挡**：打开建、关闭删；期望开合 50 次 `pool_free` 回到原值（±128B），面板外点击不透传页面。（Task 2/6）
3. **主题探针漂移**：手抄 rgb565 值改为 `theme_colors.json`；期望矩阵/SYSTEM/STORE 场景在 0..6 + side theme 下不自相矛盾。（Task 5/6/7）
4. **等宽字裁字**：20/28 档比 Montserrat 宽；期望 `font-metrics.py` 全过、15 页截屏无截断、关键 label 文本锚点在盒内。（Task 9/11）
5. **注入面 123 处漂移**：`UI TAB/SUB` 删除后旧脚本必须硬失败；期望 `grep -rn "UI TAB\|UI SUB" scripts` 只剩注释/0，nav/soak/matrix 新断言全绿。（Task 4/12/13）

---

## 5F-1 壳 + 页菜单 + 单页作用域 + 注入面

### Task 0: 页序纯数据表 `ui_menu.h`（菜单 = TAB = UI MEM）

**Files:**
- Create: `firmware/components/sloop_ui/src/ui_menu.h`
- Modify: `firmware/components/sloop_ui/include/sloop_ui.h`（`sloop_ui_page_order_next` 的注释/语义）
- Modify: `firmware/components/sloop_ui/src/ui.c`（`sloop_ui_page_order_next` 改为查新表）
- Modify: `firmware/components/sloop_ui/test/knob_test.c`、`scripts/knob-test.sh`（页序用例）

**Interfaces:**
- Produces: `#define UI_MENU_LIST(X)`，每项 `X(页 id, 菜单全名, console 页名)`；`UI_MENU_COUNT`；`ui_menu_page_at(n)` / `ui_menu_index_of(page)`。
- 顺序：SEQ, LIVE, PATTERNS, SONG, SOUND, MIXER, SAMPLE, DSYN, FM6P, TOOLS, PROJECTS, PRESETS, SYSTEM, DEVICE, RECORDER。

- [x] **Step 1:** 在 `knob_test.c` 写失败用例：15 项顺序逐项等于上表；`sloop_ui_page_order_next()` 从每页走到下一项、RECORDER→SEQ；无重复页 id。
- [x] **Step 2:** 跑 `scripts/knob-test.sh`，确认因 `ui_menu.h` 不存在/顺序不一致而失败。
- [x] **Step 3:** 新建 `ui_menu.h`（纯数据、无 LVGL）并让 `sloop_ui_page_order_next()` 只查它；删除 `sloop_ui.h` 里旧的页序硬编码注释。
- [x] **Step 4:** Verify: `scripts/knob-test.sh` rc 0；`scripts/build.sh` 两遍 0 警告；`rg "MIXER→SOUND→TOOLS" firmware/` 无命中。
- [x] **Step 5:** Commit: `feat(components/sloop_ui): 5F 页序表统一菜单与 TAB 顺序`。

**Verification:** `scripts/knob-test.sh`、`scripts/build.sh`（两遍）均 rc 0。

**Commit:**
```
feat(components/sloop_ui): 5F 页序表统一菜单与 TAB 顺序

[Motivation]
菜单、TAB 轮转与 UI MEM 行序需要同一张纯数据表，避免三份顺序漂移。

[Change_Set]
- 新建 ui_menu.h（15 页顺序 + 菜单全名 + console 页名）
- 修改 ui.c 的 sloop_ui_page_order_next 只查该表
- 修改 knob_test.c / knob-test.sh 的页序断言

[Impact_AST]
- 新增 UI_MENU_LIST / UI_MENU_COUNT / ui_menu_page_at / ui_menu_index_of
- 依赖链：ui.c → ui_menu.h；knob-test 同源编译

[Infra_State]
无
```

**Evidence:** `firmware/build/verify/` 的 knob-test/build 日志；门禁证据在 Task 4 晋升。

### Task 1: 壳对象（播放/停止 + 页标题 + 双行状态）

**Files:**
- Modify: `firmware/components/sloop_ui/src/ui.c`（`create_tab_bar` → `create_shell`；`refresh_tabs` → `refresh_shell`）
- Modify: `firmware/components/sloop_ui/src/theme.h`（壳矩形/`UI_SHELL_H` 别名/状态色角色）
- Modify: `firmware/components/sloop_ui/include/sloop_ui.h`（壳内部声明，如需要）
- Modify: `firmware/components/sloop_ui/src/page_live.c` 或 `ui.c`（抽出 `ui_transport_cmd(bool play)`，Live 与壳共用）

**Interfaces:**
- Produces: `static bool create_shell(void)`；`static void refresh_shell(void)`；`static void ui_transport_toggle(void)`；`static const char *ui_shell_primary(char *buf, size_t n, const app_state_t *st, bool *error)`；`static const char *ui_shell_secondary(char *buf, size_t n, const app_state_t *st, uint8_t layer)`。
- 壳对象：bar、播放、菜单按钮（本 Task 只建按钮，菜单浮层在 Task 2）、标题、主状态、次状态 = 6 个。

- [x] **Step 1:** 在 `theme.h` 定义 §7.1 的矩形常量与 `UI_SHELL_H`（= `UI_TAB_BAR_H`），保留 `UI_TAB_BAR_H` 供 15 页使用。
- [x] **Step 2:** 在 `ui.c` 用 6 个对象建壳：播放/菜单按钮为无样式自绘 `lv_obj`（`DRAW_MAIN` 画 ▶/■/三点），标题/状态为 label；组签/子签对象不再创建，`UI TAB/SUB` 的程序化路径暂时保留（`refresh_shell` 不碰它们）。
- [x] **Step 3:** 实现播放/停止动作：`playing` 取 `sloop_ui_transport_active()`（或 `state_copy.playing`），点击发 `CMD_STOP`/`CMD_PLAY`；与 Live 页 PLAY/STOP 共用同一个 helper。
- [x] **Step 4:** 实现状态文案（§7.3），层键提示并入次状态；`sloop_ui_theme_apply`/`sloop_ui_start` 改刷壳而不是页签。
- [x] **Step 5:** Verify: 构建两遍 0 警告；烧录后 `SCR` 截图见左簇/标题/右状态；`UI seq` 后标题=SEQ；`UI live` 点播放后图标变 ■。
- [x] **Step 6:** Commit: `feat(components/sloop_ui): 用 72px 壳替换两行页签条`。

**Verification:** `scripts/build.sh`、`scripts/flash.sh`、`scripts/screenshot.py`；截图暂存 `build/verify/`。

**Commit:**
```
feat(components/sloop_ui): 用 72px 壳替换两行页签条

[Motivation]
15 页已全部换成 Sloop Go 版式，顶部两行页签是最后一段阶段 4 结构。

[Change_Set]
- ui.c：create_shell / refresh_shell / 播放停止动作 / 双行状态
- theme.h：壳矩形与 UI_SHELL_H 别名
- page_live.c：抽出与壳共用的播放停止 helper

[Impact_AST]
- 新增 create_shell / refresh_shell / ui_transport_toggle / ui_shell_primary / ui_shell_secondary
- 页面区原点 UI_TAB_BAR_H=72 不变

[Infra_State]
无
```

**Evidence:** `build/verify/` 的壳截图（SEQ/LIVE 各一）。

### Task 2: 页菜单浮层 + `UI MENU` + 键盘

**Files:**
- Create: `firmware/components/sloop_ui/src/shell_menu.{h,c}`（单对象自绘、命中、选中、动作）
- Modify: `firmware/components/sloop_ui/src/ui.c`（壳菜单按钮回调、模态路由、切页前关闭）
- Modify: `firmware/components/sloop_ui/include/sloop_ui.h`（`sloop_ui_menu_*` 公共入口）
- Modify: `firmware/components/sloop_ui/src/input_map.h`（`ACT_MENU_TOGGLE` + SEL 层 `Ctrl+TAB`）
- Modify: `firmware/components/sloop_ui/src/input.c`（菜单键路由优先于页面）
- Modify: `firmware/main/console.c`（`UI MENU`）
- Modify: `firmware/components/sloop_ui/test/knob_test.c`、`scripts/knob-test.sh`

**Interfaces:**
- Produces: `sloop_ui_menu_open/close/toggle/select/next/prev/stat`；`bool sloop_ui_menu_active(void)`；console `UI MENU` 无参 `UI MENU open=<0|1> sel=<n> page=<name> items=17`。
- 菜单矩形/行索引见 Spec §7.1；UNDO/REDO 行调用 Sequencer 第二行同一动作（`page_seq_roll_action` 或抽出的状态级入口）。

- [x] **Step 1:** 在 `knob_test.c` 写失败用例：菜单 17 行矩形、sel 环绕、`ui_menu_index_of(page)` 初值、`Ctrl+TAB` 绑定唯一性。
- [x] **Step 2:** 实现 `shell_menu.c`：单对象 `DRAW_MAIN` 画面板/行/分隔/选中态；`open` 建对象、`close` 删；行点击/`ENTER` 先 close 再 `show_page`。
- [x] **Step 3:** 接壳菜单按钮与 `Ctrl+TAB`（`ACT_MENU_TOGGLE`）；菜单打开时 ↑/↓/ENTER/ESC 由壳先消费，页面不收；`TAB` 关菜单并按新序轮转。
- [x] **Step 4:** console `UI MENU [OPEN|CLOSE|SEL <0..16>|NEXT|PREV]`：无参打印固定格式；越界/未开回 `UI ERR menu (<closed|invalid|lock_timeout>)`。
- [ ] **Step 5:** Verify: `scripts/knob-test.sh` rc 0；构建两遍 0 警告；烧录后 `UI MENU OPEN`→`SEL 5`→`ENTER` 落在 MIXER；`UI MENU OPEN`+`SCR` 菜单截图；开合 50 次 `UI MEM pool_free` 差 ≤128B。
- [x] **Step 6:** Commit: `feat(components/sloop_ui): 单对象页菜单与 UI MENU 注入面`。

**Verification:** `scripts/knob-test.sh`、`scripts/build.sh`、`scripts/flash.sh`、设备 `UI MENU` 序列 + `SCR`。

**Commit:**
```
feat(components/sloop_ui): 单对象页菜单与 UI MENU 注入面

[Motivation]
壳需要 Sloop Go 式的 ⋮ 页菜单，并把 15 页 + Undo/Redo 收进一屏。

[Change_Set]
- 新建 shell_menu.c/h（单对象自绘、命中、选择、动作）
- ui.c：菜单按钮/模态路由/切页前关闭
- input_map.h/input.c：Ctrl+TAB 与菜单键消费
- console.c：UI MENU 子命令
- knob_test.c：菜单几何/环绕/绑定用例

[Impact_AST]
- 新增 sloop_ui_menu_* / sloop_ui_menu_active
- 新增 ACT_MENU_TOGGLE；TAB 语义不变

[Infra_State]
无
```

**Evidence:** 菜单打开/选中/关闭截图；开合 50 次 `UI MEM` 日志。

### Task 3: 单页作用域 + 删除组 API + `UI MEM` 新口径

**Files:**
- Modify: `firmware/components/sloop_ui/src/ui.c`（`destroy_group_pages` → `destroy_all_pages`；`show_page`）
- Modify: `firmware/components/sloop_ui/include/sloop_ui.h`（删 `SLOOP_UI_GROUPS`/`sloop_ui_group_stat_t`/group API；pool stats 字段）
- Modify: `firmware/components/sloop_ui/src/ui_nav.h`（删除；`UI_W/UI_H` 移到 `theme.h`）
- Modify: `firmware/components/sloop_ui/src/theme.h`
- Modify: `firmware/main/console.c`（`UI MEM` `page=`、删 GROUP 行；`UI TAB/SUB` → `UI ERR tab_removed`）
- Modify: `firmware/components/sloop_ui/test/{knob_test.c,sound_test.c}`、`firmware/components/sloop_state/test/state_test.c`（编译/断言）

**Interfaces:**
- Produces: `static void destroy_all_pages(uint8_t keep)`；`sloop_ui_pool_stats_t` 无组字段；`UI MEM ... page=<name>`；`UI TAB|SUB` 回 `UI ERR tab_removed`。

- [x] **Step 1:** 改 `show_page()`：同页已建直接返回；否则 `ensure_page_built`→隐藏全部→`destroy_all_pages(page)`；失败也回收半成品；`sloop_ui_rebuild_all` 改「删全部→重建当前」。
- [x] **Step 2:** 删除组表/组生命周期/组统计：`SLOOP_UI_GROUPS`、`sloop_ui_group_stat_t`、`sloop_ui_group_count/name/group_select/sub_select`、`s_group*` 状态；`UI_W/UI_H` 移入 `theme.h`，删除 `ui_nav.h` 引用。
- [x] **Step 3:** `UI MEM` 首行 `group=`→`page=<console 页名>`；删 `UI MEM GROUP` 循环；`UI TAB/SUB` 分支改回 `UI ERR tab_removed`（不再解析组/下标）。
- [x] **Step 4:** 修 host 测试：`knob-test` 的 15 页断言去组；`sound-test`/`state-test` 的 `SLOOP_UI_GROUPS`/group API 引用清零；`rg "sloop_ui_group|SLOOP_UI_GROUPS|UI_GROUP_LIST" firmware/ scripts/` = 0（历史文档除外）。
- [x] **Step 5:** Verify: 构建两遍 0 警告；`knob-test`/`sound-test`/`state-test` rc 0；烧录后 `UI MEM` 无 GROUP 行、`built=1`、`page=seq`；`UI TAB EDIT`/`UI SUB 0` 回 `UI ERR tab_removed`。
- [x] **Step 6:** Commit: `refactor(components/sloop_ui): 生命周期改单页作用域并移除组 API`。

**Verification:** `scripts/build.sh`、`scripts/knob-test.sh`、`scripts/sound-test.sh`、`scripts/state-test.sh`、`scripts/flash.sh` + 设备命令。

**Commit:**
```
refactor(components/sloop_ui): 生命周期改单页作用域并移除组 API

[Motivation]
菜单导航不再有组；单页作用域把切页峰值从「组 Σ + 目标页」降到「两页」。

[Change_Set]
- ui.c：destroy_all_pages / show_page / rebuild_all
- sloop_ui.h / ui_nav.h / theme.h：删组类型与 API，移动 UI_W/UI_H
- console.c：UI MEM page=、删 GROUP 行、UI TAB/SUB 回 tab_removed
- host 测试同步

[Impact_AST]
- 删除 SLOOP_UI_GROUPS / sloop_ui_group_stat_t / sloop_ui_group_*
- 新增 destroy_all_pages；pool stats 删 group 字段
- UI MEM 首行 group= 改 page=

[Infra_State]
无
```

**Evidence:** `UI MEM` 前后对照（built=1、无 GROUP 行）、`UI ERR tab_removed` transcript。

### Task 4: 脚本导航面改写 + 5F-1 子阶段门禁

**Files:**
- Modify: `scripts/inject/inject.py`（导航几何/`UI MENU`/`UI MEM`/⑨⑩）
- Modify: `scripts/inject/nav.sh`（注释与场景说明）
- Modify: `scripts/inject/device.sh`（注释）
- Modify: `scripts/soak.py`（页表/代表页/菜单开合/`UI MEM`）
- Modify: `scripts/screenshot_matrix.py`（`shell_anchors`、去组联系表）
- Modify: `docs/dev/reference/{console-and-injection,scripts,verification-gates}.md`（导航段）
- Create: `docs/dev/verify/5-pf-<日期>/task-4-*`（证据目录）

**Interfaces:**
- Consumes: Task 0–3 的 `UI_MENU_LIST`、`UI MENU`、`UI MEM page=`、单页作用域。
- Produces: 脚本侧 `MENU_ORDER`/`MENU_*` 几何；`nav_state_fields` 不变；矩阵 `shell_anchors(page)`。

- [x] **Step 1:** `inject.py`：删 `UI_GROUP_NAMES`/`group_tab_*`/`sub_tab_probe`；加菜单几何/helper；`NAV_ORDER` 改 D5 顺序；`run_nav` ⑥ 改 `UI MENU`（开/选/关/越界），⑨ 改壳/菜单像素，⑩ 改 72 对页有序对 + `built≤1`；`UI MEM` 正则去 GROUP。
- [x] **Step 2:** `nav.sh` 注释、`device.sh` 注释、`soak.py` 页表/`GROUPS`→`MENU_ORDER`/每轮菜单开合、`screenshot_matrix.py` 的 `tab_anchors`→`shell_anchors` 与去组联系表。
- [x] **Step 3:** 更新 `console-and-injection.md`（`UI TAB/SUB` 行改 `UI MENU` + `tab_removed`、`UI MEM` 新格式、`TAP` 壳/菜单说明）、`scripts.md`（nav/soak/matrix 覆盖段）、`verification-gates.md`（导航行去组）。
- [x] **Step 4:** Verify（5F-1 门禁）：`scripts/build.sh --clean && scripts/build.sh`；`scripts/flash.sh`；`scripts/knob-test.sh`/`sound-test.sh`/`state-test.sh`；`bash scripts/inject/nav.sh`；`python3 scripts/soak.py PORT --duration 300 --interval 60`；`python3 scripts/screenshot_matrix.py PORT --pages seq,mixer,presets`。
- [x] **Step 5:** 证据晋升 `docs/dev/verify/5-pf-<日期>/task-4-*` + `verification-log.md` 登记；Commit: `test(docs/dev): 5F-1 壳与菜单的导航门禁`。

**Verification:** 上述命令全部 rc 0；`UI MEM` 无 GROUP 行、`built≤1`；`nav.sh` 末行 PASS；矩阵目标页全绿。

**Commit:**
```
test(docs/dev): 5F-1 壳与菜单的导航门禁

[Motivation]
UI TAB/SUB 删除后，导航注入面必须围绕 UI MENU 与单页作用域重建。

[Change_Set]
- inject.py：菜单几何、NAV_ORDER、⑥⑨⑩、UI MEM 正则
- nav.sh/device.sh：注释与场景说明
- soak.py：菜单开合与单页代表页
- screenshot_matrix.py：shell_anchors、去组联系表
- 参考文档导航段 + 5F-1 证据

[Impact_AST]
- 脚本 API：MENU_* / shell_anchors；NAV_GROUP_PAGES 删除
- 场景断言：UI TAB/SUB → UI MENU；组有序对 → 页有序对

[Infra_State]
无（证据目录新增）
```

**Evidence:** `docs/dev/verify/5-pf-<日期>/task-4-*`（readme、日志、PNG、SHA256SUMS）。

---

## 5F-2 主题

### Task 5: SLOOP GO 深/浅调色板 + settings 0..6 + SYSTEM COLOR

**Files:**
- Modify: `firmware/components/sloop_ui/src/theme_derive.h`（新增 SLOOP GO 表/派生）
- Modify: `firmware/components/sloop_ui/src/theme.h`（角色注释/默认说明）
- Modify: `firmware/components/sloop_ui/src/ui.c`（`sloop_ui_theme_apply` 分支）
- Modify: `firmware/components/sloop_ui/src/page_system.c`（COLOR 循环 0..6 + side theme 7）
- Modify: `firmware/components/sloop_core/include/sloop_store.h`（`SLOOP_SETTINGS_PALETTES 7` + 默认常量）
- Modify: `firmware/components/sloop_core/src/settings_tab5.c`（默认 5、clamp 0..6）
- Modify: `firmware/components/sloop_state/src/cmd.c`（clamp）、`firmware/components/sloop_state/test/{state_test.c,stub_engine.c}`
- Modify: `firmware/components/sloop_ui/test/knob_test.c`（色表用例）

**Interfaces:**
- Produces: `#define SLOOP_SETTINGS_PALETTES 7u`、`#define SLOOP_SETTINGS_PALETTE_DEFAULT 5u`；`ui_theme_derive_sloop_go(bool light, ui_theme_t *out)`；palette 5/6 名称 `SLOOP GO`/`SLOOP GO LIGHT`。

- [x] **Step 1:** 写失败用例：`palette` 0..6 全部接受、7 钳到 6；无对象默认 5；0..4 仍映射 FM-1 五色；5/6 的 8 角色与 4 轨色逐项等于 Spec §5。
- [x] **Step 2:** 在 `theme_derive.h` 加 SLOOP GO 两档表与派生；`ui_theme_apply` 按 5/6 选档；side theme 仍优先（`theme_on && theme_valid`）。
- [x] **Step 3:** 扩 `SLOOP_SETTINGS_PALETTES` 与默认；`settings_tab5.c` 无对象默认 5；`cmd.c`/stub/state 测试同步；旧值 0..4 不改写。
- [x] **Step 4:** SYSTEM COLOR 循环 0..6（side theme 有效时第 7 项）；`k_palette_names` 加两档；`SYS_COLOR_Y` 布局与命中不变。
- [x] **Step 5:** Verify: `state-test`/`knob-test`/`settings-test`（或对应）rc 0；构建两遍 0 警告；烧录后 `STORE SETTINGS INFO` palette=5；SYSTEM 切 5/6/4 的 `SCR` 各一张；重启后保持。
- [x] **Step 6:** Commit: `feat(components/sloop_ui): 新增 SLOOP GO 深浅调色板与默认值`。

**Verification:** host 测试、构建、烧录、`STORE SETTINGS INFO`、三张主题截图。

**Commit:**
```
feat(components/sloop_ui): 新增 SLOOP GO 深浅调色板与默认值

[Motivation]
5F 的默认外观换成 Sloop Go；FM-1 五色与 side theme 仍需保留。

[Change_Set]
- theme_derive.h：SLOOP GO dark/light 表与派生
- theme.h/ui.c：应用分支
- page_system.c：COLOR 0..6 + side theme 7
- sloop_store.h/settings_tab5.c/cmd.c：palette 7 档、默认 5
- host 测试

[Impact_AST]
- SLOOP_SETTINGS_PALETTES 5→7；SLOOP_SETTINGS_PALETTE_DEFAULT=5
- 旧 settings 0..4 原样有效；无对象默认 5

[Infra_State]
无（settings 对象格式不变）
```

**Evidence:** 三张主题截图 + `STORE SETTINGS INFO` + 重启前后。

### Task 6: 像素探针同源化（`theme_colors.json`）

**Files:**
- Create: `scripts/gen-theme-colors.py`（从 `theme_derive.h`/新表生成 rgb565 量化值）
- Create: `scripts/theme_colors.json`（入库）
- Modify: `scripts/inject/inject.py`（`C_*` 改为读 JSON；`set_palette()` 归一/还原）
- Modify: `scripts/screenshot_matrix.py`（读 JSON；矩阵开局归一 palette=5、theme_on=0，收尾还原）
- Modify: `docs/dev/reference/scripts.md`、`scripts/requirements.txt`（如需要）

**Interfaces:**
- Produces: `theme_colors.json` 结构 `{"palettes":{"mono":{...}}, "sloop_go_dark":{...}, ...}`，值 = `[r,g,b]`（rgb565 量化后）；`inject.colors(palette)` / `inject.set_palette(session, name)`。
- `gen-theme-colors.py --check` 与 C 表逐项一致（rc 0/非 0）。

- [x] **Step 1:** 写生成器：解析 `theme_derive.h` 的 SLOOP GO/FM-1 表（`ui_rgb565` 量化规则同 C），输出 JSON；`--check` 重新生成并比对。
- [x] **Step 2:** `inject.py` 的 11 个 `C_*` 常量改为按当前 palette 从 JSON 取；加 `set_palette()`（`STORE SETTINGS SET palette n` + `theme_on 0/1`）与收尾还原。
- [x] **Step 3:** `screenshot_matrix.py` 开局归一到 SLOOP GO 深色（palette=5、theme_on=0），`shell_anchors`/页面锚点全用 JSON；`--selftest` 用 JSON。
- [x] **Step 4:** Verify: `python3 scripts/gen-theme-colors.py --check` rc 0；`python3 scripts/screenshot_matrix.py --selftest` rc 0；`python3 scripts/inject/inject.py --selftest`（若有）/`snapshot-selftest.py` rc 0；`rg "C_YELLOW = \(224" scripts/` 无命中。
- [x] **Step 5:** Commit: `test(scripts): 像素探针改由主题表生成`。

**Verification:** 生成器 `--check`、矩阵/注入离线自测 rc 0；设备 `sys.sh` 与矩阵在 palette=5 下绿。

**Commit:**
```
test(scripts): 像素探针改由主题表生成

[Motivation]
主题新增两档后，手抄的 rgb565 探针值无法维护且容易假绿。

[Change_Set]
- 新建 gen-theme-colors.py + theme_colors.json
- inject.py 的 C_* 改读 JSON + set_palette
- screenshot_matrix.py 读 JSON 并归一主题
- 参考文档

[Impact_AST]
- 脚本常量 C_* 改为运行时颜色表；新增 colors()/set_palette()
- 探针判据不变，来源唯一

[Infra_State]
新增生成物 scripts/theme_colors.json（入库）
```

**Evidence:** `gen-theme-colors.py --check` 日志、矩阵自测日志。

### Task 7: 5F-2 子阶段门禁

**Files:**
- Create: `docs/dev/verify/5-pf-<日期>/task-7-*`
- Modify: `docs/dev/verification-log.md`

**Interfaces:** Consumes Task 5–6。

- [x] **Step 1:** 构建两遍 + 烧录；`scripts/state-test.sh`、`scripts/knob-test.sh`、`scripts/sound-test.sh`。
- [x] **Step 2:** 设备 `UI system` + `TAP` 切 0..6/side theme；`SCR` 七张；`sys.sh` rc 0。
- [x] **Step 3:** `python3 scripts/screenshot_matrix.py PORT`（38 条目，深色默认）rc 0。
- [x] **Step 4:** 证据晋升 + `verification-log.md` 登记；Commit: `test(docs/dev): 5F-2 主题门禁证据`。

**Verification:** 上述 rc 0；`STORE SETTINGS INFO` palette 往返正确；矩阵全绿。

**Commit:**
```
test(docs/dev): 5F-2 主题门禁证据

[Motivation]
主题默认值与探针同源化需要一次独立门禁。

[Change_Set]
- verification-log 5F-2 行
- 5-pf 证据包 task-7-*

[Impact_AST]
无
[Infra_State]
证据目录新增
```

**Evidence:** `task-7-*` + 七张主题 PNG。

---

## 5F-3 字体

### Task 8: 字体资产、生成脚本、许可证与 C 源

**Files:**
- Create: `third_party/fonts/{JetBrainsMono.ttf,OFL.txt}`
- Modify: `third_party/MANIFEST.sha256`、`tools/fetch_upstream.sh`、`tools/fetch_sloop_go.sh`（保留 `fonts/` 行）
- Create: `scripts/gen-fonts.sh`
- Create: `firmware/components/sloop_ui/src/fonts/{jbmono_14.c,jbmono_20.c,jbmono_28.c}`
- Modify: `firmware/components/sloop_ui/CMakeLists.txt`（SRCS/INCLUDE）
- Modify: `firmware/sdkconfig.defaults`（保留 `CONFIG_LV_FONT_MONTSERRAT_16=y` 作 fallback）
- Modify: `docs/dev/upstream-licenses.md`、`AGENTS.md`（§3 目录 + §5.1 `gen-fonts.sh` 行）

**Interfaces:**
- Produces: `const lv_font_t jbmono_14/20/28`（`.fallback=&lv_font_montserrat_16`）；`scripts/gen-fonts.sh [--check]`。
- 生成命令固定：`npx --yes lv_font_conv@1.5.3 --font third_party/fonts/JetBrainsMono.ttf --size N --bpp 4 --format lvgl --lv-font-name jbmono_N --lv-fallback lv_font_montserrat_16 -r 0x20-0x7E --symbols '·…°±×→←↑↓▶■⋮●‹›▸▾–—'`；TTF 缺字由 `.fallback=&lv_font_montserrat_16` 兜底（`LV_SYMBOL_*` 同理）。

- [ ] **Step 1:** 从 `third_party/sloop-fm1-go/fonts/` 复制 TTF/OFL 到 `third_party/fonts/`（SHA256 保持不变）；更新 MANIFEST 并改两个 fetch 脚本保留 `fonts/` 行；`(cd third_party && sha256sum -c MANIFEST.sha256)` 通过。
- [x] **Step 2:** 写 `scripts/gen-fonts.sh`：校验 TTF SHA256、固定 node 版本、固定选项、输出三档；`--check` 生成到临时目录并 `cmp` 已入库文件。
- [x] **Step 3:** 生成三档 C 源并接入 `sloop_ui` 构建；sdkconfig 明确保留 Montserrat 16 作符号 fallback；`wc -c` 记录三文件与编译后大小。
- [x] **Step 4:** 更新 `docs/dev/upstream-licenses.md`（OFL-1.1、版本、哈希、编入固件）与 `AGENTS.md` §3/§5.1（先腾字节，`wc -c AGENTS.md` ≤32,768）。
- [x] **Step 5:** Verify: `scripts/gen-fonts.sh --check` rc 0；构建两遍 0 警告；`nm`/map 显示三档字体在 `.rodata`；`scripts/build.sh` 不调用 node。
- [x] **Step 6:** Commit: `feat(components/sloop_ui): 引入 JetBrains Mono 三档位图字体`。

**Verification:** `gen-fonts.sh --check`、构建、manifest 校验、AGENTS 字节数。

**Commit:**
```
feat(components/sloop_ui): 引入 JetBrains Mono 三档位图字体

[Motivation]
5F 的默认外观使用 Sloop Go 的等宽字体；构建不能依赖 node。

[Change_Set]
- third_party/fonts JetBrains Mono TTF + OFL
- scripts/gen-fonts.sh + 三档生成 C
- sloop_ui CMakeLists / sdkconfig.defaults fallback
- MANIFEST / fetch 脚本 / upstream-licenses / AGENTS

[Impact_AST]
- 新增 jbmono_14/20/28（fallback montserrat_16）
- 生成期依赖 npx lv_font_conv@1.5.3，构建期无 node 依赖

[Infra_State]
新增 third_party/fonts/ 与生成文件；MANIFEST 增加 2 行
```

**Evidence:** `gen-fonts.sh --check` 日志、manifest 校验、字体 map/大小。

### Task 9: 三档字体替换 + 文本度量回归

**Files:**
- Modify: `firmware/components/sloop_ui/src/ui.c`（根样式继承 `jbmono_14`）
- Modify: 所有 `firmware/components/sloop_ui/src/page_*.c`、`knob.c`、`text_input.c`、`theme.h`（字体替换）
- Create: `scripts/font-metrics.py`
- Modify: `scripts/screenshot_matrix.py`（关键 label 文本锚点）
- Modify: `docs/dev/reference/verification-gates.md`、`scripts.md`

**Interfaces:**
- 映射：`lv_font_montserrat_14`/`_16` → `jbmono_14`；`_20` → `jbmono_20`；`_28` → `jbmono_28`。
- 保留 `lv_font_montserrat_16` 仅作 fallback；不得作为正文字体。
- `font-metrics.py` 读取生成 C 的 `adv_w`，按关键 label（每页 1–3 条）+ 盒宽输出 PASS/FAIL。

- [x] **Step 1:** 写 `font-metrics.py` 与关键 label 表（页/文本/盒宽/来源常量），先用当前字体跑出基线；加入 20/28 档最紧项。
- [x] **Step 2:** 在 `sloop_ui_start`/主题应用给根对象设 `jbmono_14`（样式继承），逐处替换 14/16/20/28 字体；`rg "lv_font_montserrat_(14|20|28)" firmware/components/sloop_ui firmware/main` = 0（16 只允许 fallback/符号）。
- [x] **Step 3:** 矩阵给 8–15 条关键 label 加「盒内文本像素」锚点（标题/按钮/行元数据），覆盖 1–2 个最长文本。
- [x] **Step 4:** Verify: `font-metrics.py` rc 0；构建两遍 0 警告；烧录后 15 页截图无截断；`screenshot_matrix.py --pages ...` 文本锚点绿。
- [x] **Step 5:** Commit: `feat(components/sloop_ui): 全量替换等宽字体并加文本度量门禁`。

**Verification:** `font-metrics.py`、构建、烧录、15 页截图、矩阵文本锚点。

**Commit:**
```
feat(components/sloop_ui): 全量替换等宽字体并加文本度量门禁

[Motivation]
默认字体换成 JetBrains Mono；等宽 advance 与 Montserrat 不同，需要可计算的裁字回归。

[Change_Set]
- 根样式继承 jbmono_14；页面 14/16/20/28 替换
- scripts/font-metrics.py + 关键 label 表
- screenshot_matrix 关键文本锚点
- 参考文档

[Impact_AST]
- 字体符号：jbmono_14/20/28；Montserrat 16 仅 fallback
- 新门禁 scripts/font-metrics.py

[Infra_State]
无（字体 C 已在 Task 8 入库）
```

**Evidence:** 度量表、15 页截图、文本锚点日志。

### Task 10: 5F-3 子阶段门禁

**Files:** `docs/dev/verify/5-pf-<日期>/task-10-*`、`docs/dev/verification-log.md`

- [x] **Step 1:** 构建两遍 + 烧录；`scripts/host-test.sh`、`knob-test.sh`、`sound-test.sh`、`state-test.sh`。
- [x] **Step 2:** `scripts/gen-fonts.sh --check`、`scripts/font-metrics.py`、矩阵全量 38 条目。
- [x] **Step 3:** 证据晋升 + 登记；Commit: `test(docs/dev): 5F-3 字体门禁证据`。

**Verification:** 全部 rc 0；字体 `--check` 逐字节相同；矩阵 38 条目绿。

**Commit:**
```
test(docs/dev): 5F-3 字体门禁证据

[Motivation]
字体替换是 5F 唯一改变所有文本度量的改动，需要独立门禁。

[Change_Set]
- verification-log 5F-3 行
- task-10 证据

[Impact_AST]
无
[Infra_State]
证据目录新增
```

**Evidence:** `task-10-*` + 字体度量表。

---

## 5F-4 页眉归一 + 全量视觉

### Task 11: 15 页页眉审计与局部修正

**Files:**
- Modify: `firmware/components/sloop_ui/src/page_{sample,dsyn,fm6p,patterns,recorder,song,tools,projects,presets}.c` 及对应 `*_layout.h`
- Modify: `scripts/inject/inject.py`（`SAMPLE_*`/`PAT_*`/`REC_*`/`FM6P_*` 常量）
- Modify: `scripts/screenshot_matrix.py`（页眉锚点）
- Create: `docs/dev/verify/5-pf-<日期>/task-11-header-audit.md`

**Interfaces:** Consumes Spec §7.2 的 15 行表；Produces 审计表（页/矩形/控件/是否有标题/动作/截图 SHA）。

- [x] **Step 1:** 按 Spec §7.2 逐页量实际矩形，落 15 行审计表（含「仅删标题/左移」选择）；先不动代码。
- [x] **Step 2:** 实现去重复标题（PATTERNS/SAMPLE/DSYN/FM6P/RECORDER）与状态右对齐（SONG/TOOLS/PROJECTS/PRESETS）。
- [x] **Step 3:** 按审计表做局部横移（SAMPLE 88px、DSYN 134px、FM6P 216px、PATTERNS 406px、RECORDER 336px；或退路「不左移」），同 Task 更新 `inject.py`/矩阵锚点。
- [x] **Step 4:** Verify: 构建两遍 0 警告；烧录后 15 页页眉截图（每页一张）；`font-metrics.py` 仍绿；受影响的 TAP 场景（`patterns.sh`/`synth.sh`/`recorder.sh`）rc 0。
- [x] **Step 5:** Commit: `refactor(components/sloop_ui): 15 页页眉去重与对齐`。

**Verification:** 15 张页眉截图 + `font-metrics.py` + 三个受影响场景。

**Commit:**
```
refactor(components/sloop_ui): 15 页页眉去重与对齐

[Motivation]
壳已显示页标题，页内重复标题占位且状态行左右不一。

[Change_Set]
- 五页删除重复标题，四页状态右对齐，局部横向移动
- inject.py/矩阵锚点同步
- 15 行审计表入库

[Impact_AST]
- 受影响页眉常量与 TAP 命中 x 坐标；页面主体 y 不变
- font-metrics 关键 label 同步

[Infra_State]
无
```

**Evidence:** `task-11-header-audit.md` + 15 张 PNG + 场景日志。

### Task 12: 全量截屏矩阵重做 + 16 场景复跑

**Files:**
- Modify: `scripts/screenshot_matrix.py`（页眉/壳/字体锚点最终值）
- Modify: `scripts/inject/*.sh`（如页眉坐标变化）
- Create: `docs/dev/verify/5-pf-<日期>/task-12-*`

- [x] **Step 1:** 全量矩阵 38 条目在设备上跑两遍；记录每轮 PASS/FAIL、锚点数、LIVEHASH。
- [x] **Step 2:** 16 条注入场景逐条跑（`step_edit` ⑦ 标 `[人测]`/操作员待办）；`sequence`/`synth`/`sys` 复跑。
- [x] **Step 3:** 失败项按「锚点/脚本 vs 固件」分类修复；断言不放宽；重跑直到全绿。
- [x] **Step 4:** Commit: `test(scripts): 5F 全量矩阵与 16 场景复跑`。

**Verification:** 矩阵两遍 rc 0；16 场景 rc 0（操作员项 pending）；`UI MEM built=1`。

**Commit:**
```
test(scripts): 5F 全量矩阵与 16 场景复跑

[Motivation]
壳/主题/字体/页眉四处变化叠加后，需要一次全量视觉与交互回归。

[Change_Set]
- 矩阵最终锚点
- 场景坐标/断言同步（如有）
- task-12 证据

[Impact_AST]
无固件接口变化
[Infra_State]
证据目录新增
```

**Evidence:** `task-12-*`（两轮 matrix 日志 + 16 场景 transcript + PNG）。

### Task 13: 5F-4 子阶段门禁

**Files:** `docs/dev/verify/5-pf-<日期>/task-13-*`、`docs/dev/verification-log.md`

- [x] **Step 1:** 构建两遍 + 烧录；`device-selftest.py` 182/182 ×2、`selftest-heap.py`、`desc-check.py`。
- [x] **Step 2:** 矩阵全量 + 16 场景；`font-metrics.py`；`gen-fonts.sh --check`。
- [x] **Step 3:** 证据晋升 + 登记；Commit: `test(docs/dev): 5F-4 视觉与交互门禁`。

**Verification:** 全部 rc 0；182/182 ×2；矩阵/场景全绿。

**Commit:**
```
test(docs/dev): 5F-4 视觉与交互门禁

[Motivation]
5F-4 的页眉局部修改是最后一处可能破坏脚本坐标的改动。

[Change_Set]
- verification-log 5F-4 行
- task-13 证据

[Impact_AST]
无
[Infra_State]
证据目录新增
```

**Evidence:** `task-13-*` + 自检/堆/描述符日志。

---

## 5F-5 全量收口

### Task 14: 文档同步与证据晋升

**Files:**
- Modify: `docs/design/002-port-roadmap.md`（5F 行 → ✅ 机器侧/或 🔶 收口、§1 阶段 5、§9 变更记录）
- Modify: `AGENTS.md`（§3 目录：`third_party/fonts/`、`components/sloop_ui/src/fonts/`；§5.1 `gen-fonts.sh`/`font-metrics.py`；§5.5 门禁行）
- Modify: `docs/design/{005-ui-architecture,006-keyboard-mapping,008-param-pages,018-shell-menu-single-page-scope}.md`（实测数字回填/键盘/est 口径）
- Modify: `docs/dev/reference/{firmware-map,console-and-injection,scripts,verification-gates}.md`
- Create: `docs/dev/verify/5-pf-<日期>/{readme.md,SHA256SUMS}`

**Interfaces:** Consumes Task 4/7/10/13/15 的证据。

- [ ] **Step 1:** 回填 ADR-018 的 `base`/壳/菜单/单页 build_ms/72 对最小值（⚠️ → 实测）；更新 005 指针节。
- [x] **Step 2:** 更新 006 键盘（`Ctrl+TAB`/菜单/TAB 新序）、008（删组预算、`UI MEM` 口径）、firmware-map（壳/菜单/字体组件）。
- [x] **Step 3:** 更新 AGENTS §3/§5.1/§5.5（先腾字节；`wc -c AGENTS.md` ≤32,768）；roadmap 5F 状态与变更记录。
- [x] **Step 4:** 证据包 `readme.md`（门禁→命令→结论）+ `SHA256SUMS`；`verification-log.md` 5F 行。
- [x] **Step 5:** Verify: `git diff --stat` 只含预期文档；`rg "UI TAB\|UI SUB" docs/dev/reference` 只剩迁移说明；Commit: `docs(docs): 5F 文档同步与证据晋升`。

**Verification:** 文档一致性检查；AGENTS 字节数；证据 SHA256 校验。

**Commit:**
```
docs(docs): 5F 文档同步与证据晋升

[Motivation]
5F 落地后，路线图/ADR/参考文档必须与代码同一事实。

[Change_Set]
- roadmap/AGENTS/005/006/008/018
- reference 四件
- 5-pf 证据包 readme/SHA256SUMS

[Impact_AST]
无代码接口
[Infra_State]
证据目录新增
```

**Evidence:** `docs/dev/verify/5-pf-<日期>/readme.md` + `SHA256SUMS`。

### Task 15: 全量机器门禁（5E-7 口径）

**Files:** `docs/dev/verify/5-pf-<日期>/task-15-*`

- [x] **Step 1:** `scripts/build.sh --clean && scripts/build.sh`（0 警告）+ `scripts/flash.sh`（Hash verified）；启动日志无 fatal。
- [x] **Step 2:** host 14 项 + 五个脚本自测 + `gen-fonts.sh --check` + `font-metrics.py` 全 rc 0。
- [x] **Step 3:** 16 条注入场景（`step_edit` ⑦ 操作员待办）+ 矩阵 38 条目 + `182/182 ×2` + `selftest-heap` + `desc-check`。
- [x] **Step 4:** `python3 scripts/soak.py PORT --duration 1800 --interval 60 --save-window 900`（含菜单开合）rc 0；记录 `internal_min`/xrun/池往返。
- [x] **Step 5:** 证据晋升 + 登记；Commit: `test(docs/dev): 5F 全量机器门禁`。

**Verification:** 全部 rc 0；soak PASS；门禁数字入证据包。

**Commit:**
```
test(docs/dev): 5F 全量机器门禁

[Motivation]
5F 收口沿用 5E-7 全量口径，覆盖构建/烧录/16 场景/矩阵/自检/soak。

[Change_Set]
- task-15 证据与 verification-log

[Impact_AST]
无
[Infra_State]
证据目录新增
```

**Evidence:** `task-15-*`（build/flash/host/scenarios/matrix/soak 汇总）。

### Task 16: 收口报告 + 人眼目检清单

**Files:**
- Create: `docs/dev/closeout-phase5f.md`
- Modify: `docs/design/002-port-roadmap.md`（5F → ✅ 机器侧；阶段 5 → ✅ 机器侧；§9）
- Modify: `docs/dev/verification-log.md`

- [x] **Step 1:** 写 `closeout-phase5f.md`：范围、提交、门禁结果、未闭合人测/操作员项、与规格偏差、DI 变更。
- [x] **Step 2:** 写人眼目检清单：对照 `third_party/sloop-fm1-go/screenshots/0–11.png` 的 15 页 + 壳/菜单/字体/主题；标 `[人测]`，不计机器 PASS。
- [x] **Step 3:** 更新 roadmap 5F/阶段 5 状态与变更记录；`verification-log` 收口行；`git status` 只含文档。
- [ ] **Step 4:** Verify: roadmap/AGENTS 与代码一致；`grep -c '^- \[ \]'` 本计划回填为 0（收口后勾选）；Commit: `docs(docs): 5F 收口报告与人眼目检清单`。

**Verification:** 收口报告门禁表逐项有证据路径；人测项明确 pending。

**Commit:**
```
docs(docs): 5F 收口报告与人眼目检清单

[Motivation]
阶段 5 的最后一个子阶段需要独立的机器侧收口与人测边界。

[Change_Set]
- closeout-phase5f.md
- roadmap 5F/阶段 5 状态与变更记录
- verification-log 收口行

[Impact_AST]
无
[Infra_State]
无
```

**Evidence:** `closeout-phase5f.md` + 人眼清单。

## 回填缺口（2026-12-10）

按 Task 0–16 逐条在 `docs/dev/verify/5-pf{,-2,-3,-4}-20261210/`、`docs/dev/verification-log.md`、
`docs/dev/closeout-phase5f.md` 与 git log 中找证据；以下 4 条 Step 未命中，保持未勾：

- **Task 2 Step 5**：菜单开合 **50 次**池往返未执行/未留原始日志（ADR-018「菜单 est / 实测 delta」
  明确记「精确『开合 50 次』原始日志未入库」）；替代读数只有 soak 每轮 ×3、共 30 次菜单开合
  （`internal_min 62,624B`、池往返 Δ−12B / 单次 −40B）。该 Step 的其余项（knob-test、构建两遍、
  `UI MENU` 落页、菜单截图）均有证据。
- **Task 8 Step 1**：未新建 `third_party/fonts/`；TTF/OFL 仍只在 `third_party/sloop-fm1-go/fonts/`，
  `third_party/MANIFEST.sha256` 与两个 fetch 脚本未改。实现取舍记在 `scripts/gen-fonts.sh` 头注释
  （「不复制第二份」），与 Spec D9 的字面路径不同。
- **Task 14 Step 1**：ADR-018 的 `base`/单页 `build_ms`/有序页对已回填（9,400B、48/57ms、210/210），
  但**壳/菜单对象自身 delta** 两项仍 `⚠️ 待补`（`closeout-phase5f.md` §4.6：5F-1 Task 1/2 未留
  可入库的原始开合日志）。
- **Task 16 Step 4**：本计划 `grep -c '^- \[ \]'` 未在收口时回填为 0（收口提交只写报告与清单）；
  本次按证据回填后仍有 4 条未勾（含本条），故该项判据不成立。

口径偏差（已勾，证据为合并执行/替代提交）：
- Task 12/13 合并执行：矩阵 ×2 与 16 场景证据同属 `5-pf4-20261210/task-12-*`/`task-13-*`；
  Task 12 Step 4 的提交拆成 `4aca191`（fix 锚点）+ `02c8808`（test 证据），无同名提交。
- Task 14/16 合并执行：文档同步在 `224a8f7`（标题为「5F 文档同步」），收口报告/人眼清单在 `647783b`。
- Task 15 Step 5 的「全量机器门禁」证据并入 5F-4 包与 `d7ec02b`（30 min soak 补跑），无同名提交。
