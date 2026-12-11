# 阶段 5G 设计：全局文本垂直居中基线

> 状态：**已裁决、待实施**（2026-12-11；任务书已定公式、范围与门禁，本规格只给理由、边界与落地细节）
> 关联：`docs/design/002-port-roadmap.md` §7（5G 行）/§9；
> `docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`（5F 壳/主题/字体，本阶段的前置）；
> `docs/design/005-ui-architecture.md`（ADR-005：页面注册表、命中与布局同源）；
> `docs/design/008-param-pages.md`（ADR-008：页面注册表、懒建、est 预算）；
> `docs/design/018-shell-menu-single-page-scope.md`（ADR-018：72px 壳、页菜单、单页作用域）；
> 计划 `docs/superpowers/plans/2026-12-11-5g-ui-text-vcenter.md`。
> 上游基线：sloop-fm1 `bac9c05`（SLOOP 2.8.5 / 协议 v12）、sloop-fm1-go `ed941b5`（1.8.0），与 5F 一致；本阶段不涉及协议与 FM-1 侧行为。
> 证据基线：`/tmp/opencode-5f/vcenter-audit.txt`（5F 最终固件 15 张页面 PNG）、`/tmp/opencode-5f/center-audit.py`（检测器原型）、`/tmp/opencode-5f/seq-before.png`（当前固件 `UI seq` 现场帧）。
> 格式范本：`2026-12-10-phase5f-shell-theme-font-design.md`。

## 1. 意图与缘起

5F 把 15 页一次性挂到同一条 72px 壳下，并统一换成 JetBrains Mono 三档位图字体。换字体后，同一页里
「盒子相同、文字高低不同」的问题第一次变得一眼可见：

> 很多按钮没有垂直居中，例如 SEQ 里面这些，你可以截图自己验证。

像素审计（§2.1）确认这不是个别页：SEQ 的按钮/工具条/lane 名/表头、MIXER 的 12 个按钮、
PRESETS/SAMPLE 的两行槽卡、DSYN 的 16 个鼓垫偏差最大（−32px），而 LIVE/PATTERNS/SONG/RECORDER
几乎没有偏差——因为它们各自在本地 helper 里手抄了一份 `(h - line) / 2`。**离群点就是没抄到的页。**

### 1.1 为什么现在做

- 5F 刚把字体从 4 档 Montserrat 收敛到 3 档 JetBrains Mono，行高第一次是稳定常量（14/20/28 → 16/21/30）；
  此时用公式统一，收益最大、回归面最小。
- 5F 已把壳、页菜单、两个对话框的几何定稿；再往后加页面/对话框，手调 `pad_top` 只会继续扩散。
- 5G 是纯视觉基线，不改数据/协议/交互；越早做，后续阶段的截屏基线越稳定。

**成功的样子**：任意按钮、芯片、单元格、槽卡、鼓垫、对话框行，文字块在盒内按**行盒总高**居中；
单行与多行同一规则；同一页内同类控件高低一致；对象数、控件矩形、点击区与 LVGL 池占用**零变化**。

## 2. 现状核对（证据）

### 2.1 像素审计基线

检测法（`/tmp/opencode-5f/center-audit.py`）：按钮/芯片 = 同色连通域（近矩形，宽 40..420、高 24..100，
填充率 ≥80%）；内部 ink = 与该底色 RGB 分量差之和 >90 的像素 bbox；`top/bot` = ink 上/下留白，
`d = top − bot`（负 = 文字偏高，单位 px）。只统计单行标签；多行块另注。

| 页/区域 | 样本 | top/bot | d | 说明 |
|---|---|---|---|---|
| SEQ 控制条 6 按钮 | 88/80/96/72/64/64 × 32 | 3/19 | −16 | `LIVE SEND CLEAR FIT -12 +12` |
| SEQ 第二行工具（7–8 个） | 56–88 × 32 | 3/19 | −16 | `SEL DEL Q TIE R− R+` 等 |
| SEQ lane 名/表头单元格 | 64–256 × 32–34 | 3/21 | −18 | 鼓轨 lane 名、步号表头 |
| MIXER MUTE/SOLO/EDIT ×4 轨 | 88 × 44 | 15/19 | −4 | 12 个按钮全部偏高 |
| SOUND 顶部 ± / 状态条 | 72×32 / 288×32 | 9/13 | −4 | |
| TOOLS 两个大按钮 | 180 × 56 | 21/25 | −4 | |
| SYSTEM 行/按钮 | 420×44、140×44 | 13/17 | −4 | |
| FM6P 两处 | 248×30、78×30 | 8/12 | −4 | |
| DEVICE 状态芯片 | 296×63 | 24/29 | −5 | |
| PRESETS 槽卡（两行 `U01\nEMPTY`） | 144×72 | 20/26 | −6 | 多行块，需按总行高居中 |
| SAMPLE 槽头/芯片（3 处） | 108×32 等 | 11/8 | +3 | 略低 |
| SAMPLE 4 个 204×60 槽（两行） | 204×60 | 10/20 | −10 | 多行块 |
| DSYN 16 个鼓垫 | 72×62 | 10/42 | −32 | 单行，但明显顶部对齐 |
| LIVE/PATTERNS/SONG/RECORDER | 全部 | ≤1 | 0 | 这些页已有手工居中 |
| SEQ 步编辑对话框/Store 对话框 | 需逐盒复核 | — | — | 多处手调 y 偏移 |

原始逐框记录（含坐标与底色）见 `/tmp/opencode-5f/vcenter-audit.txt`；本阶段把该文件与 15 张基线 PNG
一起晋升为证据（计划 Task 0）。

### 2.2 三条代码路径（根因）

**路径 1：自绘文本原语 `seq_draw_text()`**（`firmware/components/sloop_ui/src/page_seq_roll.c:67`，
声明 `page_seq_roll.h`）

```c
lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
lv_draw_label(layer, &dsc, &a);
```

它把整块 `h` 交给 `lv_draw_label`，LVGL 从区域**顶部**开始画，不做垂直居中。SEQ 控制条/工具条/
lane 名/表头、Store 对话框、步编辑对话框都直接调它，因此统一偏高。同类问题还存在于各自带
`lv_draw_label` 的私有 helper（它们把 `y` 手调到 `+6/+7/+8/+18`，不是统一公式）：

- `page_dsyn.c:440 draw_text`（鼓垫 `y1+8`、动作卡 `y1+7`）
- `page_sound.c:336 draw_text`（选择条/提示 `a.y1+6`）
- `page_device.c:172 draw_row`（行 `+8`）、按钮 `(DEV_BTN_H−20)/2`（`page_device.c:248`）
- `page_fm6p.c:354 draw_text`（chip `y+6`、button `y+7`）
- `page_tools.c:223/245`（内联 `lv_draw_label`，标题 `row.y1+8`、格子 `y+18`）

**路径 2：6 个本地单行居中 helper**

`page_live.c:843`、`page_patterns.c:474`、`page_recorder.c:483`、`page_sample.c:225`、`page_song.c:157`、
`ui.c:592`（壳播放键）。每个都写 `y + (h − line) / 2`，且把 `h` 改成 `line` 再交给 `seq_draw_text`；
多行时（`page_sample.c`/`page_song.c` 有 `strchr(text,'\n')` 分支）退回顶部对齐。同一逻辑抄了 6 份——
这就是 §2.1 里「有的页 0 偏差、有的页 −32」的直接原因。

**路径 3：LVGL label 控件的 `pad_top` 魔法数**

固定尺寸的 `lv_label_create` 文本控件，垂直位置全靠样式里的 `pad_top` 手调：

| 位置 | 现值 | 页面/控件 |
|---|---:|---|
| `page_mixer.c:180` | 12 | 88×44 的 MUTE/SOLO/EDIT（jbmono_14） |
| `page_presets.c:117` | 17 | 144×72 两行槽卡（jbmono_14） |
| `page_presets.c:139` | 11 | 动作按钮 |
| `page_projects.c:131` | 11 | 动作按钮 |
| `page_system.c:131` | 10 | 420×44 行（jbmono_20） |
| `page_system.c:140` | 4 | 140×44 芯片（jbmono_20） |
| `page_tools.c:126` | 52 | 180×140 大 chip（jbmono_28） |
| `page_params.c:889` | 4 | 参数页按钮（jbmono_28） |
| `page_dsyn.c:930/943` | 6 | kit 名/状态（jbmono_14，30–32 高） |
| `page_dsyn.c:834` | 6 | kit chip（Montserrat 16，32 高；**已正确**，保留） |
| `text_input.c:150` | 16 | 文本模态按钮（jbmono_20） |

`ui.c:660/674/686` 已经是正确公式 `(box_h − line_height) / 2`，可作范式；它只服务壳的标题/主/次状态，
没有推广到页面。

### 2.3 审计口径的边界（基线校正，实施时必须按此读）

1. **文件数**：任务书称「16 页」，`docs/dev/verify/5-pf4-20261210/` 实际是 **15 张** `task-11-*.png`
   （device/dsyn/fm6p/live/mixer/patterns/presets/projects/recorder/sample/seq/song/sound/system/tools）。
   页菜单帧与 38 条目矩阵另由 `screenshot_matrix.py` 产出；本规格以「15 页 + 菜单」为准。
2. **盲扫漏检**：原型限制 `max_w=420`/`max_h=100`，且要求 `ink_h ≤ 0.7·h`；PROJECTS 的卡片实测 boxes=0，
   部分多行块也被排除。像素门禁必须用**注册表**（页 + 矩形 + 期望标签），不能只靠盲扫。
3. **降部字形**：SAMPLE 的 `+3` 样本里含 `Play on` 的 `y` 降部；按**行盒**定义它未必是缺陷（见 D1/D5）。
   Task 0 用字体表复核后，若属降部则登记为「基线对照」，不算待修。
4. **`d` 的符号**：负 = 文字偏高；`d` 只用于基线定位，不作为实现依据（实现只认行盒公式）。

> 以上 2.3.3 与 2.3.1 是「待实测量」：Task 0 的注册表与失败清单是最终口径。

## 3. 目标与非目标

**目标**

1. 统一「文本块在矩形内垂直居中」的唯一定义：按**行盒总高**（行数 × 行高）居中，不按 ink bbox。
2. 自绘路径：`seq_draw_text()` 默认居中；确需顶部对齐的调用点显式用 `seq_draw_text_top()`；
   6 个本地 helper 全部改为「传盒子」，删除各自的 `(h − line)/2` 分支；多行块走同一居中。
3. LVGL label 路径：`theme.h` 提供内联 helper，所有「固定尺寸盒 + 文本」的 `pad_top` 魔法数改为公式。
4. 对话框/多行块：把手调 `y + 小 h` 改为「真实盒子 `y/h`」，再让统一居中生效。
5. 新增像素门禁 `scripts/ui-center-check.py`：注册表驱动，单行与多行/降部统一按行盒公式
   算期望首/末 ink 位置（容差 1px）；失败列出页面/矩形/期望/实测。
6. 全量门禁复用 5F 口径（16 注入场景、38 条目矩阵、182 自检、14 项 host），证据入库。

**非目标**

- 不改控件矩形、点击区、对象数量、样式数量与 LVGL 池占用（est 不变）。
- 不改页面信息架构、数据边界、console 命令、注入坐标、协议与 FM-1 侧行为。
- 不动旋钮刻度、推子轨道、色块、图标等**非文本**绘制；纯图标标签若本来就居中，不改。
- 不做字体替换/行高调整；不引入 FreeType/动态字体。
- 不合并 `main`（用户 2026-11-24 决定继续有效）。
- 不修改 `AGENTS.md`（本任务；实施 Task 5 落 `ui-center-check.py` 进 §5.1 前先腾字节）。

## 4. 方案与备选

| 方案 | 内容 | 评估 |
|---|---|---|
| **A. 行盒总高居中（采纳，D1）** | `y_off = (box_h − lines×line_height)/2`；多行用 `lv_text_get_size` 取总高 | 与字体度量同源；同一文本换内容不抖动；单行/多行一条规则；可由公式门禁机器判定 |
| B. ink bbox 居中 | 每次绘制先算 ink 上下沿再居中 | 字形有/无降部会差 1–3px，同一按钮换文案就跳；绘制路径要两遍测量；门禁也会被 ink 污染 |
| C. 逐控件继续手调 `pad_top` | 只把审计表里的数字改小/改大 | 只治已发现样本；新增控件/换字体继续漂移；无法机器回归 |

选 A。B 的「ink 居中」只在**门禁的期望值**里作为字体表推导的一部分出现（见 §8.2），不作为绘制依据。

## 5. 决策表（D1–D8）

| # | 决策 | 理由 | 若错的代价 |
|---|---|---|---|
| **D1** | 唯一定义：文本块在盒内按行盒总高居中，`y_off = (box_h − text_h) / 2`，`text_h = lines × lv_font_get_line_height(font)`；多行 `text_h` 取 `lv_text_get_size(&sz, text, font, 0, 0, w, LV_TEXT_FLAG_NONE)` 的 `sz.y`；整数除法向下取整（奇数余 1px 落下方，允许） | 与渲染同源、内容无关、可机器判定 | 若某字体行高与实际墨迹差 >2px，门禁会报；按字体表修期望值，不改公式 |
| **D2** | 自绘：`seq_draw_text()` 默认居中；新增面积版 `seq_draw_text_area()` 与顶部版 `seq_draw_text_top()` / `seq_draw_text_area_top()`；内部只保留一份实现 | 所有自绘页共用一份；调用点按需选居中/顶部，语义显式 | 默认从「顶部」改为「居中」会移动所有既有调用点——Task 1 必须先做全量调用点清单（§7.2） |
| **D3** | 6 个本地 helper 改为「传真实盒子」：删除 `(h − line)/2`、删除 `h = line`，直接 `seq_draw_text(..., y, h, ...)`；多行也走统一居中 | 输出与旧公式逐像素相同（单行），多行从顶部升级为居中 | 若某 helper 原来故意只给一行高（例如只为避让），按 Task 报告记录并用 `_top()` |
| **D4** | LVGL label：`theme.h` 增加 `ui_text_pad_top(box_h, font)` 与 `ui_text_pad_top_n(box_h, font, lines)`，返回 `(box_h − line_height×lines)/2`（下限 0）；固定尺寸文本控件用它替代魔法数 | 与 D1 同一公式；构建期常量可内联；不改矩形/对象/样式数 | 若 `pad_top` 为负（盒比行矮），钳到 0 并在门禁/目检记为裁字风险 |
| **D5** | 多行/对话框：PRESETS 槽卡、SAMPLE 204×60 槽、PROJECTS 卡、DSYN 鼓垫、SEQ Store/步编辑对话框，全部改成「真实盒子 y/h + 统一居中」；对话框标题/LENGTH/CHORD 行逐盒复核 | 手调 `y + 14/16/40`、`cy + 4` 是离群主因 | 对话框被视口裁切/压暗层错位；Task 2 单独复跑 `step_edit.sh` 与截屏 |
| **D6** | 范围 = 15 个注册页 + 72px 壳 + ⋮ 页菜单 + 两个对话框；非文本绘制不在范围 | 与 5F 的页面注册表一致；避免顺手改出视觉回归 | 若目检发现非文本错位，登记 DI，不在本阶段扩围 |
| **D7** | 门禁 `scripts/ui-center-check.py`：注册表驱动（页 + 矩形 + 期望标签 + 字体/行数 + 底色）；单行/多行/降部统一按字体表算期望行盒位置 ±1；`--selftest` 用合成 PNG，不依赖设备 | 机器判定、可回归；不依赖盲扫 | 若字体表解析与 LVGL 实际差 >1，先用一张已知帧校准并在 `--selftest` 固化 |
| **D8** | 证据与收口：基线失败清单（红）→ 全绿 + 15 页截屏 + 矩阵 + 16 场景 + 自检；证据 `docs/dev/verify/5-pg-20261211/`；收口报告 `docs/dev/closeout-phase5g.md` | 沿用 5F 口径，先红后绿可审计 | 若某页只靠人眼通过，不得主张完成；记 DI 并保留机器门禁状态 |

**由 D1–D8 派生的实现常量**（规格内定，不再抛回）：

- `text_h` 最小按 1 行算（空文本也不为 0）；`box_h < text_h` 时 `y_off = 0`（顶部），并在门禁报「盒矮于文本」。
- 面积版参数：`seq_draw_text_area(layer, font, area, color, align, text)`；`seq_draw_text()` 是
  `{(x,y),(x+w−1,y+h−1)}` 的薄包装。顶部版只跳过 `y_off`，其余一致。
- `ui_text_pad_top()` 只能用于**固定尺寸**文本控件；自动高度 label、`LV_SIZE_CONTENT` 不适用。
- 图标（`LV_SYMBOL_*`）仍显式用 `lv_font_montserrat_16`（行高 20），公式照用；不得换成 jbmono。

## 6. 子阶段划分（5G-1 … 5G-5）

体量只给相对量级（S/M/L），不给工期；每个子阶段开工时按计划逐 Task 实施，末尾有独立过门禁步骤。

| 子阶段 | 体量 | 内容 | 出口判据（独立可收口） |
|---|---|---|---|
| **5G-1 审计工具 + 基线** | M | `scripts/ui-center-check.py`（注册表、检测、判定、`--selftest`）；晋升 15 张基线 PNG；产出失败清单 | `--selftest` rc 0；对基线 rc 1 且覆盖 §2.1 全部离群样本；失败清单入库 |
| **5G-2 自绘原语统一** | M | `seq_draw_text` 居中 + `_top`/`_area`；6 个 helper；壳播放键；⋮ 菜单行 | 构建 0 警告；14 项 host rc 0；已手工居中的页单行输出逐像素不变；无新增离群页 |
| **5G-3 SEQ 逐盒** | L | 控制条 6 按钮、第二行工具、lane 名、步号表头、Store 对话框、步编辑对话框 | 门禁 seq 条目 0 FAIL；`seq.sh`/`step_edit.sh` rc 0；对话框截屏目检 |
| **5G-4 LVGL 页批 A/B** | L | A：MIXER/SOUND/TOOLS/SYSTEM/FM6P/DEVICE；B：PRESETS/SAMPLE/DSYN/PROJECTS + 壳/菜单复核 | 门禁全部页 0 FAIL；矩阵 36 PASS + 2 SKIP；`UI MEM` 池/对象不变 |
| **5G-5 全量收口** | M | 16 场景、矩阵、182 自检、heap、15 页 + 菜单截屏、文档同步、收口报告 | §9 全绿；证据包 + `closeout-phase5g.md`；人眼清单交用户 |

## 7. 实现细节

### 7.1 唯一公式与 API

```c
/* page_seq_roll.h —— 自绘文本（所有页面共用） */
void seq_draw_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y,
                   int32_t w, int32_t h, uint32_t color, lv_text_align_t align,
                   const char *text);              /* 默认：行盒总高居中 */
void seq_draw_text_top(...);                       /* 顶部对齐（例外，显式） */
void seq_draw_text_area(lv_layer_t *layer, const lv_font_t *font, const lv_area_t *area,
                        uint32_t color, lv_text_align_t align, const char *text);
void seq_draw_text_area_top(...);

/* theme.h —— LVGL label 的垂直内边距 */
static inline int32_t ui_text_pad_top(int32_t box_h, const lv_font_t *font);
static inline int32_t ui_text_pad_top_n(int32_t box_h, const lv_font_t *font, int32_t lines);
```

`seq_draw_text()` 的实现要点：`text_h` 取 `lv_text_get_size(&sz, text, font, 0, 0, w, LV_TEXT_FLAG_NONE)`
的 `sz.y`（失败/空文本退回 `lv_font_get_line_height(font)`）；`y_off = (h − text_h) / 2`，`h ≤ text_h` 时取 0；
区域改为 `{x, y + y_off, x + w − 1, y + y_off + text_h − 1}`，其余字段不变。

### 7.2 自绘迁移清单（Task 1 + 各页 Task）

| 文件:位置 | 现状 | 改为 | 归属 |
|---|---|---|---|
| `page_seq_roll.c:67 seq_draw_text` | area 顶部 | 行盒居中；新增 `_top`/`_area`/`_area_top` | Task 1 |
| `page_live.c:843 live_text` | `y+(h−line)/2`，`h=line` | 传 `(y,h)` 盒子 | Task 1 |
| `page_patterns.c:474 pat_text` | 同上 | 同上 | Task 1 |
| `page_recorder.c:483 rec_text` | 同上 | 同上 | Task 1 |
| `page_sample.c:225 stext` | 单行手工居中；多行顶部 | 传盒子；多行走统一居中 | Task 1（行为在 Task 4 复核） |
| `page_song.c:157 song_text` | 同上 | 同上 | Task 1（Task 4 复核） |
| `ui.c:592 shell_play_draw` | 图标手工居中 | 传 48×48 盒子；字体仍 Montserrat 16 | Task 1 |
| `shell_menu.c:62` | `y+(row−line)/2`、`h=line` | 传 40px 行盒 | Task 1 |
| `page_seq.c:347/361/396/1086` | 控制条/工具/表头/lane/对话框手调 y | 传真实盒子 | Task 2 |
| `page_seq_roll.c:405/1212` | lane 名/工具按钮 `y,rh` | 传盒子（居中后删除手工补偿） | Task 2 |
| `page_seq_stepdlg.c` 全部 `seq_draw_text` | `cy+4`、行高≠盒高、picker 行 | 传真实盒子/行盒 | Task 2 |
| `page_dsyn.c:440 draw_text` | area 顶部 + 调用点 `y1+8/+7` | 委托 `seq_draw_text_area`，调用点传真盒 | Task 4 |
| `page_sound.c:336 draw_text` | area 顶部 + `a.y1+6` | 同上 | Task 3 |
| `page_device.c:172 draw_row` | `+8` | 整行 36px 盒 | Task 3 |
| `page_device.c:248` 按钮 | `(H−20)/2` 手调 | 整按钮盒 | Task 3 |
| `page_fm6p.c:354 draw_text` | area 顶部 + `y+6/y+7` | 委托 + 传真盒 | Task 3 |
| `page_tools.c:223/245` | 内联 `+8/+18` | 委托 + 传真盒 | Task 3 |

### 7.3 LVGL label 迁移清单（Task 3/4）

| 位置 | 现值 | 期望（公式） | 归属 |
|---|---:|---|---|
| `page_mixer.c:180` | 12 | `ui_text_pad_top(44, jbmono_14)` = 14 | Task 3 |
| `page_system.c:131` | 10 | `ui_text_pad_top(44, jbmono_20)` = 11 | Task 3 |
| `page_system.c:140` | 4 | `ui_text_pad_top(44, jbmono_20)` = 11（按实际盒高） | Task 3 |
| `page_tools.c:126` | 52 | `ui_text_pad_top(140, jbmono_28)` = 55 | Task 3 |
| `page_params.c:889` | 4 | `ui_text_pad_top(BTN_H, jbmono_28)`（`BTN_H` 以宏为准） | Task 3 |
| `page_presets.c:117` | 17 | `ui_text_pad_top_n(72, jbmono_14, 2)` = 20 | Task 4 |
| `page_presets.c:139` | 11 | `ui_text_pad_top(PRE_BTN_H, jbmono_14)` | Task 4 |
| `page_projects.c:131` | 11 | 同上（`PRO_BTN_H`） | Task 4 |
| `page_dsyn.c:930/943` | 6 | `ui_text_pad_top(HEAD_H, jbmono_14)` = 8 | Task 4 |
| `text_input.c:150` | 16 | `ui_text_pad_top(TEXT_CTL_H, jbmono_20)` | Task 4 |
| `page_dsyn.c:834` | 6 | 保留（Montserrat 16 行高 20，32 盒 = 6） | — |

> 判定规则：**只改「固定高度盒 + 文本」的垂直居中 pad**；分节标题、纯上内边距、图标行不动。
> 每个保留的 `pad_top` 在 Task 报告里写一句理由。

### 7.4 多行与对话框

- **PRESETS `U01\nEMPTY`**：盒 144×72、jbmono_14（行高 16），`text_h = 32`，`y_off = 20`（现 17）。
- **SAMPLE 204×60 两行槽**：`text_h = 32`，`y_off = 14`（现 10）——先确认它是 LVGL label 还是自绘
  （`page_sample.c:1331` 附近），两条路径用同一公式。
- **SAMPLE 108/140/60×32 单行芯片**：按行盒 16 在 32 盒内 `y_off = 8`；`Play on` 的降部由门禁的字体表
  期望解释（§8.2），不额外下移。
- **SEQ Store 对话框**：`page_seq.c:1086-1095` 的 `y+14/24`、`y+40/26`、`y+16/32` 改为三行真实盒
  （标题行/说明行/按钮），按钮仍用 `SEQ_DLG_BTN_H`。
- **SEQ 步编辑对话框**：`page_seq_stepdlg.c` 的 `cy+4`、`cy+SEQ_SD_ROW_A_Y`、`cy+SEQ_SD_ROW_B_Y`、
  锁行、鼓行、picker 行全部按「卡片内行盒」传 `y/h`；LENGTH/CHORD 行在范围内。
- 多行块的 `text_h` 必须含行间距（`lv_text_get_size` 的高度已含），不得按「字高 × 行数」另算。

### 7.5 壳与页菜单

- 壳播放键 `ui.c:592`：图标 16pt Montserrat（行高 20）在 48×48 盒内 `y_off = 14`；现为
  `(48−20)/2 = 14`，改后逐像素相同。
- 壳标题/主/次状态 `ui.c:660/674/686`：已是 `(box_h − line_height)/2`，改用 `ui_text_pad_top()` 收敛写法，
  数值不变。
- ⋮ 菜单行 `shell_menu.c:62`：40px 行盒、jbmono_20（行高 21），`y_off = 9`（现 `(40−21)/2 = 9`），不变。

### 7.6 不变量（每个 Task 都要检查）

- 控件矩形、命中矩形、`TAP`/`UI CLICK` 坐标、对象数量、样式数量不变；`UI MEM` 的 `pool_used/delta`
  与 5F 基线相同（±0B；文本 API 不建对象）。
- 页面 est 不变；`Σest = 99,840` 不变。
- 不自绘路径引入 `lv_obj`；不改 `s_dx/s_dy` 原点约定。

## 8. 像素门禁 `scripts/ui-center-check.py`

### 8.1 输入与注册表

- 输入：一组 1280×720 RGB PNG（默认由 `screenshot_matrix.py --out` 产出，文件名 `<page>-<state>.png`）；
  也接受单文件/目录。同页多帧时默认只取 `<page>-default.png`，`--state NAME` 可覆盖（菜单帧用 `menu`）。
  默认只判注册表中在输入里存在的页（缺页在 stderr 警告，便于逐页 Task）；
  `--require-all` 时缺页 = FAIL（Task 5 全量用）。`--baseline DIR` 是 `--require-all` 的基线模式。
- 注册表（脚本内，纯数据）：每条 = `page / rect(x,y,w,h) / bg_rgb / label / font / lines / align / src`。
  `src` 写固件宏或文件:行（如 `page_seq.c:SEQ_BAR_BTN_H`），坐标从 §2.1 基线帧抄录，不重新发明。
- 覆盖下限：§2.1 表中**全部离群样本** + **每页 3 个代表控件**（含 LIVE/PATTERNS/SONG/RECORDER 的
  0 偏差对照）。预计 ≥80 条；最终条数与逐页分布回填 §13。

### 8.2 判定

1. **盒校验**：矩形内主色 = `bg_rgb`（±8/通道），否则报 `BOX DRIFT`（防止布局改动后仍测旧位置）。
2. **ink 提取**：向内缩 2px 排除圆角/边框；与底色 RGB 距离 >90 的像素为 ink；按空行切分为 1..n 行。
3. **单行**（`lines == 1`）：与多行/降部**同一口径**——用字体表算出的行盒位置作期望，
   实测 `top`/`bottom` **各自**与期望差 ≤1px 才 PASS。`|top − bottom|`（`d`）只作显示：
   降部字形（如 `Q`、`y/p/q`）ink 天然不对称，由字体表解释，**不再作为判据**
   （Task 22 校正：旧 `|top−bottom| ≤ 2` 会把 expected 与 actual 完全一致的 `Q` 误判为 FAIL）。
4. **多行/降部**（`lines > 1` 或 `mode=linebox`）：
   - 由生成字体 C 的 `line_height`、`base_line`、逐字 `box_h/ofs_y` 算出该 label 首行 ink 顶相对行盒顶的
     偏移 `ink_top_rel`（与 LVGL `lv_font_get_glyph_dsc_fmt_txt` 同规则）；
   - 期望首行 ink 顶 = `(box_h − lines×line_height)/2 + ink_top_rel`；
   - 期望末行 ink 底 = 上式 + `(lines−1)×line_height + ink_h_last`；
   - 实测与期望各差 ≤1px。
   `ink_top_rel` 的推导规则在 Task 0 用一张已知帧校准（SEQ `LIVE` 按钮：行盒顶 8、实测 ink 顶 11 ⇒
   `ink_top_rel = 3`），并把校准值写进 `--selftest`。
5. 任一 FAIL ⇒ 退出码 1，逐条打印 `PAGE BOX(label) expected top/bot actual top/bot d=PASS|FAIL`；
   `--json` 输出机器可读数组。

> 阈值**收紧不放宽**：单行与多行/降部都是同一行盒位置口径下的 **1px**（Task 23 由 2px 收紧；
> Task 22 起单行不再用 `|top−bottom|`）。期望由**同一字体表**推导，正确的整数布局应与期望一致或
> 最多差 ±1（字形抗锯齿/取整）；±2 会把「整体偏移 2px」当成正确，门禁失去意义。
> SAMPLE 的 `+3` 若是降部所致，则其期望值本身就是 `11/8`，登记为 PASS 对照（D1 的结果，不是豁免）。

### 8.3 输出与退出码

```
ui-center: pages=15 boxes=NN pass=NN fail=NN
  seq  x=464 y=90 96x32  label="LIVE"  expected top=11 bot=11  actual top=3 bot=19  d=-16  FAIL
...
ui-center: FAIL (exit 1)
```

- rc 0 = 全部 PASS；rc 1 = 有 FAIL / `--require-all` 缺页 / 盒漂移；rc 2 = 用法或解码错误。
- `--selftest`：用 PIL 画合成盒（居中→PASS、上偏 3px→FAIL、两行居中→PASS、两行顶部→FAIL、
  边框/圆角伪影→忽略、底色漂移→BOX DRIFT、降部字形→PASS、期望不匹配→FAIL），注入固定字体度量；
  rc 0 才允许跑真机帧。

### 8.4 先红后绿

- **Task 0（红）**：对 5F 最终固件的 15 张基线帧运行，必须 rc 1，并把每页 FAIL 清单写入
  `docs/dev/verify/5-pg-20261211/task-0-center-baseline.out`。清单至少覆盖 §2.1 的 SEQ/MIXER/SOUND/
  TOOLS/SYSTEM/FM6P/DEVICE/PRESETS/SAMPLE/DSYN 离群项。
  （Task 22 校正后单行也按行盒期望判定；Task 23 容差 2→1px 后，基线红覆盖
  seq/mixer/sound/tools/system/fm6p/device/presets/sample/dsyn/song 共 77 条；见该目录 README §9/§10。）
- **Task 5（绿）**：同一注册表对 5G 最终固件的 15 页 + 菜单帧运行 rc 0；`task-5-center-final.out`
  与基线清单逐页对照，FAIL 全消。

## 9. 验证方案

| 门禁 | 命令 | 判据 |
|---|---|---|
| 构建 | `scripts/build.sh --clean && scripts/build.sh` | 两次 rc 0；第二遍 0 警告/0 错误；`wc -c AGENTS.md ≤ 32,768`（Task 5 才改 AGENTS） |
| 烧录 | `scripts/flash.sh` | esptool `Hash of data verified`；启动无 fatal/abort/backtrace |
| host 14 项 | `host-test.sh`、`seq-test.sh`、`state-test.sh`、`knob-test.sh`、`sound-test.sh`、`seq-notes-test.sh`、`synth-test.sh`、`media-test.sh`、`sloop-rec-test.sh`、`editor-proto-test.sh`、`usb-fm1-test.sh`、`fm1-ctrl-test.sh`、`fm1-state-test.sh`、`fm1-sync-test.sh` | 全部 rc 0；`knob-test`/`sound-test` 的布局断言不放宽 |
| 像素门禁 | `python3 scripts/ui-center-check.py --selftest`；`python3 scripts/ui-center-check.py OUT_DIR` | selftest rc 0；基线 rc 1（Task 0）；最终 rc 0（Task 5） |
| 注入场景 | 16 条 `scripts/inject/*.sh`（`step_edit` ⑦ 仍为操作员待办） | 全部 rc 0；断言不放宽；`seq`/`step_edit` 至少各复跑一次 |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py PORT` | 38 条目（36 PASS + 2 SKIP，按链路条件）；锚点全绿；15 页 + 菜单帧齐全 |
| 设备自检 | `device-selftest.py PORT` ×2、`selftest-heap.py`、`desc-check.py` | 182/182 ×2、PASS、PASS |
| 池/对象 | `UI MEM`（SEQ 单页） | `base`、`pool_used`、`built=1` 与 5F 基线一致（±0B；无非文本对象新增） |
| 人眼 | 15 页 + 2 个对话框 + ⋮ 菜单截屏 | 无花屏/裁字/错位；同类控件高低一致；用户/操作员目检 |
| 证据 | 晋升 `docs/dev/verify/5-pg-20261211/` + `verification-log.md` | readme 门禁→命令→结论、SHA256SUMS、PNG、transcript、人眼清单 |

## 10. 风险与缓解

| # | 风险 | 影响 | 缓解 |
|---|---|---|---|
| 1 | **降部/升部字形**让 ink 平衡与行盒位置差 1–3px | 门禁假红或误修 | 门禁用字体表算期望行盒位置（§8.2）；不按 ink 居中改代码；SAMPLE `+3` 先复核再定性 |
| 2 | **`seq_draw_text` 默认从顶部改居中**会移动全部既有调用点 | 页面大面积位移/双补偿 | Task 1 先出全量调用点清单（§7.2）；原已手工居中的页要求逐像素不变；其余页在所属 Task 修 |
| 3 | **多行块**首行/末行位置与行距 | 槽卡/对话框文字偏上或压边 | 用 `lv_text_get_size` 的总高；PRESETS/SAMPLE/对话框逐盒截图；门禁多行模式覆盖 |
| 4 | **图标标签**（▶■▼）属 Montserrat 16，非 jbmono | 换错字体会裁字/偏移 | 图标调用点显式字体不变；公式用该字体行高；门禁不把图标当文本样本 |
| 5 | **点击区/对象/池**被顺手改动 | `TAP` 锚点/矩阵/est 回归 | 不改矩形/对象/样式；`UI MEM` 与矩阵锚点同 Task 验证；diff 审查只允许 `pad_top`/文本 y 变化 |
| 6 | **盒矮于文本**（`box_h < text_h`） | `y_off` 为负 → 裁字 | 公式钳 0；门禁报 `BOX TOO SHORT`；只调文本盒（不改控件矩形）或登记 DI |
| 7 | **对话框被视口裁切**（步编辑卡在滚动容器内） | 文字压边/被压暗层盖住 | Task 2 单独截屏两个对话框；`step_edit.sh` ⑦ 操作员项不改判据 |
| 8 | **证据基线漂移**（主题/字体/菜单帧） | 门禁对不上旧图 | Task 0 固定 5F 最终固件帧 + SHA256；最终帧同主题/同字号；菜单帧单独登记 |
| 9 | **`AGENTS.md` 32KB 门禁** | Task 5 无法登记脚本 | 本任务不碰 AGENTS；Task 5 先腾字节再改 §5.1/§5.5 |
| 10 | **门禁只覆盖注册表**，漏掉未登记控件 | 假绿 | 注册表下限 = 全部离群 + 每页 3 个代表；Task 5 加「每页至少 3 条」自检；人眼清单兜底 |

## 11. 留给实施者决定的事（只放真正局部）

1. `seq_draw_text_area()` 的签名细节（`area` 是否 `const`、是否复用 `lv_area_t`）——只要 §7.1 的语义不变。
2. 门禁注册表的组织方式（Python 列表 vs JSON 旁文件）；坐标必须来自基线帧，`src` 必须可追溯。
3. `ink_top_rel` 的校准样本（建议 SEQ `LIVE` 与 LIVE 页任一 0 偏差按钮各一条），校准值写进 `--selftest`。
4. 多行 ink 行的切分阈值（建议「连续空行 ≥2px 视为行间」），只要 PRESETS/SAMPLE 两条能稳定切成 2 行。
5. `ui_text_pad_top()` 的命名与是否加 `_n`（若 `lines` 恒由调用点常量给出，可只保留一个函数）。
6. 对话框内哪些行确需 `_top()`（例如说明段落左对齐长文本）；默认居中，例外逐条记录。
7. Task 3/4 的页批边界内，先改哪一页由实施者按截图风险排序；门禁按页给结论，不要求批内顺序。

## 12. 信息来源

- 本仓库代码：`firmware/components/sloop_ui/src/{page_seq_roll.c,page_seq_roll.h,page_seq.c,page_seq_stepdlg.c,
  page_live.c,page_patterns.c,page_recorder.c,page_sample.c,page_song.c,page_dsyn.c,page_sound.c,
  page_device.c,page_fm6p.c,page_tools.c,page_params.c,page_presets.c,page_projects.c,page_system.c,
  page_mixer.c,text_input.c,shell_menu.c,ui.c,theme.h,dsyn_layout.h}`、`src/fonts/jbmono_{14,20,28}.c`。
- 本仓库脚本：`scripts/screenshot_matrix.py`（`<page>-<state>.png` 产物）、`scripts/screenshot.py`、
  `scripts/font-metrics.py`（字体 C 解析先例）、`scripts/inject/seq.sh`、`step_edit.sh`、`scripts/soak.py`。
- 证据：`/tmp/opencode-5f/{vcenter-audit.txt,center-audit.py,seq-before.png}`；
  `docs/dev/verify/5-pf4-20261210/task-11-*.png` 与 `SHA256SUMS`。
- 文档：`docs/design/{002-port-roadmap,005-ui-architecture,008-param-pages,018-shell-menu-single-page-scope}.md`；
  `docs/dev/reference/{console-and-injection,scripts,verification-gates,firmware-map}.md`；
  `docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`（格式范本）。
- 上游/第三方：sloop-fm1 `bac9c05`、sloop-fm1-go `ed941b5`（仅版本基线；本阶段不改上游相关代码）。

## 13. 回填口（实施后填写，不得预先编造）

| 项 | 回填时机 | 值 |
|---|---|---|
| 基线帧 SHA256 / 张数 | Task 0 | **15 张**（`baseline/task-11-<page>.png`）+ 同一 5F 固件的菜单帧；`baseline/SHA256SUMS` 15 行、`sha256sum -c` 15/15 OK（seq `9dacc42b…`、live `152977fd…`、dsyn `e529bfae…`、menu 取 `5-pf4-20261210/task-12-matrix-run2/matrix-20261210-190938/presets-menu.png`） |
| 注册表条数与逐页分布 | Task 0 | **112 条 / 16 页**：seq 22、dsyn 18、mixer 12、sound 8、sample 8、tools 6、live 5、patterns 5、presets 5、song 4、fm6p 4、projects 3、system 3、device 3、recorder 3、menu 3 |
| 基线 FAIL 条数与页分布 | Task 0 | Task 0（TOL=2）：109 框 / 60 PASS / **49 FAIL**（seq 20、dsyn 16、sample 4、tools 3、song 2、presets 2、sound 1、system 1）；Task 23 收紧到 1px 后同一基线 **77 FAIL**（seq 20、mixer 12、sound 8、tools 6、dsyn 18、sample 4、device 3、presets 2、song 2、fm6p 1、system 1），先红语义不变 |
| SAMPLE `+3` 的定性（降部/缺陷） | Task 0 | **linebox 正确结果，不是缺陷**：`Play on` 实测 top=11 / bot=8；jbmono_14 行高 16、`base_line` 3、升部 `box_h` 10 ⇒ 期望 11/8，0 偏差。`Open`（p）、`Equal`（q）、`1 chop = 1 key`（p）同登记 PASS，**不下移** |
| 6 个 helper 迁移后逐像素相同的页清单 | Task 1 | **LIVE 全帧 diff `None`**；**PATTERNS（Drums 态）/ RECORDER** 逐框 `actual top/bottom/verdict` 与 5F 基线完全相同（rc 0、0 FAIL）；壳/菜单 Task 1 后与 5F 同值。SONG/SAMPLE 多行块按 D5 由顶部改居中（差异属预期，Task 4 复核） |
| 每个保留 `pad_top` 的理由 | Task 3/4 | `page_dsyn.c:834` 保留 6：Montserrat 16 在 32 盒（行高 18 ⇒ 公式 7，差 1px，不在三档字体表内）；DSYN kit/Reset chip 保留 6（同为 Montserrat 16，无注册项，避免无关像素抖动，注释已写明）。其余固定盒全部改用 `ui_text_pad_top[_n]()` |
| 最终门禁 PASS 条数 / 15 页截屏 SHA256 | Task 5 | **112 PASS / 0 FAIL / 16 页**（TOL 1px；`--require-all` rc 0）；15 页 + 菜单最终帧在 `final/`（矩阵 `matrix-20261211-115834`，36 张 + `matrix.csv` + `matrix.log` + 16 张联系表）；逐文件 SHA256 见目录 `SHA256SUMS`（185 项，`SHA256SUMS` 自身 SHA256 `67b0255896638ea3997bbf1738c675f0b5318562d60924f881cd6ec6c56cf4ab`；`sha256sum -c` 全 OK） |
| `UI MEM` base / pool_used / Σest | Task 5 | `registered=15 built=1 sum_est=99840`（与 5F 同）；`pool_used=9920 pool_free=53408 pool_total=63328`、`SEQ delta=1220` ⇒ **base=8700B**。比 5F 9,400B 低 700B（>128B）：`base=pool_used−delta` 的池碎片/取整噪声（Task 24 delta 1,192、Task 25 1,072–1,084、5F 自身 9,328–9,580），文本 API 不建对象、`est`/`registered` 未变，非回归（收口报告 §6） |
| 人眼清单结论 | Task 5（外部门禁） | ⚠️ **待用户/操作员**：`docs/dev/verify/5-pg-20261211/human-checklist.md` 27 条 `[人测]`，不计机器 PASS；机器侧 0 FAIL 不替代目检 |
