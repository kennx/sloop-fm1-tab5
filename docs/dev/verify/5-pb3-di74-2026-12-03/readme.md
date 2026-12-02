# 5B-3 DI-74 根因与修复证据包（docs/dev/verify/5-pb3-di74-2026-12-03）

> 阶段 5 / 5B-3：`AUD VOL` 后 `main` 任务「stack overflow」崩溃（`sys` ③ / `store` ⑨ 红的真因）。
> 设备 Tab5 `/dev/ttyACM0`，ESP-IDF 5.5.5，target `esp32p4`；FM-1 全程接在 USB-A，未拔插。
> 起点固件 `04a6cec`（= `ef2e9e5` 的 firmware）；dev 对照 `4a0c4cc`。判据 AGENTS §5.5；机制全文见
> `docs/dev/device-notes.md` §12。

## 1. 结论

| 问题 | 结论 |
|---|---|
| 写者 | 不是内存越界。FreeRTOS RISC-V port 的惰性 FPU 换主：`portasm.S rtos_save_fpu_coproc` → `port.c pxPortUpdateCoprocOwner()` → `pxPortGetCoprocArea(前一个持有者, allocate=true, FPU)` 在**前一个持有者 `main`** 的栈底切 132B FPU 保存区并执行 `task->pxDummy6 = sa_allocator`（`pxDummy6` ≡ `TCB_t.pxStack`） |
| 触发 | console 任务第一条浮点指令：`AUD VOL` → `sloop_hal_settings_set_volume` → `esp_codec_dev_set_out_vol` → `_get_vol_db`（`main` 开机在 `sloop_hal_audio_init` 同一路径成为 core0 的 FPU 持有者） |
| 崩溃 | `main->pxStack` 从 `0x4ff263bc` 推进到 `0x4ff26440`（+`sizeof(RvFPUSaveArea)`=132）；`main` 栈高水位恰为 132B < 132+16，`taskCHECK_FOR_STACK_OVERFLOW` 读新 `pxStack[0..3]` 得真实帧数据 ⇒ 下一次切出 `main`（10s 唤醒）误报 → `esp_system_abort` |
| SCR 是否需要 | **不需要**：只发 `AUD VOL 70`、不碰 SCR，`main` 在下一次唤醒必崩（HEAD 3/3 + 复现探针 2/2） |
| dev 是否复现 | **不复现**（0/2）：dev `main` 高水位 228B，推进后仍有 96B 填充，canary 读到 `0xa5`；5B-3 把 `main` init 栈余量压到 132B 才暴露 |
| 修复 | `firmware/sdkconfig.defaults` `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（原 3584） |

## 2. Phase 1 证据

- **回溯**（`phase1-vol-wait15.txt` 的原始 `.bin`，ELF `82680e4c7` = `04a6cec` 构建）：
  `MEPC 0x4ff0a66c panic_abort (panic.c:491)` ← `RA 0x4ff0a61e esp_vApplicationTickHook (freertos_hooks.c:31，即 port.c:670 vApplicationStackOverflowHook 内联归属)` ← 栈内 `0x4ff0e2f4 vTaskSwitchContext (tasks.c:3709 taskCHECK_FOR_STACK_OVERFLOW)` ← `0x4ff0d65a restore_stack_pointer / 0x4ff0d64e context_switch_requested (portasm.S)`。
  **无应用层 Backtrace**：`SP 0x4ff1cd50` 落在 `.bss` 的 `xIsrStack[0]`（`0x4ff1c7e0`+1536），「Stack memory」是 ISR 栈的基本回溯——`main` 栈是堆块，转储里没有它。
- **SCR 不需要**：`phase1-vol-wait15.txt`（AUD VOL 70 → 15s 原始读，无 SCR）`+44.98s panic`（命令在 +35.3s）；`volpoll.txt`（`STATE SNAP` 0.25s 轮询）、`volmem.txt`（`ENG MEM` 轮询）同一时刻崩——检测点恒为 `main` 的下一次唤醒。
- **dev 对照**：`phase1-dev-4a0c4cc-vol.txt`、`-vol2.txt`（同一探针，dev 固件 `04a6cec-dirty` = `git checkout 4a0c4cc -- firmware third_party` 构建）：15s 不崩、SCR `ok=True`。dev `main` 高水位实测 **228**（临时 `ESP_LOGI(uxTaskGetStackHighWaterMark(NULL))` 构建，`phase1-dev-4a0c4cc-main-hwm228.bin`）；HEAD **132**（`phase3-tcb-hwm132-bisect-i2ctx.bin` 里 `DIAG TCB … hwm=132`）。

## 3. Phase 2/3（全部为临时 instrumentation，已全部撤除；`git status` 不含任何 DIAG 代码）

| 实验 | 结果 |
|---|---|
| `DIAG` 读 `main` TCB（`xTaskGetCurrentTaskHandle` 保存的句柄；`phase3-tcb-before-after.bin`） | `AUD VOL 70` 后 **+0.12s** `pxStack(off48)` `4ff263bc → 4ff26440`；`hwm 132 → 0`；其余字段（`pxTopOfStack 4ff27260`、表项、名字 `main`）不变 |
| 硬件 watchpoint 自测（`phase3-watchpoint-selftest-core{0,1}.bin`） | core0 任务态 store 到被监听字 → `Guru Meditation Error: Core 0 panic'ed (Breakpoint)`，`MTVAL=0x4ff273f0`（`phase3-watchpoint-selftest-core0.bin`）；core1 由 pin 到 core1 的任务 arm+store 同样触发（`phase3-watchpoint-selftest-core1.bin`）；+30s 从 console 再 store 仍触发（触发器不会被运行时清掉） |
| watchpoint 监听 `main` 栈底 canary（3×4B，两核）| 崩溃照旧、**不触发** ⇒ canary 字节没有 CPU store 写过 |
| watchpoint 监听 `TCB->pxStack`（两核） | `pxStack` 照旧被改、**不触发** |
| GPIO16 电平中断 ISR 内 store 到被监听字（`phase3-isr-store-no-trap.bin`） | `isr_hits=1`、**不触发** ⇒ ISR 内的 store 对 trigger 不可见（`tcontrol.MTE` 在中断入口清零）⇒ 写者是中断上下文 |
| 逐命令二分（每次复位后 `pxStack` 前后对照） | 改：`AUD VOL 70`、`esp_codec_dev_set_out_vol(codec,70)`（console 任务，core0）；不改：`DISP BRIGHT`（同样 `mark_dirty`→NVS 延迟写）、`AUD OUT`、`PARAM`、`KBD RGB`、`AUD REG`（同总线 I2C 读）、裸 `i2c_master_transmit`（1 次/2 次连发，rc=0）、`i2c_master_transmit_receive`、同样打印但不调 codec 的伪命令、`ENG AUDIO OFF` 后再 `AUD VOL`；**同一 codec 调用放到 core1 任务不改**（core0 的持有者才是 `main`） |
| 值的算术 | `pxStack_new = pxStack_old + sizeof(RvFPUSaveArea)`；`rvruntime-frames.h`：32 个 f 寄存器 + fcsr = 132 = 0x84；`0x4ff263bc + 0x84 = 0x4ff26440` 逐字节吻合 |

排除项：`state_link_t`/`app_state_t` 无按旧尺寸的拷贝（`state_get_copy` 是 `*out = s_state`，`link_provider` 整结构体写入）；I2C 驱动（FIFO 中断式、无 DMA，ISR 只写显式 RX 缓冲）；NVS 延迟写（`DISP BRIGHT` 同路径不触发）；`lv_global`（dev/HEAD 都是 `.bss` 末项）；多核 L1 D-cache 单一（读数不可能是陈旧行）；PMP（entry 0–9 已被 IDF 锁为 DRAM RW，无法插入 deny）。

## 4. Phase 4 修复与验证

| 项 | 结果 | 证据 |
|---|---|---|
| 复现探针（修复前，HEAD） | `di74-probe.py` **2/2 崩**（rc 1） | `task-red-run1.{txt,bin}`、`task-red-run2.txt`、`head-red-build.log`、`head-red-flash.log` |
| 修复 | `sdkconfig.defaults` +`CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`；`rm sdkconfig` 从 defaults 重生成，diff 只有该符号（及别名 `CONFIG_MAIN_TASK_STACK_SIZE`） | `fix-build1.log`、`fix-build2.log`（exit 0，**0 警告**） |
| 烧录 | `Hash of data verified` ×3 | `fix-flash.log` |
| 复现探针（修复后） | **10/10 不崩**（rc 0） | `fix-probe-10x.txt` |
| `sys.sh` | 见 §5 | `fix-sys-stdout.log` |
| `store.sh` | 见 §5 | `fix-store-stdout.log` |
| host 八套 | 见 §5 | `fix-host-summary.txt`、`fix-*-test.log` |

## 5. 门禁结果（修复验证轮，固件 = `631030b` 的 defaults 在 `04a6cec` 工作树上构建，`App version: 04a6cec-dirty`）

| 门禁 | 结果 | 证据 |
|---|---|---|
| 构建 | rc 0，0 警告（`sdkconfig` 从 defaults 重生成） | `fix-build1.log`、`fix-build2.log` |
| 烧录 | `Hash of data verified` ×3 | `fix-flash.log` |
| 复现探针 | 修复前 2/2 崩 → 修复后 **10/10 不崩** | `task-red-run{1,2}.txt`、`fix-probe-10x.txt` |
| `sys.sh` | ✅ **361 / 0**，`LIVEHASH F7B284EA == F7B284EA`（③ `color-green` 帧通过） | `fix-sys-stdout.log` |
| `store.sh` | ⚠️ 933 PASS / **3 FAIL** / 1 WARN——三条红全部是入口的**预置槽 16 残留**（Task 5a 崩溃轮 ⑨ 的 `SAVE 16`）让「归一后 LIST 无 USED / COUNT used=0 / used=1」失配；⑨ 本身的 `收口 ERASE 16` 已把残留擦掉；崩溃点 `LOAD 16 0` 之后全部通过；1 WARN = DI-68 残余漂移 `F7B284EA → 2DC52C3F` | `fix-store-stdout.log`（残留溯源见 `../5-pb3-2026-12-02/task-5b-preset16.txt`） |
| host 八套 | 8/8 rc 0 | `fix-host-summary.txt`、`fix-*-test.log` |

**修复后全矩阵**（HEAD `2f6444a`，含 `store` 937/0、`sys` 361/0、矩阵、堆）见 `../5-pb3-2026-12-02/readme.md` §3（Task 5b）。
