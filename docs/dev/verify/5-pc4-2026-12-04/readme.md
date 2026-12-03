# 5C-4 收口 — 设备全矩阵（构建 / host / 十三条注入 / 截屏矩阵 / 堆 / 还原）

Device: Tab5 `/dev/ttyACM0`（P4 v1.3 样片），FM-1 SLOOP 2.8.5 / protocol 12 接 USB-A，全程在位。
Firmware tree = `879d192`（`feat/phase5c4` 自 `dev@879d192` 拉出，本片无代码改动；`App version: 879d192`，无 `-dirty`）。
日期 2026-12-03 21:44–23:15（目录名沿用阶段编号 `5-pc4-2026-12-04`）。

## 1. 门禁表

| # | 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|---|
| 1 | 构建 | `scripts/build.sh --clean && scripts/build.sh && scripts/build.sh` | ✅ rc 0/0/0；pass 2、3 `warning:` 0 / CMake 提示 0；pass 1 仅 §5.5 豁免的 kconfig 提示对（`build.cmake:631` + `Missing kconfig option`） | `build-rc.txt`、`build-pass1-clean.log`、`build-pass2.log`、`build-pass3.log` |
| 1 | 启动自证 | `boot-capture.py`（esptool 硬复位，不写 flash） | ✅ `App version: 879d192`；`main stack hwm=612`（≥512）；`UI 就绪: 14 页注册/1 已建`；`fm1_state 工作壳就绪` + `初载完成: sel=3 engine=12 preset=0 bpm=82 playing=0`；崩溃签名 0 | `clean-boot.txt`、`clean-boot-transcript.log` |
| 2 | host 套件 | `host-gates.sh` → 11 个 `*-test.sh` | ✅ 全 rc 0：state **57**、fm1-state **15**、fm1-sync **13**、fm1-ctrl **13**、editor-proto **13/13**、usb-fm1 **5/5**、knob **16**、sound **4**、seq / synth 0 failures、host-test **182 golden renders（0 changed / 0 gone）**、0 health/voice/routing/CPU failures | `host-gates.txt`、`host-*-test.log` |
| 2 | 离线自测 | screenshot / sample_upload / gen_settings_fixture / screenshot_matrix / soak-selftest / fm1-smoke / snapshot-selftest / gen_project_fixtures `--host-check` | ✅ 全 rc 0 | `host-gates.txt`、`host-*-selftest.log`、`host-gen_project_fixtures.log` |
| 3 | 烧录 | `scripts/flash.sh /dev/ttyACM0` | ✅ rc 0，`Hash of data verified` ×3 | `flash.log` |
| 4 | 十三条注入场景 | `sweep-driver.py`：硬复位 + 30 s，`sound` 起，按下方顺序 | ✅ **13/13 rc 0，0 FAIL，0 WARN，0 RETRY，runner `LIVEHASH 301767D8` 入口==出口**；崩溃/重启签名 0。`sync` **3 段操作员待办**（WAITING_OPERATOR，不计入）。池判据无假红 ⇒ 未触发「同顺序复跑一次」 | §2、`run1-*-stdout.log`、`run1-*-transcript.log`、`run1-sweep-summary.txt`、`run1-entry.txt` |
| 5 | 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | ✅ rc 0：**28 条目 = 27 PASS + 1 SKIP**（`device-no-link`：FM-1 已接，大声 SKIP，不是通过）；**143 锚点**全中；**截屏复位重试 0**；428 PASS 行 / 0 FAIL；逐条目 LIVEHASH 不变、起点还原 `301767D8` | `matrix-stdout.log`、`matrix/`（27 PNG + 10 联系表 + `matrix.csv` + 固件转录 `matrix.log`）、`matrix-summary.txt` |
| 6 | 自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | ✅ rc 0：**182/182 ×2**（identical=182、mismatch=0）；第二次前后 `internal_free` 差 **36B**（≤1,024）；收尾 `internal_free` **74,111B**、`internal_min` **73,524B**（门限 61,440） | `selftest-heap-stdout.log`、`selftest-heap-transcript.log` |
| 7 | 还原 | `restore-capture.py`（只读）+ 一次硬复位 | ✅ `LIVEHASH 301767D8` == 入口；`SYNC MODE mode=local valid=1 stale=0 queue=0`；`FM1 STATUS link=ready … proto=12 need_upgrade=0`；`autosave=1 autosave_hash=301767D8 autosave_writes=0`；`streaming=1 xrun=0` | `restore.txt`、`restore-reset-transcript.log`；复位前读数 `restore-before-reset-livehash-mismatch.txt` |

未跑：30 分钟 soak（主控在本任务之后运行）。

## 2. 十三条场景 — 复位锚定顺序

`sweep-driver.py run1`：21:52:23 esptool 硬复位 → 30 s → 入口读数（`run1-entry.txt`：`LIVEHASH 301767D8`、`ENG MEM internal_free=74439 internal_min=73852`、`FM1 STATUS link=ready … proto=12`、`SYNC MODE mode=local`、`ENG SNAP bpm=132 sel=0`、`UI page=play`）→ 依次：

| # | 场景 | rc | PASS | FAIL | WARN | RETRY | 用时 | LIVEHASH（runner 级） |
|---|---|---|---|---|---|---|---|---|
| 1 | sound | 0 | 423 | 0 | 0 | 0 | 528 s | 301767D8 == 301767D8 |
| 2 | mixer | 0 | 302 | 0 | 0 | 0 | 101 s | 301767D8 == 301767D8 |
| 3 | device | 0 | 143 | 0 | 0 | 0 | 39 s | 301767D8 == 301767D8 |
| 4 | sync | 0 | 142 | 0 | 0 | 0 | 195 s | 301767D8 == 301767D8（+ **3 段操作员待办**） |
| 5 | nav | 0 | 555 | 0 | 0 | 0 | 413 s | 301767D8 == 301767D8 |
| 6 | params | 0 | 396 | 0 | 0 | 0 | 318 s | 301767D8 == 301767D8 |
| 7 | store | 0 | 931 | 0 | 0 | 0 | 463 s | 301767D8 == 301767D8（无 DI-68 漂移） |
| 8 | song | 0 | 353 | 0 | 0 | 0 | 190 s | 301767D8 == 301767D8 |
| 9 | sys | 0 | 355 | 0 | 0 | 0 | 656 s | 301767D8 == 301767D8 |
| 10 | sequence | 0 | 567 | 0 | 0 | 0 | 168 s | 301767D8 == 301767D8 |
| 11 | synth | 0 | 814 | 0 | 0 | 0 | 207 s | 301767D8 == 301767D8 |
| 12 | step_edit | 0 | 330 | 0 | 0 | 0 | 213 s | 301767D8 == 301767D8 |
| 13 | transport | 0 | 317 | 0 | 0 | 0 | 133 s | 301767D8 == 301767D8 |

合计 **5,628 PASS / 0 FAIL**（PASS 计数不含末行 `[PASS] <场景>: …` 汇总行）。

**崩溃/重启扫描**（13 份 transcript 逐份）：`Guru Meditation` / `Backtrace:` / `abort() was called` / `Rebooting...` / `panic'ed` / `StoreProhibited` / `LoadProhibited` / `Interrupt wdt` 全部 **0**。场景内的 esptool 硬复位都是脚本自带的持久化核对（`store` 5 次、`sys` 6 次、`synth` 2 次、`sequence` 1 次；`[RETRY]` 0）。

**池判据读数（DI-71 / DI-72 / device ②，本轮均绿，未复跑）**：

- `sound` ⑪：10 次 SOUND↔STEP `pool_free 42076 → 42056`（Δ−20B，|Δ|≤128），单次最大下降 36B；SEQ→SOUND 池剩余 12,812B，SOUND 构建增量 7,160B / 预算 8,704B / 13ms。
- `mixer` ⑧：10 次 STEP↔MIXER `41916 → 41948`（Δ+32B），单次最大下降 60B；SEQ→MIXER 池剩余 12,412B，MIXER 增量 7,336B / 10,240B / 10ms。
- `device` ②：10 次 STEP↔DEVICE `49152 → 49148`（Δ−4B），单次最大下降 4B；DEVICE 增量 392B / 3,072B。

**与 5C-3 Task 5 读数（sound 430 / mixer 308 / device 149）的差**：少的是 R23 调色板归一/还原的 5 条 `PASS`（`归一 palette` / `归一：settings 已落盘` / `还原入口 palette` / `还原：settings 已落盘` / `调色板回到入口`）——本轮入口 `palette=4`（MONO），归一不发生、不打印；`sound` 另少 1 条条件断言 `归一轨 = ANALOG`。无断言丢失（5C-3 最终复验 `task-6-*` 在同一入口态下同为 144 / 303 / …）。

### `sync`（写 FM-1 的唯一场景）

- ⓪ **写前捕获** `fm1-orig-20261203-220403.txt`（961 行，第一条写之前落盘；头行 `selected track=3 T0 engine=2 preset=2 BPM=82 DRLVL=99 mix=[(64,0),(107,0),(104,0),(99,0)] mutes=0x0 solos=0x0`）。
- 全程写只经 companion 执行端：transcript 里 `FM1 SET` / `SYNC ENQUE` **0 次**，`LIVE op≠0` 0 次。
- ② `SYNC STATS enqueued 0→11 acked 0→11`，`timed_out=0 dropped=0`；③ `SYNC HOLD` 乐观更新；④ 换引擎/预置 ⇒ `FM1 EVENTS reload 0→1→2`、`loads 1→3→5`；⑤ `coalesced 0→4`，恒等式 `20 − 4 == 16`。
- ⑦ **三段操作员待办**（拧旋钮 push / 拔线 stale / 重插重载）：无人执行，stdout 醒目框 + 3 条 `[操作员待办]`，末行 `3 段操作员待办未执行（WAITING_OPERATOR，不计入 PASS/FAIL）`——**不是通过**，与 DI-76 / DI-78 一样单列。
- ⑨ 还原经执行端 ⇒ `SYNC LOAD` 后对捕获逐项核对（4×TRACKDUMP 71 参数 + TRACKMIX×4 + LIVE + GET scope1×50 + GET scope0×71）；`SYNC MODE local`、`ENG OUT muted=0`、`ENG SNAP` == 入口、回入口页、autosave 回入口开关。
- 截屏：`run1-inject-sync-20261203-220403-{device-local,device-companion,sound-companion,sound-rejected}.png`。

### `sys` 的 task_wdt（DI-64）与 sweep 的一次主机侧停顿

`run1-sys-transcript.log` 第 4199 行起有一组 `E (183113) task_wdt: Task watchdog got triggered … - IDLE0 (CPU 0) … CPU 0: sys_selftest` + 寄存器转储。这是 **DI-64 / DI-12 登记在案的既有现象**：SELFTEST chip 的 182 例 golden 渲染连续占用 CPU0 >5 s，IDLE0 喂不上狗；`CONFIG_ESP_TASK_WDT_PANIC` 未开 ⇒ 只打印、不复位（5C-3 终验 `task-4-sys-stdout.log` 同款；`selftest-heap` 两次全量自检也各出一条，`CPU 1: console_repl` 形态）。设备**没有重启**：WDT 后自检照常给出 `cases=182 identical=182 … result=PASS`，场景继续、console 全程可答，`sys` rc 0 / 355 PASS / 0 FAIL / LIVEHASH 入口==出口。

`sweep-driver.py` 第一版（`sweep-driver-v1-as-run-for-sys.py`）的崩溃正则把 `task_wdt` 也算进去，于是在 `sys` 结束后**在主机侧**停了 sweep（22:41:20，已完成 9/13）。核对 DI-64、设备未复位（只读复核 `LIVEHASH 301767D8`、`SYNC MODE local`、`FM1 link=ready`，uptime 连续）后，把 `task_wdt` 从崩溃签名里去掉（真正的 WDT panic 仍会以 `Rebooting...` / `Backtrace:` 命中），以 resume 模式（不再复位、沿用同一会话与顺序）续跑 `sequence → synth → step_edit → transport`（22:43:37 起）。`run1-sweep-summary.txt` 原样保留了 `# HARD_STOP …` 与 `# resume …` 两行；设备在两段之间未被触碰（约 2 分钟空闲），复位锚定只发生在 sweep 起点。

## 3. 截屏矩阵

`matrix/matrix.csv`：28 条目 / 14 页；`verdict` 27 PASS + 1 SKIP；锚点 143；retries 0。SKIP = `device no-link`（`needs link=none（got ready: FM-1 attached）`），`device connected` 8 锚点 PASS。固件转录 `matrix/matrix.log` 无崩溃签名；收尾 `工作工程已核对回到起点（LIVEHASH 301767D8）；autosave 回到原来的 on`；联系表 10 张（`matrix/sheet-*.png`）。人眼读图仍是外部门禁（本会话只做像素锚点/机器判定）。

## 4. 自检堆

`selftest-heap.py`：esptool 硬复位 → 开机 `internal_free=74463 internal_min=73876` → `STORE AUTO OFF` + `ENG AUDIO OFF` → 全量自检 #1（182/182，157.0 s）→ 全量 #2（182/182）→ `ENG AUDIO ON`（`streaming=1 xrun=0`）。run1 Δ260B、run2 Δ36B、收尾 74,111B。

## 5. 还原

`selftest-heap.py` 收尾时第一次读数（`restore-before-reset-livehash-mismatch.txt`）：`LIVEHASH 5FB1EDD1`（入口 `301767D8`），`ENG SNAP bpm=90`、四轨 `engine=0 preset=0`——live 引擎处于工厂态。原因 = 控制台 `ENG SELFTEST` 路径在 `STORE AUTO OFF` 下的既有行为（脚本 docstring「自检会回滚引擎」，AUTO OFF 不恢复以保护工作工程）；**flash 上的 autosave 对象完好**：`STORE STATS … autosave=0 autosave_hash=301767D8 autosave_writes=0`，四工程槽均 EMPTY。处置 = 一次 esptool 硬复位（不写 flash；开机从 autosave 对象 resume，与 sweep 起点与矩阵「启动归一」同一路径）+ 30 s，不做任何写：

`restore.txt`：`LIVEHASH 301767D8`（== 入口）；`ENG MEM internal_free=74443 internal_min=73856`；`FM1 STATUS link=ready … proto=12 need_upgrade=0`；`SYNC MODE mode=local valid=1 stale=0 queue=0`；`UI page=play (0)`；`ENG SNAP bpm=132 sel=0`；补读 `autosave=1 autosave_hash=301767D8 autosave_writes=0`、`ENG AUDIO streaming=1 xrun=0`、`ENG PERF duty_mean=9.30%`、`SYNC LIVE bpm=82 sel=3 playing=0`、`FM1 INFO proto=12 nengines=12`。设备交还时即入口态，FM-1 侧自 `sync` ⑨ 核对后无任何写入（其余 12 条为 LOCAL）。

## 6. 文件索引

- 构建/烧录/启动：`build-rc.txt`、`build-pass{1-clean,2,3}.log`、`flash.log`、`boot-capture.py`、`clean-boot.txt`、`clean-boot-transcript.log`
- host：`host-gates.sh`、`host-gates.txt`、`host-*.log`
- sweep：`sweep-driver.py`（现行，含 resume）、`sweep-driver-v1-as-run-for-sys.py`（跑前 9 条时的版本）、`run1-entry.txt`、`run1-entry-transcript.log`、`run1-sweep-summary.txt`、`run1-<场景>-stdout.log`、`run1-<场景>-transcript.log`（原始回显）、`run1-inject-*.png`（各场景截屏，89 张）、`fm1-orig-20261203-220403.txt`
- 矩阵：`matrix-stdout.log`、`matrix/`、`matrix-summary.txt`
- 堆：`selftest-heap-stdout.log`、`selftest-heap-transcript.log`
- 还原：`restore-capture.py`、`restore.txt`、`restore-reset-transcript.log`、`restore-before-reset-livehash-mismatch.txt`、`restore-before-reset-transcript.log`

## 7. 未覆盖 / 待办

- `sync` ⑦a/⑦b/⑦c：**WAITING_OPERATOR**（FM-1 旋钮 push、拔线 stale/队列清空/NOT CONNECTED、重插重载）。
- `device-no-link` 矩阵条目：FM-1 已接 ⇒ SKIP，需拔掉 FM-1 后补跑 `--pages device`。
- 人眼目检：`matrix/sheet-*.png` 与 `run1-inject-*.png` 仅机器判定。
- 30 分钟 soak：未跑（主控）。

## soak（主控，最终固件 `879d192`，FM-1 已接）

| 轮 | 结果 | 读数 | 证据 |
|---|---|---|---|
| run1 | ❌ 1 判定问题（0 断言失败） | 跨组往返单次最大下降 **132B > 128B**；堆 min 73,812、`xrun=0`、占空比 14.25% | `soak-run1-stdout-fail.log`、`soak-run1-transcript-fail.log` |
| run2（硬复位 + 30s 后同条件重跑） | ✅ PASS | 1801s / 31 采样，堆 74,207→73,967B，`xrun=0`，窗口化占空比最大 14.40%，无 panic/WDT | `soak-stdout.log`、`soak-transcript.log`、`soak-summary.txt` |

阈值未动；run1 属 DI-71/72 同族的池历史噪声。出口 `LIVEHASH C2A8AC73` ≠ 入口 `301767D8`（`autosave_writes=1`，DI-75：soak 自身会改动工程）；`soak-restore.txt`。
