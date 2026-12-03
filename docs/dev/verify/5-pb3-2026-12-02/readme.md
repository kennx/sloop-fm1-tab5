# 5B-3 Device 页 证据包（docs/dev/verify/5-pb3-2026-12-02）

> 阶段 5 / 5B-3「Device 页 + 14 页页表」证据包。分支 `feat/phase5b3`（不合 dev/main）。
> 设备 Tab5 `/dev/ttyACM0`，ESP-IDF 5.5.5，target `esp32p4`；门禁口径 AGENTS §5.5。
> **FM-1 全程接在 USB-A**（`FM1 STATUS link=ready`，proto 12），未拔插、未操作（**Task 7 例外：FM-1 全程拔掉**，见 §5）。
> 文件名前缀 `task-0-`…`task-3-` 为 Task 0–3 的原始日志/读数/截屏（本 readme 只写 Task 5a；
> Task 0–3 的读数见各自 `task-N-readings.txt`）。
> **Task 5a 范围**：DI-74 的 harness 侧处置（§1）+ 已接条件下的设备全矩阵（§2–§6）。
> **Task 5b 范围**（§3，2026-12-03）：在 DI-74 修复固件（`631030b`，HEAD `2f6444a`）上重跑 Task 5a 的全矩阵；§1/§2 保留为修复前的历史记录。
> **Task 6 范围**（§4，2026-12-03）：整分支终审修复波——`main` 栈余量回归守卫（固件 `241fbda`）、DI-74 排查口径的注释/注记更正（`e454645`）、门禁状态与处置说明同步；§1/§2 保留为修复前的历史记录。
> **Task 7 范围**（§5，2026-12-03）：FM-1 **未接**条件的修复波——首跑 `device.sh` 114/32 的两个根因（固件投影携带陈旧 INFO 字段 `65616ab`、`-` 行像素探针 `9ce6688`）与复核（`device.sh` 148/0、矩阵 `device-no-link` PASS）。
> **Task 9 范围**（§6，2026-12-03）：最终固件 `152f00c`（= `9ce6688` 的 `firmware/`+`scripts/`，其后只有证据与 docs）的 **FM-1 已接条件全矩阵**——合并前最后一道门禁。
> FM-1 全程接在 USB-A（`link=ready`、proto 12）。Task 8（收口 soak，FM-1 未接）的结果见 `task-8-soak-*` 与收口报告 §2。
> **30 分钟 soak 不在本任务范围**（编排侧明文排除；已由 Task 8 完成）。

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

## 3. Task 5b：DI-74 修复后重跑全矩阵（固件 HEAD `2f6444a`，2026-12-03）

> 受测二进制 = HEAD `2f6444a`（`631030b` 的 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096` + `2f6444a` 的 docs；`firmware/` 相对 `631030b` 无改动；`App version: 2f6444a`，无 `-dirty`）。
> 顺序：槽 16 核查 → 构建 ×3 → host 八套 + 离线五项 → 烧录 → 启动日志 → **硬复位 + 30s，`sound` 首跑** → 其余十一条同一次开机 →
> `mixer` 的 DI-72 同顺序复跑（硬复位 + 30s → `sound` → `mixer`）→ 全矩阵 → `selftest-heap` → 硬复位取收尾自证。30 分钟 soak 仍不在范围。

### 3.1 门禁 → 命令 → 证据 → 结果

| 门禁 | 命令 | 证据 | 结果 |
|---|---|---|---|
| 预置槽 16 残留 | `STORE PRESET LIST` / `COUNT` / `STATS`（只读） | `task-5b-preset16.txt`、`task-5b-preset16-device.log`、`task-5b-preset16-fixrun-transcript.log` | ✅ 残留 = Task 5a 崩溃轮 ⑨ 的 `STORE PRESET SAVE 16` 写入的测试预置（默认名 `ANALOG ANALOG 17`，入口槽为空）；**DI-74 修复验证轮的 `store.sh` ⑨「收口 ERASE 16」已把它擦掉**（`fix-store-stdout.log` L222-223），开工时 32/32 EMPTY、`used=0`。本任务**未发送 ERASE**（已空，无需） |
| 固件构建 | `scripts/build.sh --clean && scripts/build.sh && scripts/build.sh`（先 `rm sdkconfig` 让其从 defaults 重生成） | `task-5b-build.txt`、`task-5b-build{1,2,3}.log` | ✅ rc 0/0/0；编译警告 **0/0/0**；pass 1 仅 §5.5 豁免的 kconfig 提示对（build.cmake:631 + project.cmake:765），passes 2/3 **0 提示**；重生成的 `sdkconfig` 与开工副本 **逐字节相同**，`CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（L1609）+ 别名 `CONFIG_MAIN_TASK_STACK_SIZE=4096`；ELF 内 `2f6444a`（无 `-dirty`），ELF SHA256 `47fc97dcf…` |
| host 八套 | `scripts/{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.sh` | `task-5b-host-summary.txt`、`task-5b-<suite>-test.log` | ✅ 8/8 rc 0：host `ALL HOST TESTS PASSED (subset)`（182 golden 0 changed / 0 gone、CPU 超预算 0——FM_BASS +37% 一条为计时 note 非失败）、state **49 passed / 0 failed**、knob 16/16、sound 4/4、seq(persist) PASS、synth PASS、editor-proto **6/6**、usb-fm1 **5/5** |
| 离线自测 | `soak-selftest.py`、`screenshot.py --selftest`、`screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py`、`fm1-smoke.py --selftest` | `task-5b-{soak,screenshot,matrix,snapshot,fm1-smoke}-selftest.log` | ✅ 5/5 rc 0；matrix selftest `MATRIX 28 条目 / 14 页` |
| 烧录 / 启动 | `scripts/flash.sh /dev/ttyACM0`；硬复位抓启动日志 | `task-5b-flash.log`、`task-5b-boot.log` | ✅ **3× `Hash of data verified`**；`App version: 2f6444a`、ELF SHA256 `47fc97dcf…`、`UI 就绪: 14 页注册/1 已建`、内部堆 82,871B；fatal/abort/backtrace/Guru/stack overflow **0** |
| 注入场景 ×12（复位锚定顺序） | 硬复位 + 30s → `bash scripts/inject/<name>.sh /dev/ttyACM0`（顺序见 3.2） | `task-5b-sweep-entry.txt`、`task-5b-sweep-summary.txt`、`task-5b-sweep-rc.txt`、`task-5b-<name>-{stdout,transcript}.log` | ✅ **12/12 0 FAIL、12/12 runner 级 LIVEHASH 入口==出口 `2DC52C3F`、12 条 transcript 崩溃签名 0**；首轮 rc **11/12**——`mixer` ⑧ 池首末差 **−156B**（DI-72 已登记的池历史敏感，单次最大下降 80B ≤128B），按 DI-72 口径「记录不隐藏 + 同顺序复跑一次」：复跑 `mixer` **308/0/0、⑧ −72B**（`task-5b-mixer-*-rerun.log`、`task-5b-mixer-rerun-summary.txt`）。**复跑通过不等于门禁稳定**（DI-72 原文），见 3.3 |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `task-5b-matrix-stdout.log`、`task-5b-matrix-full-transcript.log`、`task-5b-matrix-full/` | ✅ rc 0：**27/28 条目 PASS / 0 FAIL、锚点 143、复位重试 0**（424 PASS）；`device-no-link` **大声 SKIP**（`needs FM-1 detached（FM1 STATUS link=ready）`，CSV `verdict=SKIP`，**不是通过**）、`device-connected` PASS（8 锚点）；逐条目 `LIVEHASH 2DC52C3F == 归一起点`，收口 `== 起点`、autosave 回 on、联系表 10 张；见 3.4 |
| 自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | `task-5b-selftest-heap.txt`、`task-5b-selftest-heap-transcript.log` | ✅ rc 0（323s）：**182/182 ×2**，Δ=260/44B，`internal_min` 最低 **74,640B**（≥61,440）；见 3.5 |
| 收尾自证 | 硬复位 → `STORE LIVEHASH`/`ENG MEM`/`FM1 STATUS` | `task-5b-restore.txt`、`task-5b-restore-transcript.log` | ✅ `LIVEHASH 2DC52C3F` == sweep 入口；autosave on、palette=0、四工程槽空、FM-1 ready；串口已释放；见 3.6 |
| 已排除 | `soak.py --duration 1800` | — | 编排侧明文排除 |

### 3.2 执行顺序（照流水）

1. 槽 16 核查（只读）→ `rm sdkconfig` → `build.sh --clean` → `build.sh` ×2（rc 0/0/0）→ host 八套 + 离线五项（13/13 rc 0）。
2. `flash.sh /dev/ttyACM0`（3× Hash verified）→ 硬复位抓启动日志（`App version: 2f6444a`）。
3. **硬复位 + 30s**，入口读数（`task-5b-sweep-entry.txt`）：`LIVEHASH 2DC52C3F`、`ENG MEM internal_free=75835 internal_min=74844`、`FM1 STATUS link=ready`、sel=0、palette=0、32 预置槽全空。
4. `sound` → `mixer` → `device` → `nav` → `params` → `store` → `song` → `sys` → `sequence` → `synth` → `step_edit` → `transport`（01:01:45–01:57:57，**同一次开机、无复位、无崩溃**）。
5. DI-72 复跑：硬复位 + 30s → `sound` → `mixer`（02:00:14–02:10:47）。
6. 全矩阵（02:12–02:23）→ `selftest-heap`（02:27–02:32）→ 硬复位取收尾自证。

### 3.3 逐场景（runner 级入口/出口 LIVEHASH）

| 场景 | rc | PASS | FAIL | WARN | LIVEHASH 入口 → 出口 | 备注 |
|---|---|---|---|---|---|---|
| `sound` | 0 | 430 | 0 | 0 | `2DC52C3F → 2DC52C3F` | ⑪ SOUND↔STEP 10 次往返 `42032 → 41920（Δ=−112B）`，单次最大下降 72B（与 Task 5a 同值） |
| `mixer`（首轮） | **1** | 306 | **2** | 0 | `2DC52C3F → 2DC52C3F` | **⑧ STEP↔MIXER 10 次往返 `41968 → 41812（Δ=−156B）` > 128B**，单次最大下降 80B；逐次 `[41924, 41900, 41844, 41888, 41908, 41884, 41880, 41800, 41820, 41812]`——与 DI-72 登记的 5B-2 Task 6 读数（−156B）同签名。留档 `task-5b-mixer-{stdout,transcript}-run1-fail.log` |
| `mixer`（DI-72 同顺序复跑） | 0 | 308 | 0 | 0 | `2DC52C3F → 2DC52C3F` | ⑧ `41928 → 41856（Δ=−72B）`，逐次 `[41900, 41884, 41864, 41864, 41864, 41776, 41808, 41832, 41788, 41856]`；复跑前的 `sound` 430/0/0（⑪ −112B）。**两次读数都入库；128B 阈值未放宽；不据此宣布池往返门禁稳定** |
| `device` | 0 | 149 | 0 | 0 | `2DC52C3F → 2DC52C3F` | FM-1 已接分支 |
| `nav` | 0 | 561 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |
| `params` | 0 | 402 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |
| `store` | 0 | **937** | 0 | **0** | `2DC52C3F → 2DC52C3F` | **⑨ 通过**（`归一后 LIST 无 USED（实得 []）`、`COUNT used=0`；槽 16 干净入口）且**无 DI-68 WARN**；⑨ 崩溃点 `STORE PRESET LOAD 16 0` 之后全部通过 |
| `song` | 0 | 359 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |
| `sys` | 0 | 361 | 0 | 0 | `2DC52C3F → 2DC52C3F` | **③ `color-green` 帧通过**（Task 5a 4/4 崩）；`AUD VOL 70` 之后无崩溃（DI-74 修复点）；transcript `scr-wait` 注记 14 条 |
| `sequence` | 0 | 573 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |
| `synth` | 0 | 820 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |
| `step_edit` | 0 | 336 | 0 | 0 | `2DC52C3F → 2DC52C3F` | 与 Task 5a 的 340 差在入口态条件断言（Task 5a 入口是 store 残留 `DB55F464`，本轮入口 `2DC52C3F`） |
| `transport` | 0 | 323 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |

- 首轮 12 条合计 **5,557 PASS / 2 FAIL**（2 FAIL = `mixer` ⑧ 同一判据的 2 行：断言行 + runner 汇总行）；复跑 `mixer` 308/0。
- Task 5a 的两处红（`store` ⑨、`sys` ③ 的 `main` 栈金丝雀崩溃）在修复固件上均消失，且 12 条 transcript 没有任何 `Rebooting`/`rst:0xc`/`stack overflow`/Guru 文本。

### 3.4 截屏矩阵（`task-5b-matrix-stdout.log`、`task-5b-matrix-full-transcript.log`、`task-5b-matrix-full/`）

- **rc 0**：27/28 条目 PASS / 0 FAIL、**锚点 143 个**、**截屏复位重试 0**、424 PASS；逐条目 `LIVEHASH 2DC52C3F == 归一起点`，收口 `LIVEHASH 2DC52C3F == 起点`、autosave 回 on、选轨/步窗/页/palette 回起点。
- `system-selftest`（SELFTEST chip 路径，Task 5a 在此条目中途重启）本轮完整通过；`device-connected` PASS（8 锚点）。
- **`device-no-link` = SKIP**（`[SKIP] device-no-link: needs FM-1 detached（FM1 STATUS link=ready） — 条目未验证（硬件前提不满足；不是通过）`，CSV `verdict=SKIP`、anchors 0）。FM-1 全程接在 USB-A（编排要求不拔），**该条目未验证，不是通过**；需拔 FM-1 的操作员步补证。
- 27 张 PNG + 10 张联系表 + `matrix.csv`/`matrix.log` 已晋升（`task-5b-matrix-full/`）。人眼读图仍 OPEN（本轮只做脚本像素锚点）。

### 3.5 自检堆（`task-5b-selftest-heap.txt`、`task-5b-selftest-heap-transcript.log`）

- ✅ rc 0（323s）：run1 `before=75795 after=75535 delta=260`、run2 `before=75535 after=75491 delta=44`（门限 ≤1,024B）；
  两次均 `ENG SELFTEST cases=182 identical=182 mismatch=0 health_fail=0 checks=7 check_fail=0 result=PASS`（**182/182 ×2**）。
- 观测到的 `internal_min` 最低 **74,640B**（≥61,440，余量约 12.9KB）；收尾 `internal_free=75491`，`ENG AUDIO streaming=1 xrun=0`。

### 3.6 收尾状态（硬复位后；`task-5b-restore.txt`、`task-5b-restore-transcript.log`）

- `LIVEHASH 2DC52C3F`（== sweep 入口）；`STORE STATS … autosave=1 autosave_hash=2DC52C3F autosave_writes=0`。
- `ENG MEM internal_free=75843 internal_min=75112`；`FM1 STATUS link=ready … proto=12`（FM-1 全程未拔插）。
- `ENG SNAP playing=0 bpm=132 sel=0`；`STATE SNAP page=0 … set_palette=0 set_dirty=0 set_nvs=0`；`STORE SETTINGS INFO palette=0 … dirty=0`。
- `STORE PROJ LIST` 四槽 EMPTY；32 预置槽 EMPTY；`UI MEM` 14 页注册、仅 PLAY 已建。串口已释放（`fuser /dev/ttyACM0` 空）。

### 3.7 与任务口径的偏差与仍开放项

| 项 | 任务口径 | 本轮实际 | 说明 |
|---|---|---|---|
| 槽 16 | 确认后 `ERASE 16` | 已被修复验证轮擦掉，本任务未发 ERASE | 开工读数 32/32 EMPTY；store ⑨ 以干净入口通过 |
| sweep | 12 条 0 FAIL | 首轮 11/12（`mixer` ⑧ −156B）；同顺序复跑 `mixer` 308/0 | DI-72 已登记的池历史敏感；两轮读数均入库，阈值未放宽，不宣称门禁稳定 |
| 矩阵 | 28 条目，`device-no-link` 大声 SKIP | 27 PASS + **1 SKIP**（`device-no-link`），rc 0 | FM-1 已接 ⇒ 该条目未验证（不是通过） |
| 人眼目检 | — | **OPEN** | 全部截屏只做脚本像素锚点 |
| 30 分钟 soak | 不跑 | 未跑 | 编排侧明文排除 |

## 4. Task 6：整分支终审修复波（固件 HEAD `241fbda`，2026-12-03）

> 范围：评审 agent-343 的单次修复波——I4 `main` 栈余量回归守卫（固件 `241fbda`）、I1/M2/M10 脚本注释与注记更正（`e454645`）、I1/I3/M6/M9/M7 文档同步（本提交）。
> 受测二进制 = `241fbda`（`App version: 241fbda`，无 `-dirty`；ELF SHA256 `8fe794bc0…`）。FM-1 全程接在 USB-A（`link=ready`、proto 12）。
> 顺序：构建 ×2 → 烧录 → 硬复位抓启动日志 → **硬复位 + 30s** → `sys` → `sequence` → `synth` → `sequence`（复跑）→ `synth`（复跑）→ `device`（同一次开机）→ 硬复位取收尾自证。
> 不在范围：30 分钟 soak、其余七条场景与截屏矩阵（本轮未改 UI/固件行为，见 4.3）。

### 4.1 门禁 → 命令 → 证据 → 结果

| 门禁 | 命令 | 证据 | 结果 |
|---|---|---|---|
| 固件构建 | `scripts/build.sh && scripts/build.sh`（增量；`sdkconfig` 已是 4096） | `task-6-build1.log`、`task-6-build2.log` | ✅ rc 0/0；编译警告 **0/0**；pass 1 仅 §5.5 豁免的 kconfig 提示对（build.cmake:631 + project.cmake:765），pass 2 **0 提示** |
| 烧录 / 启动 | `scripts/flash.sh /dev/ttyACM0`；硬复位抓启动日志（读到 `main stack hwm=` 行） | `task-6-flash.log`、`task-6-boot.log` | ✅ **3× `Hash of data verified`**；`App version: 241fbda`；**`main stack hwm=612 bytes`（≥512，I4 回归守卫）**；`UI 就绪: 14 页注册/1 已建`；fatal/abort/backtrace/Guru/stack overflow **0** |
| 离线自测 | `screenshot_matrix.py --selftest`、`soak-selftest.py`、`inject/snapshot-selftest.py`、`screenshot.py --selftest`、`fm1-smoke.py --selftest` | `task-6-{matrix,soak,snapshot,screenshot,fm1-smoke}-selftest.log` | ✅ 5/5 rc 0；matrix `MATRIX 28 条目 / 14 页`（device 两条目的 SKIP 文案判别改为 `needs link=` 前缀）；snapshot 的 scr-wait 用例按新注记断言且禁止「未修」字样 |
| 注入场景（§5.5 `sequence`/`synth` 各复跑一次） | 硬复位 + 30s → `bash scripts/inject/<name>.sh /dev/ttyACM0` | `task-6-sweep-entry.txt`、`task-6-sweep-rc.txt`、`task-6-sweep-summary.txt`、`task-6-<name>[-run2]-{stdout,transcript}.log` | ✅ **6/6 rc 0、0 FAIL、6/6 runner 级 LIVEHASH 入口==出口 `2DC52C3F`、崩溃签名 0**；见 4.2 |
| 收尾自证 | 硬复位 → `STORE LIVEHASH`/`STORE STATS`/`ENG MEM`/`FM1 STATUS`/`STORE SETTINGS INFO`/`UI MEM` | `task-6-restore.txt` | ✅ `LIVEHASH 2DC52C3F` == sweep 入口；`autosave=1 autosave_hash=2DC52C3F`；palette=0 `dirty=0`；`FM1 STATUS link=ready … proto=12`；14 页仅 PLAY 已建；串口已释放 |
| 已排除 | `soak.py --duration 1800` | — | 编排侧明文排除 |

### 4.2 逐场景（runner 级入口/出口 LIVEHASH）

| 场景 | rc | PASS | FAIL | WARN | LIVEHASH 入口 → 出口 | 备注 |
|---|---|---|---|---|---|---|
| `sys` | 0 | 360 | 0 | 0 | `2DC52C3F → 2DC52C3F` | ③ `color-green` 帧通过；`AUD VOL 70` 之后无崩溃；transcript `scr-wait` 注记 14 条（新文案「DI-74 排查口径，根因已修」）。比 Task 5b 的 361 少 **1** 条 = 入口态条件断言 `收口后 SONG 3`（本轮入口槽 3 为空，断言不触发）；其余逐行同 5b（仅版本串/像素数/xrun 计数不同） |
| `sequence` | 0 | 573 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |
| `synth` | 0 | 820 | 0 | 0 | `2DC52C3F → 2DC52C3F` | |
| `sequence`（复跑） | 0 | 573 | 0 | 0 | `2DC52C3F → 2DC52C3F` | 与首轮逐条同数 |
| `synth`（复跑） | 0 | 820 | 0 | 0 | `2DC52C3F → 2DC52C3F` | 与首轮逐条同数 |
| `device` | 0 | 149 | 0 | 0 | `2DC52C3F → 2DC52C3F` | ② STEP↔DEVICE ×10 `48544 → 48536（Δ=−8B）`，单次最大下降 8B（DI-71 同判据第三处，本轮无敏感性表现） |

- 六条 transcript 崩溃签名（`Rebooting`/`rst:0xc`/`stack overflow`/`Guru Meditation`）均 **0**；`sys` 的 6 次复位是场景自身的硬复位步骤（设计内），不是崩溃恢复。
- 入口（`task-6-sweep-entry.txt`，硬复位 + 30s）：`LIVEHASH 2DC52C3F`、`ENG MEM internal_free=75835 internal_min=74844`、`FM1 STATUS link=ready … proto=12`。

### 4.3 逐项落地（评审编号）

| 项 | 落地 |
|---|---|
| I1 | `inject.py`（`SCR_WAIT_S`/`scr_wait_clean`/`capture` 注释、scr-wait 注记）、`snapshot-selftest.py`、`screenshot_matrix.py`、`screenshot.py` 改为「排查口径」；注记不再出现「固件根因未修」；`verification-gates.md` 的 Device 页 / SYS / 注入脚本三行改为「DI-74 已修，`sys` 361/0（5b）/ 360/0（6）」 |
| I2 | `sequence`、`synth` 各复跑一次，两轮 stdout + transcript 均入库（`-run2`） |
| I3 | `device-notes.md` §12 新增「已有构建树不会自动跟进」（须 `rm firmware/sdkconfig`）；`verification-gates.md` 烧录验证行新增「处置」；`deferred-issues.md` DI-2 新增「再现实录」 |
| I4 | `main.c` 在 `sys_selftest_start()` 之后打印 `main stack hwm=<bytes>`；烧录验证门禁加 **≥512B**；实测 **612** |
| M1 | `page_device.c` 两处注释、规格 §「升级提示条件」行、`device.sh` ① 文档/断言文案：升级行判据只含 `need_upgrade` 的协议项，不含版本前缀；5C 对齐（投影结构未动） |
| M2 | 矩阵 SKIP 文案 `needs link=ready（got none: detached or link not established）` / `needs link=none（got ready: FM-1 attached）`；`scripts.md` 同步 |
| M6 | §12「为什么 5B-3 才暴露」改为「两次 HWM 读数不同，差异未二分」；新增「真假溢出怎么分」（真溢出 = panic 报告里的 `ERROR: Stack overflow while saving coprocessor context!`，`port.c:827-833`） |
| M7 | `AGENTS.md` §5.4.1 `UI <…>` 行加 `device`，新增 `UI DEVICE` 一行 |
| M9 | DI-71「参考」加 `device` ②（128B 往返判据第三处） |
| M10 | `screenshot.py` 金丝栏 → 金丝雀 |

### 4.4 与任务口径的偏差与仍开放项

| 项 | 任务口径 | 本轮实际 | 说明 |
|---|---|---|---|
| 构建 | ×2 | 增量 ×2（未 `--clean`、未 `rm sdkconfig`） | `sdkconfig` 自 Task 5b 起已是 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（L1609），本轮只改两处 C 文件；clean 重建的读数见 §3.1 |
| 场景范围 | `sys` ×1、`sequence`/`synth` ×2、`device` ×1 | 6/6 | 其余七条与截屏矩阵未跑：本轮固件改动只有一行日志 + 注释，脚本改动只有文案 |
| 人眼目检 | — | **OPEN** | 截屏只做脚本像素锚点 |
| 30 分钟 soak | 不跑 | 未跑 | 编排侧明文排除 |
| `device-no-link` | SKIP，未验证 | 本轮未跑矩阵 | 需拔 FM-1 的操作员步补证 |

## 5. Task 7：FM-1 未接条件修复波（固件 HEAD `9ce6688`，2026-12-03）

> 范围：FM-1 拔掉后的首跑 `device.sh`（`task-7-device-nolink-stdout.log`，固件 `9f35ae7`，**114 PASS / 32 FAIL**，rc 1：① 8 字段 ×3 处 + 3 条汇总 = 27，④ 四个 `-` 行 = 4，runner 汇总 1）
> 暴露的两个根因的修复与复核。受测二进制 = `9ce6688`（`65616ab` 固件修复 + `9ce6688` 脚本修复；`App version: 9ce6688`，无 `-dirty`；ELF SHA256 `2f3c88b77…`）。
> **FM-1 全程拔掉**（`FM1 STATUS link=none`、`FM1 INFO ERR no_link`）。顺序：离线四项 → 构建 ×2 → 烧录 → 硬复位抓启动日志 → `device.sh` →
> 矩阵 `--pages device` → 硬复位 + 30s 收尾自证。不在范围：30 分钟 soak、已接条件的十一条场景与全矩阵（固件改动只在 INFO 失效时的投影取值、
> 脚本改动只碰 Device 未接帧的像素判据；已接分支读数见 §3–§4）。

### 5.1 根因与修复

| # | 根因 | 修复 | 提交 |
|---|---|---|---|
| 1 | `firmware/main/main.c` `link_provider()` 无条件拷贝 `fm1_session_info_cached()` 的 INFO 八字段；`fm1_session_on_link(false)` 只清 `s_info.valid`、不清结构体（`fm1_session.c:146`）⇒ 未接时 `UI DEVICE` 仍印 `version="FELUCCA SLOOP 2.8.5" nengines=12 p_count=71 … proto=12`，与同行 `info_valid=0` 及 `FM1 STATUS info=no proto=-` 自相矛盾（Device 页把它们藏在 `link`/`info_valid` 之后不显示，console 照印） | INFO 八字段只在 `info.valid` 时拷入，否则留零（空串 / 0）——投影与 `FM1 INFO` 同义；`usb_fm1` 不动；`sloop_state.h` 注释、`console-and-injection.md` / `firmware-map.md` / 规格 §3.1 同步 | `65616ab` |
| 2 | `inject.py` `run_device` ④ 与矩阵 `device-no-link` 对 `-` 行用「UI_TEXT±16 ≥8 px」下限。`page_device.c` `device_draw` 把这四行画在 **UI_TEXT**（默认色；只有 NO LINK 行与 TAB5 行取 `UI_TEXT_DIM`）没错，但 16pt Montserrat 连字符只有一个 4×1 实心核心 ⇒ **4 px** 永远 <8；下限判也没有判别力（真实文字行同样 ≥8，「显示 `-`」无法与「显示陈旧文字」区分） | 墨量带 `inject.DEV_DASH_INK = (2, 64)`：`-` 行须落在带内；**同一帧自证判别力**——stats 真实行 > 上界、TAB5 之后空行 < 下界。矩阵 `ClassCount` 新增 `BAND` 判定（lo ≤ n ≤ hi，上下都判），`device-no-link` 四个 `-` 行各一锚点；`--selftest` 加 BAND 三向判定 + 已晋升未接帧的离线复判 | `9ce6688` |

### 5.2 墨量测量（`task-7-fix-ink-probe.{py,txt}`、`-transcript.log`、`task-7-fix-ink-probe.png`；MONO、FM-1 未接、提交前二进制 `9f35ae7-dirty`）

> 探针二进制已含固件修复、未含脚本修复（两者都尚未提交）；Device 页的 `-` 行只取决于 `link=0`，与固件修复无关。

| 行（y） | 颜色（`page_device.c`） | C_TEXT±16 px | 非底色 px（±2） | 备注 |
|---|---|---|---|---|
| `-` product / iface / version / proto（108 / 144 / 180 / 216） | UI_TEXT | **4** | 14 | 4×1 实心 @ x=49..52、y=行顶+18；抗锯齿边缘 (24,32,32) / (72,80,80) / (56,60,64) |
| stats 真实行（252） | UI_TEXT | **539** | 1601 | `rx=8119 tx=8119 …`；`device.sh` 正式帧计数为 0 ⇒ **415** |
| TAB5 行（288） | UI_TEXT_DIM | 0（dim±16 = 555） | 1538 | 次级色的真实行 |
| TAB5 之后（324） | — | **0** | 0 | 空行 |

- 带 = **2..64**：下界排除空行（0）与单像素噪点；上界离 `-` 16×、离最短真实行 6×。
- 离线复判（`screenshot_matrix.py --selftest`，`_check_anchor_checker`）：对真实未接帧，旧 ≥8 判四行**全红**、新带四行**全中**，stats 539 / TAB5 0 不中；
  合成帧三向（空行 / 4×1 连字符 / 满行）同样成立。

### 5.3 门禁 → 命令 → 证据 → 结果

| 门禁 | 命令 | 证据 | 结果 |
|---|---|---|---|
| 固件构建 | `scripts/build.sh && scripts/build.sh`（增量） | `task-7-fix-build{1,2}.log` | ✅ rc 0/0；编译警告 **0/0**；pass 1 仅 §5.5 豁免的 kconfig 提示对（build.cmake:631 + project.cmake:765），pass 2 **0 提示** |
| 烧录 / 启动 | `scripts/flash.sh /dev/ttyACM0`；硬复位抓启动日志 | `task-7-fix-flash.log`、`task-7-fix-boot.log` | ✅ **3× `Hash of data verified`**；`App version: 9ce6688`、ELF SHA256 `2f3c88b77…`、`UI 就绪: 14 页注册/1 已建`；**`main stack hwm=644 bytes`（≥512）**；fatal/abort/backtrace/Guru/stack overflow **0** |
| `UI DEVICE`（链路断） | console（只读） | `task-7-fix-device-transcript.log`、`task-7-fix-restore.txt` | ✅ `info_valid=0 version="" nengines=0 p_count=0 g_count=0 nstep=0 pe0=0 ntrk=0 proto=0`、`product=- vid=0x0000`；与 `FM1 STATUS … info=no proto=- version=-` / `FM1 INFO ERR no_link` 一致（修复前对照：`task-7-device-nolink-stdout.log` L21–28） |
| 注入 `device.sh`（**FM-1 未接**） | 硬复位后 `bash scripts/inject/device.sh /dev/ttyACM0` | `task-7-fix-device-{stdout,transcript}.log`、`task-7-fix-device.png` | ✅ rc 0：**148 PASS / 0 FAIL**（首跑 114/32）。① 链路条件判定 **no-link**、`UI DEVICE` 投影逐字段一致（不符 0 项）、未接四条全中；④ 色点 / NO LINK 行 dim、**四个 `-` 行 C_TEXT±16 墨 4（带 2..64）**、**判别力：stats 真实行墨 415 > 64、TAB5 之后空行墨 0 < 2**、TAB5 行 dim、升级行缺席（error 0）、之后为底色；⑤ LIVEHASH `2DC52C3F` 入口==出口；transcript 崩溃签名 0 |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages device` | `task-7-fix-matrix-device-stdout.log`、`task-7-fix-matrix-device/` | ✅ rc 0：**`device-no-link` PASS**（11 锚点：页签两枚、色点 dim、NO LINK 行、**四个 `-` 行 `text band` 各 4（2..64）**、TAB5 dim、error 缺席；条目后 LIVEHASH `2DC52C3F` == 归一起点）；**`device-connected` SKIP**（`[SKIP] … needs link=ready（got none: none = detached or link not established） — 条目未验证（硬件前提不满足；不是通过）`，CSV `verdict=SKIP`）；收口 LIVEHASH `2DC52C3F` == 起点、autosave 回 on |
| 离线自测 | `screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py`、`fm1-smoke.py --selftest`、`screenshot.py --selftest` | `task-7-fix-{matrix,snapshot,fm1-smoke,screenshot}-selftest.log` | ✅ 4/4 rc 0；matrix selftest `MATRIX 28 条目 / 14 页` + `BAND 锚点三向判定；未接设备帧离线复判 device-no-link.png × 1`（§5.2 的帧入库后复跑） |
| 收尾自证 | 硬复位 + 30s → `STORE LIVEHASH` / `STORE STATS` / `ENG MEM` / `FM1 STATUS` / `FM1 INFO` / `UI DEVICE` / `ENG SNAP` / `STATE SNAP` / `STORE SETTINGS INFO` / `STORE PROJ LIST` / `UI MEM` | `task-7-fix-restore.txt`、`task-7-fix-restore-transcript.log` | ✅ `LIVEHASH 2DC52C3F`（== §3–§4 的入口）；autosave on `autosave_hash=2DC52C3F`；palette=0 `dirty=0`；四工程槽 EMPTY；14 页仅 PLAY 已建；`ENG MEM internal_free=76403`；FM-1 仍未接；串口已释放（`fuser` 空） |
| 已排除 | `soak.py --duration 1800` | — | 编排侧明文排除 |

- 脚本修复提交前曾在提交前二进制（`9f35ae7-dirty`，已含固件修复）上试跑一轮 `device.sh`（148/0）与 `--pages device`（no-link PASS / connected SKIP）；正式读数取自 `9ce6688`。
- 首跑失败的 stdout 原样入库（`task-7-device-nolink-stdout.log`，未改）；修复后的对照见 `task-7-fix-device-stdout.log`。

### 5.4 与任务口径的偏差与仍开放项

| 项 | 任务口径 | 本轮实际 | 说明 |
|---|---|---|---|
| 构建 | `build.sh && build.sh` | 增量 ×2（未 `--clean`、未 `rm sdkconfig`） | `sdkconfig` 自 Task 5b 起已是 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`；本轮 `firmware/` 只改 `main.c` 一处 + `sloop_state.h` 注释 |
| `-` 行颜色 | 「likely `UI_TEXT_DIM`」 | **UI_TEXT**（正常文本色） | `page_device.c` `device_draw`：只有 NO LINK 行与 TAB5 行取 dim；探针颜色本来正确，错的是阈值（下限 8 > 实测 4，且无上界） |
| 断言计数 | — | 未接 148 / 已接 149 | 未接分支 ④ 多 2 条判别力断言；① 条件断言少 1 条、升级判据少 1 条（仅已接且 info 有效时触发） |
| `device-connected` | SKIP | SKIP（**未验证**） | 需接回 FM-1 的操作员步；已接读数见 §3–§4（固件改动对已接投影无影响：`info.valid` 时的拷贝路径不变） |
| 人眼目检 | — | **OPEN** | 执行 agent 无图像输入能力；两帧只做脚本像素锚点 |
| 30 分钟 soak | 不跑 | 未跑 | 编排侧明文排除 |

## 6. Task 9：最终固件的 FM-1 已接条件全矩阵（固件 HEAD `152f00c`，2026-12-03）

> 范围：合并前最后一道门禁——最终固件此前只在 FM-1 **未接**条件下跑过（§5），已接全矩阵跑在 `2f6444a`（§3）、终审修复波只复跑五条（§4）。
> 受测二进制 = `152f00c`（`9ce6688` 之后只有证据与 docs：`git diff 9ce6688..152f00c -- firmware/ scripts/` 为空；`App version: 152f00c`，无 `-dirty`；ELF SHA256 `12e964871…`）。
> **FM-1 全程接在 USB-A**（`FM1 STATUS link=ready … proto=12`，未拔插、未操作）。顺序：构建 ×3 → host 八套 + 离线五项 → 烧录 → 硬复位抓启动日志 →
> **硬复位 + 30s，`sound` 首跑** → 其余十一条同一次开机 → 全矩阵 → `selftest-heap` → 硬复位取收尾自证。不在范围：30 分钟 soak（Task 8 已跑）、`fm1-smoke.py` 真机步骤（编排 + 操作员）。
> **入口状态注意**：本任务的设备入口 = Task 8 soak 的出口（DI-75）：`LIVEHASH 60F6F1F0`、**sel=1**（含 soak 写入的非规范步 / 锁 / 鼓 lane 内容），不是 §3–§5 的 `2DC52C3F`。

### 6.1 门禁 → 命令 → 证据 → 结果

| 门禁 | 命令 | 证据 | 结果 |
|---|---|---|---|
| 固件构建 | `scripts/build.sh --clean && scripts/build.sh && scripts/build.sh`（先 `rm sdkconfig` 让其从 defaults 重生成） | `task-9-build.txt`、`task-9-build{1,2,3}.log` | ✅ rc 0/0/0；编译警告 **0/0/0**；pass 1 仅 §5.5 豁免的 kconfig 提示对（build.cmake:631 + project.cmake:765），passes 2/3 **0 提示**；重生成的 `sdkconfig` 与开工副本 **逐字节相同**，`CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（L1609）+ 别名 `CONFIG_MAIN_TASK_STACK_SIZE=4096`（L3480）；`project_version` / ELF 内 `152f00c`（无 `-dirty`） |
| host 八套 | `scripts/{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.sh` | `task-9-host-summary.txt`、`task-9-<suite>-test.log` | ✅ 8/8 rc 0：host `ALL HOST TESTS PASSED (subset)`（182 golden 0 changed / 0 gone、CPU 超预算 0）、state **49 passed / 0 failed**、knob 16/16、sound 4/4、seq(persist) PASS、synth PASS、editor-proto **6/6**、usb-fm1 **5/5** |
| 离线自测 | `soak-selftest.py`、`screenshot.py --selftest`、`screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py`、`fm1-smoke.py --selftest` | `task-9-{soak,screenshot,matrix,snapshot,fm1-smoke}-selftest.log` | ✅ 5/5 rc 0；matrix selftest `MATRIX 28 条目 / 14 页`（`fm1-smoke.py` 只跑 `--selftest`，真机步骤不在本任务） |
| 烧录 / 启动 | `scripts/flash.sh /dev/ttyACM0`；硬复位抓启动日志 | `task-9-flash.log`、`task-9-boot.log`、`task-9-boot-readings.txt` | ✅ **3× `Hash of data verified`**；`App version: 152f00c`、ELF SHA256 `12e964871…`、`UI 就绪: 14 页注册/1 已建`；**`main stack hwm=612 bytes`（≥512）**；fatal/abort/backtrace/Guru/stack overflow **0**；开机后 `FM1 STATUS link=ready … proto=12` |
| 注入场景 ×12（复位锚定顺序） | 硬复位 + 30s → `bash scripts/inject/<name>.sh /dev/ttyACM0`（顺序见 6.2） | `task-9-sweep-entry.txt`、`task-9-sweep-summary.txt`、`task-9-sweep-rc.txt`、`task-9-<name>-{stdout,transcript}.log` | ✅ **12/12 rc 0、0 FAIL、崩溃签名 0、无池 flake（无需复跑）**：首轮合计 **5,559 PASS / 0 FAIL / 1 WARN**；runner 级 LIVEHASH 入口==出口 **11/12**（`store` 为 DI-68 WARN：入口 `60F6F1F0` → 出口 `2533129E`，见 6.3）；其后十条以 `2533129E` 入口==出口 |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `task-9-matrix-stdout.log`、`task-9-matrix-full-transcript.log`、`task-9-matrix-full/` | ✅ rc 0：**27/28 条目 PASS / 0 FAIL、锚点 143、复位重试 0**（424 PASS）；**`device-connected` PASS（8 锚点）**、`device-no-link` **大声 SKIP**（`needs link=none（got ready: FM-1 attached）`，CSV `verdict=SKIP`，**不是通过**）；逐条目 `LIVEHASH 2DC52C3F == 归一起点`，收口 `LIVEHASH 2533129E == 起点`、autosave 回 on、联系表 10 张；见 6.4 |
| 自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | `task-9-selftest-heap.txt`、`task-9-selftest-heap-transcript.log` | ✅ rc 0（323s）：**182/182 ×2**，Δ=260/44B，`internal_min` 最低 **74,640B**（≥61,440）；见 6.5 |
| 收尾自证 | 硬复位 + 30s → `STORE LIVEHASH` / `ENG MEM` / `FM1 STATUS` / `STORE STATS` / `STORE SETTINGS INFO` / `ENG SNAP` / `STATE SNAP` / `STORE PROJ LIST` / `STORE PRESET LIST` / `UI MEM` | `task-9-restore.txt`、`task-9-restore-transcript.log` | ⚠️ `LIVEHASH 2533129E`（sel=1）**≠ 入口 `60F6F1F0`**（差异 = `store` 的 DI-68 漂移，见 6.3）；其余全部回到入口值：autosave on（`autosave_hash=2533129E autosave_writes=0`）、palette=0 `dirty=0`、四工程槽 EMPTY、32 预置槽 EMPTY、14 页仅 PLAY 已建、FM-1 ready；串口已释放；见 6.6 |
| 已排除 | `soak.py --duration 1800`；`fm1-smoke.py` 真机步骤 | — | 编排侧明文排除（soak 见 Task 8；冒烟由编排 + 操作员执行） |

### 6.2 执行顺序（照流水）

1. 备份并删除 `sdkconfig` → `build.sh --clean` → `build.sh` ×2（rc 0/0/0）→ 烧录（3× Hash verified）→ 硬复位抓启动日志（`App version: 152f00c`、`main stack hwm=612`）。
2. host 八套 + 离线五项（13/13 rc 0）。
3. **硬复位 + 30s**（07:19:06），入口读数（`task-9-sweep-entry.txt`）：`LIVEHASH 60F6F1F0`、`ENG SNAP sel=1`、`ENG MEM internal_free=75835 internal_min=74844`、`FM1 STATUS link=ready … proto=12`、`PRESET COUNT used=0`。
4. `sound` → `mixer` → `device` → `nav` → `params` → `store` → `song` → `sys` → `sequence` → `synth` → `step_edit` → `transport`（07:19:42–08:16:50，**同一次开机、无复位、无崩溃**）。
5. 全矩阵（08:17:21–08:28:30）→ `selftest-heap`（08:28:56 起 323s）→ 硬复位 + 30s 取收尾自证。

### 6.3 逐场景（runner 级入口/出口 LIVEHASH）

| 场景 | rc | PASS | FAIL | WARN | LIVEHASH 入口 → 出口 | 备注 |
|---|---|---|---|---|---|---|
| `sound` | 0 | 430 | 0 | 0 | `60F6F1F0 → 60F6F1F0` | ⑪ SOUND↔STEP 10 次往返 `42032 → 41920（Δ=−112B）`，单次最大下降 72B；首跑通过 |
| `mixer` | 0 | 308 | 0 | 0 | `60F6F1F0 → 60F6F1F0` | ⑧ STEP↔MIXER 10 次往返 `41896 → 41824（Δ=−72B）`，单次最大下降 80B；首跑通过（无 DI-72 flake） |
| `device` | 0 | 149 | 0 | 0 | `60F6F1F0 → 60F6F1F0` | FM-1 已接分支（`UI DEVICE` 投影 == `FM1 STATUS/INFO/EVENTS`）；② STEP↔DEVICE ×10 `49164 → 49168（Δ=+4B）`；④ 像素锚点全中（CONNECTED 行 246、product 275、iface 435、version 355、proto 859、升级行缺席） |
| `nav` | 0 | 561 | 0 | 0 | `60F6F1F0 → 60F6F1F0` | |
| `params` | 0 | 402 | 0 | 0 | `60F6F1F0 → 60F6F1F0` | |
| `store` | 0 | 937 | 0 | **1** | `60F6F1F0 → 2533129E`（**DI-68 WARN**） | 断言全过、⑨ 通过；runner 级 WARN = `LIVEHASH 残余漂移（DI-68）：入口 60F6F1F0 != 出口 2533129E`。**原因**：入口工程是 Task 8 soak 的出口（DI-75：soak 写过非规范步 / 锁 / 鼓 lane），而 store ⑭ 的旧格式 fixture LOAD 会整份替换步内容、DI-68 没有通用的写回通道 ⇒ soak 写入的步内容回不去（§3 的入口 `2DC52C3F` 是规范内容，故 5b 无 WARN） |
| `song` | 0 | 359 | 0 | 0 | `2533129E → 2533129E` | |
| `sys` | 0 | 361 | 0 | 0 | `2533129E → 2533129E` | ③ `color-green` 帧通过；`AUD VOL 70` 之后无崩溃（DI-74 修复点）；transcript `scr-wait` 注记 14 条 |
| `sequence` | 0 | 573 | 0 | 0 | `2533129E → 2533129E` | |
| `synth` | 0 | 820 | 0 | 0 | `2533129E → 2533129E` | |
| `step_edit` | 0 | 336 | 0 | 0 | `2533129E → 2533129E` | |
| `transport` | 0 | 323 | 0 | 0 | `2533129E → 2533129E` | |

- 十二条合计 **5,559 PASS / 0 FAIL / 1 WARN**（与 §3 复跑后的总数相同）；`RETRY` 0；十二条 transcript 崩溃签名（`Rebooting`/`rst:0xc`/`stack overflow`/Guru）均 **0**（`sys` 的 6 次复位是场景自身的 esptool 硬复位步骤，设计内）。
- 三处池往返判据（DI-71/72 口径）首跑全部通过：sound ⑪ −112B、mixer ⑧ −72B、device ② +4B——**本轮未触发 flake、未复跑**；不据此宣称门禁稳定（DI-72 原文）。
- PASS 数与 §3（`2f6444a`）逐条相同（sound 430 / mixer 308 / device 149 / nav 561 / params 402 / store 937 / song 359 / sys 361 / sequence 573 / synth 820 / step_edit 336 / transport 323）。

### 6.4 截屏矩阵（`task-9-matrix-stdout.log`、`task-9-matrix-full-transcript.log`、`task-9-matrix-full/`）

- **rc 0**：27/28 条目 PASS / 0 FAIL、**锚点 143 个**、**截屏复位重试 0**、424 PASS；逐条目 `LIVEHASH 2DC52C3F == 归一起点`（矩阵括号把选轨归一到 0——即出口工程在 sel=0 时与 §3 的入口 `2DC52C3F` 同 hash），收口 `LIVEHASH 2533129E == 起点`、autosave 回 on。
- **`device-connected` PASS**：落地页 19、8 锚点全中（页签两枚、色点、CONNECTED 行 accent 246 ≥80、proto 行 text 859 ≥40、TAB5 行 text_dim 606 ≥40、升级行 error 缺席 0）。
- **`device-no-link` = SKIP**（`[SKIP] device-no-link: needs link=none（got ready: FM-1 attached） — 条目未验证（硬件前提不满足；不是通过）`，CSV `verdict=SKIP`、anchors 0）。该条目在未接条件下的 PASS 读数见 §5（同一 `firmware/`）。
- `system-selftest`（SELFTEST chip 路径）完整通过；27 张 PNG + 10 张联系表 + `matrix.csv`/`matrix.log` 已晋升。人眼读图仍 OPEN。

### 6.5 自检堆（`task-9-selftest-heap.txt`、`task-9-selftest-heap-transcript.log`）

- ✅ rc 0（323s）：run1 `before=75795 after=75535 delta=260`、run2 `before=75535 after=75491 delta=44`（门限 ≤1,024B）；
  两次均 `ENG SELFTEST cases=182 identical=182 mismatch=0 health_fail=0 checks=7 check_fail=0 result=PASS`（**182/182 ×2**）。
- 观测到的 `internal_min` 最低 **74,640B**（≥61,440，余量约 12.9KB）；开机 `internal_free=75855`，收尾 `75491`。

### 6.6 收尾状态（硬复位 + 30s 后；`task-9-restore.txt`、`task-9-restore-transcript.log`）

- `LIVEHASH 2533129E`；`STORE STATS … autosave=1 autosave_hash=2533129E autosave_writes=0`；`ENG SNAP playing=0 bpm=132 sel=1`；`STATE SNAP page=0 … selected_track=1 … set_palette=0 set_dirty=0`。
- `ENG MEM internal_free=75835 internal_min=74844`；`FM1 STATUS link=ready … proto=12`（FM-1 全程未拔插）。
- `STORE SETTINGS INFO palette=0 … dirty=0`；`STORE PROJ LIST` 四槽 EMPTY；`PRESET COUNT used=0 total=32`；`UI MEM registered=14 built=1 sum_est=124928`。串口已释放（`fuser /dev/ttyACM0` 空）。
- **⚠️ 入口工程未还原**：入口 `60F6F1F0`（Task 8 soak 的出口，sel=1，含 soak 写入的步内容）→ 出口 `2533129E`（sel=1）。差异只来自 `store` 的 DI-68 漂移（6.3）；
  入口工程只存在于 autosave、没有任何槽 / 快照保存它，**无法 LOAD 回去**。出口工程在选轨归 0 时 hash = `2DC52C3F`（矩阵归一起点），即 §3–§5 的规范入口内容。
  **下次以本设备为入口的任务须知：入口工程现为 `2533129E`（sel=1）。**

### 6.7 与任务口径的偏差与仍开放项

| 项 | 任务口径 | 本轮实际 | 说明 |
|---|---|---|---|
| 池 flake | sound ⑪ / mixer ⑧ / device ② 若 flake 则同顺序复跑一次并报两轮 | 未触发（−112B / −72B / +4B 首跑通过） | 无复跑读数 |
| `store` | 0 FAIL；DI-68 WARN 允许 | 937/0/1 WARN，rc 0 | WARN 的来由 = 入口为 soak 出口（DI-75 × DI-68），见 6.3 |
| 入口状态 | 留在入口 | **工程 `60F6F1F0` → `2533129E`**（仅 store DI-68 漂移）；其余入口值全部还原 | §6.6；不可还原 |
| `device-no-link` | SKIP，未验证 | SKIP | FM-1 已接 ⇒ 未验证（不是通过）；未接读数见 §5 |
| 人眼目检 | — | **OPEN** | 全部截屏只做脚本像素锚点 |
| 30 分钟 soak / `fm1-smoke.py` | 不跑 | 未跑 | 编排侧明文排除 |
