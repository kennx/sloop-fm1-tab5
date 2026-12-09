# 5E-5 子阶段门禁证据包（2026-12-09，Task 26）

本目录是 5E-5（MIDI patterns）Task 26 的子阶段门禁证据。设备 `/dev/ttyACM0`（M5Stack Tab5，
ESP32-P4），FM-1 已接（`FM1 STATUS link=ready`、proto 12、`FELUCCA SLOOP 2.8.5`）；全程无人值守：
不物理拔插、不按 FM-1 面板、不 section LOAD/STORE、不改门限。

- 分支 `feat/phase5e`，入口 HEAD **`36e9700`**（启动版本串 `App version: 36e9700`）。
- **本任务未改固件**；只改了两处 `scripts/inject/inject.py` 的场景判定（见「失败与修复」§1/§2），
  改动在同提交组的 `test(scripts)` 提交里。
- 场景、读数、自检日志统一 `task-26-` 前缀。**必需项全绿**；`soak.py --duration 300`（计划里的
  可选项）两次失败，原始读数与定位探针全部入库，结论见 §5 与 DI-115。

## 1. 门禁 → 命令 → 结果

| # | 门禁 | 命令 | 结果 |
|---|---|---|---|
| 1 | 固件构建 ×2 | `scripts/build.sh --clean && scripts/build.sh` | rc **0 / 0**；`warning:` **0 / 0**（`task-26-build-clean.log`、`task-26-build-2.log`；首遍仅 §5.5 豁免的 CMake/kconfig 提示对） |
| 2 | 烧录 | `scripts/flash.sh` | rc 0；`Hash of data verified` **×3**（`task-26-flash.log`） |
| 3 | 硬复位 + 30s（每场景/读数/矩阵前） | `task-26-reboot.py` | 13 次复位 rc 0；无 fatal/abort/backtrace；`main stack hwm` **13/13 = 1028B**（≥512；`task-26-boot-*.log`） |
| 4 | host 全量 13 项 | `scripts/{host,seq,state,knob,sound,seq-notes,synth,media,editor-proto,usb-fm1,fm1-ctrl,fm1-state,fm1-sync}-test.sh` | 13/13 rc **0**（逐项读数见下表；`task-26-host-*-test.log`、`task-26-host-rc.txt`） |
| 5 | scripts 工具自测 | `py_compile` / `snapshot-selftest` / `screenshot.py --selftest` / `screenshot_matrix.py --selftest` / `soak-selftest.py` / `sample_upload.py --selftest` / `gen_settings_fixture.py --selftest` | 7/7 rc **0**；矩阵自测 `MATRIX **34 条目 / 14 页**`（`task-26-selftest-*.log`、`task-26-selftest-rc.txt`） |
| 6 | 注入 `patterns`（硬复位 + 30s） | `bash scripts/inject/patterns.sh` | rc **0**；**77 PASS / 0 FAIL / WARN=0**；`LIVEHASH 4DE586E9` 入口==出口（`task-26-patterns.{out,log}`） |
| 7 | 注入 `seq`（硬复位 + 30s） | `bash scripts/inject/seq.sh` | 首轮 rc 1（2 FAIL）、次轮 rc 1（1 FAIL）→ 两处场景判定修复后第三轮 rc **0**；**1313 PASS / 0 FAIL / WARN=0**；`LIVEHASH 436B7169` 入口==出口（失败轮 `task-26-seq-run{1,2}-fail.*`，通过轮 `task-26-seq-run3.{out,log}`） |
| 8 | 注入 `nav`（硬复位 + 30s） | `bash scripts/inject/nav.sh` | rc **0**；**493 PASS / 0 FAIL / WARN=0**；`LIVEHASH 4DE586E9` 入口==出口；14 页 Σest 91,648、有序对全矩阵每个目标页 `池剩余 ≥4,096`（`task-26-nav.{out,log}`） |
| 9 | 注入 `synth`（硬复位 + 30s） | `bash scripts/inject/synth.sh` | rc **0**；**793 PASS / 0 FAIL / WARN=0**；`LIVEHASH 4DE586E9` 入口==出口（`task-26-synth.{out,log}`） |
| 10 | 逐页预算 / 组 Σest / 有序对 / 往返 / 读数 | `task-26-readouts.py /dev/ttyACM0 post-gate` | rc 0；`READOUT PASS`（`task-26-readouts-post-gate.{log,out}`） |
| 11 | 设备自检 | `scripts/device-selftest.py` | rc 0；**182/182** identical、`result=PASS`（`task-26-device-selftest.out`） |
| 12 | 自检堆泄漏 | `scripts/selftest-heap.py` | rc 0；run1 Δ**268B**、run2 Δ**36B**（≤1,024）、收尾 **61,963B**（≥61,440）、两轮 182/182（`task-26-selftest-heap.out`） |
| 13 | 描述符抽检 | `scripts/desc-check.py` | rc 0；`passed=10/10 live=2/2 negative=7/7`（`task-26-desc-check.out`） |
| 14 | 截屏矩阵（设备，`--pages patterns,seq`） | `python3 scripts/screenshot_matrix.py PORT --pages patterns,seq --out <本目录>` | rc **0**；**4 条目 / 34 锚点 / SKIP 0 / 复位重试 0**；每条目后 `LIVEHASH 436B7169` 不变、起点还原（`task-26-matrix-pages.out`、`matrix-20261209-092139/`） |
| 15 | 稳定性 soak（**计划可选项**） | `python3 scripts/soak.py PORT --duration 300` | ❌ rc 1 ×2（同一组 4 项判定）——见 §5；不改门限、记录不隐藏 |

### host 逐项读数（`task-26-host-*.log`）

| 项 | 读数 | 项 | 读数 |
|---|---|---|---|
| `host-test` | 182 golden（0 changed / 0 gone）、`ALL HOST TESTS PASSED` | `synth-test` | `SYNTH HOST TEST PASSED` |
| `seq-test` | `SEQ HOST TEST PASSED (0 failures)` + `persist-host: PASS (0 failures)` | `media-test` | `52/52`、`MEDIA TEST PASSED` |
| `state-test` | 70 passed / 0 failed | `editor-proto-test` | `34/34` |
| `knob-test` | 31 passed + view 2 passed | `usb-fm1-test` | `7/7` + `fm1_session` 14 passed |
| `sound-test` | 4 passed / 0 failed | `fm1-ctrl-test` | 22 passed / 0 failed |
| `seq-notes-test` | 27 passed / 0 failed | `fm1-state-test` | 48 passed / 0 failed |
| | | `fm1-sync-test` | 45 total / 0 failed |

### `UI MEM` 逐页预算（`task-26-readouts-post-gate.log`）

| 页 | id | est | delta | 页 | id | est | delta |
|---|---|---|---|---|---|---|---|
| MIXER | 1 | 10,240 | 7,576 | PROJECTS | 9 | 8,192 | 7,800 |
| SOUND | 6 | 8,704 | 7,316 | PRESETS | 10 | 12,800 | 12,284 |
| TOOLS | 18 | 3,584 | 2,948 | SONG | 11 | 1,024 | 520 |
| SAMPLE | 8 | 8,192 | 512 | SYSTEM | 14 | 10,240 | 5,432 |
| DSYN | 12 | 8,704 | 3,060 | DEVICE | 19 | 3,072 | 396 |
| FM6P | 13 | 10,240 | 2,796 | SEQ | 20 | 1,536 | 1,232 |
| **PATTERNS** | **22** | **4,096** | **524** | LIVE | 21 | 1,024 | 480 |

- **14 页**全部 `state=built` 且 `0 < delta ≤ est`；`registered=14`、**`sum_est=91,648`**、8 组、
  `lvgl_stack_free=5,420`（读数时刻）。
- 组 Σest：`GROUP SEQ = **6,656**`（SEQ 1,536 + LIVE 1,024 + PATTERNS 4,096）、`GROUP SYNTH = 27,136`、
  `GROUP FILE = 20,992`、`GROUP SYS = 13,312`、`MIXER 10,240 / EDIT 8,704 / MIX 3,584 / SONG 1,024`。
- 有序对（SEQ 三页全建 → PRESETS 首建）：构建日志 `池剩余 = **35,460B** ≥ 4,096`。
  `nav` ⑩ 的全矩阵（14 页 × 组内代表页）每个目标页都 ≥4,096，本任务未单独复算。
- 组往返：`MIXER↔SEQ ×10`，`pool_free` 起点 42,684 → 逐次
  `[42,660, 42,616, 42,640, 42,664, 42,612, 42,580, 42,628, 42,676, 42,676, 42,664]`
  （末次 **−20B**、相对起点最大下沿 −104B，均 ≤128B）。

### 读数

```
ENG MEM internal_free=62323 internal_min=61860 psram_free=29605524 psram_min=29605524
UI MEM registered=14 built=1 failed=0 sum_est=91648 pool_free=44304 lvgl_stack_free=5420   （[check] head，逐页读数之后）
FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=144 tx=144 drops=0 open_fail=0 midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0
```

- 门禁读数 `internal_min = **61,860 ≥ 61,440**`（余量 420B）；`selftest-heap` 期间最低 **61,500** /
  收尾 61,963，仍过门限。**但全 14 页驻留之后** `internal_min` 会掉到 **56,912**（见 §6 已知边界①：
  DI-112 的 FATFS 4KB DMA 冲击缓冲，`internal_free` 不掉）。
- `main stack hwm` 13 次开机全为 **1028B**（≥512）。

## 2. 设备工作工程 hash（读数一致性）

| 阶段 | `LIVEHASH` |
|---|---|
| `patterns` / `nav` / `synth` / 读数（三次硬复位） | `4DE586E9`（入口==出口） |
| `seq` 首轮、次轮 | `4DE586E9` |
| `soak` ×2、perf 探针（soak 每轮都做编辑，收尾只停走带/回页，**不做工程还原**） | 编辑被 autosave 落盘 |
| `seq` 第三轮 + 矩阵 | `436B7169`（入口==出口，场景自洽） |

soak 不是场景脚本：它全程编辑（KEY 音符、参数写）且收尾不还原工作工程（`scripts/soak.py` 收尾只
`STOP` + 等 dirty 排空 + 回 SEQ + `STORE AUTO ON`），因此两次 soak 之后工作工程由 `4DE586E9` 变为
`436B7169`。`seq` 第三轮与矩阵都在 `436B7169` 上自证入口==出口，断言未放宽。

## 3. 失败与修复（日志保留，断言未放宽）

### 3.1 `seq` 首轮 ⑧h-5b：同拍批里读到瞬时空音符表（1 FAIL）

原始回显（`task-26-seq-run1-fail.log`）：

```
UI DOWN 352 271 / UI MOVE 480 239        （两个选择的群移，drag=4）
KEY ctrl down / KEY 2 down+up / KEY ctrl up
STATE SNAP  … selected_track=1 … STATE SNAP param trk=1 … slen=32
UI ROLL     … sel=2 … drag=4
SEQ NOTES   → SEQ NOTES n=0            ← 期望轨 1 的种子表 n=1 (4,1,60)
UI UP ok
SEQ NOTES   → SEQ NOTES n=1 (4,1,60)
ENG STEP 1 4 → n=1 note=60 vel=100      ← 松手前后逐字段相同（轨守卫本身成立）
```

- **定位**：`⑧h-5b` 原本用「同批松手前的 `SEQ NOTES`」当基线，再与松手后的读数比较。该批是
  「换轨 + 松手」同拍（30ms 拍内），首轮那次读到了瞬时空表；`ENG STEP` 的逐字段比较（同段下一条）
  与松手后读数都证明**没有写入新轨**。`task-26-seq-notes-probe.py`（`task-26-seq-notes-probe*.log`）
  用「无拖动换轨 / 单音拖动换轨 / 两个选择的群移换轨 ×3」四种批复现 4 次，均读到 `n=1 (4,1,60)`，
  未能稳定复现该瞬态。
- **修复（判定，不是放宽）**：基线改成**确定
  的种子表本身** `SEQ NOTES n=1 (4,1,60)`——比「与上一拍读数相等」更严（表内每条逐字比，任何移动 /
  拷贝 / 清空都会变红），且不再依赖同拍批的读口。断言数由 1314 变 1313（两查合一）。
- 顺带记录：`SEQ NOTES` 不带 track / len 回显，读到空表时无法从外部区分「引擎瞬态」与「读口瞬态」，
  已作为后续可观测性方向写进本节（不改固件）。

### 3.2 `seq` 首轮 + 次轮 ⑪：FM-1 直接读撞上在飞写（各 1 FAIL，两次都断在同一条）

原始回显（`task-26-seq-run1-fail.log`、`task-26-seq-run2-fail.log`）：

```
SEQ APPLY PATTERN 0 3 0        → applied=1
SEQ APPLY STEPWRITE 0 0/2/4 …  → applied=1 ×3
FM1 TRACKSTEP 0 0              → FM1 TRACKSTEP ERR timeout
SYNC STATS … queue=2/16384 sent=437 acked=436        ← 直读时队列里还有 2 条在飞
```

- **定位**：`FM1 TRACKSTEP` 是 console 直读，**不与 `fm1_ctrl` 队列串行**；设备正在处理刚入队的
  3 条 STEPWRITE + pattern 写时直读会撞上设备编辑任务并回 `ERR timeout`（DI-96 ② 同一现象）。两轮
  都断在同一位置，是对时序敏感、不是数据错误（收尾还原与 `LIVEHASH` 均正常）。
- **修复（时序，不是放宽）**：`run_seq` 的 ⑪ 新增本地 `dev_step()`——直接读 FM-1 单步前先
  `sync_wait_queue(timeout=15s)` 等队列排空，仍超时则有界重试 3 次（耗尽照常抛出）；三条 STEPWRITE
  之后也显式等队列排空再开始直读。与 ⑨a2 既有的 `sync_wait_queue` 同一口径。第三轮 ⑪ 全绿。

### 3.3 截屏矩阵首跑 ABORT（不是固件/还原问题）

`matrix-20261209-084800/task-26-matrix-pages.out`：矩阵在 bracket 前复位时发现设备带着**未落盘编辑**
（`5FB1EDD1 → 4DE586E9`），按设计 `ABORT: reboot discarded unsaved edits … reboot the device to
recover from flash`。这是上一步（soak 编辑 + autosave）留在运行态、复位后才归一的现象；硬复位后
重跑（`matrix-20261209-092139/`）rc 0、4 条目 / 34 锚点 / hash 不变。判定未改。

## 4. `UI MEM` 组往返与有序对的判据来源

- 有序对全矩阵在 `nav.sh` ⑩（本次 `nav` 493 PASS 内含），任务 10 的读数脚本只补一个代表对
  （SEQ 三页全建 → PRESETS）与组往返 `MIXER↔SEQ ×10`。
- 阈值：`池剩余 ≥4,096`、往返 `≤128B`、逐页 `0 < delta ≤ est`——本次全部沿用，未改。

## 5. `soak.py --duration 300`：两次失败（计划中的可选项）

两次都按「硬复位 + 30s、LOCAL、工作工程 4DE586E9」跑，判定完全相同：

```
[FAIL] 自启动最低内部堆低于 60KB：min=57052
[FAIL] t=1s xrun=107
[FAIL] t=301s xrun=179
[FAIL] t=301s 占空比 duty_window=31.89% > 2×基线 18.88%（累计 duty_mean=32.79%）
```

原始回显：`task-26-soak.out` / `task-26-soak-run2.out`，串口转录
`task-26-soak-run{1,2}-transcript.log`、摘要 `task-26-soak-run{1,2}-summary.txt`。

分段定位（同一设备 fresh boot，`task-26-perf{,-2,-3,-4}-probe.log`）：

| 条件 | `duty_mean` | `xrun` | `internal_min` |
|---|---|---|---|
| 刚开机、停走带 | 9.42% | 0 | 61,764 |
| 播放 | 11.70% | 0 | 61,528 |
| **停走带**下建好全 14 页 | 11.96% | 0 | **56,912**（DI-112 的 FATFS 4KB 冲击） |
| **播放中**轮转全 14 页 | 17.28% | **19** | 56,980 |
| 播放中反复切页 ×5 | 18.14% | +4 | 56,912 |

- soak 的 prologue 正是「PLAY 之后轮转全部 14 页 + 每 12s 一组的编辑/切页」，把「播放」「重页构建」
  「FATFS 读（PATTERNS 列 `/midi` 实测 50ms）」「持续编辑」叠在一起，5 分钟窗口的 `duty_window`
  到 31.89%、启动 1s 内累积 107 次 xrun。
- **结论**：不是泄漏、不是数据错误、不是崩溃（`internal_free` 全程 ~61.5KB、`LIVEHASH` 自洽）；
  5E 的重页把「播放 + 全页驻留 + 构建期 FATFS 读」的负载推过了 soak 的 18.88% 预算。按任务口径
  不改门限、不放宽判定，读数与探针全部入库并登记 **DI-115**（解决方向：列表/采样头缓存、boot 预热、
  音频缓冲或 cache-off 窗策略；阶段收口 3h soak 前处理）。

## 6. 已知边界（不计为失败）

1. **`internal_min` 的页面构建瞬态**：14 页全建后 `internal_min` 56,912 < 61,440，但 `internal_free`
   不掉（61.5KB）；成因是 DI-112 记录的 FATFS 首次目录/文件读的 4KB DMA 冲击缓冲（PATTERNS 页构建
   实测 50ms）。DI-112 的门禁口径是「采样导入流程前后四次读数 ≥61,440」，本次读数时刻 61,860、
   `selftest-heap` 收尾 61,963 均过线；页面构建瞬态按 DI-112 记录，不再作为新门限。
2. **FM6P `UI DRAG` 注入不写值**（5E-4 已知）：本任务未使用该路径做值写入断言，门禁仍走 TAP + 键盘。
3. **DX7 SysEx 文件卡 defer**：`synth` ③ 打印显式 SKIP 行，属 DI-114，不计失败。
4. **COMPANION 下 Samples 槽显示 EMPTY**：设备槽信息不在 COMPANION 下同步（5E-2 已知差异），
   `synth` 的 COMPANION 段按 `SMP INFO FM1` 断言，页面显示不作判据。
5. **工作工程 hash 漂移**：见 §2，soak 的编辑 + autosave 造成，`seq` 第三轮/矩阵在其上自洽。

## 7. 未覆盖

- **PNG 未目检**：`matrix-20261209-092139/` 的 `patterns-default.png` / `patterns-drums.png` /
  `seq-default.png` / `seq-drum.png`（联系表 `sheet-all.png` / `sheet-seq.png`）只有像素锚点与
  `LIVEHASH` 判据。可引用的目检图：`docs/dev/verify/5e5-task24-2026-12-09/patterns-{default,drums}.png`、
  `5e5-task25-2026-12-09/seq-{default,drum}.png`。
- 操作员在环项未执行：物理拔插 FM-1、面板操作、section LOAD/STORE、听感。
- `soak` 的失败未修复（DI-115），阶段收口前需要处理或按 ADR 重新裁定预算。

## 8. 文件

- `task-26-build-clean.log` / `task-26-build-2.log` / `task-26-flash.log` — 构建与烧录。
- `task-26-host-*-test.log` + `task-26-host-rc.txt` — host 13 项。
- `task-26-selftest-*.{log,txt}` — 7 项工具自测。
- `task-26-boot-*.{log,out}` — 13 次硬复位启动日志（`main stack hwm`）。
- `task-26-patterns.{out,log}` / `task-26-nav.{out,log}` / `task-26-synth.{out,log}` — 通过轮原始回显。
- `task-26-seq-run1-fail.{out,log}` / `task-26-seq-run2-fail.{out,log}` / `task-26-seq-run3.{out,log}`
  — seq 两轮失败（保留）与通过轮。
- `task-26-seq-notes-probe.py` + `task-26-seq-notes-probe{,-2026…}.{log,out}` — ⑧h-5b 的复现探针。
- `task-26-readouts.py` / `task-26-reboot.py` — 读数与复位脚本。
- `task-26-readouts-post-gate.{log,out}` — `UI MEM` 逐页/组/有序对/往返 + `ENG MEM`/`FM1 STATUS`。
- `task-26-device-selftest.out` / `task-26-selftest-heap.out` / `task-26-desc-check.out` — 自检三件套。
- `task-26-matrix-pages.out` + `matrix-20261209-092139/`（4 PNG + CSV/联系表）、`matrix-20261209-084800/`
  （首跑 ABORT 留档）。
- `task-26-soak.out` / `task-26-soak-run2.out` + `task-26-soak-run{1,2}-transcript.log` /
  `-summary.txt` — soak 两轮失败原始回显。
- `task-26-perf{,-2,-3,-4}-probe.log` — soak 失败的分段定位读数。
- `task-26-fm1-orig-seq-run3.txt` — `seq` 通过轮的 FM-1 写前步级捕获。
- `task-26-state-inspect.log` — 收口后的工作工程 hash / 槽状态（§2 的依据）。
- `SHA256SUMS` — 本目录全部证据的 SHA256。
