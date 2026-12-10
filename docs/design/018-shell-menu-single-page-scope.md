# ADR-018: 壳 + 页菜单 + 单页作用域

> 状态：**已落地（机器侧，2026-12-10；2026-12-11 回填壳/菜单 delta 口径，见「实测回填」）**｜ 日期：2026-12-10
> 关联：5F 规格 `docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`（D1–D6/D10）、
> 5F 计划 `docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md`；
> 路线图 `docs/design/002-port-roadmap.md` §7（5F 行）；
> ADR-005（导航信息架构 / 组作用域）、ADR-008（页面注册表 / 懒建 / est）、ADR-006（键盘）；
> `firmware/components/sloop_ui/src/{ui.c,ui_nav.h,theme.h}`、`firmware/main/console.c`、
> `scripts/inject/{inject.py,nav.sh}`、`scripts/{soak.py,screenshot_matrix.py}`

## 背景

阶段 4 的导航是「9 组两行页签 + 组作用域」：上行组签、下行子签，跨组切换保留目标组、销毁源组。
5B–5E 把页面逐张换成 Sloop Go 的版式后，页签条成为**唯一还停留在阶段 4 的结构**：

- 15 页 / 9 组，组签 104px、子签 176px；顶部 72px 被两行页签占满。
- 页面生命周期以「组」为单位；同组兄弟页常驻。最坏组 Σ est（SYNTH 27,136B）决定过渡峰值。
- 页面的可发现性依赖组签命名；与 Sloop Go 的「⋮ 页菜单 + 每页页眉」不一致。
- 手指导航注入 `UI TAB/SUB` 在脚本中 123 处；换导航必须一次性改完。

Sloop Go 的壳是「左上固定簇 + 一屏页菜单」，页面之间没有组。5F 要在**不改 15 页布局/坐标**的前提下
把外壳换掉，并顺带把主题与字体换成 Sloop Go 的默认外观。

## 选项

| 方案 | 内容 | 评估 |
|---|---|---|
| A. 保留两行页签，只换颜色/字体 | 最小改动 | 不满足「Sloop Go 的壳」；15 页仍要分组；组签命名继续承担可发现性 |
| **B. 单条 72px 壳 + 页菜单 + 单页作用域（采纳）** | 壳占 y∈[0,72)，页面区原点不变；菜单浮层；每次切页只留一页 | 15 页布局与注入坐标零改动；池上限从「组 Σ + 目标页」降到「两页」；脚本只改导航段一次 |
| C. 两行 Sloop Go 壳（56+48dp） | 页面区下移 | 所有页面布局、TAP 坐标、像素锚点重排；违反 5F 的「不下移」约束 |
| D. 单条壳但保留组作用域 | 只换视觉 | 组生命周期没有 UI 承载（菜单不分组），`UI MEM` 的组语义悬空；池预算仍按组，浪费 |

采纳 B。A/C/D 的代价分别是「目标未达成」「大面积坐标回归」「结构语义不一致」。

## 决策

### 1. 壳高与坐标系（D1）

- 新壳仍是 **72px 单条**：`UI_TAB_BAR_H` 保留原名（注释改为「壳高」），可加 `UI_SHELL_H` 别名。
- 页面区原点仍 **y=72**；15 页布局与注入坐标（绝对 y = 页内 y + 72）**零改动**。
- 理由：1280×720 横屏一行能放下 2 个 48×48 按钮 + 标题 + 双行状态；改高度只会换来一轮坐标回归。

### 2. 壳的构成（D2）

- 左簇：播放/停止 `[8,12,56,60]`、页菜单 `[64,12,112,60]`（各 48×48），随后当前页标题
  `[124,14,760,58]`。
- 右区：主状态 `[768,8,1272,34]`（链路/执行端/proto/错误）+ 次状态 `[768,38,1272,64]`
  （队列深度 + 层键提示）。
- 播放/停止与 Live 页 PLAY/STOP 同一动作函数；层键提示保留（并入次状态文本）。

### 3. 页菜单（D3）

- `⋮` 打开**单对象自绘**浮层：`[64,8,464,692]`，17 行 × 40px；页 15 行 + 分隔 + Undo/Redo。
- 菜单顺序 = 新的扁平页序（D5）；菜单项文字用页面全名（SEQUENCER/SAMPLES/DRUM SYNTH/FM6）。
- 命中/绘制/选中态同源；打开建、关闭删；面板外点击关闭且不透传；选择行先关菜单再切页。
- 键盘：`↑/↓` 移选中、`ENTER` 进入、`ESC` 关闭；打开键 `Ctrl+TAB`（SEL 层新增一条绑定）。

### 4. 单页作用域（D4）

- 任何切页 = **建目标页 → 切到目标页 → 销毁其它所有已建页**；同页重入不重建。
- 组概念退出生命周期：`SLOOP_UI_GROUPS`、`sloop_ui_group_stat_t`、`sloop_ui_group_*` API 删除；
  `UI MEM` 删组行、`group=` 改 `page=`。
- 理由：池最省；菜单导航不需要组；页面之间不再有「兄弟页常驻」的隐含成本。

### 5. 一种页序（D5）

- 新纯数据表 `firmware/components/sloop_ui/src/ui_menu.h`：
  **SEQ, LIVE, PATTERNS, SONG, SOUND, MIXER, SAMPLE, DSYN, FM6P, TOOLS, PROJECTS, PRESETS,
  SYSTEM, DEVICE, RECORDER**。
- 该表同时是：菜单顺序、`TAB` 轮转顺序、`UI MEM` 行序；启动页/ESC 落点仍 SEQ。
- `ui_nav.h` 的 `UI_GROUP_LIST` 与两行页签几何退休；`UI_W/UI_H` 移到 `theme.h`（或保留在同名薄头）。

### 6. console 注入面（D6）

- `UI <页名>` / 别名 / 大小写规则 / `UI ERR` 令牌不变；`UI MEM` 行序改为菜单序。
- 新增 `UI MENU [OPEN|CLOSE|SEL <n>|NEXT|PREV]`；无参打印
  `UI MENU open=<0|1> sel=<n> page=<name> items=17`。
- 删除 `UI TAB` / `UI SUB`；收到时回 `UI ERR tab_removed`（显式失败，脚本不会假绿）。
- `TAP` 仍对 y<72 一律 miss；壳/菜单的脚本入口是 `UI MENU` 与 `UI CLICK`（真实 pointer 路径）。

### 7. 预算（D10 的架构部分；2026-12-10 实测回填）

- 单页不变量：`base + est(源页) + est(目标页) + 4,096 ≤ 63,120`。
- **实测 `base` = 9,400B**（SEQ 稳态：`UI MEM pool_used=10,584 − delta 1,184`；
  `docs/dev/verify/5-pf4-20261210/task-13-nav.log`）。低于 ADR-005 的两行页签口径 11,624B
  **2,224B**（壳 6 个对象替换 17 个页签对象后的净变化）。
- 最大不同页对（按 est）= PRESETS 12,800 + FM6P 10,240 = **23,040B**；以实测 base 代入
  `9,400 + 23,040 + 4,096 = 36,536B ≤ 63,120B`，余 **26,584B**（原 14,000B 估算时为 21,984B）。
- 壳 est ≤ **2,048B**（6 个对象：bar、播放、菜单按钮、标题、主状态、次状态）、菜单 est ≤ **2,048B**
  （1 个自绘对象，17 行）；壳计入 `base`，菜单瞬态不计入页面 est。实测 delta 见「实测回填」节
  （壳用替换前后 `base` 净差作替代口径，菜单为开合 50 次实测）。
- 组作用域对值上限 39,936B（SYNTH Σ 27,136 + PRESETS 12,800）；单页把它降到 23,040B。

## 后果

- **正面**：15 页坐标零改动；单页不变量余量从 ~7KB 升到 **26,584B**（实测 base 9,400）；
  导航只剩一个入口；`UI MEM` 口径更简单；与 Sloop Go 的壳/菜单/主题/字体一致。
- **负面**：切页更频繁地触发「单页首建」（构建延迟从「跨组」变成「每次」）；组签的「同组视野」
  消失（用户要靠菜单学习页名）；`UI TAB/SUB` 的外部脚本会硬失败（有意）。
- **中性**：页面注册表/懒建/est 门槛/TAP 等价性/页面数据边界全部保持不变；`APP_STATE_PAGES` 与页 id 不变。

## 迁移

1. **持久化数据**：页 id、工程/预置/歌曲格式不变；`UI <页名>` 不变。无数据迁移。
2. **settings**：5F-2 扩展 `palette` 0..6；0..4 旧值原样有效；无对象/新装默认 5（SLOOP GO 深色）。
   旧对象里的 4（MONO）保持不变，用户可在 SYSTEM → COLOR 切换。
3. **脚本**：按 5F 计划 Task 4 一次性改 `inject.py`→`nav.sh`→`soak.py`→`screenshot_matrix.py`→参考文档；
   在固件 `UI MENU` 可用之后才删旧断言。
4. **公共 API**：`sloop_ui_group_*`、`SLOOP_UI_GROUPS`、`sloop_ui_group_stat_t` 删除是**内部 API**
   （sloop_ui 公共头只被本仓库使用），host 测试同 Task 更新。
5. **证据**：旧组作用域证据保留在 `docs/dev/verify/`（历史）；5F 证据包新起
   `docs/dev/verify/5-pf-<日期>/`。

## 与 ADR-005 / ADR-008 的关系

- **ADR-005**：本 ADR 取代其「导航信息架构」的页签/组作用域（§导航信息架构、§导航决策 1–5）：
  两行页签、组/子签、组作用域生命周期、`TAB` 组序、组有序对容量不变量。ADR-005 的
  **TAP 等价性边界、懒建、est 预算、失败可见性、触摸/键盘输入面**继续有效。ADR-005 文末已加
  「5F 现行模型」指针节。
- **ADR-008**：页面注册表、`ui_page_t`、`est_bytes` 门槛、`free ≥ est`、失败可见性、
  `sloop_ui_page_stat_t` 全部保留；**只有**「组统计」(`sloop_ui_group_stat_t`) 与组预算段被取代。
  `UI MEM` 的页面行格式不变，`group=` 改 `page=`。
- **ADR-006**：键位表与层键保留；新增 `ACT_MENU_TOGGLE`（`Ctrl+TAB`），`TAB` 只换页序，语义不变。

## 实测回填（2026-12-10，5F-1 Task 4B + 5F-4 Task 12/13）

| 项 | 实测 | 来源 |
|---|---|---|
| 新 `base`（`pool_used − Σdelta`，仅 SEQ 一页） | **9,400B**（10,584 − 1,184） | `UI MEM`，`task-13-nav.log` |
| 壳对象数 / est / 实测 delta | **6 个** / **≤2,048B** / 对象自身 delta **未单独采样**；替代读数为壳替换前后 `base` 净差 **−2,224B**（11,624 → 9,400；ADR-005 两行页签口径 → 实测 SEQ 稳态），即常驻对象占用净降 2,224B | `theme.h` / `ui.c`；5F-1 Task 1；`task-13-nav.log` |
| 菜单 est / 实测 delta | **≤2,048B** / **开合 50 次，首末 `UI MEM.pool_free` 差 0B**（52,332 → 52,332；逐次净下降全 0B，单次均值 0B、最大 0B） | `docs/dev/verify/5-pf4-20261210/task-18-menu50.{log,txt}` |
| 菜单池往返（soak 内 30 次开合，旁证） | 10 轮 × 每轮开合 3 次：`pool_free 52,212→52,200`（Δ−12B），单次最小 −40B（容差 ±128B） | `task-4-soak-pass.summary.txt` |
| 单页首建 `build_ms` 最坏 | **48ms**（PATTERNS，5F-1 soak 日志 `build_ms=48`）；`nav` ⑩ 的「首建耗时」最大 **57ms**（PATTERNS） | `task-4-soak-pass.log`、`task-13-nav.log` |
| 有序页全矩阵 | **210/210**（15×14；旧 72 对口径已随页数增长失效） | `task-13-nav.out` ⑩ |
| 最坏页对 `presets↔fm6p` 的 `pool_free` | **38,528B**（FM6P→PRESETS 构建日志；PRESETS→FM6P 为 39,280B） | `task-13-nav.log` |
| 按 est 记账的最坏对 | `9,400 + 23,040 + 4,096 = 36,536B ≤ 63,120B`，余 **26,584B** | ADR-018 §7 |
| 实测最低池余量（全矩阵） | `projects→presets` **34,096B**（门限 4,096B）；nav ⑩ 记录的最坏对 | `task-13-nav.log` / `task-4-nav.out` |

> 口径说明（2026-12-11）：壳与菜单的**对象自身 delta** 在 5F-1 Task 1/2 未单独采样（当时未留入库的
> 开合前后逐对象读数），不做推测回填。壳只能用「替换前后 `base` 净差」作替代口径（−2,224B，
> 可由 `UI MEM` 的 `pool_used − Σdelta` 复算：10,584 − 1,184 = 9,400B，ADR-005 两行页签口径 11,624B）；
> 菜单改用 Task 18 的 50 次开合实测：首末 `UI MEM.pool_free` 均为 52,332B，总差 0B，
> 逐次净下降 0B（判据 ≤128B）。
