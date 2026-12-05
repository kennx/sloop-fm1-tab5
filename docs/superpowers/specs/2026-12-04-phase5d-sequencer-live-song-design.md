# 阶段 5D 设计：Sequencer + Live + Song（音序 / 实时 / 编排）

> 上游蓝本：Sloop Go 1.8.0 `SequencerScreen.kt`（1735 行）/ `LiveScreen.kt`（258 行）/ `SongScreen.kt`（255 行）；截图映射 `2.png` 鼓格、`3.png` 卷帘、`7.png` Song（**Live 无截图**）。协议权威 = 上游 `web/EDITOR_PROTOCOL.md` + `firmware/src/editor*.c`。
> 总设计：`docs/superpowers/specs/2026-11-26-phase5-sloop-go-alignment-design.md` §6「5D」；既有音序语义：`docs/design/010-sequencer-arranger.md`（ADR-010）；模式语义：ADR-014。整理日期：2026-12-04（事实表由只读侦察产出）。

## 1. 目标与非目标

**目标**：把 Tab5 的音序面重做成 Sloop Go 的三页，并在**两个执行端**上等价工作（LOCAL = 本地引擎；COMPANION = 经 `fm1_sync` 下发 FM-1）：
1. **Sequencer**：控制条（轨 / VOICE / 声音 / Live·Store / SEND / Clear / Fit / ±12 / 选择 / 时值 / 量化 / TIE）+ **鼓格**（16 lane × LEN，点/拖画/力度/整 lane 拖动/填充）+ **钢琴卷帘**（加删音符、TIE 时值、移动、框选）+ 步编辑对话框 + 键盘（八度移转 DI-53）。
2. **Live**：工具条（BPM·tap tempo·母带·CPU）+ 混音卡（send 按住推满、MUTE/SOLO、FILL/NEXT BAR/THROW）+ 27 个 punch-in 垫；实时擦除、ARP roll、鼓 MUTE mode、可视化按 DI-45/46/47/51 落位或明确延后。
3. **Song**：A–D 段落卡（含 pattern 缩略图）+ 编排时间条；保留 Tab5 既有的段落捕获 / chain / SONG REC 入口。
4. **Now/Late（Live/Store）+ SEND** 的 App 层语义（§3.5）。
5. 退役旧 STEP / TRANSPORT / PLAY 页，旧 SONG 页重做；TOOLS 的去留见裁决。

**非目标**：pattern 库（5E）、Recorder/UAC1（5E）、壳/⋮ 菜单/状态栏（5F）；不实现上游没有的协议写；**禁止**固件更新帧；LIVE op 之外的 SysEx 不得拼装。

## 2. 现状（事实表要点）

- 协议侧缺口：`editor_proto` 无 cmd 6/7/30/33/37–42/34–36 的解析；`fm1_session` 无 step/lock/micro/fill/BK 请求、无通用 LIVE op、**无原始 MIDI 音符发送**（上游音符不走 SysEx）。
- 同步层：`sync_req_t` 8 字节放不下一步（合成步 12B、鼓步 14B）；`fm1_state` 无步数据；`STEP_CHANGED` 只计数；回显值被丢弃（DI-80）；LIVE op 8 会触发自源 RELOAD。
- 现有页：STEP est 23,040 / TRANSPORT 9,216 / PLAY 3,072 / TOOLS 3,584 / SONG 12,288；最坏有序对 SEQ→PRESETS 纸面超 32B（DI-56）。联动下全部音序命令被拒绝（ADR-014 A.2）。
- 注入：只有 `TAP`/`UI CLICK`（单点）；无拖动/长按/框选原语。
- 预算：池可用 63,120B、base ≈14,000B、切换余量 4,096B；单页作为 SYNTH 组目标 ≤ 24,544B；最多 9 组。`AGENTS.md` 余 144B。

## 3. 架构

### 3.1 切片

| 切片 | 内容 | 体量 |
|---|---|---|
| **5D-0 同步层地基** | 协议解析（STEP/TRACK_STEP/DRUM_STEP/LOCK/MICRO/FILL/BK）；会话请求 + 通用 LIVE op；`sync_req_t` 载荷扩展（PSRAM 步池）与保序规则；`fm1_state` 步数据源（选中轨 64 步 + micro/fill/locks、STEP_CHANGED 单步刷新、自源 RELOAD 抑制）；DI-80 回执回灌；播放头取 LIVE `step[]`；全部 host 可测 | L |
| **5D-1a Sequencer 骨架 + 鼓格** | `page_seq.c`（控制条 + 自绘鼓格 + 缩放/滚动模型）；拖动/长按注入原语；步数据读口（LOCAL 取本地 seq、COMPANION 取步数据源）；鼓步/合成步切换与 micro/fill/lock 的两模式映射；Now/Late/SEND；自源 RELOAD；STEP 页暂留（合成轨仍走旧页） | XL |
| **5D-1b 钢琴卷帘 + 步编辑** | 自绘卷帘（加删音符/TIE 时值/移动/框选）、步编辑对话框、键盘八度移转（DI-53）、transport/section/chain/song 开关的联动映射、退役 STEP、`step_edit.sh` 迁移 | L |
| **5D-2 Live 页** | `page_live.c`（工具条 + 混音卡 + 27 垫）；LIVE op 1–12 映射；原始 MIDI 音符发送（键盘演奏录入）；TRANSPORT 的 pattern/UNDO/CLEAR 并入 Sequencer 控制条；退役 TRANSPORT/PLAY | L |
| **5D-3 Song 页 + 收口** | `page_song` 重做（段落卡 + 时间条，SONG_SET 走 BK_GET/PUT）；场景重写（song/transport/step_edit）、nav/soak/矩阵同步、两态全矩阵、soak、收口 | L |

### 3.2 数据流（联动模式）

```
UI 手势/键盘 ──► EditCmd ──► state_apply ──► fm1_sync_xlate ──► fm1_ctrl 队列 ──► fm1_session ──► FM-1
                                   │                              ▲
                                   ▼                              │ 回执（钳位值/rc）
                          乐观更新（fm1_state 步/参数）◄────────────┘ DI-80
FM-1 push（CHANGED/RELOAD/STEP_CHANGED/TRACK_CHANGED）──► fm1_state 刷新 ──► view.c 覆盖 ──► 页面重画
```

- 页面只认 AppState + EditCmd（经 `view.c` 单一分叉点，新增步数据读口）；不 include 引擎私有头、不拼 SysEx。
- **真值**：联动下以 FM-1 回复与 push 为准；乐观值在回执前显示、回执后覆盖。

### 3.3 步数据模型（`fm1_state`，PSRAM）

- 选中轨：`steps[64]`（合成：每步 `n, note[4], time(NOTE/TIE/REST), flags(acc/slide), vel, lvl(2bit×4), hi, rat(2bit×4)`——上游是**每步一个** time/flags/vel，不是每音一个；鼓：`on/lvl/rat` 打包字，各 16 lane）+ `micro[64]`（nudge，GET 回整轨 64 字节）+ `fill`（GET 回 pack7 的 16 字节位图）+ `locks[]`（**LOCK_GET 回整张锁表** n≤24，不是按 step 查）。
- 读：选轨/RELOAD 后整轨重读（64 × TRACK_STEP 或 DRUM_STEP + MICRO/FILL/LOCK_GET；实测整轨约 115ms、单步 ~1ms、PING 最大 2ms，无需分批）；`STEP_CHANGED(idx)` ⇒ 单步重读 + extras；push 停 1.2s 后整轨对账（Sloop Go 同）。
- 自源写不产生 STEP_CHANGED（上游保证）；LIVE op 8 之后的 RELOAD 标为「自源」⇒ 只重读步，不重做 10 请求初载。
- LOCAL 模式：`view.c` 从本地 `sloop_seq_*` 读同一形状的步结构（新增只读口），页面代码不分叉。

### 3.4 请求队列扩展

- `sync_req_t` 扩为 `{kind, scope, id, value, flags, arg[3], step_ptr}`；步类请求的载荷放 **PSRAM 步池**（固定容量块，出队后归还），`step_ptr` 指向池块。
- **保序**：仅 `SYNC_REQ_SET`（瞬时参数）与队尾同 key 合并；步写、LIVE 切换型、section/chain/song 一律保序；`NO_RETRY` 用于切换型（LIVE op 1–5、8–12、锁的切换）。
- SEND：一次入队 64 条（含休止），不得被合并；入队整组预检（容量 + 链路）。

### 3.5 Now / Late / SEND

- **Now**（控制条文案 Live）：每次改动立即入队。
- **Late**（文案 Store）：按轨 RAM 草稿（整份 64 步），不下发；**micro/fill/lock 立即发送**；Late 下该轨的 STEP_CHANGED 忽略。
- **SEND**：选中轨整份 64 步按序入队、清草稿；带草稿切回 Now ⇒ `Send all / Discard / Cancel`；断线丢草稿。
- **裁决（5D-1a 切片评审，2026-12-05）：草稿不随设备 RELOAD 消失**——设备上的 RELOAD（换工程 / 外源操作）不会清掉
  Tab5 侧的 Late 草稿（`fm1_draft` 只在断链、DISCARD、SEND 成功时丢弃）；此后 **SEND 整份覆盖设备刚重载的图案**。
  5D-1a 不拦这一步；**5D-1b 在「该轨自上次 SEND 后经历过 RELOAD」时 SEND 前先弹确认**（5D-1b Task 5 已落地：`fm1_draft_reload_mask` + 重载确认对话框）。
- **对话框是模态的**（触摸与键盘）：SEL 1–4 / 空格 / Sym+enter 等在对话框打开时不生效，esc = CANCEL；对话框的前提是
  COMPANION 的 Late，切回 Now / 断线 / 换到 LOCAL 即关闭。

### 3.6 页面与页表

- 新页 id 追加：`APP_PAGE_SEQUENCER`、`APP_PAGE_LIVE`（旧 SONG id 沿用，页名 `song`）。
- 组表：`SEQ = {SEQUENCER, LIVE}`；`PLAY` 组随 PLAY 页退役删除（组数 9→8）；ESC 落点改为 SEQUENCER。
- 预算：Sequencer 作为 SYNTH 组的目标页 est ≤ 24,544（自绘层：一个全页 overlay + 少量 label），Live est ≤ 16,384；均须实测校准、不得抬 est/扩池。
- 手势：单指移动阈 16px、长按 450ms、拖画对齐；捏合缩放先实测（Task 0），不行则工具条 Fit/缩放按钮。
- 注入原语：`UI DRAG x1 y1 x2 y2 [n]`、`UI LPRESS x y [ms]`、`UI MULTI …`（若多点可用），走 LVGL indev 路径。

### 3.7 命令映射（联动模式，5D-1/5D-2 落地）

| EditCmd | 请求 |
|---|---|
| `TOGGLE_STEP`/`ERASE_NOTE`/`STEP_EDIT` | 变化步的 `TRACK_STEP 30` 写（Late 下进草稿） |
| `DRUM_STEP_WRITE` | `DRUM_STEP 33`（整步替换） |
| `SET_MICRO` / `SET_FILL`/`FILL_STEP` / `LOCK_SET`/`DEL`/`LOCK_FOCUS` | `MICRO_SET 40` / `FILL_SET 42` / `LOCK_SET 38`（rc 3 ⇒ FULL、2 ⇒ INVALID） |
| `PATTERN`（rotate/length/transpose） | `LIVE op 8`（每半音一条、不重试、自源 RELOAD 后重读步） |
| `PATTERN`（undo/redo）、CLEAR | `LIVE op 5` / 逐步清写 |
| `PLAY`/`STOP`/`PLAY_BUTTON`、`REC_TOGGLE`、`FILL_CONTROL` | `LIVE op 1` / `op 4` / `op 2` 层 6 键 8、9 |
| `SECTION_*`、`CHAIN_*`、`SONG_MODE/REC` | `op 2` 层 7（键 1–8、13、14）、`op 9` |
| `SONG_SET` | `BK_GET(1)` → 改 48..83 → `BK_PUT(1)` |
| `DRUM_HIT`/音符录入 | 原始 USB-MIDI 音符（5D-2） |

## 4. 裁决（auto 模式）与「若错代价」

| 裁决 | 理由 | 若错代价 |
|---|---|---|
| **TOOLS 页保留到 5F**：INIT SOUND / NEW 无协议等价，⋮ 菜单属于壳 | 5D 强行安置会造一个随后被替换的临时入口；联动下这两个动作保持「拒绝并提示」 | TOOLS 多留一个阶段 |
| PLAY 页退役，ESC 落点 = SEQUENCER | PLAY 的信息在 Sequencer/Live 都有 | 改一个落点 |
| SONG 页保留段落捕获/chain/SONG REC（上游是 SAVE 层键） | Tab5 现有功能比 Sloop Go 多，不该因对齐而丢 | 多几个控件 |
| REC 配置（QNT/MODE/START）暂留 TOOLS 页 | 无协议写入口，属 settings 对象 | TOOLS 再多留三项 |
| Late 下 micro/fill/lock 立即发送 | Sloop Go 同；它们不入草稿 | 与上游一致 |
| 自源 RELOAD 只重读步 | op 8 后的 10 请求初载既慢又无必要 | 改回整载 |
| 5D-0 先于任何 UI | 没有步数据源与请求载荷，页面无从验证 | 无 |

## 5. 验证

- host：协议解析、请求载荷/保序、步数据刷新、草稿/SEND、映射表、回执回灌（与合并的交互）。
- 设备（两态）：Sequencer（鼓格/卷帘/控制条/步编辑/键盘）、Live（垫/混音卡/工具条）、Song 各自的注入场景；`sync` 扩展步编辑下发/上行/SEND/断线；有序对全矩阵（新页 est）；182/182；soak；人眼对照 `2/3/7.png`。
- 写 FM-1 前捕获（含 64 步 + micro/fill/lock）——扩展现有 `fm1_capture`。

## 6. 留给后续计划/实施者

- 自绘层坐标/缩放模型、手势阈值、框选与拖画互斥；步编辑对话框布局；Live 页无截图的版式；Song 时间条布局。
- 池实测后的对象设计退路；拖动/长按注入的具体语义。
