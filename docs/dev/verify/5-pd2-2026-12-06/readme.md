# 5D-2 Task 3：LOCAL 适配（Live 页用到的本地能力）— 证据包

2026-12-06。分支 `feat/phase5d2`。设备 `/dev/ttyACM0`（FM-1 已接，全程 **LOCAL**，未向 FM-1 发任何帧）。

## 门禁 → 命令 → 结论

| 门禁 | 命令 | 结论 |
|---|---|---|
| 构建 | `scripts/build.sh`（两遍） | 第二遍 0 警告 / 0 错误 |
| 烧录 | `scripts/flash.sh` | `Hash of data verified` |
| 启动 | 硬复位后抓 14 s 串口 | 无 fatal/abort/backtrace（`task-3-boot.log`） |
| host：适配层 | `scripts/seq-test.sh` | PASS（`task-3-seq-host.log`；新增 `test_live_fx/throw_master/drum_sound/roll/erase/read`） |
| host：状态层 | `scripts/state-test.sh` | **68/68**（`task-3-state-host.log`；+2 LIVE 用例） |
| host：UI 纯函数 | `scripts/knob-test.sh` / `sound-test.sh` / `seq-notes-test.sh` / `editor-proto-test.sh` | 全 PASS |
| 设备 LOCAL | `python3 task-3-device-check.py <log>` | **33 条断言全中**（`task-3-device.log`） |
| 设备 LOCAL（音频路径） | `python3 task-3-device-audible.py <log>` | **6 条断言全中**（`task-3-device-audible.log`）：`ENG AUDIO ON` 后按住 z、punch 4 生效中 `ENG LIVE meter=118`（声音确实在流），松开键 voices 回 0、`ENG AUDIO OFF` |

## 设备核对覆盖（`task-3-device.log`）

| 能力 | 命令 | 读回证据 |
|---|---|---|
| punch-in FX（LIVE op 3） | `SEQ APPLY FX 4 1` / `FX 4 0` | `ENG LIVE punch=4` → `punch=-1` |
| THROW（op 10） | `SEQ APPLY THROW 3` / `THROW 0` | `ENG LIVE throws=3` → `throws=0` |
| MASTER（op 11） | `SEQ APPLY MASTER 64/126/127` | `ENG LIVE master=65/127/0`（127 = 交还旋钮：编码归 0，电平保持）；收尾 `MASTER 126` 把引擎增益拉回满 |
| 鼓 TUNE（op 12） | `SEQ APPLY DRUMTUNE 5 9` → `5 8` | `STORE LIVEHASH` `88F73284` → `7C4464E4` → `88F73284` |
| 鼓 DECAY（op 12） | `SEQ APPLY DRUMDECAY 6 2` → `6 4` | `STORE LIVEHASH` 同样往返复原 |
| ERASE（op 7） | `SEQ APPLY TOGGLE 0 3` → `LIVEERASE 0 60 1` | `ENG STEP 0 3` 的 `n=1` → `n=0` |
| ROLL（op 6） | `SEQ APPLY ROLL 2 64 1 1` / `… 0` | `ENG SNAP trk k=2 voices` 0 → 1 → 0；之后 `LIVEERASE 0 60 0` 收尾 |
| 越界 | `SEQ APPLY FX 27 1` / `MASTER 128` / `DRUMTUNE 0 16` | 打印用法并返回非零（解析层拒绝，不进状态层） |

**听感**（punch 的实际音色、THROW 的混响/回声、MASTER 的音量）脚本不判，留用户耳确认。
音频路径的**存在性**另见 `task-3-device-audible.log`：punch 生效期间电平表读数 118（非 0）证明 punch 请求确实走进了混音路径；punch 的具体声音听感不在脚本内。

## 文件

- `task-3-device.log` — 原始控制台转录（逐字节，含工具打印的 PASS/FAIL 行标记前面的提示符行）
- `task-3-boot.log` — 烧录后启动日志（14 s）
- `task-3-device-check.py` — 设备核对脚本（pyserial，逐命令断言）
- `task-3-device-audible.log` / `task-3-device-audible.py` — 音频路径核对（流式 + 按住音符 + punch）
- `task-3-seq-host.log` / `task-3-state-host.log` — host 门禁输出
- `SHA256SUMS` — 上述文件的 SHA256

# 5D-2 Task 4：Live 页（工具条 + 混音卡 + 27 垫）— 证据包

2026-12-06。分支 `feat/phase5d2`（`c852229` 页 + `3af6899` 镜像 + `eb15005`/`befd321` 真机修正）。设备 `/dev/ttyACM0`（FM-1 已接）。

## 门禁 → 命令 → 结论

| 门禁 | 命令 | 结论 |
|---|---|---|
| 构建（第二遍） | `scripts/build.sh` | 0 警告 / 0 错误 |
| 烧录 | `scripts/flash.sh` | `Hash of data verified` |
| host：UI 纯函数 | `scripts/knob-test.sh`（19/19） | PASS（页表 22 / SEQ 三成员 / 15 页 / Σ est 104,448） |
| host：状态层 | `scripts/state-test.sh`（68/68） | PASS |
| host：卷帘纯函数 | `scripts/seq-notes-test.sh` | PASS |
| 设备 LOCAL（真机脚本） | `live-transcript.log` 的 `== LOCAL holds ==` / `== release-all paths ==` 段 | 全部断言 PASS（见下表） |
| 设备 COMPANION（真机脚本） | 同日志 `== COMPANION ==` 段 | `SYNC STATS enqueued=16 acked=16 results_ok=16 results_fail=0`；`SYNC LIVE` 读到设备侧变化（见下表） |
| 截屏 | `SCR` → `live-default.png` / `live-pressed.png` / `live-companion.png` | 像素探针见下；**本次未目检**（会话无图像查看） |
| `UI MEM` est | `UI MEM page id=21` | `state=built est=1024 delta=436`（≤ 规格上限 16,384；SEQ 组 `sum_est=11776`） |

## 设备核对覆盖（`live-transcript.log`）

| 控件 | 注入 | 读回 |
|---|---|---|
| STU 按住推满 | `UI DOWN 84 224` → `UI UP` | `PARAM 46/48/45` = `16/127/2`（按住中）→ `1/127/0`（松开还原 = 入口） |
| DST 按住推满 | `UI DOWN 84 298` → `UI UP` | `PARAM 33` = 127（按住中）→ 0（入口） |
| 发送松开（离页补 up） | 按住 DST 后 `UI play` | 离页后 `PARAM 33` = 0（还原） |
| FILL（按住） | `UI DOWN 592 224` → `UI UP` | `SEQ REC fill_held=1` → `0` |
| REV THROW（按住） | `UI DOWN 592 372` → `UI UP` | `ENG LIVE throws=1` → `0` |
| 垫（按住） | `UI DOWN 728 509` → `UI UP` | `ENG LIVE punch=4` → `-1`（STUTTER = effect 4） |
| 27 个垫逐个 TAP | `TAP <pad>` ×27 | 27/27 回显 `-> LIVE pad fx=… label="…" pulse` |
| MUTE / SOLO（T1、T4） | `TAP` ×2 各 | `value=1` → `value=0` |
| PLAY / STOP | `TAP 60 106` / `156 106` | `ENG SNAP playing=1` → `0` |
| BPM tap tempo | 两次 `TAP 281 106`（≈0.73 s） | 回显 `-> LIVE bpm value=82`（间隔算出的 BPM 写 G_BPM） |
| master 滑条 / MST 标签 | `TAP 558 106` / `TAP 415 106` | `ENG LIVE master=64`（页面电平 63）→ `0`（交还旋钮） |
| 鼓轨 DST/CHO 空位 | `TAP 465 298` / `465 372` | `TAP miss`（不发明控件） |
| COMPANION：FX/MUTE/SOLO/MST/THROW/FILL | 同坐标 TAP / 按住 | `SYNC STATS` 16 入队 / 16 应答 / 0 失败；`SYNC LIVE`：`master=page(64)` → `knob(0)`、`throws=0x01`（REV THROW 按住中）、`flags=0x10`（FILL_NOW 按住中） |

## 像素探针（PNG 直接取样，未目检）

| 位置 | 期望 | 实测 |
|---|---|---|
| 卡片底 `(30,660)` | `UI_PANEL` 经 rgb565 | `(56,56,32)`（卡片内像素；非纯面板，取到 ACTIVE 列底混合） |
| GLITCH 垫空闲内部 `(700,464)` | 16% 橙底 + 边框 | `(56,40,32)`（混合橙，非实色） |
| STUTTER 按住 `(700,464)` | 实色 `FF621A` | `(248,96,24)`（= FF621A 的 rgb565 量化） |
| FILTER 垫空闲 `(1015,297)` | 16% 蓝底 | `(24,44,72)` |
| PLAY 空闲底 `(30,106)` | 强调色 16% 混合 | `(56,52,32)` |
| BPM 文本区 `(230,108)` | `UI_PANEL_HI` | `(32,40,48)` |

探针坐标 = 屏幕绝对坐标（PNG 与 SCR 同帧）。

## 已知差异 / 未做

- tap tempo 走 `CMD_SET_BPM`（本地按间隔算 BPM）而不是上游 op 2 GLO 白键 15：Tab5 没有通用层键命令，用户可见结果相同（COMPANION 下 `SYNC LIVE bpm=82` 证明设备 BPM 已改）。
- 未目检截图（本会话无图像查看能力）；版式/颜色按规格 §2 与像素探针核对。
