# 本机设备档案（device-notes）

> 记录本机实际连接的开发设备与批次差异。新设备接入或发现批次差异时更新本文。
> 建档日期：2026-11-19

## 1. M5Stack Tab5（主机）— ✅ 已连接

| 项 | 值 | 备注 |
|---|---|---|
| USB 连接 | USB-C → `/dev/ttyACM0`（`303a:1001` Espressif USB JTAG/serial debug unit） | 用户在 dialout 组，可直接读写/烧录 |
| 主控修订版 | **ESP32-P4 rev v1.3（早期样片，非量产 v3.x）** | esptool 报告；启动日志 `efuse_init: Chip rev: v1.3` |
| 屏幕 TDDI | **ST7121 批次**（2026-04-28 起料号由 ST7123 变更为 ST7121；本机为该批次，用户确认） | 见下「v1.3 样片的配置影响」与「ST7121 批次的软件影响」 |
| Flash / PSRAM | 16MB 外挂 / 32MB（启动日志确认 32768K pool） | |

### v1.3 样片的配置影响（已固化在 `firmware/sdkconfig.defaults`）

IDF 默认面向量产 v3.1+，且 P4 的 `<3.0` 与 `>=3.0` 支持**互斥**，必须：

```
CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y   # 总开关（先开这个，REV_MIN_1xx 才可见）
CONFIG_ESP32P4_REV_MIN_100=y           # 最低修订 v1.0，覆盖本机 v1.3
```

未配置时症状：esptool `bootloader.bin requires chip revision in range v3.1 - v3.99 (this chip is revision v1.3)`。

⚠️ 以该配置构建的产物**仅适用于 rev 1.0–1.99 样片**（IDF 中两条支持线互斥）；在量产 v3.x Tab5 上运行需改回默认（`ESP32P4_REV_MIN_301`）另建配置。

### ST7121 批次的软件影响

BSP 1.3.3 的 `bsp_get_board_version()`（`src/bsp_display.c`）运行时读 TDDI 固件版本自动分流：fw 1 → ST7121（`disp_init_data_st7121.h`），fw 3 → ST7123，否则 ILI9881C+GT911。批次分流本身**无需任何配置**，bring-up 后从日志 `Discovered board version 3 (LCD ST7121...)` 可确认探测结果。

⚠️ 例外：应用侧若绕过 `bsp_display_start()` 改用 `bsp_display_new_with_handles()` 组装（为保留 panel 句柄供 SCR 取帧，见 `firmware/main/display.c`），DSI lane 速率须自行固定 **965Mbps**——BSP 对 ST7121 批次的降速适配（`BSP_LCD_ST712X_MIPI_DSI_LANE_BITRATE_MBPS`）发生在其内部「先探测后建总线」流程里，而 `bsp_get_board_version()` 是 BSP 静态接口，应用无法先探测再传参。该固定值仅适用于 ST7121 批次本机。

## 2. M5Stack Tab5 Keyboard（A164）— ✅ 已连接（固件自检通过）

- 经 Tab5 **Ext.Port1** 以 I2C 连接（SDA=G0 / SCL=G1，地址 **0x6D**，INT=G50），**不是 USB 设备**——PC 侧 `lsusb` 无法枚举，连接与否只能物理确认排线。
- 2026-11-19 bring-up 验证（git 8f8e01b）：启动自检 `keyboard: OK (0x6D)`；键盘内部固件 **FW 0x01**（寄存器 0xFE 读回，与 Internal-FW V1.0 预期一致）；console `KB` 可查 probe/事件计数，INT 空闲电平正确（证据 `docs/dev/verify/1-bringup-2026-11-19/console-transcript.txt`）。
- ⏳ 人测待办（DI-4）：70 键全矩阵逐键 + Shift/Ctrl/Alt/Sym 组合核对。

## 3. M-VAVE FM-1（刷 SLOOP）— ✅ 已连接（USB-A，USB-MIDI host）

FM-1 插在 **Tab5 的 USB-A 口**上（Tab5 做 USB host，ADR-002 `docs/design/013-usb-midi-host.md`），**不接开发机**——PC 侧 `lsusb` 看不到它，接入与否只能经 Tab5 console 的 `FM1 STATUS` 确认。下表数值除注明外均于 2026-11-26 在本机经 `FM1 STATUS` / `FM1 INFO` 与启动日志（TAG `usb_fm1`）读出。

| 项 | 值 | 备注 |
|---|---|---|
| SLOOP 版本 | `FELUCCA SLOOP 2.8.5` | `FM1 INFO` 的 `version=`；与 vendored 上游基线 2.8.5 同一小版本（AGENTS.md §2） |
| 编辑器协议版本 | 12 | `FM1 INFO` 的 `proto=12`；与 vendored `web/EDITOR_PROTOCOL.md` v12 一致 |
| 设备参数（INFO） | NENGINES 12 / P_COUNT 71 / G_COUNT 50 / NSTEP 64 / P_E0 63 / NTRK 4 | 引擎 `ANALOG\|DIGITAL\|PHASE\|LOFI\|SAMPLE\|VOICE\|TRIO\|WHEEL\|GRAIN\|FM6\|PHYS\|NOISE` |
| USB 身份 | VID `0x1209` / PID `0x0001`，iProduct `Felucca`，`bDeviceClass=0x00`（按接口分类的组合设备） | 电脑侧枚举出的 MIDI 端口名 "Felucca" |
| 接口 0 | Audio Control（class `0x01` / subclass `0x01`），alt 0，0 端点 | UAC；**5A 不 claim**（音频采集属 5E） |
| 接口 1 | **MIDI Streaming**（class `0x01` / subclass `0x03`），alt 0，2 端点 | Tab5 claim 的接口（`FM1 STATUS` 的 `midi_if=1`） |
| 接口 2 | Audio Streaming（class `0x01` / subclass `0x02`），alt 0（0 端点）/ alt 1（1 端点）两个 alt setting | UAC；5A 不 claim |
| Bulk 端点（接口 1） | IN `0x81` / OUT `0x01`（mps 各 64） | IN 缓冲 `mps×4=256` 字节 |
| 接入方式 | 用户把 FM-1 插到 Tab5 的 **USB-A 口**（5A Task 1 开工时已插好） | **线材类型未记录**（型号/转接形式均未登记，下次上手时补） |
| Tab5 固件 | 事务层 `1180138` + 修复至 `3f9b09b` | 本机烧录的 bin 构建于 2026-11-26 09:19:03，`App version` 自报 `24c5d22-dirty`——修复 `f1b3eab` 提交前 53s 从同一工作区构建（Task 5 报告记为「修复后的二进制」）；版本串本身证明不了这一点 |

**已验证**（2026-11-26，真机）：

- 枚举与 claim：USB host 启动后约 0.4s `新设备 VID=0x1209 PID=0x0001` → `MIDI Streaming 接口 1 就绪`；稳态 `FM1 STATUS link=ready … midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12`。USB-C 控制台（`/dev/ttyACM0`）与 USB-A host 同时工作，互不影响。
- 事务层（`python3 scripts/fm1-smoke.py PORT` 的步骤 1–4，transcript `firmware/build/verify/fm1-smoke-20261126-094147.log`，不入库）：`FM1 INFO` 版本协商、`WATCH 3` 自动协商、`FM1 PING` ×10 全部成功（`ms=1`）、`FM1 GET 0 1` / `SET` 往返（选中轨 ATK 50 → 51 读回 51 → 还原 50 读回 50）。
- 探针期间偶遇一次断开/重连（Bulk IN 出错 → 清理 → 约 2.5s 后重新枚举，内部堆无泄漏；ADR-002「实测登记」）——不是受控操作。

**未做**（需操作员；`fm1-smoke.py` 的步骤 5–7）：在 FM-1 上拧旋钮后的 CHANGED 推送与静置 10s 后的保活；受控拔线（`link=none`、`FM1 INFO ERR no_link`）与重插恢复；拔线后开机的 `no_link` 错误路径与拔线瞬间连发 `FM1 PING`；插普通 USB 设备（U 盘/鼠标）。UAC 音频接口未 claim、音频采集未做（5E）。

## 4. 历史记录

| 日期 | 事件 |
|---|---|
| 2026-11-19 | 首次烧录 `sloop_fm1_tab5.bin`（骨架，git 3394356）成功；启动日志正常（v1.3/16MB/32MB PSRAM 确认） |
| 2026-11-19 | 显示点亮（git 211bee5）：ST7121 探测正常，横屏 1280×720 测试图绘制成功 |
| 2026-11-19 | 阶段 1 bring-up 机器侧收口（git 0f6fbf5）：分区表直读核对、键盘 0x6D+FW 0x01、ES8388 44.1kHz 出声自检、SCR 截屏+像素抽检闭环全绿；人测项（DI-4 键矩阵/触摸校准/听音）待办 |
| 2026-11-19 | 阶段 1 听音人测无声 → 定位 es8388 输出音量初始化缺口（见 §5）→ 修复（4278509）→ 人测出声 |
| 2026-11-20 | 阶段 2 引擎上机：设备/host 182/182 同源 golden 哈希全等；PERF 静默均值 9.44%/最大 11.73%、xrun=0；CC0 资产 283KB/8 集；ENG SELFTEST/TRACK/TRIG/PERF/INFO/SMOKE 命令就位（feat/sloop-core） |
| 2026-11-20 | 阶段 3 Task 2（DI-8）：音频流可停启（`ENG AUDIO ON/OFF`），开机即启流；SELFTEST/AUD TONE/离线 PERF 需先停流（见 §6） |
| 2026-11-21 | 阶段 3 收口（`feat/mvp-ui` → dev）：全门禁复跑（构建/烧录/启动/host-test/state-test/三条注入脚本）+ 30min soak；SCR 传输在连续串口开合会话后出现一次降速停滞（DI-5 复发，经 esptool 硬复位恢复，见 §8；复位走 esptool 的 bootloader/USB-JTAG 复位序列，不是裸 RTS 翻转——实测无效，见 §8.1） |

## 5. ES8388 无声排障取证（2026-11-19，阶段 1 听音人测）

- 现象：默认态 `AUD TONE` 全链路 rc=0 但扬声器无声（人测）。
- 取证链（排障命令 `AUD REG/PA/L2/MAX`，fix 4278509 引入）：
  - PI4IO 扩展器 0x43：SPK_EN（E1.P1）输出锁存=1，功放已使能；
  - ES8388 寄存器默认态：CHIPPOWER/DACPOWER 正常、DACCONTROL3 未静音，但 **DACCONTROL26/27（LOUT2/ROUT2）=0x00**（esp_codec_dev es8388 初始化显式写 0，-33.5dB 近静音），DAC 数字音量 0x16（=set_out_vol(70)→-11dB）；
  - 实验：仅 L2/R2→0x1E 仍无声；DAC 0dB + 四路输出（0x2E..0x31）→0x21 **出声**。
- 结论：板级功放输入路径需要显式初始化输出音量；开机态固化为四路 0x21（`audio_tone_init` 板级修正）。
- 未决：决定性寄存器（L1 还是 L2、0x21 是否必要）未二分（DI-6；2026-11-23 按官方原理图确定功放取自 LOUT1、LOUT2/ROUT2 未连接，条目关闭，余项见 DI-39 与 `docs/tab5-hardware.md` §3.2）；耳机通路未单独人测。
- 附录：`esp_codec_dev_read_reg` 对 es8388 不透传（恒失败），读寄存器须走裸 I2C（BSP 总线句柄 + 0x10 从地址）。

## 6. 音频流所有权与启停（DI-8，2026-11-20 解决）

- 开机序列末尾（`main.c`，`sloop_core_init` 成功后）直接 `sloop_hal_audio_start(sloop_core_render)` 启流；失败只记 ERROR 不阻断（`ENG AUDIO ON` 可重试）。
- `ENG AUDIO OFF` → `sloop_hal_audio_stop()`：置停止请求，任务在写块收尾后跳出循环、自挂起，stop 再 `vTaskDelete` 并置句柄 NULL；**codec 保持打开**（`AUD TONE` 立即可用）。不可直接删阻塞在 codec 写里的任务——会丢失 I2S 驱动锁（实测 AUD TONE 报 `channel is not enabled`）。无参数打印 `streaming=`/`xrun=`；无任务时 stop 幂等返回 ESP_OK。
- 流式期间 `ENG SELFTEST` 拒绝行带 `hint=ENG AUDIO OFF`（拒绝语义不变）；停流后 `ENG SELFTEST`（含单例）、`AUD TONE`、离线 `ENG PERF` 恢复正常。
- 流式期间 `ENG SMOKE` 同样被拒（`ENG SMOKE FAIL busy: audio streaming`，无 OFF 提示）；`ENG PERF` 在流式时只打印 xrun/栈余量分支，离线 100 块基线也需 `ENG AUDIO OFF` 后才可测。
- 停流不复位引擎运行期编辑（`sloop_core` 无「恢复 init 快照」入口）：普通 `ENG AUDIO OFF` 后 `ENG SNAP`/注音仍看到停流前的状态；而 `ENG SELFTEST` 自身在开始时 `selftest_restore()` 到初始快照、结束时再恢复一次，故自检会抹掉运行期编辑（自检语义，非 stop 副作用）。
- `xrun` 为累计计数，停/启不清零。
- 脚本化自检：`scripts/device-selftest.py` 自动 `ENG AUDIO OFF` → 跑 SELFTEST → 恢复 `ENG AUDIO ON`（见 AGENTS §5.1/§5.5）。

## 7. 触摸幽灵按压（2026-11-20，阶段 3 Task 5 采集现场发现）

- 现象：空闲采集期间触摸面板间歇上报「幽灵按压」，日志形如 `sloop_display: touch (690,22)`（落在页签条），
  后果是页面被意外切换、STEP 网格格被意外翻转（`ENG STEP` 可复现到非预期格变 n=1）。同期 Tab5 Keyboard
  也出现 `INT=1`、`pending=32`（队列灌满）的异常读数，两者是否有共同电源/接地原因未查。
- 影响：任何「注入 + 截屏」类证据采集（Task 7 的 `TAP` 注入、后续 soak）都可能被幽灵输入污染，**断言必须复核
  终态**（例如 Task 5 用 48 步全量 dump 复核只有预期格在响）。
- 规避（仅验证时）：scratch 构型用 `lv_indev_enable(touch_indev,false)` 关掉触摸 indev 再采集（Task 5 已用，开关已撤除）。
  真值排查方向：读触摸控制器原始坐标/INT 波形（`bsp_touch_new` 句柄 + 裸 I2C），以及检查排线/接地。
- 状态：未定性为固件缺陷（触摸驱动 Task 1 已验证四角坐标）；Task 7 触摸注入 + 人测时一并复核。

## 8. SCR 帧传输降速/停滞（DI-5 复发观测，2026-11-21 阶段 3 收口）

- 现象：Task 8 门禁采集时，在连续多次「串口开→关」的会话（`ENG MEM` 采样 → `device-selftest.py` → `inject/transport.sh`）之后，transport 脚本的首张截屏在 **208800/1843200** 字节处超时；随后直接读串口可见设备**仍在发帧**，速率约 **8.4KB/s**（5s 连续读 41,941B；正常会话约 1MB/s，全帧 ~2s），无 `ESP-ROM` 重启痕迹、无 panic/WDT；console 任务被 SCR 写循环占住（新命令无响应）。
- 处置（当次）：手工 esptool 硬复位（`--after hard_reset`；实际经 esptool 的 bootloader 接入 + USB-JTAG 复位序列，不是裸 RTS 引脚翻转——纯 pyserial 翻转 RTS/DTR 实测无效，见 §8.1）后同一脚本 48.8s 跑完（含 3 张 1.8MB 截屏，像素抽检全过），随后 step_edit/tracks 连续通过。与 DI-5「USB 状态相关、硬复位自愈」一致。（2026-11-21 起该复位已自动化，见 §8.1）
- 证据：`docs/dev/verify/3-mvp-2026-11-21/task-8-transport-scr-stall-fail.log`（原始串口回显；同目录 `task-8-transport-run.txt` 是复位后复跑通过的 stdout 断言摘要，不是失败证据）；速率测量命令见 Task 8 报告。
- 未定性（截至 2026-11-21 阶段 3 收口）：降速根因（疑似 USB-Serial-JTAG TX 侧或主机 IN 调度退化）。当时为避免掩盖固件问题未加自动重试、DI-5 保持在册——**该状态已由 §8.1 取代**（脚本级自动复位重试落地，DI-5 删除）。

### 8.1 处置：脚本级复位重试（2026-11-21 阶段 4 P4-0 Task 3）

- 复发升级：P4-0 Task 2 取证后又连续 3 次命中（全量 SELFTEST 后首张截屏 1.66–1.68MB/1.84MB 超时），且本任务实施时设备正处于停滞态（首次探测在 1,687,552/1,843,200 字节超时）——升级条件「无人值守批量截屏纳入常规流程」已触发。
- 落地：`scripts/screenshot.py --retry N`（默认 3；`0` = 旧行为）。传输层失败（帧头/帧数据/尾标记超时、短帧、坏尾、长度与分辨率不符＝响应头损坏、读 OSError）→
  `esptool --chip esp32p4 -p PORT -b 460800 --after hard_reset flash_id`（只读，不写 flash）→ 轮询 console 提示符
  `sloop>`（实测启动 ~4.1–4.6s）→ 重开串口重试；耗尽后非零退出：已收字节写 `<out>-fail.bin`，一字节未收写
  `<out>-fail.txt`（记录错误与尝试次数），随后 best-effort 复位一次（失败只打印）让批量继续。
  固件明确报错（`SCR ERR`、未知像素格式、响应头数值非法）与端口打开失败**不重试**（快速失败语义不变，避免掩盖固件问题）。
  `--timeout` 默认 30s（实测单帧 16.4–17.8s，原 20s 余量仅约 12%）。
  `scripts/inject/inject.py` 复用同一 `read_frame`/复位路径：截屏失败 → 复位 → 重开串口 → 场景从头重跑
  （复位清空页面/走带状态，只有重跑才能让断言与截图同源）；耗尽时同样落 `-fail.bin` 并做一次 best-effort 复位。
- 复位手段实测结论：**纯 pyserial 翻转 RTS/DTR 不能复位 USB-Serial/JTAG**（esptool 的
  `HardReset`/`USBJTAGSerialReset` 序列逐字节复刻后仍无启动日志；健康态与停滞态各试一次）。
  必须让 esptool 走 bootloader 接入（默认 `--before default_reset` 即 USB-JTAG 复位序列）再 `--after hard_reset`。
  esptool 定位顺序：`$SLOOP_ESPTOOL` > PATH（`esptool`/`esptool.py`）> `$IDF_PYTHON_ENV_PATH` > `~/.espressif/python_env/idf5.5*` > 其他 `~/.espressif/python_env/*/bin/esptool`（避免硬编码单一 IDF 版本）。
- 验证：离线 `--selftest` 覆盖「首轮短帧→复位→次轮成功」与「重试耗尽→失败证据」；真机 20 连拍全过（见
  `docs/dev/verify/4-p0-2026-11-21/task-3-scr-batch20.log`）；两次强制中断（直连 harness + inject）均由复位重试恢复。
- 残余：**降速根因仍未定位**（USB-Serial-JTAG TX 或主机 IN 调度退化的嫌疑不变）。DI-5 已删除（无人值守
  可靠性问题由自动重试解决）；若后续出现「重试后仍失败」「停滞波及非截屏串口命令」或「需要固件侧修 USB-JTAG
  TX」，按新问题重新登记，并以 `-fail.bin`/`-fail.txt` 与当时的 `dmesg`/USB 拓扑为起点取证。

## 9. P4 的 LP SRAM 是内部堆的低优先级兜底——实时任务的栈不能靠 `xTaskCreate`（2026-11-24，P4-E 收口 DI-40 定位）

- **现象**：全量 `ENG SELFTEST`（182 例）之后 `ENG AUDIO ON`，console 被饿死 5–400s；`ENG PERF`
  显示 `xrun == render_blocks`、`render_mean_us ≈ 13,000`（预算 5,804）、`duty_mean ≈ 220%`，
  `task_wdt` 每 5s 报一次 IDLE；停流再启流不恢复，硬复位才好。单例自检不触发。
- **判别手法**（下次遇到「某个任务莫名慢」可直接复用）：
  1. 同一份工作换到别的任务里量：自检后立刻在 console 里跑离线 `ENG PERF` ⇒ `us_mean=537`（正常），
     说明不是引擎/DSP 状态，是**任务上下文**。
  2. 读 `task_wdt` 的寄存器转储：坏态下音频任务的 `SP` 全在 `0x5010_9xxx`，console 的在 `0x4ff3_xxxx`。
     对照 `firmware/build/sloop_fm1_tab5.map`：`lp_ram_seg 0x50108018 len 0x7fe8` 是 **LP SRAM**，
     `0x4ff0_0000…` 才是 L2MEM。
  3. `MEPC`/`RA` 用 `riscv32-esp-elf-addr2line -e build/sloop_fm1_tab5.elf -f -C -i <addr>…` 符号化
     （工具链在 `~/.espressif/tools/riscv32-esp-elf/*/riscv32-esp-elf/bin/`；须带 `-e`）。坏态的 PC 全在
     `fx_buses`/`track_render`/`mix_units` 的 DSP 热循环 ⇒ 是真在算，只是慢了 ~24 倍。
- **机制**：IDF `components/heap/port/esp32p4/memory_layout.c` 把 32KB LP SRAM 注册为
  `SOC_MEMORY_TYPE_RTCRAM`，它的**低优先级匹配**含 `MALLOC_CAP_INTERNAL`。按分配器的匹配顺序，
  `xTaskCreate` 的栈落到 LP SRAM 只会是 L2MEM 各堆都拿不出连续整块——全量自检的堆泄漏（DI-26，
  P4-E 开机 68.9KB → 28.7KB；（DI-26 已于 2026-11-24 P4-F Task 2 修复：host 替身 `cpu1_host` 的懒初始化落在自检快照窗口内、每 job 回滚重建 mutex/cond，现改为快照前预初始化；`scripts/selftest-heap.py` 守住））之后正是如此。该落点下渲染慢 ~24 倍（推断是 HP 核访问 LP SRAM 不经
  L1 cache，未单独验证；`-Og` 下 DSP 的局部变量全在栈上）。`internal_free` 还有 28KB 也会发生：
  **看 largest free block，不看 free**。P4-D 开机内部堆多 ~20KB，所以当时没暴露。
- **处置**：音频任务栈在首次启流时 `heap_caps_malloc(…, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)`
  （LP SRAM 没有 DMA 能力）显式分配、复位前常驻，配 `xTaskCreateStatic`（ADR-007「音频任务栈必须整块在
  内部 L2MEM」）。启流日志 `stream started, half=256 frames stack=0x4ff2____` 即落点自证；
  `0x5010____` 就是又掉进去了。其它将来新建的实时/渲染任务同理，不要用裸 `xTaskCreate`。
- **别踩的坑**：把栈/TCB 直接放 `.bss` 会让开机 `internal_min` 恒减 ~4.4KB（实测 65,888 → 61,440，
  正压 soak 的 60KB 门限）；静态 TCB 复用前必须等 IDLE 回收已删任务（`stop()` 里等任务数减一）。
- 取证 transcript：`firmware/build/verify/probe-r{1-full,2-idle,3-diag,4-fix,5-final}-*.log`、
  `probe-di42-before-*.log`（原件 gitignored，不入库）；证据包 `docs/dev/verify/4-pe-2026-11-23/` 收录其中
  `fix-probe-r1-full-*.log`（复现）、`fix-probe-r5-final-*.log`（修复后同一流程）与 `fix-probe-di42-before-*.log`。

## 10. INA226 电源监测：分流电阻查证与读数（2026-11-25，P4-F 阶段 4 Task 9）

`ENG POWER`（`firmware/main/power_sensor.c`）读 INA226 与芯片温度。**结论：分流电阻查到了**——
R39 = **0.005Ω（丝印值 `R005`，1%）**，电流 = 分流电压 / 5mΩ（`cur_ma = shunt_uv / 5`），不是臆造的校准值。

- **来源（一手）**：官方原理图 <https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1132/Tab5_Schematics_PDF.pdf>
  （`docs/tab5-hardware.md` §7 的链接；Altium 导出 5 页，CreationDate 2025-06-09；本次下载的 SHA256
  `13cf3fd9954d39aa198e57b1bb94ec56af7d49107c80a245acc5bd90ac8ea329`；PDF 副本只在 gitignored 的
  `firmware/build/verify/p4f-task9-Tab5_Schematics_PDF.pdf`，不入库）第 5 页 U31。
- **查证手法**（文本层的词序不构成连线证据，故两步都做）：
  1. `pdftotext -layout`：全图唯一的 `R005` 就是 `R39 R005/1%`，位于 `INA226`（U31）左下、网络标签
     `SYS_BAT_PRE` 与 `SYS_BAT_2S` 之间。
  2. `pdftocairo -svg` 取矢量连线（`docs/dev/verify/4-pf-2026-11-24/task-9-schematic-ina226.png` 是同一区域的位图）：
     U31 右侧引脚热点 x=157.6，y=434.1 = pin 8 VBUS、441.3 = pin 10 IN+、448.5 = pin 9 IN−；R39 两个热点
     (172.0, 419.7) 与 (186.5, 419.7)。导线 `(157.6,434.1)→(164.8,434.1)→(164.8,419.7)→(172.0,419.7)→(172.0,441.3)→(157.6,441.3)`
     把 **VBUS、IN+、R39 pin1、`SYS_BAT_PRE`** 连成同一网络；导线 `(157.6,448.5)→(164.8,448.5)→(164.8,455.7)→(186.5,455.7)→(186.5,419.7)→(200.9,419.7)`
     把 **IN−、R39 pin2、`SYS_BAT_2S`** 连成同一网络；C146 1µF/16V 跨接 (172.0, 441.3)–(172.0, 455.7)。
  3. 地址脚：pin 1 A1 → GND、pin 2 A0 → `SOC_3.3V` ⇒ 7 位地址 **0x41**（与 §4 的地址表一致）。
- **INA226 要点**（数据手册 = `docs/tab5-hardware.md` §7 的 INA226.pdf，ZHCS078A）：
  - **寄存器指针不自动递增**（7.5.5.3）：想读下一个寄存器必须重新写指针。首版一笔 4 字节读 `0xFE/0xFF`
    得到 `5449 FFFF`（厂商 ID 对、芯片 ID 错），就是这个坑；现在逐寄存器各一笔 2 字节读。
  - 总线电压寄存器 0x02 LSB = **1.25mV**（全 16 位都是数据）；分流电压寄存器 0x01 是 **int16，LSB = 2.5µV**。
  - 复位配置 0x4127 = 分流 + 总线**连续**转换；校准寄存器复位为 0 ⇒ 电流寄存器 0x04 恒读 0——所以固件
    **不读 0x04、不写任何 INA226 寄存器**（校准留在复位值），电流由分流电压换算。
- **⚠️ 实测点不在 USB 输入上**：VBUS 引脚接的是 `SYS_BAT_PRE`（电池侧节点），不是 USB-C 的 VBUS。
  按原理图，被测通路是 `J120 pin1 → Q50（P-MOS）→ SYS_BAT_PRE → R39 → SYS_BAT_2S`（J120/Q50 的职能为按图推断），
  即**电池充放电电流**；USB-C 供电时系统电流不经过 R39。2026-11-25 本机读数（主机 USB-C 供电，固件 8788d30）：
  `ENG POWER vbus_mv=918 shunt_uv=-5 cur_ma=-1 temp_c=27.1 ina=ok`（三次 918/916/915mV，27.1℃；INA226 应答正常）。
  `SYS_BAT_PRE ≈ 0.92V`、分流 ≈0 ⇒ 与「**未装电池**」一致（2S 电池不会低于 6V；物理上未开壳确认）。
  - 因此 brief 里「USB 供电 vbus ≈ 4,750–5,100mV」的预期**不成立**：USB 输入功耗**不能由这颗 INA226 观测**，
    soak 的 `vbus_mv`/`cur_ma` 列在 USB 供电下基本是平的（仅记录，本来就不设门禁）。
  - 装上 NP-F550（2S）后：`vbus_mv` ≈ 电池经 Q50 后的电压，`cur_ma` 的正方向是 PRE → 2S（电池放电为正、
    充电为负——**按图推断，未实测**，装电池后应先核对符号）。
- **芯片温度**：IDF `temperature_sensor`，量程 −10..80℃（`soc/esp32p4/temperature_sensor_periph.c` 的档位表里
  误差最小 1℃ 的一档）。轻载（duty ≈9–13%）读 27–28℃（探针 27.1℃、300s soak 六次采样均 28.1℃），低于 brief 的 35–70℃ 量级——是室温 + 低负载的正常读数，
  不是故障；3h soak 的温度趋势才是有信息量的记录。
- **对音频无扰**：`ENG POWER` 只做三笔 400kHz I2C 读（BSP 板载总线的锁串行化，不另加锁、不持引擎锁），
  流式下两个 3s 窗口各连读 20 次，`ENG PERF` 的 `xrun 0 → 0`、`render_max_us` 不变
  （`docs/dev/verify/4-pf-2026-11-24/task-9-power-readings.log`、`task-9-power-summary.txt`；探针 `task-9-power-probe.py`）。

## 11. 设备当前状态（2026-11-25，P4-F Task 10b 会话之后；下次上设备前先读）

- **工作工程**：`LIVEHASH 16FC5CB6`，且 flash 的 autosave 副本就是它（`autosave_hash == LIVEHASH`、
  `autosave=1`；`docs/dev/verify/4-pf-2026-11-24/task-10b-device-end.log`）。它不是「干净」工程：
  轨 0 是 `slen=64 / mute=1 / level=1`（`sequence` 的自由录音把 LEN 拉到 64，其余是场景归一留下的）。
  同一会话的开机基线是 `D6962C61`，要回到它只能靠工程槽 A–D 里的存档。
- **工程槽 A–D / section A–D**：自 P4-C 起就是注入场景的测试状态（section 与工程槽共用同一组存储槽，
  `sequence`/`song`/`step_edit`/`store` 都拿槽 3 当诊断槽），**不要当作用户存档**。
- 之后起跑的 3h soak（`soak.py --duration 10800 --save-window 3600`，17:54:38）会先 `STORE PROJ SAVE 0 + LOAD 0`
  一次并把窗口内外的状态写回 autosave——soak 结束后的设备状态以 Task 10c 的读数为准。

## 12. P4 惰性 FPU 换主会推进「前一个持有者」的 `TCB->pxStack`——栈余量 < 148B 的任务会被误报栈溢出（2026-12-03，5B-3 DI-74 根因）

- **现象**：console 发 `AUD VOL 70` 后 ≤10s（`main` 下一次 10s 唤醒并切出时）必崩
  `***ERROR*** A stack overflow in task main has been detected` → `rst:0xc (SW_CPU_RESET)`；`sys` ③
  （`AUD VOL` 前缀 + `color-green` 帧）与 `store` ⑨（上一次 `AUD VOL`/参数编辑之后的下一次唤醒）同症。
  dev `4a0c4cc` 不复现。寄存器转储里 `SP 0x4ff1cd50` 是 **ISR 栈**（`xIsrStack`，panic 走 `vTaskSwitchContext`
  的 canary 检查），「Stack memory」是 ISR 栈回溯，与 `main` 栈无关；`main` 栈是堆块（`0x4ff263bc`…）。
- **判别手法**（下次「某任务莫名 stack overflow」可直接复用）：
  1. 用 `pxTaskGetStackStart(任务)` + 读 TCB（`xTaskGetCurrentTaskHandle()` 存下来的句柄）第 48 字节
     （`pxStack`）在可疑命令前后各 dump 一次：DI-74 里 `AUD VOL` 后 120ms 内 `main` 的 `pxStack` 从
     `0x4ff263bc` 变成 `0x4ff26440`（+0x84），其余字段不变——**改的不是栈，是 TCB**。
  2. 硬件 watchpoint（`esp_cpu_set_watchpoint`，地址须按 size 对齐）对这类写**不触发**：RISC-V trigger 的
     `tcontrol.MTE` 在中断入口被清零，ISR 里的 store 不检查（GPIO ISR 自测验证）；PMP 条目 0–9 已被 IDF
     锁成 DRAM RW，插不进 deny 规则。别指望 watchpoint 抓 ISR 写。
  3. 值的含义：`新 pxStack = 旧 pxStack + sizeof(RvFPUSaveArea)`（32 个 f 寄存器 + fcsr = 132B，
     `rvruntime-frames.h`），`4ff263bc + 0x84 = 4ff26440` 逐字节对上。
- **机制**：IDF 在调度器启动时 `rv_utils_disable_fpu()`，任务**第一条浮点指令**触发异常 →
  `portasm.S rtos_save_fpu_coproc` → `port.c pxPortUpdateCoprocOwner()` 原子换主并返回**前一个持有者** →
  `pxPortGetCoprocArea(前者, allocate=true, FPU)` 在前者**栈底**切出 132B 保存区，然后
  `task->pxDummy6 = sa_allocator`（`pxDummy6` ≡ `TCB_t.pxStack`，IDF 5.5.5 的 `port.c:89` 有静态断言）
  ——IDF 的本意是「让 FreeRTOS 的溢出/高水位检查跳过协处理器区」。但 `taskCHECK_FOR_STACK_OVERFLOW`
  检查的是**新 `pxStack` 起的 16 字节**：前者的栈高水位若 < 132 + 16 = 148B，这 16 字节就是真实帧数据
  （非 `0xa5` 填充），下一次切出该任务即误报。本例：`main` 在开机 `sloop_hal_audio_init` →
  `esp_codec_dev_set_out_vol`（`_get_vol_db` 浮点）成为 core0 的 FPU 持有者；console 任务第一次做浮点
  （同样是 `AUD VOL`）把所有权拿走，`main` 的 `pxStack` 被推进。`DIAG I2CTX/I2CRX`（同总线裸 I2C）、
  `DISP BRIGHT`（同样 `mark_dirty`/NVS 延迟写）、打印、`ENG AUDIO OFF` 都不触发；同一调用放到 core1 任务
  也不触发（core0 的持有者才是 `main`）。
- **为什么 5B-3 才暴露**：dev `4a0c4cc` 的 `main` 高水位 228B（切完还剩 96B 填充），HEAD 只剩 132B
  ——两次 HWM 读数不同，差异未二分（两次读数之间隔了 5B-3 的多处改动，没有逐提交量过）。132B 已在
  门线以下。不是内存越界，之前「`main` 栈金丝雀被别的写者踩」的登记是错的。
- **处置**：`firmware/sdkconfig.defaults` `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（原 3584，+512B），
  预算余量 ≥ 644B，连 init 期落在最深点的 144B 中断帧抖动一起覆盖；Task 6 实测见下方「回归守卫」。
  **5E-2 Task 12 再调**：4096 下同一固件 8 次开机读数 420–516B（<512 门禁），插桩定位最深点为
  `sloop_ui_start()` 在 main 任务上同步构建 SEQUENCER 页（其后各步 hwm 不再下降）⇒ 提到 **4608**
  （+512B），实测余量 ≥ 932B；`internal_min` 代价约 −512B（5E-2 门禁读数 63,032 → 62,5xx，仍 ≥61,440）。
- **已有构建树不会自动跟进（DI-2 同一类坑）**：`firmware/sdkconfig` 是 gitignored 生成物，只改
  `sdkconfig.defaults` 时 IDF 沿用旧值——老树里仍是 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=3584`，构建成功、
  烧录后崩溃照旧。处置时必须 `rm firmware/sdkconfig` 让它从 defaults 重生成（`scripts/build.sh --clean`
  只删 `build/`，**不**删 sdkconfig），再核对启动日志的 `main stack hwm=` ≥ 512B（§5.5 烧录验证门禁）。
- **推广**：**任何会做浮点的任务**（LVGL、音频、console）作为「前一个持有者」被换主时 `pxStack`
  都会被推进 132B——新建任务若栈紧（高水位 < 148B）同样会中，栈预算里要留这 148B；
  `uxTaskGetStackHighWaterMark` 在换主后对被推进的任务读数会偏小 132B（方向保守）。
- **回归守卫**（Task 6，固件 `241fbda`）：`app_main` 末尾（`sys_selftest_start()` 之后、idle 循环之前）
  打印 `main stack hwm=<bytes>`（`uxTaskGetStackHighWaterMark(NULL)`）；§5.5 烧录验证门禁要求
  **≥512B**（= 这次栈增量；预算 644B）。实测 **612 bytes**（`docs/dev/verify/5-pb3-2026-12-02/task-6-boot.log`）。
  栈 4608 后 5E-2 Task 12 的 5 次开机读数见 `docs/dev/verify/5e2-gate-2026-12-08/task-12-boot-*.log`。
- **别踩的坑**：想用 `taskENTER_CRITICAL` 包住 I2C/codec 调用来「关中断复现」会死锁（I2C 同步等待靠中断）；
  `esp_timer` 的 ISR dispatch（`ESP_TIMER_ISR`）本工程 sdkconfig 未开，要 ISR 自测用 GPIO 电平中断。
- **真假溢出怎么分**：假溢出（本条）只有 FreeRTOS 的
  `***ERROR*** A stack overflow in task <name> has been detected`——`vTaskSwitchContext` 的 canary 检查
  撞上被推进的 `pxStack`。真溢出另有一条 IDF 自己的签名：panic 报告里多出一行
  `ERROR: Stack overflow while saving coprocessor context!`（FreeRTOS-Kernel `portable/riscv/port.c:827-833`
  的 `pxPortGetCoprocArea`：任务 SP 已落进新切出的协处理器保存区 ⇒ `g_panic_abort_details` ⇒
  `xt_unhandled_exception`）。见到这一条就是栈真的不够；只有第一条、且寄存器转储的 SP 是 ISR 栈
  ⇒ 先按本条的判别手法查 `pxStack`。
- 证据包：`docs/dev/verify/5-pb3-di74-2026-12-03/`（复现探针 `di74-probe.py`、红/绿 transcript、watchpoint
  自测、`readme.md`）。
