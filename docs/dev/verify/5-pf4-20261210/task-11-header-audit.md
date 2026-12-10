# 5F-4 Task 11：15 页页眉审计表（D7）

- 日期：2026-12-10
- 分支：`feat/phase5f`（不合 `main`）
- 设备：Tab5 `/dev/ttyACM0`，FM-1 已接（`link=ready`，协议 v12），SD 卡在（`FS LS SD /` 可挂载）
- 规格：`docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md` §7.2（15 行表）与 D7
- 计划：`docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md` Task 11
- 前置（已绿）：Task 9 字体（`jbmono_14/20/28`）、Task 5 壳（页标题在壳里）、Task 7 主题（SLOOP GO 深色默认）

## 0. 方法与口径

1. **实测**：先读各页 `page_*.c` / `*_layout.h` 的布局宏（唯一坐标来源），再从设备帧缓冲核对——
   「改前」用 Task 10 矩阵产物 `docs/dev/verify/5-pf3-20261210/task-10-matrix-run2/matrix-20261210-165834/*.png`
   （同一分支、同一固件基线），「改后」用本任务 15 张 `SCR` 截图；两轮都用脚本按主题色
   （`scripts/theme_colors.json` 的 SLOOP GO 深色档，容差 ±22）统计页眉带 y∈[72,128) 的**墨迹包围盒**，
   表中的 x 区间即该实测值（`text` = UI_TEXT，`dim` = UI_TEXT_DIM，`accent` = UI_ACCENT）。
2. 坐标一律**屏幕绝对坐标**（页面区相对 y + 72 = 屏幕 y）。「页眉带」= 屏幕 y∈[72,128)（页面区
   y∈[0,56)），与规格 §7.2 同口径。
3. 纪律：**不动任何 y**——不改页面内容纵坐标、不改 TAP 纵坐标、不动 `UI_TAB_BAR_H`；只改 x / 盒宽 /
   文本 / 可见性。改动后 15 页页眉带内的控件垂直中心仍落在页面区 y∈[4,52)。
4. 退路：若左移使脚本锚点大面积失效，允许「只删标题、不左移」。**本轮 5 页全部采用「删标题 + 左移」**
   （退路未启用），左移后同步了 `inject.py` 常量与矩阵锚点，场景/矩阵全绿见 §5。

## 1. 15 行审计表

| # | 页 | 页眉矩形（屏幕 y，实测） | 现有控件（改前，实测 x） | 有页标题？ | 本次动作 | 改后截图 SHA256（前 16 位） |
|---|---|---|---|---|---|---|
| 1 | SEQ | 控制条第一行 y∈[90,122)（页面区 18..50，高 32） | 轨色块 16..48 / `T1` 56..84 / 引擎·预置 84..302 / LIVE 368..456 / CLEAR / FIT / −12 / +12 至 762 / 右侧 `LEN 64 \| drafts 0 \| queue 0` 900..1262 | 否 | **不动**：页级状态本就右贴（`SEQ_STATUS_X`=900、`SEQ_STATUS_W`=364，右端 1264）；第一行是控制条而不是标题行，属规格 §7.2 的「状态已右贴」 | `9dacc42bc71906f5` |
| 2 | LIVE | 工具条 y∈[86,126)（页面区 14..54） | PLAY 16..104 / STOP 112..200 / `120 BPM` 216..346 / MST 360..470 / 滑条 478..638 / `CPU N/A` 1130..1264 | 否 | **不动**：唯一右端信息是 CPU 读数（`LIVE_CPU_X`=1130，右端 1264），已是页眉右缘；工具条本身是走带控件（产品结构） | `152977fda62005d2` |
| 3 | PATTERNS | 标题/芯片行 y∈[80,112)（页面区 4..40） | 标题 `MIDI patterns`（28pt）26..280；`Piano roll` chip 430..590（accent）；`Drums` chip 602..762；状态 780..1256（右贴） | **是** | **删标题**；`PAT_CHIP_X0` 430→**24**（`Piano roll` 24..184、`Drums` 196..356），状态原位右贴；`PAT_TITLE_X/W`（含 Y/H）删除 | `2070cfa52f9f6567` |
| 4 | SONG | 状态行两行 y∈[80,128)（页面区 8..56，高 48） | `SONG/LOOP STOP ENTRY n BAR n LIVE x READY …` + `REC … CHAIN n/n LAST … \| …` 左对齐盒 x=16 宽 1248，墨迹 17..341 | 否 | **状态右对齐**：同一盒（x=16、w=1248）改 `LV_TEXT_ALIGN_RIGHT`；字号/内容/卡片 y 全不动；改后墨迹 898..1261 | `425d3e9b3f362106` |
| 5 | SOUND | 页眉两行 y∈[76,108)（页面区 4..36） | row0 `− ENGINE ANALOG +` 16..304；row1 `− PRESET 808 BOOM +` 320..704；上下文 `SOUND · TRACK 2` 720..；选轨条 960..1264（4×76 格） | 否 | **不动**：两行 ENGINE/PRESET 是产品结构（Sloop Go 同形），选轨条右端已到 1264；页眉下方 40px 提示行是既有信息行 | `70c1e41cae903b2f` |
| 6 | MIXER | 通道标题 y∈[112,148)（页面区 40..76，高 36） | 4 条通道标题 `1 FM6` / `2 ANALOG` / `3 ANALOG` / `4 DRUM`，条 x=24+k·312、宽 296 | 否 | **不动**：页眉是 per-strip 结构（规格 §7.2 例外记录），无页级状态可对齐 | `4e975b80af5e4bfa` |
| 7 | SAMPLE | 页眉 y∈[76,108)（页面区 4..36，高 32） | 标题 `Samples`（14pt）18..80；槽下拉 104..354；名字 360..540；`Send` 548..624；`Play on` 632..696；`1/2/3` 700/748/796（各 44）；状态右贴 852..1264 | **是** | **删标题**；槽簇左移 **88**：槽下拉 104→**16**、名字 360→**272**、Send 548→**460**、`Play on` 632→**544**、`1/2/3` 700→**612**（`SAMPLE_TITLE_X/W` 删除，`SAMPLE_SLOT_X` 等 5 个宏同步）；状态原位右贴 | `4d9426d3678e68ec` |
| 8 | DSYN | 页眉 y∈[76,108)（页面区 4..36，高 32） | 标题 `Drum synth`（20pt）16..146；`SYN1 ▾` chip 150..246；kit 名 `808` 254..424；`Reset` 432..516；状态行（右贴）524..1264 | **是** | **删标题**（去掉 1 个 LVGL label 对象）；kit/名字/Reset 左移 **134**：chip 150→**16**、名字 254→**120**、`Reset` 432→**298**（`DSYN_TITLE_X/W` 删除）；状态原位右贴 | `e529bfaee8a43430` |
| 9 | FM6P | 页眉 y∈[76,104)（页面区 4..32，高 28）+ 状态行 y∈[108,126) | 标题 `FM6 patches`（20pt）16..216；`Live` chip 232..304；`Store` 312..392；右侧 `live` 1000..1262；状态行 x=16 宽 1248 **左对齐** | **是** | **删标题**；`Live`/`Store` 232/312→**16/96**（`FM6P_TITLE_X/Y/W/H` 删除）；状态行改 `LV_TEXT_ALIGN_RIGHT`（盒与 y 不动） | `990448b060d85dfd` |
| 10 | TOOLS | 状态行 y∈[96,116)（页面区 20..40，28pt） | label (24,20) 1200×40、**左对齐**，`READY` 墨迹 27..106 | 否 | **状态右对齐**：盒宽 1200→**1240**（右端 1264）+ `LV_TEXT_ALIGN_RIGHT`；字号/内容/y 不动；改后墨迹 1182..1261 | `8208eb52a972a248` |
| 11 | PROJECTS | 状态行 y∈[96,116)（同上） | label (24,20) 1200×40、左对齐，`SELECT A SLOT` 墨迹 27..242 | 否 | **状态右对齐**（同上，1240+右贴）；改后墨迹 1046..1261；卡片 y=100 起不动 | `2ed851397909a79c` |
| 12 | PRESETS | 状态行 y∈[96,116)（同上） | label (24,20) 1200×40、左对齐，`SELECT A SLOT` 墨迹 27..242 | 否 | **状态右对齐**（同上）；改后墨迹 1046..1261；网格 y=88 起不动 | `869b88ebf6da499c` |
| 13 | SYSTEM | 节标题 y∈[88,104)（页面区 16..32） | `SCREEN` / `LIGHTS` / `AUDIO` / `SYSTEM` 四节；页级状态在页面区 y=600（底部） | 否 | **不动**：设置页的页级状态在底部是既定结构（规格 §7.2 例外），第一行是节标题不是标题行 | `84980c12859fb6d9` |
| 14 | DEVICE | 信息表第 0 行 y∈[80,116) | 色点 24..118 + `CONNECTED` / `Felucca 1209:0001` / MIDI / 版本 / 协议 / 性能 / 核心行（行高 36），模式块在底部 | 否 | **不动**：只读信息表本身就是页眉（规格 §7.2 例外），无页标题 | `5bd593fc2df751bd` |
| 15 | RECORDER | 页眉 y∈[96,136)（页面区 24..64，高 40） | 标题 `RECORDER`（20pt）26..180；`Rec` 按钮 360..480；计时 `00:00` 496..596；`Test` 612..752；状态徽章 1000..1256 | **是** | **删标题**；Rec/计时/Test 左移 **336**：Rec 360→**24**、计时 496→**160**、Test 612→**276**（`REC_TITLE_X/W` 删除）；徽章原位右贴 | `89efb7a861fa9595` |

**改动页数**：5 页删标题（PATTERNS / SAMPLE / DSYN / FM6P / RECORDER）+ 5 页状态右对齐
（SONG / TOOLS / PROJECTS / PRESETS + FM6P 的状态行，规格 §7.2 第 9 行明写）；6 页明确不动
（SEQ / LIVE / SOUND / MIXER / SYSTEM / DEVICE）。

## 2. 实测包围盒（改前 → 改后）

`text` = UI_TEXT、`dim` = UI_TEXT_DIM、`accent` = UI_ACCENT；统计区间为屏幕 y∈[72,136)。

| 页 | 改前 | 改后 |
|---|---|---|
| PATTERNS | accent 430..589（chip）；text 26..700 | accent 196..355（选中 chip）；text 65..143（未选中 chip 字） |
| SAMPLE | text 18..820（标题 18..80 + 槽簇 104..820） | text 87..732（槽簇，标题已删） |
| DSYN | text 18..494（标题 18..146 + kit 名 + Reset） | text 36..360（`SYN1` chip 字 36..? + `808` + `Reset`） |
| FM6P | text 18..370（标题 18..216 + chip 字） | text 118..154（`Store` 字）；accent 16..88（`Live` chip）右端 `live` 仍到 1262 |
| RECORDER | text 26..696（标题 + `Rec`/`Stop` + 计时 + `Test`） | text 331..360（`Rec` 用 UI_BG、`Test` 白）；dim 162..351（计时 + `Test` 字）；accent 24..1255（Rec 底 + 徽章） |
| TOOLS | dim 27..106（`READY` 左贴） | dim 1182..1261（右贴） |
| PROJECTS | dim 27..242（`SELECT A SLOT` 左贴） | dim 1046..1261（右贴） |
| PRESETS | dim 27..242（同上） | dim 1046..1261（右贴） |
| SONG | text 18..381（两行左贴） | text 898..1261（两行右贴） |

右端统一落在 1261（盒右缘 1264，等宽字体末字形留 2–3px 内边距），与 DSYN/FM6P/SAMPLE 既有右贴状态一致，
无裁字（`font-metrics.py` 另按 `adv_w` 复核 22 条关键 label 全 PASS）。

## 3. 页眉统一口径核对

- 主字号：删标题后五页的页眉只剩控件小字（14pt），与规格「主字号 `jbmono_20`、控件小字 14」不冲突
  （20pt 只用于壳标题与 RECORDER 计时读数）。删掉的标题原字号：PATTERNS 28 / SAMPLE 14 / DSYN 20 /
  FM6P 20 / RECORDER 20。
- 控件高：PATTERNS 32、SAMPLE 32、DSYN 32、FM6P 28、RECORDER 40、TOOLS/PROJECTS/PRESETS/SONG 40（28pt 行）
  ——全部落在规格要求的 32–40。
- 垂直中心：最小 18（FM6P chip，页面区 4..32）、最大 44（RECORDER，页面区 24..64），全部落在页面区
  y∈[4,52) → 满足「垂直中心落在 y∈[4,52)」。
- **未改任何 y 常量**：`git diff` 中被改的行只有 x / 宽度 / 文本 / 对齐属性 / 被删行的编译期常量（`*_TITLE_*`）。

## 4. 决定与偏差（Ruling）

1. **Ruling：FM6P 的状态行也右贴**——规格 §7.2 第 9 行写「状态行右对齐」，任务书「只做这几类」的
   状态右贴清单只列了 SONG/TOOLS/PROJECTS/PRESETS。按规格执行（同一类动作、只改对齐不动盒/y）。
   代价：若用户不接受该行右贴，改回一个枚举即可。
2. **Ruling：左移量取规格给的整簇位移**（SAMPLE 88 / DSYN 134 / FM6P 216 / PATTERNS 406 / RECORDER 336），
   而不是把每个控件贴到左缘。结果：PATTERNS chip 落在 24、SAMPLE 槽簇落在 16、DSYN chip 落在 16、
   FM6P Live/Store 落在 16/96、RECORDER Rec 落在 24——与规格「x 430→24 / 104→16 / kit 左移 134 /
   232/312→16/96 / 左移 336」逐项一致，簇内间距不变。
3. **Ruling：`PAT_TITLE_Y/H`、`FM6P_TITLE_Y/H` 一并删除**（只被标题那一行使用），不留死宏；`font-metrics.py`
   的 4 条标题条目换成新的页眉首控件（`patterns/chip`、`fm6p/chip`、`recorder/button`；DSYN 保留
   `dsyn/kit`+`dsyn/status` 两条已覆盖），条目数 23→22。
4. **偏差（非本任务引入）：`store.sh` 的 `⓯ 槽 0 未选中底` 探针自 Task 9 换字体后失准**。该探针取
   PRESETS 槽格**几何中心** (102,196)，而 jbmono_14 的两行文本（`U01` / `EMPTY`）现在正好压住中心像素
   ⇒ 实测 text_dim 而非 `UI_PANEL`；Task 10 的基线截图 `presets-default.png` 同一点也是 (184,188,184)，
   证明与本次页眉改动无关。按「断言不放宽」原则未改期望色，只把探针钉到格**左缘内 8px**
   （`pre_cell_probe()`：居中文本到不了的位置），期望色与容差不变。代价：若将来文本改为左对齐，
   该探针需要再挪一次。
5. **无 y 位移**、无新增警告（构建两遍 0 警告）、`AGENTS.md` 未超 32KB（本次未改 AGENTS 正文）。

## 5. 验证

| 门禁 | 命令 | 结论 |
|---|---|---|
| 构建（第 1 遍） | `scripts/build.sh` | rc 0，0 警告 |
| 构建（第 2 遍） | `scripts/build.sh` | rc 0，0 警告 |
| 烧录 | `scripts/flash.sh` | `Hash of data verified` ×3 |
| 15 页目检 | `UI <page>` + `SCR`（`firmware/build/verify/5f-task11-<page>.png`） | 15/15 已读：无重复标题、无重叠、状态右贴、无裁字 |
| 字体度量 | `python3 scripts/font-metrics.py` | rc 0，`labels=22 FAIL=0` |
| host 纯函数 | `scripts/knob-test.sh` / `state-test.sh` / `sound-test.sh` | 37+2 / 72 / 4 全 PASS |
| 矩阵自测 | `python3 scripts/screenshot_matrix.py --selftest` | `MATRIX 38 条目 / 15 页`、OK |
| 矩阵（受影响页） | `--pages patterns,sample,dsyn,fm6p,recorder,song,tools,projects,presets` | 20 PASS / 0 FAIL / 1 SKIP（`recorder-no-link` 需拔 FM-1）、285 锚点、LIVEHASH 不变 |
| 场景 | `scripts/inject/{patterns,synth,recorder,store}.sh` | 4/4 rc 0，`WARN=0` |
| 场景自检（scripts 改动） | `python3 scripts/screenshot_matrix.py --selftest`（同上） | rc 0 |

## 6. 证据

本目录（`docs/dev/verify/5-pf4-20261210/`）：

- `task-11-header-audit.md`（本文件）
- `task-11-<page>.png` ×15（`seq live patterns song sound mixer sample dsyn fm6p tools projects presets system device recorder`）
- `task-11-matrix.out` + `task-11-matrix/`（CSV/log/锚点明细）
- `task-11-{patterns,synth,recorder,store}.out`（场景标准输出）+ 对应原始 transcript `.log`
- `task-11-build-1.log` / `task-11-build-2.log` / `task-11-flash.log`
- `task-11-tool-font-metrics.out` / `task-11-tool-knob.out` / `task-11-tool-state.out` / `task-11-tool-sound.out`
- `SHA256SUMS`
