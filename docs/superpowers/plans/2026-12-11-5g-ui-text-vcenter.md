# 阶段 5G（全局文本垂直居中基线）实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
> 子代理驱动、**无 worktree**、每任务 push；分支 `feat/phase5g`（从 `dev` 拉，只合回 `dev`，不合 `main`）。
> **本文件由 Task 19 产出（只写文档）**；以下复选框供 5G 实施时回填，Task 19 不勾选、不改产品代码。
> **状态：计划（2026-12-11）**。

**Goal:** 把 15 页 + 72px 壳 + ⋮ 页菜单 + 两个对话框的文本垂直对齐收敛到唯一公式「行盒总高居中」，用像素门禁把「文字偏高/偏低」变成可回归的 FAIL。

**Architecture:** 两条实现路径共用同一公式：自绘路径把 `seq_draw_text()` 改成默认居中并新增顶部/面积变体，6 个本地 helper 改为传真实盒子；LVGL label 路径在 `theme.h` 增加 `ui_text_pad_top[_n]()`，替换所有固定尺寸文本控件的 `pad_top` 魔法数。门禁 `scripts/ui-center-check.py` 用注册表（页 + 矩形 + 期望标签）在同一批截屏上判单行/多行/降部按字体表算出的行盒位置 ±1。不改控件矩形、对象数、点击区、池占用。

**Tech Stack:** ESP-IDF 5.5.5 / LVGL 9 / `sloop_ui` 自绘页面 + LVGL label 混合；Pillow（检测/合成自测）；pyserial（截屏/注入，经既有脚本）。

**Spec:** `docs/superpowers/specs/2026-12-11-phase5g-ui-text-vcenter-design.md`（D1–D8、公式、范围、门禁、回填口）。

**分支与基线：** `dev` HEAD = `5969885`（2026-12-11，工作树干净；5F 最终固件 `976337c` 之后仅文档提交）。`feat/phase5g` 从该 HEAD 拉出。基线帧 `docs/dev/verify/5-pf4-20261210/task-11-*.png`（15 张）。

## Global Constraints

- **只改该改的**：不改页面数据边界（只认 AppState + EditCmd）、不改协议、不改注入坐标与 `TAP` 命中矩形。
- **几何不变量**：控件矩形、对象数、样式数、页面 est、`Σest=99,840`、`UI MEM base/pool_used` 全部不变；
  只允许 `pad_top` 与自绘文本 `y`/`h` 变化。
- **唯一公式**：`y_off = (box_h − lines×line_height)/2`；多行用 `lv_text_get_size` 的总高；整数除法向下取整；
  `box_h < text_h` 时取 0。禁止 ink bbox 居中、禁止逐控件目测微调。
- **阈值收紧不放宽**：单行与多行/降部统一按行盒期望位置 ±1px（Task 23 由 2px 收紧）。失败必须列页面/矩形/期望/实测。
- **图标不混字体**：`LV_SYMBOL_*` 仍用 `lv_font_montserrat_16`（行高 20），不得换 jbmono。
- **先红后绿**：Task 0 的基线门禁必须 rc 1；Task 5 的最终门禁必须 rc 0；中间 Task 只允许「不新增失败」。
- **AGENTS ≤32,768B**：Task 19 不碰 AGENTS；Task 5 落 `ui-center-check.py` 进 §5.1/§5.5 前先腾字节，每次编辑后 `wc -c`。
- **提交格式 AGENTS §7.2**：`<type>(<模块路径>): <中文祈使摘要>`；body 只含
  `[Motivation]/[Change_Set]/[Impact_AST]/[Infra_State]`；`fix` 另含 `[Root_Cause]/[Blast_Radius]`。
- **无人值守纪律**：需要人眼的步骤标 `[人测]`，只计 pending，不计 PASS；不物理拔插 USB、不按 FM-1 面板。

## Review Focus

1. **`seq_draw_text` 默认值从「顶部」改「居中」的连带位移**：全量调用点里既有「已手工居中」也有「依赖顶部」
   的；期望已手工居中的页（LIVE/PATTERNS/RECORDER/SONG 单行、壳、菜单）逐像素不变，其余由所属页 Task 修。
   （Task 1）
2. **降部字形被误判**：`Play on` 的 `y`、`U01` 之外的 lowercase；期望门禁按字体表算期望行盒位置，
   `+3` 若是降部则登记 PASS 对照，不为了凑 ink 平衡而下移文本。（Task 0/4）
3. **多行块**：PRESETS 144×72、SAMPLE 204×60、PROJECTS 卡、Store/步编辑对话框；期望首行/末行留白对称，
   不被视口/压暗层裁切。（Task 2/4）
4. **图标与窄盒**：48×48 播放键、▶■▼、`KILL HIGH` 两行垫；期望公式用各自字体行高，窄盒 `y_off` 钳 0 且不裁字。
   （Task 1/2）
5. **池与命中零回归**：文本 API 不建对象；期望 `UI MEM` 与 5F 基线一致、矩阵 38 条目锚点全绿、
   16 场景断言不放宽。（Task 5）

---

## Task 0: 审计工具 + 基线（门禁先红）

**Files:**
- Create: `scripts/ui-center-check.py`
- Create: `docs/dev/verify/5-pg-20261211/`（`baseline/` 15 张 PNG、`README.md`、`SHA256SUMS`）
- Create: `docs/dev/verify/5-pg-20261211/task-0-center-baseline.out` / `.json`
- Modify: `docs/dev/reference/scripts.md`（工具行，若 Task 19 未登记；按 §6 同提交）

**Interfaces:**
- Consumes: `docs/dev/verify/5-pf4-20261210/task-11-*.png`；`/tmp/opencode-5f/vcenter-audit.txt`、`center-audit.py`；
  生成字体 `firmware/components/sloop_ui/src/fonts/jbmono_{14,20,28}.c`（`line_height/base_line/glyph box_h/ofs_y`）。
- Produces: CLI `python3 scripts/ui-center-check.py [--selftest] [--json] [--baseline DIR] [--require-all] [PNG_OR_DIR …]`；
  rc 0 = 全 PASS，1 = FAIL/`--require-all` 缺页/盒漂移，2 = 用法错误。注册表条目
  `{page, rect, bg, label, font, lines, mode, src}`（`mode ∈ {center, linebox}`）。

- [x] **Step 1: 晋升基线帧并锁定 SHA256**

```bash
mkdir -p docs/dev/verify/5-pg-20261211/baseline
cp docs/dev/verify/5-pf4-20261210/task-11-*.png docs/dev/verify/5-pg-20261211/baseline/
cp /tmp/opencode-5f/vcenter-audit.txt docs/dev/verify/5-pg-20261211/vcenter-audit.txt
cd docs/dev/verify/5-pg-20261211 && sha256sum baseline/task-11-*.png > SHA256SUMS
```

判据：15 个文件；`sha256sum -c SHA256SUMS` 全 OK；每张 PNG 为 1280×720、RGB。
Expected: `15` 行；`SHA256SUMS` 中每行与 `5-pf4-20261210/SHA256SUMS` 对应行一致。

- [x] **Step 2: 先写失败的 `--selftest`（TDD）**

`--selftest` 用 PIL 造合成盒（不画真字，直接画 ink 块），至少 6 例：
1. 32px 盒、ink 行 11..20（10px）⇒ PASS；
2. 32px 盒、ink 行 3..12 ⇒ FAIL `d=-16`；
3. 72px 盒、两行 ink（20..29、36..45）⇒ PASS（`linebox`）；
4. 72px 盒、两行 ink（10..19、26..35）⇒ FAIL（顶部对齐）；
5. 32px 盒 + 1px 边框/圆角伪影 ⇒ 忽略边框后 PASS；
6. 盒内主色与注册底色差 >8/通道 ⇒ `BOX DRIFT` FAIL。

先只建脚本骨架（argparse + 固定退出 2），运行确认失败：

```bash
python3 scripts/ui-center-check.py --selftest; echo "rc=$?"
```

Expected: `rc=2`（未实现），输出含 `--selftest not implemented`。

- [x] **Step 3: 实现检测/判定**

实现 §8.2 的盒校验、ink 提取、按空行切行、单行与 `linebox` 同一口径（actual vs 字体表行盒期望 ±2）、
`--json` 与 FAIL 行格式。字体表解析照 `scripts/font-metrics.py` 的 `#define`/C 解析先例，只读生成字体源。

判据：`python3 scripts/ui-center-check.py --selftest` rc 0，8 例逐条 PASS。

- [x] **Step 4: 建注册表（≥80 条，覆盖 §2.1 全部离群样本 + 每页 3 个代表）**

至少包含：
- SEQ：控制条 `LIVE/SEND/CLEAR/FIT/−12/+12` 6 条；第二行工具 7 条；lane 名 2 条；步号表头 2 条；
  两个对话框各 2 条（标题/按钮）。
- MIXER：12 个 `MUTE/SOLO/EDIT` 各 1 条（或按轨 4 条 + 断言同类）。
- SOUND：3 个 `±` + 2 个状态条；TOOLS：2 个大按钮；SYSTEM：行 1 + 按钮 1；FM6P：2 条；DEVICE：1 条。
- PRESETS：2 个槽卡 + 1 个动作按钮；SAMPLE：4 个 204×60 + 3 个 32 高芯片；DSYN：16 个鼓垫全登记（同尺寸循环生成）。
- LIVE/PATTERNS/SONG/RECORDER：各 3 条 0 偏差对照；壳：播放键 + 标题 + 主/次状态；菜单：3 行。
每条 `src` 写宏/文件行；坐标从基线帧抄录。

判据：注册表自检输出条数 ≥ 80；每页 ≥3 条（脚本内自检，缺页 rc 2）。

- [x] **Step 5: 跑基线，产出失败清单（门禁先红）**

```bash
set -o pipefail
python3 scripts/ui-center-check.py docs/dev/verify/5-pg-20261211/baseline \
  | tee docs/dev/verify/5-pg-20261211/task-0-center-baseline.out
echo "rc=$?"
python3 scripts/ui-center-check.py --json docs/dev/verify/5-pg-20261211/baseline \
  > docs/dev/verify/5-pg-20261211/task-0-center-baseline.json
```

Expected: rc 1；输出含 `ui-center: FAIL`；FAIL 至少覆盖
`seq`（控制条/工具/lane/表头）、`mixer`（12）、`sound`（5）、`tools`（2）、`system`（2）、`fm6p`（2）、
`device`（1）、`presets`（2+）、`sample`（4+3）、`dsyn`（4+）。
若 SAMPLE `+3` 经字体表复核为降部，则这些条目为 PASS 并在 `README.md` 注明「基线对照，不是缺陷」。

- [x] **Step 6: 写证据 README 并提交**

`README.md`：门禁 → 命令 → 结论、基线帧来源/固件号、注册表条数、FAIL 页分布、SAMPLE `+3` 定性。

```bash
git add scripts/ui-center-check.py docs/dev/verify/5-pg-20261211 docs/dev/reference/scripts.md
git commit -F - <<'MSG'
test(scripts): 新增文本垂直居中像素门禁与 5G 基线

[Motivation]
5G 需要可回归的像素判据：先固化 5F 基线失败清单（红），再改产品代码。

[Change_Set]
- 新建 scripts/ui-center-check.py（注册表、检测、判定、--selftest）
- 新建 docs/dev/verify/5-pg-20261211/{baseline/,SHA256SUMS,README.md,task-0-center-baseline.out,json}
- 修改 docs/dev/reference/scripts.md 的脚本行

[Impact_AST]
- 新增脚本 CLI：--selftest/--json/--baseline/--require-all/--state
- 依赖 Pillow；不改固件、不改既有脚本

[Infra_State]
新增证据目录（入库）；无构建产物
MSG
```

**Verification:** `--selftest` rc 0；基线 rc 1 且 FAIL 覆盖 §2.1 全部离群页；`SHA256SUMS` 全 OK。

**Commit:** `test(scripts): 新增文本垂直居中像素门禁与 5G 基线`

> **回填（Task 26）**：15 张基线 + `SHA256SUMS` 15/15 OK；注册表 **112 条 / 16 页**（≥80、每页 ≥3）；
> `--selftest` 先红 rc 2（`task-0-selftest-red.log`）后绿 8/8；基线 TOL 2 时 49 FAIL，Task 23 收紧 1px
> 后 77 FAIL；SAMPLE `Play on`（`+3`）判 `linebox` PASS、不下移。README §1–§7 为回填。

**Risk:** 字体表推导与 LVGL 实际差 >2px → 用 SEQ `LIVE`（行盒顶 8、ink 顶 11）校准 `ink_top_rel=3` 并固化进 `--selftest`。

---

## Task 1: 自绘原语统一（不改变已居中页的像素）

**Files:**
- Modify: `firmware/components/sloop_ui/src/page_seq_roll.c:67`、`page_seq_roll.h`
- Modify: `firmware/components/sloop_ui/src/theme.h`（`ui_text_pad_top[_n]` 内联 helper）
- Modify: `page_live.c:843`、`page_patterns.c:474`、`page_recorder.c:483`、`page_sample.c:225`、
  `page_song.c:157`、`ui.c:592`、`shell_menu.c:62`

**Interfaces:**
- Produces: `seq_draw_text()`（默认行盒居中）、`seq_draw_text_top()`、`seq_draw_text_area()`、
  `seq_draw_text_area_top()`；`ui_text_pad_top(int32_t box_h, const lv_font_t *font)`、
  `ui_text_pad_top_n(int32_t box_h, const lv_font_t *font, int32_t lines)`（返回 `int32_t`，下限 0）。
- Consumes: `lv_text_get_size()`、`lv_font_get_line_height()`（LVGL 9）。

- [x] **Step 1: 全量调用点清单**

```bash
grep -rn "seq_draw_text" firmware/components/sloop_ui/src firmware/main \
  > /tmp/5g-seq-draw-text-callers.txt
```

对每处分类：`box`（传整盒、当前顶部对齐，居中后应移动）、`manual`（已 `y+(h−line)/2`，迁移后应不变）、
`line`（`h=line`，公式退化为 0）、`top-intent`（必须保留顶部，改 `_top`）。
判据：清单写入任务报告；`top-intent` 集合为空或逐条给出理由。

回填：45 处（含声明/实现）。`top-intent` 集合**为空**；`box` = page_seq/page_seq_stepdlg/page_seq_roll 的
Task 2 调用点与壳/菜单；`manual` = 6 个本地 helper（迁移后应不变）；`line` = helper 内的 `h=line`；
`page_live.c` 两行 KILL HIGH 直调传 `2×line`（`h == text_h`，公式退化为 0，保持原样）。

- [x] **Step 2: 实现原语与 theme helper**

`seq_draw_text()` 内部：

```c
lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
int32_t text_h = h;
if (text != NULL && text[0] != '\0') {
    lv_point_t sz;
    lv_text_get_size(&sz, text, font, 0, 0, w, LV_TEXT_FLAG_NONE);
    if (sz.y > 0) text_h = sz.y;
}
int32_t off = (h > text_h) ? (h - text_h) / 2 : 0;
a.y1 = y + off; a.y2 = a.y1 + text_h - 1;
lv_draw_label(layer, &dsc, &a);
```

`_area` 版本直接对 `area` 收窄；`_top` 版本 `off = 0`。
`ui_text_pad_top()` 用 `lv_font_get_line_height(font)` 同式；`_n` 乘 `lines`。

判据：`scripts/build.sh` rc 0（两遍，第二遍 0 警告）。

- [x] **Step 3: 迁移 6 个 helper + 壳 + 菜单**

对每个 helper：删 `const int32_t line = ...` 与 `(h-line)/2`，删 `h=line` 的实参替换，直接传 `(x, y, w, h)`。
`page_sample.c`/`page_song.c` 的多行分支合并为同一调用（不再 `if '\n'` 分叉）。
`ui.c` 播放键改为 48×48 盒 + Montserrat 16；`shell_menu.c` 改为 40px 行盒。
壳标题/主/次状态的 `pad_top` 改为 `ui_text_pad_top(...)`（数值不变）。

- [x] **Step 4: 验「已手工居中的页逐像素不变」**

烧录后截 LIVE/PATTERNS/RECORDER（矩阵产物在 `--out DIR/matrix-<时间戳>/` 下，不在 DIR 根）：

```bash
scripts/flash.sh
python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages live,patterns,recorder --out /tmp/5g-task1
python3 - <<'EOF'
from PIL import Image, ImageChops
a = Image.open("docs/dev/verify/5-pg-20261211/baseline/task-11-live.png").convert("RGB")
b = Image.open("/tmp/5g-task1/matrix-<时间戳>/live-default.png").convert("RGB")
print("live", ImageChops.difference(a, b).getbbox())
EOF
```

Expected/实测口径：
- **LIVE**：全帧 diff `None`（矩阵归一到 palette 5 后与基线逐像素一致）。
- **PATTERNS/RECORDER**：全帧有动态区域（缩略图/播放头/电平），**不用全帧 diff**；对 baseline 与矩阵帧各跑
  `python3 scripts/ui-center-check.py --json …`，逐框比较 `actual top/bottom/verdict`，必须完全相同。
  注意 PATTERNS 的 kind chip 有选中态底色：基线帧是 Drums 选中，而矩阵 `default` 会显式切 Piano；
  对比时取矩阵 `patterns-drums.png` 对齐基线状态（否则登记底色不同报 `BOX DRIFT`，不是几何回归）。
- **RECORDER** 用 `recorder-default.png` 直接对比。
- `song`/`sample` 允许不同（多行块改居中，归 Task 4 复核），记录 diff 区域到任务报告。

- [x] **Step 5: 门禁不新增失败 + host 回归**

```bash
python3 scripts/ui-center-check.py --selftest
python3 scripts/ui-center-check.py /tmp/5g-task1 || true
scripts/host-test.sh && scripts/seq-test.sh && scripts/state-test.sh && scripts/knob-test.sh
```

Expected: selftest rc 0；`/tmp/5g-task1` 的失败页集合 ⊆ Task 0 基线集合（无新增页；默认只判输入中存在的页）；
host 四项 rc 0。回填：selftest rc 0；三页按注册表状态对齐后 rc 0（0 FAIL、逐框 JSON 相同）；host 4/4 rc 0。
未抓页（seq/song/sample 等）本任务不判，留给所属 Task。

- [x] **Step 6: 提交**

```bash
git add firmware/components/sloop_ui/src
git commit -F - <<'MSG'
refactor(components/sloop_ui): 统一自绘文本为行盒居中

[Motivation]
自绘文本原语从区域顶部绘制，6 个页面各自手抄 (h-line)/2；需要单一公式与单一实现。

[Change_Set]
- page_seq_roll.c/.h：seq_draw_text 默认行盒居中；新增 _top/_area/_area_top
- theme.h：新增 ui_text_pad_top[_n]() 内联公式
- page_live/page_patterns/page_recorder/page_sample/page_song/ui.c/shell_menu.c：helper 改为传真实盒子

[Impact_AST]
- seq_draw_text 语义变更（默认居中）；新增 4 个自绘 API + 2 个 theme inline
- 调用链不变；控件矩形/对象/池不变

[Infra_State]
无
MSG
```

**Verification:** 构建两遍 0 警告；LIVE/PATTERNS/RECORDER 像素 diff `None`；门禁无新增失败页；4 项 host rc 0。

**Commit:** `refactor(components/sloop_ui): 统一自绘文本为行盒居中`

**Risk:** 某调用点原本依赖顶部（例如多行说明段落）→ 用 `seq_draw_text_top()` 显式保留，逐条记录，不默认迁就。

---

## Task 2: SEQ 逐盒修（控制条/工具条/lane/表头/两个对话框）

**Files:**
- Modify: `firmware/components/sloop_ui/src/page_seq.c`（控制条 `347/361/372`、对话框 `1086-1095`、
  lane 名 `396`、表头 `1183`）
- Modify: `page_seq_roll.c`（工具 `1212`、lane `405`）
- Modify: `page_seq_stepdlg.c`（全部 `seq_draw_text`：`cy+4`、A/B 行、锁行、鼓行、picker 行）
- Modify: `page_seq_stepdlg.h`（仅当需要行盒宏；不改几何值）

**Interfaces:**
- Consumes: Task 1 的 `seq_draw_text()` 默认居中与 `_top()`。
- Produces: 无新 API；SEQ 所有文本调用点传「真实盒子」。

- [x] **Step 1: 控制条与工具条**

> **回填（Task 23）**：Task 1 已覆盖，本任务仅验证——`seq_draw_text` 默认居中后，控制条/工具条调用点原本就传按钮盒（`y` + `SEQ_BAR_BTN_H`），未再改代码。门禁 `seq` 22 框 0 FAIL。

把 `seq_draw_text(..., y, ..., SEQ_BAR_BTN_H, ...)` 的 `y` 保持按钮顶、`h` 保持 `SEQ_BAR_BTN_H`（已有盒，
居中由原语完成）；删除 hint 的 `a.y1 + SEQ_BAR_ROW1_H + (SEQ_BAR_ROW2_H − SEQ_BAR_BTN_H)/2` 手工偏移，
改为该行的真实盒（`row1_h` 起、`row2_h` 高）。工具按钮 `k_tool_w/SEQ_TOOL_H` 直接传盒。

判据：`UI seq` 截屏；门禁 `seq` 的控制条/工具条目 0 FAIL。

- [x] **Step 2: lane 名与步号表头**

> **回填（Task 23）**：Task 1 已覆盖，本任务仅验证——lane 名与表头调用点已传 `SEQ_ROW_H` / `SEQ_HDR_H` 盒，未再改代码；lane `C4`/`C3` 与表头步 10 均 0 FAIL。

`page_seq.c:396` 的 lane 名改传 `SEQ_ROW_H` 盒；`page_seq.c:1183` 的表头改传 `SEQ_HDR_H` 盒。
`page_seq_roll.c:405` 的 lane 名同理。删除任何 `+ (row − line)/2` 残留。

- [x] **Step 3: Store 对话框（`page_seq.c:1086`）**

> **回填（Task 23）**：Task 1 已覆盖，本任务仅验证——标题 `UNSENT STORE DRAFTS`（620×32）与 `SEND ALL`/`DISCARD`/`CANCEL`（184×44）实测 top/bot 与行盒期望各差 0（`task-23-seq-center.out`），未改代码。

`RELOAD_SEND` 标题/说明、`UNSENT STORE DRAFTS` 标题、三个按钮：改成各自行盒（标题 y+14 h24 → 真实标题行；
说明 y+40 h26；按钮 `SEQ_DLG_BTN_H`），由原语居中。判据：打开对话框截屏，三行/按钮无压边。

- [x] **Step 4: 步编辑对话框（`page_seq_stepdlg.c`）**

> **回填（Task 23）**：Task 1 已覆盖，本任务仅验证——合成轨 `STEP n`/`LENGTH`/`ACCENT` 与鼓轨 `STEP n`/`KICK`/`ON` 六个盒实测各差 0（32px 盒期望 11/11、24px 盒期望 7/7），未改代码。

`draw_button`/`draw_chip` 传 `SEQ_SD_BTN_H`/`SEQ_SD_CHIP_H` 盒；`cx+16, cy+4` 改 `cy` 起真实行盒；
A 行 LENGTH/CHORD、B 行 NUDGE/FILL、锁行、鼓行、picker 行全部 `y/h` 同源。
判据：合成轨与鼓轨各打开一次对话框截屏。

- [x] **Step 5: 门禁 + 注入 + 构建**

> **回填（Task 23）**：沿用 Task 1 固件（设备已烧，本任务无固件改动、未重跑 build/flash）。门禁：`/tmp/5g-seq-now` 的 `seq-default` rc 0（seq 22 + menu 3 框，0 FAIL）；场景：`seq.sh` rc 0（`WARN=1` = ⑨a2 轨 1 无空步 SKIP）、`step_edit.sh` rc 0（`WARN=0`，⑦ 操作员待办不计 FAIL）。同轮修正两处注入侧假红（⑥ `-12` 按钮探针避开居中后的字形；⑨a2 空步候选限定在轨 LEN 内），断言未改。

```bash
scripts/build.sh && scripts/flash.sh
python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages seq --out /tmp/5g-seq
python3 scripts/ui-center-check.py /tmp/5g-seq
scripts/inject/seq.sh /dev/ttyACM0; scripts/inject/step_edit.sh /dev/ttyACM0
```

Expected: 构建 0 警告；门禁 `seq` 0 FAIL；两个场景 rc 0（`step_edit` ⑦ 操作员待办不计 FAIL）；
对话框截屏目检无裁字。

- [x] **Step 6: 提交（fix）**

> **回填（Task 23）**：无需提交——全部盒 ≤1px，`CODE_FIX=none`，未改 `page_seq*.c/.h`。本任务的提交是 `test(scripts)`（门禁容差）与 `docs(docs)`（回填/证据）；注入侧两处修正单独 `fix(scripts)`。

```bash
git add firmware/components/sloop_ui/src/page_seq*.c firmware/components/sloop_ui/src/page_seq*.h
git commit -F - <<'MSG'
fix(components/sloop_ui): SEQ 文本按行盒垂直居中

[Root_Cause]
自绘 seq_draw_text 从区域顶部绘制；SEQ 控制条/工具/lane/表头/对话框直接传整盒，
且对话框另手调 y 偏移，导致文字整体偏高 13–18px。

[Blast_Radius]
仅 SEQ 页与两个模态对话框的文本 y/h；控件矩形、命中、TAP 坐标、对象数不变。

[Motivation]
SEQ 是用户反馈的现场页，且两个对话框的手调 y 偏移最集中。

[Change_Set]
- page_seq.c：控制条/工具条/lane 名/步号表头/Store 对话框改传真实盒子
- page_seq_roll.c：工具按钮/lane 名同源
- page_seq_stepdlg.c：A/B 行、锁行、鼓行、picker 行改传行盒

[Impact_AST]
- 仅文本绘制区域；命中/矩形/对象数不变

[Infra_State]
无
MSG
```

**Verification:** 门禁 `seq` 0 FAIL；`seq.sh`/`step_edit.sh` rc 0；构建 0 警告。

**Commit:** `fix(components/sloop_ui): SEQ 文本按行盒垂直居中`

**Risk:** 对话框卡片在滚动视口内被裁 → 只调文本盒，不改卡片/视口矩形；若必须改卡片，登记 DI 并单独评审。

---

## Task 3: LVGL 页批 A（MIXER / SOUND / TOOLS / SYSTEM / FM6P / DEVICE）

**Files:**
- Modify: `page_mixer.c:180`（`pad_top` → `ui_text_pad_top(44, jbmono_14)`）
- Modify: `page_sound.c:336`（`draw_text` 委托 `seq_draw_text_area`；删 `a.y1+6` 调用点）
- Modify: `page_tools.c:126`（大 chip `pad_top`）、`page_tools.c:223/245`（内联 label 传真盒）
- Modify: `page_system.c:131/140`（行/芯片 `pad_top`）
- Modify: `page_fm6p.c:354`（`draw_text` 委托；删 `y+6/y+7`）
- Modify: `page_device.c:172/248`（行盒 36px；按钮整盒）
- Modify: `page_params.c:889`（按钮 `pad_top`，`BTN_H` 以宏为准）

**Interfaces:**
- Consumes: `seq_draw_text_area[_top]()`（Task 1）、`ui_text_pad_top[_n]()`（Task 1）。
- Produces: 无新 API。

- [x] **Step 1: 逐页替换 `pad_top` 魔法数**

> **回填（Task 24）**：MIXER 按钮 44 盒 → 14；SYSTEM 行 44 → 11（jbmono_20 行高 21）、芯片 30 → 4；
> TOOLS 大 chip 140 → 55；参数页 ± 40 → 5（jbmono_28 行高 30）。`page_dsyn.c:834` 保留：Montserrat 16
> 在 32 盒 pad 6 已符合其行高，不在本批字体表内。

按 Spec §7.3 表逐项替换；`page_dsyn.c:834`（Montserrat 16，32 盒 = 6）保留。每个保留项写理由。

判据：`cd firmware/components/sloop_ui/src && grep -rn "pad_top" page_mixer.c page_sound.c page_tools.c page_system.c page_fm6p.c page_device.c page_params.c`
只剩公式调用或已记录的上内边距。

- [x] **Step 2: 自绘 helper 改委托 + 传真盒**

> **回填（Task 24）**：SOUND/FM6P `draw_text` 委托 `seq_draw_text_area`；选择条/提示行删除 `+6`，
> FM6P chip/按钮删除 `+6/+7`；TOOLS REC 标题/三格删除 `+8/+18`；DEVICE 行删除 `+8`、模式按钮删除
> `(H−20)/2`；参数页 SOUND 页眉行删除 `+6`（名字缓冲仍需 `text_local`，用同一 `ui_text_pad_top` 公式）。

`page_sound.c`/`page_fm6p.c` 的私有 `draw_text`、`page_device.c` 的 `draw_row`、`page_tools.c` 的内联
`lv_draw_label`：保留各自签名，内部改调 `seq_draw_text_area()`；调用点把 `y+6/+7/+8/+18` 收回真实盒
（选择条/提示/行/格子/按钮）。

判据：`page_sound.c`/`page_fm6p.c`/`page_device.c`/`page_tools.c` 不再出现手调文本 y 常量
（`+6`/`+7`/`+8`/`+18` 仅允许出现在非文本布局）。

- [x] **Step 3: 构建 + 烧录 + 逐页截屏 + 门禁**

> **回填（Task 24）**：build ×2 rc 0（0 警告）；flash 3× `Hash of data verified`；矩阵 rc 0（18 帧，
> `device-no-link` 按硬件条件 SKIP）。门禁帧：mixer/tools/system/fm6p 取 `-default`，device 取
> `-connected`（基线为已连接态），sound 取新抓 `track1`（矩阵 default 选中轨 2，与基线轨 1 底色不同会
> `BOX DRIFT`）。6 页 36 框（8/12/6/3/4/3）全 PASS；证据 `task-24-batch-a.{out,json}` + `task-24-*.png`。

```bash
scripts/build.sh && scripts/flash.sh
python3 scripts/screenshot_matrix.py /dev/ttyACM0 \
  --pages mixer,sound,tools,system,fm6p,device --out /tmp/5g-batch-a
python3 scripts/ui-center-check.py /tmp/5g-batch-a
```

Expected: 构建 0 警告；门禁这 6 页 0 FAIL。

- [x] **Step 4: 场景回归**

> **回填（Task 24）**：`mixer`/`sound`/`sys`/`params`/`device` 五条场景全部 rc 0、`WARN=0`；FM-1 在链，
> `device.sh` 无 SKIP；未放宽任何断言。

```bash
scripts/inject/mixer.sh /dev/ttyACM0
scripts/inject/sound.sh /dev/ttyACM0
scripts/inject/sys.sh /dev/ttyACM0
scripts/inject/params.sh /dev/ttyACM0
scripts/inject/device.sh /dev/ttyACM0 || true   # 未接 FM-1 的条件分支
```

Expected: 已接条件下 rc 0；`device.sh` 未接条件按既有 SKIP/WARN 口径，不新增 FAIL；
`params.sh` 覆盖 `page_params.c`（不在 15 页注册表内，用场景 + 截屏验证）。

- [x] **Step 5: 池/对象不变量**

> **回填（Task 24）**：`UI seq` → `UI MEM pool_used=10668 pool_free=52544 pool_total=63212 built=1
> sum_est=99840`，SEQ `delta=1192`（base 9476）。5F 收口 base 9,400；差值落在 5F 多次 `page=seq`
> 读数 9,328–9,580 的池噪声内，文本 API 不建对象、各页 est 未变。

```bash
# 经 console 切到 SEQ 单页并读 UI MEM
python3 - <<'EOF'
import serial, time
s = serial.Serial("/dev/ttyACM0", 115200, timeout=2)
time.sleep(0.2)
s.write(b"UI seq\nUI MEM\n")
time.sleep(0.5)
print(s.read(8192).decode(errors="replace"))
EOF
```

Expected: `built=1`；`pool_used/base` 与 5F 收口记录一致（±0B）。

- [x] **Step 6: 提交（fix）**

> **回填（Task 24）**：`fix(components/sloop_ui)` 提交 7 个页面文件；门禁字体登记修正单独
> `fix(scripts)`（SYSTEM OFF=jbmono_20、SOUND ±=jbmono_28，均为控件真实字体，非放宽容差）；证据与
> 本回填随 `docs(docs)` 提交。

```bash
git add firmware/components/sloop_ui/src/page_{mixer,sound,tools,system,fm6p,device,params}.c
git commit -F - <<'MSG'
fix(components/sloop_ui): LVGL 页批 A 文本按行盒居中

[Root_Cause]
固定尺寸 label 的 pad_top 是手调常数，未按行高计算；自绘页另手调 +6/+7/+8/+18。

[Blast_Radius]
MIXER/SOUND/TOOLS/SYSTEM/FM6P/DEVICE 与参数页按钮的文本垂直位置；矩形/对象/池不变。

[Motivation]
这 6 页是盲扫离群样本最集中的一批，且都是固定尺寸盒 + 单行文本。

[Change_Set]
- page_mixer.c：按钮 pad_top 12 → ui_text_pad_top(44, jbmono_14)
- page_system.c：行/芯片 pad_top 用公式
- page_tools.c：大 chip pad_top + 内联 label 传真盒
- page_params.c：按钮 pad_top 用公式
- page_sound.c/page_fm6p.c/page_device.c：私有 draw_text/draw_row 委托居中，删除手调 y

[Impact_AST]
- 仅文本垂直位置；TAP 命中、控件矩形、对象数、UI MEM 不变

[Infra_State]
无
MSG
```

**Verification:** 6 页门禁 0 FAIL；相关场景 rc 0；`UI MEM` 不变量。

**Commit:** `fix(components/sloop_ui): LVGL 页批 A 文本按行盒居中`

**Risk:** `page_tools.c:126` 的 140px 大 chip 行高 30 → `pad_top=55`；若视觉仍偏，先确认字体行高，不调公式。

---

## Task 4: LVGL 页批 B（PRESETS / SAMPLE / DSYN 鼓垫 / PROJECTS）+ 壳/菜单复核

**Files:**
- Modify: `page_presets.c:117/139`（两行槽卡 `pad_top_n(72, jbmono_14, 2)=20`；按钮）
- Modify: `page_projects.c:131`（按钮）、`page_projects.c` 卡片文本（自绘或 label，按实际）
- Modify: `page_sample.c:1331` 附近（4 个 204×60 槽）与 `108/140/60×32` 芯片的文本盒
- Modify: `page_dsyn.c:930/943`（`pad_top`）、`page_dsyn.c:440/644-650`（鼓垫/动作卡传真盒）
- Modify: `text_input.c:150`（模态按钮）
- Modify: `page_song.c`（多行卡；Task 1 后复核）
- Modify: `ui.c`/`shell_menu.c`（仅复核，必要时数值收敛）

**Interfaces:**
- Consumes: Task 1 的公式与 helper；Task 0 的注册表（PRESETS/SAMPLE/DSYN/PROJECTS 条目）。
- Produces: 无新 API。

- [x] **Step 1: PRESETS / PROJECTS**

> **回填（Task 25）**：两行槽卡 `pad_top` 17 → `ui_text_pad_top_n(PRE_CELL_H=72, jbmono_14, 2)`=20；
> PRESETS 按钮 11 → `ui_text_pad_top(PRE_BTN_H=40, jbmono_14)`=12；PROJECTS 按钮同公式
> （`PROJ_BTN_H=40`）。PROJECTS 卡片的字母/详情是 `lv_obj` 内自由定位（40pt/20pt），不是固定盒，
> 未动。门禁 presets 5/5、projects 3/3 全 0 偏差；截屏两行卡上下留白对称（`task-25-presets.png`、
> `task-25-projects.png`）。

`page_presets.c:117` 17 → `ui_text_pad_top_n(72, jbmono_14, 2)`；`page_presets.c:139` 与
`page_projects.c:131` 的按钮改公式。PROJECTS 卡若为自绘，按卡片真实盒居中；若为 label，用 `_n`。

判据：`--pages presets,projects` 门禁 0 FAIL；两页截屏两行卡上下留白对称。

- [x] **Step 2: SAMPLE**

> **回填（Task 25）**：4 张 204×60 引擎卡在 `draw_engine`，是「标签 + 值」两段 `stext`（不是单一
> 多行 label）；两段改为同一 `ui_text_pad_top_n(SAMPLE_ENG_H=60, jbmono_14, 2)`=14 起、行距 =
> `lv_font_get_line_height(jbmono_14)`=16，等价于两行整块居中。`Play on` / `Open` / `Equal` /
> `1 chop = 1 key` 芯片 Task 1 已覆盖（行盒居中），未动；`Play on` 的降部门禁 PASS，不下移。
> 门禁 sample 8/8 全 0 偏差（CHOP 帧——`Equal` / `1 chop = 1 key` 只在 CHOP 存在，`Open` 两模式都有；
> `task-25-sample.png`）。

4 个 204×60 槽（两行）：先确认路径（`page_sample.c:1331` 是页底卡还是槽；槽卡在 `draw_pads`/`draw_files` 内），
label 用 `pad_top_n(60, jbmono_14, 2)`，自绘用 `seq_draw_text` 盒。
`108/140/60×32` 芯片保持行盒居中；`Play on` 的降部若门禁判 PASS，**不下移**。

判据：`--pages sample` 门禁 0 FAIL；4 个槽卡上下留白差 ≤2。

- [x] **Step 3: DSYN 鼓垫与头部**

> **回填（Task 25）**：`draw_text` 改为委托 `seq_draw_text_area`；16 个鼓垫文本盒 = 整垫盒
> （原 `r.y1+8 .. r.y2−2`）；动作卡文本盒 = `r.y1 .. r.y2`（原 `+7`）；`s_name` / `s_status`
> `pad_top` 6 → `ui_text_pad_top(DSYN_HEAD_H=32, jbmono_14)`=8；kit chip 保留 6（Montserrat 16
> 行高 18 ⇒ 公式 7，差 1px；无门禁条目，避免无关像素抖动——注释已写明）。门禁 dsyn 18/18 全 0
> 偏差（头部用状态帧 `EDIT OK DIRTY`；`task-25-dsyn.png` 目检）。Task 0 注册表两处登记错误同任务
> 修正：SONG 卡字体 `jbmono_14`→`jbmono_20`、DSYN 头部两条从 chip 几何改到 `s_name`/`s_status`
> （依据见 `docs/dev/verify/5-pg-20261211/task-25-frames.md` §2，与 `1ed1714` 同类）。

鼓垫 `pads_draw` 的文本盒从 `y1+8 .. y2−2`（h=52）改为整垫盒（h=62）；`pads_draw` 与 `action_draw`
统一走 `seq_draw_text_area()`。头部 `s_name`/`s_status` 的 `pad_top` 6 → `ui_text_pad_top(HEAD_H, jbmono_14)`；
`kit chip`（Montserrat 16）保留 6。

判据：`--pages dsyn` 门禁 0 FAIL；16 个鼓垫文字上下留白差 ≤2；截屏目检。

- [x] **Step 4: 文本模态 + 壳/菜单复核**

> **回填（Task 25）**：`text_input.c` 模态按钮 `pad_top` 16 → `ui_text_pad_top(h, jbmono_20)`，
> h 取 `text_rect()` 返回的 `TEXT_BTN_H=56` ⇒ 17（不在样式里硬编码）。壳播放键/标题/主/次状态与
> ⋮ 菜单行 Task 1 后未再改；菜单帧门禁 3/3 0 偏差（与 5F 基线同值）。截屏
> `task-25-text-input.png` 目检 DEL/OK/CANCEL 与卡片无错位。

`text_input.c:150` 改公式；壳播放键/标题/主/次状态、⋮ 菜单行在 Task 1 后逐像素 diff：
若数值与 5F 基线相同则记录 `None`；若有差，按公式修正后重截。

- [x] **Step 5: 全页门禁（先接近绿）+ 场景**

> **回填（Task 25）**：构建两遍 rc 0、第二遍 0 警告；烧录 3× `Hash of data verified`。矩阵
> 36/38 张（2 SKIP = `recorder-no-link` / `device-no-link`，FM-1 在链）。门禁 `--require-all`：
> 15 注册页 + 菜单、112 框 **112 PASS / 0 FAIL**（TOL 1；各页帧状态见
> `docs/dev/verify/5-pg-20261211/task-25-frames.md` §1）。六条场景 sound / synth / store /
> sequence / patterns / recorder 全 rc 0：store 1 WARN = DI-68 既有口径；recorder 首轮
> `REC SELFTEST 3` 撞 task_wdt 超时（日志晋升 `task-25-recorder-run1-fail.log`），复位重跑全绿，
> 未放宽断言。矩阵 `seq-default` 的 `(70,188)` 锚点失败为既有口径（5F 基线帧同像素），本任务未改。
>
> `UI seq` → `UI MEM`：`built=1`、`sum_est=99840` 不变；SEQ `delta≈1,072–1,084`、
> `pool_used≈10,016–10,028` ⇒ base≈8,936–8,948，与 5F 收口 9,400 差 ≈−460B（>128B）。解释：
> pool 总块/复用随会话不同（本轮 63,156–63,308；5F seq 读数 63,180–63,204，5F 自身 seq base 也在
> 9,200–9,264，Task 24 单次 9,476），文本绘制不建对象、各页 est / registered 未变——属池碎片/
> 会话状态噪声，非本任务回归。

```bash
scripts/build.sh && scripts/flash.sh
python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out /tmp/5g-all
python3 scripts/ui-center-check.py /tmp/5g-all
scripts/inject/sound.sh /dev/ttyACM0
scripts/inject/synth.sh /dev/ttyACM0
scripts/inject/store.sh /dev/ttyACM0
scripts/inject/sequence.sh /dev/ttyACM0
```

Expected: 门禁 15 页 0 FAIL（若仍有 FAIL，逐条修到 0，不放宽阈值）；四场景 rc 0（既有 WARN/SKIP 口径不变）。

- [x] **Step 6: 提交（fix）**

> **回填（Task 25）**：`9014caa`（页批 B 居中，5 文件）与 `68100bf`（门禁登记校正）；本 docs
> 提交回填计划并晋升证据：`task-25-batch-b.{out,json}`、6 张关键页 PNG（presets/sample/dsyn/
> song/projects/text-input）、`task-25-recorder-run1-fail.log`、`task-25-frames.md`、`SHA256SUMS`。

```bash
git add firmware/components/sloop_ui/src/page_{presets,projects,sample,dsyn,song}.c \
        firmware/components/sloop_ui/src/text_input.c \
        firmware/components/sloop_ui/src/{ui.c,shell_menu.c}
git commit -F - <<'MSG'
fix(components/sloop_ui): LVGL 页批 B 与多行块按行盒居中

[Root_Cause]
两行槽卡/鼓垫用固定 pad_top 或手调 y+8，多行块退回顶部对齐。

[Blast_Radius]
PRESETS/SAMPLE/DSYN/PROJECTS、文本模态与 SONG 多行卡的文本位置；槽矩形/命中/对象数不变。

[Motivation]
多行块与 62px 鼓垫是偏差最大的一批（−6…−32px），需要真实盒子而非手调偏移。

[Change_Set]
- page_presets.c/page_projects.c：两行卡/按钮 pad_top 用公式
- page_sample.c：4 个 204×60 槽与 32 高芯片传真盒
- page_dsyn.c：16 个鼓垫整垫盒 + 头部 pad_top 用公式
- text_input.c：模态按钮 pad_top 用公式
- page_song.c：多行卡复核
- ui.c/shell_menu.c：壳与菜单复核

[Impact_AST]
- 仅文本垂直位置；控件矩形、命中、对象数、UI MEM 不变

[Infra_State]
无
MSG
```

**Verification:** 全页门禁 0 FAIL；四场景 rc 0；槽卡/鼓垫截屏目检。

**Commit:** `fix(components/sloop_ui): LVGL 页批 B 与多行块按行盒居中`

**Risk:** SAMPLE 槽路径判定错（label vs 自绘）→ 先 `grep` 建卡代码再改；两条路径用同一公式，避免只修一半。

---

## Task 5: 全量门禁与收口

**Files:**
- Modify: `docs/design/002-port-roadmap.md`（§7 5G 行 → ✅；§9 收口行）
- Modify: `docs/dev/verification-log.md`（阶段/门禁/日期/提交号/证据 SHA256/结论）
- Modify: `docs/dev/reference/scripts.md`、`docs/dev/reference/verification-gates.md`（`ui-center-check.py` 行）
- Modify: `AGENTS.md`（**先腾字节**，再在 §5.1/§5.5 登记工具；`wc -c ≤ 32,768`）
- Create: `docs/dev/closeout-phase5g.md`
- Create: `docs/dev/verify/5-pg-20261211/`（最终帧、矩阵、transcript、`human-checklist.md`、`SHA256SUMS`）

**Interfaces:**
- Consumes: Task 0–4 的全部产物；5F 口径的场景/矩阵/自检脚本。
- Produces: 5G 收口证据与状态回填；无代码 API。

- [x] **Step 1: 构建/烧录/启动**

```bash
scripts/build.sh --clean && scripts/build.sh
scripts/flash.sh
```

Expected: 两次 rc 0，第二遍 0 警告；esptool `Hash of data verified`；启动无 fatal/abort/backtrace。

> **回填（Task 26）**：两次 rc 0、`warning:` 0/0；烧录 3× `Hash of data verified`（app 2,408,784 B）；
> 启动无 fatal/abort/backtrace/panic、`main stack hwm=720`、`link=ready` proto 12
> （`task-26-build-clean.log` / `task-26-build-2.log` / `task-26-flash.log` / `task-26-boot.*`）。

- [x] **Step 2: host 14 项 + 工具自测**

```bash
for t in host seq state knob sound seq-notes synth media sloop-rec editor-proto usb-fm1 fm1-ctrl fm1-state fm1-sync; do
  scripts/$t-test.sh || exit 1
done
python3 scripts/ui-center-check.py --selftest
```

Expected: 全部 rc 0。

> **回填（Task 26）**：host 14/14 rc 0（`task-26-host-*.log`）；工具自测 6/6 rc 0（`task-26-tool-*.log`）。

- [x] **Step 3: 16 条注入场景 + 矩阵**

```bash
for s in live mixer nav params store song sequence synth sys sound device sync seq step_edit patterns recorder; do
  scripts/inject/$s.sh /dev/ttyACM0 || { echo "FAIL $s"; exit 1; }
done
python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out /tmp/5g-final
python3 scripts/ui-center-check.py --require-all /tmp/5g-final
```

Expected: 16/16 rc 0（`sync` 操作员项、`step_edit` ⑦ 按既有 pending 口径，不计 FAIL）；
矩阵 38 条目（36 PASS + 2 SKIP）；门禁 15 页 + 菜单帧 0 FAIL。

> **回填（Task 26）**：16/16 rc 0、0 FAIL；`sync` 前两轮 DI-96 瞬态（⑩k 响应未匹配 / ⑩j `timed_out+1`）
> 留档、第 3 轮全绿；矩阵 **36 PASS / 0 FAIL / 2 SKIP / 496 锚点**；居中门禁用同状态帧
> **112/112 PASS（16 页）**（原始矩阵目录的状态口径差异见 readme §12.3；未改坐标/容差）。

- [x] **Step 4: 设备自检与池**

```bash
python3 scripts/device-selftest.py /dev/ttyACM0
python3 scripts/device-selftest.py /dev/ttyACM0
python3 scripts/selftest-heap.py /dev/ttyACM0
python3 scripts/desc-check.py /dev/ttyACM0
python3 - <<'EOF'
import serial, time
s = serial.Serial("/dev/ttyACM0", 115200, timeout=2)
time.sleep(0.2)
s.write(b"UI seq\nUI MEM\n")
time.sleep(0.5)
print(s.read(8192).decode(errors="replace"))
EOF
```

Expected: 182/182 ×2；heap PASS；desc PASS；`UI MEM` 与 5F 基线一致（`base`/`pool_used`/`built=1`）。

> **回填（Task 26）**：182/182 ×2；heap run2 −36B / 收尾 66,915B；desc 10/10+2/2+7/7；
> `UI MEM` `registered=15`/`sum_est=99840`/`built=1` 不变，`pool_used=9920`、`delta=1220` ⇒
> `base=8700B`（比 5F 9,400 低 700B，池碎片噪声，收口报告 §6 解释；未伪造）。

- [x] **Step 5: 证据晋升 + 人眼清单**

把 `/tmp/5g-final` 的 15 页 + 菜单帧、`task-5-center-final.out/.json`、矩阵产物、transcript、
`human-checklist.md` 复制进 `docs/dev/verify/5-pg-20261211/`；在证据目录内 `sha256sum *.png *.out *.json > SHA256SUMS`。
人眼清单逐项：无花屏/撕裂、无裁字、无错位残留、同类控件高低一致、两个对话框正常、⋮ 菜单正常。
`[人测]` 项只计 pending。

> **回填（Task 26）**：证据晋升 185 项 `SHA256SUMS`（`sha256sum -c` 全 OK），含 `final/`（15 页 + 菜单、
> 矩阵 CSV/transcript/sheet）、16 场景 out/log、构建/烧录/自检/工具/host 日志；`human-checklist.md`
> 27 条 `[人测]` 待操作员。收口报告 §5–§6。

- [x] **Step 6: 文档回填与提交**

- `AGENTS.md`：先删/压缩等量字节，再在 §5.1 加 `ui-center-check.py` 一行、§5.5 加工具门禁一行；
  `wc -c AGENTS.md` ≤ 32,768。
- `docs/design/002-port-roadmap.md`：§7 5G 行改 ✅（含最终固件号、门禁读数、证据路径）；
  §9 加「2026-12-11 5G 收口」行。
- `docs/dev/verification-log.md`：5G 各行登记。
- `docs/dev/closeout-phase5g.md`：背景/根因/决策/逐页结果/门禁表/未闭合项/回填口。
- Spec §13 全部 ⚠️ 填实测值。

```bash
git add AGENTS.md docs/design/002-port-roadmap.md docs/dev/verification-log.md \
        docs/dev/reference/scripts.md docs/dev/reference/verification-gates.md \
        docs/dev/closeout-phase5g.md docs/dev/verify/5-pg-20261211 \
        docs/superpowers/specs/2026-12-11-phase5g-ui-text-vcenter-design.md
git commit -F - <<'MSG'
docs(docs): 5G 文本垂直居中收口与证据登记

[Motivation]
5G 代码与门禁已完成，需要把状态、证据与回填口同步为唯一权威。

[Change_Set]
- 002-port-roadmap.md：§7 5G 行 → ✅；§9 加收口行
- verification-log.md：5G 各门禁登记
- reference/scripts.md、reference/verification-gates.md：登记 ui-center-check.py
- AGENTS.md：§5.1/§5.5 登记工具（先腾字节）
- closeout-phase5g.md：收口报告
- verify/5-pg-20261211/：最终帧、矩阵、transcript、human-checklist、SHA256SUMS
- 5G 规格 §13 回填实测值

[Impact_AST]
- 仅文档与证据；不改固件/脚本行为

[Infra_State]
证据目录入库；AGENTS.md 体积 ≤32,768B
MSG
```

**Verification:** §9 全表绿；`ui-center-check` 最终 rc 0；矩阵 38 条目；182/182 ×2；`AGENTS.md ≤32,768`。

> **回填（Task 26）**：roadmap §7/§9、verification-log 6 行、reference 两行、AGENTS §5.1/§5.5
> （`wc -c` = 32,563 ≤ 32,768）、spec §13 九项、`closeout-phase5g.md` 与证据包已同步；
> 本案由 `docs(docs): 5G 文本垂直居中收口与证据登记` 提交。**未合 `dev`/`main`。**

**Commit:** `docs(docs): 5G 文本垂直居中收口与证据登记`

**Risk:** 人眼项未过 → 不主张完成；保留机器门禁通过状态，记 DI 并在收口报告列「未闭合（外部门禁）」。

---

## 自检（写计划后对规格逐节核对）

- **规格覆盖**：§2.1 基线 → Task 0；§2.2 三条路径 → Task 1（自绘原语 + 6 helper）、Task 3/4（私有 helper 与
  `pad_top`）；§3 目标 1–6 → Task 0–5；§5 D1–D8 → Global Constraints + Task 0/1/3/4/5；§8 门禁 → Task 0/5；
  §9 验证 → Task 5；§13 回填口 → Task 5 Step 6。无遗漏。
- **步骤可执行**：每个 Step 给出命令或文件名；判据是 rc/像素 diff/门禁条数/`UI MEM` 数值，不是「目测即可」。
- **类型一致**：`ui_text_pad_top[_n]`、`seq_draw_text[_top|_area|_area_top]` 在 Task 1 定义，Task 2/3/4 按同名使用。
- **Review Focus 落点**：1→Task 1 Step 4；2→Task 0 Step 5/4 Step 2；3→Task 2 Step 3–4/4 Step 1–3；
  4→Task 1 Step 3/2 Step 1；5→Task 3 Step 5/5 Step 3–4。
- **比例**：计划约为规格的 1.2 倍；代码块只给公式与命令，未替实施者写页面代码。
