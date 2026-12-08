# 5E-2 Task 8 复审修复：采样导入内部堆峰值（2026-12-08）

提交：`a7a0488`（fix）+ `920be0c`（docs 读数对齐）。分支 `feat/phase5e`。
受测最终固件：clean `a7a0488`（`App version` 自证），除本目录 docs 外无代码改动。

## 1. 门禁 → 命令 → 结论

| 门禁 | 命令 | 证据 | 结论 |
|---|---|---|---|
| 构建 ×2、0 警告 | `scripts/build.sh` ×2（含 clean 提交后一次） | `task-8b-build1.log` / `task-8b-build2.log` / `task-8b-build-clean.log` | rc 0/0/0；`warning:`/`error:` 0 |
| host 状态层 | `scripts/state-test.sh` | `task-8b-state-test.log` | 69 passed / 0 failed |
| host 媒体层 | `scripts/media-test.sh` | `task-8b-media-test.log` | 43/43 PASS |
| 设备自检 | `python3 scripts/device-selftest.py PORT` | `task-8b-selftest.log` | 182/182 identical=PASS |
| 自检堆泄漏 | `python3 scripts/selftest-heap.py PORT` | `task-8b-selftest-heap.txt` | PASS（run2 Δ44B、收尾 68,891B） |
| 导入门禁（本任务核心） | 硬复位 → `ENG MEM` → `SMP IMPORT` → `SMP JOB`/`SMP INFO` → 选轨 + SAMPLE 引擎 + `KEY 0x42 down` → `ENG SNAP` → `SEQ APPLY PLAY` → 走带中导入拒绝 → `SEQ APPLY STOP` → `ENG MEM` | `task-8b-import-gate.log` | `internal_min` 68,720 → 64,112 → 63,896（≥61,440）；`internal_free` 69,259→68,971→68,755（−504B ≤512B） |
| 注入回归 | `scripts/inject/synth.sh` / `sequence.sh` | `task-8b-synth.log` / `task-8b-sequence.log` | 两场景 PASS、`LIVEHASH` 入口==出口、0 FAIL |
| UI 视觉（读图） | 场景截屏 + 人工读图 | `task-8b-sample.png`（`U3 USED TONE.WAV`）/ `task-8b-dsyn.png` / `task-8b-song-live.png` | 无花屏/错位/脏区；SAMPLE 槽状态正确 |

## 2. 根因与阶段读数（修复前，HEAD `d0740a0` + 临时逐阶段日志）

`task-8b-prefix-stages.log`（`CONFIG_FATFS_PER_FILE_CACHE=n` 的临时构建）：

| 阶段 | internal_free | internal_min | 说明 |
|---|---:|---:|---|
| 导入前（baseline） | 64,039 | 63,520 | 三次 `ENG MEM` 同值 |
| `sloop_fs_read_all` 前 | 64,003 | 63,484 | — |
| 首次 FATFS 读后 | 63,811 | **58,972** | **−4,512B**：FATFS 首次 `stat`/`open` 的目录扇区读 |
| `sample_src_build` 后 | 63,811 | 58,972 | 组装不产生新低点 |
| `begin` / `hdr_append` / `write` / `end` | 63,811 | 58,948 | 写槽再 −24B |
| 导入后（`SMP JOB ok`） | 63,775 | 58,936 | `internal_free` −264B，无泄漏 |

逐子步实测（临时日志，未入库）：`read_all` 前 min 63,468；首次 `stat` 后 59,368（−4,100）；第二次 `stat` 不再下降；`fopen` −88、`fread` −220。把 `CONFIG_FATFS_PER_FILE_CACHE=n` 关掉/打开不改变该峰值。结论：峰值主体是 **`esp_flash_read()` 对 PSRAM 目标临时分配的 4KB 内部 DMA 冲击缓冲**（`get_buffer_malloc()`），FATFS 窗口在 PSRAM（`FF_MAX_SS=4096`）。

**同一测量还证明 PSRAM 栈任务不能读 flash**：FATFS 读与 `sloop_store_sample_*` 擦写都会关 cache，IDF 断言当前 SP 在 DRAM（`esp_task_stack_is_sane_cache_disabled`）。因此没有 PSRAM build 线程；导入 job 改为入队 + 在 console/LVGL 的**内部 RAM 栈**上泵。

## 3. 修复后的门禁读数（clean `a7a0488`）

| 阶段 | internal_free | internal_min |
|---|---:|---:|
| 导入前 | 69,259 | 68,720 |
| 导入后（`SMP IMPORT ... OK` / `SMP JOB ok` / `SMP INFO zones=1`） | 68,971 | 64,112 |
| 播放/停止后（`SMP IMPORT` 被 `SMP ERR playing` 拒绝） | 68,755 | **63,896** |

- 导入本身 `internal_free` −288B；播放/停止后再 −216B（引擎首次发声的一次性状态），总 −504B（≤512B）。
- `internal_min` 余量 **2,456B**（≥61,440）。
- `SMP INFO`：`SMP 2 USED name=TONE.WAV zones=1 kb=0`。
- 出声：`ENG SNAP trk k=0 engine=4 preset=2 … voices=1`。
- 走带中导入：`SMP IMPORT 3 /in/tone.wav` → `SMP ERR playing`。

## 4. 余量来源与否决方案（均实测）

- **采用**：`eng_smoke_on/off`（console 诊断渲染缓冲，4KB）与 `page_params.c` 的 `s_ui`（1.3KB）移 PSRAM；导入 job 异步化（`state_apply` 只入队，`sample_job_pump`/`sample_job_service_write` 在 console/LVGL 内部栈推进）。
- **否决：console REPL 栈 16,384 → 8,192**。`TAP 144 646` 触发 `console_repl` 栈保护故障（Guru Meditation，SP 越界 8B）。16,384 是实测安全值。
- **否决：LVGL 64KB 池移 PSRAM**。`work_mem_int` 进 `.ext_ram.bss` 后 182 例自检从第 2 例起全部渲染为 0（PSRAM 布局与 selftest 快照/分配交互）。不要重试，除非先定位该交互。
- **否决：`CONFIG_FATFS_PER_FILE_CACHE=n`**。不改变 4KB 冲击缓冲峰值（只影响每文件缓存位置）。
- **未采用（记录）**：`CONFIG_WL_SECTOR_SIZE_512` 可把冲击缓冲降到 512B，但会改变 WL 扇区格式（需重新格式化 `storage`）且增加擦写次数，属存储后端决策（DI-112 ③）。

## 5. 复现

```bash
scripts/build.sh && scripts/build.sh        # 第二遍 0 警告
scripts/flash.sh
python3 scripts/device-selftest.py /dev/ttyACM0
python3 scripts/selftest-heap.py /dev/ttyACM0
# 导入门禁（console）：
#   ENG MEM
#   SMP IMPORT 2 /in/tone.wav ; SMP JOB ; SMP INFO ; ENG MEM
#   UI mixer ; TAP 172 130 ; ENG TRACK 0 4 2 ; KEY 0x42 down ; ENG SNAP ; KEY 0x42 up
#   SEQ APPLY PLAY ; SMP IMPORT 3 /in/tone.wav ; SEQ APPLY STOP ; ENG MEM
bash scripts/inject/synth.sh /dev/ttyACM0
bash scripts/inject/sequence.sh /dev/ttyACM0
```
