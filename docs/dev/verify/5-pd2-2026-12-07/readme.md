# 5D-2 Task 6b 证据（2026-12-07）

固件 `2570ce3`（6a 的镜像，本任务不改固件）。全部设备运行为逐条硬复位后单条跑。

| 文件 | 内容 | 结论 |
|---|---|---|
| `task-6b-live.log` | `inject-live-20261207-012110.log`（`live.sh` 第 3 轮） | 390 PASS / 0 FAIL / WARN=0，LIVEHASH 入口==出口 |
| `task-7-live-fix.log` | 6b 修复头固件（`3b1047d` 树）烧录 + 硬复位 + 35 s 后 `bash scripts/inject/live.sh /dev/ttyACM0` 的**完整 stdout**（2026-12-07 01:47–01:50；串口转录 `firmware/build/verify/inject-live-20261207-014746.log` 未入库） | 390 PASS（389 条 + 汇总行）/ 0 FAIL / WARN=0，`LIVEHASH D9290428` 入口==出口，rc 0——`verification-gates.md` Live 行的 390 出处 |
| `task-6b-live-default.png` / `task-6b-live-pressed.png` | LIVE 页停止态 / 按住 LOOP 4 | **未目检**（无读图能力；版式由四组色相 + 实色像素探针代替） |
| `task-6b-live-fm1-orig.txt` | 写前捕获（四轨 STEPDUMP + TRACKDUMP/TRACKMIX/GET/LIVE） | ⑥ 原始 MIDI 录音与收口还原的基线 |
| `task-6b-nav.log` / `task-6b-nav-transcript.log` | `nav.sh` 第 2 轮 | 485 PASS / 0 FAIL，13 页轮转 / 8 组像素 / 8×7 有序对 |
| `task-6b-matrix.log` | `screenshot_matrix.py /dev/ttyACM0` | 26/27 条目解码（`device-no-link` 硬件前提 SKIP）、139 锚点、LIVEHASH 全条目不变、起点还原 |
| `matrix-live/live-default.png`、`matrix-live/live-playing.png` | 矩阵的 LIVE 两态 | 同上（未目检） |
| `sheet-all.png` | 矩阵联系表 | 未目检 |

`SHA256SUMS` 覆盖本目录全部文件。
