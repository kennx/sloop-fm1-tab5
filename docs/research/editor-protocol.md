# SLOOP 编辑器协议摘要（USB-MIDI SysEx）

> 用途：sloop-fm1-tab5 联动模式（Tab5 ↔ FM-1）的协议速查
> 整理日期：2026-11-19 ｜ 权威来源：[isod89/sloop-fm1 `web/EDITOR_PROTOCOL.md`](https://github.com/isod89/sloop-fm1/blob/main/web/EDITOR_PROTOCOL.md)（41KB，本文为其结构化摘要；实现时以原文为准）
> **2026-12-04 回填**：按同一上游源码逐字节核对了步 / 锁 / 微调 / 填充 / 备份五组命令（5D-0 Task 0），并用真机只读抓取交叉验证（`docs/dev/verify/5-pd0-2026-12-04/`）——更正与补全见 §10，前文相应位置已就地补写。
> **2026-12-03 回填**：按 vendored 上游 SLOOP 2.8.5（`bac9c05`）的 `firmware/src/editor.c` / `editor_live.c` 逐字节核对，更正三处与原文/本文不符的事实（LIVE 回复长度、TRACK_MIX 字段、DESC 字符串上限与坏参数行为）——已就地改正，并在 §9 列出来源；**上游源码是权威，原文与源码不一致时以源码为准**。
> 固件端实现：`firmware/src/editor.c`（+ editor_dsyn/editor_fm6/editor_live.c）；参考实现：web 编辑器（editor.html）、Sloop Go（Kotlin）、tools/fm1_sample_upload.py

---

## 1. 帧格式与基本编码

- 请求/回复：`F0 7D 46 4C <cmd> <args...> F7`
  - `7D` 非商用 SysEx ID，`46 4C` = "FL"（Felucca 血统）
- **每个请求恰好一个回复**（同 cmd）；不认识的命令**不回复**（版本探测靠这一点）；**参数不合法的请求同样不回复**（scope/id/track 越界等，上游 `ed_handle` 直接 `return`，不回错误帧——客户端只能按超时处理；2026-12-03 源码核对，见 §9）
- 所有数据字节 **7-bit**
- 设备同一时刻只缓存**一个入站帧** → 客户端必须**一请求一回复**（10–50ms）串行

| 编码 | 规则 |
|---|---|
| **v14**（数值） | 2 字节 LSB first，`value = (lo \| hi<<7) − 8192`，范围 −8192..8191 |
| string | ASCII，`00` 结尾 |
| scope | 0 = 选中轨参数（`P_*`，0..P_COUNT−1）；1 = 全局（`G_*`，0..G_COUNT−1） |
| track | 0..3（0–2 合成器轨，3 = 鼓轨） |
| engine | 0..NENGINES−1；鼓轨的 engine 字节 = NENGINES（无引擎无预置） |
| **pack7** | ≤7 字节一组，前缀 1 字节放各组员 bit7 |
| u35 | 5×7bit LSB first（备份长度/CRC 用） |

- 引擎参数 = `P_E0..P_E7`（P_COUNT−8..P_COUNT−1），含义随引擎变——**换引擎后重读 DESC**
- `INFO` 返回 NENGINES / P_COUNT / G_COUNT / NSTEP / P_E0，编辑器一切布局以此为准

## 2. 命令总表（按协议版本分组）

### v1 基础（Felucca 期）

| cmd | 名 | 请求 → 回复（要点） |
|---|---|---|
| 1 | INFO | — → 版本串、NENGINES、P_COUNT、G_COUNT、NSTEP、P_E0、引擎名×N、NTRK(4)、**协议版本号** |
| 2 | GET | scope,id → scope,id,v14 |
| 3 | SET | scope,id,v14 → 钳位后的值。SET 全局 G_ENGSEL = 换引擎（带默认值） |
| 4 | DUMP | — → engine,preset,P_COUNT×v14（选中轨）,G_COUNT×v14 |
| 5 | DESC | scope,id → scope,id,fmt,min,max,def,label,unit[,枚举名×n]。fmt 表见 §5。字符串是 raw 7-bit ASCII（无 pack7），每个**最多 8 字符**再跟 `00`（上游 `ed_str(s, 8)`，超长在设备侧截断）；2.8.5 的静态表 `TP`/`GP` 与多数引擎描述符 `unit` 为空（单个 `00`），**但不恒空**——NOISE 引擎的 CLK（`"st"`）与 INSERT 的 CRUSH RATE（`"Hz"`）带 unit，客户端必须按通用字符串解析（§9）；枚举名仅 fmt 8 且有名字表时发，n = min(max−min+1, 64)（§9） |
| 6 | STEP_GET | idx → **12 字节**：idx,n(0..4),note0..3,time(0 NOTE/1 TIE/2 REST，每步 1 字节),flags(1 accent/2 slide，每步 1 字节),vel(0..127；0 = 该步默认 96，accent 时恒 127),**lvl,hi,rat（v5 三字节恒在，不可缺省）**：lvl / rat 各 2 bit/音符（lvl = 0 NORM/1 GHOST/2 SOFT/3 HARD；rat = 连击 x1..x4 − 1），bit7 放进 hi（位 0 = lvl、位 1 = rat）。作用于**选中轨**；idx ≥ NSTEP 不回复 |
| 7 | STEP_SET | idx,n,note0..3,time,flags,vel[,lvl,hi,rat] → 写后按 STEP_GET 形状回读（12 字节）。**≥ 9 字节（idx + 8）才写**，更短 = 只读回；无 v5 三字节则该步 lvl/rat 清 0。设备侧钳位：n > 4 → 4、note & 0x7F、time > 2 → 2、flags 只留 accent/slide、vel & 0x7F。编辑器自己的写更新设备影子，不推 STEP_CHANGED（§10） |
| 8 | PRESET | engine,preset → 应用预置（不动混音/图案/调性） |
| 9 | PROJECT | op(0 load/1 save/2 query),slot 0..3 → 写 flash 约 2s |
| 10 | NAMES | engine → 预置名列表 + 两个编辑页标题 |
| 11–15 | SMP_* | 采样槽写：**slot 0..3**（固件 4 槽 = USR1..USR4；上游 `web/EDITOR_PROTOCOL.md:65` 的 0..2 是 USR4 之前的值，以源码 `firmware/src/eng_sample.c:43` `SMP_USER_SLOTS=4` 为准）/ SMP_BEGIN(清 header 扇区⇒槽为空) / SMP_WRITE(offset≥512 且 256 倍数递增,pack7≤256B,4KiB 边界自动擦；END 前槽须已 BEGIN) / SMP_END(480B pack7 头=549 字节，提交点) / SMP_ERASE(整槽，~1s) / SMP_INFO(slots=4、每槽 80KiB；逐槽 zones(0=空)/name≤8/data KiB) |

### v2 用户预置 + live 同步

| cmd | 名 | 要点 |
|---|---|---|
| 16 | UP_LIST | start,count(≤16) → 总槽 32、逐槽 used/engine/name |
| 17 | UP_GET | slot → used,engine,name,P_COUNT×v14,16×(note,flags) |
| 18 | UP_PUT | 同上写入 → rc(0/1 参数/2 flash/3 播放中)。写 flash ~1s |
| 19 | UP_STORE | slot,name（""=自动名 "ANALOG 07"）→ 存当前声 |
| 20/21 | UP_LOAD / UP_ERASE | 应用 / 擦除（rc 3 播放中） |
| 22 | **WATCH** | on=1 开推送；**on=3（v4）附加 TRACK_CHANGED**。回复同值 |
| 25 | PING | → 0（保活用，~1s 周期） |

### v3 轨道（四轨模型）

| cmd | 名 | 要点 |
|---|---|---|
| 27 | TRACK | 查询/选轨 → 选中轨,NTRK,逐轨(engine,preset,level,mute,armed)（v5 尾接 solo 掩码） |
| 28 | TRACK_MIX | track（读）或 track,level v14,mute（写：level 钳 0..127）→ **track,level v14,mute**——只有电平与静音，**没有 solo / pan**（鼓轨 level = 全局 G_DRLVL；pan 走 TRACK_PARAM(31)/DUMP 的 P_PAN，solo 掩码在 TRACK(27) 末字节与 LIVE 偏移 9；§9） |
| 29 | TRACK_DUMP | 任意轨 P_COUNT×v14（无全局） |
| 30 | TRACK_STEP | `track, idx`（读）或 `track, idx, n, note0..3, time, flags, vel[, lvl, hi, rat]`（写：≥ 10 字节才写）→ **13 字节**：track 回显 + STEP_GET 的 12 字节。track ≥ NTRK / idx ≥ NSTEP 不回复；不改选中轨（§10） |

### v4 任意轨参数

| cmd | 名 | 要点 |
|---|---|---|
| 31 | TRACK_PARAM | track,id[,v14]：不改选中地读/写任意轨参数 |
| 32 | TRACK_CHANGED (push) | 非选中轨的 P_LEVEL/P_PAN/P_MUTE 变化（WATCH bit1 时） |

### v5 鼓 lanes / 步级别与栅（SLOOP 2.0）

| cmd | 名 | 要点 |
|---|---|---|
| 33 | DRUM_STEP | `idx`（读）或 `idx, on(3), lvl(5), rat(5)`（写：≥ 14 字节才写）→ **14 字节**：idx, on(16bit = lane 掩码 bit l = lane l；3×7bit LSB first，第 3 字节只低 2 位),lvl(32bit = 每 lane 2bit：0 NORM/1 GHOST/2 SOFT/3 HARD；5×7bit),rat(32bit = 每 lane 2bit：x1..x4 − 1；5×7bit)。作用于**鼓轨，与选中轨无关**；idx ≥ NSTEP 不回复；set 整步替换，关着的 lane 读回 lvl/rat 0（§10） |

鼓 lane 音高表（LANE_NOTE，F3 起）：36 kick,35 kick2,38 snare,39 clap,42 hat,46 open hat,44 pedal,37 rim,40 snare2,43 low tom,48 hi tom,49 crash,51 ride,70 shaker,63 conga,56 cowbell。合成步的 lvl/rat 为每音符 2bit 打包进 8bit（高位进 hi）。

### v6 备份/恢复（SLOOP 2.3）

| cmd | 要点 |
|---|---|
| 34 BK_LIST | （无参）→ `rc, count, count × {id, len(u35), CRC32(u35)}`（最多 16 项）：0 工作项目,1 设置（`persist_t`，88 字节）,2..5 项目 A–D,6..7 预置银行,8 FM6 银行,9 SYN kits,10 MIDI 设置,11 主题,32..35 采样槽 USR1–4。LIST 同时给 GET 拍快照；rc 4 = 无 flash |
| 35 BK_GET | `id, offset(u35), count(2×7，1..256)` → `id, rc, offset(u35), count(2×7), pack7(count 字节)`；rc 1 参数、**5 = 快照没了（先 LIST）**；rc ≠ 0 时 count 发 0、无数据 |
| 36 BK_PUT | 三段式：begin `0, id(≤11), len(u35), crc32(u35)`（12 字节）→ data `1, id, offset(u35), pack7(≤256，须按 offset 顺序)` → commit `2, id`；abort `3, id`。回复 `op, id, rc`：0 ok / 1 参数 / **2 无效对象**（CRC、magic、尺寸、范围；设置对象的**歌曲顺序非法**）/ **3 先停歌**（项目与预置银行；设置对象自 2.5 起「歌曲顺序变了且在播」）/ 4 flash / 5 没有 begin（或超过 15 s）。commit 成功 ⇒ 设备置 `sync_reload`（推 RELOAD） |
| 1（设置对象） | 字节 0..3 = `"PER3"`（小端）；**48..83 = 歌曲顺序 `arr_config_t`（36 字节）**：count(1..16), loop(0/1), 2 保留, 16 × {section 0..3 = A..D, bars 1..64}（`project.c` `_Static_assert`）；之后 84..87 = lights 字。Tab5 的 SONG_SET = BK_GET(1) → 改这 36 字节 → BK_PUT(1) |

### v7/v8 步微调与锁（SLOOP 2.4）

| cmd | 名 | 要点 |
|---|---|---|
| 37 | LOCK_GET | `track` → `track, n, n × {step, param, v14}`（**整张锁表**，无序，n ≤ 24；不是单步）；track ≥ NTRK 不回复 |
| 38 | LOCK_SET | `track, step, param[, v14]`（**无值 = 删锁**）→ **7 字节** `track, step, param, rc, has, v14`：rc 0 ok / 1 step ≥ NSTEP 或 param ≥ P_COUNT（此时不查锁：has 0、v14 0）/ 2 参数不可锁（仍回报该 (step,param) 现有的锁）/ 3 无空槽；v14 = 钳位到该轨参数范围后的值（has 0 时发 v14(0) = `00 40`）；编辑器自己的写不推 |
| 可锁参数 | 源码 `seq.c p_lockable`：`P_LEVEL..P_LD_AMP`(0..16)、`P_SGATE`(32)、`P_DIST..P_REV`(33..36)、`P_GLIDE`(38)、`P_PAN`(39)、`P_DETUNE`(44)、`P_SLCR..P_SLDEPTH`(45..48)、`P_E0..P_E7`(50..57)，**另有 `P_TFLT` 与 `P_IA..P_IMIX`（INSERT 的值与 MIX，2.6；原文清单未列，§10）** |
| 39 | MICRO_GET | `track` → `track` + **64 字节**（NSTEP × (nudge + 64)，32..95，64 = 在网格上）；track ≥ NTRK 不回复 |
| 40 | MICRO_SET | `track, step, nudge + 64` → `track, step, nudge + 64`（**钳位到 −32..31 后的回显**）；step ≥ NSTEP 不回复；编辑器自己的写不推 |
| 41 | FILL_GET | `track` → `track` + pack7(16 字节) = **20 字节**；每步 2 bit（0 常规/1 仅 fill/2 无 fill/3 存着但按常规播），步 i 在字节 i/4 的位 2(i mod 4)..+1 |
| 42 | FILL_SET | `track, step, cond` → `track, step, cond`（as stored）；设备写 **`cond % 3`**（3 → 0、4 → 1，不是 `& 3`）；step ≥ NSTEP 不回复；不推 |

### v9 FM6（SLOOP 2.4，沿用 Felucca 命令号 68–71）

| cmd | 要点 |
|---|---|
| 68/69 FM6_GET/PUT | target(0 轨/1 银行槽 0..26/2 工厂 0..7 只读),index,128B packed DX7 patch（本身全 7-bit，无 pack7） |
| 70/71 FM6_LIST / FM6_ERASE | 银行列出 / 擦除 |

### v10 SYN 鼓组合成（SLOOP 2.5）

| cmd | 要点 |
|---|---|
| 72–76 DSYN_LIST/GET/PUT/STORE/PLAY | SYN1–4 每音色 22 字节 `dsnd_t`（wave/src/pitch/fine/bend/…/level），part 0..15 单音色、16 名字、17 整 kit 自工厂派生；PLAY 试听 |

### v11 主题（SLOOP 2.7）：备份对象 11（36B `theme_t`，RGB565 五屏色+四轨色+背景色+CRC32）。

### v12 LIVE（SLOOP 2.7）——**遥控面板，本项目的核心命令**

命令 **77 LIVE**：`op [args]` → `op` + **49** 字节实时状态快照（argc = 50；原文写「`op` 后 50 字节」是含 `op` 计数——「早期测试版 32 字节」同样含 `op`，32 + 18 = 50。2026-12-03 源码核对，见 §9）。

| op | args | 动作（= FM-1 面板操作） |
|---|---|---|
| 0 | — | 只取状态（页轮询 ~8Hz） |
| 1 | 0/1/2 | STOP / PLAY / 按一下 PLAY |
| 2 | layer,key(0..15),down/up | 层键：6=GLO(1..4 mute,5..8 solo,9 fill 按住,10 fill 下小节,16 tap)、7=SAVE(1..4 播段,5..8 存段,13 loop/song,14 SONG REC)、5=SEL |
| 3 | fx 0..26,on/off | punch-in 效果 |
| 4 | — | REC |
| 5 | 0/1 | undo / redo |
| 6 | track,note|lane,level,down/up | ROLL（ARP+键；页用 note 0x80+ 不被 ARP 松开影响） |
| 7 | track,note,down/up | ERASE（EDIT+键） |
| 8 | track,tool 0/1/2,up/down | 图案 shift / 长度 ×2½ / 移调 |
| 9 | n,sections(≤8) | 链（SAVE+多键） |
| 10 | bits(1 rev/2 echo) | THROW |
| 11 | 0..126 或 127 | 母带电平；127 = 交还旋钮 |
| 12 | lane,TUNE+8,DECAY+4 | 鼓声 TUNE/DECAY |

状态快照（`op` 之后 49B）：flags(播放/song/REC/fill…)、flags2、BPM v14、播放段/请求段、链、mutes/solos/REC 轨、选中轨、效果号、CPU%、song 位置、每轨 step/LEN/电平(8log2|peak|)、母带、THROW、16 鼓声 TUNE|DECAY。
**音符不走 SysEx**：LIVE 页音符用普通 MIDI 音符按轨通道发（鼓走 DR MAP）。

## 3. push 事件（设备 → 编辑器，WATCH 期间随时可来）

| cmd | 载荷 | 语义 |
|---|---|---|
| 23 CHANGED | scope,id,v14 | 设备上参数被改（旋钮/菜单/音序编辑）；20ms 每 (scope,id) 合并取最新；**编辑器自己的 SET 不产生** |
| 24 RELOAD | engine,preset[,track] | 引擎/预置/用户预置/项目被加载（含编辑器自己请求的加载）→ 重读 DESC/DUMP/步 |
| 26 STEP_CHANGED | index[,track] | 设备上步被录/清/编（编辑器自己的写不推）→ 重读该步（鼓轨含 DRUM_STEP） |
| 32 TRACK_CHANGED | track,id,v14 | 非选中轨 level/pan/mute 变（需 WATCH=3） |

推送规则：WATCH 后 **3s 无任何请求自动停**（PING ~1s 续期）；USB reset / host 消失即停；推送不阻塞回复（仅发送队列有空间时发）。回复匹配按 cmd（23/24/26 永不做回复号）。

## 4. 版本探测与兼容

- `INFO` 尾字节 = 协议版本（v5..v12；旧固件无字节）。不支持的新命令**无回复**——用超时+INFO 判别。
- `WATCH 3` → 回复 3 判 v4+。
- 参数计数随版本膨胀（P_COUNT 53→58→61→71；G_COUNT 32→33→45→50），**一切以 INFO 为准**，跨版本按计数映射（尾部 8 个是 P_E0..E7）。
- 项目格式 FUN1–FUN5 向下兼容转换；备份 JSON `{format:"sloop-backup", version:1, …}`。

## 5. fmt 枚举（DESC 返回）

| 值 | 名 | 值 | 名 | 值 | 名 |
|---|---|---|---|---|---|
| 0 INT | | 5 CUTOFF | | 10 NOTE | |
| 1 PCT | | 6 DB | | 11 ONOFF | |
| 2 BIPCT | | 7 SEMI | | 12 OCT | |
| 3 TIME | | 8 **ENUM**（DESC 附枚举名） | | 13 STEPS | |
| 4 LFOHZ | | 9 BPM | | 14 SWING（0..100→MPC 50%+v/4） | 15 FILT（−64..63：0 关/负 LP/正 HP） |

## 6. 采样槽二进制格式（SMP_* 上传的目标）

槽 = 80KB：头 512B + IMA ADPCM 数据。头（全部小端）：
`0x00 magic "FSMP"(0x504D5346) + u16 ver 1 + u8 zone 数 1..16`；`0x08 名字 8B`；`0x10 u32 数据长 + u32 CRC32(zlib)`；`0x20 起 16 zone × 28B`：u32 off/n/loop_start/loop_end/rate(Hz/44100×65536)、i16 root×16、ADPCM predictor@loop、u8 step_index@loop/lo/hi/looped(0 单发/1 循环/2 按住循环松开放尾)。
数据 IMA ADPCM 4bit 低半字节先，从 predictor 0 / step 0 起。参考上传器 `tools/fm1_sample_upload.py`。

## 7. 编辑器实现注意事项（原文 "Notes for the editor"）

1. **一请求一回复**，等 10–50ms 再发下一帧。
2. 跟随设备：WATCH+PING；不支持 push 的旧固件退化为 300–500ms 轮询 DUMP。
3. 端口：MIDI 名 **"Felucca"**（USB **1209:0001**）；同一 USB 设备另有 UAC1 音频输入（44.1/48kHz 立体声），录音与 MIDI 并行不冲突。
4. 安全：写 flash 的命令（PROJECT save / UP_PUT/STORE/ERASE / BK_PUT 银行）在播放中回 rc 3（flash 擦除会静音 ~50ms）。**⚠️ 2026-12-08 勘误（源码 + 真机核对）**：`SMP_BEGIN/WRITE/END/ERASE` **不在**这条门禁里——`editor.c:473` 的 `ed_flash_busy()` 只被 PROJECT save、UP_* 与 BK_PUT 银行分支调用，`ED_SMP_*`（`editor.c:805-848`）从不查它；真机上走带中导入/擦除照常执行（Task 9b 实测 `SMP IMPORT` 成功、`SMP ERASE` 成功）。因此「播放中 rc 3」只适用于上列其它命令；Tab5 对 SMP 上传/擦除自行按「走带中拒绝」处理（AGENTS §8 的 Tab5 安全差异，`sample_job.c` / console `SMP ERASE` 的 COMPANION 分支）。
5. **绝不发送**更新协议帧（`F0 22 24 35 …` / `00 59 …`）。

## 8. Tab5 集成视角备注

- Tab5 为 USB host：枚举匹配 VID 1209:PID 0001 或 MIDI 端口名 "Felucca"；USB-MIDI 事件包（每 4 字节，cin 0x4 SysEx 起始/继续 0x5/结束 0x6/0x7）需重组为完整 SysEx 帧。
- ESP-IDF 组件：esp-usb host 栈（usb_host MIDI 类目前需自行处理或用 tinyusb host MIDI；UAC 下行采集用 esp-usb 的 UAC host 组件）——开发时以当期组件 registry 为准。
- 时序适配：单在飞请求模型与 push/轮询三路并发，建议独立协议任务 + 状态快照（参照 Sloop Go 的 DeviceController/DeviceState）。
- 独立模式下若把 `editor.c` 内嵌为本地服务，Tab5 UI 与本地引擎可复用同一协议栈（设计阶段定案）。

## 9. 源码核对更正（2026-12-03，5C-2 Task 0）

信息来源：vendored `third_party/sloop-fm1`（SLOOP 2.8.5，`bac9c05`）的 `firmware/src/editor.c`、`editor_live.c`、`core.h`、`params.c`；交叉核对 Sloop Go 1.8.0 `proto/Replies.kt`。**上游源码是权威**：下面第 1 条连上游 `EDITOR_PROTOCOL.md` 原文也写错，第 2 条是本仓库 5C 规格（spec §3.4）写错；前文相应位置已就地改正。

| # | 原先的写法 | 实际（源码） | 出处 |
|---|---|---|---|
| 1 | LIVE 回复 = `op` + **50** 字节状态（本文旧文与上游 `EDITOR_PROTOCOL.md` §LIVE 原文均如此） | `op` + **49** 字节，argc = **50**：`ed_b(a[0])` 之后 flags、flags2、BPM v14（2B）、段、请求段、chain_n、chain_i、mutes、solos、recs、sel、punch、CPU、song 四项、stored = 19B，每轨 step/len/meter × 4 = 12B，master、throws = 2B，16 鼓 = 16B，合计 49。Sloop Go `Parse.live` 的 19 + ntrk×3 + 18 一致。**只取状态的 op 0**：上游 `if (na >= 2u) switch (a[0])` 才进 op 分支，请求只带 `[0]` 不进 switch（Sloop Go 补齐为 `[0,0]`，case 0 无分支）——两种都不产生动作 | `editor_live.c` `ed_live()` |
| 2 | TRACK_MIX = 四轨 level / mute / solo / pan（本仓库 spec `2026-12-03-phase5c-sync-dual-mode-design.md` §3.4；规格已在 5C-2 Task 0 的更正提交里改过） | 回复只有 **track、level v14、mute**（argc 4），**无 solo、无 pan**：pan = `P_PAN`，走 TRACK_PARAM(31) / DUMP；solo 是掩码，只在 TRACK(27) 回复末字节与 LIVE 偏移 9 | `editor.c` `case ED_TRACK_MIX` |
| 3 | DESC 的字符串长度、unit、坏参数行为未写 | ① label / unit / 枚举名每个**最多 8 字符** + `00`（`ed_str(d->label, 8)`；raw 7-bit ASCII，无 pack7；超长在设备侧截断，2.8.5 没有超过 8 字符的 label）；② `unit` **不保证为空**：静态表 `TP` / `GP` 的 `PD` 宏把 unit 置 0，但引擎描述符可以带——`eng_noise.c` 的 `NOISE_CLK`（`"st"`）与 `params.c` INSERT 的 `PU("RATE", F_INT, 96, N_IRATE, "Hz")`；5C-2 Task 0 事实表原记「2.8.5 unit 恒空」是只看了 `PD` 宏，本节登记时按源码更正（解析器 `edp_desc_parse` 本就按通用字符串处理 unit，不受影响；其 host 用例只用过空 unit 的 `LVL`）；③ **坏参数的请求不回复**（scope/id/track 越界时 `ed_handle` 直接 `return`，DESC / TRACK_DUMP / TRACK_MIX / GET / SET 都是；客户端表现为超时，不是错误帧）；④ 枚举名 n = min(max − min + 1, 64)，只有 fmt 8 且有名字表才发（F_INT 的名字表不发），鼓轨 `P_E0` = KIT 34 名，最大回复 331 字节 | `editor.c` `ed_str()` / `case ED_DESC` / `ed_desc()`，`core.h` `param_desc_t`，`params.c` `PD` |

其余核对过且与本文一致：DUMP(4)（engine、preset、P_COUNT×v14 为**选中轨**、G_COUNT×v14；**不含选中轨号**，鼓轨选中时 engine = NENGINES）、TRACK_DUMP(29)（track、engine、preset、P_COUNT×v14）、push 四条的参数（CHANGED argc 4；RELOAD `engine,preset,sel` argc 3；STEP_CHANGED `index,sel` argc 2；TRACK_CHANGED argc 4）。逐字节事实表（含 LIVE 各字段偏移）在 5C-2 账本 `.superpowers/sdd/2026-12-03-5c2-device-state/progress.md`（不入库），落地实现见 `firmware/components/editor_proto/include/editor_proto.h` 的注释。

## 10. 源码核对回填（2026-12-04，5D-0 Task 0）

信息来源：同一 vendored 上游的 `firmware/src/editor.c`（`ed_step_out`/`ed_step_in`/`ed_dstep_old`/`ed_dstep_from_old`、`case ED_STEP_GET..ED_STEP_SET`、`ED_TRACK_STEP`、`ED_DRUM_STEP`、`ED_LOCK_GET/ED_LOCK_SET`、`ED_MICRO_*`、`ED_FILL_*`、`ed_backup`/`ed_bk_commit`）、`core.h`（`step_t`/`dstep_t`/`plock_t`/`ST_*`/`SF_*`/`LV_*`/`FC_*`/`MICRO_*`/`NLOCK`）、`drums.c`（`dstep_*`）、`seq.c`（`p_lockable`/`lock_set`/`lock_find`/`step_fill*`）、`project.c`（`persist_t`、`settings_restore`、`arr_config_t` 的 `_Static_assert`）；交叉核对 Sloop Go 1.8.0 `proto/Requests.kt`/`Replies.kt`/`Backup.kt`；真机只读抓取（FM-1 `FELUCCA SLOOP 2.8.5` / proto 12）：`docs/dev/verify/5-pd0-2026-12-04/task-0-measure.log`、`task-0-stepdump.log`。前文相应行已就地补写。

| # | 原先的写法 | 实际（源码 / 真机） | 出处 |
|---|---|---|---|
| 1 | STEP 回复的 `[,lvl,hi,rat]` 像可选 | 2.8.5 **恒发 12 字节**（v5 三字节总在；鼓轨经旧命令读时发 `00 00 00`）。真机：选中轨 2 的 64 次回复 argc 全为 12 | `editor.c` `ed_step_out()` |
| 2 | STEP_SET「无 v5 字节则清 0」之外未写触发条件 | 请求 **≥ 9 字节才写**（idx + n + 4 note + time + flags + vel），更短只读回；≥ 12 字节才带 lvl/hi/rat。TRACK_STEP 对应 10 / 13 | `editor.c` `case ED_STEP_GET/ED_STEP_SET`、`ed_step_in()` |
| 3 | time / flags / vel 的编码未展开 | 每步各 **1 字节**（不是每音符一个）：time 0 NOTE/1 TIE/2 REST（> 2 钳到 2）；flags 1 accent/2 slide（设备只留这两位；2.7 的 SF_CONT/SF_LEG 位编辑器协议写不进）；vel 0..127，0 = 步默认 96，accent 时恒 127 | `core.h` `step_t`、`seq.c` 步触发的 `base` |
| 4 | TRACK_STEP「同 STEP_SET 形参」 | 回复多一个 **track 回显**（13 字节）；真机 `03 00 02 24 2A 00 …`（轨 3 步 0）证实 | `editor.c` `case ED_TRACK_STEP` |
| 5 | 鼓轨经 STEP_GET/TRACK_STEP 的表现未写 | 前 4 个开着的 lane → GM 音高（36 kick / 42 hat …），time NOTE（全关 = REST）、任一 HARD 则 flags 1、vel 100、lvl/hi/rat 0；写入把音高映射到最近 lane（accent → HARD，连击 x1），TIE/REST 清步 | `editor.c` `ed_dstep_old()`/`ed_dstep_from_old()` |
| 6 | DRUM_STEP 的触发条件与 on 的第 3 字节未写 | 写需 **≥ 14 字节**；设备读 on 时 `a[3] & 3`、lvl/rat 第 5 字节 `& 15`；回复恒 14 字节 | `editor.c` `case ED_DRUM_STEP` |
| 7 | LOCK_GET / LOCK_SET 合写成一行业务描述 | 两条形状不同：GET = **整张锁表**（`track, n, n × (step, param, v14)`），SET = 7 字节带回执；原文与源码一致，本文旧文过简 | `editor.c` `case ED_LOCK_GET/ED_LOCK_SET`、`seq.c` `lock_set()` |
| 8 | 可锁参数「见原文清单」 | 原文清单缺 `P_TFLT` 与 `P_IA..P_IMIX`（2.6 INSERT），源码 `p_lockable` 含它们 | `seq.c` `p_lockable()` |
| 9 | BK 三行只写要点 | 补全：LIST 逐项 `id, len u35, crc u35`；GET 的 rc 5（快照没了）与 rc ≠ 0 时 count 0；PUT begin 只收 id ≤ 11、data 须按 offset 顺序、15 s 超时、rc 2/3/4/5 的含义；设置对象 = `persist_t` 88 字节，歌曲顺序在 48..83（36 字节） | `editor.c` `ed_backup()`/`ed_bk_commit()`、`project.c` `settings_restore()`/`persist_t` |
| 10 | FILL_SET「cond 3 = 0」 | 设备写的是 `cond % 3`（4 → 1、5 → 2）；Sloop Go 发 `cond & 3`，对 0..3 等价 | `editor.c` `case ED_FILL_SET`、`Requests.kt fillSet` |
| 11 | 本仓库 5D 规格 §3.3 写步数据模型为 `time[4], flags[4], vel[4]` | 上游 `step_t` 每步只有一个 time / flags / vel；每音符的只有 `note[4]`、`lvl`、`rat`（各 2 bit 打包）。规格笔误，解析器与后续 `fm1_state` 模型按上游 | `core.h` `step_t` |

真机读数（只读）：64 × STEP_GET 整轨 **115–116 ms**、64 × DRUM_STEP **107–110 ms**（单次请求：STEP_GET 中位 0.99 ms、DRUM_STEP 中位 1.14 ms，p95 ≈ 2.1 ms，最大 2.7 ms；USB 帧量化，常见 1 ms 与 2 ms 两档）；MICRO_GET 1.4–2.5 ms、FILL_GET 0.8–2.1 ms、LOCK_GET 0.65–2.0 ms；期间 PING 最大 2 ms，0 超时 0 杂帧。抓取前后的 FM-1 状态（4 × TRACKDUMP 71 参数 + TRACKMIX ×4 + 全局 50 + 选中轨 71）逐字节相同（`fm1-orig-steptime-{pre,post}.txt`）。

