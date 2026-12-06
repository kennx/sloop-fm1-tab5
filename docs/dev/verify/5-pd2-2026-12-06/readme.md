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
