# 5E-4 子阶段门禁证据包（2026-12-08，Task 21）

本目录是 5E-4（FM6 页）Task 21 的门禁证据。执行时设备 `/dev/ttyACM0`，FM-1 已接
（`FM1 STATUS link=ready`、proto 12、`FELUCCA SLOOP 2.8.5`）；全程无人值守：不物理拔插、
不按 FM-1 面板、不 section LOAD/STORE、不改门限。`synth` 的 FM-1 写前捕获与收尾还原由脚本
自身完成。

- 分支 `feat/phase5e`，入口 HEAD `2079297`（未改固件；启动版本串 `App version: 2079297`）。
- 场景与读数日志前缀统一 `task-21-`。四场景同轮全绿，无失败轮次。

## 门禁 → 命令 → 结果

| # | 门禁 | 命令 | 结果 |
|---|---|---|---|
| 1 | 固件构建 ×2 | `scripts/build.sh --clean && scripts/build.sh` | rc 0 / 0；`warning:` **0 / 0**（`task-21-build-clean.log`、`task-21-build-2.log`；clean 首遍仅 §5.5 豁免的 CMake/kconfig 提示对） |
| 2 | 烧录 | `scripts/flash.sh` | rc 0；`Hash of data verified` ×3（`task-21-flash.log`） |
| 3 | 硬复位 + 30s（每场景前） | `task-21-reboot.py` | 5 次复位 rc 0；无 fatal/abort/backtrace；`main stack hwm` = 1028 / 980 / 1028 / 1028 / 980（≥512，最差 980；`task-21-boot-*.log`） |
| 4 | 引擎 golden | `scripts/host-test.sh` | rc 0；182 golden（0 changed / 0 gone）、`ALL HOST TESTS PASSED` |
| 5 | 媒体 | `scripts/media-test.sh` | rc 0；`MEDIA TEST PASSED (43/43)` |
| 6 | 编辑器协议 | `scripts/editor-proto-test.sh` | rc 0；`EDITOR PROTO TEST PASSED (34/34)` |
| 7 | 状态层 | `scripts/state-test.sh` | rc 0；70 passed / 0 failed |
| 8 | UI 纯函数 | `scripts/knob-test.sh` | rc 0；30 passed + view 2 passed |
| 9 | SOUND 仪表盘纯函数 | `scripts/sound-test.sh` | rc 0；4 passed / 0 failed |
| 10 | 音序 | `scripts/seq-test.sh` | rc 0；`SEQ HOST TEST PASSED (0 failures)` + `persist-host: PASS` |
| 11 | 卷帘音符模型 | `scripts/seq-notes-test.sh` | rc 0；19 passed / 0 failed |
| 12 | DSYN/FM6/采样 | `scripts/synth-test.sh` | rc 0；`SYNTH HOST TEST PASSED` |
| 13 | `fm1_ctrl` | `scripts/fm1-ctrl-test.sh` | rc 0；22 passed / 0 failed |
| 14 | `fm1_state` | `scripts/fm1-state-test.sh` | rc 0；48 passed / 0 failed |
| 15 | `fm1_sync` | `scripts/fm1-sync-test.sh` | rc 0；45 total / 0 failed |
| 16 | USB-MIDI / session | `scripts/usb-fm1-test.sh` | rc 0；`USB FM1 TEST PASSED (7/7)` + `fm1_session` 14 passed |
| 17 | 注入 `synth`（LOCAL + COMPANION） | `bash scripts/inject/synth.sh`（硬复位 + 30s） | rc 0；**793 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 31C29E64` 入口==出口（`task-21-synth.log`、`-transcript.log`） |
| 18 | 注入 `nav` | `bash scripts/inject/nav.sh`（硬复位 + 30s） | rc 0；**484 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 31C29E64` 入口==出口；`lvgl_stack_free` 4,700B（`task-21-nav.log`、`-transcript.log`） |
| 19 | 注入 `sound` | `bash scripts/inject/sound.sh`（硬复位 + 30s） | rc 0；**423 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 31C29E64` 入口==出口（`task-21-sound.log`、`-transcript.log`） |
| 20 | 注入 `device` | `bash scripts/inject/device.sh`（硬复位 + 30s） | rc 0；**144 PASS / 0 FAIL / 0 WARN**；`LIVEHASH 31C29E64` 入口==出口；`sum_est=87,552`（`task-21-device.log`、`-transcript.log`） |
| 21 | 逐页预算 / 组 Σest / 堆 / 链路 | `task-21-readouts.py /dev/ttyACM0 post-gate` | rc 0；`READOUT PASS`（`task-21-readouts-post-gate.{log,out}`） |
| 22 | 设备自检 | `scripts/device-selftest.py` | rc 0；**182/182** identical、`result=PASS` |
| 23 | 自检堆泄漏 | `scripts/selftest-heap.py` | rc 0；run1 Δ256B、run2 Δ**36B**（≤1,024）、收尾 62,815B（≥61,440）、两轮 182/182 |
| 24 | 描述符抽检 | `scripts/desc-check.py` | rc 0；`passed=10/10 live=2/2 negative=7/7` |

### `UI MEM` 逐页预算（`task-21-readouts-post-gate.log`）

| 页 | id | est | delta | 页 | id | est | delta |
|---|---|---|---|---|---|---|---|
| MIXER | 1 | 10,240 | 7,556 | SONG | 11 | 1,024 | 516 |
| SOUND | 6 | 8,704 | 7,320 | PROJECTS | 9 | 8,192 | 7,812 |
| TOOLS | 18 | 3,584 | 2,924 | PRESETS | 10 | 12,800 | 12,288 |
| SAMPLE | 8 | 8,192 | 516 | SYSTEM | 14 | 10,240 | 5,428 |
| **DSYN** | **12** | **8,704** | **3,080** | DEVICE | 19 | 3,072 | 392 |
| **FM6P** | **13** | **10,240** | **2,764** | SEQ | 20 | 1,536 | 1,240 |
| LIVE | 21 | 1,024 | 472 | | | | |

- 13 页全部 `state=built` 且 `0 < delta ≤ est`；`registered=13`、`sum_est=87,552`、8 组。
- `GROUP SYNTH sum_est=27,136`（SAMPLE 8,192 + DSYN 8,704 + FM6P **10,240**）。
- 有序对 **SYNTH 全建 → PRESETS 池剩余 = 31,484B ≥ 4,096**（账面 SYNTH→PRESETS 39,936，本页表
  `base` 口径 55,656 / 余 7,464，见 spec 表）。
- 组往返（≤128B）：SEQ↔MIXER ×10 起点 42,696 → 42,624（末次 Δ=**−72B**，相对起点最大下沿 −76B，
  全部 ≤128B）。

### 读数

```
ENG MEM internal_free=63163 internal_min=62624 psram_free=29619008
UI MEM pool_used=... pool_free=44316 ... registered=13 built=... failed=0 sum_est=87552 ...
FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=144 tx=144 drops=0 open_fail=0 midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0
```

- 门禁读数 `internal_min=62,624 ≥ 61,440`（余量 1,184B）；`selftest-heap` 期间最低 62,815B，仍过门限。
- `main stack hwm` 最差 980B（≥512）；主任务栈仍为 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4608`。

## FM6P 页 `UI DRAG` 诊断（非门禁）

`task-21-fm6p-drag-probe.py`（原始回显 `task-21-fm6p-drag-probe.log`、stdout `task-21-fm6p-drag-probe.out`）：`UI fm6p` → `UI FM6P TRACK 0` →
`UI FM6P OP 1`（跨任务 invalidate）→ 算子卡 0 第 0 槽环带 `UI DRAG 53 402 31 402 6` → `FOCUS 21`
回读 → `UI mixer` → `UI fm6p` → `UI MEM`，设备**未崩**（`DRAG PROBE SURVIVED`、`UI MEM` 正常）。
该探针在锁定轨（轨 0 = ANALOG）上执行，**不写 patch**，因此只证明注入路径/跨任务失效不再触发
`lv_event_mark_deleted` 崩溃；**旋钮值写入未经 DRAG 验证**。门禁场景按 Task 20 仍走 TAP 焦点 +
物理键盘路径，本证据不声称「DRAG 已验证」。

## 未覆盖

- **PNG 未目检**：本任务为机器侧门禁，场景 PNG 留在 `firmware/build/verify/`（未晋升）。
  Task 19 已目检的 4 张可引用：`docs/dev/verify/5e4-task19-2026-12-08/fm6p-{default,ops,lfo,alg}.png`。
- 操作员在环项：物理拔插 FM-1、面板操作、section LOAD/STORE 未执行。
- 未复核 FM-1 侧听感；`synth` 的 COMPANION 段按脚本既有流程写后还原。
- `UI FM6P FOCUS` 不带参数时回用法行（参考文档记为可选参数）；本任务未改该命令，仅记录观察。
