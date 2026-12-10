# 5F-3 子阶段门禁（Task 10：字体替换的独立门禁）

- 日期：2026-12-10
- 分支：`feat/phase5f`（不合 `main`）
- 设备：Tab5 `/dev/ttyACM0`，FM-1 已接（`link=ready`，协议 v12），SD 已插
- 规格：`docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md` §4.3 / §9 第 1 行（字体裁字风险）
- 计划：`docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md` Task 10
- 前置（已绿）：Task 8（`gen-fonts.sh` 三档位图字体，`--check` rc 0）、Task 9（159 处字体替换、
  `font-metrics.py` 23/23、矩阵 5+5 页、`sound`/`synth`/`recorder` 场景）
- 本任务**不新增功能**；固件未改动（唯一代码改动是矩阵脚本的锁超时重发，见 §3）

## 1. 门禁 → 命令 → 结论

| # | 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|---|
| 1 | 构建（清理后） | `scripts/build.sh --clean` | rc 0，`warning:` 0 | `task-10-build-clean.log` |
| 2 | 构建（第二遍） | `scripts/build.sh` | rc 0，`warning:` 0（§5.5 的 kconfig 首个 configure pass 提示未出现） | `task-10-build.log` |
| 3 | 烧录 | `scripts/flash.sh` | rc 0，3× `Hash of data verified.`（bootloader / partition-table / app；app 2,411,984 B） | `task-10-flash.log` |
| 4 | 启动日志 | esptool 硬复位 + 35s 串口捕获 | 8,394 B；`fatal`/`abort`/`backtrace`/`Guru Meditation`/`panic` 各 0；`main stack hwm=720 bytes`（≥512） | `task-10-boot.log` / `task-10-boot.out` |
| 5 | host `host-test` | `scripts/host-test.sh` | rc 0；**182 golden renders（0 changed / 0 gone）**、0 health、0 voice（9 notes）、0 CPU 超预算；`ALL HOST TESTS PASSED` | `task-10-host-host.log` |
| 6 | host `seq` | `scripts/seq-test.sh` | rc 0；sequencer 492 + PER3 song-settings 172 例全 `ok`；`SEQ HOST TEST PASSED (0 failures)`、`persist-host: PASS (0 failures)` | `task-10-host-seq.log` |
| 7 | host `state` | `scripts/state-test.sh` | rc 0；**72 passed / 0 failed** | `task-10-host-state.log` |
| 8 | host `knob` | `scripts/knob-test.sh` | rc 0；**37 passed / 0 failed** + view **2 passed / 0 failed** | `task-10-host-knob.log` |
| 9 | host `sound` | `scripts/sound-test.sh` | rc 0；**4 passed / 0 failed** | `task-10-host-sound.log` |
| 10 | host `seq-notes` | `scripts/seq-notes-test.sh` | rc 0；**27 passed / 0 failed** | `task-10-host-seq-notes.log` |
| 11 | host `synth` | `scripts/synth-test.sh` | rc 0；281 条 `ok`，`SYNTH HOST TEST PASSED` | `task-10-host-synth.log` |
| 12 | host `media` | `scripts/media-test.sh` | rc 0；**63 passed / 0 failed** | `task-10-host-media.log` |
| 13 | host `sloop-rec` | `scripts/sloop-rec-test.sh` | rc 0；ring / SRC / name 三段全 PASS | `task-10-host-sloop-rec.log` |
| 14 | host `editor-proto` | `scripts/editor-proto-test.sh` | rc 0；**34/34** | `task-10-host-editor-proto.log` |
| 15 | host `usb-fm1` | `scripts/usb-fm1-test.sh` | rc 0；midi_stream **7/7** + fm1_session **14 passed / 0 failed** | `task-10-host-usb-fm1.log` |
| 16 | host `fm1-ctrl` | `scripts/fm1-ctrl-test.sh` | rc 0；**22 passed / 0 failed** | `task-10-host-fm1-ctrl.log` |
| 17 | host `fm1-state` | `scripts/fm1-state-test.sh` | rc 0；**48 passed / 0 failed** | `task-10-host-fm1-state.log` |
| 18 | host `fm1-sync` | `scripts/fm1-sync-test.sh` | rc 0；**45 total / 0 failed** | `task-10-host-fm1-sync.log` |
| 19 | 字体生成 | `scripts/gen-fonts.sh --check` | rc 0；`FONTS CHECK OK（3/3 与生成器逐字节一致）`（14：38,348 B / 20：57,740 B / 28：97,212 B） | `task-10-tool-gen-fonts.out` |
| 20 | 字体度量 | `python3 scripts/font-metrics.py` | rc 0；`labels=23 FAIL=0`（23 条全 PASS） | `task-10-tool-font-metrics.out` |
| 21 | 矩阵自测 | `python3 scripts/screenshot_matrix.py --selftest` | rc 0；`MATRIX 38 条目 / 15 页`、`screenshot_matrix selftest OK` | `task-10-tool-screenshot_matrix.out` |
| 22 | soak 自测 | `python3 scripts/soak-selftest.py` | rc 0；末行 `结果: PASS` | `task-10-tool-soak-selftest.out` |
| 23 | snapshot 自测 | `python3 scripts/inject/snapshot-selftest.py` | rc 0；末行 `snapshot selftest OK` | `task-10-tool-snapshot-selftest.out` |
| 24 | 探针颜色同源 | `python3 scripts/gen-theme-colors.py --check` | rc 0；`theme_colors.json 与 theme_derive.h 一致（7 档）` | `task-10-tool-gen-theme-colors.out` |
| 25 | 截屏矩阵（第 1 轮，红） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out …/task-10-matrix-run1-fail` | **rc 1**：35 条目 PASS / 1 条目红（4 条断言）/ 2 SKIP、495 锚点；红项 = `UI QUIESCE on` 锁超时 + `recorder-recording.png` 三条红色锚点（见 §3） | `task-10-matrix-run1-fail.out` + `task-10-matrix-run1-fail/matrix-20261210-163556/` |
| 26 | 录音条目单独复跑 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages recorder` | rc 0；3 条目 PASS / 42 锚点 / SKIP `recorder-no-link`（锁超时不复现 ⇒ 瞬时锁饥饿，不是字体/锚点漂移） | `task-10-recorder-rerun.out` |
| 27 | 截屏矩阵（第 2 轮，修脚本后全量） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out …/task-10-matrix-run2` | rc 0；**36 PASS / 0 FAIL / 2 SKIP**、**495 锚点**、**1,000 PASS 行**、PNG 36/38、联系表 16、**复位重试 0**；每条目后 `LIVEHASH 2B3FB20F` 不变；起点还原（页 0 / 步窗 0–16 / palette 5 / theme 0 / autosave on） | `task-10-matrix-run2.out` + `task-10-matrix-run2/matrix-20261210-165834/` |

## 2. 矩阵 SKIP 说明（不是通过）

两条 SKIP 均为**硬件前提不满足**（与 5F-1 / 5F-2 同口径）：

| 条目 | 前提 | 实测 | 结论 |
|---|---|---|---|
| `device-no-link` | 需要 FM-1 **未接** | `link=ready`（FM-1 attached） | SKIP，未验证 |
| `recorder-no-link` | 需要 FM-1 **未接** | `link=ready`（FM-1 attached） | SKIP，未验证 |

需要链路的 `device-connected` / `recorder-default|recording|test` 本轮全部 PASS。SKIP 需拔掉 FM-1 后以
`--pages device` / `--pages recorder` 补跑，不计入本轮通过。

## 3. 首轮红项：`UI QUIESCE on` 锁超时（脚本修复单独提交，断言不变）

第 1 轮全量矩阵在 `recorder-recording` 条目的 setup 处红：

```
E sloop_ui: 诊断期静默 ON 失败：LVGL 锁超时（输入静默已回滚，UI 仍在运行）
UI QUIESCE on ERR lock_timeout quiesced=0
```

- 时间线：`TAP Rec`（`recording=1`）→ `REC MONITOR off` → 1.5 s → `UI QUIESCE on` 1 s 内取不到
  LVGL 锁（固件 `sloop_ui_quiesce` 的 `bsp_display_lock(1000)`）→ 宏继续 `REC STOP` → 截屏拿到的是
  停止态 ⇒ `recorder-recording.png` 三条 `error` 红色锚点（REC 徽章 / Stop 计时 / 右侧按键）0 命中。
- 归因（锚点/脚本 vs 固件）：**锚点正确**（同一页 `recorder-default` / `recorder-test` 的同框
  `accent` / `text` 全中，红态唯一差异就是 Stop 按钮/徽章/计时），**不是字体裁字**；单独跑
  `--pages recorder` 3 条目全绿（`task-10-recorder-rerun.out`）⇒ 录音 + SD 写盘期间的**瞬时**锁饥饿，
  与 5E-7 已记录的 `TAP Stop` 锁超时同源（`inject.rec_page_take` 已按只读重发处理）。
- 修法（脚本侧，`fix` 单独提交 `3562ffe`：`fix(scripts): 矩阵录音态 QUIESCE 锁超时改只读重发`）：`macro_recorder_rec_start` 把 `UI QUIESCE on` 改为**最多 3 次只读
  重发**（每次照旧要求 `quiesced=1`；仍失败则 `expect` 记 FAIL），transcript 留
  `# [inject] UI QUIESCE on 撞 LVGL 锁超时（第 n 次）——重试`；没有放宽任何锚点或断言。
- 固件侧锁饥饿本身登记为 DI-117（不阻塞本门禁）。

## 4. 度量与证据口径

- `font-metrics.py` 的 23 条覆盖壳/菜单/最长页名/窄按钮/状态行与 20、28 档最紧项；`FAIL=0`
  表示按生成字体的 `adv_w/16` 计算的文本宽全部落在同源盒宽宏内（不靠目测）。
- 三角档字体 `--check` 逐字节相同 ⇒ 构建产物与入库 C 文件一致（生成器 `lv_font_conv@1.5.3 --no-compress`）。
- 矩阵 495 锚点含 Task 9 新增的 11 条 `TextAnchor`（盒内文本墨量 + 右侧 12px 无墨）；
  36 个实跑条目全部通过，`LIVEHASH` 逐条目不变、收尾回到起点。

## 5. 未覆盖

- 两条 no-link SKIP（需拔 FM-1；本轮 FM-1 在链）。
- PNG 未逐张目检（本会话无读图能力）；`recorder-recording.png`（第 2 轮）与 `seq-default.png` 抽帧
  另行人工目检时以本目录两份矩阵产物为准。
- 操作员项（物理拔插、面板操作）不在本任务范围。

## 6. 证据清单

| 文件 | 说明 |
|---|---|
| `task-10-build-clean.log` / `task-10-build.log` | 两遍构建（rc / `warning:` 计数） |
| `task-10-flash.log` | 烧录（3× `Hash of data verified`） |
| `task-10-boot.log` / `task-10-boot.out` | 启动 35s 原始串口 + 摘要（fatal/abort/backtrace/panic/栈高水位） |
| `task-10-host-*.log` | 14 项 host 门禁 |
| `task-10-tool-*.out` | 6 项工具自测（gen-fonts / font-metrics / matrix selftest / soak / snapshot / gen-theme-colors） |
| `task-10-matrix-run1-fail.out` + `task-10-matrix-run1-fail/` | 失败轮（原始回显、矩阵日志、失败截图） |
| `task-10-recorder-rerun.out` | `--pages recorder` 单独复跑（锁超时不复现） |
| `task-10-matrix-run2.out` + `task-10-matrix-run2/` | 最终全量轮（36 PNG + 16 联系表 + `matrix.csv` + `matrix.log`） |
| `SHA256SUMS` | 本目录全部文件的 SHA256（`sha256sum -c` 全 OK） |
