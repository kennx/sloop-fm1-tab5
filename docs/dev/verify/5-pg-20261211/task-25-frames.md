# 5G Task 25：页批 B 门禁帧与注册表校正说明

> 阶段：5G-4（LVGL 页批 B）· 日期：2026-12-11 · 分支：`feat/phase5g`
> 门禁：`python3 scripts/ui-center-check.py --require-all <帧目录>`（15 注册页 + 菜单，112 框）

## 1. `task-25-batch-b.out` / `.json` 用的帧

矩阵产物：`/tmp/5g-batch-b/matrix-20261211-090927`（15 页 default + 菜单帧 + 各状态帧，36/38 张；
`recorder-no-link` / `device-no-link` 按链路条件 SKIP）。矩阵的 4 个 `default` 帧与注册表状态不同，
门禁输入目录按「同状态帧」替换（坐标未动）：

| 页 | 门禁帧 | 状态 | 来源 |
|---|---|---|---|
| sound | `sound-default.png` ← `sound-track0.png` | 选中轨 1（轨 chip `1` 亮）；矩阵 default 用 `ensure_engine` 故意换到轨 2 | 设备现抓（palette 5） |
| patterns | `patterns-default.png` ← `patterns-drums.png` | 选中鼓轨（`Drums` chip 亮）；矩阵 default 选轨 0 = 钢琴卷帘 | 设备现抓（palette 5） |
| sample | `sample-default.png` ← `sample-chop.png` | CHOP 模式（`Equal` / `1 chop = 1 key` 只在 CHOP 出现） | 矩阵 `sample-chop` |
| dsyn | `dsyn-default.png` ← `dsyn-status.png` | 一次 `UI DSYN KNOB 0` 编辑后状态行 `EDIT OK DIRTY` 有 ink（default 帧 s_status 为空） | 设备现抓（palette 5） |
| device | `device-default.png` ← `device-connected.png` | FM-1 已接；矩阵无 `device-default`（条目名 connected / no-link） | 矩阵 |

其余 10 页直接取矩阵 `default` 帧；菜单帧取矩阵 `presets-menu.png` 等（门禁只取一张）。

设备现抓帧用 `scripts/screenshot.py`，抓图前 `STORE SETTINGS SET palette 5`（矩阵 device 条目
收尾会把 palette 留成 4，颜色与注册表不符；这是抓帧状态，不是固件问题）。

## 2. 注册表校正（`scripts/ui-center-check.py`）

两处 Task 0 登记错误在 5G 页批 B 收口时修正（与 Task 3 的 `1ed1714` 同类，**不是**放宽容差）：

1. **SONG 两张 section 卡的字体**：`jbmono_14` → `jbmono_20`。卡片实际用 `song_text(..., &jbmono_20, ...)`
   （`page_song.c:157` 上游调用 `jbmono_20`），基线帧 ink 高 14px 也与之相符。登记成 14 会让期望
   行盒高 16（y_off 21/23），实测 21/23 被判 −2/−3；改成 20 后两张卡 0 偏差（期望=实测 21/23、23/25）。
2. **DSYN 头部两条从 chip 改到 `s_name` / `s_status`**：
   - 旧登记 `(16,76,96×32,"SYN1")` / `(298,76,84×32,"808")` 实际量到的是 **kit chip**（Montserrat 16，
     文本 `SYN1 ˅`）与 **Reset chip**（`Reset`），却按 `jbmono_14` 算期望；Task 0 基线里两条就带 −2
     top 偏差（当时容差 2 判 PASS）。
   - 计划 Task 4 的头部条目明确是 `s_name`（`page_dsyn.c:930`，`(120,76,170×32)`）与 `s_status`
     （`page_dsyn.c:943`，`(524,76,740×32)`）。改到真实盒后，`pad_top = ui_text_pad_top(32, jbmono_14) = 8`
     两条均 0 偏差（`808` 11/11；`EDIT OK DIRTY` 11/11）。
   - kit/Reset chip 的 `pad_top` 仍保留 6（Montserrat 16 行高 18 ⇒ 公式 7，差 1px；无注册项、
     避免无关像素抖动）。

## 3. 已知非本任务矩阵失败

矩阵 `seq-default` 的 `(70,188) panel` 锚点在**本任务前**即失败：5F 基线帧
`baseline/task-11-seq.png` 在该点是 `panel_sel (32,36,32)`，与本次矩阵帧逐像素相同（focused step 列）。
该锚点登记的是 `panel`，属于矩阵既有状态口径问题，Task 25 不改坐标、不放宽容差，记录在此。
