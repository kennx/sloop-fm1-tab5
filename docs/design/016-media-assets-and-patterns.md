# ADR-016: 媒体资产归属与 Pattern 库 — `storage` FAT（pattern）与 SD（录音/导入）

> 状态：**已接受**（2026-12-08 骨架；2026-12-09 Task 2/22 定稿）｜ 日期：2026-12-08（定稿 2026-12-09）
> 关联：5E 规格 `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md`
> §2.4（MIDI patterns 上游事实）、§3.2（`sloop_fs`/`sloop_patterns`/`sloop_smf` 签名草案）、
> §7.1（存储职责划分）、§8 第 8/9/20 行、§10 第 1 项；
> 5E 计划 `docs/superpowers/plans/2026-12-08-5e-sound-design-patterns-recorder.md` Task 0/2/22；
> 路线图 `docs/design/002-port-roadmap.md` §7（5E 行）；
> ADR-009（存储后端：分区、擦写与 xrun 纪律）、ADR-011 §4/§6（采样槽与 FM6 bank 归属）、
> ADR-015（录音只写 SD 的音频侧理由）；
> `docs/deferred-issues.md` DI-113（板载麦克风；WAV/SD 导入已由 5E-2 落地）、DI-37（文本输入）、DI-59（协议参数上限）；
> 分区表 `firmware/partitions.csv`、上游事实 `third_party/sloop-fm1-go/.../store/{PatternStore,DefaultClips}.kt`

## 背景

5E 新增两类**非 SLOOP**资产：MIDI pattern 库（用户可命名、可改名、可删除）与录音 WAV，另有
采样导入的只读源文件。既有存储已各有归属，必须先回答「谁放哪里」，否则会挤占上游数据区或把
持续写盘引到内部 flash 上。

与决策相关的事实（2026-12-08 核对）：

- **`sloopstore` 无空余**：它完整映射上游 flash 数据区 `[0x97000, 0xFF000)`；采样槽 USR1–4、
  DSYN SYN1–4（settings PER3）、FM6 bank 27 槽都已按 ADR-011 落位，**不得移动/缩放**。
- **`storage` = FAT 分区** `0x878000`、`0x788000`（7 897 088 B ≈ 7.53 MiB），分区表注释写明
  「留给非 SLOOP 资产」，**当前未挂载**（全仓库无 `esp_vfs_fat*` 调用）。
- **SD**：BSP 提供 `bsp_sdcard_mount()`（4-bit SDMMC，D0..D3 = G39..G42、CLK G43、CMD G44），
  可拔、容量不定；适合持续写盘与小文件读取。
- **8.3 文件名放不下**：pattern 名最长 40 字符、录音文件名含 `_yyyymmdd-hhmmss`；当前
  `firmware/sdkconfig` 是 `CONFIG_FATFS_LFN_NONE=y`、`CONFIG_FATFS_VOLUME_COUNT=2`。
- **`main` 任务栈 4 096B、实测 hwm 仅 612B**（5B-3 收口报告）：LFN 的栈缓冲会压在很紧的栈上。
- **Pattern 是纯 App 侧库**（上游 `PatternStore.kt`）：文件在 `files/midi/{piano|drum}/<name>.mid`，
  标准 MIDI 文件（format 0、480 PPQ、16 分 = 120 tick；鼓走通道 10，lane→GM 音高表
  `36,35,38,39,42,46,44,37,40,43,48,49,51,70,63,56`）；首次运行有内置种子曲，可改名/删除，
  不会被重新播种。
- **`Load` 的语义是「应用成某轨图案」**，不是「把 MIDI 导入 FM-1」：先把轨 LEN 撑到 clip 长度
  （`P_E0` 区域参 29），再按 `base += clip.length` 平铺到 LEN，钢琴**整轨替换**音符；鼓逐 lane
  位与力度档（`lvlVel` 45/70/127/100）读改写，lvl 不变时保留 rat（规格 §2.4）。
- **内部 flash 擦写停 cache**：录音要求持续写，不能走 `storage`/`sloopstore`（ADR-009 §3/§4、
  ADR-015）。

## 选项

### pattern 库位置

| 选项 | 评估 |
|---|---|
| **P1. `storage` FAT `/storage/midi/{piano,drum}/*.mid`（采纳）** | 非 SLOOP 资产，与分区文档定位一致；可写、掉电语义是 FATFS 常规语义；7.53 MiB 够数千个 pattern（单个 SMF 约 0.2–2 KB）；不占 SD、不挤上游数据区 |
| P2. 放 `sloopstore` | 已完整映射上游、无空余；塞入会破坏采样槽/FM6 bank 的固定偏移 |
| P3. 放 SD | pattern 是工程资产，SD 可拔；拔卡即「库消失」，不符合「本机可用」 |
| P4. 放 NVS | 命名对象 + 文件列表语义不适合键值存储，容量与磨损都不合适 |

### LFN 模式

| 选项 | 评估 |
|---|---|
| **L1. `CONFIG_FATFS_LFN_HEAP=y` + `CONFIG_FATFS_MAX_LFN=128`（采纳）** | 只在打开文件时从内部堆取路径缓冲、用完即还；不占 `main` 的 4 096B 栈 |
| L2. `CONFIG_FATFS_LFN_STACK=y` | 缓冲落在调用者栈上；`main` 实测 hwm 仅 612B，挂载/首次打开有压栈风险 |
| L3. 维持 `LFN_NONE` + 8.3 命名 | 40 字符 pattern 名与时间戳录音名都放不下；改名/覆盖语义退化 |

### 种子

| 选项 | 评估 |
|---|---|
| **S1. 首次挂载成功后写一次内置曲；`.seeded` 标记或目录为空判定（采纳）** | 与 Sloop Go 的 `seeded` 偏好一致；用户删除后不重播；种子文件就是普通文件，可改名/删除 |
| S2. 每次开机都重新播种 | 用户删掉的曲子会回来，违背「可删除」语义 |
| S3. 不播种 | 首次运行是空库，用户看不到 pattern 的形态 |

### 坏文件

| 选项 | 评估 |
|---|---|
| **B1. `smf_parse` 失败或结构不变量不成立 ⇒ 只跳过该文件并计数（采纳）** | 不阻塞其它文件、不改工作工程、不让页面崩溃；FATFS 半写/断电是常规语义，无需应用层 CRC |
| B2. 整个目录加载失败 | 一个坏文件毁掉整个库；恢复成本高 |
| B3. 自动修复/重写坏文件 | 会覆盖用户可能想手工抢救的内容；没有权威副本可依 |

### 录音位置

| 选项 | 评估 |
|---|---|
| **R1. 只写 SD `/sdcard/REC/`（采纳）** | 持续写盘不能碰内部 flash（ADR-009/ADR-015）；无 SD 时 `Rec` 禁用并显示 `NO SD CARD` |
| R2. 写 `storage` | 擦写停 cache，与音频 DMA 冲突，必然 xrun |

## 决策

**P1 + L1 + S1 + B1 + R1**。职责划分（规格 §7.1 的 ADR 口径）：

| 资产 | 位置 | 理由 |
|---|---|---|
| 采样槽 USR1–4 | `sloopstore`（上游原始偏移）**不变** | 与 FM-1/编辑器互通（ADR-011 §4） |
| DSYN SYN1–4 | settings（PER3 88..1,551）**不变** | ADR-011 §3 |
| FM6 bank 27 槽 | `sloopstore` 的 FM6 对象**不变** | ADR-011 §6 |
| Pattern 库（SMF） | **`storage` FAT** `/storage/midi/{piano,drum}/*.mid` | 非 SLOOP 资产；7.53 MiB 够数千个 pattern |
| 录音 WAV | **SD** `/sdcard/REC/` | 持续写盘不能碰内部 flash（ADR-015） |
| 采样导入源文件 | `/sdcard/WAV/`（优先）/ `/storage/in/`（测试） | 只读为主；固定两目录、不做子目录导航（规格 §8 第 20 行） |

1. **挂载**：`storage` 用 `esp_vfs_fat_spiflash_mount_rw_wl`（首次 `format_if_mount_failed=true`）；
   SD 用 BSP `bsp_sdcard_mount()`。挂载失败必须可见（`FS STAT`/页面提示），不静默降级。
2. **LFN**：在 `firmware/sdkconfig.defaults` 增加 `CONFIG_FATFS_LFN_HEAP=y` 与
   `CONFIG_FATFS_MAX_LFN=128`。⚠️ **已有构建树须 `rm firmware/sdkconfig` 后重建**
   （`build.sh --clean` 不删它）；LFN 的堆开销进 Task 2 的 Verify（`FS STAT` 前后
   `internal_free` 差值 + `internal_min ≥ 61 440`），不留口头承诺。
3. **Pattern 对象与交换格式**：文件是标准 MIDI 文件（format 0、480 PPQ、16 分 = 120 tick），
   鼓走通道 10 与固定 GM 音高表；应用内对象为 `sloop_clip_t { kind /*0 piano / 1 drum*/, length,
   count }` + `sloop_clip_note_t { start, len, pitch, vel }`，经 `smf_parse` / `smf_write` 往返。
   **不引入第二套交换格式**（不做 JSON、不做「MIDI 导入 FM-1」）；`Load` 走既有 EditCmd 把
   clip 应用成目标轨图案（钢琴整轨替换并平铺到 LEN；鼓逐 lane 位与力度档，lvl 不变保留 rat）。
4. **兼容与不变量**：长度 1..64、每步 ≤4 音、音高 ≤127；解析失败即按 B1 处理。pattern 文件
   **无应用层 CRC**——完整性判据 = `smf_parse` 成功 + 上述结构不变量。
5. **坏文件策略**：半写/截断文件被**跳过**，状态行显示 `n BAD FILES`；不阻塞其它文件、不改
   工作工程、不崩溃。开机只按目录重建列表，RAM 里没有权威副本，所以「掉电恢复」= 重新挂载
   与重扫，无需额外修复步骤。
6. **种子语义**：首次挂载成功后写一次内置曲（`storage` 里放 `.seeded` 标记，或检查目录为空）；
   删除后不重播（对齐 Sloop Go 的 `seeded` 偏好）。种子文件与普通文件同权：可改名、可删除。
7. **写入纪律**：pattern 保存/改名/删除在**走带中拒绝**（复用 `STOP BEFORE SAVE` 纪律）；
   页面在 LOCAL/COMPANION 都一样（文件在 Tab5 本地，不是设备对象）。
8. **文本输入**：pattern/采样/音色命名复用 5E 的屏上文本模态（DI-37 在 5E 关闭），名字落
   文件名与对象字段，不改变上游数据布局。

### Task 2/22 定稿结果

| 项 | 结论 |
|---|---|
| 种子曲目清单与数量 | 取上游 `DefaultClips.kt` 的代表子集，**钢琴 4 + 鼓 4 = 8 首**（覆盖 16/32/64 步）：`Octave pulse` / `Funk bass` / `Minor groove` / `Pad progression`；`Four on the floor` / `Breakbeat` / `Trap roll` / `Jungle`。不搬全部 50 首（flash/代码体积无收益），语义仍是普通文件 |
| 种子标记与判定顺序 | `/storage/midi/.seeded`；有标记即返回。无标记时逐首「同名文件存在就跳过、不存在才写」，全部成功才写标记（任一失败不写，下次开机只补缺失，用户改名/删除不会重播） |
| pattern 文件名规则 | `sloop_pattern_name_clean()`：只保留 `A-Z 0-9 space - _ . # + ( ) &`（小写折大写），去首尾空格、连续空格折一、截到 **40 字符**；含 `/`、`\`、`..`、控制字符、非 ASCII 直接拒绝（不替换）；空名拒绝。文件名 = `<clean>.mid`，FAT 判重一律折大写 |
| 列表顺序与坏文件 | 扫 `midi/{piano,drum}` 的 `.mid`，按 mtime **降序**（同刻按名字忽略大小写升序）；`smf_parse` 失败或名字 >40 的文件跳过并计数（`sloop_patterns_bad_count()` → 状态行 `n BAD FILES`） |
| `CONFIG_FATFS_MAX_LFN=128` 的必要性复核 | 最长路径 `/storage/midi/piano/<40>.mid` = 64 字符（卷内 55），128 足够；8.3 放不下 |
| LFN HEAP 的实测堆开销 | 已在 5E-1 Task 2 门禁登记（`FS STAT` 前后 `internal_free` 差值 + `internal_min ≥ 61 440`） |
| `storage` 格式化/首次挂载失败可见性 | `FS STAT` 的 `ready=0` 与 `FS` 错误令牌 `FS ERR mount`；pattern 页在 storage 未就绪时显示空态/`NO STORAGE` |

### SMF 交换格式（`sloop_media/include/sloop_smf.h`）

- 写：format 0，480 PPQ，16 分 = 120 tick；音轨依次是 name meta（标题 US-ASCII）、
  tempo 500000、4/4 拍号、音符 on/off（同 tick off 先于 on）、End of Track（pattern 末 =
  `length × 120` tick）。鼓走通道 10、音符固定半拍长；lane → GM 音高
  `36,35,38,39,42,46,44,37,40,43,48,49,51,70,63,56`。
- 读：接受 format 0/1（多条 MTrk 合并）与任意正 PPQ（`step = max(1, ppq/4)`），鼓音符按
  最近的 GM 表项映射回 lane；同一 tick 的 note-on/off 配对与上游 `PatternStore.kt` 一致。
- 模型不变量：`length 1..64`；**钢琴每步前 4 音**（合成轨 4 个音符槽）、鼓每步同一 lane
  只留首个命中；超 64 步丢弃；`pitch ≤127`、`vel 1..127`、`len ≤ length-start`。
  截断属于「按规格处理」，不算坏文件；头/块/事件截断、PPQ=0、SMPTE division、
  notes 缓冲区不足一律 `false`（坏文件）。
- **无应用层 CRC**：完整性判据 = `smf_parse` 成功 + 上述不变量；写侧字节再由
  `smf_parse` 读回、同参数 `smf_write` 逐字节相同（host `media-test.sh` 守护）。

## 后果

- **正面**：上游数据区保持不变，pattern 与录音各得其所；pattern 库可备份/可手工拷贝（SMF 是
  通用格式）；坏文件隔离在列表加载层，不波及工程与页面；LFN 用 HEAP 模式不给 `main` 栈加压。
- **负面/代价**：多一套 FATFS 挂载与 LFN 配置，Kconfig 变更需要删除旧 `firmware/sdkconfig` 才
  生效；pattern 写盘有 ~50 ms 级停 cache（仅用户动作，走带中拒绝）；录音能力依赖 SD 卡。
- **风险**：`smf_parse` 的结构不变量若与上游写出的文件不一致，会把合法文件误判成坏文件——
  用上游 `DefaultClips`/fixture 做往返用例守护；LFN 堆开销若逼近门线，退路是缩短显示名或把
  路径缓冲改为静态复用（不改分区布局）。
- **后续**：ADR-016 的对象细节已在 Task 2/22 回填（状态「已接受」）；DSYN/FM6 的文件
  导入导出与 FLAC 不在本 ADR 范围（规格 §8 第 11/12 行）。
