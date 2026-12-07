# ADR-015: 联动音频通路 — FM-1 UAC1 采集进 ES8388（监听）与 SD 写盘（录音）

> 状态：草案（5E 开工骨架，决策口径已定；**实测数值待 5E-1 Task 5 填**）｜ 日期：2026-12-08
> 关联：5E 规格 `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md`
> §6（音频通路与 Recorder）、§7.1（存储职责）、§8 第 9/10/16 行、§10 第 2/3/7 项；
> 5E 计划 `docs/superpowers/plans/2026-12-08-5e-sound-design-patterns-recorder.md` Task 0/5；
> 路线图 `docs/design/002-port-roadmap.md` §7（5E 行）；
> ADR-002/013（USB host 与 MIDI 客户端）、ADR-007（音频流生命周期/任务栈）、
> ADR-009 §3/§4（内部 flash 擦写停 cache 与 xrun 判据）、ADR-014（双模式调度）、
> AGENTS.md §1（双模式）、§4（USB host 身份）；
> `docs/deferred-issues.md` DI-34（采样导入/录音入口）；
> 硬件事实：`docs/research/m-wave-fm1-hardware.md` §2.1、`docs/tab5-hardware.md` §3.2/§3.8

## 背景

联动模式（COMPANION）下 Tab5 把编辑发给 FM-1，但**自己不出声**：FM-1 的 USB 音频从未进入
Tab5 的 ES8388，`sloop_core_output_mute(true)` 在切到联动时置位，本地引擎只剩静音渲染
（ADR-014；阶段 5 规格 §5.4 把它列为 5E 的收口项）。5E 要补的正是这条通路，并让「同一个
UAC 采集流」同时服务监听与录音。

与决策相关的事实（2026-12-08 核对）：

- **FM-1 是 MIDI + UAC1 的组合设备**（VID:PID `1209:0001`，MIDI 端口名 "Felucca"）：接口 0 =
  Audio Control、接口 1 = MIDI Streaming（已被 `usb_fm1` claim）、接口 2 = Audio Streaming
  （alt 0/1，**当前未 claim**，留给 5E）。MIDI 与 UAC 客户端共用同一个 `usb_host_install()`。
- **FM-1 的 UAC1 能力**：立体声、16-bit、44.1/48 kHz，率由 FM-1 的 `AUDIO > USB RATE` 决定，
  `bcdDevice 3.11`。设备实际列出的 alt 参数（是否两率都列、位深/声道）**尚未实测**（规格 §10 第 2 项）。
- **Tab5 本地音频**：`SLOOP_HAL_AUDIO_RATE = 44 100`、`FRAMES = 256`、单 `render_fn`
  （`sloop_hal.h`）；音频任务栈必须在内部 L2MEM（ADR-007）；`sloop_core_output_mute()` 是
  联动静音原语，静音时引擎仍照常渲染（ADR-014 附录 A.6）。
- **双时钟**：USB 设备时钟与 Tab5 I2S 时钟相互独立，长时间运行必然漂移；监听消费者需要
  分数读指针吸收漂移，文件消费者不应被重采样（规格 §6.1）。
- **内部 flash 擦写会停 cache**，与持续写盘冲突（ADR-009 §3/§4 的 xrun 纪律）；录音不能写
  `sloopstore`/`storage`，只能写 SD。
- **内部堆余量小**：`internal_free` 稳态约 73.6 KB、`internal_min` 约 72.4 KB（ADR-013 实测），
  门线 `internal_min ≥ 61 440`；UAC 驱动后台任务默认由驱动用 `xTaskCreate` 创建，落点需实测。

## 选项

| 选项 | 评估 |
|---|---|
| **U1. `espressif/usb_host_uac` + 1.5 s 采集环 + 监听（分数步长 SRC）/文件（设备率 1.0）两个消费者（采纳）** | 与 `usb_fm1` 同栈、共用 Host Library；监听与录音共用一条采集流，各自记账 `under`/`over` 互不等待；文件不重采样保持保真 |
| U2. 自写 UAC isochronous 客户端 / 换 TinyUSB | 要自己处理等时端点、alt 切换与反馈；与既有 MIDI 客户端不同栈，替换整套 host 栈，风险与收益不成比例（ADR-002 的同一理由） |
| U3. 联动下保留本地引擎发声并与 UAC 混音 | 双声源没有产品意义，且破坏「联动 = 一个执行端」的模型（规格 §8 第 16 行） |
| U4. 录音写内部 flash（`storage`） | 擦写停 cache 会与音频 DMA 抢时间，必然 xrun；与 ADR-009 的纪律直接冲突（规格 §8 第 9 行） |
| U5. 只接受 44.1 kHz，48 kHz 设备拒绝 | 率由 FM-1 面板决定，拒绝等于「用户把设备设成 48k 就不能录」；SRC 本来就要为双时钟准备 |
| U6. 文件消费者也重采样到 44.1 kHz | 牺牲文件保真、增加 CPU；WAV 头写设备率即可，监听侧才需要 SRC（规格 §8 第 10 行） |

## 决策

**U1**。落地口径（数值为空的行由 5E-1 Task 5 实测后回填）：

1. **组件与共存**：引入 `espressif/usb_host_uac`（manifest 声明 `idf >= 5.0`、targets 含
   `esp32p4`，依赖 `usb ^1.0.0` 与 `cmake_utilities 0.5.*`，均已在 `dependencies.lock` 锁定）；
   与 `usb_fm1` 共用一个 `usb_host_install()`，两个 client 各 claim 各的接口。接口 0 由驱动
   读描述符、不 claim。
   - 实际 pin 的版本：**待 Task 5 登记**（以 `idf_component.yml` 与 `dependencies.lock` 为准）。
2. **开流**：`UAC_HOST_DRIVER_EVENT_RX_CONNECTED`（FM-1 音频输入 = 主机 RX）→
   `uac_host_device_open` → `uac_host_get_device_alt_param(1..n)` 取**设备真实支持**的率/声道/
   位深 → `uac_host_device_start` → `UAC_HOST_DEVICE_EVENT_RX_DONE` 或阻塞
   `uac_host_device_read`。页面只显示设备率，不给用户选率。
   - 实测的 alt 参数：**待 Task 5 登记**（决定 SRC 是否常开）。
3. **双时钟与环**：环 ≥ 1.5 s（PSRAM）；监听消费者用分数读指针（`step = 48000/44100 × 漂移修正`），
   按环填充度做 ±0.03% 微调；文件消费者恒按设备率 1.0 读。溢出/欠载分别计数（`over` / `under`），
   不当静默。
   - 10 min 监听的 `under`/`over`/`xrun` 读数：**待 Task 5 登记**。
4. **监听混音点**：在 `sloop_core_render()` **之后**把 UAC 帧（经 SRC 到 44.1k）加进同一块；
   引擎输出为零，UAC 是唯一声源。`sloop_rec_mix()` 由 `main` 的 render 包装调用。
5. **静音顺序**：进入联动 ⇒ 先置 `sloop_core_output_mute(true)` 再开监听；切回 LOCAL ⇒ **先关监听**
   再解除静音。顺序固定写死，避免切换瞬间双声源或静默。
6. **录音**：只写 SD（`/sdcard/REC/<prefix>_<yyyymmdd-hhmmss>.wav`，`+date` 默认开）；WAV PCM
   16-bit、立体声（可选单声道下混）、率 = 设备率、RIFF 32 位长度上限 4 GB。写盘任务 1 MB 缓冲 +
   `fwrite` 批量，停止时回填头并 `fclose`；异常拔卡 ⇒ 停止并保留已写部分（`REC ERR sd_lost`）。
   无 SD ⇒ `Rec` 禁用并显示 `NO SD CARD`。
   - 吞吐参考（算术值，非实测）：44.1k×2×2 = 176.4 KB/s；48k = 192 KB/s。
7. **任务与栈**：UAC 驱动后台任务目标 4 096B；采集/环消费、写盘（6 144B）、分析（4 096B）任务栈
   用 `xTaskCreateWithCaps(..., MALLOC_CAP_SPIRAM)`；音频任务栈恒在内部 L2MEM（ADR-007）。
8. **门禁口径**：监听/录音期间 `xrun` 增量 0、`internal_min ≥ 61 440`；诊断自检
   `REC SELFTEST <sec>` 用合成正弦走同一压限+写盘路径，不依赖 UAC。

### 待 Task 5 回填的实测数值

| 项 | 来源命令 | 值 |
|---|---|---|
| `usb_host_uac` 实际 pin 版本 | `dependencies.lock` / `idf_component.yml` | 待填 |
| FM-1 UAC alt 参数（率/声道/位深） | `FM1 UAC INFO` | 待填 |
| UAC 驱动后台任务栈落点与高水位 | `internal_free` 差值 / 任务 hwm | 待填 |
| 新增内部常驻（目标 < 6 KB） | `internal_free` 前后差 | 待填 |
| 10 min 监听 `under` / `over` / `xrun` 增量 | `REC STATS` 或 `ENG PERF` | 待填 |
| 采集环实际容量与 44.1/48k 各自的填充度 | `REC STATS` | 待填 |
| SD 实测写吞吐与 60 s take 的 xrun 增量 | `REC SELFTEST 60` / `ENG PERF` | 待填 |

## 后果

- **正面**：联动模式终于「能听见 FM-1」；监听与录音共用一条采集流，不需要两套 USB 会话；
  WAV 保真（设备率、不重采样）；录音不碰内部 flash，符合 ADR-009 的 xrun 纪律。
- **负面/代价**：多一个 USB 类驱动与后台任务，内部 RAM 更紧（门线不变，目标增量 < 6 KB）；
  监听链路常开 SRC（设备只给 48k 时），多一层分数步长与漂移修正的调试面；录音依赖 SD 卡，
  无卡时能力降级为诊断自检 + 操作员项。
- **风险**：
  - 驱动后台任务若落内部 RAM 且余量不足，需要 vendored 补丁改 `xTaskCreateWithCaps(PSPIRAM)`
    （规格 §6.4 的 ⚠️；落点待 Task 5 实测）。
  - FM-1 只列 48 kHz 时 SRC 常开；若漂移修正方向写反，长时间监听会周期性欠载/溢出——以
    `under`/`over` 计数而不是「听起来还行」判定。
  - 拔卡/掉电的写盘中断只保证「保留已写部分 + 头回填」，不保证文件可播；文件有效性由
    `REC SELFTEST` 与真机操作员项覆盖，不伪造通过。
- **后续**：本 ADR 的数值在 Task 5 完成后回填并改状态为「已接受」；麦克风/线路输入（DI-34 的
  (b)）与 FLAC 不在本 ADR 范围（规格 §8 第 7/11 行）。
