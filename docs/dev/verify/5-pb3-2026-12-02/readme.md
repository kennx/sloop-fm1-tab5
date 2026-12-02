# 5B-3 Device 页 证据包（docs/dev/verify/5-pb3-2026-12-02）

> 阶段 5 / 5B-3「Device 页 + 14 页页表」证据包。分支 `feat/phase5b3`（不合 dev/main）。
> 设备 Tab5 `/dev/ttyACM0`，ESP-IDF 5.5.5，target `esp32p4`；门禁口径 AGENTS §5.5。
> **FM-1 全程接在 USB-A**（`FM1 STATUS link=ready`，proto 12），未拔插、未操作。
> 文件名前缀 `task-0-`…`task-3-` 为 Task 0–3 的原始日志/读数/截屏（本 readme 只写 Task 5a；
> Task 0–3 的读数见各自 `task-N-readings.txt`）。
> **Task 5a 范围**：DI-74 的 harness 侧处置（§1）+ 已接条件下的设备全矩阵（§2–§6）。
> **30 分钟 soak 不在本任务范围**（编排侧明文排除）。

## 1. DI-74：「传输停摆」实为设备崩溃重启（根因修正，固件未修）

### 1.1 裁决与结果

主控裁决：harness 侧规避——SCR 起帧前有界等待 `set_dirty=0`（≤3s），不让延迟写与帧传输重叠；固件根因保持 open。
落地后用它跑 `sys.sh`：**仍在 ③ `color-green` 帧崩 4/4（EXIT=1，360 PASS / 1 FAIL / 0 WARN，LIVEHASH 8EBCC64B 入口==出口）**，
且每次起帧前 transcript 都已确认 `set_dirty=0 set_nvs=0`（`task-5a-sys-transcript-crash.log` 的 `# [inject] scr-wait dirty …` 注记，
等了 1,662 / 1,912 / 1,708 / 1,920ms）。⇒ **「延迟写导致停摆」的前提被证伪**；A/B 里 A 通过是巧合。

### 1.2 真因

帧读取期间串口日志静默，设备崩溃文本只混在 `fail.bin` 的像素字节里；本轮用 `screenshot.py save_fail_evidence`
（新增文本抽取，提交 `7457cfb`）从本轮 fail.bin 抽出 `task-5a-sys-color-green-fail.txt`（字节偏移 @507,878）：

```
***ERROR*** A stack overflow in task main has been detected.
Core  0 register dump: MEPC 0x4ff0a66c  RA 0x4ff0a61e  SP 0x4ff1cd50 … A6 0x40009cbc …
ELF file SHA256: 6ace91642
Rebooting...
ESP-ROM:esp32p4-eco2-20240710 … rst:0xc (SW_CPU_RESET)
```

addr2line（ELF `6f1b518-dirty`）：`0x4ff0a66c panic_abort`、`0x4ff0a61e esp_vApplicationTickHook`（同文件 inline 归属）、
栈内 `0x4ff0e2f4 vTaskSwitchContext`（tasks.c:3709 = `taskCHECK_FOR_STACK_OVERFLOW`）、`0x40009cbc usb_serial_jtag_write`
（被切入的上下文 = console REPL 任务正在发帧）。`main` 任务 = `app_main` 末尾 `while(1) vTaskDelay(10000)`，
栈 3,584B（`CONFIG_ESP_MAIN_TASK_STACK_SIZE`），自己几乎不用栈 ⇒ **金丝雀被别的写者踩坏**（相邻内存越界），不是 SCR 路径递归。
`sdkconfig` 为 `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY`。

### 1.3 最小复现与二分（`task-5a-di74-probe.py`；十轮注记 `task-5a-di74-probes.txt`）

探针形态：硬复位 → 30s → 前缀命令 → `UI system` → `TAP 423 126`（COLOR）→ 轮询 `STATE SNAP` 到 `set_dirty=0` → `SCR`（原始读、不静默）。

| 轮 | 前缀 | 结果 |
|---|---|---|
| 1 / 2 | 无 | 帧完整（1,843,393B，`SCR OK`） |
| 3 | `sys` ③ 全前缀（SET×6 + `theme_on 1` + `DISP BRIGHT`/`AUD VOL`/`AUD OUT`） | **崩**（@195,174 起 panic） |
| 4 | 去掉 `DISP BRIGHT`/`AUD VOL`/`AUD OUT` | 帧完整 |
| 5 | 仅 `DISP BRIGHT 100` + `AUD VOL 70` + `AUD OUT speaker` | **崩** |
| 6 | 仅 `AUD OUT speaker` | 帧完整 |
| 7 / 9 / 10 | 仅 `AUD VOL 70` | **崩**（×3；探针 10：SCR 起 +2.46s 即 panic 文本，紧接启动日志） |
| 8 | 仅 `DISP BRIGHT 100` | 帧完整 |

加上 Task 3 两轮与本轮 `sys` 4 次：**带 `AUD VOL` 的前缀 9/9 崩，不带 5/5 不崩**。`AUD VOL` ⇒
`sloop_hal_settings_set_volume` → `esp_codec_dev_set_out_vol(sloop_hal_audio_codec())`（正在流式输出的 codec_dev，REPL 任务上下文）
→ `es8388_set_vol` 两笔 I2C 寄存器写 + `mark_dirty`（NVS）。三个可疑因素（与音频任务并发 / I2C 驱动内部缓冲 / NVS 提交）未分离；
附带现象：带 `AUD VOL` 时延迟写落盘要 ~5s（恰为 `SECTIONS_GAP`）而非 ~2s。崩溃时刻与 `main` 的 10s 唤醒网格对不上，检测时机待设备侧打点。

### 1.4 处置

- 提交 `7457cfb`：`save_fail_evidence` 把帧体内 ≥24 字节可打印文本抽到 `<stem>-fail.txt` 并在 stdout 点名（`--selftest` 钉住）。
- 提交 `ef2e9e5`：`Session.scr_wait_clean()`（`inject.py` + `screenshot_matrix.py` 共用）保留为**排查口径**（起帧前把延迟写变量钉死 + 注记），
  **不是规避**；`docs/deferred-issues.md` DI-74 新增「harness 口径（Task 5a）」「根因修正（Task 5a）」两行并改写「解决方向」「触发条件」。
- **`sys` 仍为 BLOCKED（③ 帧设备崩溃，断言 0 FAIL）**，DI-74 保持 open；只有 `sys` 发 `AUD VOL`，其余 11 条场景与矩阵不走该路径。
- 人眼目检门禁：本包截屏只做脚本像素抽检，**人眼读图仍 OPEN**。

## 2. Task 5a：已接条件设备全矩阵（固件 HEAD `ef2e9e5`）

> 受测二进制 = HEAD `ef2e9e5`（两个 scripts/docs 提交之后，`firmware/` 相对 `fbee5c1` 无改动；`App version: ef2e9e5`，无 `-dirty`）。
> 顺序：构建 ×3 → host 八套 + 五项离线 → 烧录 → 启动日志 → **硬复位 + 30s，`sound` 首跑** → 其余十一条同一次开机 →
> 全矩阵 → `selftest-heap` → 硬复位取收尾自证。

### 2.1 门禁 → 命令 → 证据 → 结果

| 门禁 | 命令 | 证据 | 结果 |
|---|---|---|---|
| 固件构建 | `scripts/build.sh --clean && scripts/build.sh && scripts/build.sh` | `task-5a-build.txt`、`task-5a-build{1,2,3}.log` | ✅ rc 0/0/0；编译警告 **0/0/0**；pass 1 仅 §5.5 豁免的 kconfig 提示对（build.cmake:631 + project.cmake:765），passes 2/3 **0 提示**；ELF 内 `ef2e9e5`（无 `-dirty`） |
| host 八套 | `scripts/{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.sh` | `task-5a-host-summary.txt`、`task-5a-<suite>-test.log` | ✅ 8/8 rc 0：host `ALL HOST TESTS PASSED (subset)`（golden 0 changed / 0 gone、CPU 超预算 0）、state **49 passed / 0 failed**、knob/sound/seq(persist)/synth PASS、editor-proto **6/6**、usb-fm1 **5/5** |
| 离线自测 | `soak-selftest.py`、`screenshot.py --selftest`、`screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py`、`fm1-smoke.py --selftest` | `task-5a-{soak,screenshot,matrix,snapshot,fm1-smoke}-selftest.log` | ✅ 5/5 rc 0；matrix selftest `MATRIX 28 条目 / 14 页` |
| 烧录 / 启动 | `scripts/flash.sh /dev/ttyACM0`；硬复位抓启动日志 | `task-5a-flash.log`、`task-5a-boot.log` | ✅ **3× `Hash of data verified`**；`App version: ef2e9e5`、ELF SHA256 `82680e4c7…`、`UI 就绪: 14 页注册/1 已建`、内部堆 83,383B；fatal/abort/backtrace/Guru **0** |
| 注入场景 ×12（复位锚定顺序） | 硬复位 + 30s → `bash scripts/inject/<name>.sh /dev/ttyACM0`（顺序见 2.2） | `task-5a-sweep-entry.txt`、`task-5a-sweep-summary.txt`、`task-5a-sweep-rc.txt`、`task-5a-<name>-{stdout,transcript}.log` | ⚠️ **10/12 rc 0**（sound 430 / mixer 308 / device 149 / nav 561 / params 402 / song 354 / sequence 573 / synth 820 / step_edit 340 / transport 322，均 0 FAIL、runner 级 LIVEHASH 入口==出口）；**store rc 1（⑨ 设备崩溃）**、**sys rc 1（③ 设备崩溃）**——同一 `main` 栈金丝雀崩溃（§1、§2.3），不是断言放宽问题；无池 flake（sound ⑪ / mixer ⑧ 均 −112B 首跑通过，无需复跑） |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `task-5a-matrix-stdout.log`、`task-5a-matrix-full-transcript.log`、`task-5a-matrix-full/` | ⚠️ **rc 1（ABORT）**：25/28 条目 PASS / 0 FAIL、13 页、锚点 131、复位重试 0；`system-selftest` 中途设备重启，`device-connected` / `device-no-link` 未执行（SKIP 0）；见 §2.4 |
| 自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | `task-5a-selftest-heap.txt`、`task-5a-selftest-heap-transcript.log` | ✅ rc 0：**182/182 ×2**，Δ=260/44B，`internal_min` 最低 75,152B（≥61,440）；见 §2.5 |
| 收尾自证 | 硬复位 → `STORE LIVEHASH`/`ENG MEM`/`FM1 STATUS` | `task-5a-restore.txt`、`task-5a-restore-transcript.log` | ⚠️ `LIVEHASH F7B284EA`、autosave on、FM-1 ready、palette=3 已还原；**入口工程 8EBCC64B 不可还原**；见 §2.6 |
| 已排除 | `soak.py --duration 1800` | — | 编排侧明文排除（本任务不跑 30 分钟 soak） |

### 2.2 执行顺序（照流水）

1. `build.sh --clean` → `build.sh` ×2（rc 0/0/0）→ host 八套 + 离线五项（13/13 rc 0）。
2. `flash.sh /dev/ttyACM0`（3× Hash verified）→ 硬复位抓启动日志（`App version: ef2e9e5`）。
3. **硬复位 + 30s**，入口读数（`task-5a-sweep-entry.txt`）：`LIVEHASH 8EBCC64B`、`ENG MEM internal_free=76347 internal_min=75356`、`FM1 STATUS link=ready`。
4. `sound` → `mixer` → `device` → `nav` → `params` → `store` → `song` → `sys` → `sequence` → `synth` → `step_edit` → `transport`（同一次开机；**`store` ⑨ 的崩溃重启打断了这一次开机**，其后七条在重启后的设备上继续、各自 runner 级 LIVEHASH 自洽）。
5. 全矩阵 → `selftest-heap` → 硬复位取收尾自证。

### 2.3 逐场景（runner 级入口/出口 LIVEHASH）

| 场景 | rc | PASS | FAIL | WARN | LIVEHASH 入口 → 出口 | 备注 |
|---|---|---|---|---|---|---|
| `sound` | 0 | 430 | 0 | 0 | `8EBCC64B → 8EBCC64B` | ⑪ SOUND↔STEP 10 次往返 `42032 → 41920（Δ=−112B）`，在 128B 内但接近上限（Task 3 读 −116B；DI-71 口径：首跑通过、未复跑） |
| `mixer` | 0 | 308 | 0 | 0 | `8EBCC64B → 8EBCC64B` | ⑧ STEP↔MIXER 10 次往返 `41876 → 41764（Δ=−112B）`，首跑通过、**无 flake**（DI-72 口径） |
| `device` | 0 | 149 | 0 | 0 | `8EBCC64B → 8EBCC64B` | FM-1 已接分支（`UI DEVICE` 投影 == `FM1 STATUS/INFO/EVENTS`） |
| `nav` | 0 | 561 | 0 | 0 | `8EBCC64B → 8EBCC64B` | 14 页轮转 / 9 组 / 有序对；与 Task 3 的 578 不同是因为 Task 3 那轮含一次 SCR 重试前已完成的首轮断言（`RETRY=1`），本轮单轮无重试 |
| `params` | 0 | 402 | 0 | 0 | `8EBCC64B → 8EBCC64B` | SOUND/SAMPLE 页眉、bank 行、别名 |
| `store` | **1** | 188 | **2** | 1 | `8EBCC64B → DB55F464`（DI-68 WARN） | **⑨ 设备崩溃**：`PARAM BATCH …` 之后 `STORE PRESET LOAD 16 0` 尚未回显即 `stack overflow in task main` → `Rebooting` → `rst:0xc`（`task-5a-store-transcript.log` @2254，同 §1 签名，ELF `82680e4c7`）。异常收口只完成一部分（R23 palette 还原因 console 仍在启动而失败）；崩溃重启把 ⑨ 的工作工程经 autosave 固化为 `DB55F464`（入口 `8EBCC64B` 丢失，见 §2.6）。本轮 1/1；5B-2 收口同场景 937/0 时 FM-1 未接 |
| `song` | 0 | 354 | 0 | 0 | `DB55F464 → DB55F464` | 在重启后设备上（基线已是 store 残留） |
| `sys` | **1** | 359 | **1** | 0 | `DB55F464 → DB55F464` | **③ `color-green` 帧设备崩溃 4/4**（3 次 esptool 复位重跑同样崩），每次起帧前 `set_dirty=0 set_nvs=0` 已确认（transcript 8 条 `scr-wait` 注记）；抽出的 panic 文本 `task-5a-sweep-sys-color-green-fail.txt`（ELF `82680e4c7`，同 §1 签名） |
| `sequence` | 0 | 573 | 0 | 0 | `DB55F464 → DB55F464` | |
| `synth` | 0 | 820 | 0 | 0 | `DB55F464 → DB55F464` | |
| `step_edit` | 0 | 340 | 0 | 0 | `DB55F464 → DB55F464` | |
| `transport` | 0 | 322 | 0 | 0 | `DB55F464 → DB55F464` | |

- **这不是一次绿色 sweep**：`store` 与 `sys` 的红都是设备崩溃（固件内存越界踩 `main` 栈金丝雀，DI-74「根因修正」），断言未放宽、未用重试掩盖。
- 入口基线 `8EBCC64B`（= Task 0 基线、Task 3 各场景入口）在前五条场景保持不变；store 崩溃后工作工程变为 `DB55F464` 并被 autosave 固化。

### 2.4 截屏矩阵（`task-5a-matrix-stdout.log`、`task-5a-matrix-full-transcript.log`、`task-5a-matrix-full/`）

- **rc 1（ABORT）**：**25/28 条目 PASS / 0 FAIL**（13 页、**锚点 131 个**、**截屏复位重试 0**、387 PASS）；逐条目 `LIVEHASH F7B284EA == 归一起点`
  （矩阵括号先把选轨/步窗/页归一；选轨是工程 hash 的一部分，所以不等于 sweep 出口 `DB55F464`）。
- 未完成的三条：`system-selftest`（**条目中途设备重启**：`TAP 94,604 → SELFTEST RUNNING` 通过、`ENG SELFTEST BEGIN` 后第 4 次 `STATE SNAP` 前
  设备重启，启动日志从 `I (22) boot.esp32p4` 起混进回显；rst 原因行被 harness 的 `reset_input_buffer` 丢弃，**未拿到 panic 文本**）、
  `device-connected`、`device-no-link`（未执行到）。
- 收口括号因此 ABORT：`cannot verify the working project（STATE/ENG 快照缺少 'playing='）— autosave left OFF; reboot the device to recover from flash`；
  选轨/步窗/页停在归一值。按其指引随后由 `selftest-heap.py` 的硬复位恢复（§2.5 的开机读数即证据）。
- **SKIP 语义**：本轮**没有任何条目被 SKIP**（`SKIP 0 条`）。`device-no-link` 本应因 FM-1 已接而大声 SKIP（`needs FM-1 detached`，不算通过），
  但矩阵在它之前 ABORT，所以它是**未执行**而不是 SKIP；`device-connected` 同样未执行（Task 3 的 `--pages device` 读数：connected 8 锚点全中）。
- 已晋升的帧：25 张 PNG + `matrix.csv`（`task-5a-matrix-full/`；联系表因 ABORT 未生成）。人眼读图仍 OPEN。

### 2.5 自检堆（`task-5a-selftest-heap.txt`、`task-5a-selftest-heap-transcript.log`）

- ✅ rc 0（323s）：run1 `before=76307 after=76047 delta=260`、run2 `before=76047 after=76003 delta=44`（门限 ≤1,024B）；
  两次均 `ENG SELFTEST cases=182 identical=182 mismatch=0 health_fail=0 result=PASS`（**182/182 ×2**）。
- 观测到的 `internal_min` 最低 **75,152B**（≥61,440，余量约 13.4KB）；开机 `internal_free=76367`，收尾 `76,003B`。
- 注意：这是在 `ENG SELFTEST`（console 直跑）路径上；矩阵 `system-selftest` 条目走的是 **SELFTEST chip（TAP）** 路径并在该条目中途重启（§2.4），
  两条路径本轮结果不同，不是同一件事。

### 2.6 收尾状态（硬复位后；`task-5a-restore.txt`、`task-5a-restore-transcript.log`）

- `STORE LIVEHASH F7B284EA`、`STORE STATS … autosave=1 autosave_hash=F7B284EA autosave_writes=0`。
- `ENG MEM internal_free=76347 internal_min=75356 psram_free=30061224 psram_min=30061224`。
- `FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca … proto=12`（FM-1 全程接在 USB-A，未拔插）。
- `ENG SNAP playing=0 bpm=132 sel=0`；四轨 `level=104 mute=0 armed=0 solo=0`；`STATE SNAP page=0`；
  `STORE SETTINGS INFO palette=3 lowcut=0 zoom=0 lights=0 theme_on=0 reso=0 … dirty=0`（入口调色板 RED 已显式还原并 SAVE）。
- `STORE PROJ LIST`：四槽全 **EMPTY**；`UI MEM` 14 页注册、仅 PLAY 已建（`GROUP PLAY built=1`，其余 0）。
- **⚠️ 入口工程未还原**：sweep 入口 `8EBCC64B`（sel=1）在 `store` ⑨ 设备崩溃后丢失——崩溃重启让 autosave 把 store 中途的
  工作工程固化为 `DB55F464`（轨 0 参数被 ⑨ 改成参数组 A），随后矩阵括号把选轨归一到 0 并 ABORT，得到当前的 `F7B284EA`。
  没有任何槽/快照保存入口工程（store 的槽 3 快照在 ⑩ 才拍，⑨ 已崩），**无法 LOAD 回去**；下次以本设备为入口的任务须知入口工程已变。
  能还原的只有调色板（`SET palette 3` + `SAVE`，transcript 首段）。

### 2.7 与任务口径的偏差与仍开放项

| 项 | 任务口径 | 本轮实际 | 说明 |
|---|---|---|---|
| Part 1 `sys.sh` | 等待后 0 FAIL、exit 0 | **exit 1**（4/4 崩，断言 359/1） | A/B 前提被证伪：真因是 `main` 栈金丝雀崩溃（§1），harness 等待无法规避；DI-74 改写为根因修正，保持 open |
| sweep | 12 条 0 FAIL | **10/12**；`store` ⑨ 崩、`sys` ③ 崩 | 同一固件内存越界的两个触发；未放宽、未掩盖；池 flake 无（sound ⑪ / mixer ⑧ 均 −112B 首跑过，无需复跑） |
| sweep 连续性 | 同一次开机 | `store` 崩溃重启后继续 | 其后 7 条在重启后的设备上各自 LIVEHASH 自洽，但基线已是 `DB55F464` |
| 矩阵 | 28 条目、`device-no-link` 大声 SKIP | **25/28 PASS，rc 1 ABORT**；SKIP 0 | `system-selftest` 中途重启；`device-connected` / `device-no-link` **未执行**（不是 SKIP、不是通过） |
| 入口状态 | 留在入口 | 调色板已还原；**工程不可还原** | §2.6 |
| 人眼目检 | — | **OPEN** | 全部截屏只做脚本像素抽检 |
