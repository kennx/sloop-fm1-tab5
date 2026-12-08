# 5E-2 子阶段门禁证据包（2026-12-08）

本目录是 5E-2（Sound design / Samples / DSYN / FM6P 前半）Task 12 的门禁证据。执行时设备
`/dev/ttyACM0`，FM-1 已接（`FM1 STATUS link=ready`、proto 12、`FELUCCA SLOOP 2.8.5`）；全程
无人值守：不物理拔插、不按 FM-1 面板、不 section LOAD/STORE；`synth` / `sound` 的 FM-1 写前
捕获与收尾还原由脚本自身完成（`⓪` 段）。

- 分支 `feat/phase5e`，入口 HEAD `dfde8ab`。
- 最终固件 = `dfde8ab` + 本任务的栈修复（`e5dc828`，`CONFIG_ESP_MAIN_TASK_STACK_SIZE` 4096 → 4608）；
  启动版本串 `App version: dfde8ab`（见 `task-12-boot-*.log`）。
- 文件名约定：`task-12-*` 是**最终固件**的读数；`task-12-prefix-*` 是首轮（栈 4096）的读数与
  失败/定位证据，保留供对比。

## 门禁 → 命令 → 结果（最终固件）

| # | 门禁 | 命令 | 结果 |
|---|---|---|---|
| 1 | 固件构建 ×2（第二遍 0 警告） | `rm firmware/sdkconfig && scripts/build.sh --clean && scripts/build.sh` | rc 0 / 0；`warning:` 0 / 0（`task-12-build-clean.log`、`task-12-build-2.log`）；`sdkconfig` 重生成后 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4608` |
| 2 | 烧录 | `scripts/flash.sh /dev/ttyACM0` | rc 0；`Hash of data verified` ×3（`task-12-flash.log`） |
| 3 | 干净启动 + 栈高水位 | 4 次 esptool 硬复位（场景前） | 无 fatal/abort/backtrace；`main stack hwm=1028 / 932 / 1028 / 980`（≥512）；另有 5 次定点复测 `1028/1028/980/980/1028`（`task-12-boot-fix1..5.log`） |
| 4 | 引擎 golden | `scripts/host-test.sh` | rc 0；182 golden（0 changed / 0 gone）、`ALL HOST TESTS PASSED` |
| 5 | 媒体 | `scripts/media-test.sh` | rc 0；`MEDIA TEST PASSED (43/43)` |
| 6 | 编辑器协议 | `scripts/editor-proto-test.sh` | rc 0；`EDITOR PROTO TEST PASSED (29/29)` |
| 7 | 状态层 | `scripts/state-test.sh` | rc 0；70 passed / 0 failed |
| 8 | UI 纯函数 | `scripts/knob-test.sh` | rc 0；27 passed + view 2 passed |
| 9 | SOUND 仪表盘纯函数 | `scripts/sound-test.sh` | rc 0；4 passed |
| 10 | 音序 | `scripts/seq-test.sh` | rc 0；`SEQ HOST TEST PASSED (0 failures)` + `persist-host: PASS` |
| 11 | 卷帘音符模型 | `scripts/seq-notes-test.sh` | rc 0；19 passed / 0 failed |
| 12 | DSYN/FM6/采样 | `scripts/synth-test.sh` | rc 0；`SYNTH HOST TEST PASSED` |
| 13 | `fm1_ctrl` | `scripts/fm1-ctrl-test.sh` | rc 0；22 passed / 0 failed |
| 14 | `fm1_state` | `scripts/fm1-state-test.sh` | rc 0；39 passed / 0 failed |
| 15 | `fm1_sync` | `scripts/fm1-sync-test.sh` | rc 0；`FM1 SYNC TEST PASSED` |
| 16 | USB-MIDI / session | `scripts/usb-fm1-test.sh` | rc 0；`USB FM1 TEST PASSED (7/7)` + `fm1_session` 13 passed |
| 17 | 注入场景 `synth`（LOCAL + COMPANION） | `bash scripts/inject/synth.sh /dev/ttyACM0`（硬复位 + 30s 后） | rc 0；**418 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 28B8E912` 入口==出口（`task-12-synth.log`、`-transcript.log`） |
| 18 | 注入场景 `nav` | `bash scripts/inject/nav.sh /dev/ttyACM0`（硬复位 + 30s 后） | rc 0；**484 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 28B8E912` 入口==出口；`lvgl_stack_free` 最小 4,700B（`task-12-nav.log`、`-transcript.log`） |
| 19 | 注入场景 `sound` | `bash scripts/inject/sound.sh /dev/ttyACM0`（硬复位 + 30s 后） | rc 0；**423 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 28B8E912` 入口==出口（`task-12-sound.log`、`-transcript.log`） |
| 20 | 逐页预算 / 组 Σest / 堆 / 链路读数 | `python3 docs/dev/verify/5e2-gate-2026-12-08/task-12-readouts.py /dev/ttyACM0 post-gate` | rc 0；`READOUT PASS`（`task-12-readouts-post-gate.log`、`-post-gate.out`） |

`synth` 的 PASS 数在首轮为 419、复跑为 418：逐条比对只剩动态值差异（`⓪` 捕获文件名、
`LIVEHASH` 数值）与一条「收口：轨 N 引擎·预置回入口」的重复次数（首轮两轨都需还原，复跑时
其中一轨已在入口值）；unique 断言标签集合相同，两次都是 0 FAIL / 0 WARN。

### `UI MEM` 逐页预算（`task-12-readouts-post-gate.log`）

| 页 | id | est | delta | 页 | id | est | delta |
|---|---|---|---|---|---|---|---|
| MIXER | 1 | 10,240 | 7,556 | SONG | 11 | 1,024 | 524 |
| SOUND | 6 | 8,704 | 7,320 | PROJECTS | 9 | 8,192 | 7,772 |
| TOOLS | 18 | 3,584 | 2,924 | PRESETS | 10 | 12,800 | 12,284 |
| **SAMPLE** | 8 | **8,192** | **516** | SYSTEM | 14 | 10,240 | 5,436 |
| DSYN | 12 | 7,168 | 6,480 | DEVICE | 19 | 3,072 | 400 |
| FM6P | 13 | 7,168 | 7,092 | SEQ | 20 | 1,536 | 1,168 |
| LIVE | 21 | 1,024 | 488 | | | | |

- 13 页全部 `state=built` 且 `0 < delta ≤ est`；`registered=13`、`sum_est=82,944`。
- `GROUP SYNTH sum_est=22,528`（SAMPLE 8,192 + DSYN 7,168 + FM6P 7,168），组行 8 条。
- 有序对过渡（nav ⑩）：**SYNTH 全建 → presets 池剩余 24,236B ≥ 4,096**（最紧目标页即 presets）；
  组往返（nav ⑧ / sound ⑪）：SEQ↔MIXER ×10 `48,460 → 48,444（Δ=−16B）`、SOUND↔SEQ ×10
  `43,656 → 43,640（Δ=−16B）`、SYNTH/FILE/SONG/SEQ 往返 `49,140 → 49,140（Δ=+0B）`——均 ≤128B。

### 读数

```
ENG MEM internal_free=63059 internal_min=62520 psram_free=29629152 psram_min=29629152
UI MEM pool_used=18084 pool_free=44196 pool_total=62280 registered=13 built=2 failed=0 sum_est=82944 reserve=-20664 group=SYS lvgl_stack_free=5420
FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=144 tx=144 drops=0 open_fail=0 midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0
```

- `internal_min = 62,520` ≥ 61,440（DI-112 门限，余量 1,080B）。比修复前同流程读数 63,032 低
  512B，即主任务栈 +512B 的代价；仍在 DI-112 基线窗口内，门限未动。

## 主任务栈高水位事件（首轮红 → 定位 → 修复 → 复跑）

首轮（栈 4,096）门禁的 8 次开机读数：**420 / 468 / 516** 反复出现（`task-12-prefix-boot-*.log`、
`-boot-probe*.log`），其中 420、468 低于 §5.5 的 `main stack hwm ≥ 512` 判据。同一固件同一
启动路径下读数在 420–516B 间抖动，属门禁失守，不放宽断言。

定位用一次**临时插桩**构建（构建后在提交前已完整回退）：在 `app_main` 每一步 init 之后打印
`uxTaskGetStackHighWaterMark`（`task-12-prefix-hwm-probe-i{1,2,3}.log`）：

```
bootstrap=2724 settings=2724 display=2180 console=2024 keyboard=2024 audio_tone=2024
hal=2024 core=1988 state=1988 fs=1988 usb=1988 executor=1988 ui_start=500 selftest=500
```

即 `sloop_ui_start()`（在 main 任务上同步构建 SEQUENCER 页）一次吃掉约 1.5KB，是唯一最深点；
其后各步不再下降。修复按 device-notes §12 的既有杠杆：`CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`
→ **4608**（`firmware/sdkconfig.defaults`，注释写明 5E-2 读数），并按 DI-2 的坑 `rm
firmware/sdkconfig` 让生成物跟随。

复跑读数：场景前 4 次开机 **1028 / 932 / 1028 / 980**、定点 5 次 **1028 / 1028 / 980 / 980 /
1028**（全部 ≥512，最差 932）。`internal_min` 由 63,032 降到 62,520（≥61,440）。

## 结论

**5E-2 子阶段门禁通过。** 构建两遍 rc 0/0（第二遍 0 警告）、烧录 3× `Hash of data verified`、
干净启动无 fatal/abort/backtrace 且 `main stack hwm` 最差 932B（≥512）；13 项 host 门禁全部
rc 0；设备 `synth` 418 PASS、`nav` 484 PASS、`sound` 423 PASS，均 0 FAIL / 0 WARN 且
`LIVEHASH 28B8E912` 入口==出口；`UI MEM` 13 页 delta 全部 ≤ est（SAMPLE 516 ≤ 8,192）、
`GROUP SYNTH sum_est=22,528`、13 页 `sum_est=82,944`、SYNTH→PRESETS 过渡池剩余 24,236B、
组往返 Δ ≤ 16B；`internal_min=62,520` ≥ 61,440；`FM1 STATUS link=ready`（proto 12）。

## 未覆盖

- **PNG 未目检**：本会话无读图能力。`synth` / `nav` / `sound` 各自产出 9 / 15 / 6 张 PNG
  （`inject-*-20261208-*.png`，在 `firmware/build/verify/`，未晋升），脚本内的像素探针全过，
  但人眼目检仍待用户。
- 操作员在环项：物理拔插 FM-1、面板操作、section LOAD/STORE 未执行（本任务口径）。
- `synth` 的 COMPANION 段按脚本既有流程在 FM-1 上做写后还原；本任务未复核 FM-1 侧的听感。
