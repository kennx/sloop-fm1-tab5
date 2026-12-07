# ADR-014: 双模式调度 — 互斥编辑会话、接入不自动切换、断线保持联动

> 状态：已接受（阶段 5 5C-1 Task 0）｜ 日期：2026-12-03
> 关联：总设计 `docs/superpowers/specs/2026-11-26-phase5-sloop-go-alignment-design.md` §5.4（本 ADR 的出处）与 §6「5C」；
> 5C 规格 `docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md` §3.3（本 ADR 定案的逐条口径）与 §7（裁决与「若错代价」）；
> 5C-1 计划 `docs/superpowers/plans/2026-12-03-5c1-controller.md` Task 0；
> 路线图 `docs/design/002-port-roadmap.md` §7 决策登记「双模式调度 ADR 随 5C 落档」与 §9；
> AGENTS.md §1（双模式产品形态）、§2（非目标：不发送固件更新帧、不改动 FM-1 侧行为）；
> ADR-002（USB-MIDI host，链路与事务层）、ADR-005（状态快照 + 编辑命令归一模型，`state_apply` 是唯一编辑入口）；
> Sloop Go 对照：`docs/research/sloop-fm1-go.md` §3、`third_party/sloop-fm1-go/.../device/DeviceController.kt`

## 背景

AGENTS §1 把产品形态定为双模式：独立模式（Tab5 自己是 groovebox，编辑直接作用于本地 `sloop_core`）与联动模式
（刷 SLOOP 的 FM-1 经 USB 接入后，Tab5 与 FM-1 是同一套 UI 的两个执行端）。两条模式共享同一 UI 与状态模型
（ADR-005：`state_apply(edit_cmd_t)` 是全部编辑的唯一入口，UI / input / console 都走它）。

阶段 5 之前的现状：只有一个执行端。`state_apply` 的分发在 `sloop_state/src/cmd.c` 里直接调本地引擎；协议侧
（5A 的 `usb_fm1` + `fm1_session`、`editor_proto`）已经能一问一答，但**没有**任何编辑被翻译成协议请求，
FM-1 接入与否只影响 `FM1 STATUS` 与 Device 页的只读投影（5B-3），不改变任何行为（阶段 5 规格 §5.4 的「5A 期间
临时处置」）。

5C 要让 `state_apply` 按模式分派到两个执行端，于是必须先回答四件事：

1. 两个执行端能否**同时**接受编辑；
2. FM-1 接入时**谁**决定进入联动、正在进行的独立会话怎么办；
3. 进入联动后，本地会话（工程、走带、编辑历史）是丢弃还是保留，切回来时是什么；
4. 链路断开时模式是否跟着变。

这四件事决定 `app_state_t.mode` 的写入点与 `state_apply` 的分派形状，并且是用户可感知的行为，所以单独成 ADR。

与决策相关的代码事实（2026-12-03 核对）：

- 协议层**单在飞**：`fm1_session_get/set` 持一把互斥量完成「发帧 → 等回复」，单请求超时 400ms
  （`fm1_session.c` 的 `REQUEST_TIMEOUT`）；联动模式的编辑因此必须排队（`fm1_ctrl`，5C-1 Task 1），不能像本地引擎那样同步落地。
- `sloop_core` 是单例、只有 play/stop 没有 pause；「冻结」没有现成原语。
- 联动模式下 Tab5 自己不出声：FM-1 的音频要到 5E 的 UAC1 采集才进 ES8388（阶段 5 规格 §5.4）。
- Sloop Go 的口径（`DeviceController.kt`）：断开/拔线 ⇒ `edits.clear()`、`history.clear()`，并把丢弃的条数报给用户；
  队列纯 RAM、不持久化。
- 设备在上一请求 3s 后停止推送，`fm1_session` 任务只在链路在时每秒 PING——链路断开后「联动」只剩一个空壳，没有任何可编辑对象。

## 选项

| 选项 | 评估 |
|---|---|
| **D1. 互斥编辑会话 + 接入提示 + 冻结保留本地会话 + 断线保持联动（采纳）** | 同一时刻只有一个执行端，`state_apply` 的分派是一个二选一；接入只是**提示**，用户不确认则什么都不变；切到联动不丢独立会话（切回原样恢复）；断线不偷偷换执行端。代价：用户要手动切回独立；接入提示多一步操作 |
| D2. FM-1 接入即自动进入联动 | 零操作，但违背阶段 5 规格 §5.4「不自动切换、不打断正在播放的独立会话」——插线瞬间本地引擎静音、编辑对象换机，用户没有做过任何表示同意的动作 |
| D3. 双会话并行：本地引擎与 FM-1 同时可编辑 | 两个执行端的真值可以分叉，UI 要同时表示两份状态；`state_apply` 要么复制命令（本地写 + 排队下发，两边的钳位/描述符不同，结果不一致）要么按页选边（用户无法预期）。Sloop Go 是单设备 App，没有先例；体量与风险都与 5C「同步层」的目标不成比例 |
| D4. 切到联动时丢弃本地会话 | 实现最省（不用管冻结），但用户插一次线试一下联动就丢掉正在编的工程；与 §5.4「不是丢弃」直接冲突 |
| D5. 断线时自动切回独立 | 看似体贴，实际是**未经同意的切换**：拔线瞬间本地引擎突然出声、编辑对象换回本地，而用户此刻在看的是 FM-1。与 D2 是同一个问题的另一面 |

## 决策

**D1**。`app_mode_t { APP_MODE_LOCAL, APP_MODE_COMPANION }` 存 AppState（`mode`），按以下口径调度（5C 规格 §3.3
逐条引用，出处为阶段 5 规格 §5.4）：

1. **互斥编辑会话**。同一时刻执行端只有一个：LOCAL ⇒ `state_apply` 分派到本地 `sloop_core`（现状不变）；
   COMPANION ⇒ 翻译成 `sync_req_t` 入 `fm1_ctrl` 队列，并立即更新乐观快照（UI 即时反馈；设备侧的真值由
   **回执回灌**（5D-0 起，`fm1_sync_result`：队列每份成功回执按入队顺序把设备值写回快照——编辑器自身的写不产生
   push，所以钳位后的回显只能从这里回来；失败回执留下乐观值）与后续 GET/push/RELOAD 覆盖。联动模式下**任何**
   命令都不到达本地引擎。
2. **接入只提示，不自动切换、不打断播放**。FM-1 接入时 UI 提示「进入联动模式？」；用户不确认则模式不变、
   本地走带照常、队列保持为空。接入事件本身不是模式写入点。
3. **切到联动：本地会话冻结保留在 RAM**。切换动作 = 停本地走带（`sloop_core` 只有 play/stop，stop 是唯一不烧 CPU、
   不漂移播放头的「冻结」原语）+ 本地引擎静音（联动模式下 Tab5 自己不响；FM-1 的声音到 5E 才进 ES8388）；
   工程内容（图案、步、参数、预置、section/chain/SONG、选轨与参数锁）**原样留在 RAM**，不保存、不丢弃。
   门禁口径：切换前后 `STORE LIVEHASH` 相等（5C 规格 §5）。
4. **切回独立：原样恢复**。模式回 LOCAL、本地引擎重新出声；走带保持停止，由用户按 PLAY（不替用户决定何时出声）。
   联动期间对 FM-1 的编辑**不**回写本地工程——两份状态自切换起就是两个会话。
5. **联动的编辑历史断线即丢**（同 Sloop Go：队列与 undo/redo 都是纯 RAM、不持久化）。
6. **断线：清队列、快照标 stale、模式保持联动并提示「FM-1 not connected」**。`fm1_ctrl_disconnect()` 清空队列并
   计数（`dropped_on_disconnect`）；设备快照整份标 `stale`，UI 显示未连接而不是陈旧值；模式**不变**，用户可手动
   切回独立。重连后重做初载（DESC → GET → TRACK_MIX → LIVE，5C-2），队列不从断点续发（未发编辑已丢弃）。
6b. **切回独立时队列非空**：`fm1_ctrl_flush()` 清空并计入 `dropped`（不是 `dropped_on_disconnect`）；在飞的那一条让它发完，但其结果**不**回写本地工程（与第 4 条一致）。
7. **切换入口**：console `SYNC MODE local|companion`、Device 页的按钮（5C-3）、键盘组合（5C-3，按 6 键层约定，
   实施时定）。三个入口调同一个动作函数（与 TAP/控件回调/键盘共用动作函数的既有纪律一致）。
   *（5C-3 Task 3 已落地：动作函数 `sloop_ui_set_mode`；键盘组合 = `Sym+enter`（A.5）；Device 页另有裸 ENTER 同动作。
   接入提示 = Device 页提示行 `FM-1 CONNECTED - TAP TO SWITCH`（LOCAL 且设备快照有效时出现；**该行文字本身可点**——它读起来就是一个动作，2026-12-04 用户点了它却以为已进入联动；仍只是入口，不自动切换，见第 2 条）。*

## 后果

- **`app_state_t` 增 `mode`**（`sloop_state`，5C-3）；`state_apply` 按模式分派，`sloop_state` 仍不含 USB/协议头
  （COMPANION 分支经注册的执行端回调或 `sync_req_t` 的纯数据接口出队，具体形状由 5C-3 定）。
- **模式切换的 5C-1 范围**：本任务只落 ADR 与 `fm1_ctrl` 队列内核；`mode`、切换动作、提示 UI、`SYNC MODE`
  命令与 Device 页按钮全部在 5C-3。
- **FM-1 接入提示是 UI 行为**，随 5C-3 的 Device 页按钮一起落地；在此之前接入仍然只影响只读投影。
- **`fm1_ctrl_disconnect()` 的语义由此定死**：清空 + 计数 + 之后的 ack/nack 一律忽略（无幽灵重试）；
  重连不做「续发」。
- **代价与风险**：
  - 断线后用户面对的是一个不能编辑的联动模式，必须手动切回（5C 规格 §7「若错代价：用户需手动切回」）。
    缓解：提示文案明确、Device 页按钮就在同一页。
  - 「冻结」= stop：切回后播放头在起点而不是离开时的位置（SLOOP 无 pause）。
  - 两个会话的分叉是刻意的：联动期间本地工程不跟随 FM-1；用户若期望「联动编辑回写本地」，需要的是导入/导出
    而不是调度器——不在本 ADR 范围，也未登记为需求。
- **被否决方案**：自动切换（D2）、双会话并行（D3）、切换即丢弃（D4）、断线自动切回（D5）。
- **验证**（5C-3 / 5C-4）：切换模式前后 `ENG SNAP` 与 `LIVEHASH` 符合本 ADR 第 3/4 条；断连 → 重连 → 初载恢复；
  接入后不确认提示 ⇒ 模式与播放态不变（`sync.sh` 场景清单，5C 规格 §5）。

## 附录 A：EditCmd → 编辑器协议映射表（5C-3 Task 0，2026-12-03）

> 放在本 ADR 而不是另开 ADR-015：映射是决策 D1「COMPANION ⇒ 翻译成请求入队」的直接后果，§后果 已把
> 「具体形状」留给 5C-3；模式语义只有这一份权威，ADR-015 留给新的架构决策。
> 来源：上游 `firmware/src/editor.c` / `editor_live.c` / `ui.c` / `project.c` / `core.h`（SLOOP 2.8.5，bac9c05）、
> `web/EDITOR_PROTOCOL.md`、Sloop Go 1.8.0 `proto/Requests.kt` / `device/DeviceController.kt` / `ui/LiveScreen.kt`。
> 数值为 2.8.5 的常量：`P_LEVEL`=0、`P_PAN`=39、`P_MUTE`=40、`P_E0`=63；`G_BPM`=0、`G_ENGSEL`=20、`G_DRLVL`=25（上游 `core.h:49-73`，镜像 `param_ids.h:53-54`）。

### A.1 被接管的编辑命令

| EditCmd | 请求（cmd + 7 位参数） | 回复 / 备注 | RELOAD push |
|---|---|---|---|
| `CMD_SET_PARAM{a=track,b=id,v}` | `TRACK_PARAM 31 [track, id, v14]`（Sloop Go 对 scope 0 的做法，proto ≥ 4；`track` 为设备选中轨时等价于 `SET 3 [0, id, v14]`） | `track, id, v14`（钳位后）。editor.c:1064-1081；`ed_known` 记为已知 ⇒ 不推 CHANGED/TRACK_CHANGED。回复的钳位值经 `fm1_sync_result` **回灌快照**（5D-0，按队列顺序；原 DI-80 已闭合） | 否 |
| `CMD_SET_PARAM_BATCH{a,p,n}` | n × 上条（保序；预置加载 / 参数页批量） | 同上 | 否 |
| `CMD_SET_GLOBAL{a=id,v}` / `CMD_SET_BPM{v}` | `SET 3 [1, id, v14]`（BPM = id `G_BPM`） | `1, id, v14`。editor.c:711-726；鼓轨电平 `G_DRLVL` 也走这里 | 否 |
| `CMD_SELECT_TRACK` / `CMD_SET_TRACK{a=track}` | `TRACK 27 [track]` | `sel, NTRK, 每轨(engine, preset, level v14, mute, armed), solo&15`。editor.c:967-982：`track_select` 后 `ed_shadow()`——**编辑器发起的选轨不推 RELOAD**，host 须自己重读新选中轨（`DUMP` / `TRACK_DUMP`）并刷新 p[] / sound 投影 | 否（设备侧选轨才推） |
| `CMD_MUTE{a=track}`（翻转） | `TRACK_MIX 28 [track, level v14, mute]`：level = 快照里该轨当前电平（鼓轨 = `G_DRLVL`），mute = !当前 | `track, level v14, mute`。editor.c:984-1004；绝对写、可重试。Sloop Go `setTrackMix` 同法（DeviceController.kt:601）；其 LiveScreen 另有 LIVE op 2 层 6 键 0..3 的翻转式 mute（切换型、不重试），本片不用 | 否 |
| `CMD_SOLO{a=track}`（翻转） | `LIVE 77 [2, 6, 4+track, 1]` 紧跟 `[2, 6, 4+track, 0]`（Sloop Go `liveTap(LAYER_GLO=6, KEY_SOLO=4+t)`，editor_live.c:41-43 → `layer_key`） | 回复 = 整份 LIVE（op + 49，偏移 9 = solos 掩码）。协议**没有 solo 掩码的绝对写**（`TRACK` 尾字节只读）；**切换型：只发一次、超时不重试**（EDITOR_PROTOCOL.md LIVE 节）；乐观 = 翻转快照 solos 位，真值以下次 LIVE/TRACK 为准 | 否 |
| `CMD_SET_ENGINE{a=track,v=engine}` | 设备选中轨：`SET 3 [1, G_ENGSEL=20, engine]`（editor.c:715「safe path」`set_engine`）；`a` ≠ 设备选中轨 ⇒ 先 `TRACK 27 [a]`（两条，Sloop Go `fm6EnableTrack` 同法） | `1, 20, v14`；只作用于选中轨，鼓轨无效（上游忽略） | **是**（`ed_eng(TSEL)` ≠ 影子） |
| `CMD_SET_PRESET{a=track,v=preset}` | `PRESET 8 [engine, preset]`（engine = 快照里该轨引擎；`a` 须为设备选中轨，否则先 TRACK） | `engine, preset`。editor.c:767-776：引擎不同先 `set_engine` 再 `apply_preset` | **是**（`apply_preset_to`：`if (t == TSEL) sync_reload = 1`，ui.c:641） |

RELOAD 的来源（`sync_reload = 1` 或 `ed_eng/preset/sel` 变化，editor.c:311）：选中轨的预置应用、引擎变化、
project load（project.c:668）、section 场景应用（arranger_scene.c:44/71）、LIVE op 8 pattern（editor_live.c:108）、
BK commit（editor.c:642）、undo/redo（ui.c:283）、**设备侧**选轨。

**编辑器自身的写不产生 push**（spec §3.4 成立，Tab5 不需要回环去重）：`SET` 写影子 `ed_w.v`（editor.c:722）；
`TRACK_PARAM` / `TRACK_MIX` 走 `ed_known()`（editor.c:289-300，含非选中轨的 `tv`）、鼓轨电平写 `G_DRLVL` 影子
（editor.c:995）；`STEP_SET` / `LOCK_SET` / `MICRO_SET` / `FILL_SET` 同理（editor.c:763/1121/1150/1173）。

### A.2 本片不接管的命令（COMPANION 下经执行端回 false ⇒ 拒绝并提示）

> 5D-1a Task 4（2026-12-05）起走带与步编辑已接管——映射见 **A.8**；5D-1b Task 5（2026-12-05）起 pattern 工具 / REC /
> FILL / section / chain / SONG 也已接管——映射与依据见 **A.9**；本表只列仍被拒绝的。

| 类 | 命令 | 为什么不映射 |
|---|---|---|
| 本地发声 | `CMD_NOTE_ON/OFF`、`CMD_DRUM_HIT`、`CMD_DSYN_AUDITION` | 编辑器协议没有音符下发（音符走原始 USB-MIDI，5D-2）。联动模式本地引擎不得出声（ADR 第 1 条）。（`CMD_PLAY/STOP/PLAY_BUTTON` 已接管：A.8） |
| 音序 | `CMD_SECTION_ERASE`、`CMD_REC_CONFIG`、`CMD_STEP_EDIT` 的 SPAN / NOTE_MOVE / NOTE_COPY、`CMD_TOOLS` | `SECTION_ERASE`：协议 v12 的 LIVE 没有「擦除 section」动作（SAVE 层只有装载 1..4 / 存入 5..8），不发明协议写 ⇒ 拒绝。`REC_CONFIG`：5D-2 Task 5 起在 TOOLS 页有控件（COMPANION 画禁用底 + `LOCAL ONLY`），执行端仍无映射；`CMD_SONG_SET` 自 5D-3 Task 1 起由执行端走 BK_LIST(1)（整对象 CRC）→ BK_GET(1) → 改 48..83 → CRC32 → BK_PUT(1) → 重读，不再拒绝。多步的 STEP_EDIT 改一串 TIE 步，仍拒绝——卷帘的点按 / 手势 5D-1b 起走音符模型 + 整步写（`CMD_STEP_WRITE`），SPAN / NOTE_MOVE / NOTE_COPY 这三个 op 本身没有映射（DI-93）。`CMD_PATTERN`（全部六个 op）、`CMD_REC_TOGGLE`、`CMD_FILL_CONTROL`、section LOAD / STORE / REQUEST、`CMD_CHAIN_*`、`CMD_SONG_MODE` / `CMD_SONG_REC` 已接管：A.9；其余音序命令：A.8 |
| 声音设计面 | `CMD_DSYN_*`、`CMD_FM6_SET`、`CMD_SAMPLE_ERASE` | 协议有 `DSYN_*`/`FM6_*`/`SMP_*`，不在本阶段范围（ADR-011 的对象与设备侧不同步） |
| 本地存储 | `CMD_PROJECT_*`、`CMD_PRESET_STORE/LOAD/ERASE`、`CMD_BANK_*` | 作用对象是 Tab5 的 flash；`PROJECT`/`UP_*`/`BK_*` 作用于设备 flash，不在本片 |

**不经执行端、两模式都照常本地处理**（Tab5 设置/UI/诊断，不是 FM-1 会话编辑）：`CMD_SETTINGS_SET`（Tab5 settings 对象；5C-3 Task 2 裁定：联动下仍须可调屏幕与设备设置）、`CMD_SET_WINDOW`（UI 局部态）、
`CMD_SYS_BRIGHT/VOLUME/OUTPUT`（Tab5 平台 HAL）、`CMD_SELFTEST_RUN`（诊断请求邮箱）。

### A.3 `state_apply` 与调用方

**5D-1a 补充**：以**本地引擎快照**为底做读-改-写的入口（TRANSPORT 页的
LVL / RAT / MICRO / SPAN / SLIDE）走 `state_apply_local_based()`——它们读的是联动下冻结的本地步，拿去下发会用本地
数据覆盖设备，所以联动下恒拒绝（与「没有映射」同一出口），LOCAL 下就是 `state_apply`。以设备步为底的 Sequencer 页（读 view 步读口）
与 console `SEQ APPLY` 走普通 `state_apply`。**5D-1b 修订**：旧 STEP 页及其步工具 / EDIT 层擦音已退役（两者改走 view 读口 + `state_apply`），只剩 TRANSPORT 页；**5D-2 Task 6 修订**：TRANSPORT 页也退役，`state_apply_local_based()` 暂无产品调用方（接口与 host 用例保留）。

`state_apply`（`sloop_state/src/cmd.c`）= `state_lock` → `switch (cmd->type)`（每个 handler 直接调
`sloop_core_*` / `sloop_store_*` / HAL）→ `sloop_store_note_activity` → `state_unlock`。调用方三类，没有函数指针
引用它（改返回类型不破坏调用点）：input 任务（`sloop_ui/src/input.c` 键盘动作）、LVGL 回调（`page_*.c` 的
TAP / 按钮，14 个文件）、console（`param_command` ×4、`ui_command`、`seq_command`、`smp_command`、
`dsyn_command`）。console 的 `SEQ` / `STORE` / `ENG` 直调诊断**不经过** `state_apply`，联动模式下仍是本地
诊断面（文档口径，不拦截）：它们改的是冻结的本地会话（引擎/存储/HAL），不是 FM-1；其中 `STORE` 会落 Tab5
flash、`ENG` 会动本地引擎，切回 LOCAL 时**以切换那一刻的恢复写回为准**（A.6 的 mute/solo/选中轨 + 解除静音），
本地会话里这些诊断留下的修改照常保留。

### A.4 页面读值路径（Task 3 改向设备快照的清单）

- `page_mixer.c`：`level_of`（`core.trk[k].level` + `g[G_DRLVL]`）、`level_now` / `sloop_ui_mixer_level`
  （`state_read_p/g`、`core.trk[k].level`）、`st.core.trk[k].mute/solo`。
- `page_sound.c`：槽值 `state_read_p / state_read_g`（`sound_slot_cmd` 回读与键盘 ±）；布局锚点
  `state_selected_track / state_selected_engine`（引擎变了要重排卡片，联动下须跟随设备 RELOAD）；
  `st->p[L_P_ITYPE/ESYNC/E0..7]`；描述符与锁定态 `sloop_core_desc_track_live(track, id)`（按**该轨引擎**取表）。
- `page_params.c`：同上 + `st->p[PARAM_ENGINE_BASE…]`、`state_read_sound`；`page_sound_picker.c`：
  `state_read_sound` + `state_read_p(KIT_PARAM)`；`page_play.c`：`core.trk[k].level`。

### A.5 键盘落点（Task 3 已按此实施）

四个层键里 **FX 层（Sym）在 `input_map.h` 零绑定**（`:153` 只有层键本身；27 垫留给阶段 4 的 Sym+字母）。
建议 `Sym + enter`（`K_SYM 0x30` + `K_ENTER 0x3D`，`APP_LAYER_FX`）= 任意页切换模式；DEVICE 页的裸 ENTER =
同一动作函数（沿用 ENTER「本页主动作」惯例：FILE/SONG = LOAD、SEQUENCER = 光标格切位 / 加删音——旧 STEP 页的鼓 lane 切换已随页面退役）。`enter` 在其它层无绑定，
`knob-test.sh` 的「同一 (键, 层) 至多一条」门禁仍成立；`KEY 0x30 down` + `KEY 0x3D down/up` 可注入。

### A.6 状态层的落地形状（5C-3 Task 1，2026-12-03）

- `app_state_t.mode`（`app_mode_t`，默认 LOCAL）+ `state_set_executor(fn, user)`（`main.c` 注入；`sloop_state` 不含
  USB/协议头）+ `state_apply` 改回 `bool`：COMPANION 下命令**先**交执行端，回 true = 已接管（本地不写），回 false /
  未注册 = 拒绝（本地也不写，`app_state_t.edit_rejected/_type` 置位，下一次被应用的命令清零）。LOCAL 行为不变。
  既有调用点都忽略返回值，源码不改。`CMD_SETTINGS_SET` / `CMD_SET_WINDOW` / `CMD_SYS_*` / `CMD_SELFTEST_RUN` 不经执行端、两模式都本地处理（Task 2 裁定）。
- 冻结（LOCAL → COMPANION）：记录 `{was_playing, selected_track, mute[4], solo[4]}` ← 投影；`sloop_core_output_mute(true)`；
  `sloop_core_play(false)`（停止态也发——取消可能待消费的启动请求，保证 `ENG SNAP playing` 在联动期间恒 0；上游 STOP
  路径顺带清 REC arm，属运行期状态、不进 LIVEHASH）。
- **静音原语是新增的 `sloop_core_output_mute()`**（渲染照常跑引擎，只在出口清零输出块）：逐轨 `P_MUTE` 在
  `proj_capture`（project.c:473-474 遍历全部 p[]）里 ⇒ 用它静音会让联动期间 `LIVEHASH` 变化，违反本 ADR 第 3 条；
  codec mute 会被存储擦写的 unmute 解掉，且 5E 的 FM-1 音频走同一 codec。
- 恢复（COMPANION → LOCAL）：记录里的 mute/solo/选中轨经 `sloop_core_set_mute/set_solo/select` 写回（正常情况下与
  引擎现值相同 ⇒ LIVEHASH 不变；恢复以切换那一刻为准，不依赖「期间没人碰引擎」），解除静音，走带保持停止。
  同模式重复与越界值 = 空操作。
- host 单测 `state-test.sh` 56/56（+7）；host 上没有 `sloop_store_live_hash`，用 `sloop_core_read` + `read_params`
  的「ENG SNAP 视图」逐字节比对替代 LIVEHASH——设备上的 `STORE LIVEHASH` 门禁留给 Task 2/4 的 `SYNC MODE` 场景。

### A.7 页面读值的落地形状（5C-3 Task 3，2026-12-03）

- **一个分叉点**：`sloop_ui/src/view.{h,c}`。`sloop_ui_view_copy(st)` = 状态层副本 + 执行端视图——COMPANION 且设备快照
  可用时把 A.4 列出的全部字段（选中轨、四轨 engine/preset/level/mute/solo、`p[]`、`g[]`、BPM、sound 块、走带 `playing`）
  用 `fm1_state` 快照覆盖进副本，页面代码不出现 mode 判断；`ui.c` 每拍与各页的 refresh 都走它，所以快照的 push / 重载 / 乐观更新自然驱动重画。
  快照不可用（未连接 / 初载失败）⇒ 副本原样：页面显示冻结的本地会话值而不是陈旧设备值（第 6 条），提示行给出「未连接」。
- **走带**：`playing` 只读覆盖自 LIVE flags 的 bit0（playing）/ bit1（play asked）——Live 页工具条 PLAY 的实色
  因此显示 FM-1 的状态（原 TRANSPORT 页的 `PLAYING/STOPPED`，5D-2 Task 6 随页退役），不写任何状态。**5D-1a 订正**：播放头取 LIVE 快照里每轨的实时步号（`sloop_ui_view_copy` 把 `live.step[]` 覆盖进
  `core.step_pos[]`，Sequencer 页据此画播放头列；粒度受 LIVE 轮询限制，DI-78 的 8 Hz 播放态读数仍是操作员项）。
  `STEP_CHANGED` 仍只计数，不带步内容（单步刷新在步数据区）。
- **窄读**（点击 / 键盘路径不持整份副本）：`sloop_ui_param_value / global_value / selected_track / selected_engine /
  track_level / read_sound / desc_track`，LOCAL 转调状态层窄读（行为不变），COMPANION 取快照副本。
- **描述符**：成员表仍是本地 `sound_layout` / `page_layout`；`P_E0..P_E7` 的描述符按**设备该轨的引擎**取（本地引擎可能不同，
  锁定规则与标签都要跟设备），鼓轨 `P_E0` = kit。**已知近似**：TP[]/INSERT/ENV SYNC 与引擎 `desc` 钩子的动态标签仍取本地轨的
  ITYPE/ESYNC/引擎槽值（上游 `track_desc()` 读 `track_t`，Tab5 侧没有设备轨的结构体）——设备的 ITYPE/ESYNC 与本地不同时，
  P_IA..P_IC / ATK·DEC·REL 的标签可能不符；可锁性与引擎槽不受影响。
- **拒绝提示**：SOUND 提示/读数行显示 `NOT AVAILABLE IN COMPANION`（A.2 的命令被拒——含原 TRANSPORT 页工具区（5D-2 Task 6 退役）与 console 的
  未映射命令，`seq.sh` ⑤）或 `FM-1 NOT CONNECTED`（快照 stale）。**5D-1b 补充**：Sequencer 页自己的写路径另有页内提示
  （控制条第二行右侧，`UI_ERROR`：`STEP EDIT: NOT SENT` / `…: FM-1 NOT CONNECTED` / `STOP FIRST` /
  `NO ROOM IN NOTE TABLE`……，`page_seq_hint_reject`）；SONG 等其余页仍没有页面级提示——留给 5D-2。
- **编辑器发起的选轨不触发 RELOAD**（A.1）：快照四轨的参数在初载时都已 TRACK_DUMP 过，之后由 push 维护，所以 Tab5 不在选轨后
  重载；设备侧改变参数的事件都推 RELOAD/CHANGED。

### A.8 音序映射与 Now / Late / SEND（5D-1a Task 4，2026-12-05）

> 规格 `docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md` §3.4 / §3.5 / §3.7。实现：`fm1_sync.c`（翻译）、
> `main.c`（执行端编排）、`fm1_state/src/fm1_draft.c`（草稿仓，纯 C）、`fm1_state_task.c`（Now/Late 开关与草稿的串行化访问）。

**映射表**（原 A.2「音序 / 本地发声」两行里已接管的命令）：

| EditCmd | 请求（cmd + 7 位参数） | 读 / 备注 |
|---|---|---|
| `CMD_TOGGLE_STEP` / `CMD_ERASE_NOTE` / `CMD_STEP_EDIT`（NOTE_DEL·LVL·RAT·SLIDE·CLEAR） | `TRACK_STEP 30 [track, idx, n, note0..3, time, flags, vel, lvl, hi, rat]`（写，载荷 `edp_step_t`）。**5D-1b 现状**：页面上只剩 EDIT 层 Aa+a–g 擦除（`CMD_ERASE_NOTE`）与 console `SEQ APPLY TOGGLE` 还走这一行；旧 STEP 页的步工具已退役，TRANSPORT 页的 STEP_EDIT 在联动下被拒（`state_apply_local_based`） | **读 = 步数据源**（设备选中轨的步数据区，或 Late 草稿），不用本地引擎的步。开着的步关掉 / CLEAR = 写一个休止步，不动该步的锁·微调·填充（与 LOCAL 的 console `TOGGLE` / `STEPEDIT … CLEAR` 所走 `SEQ_STEP_CLEAR` 的连锁清锁不同；页面的卷帘点删自 5D-1b 起两模式同为整步写休止，DI-93） |
| `CMD_STEP_WRITE{a=track, p=批次, n=1..64}`（5D-1b Task 2） | 每条变化步一条 `TRACK_STEP 30`，整批**一组**入队（`fm1_ctrl_task_enqueue_group` 先对整组预检容量 + 载荷池，被拒 ⇒ 一条都不下发、步数据区不动）；Late：逐条写草稿、不入队 | 整步已在命令里，**不读设备步**。Sequencer 页卷帘的全部写路径（点按加删 / 拖动·群移·拷贝拖 / Q / ±12 / 步编辑对话框）= 现读整轨 → `seq_notes` 纯表操作 → 变化步打包成**一条**命令；console `SEQ APPLY STEPWRITE` 是一条一步的批 |
| `CMD_DRUM_STEP_WRITE{b=step, p=sloop_dstep_t}` | `DRUM_STEP 33 [idx, on 3, lvl 5, rat 5]`（整步替换） | **信任 `cmd.p`**：页面已经 view 步读口以设备步为底做过读-改-写，命令里没有「改了哪个 lane」，执行端重读也无从合并；只借步数据源校验「该轨是鼓轨」与步号。读-改-写窗口同 LOCAL（DI-85） |
| `CMD_SET_MICRO` / `CMD_SET_FILL` / `CMD_FILL_STEP` | `MICRO_SET 40` / `FILL_SET 42` | 两种模式都**立即**发送（不进草稿）；值域先校验（−32..31 / 0..3）；回执的钳位回显回灌 |
| `CMD_LOCK_SET` / `CMD_LOCK_DEL` / `CMD_LOCK_FOCUS` | `LOCK_SET 38 [track, step, param[, v14]]`（无值 = 删锁） | rc 3 ⇒ `seq_status=FULL`、2 ⇒ `INVALID`、0 ⇒ `OK`（`fm1_sync_lock_rc_status`；回执回调持 `fm1_ctrl` 互斥量、不得取状态锁——只存原子槽，下一拍经 `state_link_t.seq_status_rc` 交付，5D-1a 评审 I1）；rc 0 ⇒ 重读 extras。`LOCK_FOCUS` 的锁值 = 设备快照里**该轨**该参数的现值；解锁不看锁表直接发删锁（没有本地的 NO LOCK）。`param == P_COUNT`（本地 = 清该步全部锁）设备不接受 ⇒ 不翻译 |
| `CMD_PLAY` / `CMD_STOP` / `CMD_PLAY_BUTTON` | `LIVE op 1 [1]` / `[0]` / `[2]`（play / stop / 同面板 PLAY 键），`NO_RETRY` | PLAY_BUTTON 松开沿由执行端直接接管、不发请求；回复是整份 LIVE 状态（`fm1_sync_result` 回灌，`playing` 由此跟随） |
| `CMD_PATTERN{a=track, b=SEQ_PATTERN_CLEAR}` | LEN 内**非空**的步各一条空步写（Sloop Go `clearPattern`） | Late 下只清草稿；本来全空 ⇒ 无事可做 |

**仍拒绝**（A.2）：`CMD_STEP_EDIT` 的 SPAN / NOTE_MOVE / NOTE_COPY、`CMD_REC_CONFIG`、`CMD_SECTION_ERASE`、
`CMD_TOOLS`、`CMD_NOTE_ON/OFF`、`CMD_DRUM_HIT`。`CMD_SONG_SET` 自 5D-3 起由执行端走 BK 工作流。**5D-1b Task 5 订正**：`CMD_PATTERN` 的 rotate / length / transpose / undo / redo、
`CMD_REC_*`、`CMD_FILL_CONTROL`、section / chain / `CMD_SONG_MODE`·`SONG_REC` 自 A.9 起已接管，不再在本表。

**执行端分派**（`main.c` 的 `companion_executor`，5D-1b 现状；快照不可用或 stale ⇒ 一律拒绝）：
`CMD_PLAY_BUTTON` 松开沿直接受理 → `CMD_SONG_SET`（登记 `fm1_state_task_song_request_write`，BK 异步工作流）→ `CMD_SEQ_STORE`（`exec_store`）/ `CMD_SEQ_SEND`（`exec_send_cmd`，含 SEND ALL 与单轨丢弃）→
步命令（`fm1_sync_is_step_cmd`：TOGGLE_STEP / ERASE_NOTE / STEP_EDIT / STEP_WRITE / DRUM_STEP_WRITE，`exec_step_edit`）→
`CMD_PATTERN` CLEAR（`exec_pattern_clear`）→ 本地态 / 同模式 SONG_MODE（`fm1_sync_accepted_silent`，受理不发）→
`CMD_CHAIN_COMMIT` n ≥ 1（`fm1_sync_chain_xlate`，op 9 载荷）→ 其余 `fm1_sync_xlate`（0 条 = 拒绝）。

**状态层配合**（字段约定见 `sloop_state.h`）：执行端读不到状态层的页内上下文，所以联动下 `state_apply` 把它们展开进交给执行端的
**命令副本**（调用方的命令不改）——`TOGGLE_STEP.v = last_note`、`FILL_STEP.a/b = 焦点轨/绝对步`、`LOCK_FOCUS.a/b/n/v =
焦点轨/绝对步/last_param/加锁或解锁`；不成立 ⇒ 轨号 `0xFF`，按越界拒绝。被接管的音序命令把 `seq_status` 写成 OK（= 已受理）。
新增 `CMD_SEQ_STORE{a=0 Now | 1 Late | 2 丢弃全部草稿并回 Now}` 与 `CMD_SEQ_SEND{a=轨 | APP_STATE_SEQ_SEND_ALL}`（LOCAL 下无动作）。
原 TRANSPORT 页的步编辑（旧 STEP 页 5D-1b 已退役；该页 5D-2 Task 6 退役）以本地冻结快照为底 ⇒ `state_apply_local_based()`（A.3），联动下恒拒绝，并把音序命令的 `seq_status` 写成 BLOCKED（5D-1a 评审 M6：上一次 SEQ 编辑的 OK 不得留给这次回显）。

**Now / Late / SEND**（规格 §3.5；真值在 `fm1_state` 的 `fm1_draft_t`，页面只留绘制镜像）：
- **Now**（控制条 LIVE）：步编辑一条写请求入队 + 步数据区乐观更新（请求值当回显回灌；回执的读回值覆盖；失败回执 ⇒ `fm1_state_task_step_refresh` 重读该步，乐观值不留作下一次整步写的底——5D-1a 评审 M1）。
- **Late**（控制条 STORE）：步编辑只写**该轨的 RAM 草稿**（每轨 64 步，PSRAM；第一次写从步数据源播种），不入队；view 的步读口
  对有草稿的轨返回草稿；Late 且该轨有草稿 ⇒ `STEP_CHANGED` 不触发重读（丢弃草稿时整轨重读一次）。
  播种要求步数据区**正是该轨**的（`fm1_draft.c` 的 `seed()`；步数据区只装载设备选中轨）⇒ 对非设备选中轨的 Late 写
  须先让该轨成为设备选中轨，否则执行端拒绝（`applied=0`）——`sync.sh` ⑩k 的 SEND ALL 与 `step_edit.sh` ⑥c 的轨 1 草稿都先选轨。micro / fill / lock 立即发送。
- **SEND**（Store 下出现）：选中轨的草稿整份 **nstep 条按步号**一组入队——整组预检（容量 + 载荷池）、一条不合并；成功 ⇒ 步数据区
  按草稿乐观回灌、丢弃草稿；预检没过 ⇒ 草稿原样保留（池被别的带载荷请求占满时会被拒，再按即可）。**载荷池 = 四轨 × NSTEP = 256 块**（PSRAM 64 KB；
  2026-12-05 Task 5 评审 Critical 起：原 64 块只够一组，SEND ALL 发了第一轨、第二组必被整组拒而停在 Store——DI-86 按其
  方案 (b) 扩到覆盖全部四轨后删除）。
  `SEND ALL` = 有草稿的轨按轨号依次各发一组。
- Store → Live 且有草稿 ⇒ 页内模态对话框 `SEND ALL / DISCARD / CANCEL`（焦点默认 CANCEL；←/→ + ENTER 可操作；
  对键盘同样模态——`input.c` 的 `dispatch` 闸吞掉 SEL / 空格 / Sym+enter 等，esc = CANCEL）。对话框的前提是 COMPANION
  的 Late：断线 / 切回 Now / 换到 LOCAL ⇒ 下一拍关闭，选项函数在 COMPANION 之外回 `local_only`（5D-1a 评审 M4）。
  SEND ALL 部分失败（前面的轨已发出、后面某一轨被载荷池拒）⇒ 页面点名剩余的轨（评审 M5）。
  DISCARD = 丢弃草稿回 Now + 步数据区整轨重读（`SEQ APPLY MODE 2` 同一动作）。**单轨重载确认里的 DISCARD 不同**（A.9 末段）：
  只丢那一轨的草稿、留在 Late，并置整轨重读以补上草稿期间忽略的步 push。**断链 ⇒ 草稿全丢、回 Now。** Late 下对本来就空的图案 CLEAR 不留
  幻影草稿（评审 M2）。

**自源 RELOAD**：本片用到的 `LIVE op 1` 不置 `sync_reload`（editor_live.c：只有 op 8 置），步写 / 锁写也不推 push ⇒
`fm1_state_task_mark_self_reload()` 在 5D-1a 仍无调用方（5D-1b Task 5 起由 op 8 组调用，见 A.9）。

### A.9 transport / section / chain / song / pattern 的联动映射（5D-1b Task 5，2026-12-05）

**协议依据**（`third_party/sloop-fm1/web/EDITOR_PROTOCOL.md`「v12: LIVE」，SLOOP 2.8.5 原文摘录）：

> `op [args]`，every reply is `op` followed by the live state. Each op runs the code of the FM-1's own buttons.
> | 2 | layer, white key 0..15, down 1 / up 0 | a key of a layer, as the layer's button held + that key (`ui_layers.c layer_key`): layer 6 GLO (keys 1..4 mute, 5..8 solo, **9 fill while held, 10 fill the next bar**, 16 tap tempo), 7 SAVE (**1..4 play A..D on the next bar or, stopped, load it; 5..8 store the loop, a used section only on a second press within 3 s**; **13 loop / song; 14 SONG REC**), 5 SEL (the song's key) |
> | 4 | — | REC, as the REC button (`rec_toggle`) |
> | 5 | 0 undo / 1 redo | as EDIT + OCT− / OCT+ |
> | 8 | track, tool (0 shift, 1 length, 2 transpose), 1 up / 0 down | the pattern, as EDIT + KNOB 1..3 (`pattern_rotate`, `pattern_length` ×2 / ½, `pattern_transpose`): each one undo |
> | 9 | n, then n sections 0..3 (n ≤ 8; 0: the chain stops) | a chain, as SAVE + several keys (`chain_release`): the first is asked for the next bar, each plays its bars, looped. Only while playing; an empty section refuses it |
> Requests that toggle (op 2's mute, solo, fill bar…) are sent once, never repeated on a timeout.

上游处理（`firmware/src/editor_live.c`）：case 2 `layer_key(a[1], key_of_white(a[2]), a[3] & 1u)`——**请求里的白键号 = 协议键号 − 1**
（`ui_layers.c layer_key` 的 LY_SONG 分支：`w < 4` 装载 / 播放中排队、`w < 8` 存入、`w == 12` loop / song、`w == 13` SONG REC；
LY_MIX：`w == 8` `fill_held = 1`、`w == 9` `fill_arm` 翻转）；case 8 `d = a[3] & 1 ? 1 : -1` 后 `pattern_*(&trk[a[1]], d)` 并
`sync_reload = 1`；case 9 `chain_n = 0`（n = 0）或 `song.playing && !arrangement_clock.running` 且每个 section 都已存 ⇒ 安装
chain、首项 `live_req`，否则 `ui_message("EMPTY SECTION")`。`editor.c ed_sync` 每 5 ms 至多推一条 RELOAD（`sync_reload` 置位时）。

**映射表**（`fm1_sync.c`，全部经 `fm1_sync_xlate` / `fm1_sync_chain_xlate`，整组入队）：

| EditCmd | 请求 | flags |
|---|---|---|
| `SECTION_LOAD` / `SECTION_REQUEST` a=slot | `LIVE`（op 2）`[7, slot, 1]` 按下 + `[7, slot, 0]` 松开（协议键 1..4）：播放中 = 下一小节、停止 = 立即装载——与本地 REQUEST / LOAD 的分工同义 | `NO_RETRY` |
| `SECTION_STORE` a=slot | 同上，白键 `4 + slot`（协议键 5..8） | `NO_RETRY` |
| `SECTION_ERASE` | 拒绝（xlate 回 0；协议无等价动作） | — |
| `CHAIN_BEGIN` | 本地态、无请求，受理（`fm1_sync_accepted_silent`） | — |
| `CHAIN_CANCEL` / `CHAIN_COMMIT` n == 0 | 设备**有链**（LIVE `chain_n > 0`）⇒ 一条 `LIVE_OP`（op 9）`[9, 0]`；没有链 ⇒ 无请求、受理。**控制器裁决（Task 5 评审，覆盖 brief 的「n == 0 ⇒ 无请求」）**：上游 `editor_live.c` case 9 对 n = 0 就是 `if (a[1] == 0u) { chain_n = 0; }`——不动 `live_req`，排队的 section 保留，正是本地「清 chain、保留已排队 section」的语义；不发的话 Tab5 起的链在 Tab5 侧停不掉 | `NO_RETRY` |
| `CHAIN_COMMIT`（任意 n） | **先过 `fm1_sync_chain_commit_allowed`**：LIVE `PLAYING=1` 且 `SONG_PLAYS=0`（同 LOCAL 的 `!song.playing || arrangement_clock.running ⇒ NOT_ALLOWED`），否则拒绝、不入队，页面保留链并显示拒绝提示。受理后 n ≥ 1 = `LIVE_OP`（op 9）`[9, n, s1..sn]`，参数最多 9 个放不进 `arg[3]` ⇒ 载荷；任一 section > 3 / n > 8 / p 空 ⇒ 拒绝 | `NO_RETRY` |
| `CMD_SONG_MODE` a | 请求模式 ≠ 设备现行模式（LIVE 状态位 2）⇒ `[7, 12, 1]` + 松开（协议键 13，翻转键）；相同 ⇒ 无请求、受理 | `NO_RETRY` |
| `CMD_SONG_REC` | `[7, 13, 1]` + 松开（协议键 14） | `NO_RETRY` |
| `CMD_REC_TOGGLE` | `LIVE_OP` op 4、无参 | `NO_RETRY` |
| `CMD_FILL_CONTROL` a, b | b = 1 ⇒ `[6, 9, 1]`（协议键 10：翻转 `fill_arm`；键 10 松开在设备上是空操作，不发）；b = 0 ⇒ `[6, 8, a]`（协议键 9：保持电平，按下 / 松开各一条）；a / b > 1 拒绝 | 键 10：`NO_RETRY`；**键 9 可重试**（松开幂等，丢了会让设备的 `fill_held` 锁死） |
| `CMD_PATTERN` ROTATE / LENGTH | 各一条 `LIVE_OP` op 8 `[t, 0|1, arg > 0]`；arg == 0 拒绝 | `NO_RETRY` |
| `CMD_PATTERN` TRANSPOSE v | 鼓轨拒绝；否则 |v| 条 `[t, 2, v > 0]`（每半音一条，Sloop Go 同此） | `NO_RETRY` |
| `CMD_PATTERN` UNDO / REDO | `LIVE_OP` op 5 `[0]` / `[1]` | `NO_RETRY` |
| `CMD_PATTERN` CLEAR | 不变：CLEAR 由执行端用步数据另建空步写（A.8） | — |
| `CMD_SONG_SET` | 5D-3 起：`fm1_state_task_song_request_write` 登记到 `fm1_song` 的异步状态机（`fm1_state_task` 工作壳串行执行）：BK_LIST(1)（取整对象 CRC32）→ BK_GET(1)（≤256B/块，读完先核 CRC 再解码/读-改-写，fail closed）→ 改 48..83 → BK_PUT(1) 的 begin/data/commit → 重读后发布生效副本。同一时刻至多一个会话，**busy = phase ≠ IDLE**（读刷新与写都算，刷新期间 `start_write` 同样拒绝）；忙 / 链路失败拒绝，rc 3 = 走带中（页面 `STOP FIRST`）。未提交写可取消（rc `0xFE`；commit 已发出或提交后重读时让它完成），断链 / 离开 COMPANION 丢弃未提交写 | LIST 与 commit `NO_RETRY` + 5 s；GET / begin / data / abort 1.5 s（begin/data 单次重试） |

**5D-2 Task 5（UI 归置，不改映射）**：pattern 工具 ROT / LEN ×2÷2 / UNDO / REDO 的控件从 TRANSPORT 并入 Sequencer
第二行（`SLOOP_SEQ_BTN_ROT..REDO`，两轨型都有；一条 `CMD_PATTERN`，A.9 上表照旧）。REC 配置 QNT / MODE / START
的控件归置 TOOLS（`CMD_REC_CONFIG` 仍是 `LOCAL only`：A.2 的拒绝规则不变，页面在 COMPANION 下画禁用底 + `LOCAL ONLY`
标题，点按回 `ERR rejected`）。

实际受理的命令（含通过走带前提的 `CHAIN_COMMIT`、其余 `CHAIN_*`、`SONG_MODE`、`SONG_REC`、`REC_TOGGLE`、`FILL_CONTROL`、
`SECTION_STORE/LOAD/REQUEST`）同 A.8 写 `seq_status = OK`；执行端拒绝仍映射为 BLOCKED。

**5D-2 完成（2026-12-07）**：LIVE op 1–12 全部有映射——op 1（`CMD_PLAY/STOP/PLAY_BUTTON`）、op 2 层键（A.9 上表的
section/song/rec/fill/mute/solo）、op 3 `CMD_LIVE_FX`、op 4 `CMD_REC_TOGGLE`、op 5 `CMD_PATTERN` undo/redo、op 6
`CMD_LIVE_ROLL`、op 7 `CMD_LIVE_ERASE`、op 8 `CMD_PATTERN` 其余、op 9 `CHAIN_*`、op 10 `CMD_LIVE_THROW`、op 11
`CMD_MASTER`、op 12 `CMD_DRUM_TUNE/DECAY`（op 6/7/12 无 UI，上游 Live 也没有）。演奏音符走 **原始 MIDI**、不经 SysEx：
`SYNC_REQ_NOTE`（无回复、fire-and-forget、队满丢新计 `note_dropped`）由 `fm1_ctrl` 工作线程发 `usb_fm1_send_note`。
punch 三层编码：线上（协议）效果 + 1、0 = 无；解码字段（`ENG LIVE`/`SYNC LIVE`）−1 = 无、0..26；页接口
`sloop_ui_live_punch()` 0 = 无、1..27。演奏的通道/DR MAP 取上游默认、不读设备（DI-107）；丢 note-off 的风险见 DI-108。

**自源 RELOAD（两级窗，纯函数 `fm1_state_self_reload_take_ext`）**：op 8 组入队成功后执行端**每条请求调一次**
`fm1_state_task_mark_self_reload()`——一条 op 8 至多推一条 RELOAD（上游 `ed_sync` 一个 5 ms tick 只推一条，两条 op 8 可能
合并成一条 push）。第一条 RELOAD 由主标记接（单发、`FM1_STATE_SELF_RELOAD_MS` 5 s），同组后续各条由信用计数接、
**只在 `FM1_STATE_SELF_EXTRA_MS`（300 ms）短窗内有效**：请求毫秒级完成，合并的 push 或超时丢弃的 op 8 留下的信用过了短窗
就作废，不会吞掉 5 s 内真实的外部 RELOAD（那会漏置 `base_changed`、漏做参数重载）。自源的 RELOAD 只重读步、不重做
10 请求初载；其余按外源处理。

**SEND 的 a**（`fm1_sync_send_action`，纯判定）：0..3 单轨、`0xFF` SEND ALL、`0x80 | 轨` 丢弃单轨——`0xFF` 先于标签位匹配
（Task 5 评审 Critical：曾先判 `a & 0x80`，SEND ALL 被当成「丢弃轨 0x7F」而一条都没发）。

**STORE 到已用过的 section（已知差异）**：面板上按一次只武装（`AGAIN: B`），3 s 内再按一次才存入——协议没有「确认」
写法，不发明 ⇒ 一个 `SECTION_STORE` 命令 = 按一次；已用槽要真正存入须 3 s 内再发一次（新槽一次即存）。武装态不在 LIVE
状态的 50 字节里（只有 `stored` 位图与 50 字节状态里的其余字段），Tab5 侧无从得知「这次存没存」：新槽看 `stored` 位置位，
已用槽位图不变。两条 key 请求的 LIVE 回复都会回灌快照。

**SEND 前的重载确认（草稿基底已变）**：`fm1_draft_track_t.base_changed`——外源 RELOAD push 落下（`on_push`，非自源）⇒
**每条有草稿的轨**置位（RELOAD 是设备整份状态重载：载入 section / 面板上换预置改的是全部轨的图案，不只是 push 带的选中轨）；
自源的 op 8 作用在有草稿的轨上 ⇒ 该轨置位（`fm1_state_task_draft_mark_stale`）。清除：SEND 成功后的 `draft_drop`、
`fm1_drafts_discard`（= init）、单轨 `draft_discard`——草稿整条清零。Sequencer 页：单轨 SEND 遇带标记的轨 ⇒ 模态对话框
`SEQ_DLG_RELOAD_SEND`（`DEVICE RELOADED SINCE THE DRAFT` + `SEND OVERWRITES THE RELOADED PATTERN`，选项
SEND / DISCARD / CANCEL；同一套几何、焦点在 CANCEL、esc = CANCEL、切回 Now / 断线 / LOCAL 关闭）；Store → Live 时带标记的
草稿只问一次（标题换成重载说明，选项同 SEND ALL / DISCARD / CANCEL）。`SYNC DRAFT … reload=0x<mask>`、`SYNC SIMRELOAD <track>`
（喂一条外源 RELOAD push；不带选中轨字节，不改设备选中轨与快照 `live.sel`）是设备观测口。设备核对另见 `step_edit.sh` ⑥c
（2026-12-06，`d893a23`：合成轨草稿 ⇒ 步数据区 `loads` +1、`reload=0x01`；CANCEL 留草稿、确认 SEND 发完清位、
DISCARD 只丢本轨并触发整轨重读；提示使用完整的 `FM-1 RELOADED: SEND WILL OVERWRITE`）。**待门禁确认**：评审加强后的「轨 1 另有一份草稿时 DISCARD 轨 0，轨 1 的草稿与
重载位原样保留（掩码 / 重载位 `0x02`）」尚未在设备上跑过——门禁通过后由收口改成本行口径。

**设备核对（`sync.sh` ⑩，2026-12-05；门禁行见 `verification-gates.md`）**：op 8 ±12（各 12 条）往返后步数据逐项一致、
`loads` 不增（自源成立）；SONG 模式 / SONG REC 开关读回；`SECTION ERASE` 与非 loop 走带的 CHAIN COMMIT 被拒不入队；SIMRELOAD ⇒
重载确认对话框（CANCEL / SEND）；SEND ALL（两轨草稿 ⇒ 正好 128 条、`FM1 TRACKSTEP` 直读 == 草稿）。
**待办（不是通过）**：
- section LOAD / STORE——控制器裁决：无人值守下不对 FM-1 做（装载会改写四轨工作图案与 undo 栈），真机确认待操作员在场
  （点 SONG 页卡片）；
- 链的线上验证（op 9 `[9, n, …]` 与 `[9, 0]`）——停链只在设备有链时发，本机 `chain=0/0` 未发；建链要播放中装载 section；
- REC（op 4）停止态——**已解决**（5D-2 Task 2 评审修复）：根因是 op 4 请求只带 1 字节，设备 `editor_live.c` 的
  `if (na >= 2u)` 把整条跳过；改为 `[4, 0]`（哑参数，上游 `Requests.live` 同此）后真机 `flags2` 由 `0x02` 翻到
  `0x03`、首音起录。场景仍把回执的 `flags2` 记进 transcript，面板 armed 位显示待操作员对照（DI-91 ① 已关闭）；
- `reload-dialog.png` 的视觉检查待用户目检（Task 5 的实施会话没有图像输入，只做了像素探针）。
