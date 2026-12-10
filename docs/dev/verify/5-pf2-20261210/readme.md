# 5F-2 子阶段门禁（Task 7：主题与探针同源化）

- 日期：2026-12-10
- 分支：`feat/phase5f`（不合 `main`）
- 设备：Tab5 `/dev/ttyACM0`，FM-1 已接（`link=ready`，协议 v12），SD 已插
- 规格：`docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`
- 计划：`docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md` Task 7
- 前置（已绿）：Task 5 主题（palette 0..6、默认 5）、Task 6 探针同源化（`theme_colors.json`）、Task 6B/6C 场景断言迁移
- 本任务**不新增功能**；固件/脚本未改动

## 1. 门禁 → 命令 → 结论

| # | 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|---|
| 1 | 构建（清理后） | `scripts/build.sh --clean` | rc 0，`warning:` 0 | `task-7-build-clean.log` |
| 2 | 构建（第二遍） | `scripts/build.sh` | rc 0，`warning:` 0（§5.5 的 kconfig 提示对未出现） | `task-7-build.log` |
| 3 | 烧录 | `scripts/flash.sh` | rc 0，3× `Hash of data verified.`（bootloader / partition-table / app） | `task-7-flash.log` |
| 4 | 启动日志 | 硬复位 + 35s 串口捕获 | 无 fatal/abort/backtrace/Guru Meditation；`main stack hwm=640 bytes`（≥512） | `task-7-boot.log` / `task-7-boot.out` |
| 5 | host `state` | `scripts/state-test.sh` | rc 0；72 passed / 0 failed | `task-7-host-state.out` |
| 6 | host `knob` | `scripts/knob-test.sh` | rc 0；37 passed / 0 failed + view 2 passed | `task-7-host-knob.out` |
| 7 | host `sound` | `scripts/sound-test.sh` | rc 0；4 passed / 0 failed | `task-7-host-sound.out` |
| 8 | 工具自测 `soak` | `python3 scripts/soak-selftest.py` | rc 0；末行 `结果: PASS` | `task-7-selftest-soak.out` |
| 9 | 工具自测 `snapshot` | `python3 scripts/inject/snapshot-selftest.py` | rc 0；末行 `snapshot selftest OK` | `task-7-selftest-snapshot.out` |
| 10 | 工具自测 `matrix` | `python3 scripts/screenshot_matrix.py --selftest` | rc 0；`MATRIX 38 条目 / 15 页`、壳 9 锚点、7 档主题色同源 | `task-7-selftest-matrix.out` |
| 11 | 探针颜色同源 | `python3 scripts/gen-theme-colors.py --check` | rc 0；`theme_colors.json 与 theme_derive.h 一致（7 档）` | `task-7-gen-theme-colors-check.out` |
| 12 | 设备主题往返 | `STORE SETTINGS INFO` → SET palette 5/6/4 + `UI system` + `SCR` ×3 → 还原 + `STORE SETTINGS SAVE` → 硬复位（esptool `--after hard_reset flash_id`）+35s → `STORE SETTINGS INFO` | 入口 `palette=5 theme_on=0` → 三档截图 → 还原并落盘 → 复位读回 `palette=5 theme_on=0`（见 §3） | `task-7-theme.out` / `task-7-theme.log` / `task-7-theme-{dark,light,mono}.png` |
| 13 | 设备 `sys` | `bash scripts/inject/sys.sh /dev/ttyACM0` | rc 0；**363 PASS / 0 FAIL / WARN=0**；`LIVEHASH 2B3FB20F` 入口==出口（计数差见 §4） | `task-7-sys.out` + `inject-sys-…`（log 与 11 张 PNG） |
| 14 | 截屏矩阵（第 1 轮） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out …/task-7-matrix-run1` | rc 0；**36 PASS / 0 FAIL / 2 SKIP**、**484 锚点**、991 PASS 行、PNG 36/38、联系表 16、复位重试 0；每条目后 `LIVEHASH 2B3FB20F` 不变 | `task-7-matrix-run1.out` + `task-7-matrix-run1/matrix-20261210-135214/` |
| 15 | 截屏矩阵（第 2 轮） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out …/task-7-matrix-run2` | rc 0；与第 1 轮逐项相同：36 PASS / 0 FAIL / 2 SKIP、484 锚点、991 PASS 行、复位重试 0、`LIVEHASH 2B3FB20F` 稳定 | `task-7-matrix-run2.out` + `task-7-matrix-run2/matrix-20261210-140821/` |

## 2. 矩阵 SKIP 说明（不是通过）

两条 SKIP 均为**硬件前提不满足**，与 5F-1 同口径：

| 条目 | 前提 | 实测 | 结论 |
|---|---|---|---|
| `device-no-link` | 需要 FM-1 **未接** | `link=ready`（FM-1 attached） | SKIP，未验证 |
| `recorder-no-link` | 需要 FM-1 **未接** | `link=ready`（FM-1 attached） | SKIP，未验证 |

`device-connected` / `recorder-default|recording|test` 等需要链路的条目本轮全部 PASS。SKIP 需拔掉 FM-1 后以
`--pages device` / `--pages recorder` 补跑，不计入本轮通过。

## 3. 主题往返读数

| 步骤 | 命令 | 回显/证据 |
|---|---|---|
| 入口 | `STORE SETTINGS INFO` | `palette=5 theme_on=0`（SLOOP GO 深色 = 产品默认） |
| 深色 | `SET palette 5` + `SET theme_on 0` + `UI system` + `SCR` | `task-7-theme-dark.png`：深底、`COLOR - SLOOP GO +`、绿色 accent |
| 浅色 | `SET palette 6` + `SCR` | `task-7-theme-light.png`：白底深字、`COLOR - SLOOP GO LIGHT +` |
| FM-1 MONO | `SET palette 4` + `SCR` | `task-7-theme-mono.png`：深底、黄色 accent、`COLOR - MONO +` |
| 还原 | `SET palette 5` + `SET theme_on 0` + `STORE SETTINGS SAVE` | `STORE SETTINGS SAVED len=1552 side=1`，INFO 读回 `palette=5 theme_on=0` |
| 硬复位 | esptool `--after hard_reset flash_id`，等 35s | esptool rc 0 |
| 复位读回 | `STORE SETTINGS INFO` | `palette=5 theme_on=0 dirty=0`（入口值保持，落盘成功） |

三张 PNG 已逐张读图目检：无花屏、撕裂、错位、缺色；页头（▶/⋮/SYSTEM/双行状态）、SCREEN/LIGHTS/AUDIO/
SYSTEM 分区与 `SELFTEST 182/182 PASS` 完整；三档的底色与 accent 分别符合 SLOOP GO 深色 / SLOOP GO 浅色 /
MONO。矩阵另抽检 `seq-default.png` 与 `device-connected.png`（深色默认），壳与页面区无异常。

## 4. 偏差与说明

- **首次主题往返在 SCR 传输超时中断**：脚本初版用 10s 单阶段超时（实测单帧约 16–18s），读到
  1,367,427/1,843,200 字节即超时；改用 `screenshot.py` 的默认 30s 后三张全部成功。中断发生在入口读取之后、
  第一次 `SET palette 5` 之后，设备保留在 `palette=5`。正式轮的入口因此记为 `palette=5 theme_on=0`
  （与产品默认一致）；首次 `STORE SETTINGS INFO` 的原始读数 `palette=4` 为上一次探针场景遗留，已记入
  `task-7-theme.log`。断言未放宽。
- **`sys` 计数 363 vs Task 6C 的 369/370**：本轮 sys 入口恰为探针档 `palette=5 theme_on=0`，R23 的
  「入口归一 / 还原」括号按设计**零写命令**，因此少 7 条与归一相关的 PASS；断言集合与判据未改，
  0 FAIL、`WARN=0`、`LIVEHASH 2B3FB20F` 入口==出口（与 6C 相同）。
- **矩阵颜色前提**：两轮开局都把设备归一到 `palette=5 theme_on=0`（SLOOP GO 深色默认），锚点颜色由
  `theme_colors.json` 按当前档派生，未出现因深色默认造成的颜色假红；每轮收口还原入口调色板 `palette=4`
  （sys 收口值）。门禁结束后另把设备归一回产品默认 `palette=5 theme_on=0` 并落盘（不属门禁读数）。
- `step_edit` ⑦ 仍为操作员待办，本任务未跑、不计 PASS。
- **没有 fix 提交**：全部门禁一次通过，未发现需要「锚点/脚本 vs 固件」分类修复的红项。

## 5. 证据清单

- 构建/烧录/启动：`task-7-build-clean.log`、`task-7-build.log`、`task-7-flash.log`、`task-7-boot.log`、`task-7-boot.out`
- host 与工具自测：`task-7-host-{state,knob,sound}.out`、`task-7-selftest-{soak,snapshot,matrix}.out`、`task-7-gen-theme-colors-check.out`
- 主题往返：`task-7-theme.out`、`task-7-theme.log`、`task-7-theme-{dark,light,mono}.png`
- `sys`：`task-7-sys.out`、`inject-sys-20261210-134032.log`、11 张 `inject-sys-20261210-134032-*.png`
- 矩阵：`task-7-matrix-run{1,2}.out` 与 `task-7-matrix-run{1,2}/matrix-20261210-{135214,140821}/`
  （`matrix.csv`、`matrix.log`、36 张条目 PNG、16 张联系表）
- `SHA256SUMS`（本目录全部文件逐项）
