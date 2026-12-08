# 5E-3 子阶段门禁证据包（2026-12-08，Task 16）

本目录是 5E-3（Drum synth 页）Task 16 的门禁证据。执行时设备 `/dev/ttyACM0`，FM-1 已接
（`FM1 STATUS link=ready`、proto 12、`FELUCCA SLOOP 2.8.5`）；全程无人值守：不物理拔插、
不按 FM-1 面板、不 section LOAD/STORE、不改门限。`synth` / `seq` 的 FM-1 写前捕获与收尾
还原由脚本自身完成。

- 分支 `feat/phase5e`，入口 HEAD `db2b756`（未改固件；启动版本串 `App version: db2b756`）。
- 场景与读数日志前缀统一 `task-16-`；`-run*-fail` 是失败轮次（保留供对比，见文末「失败与修复」）。

## 门禁 → 命令 → 结果

| # | 门禁 | 命令 | 结果 |
|---|---|---|---|
| 1 | 固件构建 ×2 | `scripts/build.sh --clean && scripts/build.sh` | rc 0 / 0；`warning:` **0 / 0**（`task-16-build-clean.log`、`task-16-build-2.log`） |
| 2 | 烧录 | `scripts/flash.sh` | rc 0；`Hash of data verified` ×3（`task-16-flash.log`） |
| 3 | 硬复位 + 30s（每场景前） | `task-16-reboot.py` | 8 次复位 rc 0；无 fatal/abort/backtrace；`main stack hwm` = 1028 / 1028 / 980 / 980 / 1028 / 1028 / **932** / 1028（≥512，最差 932） |
| 4 | 引擎 golden | `scripts/host-test.sh` | rc 0；182 golden（0 changed / 0 gone）、`ALL HOST TESTS PASSED` |
| 5 | 媒体 | `scripts/media-test.sh` | rc 0；`MEDIA TEST PASSED (43/43)` |
| 6 | 编辑器协议 | `scripts/editor-proto-test.sh` | rc 0；`EDITOR PROTO TEST PASSED (33/33)` |
| 7 | 状态层 | `scripts/state-test.sh` | rc 0；70 passed / 0 failed |
| 8 | UI 纯函数 | `scripts/knob-test.sh` | rc 0；28 passed + view 2 passed |
| 9 | SOUND 仪表盘纯函数 | `scripts/sound-test.sh` | rc 0；4 passed |
| 10 | 音序 | `scripts/seq-test.sh` | rc 0；`SEQ HOST TEST PASSED (0 failures)` + `persist-host: PASS` |
| 11 | 卷帘音符模型 | `scripts/seq-notes-test.sh` | rc 0；19 passed / 0 failed |
| 12 | DSYN/FM6/采样 | `scripts/synth-test.sh` | rc 0；`SYNTH HOST TEST PASSED` |
| 13 | `fm1_ctrl` | `scripts/fm1-ctrl-test.sh` | rc 0；22 passed / 0 failed |
| 14 | `fm1_state` | `scripts/fm1-state-test.sh` | rc 0；44 passed / 0 failed |
| 15 | `fm1_sync` | `scripts/fm1-sync-test.sh` | rc 0；45 total / 0 failed |
| 16 | USB-MIDI / session | `scripts/usb-fm1-test.sh` | rc 0；`USB FM1 TEST PASSED (7/7)` + `fm1_session` 13 passed |
| 17 | 注入 `synth`（LOCAL + COMPANION） | `bash scripts/inject/synth.sh`（硬复位 + 30s） | rc 0；**673 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 7C9D67CC` 入口==出口（`task-16-synth.log`、`-transcript.log`） |
| 18 | 注入 `nav` | `bash scripts/inject/nav.sh`（硬复位 + 30s） | rc 0；**484 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 7C9D67CC` 入口==出口；`lvgl_stack_free` 4,700B（`task-16-nav.log`、`-transcript.log`） |
| 19 | 注入 `sound` | `bash scripts/inject/sound.sh`（硬复位 + 30s） | rc 0（复跑）；**423 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 8FFBF8C2` 入口==出口（`task-16-sound.log`、`-transcript.log`） |
| 20 | 注入 `seq` | `bash scripts/inject/seq.sh`（硬复位 + 30s） | rc 0（复跑）；**1316 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 8FFBF8C2` 入口==出口；窗口外 `timed_out=0`（`task-16-seq.log`、`-transcript.log`） |
| 21 | 逐页预算 / 组 Σest / 堆 / 链路 | `task-16-readouts.py /dev/ttyACM0 post-gate` | rc 0；`READOUT PASS`（`task-16-readouts-post-gate.{log,out}`） |
| 22 | 设备自检 | `scripts/device-selftest.py` | rc 0；**182/182** identical、`result=PASS` |
| 23 | 自检堆泄漏 | `scripts/selftest-heap.py` | rc 0；run2 Δ**36B**（≤1,024）、收尾 62,319B（≥61,440）、两轮 182/182 |
| 24 | 描述符抽检 | `scripts/desc-check.py` | rc 0；`passed=10/10 live=2/2 negative=7/7` |

### `UI MEM` 逐页预算（`task-16-readouts-post-gate.log`）

| 页 | id | est | delta | 页 | id | est | delta |
|---|---|---|---|---|---|---|---|
| MIXER | 1 | 10,240 | 7,540 | SONG | 11 | 1,024 | 516 |
| SOUND | 6 | 8,704 | 7,288 | PROJECTS | 9 | 8,192 | 7,820 |
| TOOLS | 18 | 3,584 | 2,904 | PRESETS | 10 | 12,800 | 12,292 |
| SAMPLE | 8 | 8,192 | 512 | SYSTEM | 14 | 10,240 | 5,432 |
| **DSYN** | **12** | **8,704** | **3,040** | DEVICE | 19 | 3,072 | 392 |
| FM6P | 13 | 7,168 | 7,124 | SEQ | 20 | 1,536 | 1,168 |
| LIVE | 21 | 1,024 | 512 | | | | |

- 13 页全部 `state=built` 且 `0 < delta ≤ est`；`registered=13`、`sum_est=84,480`、8 组。
- `GROUP SYNTH sum_est=24,064`（SAMPLE 8,192 + DSYN 8,704 + FM6P 7,168）。
- 有序对 **SYNTH 全建 → PRESETS 池剩余 = 27,520B ≥ 4,096**（nav ⑩ 同项 27,500B）。
- 组往返（≤128B）：readouts SEQ↔MIXER ×10 起点 42,584 → 42,608（Δ=+24B，最大低于起点 76B）；
  nav ⑧ 48,528 → 48,520（Δ=−8B）；sound ⑪ 43,656 → 43,640（Δ=−16B）。

### 读数

```
ENG MEM internal_free=62667 internal_min=62128 psram_free=29625800 psram_min=29625800
UI MEM pool_used=18052 pool_free=44252 pool_total=62304 registered=13 built=2 failed=0 sum_est=84480 reserve=-22176 group=SYS lvgl_stack_free=5420
FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=150 tx=150 drops=0 open_fail=0 midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0
```

- 门禁读数 `internal_min=62,128 ≥ 61,440`（余量 688B）；`selftest-heap` 期间最低 61,780B，仍过门限。
- `main stack hwm` 最差 932B（≥512）；主任务栈仍为 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4608`。

## 失败与修复（脚本侧；门限与判据未放宽）

1. **sound ⑨ kit 行位置**（`task-16-sound-run1-fail.log` / `-transcript.log` / `-drum-fail.png`）：
   入口工作工程的鼓轨 kit = 42，kit 选择器打开时按设计滚动到当前项，`UI SOUND PICK 1` 再把该行
   滚到列表顶（实测 `rect y=216`，期望第二行 248）。断言原假定入口 kit = 0。修法：先查
   `UI SOUND PICK 0` 把视口归一到顶，再对非当前行（kit0==1 时取 row 2）断言
   `y = 列表顶 + row_n×32`——几何与「非当前项」判据不变。
2. **seq ① 池统计**（`task-16-seq-run1-fail.log`、`-run2-fail.log` 与对应 transcript；
   40 次往返诊断 `task-16-seq-pool-probe.log`）：`lv_mem_monitor` 的 `pool_free` 是空闲块字节和，
   SEQ↔PRESETS 反复建/拆时单次读数上下摆动（实测 52–172B，完整回收、无趋势；首末 Δ=+28B）。
   原断言按「相邻两次最大下降 ≤128B」把一次 132B 的摆动判成泄漏。修法：同一 128B 门限下改判
   「任一次读数不得低于起点 128B」（本次 100B）——单调泄漏会逐次跌出带宽；原始单次摆动仍打进日志。
   非放宽：泄漏判据由「单点跳变」换成「相对起点的累计下沿」，并有 40 次往返探针作证。
3. **seq ⑦ 窗口外超时**（run1）：一次 FM-1 请求 `timed_out=1` 后重试成功（`retried=1`、
   `results_fail=0`），属链路瞬态（DI-96 ②）。复跑同窗口 `timed_out=0`（run2/最终轮均 0）。
4. `sound` 两轮的 `LIVEHASH` 7C9D67CC → 8FFBF8C2 是 scene 之间工作工程自动存档的差异；
   每轮内部入口==出口，未作为门禁比较项。

## 未覆盖

- **PNG 未目检**：本会话无读图能力。`synth` / `nav` / `sound` / `seq` 的截屏在
  `firmware/build/verify/`（未晋升）；脚本内像素探针全过。Task 14 已目检的 4 张
  （`5e3-2026-12-08/dsyn-{default,noise,lanes}.png`、`dsyn-companion-store-rc3.png`）可引用。
- 操作员在环项：物理拔插 FM-1、面板操作、section LOAD/STORE 未执行。
- 未复核 FM-1 侧听感；`synth` 的 COMPANION 段按脚本既有流程写后还原。
