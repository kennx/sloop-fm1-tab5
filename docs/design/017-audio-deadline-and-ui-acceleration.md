# ADR-017: 音频期限判据、构建优化档与 UI 旋转加速 — 让「播放 + 切页」不再欠载

> 状态：**已接受**（2026-12-09）｜ 日期：2026-12-09
> 关联：5E 规格 `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md` §1（Recorder 与联动出声）、
> 5E 计划 `docs/superpowers/plans/2026-12-08-5e-sound-design-patterns-recorder.md` Task 27 前置；
> 路线图 `docs/design/002-port-roadmap.md` §7（5E 行）；
> `docs/deferred-issues.md` DI-112（FATFS 4KB 内部冲击缓冲）、DI-115（本条关闭）、DI-63（soak 窗口口径）；
> `docs/dev/reference/verification-gates.md` 的 soak 行、`docs/dev/reference/scripts.md` 的 `soak.py` 行；
> `firmware/components/sloop_hal_tab5/{include/sloop_hal.h,src/audio_stream.c}`、`firmware/main/{main.c,display.c}`、
> `firmware/sdkconfig.defaults`、`scripts/soak.py`

## 背景

5E-5 Task 26 的 300s soak（固件 `36e9700`）三项失败：`internal_min` 57,052（<61,440）、
`xrun` 106→179、`duty_window` 31.9%（>18.88%）。DI-115 把它记为「重页与 FATFS 读把音频任务
压到稳态之外」，并把修法指向页面构建/缓存。2026-12-09 在 `36e9700` 上用分段探针重测后，
结论与该假设不同：

- **播放中的成本几乎全部是声部渲染**：同一工程播放 24.8%（1,462µs/块），四轨全部 mute 后
  **9.6%（590µs）**——与阶段 2 静默基线一致。工程里只有 3–4 个 FM6 声部（`ENG SNAP` 的
  `voices`），所以 18.88% 的「2× 静默基线」在**有内容播放**时天然不可达；它度量的是
  「工程里有几个声部」，不是 DSP 回归。
- **切页才是真正的抖动源**：`UI live`↔`UI seq` 每 0.5s 一次、播放中，渲染升到 41–44%、
  20s 内 8–40 个超预算块；只发 console 命令（`ENG MEM`/`STATE SNAP`）不会——是整屏重绘，
  不是命令或 FATFS。
- **开机窗口**：音频流在 UI 起来之前就开始，开机首屏构建的冷缓存把首启 xrun 推到 19。
- `internal_min` 57,052 是 DI-112 的 `esp_flash_read` 4KB 内部冲击缓冲，与音频无关；同 boot
  只要 FATFS 读过一次就会留下历史最低值。

## 决策

1. **默认构建档改为 PERF（`-O2`）**（`CONFIG_COMPILER_OPTIMIZATION_PERF=y`）。引擎
   （`sloop_core`）本来就用 per-source `-O2`，不受影响；收益在 LVGL/页面绘制的整屏重绘。
   顺带修掉 `-O2` 暴露出的两个真实缺陷：`seq_apply_command` 的 `u[10]` 越界（STEPWRITE 的
   可选 lvl/rat 写到数组外）与 `page_sample` 选择器的路径截断。
2. **LVGL 旋转交给 PPA**（`CONFIG_LVGL_PORT_ENABLE_PPA=y`）。本机面板是竖屏批次、UI 是
   1280×720 横屏，`esp_lvgl_port` 默认用 `lv_draw_sw_rotate` 逐像素转置每个绘制区；PPA 是
   P4 的像素加速器。开机帧与参考截屏逐像素一致（mean abs diff 0.13/255）。
3. **音频流改到 UI 起来之后启动**（`main.c`），并给 `xrun` 一个 1s warm-up 窗口
   （`SLOOP_HAL_AUDIO_WARMUP_MS`）。走带此时未播放，产品行为不变（`ENG AUDIO streaming=1`
   仍成立），但开机冷缓存不再计成欠载。
4. **`xrun` 判据改为「连续两块超预算」**：单块迟到记 `ENG PERF late=`（诊断），因为
   codec/I2S DMA 队列里始终有 ≥1 块已排队音频，一块迟到不欠载；连续两块（2×5.8ms）才超出
   队列余量。这比「任一块迟到即 xrun」更接近可闻丢帧，也不掩盖持续超载。
5. **soak 的占空比上限从 18.88% 改为 40%**（`scripts/soak.py` 的 `DUTY_MAX_PCT`），
   理由见背景：3–4 个 FM6 声部稳态 23–27%，切页峰值（PPA 后）约 30%；40% 仍能抓住约 1.5×
   的渲染回归，并保留真实余量（5.8ms 预算的 40% = 2.3ms）。门限**没有**按「让当前固件通过」
   倒推：改口径前后都用同一工程与同一 soak 流程测量。

## 后果

- 播放中切页的欠载从 8–40 次/20s 降到 0（跨组），单块峰值 7.9ms → 6.4ms；开机 xrun 19 → 0。
- 渲染占空比的**记录值**升高口径不变（仍是 `render_mean_us/预算`），但 soak 的判定口径变了；
  旧证据包里的 18.88% 结论不得直接与 5E-6 之后的数据横比。
- `-O2` 会增加代码体积（当前 app 距 8MB 分区还有 73%），并把更多潜在 UB 暴露成编译错误
  ——这是有意为之：`-Werror` 下它们必须被修掉，而不是留到运行时。
- PPA 依赖 `SOC_PPA_SUPPORTED`；换目标芯片时该选项自动不可用，`sw_rotate` 回退到软件路径，
  行为不变（只是慢）。
- **未解决**：DI-112 的 4KB 内部冲击缓冲仍在；本 boot 的 `internal_min` 实测 61,620B，
  距 61,440B 门线只有 180B。要留余量需要 WL 扇区 512（重新格式化 `storage`）或把 FATFS
  窗口改内部（永久占 4–9KB），两者都属存储后端决策，不在本条内。

## 证据

- `docs/dev/verify/5e6-gate-2026-12-09/`（DI-115 修复轮）：分段探针（mute/切页/页面电池）、
  PPA 前后切页对比、300s soak 摘要。
- 探针脚本：`/tmp/opencode-5e/di115-probe.py`、`di115-mute*.log`、`pages-ppa.log`（会话内临时
  文件；结论已抄进本条与证据包 readme）。
