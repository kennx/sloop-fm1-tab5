# 5F 证据总索引（5F-1 … 5F-4 收口）

- 日期：2026-12-10
- 分支：`feat/phase5f`（不合 `main`）
- 最终固件：`976337c`（其后 `4aca191` 只改 `inject.py` 锚点，`02c8808` 只入证据）
- 收口报告：`docs/dev/closeout-phase5f.md`
- 人眼清单：`docs/dev/verify/5-pf4-20261210/human-checklist.md`

## 四个证据包

| 包 | 子阶段 / 范围 | 入口 | 关键读数 |
|---|---|---|---|
| `../5-pf-20261210/` | 5F-1 壳 + 页菜单 + 单页作用域 + 导航/soak/矩阵改写 | `readme.md` | 构建 ×2 0 警告；`nav` 187/0（⑩ 210/210）；soak 300s 6 采样 1,405/0（`internal_min` 62,624B、`xrun=0`、池 Δ−12B）；矩阵 3 页 201/0 + 3 张菜单帧 |
| `../5-pf2-20261210/` | 5F-2 SLOOP GO 深/浅 + 7 档 palette + 探针同源 | `readme.md` | 主题往返 `5→6→4` 三张 + 复位读回 `palette=5`；`sys` 363/0；矩阵 ×2 各 36 PASS + 2 SKIP / 484 锚点；`gen-theme-colors --check` 7 档 |
| `../5-pf3-20261210/` | 5F-3 JetBrains Mono 三档 + 全量字体替换 | `readme.md` | host 14 项全 rc 0；`gen-fonts --check` 3/3；`font-metrics` 23/23；矩阵首轮 1 红（DI-117）→ 修脚本 → 36 PASS + 2 SKIP / 495 锚点 |
| `../5-pf4-20261210/` | 5F-4 15 页页眉 + 全量门禁 | `task-13-readme.md`、`task-13-SHA256SUMS` | 矩阵 ×2 各 36 PASS + 2 SKIP / 496 锚点 / 1,001 PASS 行；16/16 场景 0 FAIL；182/182 ×2；heap −268/−36B；`desc-check` 10/10+2/2+7/7；字体 22/22 + 3/3 |

## 门禁 → 命令 → 结论（汇总）

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 构建 | `scripts/build.sh --clean` + `scripts/build.sh` | rc 0/0，`warning:` 0/0 | `5-pf4-20261210/task-13-build*.log` |
| 烧录 | `scripts/flash.sh` | 3× `Hash of data verified.`（app 2,411,360 B） | `5-pf4-20261210/task-13-flash.log` |
| 启动 | 硬复位 + 35s | 无 fatal/abort/backtrace/panic；`main stack hwm=720` | `5-pf4-20261210/task-13-boot.{log,out}` |
| 16 场景 | `scripts/inject/*.sh` | 16/16 rc 0、0 FAIL；`sync` 3 WARN/3 待办、`step_edit` 1 待办、`synth` 1 defer SKIP | `5-pf4-20261210/task-13-<场景>.*` |
| 矩阵 | `screenshot_matrix.py` ×2 | 各 36 PASS / 0 FAIL / 2 SKIP / 496 锚点 / 1,001 PASS 行 | `5-pf4-20261210/task-12-matrix-run{1,2}*` |
| 自检 | `device-selftest.py` ×2 | 182/182 ×2 | `5-pf4-20261210/task-13-selftest-{1,2}.out` |
| 堆 | `selftest-heap.py` | −268 / −36B，收尾 66,915B | `5-pf4-20261210/task-13-heap.out` |
| 描述符 | `desc-check.py` | 10/10 + 2/2 + 7/7 PASS | `5-pf4-20261210/task-13-desc.out` |
| 字体 | `gen-fonts.sh --check` / `font-metrics.py` | 3/3 逐字节、22/22 宽度 | `5-pf4-20261210/task-13-tool-{gen-fonts,font-metrics}.out` |
| 主题 | `gen-theme-colors.py --check` | 7 档一致 | `5-pf3-20261210/task-10-tool-gen-theme-colors.out` |
| soak | `soak.py --duration 300 --interval 60` | 6 采样 1,405 PASS / 0 FAIL；`xrun=0` | `5-pf-20261210/task-4-soak-pass.*` |

## 未闭合（与收口报告一致）

- 人眼目检：`5-pf4-20261210/human-checklist.md`（31 条 `[人测]`）。
- 2 条 no-link SKIP：`device-no-link`、`recorder-no-link`（需拔 FM-1）。
- 操作员：`step_edit` ⑦、`sync` ⑦a/b/c、section LOAD/STORE、有链停链/提交。
- 30 min 阶段 soak 未在本批执行；5F-1 300s soak 为当前稳定性证据。
- DI-96 ②（单条请求偶发 400ms 超时）、DI-117（录音 + SD 写盘时 LVGL 锁 >1s）仍开放。
- ADR-018 的壳/菜单对象自身 delta 两项 ⚠️ 待补（不填推测值）。

## 校验

本目录 `SHA256SUMS` 记录四个包 `readme.md`（`5-pf4` 为 `task-13-readme.md`）与各自
`SHA256SUMS`/`task-13-SHA256SUMS` 的 SHA256；各包内部文件的逐项校验和以包内文件为准
（`sha256sum -c SHA256SUMS`）。
