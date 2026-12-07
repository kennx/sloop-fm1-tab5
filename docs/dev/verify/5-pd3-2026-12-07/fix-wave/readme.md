# 5D-3 复审修复证据（2026-12-07）

受测固件：`4f0d92c` + 本波代码提交 `ece0533`（sloop_ui）/ `46e6a98`（fm1_state）/
`8d1c683`（main），构建于这些提交之前的工作树（`PROJECT_VER` 由 git describe 生成，本次未
另存启动版本行；代码内容与上述提交逐字节相同）。设备 Tab5
`/dev/ttyACM0`，FM-1 已接，无人值守；每次设备场景前 esptool 硬复位并等 35 s。

## 内容

- `build-1.log` / `build-2.log`：`scripts/build.sh` 两遍；第二遍 `warning:`/`error:` 0。
- `reset.log` / `flash.log`：esptool 硬复位与烧录（3× `Hash of data verified`）。
- `host-*.log`：knob（20 + view 2）/ state 68 / fm1-state 34 / fm1-ctrl 22 / fm1-sync 45 /
  usb-fm1 6+12 / seq+persist，全部 rc 0。
- `selftest-*.log`：snapshot / matrix / screenshot / sample / settings 的离线自测，全部 rc 0。
- `song-stdout.log` + `song-transcript.log`：`song.sh` 新固件 **436 PASS / 0 FAIL / WARN=0**，
  `LIVEHASH 9B397099` 入口==出口。新增断言：停止态 chain commit 拒绝且采集列表保留、
  SEND 在飞编辑锁 `SEND IN PROGRESS` + `FM1 BKGET ERR busy`、COMPANION dirty 活切 LOCAL
  后 SEND 非脏且本地编排逐项不变。
- `song-mode-switch.png`：活切模式后的 SONG 页（SEND 干净态）。
- `nav-stdout.log` + `nav-transcript.log`：`nav.sh` **485 PASS / 0 FAIL / WARN=0**，
  `LIVEHASH 9B397099` 入口==出口。
- `matrix-song-stdout.log` / `matrix-song.csv` / `matrix-song.log` / `matrix-song-default.png` /
  `matrix-song-sheet.png`：`screenshot_matrix.py /dev/ttyACM0 --pages song` 通过（1 条目、
  6 锚点、LIVEHASH `9B397099` 不变、截屏重试 0）。

## 口径

- PNG **未目检**：本机无读图能力；像素抽检（颜色/墨量）通过，人眼门禁仍待操作员。
- `FM1 BKGET` 只在编排会话空闲时使用；脚本在读数前等 `SYNC SONG busy=0`。
- 本波不改 FM-1 固件、不改存储格式；设备场景按既有 ⓪/finally 还原入口编排与模式。
