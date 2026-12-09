# ADR-015: 联动音频通路 — FM-1 UAC1 采集进 ES8388（监听）与 SD 写盘（录音）

> 状态：**已接受**（5E-1 Task 5 首验；5E-6 Task 28 回填采集环/监听/内部堆实测；Task 29 定稿 48k SRC、失锁纪律与模式切换顺序）｜ 日期：2026-12-09
> 关联：5E 规格 `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md`
> §6（音频通路与 Recorder）、§7.1（存储职责）、§8 第 9/10/16 行、§10 第 2/3/7 项；
> 5E 计划 `docs/superpowers/plans/2026-12-08-5e-sound-design-patterns-recorder.md` Task 0/5；
> 路线图 `docs/design/002-port-roadmap.md` §7（5E 行）；
> ADR-002/013（USB host 与 MIDI 客户端）、ADR-007（音频流生命周期/任务栈）、
> ADR-009 §3/§4（内部 flash 擦写停 cache 与 xrun 判据）、ADR-014（双模式调度）、
> AGENTS.md §1（双模式）、§4（USB host 身份）；
> `docs/deferred-issues.md` DI-113（板载麦克风采集；WAV 文件导入已由 5E-2 落地）；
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

**U1**。落地口径（标注「实测」的行来自 5E-1 Task 5 的真机首验；Recorder 侧数值由 Task 28 回填）：

1. **组件与共存**：引入 `espressif/usb_host_uac`（manifest 声明 `idf >= 5.0`、targets 含
   `esp32p4`，依赖 `usb ^1.0.0` 与 `cmake_utilities 0.5.*`，均已在 `dependencies.lock` 锁定）；
   与 `usb_fm1` 共用一个 `usb_host_install()`，两个 client 各 claim 各的接口。接口 0 由驱动
   读描述符、不 claim。
   - 实际 pin 的版本：**`espressif/usb_host_uac` 1.5.1**（`main/idf_component.yml` 为 `^1.5.1`，
     `dependencies.lock` 解析为 `1.5.1`，component hash 见锁文件）。
2. **开流**：`UAC_HOST_DRIVER_EVENT_RX_CONNECTED`（FM-1 音频输入 = 主机 RX）→
   `uac_host_device_open` → `uac_host_get_device_alt_param(1..n)` 取**设备真实支持**的率/声道/
   位深 → `uac_host_device_start` → `UAC_HOST_DEVICE_EVENT_RX_DONE` 或阻塞
   `uac_host_device_read`。页面只显示设备率，不给用户选率。
   - 实测的 alt 参数（`FM1 UAC INFO`，2026-12-08）：接口 **2**（AS），**1 个 alt**；alt 1 =
     PCM format 1、**2 声道、16-bit、subframe 2、离散率 {44 100, 48 000}**；首选 44 100（与 I2S
     同频，SRC 免开）。驱动在第二个 client 注册后仍投递了 `UAC RX 流就绪 addr=1 iface=2`。
   - 实测读数（`FM1 UAC READ`，FM-1 空闲输出静音流）：1 000 ms → frames 44 733 / bytes 178 932；
     5 000 ms → frames 221 150 / bytes 884 600（44 100 × 5.014 s）；`under=0 over=0`、
     `peak=0`（设备未播放，采样全零；不是读失败）。
3. **双时钟与环**：环 ≥ 1.5 s（PSRAM）；监听消费者用分数读指针（`step = 48000/44100 × 漂移修正`），
   按环填充度做 ±0.02%（±200 ppm；设计上限 ±0.03%）微调；文件消费者恒按设备率 1.0 读。溢出/欠载分别计数（`over` / `under`），
   不当静默。**5E-6 Task 28 落地**：环 = **393 216 B（2.23 s @44.1k 立体声 int16，PSRAM）**；
   单产单消、溢出丢最旧、欠载补静音。监听消费者**预填 0.5 s（22 050 帧 @44.1k）**后消费（环空时消费端
   每块都欠载；预填后 10 min 实测 `under=0 over=0`）。**Task 29 起预填不再阻塞**：`sloop_rec_monitor(on)`
   只置 `s_ring_on`、清计数、`s_primed=false` 就返回；音频任务的 `sloop_rec_mix` 看到
   `level >= 22 050` 才置 `s_primed=true` 并开始消费（0.5 s 是失锁区间 [0.25, 1.4] 与 ppm 目标
   的工作点；46 ms 的旧预填会让 `lock` 恒为 1）。设备率 44 100 直通；48 000 走分数步长 SRC
   （下一条 9），`REC INFO` 的 `rate` 恒报真实设备率。`frames/bytes/peak[2]` 在
   `monitoring || recording` 时累计（`REC START` / `REC MONITOR on` 起算）——只监听时也要能看见
   采集在跑（Task 30 再按文件 take 细化）。
   - 10 min 监听的 `under`/`over`/`lock`/`xrun` 读数（2026-12-09 Task 29 复验，`REC INFO`
     + `ENG PERF`）：**0 / 0 / 0 / 0**（每 60 s 采样一次，600 s 时 `frames=26 503 840`）。
   - 环的溢出丢最旧用**原子推进 `tail`**（生产端丢最旧与消费端取数都会推它，不能用
     `store` 覆盖）；`rec_ring_reset()` 只把 `tail` 推到 `head`，且调用方先停两侧一个
     tick 再复位（监听重入是幂等的）。Task 28 的监听只接受 **44.1k / 2 声道 / 16-bit**；
     Task 29 起再加 **48k 分数步长 SRC**（其余形态仍 `REC ERR unsupported`，不做格式转换）。
4. **监听混音点**：在 `sloop_core_render()` **之后**把 UAC 帧（经 SRC 到 44.1k）加进同一块；
   引擎输出为零，UAC 是唯一声源。`sloop_rec_mix()` 由 `firmware/main/app_audio.c` 的
   `app_audio_render` 调用（该文件是唯一的 `sloop_hal_audio_start` 调用点）。
5. **静音顺序（Task 29 定稿）**：进入联动 = `sloop_core_output_mute(true)` → `sloop_core_play(false)`
   → 音频钩子 `sloop_rec_monitor(true)`（开监听）；切回 LOCAL = 钩子 `sloop_rec_monitor(false)`
   （关监听）→ 恢复 mute/solo/选中轨 → `sloop_core_output_mute(false)`。钩子经
   `state_set_mode_audio(fn, user)` 注册（`main.c`，UI 启动前）。**两条路径都在状态锁内**调钩子
   （实现只置监听标志、不取状态锁），与 console/UI 的并发切换串行化；锁定到解除静音之间有一段
   **有意**的静音间隙。顺序固定写死，避免切换瞬间双声源或静默；监听开关非阻塞，故钩子可在状态锁
   上下文调用（不得 `vTaskDelay`）。
6. **录音（5E-6 Task 30 落地）**：只写 SD（`/sdcard/REC/`）；WAV PCM 16-bit 立体声、率 = 设备率、
   RIFF 32 位长度上限 4 GB。任务分工：采集任务只把原始字节写进 **1 MB PSRAM 写环**
   （`sloop_rec/src/writer.c`，不做文件 I/O）；写盘任务（**PSRAM 栈 4 096B，优先级 3**——低于音频
   5 与采集 4）每次取 **≥32 KB**，先过 `sloop_dyn`（默认配置全关 = 直通，状态缓冲在 PSRAM），
   再按 **512 B 小块** `fwrite`，同时累计 PCM 的 CRC32。停止时停止接纳、排空写环、`fseek(0)`
   回填 RIFF/data 长度、`fflush`/`fclose`；异常拔卡/写失败 ⇒ 停写并保留已写部分（`REC ERR sd_lost`），
   不 abort。
   - **为什么是 512 B 小块**（实测）：SDMMC 驱动对 PSRAM 缓冲做 cache 行对齐检查，整块（32 KB、
     文件偏移 44 起）写会走 bounce 路径、每次分配 **8 KB 内部 DMA 缓冲**（瞬时，但把
     `internal_min` 从 65 388 压到 57 848，跌破门线）；512 B 小块经 FatFS 扇区缓存转交后
     `internal_min` = **65 388**（≥61 440）。代价是每秒约 344 次小写，SD 仍远快于 176 KB/s 的需求。
   - **命名**：`<prefix>_YYYYMMDD-HHMMSS.wav`（`+date` 默认开，时间取板载 RX8130CE，`rtc_clock.c`
     1 s 缓存、只读）或回退 `<prefix>_NNNN.wav`（从 0001 起，`access()` 找第一个空位，最多 9999）；
     前缀默认 `FM1`、1..24 字符 `[A-Za-z0-9_-]`（`name.c` 纯函数，host 单测）。同名已存在且未给
     `OVERWRITE` ⇒ `REC ERR exists`（同一秒内二次 `REC START` 的可预期结果）。
   - **take 缓冲**：录音开始分配/清零 ≤10 s 的 PSRAM 缓冲（`10*rate*4`），采集回调同时拷贝前 10 s；
     `sloop_rec_take_to_pcm()` 复制给调用方（≤10 s、设备率、立体声交错 int16）。`REC TO SAMPLE`
     在命令层做声道平均 → `media_resample_to(22050)` → `media_normalize(30000)` →
     `sample_src_add_pcm()`，超出源容量时截断到剩余空间。
   - **REC WAV**：整份读入 PSRAM 再 `media_wav_parse`（`sloop_fs_read_all_ext` 解除通用 4 MB 限制，
     上限 **16 MB ≈ 90 s @48k**，供 60 s take 校验）；只读诊断，不改文件。
   - 无 SD ⇒ `REC START` 回 `REC ERR sd` 且不建文件；Recorder 页在 Task 31 显示 `NO SD CARD`。
   - 吞吐参考（算术值）：44.1k×2×2 = 176.4 KB/s；48k = 192 KB/s。
7. **任务与栈**：UAC 驱动后台任务**关闭**（`create_background_task=false`，省一条内部 RAM 栈）；
   事件处理由 `sloop_rec` 的常驻任务承担：`sloop_rec_evt`（**4 096B，PSRAM**，每 10 ms 调一次
   `uac_host_handle_events`）与 `sloop_rec_uac`（**4 096B，PSRAM**，链路在就开流并连续
   `uac_host_device_read`），都 `xTaskCreateWithCaps(..., MALLOC_CAP_SPIRAM)`。实测安装常驻内部堆
   （2026-12-09，同一构建的启动日志）：`uac_host_install` 前后 `internal_free` 82 487 → 82 091
   （**−396 B**，类驱动本体）；两条任务 + 互斥量 + 驱动 client 的惰性分配 82 091 → 81 379
   （**−712 B**；其中本组件自有的是 2×TCB + mutex，≤512 B，栈与环都在 PSRAM）。`ENG MEM` 的
   `internal_min` = **68 112 B**（≥61 440 门线）；10 min 监听 `ENG PERF` 的 `xrun` 增量 0、
   `duty_mean` 9.99%。采集/环消费、写盘（6 144B）、分析（4 096B）任务栈同样用
   `xTaskCreateWithCaps(..., MALLOC_CAP_SPIRAM)`；音频任务栈恒在内部 L2MEM（ADR-007）。
   - `start/stop` 每轮约 44 B 内部堆不回收（首验读数）；Task 28 的常驻流 + **失败退避**
     （打开/起流失败 100 ms→5 s 指数退避，读错误连续 3 次才停流重开）避免持续故障把
     `start/stop` 打成循环。
   - **Task 30 追加的常驻**：写盘任务 TCB（`xTaskCreateWithCaps` 的 TCB 仍在内部 RAM，约 356 B）
     + 二值信号量 + RX8130CE 设备句柄，合计 ≈0.5 KB；写环 1 MB、落盘块 32 KB、压限器状态与任务栈
     都在 PSRAM。`ENG MEM` 在首次写盘后 `internal_min` = **65 388**（≥61 440；SD 挂载本身另占
     ≈1.5 KB，属 Task 30 功能面）。
8. **门禁口径**：监听/录音期间 `xrun` 增量 0、`internal_min ≥ 61 440`；诊断自检
   `REC SELFTEST <sec>` 用合成正弦走同一压限+写盘路径，不依赖 UAC。
9. **监听 SRC 与失锁纪律（Task 29 定稿）**：`src.c` 是纯 C11 的流式分数步长线性插值器
   （`rec_src_t{pos, step, last[2], primed}`），跨块保持相位，host 单测直接编译。
   - 48k→44.1k：`step = 160/147`（输入帧/输出帧）。固定块输出 n 帧时，输入帧数**必须**由
     `rec_src_need_in(s,n) = ceil(pos + n*step)` 给出：256 帧块在 **278/279 帧**之间随相位切换
     （暂存 288 帧 × 4B 在 PSRAM）。**不能**用 `(n-1)*step+2 = 280` 固定多喂——每块多 1.36 帧会把
     `pos` 推过 -1，后续块变成重复/错位帧（Task 29 复审 C1；host `block feed` 用例回归）。
     44.1k 设备**直通**，不经过 SRC（`sloop_rec_mix` 的现有环读路径），`step = 1.0`。
   - 欠载：环读到的帧数不足时把尾部补零（静音），仍输出 n 帧；`under` 由 `rec_ring_read`
     记一次。**不静音切换**、不越界。
   - 失锁：每音频块 O(1) 读 `rec_ring_level_frames()`，`level_ms = frames*1000/rate`。
     掉出 **[250 ms, 1.4 s]** 记一次 `lock`（边沿标志 `s_lock_out`，回区间清掉；不静默）；
     `> 1.4 s` 时把填充度拉回 ~0.5 s，但**每块最多丢 0.25 s**（分几块完成，避免在音频回调里
     一次搬 ~300 KB PSRAM 撞出 xrun；`s_lock_out` 保持置位不重复计数）。
   - 关监听/断链：不在调用方 `rec_ring_reset()`（会与在飞采集端的丢最旧竞争 tail CAS，把
     `tail` 推过 `head`、level 回绕成满）；置 `s_reset_pending`，由音频任务（唯一读者）在下一块
     开头排空。`under/over` 不在关监听时清零，停止后仍可读上一轮计数。
   - 漂移微调：区间内每 **64 块**做一次，目标 500 ms；偏差 `> ±100 ms` 时 `ppm = ±200`
     （±0.02%，`src.c` 钳在 ±0.2%），否则 0。**不逐块抖动**。`step` 是输入/输出帧比，
     所以环偏高（> 600 ms）取 `+200`（消费更快）、偏低（< 400 ms）取 `−200`。
   - 已知限制：44.1k 直通没有 ppm 微调（只有失锁计数与过高丢弃）；双时钟长期漂移仍由
     `under/over` 计数判定（Task 28 的 10 min 直通实测为 0/0）。

### 实测数值（5E-1 Task 5 首验 + 5E-6 Task 28/29 回填，2026-12-08/09）

| 项 | 来源命令 | 值 |
|---|---|---|
| `usb_host_uac` 实际 pin 版本 | `dependencies.lock` / `idf_component.yml` | **1.5.1**（manifest `^1.5.1`） |
| FM-1 UAC alt 参数（率/声道/位深） | `FM1 UAC INFO` | iface=2、alts=1；alt 1：PCM、2ch、16-bit、subframe 2、{44 100, 48 000}；选 44 100 |
| UAC 驱动后台任务栈落点与高水位 | `internal_free` 差值 / 任务 hwm | 后台任务**关闭**；`sloop_rec_evt` / `sloop_rec_uac` 各 4 096B **PSRAM**（Task 28 起常驻）；两条任务 TCB + 互斥量 + client 惰性分配共 −712 B（自有 ≤512 B）；未在回显里单列 hwm（`REC INFO` 契约不含该字段） |
| 新增内部常驻（目标 < 6 KB） | `internal_free` 前后差 | **−396 B**（`uac_host_install`，Task 28 复测）+ **−712 B**（两条 PSRAM 任务/锁/client）；`internal_min` **68 112**（≥61 440）；`start/stop` 每轮 −44 B（见 §决策 7） |
| 1 s / 5 s 直读 frames/bytes | `FM1 UAC READ 1000` / `READ 5000` | 5E-1：44 733 / 178 932；221 150 / 884 600。5E-6（常驻流窗口差，静音输出）：**44 078 / 176 312**（1 s）、**221 441 / 885 764**（5 s）；`under=0 over=0 peak=0` |
| 10 min 监听 `under` / `over` / `lock` / `xrun` 增量 | `REC INFO` 每 60 s + `ENG PERF` 首末 | **0 / 0 / 0 / 0**（Task 29 复验，44.1k 直通：600 s 内 10 次采样，`frames` 2 653 214 → 26 503 840；`duty_mean` 10.32% → 10.32%，`late=0`；`internal_min` 67 980 ≥ 61 440） |
| `REC MONITOR on` 非阻塞回显 | console 往返（首次响应字节） | **1.4–2.2 ms**（旧实现最长 300 ms 环预填等待；预填 0.5 s 由音频任务完成，首次出声约晚 0.5 s） |
| 模式切换的监听/静音顺序 | `SYNC MODE companion` → `REC INFO` / `ENG OUT`；`SYNC MODE local` → … | 切换前 `REC MONITOR off`：companion ⇒ `monitoring=1 muted=1`（钩子真正打开监听）；local ⇒ `monitoring=0 muted=0`（先关监听再解除静音） |
| 采集环实际容量与 44.1/48k 各自的填充度 | `REC INFO` / `sloop_rec_state` | **393 216 B = 2.23 s @44.1k 立体声 int16**；监听预填 0.5 s（22 050 帧，由音频任务非阻塞完成，落在失锁/ppm 区间内）后消费。48k 走 SRC（step 160/147，host 数学用例覆盖）；真机 48k 端到端需操作员把 FM-1 `AUDIO > USB RATE` 设为 48k（本任务只验 44.1k 直通） |
| SD 实测写吞吐与 60 s take 的 xrun 增量 | `REC SELFTEST 5` / 60 s `REC START`→`STOP` + `ENG PERF` | **5 s 自检** 882 000 B（=5×44 100×4）、frames 220 500、crc 0x354b1c12，写盘约 2 s；**60 s take**（2026-12-09，44.1k 直通）frames **2 650 566** / bytes **10 602 264**（墙钟 60.000 s，期望 2 646 004，**+0.17%**）、`FS LS` size **10 602 308 = bytes+44**、`REC WAV` 回 frames **2 650 566**（与 STOP 相同）；`ENG PERF` **xrun 0→0**、`late=0`、`internal_min` **65 388**（≥61 440）；`REC INFO` 的 `under/over/wdrop` 全程 0 |
| 录音命名与覆盖 | `REC INFO` / `REC NAME` / `REC DATE off|on` / `REC START [OVERWRITE]` | RTC 有效 ⇒ `date=1`、`/sdcard/REC/FM1_20261209-054840.wav`；`REC DATE off` ⇒ `FM1_0001.wav`（序号找空位）；同一秒内二次 START ⇒ `REC ERR exists`，`REC START OVERWRITE` 才复用；非法前缀 ⇒ `REC ERR invalid` |
| `REC SELFTEST` 头与 CRC 复读 | `REC SELFTEST 5` → `REC WAV <path>` | `REC WAV rate=44100 ch=2 bits=16 frames=220500`；CRC 非零（同为 PCM 字节的 CRC32） |
| Record → 采样源 → 槽（桥） | 5 s take → `REC TO SAMPLE TAKE0001` → `SMP SRC LIST` → `UI SAMPLE MARK equal` → `SMP BUILD 0 chop` → `SMP INFO` | `SMP SRC ADD n=1`；行 `frames=151349`（=302 699/2，22 050 Hz 单声道）；8 个等分标记 ⇒ `SMP BUILD slot=0 zones=8`、`SMP INFO` 槽 0 `USED name=TAKE0001 zones=8` |
| 共存验证（UAC 开流前后 MIDI） | `FM1 STATUS` / `FM1 PING` | 两次读期间与之后均 `link=ready`、`FM1 PING ms=1`；5E-6 常驻流 10 min 后 `FM1 STATUS link=ready`、`rx/tx=1672/1672 drops=0`（采集不破坏 MIDI 会话） |

## 后果

- **正面**：联动模式终于「能听见 FM-1」；监听与录音共用一条采集流，不需要两套 USB 会话；
  WAV 保真（设备率、不重采样）；录音不碰内部 flash，符合 ADR-009 的 xrun 纪律。
- **负面/代价**：多一个 USB 类驱动与后台任务，内部 RAM 更紧（门线不变，目标增量 < 6 KB）；
  监听链路常开 SRC（设备只给 48k 时），多一层分数步长与漂移修正的调试面；录音依赖 SD 卡，
  无卡时能力降级为诊断自检 + 操作员项。
- **风险**：
  - 驱动后台任务已按 Task 5 首验改为**关闭**、事件任务自建在 PSRAM（常驻内部堆 −756 B），
    规格 §6.4 的 vendored 补丁风险不再需要；Task 28 只需沿用同一配置。
  - `uac_host_device_start/stop` 每轮约 44 B 内部堆不回收（INFO 的 open/close 稳定）；Task 28
    的常驻流 + 失败退避（读错误连续 3 次才重开）避开轮询式 start/stop；若将来要按需停流
    须先复测或上报上游驱动。
  - FM-1 只列 48 kHz 时 SRC 常开；若漂移修正方向写反，长时间监听会周期性欠载/溢出——以
    `under`/`over`/`lock` 计数而不是「听起来还行」判定。Task 29 的 SRC 只做 48k→44.1k；
    44.1k 直通 10 min 实测 `under/over` 均为 0（ppm 微调只在 SRC 路径启用）。
    48k 真机端到端仍列为操作员待办（FM-1 面板的 USB RATE）。
  - 拔卡/掉电的写盘中断只保证「保留已写部分 + 头回填」，不保证文件可播；文件有效性由
    `REC SELFTEST` 与真机操作员项覆盖，不伪造通过。
- **后续**：Task 5 已回填首验数值；Task 28 已回填采集环容量/监听 10 min（under/over/xrun 全 0）/常驻内部堆；
  Task 29 已落地 48k→44.1k SRC、失锁纪律与非阻塞预填、模式切换的监听/静音顺序（真机 44.1k 直通
  10 min 复验；48k 端到端 = 操作员待办）。SD 写吞吐与 60 s take 归 Task 30。板载麦克风/线路输入
  （DI-113）与 FLAC 不在本 ADR 范围（规格 §8 第 7/11 行）。
