# 阶段 5E 设计：声音设计三页重做 + MIDI patterns 库 + Recorder（UAC1 → WAV）

> 上游蓝本：Sloop Go 1.8.0（`ed941b5`）的 `ui/{SamplesScreen,SamplesEditor,DrumSynthScreen,Fm6Screen,Fm6Editor,Fm6Diagram,MidiBrowserScreen,ClipUi,RecorderScreen,RecorderEditor}.kt`、
> `proto/{Smp,Dsyn,Fm6}.kt`、`audio/{UsbRecorder,Wav,WaveStore,Dynamics,Spectrum}.kt`、`store/{PatternStore,DefaultClips}.kt`；
> 协议权威 = `third_party/sloop-fm1/web/EDITOR_PROTOCOL.md`（本仓库摘要 `docs/research/editor-protocol.md`）。
> 整理日期：2026-12-08（只读侦察产出）。
> 上游基线复核：sloop-fm1 `bac9c05`（v2.8.5 / 协议 v12）与 sloop-fm1-go `ed941b5`（1.8.0）与阶段 4/5 基线一致。
> **本次已目检 PNG**：`third_party/sloop-fm1-go/screenshots/{4,5,6,8,9,10,11}.png`。
> **截图编号订正**：对齐规格 §2.2 把 Recorder 标成 `10.png`，实际 `10.png` = Live、`11.png` = Recorder（`9.png` = Mixer）。本文以实际目检为准。

## 1. 目标与非目标

**目标**（用户 2026-12-08 指示：把 Sloop Go 的对应页面与体验**最大程度**移植到 Tab5）：

1. **Samples 页重做**：USR1–4 槽卡 + 波形显示 + Chop 切片面板 + Files 模式；吸收 **DI-34**（SD/FATFS 的 WAV 导入），并给出 Chop 与采样槽组装的设备侧实现。
2. **Drum synth 页重做**：SYN1–4，每 kit 16 lane × 22B（24 个 Tab5 虚拟字段），TONE/NOISE/FILTER/OUTPUT 卡片 + 16 lane 垫 + Store/Copy/Use/Reset/命名，版式对齐 Sloop Go。
3. **FM6 页重做**：槽库条 + 算法链图（32 算法自绘）+ 6 张算子卡（每卡 21 个密排旋钮）+ LFO/PITCH EG + Live/Store。
4. **MIDI patterns**：本机 pattern 库（存 / 取 / 改名 / 删除 / 缩略图 / 载入某轨），整页新增。
5. **Recorder**：FM-1 的 UAC1 音频 → 监听进 ES8388 **且** 写成 WAV；压限器；频谱 / 波形 / 声像 / 电平。**「联动下 Tab5 不出声」由此收口。**
6. **联动语义补齐**：上述三张声音设计页在 COMPANION 下**读得到、写得动**（`SMP_*` 11–15、`DSYN_GET/PUT` 73/74、`FM6_*` 68–71）——这是 5E 与阶段 4 的最大差别（ADR-014 附录 A 曾把这三族显式排到本阶段）。
7. **DI 收口**：DI-34（文件导入）、DI-37（屏上文本输入）、DI-59（`EDP_ARGS_MAX`）、DI-36/DI-38（掉电语义改为「可见」）。

**非目标**（本阶段不做，理由见 §8）：

- FLAC 录音（roadmap 标注「可选」）；录音只写 WAV 16-bit PCM。
- DSYN kit 与 FM6 voice 的**文件**导入导出（Sloop Go 的手机文件系统功能；Tab5 的持久化走 DSU/bank，见 §8 裁决）。
- MIDI patterns 的「长按拖入卷帘」手势（Tab5 用「选中行 → LOAD → 目标轨」；理由见 §8）。
- 采样录制（麦克风/USB）作为**独立入口**：Samples 页的 Record 复用 Recorder 的 UAC 采集环（5E-6 接通），不做本机麦克风（ES7210）采集。
- 5F 的新壳/主题/字体；SYSTEM 设置页归并（保留现状，5F 一次性换壳）。
- `main` 合并（沿用用户 2026-11-24 决定）。

## 2. 上游事实（决定行为的要点）

### 2.1 Samples（`5.png` 目检 + `SamplesScreen.kt` 873 行 + `Smp.kt` 458 行）

- **页眉**：`Samples`；槽下拉 `U1 ▾ <name> · <zones>z`（打开 = 列出 USR1–4 + `Erase USRn`）；**名字输入框**（8 字符，`A–Z0–9` 上限 8）；`Send`；`Play on` + 三个按住式轨钮 `1/2/3`（按住 ~0.5 s 才发 `smpUseOn`）。
- **主体一张 Sound 卡**：`Chop` / `Files` 两个 FilterChip；`Open`（文件多选）/ `Record`（麦克风，含输入下拉与电平）/ 拾音头切换；一行提示；然后是 FILES 面板或 CHOP 面板。
- **FILES 模式**：用量条 + `<秒> / <上限秒>`；每个文件一行 = 播放、文件名、根音选择器（C1..C7 = MIDI 24..95）、loop 模式（one shot / loop / loop+tail，tail 时出现区间滑条）、该 zone 的键域 `lo–hi`、时长、删除；`Clear list`。键盘分配按根音排序取中点（`Smp.keySplit`）。**`ed.files` 是内存中的多文件列表**（≤16 个 `ZoneIn(name, samples, root, lo, hi, loop, ls, le)`；`SamplesScreen.kt:120,171-184,458-519`）：`Open`/`Add files` 依次解码 WAV 进内存并追加 zone，`Chop` 只对**单个**源切分——Tab5 侧对应 §3.2 的 `sample_source` 模型（多行 = 多 zone）。
- **CHOP 模式**：波形画布（140dp）——点空白 = 加标记（`chopSnap` 吸附到 ±50 ms 内最强的起音）、点标记 = 选中并试听、拖标记 = 移动（受相邻标记钳位）、长按标记 = 删除；标记上画序号 + 将落到的键名；**chop 区间着色**；选中 chop 一块面板：▶ 试听、`Chop n · <note>`、`keep` 开关、删除、`len` 拖带（`‹`/`›`，`Full` 复位）、`pos` 四个微调（−50/−10/+10/+50 ms）；标记工具一行：`Chop on hits` + `sens 1..10`、`Grid` + `BPM` + `div`（1 bar/½/¼/⅛/1/16）、`Equal` + `n`、`key`（36..84）、模式（一 chop 一键 / 选中 chop 覆盖全键盘）、`loop`（one shot/loop）、`max len`（—/0.25/0.5/1/2 s）；用量条 + `Fit`；`All` / `None` / `Clear`。
- **底部固定**：chop 键垫（最多 16 个，显示 `n <note>`，选中态实色）。
- **数据事实**：槽 = 480B 头（`FSMP` v1、zone 数 1..16、名字 8B、数据长、CRC32(zlib)、16×28B zone）+ IMA ADPCM 4-bit，**22 050 Hz 单声道**，槽总长 `0x14000`（81 920B）、数据从 **+512** 起、`MAX_DATA = 81 408B`、最多 16 zone；zone 里 `rate = round(RATE/44100*65536)`、`root×16`、loop start/end、predictor/index@loop、lo/hi/looped。（`proto/Smp.kt:17-30`、`docs/research/editor-protocol.md` §6、`third_party/sloop-fm1/tools/sampleio.py:253`）
- **Chop 算法**（`Smp.kt:331-430`，作者注明移植自上游 `web/editor.html` 的 `CH` 块）：帧长 `HOP=128`（5.8 ms）；novelty = 一阶差分对数能量相对前两帧的最大值的上升量，`l[f] > −3.5` 才计；起音点 = 帧内 ≥30% 峰值处再前移 `PRE=32`（1.5 ms）；`chopHits` 阈值 `thr = 0.15 + (10−sens)·0.08`、门限 `−(0.5 + sens·0.35)`、最小间隔 60 ms；`chopSnap` 窗 ±50 ms、novelty 下限 0.12；`chopGrid`/`chopEqual`/`chopList`/`chopPick`/`chopFit`；`chopZones` 逐 chop 淡入 22 / 淡出 132 采样、整体峰值归一 30 000、`key0 + j` 一键一个。
- **注意**：`web/editor.html` **未 vendored**（仓库内只有 `web/EDITOR_PROTOCOL.md`）⚠️；`sloop-fm1` 的固件与 `tools/` 里**没有** chop 标记算法（`firmware/src/slicer.c` 是 SLICE 引擎的切片播放，`tools/sampleio.py` 的 `onset()` 只是「首个超过 2% 峰值」的裁剪，不是本面板的起音检测）。仓库内的权威参照因此是 `sloop-fm1-go/.../proto/Smp.kt`（逐行常量）与 `third_party/sloop-fm1/tools/sampleio.py`（逐字节 slot 组装，作 C 侧的 oracle）。

### 2.2 Drum synth（`6.png` 目检 + `DrumSynthScreen.kt` 487 行 + `Dsyn.kt` 142 行）

- **页眉**：`Drum synth` + `SYN1 ▾`（USR kit 选择）+ kit 名 + `Reset`（从工厂源还原当前 lane）。
- **动作卡**：存储提示（`Stored on the FM-1` / `Not stored yet: kept in RAM until you press Store`）；`Store`（四 kit 一起落盘，播放中 rc 3 = `Stop the song first`）、`Use on drum track`、`Save file` / `Open file`（JSON，App 侧）、名字输入（8 字符）、`From <工厂 kit> ▾` + `Copy`。
- **参数卡（双列 staggered）**：`TONE`（11 旋钮：WAVE/PITCH/FINE/BEND/B.TIME/HOLD/DECAY/LEVEL/2ND/2ND LVL/CLICK）、`NOISE`（7：NOISE/CLAP/LEVEL/HOLD/DECAY/HPF/CHIP）、`FILTER`（5：FILTER/ON/CUTOFF/RES/ENV）、`OUTPUT`（2：DRIVE/LEVEL；另加 CRUSH 位宽 / S&H 两个 kit 级伪旋钮）——合计 25 + 2。Tab5 侧是 **24 旋钮**（`ON`/`FALL` 折进 `FLT_MODE` 的 7 个枚举值，ADR-011 §2）+ 2 个 kit 级伪旋钮。
- **底部固定**：16 lane 垫（`KICK SNARE CLAP HAT OPEN HAT LOW TOM HI TOM CRASH RIDE SHAKER CONGA RIM COWBELL CLAVE KICK 2 SNARE 2`），按住即切 lane + 试听。
- **数据事实**：协议 22B/声部、`DSYN_USER=64`、4 kit、16 lane；Tab5 的 24 个虚拟字段与组合位规则见 ADR-011 §2；写入经 `DSYN_PUT` part 0..15（一条 = 一个 lane 的 22B）+ part 16（name 8B + crush + src）+ part 17（套用工厂 kit）。
- **驱动语义**：拖动中合并（80 ms 防抖，松手立刻 flush），按 lane 脏集提交；`Store` 是唯一落盘路径（DSU 随 settings）。

### 2.3 FM6（`4.png` 目检 + `Fm6Screen.kt` 680 行 + `Fm6Diagram.kt` 128 行 + `Fm6Editor.kt` 100 行）

- **页眉**：`FM6 patches` + `Live` / `Store` 两个 FilterChip（右上 `live` 状态字）。
- **库条卡**：`Track` + 三条轨 chip（`1 · FM6` / `2 · PHYS` / `3 · NOISE`）+ `Read from track` / `Send to track`；若该轨不是 FM6，给一行提示 + `Switch track n to FM6`；`Slot` + 槽下拉（`F1..F8` 工厂 + `B1..B27` 银行，`▶` 标当前 PTCH 槽）+ `Load into editor` / `Store in Bn` / `Use on track n` / `Erase`。
- **Voice 卡**：`NAME` + 名字、`Init` / `Random` / `Random+`；**算法链图**（算子方框、调制连线、载波填充、橙色反馈环、可点选算子）；`ALG n ▾`；`FB` / `TRNSP` / `OKS`。
- **6 张算子卡**：每卡标题 `OPn` + 输出电平 `×n.nn`；三行密排旋钮 `R1..R4 / L1..L4`（8）、`BP LD RD LC RC RS AMS KVS`（8）、`OL MODE FC FF DET`（5）= **21 = 算子字段数**；底部 EG 曲线。
- **LFO / PITCH EG**：并排两张卡（7 + 8 旋钮）。
- **文件卡**：DX7 SysEx 导入（32 voice bank / 单 voice）、导出 voice、导出 bank、把导入的 bank 一次写进 B1..Bn（`fm6StoreCartridge`）。
- **数据事实**：155B patch = 6 算子 × 21B + 29B 全局；名字 145..154；`ALG` = 全局字段 8，写它必须同锁清 `P_E0`（ADR-011 §6）；协议 `FM6_GET/PUT` target 0 轨 / 1 银行槽 0..26 / 2 工厂 0..7，128B packed DX7 patch 全 7-bit；`FM6_LIST` / `FM6_ERASE`。

### 2.4 MIDI patterns（`8.png` 目检 + `MidiBrowserScreen.kt` 156 行 + `PatternStore.kt` 195 行 + `ClipUi.kt` 265 行）

- **页眉**：`MIDI patterns` + `Piano roll` / `Drums` 两个 chip。
- **列表卡**：缩略图（鼓 = 每 lane 一行 × 64 列的格子；钢琴 = 音高区间内的音符条）、名字、`<steps> steps · <n> notes|hits`，按钮 `Load` / `Rename` / `Delete`。
- **语义（关键）**：**纯 App 侧库**——文件是 `files/midi/{piano|drum}/<name>.mid`（标准 MIDI 文件，format 0，480 PPQ，16 分 = 120 tick，鼓走通道 10、lane→GM 音高表 `36,35,38,39,42,46,44,37,40,43,48,49,51,70,63,56`）；首次运行有内置种子曲（可改名/删除，不会被重新播种）。`Load` 不做「导入 MIDI 给 FM-1」，而是**把 clip 应用成该轨的图案**：`applyClip` 先把轨 LEN 撑到 clip 长度（`P_E0` 区域的参 29），再按 `base += clip.length` 平铺到 LEN，**整轨替换**音符（钢琴）；鼓则逐 lane 位与力度档（`lvlVel` 45/70/127/100）读改写，lvl 不变时保留 rat。
- 缩略图与「长按拖入卷帘」是 UI 细节；后者依赖跨页拖动，Tab5 不做（§8）。

### 2.5 Recorder（`11.png` 目检 + `RecorderScreen.kt` 755 行 + `RecorderEditor.kt` 341 行 + `Dynamics.kt` 124 行 + `Spectrum.kt` 105 行）

- **页眉**：`Recorder` + `Rec`（录制中变红 `Stop`）+ `Test input` / `Stop test` + 计时；右上 `input test` / `● REC <size>`。
- **设置卡**：`NAME`（前缀，默认 `FM1`）+ `+ date`（`_yyyymmdd-hhmmss`）+ 目标文件夹；第二行：`Input`（下拉 = 系统音频设备列表，含 `USB-Audio - Felucca`，刷新钮）、`File`（WAV/FLAC）、`Rate`（44.1/48 kHz）、`Bits`（16/24/32f）、`Ch`（2/1）、`Compressor` / `Limiter` 开关、预计体积（`22.0 MB / min · 4 GB ≈ 186 min`）。
- **两行旋钮卡**：Compressor 6（THR dB/RATIO/ATK ms/REL ms/KNEE dB/GAIN dB）、Limiter 2（CEIL dB/REL ms）、Waveform 2（ZOOM/SPEED）。
- **四个分析器卡**（各有电源开关，关掉就不分析不绘制）：Spectrum（192 点、20 Hz–20 kHz 对数轴、−90..0 dBFS、3 dB/oct 倾斜、Hann 4096 点 FFT）、Waveform（DJ 式右缘最新、ZOOM 是窗宽 10 ms..60 s、SPEED 5..100%）、Pan（半圆 + 子午线）、Level（双通道 + `clip` 灯 + `GR`）。
- **语义**：FM-1 的 USB 音频（主输出，等价 DAW 看到的声卡输入）→ 文件；`Test input` 只表头/表图不写盘；FM-1 开始播放时自动进 test（有麦克风权限时）；`Dynamics` 在**计量与写盘之前**（压缩器 feed-forward 峰值 + 软拐点 + dB 攻击/释放；限幅器 2 ms 前视 + 释放平滑，开启时音频晚 2 ms）；录音名重复要确认覆盖。
- **依赖事实**：FM-1 的 UAC1 = 立体声 16-bit、44.1/48 kHz（由 FM-1 的 `AUDIO > USB RATE` 决定）、`bcdDevice 3.11`（`docs/research/m-wave-fm1-hardware.md` §2.1）；同一 USB 设备上 MIDI 与 UAC1 并存。
- **采样槽号范围（审核补正 2026-12-08）**：上游协议文档 `web/EDITOR_PROTOCOL.md:65` 写 `SMP_BEGIN | slot 0..2`，是 **USR4 落地之前的陈旧值**；固件 `third_party/sloop-fm1/firmware/src/eng_sample.c:43` `SMP_USER_SLOTS = 4`，`SMP_BEGIN/WRITE/END/ERASE` 实际接受 **0..3**（USR4 从 2.4 起落 `0xE7000..0xFAFFF`）。**实现与页面按 0..3**；Task 9 在 `docs/research/editor-protocol.md` §6 就地订正并注明来源，不改协议理解。

### 2.6 Tab5 侧既有事实（本阶段必须尊重的）

- **页表**：13 页 / 8 组；`APP_STATE_PAGES=22`；注册表与 est：MIXER 10 240 / PROJECTS 8 192 / PRESETS 12 800 / SONG 1 024 / DSYN 7 168 / FM6P 7 168 / SYSTEM 10 240 / TOOLS 3 584 / DEVICE 3 072 / SEQUENCER 1 536 / LIVE 1 024 / SOUND 8 704（`page_layout.c:50`）/ SAMPLE 6 144（`page_layout.c:56`）；**Σest = 80 896**（`docs/dev/reference/verification-gates.md` 现行行与 5D-3 读数一致）。
- **组 Σest**：MIXER 10 240 / EDIT 8 704 / MIX 3 584 / SYNTH 20 480 / SEQ 2 560 / SONG 1 024 / FILE 20 992 / SYS 13 312。
- **池不变量**（ADR-005 §5）：`base + max(源组全建 Σest + 目标页 est) + 4 096 ≤ 63 120`，`base` 取 11 624（保守 11 936）、实测 ≈14 000；逐页真门禁是 `free ≥ est`，不是 Σest。
- **最坏有序对**（现状）：SYNTH 20 480 → PRESETS 12 800 = 33 280，账面 49 000（base 11 624）/ 51 376（base 14 000）。
- **SAMPLE 不是独立页面**：它由 `page_layout.c` 的 `PARAM_PAGES` 表 + `page_params.c` 构建（6 个真实槽，`edit[5]/[7]` 是上游占位空槽），`page_sample.c` **不存在**。重做 = 从参数页框架里摘出，改成独立页。
- **DSYN / FM6P 是独立页面**（`page_dsyn.c` 22 对象 / `page_fm6p.c` 24 对象），重做 = 版式重排，字段页/http 语义保留。
- **文本输入不存在**（DI-37）：键盘有 `A–Z / 0–9 / space / enter / del / backspace / esc`（`input_map.h` 键码表），但底层 `A–Z` 全是演奏键，模态必须**先于**演奏路由吞键。
- **本地音频**：`SLOOP_HAL_AUDIO_RATE=44100`、`FRAMES=256`、单 `render_fn`（`sloop_hal.h:10,17-27`）；`sloop_core_output_mute()` 是联动静音原语，渲染仍跑引擎（ADR-014 §A.6）；音频任务栈必须在内部 L2MEM（ADR-007）。
- **USB host**：FM-1 接口 0 = Audio Control、1 = MIDI Streaming（已 claim）、2 = Audio Streaming（alt 0/1，**未 claim**，留给 5E）；`internal_free` 稳态 ≈73.6 KB、`internal_min` ≈72.4 KB（ADR-013 实测）；门线 `internal_min ≥ 61 440`。
- **`EDP_ARGS_MAX = 384`**（`editor_proto.h:20`）**装不下** `DSYN_GET` 约 416 参数、更装不下 `SMP_END` 的 480B header（pack7 后 549 参数）——DI-59 必须在 5E 开头关掉。
- **存储分区**：`sloopstore` 完整映射上游 `[0x97000,0xFF000)`（无空余）；`storage` = FAT `0x788000`（7 897 088 B ≈ 7.53 MiB），**当前未挂载**（全仓库无 `esp_vfs_fat*` 调用），文档定位「留给非 SLOOP 资产」（`partitions.csv:6`）。
- **SD**：BSP 提供 `bsp_sdcard_mount()`（4-bit SDMMC，D0..D3 = G39..G42、CLK G43、CMD G44；`m5stack_tab5.h:124-134`），无需自写引脚。
- **FM-1 的协议族**：`SMP_*` 11–15（写 flash；⚠️ 2026-12-08 真机核对：设备对 SMP 不查播放态，见 `docs/research/editor-protocol.md` §7 注 4，Tab5 自行在走带中拒绝）、`DSYN_GET/PUT` 73/74、`FM6_GET/PUT/LIST/ERASE` 68–71 全在 v12 里，**Tab5 一行都没实现**（`editor_proto.h:21-26` 无这些常量）；ADR-014 附录 A 明确把这三族排到本阶段。

## 3. 架构

### 3.1 分层与数据流（守既有纪律）

```
页面（sloop_ui） ──只读──► AppState 投影（sloop_state）+ view 窄读口
      │                        ▲
      │ EditCmd / 动作函数       │ 每拍 sync / provider
      ▼                        │
state_apply ── LOCAL ────────► sloop_core / sloop_store（同步、引擎锁）
      └────── COMPANION ──────► fm1_ctrl 队列 → fm1_state 工作壳 → editor_proto → usb_fm1
                                                     ▲
媒体/音频服务（不属于页面）：                          │
  sloop_media（纯函数：WAV/ADPCM/Chop/SMF/压限/频谱）   │
  sloop_fs（FATFS storage + SD）                      │
  sloop_sample（source 模型 + 异步 job：解码→组装→本地写 / SMP 上传）──┘
  sloop_rec（UAC1 采集环 → 压限 → 监听混音 / WAV / 分析）
  sloop_patterns（pattern 库：SMF 读写 / 列表 / 种子）
```

规则（沿用 AGENTS §1/§8 与 5C 的抗目标）：

1. **页面不 include 引擎私有头、不拼 SysEx、不直接做文件 I/O**；动作走命令，读走状态投影/窄读口。
2. **协议与存储编解码不进页面**：`editor_proto`（帧/参数）、`fm1_state`（会话/工作流）、`sloop_store`（对象/CRC/torn-write）各自负责。
3. **同步路径不阻塞**：采样上传、DSYN/FM6 下发、录音写盘都在各自任务里；`fm1_state` 一次至多一个 outstanding 写。
4. **音频线程纪律**（ADR-007）：UAC 环、分析、写盘都在独立任务；音频任务只做「混 UAC 块」；任何新任务栈默认 PSRAM（`xTaskCreateWithCaps`），音频任务栈保持 L2MEM。
5. **COMPANION 下本地引擎仍静音**（`sloop_core_output_mute`），监听混音发生在**引擎输出之后**，不改变融合纪律。

### 3.2 新增公共接口（签名草案；实现细节由各 Task 决定）

```c
/* components/sloop_media/include/sloop_media.h —— 纯函数，无 I/O / LVGL / FreeRTOS，host 可测 */
typedef struct { uint32_t rate; uint16_t channels, bits; uint32_t frames; } media_wav_info_t;
bool media_wav_parse(const uint8_t *d, size_t n, media_wav_info_t *out);
/* 解码到 int16 单声道（多声道混音、8/16/24/32/float），输出缓冲由调用方（PSRAM）提供 */
bool media_wav_decode_mono(const uint8_t *d, size_t n, int16_t *out, size_t cap, size_t *frames, uint32_t *rate);
size_t media_resample_to(const int16_t *in, size_t n, uint32_t from, uint32_t to, int16_t *out, size_t cap);
void media_normalize(int16_t *x, size_t n, int16_t peak /* 30000 */);
size_t media_ima_encode(const int16_t *x, size_t n, size_t loop_start, uint8_t *out, size_t cap);
typedef struct { const int16_t *s; size_t n; uint8_t root, lo, hi, loop; float ls, le; } media_zone_t;
bool media_slot_build(const char name[8], const media_zone_t *z, size_t nz,
                      uint8_t hdr[480], uint8_t *data, size_t cap, size_t *len);

/* Chop（常量与 Smp.kt 一致；HOP=128 / PRE=32 / FADE 22·132 / 16 chops） */
typedef struct { float *nov, *lvl; size_t frames; } media_novelty_t;
void media_chop_novelty(const int16_t *x, size_t n, media_novelty_t *out);      /* 调用方给 PSRAM 缓冲 */
size_t media_chop_hits(const int16_t *x, size_t n, const media_novelty_t *nv, uint8_t sens,
                       uint32_t *pos, size_t cap);
uint32_t media_chop_snap(const media_novelty_t *nv, size_t n, uint32_t pos, float win_s /*0.05*/);
size_t media_chop_grid(uint32_t start, uint32_t end, float bpm, float beats, uint32_t *pos, size_t cap);
size_t media_chop_equal(uint32_t start, uint32_t end, uint8_t parts, uint32_t *pos, size_t cap);
/* 标记 → chop（每个到下一个标记为止，可切 maxlen），以及 chop → zone */
typedef struct { uint32_t start, end, full; uint8_t off, idx; } media_chop_t;
size_t media_chop_list(const uint32_t *marks, size_t nm, uint32_t total, uint32_t maxlen,
                       media_chop_t *out, size_t cap);
size_t media_chop_pick(const media_chop_t *ch, size_t n, uint8_t mode, uint8_t sel,
                       media_chop_t *out, size_t cap);
uint32_t media_chop_fit(const media_chop_t *ch, size_t n, uint32_t room);

/* components/sloop_media/include/sloop_smf.h —— pattern 交换格式 */
typedef struct { uint8_t start, len, pitch, vel; } sloop_clip_note_t;
typedef struct { uint8_t kind; /* 0 piano / 1 drum */ uint8_t length; uint16_t count; } sloop_clip_t;
bool smf_parse(const uint8_t *d, size_t n, uint8_t kind, sloop_clip_t *c, sloop_clip_note_t *notes, size_t cap);
size_t smf_write(const sloop_clip_t *c, const sloop_clip_note_t *notes, const char *title,
                 uint8_t *out, size_t cap);

/* components/sloop_media/include/sloop_dyn.h —— 压限器（Dynamics.kt 的移植） */
typedef struct { bool comp_on; int8_t thr_db; uint8_t ratio10, atk_ms, rel10, knee_db, makeup_db;
                 bool lim_on; int16_t ceil10, lim_rel10; } sloop_dyn_cfg_t;
typedef struct sloop_dyn sloop_dyn_t;   /* 实例 + 看前窗状态（4n 个 float，调用方给 PSRAM） */
size_t sloop_dyn_size(uint32_t rate);   /* 9 + 4·max(8, rate·2/1000) 个 float */
sloop_dyn_t *sloop_dyn_create(uint32_t rate, uint8_t ch, float *buf, size_t len);
void sloop_dyn_reset(sloop_dyn_t *d);
void sloop_dyn_process(sloop_dyn_t *d, int16_t *interleaved, size_t frames,
                       const sloop_dyn_cfg_t *cfg, int8_t *gr_db_out, uint8_t *clip_out);

/* components/sloop_media/include/sloop_spec.h —— 频谱/声像/电平 */
#define SLOOP_SPEC_POINTS 192
typedef struct sloop_spec sloop_spec_t; /* 4096 点 Hann FFT 的预计算表（PSRAM） */
size_t sloop_spec_bytes(uint32_t rate);
sloop_spec_t *sloop_spec_create(uint32_t rate, void *mem, size_t len);
void sloop_spec_analyze(sloop_spec_t *s, const int16_t *mono, size_t n, float *out /*192*/);
float sloop_spec_freq(size_t point);
bool media_wav_write_header(uint32_t rate, uint16_t channels, uint16_t bits,
                            uint32_t frames, uint8_t out[44]);
```

```c
/* components/sloop_core/include/sloop_core.h —— FM6 128B packed ↔ 155B live patch（审核补正 2026-12-08） */
void sloop_core_fm6_patch_pack(const uint8_t patch[SLOOP_FM6_PATCH_SIZE],
                               uint8_t packed[SLOOP_STORE_BANK_PACKED]);
bool sloop_core_fm6_patch_unpack(const uint8_t packed[SLOOP_STORE_BANK_PACKED],
                                 uint8_t patch[SLOOP_FM6_PATCH_SIZE]);
```

- **出处与语义**：逐行照上游 `third_party/sloop-fm1/firmware/src/eng_fm6.c:82-146` 的 static `fm6_sanitize/fm6_unpack/fm6_pack`；这三个函数**已经在 sloop_core 的编译单元里**（`engines.c → eng_fm6.c`，`store_tab5.c:1185` 的 `sloop_store_bank_current` 就调 `fm6_pack`），本阶段只把入口暴露成公共纯函数，不改语义。
- `unpack` 保留 sanitize 语义（`i < FP_NAME` 的字段按 `fm6_max()` 钳位、名字段非可打印字符换成空格、`ALG` 掩到 31）；**packed 里一条记录不用的位直接忽略**（如 `b[110]` 的高 3 位），不报错；`pack` 侧对 155B 的越界值同样先掩位。`unpack` 的 `bool` 只表达「入参有效」（NULL ⇒ false），内容异常不返回失败（与上游「越界位忽略」一致）。两个函数都是纯函数（不取引擎锁、无副作用）。
- **为什么必须在这里**：协议 `FM6_GET/PUT` 传 128B packed（全 7-bit），`sloop_store_bank_*` 只吃/吐 128B（`SLOOP_STORE_BANK_PACKED=128`），不能直接套到任意轨；而页面与 `fm1_state` 的边界只见 **155B live patch**。转换只此一处（§8 第 19 行）。

```c
/* components/sloop_fs/include/sloop_fs.h —— 挂载与文件（只给服务层用，页面不直接调） */
esp_err_t sloop_fs_init(void);                 /* 挂 storage（FATFS+WL）与 SD（BSP）；失败可见 */
bool sloop_fs_ready(sloop_fs_vol_t vol);       /* FS_STORAGE / FS_SD */
esp_err_t sloop_fs_stat(sloop_fs_vol_t v, sloop_fs_stat_t *out); /* 容量/剩余/路径 */
esp_err_t sloop_fs_list(sloop_fs_vol_t v, const char *dir, const char *ext,
                        sloop_fs_entry_t *out, size_t cap, size_t *count);
esp_err_t sloop_fs_read_all(sloop_fs_vol_t v, const char *path, uint8_t **out, size_t *len, size_t max);
esp_err_t sloop_fs_write_file(sloop_fs_vol_t v, const char *path, const uint8_t *d, size_t n);
esp_err_t sloop_fs_remove(sloop_fs_vol_t v, const char *path);
```

```c
/* components/sloop_rec/include/sloop_rec.h —— UAC1 采集 + 监听 + 录音 */
typedef struct {
    uint8_t uac;            /* 0 无 / 1 已开流 / 2 错误 */
    uint32_t rate; uint8_t channels, bits;
    uint8_t monitoring, recording;      /* 0/1 */
    uint32_t frames; uint32_t bytes;    /* 本次 take */
    uint16_t peak[2]; int16_t gr_db; uint8_t clip;
    uint32_t xrun, under, over;         /* 音频环：欠载 / 溢出 */
    const char *file;                    /* 最近一次 take 的路径（空 = 无） */
} sloop_rec_state_t;
esp_err_t sloop_rec_init(void);          /* 安装 usb_host_uac、建环/任务；FM-1 未接 = 空转 */
void sloop_rec_state(sloop_rec_state_t *out);
esp_err_t sloop_rec_monitor(bool on);
esp_err_t sloop_rec_record(bool on);     /* 只有 SD 就绪时可开 */
/* 由 main 的音频 render 包装调用：把 UAC 环（经 SRC 到 44.1k）加进已静音的引擎块 */
void sloop_rec_mix(int32_t *block, uint32_t frames);
/* 分析器取数（页面 30 ms 拍调；内部 15 Hz 更新） */
void sloop_rec_analyze(sloop_rec_an_t *out);   /* spectrum[192] + wave lo/hi[256] + pan + level */
```

```c
/* components/sloop_patterns/include/sloop_patterns.h —— pattern 库（FATFS storage） */
typedef struct { char name[41]; uint8_t kind, steps; uint16_t notes; } sloop_pattern_info_t;
int sloop_patterns_list(uint8_t kind, sloop_pattern_info_t *out, size_t cap);
bool sloop_patterns_read(uint8_t kind, const char *name, sloop_clip_t *c, sloop_clip_note_t *notes, size_t cap);
bool sloop_patterns_save(uint8_t kind, const char *name, const sloop_clip_t *c, const sloop_clip_note_t *notes);
bool sloop_patterns_rename(uint8_t kind, const char *from, const char *to);
bool sloop_patterns_delete(uint8_t kind, const char *name);
void sloop_patterns_seed(void);          /* 首次运行的内置曲（只播一次） */
```

```c
/* components/sloop_sample/include/sloop_sample.h —— 采样源模型 + 导入 job（审核补正 2026-12-08）
 * 放新组件而不是 firmware/main：它带 PSRAM 缓冲与解码/重采样，需要 host 测试；main 只做
 * console/state 布线（与 sloop_media/sloop_fs/sloop_rec/sloop_patterns 同一分层）。 */
typedef struct {
    char name[41];                  /* 显示名：来源文件名（含扩展名）或 "REC"；槽头的 8B 名字另由页名框给 */
    uint8_t root, lo, hi, loop;     /* 根音 24..95 / 键域 / loop 模式 0 单发 1 循环 2 按住循环松开放尾 */
    uint32_t frames;                /* 已解码 PCM 帧数（22 050 Hz 单声道） */
} sample_src_info_t;

/* 解码/重采样到 22 050 Hz 单声道 + 峰值归一 30 000；成功即成为列表末尾的一行（Files 模式 = 一个 zone） */
bool sample_src_add_path(const char *path, uint8_t root, uint8_t lo, uint8_t hi, uint8_t loop);
/* Record 桥（Task 30）：把 ≤10 s 的 UAC 采集 PCM 直接加为一行；pcm 在 22 050 Hz 单声道 */
bool sample_src_add_pcm(const int16_t *pcm, size_t frames, const char name[8], uint8_t root);
bool sample_src_set(size_t i, uint8_t root, uint8_t lo, uint8_t hi, uint8_t loop);
void sample_src_remove(size_t i);
void sample_src_clear(void);
size_t sample_src_count(void);
bool sample_src_info(size_t i, sample_src_info_t *out);
/* CHOP 模式：源 = 单行（add_path 的第一行），本调用只登记标记；列表行数仍为 1 */
void sample_src_chop_set(const uint32_t *marks, size_t n, uint8_t loop);
/* 用当前源组装槽字节：slot_kind 0 = FILES（每源一 zone，根音排序取中点得键域）/ 1 = CHOP（每标记一 zone）；
 * data 缓冲由调用方按 MAX_DATA（81 408B）给，*len 回 ADPCM 字节数 */
bool sample_src_build(uint8_t slot_kind, uint8_t hdr[480], uint8_t *data, size_t *len);

/* 异步 job（同一时刻一个）：build → LOCAL 写槽 / COMPANION 上传；进度进 AppState */
bool sample_job_build_slot(uint8_t slot, uint8_t slot_kind);
void sample_job_status(sloop_sample_job_stat_t *out);
```

- **槽名**：头的 8B 名字来自页面的名字框（`Send` 时随 `CMD_SAMPLE_IMPORT` 带给 job）；名字为空时取首行文件名的前 8 个白名单字符（对齐上游 `stem.take(8)`）。显示名（41B）只用于列表行，不参与槽格式。

- **缓冲预算**：≤16 源（与 `SMP` 的 zone 上限同口径）；总 PCM 帧数上限 = `MAX_DATA × 2 = 162 816` 帧（`81 408B` ADPCM 4-bit 对应的 PCM，≈7.39 s @22 050 Hz）。22 050 Hz 单声道 int16 ⇒ PCM 缓冲 ≈324 KB + 每源元数据，全部 PSRAM；`media_novelty_t` / `media_chop_t` 的临时缓冲同源。
- **`slot_kind` 与键域**：Files 模式 `lo/hi` 由页面显式给（`Add` 时按根音排序取中点，删除/重排后重算，等价 `Smp.keySplit`）；Chop 模式 `key0 + j` 一键一个、`lo/hi` 由 `media_chop_pick` 决定，不再单独编辑。
- **文件来源目录**：5E 只扫 **`/sdcard/WAV/`（优先）与 `/storage/in/`（测试）** 两个固定目录，`Open` = 列出两目录里的 `.wav`，**不做子目录导航**；无 SD 时只列 `/storage/in`（§8 第 20 行）。

```c
/* sloop_state：媒体面投影（provider 模式，同 state_set_link_provider） */
void state_set_media_provider(void (*fn)(app_media_t *out, void *arg), void *arg);
/* app_media_t = { sample_job, rec, patterns_rev } —— 页面只读这一份 */
```

```c
/* 文本输入模态（sloop_ui 内部；页面用） */
bool sloop_ui_text_open(const char *title, const char *initial, uint8_t max_len, uint8_t charset);
bool sloop_ui_text_active(void);
bool sloop_ui_text_poll(char *out, size_t cap);   /* true = 刚确认（页面在 update 里接走） */
```

### 3.3 采样导入的数据流

```
SD/Storage WAV ──sloop_fs.read──► sloop_sample 的 sample_source（PSRAM 缓冲）
   → media_wav_decode_mono → media_resample_to(22050) → media_normalize(30000) → 一行源
   → FILES: 每源一个 zone（根音排序取中点得键域）/ CHOP: sample_src_chop_set(marks) → 每标记一个 zone
   → sample_src_build → media_slot_build（ADPCM + 480B 头 + CRC32）
   → LOCAL:     sloop_store_sample_begin → hdr_append(480B) → write(data) → end（codec 静音；走带中拒绝）
   → COMPANION: 只取 hdr/data，**不写本地槽**；editor_proto SMP_BEGIN/WRITE(off,256B pack7)/END(480B pack7)
                → fm1_state 会话（失败只报错，本地 USR 槽字节不变）
   → AppState.sample_job（pct/state/msg）→ 页面进度条
```

- `sloop_store_sample_begin()` 之后必须先 `sloop_store_sample_hdr_append(p, 480)`（`sloop_core/src/sound_tab5.c:583-620`；头可分块），再 `sloop_store_sample_write()`，最后 `sloop_store_sample_end()`（提交点）。顺序颠倒会在 END 时回 `ESP_ERR_INVALID_SIZE`。
- COMPANION 路径与 LOCAL 共用同一份 `sample_src_build`/`media_slot_build` 输出（逐字节同源），但绝不调用 `sloop_store_sample_*`（§8 第 5 行）；本地 USR 槽只在 LOCAL 导入时改变。

### 3.4 Recorder 的数据流

```
FM-1 UAC1 EP（设备率 44.1/48k, 16-bit 立体声）
   └─ usb_host_uac RX 事件 → sloop_rec 采集任务 → PSRAM 环（≈1.5 s @48k 立体声）
        ├─ 监听听：44.1k 消费者（分数步长 SRC + 填充度微调 ±0.03%）→ 追加到音频块（引擎已静音）
        ├─ 录音：设备率消费者 → sloop_dyn_process → WAV 写盘任务（SD，1 MB 缓冲）
        └─ 分析：15 Hz 降采样 → 频谱/波形/声像/电平 → app_media_t.rec → 页面
```

## 4. 子阶段划分（5E-1 … 5E-7）

划分理由：先做**共享地基与最大未知数**（协议参数上限、UAC1 通路、文件系统、纯媒体算法、文本输入），再逐页交付；每页自带「LOCAL + COMPANION + 场景脚本」三件套，可独立收口；Recorder 放最后但把 UAC1 首验提到 5E-1（风险前置）。比对齐规格建议的 6 段多一段：地基与收口各单独成段，避免把 34 个任务塞进 6 个不可独立验证的块。

| 子阶段 | 体量 | 内容 | 入口条件 | 出口判据（独立可收口） |
|---|---|---|---|---|
| **5E-1 地基 + UAC1 首验** | M | AGENTS 腾字节；DI-59 关闭（`EDP_ARGS_MAX`）；`sloop_fs`；`sloop_media` 的 WAV/ADPCM/resample；文本输入模态；UAC1 首验（组件引入 + `FM1 UAC` 只读命令 + 实测记录） | 5D 收口（`dev` = `3c487d8`） | host：`media-test` 的 WAV/ADPCM 与 `tools/sampleio.py` 逐字节一致、`editor-proto-test` 覆盖 416/549/600 边界；设备：`FS STAT` 报 storage/SD、`FM1 UAC INFO` 报出 FM-1 的 alt 参数与实测率、`internal_min` 仍 ≥61 440、xrun 增量 0；构建 0 警告 |
| **5E-2 Samples 页** | L | Chop 纯函数；采样导入 job（LOCAL）；COMPANION `SMP_*` 上传；`page_sample` 重做（独立页，从参数页框架摘出）；`synth.sh` ① 重写 | 5E-1 | 设备 LOCAL：WAV→槽→出声→擦除；Chop 命中/网格/等分三路与标记手势；`SMP INFO` 逐字段；COMPANION：上传后 `FM1` 槽与本地编码逐字节同源；`synth.sh` exit 0 |
| **5E-3 Drum synth 页** | L | COMPANION `DSYN_GET/PUT`；`page_dsyn` 重做（kit/16 lane/四卡/Store 横幅/命名）；`synth.sh` ② 扩展 | 5E-2（文本输入与文件态就绪） | 两模式：22B 逐 lane 往返、kit 名、CRUSH、Store、掉落 `DIRTY` 横幅；页面 est / 池；`synth.sh` exit 0 |
| **5E-4 FM6 页** | L | COMPANION `FM6_*`；`page_fm6p` 重做（库条 + 算法图 + 6 卡密排 + LFO/PEG + Live/Store）；算法布局表移植 | 5E-3 | 两模式：155B patch 往返、银行槽 load/store/erase、ALG 清宏、Live 防抖下发、Store 模式 dirty；32 算法图布局 host 断言；`synth.sh` exit 0 |
| **5E-5 MIDI patterns** | M | `sloop_media` SMF + `sloop_patterns` 库 + 卷帘↔clip 纯模型；`page_patterns`；新组/页注册；`patterns.sh` | 5E-1（文本输入），可与 5E-3/4 并行 | 库往返（存/取/改名/删/种子幂等）；载入到轨 = 整轨替换 + LEN 平铺 + 鼓力度档；两模式；矩阵/soak/nav 镜像；`patterns.sh` exit 0 |
| **5E-6 Recorder** | XL | `sloop_media` 压限/频谱/WAV 写；`sloop_rec`（UAC1 客户端 + 环 + 监听混音）；WAV 写 SD；`page_recorder`；`recorder.sh`；Samples 页的 Record 接通 | 5E-1（UAC 首验通过）；5E-2（采样槽路径） | 设备：监听出声（引擎静音）、60 s take 有效、xrun 增量 0（SD 路径）、压限器/分析器/伪录音自检；`recorder.sh` exit 0（无 SD/无 FM-1 时按条件 SKIP + 操作员项） |
| **5E-7 阶段收口** | M | 全量 16 场景 + 矩阵 + 182/182 ×2 + 30 min soak + 证据晋升 + 文档 + 终审 + 合回 `dev` | 5E-2…5E-6 | AGENTS §5.5 门禁全绿；`closeout-phase5e.md`；合回 `dev` 后的构建/烧录/关键场景复验 |

## 5. 页面与导航影响

### 5.1 页 id / 组 / est（新值）

| 页 | id | 组 | 组内序 | est（计划上限） | 说明 |
|---|---|---|---|---|---|
| SAMPLES（重做） | 8（`APP_PAGE_SAMPLE` 不变） | SYNTH | 1 | **8 192**（原 6 144） | 从 `page_layout.c` 摘出，独立 `page_sample.c`；槽卡 + 波形画布（PSRAM 位图）+ Chop 面板 + 引擎 6 槽卡 + 文件列表 = 自绘为主 |
| DRUM SYNTH（重做） | 12（`APP_PAGE_DSYN`） | SYNTH | 2 | **8 704**（原 7 168） | kit 行 + 16 lane 单对象垫条 + 四张自绘参数卡（24 旋钮 + 2 个 kit 级伪旋钮画在卡内）+ 动作卡 |
| FM6（重做） | 13（`APP_PAGE_FM6P`） | SYNTH | 3 | **10 240**（原 7 168） | 库条 + 算法图（1 对象）+ 6 张算子卡（各 1 对象、21 旋钮画在卡内）+ LFO/PEG 卡 |
| MIDI PATTERNS（新） | **22**（`APP_PAGE_PATTERNS`） | SEQ | 3 | **4 096** | 列表容器 + 单对象自绘行（缩略图/名字/按钮）+ 改名模态（模态单独计量，≤2 048B） |
| RECORDER（新） | **23**（`APP_PAGE_RECORDER`） | **REC（新组，第 9）** | 1 | **8 192** | 设置行 + 压限器/限幅器/波形三张自绘卡（10 旋钮画在卡内）+ 4 个分析器对象 |

- `APP_STATE_PAGES` 22 → **24**；`_Static_assert(APP_PAGE_RECORDER + 1 == APP_STATE_PAGES)`。
- `SLOOP_UI_GROUPS` 8 → **9**；`UI_GROUP_LIST` 追加 `X(REC, APP_PAGE_RECORDER)`（**组序追加在末尾**，前 8 组的下标不变，`nav.sh` 的组签探针不动），SEQ 追加 `APP_PAGE_PATTERNS`。
- **扁平序（`TAB`）**：MIXER→SOUND→TOOLS→SAMPLE→DSYN→FM6P→SEQ→LIVE→**PATTERNS**→SONG→PROJECTS→PRESETS→SYSTEM→DEVICE→**RECORDER**→MIXER（15 页）。落位分两步：5E-5 先加 PATTERNS（**14 页 / 8 组，Σest 91 648**），5E-6 再加 RECORDER 与第 9 组（**15 页 / 9 组，Σest 99 840**）。
- **组签/子签几何**：`UI_GROUP_W=104`、gap 8、x0 16、右侧保留 216 ⇒ 9 组占 `16+9·112−8 = 1 016 ≤ 1 064` ✓（`ui_nav.h` 的静态断言原样通过）；子签每行仍 5 槽，SEQ 3 张、SYNTH 3 张 ✓。
- **console 页名**：`patterns`、`recorder`（`UI patterns` / `UI recorder`）；`UI TAB SEQ` 落在 SEQUENCER、`UI SUB 2` = PATTERNS；`UI TAB REC` 落在 RECORDER；`UI SUB 0` 越界（单页组）。
- **TAP 种类**：`SLOOP_TAP_PATTERNS = 54`、`SLOOP_TAP_RECORDER = 55`、`SLOOP_TAP_SAMPLE_UI = 56`（新 SAMPLE 页除槽选择/擦除外的控件；只增不重排，`_Static_assert` 追加）。旧的 `SLOOP_TAP_SAMPLE_SLOT/ACTION` 语义保留给槽选择与 ERASE。
- **截屏矩阵**：+4 条目（`patterns default`、`patterns drums`、`recorder connected`、`recorder no-link`，后两条按链路条件 SKIP）⇒ **31 条目**；`screenshot_matrix.py` 的 `PAGES`/`MATRIX`/`len==27` 断言同步。
- **注入镜像**：`inject.py` 的 `UI_GROUP_NAMES`（9 组）、`NAV_ORDER`（15 页）、`NAV_GROUP_PAGES`、`NAV_SUM_EST`；`soak.py` 的 `PAGES`/`GROUP_PAGES`/`NAV_ORDER`/`POOL_RT_REP`；`knob_test.c` 的页数/组/est 断言。

### 5.2 新 est 的全有序对余量（必须成立）

组 Σest（新）：MIXER 10 240 / EDIT 8 704 / MIX 3 584 / **SYNTH 27 136**（8 192+8 704+10 240）/ **SEQ 6 656**（1 536+1 024+4 096）/ SONG 1 024 / FILE 20 992 / SYS 13 312 / **REC 8 192** ⇒ **15 页 Σest = 99 840**。

| 有序对（源组全建 → 目标页首建） | 对值（B） | 账面（base 11 624 + 对值 + 4 096） | 余量 | 保守 base 11 936 账面 / 余量 |
|---|---|---|---|---|
| **SYNTH → PRESETS（最坏）** | 27 136 + 12 800 = **39 936** | **55 656** | **7 464** | 55 968 / 7 152 |
| SYNTH → SYSTEM / MIXER | 27 136 + 10 240 = 37 376 | 53 096 | 10 024 | 53 408 / 9 712 |
| FILE → SYSTEM / MIXER | 20 992 + 10 240 = 31 232 | 46 952 | 16 168 | 47 264 / 15 856 |
| SYS → PRESETS | 13 312 + 12 800 = 26 112 | 41 832 | 21 288 | 42 144 / 20 976 |
| REC → PRESETS | 8 192 + 12 800 = 20 992 | 36 712 | 26 408 | 37 024 / 26 096 |
| SEQ → PRESETS | 6 656 + 12 800 = 19 456 | 35 176 | 27 944 | 35 488 / 27 632 |

稳态 = `base + max 组 Σest` = 11 624（或 ≈14 000）+ 27 136 ≤ 63 120 ✓（41 136 实测口径）。**est 只降不升**：任何页实测 delta > est ⇒ 先改对象设计（把旋钮收进卡片对象）再复测，不得抬 est。

### 5.3 ADR-005 / ADR-008 的修订点（本阶段唯一的导航变更）

1. `SLOOP_UI_GROUPS` 9、组表追加 `REC`（单页组）、SEQ 三成员；§5 的容量不变量按 §5.2 重算。
2. ADR-008 §3 的 est 表：SAMPLE / DSYN / FM6P 三行替换、新增 PATTERNS / RECORDER 两行；`PARAM_PAGE_COUNT` 2 → 1（SAMPLE 摘出）。
3. 5F 的新壳会把这两页提升为下拉菜单条目；本阶段只做「旧页签条下的新页」。

## 6. 音频通路与 Recorder（含 ADR-015 提案要点）

### 6.1 UAC1 客户端

- 组件：`espressif/usb_host_uac`（registry manifest `version: 1.5.1`，`idf >= 5.0`，targets 含 `esp32p4`，依赖 `usb ^1.0.0`（本仓库已锁 `espressif__usb`）与 `cmake_utilities 0.5.*`（已锁 0.5.3））。⚠️ 实际 pin 的版本由 5E-1 Task 3 的 `idf_component.yml` 与 `dependencies.lock` 决定并登记。
- 与 `usb_fm1` 共存：同一个 `usb_host_install()`，两个 client（`usb_fm1` 自写 MIDI client、UAC 驱动自带 client）。FM-1 的接口 1（MIDI）由 `usb_fm1` claim、接口 2（Audio Streaming alt=1）由 UAC 打开；接口 0（Audio Control）由 UAC 驱动读描述符、不 claim。
- 事件流：`UAC_HOST_DRIVER_EVENT_RX_CONNECTED`（FM-1 的音频输入 = 主机 RX）→ `uac_host_device_open` → `uac_host_get_device_alt_param(1..n)` 取**设备真实支持**的率/声道/位深 → `uac_host_device_start` → `UAC_HOST_DEVICE_EVENT_RX_DONE` 或阻塞 `uac_host_device_read` → 环。
- **采样率**：优先请求 44 100 Hz（与 I2S 同频、免 SRC）；设备只给 48 000 时按 48 000 采集，监听侧做 SRC。页面只显示设备率，不给用户选（与上游「用户选率」不同，理由见 §8）。
- **双时钟**：USB 设备时钟与 Tab5 I2S 时钟独立。监听消费者用分数读指针（step = 48000/44100 × 漂移修正），按环填充度做 ±0.03% 微调；文件消费者恒按设备率 1.0 读（不重采样，WAV 头写设备率）。环 ≥1.5 s，溢出/欠载各自计数（`over` / `under`），不当静默。
- **监听与录音可同时**：同一个采集环挂两个消费者——监听（44.1k 分数步长 SRC，写进音频块）与文件（设备率 1.0，写盘任务 + 1 MB 缓冲）。写盘任务独立于音频任务，落盘慢只影响自己的队列（`over` 计数），不阻塞监听；两个消费者各自记账，互不等待。
- **静音纪律**：联动模式下 `sloop_core_output_mute(true)` 已在切换时置位；监听混音在 `sloop_core_render()` **之后**把 UAC 帧加进同一块——引擎的输出是零，UAC 是唯一声源。切回 LOCAL 前先关监听，再解除静音（顺序写进 ADR-015）。

### 6.2 WAV 写盘

- 目的地：**只写 SD**（`/sdcard/REC/<prefix>_<yyyymmdd-hhmmss>.wav`，`+date` 默认 **开**，避免覆盖）。无 SD ⇒ `Rec` 禁用并显示 `NO SD CARD`。
  理由：内部 flash 的擦写会停 cache（ADR-009 §3/§4 的 xrun 纪律），录音恰恰要求持续写；把 `storage` 留给 pattern 库与小文件（§7）。
- 格式：WAV PCM 16-bit、立体声（可选单声道下混）、率 = 设备率；长度上限 4 GB（RIFF 32 位）；写盘任务 1 MB 缓冲 + `fwrite` 批量，停止时回填头并 `fclose`；异常拔卡 ⇒ 停止并保留已写部分（头回填，`REC ERR sd_lost`）。
- 吞吐：44.1k×2×2 = 176.4 KB/s；48k = 192 KB/s。SD 4-bit 随便够；此数字进文档作为「为什么必须 SD」。
- **诊断自检**：`REC SELFTEST <sec>` 用合成正弦走同一条压限+写盘路径（不依赖 UAC），用于无 FM-1/无 SD 条件验证文件有效性与吞吐。

### 6.3 压限器与分析器

- 压限器：`Dynamics.kt` 逐行移植（feed-forward 峰值 + 软拐点 + dB 域攻击/释放；限幅器 2 ms 前视 + 释放最小值 + 窗内平均；`GR` 输出）。处理点 = 采集环消费者 → 计量 → 写盘，**监听也听处理后的**。
- 频谱：`Spectrum.kt` 的 4096 点 Hann FFT、192 点对数轴、20 Hz–20 kHz、3 dB/oct 倾斜、−120 dB 底；在独立分析任务里 15 Hz 跑（音频任务不碰 FFT）。
- 波形：环形 min/max 桶（每桶 64 采样，≥2 s 历史），页面按 ZOOM 取窗；声像 = L/R 能量差；电平 = 峰值 + clip 灯 + GR。
- 全部缓冲 PSRAM（FFT 表 + 时域 4096×4B + 桶 ≈ 120 KB）。

### 6.4 任务与栈（预算）

| 任务 | 栈 | 落点 | 说明 |
|---|---|---|---|
| UAC 驱动后台任务 | 由驱动配置；目标 4 096 | 内部（驱动用 `xTaskCreate`）⚠️ | 若内部堆不够，改为 vendored 补丁 `xTaskCreateWithCaps(PSPIRAM)` 并登记 |
| 采集/环消费（监听+分析调度） | 4 096 | PSRAM | 只做拷贝/计数，无 DSP 热循环 |
| WAV 写盘 | 6 144 | PSRAM | `fwrite` + 头回填 |
| 分析（FFT） | 4 096 | PSRAM | 15 Hz，允许丢帧 |

新增内部常驻预算：UAC 驱动本体（client/描述符/端点）+ 4 KB 任务栈，目标 **< 6 KB**；门线 `internal_min ≥ 61 440`（ADR-013 §实测的 72.4 KB 起步余量约 11 KB）。

## 7. 持久化与协议

### 7.1 存储职责划分（ADR-016 提案要点）

| 资产 | 位置 | 理由 |
|---|---|---|
| 采样槽 USR1–4 | `sloopstore`（上游原始偏移）**不变** | 与 FM-1/编辑器互通；ADR-011 §4 |
| DSYN SYN1–4 | settings（PER3 88..1,551）**不变** | ADR-011 §3 |
| FM6 bank 27 槽 | `sloopstore` 的 FM6 对象**不变** | ADR-011 §6 |
| Pattern 库（SMF） | **`storage` FAT（新挂载）** `/storage/midi/{piano,drum}/*.mid` | 非 SLOOP 资产，分区文档定位一致；7.53 MiB 够数千个 pattern（单个 SMF 约 0.2–2 KB） |
| 录音 WAV | **SD** `/sdcard/REC/` | 持续写盘不能碰内部 flash（§6.2） |
| 采样导入源文件 | `/sdcard/WAV/`（优先）/ `/storage/in/`（测试） | 只读为主；固定两个目录、不做子目录导航（§8 第 20 行） |

- **FATFS 必须启用 LFN（审核补正 2026-12-08）**：pattern 名最长 40 字符、录音文件名含 `_yyyymmdd-hhmmss`，**8.3 放不下**；当前 `firmware/sdkconfig` 是 `CONFIG_FATFS_LFN_NONE=y`（`CONFIG_FATFS_VOLUME_COUNT=2`）。5E 在 `firmware/sdkconfig.defaults` 增加 **`CONFIG_FATFS_LFN_HEAP=y`** 与 **`CONFIG_FATFS_MAX_LFN=128`**。
  - 选 HEAP 不选 STACK：`main` 任务栈 4 096B、实测 hwm 仅 **612B**（`docs/dev/closeout-phase5b3.md`）；LFN 栈缓冲会在挂载/首次打开时压在本就紧的栈上。HEAP 模式只在打开文件时从内部堆取路径缓冲，用完即还。
  - ⚠️ **已有构建树须 `rm firmware/sdkconfig` 后重建**（`build.sh --clean` 不删它）——Kconfig 变更会被旧生成物掩盖（DI-2，与 5B-3 的 `CONFIG_ESP_MAIN_TASK_STACK_SIZE` 同类）。
  - 记账：LFN 的堆开销进 Task 2 的 Verify（`FS STAT` 前后 `internal_free` 差值 + `internal_min ≥ 61 440`），不留口头承诺。

- FATFS `storage` 用 `esp_vfs_fat_spiflash_mount_rw_wl`（首次 `format_if_mount_failed=true`），掉电语义 = FATFS 的常规语义。pattern 文件无应用层 CRC：完整性判据 = `smf_parse` 成功 + 结构不变量（长度 1..64、每步 ≤4 音、音高 ≤127）；半写/截断文件被**跳过**并在状态行显示 `n BAD FILES`，不阻塞其它文件、不改工作工程。文件大小：16 步钢琴 ≈150–250B、64 步鼓 ≈1–3KB（SMF format 0）。开机只按目录重建列表，RAM 里没有权威副本，所以「掉电恢复」= 重新挂载与重扫，无需额外修复步骤。
- 种子：首次挂载成功后写一次内置曲（`storage` 里放一个 `.seeded` 标记，或检查目录为空），删除后不重播（对齐 Sloop Go 的 `seeded` 偏好）。
- pattern 保存/改名/删除在**走带中拒绝**（复用 `STOP BEFORE SAVE` 纪律）；页面在 LOCAL/COMPANION 都一样（文件在 Tab5 本地，不是设备对象）。

### 7.2 协议（COMPANION）

| 命令 | 号 | 请求 → 回复要点 | Tab5 用法 |
|---|---|---|---|
| `SMP_BEGIN` | 11 | slot(0..3, 清头) | 采样上传开始；本地先编码 |
| `SMP_WRITE` | 12 | off ≥512、256 倍数递增、pack7 ≤256B | 分块写；4 KiB 边界设备自动擦 |
| `SMP_END` | 13 | 480B header（pack7 ⇒ **549 参数**） | 提交点（CRC 校验） |
| `SMP_ERASE` | 14 | slot | 页面 ERASE（设备不查播放态；Tab5 走带中拒绝——`editor-protocol.md` §7 注 4） |
| `SMP_INFO` | 15 | → 槽信息 | 页面槽卡的设备真值（只读） |
| `FM6_GET/PUT` | 68/69 | target(0 轨/1 银行/2 工厂), index, 128B | 库条/算子卡读写 |
| `FM6_LIST/ERASE` | 70/71 | 银行列表 / 擦除 | 槽下拉 |
| `DSYN_GET` | 73 | which(工厂 0..31 / 64+k) → name + crush + src + 16×22B（**≈416 参数**） | kit 载入 |
| `DSYN_PUT` | 74 | k, part（0..15 lane / 16 head / 17 factory） | 旋钮下发（lane 级脏集） |

- 槽号范围 = **0..3**（4 槽）。上游协议文档 `EDITOR_PROTOCOL.md:65` 仍写 `slot 0..2`，是 USR4 之前的陈旧值（`eng_sample.c:43` `SMP_USER_SLOTS=4`）；以代码为准，Task 9 订正 `docs/research/editor-protocol.md` §6（§2.5 已记）。
- `EDP_ARGS_MAX` 384 → **600**（DI-59）：回复槽与解析暂存是 PSRAM 静态；`fm1_session` 的三处栈上 `edp_frame_t` 各 +216B，必须复核 console/main 栈（DI-74 后 main 栈 4 096）与 `midi_stream` 的 1 024B 帧上限；`editor-proto-test` 补 416 / 549 / 600 与「恰好超限」用例。
- 下发节奏（对齐 Sloop Go）：DSYN 拖动中 80 ms 防抖、按 lane 合并、松手立刻 flush；FM6 Live 模式最后一次编辑后 150 ms 下发整 patch，Store 模式只在 `Send` 时下发；SMP 上传串行 256B/请求，超时 1.5 s、失败即 `abort`（无 abort 命令则停止会话并报错）。
- 一次至多一个 outstanding 写（`fm1_state` 的忙碌位），页面显示 `SENDING…`；播放中设备回 rc 3 ⇒ 页面 `STOP FIRST` 且保留编辑缓冲。

### 7.3 文本输入（DI-37）

- 共享模态：标题 + 输入框（8/10/40 字符上限）+ 退格/确认/取消；字符集 = 大写 `A–Z`、`0–9`、`space`、`-`、`_`、`.`、`#`、`+`、`(`、`)`、`&`（pattern 名字允许更多，采样/DSYN 8 字符、FM6 10 字符）。
- 键路由：模态打开时**先于**演奏/层键吞掉 `A–Z / 0–9 / space / del / backspace / enter / esc`；`tab` 仍可切页（切页即关闭模态）；`KEY` 注入照常走同一入口。
- 写路径（各页自己的 Task 落地）：采样名 → 重算 header CRC 并走 `sloop_store_sample_*` 提交路径（或 COMPANION 的 `SMP_END`）；DSYN kit 名 → `CMD_DSYN_SET` 的 name 段（置 `dsu_dirty`）；FM6 名 → `CMD_FM6_SET` 的名字字段（保留哨兵语义）。console 诊断：`TEXT OPEN <title> <initial> <max>` / `TEXT TYPE <text>` / `TEXT OK|CANCEL` / `TEXT STAT`。

## 8. 裁决表（auto 模式；每行 = 裁决 / 理由 / 若错代价）

| # | 裁决 | 理由 | 若错代价 |
|---|---|---|---|
| 1 | PATTERNS 落 **SEQ 组第 3 子签**；RECORDER 落**新组 REC（第 9 组，组序追加末尾）** | pattern 的用途是「载入某轨 → 去卷帘编辑」，放音乐制作组；录音是独立工作面；追加组序不动前 8 组的探针 | 导航语义略「工具箱化」；5F 换壳后两者都会成为菜单项，代价一次性 |
| 2 | 组数 8→9，`UI_GROUP_W` 不变 | 9 组占 1 016 ≤ 1 064；改宽度会牵动 nav.sh 的 60+ 像素探针 | 若 9 组视觉偏挤，5F 换壳解决 |
| 3 | 三张声音设计页用**自绘卡内旋钮**（每卡 1 个 LVGL 对象、卡内命中矩形），而不是一旋钮一对象 | 24–27 旋钮/页 × 3 页 × ~300B 会顶穿 SYNTH 有序对；自绘是 SOUND/LIVE/SEQ 的既定做法 | 拖动实现要逐槽做（已有 `UI SOUND KNOB` 先例），卡片内滚动受限 |
| 4 | FM6 六卡**同屏**（每卡 21 旋钮画在卡内）+ 点算法图/OP chip 选卡，不做「一次只显示一张卡」 | 用户明确要「6 张算子卡（密排旋钮）」；自绘后 est 可容 | 若实测 delta > est，先减少每卡可见旋钮（退化为「卡 + 字段页 chip」） |
| 5 | 采样导入 **LOCAL 走 sloop_store、COMPANION 走 SMP_\***；COMPANION 只调 `sample_src_build`/`media_slot_build` 取 hdr/data，**绝不调用 `sloop_store_sample_*`**；两端共用同一份本地编码（C 侧与 `sampleio.py` 逐字节同源） | 最大程度移植；同一编码器两处复用可避免「设备上听到的与脚本上传的不同」；上传失败不得把本地 USR 槽写成半成品 | 多一套 SMP 会话（已在 5E-2 预算内）；本地槽字节有回归用例守护 |
| 6 | Chop 的**算法权威 = `Smp.kt`**（`web/editor.html` 未 vendored ⚠️），常量逐个照抄 | 仓库内唯一可核对的实现；常量写进 host 测试 | 若上游 HTML 有差异，靠 fixture 对比发现（可修正常量） |
| 7 | 采样页的 Record 入口**复用 Recorder 的 UAC 环**（5E-6 接通），不接 ES7210 麦克风 | 5E 的目标是 FM-1 的声音；麦克风采集是另一条 I2S 通路（DI-34 的 (b)），成本高 | 少一个「对手机说话」的玩法；用户可用 SD 导 WAV |
| 8 | pattern 库放 **`storage` FAT**，不放 sloopstore、不放 SD | sloopstore 已完整映射上游无空余；SD 可拔（pattern 是工程资产）；FAT 分区文档就定位给非 SLOOP 资产 | 内部 flash 写 pattern 时有 ~50 ms 级停 cache（仅用户动作、走带中拒绝） |
| 9 | 录音**只写 SD**，无 SD 时 Rec 禁用 | 内部 flash 擦写会停 cache，与持续写盘冲突；ADR-009 的 xrun 纪律 | 开发机若无卡，文件门禁降级为 `REC SELFTEST` + 操作员项（不伪造通过） |
| 10 | WAV 率 = **设备率**（不重采样文件）、监听侧 SRC 到 44.1k；页面不给用户选率 | 文件保真 + 输出时钟固定；上游的率选择是「手机能重采样」的产物 | 与上游 UI 差一个下拉（文档记录） |
| 11 | 只做 WAV，不做 FLAC | roadmap 标注「可选」；FLAC 编码器 + CPU 预算是独立子项目 | 文件大 ~2×（44.1k 立体声 16-bit ≈ 10.6 MB/min） |
| 12 | DSYN/FM6 的**文件导入导出不做**（只保留 DSU/bank 持久化） | 手机文件系统的替代物是 FATFS，但命名/格式（JSON/SysEx）会引入第二套交换格式；用户的主路径是「调音色 → Store」 | 少一个「备份到卡」的口子；可作 5E 之后的 DI |
| 13 | MIDI patterns 不做「长按拖入卷帘」 | 跨页拖动在 LVGL 里要自建拖影与落点协议；「LOAD 到目标轨」已覆盖需求 | 交互比上游多一次点击 |
| 14 | DSYN/FM6 的掉电语义**保持上游**（显式 Store），但页面给常驻横幅/Live-Store 芯片 → **关闭 DI-36/DI-38** | 两条 DI 的「解决方向 (a)」正是「保持显式保存 + 更醒目」；5E 重做页面正好落地 | 用户仍可能忘按 Store（但看得见） |
| 15 | SAMPLE 从参数页框架**摘成独立页**，6 个引擎槽搬进新页的引擎卡 | 波形/Chop/文件列表无法塞进 8 槽 chip 框架；保留 6 槽保证功能不回退 | `PARAM_PAGE_COUNT` 2→1，`page_params.c` 少一页分支（需同步 host 断言） |
| 16 | COMPANION 的「联动下 Tab5 出声」只做**监听**（UAC→ES8388），不做「本地引擎与 FM-1 混合」 | 双声源混合没有产品意义，且会破坏「联动 = 一个执行端」的模型 | 若用户想边录边弹本地引擎，需另开混合路由（新需求） |
| 17 | 截图编号按**实际目检**（`10.png`=Live、`11.png`=Recorder），对齐规格 §2.2 的标注订正 | 目检证据优先 | 文档一处编号变化 |
| 18 | 不做「System 设置并入 Device / Settings 重排」 | 5F 换壳会一并做，5E 做会白改一次 | SYSTEM 页维持现状 |
| 19 | FM6 的 **128B packed ↔ 155B live patch 转换放 `sloop_core` 纯函数**（`sloop_core_fm6_patch_pack/unpack`），不在 `fm1_state` 复制一份 | 上游 `fm6_pack/fm6_unpack/fm6_sanitize` 已在 sloop_core 的编译单元（`engines.c → eng_fm6.c`），只是没暴露；两份实现必然漂移且 host 测不到内部副本 | 若上游改 packed 布局，这里只有一处要跟；若复制两份则漏一处就静默错位 |
| 20 | 采样文件来源 = **`/sdcard/WAV/`（优先）与 `/storage/in/`（测试）两个固定目录**，不做子目录导航；无 SD 时只列 `/storage/in` | 上游是手机文件选择器（任意目录）；Tab5 没有通用文件浏览器，5E 不做目录树（5F 壳之后再议） | 用户要把 WAV 放进固定目录（文档一行说明）；多一层目录就多一套列表/返回栈 |
| 21 | `sample_source` 与导入 job 放**新组件 `components/sloop_sample`**（不是 `firmware/main`）；main 只布线 console/state | 带 PSRAM 缓冲、解码/重采样与 slot 组装，需 host 测试；与 `sloop_media`/`sloop_fs`/`sloop_rec`/`sloop_patterns` 分层一致，main 保持平台胶水 | 多一个组件目录；换来 host 可测与依赖方向清晰（sample → media/fs/store，rec 不反向依赖） |

## 9. 验证策略

| 层 | 内容 | 判据（命令 + 期望） |
|---|---|---|
| host 纯函数 | `media-test.sh`（新）：WAV 解析（8/16/24/32/float、多声道）、resample、IMA 编码（与 `third_party/sloop-fm1/tools/sampleio.py` 的 `user_slot` 输出**逐字节**一致）、slot 头/CRC、Chop（novelty/hits/snap/grid/equal/fit）、SMF 往返、压限器（对 `DynamicsTest.kt` 的期望值）、频谱（正弦幅度） | `scripts/media-test.sh` 退出码 0；fixture 由 `scripts/gen_*_fixtures.py` 或新增 `gen_media_fixtures.py` 产出并对齐 |
| host 组件 | `editor-proto-test.sh`（SMP/DSYN/FM6 帧与 416/549/600 边界）、`synth-test.sh`（FM6 128B packed ↔ 155B patch 四组转换）、`fm1-state-test.sh`（脏集/防抖/忙碌/失败 abort）、`state-test.sh`（新命令/投影）、`knob-test.sh`（15 页/9 组/Σest/new ids）、`seq-notes-test.sh`（clip↔step 模型） | 各自退出码 0 |
| 设备 LOCAL | `synth.sh`（Samples/DSYN/FM6 三页 + 两模式）、`patterns.sh`（新）、`recorder.sh`（新） | 各 `exit 0`，末行 `[PASS] …`，断言不放宽 |
| 设备 COMPANION | 同一批场景接 FM-1：写前捕获、写后逐项核对、收尾还原 | 同上，rc 0；写前捕获文件落 `build/verify/` |
| 视觉 | 截屏矩阵 31 条目 + 新增页的锚点（槽卡/波形/16 lane/算子卡/列表行/分析器） | `screenshot_matrix.py` rc 0；PNG 晋升后**人眼目检**仍为外部门禁 |
| 稳定性 | `soak.py --duration 1800 --interval 60 --save-window 900`（含访问两页；录音段可选 `--section-capture` 外） | rc 0、xrun 0、`internal_min ≥ 61 440`、池往返 ≤128B（按 DI-71/72 口径记录） |
| 设备自检 | `device-selftest.py` 182/182 ×2、`selftest-heap.py` PASS、`desc-check.py` PASS | 同 AGENTS §5.5 |
| 无人值守纪律 | 不物理拔插、不按 FM-1 面板、不做 section LOAD/STORE；FM-1 写前捕获、收尾逐项还原 | 脚本 `finally` + 还原核对行 |

## 10. 开放问题与操作员项（不阻塞规划）

1. ⚠️ **SD 卡是否插在开发机上**：由 5E-1 Task 3 的 `FS STAT` 读 CID/容量确认；无卡 ⇒ Recorder 的文件门禁用 `REC SELFTEST` + 操作员项，**不冒充通过**。
2. ⚠️ **FM-1 的 UAC alt 参数**（44.1 与 48 是否都列出、位深/声道、`bcdDevice`）：由 5E-1 Task 3 的 `FM1 UAC INFO` 实测记录；决定 SRC 是否常开。
3. ⚠️ **UAC 驱动后台任务的栈落点**（内部堆 vs 需要 vendored 补丁）：5E-1 Task 3 实测 `internal_free` 差值与 `internal_min`。
4. ⚠️ **`EDP_ARGS_MAX=600` 后的栈余量**：5E-1 Task 2 量 console/main 任务栈高水位，必要时把 `edp_frame_t` 回复槽改为 PSRAM 堆分配。
5. ⚠️ **FM-1 的 `SMP_END` 对 549 参数帧的接受度**：上游 `ed_out[600]` 足够（`third_party/sloop-fm1/firmware/src/editor.c:39`），但真机未走过；5E-2 Task 3 的上传用例是首次实测。
6. ⚠️ **DSYN/FM6 读写在 FM-1 播放中的拒绝码**（rc 3）：5E-3/5E-4 的设备用例覆盖，无人值守下用「停止态」主路径 + 一条播放中拒绝断言。
7. **操作员项**：人眼目检新页与上游 4/5/6/8/11.png 的版式对照；真机手指拖动波形标记/旋钮；FM-1 面板上确认「Recorder 录到的是主输出（含 FX）」；SD 卡实插录音。

## 11. 信息来源

- `third_party/sloop-fm1-go` @ `ed941b5`：`ui/{SamplesScreen,SamplesEditor,DrumSynthScreen,Fm6Screen,Fm6Editor,Fm6Diagram,MidiBrowserScreen,ClipUi,RecorderScreen,RecorderEditor}.kt`、`proto/{Smp,Dsyn,Fm6}.kt`、`audio/{UsbRecorder,Wav,WaveStore,Dynamics,Spectrum}.kt`、`store/{PatternStore,DefaultClips}.kt`、`device/DeviceController.kt`（`applyClip`）、`screenshots/{4,5,6,8,9,10,11}.png`（本会话已目检）。
- `third_party/sloop-fm1`：`web/EDITOR_PROTOCOL.md`（v1 SMP 11–15、v9 FM6 68–71、DSYN 73/74）、`tools/sampleio.py`（slot/ADPCM oracle）、`firmware/src/editor.c:39`（`ed_out[600]`）、`firmware/src/eng_fm6.c:82-146`（`fm6_sanitize/unpack/pack`）、`firmware/src/eng_sample.c:43`（`SMP_USER_SLOTS=4`）。
- 本仓库：`docs/research/{editor-protocol,sloop-fm1-go,m-wave-fm1-hardware}.md`、`docs/tab5-hardware.md` §3.2/§3.8、
  `docs/design/{002-port-roadmap §7,005-ui-architecture §5,007-audio-lifecycle,008-param-pages §3,009-storage-backend,011-sound-design,013-usb-midi-host,014-dual-mode-scheduling}.md`、
  `docs/deferred-issues.md`（DI-34/36/37/38/39/59/63/71/72/75/78/91/94/96/101/104/107/108/110/111）、
  `firmware/components/{sloop_ui,sloop_state,sloop_core,sloop_hal_tab5,usb_fm1,editor_proto,fm1_state,fm1_sync}`、
  `firmware/partitions.csv`、`firmware/main/{main.c,console.c}`、`scripts/{knob-test.sh,inject/inject.py,soak.py,screenshot_matrix.py}`、
  `docs/dev/reference/{verification-gates,console-and-injection,scripts,firmware-map}.md`、`docs/superpowers/specs/2026-11-26-phase5-sloop-go-alignment-design.md`。
- 外部（只读核对）：`espressif/esp-usb` 的 `host/class/uac/usb_host_uac`（`README.md` 与 `idf_component.yml`：UAC 1.0、`idf >= 5.0`、targets 含 `esp32p4`）⚠️ 版本以 Task 3 的引脚为准。
