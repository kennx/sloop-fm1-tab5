# 阶段 5F 设计：新壳 + 页菜单 + 单页作用域 + SLOOP GO 主题 + JetBrains Mono

> 状态：**已裁决、待实施**（2026-12-10；任务书 D1–D10 已定，本规格只给理由、后果与落地细节）
> 关联：`docs/design/002-port-roadmap.md` §1/§7（5F 行）；`docs/superpowers/specs/2026-11-26-phase5-sloop-go-alignment-design.md` §6（5F 小节）/§7/§8；
> `docs/design/005-ui-architecture.md`（ADR-005：导航信息架构、组作用域、容量不变量）；
> `docs/design/008-param-pages.md`（ADR-008：页面注册表、懒建、est 预算）；
> `docs/design/006-keyboard-mapping.md`（ADR-006：键位与层键）；ADR-018（本阶段架构决策）；
> 计划 `docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md`。
> 上游基线：sloop-fm1 `bac9c05`（SLOOP 2.8.5 / 协议 v12）、sloop-fm1-go `ed941b5`（1.8.0）与阶段 4/5 基线一致（2026-12-10 复核）。
> 格式范本：`2026-12-08-phase5e-sound-design-patterns-recorder-design.md`。

## 1. 意图与缘起

5A–5E 把 Sloop Go 的 15 张页面逐张搬到 Tab5，但**外壳仍是阶段 4 的两行页签条**：上行 9 个组签、
下行当前组子签，页面靠「找组 → 找子签」进入。5F 是阶段 5 的最后一个子阶段，把外壳一次性换成
Sloop Go 的样子，并换默认外观与等宽字体：

- 左上固定簇 `[▶/■] [⋮]`，随后当前页标题；右侧固定链路/执行端/队列状态。
- `⋮` 打开一屏内可完成的页菜单（15 页 + Undo/Redo），菜单顺序 = `TAB` 轮转顺序 = `UI MEM` 行序。
- 页面生命周期从「组作用域」改为「单页作用域」：任何切页只保留目标页。
- 默认主题换成 SLOOP GO 深色（浅色为第二档），FM-1 五条色阶与 `theme_on` 保留为可选项。
- 默认字体换成 JetBrains Mono 位图字体（OFL-1.1），三档；构建不依赖 node。
- 15 页的页内第一行统一为「该页页眉」：左侧该页控件、右侧该页状态；只做去重复标题/右对齐等局部修正，
  **不整体下移页面内容**。

为什么现在做：换壳的风险与工作量在旧页最多时最大、在旧页为零时最小（5B 规格 §4.1 方案 B，用户
2026-11-26 确认）。5D/5E 已完成，旧页已清零，入口条件满足（路线图 §7 的 5F 行）。

**成功的样子**：任何页面左上角都是同一组两个 48×48 按钮 + 页标题；点 `⋮` 一屏看到 15 页；
`TAB` 按菜单顺序轮转；切页后 LVGL 池里只有一张页面；界面是黑底、绿主色、等宽字；SYSTEM 页
仍能切回 FM-1 的 GREEN/AMBER/CYAN/RED/MONO。

## 2. 现状核对（证据）

### 2.1 15 页 / 9 组 / est

`firmware/components/sloop_ui/src/ui_nav.h:29-38` 的 `UI_GROUP_LIST` 是组与成员的**唯一来源**；
`firmware/components/sloop_ui/src/ui.c:105-152` 的 `k_builtin_pages[]` 是 est 与页名；SOUND 的
est 在 `firmware/components/sloop_ui/src/page_layout.c:50-51`（8,704）。

| 组（现行） | 页（页 id） | est（B） | 5F 菜单序 |
|---|---|---|---:|
| MIXER | MIXER（1） | 10,240 | 6 |
| EDIT | SOUND（6） | 8,704 | 5 |
| MIX | TOOLS（18） | 3,584 | 10 |
| SYNTH | SAMPLE（8）/ DSYN（12）/ FM6P（13） | 8,192 / 8,704 / 10,240 | 7 / 8 / 9 |
| SEQ | SEQUENCER（20）/ LIVE（21）/ PATTERNS（22） | 1,536 / 1,024 / 4,096 | 1 / 2 / 3 |
| SONG | SONG（11） | 1,024 | 4 |
| FILE | PROJECTS（9）/ PRESETS（10） | 8,192 / 12,800 | 11 / 12 |
| SYS | SYSTEM（14）/ DEVICE（19） | 10,240 / 3,072 | 13 / 14 |
| REC | RECORDER（23） | 8,192 | 15 |

- Σ est = **99,840B**（15 页，5E-6 实测口径；`scripts/inject/inject.py:2167` 的 `NAV_SUM_EST` 同值）。
- 池可用总量 **63,120B**；开机 `pool_free` ≈ **49,016B**（ADR-005 §5、AGENTS §1 的 5E 行）。
- 非页面基础占用 `base`：P4-C 实测 11,624B；P4-F 重测 13,950–14,250B，文档按 **14,000B** 记账
  （ADR-005 §5.5；`inject.py:2174-2178` 的 `UI_BASE_BYTES`）。5F 换壳后应下降（17 个页签/标题/层提示
  对象 → 6 个壳对象），但**新值待 5F-1 实测**（⚠️）。

### 2.2 外壳与生命周期（代码事实）

- 页签条对象：`s_tab_bar`（1）+ 9 个组签（`s_group_tabs`）+ 5 个子签槽（`s_sub_tabs`）+ `SLOOP`
  标题（`s_title`）+ 层提示（`s_layer_hint`）= **17 个对象**（`ui.c:193-197`、`ui.c:633-693`）。
  组签是单对象可点击 label（`make_tab_button`，`ui.c:614-631`）。
- 两行几何：`UI_TAB_BAR_H 72`、组行 y∈[4,36)、子行 y∈[38,68)；组签 104px、子签 176px
  （`theme.h:28-32`、`ui_nav.h:44-50`）。页面区原点 **y=72**（`ui.c:385-386`）。
- 组作用域：`show_page()` 跨组时「建目标 → 切 → `destroy_group_pages(源组)`」（`ui.c:476-523`）；
  同组切页只改显隐。`destroy_group_pages` 在 `ui.c:443-471`。
- `TAB` 轮转按组表扁平序（`sloop_ui_page_order_next`，`sloop_ui.h:66-71`）。
- `UI MEM` 行：`UI MEM ... group=<当前组>` + 逐组 `UI MEM GROUP <名> built=...`
  （`firmware/main/console.c:2478-2518`）。
- 手指导航注入：`UI TAB <group>` / `UI SUB <index>`（`console.c:3588-3657`）；`TAP` 对 y<72 一律
  miss（`ui.c:1015-1016`）。

### 2.3 注入面与像素探针

`UI TAB|UI SUB` 在文本脚本里共 **123 处**：`scripts/inject/inject.py` 114、`scripts/inject/nav.sh` 4、
`scripts/soak.py` 4、`scripts/inject/device.sh` 1（注释）。`inject.py` 另有 **19 个页签探针常量、
69 处引用**（`C_TAB_*`；`inject.py:643-660`、`nav()` ⑨）。

- 页表：`inject.py:2145-2155`（`NAV_ORDER` / `NAV_GROUP_PAGES`）；`soak.py:73-93`（`PAGES` /
  `GROUP_PAGES` / `POOL_RT_REP`）；`screenshot_matrix.py:99-103`、`262-273`（`tab_anchors`）。
- 截屏矩阵：38 条目 / 15 页，每个条目自动追加 `tab_anchors`（选中签 + 未选中签）；`screenshot_matrix.py:1776`
  断言 `len(MATRIX)==38`。
- 导航场景 ⑨ 逐组签像素、⑥ `UI TAB/SUB` 语义、⑦ 15 页轮转、⑩ 组有序对全矩阵
  （`scripts/inject/inject.py` 的 `run_nav` 注释与实现）。

### 2.4 主题现状

- 运行时色表 `ui_theme_t` 8 个角色 + 4 轨色（`theme_derive.h:9-11`）；`UI_*` 宏在 `theme.h:38-45`。
- FM-1 五条色阶 `ui_palette_ramps[5][5]` / `ui_palette_rgb[5][5][3]`（GREEN/AMBER/CYAN/RED/MONO，
  `theme_derive.h:15-36`）；`palette` 0..4（`sloop_store.h:420` 的 `SLOOP_SETTINGS_PALETTES 5`）。
- 派生入口：`ui_theme_derive_mono` / `ui_theme_derive_palette` / `ui_theme_derive_theme`
  （`theme_derive.h:68-133`）；应用在 `sloop_ui_theme_apply`（`ui.c:537-565`）。
- 默认：`settings_tab5.c:177` 无对象时 `palette = SLOOP_SETTINGS_PALETTES - 1`（= MONO 4）；
  旧对象里 0..4 一律有效。
- 像素探针颜色是**手工抄写的 rgb565 量化值**（`inject.py:549-561` 的 `C_BLUE..C_TEXT_DIM`），
  与 `theme_derive.h` 没有生成关系。

### 2.5 字体现状

- 实际使用只有 4 档：Montserrat 14（58 处）、16（59 处）、20（24 处）、28（12 处）
  （`firmware/components/sloop_ui`、`firmware/main`）；`sdkconfig:3129-3136` 启用 14/16/20/28。
- 字体默认值仍是 Montserrat 14；页面大多显式指定字体。
- `LV_SYMBOL_*`（▼▲◀▶）来自 Montserrat 的内置符号区，JetBrains Mono 不保证有这些码位。
- 本机可离线生成：`third_party/sloop-fm1-go/fonts/JetBrainsMono.ttf`（303,144B，SHA256
  `662a196d58f1183bf2d77428b6d5283fe3f45161ab021bea4036bc98e5cac016`）与 `fonts/OFL.txt`
  已随 Sloop Go 副本入库；`npx lv_font_conv@1.5.3` 可用。已试生成 14/20/28 三档（行高 16/21/30，
  ASCII + 常用符号），`--lv-fallback lv_font_montserrat_16` 可生成 `.fallback` 字段。
  字符集固定为 `0x20-0x7E` + `·…°±×→←↑↓▶■⋮●‹›▸▾–—`；缺字由 Montserrat 16 fallback 兜底。
- 资产口径（D9）：直接使用上述 `third_party/sloop-fm1-go/fonts/` 的 JetBrains Mono 副本
  （上游 GPL/OFL 同源），**不新增** `third_party/fonts/` 第三方副本；`third_party/MANIFEST.sha256`
  的 `sloop-fm1-go/fonts/{JetBrainsMono.ttf,OFL.txt}` 两行即校验来源。

### 2.6 页面页眉现状（D7 审计对象）

15 页的第一行并不统一：有的有页标题（SAMPLE/DSYN/FM6P/PATTERNS/RECORDER），有的第一行是工具条
（SEQ/LIVE）或通道标题（MIXER），有的状态行在左侧（PROJECTS/PRESETS/TOOLS），SYSTEM 的状态行在
页面底部（`page_system.c:34-37`）。逐页矩形与动作见 §7.2。

## 3. 目标与非目标

**目标**

1. 15 页统一挂在**单条 72px 壳**下：`[▶/■] [⋮] <页标题> …… <链路/执行端/队列/错误>`。
2. `⋮` 页菜单一屏列出 15 页 + Undo/Redo；键盘 `Ctrl+TAB` 可开，↑/↓/ENTER/ESC 可操作。
3. 单页作用域：任何切页只保留目标页；`UI MEM` 显示 `built≤1`、无组行。
4. 一种页序：菜单顺序 = `TAB` 轮转 = `UI MEM` 行序。
5. 默认 SLOOP GO 深色主题；浅色第二档；FM-1 五色与 side theme 保留；旧 settings 兼容。
6. JetBrains Mono 三档（14/20/28）位图字体，生成脚本可复现，TTF/OFL 入库，构建不依赖 node。
7. 15 页页眉审计表 + 只做局部修正（去重复标题、状态右对齐、统一 56px 视觉带，不整体下移）。
8. console/注入面收敛：`UI <页名>` 语义不变；新增 `UI MENU`；删除 `UI TAB/SUB`；
   `UI MEM` 的 `group=` 改 `page=`、删组行。
9. 机器门禁沿用 5E-7 全量口径；证据包 `docs/dev/verify/5-pf-<日期>/` 与收口报告
   `docs/dev/closeout-phase5f.md`。

**非目标**

- 不改页面信息架构、不改 15 页的功能与数据边界（页面只认 AppState + EditCmd）。
- 不做 Material 控件外观；不做卡片拖动排序/折叠持久化/收藏（DI-44 仍留）。
- 不改联动协议、不改 FM-1 侧行为、不做固件更新。
- 不把页面内容整体下移，不改页面区原点 y=72，不改页内既有 TAP 坐标（除 §7.2 列出的页眉局部横移）。
- 不扩 LVGL 池、不抬任何页 est、不引入 LRU/多页缓存。
- 不合并 `main`（用户 2026-11-24 决定继续有效）。
- 不做动态字体/FreeType/运行时 TTF；字体是编译期位图。

## 4. 方案与备选

### 4.1 壳高

| 方案 | 内容 | 评估 |
|---|---|---|
| **A. 单条 72px（采纳，D1）** | 左簇 48×48 两键 + 标题 + 右状态；页面区原点仍 72 | 15 页布局与 ~60 处注入坐标零改动；1280 宽足够放左簇 + 标题 + 状态 |
| B. 两行 Sloop Go 式（56+48dp） | 两行壳，页面区下移 | 所有页面布局/注入坐标 + 像素锚点要重排，违反 D7「不下移」 |
| C. 收到 48dp（≈88px？） | 只改高度 | 72px 已经比手机 48dp 高；改高度没有收益，反而动坐标 |

选 A：D1 已裁决；72px 是现有 15 页与 123 处注入点的最大公约数。

### 4.2 页菜单

| 方案 | 内容 | 评估 |
|---|---|---|
| **A. 单对象自绘浮层（采纳，D3）** | 1 个全屏/面板 `lv_obj`，行、命中、选中态全在 `DRAW_MAIN`；打开建、关闭删 | 与 `page_song.c`/`page_device.c`/`page_seq.c` 同一先例；17 行 × 40px 一屏放下；est 约 2KB |
| B. LVGL 原生 list/button 列表 | 每个菜单项一个对象 | 17 个对象 ≈5–6KB，且样式/焦点/滚动要另写；没有收益 |
| C. 每页一个独立菜单页 | 菜单是第 16 页 | 破坏「菜单是浮层」语义，切页生命周期/返回栈复杂 |

选 A。

### 4.3 字体

| 方案 | 内容 | 评估 |
|---|---|---|
| **A. `lv_font_conv` 生成位图 C（采纳，D9）** | 3 档 + Montserrat 16 符号 fallback；C 源入库 | 构建不依赖 node；可复现；体积 ~150KB 级 |
| B. FreeType 运行时加载 TTF | LVGL FreeType 后端 | 增加运行时依赖/堆/启动时间；字形缓存不可控；本阶段不需要 |
| C. 继续 Montserrat | 只换颜色 | 不满足「等宽字体」目标 |

选 A。保留 `lv_font_montserrat_16` 仅作 `LV_SYMBOL_*` fallback（不用于正文）。

### 4.4 主题

| 方案 | 内容 | 评估 |
|---|---|---|
| **A. 新增 SLOOP GO 调色板（采纳，D8）** | `palette` 增加 5/6 两档，默认 5；0..4 原样 | 旧 settings 零迁移；FM-1 五色仍可选；SYSTEM COLOR 循环可见 |
| B. 改 `ui_theme_derive_mono` 的默认色表 | 只改 MONO | 失去 FM-1 MONO；旧值语义改变 |
| C. 改 side theme（THM2） | 用 side theme 承载 SLOOP GO | side theme 是上游歌曲主题，语义不符；且 theme_on 会覆盖 |

选 A。

## 5. 决策表（D1–D10）

| # | 决策 | 理由 | 若错的代价 |
|---|---|---|---|
| **D1** | 壳高保持 **72px 单条**（`UI_TAB_BAR_H` 保留原名，注释改「壳高」），页面区原点仍 y=72 | 15 页布局与 123 处注入点零改动；1280 宽一行比手机两行放得下更多控件 | 若观感仍太「工具条」，可在 5F 后单独做视觉打磨，不动坐标 |
| **D2** | 壳 = 左簇 `[▶/■] [⋮]`（各 48×48，x=8/64）+ 当前页标题 + 右侧双行状态（链路/执行端/队列/错误/层提示） | 与 Sloop Go 的固定簇一致；状态是联动模式的第一眼信息 | 标题与状态挤占宽度时，先缩标题（LONG_DOT），不缩状态 |
| **D3** | `⋮` 打开单对象自绘菜单：17 行 × 40px，宽 400，x=124、y=8；页 15 行 + 分隔 + Undo/Redo；↑/↓/ENTER/ESC；`Ctrl+TAB` 开合 | 单对象最省池、命中/绘制同源；17×40=680 一屏放完，不需要滚动 | 若 400px 放不下最长项，菜单加宽到 420（仍 ≤ 屏宽） |
| **D4** | 生命周期改**单页作用域**：任何切页 = 建目标 → 切 → 销毁其它所有已建页；同页重入不重建；组概念退出生命周期 | 池最省；页面之间不再有「兄弟页」常驻的隐含成本；菜单导航不需要组 | 单页切换的构建延迟更频繁；用 est/构建耗时门禁守住（≤100ms 口径改为单页首建） |
| **D5** | 新建 `ui_menu.h` 纯数据表：菜单顺序 = `TAB` 轮转 = SEQ, LIVE, PATTERNS, SONG, SOUND, MIXER, SAMPLE, DSYN, FM6P, TOOLS, PROJECTS, PRESETS, SYSTEM, DEVICE, RECORDER；`UI MEM` 逐页行仍按注册序（Task 3 明确保持不变，不参与该顺序契约）；`ui_nav.h` 的两行几何退休 | 一处定义消除菜单/TAB 两份漂移；启动页/ESC 仍 SEQ | 若某页需要「回家」语义，调表一行；但必须同步脚本 |
| **D6** | `UI <页名>` / `UI ERR` 不变；新增 `UI MENU [OPEN\|CLOSE\|SEL <n>\|NEXT\|PREV]`；删除 `UI TAB/SUB`（回 `UI ERR tab_removed`）；`UI MEM` 删组行、`group=`→`page=` | 导航注入面收敛到菜单；旧令牌显式失败，脚本不会静默假绿 | 旧外部脚本会失败——这是有意的；迁移说明写进 console 参考 |
| **D7** | 页眉归一 = 审计 + 局部修：每页第一行是页眉；去重复页标题、状态右对齐、统一 56px 视觉带；**不整体下移**内容 | 页面内坐标与脚本稳定；重复标题在壳出现后没有信息量 | 若某页局部横移破坏锚点，按 §7.2 的「不动」备选保留原位 |
| **D8** | 新增 SLOOP GO 深/浅两档（深色默认）：`palette=5/6`，0..4 保留；`theme_on`/side theme 不变 | 旧 settings 0..4 直接兼容；FM-1 五色仍可从 SYSTEM 选；默认外观一次到位 | 若浅色对比不达标，只调浅色表，不动深色 |
| **D9** | JetBrains Mono 三档 14/20/28（16→14、20→20、28→28），`lv_font_conv@1.5.3` 生成 C；Montserrat 16 只做 `LV_SYMBOL_*` fallback；TTF/OFL 直接使用 `third_party/sloop-fm1-go/fonts/` 的 JetBrains Mono 副本（上游 GPL/OFL 同源），不新增第三方副本，`third_party/MANIFEST.sha256` 两行即校验来源；`scripts/gen-fonts.sh` 可复现 | 构建不依赖 node；三档覆盖现有四种用途（16 与 14 合并）；等宽 advance 0.6em | 若 14 档在密表里仍太宽，退到 14/16/20/28 四档（只改生成脚本与替换表）；若 20 档裁字，先改该页文案/盒宽 |
| **D10** | 收口 = 5E-7 全量机器门禁 + 「新界面人眼对照目检」；证据 `docs/dev/verify/5-pf-<日期>/`，报告 `docs/dev/closeout-phase5f.md`；dev→main 仍不合 | 沿用已跑通的 5E 口径，避免为 5F 发明新门禁 | 若人眼目检不过，记 DI 并保留机器门禁通过状态，不伪称完成 |

**由 D1–D10 派生的实现常量**（规格内定，不再抛回）：

- `UI_SHELL_H` 作为 `UI_TAB_BAR_H` 的别名（不强制改 15 页的引用）。
- 壳矩形：播放 `[8,12,56,60]`、菜单 `[64,12,112,60]`、标题 `[124,14,760,58]`（单行、LONG_DOT）、
  主状态 `[768,8,1272,34]`、次状态 `[768,38,1272,64]`。
- 菜单面板 `[124,8,524,692]`（右移 60px，⋮ 按钮保持可点 ⇒ 再点 ⋮ 能关）；页行 `y=8+40i`
  （i=0..14）、分隔 `y=608..612`、Undo `612..652`、Redo `652..692`；行文字 x=140，20pt。
- SLOOP GO 深色：`bg #000000`、`panel #0E0E0E`、`panel_hi #1A1A1A`、`panel_sel #262626`、
  `text #F2F2F2`、`text_dim #BDBDBD`、`accent #1ECC70`、`error #FF621A`、
  `track = #287CFF / #1ECC70 / #FFC618 / #FF621A`。
- SLOOP GO 浅色：`bg #FFFFFF`、`panel #F4F4F4`、`panel_hi #E6E6E6`、`panel_sel #D8D8D8`、
  `text #0A0A0A`、`text_dim #4A4A4A`、`accent #128A4C`、`error #C43A12`、
  `track = #1F63CC / #128A4C / #B88600 / #C94A0A`（浅色为可读性加深，属设计取舍）。
- `palette` 0..4 保持 FM-1 五色；5=SLOOP GO 深色（新默认）；6=SLOOP GO 浅色；side theme 仍按
  `theme_on && theme_valid` 覆盖，SYSTEM COLOR 的 side theme 项排在 7（若有效）。

## 6. 子阶段划分（5F-1 … 5F-5）

体量只给相对量级（S/M/L），不给工期；每个子阶段开工时按计划逐 Task 实施，末尾有独立过门禁 Task。

| 子阶段 | 体量 | 内容 | 出口判据（独立可收口） |
|---|---|---|---|
| **5F-1 壳 + 页菜单 + 单页作用域 + 注入面** | L | `ui_menu.h` 纯数据表；壳对象；菜单浮层；单页作用域；`UI MENU`；删 `UI TAB/SUB`；`UI MEM` 新口径；`nav.sh`/`soak.py`/`inject.py`/矩阵导航锚点改写 | 构建 0 警告；`UI MENU` 三态可断言；`built≤1`；`nav.sh`/`soak.py` 短跑通过；矩阵导航锚点绿 |
| **5F-2 主题** | M | SLOOP GO 深/浅 + `palette=5/6`；默认/旧值兼容；SYSTEM COLOR 循环；像素探针从主题表生成（`scripts/theme_colors.json`） | `state-test`/`knob-test` 新 palette 用例；SYSTEM 页切 0..6 + side theme；全部探针颜色不再手抄；矩阵在深色默认下绿 |
| **5F-3 字体** | M | `third_party/sloop-fm1-go/fonts/`（TTF/OFL，上游副本，不新增第三方副本）；`scripts/gen-fonts.sh`；三档 C；字体替换 + fallback；`font-metrics.py`；文本锚点 | 生成脚本 `--check` 逐字节可复现；构建不依赖 node；14/20/28 全量替换；度量回归 + 截屏抽检通过 |
| **5F-4 页眉归一 + 全量视觉** | M | 15 行页眉审计表；去重复标题/状态右对齐/局部横移；全量截屏矩阵重做；16 注入场景复跑 | 15 页页眉目检表；矩阵 38 条目绿；16 场景绿；无页面内容下移 |
| **5F-5 全量收口** | M | 全量门禁；证据晋升；收口报告；文档同步（路线图/AGENTS/005/006/008/reference） | AGENTS §5.5 全绿；证据包 + `closeout-phase5f.md`；人眼目检清单交用户 |

## 7. 布局与命中细节

### 7.1 壳与菜单的屏幕矩形

坐标均为**屏幕绝对坐标**（横屏 1280×720）。壳在 y∈[0,72)，页面区在 y∈[72,720)。

| 元素 | 矩形（x1,y1,x2,y2） | 命中/行为 |
|---|---|---|
| 壳底 | 0,0,1280,72 | 不响应 |
| 播放/停止 | 8,12,56,60 | 与 Live 页 PLAY/STOP 同一动作函数（`CMD_PLAY`/`CMD_STOP`）；`playing` 时画 ■，否则 ▶ |
| 页菜单按钮 | 64,12,112,60 | 开/关菜单（与 `UI MENU OPEN/CLOSE`、`Ctrl+TAB` 同一动作函数）；三点自绘 |
| 页标题 | 124,14,760,58 | 不响应；文本 = 当前页注册表 title（SEQ/MIXER/…），20pt、LONG_DOT |
| 主状态 | 768,8,1272,34 | 不响应；见 §7.3 |
| 次状态 | 768,38,1272,64 | 不响应；见 §7.3 |
| 菜单面板 | 124,8,524,692 | 模态：面板内点空白不关闭；面板外点关闭；左缘在 ⋮（64..112）右侧，⋮ 仍可点 |
| 菜单页行 i | 124,8+40i,524,48+40i（i=0..14） | 选中该页并关闭菜单后切页 |
| 菜单分隔 | 124,608,524,612 | 不响应 |
| 菜单 Undo | 124,612,524,652 | 与 Sequencer 第二行 UNDO 同一动作函数；执行后关闭 |
| 菜单 Redo | 124,652,524,692 | 同上（REDO） |

- **`TAP` 仍对 y<72 一律 miss**：壳不是页面 hit-test 的一部分。壳/菜单的脚本化入口是
  `UI MENU …`、`UI CLICK <x> <y>`（真实 pointer 路径，可点到壳按钮/菜单行）与 `KEY`。
- `UI CLICK` 命中壳按钮时执行与物理点击同一回调；命中菜单行时与 `ENTER`/`UI MENU SEL` 同一动作；
  点击菜单外关闭菜单且不透传给页面（模态）。
- 菜单打开时页面仍驻留、照常刷新；选择行时**先关菜单（删除浮层对象）再切页**，使
  `est(源)+est(目标)` 不叠加菜单 est。
- 菜单不滚动：17×40 + 4px 分隔 = 684 ≤ 712（面板 y=8..692，屏高 720 留 28px 底边）。

### 7.2 15 页页眉审计表（D7）

「页眉带」= 页面区相对 y∈[0,56)，绝对 y∈[72,128)。**本表只做去重复标题/右对齐/横向局部移动，
不把任何页面内容整体下移。**

| # | 页 | 页内第一行（页面区 y） | 现有控件 | 有页标题？ | 5F-4 局部动作 |
|---|---|---|---|---|---|
| 1 | SEQ | 控制条第一行 y∈[0,68) | 轨色块/T1/引擎·预置/LIVE/CLEAR/FIT/±12 + 右侧 `LEN/drafts/queue` | 否 | 无（状态已右贴） |
| 2 | LIVE | 工具条 y∈[0,68) | PLAY/STOP/BPM/MST 滑条/CPU | 否 | 无 |
| 3 | PATTERNS | 标题/芯片 y∈[4,40) | `MIDI patterns` + Piano/Drums chip + 右侧状态 | **是** | 删标题；chip x 430→24（同一 `PAT_*` 常量，脚本同步） |
| 4 | SONG | 状态行 y=8 | 状态文本 + 下方段落卡 y=64 | 否 | 状态改右对齐；不动卡片 |
| 5 | SOUND | 页眉行 y∈[4,36) | ENGINE/KIT 与 PRESET 两行 ±/名字区 | 否 | 无（两行页眉是产品结构） |
| 6 | MIXER | 通道标题 y∈[40,76) | 4 条通道标题（无页级状态） | 否 | 无（页眉是 per-strip，例外记录） |
| 7 | SAMPLE | 页眉 y∈[4,36) | `Samples` + 槽下拉 + 名字 + Send + Play on + 状态 | **是** | 删标题；槽簇 x 104→16（左移 88） |
| 8 | DSYN | 页眉 y∈[4,36) | `Drum synth` + SYN 芯片 + kit 名 + Reset + 状态 | **是** | 删标题；kit/name/reset 左移 134；状态保持右侧 |
| 9 | FM6P | 页眉 y∈[4,32) + 状态 y=36 | `FM6 patches` + Live/Store + 状态行 | **是** | 删标题；Live/Store x 232/312→16/96；状态行右对齐 |
| 10 | TOOLS | 状态行 y=20（28pt） | 状态文本；下方 chip y=120 | 否 | 状态改右对齐（不动机器） |
| 11 | PROJECTS | 状态行 y=20（28pt） | 状态文本；卡片 y=100 | 否 | 状态改右对齐 |
| 12 | PRESETS | 状态行 y=20（28pt） | 状态文本；网格 y=88 | 否 | 状态改右对齐 |
| 13 | SYSTEM | 节标题 y=16 | SCREEN/LIGHTS/AUDIO/SYSTEM 分节；状态在 y=600 | 否 | 无（页级状态在底部是设置页结构，例外） |
| 14 | DEVICE | 信息表第 0 行 y=0 | 连接/设备/协议行；模式块在底部 | 否 | 无（只读表是页眉本身） |
| 15 | RECORDER | 页眉 y∈[24,64)（屏幕 y∈[96,136)） | `RECORDER` + Rec/Stop + 计时 + Test + 状态徽章 | **是** | 删标题；Rec/Test 左移 336；徽章保持右侧 |

- 统一：页眉文字主字号用 **JB Mono 20**（控件小字 14），控件高度 32–40，垂直中心落在
  y∈[4,52) 内；不改变各页 56 以下的任何 y。
- 去重复标题只删「页名」文本；`SOUND` 的两行页眉、`MIXER` 的通道名、`DEVICE` 的信息行不是重复标题。
- 若某页左移导致脚本锚点大面积失效，允许退回「只删标题、不左移」——这是 5F-4 的实施者局部选择
  （§12），但必须在证据包记录选了哪一支。

### 7.3 状态区文案与优先级

主状态（20px 高，14pt，颜色按状态）：

1. 链路错误优先：`valid && !link` → `FM1 NO LINK`（UI_ERROR）；
   `mode==COMPANION && snap_stale` → `FM1 LINK LOST`（UI_ERROR）；
   `link && info_valid && proto != 12` → `FM1 UPGRADE v<version>`（UI_ERROR）；
   `!valid` → `FM1 --`（UI_TEXT_DIM）。
2. 正常：`FM1 READY v<proto> · <LOCAL|COMPANION>`（COMPANION 时 accent 色，LOCAL 时 text_dim）。
3. `link.host_ok && !link.link` 也算 `NO LINK`；`watch_on` 不单列（Device 页有）。

次状态（14pt，dim）：`Q <queue_len> · <IDLE|LAYER GLO|LAYER SEL|LAYER EDIT|LAYER FX|…>`。
层键提示沿用 `update_layer_hint` 的四层名字与顺序（GLO/SEL/EDIT/FX 的显示顺序沿用现有
`k_names`），只把承载对象从独立 `s_layer_hint` 改为次状态文本。

> 说明：壳不承担页面级错误（SAVE/EDIT/SELFTEST 的文案仍在各自页眉/状态行）；D2 的「错误文本优先」
> 指**链路层**错误。这样避免把瞬时页面状态永久钉在全局壳上。

### 7.4 单页作用域与同页重入

```
switch(page):
  if page == current and built: 只保证可见/刷新，不重建
  ensure_page_built(page)       // 预算门槛 free >= est
  hide all built pages
  destroy_all_pages(keep=page) // 含刚离开的当前页；失败页也回收半成品
  show page
```

- `destroy_all_pages` 复用现有 `page_*_forget()` 调用表（`ui.c:457-469`），改为遍历所有页。
- 切页失败（预算不足/构建失败）：照旧显示错误状态条；源页也被销毁（与现行为一致），
  `UI ERR page_build <id>` 可断言。
- `sloop_ui_rebuild_all` 改为「删全部已建页 → 重建当前页」（不再借道临时组）。
- `page_sound_picker` 等页内临时面板仍随离开页关闭。

## 8. 预算

### 8.1 壳与菜单

| 对象 | est（计划上限） | 说明 |
|---|---:|---|
| 壳（bar + 播放 + 菜单 + 标题 + 主状态 + 次状态） | **2,048B** | 6 个对象，图标自绘；⚠️ 5F-1 实测回填 |
| 菜单浮层（1 个对象，17 行自绘） | **2,048B** | 打开时建、关闭即删；⚠️ 5F-1 实测回填 |

壳计入 `base`（非页面基础占用）；菜单是瞬态，不计入页面 est。`base` 换届后以 `UI MEM` 的
`pool_used − Σdelta(已建页)` 实测为准（仅在 SEQ 一页时测，`built=1`）。

### 8.2 单页作用域的新容量不变量

```
base + est(源页) + est(目标页) + 4,096 ≤ 63,120
```

- 最大不同页对：**PRESETS 12,800 + FM6P 10,240 = 23,040B**（同页不重建，故不取 12,800+12,800）。
- 以现行 `base = 14,000B` 保守代入：`14,000 + 23,040 + 4,096 = 41,136B`，余 **21,984B**。
- 若菜单在切页瞬间仍开着（规格禁止，但失败路径要能算）：`+2,048 = 43,184B`，余 19,936B。
- 壳实测若把 `base` 抬到 20,000B（不可能，17→6 个对象）：`20,000 + 23,040 + 4,096 = 47,136B`，
  仍余 15,984B。

**为什么比组作用域宽松**：组作用域要保留源组**全部**已建页（最坏 SYNTH Σ 27,136B）+ 目标页
（PRESETS 12,800B）= 39,936B 对值；单页作用域只保留一张源页，对值上限降到 23,040B。组作用域
的 `sum_est` 概念不再有生命周期含义。

### 8.3 `UI MEM` 新口径

```
UI MEM pool_used=… pool_free=… pool_total=… registered=15 built=1 failed=0 sum_est=99840 reserve=-36720 page=seq lvgl_stack_free=…
UI MEM page id=1 title=MIXER state=unbuilt est=10240 delta=0 build_ms=0
...（逐页行按注册序：MIXER→PROJECTS→PRESETS→SONG→SAMPLE→DSYN→FM6P→SYSTEM→TOOLS→DEVICE→SEQ→LIVE→PATTERNS→RECORDER→SOUND；与菜单/TAB 序无关）
```

- 删 `UI MEM GROUP …` 全部行；`group=` 改为 `page=<console 页名>`（当前页；无页时 `-`）；逐页行保持注册序。
- `built` 恒 ≤1（构建瞬时除外，命令不可观察）；`sum_est` 仍是全部注册页 est 之和 **99,840**。
- `reserve = pool_total − sum_est` 仍可能是负数（信息量，不是门禁）。
- `sloop_ui_pool_stats_t` 删 `group_count` / `current_group` / `groups[]`；`sloop_ui_group_stat_t`
  **删除**；`SLOOP_UI_GROUPS` 删除。
- 公共 API `sloop_ui_group_count/name/group_select/sub_select` 删除；新增
  `sloop_ui_menu_open/close/select/next/prev` 与 `sloop_ui_menu_stat`（console 用）。
- `sloop_ui_page_stat_t` 不变。

## 9. 键盘

| 场景 | 键 | 语义 |
|---|---|---|
| 任意页 | `Ctrl` + `TAB` | 打开/关闭页菜单（SEL 层新增绑定 `{K_TAB, APP_LAYER_SEL, ACT_MENU_TOGGLE}`） |
| 菜单打开 | ↑ / ↓ | 选中上/下一项（环绕 0..16） |
| 菜单打开 | `ENTER` | 执行选中项（页 = 切页；Undo/Redo = 对应动作） |
| 菜单打开 | `ESC` | 关闭菜单（不切页） |
| 菜单打开 | `TAB`（无 Ctrl） | 关闭菜单并按新页序轮转一页（与今天「TAB 切页」一致） |
| 任意页 | `TAB` | 按新的扁平页序轮转（SEQ→LIVE→…→RECORDER→SEQ） |
| 任意页 | `ESC` | 回 SEQ（菜单打开时先关菜单） |
| 任意页 | 其它层键/演奏/走带 | 不变（ADR-006） |

- `ACT_MENU_TOGGLE` 是新的 `input_action_t`；`key_binding_t` 只加一条 SEL 层绑定，不改既有
  `(键, 层)` 唯一性（`knob-test` 断言照旧）。
- 菜单的 ↑/↓/ENTER 复用输入层现有的 `ACT_FOCUS_TRACK` / `ACT_FILE_LOAD` 路由分流：菜单打开时
  由壳先消费（模态优先），不落到页面。`ESC` 同理。
- 文本输入模态打开时，`Ctrl+TAB` 不打开菜单（模态优先吞键；`tab` 仍关闭模态并切页）。
- 键位表与语义写入 `docs/design/006-keyboard-mapping.md` 的新小节（计划 5F-1/5F-5）。

## 10. 验证方案

### 10.1 门禁 → 命令 → 判据

| 门禁 | 命令 | 判据 |
|---|---|---|
| 构建 | `scripts/build.sh --clean && scripts/build.sh` | 两次退出码 0，第二遍 0 警告；`wc -c AGENTS.md` ≤ 32,768 |
| 烧录 | `scripts/flash.sh` | esptool `Hash of data verified`；启动无 fatal/abort/backtrace |
| host 14 项 | `scripts/host-test.sh`、`seq-test.sh`、`state-test.sh`、`knob-test.sh`、`sound-test.sh`、`seq-notes-test.sh`、`synth-test.sh`、`media-test.sh`、`sloop-rec-test.sh`、`editor-proto-test.sh`、`usb-fm1-test.sh`、`fm1-ctrl-test.sh`、`fm1-state-test.sh`、`fm1-sync-test.sh` | 全部 rc 0；`knob-test` 新增页序/菜单/文件字体断言 |
| host 工具 | `python3 scripts/screenshot_matrix.py --selftest`、`screenshot.py --selftest`、`sample_upload.py --selftest`、`gen_settings_fixture.py --selftest`、`gen-fonts.sh --check`、`font-metrics.py` | 全部 rc 0；字体生成逐字节相同 |
| 注入场景 | 16 条 `scripts/inject/*.sh`（`step_edit` ⑦ 仍为操作员待办） | 全部 rc 0；断言不放宽；`grep -rn "UI TAB\|UI SUB" scripts/*.py scripts/*.sh scripts/inject/*.sh` = 0（注释除外） |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py PORT` | 38 条目；锚点全绿；新旧壳锚点替换；深色默认 |
| 设备自检 | `python3 scripts/device-selftest.py PORT` ×2、`selftest-heap.py`、`desc-check.py` | 182/182 ×2、PASS、PASS |
| 稳定性 | `python3 scripts/soak.py PORT --duration 1800 --interval 60 --save-window 900` | rc 0；xrun 增量 0/门限内；`internal_min ≥ 61,440`；池往返 ≤128B；新增菜单开合循环不泄漏 |
| 人眼对照 | 对照 `third_party/sloop-fm1-go/screenshots/` 0–11.png | 用户目检通过（外部门禁，不计机器 PASS） |

### 10.2 脚本改写清单（逐文件）

| 文件 | 改写内容 |
|---|---|
| `scripts/inject/inject.py` | 删 `UI_GROUP_NAMES`/`group_tab_*`/`sub_tab_probe`；新增 `MENU_*` 几何/`UI MENU` helper；`NAV_ORDER` 换成 D5 顺序（15 项）；`NAV_GROUP_PAGES` 删除；`run_nav` ⑥⑨⑩ 改成菜单/单页语义；`UI MEM` 正则去 GROUP；`UI_BASE_BYTES` 实测回填；`C_*` 探针改读 `theme_colors.json` |
| `scripts/inject/nav.sh` | 注释与场景说明改为「壳/菜单/单页」；入口仍是 `inject.py --scenario nav` |
| `scripts/soak.py` | 删 `GROUP_PAGES`/`POOL_RT_REP` 的组语义；`GROUPS`→`MENU_ORDER`；每轮用 `UI MENU OPEN`/`SEL <i>`/`CLOSE` 或 `UI <page>` 访问代表页；`UI MEM` 断言 `built<=1`；池往返口径改为「菜单开合 + 页往返」 |
| `scripts/screenshot_matrix.py` | `tab_anchors()` → `shell_anchors(page)`（标题文本、选中菜单行、播放按钮、状态区）；`GROUP_PAGES`/`GROUP_OF` 删除；联系表按页不再按组；`--selftest` 的组断言改页断言；38 条目不变 |
| `scripts/inject/device.sh` | 注释里的 `UI TAB SYS`/`UI SUB 1` 改为 `UI MENU`/`UI device` |
| `docs/dev/reference/console-and-injection.md` | `UI TAB/SUB` 行删除/改 `UI MENU`；`UI` 行去组作用域；`TAP` 行补壳/菜单命中；`UI MEM` 新格式 |
| `docs/dev/reference/scripts.md` | `nav.sh`/`soak.py`/`screenshot_matrix.py` 的覆盖段与「组」描述改「菜单/单页」 |
| `docs/dev/reference/verification-gates.md` | 新增 `font-metrics.py` / `gen-fonts.sh --check` 行；导航门禁措辞去组 |
| `docs/design/006-keyboard-mapping.md` | `Ctrl+TAB`、菜单键、`TAB` 新序 |
| `docs/design/008-param-pages.md` | est 表不变；删组预算段并指向 ADR-018；`UI MEM` 口径 |

### 10.3 证据与收口

- 抓取暂存：`firmware/build/verify/`（不入库）。
- 晋升：`docs/dev/verify/5-pf-<日期>/`（readme 门禁→命令→结论、`SHA256SUMS`、PNG、transcript、
  页眉 15 行审计表目检截图）。
- 登记：`docs/dev/verification-log.md`（阶段/门禁/日期/提交号/证据 SHA256/结论）。
- 收口报告：`docs/dev/closeout-phase5f.md`（含未闭合的人测/操作员项）。
- 阶段 5 完成判据补一条：**新界面人眼对照目检通过**（路线图 §7 已有此条，5F 收口执行）。

## 11. 风险与缓解

| # | 风险 | 影响 | 缓解 |
|---|---|---|---|
| 1 | **字体裁字**：等宽 advance 0.6em 与 Montserrat 不同；20/28 档可能变宽 | 标签截断/重叠 | `scripts/font-metrics.py`（按生成字体的 `adv_w` 计算关键 label 宽度 vs 盒宽）+ 每页截屏 + 文本锚点；失败先调文案/盒宽，再考虑四档 |
| 2 | **主题探针漂移**：现有 100+ 手抄 rgb565 值 | 矩阵/场景假红或假绿 | 生成 `scripts/theme_colors.json`（唯一来源 `theme_palette.h`），脚本只读它；矩阵开局归一 palette/theme_on，收尾还原 |
| 3 | **123 处 `UI TAB/SUB`** | 导航脚本全红 | 分阶段：先固件 `UI MENU`（Task 2），再 `inject.py`（Task 4），再 `nav.sh`/`soak.py`/矩阵；`UI ERR tab_removed` 让漏改立即失败 |
| 4 | **`UI MEM` 公共 API 删除** | `state-test`/`knob-test`/`sound-test`/soak 编译或断言失败 | 同一 Task 内改 `sloop_ui.h` + 所有 host 测试；`rg sloop_ui_group` 清零；`SLOOP_UI_GROUPS` 清零 |
| 5 | **单页作用域切换更频繁** | 构建延迟/池瞬态 | 门禁改为「单页首建 ≤100ms」；`UI MEM build_ms` 记录；超限先减对象，不扩池 |
| 6 | **菜单浮层与页面重叠** | 误点/截图污染 | 模态命中（面板外关闭不透传）；矩阵菜单条目先 `SCR` 后 `CLOSE`；`TAP` y<72 仍 miss |
| 7 | **页眉左移破坏 TAP/锚点** | 脚本红 | §7.2 允许「只删标题不左移」退路；同一 Task 内改 `inject.py` 的 `SAMPLE_*`/`PAT_*`/`REC_*`/`FM6P_*` 常量 |
| 8 | **默认 palette 变更使旧截图/探针全变** | 视觉回归基线失效 | 5F-2 单独提交；旧证据保留不改；新基线在 5F-2 门禁重新入库；SYSTEM 仍能切回 0..4 |
| 9 | **字体/主题增大 `.rodata`** | app 分区 | 三档 ~150KB、主题表 <1KB；app 8MB 现用 ~1.8MB，余量充足（⚠️ 5F-3 实测） |
| 10 | **soak save 窗口与菜单** | 误报泄漏 | soak 新增菜单开合循环；`--save-window` 口径不变；单次 pool 下降阈值仍 128B |
| 11 | **AGENTS ≤32KB** | 文档门禁 | 本任务只计划、不落目录/脚本；实施 Task 落 `gen-fonts.sh`/字体替换时先腾字节再改 §3/§5.1（计划 Task 8/14）；字体源用 `third_party/sloop-fm1-go/fonts/` 上游副本，不建 `third_party/fonts/` |
| 12 | **旧 settings 里 palette=4** | 用户升级后仍是 MONO | 这是「旧值兼容」的预期：不强制迁移；文档说明可在 SYSTEM → COLOR 选 SLOOP GO；新装/无对象默认 5 |

## 12. 留给实施者决定的事（只放真正局部）

1. 播放/停止、三点、菜单选中态的具体绘制原语（`lv_draw_triangle`/`lv_draw_rect`/圆点半径），
   只要求与 §7.1 的矩形和状态一致。
2. 菜单面板的圆角/阴影/每行左内边距（建议 12–16px）与选中底色（建议 accent 24% 或左侧 4px 条）。
3. 主/次状态文本的分隔符（`·` 或 `|`）与超长截断（建议 `LONG_DOT`）；`FM1 --` 的具体占位符。
4. 菜单 Undo/Redo 在不可用时的视觉（灰 vs 仍可点）；执行结果的提示是否只在 SEQ 页可见。
5. 页眉左移的退路选择（§7.2 最后一行）：哪些页左移、哪些只删标题。
6. `font-metrics.py` 的关键 label 清单（建议每页 1–3 条，覆盖最长/最窄盒）。
7. 浅色主题的 track 色微调（若目检对比不足）。
8. 菜单打开时页面是否继续 30ms 刷新（建议继续；只停止输入路由到页面）。

## 13. 信息来源

- 本仓库代码：`firmware/components/sloop_ui/{include/sloop_ui.h,src/{ui.c,ui_nav.h,theme.h,theme_derive.h,input_map.h,page_*.c,page_*_layout.h}}`、
  `firmware/main/console.c`、`firmware/components/sloop_state/include/sloop_state.h`、
  `firmware/components/sloop_core/{include/sloop_store.h,src/settings_tab5.c}`、`firmware/sdkconfig`。
- 本仓库脚本：`scripts/inject/{inject.py,nav.sh,device.sh}`、`scripts/soak.py`、
  `scripts/screenshot_matrix.py`、`scripts/{knob-test.sh,state-test.sh}`。
- 文档：`AGENTS.md` §3/§5/§6/§7；`docs/design/{002-port-roadmap,005-ui-architecture,006-keyboard-mapping,008-param-pages}.md`；
  `docs/dev/reference/{console-and-injection,scripts,verification-gates,firmware-map}.md`；
  `docs/superpowers/specs/2026-11-26-phase5-sloop-go-alignment-design.md` §6/§8；
  `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md`（格式范本）。
- 上游/第三方：`third_party/sloop-fm1-go/fonts/JetBrainsMono.ttf` + `OFL.txt`（SHA256 见 §2.5）；
  `third_party/sloop-fm1-go/screenshots/0–11.png`（人眼对照）；`third_party/MANIFEST.sha256`。
- 工具：`npx lv_font_conv@1.5.3 --help`（`--lv-fallback` 参数）；本机离线试生成 14/20/28 三档。
