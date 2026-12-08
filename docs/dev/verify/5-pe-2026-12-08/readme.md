# 5E-1 子阶段门禁证据包（2026-12-08）

本目录是 5E-1（地基 + UAC1 首验）Task 6 的门禁证据。执行时设备 `/dev/ttyACM0`，FM-1 已接
（`FM1 STATUS link=ready`）；全程无人值守，不拔插、不按 FM-1 面板、不发写帧。

## 环境

- 分支 `feat/phase5e`，入口 HEAD `41a0994`（`feat(firmware/main): UAC1 host 首验与实测登记`）。
- 构建固件烧录后的启动版本以 `task-6-flash.log` 与 `task-6-readouts-*.log` 为准。
- 证据文件命名统一 `task-6-*`；原始 stdout/stderr 未裁剪（注入 transcript 仅保留
  `# [inject] ...` 工具注记，规则见 AGENTS §5.4.1）。

## 门禁 → 命令 → 结果

| # | 门禁 | 命令 | 结果 |
|---|---|---|---|
| 1 | 固件构建 ×2（第二遍 0 警告） | `scripts/build.sh --clean && scripts/build.sh` | rc 0 / 0；`warning:` 0 / 0（`task-6-build-clean.log`、`task-6-build-2.log`） |
| 2 | 烧录 | `scripts/flash.sh /dev/ttyACM0` | rc 0；`Hash of data verified` ×3（`task-6-flash.log`） |
| 3 | 引擎 golden | `scripts/host-test.sh` | rc 0；182 golden（0 changed / 0 gone）、`ALL HOST TESTS PASSED` |
| 4 | 媒体 | `scripts/media-test.sh` | rc 0；`MEDIA TEST PASSED (34/34)` |
| 5 | 编辑器协议 | `scripts/editor-proto-test.sh` | rc 0；`EDITOR PROTO TEST PASSED (26/26)` |
| 6 | 状态层 | `scripts/state-test.sh` | rc 0；68 passed |
| 7 | UI 纯函数 | `scripts/knob-test.sh` | rc 0；26 passed + view 2 passed |
| 8 | 音序 | `scripts/seq-test.sh` | rc 0；`SEQ HOST TEST PASSED (0 failures)`（含 persist 段） |
| 9 | 卷帘音符模型 | `scripts/seq-notes-test.sh` | rc 0；19 passed |
| 10 | DSYN/FM6/采样 | `scripts/synth-test.sh` | rc 0；`SYNTH HOST TEST PASSED` |
| 11 | `fm1_ctrl` | `scripts/fm1-ctrl-test.sh` | rc 0；22 passed |
| 12 | `fm1_state` | `scripts/fm1-state-test.sh` | rc 0；34 passed |
| 13 | `fm1_sync` | `scripts/fm1-sync-test.sh` | rc 0；45 total / 0 failed |
| 14 | USB-MIDI / session | `scripts/usb-fm1-test.sh` | rc 0；7/7 + `fm1_session` 12/12 |
| 15 | 设备自检 | `python3 scripts/device-selftest.py /dev/ttyACM0` | rc 0；`cases=182 identical=182 mismatch=0 … result=PASS` |
| 16 | 自检堆泄漏 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | rc 0；run2 前后 Δ=36B（≤1,024）、收尾 64,911B（≥61,440）；两轮 `cases=182/182`（`task-6-selftest-heap.log`、`-transcript.log`） |
| 17 | 导航回归 | `bash scripts/inject/nav.sh /dev/ttyACM0` | rc 0；487 PASS / 0 FAIL / 0 WARN；`LIVEHASH 5FB1EDD1` 入口==出口；`lvgl_stack_free` 最小 4,780B（≥2,048）（`task-6-nav.log`、`-transcript.log`） |

host 逐条 stdout：`task-6-host-<name>.log`（`host-test`、`media-test`、`editor-proto-test`、
`state-test`、`knob-test`、`seq-test`、`seq-notes-test`、`synth-test`、`fm1-ctrl-test`、
`fm1-state-test`、`fm1-sync-test`、`usb-fm1-test`）。

## 读数

### `ENG MEM`（`task-6-readouts-post-selftest.log`）

```
ENG MEM internal_free=64951 internal_min=64468 psram_free=29635104 psram_min=28914204
```

- `internal_min = 64468` ≥ 61,440（门限）；落在 DI-112 记录的 63–65 KB 基线窗口内（SD 驱动
  IRAM 常驻），未改门限。
- 全部门禁跑完后再读一次（`task-6-readouts-post-nav.log`）：`internal_free=64683
  internal_min=64264 psram_free=29635104`——`internal_min` 仍 ≥61,440（`nav` 的逐页构建把
  最低点压到 64,264B）。

### `UI MEM`（同日志）

```
UI MEM pool_used=13168 pool_free=49796 pool_total=62964 registered=13 built=1 failed=0 sum_est=80896 reserve=-17932 group=SEQ lvgl_stack_free=5548
UI MEM GROUP MIXER built=0 sum_est=10240 …
…（8 组：MIXER / EDIT / MIX / SYNTH / SEQ / SONG / FILE / SYS）
```

- `registered=13`、组行 8 条（13 页 / 8 组），与 5D-2 Task 6b 起的页表一致。

### `FM1 STATUS`（同日志）

```
FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=739 tx=740 drops=0 open_fail=0 midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0
```

## 结论

**5E-1 子阶段门禁通过（无人值守部分）。** 构建两遍（第二遍 0 警告）、烧录 3×
`Hash of data verified`；12 项 host 门禁全部 rc 0；设备自检 182/182、堆泄漏 Δ36B 且收尾
64,911B、`nav.sh` 487 PASS / 0 FAIL / 0 WARN 且 `LIVEHASH` 入口==出口；`internal_min`
两次读数 64,468 / 64,264B 均 ≥61,440（DI-112 基线窗口内，门限未动）。

时间戳（UTC+8，日志文件 mtime）：clean 构建 07:34→07:36、第二遍 07:36、烧录 07:36→07:38、
设备自检 07:38→07:41、`selftest-heap` 07:43→07:49、`nav` 07:51→07:56、最终读数 07:59。

未覆盖（外部/操作员项，不属于本任务范围）：物理拔插 FM-1、面板操作、截图人眼目检
（`nav` 的像素断言是机器抽检，PNG 未晋升）。
