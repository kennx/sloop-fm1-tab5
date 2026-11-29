# 阶段 5B-2 规格：Mixer 页（四条通道条）

> 上游：Sloop Go `MixerScreen.kt`（`third_party/sloop-fm1-go/.../ui/MixerScreen.kt`，99 行）与 `screenshots/9.png`。
> 本文件是 5B-2 的实施依据；总设计 `docs/superpowers/specs/2026-11-26-phase5b-sound-mixer-device-design.md` §5.4/§5.6/§5.7 的细节在这里定稿。
> 整理日期：2026-11-29。来源：Sloop Go 1.8.0、本仓库 5B-1 收口固件 `4991421` 与代码实测。

> **交付记录（2026-11-29，5B-2 收口）**：本规格已落地于 `feat/phase5b2`，受测固件 **`7f8e854`**，收口报告
> `docs/dev/closeout-phase5b2.md`。交付 = `page_mixer.{h,c}`（4 条通道条，24 对象，静态数组进 PSRAM）+ 页 id 1/页名 `mixer`/
> 组签 `MIXER`/`tracks` 别名删除 + `page_tracks.{h,c}` 退役 + `run_mixer`/`mixer.sh`（308 PASS / 0 FAIL）+ 矩阵 26 条目 / 135 锚点；
> est 10,240 未上抬（实测 6,364–7,368B；多页上下文构建峰值 7,532B），`SEQ→MIXER` 池剩余 12,328–13,104B。终审修复波改了两处硬件级语义：**鼓轨推子改全局
> `G_DRLVL`**（§4 的写路径对鼓轨无效，见收口报告 §4 第 9 条 C1）与**物理触摸接线**（§9 的「触摸 `LV_EVENT_CLICKED`」此前未实现，
> 现为标题/推子/三按钮 `CLICKED` → `page_mixer_tap`，另加测试钩子 `UI CLICK`，C2）。与本文的偏差：已选中轨的 EDIT 为 `TAP miss`
> （§3/§9 一致，Task 2 首版曾无条件切页）、推子映射终为**滑块中心行程**（§3 的带内线性 + 边距钳位保留，终点内缩 12px）、
> 矩阵 26 条 / 场景 11 条 / 锚点 135（规划期的 27/12/134 分别为算术笔误、笔误与修复前读数，本文件已在 Task 5/8 校正）。
> **外部门禁仍 OPEN**：截屏人眼目检（对照
> `third_party/sloop-fm1-go/screenshots/9.png`）、真机手指触摸/手感、5B-1 遗留的 FM-1 冒烟步骤 5–7。

## 1. 目标与非目标

**目标**：把现有 TRACKS 页（`page_tracks.c`，232 行）换成与 Sloop Go 一致的 **Mixer** 页——四条竖向通道条，一屏看齐四轨的电平、Mute/Solo 与编辑入口；页 id 沿用 `APP_PAGE_TRACKS`（id 1），页名改为 `mixer`。

**非目标**：不改混音语义（电平仍是 `P_LEVEL` 0..127、Mute/Solo 仍是 `CMD_MUTE`/`CMD_SOLO`）；不做推子惯性/多指；不做推子持久化（按工程/预置既有模型）；不加 Solo-safe 等新规则；Device 页属 5B-3。

## 2. 现状（代码事实）

- `page_tracks.c`：4 张自绘卡（`s_cards[k]`）+ 信息/MIX 文本/电平条（`s_info_labels/mix_labels/level_bars`），`page_tracks_tap()` 命中卡 ⇒ `SLOOP_TAP_TRACK_CARD`（a=轨号），`card_clicked_cb` 走 `tracks_select()` = `CMD_SELECT_TRACK`；`page_tracks_update()` 每拍比较 `card_view_t` 缓存后重画。
- 页注册：**`ui.c` 的 `k_builtin_pages[]`**（`page_layout.c` 只承载 SOUND/SAMPLE 参数表）、`ui_nav.h` 的组表 `X(TRACKS, APP_PAGE_TRACKS)`；构建器表就是 `k_builtin_pages[]`（`ui.c`，按页 id 的 build/update 函数指针）；`NAV_ORDER` 13 页。
- 池：TRACKS est 7,168，实测 delta 5,676–6,040B、build 8–10ms（Task 9 日志）。
- 上游 Mixer：标题 "Mixer"；每条：序号 + 轨名、`level`、竖向滑块、`Mute`/`MUTED`、`Edit`/`EDITING`；**没有 Solo**（我们的 Tab5 版保留 Solo，属对上游的有意扩展，理由：面板有 SOLO 语义且旧 TRACKS 页已展示）。

## 3. 布局与视觉（定稿）

- 页面区 y ≥ 72（页签条不动）。四条带：`x = 24 + k*312`，宽 296，`y = 40..640`（沿用旧 TRACKS 卡的 x 几何，脚本命中点可沿用）。
- 每条自上而下：
  - 标题行（y=40..76）：`1 DRUM` / `2 ANALOG` 等（20pt；选中轨用轨色 `ui_track_color(k)`）。
  - 电平读数（y=80..104，16pt，等宽观感与其它页一致）：`0..127`。
  - 推子（y=112..520）：轨道 `24 × 300`（居中，实占 y≈166..466），滑块 `88 × 24`；轨道底 `UI_PANEL_HI`，已选高度部分 `UI_ACCENT`，滑块 `UI_TEXT`；点击/拖到推子区即把电平设为命中高度对应值——**映射按可见轨道的 y 范围（166..466）线性 0..127，命中在轨道上下的 54px 边距内按端点钳位**（不按整条 112..520 带映射：那样轨道顶端只到 ≈110，滑块会离手指最长 54px）。
  - 三个按钮（y=536..580，高 44，宽 88，间距 16）：`MUTE`（开 ⇒ 底色 `UI_ERROR`，文案 `MUTED`）、`SOLO`（开 ⇒ `UI_ACCENT`，文案 `SOLO`）、`EDIT`（选中轨 ⇒ 文案 `EDITING` 且不可点；否则点击 = `CMD_SELECT_TRACK{k}` + 切到 Sound 页）。
- 颜色全部走 `theme.h` 的 `UI_*` 访问器（随主题/调色板派生），不得硬编码 RGB。

## 4. 交互与接口

| 入口 | 行为 | 回显 |
|---|---|---|
| `TAP` 标题行 | 只选轨、留在本页（沿用旧 TRACKS 行为） | `-> TRACKS select track=<k>`（**保持种类与文案不变**，脚本的 `select_track()` 只改页名） |
| `TAP` 推子 | 选中该轨并把电平设到命中高度；按下即设（无按下/拖动分离） | `-> MIXER level track=<k> value=<v>` |
| `TAP` MUTE / SOLO | 翻转对应轨的 mute/solo | `-> MIXER mute track=<k> value=<0\|1>` / `-> MIXER solo …` |
| `TAP` EDIT | 选中轨并切到 `sound` 页 | `-> MIXER edit track=<k>`（随后 `UI page=sound (6)`） |
| `KEY ←/→` | 选轨（环绕，留在本页） | 既有 `TRACKS select track=` 回显 |
| `KEY ↑/↓` | 选中轨电平 ±1 | `ENG SNAP trk` 可见 |
| `KEY ENTER` | 等同 EDIT（选中轨 + 进 Sound） | 同上 |
| `UI MIXER LEVEL <k>` | 读电平（**直接读 `st->core.trk[k].level`**；console 的 `PARAM <id>` 只作用于选中轨，不能用来读任意轨） | `UI MIXER LEVEL track=<k> value=<v>` |

约束：
- 所有写走既有 `CMD_SET_PARAM{a=k,b=P_LEVEL}` / `CMD_MUTE{a=k}` / `CMD_SOLO{a=k}` / `CMD_SELECT_TRACK{a=k}`（`sloop_state`），不新增状态层命令。注意 console 层：`PARAM <id> [v]` 只作用于**选中轨**，MUTE/SOLO 没有 console 命令（只有 `KEY` 的 Alt 组合）——`mixer.sh` 因此必须用 **TAP 走 UI 路径**触发写并把 `ENG SNAP trk` 当真值；`UI MIXER LEVEL` 直接读 `trk[k].level`。
- 推子命中按整条带（x 命中 + y 在推子区）；不在推子区内的 y 不改变电平。
- `TAP` 回显种类：标题沿用 `SLOOP_TAP_TRACK_CARD`（= 3）；新增 `SLOOP_TAP_MIXER_LEVEL`/`MIXER_MUTE`/`MIXER_SOLO`/`MIXER_EDIT` **从 40 起**（现有最后一项 `SLOOP_TAP_SOUND_PICK = 39`），只追加、不重排。
- 键盘焦点模型：Mixer 页无槽焦点，←/→ 选轨、↑/↓ 调电平；`UI SOUND` 的焦点模型不受影响。

## 5. 页表、组与预算

- 页 id：**沿用** `APP_PAGE_TRACKS`（1），页名 `mixer`，`tracks` 别名删除（`UI tracks` ⇒ `UI ERR page`；脚本与文档同步）。
- 组表：`X(MIXER, APP_PAGE_TRACKS)` 取代 `X(TRACKS, …)`；其余组不变（DEVICE 组属 5B-3）。组签文字 `MIXER`。
- 扁平序 **13 页**（5B-2 保持页数不变；DEVICE 由 5B-3 追加为第 14 页）：`PLAY → MIXER → SOUND → TOOLS → SAMPLE → DSYN → FM6P → STEP → TRANSPORT → SONG → PROJECTS → PRESETS → SYSTEM`。
- 预算：**Mixer est 10,240**（512 对齐；实测 delta 必须 ≤ est）。对象：4 条 × 6 = 24（标题、电平文本、轨道、滑块、三按钮若单对象则合计；实施时以实测为准，若 24 对象超 est，第一退路是三条按钮并成一个自绘对象）。**不得抬 est、不得扩池**。
- 有序对：`SEQ → MIXER`（组内首建）与 `SEQ → MIXER` 全建后的 `pool_free ≥ 4,096`；`UI step ↔ UI mixer` 预热后 5 轮往返 `pool_free` 首末差 ≤ 128B。

## 6. 退役与脚本

- 删除 `page_tracks.c`（构建器表移除），`page_tracks_*` 引用清空；`sloop_ui.h` 中只被 TRACKS 用的入口一并移除（如无其它使用者）。
- `inject.py`：`select_track()` 的页名 `tracks` → `mixer`；`run_nav` 13 页/组签；新增 `run_mixer` + `scripts/inject/mixer.sh`（11 个断言段 ⓪–⑩，见 §7）；`soak.py` 的 `PAGES`/`POOL_RT_REP`；`screenshot_matrix.py` 的 `mixer` 3 个条目（default / muted / editing）。
- `knob_test.c`：页表用例改为 13 页（5B-2 后 13 页：退役 TRACKS 换 Mixer 不改变页数）+ MIXER 组与组签；`PARAM_PAGES` 不变（SOUND/SAMPLE）。
- 文档：`firmware-map.md`、`scripts.md`、`verification-gates.md`、`console-and-injection.md`、`AGENTS.md` §3/§5.1（场景仍为 11：`mixer` 取代 `tracks`）、`docs/design/012`、ADR-008（Mixer 段）、路线图。

## 7. `mixer.sh` 断言（真值一律 `ENG SNAP`/`STATE SNAP`）

⓪ 归一：停走带、轨 0、电平/静音/独奏/选轨按入口还原（沿用 5B-1 的入口快照模式，含异常清理）。⑧ 的往返判据先热身 2 组（Task 0 实测冷态首组 −496B 是框架文本缓存，预热后 3 组 5 轮为 −4/+88/−20B）。① 结构：`UI MEM` 的 `page=1 title=MIXER est=10240`、`delta ≤ est`、`build_ms ≤ 100`。② 电平：`UI MIXER LEVEL <k>` 与 `ENG SNAP trk` 一致；对 k=0..3 各 TAP 推子 3 个高度（0/64/127）并回读。③ 点击高度映射：**可见轨道顶 = 127、轨道底 = 0、轨道中点 ∈ {63,64}**；轨道上下的边距内钳位到端点；推子区外 TAP 不改值。④ MUTE/SOLO 翻转与回读、选中轨样式。⑤ 标题选轨留在本页（`UI page=mixer`）。⑥ EDIT/ENTER 切到 Sound 且选中轨正确。⑦ 键盘 ←/→ 环绕、↑/↓ ±1。⑧ 池：`SEQ → MIXER` 过渡 ≥ 4,096、往返 ≤128B。⑨ 截屏 3 张。⑩ 有序对与 runner 级 `LIVEHASH` 入口==出口。

## 8. 门禁与证据

构建两遍 0 警告；八项 host 测试；`knob-test`/`sound-test`/`matrix --selftest`/`soak-selftest`/`snapshot-selftest` rc 0；烧录 + 启动干净；`mixer.sh` 0 FAIL 且 entry==exit；十一条既有场景复跑（`tracks` 退役、`mixer` 新增，总数仍 11；TRACKS 退役后的页名改动）；全矩阵 **26** 条目（24 − tracks + mixer×3；锚点 135）；`selftest-heap` 182/182；30 分钟 soak（硬复位 + 30s，先跑 `sound`，DI-71）。证据入 `docs/dev/verify/5-pb2-2026-11-29/`，收口报告 `docs/dev/closeout-phase5b2.md`。**人眼目检仍是外部门禁**（`screenshots/9.png` 对照）。

## 9. 裁决（auto 模式）与「若错代价」

| 裁决 | 理由 | 若错代价 |
|---|---|---|
| 页 id 沿用 1、页名 `mixer`、删 `tracks` 别名 | 页 id 只增不删；`UI <page>` 是脚本接口 | 旧脚本必须改页名（本计划内完成） |
| 保留 Solo（上游没有） | 旧 TRACKS 已展示 Mute/Solo，SLOOP 面板有 SOLO | 与 Sloop Go 多一个按钮 |
| 标题 TAP 沿用 `SLOOP_TAP_TRACK_CARD` 与 `-> TRACKS select` 文案 | 脚本 `select_track()` 只改页名，回显不变 | 若改回显，需同步改 inject.py 与文档 |
| `UPPER` 文案 `MUTED`/`SOLO`/`EDITING` | 与上游 Mute/MUTED、Edit/EDITING 一致 | 改文案即可 |
| 推子松手落地（触摸 `LV_EVENT_CLICKED`；`TAP`/`UI CLICK` 注入仍是按下派发，无拖动跟踪） | 复用 LVGL 的点击判据，接线最小 | 若真机需要实时跟手，改 `LV_EVENT_PRESSED`/`PRESSING` |
| 三个按钮单对象（label + 背景 style） | 对象数/est 可控 | 超 est 时并成自绘条 |
| 删除 `tracks` 别名而不是保留 | 设计 §5.6 明确 | 若脚本漏改会在 nav 场景 RED 暴露 |

## 10. 信息来源

- Sloop Go 1.8.0 `MixerScreen.kt`、`screenshots/9.png`（`third_party/sloop-fm1-go`）。
- 本仓库：`page_tracks.c`、`page_layout.c/.h`、`ui_nav.h`、`sloop_ui.h`（`SLOOP_TAP_*`）、`console.c`（`TAP`/`UI`）、`inject.py`（`select_track`、`run_nav`）、`knob_test.c`、`docs/design/008-param-pages.md`（ADR-008）。
