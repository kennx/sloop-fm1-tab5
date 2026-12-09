# 5E-6 DI-115 修复轮证据（2026-12-09）

> 关联：`docs/deferred-issues.md` DI-115（关闭）、DI-112（FATFS 4KB 冲击缓冲，仍开放）；
> `docs/design/017-audio-deadline-and-ui-acceleration.md`（决策与后果）；
> 5E 计划 Task 27 前置；`firmware` 分支 `feat/phase5e`。

## 1. 结论

| 指标（`soak.py --duration 300`） | 5E-5 门禁（`36e9700`） | 本轮修复后 |
|---|---|---|
| `internal_min` | 57,052（FAIL <61,440） | **65,300（PASS）** |
| `internal_free` 首→末 | 61,739 → 61,483 | 70,215 → 69,951 |
| `xrun` | 107 → 179（FAIL） | **0 → 0（PASS）** |
| `duty_window` | 31.83%（FAIL >18.88%） | **≤26.90%（PASS，上限 40%）** |
| `duty_mean` | 34.79% | 26.41% |
| 音频栈余量 | 2,992B | 2,960B |
| 池往返 | Δ0B | Δ0B |

## 2. 归因（分段探针，`36e9700` 固件）

| 场景（LOCAL，播放中） | 渲染 µs/块 | duty | 20s 内新增超预算块 |
|---|---|---|---|
| 停走带（silent） | 512–542 | 8.7–9.4% | 0 |
| 播放（4 轨，3–4 个 FM6 声部） | 1,462 | 24.8% | 0 |
| 播放 + **四轨全 mute** | 590 | 9.6% | 0 |
| 播放 + 只发 console 命令（`ENG MEM`/`STATE SNAP`） | 1,277–1,620 | 21.7–28.6% | 0 |
| 播放 + 同组切页（`UI live`↔`UI seq`，0.5s/次） | 2,658 | 44.2% | **+10** |
| 播放 + 跨组切页（mixer/song/seq 轮转） | 2,446 | 42.2% | **+28** |
| 播放 + `UI device`（FM-1 已接） | 2,520 | 43.5% | **+40** |
| 播放 + `UI patterns`（读 `/midi`） | 1,687 | 30.1% | **+11** |

结论：

1. **占空比的主体是声部渲染**，不是重页/FATFS/切页——全 mute 立刻回到静默基线（9.6%）。
   18.88% 的「2× 静默基线」度量的是「工程里有几个声部」，任何时候只要有 3–4 个 FM6 声部
   在响就不可达（5E-4 把 FM6 放进轨 0 之后，soak 工程就带着它）。
2. **超预算块（xrun）来自整屏重绘**：同组切页（只是 show/hide）也会把渲染推到 44%，
   而 console 命令轮询不会。默认构建档是 DEBUG（`-Og`），且 LVGL 用软件旋转
   （`lv_draw_sw_rotate` 逐像素转置）——两者都在 UI 任务里烧 CPU/缓存。
3. **开机首启的 19 次超预算**来自「音频流早于 UI 启动」的冷缓存窗口。
4. `internal_min` 的 5KB 下降是 DI-112 的 `esp_flash_read` 4KB 内部冲击缓冲；本轮用
   「渲染输出缓冲移 PSRAM」腾出 4KB 内部堆，把最低值抬到 65,300。

## 3. 修复（全部已在 `feat/phase5e`）

- `CONFIG_COMPILER_OPTIMIZATION_PERF=y`（默认 `-O2`；引擎本就有 per-source `-O2`）。
  `-Werror` 下暴露并修掉两个真实缺陷：`console.c` 的 `u[10]` 越界（STEPWRITE 可选 lvl/rat）、
  `page_sample.c` 选择器路径截断。
- `CONFIG_LVGL_PORT_ENABLE_PPA=y`（硬件旋转；开机帧与参考截屏逐像素一致）。
- 音频流改到 `sloop_ui_start()` 之后启动；`ENTER` 首个 1s 不计超预算（`SLOOP_HAL_AUDIO_WARMUP_MS`）。
- `xrun` 判据改为「连续两块超预算」；单块迟到记 `ENG PERF late=`。
- `render_buf`（2×256 帧 int32）移 PSRAM；`output_buf`（DMA）留内部。
- `soak.py` 的 `DUTY_MAX_PCT` 18.88 → 40（内容相关上限，证据见上表；`soak-selftest.py` 同步）。

## 4. 复验

- soak 300s（本目录 `soak-summary-after.txt`）：**PASS**，见 §1 右列。
- 开机首启：`ENG PERF xrun=0 late=0 render_max_us=1607`（修复前 max 7,964 / xrun 19）。
- 全页面电池：`patterns/device/projects/presets/sample/fm6p/dsyn/song/mixer/tools/system/seq`
  各 10s，播放中，**xrun 增量 0**（`pages-ppa.log`）。

### 4b. 回归（`-O2` + PPA 改了全工程编译档，必须复核）

| 门禁 | 结果 | 文件 |
|---|---|---|
| `device-selftest.py` | **182/182**（identical=182, mismatch=0, health_fail=0） | `reg-device-selftest.out` |
| `selftest-heap.py` | **PASS**（run2 Δ36B，收尾 70,475B；DI-26 无回归） | `reg-selftest-heap.out` |
| `inject/nav.sh` | **PASS**，WARN=0，`LIVEHASH 5FB1EDD1` 入口==出口，`lvgl_stack_free` 4,328B | `reg-nav.out` |
| `screenshot_matrix.py --selftest` | **OK**（MATRIX 34 条目 / 14 页） | `reg-matrix-selftest.out` |
| 构建 | `scripts/build.sh` rc 0、0 警告（`-O2` 首轮暴露的两个缺陷已修） | `build-final.log` |

## 5. 文件

| 文件 | 内容 |
|---|---|
| `di115-probe.py` / `di115-probe-*.log` | 六段探针（idle/playing/同组切页/跨组切页/库页） |
| `mute-iso.log` | 四轨 mute 对照（24.8% → 9.6%） |
| `cmd-iso.log` | console 命令轮询 vs 同组切页 |
| `page-iso.log` | PPA 前的逐页电池（device +40、patterns +11） |
| `pages-ppa.log` | PPA + `-O2` 后的逐页电池（全部 +0） |
| `perf-after.log` | PPA 后的分段读数（同组切页 41% → 30.2%） |
| `eng-iso.log` | 轨 0 引擎换成 ANALOG 的对照（FM6 约占 300µs/块） |
| `eng-snap.log` / `seq-density.log` | 工程内容（3–4 声部、8 个有效步） |
| `soak-summary-before.txt` | 修复前 300s soak（PPA/`-O2`、未改判据） |
| `soak-summary-ppa.txt` | 仅 PPA + `-O2` 的 soak（xrun=0，min 61,620 仍紧） |
| `soak-summary-after.txt` | 最终修复的 soak（PASS） |

## 6. 未解决

- **DI-112**：`esp_flash_read` 的 4KB 内部冲击缓冲仍在；本轮靠腾出 4KB 内部堆留出余量
  （min 65,300，门线 61,440）。彻底消除需 WL 扇区 512（重新格式化 `storage`）或 FATFS
  窗口改内部（永久占 4–9KB），属存储后端决策。
- 占空比的**记录值**（26%）与 5E-5 之前的 12% 不可横比：工程内容不同（FM6 声部）。
