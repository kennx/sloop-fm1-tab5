# 5D-3 Song 页证据包（2026-12-07）

本目录是 5D-3（Song 页重做 + `SONG_SET` 走 BK）三个任务的设备与构建证据。全部设备操作
无人值守；唯一写入 FM-1 的是 Task 3 的 `song.sh`，它在 ⓪ 捕获入口编排、收尾（含异常）按
逆编辑写回入口，不写默认 A4/B4/C4/D4。PNG 一律**未目检**（无人工读图门禁），像素断言只是
机器抽检。

## Task 1：BK 协调层 / 执行端接管 / view 与 console 读口

- `task-1-host.log`：fm1-state 33/33、fm1-sync 45/45、fm1-ctrl 22/22、usb-fm1 6+12、state 68/68。
- `task-1-build-{1,2}.log`、`task-1-flash.log`、`task-1-boot.log`：构建两遍（第二遍 0 警告）、
  烧录 `Hash of data verified`、启动无 fatal/abort/backtrace。
- `task-1-device.log`：只读设备核对——`SYNC SONG` 与 `FM1 BKGET 1` 的 48..83 逐项一致；
  LOCAL `SEQ SONG` 前后逐字相同；未发 BK_PUT。

## Task 2：Song 页重做为编排编辑器

- `task-2-host.log`：knob 20/20、state 68/68。
- `task-2-build.log`、`task-2-flash.log`：构建 0 警告、烧录哈希。
- `task-2-device-stdout.log` / `task-2-device-transcript.log`：LOCAL 全控件矩阵（末行
  `RESULT failures=0`）；`task-2-gestures-*`：物理步进与横滚手势。
- `task-2-song-{initial,sent,scrolled}.png`（**未目检**）：初始 / SEND 后 / 横滚到 16 卡。

## Task 3：`song.sh` 两模式重写 + 关联套件迁移

- `task-3-build-{1,2}.log`、`task-3-flash.log`：最终固件（含 page_song.c 的 MODE/REC 状态
  文本修复）构建两遍、第二遍 0 警告；烧录 3× `Hash of data verified`。
- `task-3-song-run{1,2}-stdout.log` + `-transcript.log`：硬复位后连续两遍 `song.sh`，
  各 **412 PASS / 0 FAIL / 0 WARN**、`LIVEHASH 9B397099` 入口==出口；COMPANION 的
  `FM1 BKGET 1` 48..83 前后对比与 `SYNC SONG rc=3` 在 transcript 原文里可查。
- `task-3-song-{local,dirty,live,missing,companion,rc3}.png`（**未目检**）：LOCAL 初始帧、
  SEND* 脏态、live JUMP/播放、缺 scene 拒播、COMPANION 显示、rc 3 的 `STOP FIRST` 红字。
- `task-3-sequence-stdout.log`：`sequence.sh`（复用 song 几何/动作与 SONG 页截屏探针）
  **537 PASS / 0 FAIL / 0 WARN**。
- `task-3-nav-stdout.log`：`nav.sh`（13 页 / 8 组轮转与有序对）**485 PASS / 0 FAIL / 0 WARN**。
- `task-3-matrix-song.log` + `task-3-matrix-song-default.png`：`screenshot_matrix.py
  --pages song` 的 1 条目 / 6 锚点全过、条目后 LIVEHASH 不变（全矩阵仍是控制器后续门禁）。

## 校验

```bash
cd <repo>
sha256sum -c docs/dev/verify/5-pd3-2026-12-07/SHA256SUMS
```
