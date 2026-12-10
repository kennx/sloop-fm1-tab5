# 延迟处理问题清单（deferred issues）

> **性质**：已知但可延迟的缺口/风险收件箱。**条目解决后即从本文档删除**（若涉及方案选型，先沉淀为 `docs/design/` 的 ADR 再删条目）。
> **新增时机**：调研或开发中发现"现在不修、但不该被遗忘"的问题时立即登记（一行命令的事，换的是跨会话不丢失）。
> **每条必填**：背景 / 影响面 / 为何可延迟 / 解决方向 / **触发条件**（何时必须处理）。
> 维护规则已纳入 AGENTS.md §6 文档维护协议。

---

## DI-92: 卷帘选择态没有「群组拉长」——拖选中音的把手区做的是群移

| 项 | 内容 |
|---|---|
| **背景** | Sloop Go 的 roll handler（`SequencerScreen.kt:1164-1172`、`NoteModel.kt:25-64` `resizeDeltaBounds`）在选择态下拖选中音的边缘 = `GroupResize`：选中的音一起改时值（左缘 / 右缘各有钳位）。5D-1b Task 6b 只移植了群移 / 拷贝拖 / 框选 / 删除 / 量化：选择态下**无论按在音身还是把手区**，拖动一律群移（`page_seq_roll_gesture_move` 不看 `edge`）。纯函数 `seq_notes_resize_group`（`seq_notes.h`，host 单测已覆盖）在固件里没有调用方。 |
| **影响面** | 卷帘选择态：想同时拉长几个音的用户办不到（只能逐个在非选择态拉）。单音时值、群移、拷贝、框选、量化、±12 都不受影响；鼓轨无关。 |
| **为何可延迟** | 不丢数据、不破坏状态，只是少一种批量编辑；有逐个拉长的替代路径。 |
| **解决方向** | `page_seq_roll_gesture_move` 起手时按 `edge` 分流：`edge == 0` ⇒ GROUP，`edge != 0` ⇒ 新的 `ROLL_G_GRESIZE`；预览与提交走 `seq_notes_resize_group(选中 key, delta, plen)`（delta = 列差，左缘取负），复用 `roll_apply` 的提交仪式；预览表对选中音改 `len`。若要对齐 Sloop Go 的「不越过下一个起音」钳位（`resizeDeltaBounds`），须先确认 `seq_notes_resize_group` 的钳位口径（现在只钳 1 ≤ len 且 start + len ≤ plen）。 |
| **触发条件** | 用户反馈「选了几个音拉不长」；或 5D-1b 后续任务要求卷帘与 Sloop Go 的选择态手势逐项对齐（`docs/design/012-feature-parity-checklist.md` 的 Sequencer 条目收口）之前。 |
| **参考** | `third_party/sloop-fm1-go/android/app/src/main/kotlin/com/sloop/go/ui/SequencerScreen.kt:1164-1268`、`device/NoteModel.kt:25-64`；`firmware/components/sloop_ui/src/page_seq_roll.c`（`page_seq_roll_gesture_move` / `roll_apply` / `roll_op_*`）、`seq_notes.h`（`seq_notes_resize_group`）；`scripts/seq-notes-test.sh`。 |
| **登记** | 2026-12-05（5D-1b Task 6 评审） |

## DI-93: 联动下合成轨 `STEP_EDIT` 的多步 op 与「清整步锁」仍未映射；连锁清锁只剩 console 诊断路径的 LOCAL 语义

| 项 | 内容 |
|---|---|
| **背景** | 原 DI-87 的三处「合成步编辑两模式出入」里，UI 可达的部分已由钢琴卷帘的音符模型关闭（5D-1b：加删音 / 移动 / 时值 / ±12 一律解码成音符表再**整步写** （`CMD_STEP_WRITE`），关音 / 删音只把该步写成休止、不动锁·微调·填充，两模式一致；步编辑对话框的删锁走显式步号的 `CMD_LOCK_DEL`；整批校验两执行端共用 `sloop_step_batch_valid`）。DI-87 据此删除，**仍开着的是三处**：① `SEQ_STEP_SPAN` / `NOTE_MOVE` / `NOTE_COPY` 要改一串 TIE 步，COMPANION 下仍拒绝（`fm1_sync.c` 文件头、`synth_edit` 的 default 分支）——入口只剩 console `SEQ APPLY STEPEDIT`（TRANSPORT 页 5D-2 退役）；② `LOCK_DEL` 的 `param == P_COUNT`（本地 = 清该步全部锁）不翻译（拒绝）；③ console `SEQ APPLY TOGGLE`（关步）/ `STEPEDIT … CLEAR` 在 LOCAL 仍走 `sloop_seq_step_edit` 的 `SEQ_STEP_CLEAR`，连锁清该步的锁·微调·填充，而 COMPANION 只写休止步——页面已无入口，只剩诊断路径的语义差。 |
| **影响面** | COMPANION：console 的 SPAN / NOTE_MOVE / NOTE_COPY 不可用（`applied=0`，`seq.sh` ⑤ 有拒绝用例）；页面上已无 SPAN 工具（TRANSPORT 退役）；「一步清全部锁」只能逐条删。LOCAL：console 的 TOGGLE / STEPEDIT CLEAR 与卷帘的点删语义不同（前者连锁清）。卷帘点按 / 手势 / 步编辑对话框不受影响。 |
| **为何可延迟** | 都不丢数据、不破坏状态：SPAN 可用卷帘的拖右缘 / 拉长替代，清锁可逐条删；console 路径只用于诊断。 |
| **解决方向** | ① 多步 op 二选一：由调用方（TRANSPORT 工具）改用音符模型算出受影响步后发整步写，或给 `fm1_sync` 加「整组 ≤ 64 条步写」的翻译（注意载荷池上限与整组预检）；② `LOCK_DEL param == P_COUNT` 翻成按步数据源锁表逐条 `LOCK_SET(param, 0)`；③ console 的 TOGGLE / STEPEDIT CLEAR 改走整步写（保留 micro / fill），或明文登记为「诊断路径只保证 LOCAL」。 |
| **触发条件** | 若给卷帘 / 步对话框补 SPAN 类多步工具时（①）；用户或脚本需要「清整步锁」时（②）；有人依赖 console TOGGLE 复现卷帘语义时（③）。 |
| **参考** | `firmware/components/fm1_sync/src/fm1_sync.c`（文件头、`synth_edit`）；`firmware/components/sloop_state/src/cmd.c`（`cmd_toggle_step`、`cmd_step_write`）、`include/sloop_state.h`（`sloop_step_batch_valid`）；`firmware/components/sloop_ui/src/page_seq.c`（`sloop_ui_step_erase`）；`third_party/sloop-fm1/firmware/src/seq.c:1156`（`p_lockable`）；ADR-014 附录 A.8 / A.9；原 DI-87（2026-12-05 登记，2026-12-06 删除） |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-94: `CHAIN_BEGIN` 的本地语义（清链 + 立即请求 section）在联动下达不了设备

| 项 | 内容 |
|---|---|
| **背景** | LOCAL 的 `CHAIN_BEGIN(first)` = `sloop_seq_chain_begin`：`chain_n = 0` + `live_req = first`（单 section tap：停掉正在走的链、下一小节装载 first）；随后的 `CHAIN_CANCEL`（`sloop_seq_chain_commit(NULL, 0)`）只清 `chain_n`、**保留 `live_req`**——BEGIN → CANCEL 本地的净效果是「请求了 first、没有链」。COMPANION 下 `CHAIN_BEGIN` 由 `fm1_sync_accepted_silent` 受理、**不发请求**（5D-1b Task 5 裁决：CHAIN_BEGIN/CANCEL 为本地态），本地引擎也不写：设备上正在走的链照旧、first 没有被请求；CANCEL 只在设备有链（LIVE `chain_n > 0`）时发一条 op 9 `[9, 0]`，而上游 case 9 对 n = 0 只清 `chain_n`、不动设备的 `live_req`——面板上排队的 section 仍会装载。协议里与本地 BEGIN 同义的是 op 2 的 section 装载键（`[7, slot, 1]` + 松开：首个 tap 停链并置 `live_req`），即 `SECTION_LOAD / REQUEST` 已用的那条。**5D-3（2026-12-07）复核**：Song 页重做后，链的起手（`CHAIN` 芯片 / 首项）直接发 `CMD_CHAIN_BEGIN`（`page_song.c:499`），本条因此是用户可见路径；TRANSPORT 页 5D-2 退役。 |
| **影响面** | COMPANION：SONG 页 / console `SEQ APPLY CHAIN BEGIN n` 的「单 section tap」对设备无效（只有受理回显 OK；TRANSPORT 页 5D-2 退役）；设备面板起的链停不掉、面板排队的 section 也取消不了。LOCAL 不受影响；`SECTION_LOAD / REQUEST` 与带 section 的 `CHAIN_COMMIT` 照常下发。 |
| **为何可延迟** | 同一目的已有可用路径：单 section tap 走 `SECTION_LOAD / REQUEST`（op 2）即可到达设备；5D-3 的 SONG 页链起手已可见，但尚未收到「按了没反应」的用户反馈。 |
| **解决方向** | 二选一并记入 ADR-014 A.9：① 把 `CHAIN_BEGIN` 映射成与 `SECTION_REQUEST` 同一条 op 2 装载键（语义等价：停链 + 请求 first），CANCEL 维持现状；② 保持本地态，但把 `cmd_chain_begin` 在 COMPANION 下的受理改为「页面提示不可用」。需先确认 SONG 页的 tap 发的是 `SECTION_REQUEST` 还是 `CHAIN_BEGIN`。 |
| **触发条件** | 5D-3 已重做 Song 页（本条触发条件已到）；或用户反馈「联动下点 section 停不掉设备上的链」。 |
| **参考** | `firmware/components/sloop_core/src/seq_tab5.c:839-902`（`sloop_seq_chain_begin` / `sloop_seq_chain_commit`）；`firmware/components/fm1_sync/src/fm1_sync.c`（`fm1_sync_accepted_silent`、`CMD_CHAIN_*` 翻译）；`firmware/main/main.c:346`；`third_party/sloop-fm1/firmware/src/editor_live.c`（case 2 / case 9）；ADR-014 附录 A.9 映射表 |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-95: 自源 RELOAD 的 extra 信用窗以**入队时刻**为锚：长组尾部的 RELOAD 可能被判为外部（失败方向安全）

| 项 | 内容 |
|---|---|
| **背景** | 一组 op 8（ROTATE / LENGTH / TRANSPOSE）每条请求各推一条自源 RELOAD，执行端按条数立信用：`fm1_state_task_mark_self_reload()` 在**入队**时置位主标记（5 s 窗）并 `s_self_extra++`；取信用时 `fm1_state_self_reload_take_ext` 要求「距标记时刻 < `FM1_STATE_SELF_EXTRA_MS`（300 ms）」。入队到设备回 RELOAD 之间隔着队列排队与 MIDI 往返：组很长（尾部的请求要等前面的发完）或链路慢时，尾部 RELOAD 到达已超过 300 ms ⇒ 信用失效、按**外源**处理（`fm1_state_steps_trig_reload` 的 full 重读、有草稿的轨标「基底已变」）。 |
| **影响面** | COMPANION、Now 下长组 pattern 操作（如无选择的 ±12 = 一组多条 op 8）之后：多一次整轨重读；Store 下同轨草稿被标基底已变，SEND 前多一次重载确认。数据不错、不丢。 |
| **为何可延迟** | 失败方向安全：把自源误判为外源只是多做一次重读 / 多问一次确认，反过来（把外源判成自源）才会漏掉设备上的真实重载；设备侧结果与 UI 提示都不受影响。 |
| **解决方向** | 把信用窗的锚从「入队时刻」改成「每条请求的回执 / 下一条 RELOAD 到达时刻」顺延（即取到信用时把 `armed_ms` 刷新为 now），或让执行端按请求的回执计数而不是入队计数立信用；先在 `seq.sh` ⑨a 的 ±12 段量一次「入队 → 最后一条 RELOAD」的实际间隔再定窗长。 |
| **触发条件** | 长组 op 8 之后观察到多余的整轨重读 / SEND 前多出重载确认（`SYNC DRAFT` 的 `reload=` 置位）时；5D-2 调 Link 性能时。 |
| **参考** | `firmware/components/fm1_state/src/fm1_state_task.c`（`fm1_state_task_mark_self_reload`、`self_reload` 判定）、`fm1_state.c`（`fm1_state_self_reload_take_ext`）、`include/fm1_state_task.h` / `fm1_state.h` 的窗口注释；`firmware/main/main.c:362-368`；`firmware/components/fm1_state/test/fm1_state_test.c`（`_take_ext` 用例） |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-96: FM-1 请求的偶发 400ms 超时（只读回执与写回执各见过）未定位——harness 已对只读命令有界重发

| 项 | 内容 |
|---|---|
| **背景** | ① **已关闭（2026-12-09，5E-6 Task 33 收口）**：原条目里的「`seq` ⑨a 的 `SYNC STEPS` 与设备瞬时不符」不是抖动——根因是 `fm1_state` 在整轨装载（约 115 ms）期间到达的 RELOAD 被装载完成无条件清掉（`fm1_state_steps_trig_done` 清 `full`），±12 一类的 op 8 组最后一条 RELOAD 落空，步数据区停在中途快照；`seq` 连续三轮 2/2/7 FAIL 全是它。修复 `1bc635a`（`full_seq` 代际守卫 + host 竞态用例），修复后 `seq` 全绿。② **仍开放**：单条请求的 400 ms 超时——只读（`FM1 STEPDUMP ERR timeout`、`FM1 GET ERR timeout`）会中断场景；写回执超时（`SYNC STATS timed_out=1 retried=1`）重试成功、只在 `seq.sh` ⑦ 记一条 FAIL。观测时 `FM1 STATUS drops=0`、`FM1 EVENTS timeouts` 只加 1，未见持续丢帧；2026-12-09 的一次 `FM1 GET 1 29` 超时在硬复位后 40 s、⓪ 写前捕获的第 3 个 GET 上复现。 |
| **影响面** | `seq.sh` / 其它注入场景偶发中断（只读）或末段单条 FAIL（写回执）；FM-1 数据与 Tab5 状态最终一致。不影响用户功能。 |
| **为何可延迟** | 一次性、重跑即过；收口核对（四轨 STEPDUMP == 捕获、LIVEHASH 入口==出口）证明没有留下不一致。定位需要在抖动复现的那一轮保留完整串口日志与请求序号。 |
| **解决方向** | 已做的缓解：② 只读命令在 **harness** 侧有界重发 3 次（`scripts/inject/inject.py` 的 `Session.cmd`，`84f9d8b`）——场景不再因单条读超时中断；`FM1 EVENTS timeouts` 仍计数（`sync` ② 会因此 WARN，WARN=0 的场景需要重跑）。仍未定位：单请求 400 ms 预算是否偏紧（`REQUEST_TIMEOUT` 在 `fm1_session.c`）、USB-MIDI 入端是否偶发丢 IN 包（`drops` 不计数该路径）、64 条连发时发送端排队 / 接收端吞吐。下一步：保留一轮抖动的完整日志 + `FM1 STATUS`/`FM1 EVENTS`/`SYNC STATS` 读数与请求序号，必要时把只读预算加一档或给 `fm1_session` 的只读请求加一次内部重试（写请求的重试已在执行端）。 |
| **触发条件** | 只读超时在一次门禁里出现两次以上、或写回执超时连续两轮；或用户报告联动下请求偶发失败。 |
| **参考** | `docs/dev/verify/5e6-task33b-2026-12-09/`（`1bc635a` 的根因、host 用例、`seq` 复跑；读超时那轮的串口原文）；`docs/dev/verify/5-pe6-2026-12-09/`（Task 33 首轮门禁：seq 三轮红的原始读数）；`scripts/inject/inject.py`（`Session.cmd` 的只读重发、`fm1_capture`）；`firmware/components/usb_fm1/src/fm1_session.c`（`REQUEST_TIMEOUT`、`request()`）；`firmware/components/fm1_state/src/fm1_state_task.c`（`load_steps` / `full_seq`）；DI-61（永远等待） |
| **登记** | 2026-12-06（5D-1b Task 9a）；2026-12-09 缩围（① 关闭，② 保留） |

## DI-97: 锁表满的**异步** rc 3 路径无设备用例（需在 FM-1 面板加锁制造）

| 项 | 内容 |
|---|---|
| **背景** | 步编辑对话框加锁的「锁表满」有两道：页内预检（`sloop_ui_locks` ≥ 24 且该键无锁 ⇒ `LOCK TABLE FULL`，不发）与设备侧回执 rc 3 / 2 稍后经 `s_lock_wait` 改写提示。`seq.sh` ⑩b 用 console 预置锁表再走执行端加锁 ⇒ Tab5 锁表同步 ⇒ 命中的是**页内预检**；设备独自满表（锁在 FM-1 面板上加、Tab5 侧计数没跟上）时才走的异步路径只有 host 用例（回执回灌：rc 3 ⇒ `seq_status = FULL`）。 |
| **影响面** | COMPANION：设备面板加了 24 条锁之后，Tab5 对话框再加锁依赖回执改写提示（`LOCK TABLE FULL` 延后到达）； host 已覆盖状态层映射，真机未验证。 |
| **为何可延迟** | 页内预检已挡住绝大多数情况；异步路径只是提示晚到一步，不丢数据、不误发。 |
| **解决方向** | 操作员在场时：FM-1 面板把某步锁表加满 → Tab5 对话框对该步加锁 → 断言 `SYNC STATS` 的回执与提示 `LOCK TABLE FULL`、`seq_status`；或给 `sync` 场景加一条操作员待办段。 |
| **触发条件** | 5D-1b 收口要求 `sync` 场景无 SKIP 之前；或用户报告「设备上锁满了，Tab5 没提示」。 |
| **参考** | `firmware/components/sloop_ui/src/page_seq.c`（`s_lock_wait`、加锁动作）；`firmware/components/sloop_state/include/sloop_state.h`（`seq_status_rc` 回执约定）；`firmware/components/fm1_sync/test/fm1_sync_test.c`（步类回执 rc 1–3）；`scripts/inject/inject.py`（`run_seq` ⑩b）；DI-91 ③（同类操作员项） |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-98: 对话框芯片 / 按钮内的文字靠上（`seq_draw_text` 既有行为）——待目检后决定是否居中

| 项 | 内容 |
|---|---|
| **背景** | 步编辑对话框的 32px 芯片（LENGTH / REST / TIE / ACCENT… / 鼓步的 ON·LVL·RAT、锁选择器条目）与第二行工具条按钮里，16pt 字形落在芯片**上半**（约上 14 行，下半是空的）。这是 `seq_draw_text`（控制条 / 表头共用的绘制原语）一直以来的行为，Task 8 没有动它；像素探针为此取芯片下半。三张对话框 PNG 未目检。 |
| **影响面** | 仅视觉：Sequencer 页控制条、第二行工具条与步编辑对话框的文字垂直位置；功能与命中不受影响。 |
| **为何可延迟** | 纯观感，且「靠上」从 5D-1a 起就是现状；是否要改取决于目检。 |
| **解决方向** | 目检 `docs/dev/verify/5-pd1b-2026-12-05/inject-seq-20261205-223834-stepdlg-*.png`（及 Task 8 修复轮的同名截图）后裁决：接受则在 ADR-006 / UI 说明里记一笔；要居中则改 `seq_draw_text` 的 y 偏移并同步 `seq.sh` / 矩阵里取芯片下半的像素探针。 |
| **触发条件** | 用户目检对话框截图后。 |
| **参考** | `firmware/components/sloop_ui/src/page_seq.c`（`seq_draw_text`、`sd_draw*`）；`docs/dev/verify/5-pd1b-2026-12-05/readme.md`（步编辑对话框小节）；`scripts/inject/inject.py`（`run_seq` ⑩a 的像素探针） |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-99: 可锁参数未按 Sloop Go 的 `pe0 ≥ 63` 门控 INSERT 的 54..57

| 项 | 内容 |
|---|---|
| **背景** | 步编辑对话框锁选择器的可锁集合 `sd_lockable()` 与 vendored 2.8.5 固件的 `p_lockable` 同表（含 INSERT 的 `P_IA..P_IMIX`，id 54..57，不门控）。Sloop Go 的 `isLockableParam(id, pe0)` 对 54..57 多一个条件 `pe0 >= 63`（`state.info?.pe0 ?: 53`）：协议 INFO 报的 `pe0` < 63 时这四个 id 不进可锁列表。 |
| **影响面** | 联动下若设备固件的 `pe0` < 63（老于引入 INSERT 参数的版本），Tab5 锁选择器会多列出 4 个设备回 rc 1 / rc 2 的条目；当前对接的 2.8.5（`pe0` = 63）两者一致。LOCAL 不受影响。 |
| **为何可延迟** | 本仓库只对接 SLOOP 2.8.5 / 协议 12，实测行为一致；差异只在未来换固件版本时出现，且失败方向是被设备拒绝。 |
| **解决方向** | `sd_lockable` 增加轨上下文：COMPANION 下按 `SYNC INFO` 的 `pe0` 门控 54..57（`pe0 >= 63`），LOCAL 按 2.8.5 常量；同步锁选择器容量断言（`SEQ_SD_LOCKABLE_IDS`）与 `seq.sh` ⑩a 的 `lock add items=` 期望。 |
| **触发条件** | 上游跟进到 `pe0` 语义变化 / 多版本固件并存时；或 5D-1b 后续按 Sloop Go 逐项对齐锁选择器时。 |
| **参考** | `firmware/components/sloop_ui/src/page_seq.c`（`sd_lockable`、`SEQ_SD_LOCKABLE_IDS`）；`third_party/sloop-fm1/firmware/src/seq.c:1156`（`p_lockable`）；`third_party/sloop-fm1-go/android/app/src/main/kotlin/com/sloop/go/ui/SequencerScreen.kt:1437`（`isLockableParam`）；`docs/research/editor-protocol.md`（INFO 的 `pe0`） |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-100: 池往返泄漏检测改用 SEQ 页（est 1,536B）后敏感度下降（原 STEP 页 23,040B）

| 项 | 内容 |
|---|---|
| **背景** | 5D-1b Task 3 退役旧 STEP 页后，`sound` ⑪ / `mixer` ⑧ / `nav` ⑩ 的「跨组往返 N 次不泄漏」把往返对象从 STEP 页（est 23,040B）换成 SEQ 页（est 1,536B）。判据仍是「首末差 ≤ 128B 且单次最大下降 ≤ 128B」：一个与页面体量成比例的小泄漏（例如每次构建丢页面池的 0.5%）在 23KB 页上一次就是 ~115B、看得见；在 1.5KB 页上只有 ~8B，淹没在噪声里。 |
| **影响面** | 页面池泄漏门禁对 SEQ / TRANSPORT 一类小页的逐次泄漏不再敏感；大页（SOUND / FILE 组）与有序对全矩阵的峰值判据不受影响。当前无已知泄漏。 |
| **为何可延迟** | 没有观察到泄漏；大页的往返仍覆盖同一套页面构建 / 销毁代码路径。 |
| **解决方向** | 给往返段加「按 est 归一」的敏感度说明，或往返对象换成组内最大的页（如 SYNTH→SEQ 之后用 FM6P 页）、把次数提高到使预期泄漏量超过噪声；收口文档（closeout）注明这一处敏感度下降。 |
| **触发条件** | 阶段收口文档（closeout-phase5d）成文时；或出现「页面池缓慢下降」的用户报告时。 |
| **参考** | `scripts/inject/inject.py`（`run_sound` ⑪、`run_mixer` ⑧、`run_nav` ⑩ 的往返段）；DI-71 / DI-72（同类判据对池历史敏感）；`docs/dev/reference/firmware-map.md`（SEQ est 1,536） |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-101: Sequencer 控制条状态行的最坏情况（两位 LEN、四轨草稿、三位队列 + `OCT`）可能超出 364px

| 项 | 内容 |
|---|---|
| **背景** | 第一行状态串 `LEN %u | drafts %s | queue %u`，八度 ≠ 0 时追加 ` | OCT %+d`，画在 x = 900 起、宽 `SEQ_STATUS_W` = 1280 − 16 − 900 = **364px** 的框里。最坏情况 `LEN 64 | drafts 1,2,3,4 | queue 999 | OCT +3`（COMPANION、Late、四轨都有草稿、队列三位数、八度非零）没有实测过宽度；Task 7 复审只验了 ` | OCT -2` / `+2` 在两位数 drafts 之外的常规组合（墨迹左缘 x ≈ 990，离框左沿还有余量）。 |
| **影响面** | 仅视觉：极端组合下状态行可能换行或被裁（取决于 `seq_draw_text` 对超宽文本的处理）；提示文案区（第二行右侧）与功能不受影响。 |
| **为何可延迟** | 组合罕见（四轨草稿 + 三位数队列 + 非零八度同时出现），且只是观感；常规组合已实测。 |
| **解决方向** | 用 console 制造最坏组合（Store 下四轨各点一步、`SYNC HOLD on` 后入队 ≥ 100 条、`KEY 0x2D` 把八度调到 +3）截屏量状态行右缘；超出则缩短格式（如 `drafts` 用位掩码 `0x0F`、`queue` 只在非零时显示）或让出第二行。 |
| **触发条件** | 用户看到状态行折行 / 被裁；或 5D-2 调 Live / Store 提示文案时。 |
| **参考** | `firmware/components/sloop_ui/src/page_seq.c`（`SEQ_STATUS_X` / `SEQ_STATUS_W`、`seq_drafts_text`、状态串拼接）；`scripts/inject/inject.py`（`run_synth` ①b 的 `oct_status_left` 像素读数）；`docs/design/006-keyboard-mapping.md`（`OCT` 段） |
| **登记** | 2026-12-06（5D-1b Task 9a） |

## DI-2: sdkconfig.defaults 变更不生效（旧生成物 sdkconfig 掩盖）

| 项 | 内容 |
|---|---|
| **背景** | `firmware/sdkconfig`（gitignored 生成物）存在时，改 `sdkconfig.defaults` 后重新构建**不会**应用新默认值——Task 1 实测：分区表自定义项被静默忽略，首次构建仍用旧 1MB 表。须删除 `firmware/sdkconfig` 触发重建。 |
| **影响面** | 所有改 `sdkconfig.defaults` 的任务（阶段 1 已知 Task 3 console 通道切换；后续阶段 Kconfig 变更同理）。症状是「构建成功但配置未生效」，易误判为配置写错。 |
| **为何可延迟** | 手动规避只需一行 `rm firmware/sdkconfig`；无功能缺陷，纯开发环境效率/正确性陷阱。 |
| **解决方向** | `scripts/build.sh` 在 defaults 比 sdkconfig 新时自动删除重建（或至少显著警告）；实现时注意保留用户在 sdkconfig 中的有意覆盖（本项目策略=defaults 为唯一权威，覆盖不入库，直接重建即可）。 |
| **触发条件** | 下一次任何 `sdkconfig.defaults` 变更任务（Task 3）前不修则必须手动规避；顺手修进 build.sh 更佳。 |
| **登记** | 2026-11-19（阶段 1 Task 1 实测） |
| **再现实录（5B-3 DI-74，2026-12-03）** | `631030b` 把 `CONFIG_ESP_MAIN_TASK_STACK_SIZE` 提到 4096 修掉 DI-74（`docs/dev/device-notes.md` §12），但修复只落在 `sdkconfig.defaults`：已有构建树的 `sdkconfig` 仍是 3584，构建成功、烧录后 `AUD VOL` 崩溃照旧。处置 `rm firmware/sdkconfig` 后重建（`build.sh --clean` 不删 sdkconfig），并以启动日志 `main stack hwm=<bytes>` ≥ 512B 自证（Task 6 回归守卫，固件 `241fbda` 实测 612B）。`build.sh` 自动重建的解决方向落地前，每次改 defaults 都按本条手动规避。 |

## DI-4: Tab5 Keyboard 70 键全矩阵人测未执行（阶段 1 门禁 3）

| 项 | 内容 |
|---|---|
| **背景** | Task 6 键盘驱动已落地并真机验证到「探测 OK + console 可查 + INT 空闲电平正确」（FW 0x01），但逐键 down/up、Shift/Ctrl/Alt/Sym 组合、方向键四连等**需要人手按键盘**，自动化不可达。**2026-11-20 进展（阶段 3 Task 6）**：修饰键组合的「是否独立上报」已由键盘内部固件源码核对（`user_scan_handle.c` 逐键消抖入队、`user_i2c_callback.c` KEY 模式直出原始事件，无组合吞并），层键按 hold 语义落地；**物理逐键/组合按压核对仍未执行**，本条目保留。 |
| **影响面** | 仅验证覆盖面，不影响功能：解码逻辑按协议实现（事件字节 bit7/[6:4]/[3:0]，键名表与键盘固件 key_value_map 一致）。若键名表行列有误（引用源拷贝错误），日志键名会与丝印不符。 |
| **为何可延迟** | 驱动与协议路径已机器验证（I2C 应答、INT 释放、无 I2C 错误）；剩余是物理按键矩阵的确认，须人工在岗。 |
| **解决方向** | 按任务报告「人测脚本」执行：70 键逐键 down/up → Shift+字母 → Ctrl+Alt+Sym 组合 → 方向键×4；核对 `KB` 命令计数（down=up=按键次数）与键名，monitor transcript 存 `firmware/build/verify/kb-test.log`。完成后删除本条目。 |
| **触发条件** | 下一次有人在 Tab5 + Tab5 Keyboard 硬件旁工作时执行；阶段 1 门禁 3 收口前必须完成。 |
| **登记** | 2026-11-19（阶段 1 Task 6）；2026-11-21 阶段 3 收口：注入路径（`KEY` 与物理同入口）在 30min soak 中 150 组 note on/off（300 事件）全部回显正常、无丢键，仍不能替代物理逐键核对，条目保留 |

## DI-7: ENG TRIG 合成/鼓人耳听音待收尾

| 项 | 内容 |
|---|---|
| **背景** | P2-4 机器侧已验证音频任务启动、44.1kHz/2ch/16bit codec 写回路与 TRIG 命令往返；合成音 note-on 500ms 后 off、鼓 kit/lane 各触发一次。机器无法替代人耳确认音色与可听性。**P4-0 Task 1 追加**：DI-9 的 mute/solo 写路径只证到上游 `trk_silent()` 的输入状态（`P_MUTE`、`song.solo`）落引擎（`STATE SNAP`/`ENG SNAP` 同源），**静音/独奏的实际听感**（扬声器/耳机是否真的静音、独奏是否只剩目标轨）仍是人测项。 |
| **影响面** | 仅「首版可听」与 mix 语义的人测结论；设备等价哈希、实时占空比与 xrun 机器门禁不受影响。注意 `task-1-readme.md` §2 的脚本顺序（先 Alt+1 静音轨 0、再 Alt+5 独奏轨 0）在听感上是**全静音**（`trk_silent()` = `P_MUTE` 置位 **或**「有独奏且本位未置」——mute 优先），不能用来判断独奏混音，人测须先清 mute 或对另一轨独奏。 |
| **为何可延迟** | 沿用阶段 1 人测裁决：机器侧门禁先做全，听音由硬件旁人员收尾；不阻塞后续引擎任务。 |
| **解决方向** | 执行 `ENG TRACK 0 0 0`、`ENG TRIG synth 0 60`、`ENG TRIG drum 0 0`，确认识别到 ANALOG 合成音与 808 kick，无爆音/持续异常；另按 `task-1-readme.md` §2 逐状态听：① mute 轨 0 → 轨 0 无声、其它轨可闻；② **先 Alt+1 解除 mute**，再 Alt+5 独奏轨 0 → 只剩轨 0（不要沿用「先 mute 再 solo 同一轨」的组合，那是全静音）；③ 全部还原。记录结论后删除本条目。 |
| **触发条件** | 阶段 2 里程碑「sloop_core 首版可听」合入 dev/main 前必须完成。 |
| **登记** | 2026-11-20（P2-4）；2026-11-21 P4-A 终审：追加 mute/solo 听感人测项（Task 1 只证输入状态；`task-1-readme.md` §2 的 Alt+1→Alt+5 同轨组合是全静音，人测须分离 mute 与 solo 状态） |

## DI-10: 触摸面板幽灵按压污染冒烟采集（未定性）

| 项 | 内容 |
|---|---|
| **背景** | 阶段 3 Task 5 证据采集时发现：空闲状态下触摸面板间歇上报按压（`sloop_display: touch (690,22)` 等），导致页面/焦点被意外切换、STEP 网格格被意外翻转（`ENG STEP` 可复现）。同期 Tab5 Keyboard 报 `INT=1`、`pending=32`（事件队列灌满）。详录见 `docs/dev/device-notes.md` §7。**2026-11-20 进展（阶段 3 Task 7）**：`TAP` 注入 + 三条场景脚本的采集会话未观察到幽灵按压干扰（step_edit 两次独立运行的截图逐字节相同、网格终态与 TAP 操作一致）；同时 bring-up 触摸准星在 UI 就绪后已关闭（`app_display_touch_feedback_enable(false)`），幽灵事件即使到达也不再产生可视噪声。**根因仍未定性**，本条目保留。 |
| **影响面** | 任何「注入 + 截屏/断言」类验证（Task 7 `TAP` 注入、Task 8 soak、阶段 4 以后的触摸相关门禁）都可能被幽灵输入污染；固件的触摸驱动本身在阶段 1 四角校准中已验证（坐标映射正确），故更像排线/接地/电源噪声，非解码缺陷。**升级规则**：若在**不接串口采集/无脚本注入**时（仅正常使用、无人触碰）仍复现幽灵按压，按**用户可见的硬件/固件缺陷**处理（而非采集噪声），进入硬件排障（原始 I2C 读数 + INT 波形），不得再以「采集噪声」为由推迟。 |
| **为何可延迟** | 不影响 Task 5 交付（网格/卡片行为用「注入真实控件事件 + 48 步终态复核」验证，采集时临时关掉触摸 indev）；真值排查需要读控制器原始坐标/INT 波形，属于独立硬件排查工作。 |
| **解决方向** | ① 用 `bsp_touch_new` 句柄 + 裸 I2C 读触摸控制器原始寄存器，观察 INT 抖动与坐标跳变；② 检查触摸排线/接地/供电纹波；③ 若确认是噪声，可在驱动层加坐标稳定性过滤（连续 N 帧同点才算按下），并记录在 `docs/tab5-hardware.md` §6 的批次差异节。 |
| **触发条件** | Task 7 触摸 `TAP` 注入/人测若出现「脚本绿而手测红」或采集数据不稳定时；或 Task 8 soak 出现非预期状态跳变时。 |
| **登记** | 2026-11-20（阶段 3 Task 5）；2026-11-21 阶段 3 收口：30min soak 全程 150 次切页 + 150 次选卡 + 150 次步格 TAP，无 `TAP miss`、无页面漂移、终态与注入动作一致（未观察到幽灵按压干扰，但只说明本次采集窗口无表现，根因仍未定性）。2026-11-21 P4-0 Task 3 **新增无注入漂移观测**：20 连拍期间（每张独立 `screenshot.py` 进程、未发送任何 UI/触摸命令）第 10→11 张页面自发从 TRACKS 切到 TRANSPORT（像素 diff 覆盖全屏），见 `docs/dev/verify/4-p0-2026-11-21/task-3-scr-batch20.log` 与同目录 `task-3-readme.md` §5——形态与幽灵按压一致，仍属采集期污染嫌疑（升级规则未触发：该批有串口采集在跑） |

## DI-12: 全量 SELFTEST 诊断期单个 golden job 超 WDT 窗口会打一条 task_wdt（非卡死）

| 项 | 内容 |
|---|---|
| **背景** | P4-0 Task 2 修复 DI-11 后，全量 182 例在 UI live 下通过（157.2s），但运行末尾仍打一条 `task_wdt`（`- IDLE0`、`CPU 0: console_repl`）：某个 golden job 连续占用 console 任务 >5s，IDLE0 在这段窗口内无法被调度喂狗。summary 在 WDT 后 ~1.2s 正常给出 `result=PASS`，设备无卡死。证据：`docs/dev/verify/4-p0-2026-11-21/task-2-selftest-full-uiquiesce.log` 第 142 行。 |
| **影响面** | 仅诊断期日志噪声：引擎门禁判据（汇总行命中 cases/identical/mismatch/checks/result）不受影响。风险是读者把这条 WDT 与已删除的 DI-11 卡死混为一谈（两者形态不同：DI-11 是 console 无响应 + `sloop_input` 自旋）。 |
| **为何可延迟** | 不影响判定与产品行为；单 job 的耗时由 vendored `regress.c` 决定，工程约定不改上游用例表。 |
| **解决方向** | 若需彻底洁净：诊断期把 `esp_task_wdt` 超时临时调到 >最长 job（`esp_task_wdt_init`，结束后恢复 5s）；或在 shim 的 `selftest_read()/waitpid()` 之外给 job 内循环加喂狗钩子（需上游配合）。取舍：前者临时关闭 IDLE 看门狗，后者动上游。 |
| **触发条件** | 若门禁脚本开始把「诊断期日志出现 task_wdt」判为失败，或需要无人值守采集洁净 transcript 时处理。 |
| **登记** | 2026-11-21（P4-0 Task 2） |

## DI-13: LVGL 二级分配（标签文本缓冲）失败不在页面构建失败判定内

| 项 | 内容 |
|---|---|
| **背景** | ADR-008 的懒建失败路径只能判定**对象分配**（`lv_*_create` 返回 NULL，页内用 `UI_BUILD_CHECK` 检查）。LVGL 标签的文本缓冲在 `lv_label_set_text*` 内部 `lv_malloc`，API 无返回值；分配失败时 LVGL 只打 `LV_LOG_INFO`（默认级别不显示），页面会留下空文本而 `build()` 仍返回成功——不触发错误状态条/`UI ERR page_build`。 |
| **影响面** | 参数页（文本密集：参数名/值/单位标签多）在池临近耗尽时可能出现「个别文本缺失但无错误出口」。P4-B 交付态（组作用域，ADR-005 §5）：稳态只驻留一个组（`UI MEM` 的 pool_free 约 26–45KB），最坏过渡 FILE 全建 → 首建 STEP 实测 free 7,308–7,840B，仍未观察到该现象；余量最小时是跨组切换的那一帧。 |
| **为何可延迟** | 当前预算余量与共享 `lv_style_t` 纪律下没有触发条件；判定手段需要额外设计（见解决方向），不影响本任务交付与门禁。 |
| **解决方向** | ① 构建末尾做「文本哨兵」：每页把首个标签设成已知串再 `lv_label_get_text()` 比对（失败即当作构建失败删除半成品）；错误状态条自身也属同一类：`UI_ERROR` 文本缓冲分配失败时只剩 ERROR 日志 + console 令牌（画面为无控件页面区，非静默成功；标签对象都建不出时回退 bring-up 测试图），见 ADR-008 §4；② 或在 `theme.h` 提供 `UI_BUILD_TEXT(label, str)` 宏，把「set + 回读非空」合并成一处纪律；③ 诊断期可临时把 `LV_LOG_LEVEL` 调到 INFO 观察 `couldn't allocate memory` 日志。选型须在第一个参数页落地时一并决定（可写入 ADR-008 修订或新 ADR）。 |
| **触发条件** | 第一个参数页落地时；或出现「页面控件在但文本缺失」/`UI MEM` 的 free 低于单页 est 的现象时立即升级处理。 |
| **登记** | 2026-11-21（P4-0 Task 4，ADR-008 §4 已记录该边界） |

## DI-15: `ENG DESC` 枚举名首/末元素回显缺越界兜底（console 诊断边界）

| 项 | 内容 |
|---|---|
| **背景** | Task 8 的 console `ENG DESC` 回显按 `d.enums[d.enum_count - 1]` 取末元素。`enum_count` 对 `F_ENUM` 按 `max - min + 1` 计数（`PE()` 约定，不依赖终止符）；若上游某引擎的 `edit[]` 用了 `F_ENUM` 但 names 表短于值域，console 会读到静态表末尾之外（`sloop_core_desc` 本身只做指针投影，不读元素）。当前 12 引擎 + `DRUM_KIT_DESC` 的名字表长度都与值域一致（`desc-check.py` 10 项抽样 + 4 越界不会覆盖此边界）。 |
| **影响面** | 仅 console 诊断命令（`ENG DESC` 的 `first`/`last` 字段）；引擎参数读写/UI 投影不受影响。上游 `param_desc_t` 变更（新增 F_ENUM 引擎参数且漏名字）时才会触发。 |
| **为何可延迟** | 现状无触发条件；`ENG DESC` 是排障入口，不参与产品行为；修复需要先定「名字表长度可信来源」的口径（终止符 vs 值域），与 Task 10/11 的参数页 desc 扩展同一决策面。 |
| **解决方向** | ① console 侧保守化：先按 0 终止表扫描（上限 64）得到可用长度，`first/last` 只在该长度内取，越界打印 `-`；② 或让 `sloop_core_desc` 返回实际可读的 `enum_count`（F_ENUM 也按终止符校验，不一致时截断并在 desc-check 增加负例）。选型随参数页（Task 10/11）的 desc 扩展一并落地，并补 `desc-check.py` 用例。 |
| **触发条件** | 第一次出现「`ENG DESC` 末枚举名乱码/越界字符串」，或上游新增带 names 的 `F_ENUM` 引擎参数时。Task 11（3 引擎页 + desc 收口）已交付而未触发（`desc-check.py` 的 10 项抽样与 4 条越界不覆盖此边界，上游名字表当前与值域一致），故按「上游变更/现场乱码」触发。 |
| **登记** | 2026-11-21（P4-A Task 9 评审：由 Task 8 carry 项升级为条目） |

## DI-16: 参数页旋钮的物理触摸手感未人测（接线/相对拖拽已机读覆盖）

| 项 | 内容 |
|---|---|
| **背景** | Task 10 的旋钮控件（`knob.c`）用自绘弧线：按下=焦点+锚点（不改值）、拖动=**相对锚点角度差**改值（270° = 整值域、55..95px 环带）。**评审修复轮已把接线与换算纳入机器门禁**：旋钮纯函数/格式化由 `scripts/knob-test.sh` host 单测覆盖；触摸回调接线与相对拖拽由 console `UI KNOB <slot> press|drag <dx> <dy>` 用合成坐标走同一处理路径、在 `params.sh` 里断言引擎真值（按下不改值、+90° 改值、拖回锚点回原值、环带外忽略）。**仍未覆盖**：真人手指在真机屏上的拖拽手感/命中率（触摸 indev 的坐标变换、按压抖动、多指等）。 |
| **影响面** | 仅交互手感/准确性：接线与换算已被机读门禁钉住；剩余风险是物理触摸链路（indev 坐标映射/按压识别）与手感调参（拖拽灵敏度是否合适）。 |
| **为何可延迟** | 需要真人用手指在屏上拖拽；当前没有可靠的触摸事件注入通道（DI-10 的幽灵按压说明触摸读取路径本身还需观察）。产品化前的人测清单本就包含触摸/视觉/听感项。 |
| **解决方向** | 人测：每个参数页任选 2 个旋钮，按住拖动一圈观察值随角度单调、两端钳位、按中心不跳值、拖回起点回原值；评估 270°=整值域的灵敏度是否可用（如太灵/太钝再调 `KNOB_DRAG_SPAN_DEG`）。若后续需要自动化，给 indev 增加合成 touch down/move/up 注入（需先解决 DI-10）。 |
| **触发条件** | 参数页进入人测/产品化验收（P4-F 全页面矩阵或首次真机手感验收）之前必须完成人测；改拖拽换算（`KNOB_DRAG_SPAN_DEG`/环带）或触摸链路时重测。 |
| **参考** | ADR-008 §8.2/§8.5、`docs/dev/verify/4-p0-2026-11-21/task-10-readme.md` §5、`scripts/knob-test.sh`、console `UI KNOB` |
| **登记** | 2026-11-21（P4-A Task 10） |

## DI-20: `ENG SELFTEST` 之后实时状态被回滚到工厂态（工作工程自动存档 / FM6 银行读取钩子）

| 项 | 内容 |
|---|---|
| **背景** | 机制（代码推导，非现场观测）：`ENG SELFTEST` 跑完会调 `selftest_restore()`，把本 TU 的 `.data/.bss`（`linker.lf` 的 `SURROUND(sloop_selftest_bss)` 窗口）与 DSP 状态**回滚到 init 快照**——自检本义就是「从工厂态重跑 golden」。于是自检结束时：①引擎的实时状态（`trk[].p[]/step[]`、`song.g[]`）= 工厂态；②自动存档的「上次写过的 hash」`s_auto_hash` 在 `.noinit`（ADR-009 §8，正是为了不被 restore 清零），仍是自检前那个用户工程的 hash。两者不同 ⇒ 自检结束后的第一个满足门限的窗口（idle 2.5s + gap 20s + 无发声）会把工厂态 `st_save` 进 `OBJ_AUTOSAVE`，覆盖用户上次的工作工程；下次上电 `autosave_resume` 恢复的就是工厂态。**同一回滚也清掉 FM6 银行的读取钩子**（Task 7 评审 R25）：`eng_fm6.c` 的 `fm6_bank_read` 指针与 `fm6_bank.c` 的 `fm6_bank_cur/used` 都在同一快照窗口内，只有 `fm6_bank_boot()` 会重新安装它们——而它只由 `sloop_store_init`（上电）与 bank 公共入口（`STORE BANK …` / `sloop_store_bank_*`，ADR-009 §8 的入口重扫）调用。故**自检之后、下一次 bank API 调用或重启之前**，PTCH ≥ 8 的轨载入的是 `FM6_INIT`（钩子为 NULL 时的兜底）而不是银行槽里的 patch；bank 对象本身与 flash 字节不受影响，入口重扫后即恢复（`store` 场景 ⑫d 已覆盖）。 |
| **影响面** | 只有诊断入口 `ENG SELFTEST`（`device-selftest.py` 门禁也会跑它）。正常使用（上电/编辑/播放/切页）不触发。后果有两级：①「跑一次自检 = 用户工作工程被工厂态覆盖」，掉电重启后回到工厂态；②「跑一次自检 = 引用银行槽的音色改为播 init voice」，直到下一次 `STORE BANK …`（或任何 `sloop_store_bank_*` 调用）或重启。**门禁侧已防护**（Task 14 终审）：`device-selftest.py` 在自检前下发 `STORE AUTO OFF` 且**不恢复**，门禁会话的工作工程 autosave 不再被工厂态覆盖（bank 段断言本来就走 bank 入口）；用户手动跑 `ENG SELFTEST` 仍会踩到①的两级静默变化。 |
| **为何可延迟** | 自检是**诊断命令**、不在用户操作路径上；P4-B 的注入门禁都在脚本内显式 `STORE AUTO OFF`（并已改为「每次硬复位后重新下发」），`device-selftest.py` 也已按 (b) 的变体在自检前关 AUTO 且不恢复。P4-E Task 7 的 SYSTEM chip 已走独立 worker（自检后 autosave resume + AUTO ON），产品入口已恢复工作工程；本条目仅剩 **console `ENG SELFTEST`** 的既有诊断语义（按控制器裁决保持不变）。修法仍需区分诊断命令与存储语义，不宜顺带改变脚本门禁口径。 |
| **解决方向** | 三选一（P4-E 决策时记入 ADR）：(a) `selftest_restore()` 尾部用 restore 后的引擎状态 `proj_capture` 并刷新 `s_auto_hash`（= 自检结果不进 autosave，最省事）；(b) 自检结束时把 `s_auto_on` 置 0 且**不**恢复（用户须显式 `STORE AUTO ON`）；(c) 自检前把 autosave 对象备份到暂存、结束时写回（成本高，不推荐）。优先 (a)，并在 `store.sh` 的 ⑨f' 之后加一条「自检后 `autosave_hash` 不变」的断言；②的修法同批：`selftest_restore()` 之后补一次 `fm6_bank_boot()`（重新安装 `fm6_bank_read` 并扫 used 位），或在 `sloop_core_selftest` 收尾处调 bank 入口的重扫钩子。 |
| **触发条件** | 用户在设备上跑过 `ENG SELFTEST`（含 `device-selftest.py` 门禁）之后继续使用并掉电重启；或 P4-E 处理「自检/会话」语义时一并解决。 |
| **参考** | ADR-009 §5（自动存档阈值与启动顺序）、ADR-009 §8（`.bss` 快照窗口与 bank 入口重扫、R24 裁决）、`docs/dev/verify/4-pb-2026-11-21/task-7-mutation-probe.txt`（变异探针：删掉入口重扫后 selftest 之后的写丢同银行其它槽）、`firmware/components/sloop_core/src/store_tab5.c` 的 `sloop_store_autosave_tick`/`sloop_store_autosave_resume`、`firmware/components/sloop_core/src/selftest.c` 的 `selftest_restore()` 与 `.noinit` 说明、`firmware/components/sloop_core/linker.lf`（SURROUND 窗口） |
| **登记** | 2026-11-21（P4-B Task 6 落地时按代码推导确认；Task 6 评审 R21 修正措辞——不声称设备实测）；2026-11-22 Task 7 评审 R25 补入「FM6 读取钩子同批回滚」一项（标题与影响面扩为两级症状） |

## DI-21: `STORE TEST` 场景 ⑤ 的 1 字节 prog 依赖未加密分区（flash encryption 下会响亮失败）

| 项 | 内容 |
|---|---|
| **背景** | Task 8 的 torn-write 套件用 `sloop_hal_storage_prog(a + ST_PAYLOAD_OFF, &zero, 1)` 把当前副本 payload 的首字节改成 0x00（NOR prog 只能 1→0），制造「头合法、CRC 失配」的损坏。ESP-IDF 的 `esp_partition_write` 在**未加密**数据分区上允许任意偏移/长度（本机实测 `STORE TEST PASS 6/6`）；打开 flash encryption 后加密写按 16/32 字节块处理，未对齐/非整块的写会被拒绝或断言，场景 ⑤ 会返回失败 ⇒ `STORE TEST FAIL corrupt`。 |
| **影响面** | 只有诊断套件（`STORE TEST`），且仅在启用 flash encryption 的构建上。失败是**响亮**的（`corrupt` 场景 FAIL，不是假绿），不影响用户数据路径；但会挡住整条 torn-write 门禁。 |
| **为何可延迟** | P4-B–E 的 `partitions.csv`/`sdkconfig` 均未启用 flash encryption；这是「未来构建开关」的兼容性问题，不是当前缺陷。 |
| **解决方向** | (a) 把损坏写改成对齐的整块（如从 `ST_PAYLOAD_OFF` 起写 16 字节、内容取反原值的位与），保持 1→0 语义；(b) 或在 `sloop_store_test` 入口检查 `esp_flash_encryption_enabled()` 并跳过场景 ⑤（同时把 `cases` 降为 5、console 打印明确令牌，不能静默少跑）；(c) 或者改用 `st_erase` + 重写成不同内容来制造 CRC 失配（但会失去「只坏 payload、头仍合法」的精确性）。优先 (a)。 |
| **触发条件** | 任何启用 flash encryption（或安全启动配套的加密分区）的构建/发布前必须解决；否则 `STORE TEST` 在该构建上必然红。 |
| **参考** | `firmware/components/sloop_core/src/store_tab5.c` 的 `store_test_corrupt`、`sloop_hal_storage_prog`（`storage_flash.c`）、ESP-IDF `esp_partition_write` 的加密对齐要求、`docs/dev/verify/4-pb-2026-11-21/task-8-store-green1.txt`（未加密实测 PASS） |
| **登记** | 2026-11-22（P4-B Task 8 评审 minor 4a） |

## DI-22: `STORE FAULT` / `STORE RAWTEST` 不持 `s_store_lock`（autosave tick 可消费 arm）

| 项 | 内容 |
|---|---|
| **背景** | `STORE FAULT <nth> [half]` 只写 HAL 的原子计数（`sloop_hal_storage_fault_arm`），`STORE RAWTEST` 直接调 `sloop_hal_storage_erase/prog`；两者都不取 `s_store_lock`。若 `STORE AUTO` 为 ON 且 1s 自动存档任务在「arm」与「目标写命令」之间命中门限，tick 的 `st_save(OBJ_AUTOSAVE)` 会消耗这次 arm（成为第 nth 次写），目标命令就在没有故障的情况下执行——脚本会以为测了掉电窗口，其实没有。 |
| **影响面** | 仅诊断/注入路径：`scripts/inject/store.sh` 的 ⑬a 与 HAL 探针在每一步前都先 `STORE AUTO OFF`（且套件入口自己 `fault_clear`），所以当前门禁不受影响；风险是**未来新脚本忘记关 AUTO** 时静默测错。用户路径不使用 `STORE FAULT`（非用户命令），无产品影响。 |
| **为何可延迟** | ①所有现有注入脚本在 arm 前显式 `STORE AUTO OFF`（AGENTS §5.1 已写）；②`STORE TEST` 内部 arm+目标写都在同一把 `s_store_lock` 内完成，天然不受 tick 影响；③加锁方案会改变 console 诊断语义（`STORE FAULT` 是「跨命令」的预置动作，单次加锁无法覆盖 arm 与后续命令之间的窗口），需要先把「故障作用域」设计清楚。 |
| **解决方向** | (a) 引入显式的故障作用域：`STORE FAULT ARM` 后禁止 autosave（或把 `s_busy`/`s_auto_on` 临时置 0），由 `STORE FAULT CLEAR`/超时解除；(b) 或让 HAL 在 `s_busy` 时不消费 arm（把 tick 的写排除在计数外）；(c) 或在 `STORE RAWTEST`/`STORE FAULT` 帮助与回显里强制提示「先 `STORE AUTO OFF`」并在 arm 时检查 `s_auto_on`（回显警告/拒绝）。优先 (a) 或 (c)。 |
| **触发条件** | 任何新增「先 arm、后由另一条命令触发写」的注入场景；或自动存档阈值/任务周期调整让 tick 更容易插入命令之间。 |
| **参考** | `firmware/main/console.c` 的 `store_fault`/`store_rawtest`、`firmware/components/sloop_hal_tab5/src/storage_flash.c`（计数只由 erase/prog 递增）、`store_tab5.c` 的 `sloop_store_autosave_tick`（`store_trylock`/`s_busy`）、`scripts/inject/inject.py` 的 ⑬a |
| **登记** | 2026-11-22（P4-B Task 8 评审 minor 4b） |

## DI-27: 一次性 take 结果（`take_bars`）在设备脚本里不可稳定观测

| 项 | 内容 |
|---|---|
| **背景** | P4-C Task 6 按 spec/brief 让 `sloop_seq_rec_read` **消费**上游 `ft_bars`/`rec_go`（读即清零），`state_sync_from_engine` 每 30ms 读一次并把结果写进 `app_state_t.rec`。UI 定时器同一拍先 sync 再 draw，所以界面能看到；但 console `SEQ REC`/`STATE SNAP` 在注入命令到达时通常已晚于下一次 sync，读到 `take=none`/`rec_bars=0`（实测不稳定的窗口是 30ms + 串口往返 ~50ms）。 |
| **影响面** | 仅**观测/注入**面（Task 12 的 sequence 场景、将来的 take 提示 UI 若要「保持显示到用户确认」）。录音与 free-take 的实际结果（LEN/BPM/步内容/播放）不受影响；音频与状态机无影响。 |
| **为何可延迟** | 效果可由持久量断言（`ENG STEP`/`ENG SNAP`/`STATE SNAP bpm`/`PARAM P_SLEN`），不需要 one-shot 令牌；UI 的消费顺序正确。当前 30ms 窗口对人工使用无感。 |
| **解决方向** | (a) 把 take 结果 latch 到 `s_status`-style 的投影（`take_bars` + 一个 generation/`last_take` 字段），由 UI 显示后显式清；或 (b) console `SEQ REC` 读投影而不再直接消费快照（投影仍会被 sync 覆盖，需配合 (a)）；或 (c) 增加 `SEQ REC LAST` 保存最近一次 take 的环形记录。优先 (a)，代价是 `sloop_rec_snapshot_t` 加一个 generation 字段（POD 变化需同步 host 测试）。 |
| **触发条件** | Task 12 注入场景若需要断言「本次 take 是 1 bar / 被丢弃」；或 UI 需要把 take 结果做成可停留的提示。 |
| **参考** | `firmware/components/sloop_core/src/seq_tab5.c` 的 `sloop_seq_rec_read`、`firmware/components/sloop_state/src/state.c` 的 `state_sync_from_engine`、`docs/design/010-sequencer-arranger.md` §9 |
| **登记** | 2026-11-22（P4-C Task 6 评审 minor：take 结果观测竞态）；2026-11-23 Task 12/13：`sequence` 场景按**持久效果**（LEN/步表/播放/`ENG STEP`）断言、不读 one-shot 令牌，最终矩阵绿——条目保留（触发条件未消失：任何需要断言「本次 take 是 N bar / 被丢弃」的新脚本或 UI 提示仍会踩到） |

## DI-28: STEP 鼓 lane 位编辑是「30ms 投影读 + 整份 POD 写」，录音并发可能丢一位

| 项 | 内容 |
|---|---|
| **背景** | P4-C Task 9 的鼓格编辑按 brief 走 `CMD_DRUM_STEP_WRITE`：UI 从 `app_state_t.core.dstep_raw[c]`（每 30ms `state_sync_from_engine` 取的窗口投影）拷出整份 16 lane 字节，翻一位后把整份 POD 交给状态层写回。读（快照）与写（adapter 的引擎锁内 memcpy）是两次独立的引擎锁获取；若实时录音（`sloop_seq_drum_hit` → 上游 `drum_input/rec_hit`）在两者之间写了同一步的其他 lane，整份写回会把新录的位覆盖掉。合成轨的 `CMD_TOGGLE_STEP` 也是「先读步再写」的同类窗口（`cmd_toggle_step` 的 `sloop_core_read_step` + `write_step`/`SEQ_STEP_CLEAR` 两次取锁），只是它读的是紧邻的引擎真值而非 30ms 投影。**P4-C Task 10 fix round 1 扩展**：TRANSPORT 页鼓轨的 LVL/RAT 字段（`tr_action` 的 `SLOOP_TR_LVL_*`/`SLOOP_TR_RAT_*` 鼓分支）走同一条路径——从 30ms 投影 `dstep_raw[fs]` 读整份 POD、改选中 lane 的 2-bit 字段、`CMD_DRUM_STEP_WRITE` 整份写回；同一窗口同样会把并发录音写进同一步其他 lane 的 hit 覆盖掉（合成轨的 LVL/RAT 走 `CMD_STEP_EDIT`，adapter 单锁读改写，不受影响）。 |
| **影响面** | 只有「同一鼓步正被另一个写入者（实时录音/自动化）修改」且用户同时点/按该步 lane 位（或 TRANSPORT 改该步某个 lane 的 LVL/RAT）的窄窗口；丢的是新录的一位鼓 hit（下一次录音或再点可恢复）。无音频/状态机/持久化影响；注入脚本串行执行，不受影响。 |
| **为何可延迟** | brief 明确要求复用 `CMD_DRUM_STEP_WRITE`（整份原始 POD）；改成单锁 RMW 需要新增 adapter 入口（`sloop_seq_toggle_dstep_lane` 之类）+ 状态层命令 + host/state 门禁用例，属于接口扩张而不是本 UI 任务的完成条件。现有同类窗口（合成轨 toggle）也未被专门处理，修法应一次覆盖两者而不是只修鼓。 |
| **解决方向** | (a) 在 `seq_tab5.c` 增加「引擎锁内读-改-写单 lane」的窄 adapter（`on` 位、`lvl`、`rat` 三种字段都按 lane 参数化），状态层新增一条命令（返回新值供 TAP 回显），STEP 鼓格与 TRANSPORT LVL/RAT 都改调它；(b) 或让状态层在**引擎锁内**完成 read-modify-write（把当前 `sloop_seq_read_dstep` + `write_dstep` 合成一个入口，避免投影陈旧）；(c) 顺带把合成轨 toggle 改成同一形态（上游 `CMD_TOGGLE_STEP` 的读改写在 adapter 内一次取锁）。优先 (b)+(a)，可同时消灭三处窗口。 |
| **触发条件** | 任何「录音中进行步/lane 编辑」的门禁或人测场景；或 Task 12 的 sequence 场景要在 REC 进行中点击鼓格。 |
| **参考** | `firmware/components/sloop_ui/src/page_step.c` 的 `drum_toggle`、`firmware/components/sloop_ui/src/page_transport.c` 的 `tr_action`（鼓轨 LVL/RAT 分支）、`firmware/components/sloop_state/src/cmd.c` 的 `cmd_drum_step`/`cmd_toggle_step`、`firmware/components/sloop_core/src/seq_tab5.c` 的 `sloop_seq_read_dstep/write_dstep`、ADR-010 §6 |
| **登记** | 2026-11-22（P4-C Task 9 评审 minor：鼓 lane 位编辑的读改写窗口）；2026-11-22 Task 10 fix round 1 扩展到 TRANSPORT 鼓 lane LVL/RAT；2026-12-07 复核：页面入口现为 Sequencer 鼓格 `seq_lane_edit`（旧 STEP / TRANSPORT 页已退役），读改写窗口不变 |

## DI-29: `ENG SELFTEST` 汇总行可能被并发 `ESP_LOG` 从中间插入，device-selftest 假红

| 项 | 内容 |
|---|---|
| **背景** | P4-C Task 9 设备复验时，同一固件（`192b4fe`）两次全量自检里有一次出现：`ENG SELFTEST cases=182 identical=182 mismatch=0 health_fail=0 checks=7 check_fail=0 deterministic=1 expected=182 expected_checks` 被紧随其后的 `I (...) sloop_ui: 诊断期静默 OFF：…` 日志行**插入到同一物理行**；`scripts/device-selftest.py` 的 `SUMMARY = ^ENG SELFTEST cases=` 命中后立即停止读取，尾部 `expected_checks=7 main_rc=1 result=PASS` 丢失，`summary_fields()` 取不到 `result` ⇒ 打印 `DEVICE SUMMARY result=None`、`result=FAIL`、exit 1。另一次运行汇总行完整，182/182 PASS；截断那次设备侧计数也全部是 182 identical / mismatch 0 / deterministic 1（只缺尾字段）。证据：`.superpowers/sdd/2026-11-22-p4c-sequencer-arranger/task-9-selftest-interleaved.log`（摘要 `task-9-selftest-interleaved-summary.txt`）。 |
| **影响面** | 仅 `scripts/device-selftest.py` 门禁（和按日志 grep 的排障）：会把「设备实际 PASS」报成 FAIL，导致阶段矩阵假红/需要重跑。自检本身、引擎与音频无影响。 |
| **为何可延迟** | 概率低（当前只在同一行写入窗口撞上 UI quiesce OFF 日志时发生），重跑即可恢复；修法要么改门禁脚本的读取/解析协议，要么改 console 输出原子性，二者都需要单独验证，不宜在 UI 任务里顺手改门禁工具。 |
| **解决方向** | (a) 脚本命中 `SUMMARY` 前缀后继续读到 `sloop>` 提示符，把同一物理行的续行合并后再解析（并显式校验 `cases==expected`、`mismatch==0`、`deterministic=1`）；`result=` 缺失时按「计数一致 + 显式 WARN」处理而不是直接 FAIL。(b) 固件把汇总行放到没有并发 UI 日志的窗口（quiesce OFF 之前/之后若干拍），或用一次 `write()` 输出整行。(c) 给 console 输出加行锁/行缓冲（影响面最大）。优先 (a)+(b)，但门禁仍须保留 `result=PASS` 与 `identical==expected` 两条判据。 |
| **触发条件** | 任何 `ENG SELFTEST` 门禁；UI 定时器恢复日志、存储 tick 等并发 `ESP_LOG` 恰好落在汇总 `printf` 写入中途。 |
| **参考** | `scripts/device-selftest.py`（`SUMMARY`/`summary_fields`/`compare`）、`firmware/components/sloop_core/src/selftest.c`（汇总 printf）、`firmware/components/sloop_ui/src/ui.c`（quiesce OFF 日志）、`docs/dev/verify/4-pf-2026-11-24/task-2-root-cause-callstacks.txt`（原 DI-26 自检堆泄漏的根因；当时的泄漏让自检后的内部堆只剩 ~28KB） |
| **登记** | 2026-11-22（P4-C Task 9 设备复验：同一固件两次自检一次假红） |

## DI-30: TRANSPORT 聚焦步字段没有「音符光标」与精确 span 读口

| 项 | 内容 |
|---|---|
| **背景** | P4-C Task 10 的聚焦步字段（LVL/RAT/SPAN/SLIDE）在 TRANSPORT 页编辑；该页 **5D-2 Task 6 退役**后：① 逐音符 LVL/RAT 没有 UI 入口——钢琴卷帘只编辑音高 / 起点 / 时值 / 选择，步编辑对话框只有整步 ACCENT / SLIDE / 锁（`seq_notes` 会保留旧步的 lvl / rat 槽位，但不暴露给用户）；② 快照不含上游 2.8.3 的 POLY span（音符长到后续和弦下方时以 CONT 延续），console `SEQ EDIT SPAN` 仍只能以**可见 TIE 链长度**为基准，POLY 场景下目标值可能短于实际 span。 |
| **影响面** | 只有多音符和弦的逐音符 LVL/RAT 与「长音压在后续和弦下方」的 span：现在没有 UI 入口，只能用 console `SEQ EDIT` 精确编辑；单音符步、无 CONT 的普通长音完全准确。引擎/协议/持久化无影响（写的仍是上游字段，只是目标 index/长度由 UI 近似给出）。 |
| **为何可延迟** | 两项都需要新的状态投影（音符光标 = UI 局部态 + 快照里逐音符可读的 span），属 UI/快照接口扩张；TRANSPORT 退役后没有页面承载，适合随卷帘/步对话框的下一次交互完善一起做。 |
| **解决方向** | (a) 卷帘或步编辑对话框增加音符光标（上游 `note_k` 语义：走音符，含空步），LVL/RAT 用它当 `edit.index`；(b) `sloop_core_snapshot_t` 增每音符 span（或 `sloop_seq` 加一个只读 `sloop_seq_note_span(track, step, index)`，引擎锁内算 `span_len`），SPAN± 以它为基准；(c) 两项都要补 state/注入用例（和弦 k=1 的 LVL、CONT 长音的 span 往返）。 |
| **触发条件** | 用户报告「和弦里第二个音的力度改不了」；或 sequence 场景要覆盖 POLY span 的 UI 编辑；或 SONG/sequence 场景需要按音符编辑。 |
| **参考** | `firmware/components/sloop_ui/src/page_seq_roll.c`（卷帘音符模型与手势）、`page_seq.c`（步编辑对话框）、`firmware/components/sloop_core/src/seq_tab5.c`（`span_len`/`span_set`）、`third_party/sloop-fm1/firmware/src/ui.c`（`ui.note_k`/`note_span`）、ADR-005「TRANSPORT 录音、fill 与 pattern 工具区」§2（该页已退役） |
| **登记** | 2026-11-22（P4-C Task 10：聚焦步字段的已知近似）；2026-12-07（5D-3 收口：TRANSPORT 退役后入口消失，按 HEAD 重写） |

## DI-31: `SEQ_STEP_CLEAR` 对孤立 TIE 步是 no-op（上游 `step_clear` 会写回 REST）

| 项 | 内容 |
|---|---|
| **背景** | 适配层 `sloop_seq_step_edit(SEQ_STEP_CLEAR)` 的实现是「while `step_on` → `note_del`，再清 lock/micro/fill」；`step_on` 要求 `n>0 && time==ST_NOTE`，所以对**只有 `time=ST_TIE`、n=0 的孤立 TIE 步**循环一次都不进，time 仍停在 TIE。上游 `ui.c` 的 `step_clear()` 是 `memset(st,0)` + `time=ST_REST`，任何步（含 TIE 尾巴）都回到 REST。 |
| **影响面** | 用户在 `SEQ EDIT CLEAR <track> <step>` 或状态层 `STEP_CLEAR` 上清一个孤立 TIE 步时看不到变化；锚点步被单独清空后留下的 TIE 尾巴不会被同一条命令顺手清掉，后续 SPAN 以可见 TIE 链为基准时会多算（Task 11 `transport` 场景首轮中断后复跑踩到：SPAN 基点从 1 变 2）。正常 UI 路径（Sequencer 鼓格 / 卷帘点按）对 TIE 步按「空步 → 开音」处理，不直接依赖 CLEAR；`PATTERN CLEAR`（整轨）会整份 `step_clear`，不受影响。 |
| **为何可延迟** | 不是 Task 11 引入的行为，改动会触碰 P4-C Task 4 已冻结的 CLEAR 语义与 `seq-test.sh` 的既有断言；当前唯一可复现入口是「锚点步被清空留下 orphan TIE + 后续 STEP_CLEAR」这一窄路径，且注入脚本已用「开一步再清」自愈。 |
| **解决方向** | 把 `SEQ_STEP_CLEAR` 改成上游 `step_clear` 口径：`memset(&t->step[step],0)` + `time=ST_REST`（保留 LEN），补 `seq-test` 用例「孤立 TIE 步 CLEAR → time=REST」与 state/注入断言；确认 `PATTERN CLEAR` 与 undo 标记不被重复 memset。 |
| **触发条件** | 用户报告「清不掉某个 TIE 步」；或 Task 12 的 `sequence` 场景在中断复跑时需要稳定的 CLEAR 归一；或任何改动 CLEAR 语义的任务。 |
| **参考** | `firmware/components/sloop_core/src/seq_tab5.c`（`SEQ_STEP_CLEAR` 分支）、`third_party/sloop-fm1/firmware/src/ui.c`（`step_clear`）、`scripts/inject/inject.py` 的 `run_transport_tools`（归一注释） |
| **登记** | 2026-11-23（P4-C Task 11：中断复跑时发现；本轮只做脚本自愈，不改 CLEAR 语义）；2026-11-23 Task 12/13：`sequence` 的 ⓪ 归一与 DI-31 用例改用「开一步再清」，最终矩阵绿——CLEAR 语义本身仍未改，条目保留 |

## DI-33: warm reset 后 live section 不保留（上游保留 live section 及其 dirty 延迟写语义）

| 项 | 内容 |
|---|---|
| **背景** | 上游在 warm reset 后保留 RAM 中的 live section（并靠 dirty 延迟写补落盘）；本固件 `sloop_store_init` 先按四槽 fetch 覆盖 RAM 槽，再进入正常使用——捕获后若在 1s 任务的门限（停走带 + 无发声 + idle ≥1.5s + gap ≥5s）之前发生软复位/看门狗复位，该段在重启后回到 flash 旧值（硬复位同理，但语义上本就没有「保留」期待）。 |
| **影响面** | 仅「section 捕获后 ≤5s 内复位」的窄窗口；已落盘的段、歌曲顺序与工程槽不受影响（PER3 与 FUN6 各自 A/B 提交）。用户可见形态是「刚存的段重启后不见了」。 |
| **为何可延迟** | 正常使用路径（STOP 后等待 ≥5s 或继续编辑）会由 1s 任务落盘；`sequence` 场景实测 2.1s 内排空 dirty。与上游的差异只在异常复位，且完全对齐需要跨复位的 RAM 槽保活（PSRAM 分配/`.noinit` 指针所有权），属存储启动策略变更，不宜在收口任务里动。 |
| **解决方向** | 二选一：(a) 在可控重启路径（`esp_restart` 前/关机信号）同步 flush 所有 dirty 段与歌曲；(b) `sloop_store_init` 在检测到 warm boot 且 `.noinit` 槽指针有效时保留 RAM 槽并与 flash 比较，差异则保留 RAM 值 + 置 dirty（需先证明 PSRAM 内容在软复位后仍有效并处理分配器重入）。优先 (a)，并在 `sequence` 场景加「捕获后立即复位 → 段内容保持」的判别用例。 |
| **触发条件** | 用户报告「刚捕获的段在重启后丢失」；或 P4-E/P4-F 要求与上游 warm reset 语义一致；或引入关机/重启 UI 时。 |
| **参考** | `firmware/components/sloop_core/src/store_tab5.c`（`sloop_store_init` 的槽 fetch、`sloop_store_sections_tick`）、`.superpowers/sdd/2026-11-22-p4c-sequencer-arranger/task-8-report.md` §8.5、ADR-009 §6.1 |
| **登记** | 2026-11-23（P4-C Task 13 收口审计：Task 8 报告 §8.5 遗留） |

## DI-37: 采样名 / DSYN kit 名 / FM6 patch 名无屏上文本输入

| 项 | 内容 |
|---|---|
| **背景** | 采样槽名（8 字符，`smp_user_hdr_t.name`）、DSYN kit 名（8 字符）、FM6 patch 名（10 字符，`FP_NAME` 145..154）都只读显示/随文件或工厂值保留；P4-D 没有提供字符键盘/文本编辑 UI。console 也没有改名命令。 |
| **影响面** | 仅命名体验：用户无法在设备上给自定义采样/鼓 kit/FM6 音色改名，只能沿用上传文件里的名字或工厂名。播放、持久化、bank 存取不受影响（名字随对象/槽字节保存）。 |
| **为何可延迟** | P4-D spec §1/§7 明确列为非目标（屏幕软键盘 + 文本输入焦点模型是独立 UI 面）；现有名字在画面上可读，足以区分槽位。 |
| **解决方向** | (a) 复用 Tab5 Keyboard 的字符键做一个小型文本输入模态（8/10 字符 + 退格/确认），页面上把名字区域变成可点击入口；(b) 写路径分别落到 `smp_user_hdr_t.name`（须重算 header CRC 并走 `sloop_store_sample_*` 的提交路径）、`dsu.k[k].name`（置 `dsu_dirty`）、`fm6_patch[FP_NAME]`（`fm6_set_patch` 不 sanitize 名字，需保留哨兵语义）；(c) console 加 `SMP NAME`/`DSYN NAME`/`FM6P NAME` 诊断面并用 host/设备用例覆盖。优先 (a)+(c)。 |
| **触发条件** | 用户要求给采样/音色命名；或 P4-F 全页面验收把「命名」列进功能对齐清单。 |
| **5E 注记** | 5E 计划内：屏上文本模态让采样/DSYN/FM6 可改名，见 spec §7.3。5E-4 Task 19 起 FM6 页的 NAME 已接文本模态，写 patch 的 145..154：**COMPANION 随整 patch 下发**（Live 防抖 / Store 模式 Send）；**LOCAL 仍只进编辑缓冲**——`sloop_core_fm6_set` 对名字字段保持哨兵（`SLOOP_FM6_INVALID`），core 没有整名写入口。余项 = 给 core/状态层加一个名字写命令（或放宽字段 API），再让 LOCAL `Send` 落到 `fm6_patch[FP_NAME]`。 |
| **参考** | `firmware/components/sloop_core/include/sloop_core.h`（`SLOOP_DSYN_NAME`/`SLOOP_FM6_PATCH_SIZE`）、`sound_tab5.c` 的 FM6 名字只读哨兵与采样 header、`third_party/sloop-fm1/firmware/src/eng_sample.c`、ADR-011 §2/§6、P4-D spec §1 非目标 |
| **登记** | 2026-11-23（P4-D Task 12 收口审计） |

## DI-39: 输出路由只能 speaker-only（扬声器功放与耳机左声道共用 ES8388 LOUT1）

| 项 | 内容 |
|---|---|
| **背景** | P4-E Task 3（spec §5 D10）实现输出路由时按官方原理图（`Tab5_Schematics_PDF.pdf` 第 3 页，U14/C67/C68/U15）核对通路：ES8388 **LOUT1**(pin 12) 经 C68 22µF → 网络 `HPOUT_L`，**同时**接耳机左声道与 NS4150B 功放输入（100nF → R43 68K → INP；INN 经 R44 68K 接 AGND）；**ROUT1**(pin 11) 经 C67 → `HPOUT_R` 只到耳机右声道；**LOUT2/ROUT2(pin 15/14) 未连接**（真机 `AUD REG` 读回 `0x2E..0x31 = 0x21`）。扬声器与耳机左声道共用 LOUT1，不存在只靠 ES8388 音量寄存器把两者分开的组合——把 LOUT1/ROUT1 写 0（-33.5dB）是两者一起近静音——这是阶段 1 默认态人测无声的**最可能原因**（按原理图推断，未在设备上二分）。本条同时承接已关闭的 DI-6 的未决余项。 |
| **影响面** | 输出路由设置降级为 speaker-only：`sloop_hal_settings_set_output` 只接受 speaker，`AUD OUT headphone` 回 `AUD OUT ERR not_supported` 且状态不变，SYSTEM 页的 OUTPUT 行给不出可用的 HEADPHONE。另：扬声器**只重放左声道**（功放取 LOUT1），右声道/声像在扬声器上丢失。 |
| **为何可延迟** | 默认态（四路输出 0x21）扬声器与耳机都可用，是阶段 1 人测出声的实证态；缺的只是「切换」，不影响可听性。真正的路由要动功放使能（新的硬件副作用），不宜在设置页任务里顺手做。 |
| **解决方向** | (a) 用 **SPK_EN**（PI4IOE5V6408-1 @0x43 的 E1.P1，`bsp_feature_enable(BSP_FEATURE_SPEAKER, …)`）做路由：headphone = 关功放（耳机仍由 LOUT1/ROUT1 驱动）、speaker = 开功放；实现前先核实 BSP 该开关的确切副作用（是否连带其它电源域/静音时序）。(b) 扬声器单声道：在 HAL 输出级做 L/R 混音，或由引擎提供 mono 合成（产品裁决）。(c) DI-6 余项的人测：输出电平 `0x21` 与 `0x1E` 的听感差、底噪与合理默认音量；耳机通路单独听音；44.1kHz 音高复核（I2S 日志已证 44100，缺人耳）。 |
| **触发条件** | SYSTEM 页需要可用的 HEADPHONE 选项时；或人测报告扬声器底噪偏大 / 单声道不可接受时。(c) 在硬件旁做听音时顺手完成，完成后从本条删除。 |
| **参考** | `firmware/components/sloop_hal_tab5/src/sys_settings.c` 文件头、`docs/tab5-hardware.md` §3.2（含原理图链接）、`docs/dev/device-notes.md` §5、`.superpowers/sdd/2026-11-23-p4e-settings-page/task-3-report.md` §2.1、spec `2026-11-23-p4e-settings-page-design.md` §2.4/§5 D10（「扬声器 = LOUT2/ROUT2」的表述已被原理图否定）。已封存的证据包（如 `docs/dev/verify/4-pc-2026-11-22/`、`1-bringup-2026-11-19/`）里的 `DI-6` 是历史编号（R18：证据包不可变），即指本条 |
| **登记** | 2026-11-23（P4-E Task 3 评审修复；关闭 DI-6 并承接其余项） |

## DI-43: 内部堆余量仅 4KB + 平台设置的两处未验证项（worker 栈收缩已收口）

| 项 | 内容 |
|---|---|
| **背景** | P4-E 修复轮固件（`86711a4`，终审时的 HEAD 固件同构）的 1800s soak `internal_min` = **65,536B**，§5.5 门限 61,440B（60KB）⇒ 余量恰 **4,096B**；P4-D 同口径为 83,780B。P4-D→P4-E 少的 ~18KB 里，**SELFTEST chip 的 worker 当时占 16KB**（P4-E 时点；**此项已于 2026-11-24 收口**：栈 16,384→5,632，见「登记」）：当时 `sys_selftest.c` 的 `SYS_SELFTEST_STACK` 是 16384，`main.c` 在 UI 启动后 `xTaskCreate` 一次、之后 forever `vTaskDelay` 等 `CMD_SELFTEST_RUN`（栈与 TCB 常驻内部堆；`.noinit` 标记让它每 boot 只真正跑一次）。**刻意**在开机创建（任何泄漏之前）的理由**在当时成立**：这样栈落在内部 L2MEM；放到请求时再创建，DI-26 泄漏之后可能落到 LP SRAM（DI-40 的同款坑）。DI-26 已于 2026-11-24 修复，「开机创建」的做法保留——任务栈的落点不该依赖当时的堆形态。其余差额按终审笔记归 NVS（平台设置三键；推断，未逐项量测）。**同条登记终审 triage 的两项平台设置遗留**：(a) 播放中写 xrun 的用例只测亮度（LEDC），**VOLUME**（codec 互斥 + I2C）与 **NVS commit** 在流式期间的 xrun 影响没有机读覆盖——1s 任务的静默窗口会让 NVS 提交避开发声，但窗口判定（`audio_quiet`）与提交之间没有 codec 静音；(b) 键盘 RGB 颜色缓冲 `0x60..` 的字节序 **B,G,R** 取自 M5Tab5-Keyboard-Internal-FW 的寄存器语义，console `KBD RGB` 只发白色 `0xFFFFFF`，字节序错了机器看不出来（accent 为黄/品红/青时才会显色差）。 |
| **影响面** | 余量：任何新增的常驻内部 RAM（P4-F 的 USB host / USB-MIDI / 联动协议缓冲几乎必然要内部 DMA 内存）都可能把 soak 的 heap floor 顶穿；soak 门限本身不改。平台设置：(a) 只在「播放中调音量」这个用户路径上可能有可听的爆音/xrun，未观测到；(b) 只影响键盘灯颜色（亮度档位与开关已机读覆盖）。 |
| **为何可延迟** | 当前固件 soak PASS（xrun 0、min 65,536B ≥ 门限），没有功能性缺陷；worker 栈当时没有高水位读数（P4-E 修复波占用了设备门禁窗口）；2026-11-24 已实测峰值 4,148B、栈收到 5,632（见「解决方向」(1)）。平台设置两项是人测可兜底的可见性问题。 |
| **解决方向** | (1) **已收口**（2026-11-24：worker 收尾打印 `sys_selftest: stack hwm=<bytes>`，实测 16KB 栈的 hwm=12,236 ⇒ 峰值 4,148B，栈取 4,148+1,024 向上对齐 512 = 5,632；收尾 hwm=1,484）。(2) **P4-F 动工前重估 soak floor**：按 USB host/MIDI 的实际常驻量重新定 60KB 门限或明确记为「联动模式下不适用」。(3) xrun：给 `sys` ③ 的播放中 20 次写加 VOLUME 变化（0↔70）+ `ENG PERF` 3s 窗口 xrun 增量 = 0 的断言，并在播放中制造一次 NVS dirty 后的提交（或直接在 `sloop_hal_settings_flush` 的 commit 前后取 xrun 计数打印）；若测到 xrun，commit 期间做 codec 静音或把提交挪到停流窗口。(4) 键盘字节序：console 加 `KBD RGB RGB <r> <g> <b>`（或 `KBD RGB PROBE`）发纯红/纯绿，配合屏上色块截图做人眼对照；或读回键盘 FW 的颜色缓冲寄存器（若协议支持回读）。 |
| **触发条件** | (2) P4-F 第一个涉及 USB host/MIDI 的任务开工前（新增内部 RAM 分配之前）；soak 的 `internal_min` 低于 ~62KB 时立即处理。(3)(4) 用户报告播放中调音量有爆音，或键盘灯颜色与屏上 accent 不一致。 |
| **参考** | `firmware/main/sys_selftest.c`（`SYS_SELFTEST_STACK`、worker 循环）、`firmware/main/main.c`（`sys_selftest_start` 调用点）、`scripts/soak.py`（`HEAP_FLOOR`）、`docs/dev/verify/4-pe-2026-11-23/fix-soak-summary.txt`（min 65,536B）、ADR-007（音频任务栈的 L2MEM 分配）、`firmware/components/sloop_hal_tab5/src/sys_settings.c`（`sloop_hal_settings_flush`）、`firmware/components/tab5_keyboard`（`tab5_keyboard_rgb_set`）、P4-E spec §5 D2/D9 |
| **登记** | 2026-11-24（P4-E 整分支终审 I3；合并 triage 的 M10 余项与键盘字节序）；2026-11-24 P4-F Task 2：(1) 收口——开机 `internal_free` 79,799B（栈 5,632 固件的手工 chip 运行前读数；同一固件 `selftest-heap.py` 的 boot 读数为 79,863B，差为两次开机之间的噪声）对 69,111B（16KB 栈固件、`selftest-heap.py` 的 boot 读数）⇒ 约 +10.7KB，栈仍在 L2MEM（`sys_selftest: stack=0x4ff30a84`）；注意 worker 跑完 `vTaskDelete(NULL)` 自删，**chip 首次运行之后这 5,632B 会归还堆**（运行后实测 85,511B），16KB「常驻」只发生在 chip 的第一次运行之前。soak floor 的新读数由阶段收口 soak 重测；2026-11-25 P4-F Task 6：开机 `internal_free` **70,335B**（`UI sound` 后；Task 2 时 79,799B——LVGL 任务栈 7,168→10,240（R10）与输入任务栈 4,096→8,192（R13）共 +7KB）。按 P4-E 的经验（soak `internal_min ≈ boot − 3.5KB`）推算 ≈66.8KB；控制器备用的回缩方案：收口 soak `internal_min < 63KB` ⇒ LVGL 栈回 8,192、输入栈 6,144（R11/R14），门限不改——判定由 Task 10b 的长时 soak 给出 |

## DI-44: PRESETS 收藏（fav 16）无 UI

| 项 | 内容 |
|---|---|
| **背景** | 上游 2.7：PRESETS 页 KNOB 4 把当前声音加入/移除收藏（最多 16，置顶列表），随 settings 的 side record（FAVS 段）持久化。Tab5 PRESETS 页无此交互；side record 的 fav 字节逐字节保留。 |
| **影响面** | PRESETS 页缺少「收藏置顶」浏览方式；数据无损。 |
| **为何可延迟** | 非核心路径；P4-E 已保证 fav 字节不丢，随时可补。 |
| **解决方向** | PRESETS 页加收藏切换（chip 或键盘键）+ `CMD_PRESET_FAV`；读 `fav[]`（同 TU 可达）并镜像上游 `fav_toggle` 语义。 |
| **触发条件** | 用户在 32 用户预置 + 工厂预置间来回找同一个声音；或 P4-F 之后的 PRESETS 页改版。 |
| **参考** | `docs/design/012-feature-parity-checklist.md` §5 |
| **登记** | 2026-11-24（P4-F Task 1 功能对齐审计） |

## DI-45: EDIT 层实时擦除（走带中 MPC 式）未移植

| 项 | 内容 |
|---|---|
| **背景** | 上游 EDIT 层：按住 EDIT + 键 = 该音符/鼓声在走带中从播放头经过的每一步被擦除；另有 MUTE mode。Tab5 只有 Sequencer 鼓格 / 卷帘点按与 `SEQ EDIT DEL`。 |
| **影响面** | 实时演奏中无法「按着键擦掉某个音」；离线编辑不受影响。 |
| **为何可延迟** | 需要新的输入层（修饰键 + 音符键 → 按拍调用擦除），涉及 InputManager 层模型与录音并发（DI-28 同类风险）。 |
| **解决方向** | InputManager 增 EDIT 层：按住某键期间每个 30ms 拍/每步对选中轨调用 `SEQ_STEP_NOTE_DEL`（鼓：按 lane 清位）；人测手感。 |
| **触发条件** | 用户提出现场擦除需求；或 P5 输入层改版。 |
| **参考** | `docs/design/012-feature-parity-checklist.md` §5 |
| **登记** | 2026-11-24（P4-F Task 1 功能对齐审计） |

## DI-46: 鼓轨 MUTE mode（Sequencer 内静音某鼓声）未移植

| 项 | 内容 |
|---|---|
| **背景** | 上游 2.6：EDIT 层 + 黑键进入 MUTE mode，白键静音/恢复 Sequencer 里对应的鼓声（live，不擦除）。Tab5 无。 |
| **影响面** | 现场无法快速静音某个鼓 lane；可用 Sequencer 鼓格逐格清代替（破坏性）。 |
| **为何可延迟** | 同 DI-45 的输入层工作；非核心。 |
| **解决方向** | 与 DI-45 一并实现：lane 级 live mute，复用上游 `drum_mute` 位掩码（`ui_layers.c:787`，同 TU 可达）。 |
| **触发条件** | 用户提出需求；或与 DI-45 同批。 |
| **参考** | `docs/design/012-feature-parity-checklist.md` §5 |
| **登记** | 2026-11-24（P4-F Task 1 功能对齐审计） |

## DI-47: ARP roll（note repeat 层）未移植

| 项 | 内容 |
|---|---|
| **背景** | 上游 ARP 层：按住 ARP + 键 = 以 RATE（1/8…1/64）重复该音，锁定 tempo/swing；录音时写成 ratchet。Tab5 无。 |
| **影响面** | 演奏表现力缺一项；ARP 参数页本阶段补齐（Task 4），但 roll 是输入层功能。 |
| **为何可延迟** | 输入层 + 录音写入路径，和 DI-45/46 同类。 |
| **解决方向** | InputManager 增 ARP 层：按住期间按 RATE 调度重复 note-on；录音中经 `sloop_seq_drum_hit`/note 写入。 |
| **触发条件** | 用户提出需求。 |
| **参考** | `docs/design/012-feature-parity-checklist.md` §5 |
| **登记** | 2026-11-24（P4-F Task 1 功能对齐审计） |

## DI-49: SEL 层键盘行为（CHORD / KEYS SNAP·WHITE）未映射到 Tab5 键盘

| 项 | 内容 |
|---|---|
| **背景** | 上游 SEL 层：CHORD 模式下单指走和弦、黑键换和弦；KEYS = OFF/SNAP/WHITE 改变琴键行为。Tab5 键盘直接发原始音高；参数本身在引擎里（原 SCALE 页 5B-1 已退役）。 |
| **影响面** | 参数能改，但 Tab5 键盘上听不到 CHORD/KEYS 的效果（若引擎在 note-on 前由 ui_input 做映射）。 |
| **为何可延迟** | 需先核实上游是在 `ui_input.c` 做键位映射还是引擎内处理；属输入层。 |
| **解决方向** | 读 `ui_input.c` 的 keys/chord 处理，移植到 InputManager 的 note-on 路径（纯函数，host 单测）。 |
| **触发条件** | 若产品要求 SEL 层 CHORD / KEYS 在 Tab5 键盘上生效，则升级为必修。 |
| **参考** | `docs/design/012-feature-parity-checklist.md` §5 |
| **登记** | 2026-11-24（P4-F Task 1 功能对齐审计） |

## DI-50: 开机画面 / 开机音未移植

| 项 | 内容 |
|---|---|
| **背景** | 上游有 splash 与开机音（`splash.c`、boot sound）。Tab5 启动页 = SEQUENCER（5D-2 Task 6 起）。 |
| **影响面** | 观感差异；无功能影响。 |
| **为何可延迟** | 纯呈现；固件开机即启流，开机音需小心与流式启动顺序（不阻塞功能）。 |
| **解决方向** | display 就绪后 1–2 帧标题画面；开机音经 `sloop_core` 触发一次 note（停流或混入流）。 |
| **触发条件** | 产品化验收前。 |
| **参考** | `docs/design/012-feature-parity-checklist.md` §5 |
| **登记** | 2026-11-24（P4-F Task 1 功能对齐审计） |

## DI-51: VIS 可视化（12 风格）未移植

| 项 | 内容 |
|---|---|
| **背景** | 上游 VIS 屏读取 `vis_tap`（fx.c）画示波器等 12 种风格；Tab5 无。 |
| **影响面** | 少一个页面；`vis_style` 位保留。 |
| **为何可延迟** | 可视化需要持续重绘（LVGL 池/帧预算），当前没有承载页。 |
| **解决方向** | 可视化的落点未定（PLAY 页 5D-2 Task 6 退役）；若做，叠加 canvas 读 `vis_tap`（需 HAL 导出），先做 1 种风格；LVGL 池预算另评。 |
| **触发条件** | 用户提出需求；或 5F 壳确定新页面布局时。 |
| **参考** | `docs/design/012-feature-parity-checklist.md` §5 |
| **登记** | 2026-11-24（P4-F Task 1 功能对齐审计） |

## DI-55: 诊断期静默（`UI QUIESCE on/off`）每次转换泄漏约 40B 内部堆

| 项 | 内容 |
|---|---|
| **背景** | 定位 DI-26（已修）时的副产物：`UI QUIESCE on` / `UI QUIESCE off` 各使 `ENG MEM internal_free` 减少约 36–44B（连续 4 轮 on/off：−40/−44/−36/−40/−44/−36/0/−8——多数转换一次掉一次，但并非严格每次、量级也有波动，是否恒久泄漏未做长时间观测），`ENG AUDIO ON` 同量级；与自检无关（不跑任何 job 也出现）。`ENG SELFTEST` 命令因此每次仍带 ~36B 的残余（修复后两次全量的第二次差值 = 36B，`scripts/selftest-heap.py` 门禁 ≤1,024B）。临时 `CONFIG_HEAP_TRACING_STANDALONE`（带调用栈）的记录里**没有**对应的分配——不是经 `malloc/calloc/pvPortMalloc/heap_caps_*` 的路径，来源未定位（可能是 FreeRTOS/驱动内部不经堆封装的簿记，或 `heap_caps_get_free_size` 口径下的块合并/拆分）。 |
| **影响面** | 只在诊断期静默的进入/退出与启流路径：`ENG SELFTEST`（含 SYSTEM 页 chip）每次约 36B（修复 DI-26 后 `selftest-heap.py` 第二次全量前后差 = 36B）。正常播放/编辑/切页不触发。 |
| **为何可延迟** | 量级 ~40B/次：soak 口径下每轮自检一次可忽略；DI-26 修复后同一 boot 连续全量自检不再威胁内部堆。 |
| **解决方向** | 用 `heap_caps_get_info`（largest_free_block/free_blocks）与 `multi_heap` 块遍历对照前后差异，或对 `heap_caps_malloc_base` 之前的入口（`heap_caps_aligned_alloc`、`xTaskCreate` 的 TCB 等）逐项排除；定位后按根因修（不要在 quiesce 收尾做「堆整理」掩盖）。 |
| **触发条件** | soak 的 `internal_min` 逼近门限（~62KB）；或需要在同一 boot 内高频进入/退出诊断期静默的排障会话。 |
| **参考** | Task 2 进度记录 `.superpowers/sdd/2026-11-24-p4f-phase4-closeout/task-2-progress.md`（16:22–16:23 两次测量）、`firmware/components/sloop_ui/src/ui.c`（`sloop_ui_quiesce`）、`firmware/components/sloop_ui/src/input.c`（`input_quiesce_begin/end`）、`scripts/selftest-heap.py` |
| **登记** | 2026-11-24（P4-F Task 2 定位 DI-26 时的副产物） |

## DI-56: ADR-005 §5 的有序对纸面不变量在重测 base 下对最坏对不再成立（实测矩阵仍通过）

| 项 | 内容 |
|---|---|
| **背景** | ADR-005 §5 的不变式 `base + 源组 Σest + 目标页 est + 4,096 ≤ 63,120` 一直用 P4-C Task 11 的 **base = 11,624B**。P4-F Task 10a 用同一定义（`UI MEM` 的 `pool_used − Σdelta(已建页)`，只建 PLAY 的稳态）在 Task 7/9 的 transcript 上重测得 **13,95–14,25KB**（九组组签多 3 个对象、18 页注册表、ZOOM label，其余是会话内池历史）。最坏对 **SEQ→PRESETS 的账面因此是 63,104–63,404B——除最低点还余 16B 外都超过 63,120B，最多超 284B**；第二坏 SEQ→SONG 62,592–62,892 仍成立。实测（Task 7 `nav` ⑩，72/72 组对 × 144 目标页）全部 ≥4,096B，最紧 6,408–6,424B（Task 7 两轮：`task-7-nav-stdout.log` 6,408 / `task-7-nav-session1-stdout.log` 6,424）；Task 10b 在最终固件 `1e8587b` 上复测为 6,436 / 6,456B（`task-10b-nav-{stdout,rerun-stdout}.log`），即至今全部读数落在 6,408–6,456B——余量来自 est 表自身对实际页面占用的 ≈3KB 保守量。终审修复波之后的最终固件 `d317a72` 上最紧的一对换成 SEQ→FILE 6,620B（Task 10c），10c3 最终回归复测为 6,564B（`task-10c3-nav-stdout.log`，72/72 组对仍全部 ≥4,096B）——同一量级，账面结论不变。**5D-1a Task 2（2026-12-04）加 Sequencer 页（est 1,536）触发本条**：SEQ 组暂为 {SEQUENCER, STEP, TRANSPORT}（Σ est 33,792），SEQ→PRESETS 账面 64,688B ⇒ 超出 **1,568B**（`knob_test.c` 的 `UI_BOOK_OVERRUN_MAX` 同步钉住）；实测（`docs/dev/verify/5-pd1a-2026-12-05/task-2-pairs-*`，固件 `59f6cfd`）SEQ 三页全建 → PRESETS 首建后池剩余 **5,604B**、→ SONG 6,444B、→ FM6P 10,740B、→ SAMPLE 13,480B，SYNTH 全建 → SEQ 31,968B，均 ≥4,096。STEP/TRANSPORT 退役（5D-1b/5D-2）后 SEQ Σ est 降到 1,536；5E-5/5E-6 起 SEQ = {SEQUENCER 1,536, LIVE 1,024, PATTERNS 4,096} = **6,656**，全表 15 页 / Σest 99,840——账面仍满足 `base + 对值 + 4,096 ≤ 63,120`。 |
| **影响面** | 只是**账目**：真门禁（构建前 `free ≥ est`、构建后池剩余 ≥4,096B、`nav` ⑩ 的全矩阵）不受影响，当前固件没有功能缺陷。风险在于「照账面加页」：按旧 base 以为最坏对还有 2,344B 余量，实际纸面已是负的。5D-1a 起 SEQ 组三页期间实测最紧对余量从 ≈6.4KB 降到 5.6KB——再往 SEQ 组加页/抬 est 之前须先看 `nav` ⑩ 的最小池剩余（<6,144B 即本条触发条件）。 |
| **为何可延迟** | 实测余量 2.3KB 在 4,096B 底线之上；5E-5/5E-6 已各新增一页（PATTERNS/RECORDER）并新增第 9 组 REC，本条按「任何新增页/组/签开工前先核账」的触发条件继续有效。 |
| **解决方向** | 把 §5 的不等式改成**机读 base**：`UI MEM` 增一行 `base`（`pool_used − Σ GROUP sum_delta`），`nav` ⑩ 对每个有序对断言 `base_measured + 对值 + 4,096 ≤ 63,120`——现在这条断言对 SEQ→PRESETS 会红，届时须二选一：回收该对的 est 余量（PRESETS 12,800 / TRANSPORT 9,216 / STEP 23,040 对实测合计高 ≈3KB），或把 4,096 的 DI-19 余量按实测下调（弧线 mask 峰值 ≈2.6KB）。不要为了让账面好看而抬 est 或改门限。 |
| **触发条件** | 任何新增页/组/页签行的任务开工前；或 `nav` ⑩ 的最小池剩余 < 6,144B；或 LVGL 池扩容/缩容时。 |
| **参考** | `docs/design/005-ui-architecture.md` §5（base 定义）与 §5.5（终态账面 + 72 对实测表）；`docs/dev/verify/4-pf-2026-11-24/task-7-nav-stdout.log`、`task-7-nav-session1-stdout.log` 与对应 transcript；`scripts/inject/nav.sh` ⑩；`scripts/inject/inject.py`（`UI MEM` 解析）；ADR-008 §3（页级 est 与实测） |
| **登记** | 2026-11-25（P4-F Task 10a 文档收口时发现） |

## DI-57: SOUND 页眉对用户预置只显示 `USER nn`，不显示槽名（上游显示槽名）

| 项 | 内容 |
|---|---|
| **背景** | 终审 A1 修复（`b7c915a`）后，`sloop_core_sound_read` 投影 `t->user`，SOUND 页 PRESET 行与 `TAP` 回显在载入用户预置后显示 `USER nn`（nn = 槽号+1，同 PRESETS 页 `U01..U32`），不再是工厂预置名。上游页眉显示的是该槽的**名字**（`ui_draw.c:850` `up_name(user_of(t))`，默认名 `<ENGINE> <槽号>`，可自定义）。槽名在 flash 银行索引里，唯一入口 `sloop_store_preset_name` = 存储锁 + `up_boot()` 重扫；而投影在 30ms sync（LVGL 任务）里无锁读 `trk[]`，每次都去抢存储锁会在 flash 擦写期间卡住 UI 任务，故未取。 |
| **影响面** | 仅标签信息量：用户看到的是槽号而非自己起的名字；槽号可在 PRESETS 页对上名字。载入用户预置、PRESET ± 清 `user` 与上游一致；PRESET ± 只在当前引擎的工厂预置里步进是 Tab5 的按引擎设计（上游转的是跨引擎的单一列表，ADR-008 §8.10 / 终审 R19），跨引擎浏览列表由 5B-1 Task 6 的 SOUND 选择器（`page_sound_picker.c`）提供。 |
| **为何可延迟** | 不是错误标签（修复前才是——显示成工厂预置名）；阶段收口不新增依赖。 |
| **解决方向** | 在 `sloop_core_sound_read` 之外做「user 变化时取一次」：页面侧（`page_params.c` 的 update）在 `sound.user` 变化时调 `sloop_store_preset_name(user-1, buf)` 填一个页内缓冲，取不到（存储未就绪/槽空）回退 `USER nn`；注意这会让 LVGL 任务在 flash 擦写期间等存储锁（≤ 一次写窗口，量级同 SAMPLE 页的同步擦除），需在 `params.sh` 里加一条断言 `xrun` 增量 0 并评估 `lvgl_stack_free`。`preset_name[16]` 放得下 `USER nn` 与 12 字符槽名之一，但放不下 `U01 <名字>`（需 17 字节）。 |
| **触发条件** | 用户反馈想在 SOUND 页看到自定义预置名；或 PRESETS 页/页眉统一做「按名浏览」（原 DI-54，5B-1 Task 6 已由 SOUND 选择器关闭）时一并处理。 |
| **参考** | `firmware/components/sloop_core/src/desc_tab5.h`（`sloop_core_sound_read`）；`firmware/components/sloop_core/src/store_tab5.c`（`sloop_store_preset_name`）；`third_party/sloop-fm1/firmware/src/ui_draw.c:845-856`；ADR-008 §8.10（SOUND 页眉）。 |
| **登记** | 2026-11-25（P4-F 终审修复波） |

## DI-58: 开机偶发 BSP `pi4ioe5v6408` "Chip reset failed" abort

| 项 | 内容 |
|---|---|
| **背景** | 5A Task 4 探针期间 8 次开机出现 1 次：上电约 1.5s（日志 1.47s）IO 扩展芯片复位失败——`E (1473) pi4ioe5v6408: reset(252): Chip reset failed` → `ESP_ERROR_CHECK failed … bsp_io_expander.c line 23` → `abort()`；自动重启后正常，之后 7 次开机未复现。出错点是 BSP `esp_io_expander_new_i2c_pi4ioe5v6408()` 里的芯片复位检查。时刻早于显示/存储/USB host 的初始化（均 ≥ 约 3s），**与 5A 的改动无关**。 |
| **影响面** | 开机路径：独立模式与联动模式同样波及。表现为启动期 abort 后自动重启，启动延后数秒；运行期不受影响。冷启动/热复位/供电哪一项相关**未定性**。 |
| **为何可延迟** | 自动重启后即正常，复现率低（1/8）且无法按需触发；根因在 BSP 的上电时序，需要专项复现（多次冷启动计数 + 复核 PI4IO 复位到寄存器可读的等待），不是 5A 的范围。 |
| **解决方向** | BSP 升级（查 `espressif/m5stack_tab5` 新版本是否改了 `bsp_io_expander.c` 的复位/就绪等待）或复核上电时序。 |
| **触发条件** | 再次复现（日常开机、烧录后首启或阶段收口矩阵中出现），或 BSP 升级时。 |
| **参考** | `.superpowers/sdd/2026-11-26-5a-fm1-connect/task-4-report.md`（原始记录）；`firmware/managed_components/espressif__m5stack_tab5/src/bsp_io_expander.c:23` |
| **登记** | 2026-11-26（5A Task 4 探针发现，Task 6 文档收口登记） |

## DI-60: `usb_fm1` 的两处异常路径待加固（OUT transfer 永不完成 / `NEW_DEV` 时旧句柄尚在）

| 项 | 内容 |
|---|---|
| **背景** | ① **发送侧**：`usb_fm1_send_frame()` 提交 Bulk OUT 前置位 `s_out_inflight`，只有完成回调（或提交失败）才清；等回复超时只是返回 `ESP_ERR_TIMEOUT`。若该 transfer 永不完成（不回调），`s_out_inflight` 保持置位，之后每次发送直接回 `ESP_ERR_NOT_FINISHED`，而断开清理要求端点无在途 URB，待执行的清理会一直等。② **枚举侧**：`handle_new_dev()` 在 `NEW_DEV` 到达时若旧设备句柄 `s_dev != NULL`（上一次的清理尚未跑完，如快速拔插），新设备被 `usb_host_device_close` 并忽略，需再拔插一次才被接手。5A 冒烟未触发这两条路径。 |
| **影响面** | 仅联动模式（FM-1 链路）的异常恢复：① 发送侧永久失败直到断开清理完成；② 快速拔插后链路不恢复、`FM1 STATUS` 停在 `link=none`。独立模式零影响。 |
| **为何可延迟** | 两条都是异常/竞态路径，5A 的多轮真机运行（含探针期间一次偶然的断开/重连）未触发；受控拔插尚待操作员。5C 的主题就是断连恢复，届时一并设计。 |
| **解决方向** | ① 发送超时后显式取消在途的 OUT transfer（或让在途标记按序号失效——迟到的回调按 seq 丢弃），使清理不依赖「一定会回调」；② `NEW_DEV` 时旧句柄尚在则**排队**而不是丢弃：先对旧设备走完清理，再接手新设备。两条都补 host 侧的可注入测试（故障注入点）。 |
| **触发条件** | 5C（断连恢复）开工时必须处理；此前若 5A 冒烟的拔插步骤（`scripts/fm1-smoke.py` 步骤 7）出现「重插后不恢复」，立即处理。 |
| **参考** | `firmware/components/usb_fm1/src/usb_fm1.c`（`usb_fm1_send_frame` 的 `s_out_inflight`、`handle_new_dev` 的 `s_dev != NULL` 分支）；`.superpowers/sdd/2026-11-26-5a-fm1-connect/task-4-report.md` |
| **登记** | 2026-11-26（5A Task 4 终评遗留，Task 6 登记） |

## DI-61: `fm1_session` 的 `request()` 在「永远等待」超时下无法被链路断开唤醒

| 项 | 内容 |
|---|---|
| **背景** | `fm1_session.c` 的 `request()` 把 ≥2^31 tick（含 `portMAX_DELAY`）的 `timeout` 视为一直等：等单在飞互斥、发送、等回复三处都用 `portMAX_DELAY` 阻塞，唯一的出口是对应的信号量。链路断开时 `fm1_session_on_link(false)` 只清链路态、WATCH 与 INFO 缓存并通知 `fm1_session` 任务，不给 `s_reply_sem` 任何信号（它只在 `fm1_session_on_frame` 收到回复时给）。因此一个「永远等待」的请求方在拔线时既等不到回复也没有超时，会一直挂在 `xSemaphoreTake(s_reply_sem, portMAX_DELAY)`；若它还持着 `s_req_mux`，之后的请求方（会话任务协商、console `FM1` 命令）都只能等锁到各自的 400ms 上限后回 `timeout`。发送侧的 `usb_fm1_send_frame` 同样只靠 transfer 完成回调唤醒 `s_tx_done`，`DEV_GONE` 时库是否对在途 transfer 回调 `CANCELED` 未在本仓验证。5A 的全部调用方（console 与会话任务）都传 400ms，没有触发路径。 |
| **影响面** | 仅联动模式：将来任何以 `timeout=portMAX_DELAY` 调 `fm1_session_info/get/set/watch/ping` 的调用方（5C 的状态同步层与断连恢复最可能）。独立模式零影响。 |
| **为何可延迟** | 5A 没有调用方；头文件与函数注释已写明该语义，接口没有对外承诺「断线可唤醒」。 |
| **解决方向** | 二选一：① 链路断开给等待方一个出口——`on_link(false)` 给在等的请求补一次 `xSemaphoreGive(s_reply_sem)`，`request()` 醒来后先核对链路态、已断则回 `ESP_ERR_INVALID_STATE`（回复槽仍按 cmd/argc 核对，不制造假回复），并核实/补齐 `usb_fm1_send_frame` 在 `DEV_GONE` 下的唤醒；② 去掉「一直等」的承诺：`request()` 对 ≥2^31 的 `timeout` 套一个内部上限后回 `ESP_ERR_TIMEOUT`，头文件同步改注释。无论哪种，先补一条 host 侧可注入的断连测试（伪链路 + 永远等待的请求方线程）。 |
| **触发条件** | 5C（同步层与断连恢复）开工时必须处理；此前只要有调用方开始传 `portMAX_DELAY` 就立即处理。 |
| **参考** | `firmware/components/usb_fm1/src/fm1_session.c`（`request()` 的 `forever` 分支、`fm1_session_on_frame` / `fm1_session_on_link`）、`firmware/components/usb_fm1/src/usb_fm1.c`（`usb_fm1_send_frame` 的等待循环、`out_xfer_cb`）、`.superpowers/sdd/2026-11-26-5a-fm1-connect/final-fix-findings.md`（M-1） |
| **登记** | 2026-11-26（5A 终审修复波，final review M-1） |

## DI-62: `scripts/selftest-heap.py` 不捕获 `KeyboardInterrupt`

| 项 | 内容 |
|---|---|
| **背景** | `scripts/selftest-heap.py` 的 `main()` 只捕获 `(OSError, serial.SerialException, RuntimeError, TimeoutError)`。两次全量 `ENG SELFTEST` 各约 160s，等待期间操作员 Ctrl-C ⇒ `KeyboardInterrupt` 直接漏成 traceback：transcript 里没有 `# [selftest-heap] FAIL` 收尾行（`finally` 里的 `ENG AUDIO ON` 与关串口仍会执行）。与 `scripts/fm1-smoke.py` 修复前的同款缺陷（提交 63b8756 已为冒烟脚本修掉）。 |
| **影响面** | 仅门禁脚本的可读性与证据完整性：被中止的 transcript 没有结论行，事后按 transcript 判读的人看不到 FAIL 收尾。判定逻辑与固件零影响。 |
| **为何可延迟** | 不改变任何判定结果；Ctrl-C 是操作员的显式中止，恢复动作（`ENG AUDIO ON`）在 `finally` 里照常执行。 |
| **解决方向** | 与 `fm1-smoke.py` 同款：加 `except KeyboardInterrupt` ⇒ `ok = False` 并落一条 `# [selftest-heap] FAIL: KeyboardInterrupt: 操作员中止（Ctrl-C）`；`finally` 里的恢复再包一层 `except KeyboardInterrupt`，提示手动 `ENG AUDIO ON`。 |
| **触发条件** | 下一次改动 `scripts/selftest-heap.py` 时顺手修；或需要无人值守长跑（soak/阶段收口）之前。 |
| **参考** | `scripts/selftest-heap.py`（`main()` 的 `except (OSError, …)` 子句与 `finally`）、`scripts/fm1-smoke.py`（`run_device()` 的同款处理） |
| **登记** | 2026-11-26（5A 终审修复波，final review M-1） |

## DI-63: soak 渲染占空比余量偏紧：起点工程内容未归一 + 5A 渲染均值 +3.4% 待定位

| 项 | 内容 |
|---|---|
| **背景** | 5A 收口（2026-11-26，固件 `715fdae`）硬复位后的 30min soak：`duty_mean` 最大 **18.31%**，上限 18.88%（2× 阶段 2 静默渲染基线 9.44%），余量只有 0.57 个百分点；历史各阶段 soak 在 9–13%。同一次收口做了受控 A/B（同一已保存工程槽 0、各 600s、稳态 `render_mean_us` @601s）：5A 之前的 dev `f4b2026` = **1037µs（17.87%）**，5A `715fdae` = **1071 / 1071µs（18.45%）**。两个结论：① 历史 9–13% 与今天 ~18% 的差距来自 **soak 起点工程内容**（dev 固件同样 17.9%）——`soak.py` 不归一起点工程，占空比读数随设备上当时的工作工程而变，跨阶段 / 跨固件不能直接比较；② 5A 使渲染均值 **+34µs（+3.4%，约 +0.6 个百分点占空比）**，可复现（A = C = 1071），来源未定位（候选：USB host 常驻中断、输入任务 PSRAM 栈）。**2026-11-29 触发新读数问题**：Task 9 的 30min soak 在 t=1s 以累计 `duty_mean=20.40%` 超出 18.88%，随后降至 13.84%，`failures=0 problems=1`；固件 `audio_stream.c` 的 `render_us_sum/render_blocks` 与 console 的 `duty_mean` 均为本次启流累计值，首样本启动瞬态被后续窗口单调摊薄。 |
| **影响面** | `soak.py` 的占空比门禁：读数取决于起点工程，换一份更重的工程就可能越线；5B 起新页面的渲染预算余量（0.57 个百分点）。音频输出与 xrun 不受影响（30min soak `xrun=0`）。 |
| **为何可延迟** | 5A 的 +0.6 个百分点渲染开销已裁定为可接受（`docs/dev/closeout-phase5a.md` R36），且无 panic/WDT。2026-11-29 的启动瞬态读数不再靠原累计门禁误判：`soak.py` 改为相邻采样差分 `duty_window=(duty_mean[n]·blocks[n]−duty_mean[n−1]·blocks[n−1])/(blocks[n]−blocks[n−1])`，18.88% 上限不变；首样本无窗口不判，累计 duty_mean 仍记录，计数不增/回退显式失败。31 个既有样本重放的窗口范围 **13.31–13.87%**，稳态 20% 的负例仍失败。这解决的是测量口径，不代表起点工程未归一或 5A +3.4% 根因已闭合。 |
| **解决方向** | 已完成：以相邻计数窗口判定占空比并补启动/稳态自测。仍开放：① soak 起跑前把工作工程归一为固定参照工程（让占空比读数可比，也让上限有确定含义）；② 在 5B/5C 定位 5A 的 +3.4% 渲染开销（候选逐一对照：USB host 常驻中断、输入任务 PSRAM 栈），定位后再决定是压掉它还是把基线 / 上限口径作为门禁变更登记。 |
| **触发条件** | 2026-11-29 的累计均值启动瞬态已触发并完成窗口化修复。后续任一 `duty_window` 超限、计数回退/不增，起点工程归一化开工，或 5C 断连恢复开工时继续处理开放部分。 |
| **参考** | `docs/dev/closeout-phase5a.md` §4 / §5（R35、R36）；`docs/dev/verify/5-pa-2026-11-26/`（`soak-summary-20261126-150834.txt`、`ab-{A-5a,B-dev,C-5a}-summary.txt`、`ab-status.txt`）；`scripts/soak.py`（占空比判定）；`docs/dev/reference/verification-gates.md`「阶段收口 soak」行 |
| **登记** | 2026-11-26（5A 收口，裁决 R36）；2026-11-29 更新窗口化测量与触发证据，保留起点工程和 5A +3.4% 开放项 |

## DI-64: `ENG SELFTEST` 期间的 task-watchdog 报告（既有现象）

| 项 | 内容 |
|---|---|
| **背景** | 全量 `ENG SELFTEST`（约 160s，在 console 任务里同步跑完 182 例）期间，task watchdog 报一次：`Task watchdog got triggered. The following tasks/users did not reset the watchdog in time: - IDLE0 (CPU 0)`，随后的 `Tasks currently running` 是 `CPU 0: console_repl`、`CPU 1: IDLE1`。5A 收口的 `selftest-heap.py` 两次全量自检各出一条（`docs/dev/verify/5-pa-2026-11-26/41-selftest-heap.log`，时间戳 166754ms 与 325424ms）；`docs/dev/verification-log.md` 里登记通过的历史转录同款（如 `4-p0-2026-11-21/task-11-selftest-full-transcript.log`、`4-pe-2026-11-23/` 下的设备自检转录）。报告之后设备没有重启：同一会话里第二次自检照常完成，两次均 `result=PASS`。FM-1 已接条件下的同一检查（`5-pa-2026-11-26/att-heap.log`，时间戳 166174ms 与 324194ms）报告的是 `- IDLE1 (CPU 1)`、`console_repl` 在 CPU 1——没喂上狗的是**自检所在核**的 IDLE，核不固定。 |
| **影响面** | 只在诊断路径（`ENG SELFTEST` / `device-selftest.py` / `selftest-heap.py`）出现，每次多一组 `E (…) task_wdt:` 日志行。判定与运行期行为零影响，两个脚本都不因此失败。 |
| **为何可延迟** | 既有现象，非 5A 引入；不重启、不改变自检结果；用户操作不经过自检路径。 |
| **解决方向** | 先确认根因（自检循环长时间不让出所在的核 ⇒ 该核的 IDLE 喂不上狗），再二选一：在自检的用例循环里定期让出 / 复位任务看门狗（不得改变自检的时序语义与 182 例的确定性）；或确认无害后在文档里记为已知噪声并让门禁脚本忽略这几行。 |
| **触发条件** | 下一次改动 `ENG SELFTEST` 路径（`selftest.c`）或 task watchdog 配置时；或需要让自检期间的日志干净（无人值守长跑、按日志判读的自动化）时。 |
| **参考** | `firmware/components/sloop_core`（`ENG SELFTEST` 实现）、`firmware/main/console.c`（`ENG SELFTEST` 命令）、`scripts/device-selftest.py`、`scripts/selftest-heap.py`；`docs/dev/closeout-phase5a.md` §6 |
| **登记** | 2026-11-26（5A 终审修复波记账，收口时登记） |

## DI-65: `scripts/fm1-smoke.py` 的结论行对「无回复」类 error 的步骤归因不准

| 项 | 内容 |
|---|---|
| **背景** | 冒烟脚本的末行由 `verdict_line()` 生成：`FM1 SMOKE FAIL n/7 <首条失败>`，其中 `n = min(未通过的步骤集合, default=1) - 1`，即「首个失败步骤之前通过的步数」。`_verdict()` 先把转录里的 error 注记收进失败说明（步骤号从注记文字里的「步骤 N」取），无步骤号的 error 注记（「无回复」一类）不往集合里放任何步骤号；之后逐段检查时，缺失的段因为「已有失败说明」被 `continue` 跳过、也不计入集合。于是集合为空时 `n = 0`，结论行读作 `FM1 SMOKE FAIL 0/7`，而实际停在步骤 k。5A 终审修复波把它列为保持延后的小项（`docs/dev/closeout-phase5a.md` R32），修复波范围没有包含它。 |
| **影响面** | 仅门禁脚本失败时的可读性：结论行里的步骤计数偏低。退出码（失败 = 1）与 PASS / FAIL 方向不受影响；transcript 是串口原始回显，完整保留了各段的回显与脚本注记，可以人工判读实际停在哪一步。通过时（`FM1 SMOKE PASS 7/7`）不受影响。 |
| **为何可延迟** | 不改变任何判定结果；只在冒烟失败时才看得到，而失败本来就要人去看 transcript。5A 收口的两次冒烟都是 PASS 7/7，没有触发。 |
| **解决方向** | 给 error 注记带上步骤号（记录注记发生时的段，写进「步骤 N」的文字里），或在无步骤号时回退到「首个缺失段」——`_verdict()` 在已有 error 注记的情况下仍把第一个缺失的段计入集合，`n` 即为该段之前通过的步数；补一组内嵌样例到 `run_selftest()`（无步骤号 error + 之后各段缺失 ⇒ `FAIL k/7`）。 |
| **触发条件** | 下一次改冒烟脚本时；或 5C 断连恢复场景把它扩展成多段自动门禁时。 |
| **参考** | `scripts/fm1-smoke.py`（`verdict_line()`、`_verdict()`、`run_selftest()`）、`docs/dev/reference/verification-gates.md`「联动协议」行、`docs/dev/closeout-phase5a.md` §5（R32）、§6 |
| **登记** | 2026-11-26（5A 终审修复波记账，补证收口时登记） |

## DI-66: 其余工程快照场景缺少异常收口（评审明确要求不在本轮统一重构）

| 项 | 内容 |
|---|---|
| **背景** | `proj_snapshot_close` 已改为 hash 不符不擦诊断槽；`sequence` 已有异常尽力还原，`sound` 已有 `try/finally`。Task 9 复审时 `store` / `synth` / `sys` / `params` / `step_edit` / `transport` 六个入口恢复场景均无场景级 `try/finally` 或等价异常清理；**2026-12-07 复核（HEAD）**：`run_synth` / `run_step_edit` / `run_live` / `run_song` / `run_device` / `run_sync` / `run_seq` 已带 `try/finally`，`transport` 5D-2 退役；**仍缺的是 `store` / `sys` / `params`**。`nav` 的无空格回退 `nav.step` 同样在 open/close 之间没有异常括号（`run_nav` 无 `try/finally`）。普通入口恢复与快照路径都包括在内，不再只列三个快照名。 |
| **影响面** | 超时、串口错误或其它 `InjectError` 提前退出时，工作工程可能停在测试中途态，歌曲/REC/autosave 也可能未恢复。诊断槽里的入口快照仍在时，可手动 `STORE PROJ LOAD <slot>` 恢复；正常 PASS 路径不受影响。 |
| **为何可延迟** | Task 8 fix round 1 的评审只要求修 `sequence`；Task 9 本轮也明确把这些入口恢复的场景级异常括号列为 out of scope。正常路径的 LIVEHASH 断言与跨 `ScenarioRestart` 的快照基线仍保留；统一异常清理需要各自的故障注入验证，不能机械复制。 |
| **解决方向** | 给上述场景分别加 best-effort 异常收口：有快照时先确认诊断槽仍是入口快照再 LOAD，hash 不符不擦；手工入口向量则逐项恢复并核对。随后还原歌曲/REC/autosave，并 loud-fail 未验证步骤。复用 `sequence` / `sound` 的模式但不为共享 helper 改变现有场景语义；补超时/LOAD 失败/快照被覆盖三类测试。 |
| **触发条件** | 下一次修改这些入口恢复段或其公共 snapshot helper 时处理；若真机在这些路径发生异常中止，优先处理并记录恢复证据。 |
| **参考** | `scripts/inject/inject.py` 的 `run_store`、`run_sys`、`run_params`（5D-3 复核仍缺）、`run_synth` / `run_step_edit` / `run_live` / `run_song`（已带异常括号）、`nav_control_tap`、`proj_snapshot_load/close`；`run_sequence` / `run_sound` / `run_mixer`（已实现的异常路径示例） |
| **登记** | 2026-11-28（Task 8 fix round 1，Critical #1 的明确范围外项） |

## DI-67: SOUND 静态值文本缓冲依赖同步软件绘制

| 项 | 内容 |
|---|---|
| **背景** | `page_sound.c` 用静态 `s_value_text` 给全部槽格式化值文本，并以 `text_local=0` 交给 LVGL，避免逐槽逐帧分配；另有页内静态 `s_readout_text`。正确性依赖当前渲染配置：软件绘制单元、`LV_USE_OS=0`，LVGL 每帧同步 dispatch，下一槽改写共享缓冲前本次文本已消费。 |
| **影响面** | 若改为线程化/异步绘制或启用其它异步绘制单元，共享缓冲可能在绘制消费前被后续槽覆盖，导致值文本串槽或读取竞争；当前配置下不受影响。 |
| **为何可延迟** | 当前固件固定为软件绘制且 `LV_USE_OS=0`，同步 dispatch 前提成立，已有逐槽值显示设备证据；这是未来渲染配置变更的前置约束，不是现行缺陷。 |
| **解决方向** | 渲染改为异步/多线程时，给每槽独立文本缓冲，或改用 `text_local=1` 让 LVGL 持有副本，并复核生命周期、锁与内存开销；同步更新 `page_sound.c` 中描述此前提的注释。 |
| **触发条件** | 修改 `LV_USE_OS`、启用 GPU/DMA2D 等异步绘制单元、把绘制 dispatch 移到其它任务，或观察到值文本串槽时。 |
| **参考** | `firmware/components/sloop_ui/src/page_sound.c`（`s_value_text`、`s_readout_text`、`draw_text` 与槽绘制） |
| **登记** | 2026-11-28（5B-1 Task 9，Task 3 评审遗留） |

## DI-68: store 入口恢复缺少步/锁/鼓 lane 的通用写回通道

| 项 | 内容 |
|---|---|
| **背景** | Task 9 复审发现 `run_store` 的入口括号只含三条合成轨参数、全局与选中轨，而 ⑭ 旧格式 fixture LOAD 会整份替换步、锁、micro/fill 与鼓 lane。既有 `task-9-store-steps-*.json` 已能用 `ENG STEP`（192 个合成步）、`SEQ DSTEP`（64 个鼓步）与 `SEQ LOCK LIST` 完整读取这些内容，但读取不等于可恢复：5D-1b 起 console 有 `SEQ APPLY STEPWRITE`（整步写 n / note / time / flags / vel / lvl / rat），但它忽略 micro / fill（另有 `SEQ MICRO` / `SEQ FILL` 逐项写），且 `SEQ DSTEP` 仍只有读入口（底层 `sloop_seq_write_dstep` 没有 console 暴露）。整份项目快照也不能直接套用：store ① 会按既有设计擦除全部四个工程槽，快照无法可靠存活。 |
| **影响面** | store 在含非规范/非空步内容的任意入口工程上仍可能 LIVEHASH 漂移；现有正常 PASS 与参数向量相等不能证明整份工程逐位不变。其它场景与固件功能不受影响。 |
| **为何可延迟** | 本轮限定代码与离线自测、禁止新增固件命令；评审同时规定完整恢复若需超过约 80 行或新固件命令就停止，不得用部分修复冒充。现有设备证据已披露 nav/store 漂移，未伪称全绿。 |
| **解决方向** | 先选择并评审完整数据通道：一是新增受诊断冻结/走带守卫约束的原始 synth step + dstep 写命令（含逐字段读回与 host/设备测试）；二是设计不依赖四个会被场景擦除的工程槽的完整入口备份。实现后在 store 入口捕获所有可改写轨的 steps/locks/micro-fill/dsteps，收尾恢复并以最终 LIVEHASH entry==exit 为门禁；保留现有全部断言与四槽擦除测试。 |
| **触发条件** | Task 9 设备收口要继续宣称「任意入口工程 bitwise unchanged」之前必须解决；或下一次修改 store 的 ⑭ fixture LOAD / 入口恢复时处理。 |
| **参考** | `scripts/inject/inject.py` 的 `run_store` / `run_store_fields`、`eng_step` / `seq_dstep` / `seq_locks`；`firmware/main/console.c` 的 `ENG STEP` / `SEQ DSTEP` / `SEQ EDIT`；`firmware/components/sloop_core/include/sloop_seq.h` 的 `sloop_seq_write_dstep`；`docs/dev/verify/5-pb1-2026-11-26/task-9-store-steps-{before,after}.json` |
| **登记** | 2026-11-29（Task 9 复审，按完整恢复规模上限停止，未做部分修复） |

## DI-69: 焦点槽值弧改用 `UI_ACCENT` 后尚无专测像素锚点

| 项 | 内容 |
|---|---|
| **背景** | 5B-1 终审修复（`4991421`）把焦点槽的值弧从 `UI_TEXT_DIM` 改为 `UI_ACCENT`（spec 2026-11-26 §5.2 D8），焦点框保留。原 Task 3 的像素脚本 `docs/dev/verify/5-pb1-2026-11-26/task-3-pngcheck.py` 断言「BPM 值弧 = 次级文本色」，该断言对默认焦点槽（flat 0）已过时（已在 `verification-gates.md` 标为历史证据）；`sound` 场景与矩阵的现有锚点都没有单独断言焦点弧色，`sound_ring_probe` 135° 采样容差 16 对面板色/环色不可区分。 |
| **影响面** | 仅像素门禁的区分力：焦点弧色回归（改回 `TEXT_DIM` 或画错槽）不会被机器断言抓住，只能靠人眼读图与截图对比；功能与内存不受影响。 |
| **为何可延迟** | 终审修复波的设备证据含六张 SOUND 截图与矩阵联系表（人工目检仍对外），修复本身已由代码评审确认；补锚点需要按新色值重算采样点与容差，属于独立的小改。 |
| **解决方向** | 在 `sound` 场景 ⑦（或矩阵 SOUND 条目）加一条焦点槽值弧采样：焦点槽 135° 起点与 180° 点 == `UI_ACCENT`，非焦点槽同点 == `UI_TEXT_DIM`；容差按实测噪声收窄，并在 `verification-gates.md` 的 SOUND 行登记。 |
| **触发条件** | 下一次改动 `page_sound.c` 的槽/弧绘制，或 5F 换壳重排主题色时。 |
| **参考** | `firmware/components/sloop_ui/src/page_sound.c`（值弧绘制、`draw_slot`）、`scripts/inject/inject.py`（`sound_ring_probe`）、`docs/dev/verify/5-pb1-2026-11-26/task-3-pngcheck.py`（历史断言） |
| **登记** | 2026-11-29（5B-1 终审修复波复审遗留） |

## DI-70: SOUND 槽上下文发布的跨任务可见性只靠程序顺序

| 项 | 内容 |
|---|---|
| **背景** | `page_sound.c` 修好了「上下文在 `resolve_slots()` 完成前发布」的顺序问题（先 `s_ctx_valid=false`，解析完再赋值并置位），但 `s_ctx`/`s_ctx_valid` 是普通变量：两处独立存储在双核上可被编译器/CPU 重排，`sound_slot_cmd()` 在输入任务里可能看到新轨/新引擎而槽表仍是上一拍的 shown/locked。最坏后果是一次提前接受的写入用上一拍的锁定图（`cmd.a` 已是捕获的当前轨，且成员 id 静态），影响有界。 |
| **影响面** | 仅在「换轨/换引擎与另一任务的槽写几乎同时」的窄窗口；正常操作与全部注入场景未复现。 |
| **为何可延迟** | 后果有界（一次写入可能落到已应锁定的槽），复审判定为加固建议而非阻断项；修复要走临界区/原子发布，需要重新构建与复跑设备矩阵，放在收口之后更合适。 |
| **解决方向** | 用 `portENTER_CRITICAL`（如现有 `s_focus_mux`）同时保护 `s_ctx` 与 `s_ctx_valid` 的写与读，或把标志改为带 release/acquire 语义的原子量；若加故障注入，可考虑在解析中途延时并触发 `UI SOUND KNOB`。 |
| **触发条件** | 下次改动 SOUND 的上下文解析/槽写路径，或出现「换轨瞬间的写入落错槽」报告时。 |
| **参考** | `firmware/components/sloop_ui/src/page_sound.c`（`sound_read_context`/`resolve_slots`/`sound_slot_cmd`、`s_ctx`、`s_ctx_valid`）；5B-1 终审修复波复审（agent-322）NEW-1 |
| **登记** | 2026-11-29（5B-1 终审修复波复审） |

## DI-71: `sound` ⑪ 的 SOUND↔STEP 池往返判据对池历史敏感（同一固件上 −20B 与 −140B 并存）

| 项 | 内容 |
|---|---|
| **背景** | 5B-2 Task 4 fix 复跑时，同一 boot 在 `nav` / `sys` 之后**连跑两次** `sound`，两次都在既有断言「⑪ 10 次 SOUND↔STEP 往返后 `pool_free` 首末差 \|Δ\| ≤ 128B」上读到 **−140B** 判 FAIL（`task-4-fix-sound-run{1,2}-flake.txt`）；两次的**单次**最大下降分别是 68B / 96B，都在 128B 之内。硬复位后按原始顺序**先跑 `sound`**：425 PASS / 0 FAIL、Δ = **−20B**（`task-4-fix-sound.txt`）。是本轮之后固件/脚本与 5B-1 收口同口径（`sound` 代码路径未变），属池读数的历史敏感性：往返前后的 `pool_free` 取决于此前访问过哪些页面/堆碎片形态。 |
| **影响面** | 只影响 `sound` 场景 ⑪ 的**门禁结论可复现性**：按「nav/sys → sound」顺手串跑会假红。固件功能、内存安全与其它场景的池判据（`mixer`/`nav`/`params` 的过渡余量与往返）不受影响；阈值 128B 本身不应放宽（单次下降都在预算内，问题在首末差把多轮小回升/下降累积）。 |
| **为何可延迟** | 判据只在整轮 sweep 的收口口径上使用；单次 `sound` 首跑已通过并留证，不阻塞 5B-2 的机器侧任务。真正的修法（更好的 settle/预热口径或按轮斜率判定）需要多轮设备复现，放在收口之后更合适。 |
| **口径修正（终审 I2）** | 「硬复位 + 30s，先跑 `sound`」的**复位锚定顺序只降低假红概率，不构成通过保证**——DI-72 就是反例：同一顺序下 `mixer` 仍读到 −156B。因此：① 收口**不得**以单次 sweep 的绿色宣布池往返门禁为绿，须记录逐轮读数与「单次最大下降」，并在报告里同时给出本轮 Δ 与本条判据的已知敏感性；② 若单次出现越限，按「记录不隐藏 + 同顺序复跑一次」处置，两次读数都进证据包（复跑通过不等于门禁稳定）。 |
| **解决方向** | **改测量而不是阈值**：把「首末差」改为**按轮回归斜率 + 噪声包络**（逐轮序列的斜率置信区间 + 单次下降包络，判「单调下滑」而不是「首末差」），或改用每页 `UI MEM GROUP <name> sum_delta` 的组水位差（与池历史无关的 page-attributed 量）。改动前后各跑一轮「nav/sys → sound」复现与「复位 + 30s，sound 首跑」对照，证明假红消失且真回归仍能抓住。**不得**为提高通过率把 128B 放宽，也不得把「复跑一次通过」当作修好。 |
| **触发条件** | Task 6 / 5B 收口整轮 sweep 记录逐轮读数并在证据包写明本轮按 DI-71/DI-72 的敏感性；下次修改 `sound` ⑪ / `mixer` ⑧ 的采样/判据，或 LVGL 分配路径/池实现变更时一并改判据。 |
| **参考** | `scripts/inject/inject.py` 的 `run_sound` ⑪ 与池往返 helper（`mixer`/`sound`/**`device`** 共用；同一 128B 往返判据的第三处 = `run_device` ② 的 STEP↔DEVICE ×10，5B-3 起——判据文本已直接写明「对池历史敏感（DI-71/DI-72）」，越限时同样按「记录不隐藏 + 同顺序复跑一次」处置）；证据 `docs/dev/verify/5-pb2-2026-11-29/task-4-fix-sound.txt`、`task-4-fix-sound-run1-flake.txt`、`task-4-fix-sound-run2-flake.txt`、`task-4-fix-summary.txt`「sound 的池往返阈值」节 |
| **登记** | 2026-11-29（5B-2 Task 4 fix，`sound` 在 nav/sys 之后复跑失败的归因与口径） |

## DI-72: `mixer` ⑧ 的 STEP↔MIXER ×10 池往返判据同样对池历史敏感（同 DI-71 一类）

| 项 | 内容 |
|---|---|
| **背景** | 5B-2 Task 6 的复位锚定整轮 sweep（硬复位 + 30 s → `sound` 首跑 → `mixer` 第 2 条）中，`mixer` 的 `⑧ 10 次 STEP↔MIXER 往返后 pool_free 变化` 读到 **42628 → 42472（Δ=−156B）**，超过既有 128B 判据 ⇒ 1 FAIL、`EXIT=1`（`task-6-mixer-{stdout,transcript}-fail.log`）；逐轮 `42628→42624→42648→42596→42604→42508→42504→42508→42472→42504→42472`，**单次最大下降 96B**，同一段的「单次最大下降 ≤128B」断言为 PASS。硬复位后按**同一顺序**复测：**267 PASS / 0 FAIL**、`⑧ 42708 → 42736（Δ=+28B，最大单次下降 56B）`（`task-6-mixer-{stdout,transcript}.log`）。同轮 `sound` 复跑仍 425/0、⑪ 逐位相同的 `42076 → 42056（−20B）`。Task 4 的两次 `mixer` 读数分别是 `+72B`、`−56B`（均 PASS），本轮 −156B 是首次越限。 |
| **影响面** | 只影响 `mixer` ⑧ 的**门禁可复现性**（与 DI-71 的 `sound` ⑪ 同类：池首末差把零星回落累加，单次下降都在 128B 内）。固件功能、内存安全与其它场景的池判据（`sound` ⑪、`nav`/`params` 的过渡余量、SOUND↔STEP 往返）不受影响；**128B 阈值不应放宽**。 |
| **为何可延迟** | 首轮红已按「记录不隐藏」留档并复测通过，5B-2 的机器侧证据完整；真正的修法（按轮斜率/噪声包络或组水位判定）需要多轮设备复现，属收口后的测量口径工作。 |
| **口径修正（终审 I2）** | 本条是「复位锚定顺序 ⇒ 通过」的**反例**：`mixer` 恰在「硬复位 + 30s → sound → mixer」这个被 DI-71 锚定的顺序上首次越限（−156B），复跑同顺序才是 +28B。故复位锚定顺序**只降低假红概率、不是通过保证**；收口报告不得据此宣布池往返门禁为绿，须给出逐轮读数、单次最大下降与本轮的复跑对照。 |
| **解决方向** | 与 DI-71 合并处理：把「首末差」改为「逐轮斜率 + 噪声包络」，或改量 `UI MEM GROUP MIXER sum_delta`（page-attributed，不受池历史影响）；改动后各跑一轮「复位+sound+mixer」与「长 sweep 后 mixer」对照，证明假红消失且真回归仍能抓住。**不得**为通过率放宽 128B，也不得把「复跑一次通过」当作修好。 |
| **触发条件** | 5B 收口整轮 sweep 若再出现 `mixer` ⑧ 越限：按本条记录为已知历史敏感、不得放宽阈值、不得静默重跑隐藏；下次修改 `mixer` ⑧ 的采样/判据或 LVGL 池实现时处理。 |
| **参考** | `scripts/inject/inject.py` 的 `run_mixer` ⑧ 与池往返 helper（与 `sound` ⑪ 共用）；证据 `docs/dev/verify/5-pb2-2026-11-29/task-6-mixer-stdout-fail.log`、`task-6-mixer-stdout.log`、`task-6-sweep-summary.txt`、readme §6.4 |
| **登记** | 2026-11-29（5B-2 Task 6 设备全矩阵，`mixer` ⑧ 首次越限的留档与复测口径） |
| **再现实录（5B-3 Task 5b，2026-12-03）** | DI-74 修复固件 `2f6444a` 的复位锚定整轮 sweep（硬复位 + 30s → `sound` 430/0 → `mixer`）里 ⑧ 再读 **`41968 → 41812（Δ=−156B）`**、单次最大下降 80B，逐次 `[41924, 41900, 41844, 41888, 41908, 41884, 41880, 41800, 41820, 41812]`——与本条 5B-2 读数同值同签名；按本条口径留档 `task-5b-mixer-{stdout,transcript}-run1-fail.log` 并同顺序复跑：`mixer` 308/0、⑧ `41928 → 41856（−72B）`。阈值未放宽，复跑通过不视为门禁稳定。证据 `docs/dev/verify/5-pb3-2026-12-02/readme.md` §3.3。 |

## DI-73: SOUND 的 Voice 卡首槽（`P_LEVEL`）在鼓轨上可编辑但写的是死参数

| 项 | 内容 |
|---|---|
| **背景** | 5B-2 终审 C1 修了 Mixer 页的鼓轨推子（改用全局 `G_DRLVL`：上游 `drums.c` 的鼓总线增益读 `song.g[G_DRLVL]`，`fx.c` 只对 k < NPART 应用 `P_LEVEL`，编辑器协议也把鼓轨的 `P_LEVEL` 标为未用）。同一类死参数还在 SOUND 仪表盘上：`sound_layout.c` 的 Voice 卡首槽是 `TD(L_P_LEVEL)`——合成轨上是有效电平，鼓轨上 `drum_ok=1` 却被解析成「可编辑的轨道参数」，读写的 `trk[3].p[P_LEVEL]` 没有消费方（鼓轨的正确电平是 `G_DRLVL`，Drums 卡第 2 槽 `GS(L_G_DRLVL)` 已经能改它）。 |
| **影响面** | SOUND 页鼓轨上 Voice/LEVEL 槽可拖动、可键盘调值，但引擎不读；读数与真实鼓音量不一致（真实值在 Drums 卡）。Mixer 页已不受影响；参数持久化/自检 golden 都不读该槽。 |
| **为何可延迟** | 正确修法不是改一个 id：`sound_slot_t` 目前只有 `{scope,id,gate,drum_ok}`，没有「TRACK 参数在鼓轨上回落到某个 GLOBAL」的槽类型。要改就同时动 `sound_layout.{h,c}` 的成员表、host `sound_layout_test.c` 的期望表、`inject.py` 的 `SOUND_MEMBERS` 镜像（109 成员逐槽 scope/id 断言）与 `sound.sh` 的 109/101 槽数与 `UI SOUND STATS slots=` 判据——是一条跨 host/设备门禁的表结构改动，不宜塞进 5B-2 的终审修复波（那会让本波无法用既有 `sound.sh` 做回归）。 |
| **解决方向** | 二选一：① 在 `sound_slot_t` 增加「鼓轨回落到 GLOBAL id」字段（如 `drum_gid`），解析/写值/TAP/`UI SOUND CARD` 回显按选中轨取 scope+id，host 测试与 `inject.py` 镜像同步扩表；② 保持表不变，把 Voice 的 LEVEL 槽在鼓轨上下文里解析成 `G_DRLVL`（只动 `page_sound.c` 的解析与写值映射），并给 `sound.sh` 加鼓轨 Voice/LEVEL 的 `ENG DESC`/`PARAM GLOBAL 25` 断言。两种都要重跑 `sound-test.sh` + `sound.sh` + 矩阵 SOUND 条目。 |
| **触发条件** | 下次改动 SOUND 成员表/槽解析，或做「鼓轨可编辑槽与引擎真值一致性」的专项清理时；在此之前不得声称 SOUND 鼓轨 Voice/LEVEL 已可用。 |
| **参考** | `firmware/components/sloop_ui/src/sound_layout.c`（`X(5, "Voice", TD(L_P_LEVEL), …)`）、`firmware/components/sloop_ui/test/sound_layout_test.c`、`scripts/inject/inject.py` 的 `SOUND_CARD_SLOTS` 镜像、`third_party/sloop-fm1/firmware/src/drums.c`、`fx.c`；5B-2 终审 C1 的同类修复 `page_mixer.c`（`is_drum`/`mixer_set_level`） |
| **登记** | 2026-11-29（5B-2 终审修复波，C1 的同类死旋钮；按裁量登记为延迟项而非本波修复） |

## DI-75: soak 会改动工作工程（入口/出口 LIVEHASH 不等），且此前两阶段的 soak 记录多报了「前后一致」

| 项 | 内容 |
|---|---|
| **背景** | 5B-3 收口 soak（2026-12-03，固件 `9ce6688`、FM-1 未接、硬复位+30s→1800s/60s）通过，但 soak 结束后读 `STORE LIVEHASH` 为 `60F6F1F0`，入口是 `2DC52C3F`，`STORE STATS autosave_writes=1 autosave_hash=60F6F1F0`。soak 的动作循环（步编辑、micro/fill/lock 写后清、选轨、SONG 卡/条目导航、键盘音符）并非完全可逆，且有自动存档。5B-1（`task-9-soak3-*`）与 5B-2（`task-8-soak-*`）的 soak 记录只读了入口哈希就写成「入口/出口前后一致」——属多报，已在 `docs/dev/verify/5-pb1-2026-11-26/readme.md`、`5-pb2-2026-11-29/readme.md` 与 `verification-log.md` 就地更正为「入口读数；出口当时未读」。 |
| **影响面** | 跑过 soak 的设备，其工作工程会被改动并落盘（开发机上是测试工程，影响可接受；若在有用户素材的机器上跑 soak 则会毁内容）。soak 的门禁判定本身（堆/xrun/占空比/崩溃）不受影响。 |
| **为何可延迟** | soak 是压力工具，AGENTS §5.5 只要求其退出码与读数，未要求还原；`--section-capture` 等破坏性选项已默认关闭并有文档。 |
| **解决方向** | ① soak 入口把工作工程存进诊断槽（复用 inject 的 `proj_snapshot_open/close` 机制），收口 LOAD 并打印入口/出口 LIVEHASH；② 至少在 soak 摘要里打印入口/出口哈希与 `autosave_writes`，让「是否改动」可见；③ 文档写明「soak 后工程可能被改动，请勿在有用户素材的设备上跑」。 |
| **触发条件** | 下次把 soak 用在有用户素材的设备之前；或修改 `soak.py` 的动作循环/自动存档行为时。 |
| **参考** | `scripts/soak.py`；`docs/dev/verify/5-pb3-2026-12-02/task-8-soak-{entry,restore}.txt`；`docs/dev/closeout-phase5b3.md` §2；AGENTS §6「调研/记录失实被发现 ⇒ 就地修正并注明来源」。 |
| **登记** | 2026-12-03（5B-3 收口 soak 的出口读数） |

## DI-76: `fm1_ctrl` 工作壳的断链/重连路径只有 host 覆盖，真机拔插读数缺失（WAITING_OPERATOR）

| 项 | 内容 |
|---|---|
| **背景** | 5C-1 Task 2（2026-12-03，固件 `f0d907a`）的工作壳把 `fm1_ctrl_disconnect()` 接在「链路轮询 200ms」与「发送回 `INVALID_STATE`/`NOT_ALLOWED`」两处，内核侧的清空/计数/迟到 nack 忽略由 `scripts/fm1-ctrl-test.sh` 13 例覆盖；真机 17 项断言全过，但**拔线/重插一步未做**——执行代理无法物理拔插。曾用临时（未入库）console 命令切 USB-A 口供电（`bsp_feature_enable(BSP_FEATURE_USB, false)`，IO 扩展位 `USB5V_EN`）模拟：写成功但 FM-1 保持 `link=ready`，该位在本机接法下不切断 FM-1，模拟不成立。 |
| **影响面** | 仅联动模式断连恢复：`dropped_on_disconnect` 计数、`queue=0`、重连后队列保持清空且新 `SYNC ENQUE` 可用——三条在真机上尚无读数。独立模式零影响。另：该任务的设备脚本把 FM-1 原值只写进一次性转录，首轮崩溃后转录被重跑覆盖，FM-1 选中轨 id 2..16 的测试前原值丢失（现值见 `docs/dev/verify/5-pc1-2026-12-03/readme.md`「FM-1 状态」）。 |
| **为何可延迟** | 断连清空是纯内核语义（host 已覆盖），工作壳只是调用点；当前没有生产调用方入队（`SYNC ENQUE` 是诊断口），5C-2 初载 / 5C-3 `sync.sh` 才把它变成用户可见路径。 |
| **解决方向** | 操作员在场时按 `fm1-smoke.py` 步骤 7 口径补做：`SYNC HOLD on` → 入队 5 条 → 拔线 ⇒ `dropped_on_disconnect=5 queue=0` → 插回 ⇒ `link=ready watch=3 info=yes`、队列仍 0 → `HOLD off` → 新 `SYNC ENQUE` 送达；并把它写进 5C-3 的 `sync.sh`（拔插段沿用 smoke 的操作员在环写法）。5C-3 的 `sync.sh` 须把 FM-1 原值落盘到 `build/verify/` 的独立文件再开始写，收尾还原并逐项核对。**已落地**（5C-3 Task 4，2026-12-03）：`scripts/inject/sync.sh` ⑦b 段即此口径（`SYNC HOLD on` + 一条经执行端的待发项 → 拔线 ⇒ `dropped_on_disconnect` +≥1、`queue=0`、断线期间编辑被拒 → 重插 ⇒ `valid=1` 重载、新编辑到达），写前捕获 `fm1-orig-<时间戳>.txt` 与收尾逐项还原核对同在；无人执行时打印 `[操作员待办]` 并以 `Session.pending` 计数。 |
| **触发条件** | `sync.sh` 已落地（5C-3 Task 4）；闭合 = 操作员在场跑一次 `bash scripts/inject/sync.sh`（⑦b 段 PASS），读数登记后删本条。 |
| **参考** | `firmware/components/fm1_ctrl/src/fm1_ctrl_task.c`；`docs/dev/verify/5-pc1-2026-12-03/task-2-*`（`task-2-disconnect-sim.log` 为 VBUS 试验转录）；`docs/dev/verification-log.md` 5C-1 Task 2 行。 |
| **登记** | 2026-12-03（5C-1 Task 2 设备核对） |

## DI-78: `fm1_state` 的三条设备路径未验证：push 上行 / 8 Hz 播放态轮询 / 拔线·重插（WAITING_OPERATOR）

| 项 | 内容 |
|---|---|
| **背景** | 5C-2 Task 3 的只读设备核对 24/24（2026-12-03，固件 `258dd02`），但 FM-1 处于停止态且无操作员在场：`FM1 EVENTS total=0`（没有任何 push 到达过），LIVE 只走了 1 Hz 空闲路径，拔插需要物理操作（`USB5V_EN` 位在本机接法下不切断 FM-1，VBUS 模拟不成立，同 DI-76）。 |
| **影响面** | ① push 应用链（`fm1_session` push 订阅者 → `fm1_cli` 回调 `on_push` → `fm1_state_apply_push` → 唤醒工作壳）在真机上从未跑过；② 8 Hz 轮询对会话 PING 的挤占只有推理依据（任务优先级 3 < `fm1_session` 4）与 1 Hz 实测；③ `!link ⇒ mark_stale` 与重连自动 `load_all` 只有 host 单测的 `mark_stale` 纯函数覆盖。**评审修复轮（2026-12-03）新增两条同样只有代码审查/纯函数依据的路径**：④ `fm1_state_task_on_link`（断开 ⇒ 立刻 `stale`、重插 ⇒ 解除退避并重载；初载期间链路事件 ⇒ `mark_stale`）——`usb_fm1` 的 `on_link` 现在直接送到快照工作壳，但真机拔插仍没做过；⑤ 初载期间到过参数 push ⇒ `SYNC SNAP reload=1`、下一轮 `loads` 递增且新值落地（`fm1_state_push_seq` / `request_reload` 有 host 用例，壳的编排没有）；另 `SYNC LOAD` 在 INFO 无效时的 `no_info` / `no_link` 分支与「需升级固件不发 LIVE」的门都无法在当前 FM-1（2.8.5、链路正常）上触发。 |
| **为何可延迟** | 三项都需要操作员；快照目前没有生产消费方。 |
| **解决方向** | 操作员在场时按 `docs/dev/reference/verification-gates.md` 的 DeviceState 行补做：① 在 FM-1 上拧一个旋钮 ⇒ `SYNC SNAP PUSH changed ≥ 1` 且对应参数变化；② 在 FM-1 上按 PLAY（代理不得发 LIVE op ≠ 0）⇒ `SYNC LIVE` 的 `polls` ≈ 8 Hz、`playing=1`，PING 毫秒数不抬升、`timeouts` 不增；③ 拔线 ⇒ `SYNC SNAP valid=0 stale=1`（现在由 on_link 事件立刻标记，不必等 1s 轮询），重插 ⇒ `valid=1 stale=0` 且 `loads` 递增；④ 拧旋钮时紧跟着发一次 `SYNC LOAD`（初载进行中被 push 打断）⇒ 随后 `reload=1` → 一次自动重载后新值与 `FM1 GET` 一致；`no_info` / 需升级门两条需要断链或旧固件，没有条件就保持「未验证」。可与 DI-76 放在同一次操作员会话。 |
| **实测进展（2026-12-04）** | 用户在设备旁试用（固件 `0496caa` 的提示行修复版）：**① push 上行已确认**——`FM1 EVENTS total=45 changed=26 reload=19`、`SYNC SNAP PUSH changed=26`、快照 `loads=20`，用户确认 Tab5 页面随 FM-1 旋钮变化；同时 `SYNC STATS enqueued=19 acked=19`（下行也确认）。② 8 Hz 播放态轮询、③ 拔线·重插、④ 初载期间 push、⑤ `no_info`/需升级门**仍待操作员**。 |
| **触发条件** | `sync.sh` 已落地（5C-3 Task 4，与 DI-76 同批）：① push 上行与 ③ 拔线/重插由 `sync.sh` ⑦a/⑦b/⑦c 覆盖，无人执行时打印 `[操作员待办]`；闭合 = 操作员在场跑一次 `sync.sh`（⑦ 三段 PASS）并补 ② 的 8 Hz 播放态读数（FM-1 上按 PLAY 后看 `SYNC LIVE polls`、PING 毫秒数与 `timeouts`）。5D-1b Task 9b 起卷帘侧的 **STEP_CHANGED 单步刷新**同属本条：console 没有绕过执行端直写 FM-1 步的命令，`step_edit.sh` 的 ⑦ 无人执行时打印 `[操作员待办]`——操作员在 FM-1 面板上给 T0 改一步（如步 3 加音）⇒ `FM1 EVENTS step_changed` +1、`SYNC STEPS refresh` +1、`SEQ NOTES` 与卷帘出现 / 消失这一步（Now 下；Late 下该轨的步 push 被草稿忽略是既定行为）；可与本条同一次操作员会话补做。 |
| **参考** | `docs/dev/verify/5-pc2-2026-12-04/readme.md`「待办」；`docs/dev/verification-log.md` 5C-2 Task 3 设备核对行。 |
| **登记** | 2026-12-03（5C-2 Task 4 文档登记） |

## DI-79: 联动模式下 SOUND 页的动态描述符标签仍取本地轨（ITYPE/ESYNC/引擎钩子），且拒绝提示只在 SOUND 页

| 项 | 内容 |
|---|---|
| **背景** | 5C-3 Task 3 的页面直驱（`sloop_ui/src/view.c`，ADR-014 A.7）把 `P_E0..P_E7` 的描述符按 FM-1 该轨的引擎取、锁定规则跟设备，但 TP[]/INSERT/ENV SYNC 与引擎 `desc` 钩子的动态标签仍走 `sloop_core_desc_track_live(本地轨)`：上游 `track_desc()` 读 `track_t`，Tab5 侧没有设备轨的结构体。另：`edit_rejected` 的页面级提示（`NOT AVAILABLE IN COMPANION` / `FM-1 NOT CONNECTED`）只落在 SOUND 的提示/读数行；STEP / TRANSPORT 已退役，SEQ（5D-1b 起）与 SONG（5D-3 起）已有页内提示 / 状态行（`song_apply_result` 拒绝 ⇒ `BLOCKED`），MIXER 等其余页被拒时仍无可见提示。 |
| **影响面** | 仅联动模式：FM-1 轨的 ITYPE/ESYNC（或 LOFI/NOISE/PHYS 的模式槽）与本地同号轨不同时，P_IA..P_IC / ATK·DEC·REL / 引擎槽的**标签**可能不符（值、范围、可锁性与引擎槽不受影响）；在 MIXER 等无页内提示的页做被拒编辑时静默无反应（SEQ / SONG 已有提示；`KEY`/`TAP` 回显仍可查，console 侧 `state_apply` 回 false）。真机核对时 T0 本地引擎 0 / 设备引擎 2，引擎槽标签 8 条全部跟随设备（见 `task-3` 转录）。 |
| **为何可延迟** | 标签近似只在两机同号轨的 ITYPE/ESYNC 不同时可见；5D 接音序下发时这些页本来要重做（步进命令届时被接管而不是拒绝），提示随之一起落。 |
| **解决方向** | 描述符：给 `sloop_core` 加一个按上下文取描述符的入口（`sloop_core_desc_ctx(engine, drum, itype, esync, id)`，在 `desc_tab5.h` 里复用上游 `track_desc` 的五条规则），view.c 在联动下传入快照的 `params[P_ITYPE]/[P_ESYNC]`；引擎钩子的模式槽同理（钩子读 `t->p[P_E0..]`，需把快照的槽值喂进去）。提示：把 `edit_rejected` 并入其余页状态行（SONG 的 `song_apply_result` 已是模板），或 Device 页提示行也显示。 |
| **触发条件** | 用户报告「联动下 INSERT 标签不对」或「某页点了没反应」；或 5F 统一壳的状态栏时。 |
| **登记** | 2026-12-03（5C-3 Task 3） |

## DI-81: 联动模式下 Sound / Mixer 页没有模式标识

| 项 | 内容 |
|---|---|
| **背景** | 模式只在 Device 页可见（`MODE COMPANION` 强调色行 + 按钮文案变为 `LOCAL`）。Sound / Mixer 页没有任何「当前执行端是 FM-1」的标识——2026-12-04 用户进入联动后在其它页看不出自己处于哪个模式（叠加当时提示行只是纯文字、未真正进入联动的 UX 陷阱，已修）。 |
| **影响面** | 仅可感知性：用户可能对着页面以为在改 FM-1 而其实在 LOCAL（或反之）。功能与数据不受影响。 |
| **为何可延迟** | 页面页眉/壳在 5F 统一重做（状态栏是壳的一部分）；在 5F 之前的临时标识会占页眉对象预算且随后被替换。 |
| **解决方向** | 5F 壳的状态栏显示当前模式（LOCAL / COMPANION）与 FM-1 链路状态；若 5F 之前需要，可在 Sound/Mixer 提示行加 `COMPANION` 字样（零新增对象）。 |
| **触发条件** | 5F 壳设计时；或 5D 之前再次出现「不知道在哪个模式」的反馈。 |
| **参考** | `firmware/components/sloop_ui/src/page_device.c`（模式块）、`page_sound.c` 提示行、`docs/design/014-dual-mode-scheduling.md` §7 |
| **登记** | 2026-12-04（用户试用反馈） |

## DI-83: 步数据源的三处已知限制（自源 RELOAD 标记的 5 s 窗、单步刷新的同一步竞态、UI 重绘时整轨装载变慢）

| 项 | 内容 |
|---|---|
| **背景** | 5D-0 Task 4 的步数据区（`firmware/components/fm1_state/src/fm1_state_task.c`）有三处设计取舍：① `fm1_state_task_mark_self_reload()` 的标记只在 5 s 内有效——`SYNC HOLD` 把触发请求（5D-1 的 LIVE op 8）扣住超过 5 s 时，随后的 RELOAD push 按外源处理（整载 10 请求 + 步），不会漏、只是慢；② 单步刷新（`refresh_steps`）期间**同一步**再推一次 `STEP_CHANGED` 分辨不出来（`pending` 是位图），那一次修改要等静默 1.2 s 后的整轨对账才进快照；③ 整轨装载在空闲时约 80 ms，UI 重绘期间（工作壳优先级 3 低于 LVGL 4）约 240 ms。 |
| **影响面** | 仅联动模式音序页（5D-1 起）的时延与瞬时一致性，数据最终都会收敛；PING 不受影响（在 `fm1_session` 任务里，装载中 ≤2 ms）。 |
| **为何可延迟** | 三处都不丢数据：① 偏安全方向，② 有对账兜底，③ 远小于「≤ 3 s 或分批」的门限。5D-1 接页面时才知道这些时延在交互上是否可感知。 |
| **解决方向** | ① 标记改为在触发请求的**回执**里置位（`on_sync_result` 看到 LIVE_OP ok 再 arm），与 HOLD 无关；② `pending` 位图换成每步一个序号，或 `refresh_steps` 完成后比对 `fm1_state` 里的步签名；③ 需要时把步装载放到更高的优先级做，或让 LVGL 在装载期间让出（`lv_timer` 暂停）。 |
| **触发条件** | 5D-1 接 LIVE op 8（pattern 工具）与步编辑页之前复核①②；用户反馈「选轨 / 改步后音序页要等一下」时看③。 |
| **参考** | `firmware-map.md` `fm1_state` 节「5D-0 Task 4 步数据区」；`docs/dev/verify/5-pd0-2026-12-04/task-5-*`（装载耗时读数） |
| **登记** | 2026-12-04（5D-0 Task 4/5） |

## DI-84: 触摸面板的多点触控到不了 LVGL（esp_lvgl_port 只送第 1 个点；捏合缩放不可用）

| 项 | 内容 |
|---|---|
| **背景** | 驱动层是多点：`CONFIG_ESP_LCD_TOUCH_MAX_POINTS=5`，ST712x（本机 ST7121 批次）与 GT911 两个 `esp_lcd_touch` 驱动都按 `valid` 位填多触点（`esp_lcd_touch_st7123.c` `read_data()` 读控制器寄存器 0x0009 的 max touches）。但 `espressif__esp_lvgl_port` 的 `lvgl_port_add_touch()` 只建**一个** `LV_INDEV_TYPE_POINTER` indev，`lvgl_port_touchpad_read()` 只把 `touch_data[0]` 写进 `data->point`；多点仅在 `CONFIG_ESP_LCD_TOUCH_MAX_POINTS > 1 && CONFIG_LV_USE_GESTURE_RECOGNITION` 时经 `lv_indev_gesture_recognizers_update()` 送 2 个点给 LVGL 手势识别器，而本工程 `CONFIG_LV_USE_GESTURE_RECOGNITION` 未开（LVGL 9.6：pinch + rotate，默认 n，select LV_USE_FLOAT）。5D-1a Task 0 探测（2026-12-04）。 |
| **影响面** | 一切双指手势（Sequencer 鼓格/卷帘的捏合缩放、双指平移）。单指路径不受影响。 |
| **为何可延迟** | Sloop Go 的鼓格缩放有等价入口（Fit / ±）；5D-1a 裁决用工具条缩放按钮，功能不缺，只是少一种手势。 |
| **解决方向** | ① `sdkconfig.defaults` 开 `CONFIG_LV_USE_GESTURE_RECOGNITION=y`（重建 sdkconfig，见 DI-2；确认不引入新的编译警告与浮点开销）；② 页面订阅 LVGL 手势事件（或自建第二个 pointer indev 读 `touch_data[1]`）；③ 先用一条**临时只读**探测核实控制器实际上限触点数（寄存器 0x0009）与真机双指上报——注意不得经 LVGL indev 的私有 `driver_data` 偷句柄再读：`get_xy` 读后清 `tp->data.points`，会抢走 LVGL 的点；需人在屏上做双指动作。 |
| **触发条件** | 用户反馈「想捏合缩放」或 5D-1b 卷帘的手势设计需要双指时；任何 `sdkconfig.defaults` 变更任务可顺带做 ①。 |
| **参考** | `firmware/managed_components/espressif__esp_lvgl_port/src/lvgl9/esp_lvgl_port_touch.c:68,124-171`；`firmware/managed_components/espressif__esp_lcd_touch_st7123/esp_lcd_touch_st7123.c:104-150`；`firmware/managed_components/espressif__m5stack_tab5/src/bsp_display.c:470-546` |
| **登记** | 2026-12-04（5D-1a Task 0） |

## DI-85: 鼓步的读-改-写不与实时录音互斥（整步替换会盖掉同一瞬间的鼓击打）

| 项 | 内容 |
|---|---|
| **背景** | `CMD_DRUM_STEP_WRITE{b=step, p=sloop_dstep_t}` 是**整步替换**（上游 `dstep` 的 16 lane memcpy，ADR-010 §8）。页面侧的逐 lane 编辑（旧 STEP 页 `drum_toggle`、TRANSPORT 页鼓轨 LVL/RAT ±——两页 5D-1b / 5D-2 已退役；5D-1a Task 3 起 Sequencer 鼓格点格 / 拖画 / 力度拖动 `seq_lane_edit`）都是「`sloop_ui_step` / 状态快照读一步 → 改一个 lane → 整步写回」，读与写**不在同一把引擎锁内**（ADR-010 §9 只把 `CMD_ERASE_NOTE` 的音高删除原子化成了 `SEQ_STEP_NOTE_DEL`）。Sequencer 页把这条路径用得更重：拖画每个新格一条、力度拖动每换一档一条。 |
| **影响面** | 实时录音 / 自由录音正在进行、且鼓击打恰好落在「读」与「写」之间的几十微秒内、且是同一步 ⇒ 那一下击打（`rec_hit` 写进 `dstep` 的位）被整步替换盖掉。概率极低（窗口 ≈ 一次 `state_apply`，µs 级；录音击打由音频渲染块边界落步），停止态与 COMPANION 草稿（Task 4）不受影响。播放中写步对音频线程是原子的（单次 memcpy），不会读到半步。 |
| **为何可延迟** | 同一窗口自 P4-C Task 9（STEP 页鼓格）起就存在，未被实测命中；上游面板自身没有「编辑中录音同一步」的互斥。 |
| **解决方向** | 在 `sloop_core`/`sloop_seq` 加按 lane 的原子鼓步操作（`sloop_seq_dstep_set_lane(step, lane, on, lvl, rat)`：同一把引擎锁内读-改-写），状态层新增 `CMD_DRUM_LANE_WRITE{b=step, n=lane, v=on|lvl<<1|rat<<3}` 并让页面改走它；`CMD_DRUM_STEP_WRITE` 保留给整步来源（协议回执 / 工程装载）。host 门禁 = 引擎锁计数 1 + 并发击打不丢（`seq-host-test`，同 ADR-010 §9 的 ERASE_NOTE 用例）。 |
| **触发条件** | 5D-1b 给鼓格加 ratchet / 整 lane 编辑时顺带做；或用户报告「录音时点格丢击打」。 |
| **参考** | `firmware/components/sloop_state/src/cmd.c`（`cmd_drum_step`）；`firmware/components/sloop_ui/src/page_seq.c`（`seq_dstep_write` 注释）；`firmware/components/sloop_core/src/seq_tab5.c:302`（`sloop_seq_write_dstep`）；`docs/design/010-sequencer-arranger.md` §8/§9 |
| **登记** | 2026-12-04（5D-1a Task 3） |

## DI-91: section STORE 已用槽要按两次；链与 section 的真机核对待操作员

| 项 | 内容 |
|---|---|
| **背景** | 5D-1b Task 5 把 `CMD_REC_TOGGLE` / `CMD_CHAIN_*` / `CMD_SECTION_STORE` 映射到协议 v12 的 LIVE（ADR-014 附录 A.9），真机（2026-12-05，SLOOP 2.8.5 / proto 12）核对留下三处尾巴：① **已解决（5D-2 Task 2 评审修复）**：停止态发 op 4 回执 OK 但 `flags2` bit0（`rec_wait`）不翻转——根因是 `[4]` 只有 1 字节，设备 `editor_live.c` 的 `if (na >= 2u)` 把整条请求跳过；改为 `[4, 0]`（哑参数，上游 `Requests.live` 同此）后 2026-12-06 真机 `flags2` 0x02→0x03、首音起录（`recs=0x8`），`fm1_sync_test` 的 REC 断言同步更新；② STORE 到已用过的 section 设备只武装（`ui_layers.c layer_key` LY_SONG：`AGAIN: B`，3 s 内再按一次才 `section_store`），一个命令 = 面板按一次，武装态不在 LIVE 状态里；③ section LOAD / STORE 的**线上字节**仍没有在真机上走过：无人值守脚本不做 LOAD / STORE（控制器裁决：装载会改写四轨工作图案与 undo 栈，且没有保真的还原路径——合成步整步写把 lvl / rat 写 0）。**chain op 9 已闭合**（5D-3 Task 3 ⑩g，2026-12-07）：loop 走带中 commit 2 项 ⇒ `SYNC LIVE chain=2/0`，`SEQ APPLY CHAIN COMMIT`（op 9 `[9,0]`）清回 0/0——`[9,n,…]` 与 `[9,0]` 两条线上字节都在设备上走过（装载窗口另见 DI-111）。**已撤销的一条**：原 ②「chain 起了停不掉」的前提错了——上游 `editor_live.c` case 9 就是 `if (a[1] == 0u) { chain_n = 0; }`，不动 `live_req`，排队的 section 保留，正是本地「清 chain、保留已排队 section」的语义；按控制器裁决 `CHAIN_CANCEL` 与 `CHAIN_COMMIT` n = 0 在设备有链时发一条 `[9, 0]`（`fm1_sync_xlate`，host `case_xlate_chain_stop`），没有链时静默受理。 |
| **影响面** | COMPANION：往已用槽 STORE 第一次只武装；section LOAD / STORE 的线上路径未在真机上验证（字节与语义有 host 用例与上游源码为据）；chain op 9 已由 5D-3 Task 3 在设备上走过。LOCAL 不受影响。 |
| **为何可延迟** | 都不丢数据、不破坏状态：STORE 再按一次即存（3 s 窗口）；section LOAD / STORE 无人值守下不做（装载会改写四轨工作图案与 undo 栈）。 |
| **解决方向** | ② ADR-014 A.9 已记为已知差异，若要「一次即存」只能在执行端对已用槽连发两次（3 s 内），需先确认这是想要的产品行为；③ 操作员在场时点 SONG 页卡片做 LOAD / STORE 与 chain 的真机确认，或给脚本写一个带 lvl / rat / micro / fill / 锁的四轨还原器。 |
| **触发条件** | 首次有用户反馈「STORE 没存上」（②）；阶段收口全矩阵要求 sync 场景无 SKIP 之前（③）。 |
| **参考** | `third_party/sloop-fm1/web/EDITOR_PROTOCOL.md`「v12: LIVE」；`third_party/sloop-fm1/firmware/src/editor_live.c`（case 4 / 9）、`ui_studio.c`（`rec_toggle`）、`ui_layers.c`（`layer_key` LY_SONG）；`firmware/components/fm1_sync/src/fm1_sync.c`；`scripts/inject/inject.py`（`sync_live_mapping`）；ADR-014 附录 A.9 |
| **登记** | 2026-12-05（5D-1b Task 5）；2026-12-05 Task 5 评审改写（原 ② 撤销）；2026-12-06 5D-2 Task 2 评审修复（① 解决，REC op 4 补哑参数） |

## DI-103: 卷帘拖动没有边缘自动滚动

| 项 | 内容 |
|---|---|
| **背景** | 5D-1b 计划明确不做边缘自动滚动；当前手指拖到视口边缘时只更新预览，不继续滚动容器。 |
| **影响面** | LOCAL / COMPANION 合成轨的长距离移动、时值与群移；一次手势不能越过当前视口，鼓轨无关。 |
| **为何可延迟** | 有先 `UI SCROLL` / 触摸平移再拖的替代路径；不写错步、不丢数据。 |
| **解决方向** | 在 `page_seq_roll_gesture_move` 接近视口左右 / 上下边沿时按速率滚容器，并用同一滚量重算内容坐标与预览；补设备手势与边界钳位用例。 |
| **触发条件** | 用户反馈长距离拖动难用，或 5D-2 卷帘交互完善时。 |
| **参考** | `docs/superpowers/plans/2026-12-05-5d1b-piano-roll-step-dialog.md`；`firmware/components/sloop_ui/src/page_seq_roll.c`。 |
| **登记** | 2026-12-06（5D-1b 全分支评审修复波，补计划要求的条目） |

## DI-104: 卷帘工具状态不持久化

| 项 | 内容 |
|---|---|
| **背景** | SEL、♪、Q、TIE、行高与选择位图都是页内静态 RAM；计划明确不持久化。它们可跨同固件的页面重建保留，但复位后回默认值。 |
| **影响面** | Sequencer 合成轨的编辑偏好；步数据、工程与 COMPANION 设备内容不受影响。 |
| **为何可延迟** | 只是每次开机重设工具，不影响已保存图案；持久化还会引入 Q 两段式 armed 态是否保存的新契约。 |
| **解决方向** | 先决定哪些偏好应入 settings / NVS（选择位图不应持久化），再定义版本与默认值；Q 只持久化档位，不持久化待确认态。 |
| **触发条件** | 用户要求跨重启保留卷帘偏好，或设置页新增编辑器偏好切片时。 |
| **参考** | `docs/superpowers/plans/2026-12-05-5d1b-piano-roll-step-dialog.md` Task 6；`page_seq_roll.c` 的工具态。 |
| **登记** | 2026-12-06（5D-1b 全分支评审修复波，补计划要求的条目） |

## DI-106: 注入拆分原语（UI DOWN/MOVE/UP）的按住态在控制台断开时不清除

| 项 | 内容 |
|---|---|
| **背景** | 拆分注入的按住指针只有安全取消路径（quiesce 开启 / 注入或控制台复位 / 任何新的 DOWN·CLICK·DRAG·LPRESS）会清；USB-Serial-JTAG 没有断连钩子（`app_console_init()` 只在启动时跑一次），控制台会话结束不会触发清理。 |
| **影响面** | 仅诊断注入：断开后再开新会话，MOVE/UP 可能作用于被遗弃的手势；真实用户的触摸路径不经过注入 indev。 |
| **为何可延迟** | 任何新的注入命令或复位都会先安全取消（`inj_open()`）；门禁脚本每轮以硬复位起步。 |
| **解决方向** | 若 console 后续获得 USB 断连/会话钩子，在那里调同一个安全取消；或在注入层给按住态加超时。 |
| **触发条件** | 出现「上一会话 DOWN 后断开、下一会话手势错乱」的报告。 |
| **参考** | `firmware/components/sloop_ui/src/ui.c`（`sloop_ui_test_*`、`inj_open`）；5D-1b 修复波封顶裁决（残余项，评审 NOT ADDRESSED，主控裁决收口）。 |
| **登记** | 2026-12-06 |

## DI-107: 演奏音符的通道 / DR MAP 取上游默认，不读设备配置

| 项 | 内容 |
|---|---|
| **背景** | 联动演奏走原始 MIDI：通道固定为合成 1/2/3、鼓 10，鼓 lane → GM canonical 音高（`36,35,38,39,42,46,44,37,40,43,48,49,51,70,63,56`）。FM-1 的 GLO > MIDI（CH1/2/3、CH OTH、DR MAP，0 = OFF）是可配置的，但 INFO / TRACK_DUMP / LIVE 都不带这些值——读它要新增协议（当前 v12 没有）。 |
| **影响面** | 只在用户改过 FM-1 的 MIDI 通道 / 鼓映射时：音符会落到别的通道或鼓映射按 GM 而不是设备的 DR MAP 发声（与 Sloop Go 的行为一致——它也不读）。默认设备完全正确。 |
| **为何可延迟** | 上游默认就是本任务用的值；协议没有读口，猜测（例如从 DUMP 推）会造出错误的源。5D-2 的 Live 页不依赖设备配置可见。 |
| **解决方向** | 上游协议加一条读 MIDI 配置的请求后，在 `fm1_state` 快照里存 CH1/2/3、CH OTH、DR MAP，`fm1_sync` 的 `track_channel()` 与 `k_gm_note[]` 改为按快照查表（默认值不变）；同时给 Live 页一个只读提示。 |
| **触发条件** | 用户报告「FM-1 上改了 MIDI 通道后 Tab5 演奏不响 / 落到错误的鼓」；或上游协议出现配置读口。 |
| **参考** | `firmware/components/fm1_sync/src/fm1_sync.c`（`FM1_SYNC_CHANNEL_DRUM`、`k_gm_note`）；`third_party/sloop-fm1/web/EDITOR_PROTOCOL.md`「v12: LIVE」（notes / DR MAP）；`third_party/sloop-fm1/firmware/src/drums.c`（canonical lane 表）；5D-2 裁决（规格 §3.1 / §4）。 |
| **登记** | 2026-12-06 |

## DI-108: 队满丢新 / 断链清空会丢 note-off（含 KEY PANIC 走的同一可丢队列）

| 项 | 内容 |
|---|---|
| **背景** | 演奏音符与编辑共用 `fm1_ctrl` 的 FIFO（`SYNC_REQ_NOTE`）。队满时丢**新**项（`note_dropped++`），链路断开时整队清空（`dropped_on_disconnect`）；两者都可能丢掉一条 note-off。`KEY PANIC` 会逐条补发 note-off（与模式切换前的释放同走 `state_apply`），但它们与编辑共用同一条可丢队列——队满 / 断链时同样会丢。FM-1 对丢掉的 note-off 没有任何清音机制（协议没有 all-notes-off / sustain 命令）。 |
| **影响面** | 只在队列打满（16,384 条，正常演奏到不了）或拔线/链路重置时：FM-1 上可能留一个挂音，直到它的自然释放/下一个预置或 STOP。断线时设备本来就掉了，重插后 FM-1 的报告是全新会话。 |
| **为何可延迟** | 队满需要极端注入才能触发（host 用例覆盖计数）；断线时挂音随设备断连无意义。补发 all-notes-off 需要新协议或逐通道 128 条 note-off 洪泛，代价远大于收益。 |
| **解决方向** | 若上游出现 CONTROL/panic 命令，在 `fm1_ctrl_disconnect()` 与 `KEY PANIC` 的 COMPANION 路径上补一条设备侧清音；队列侧可给 NOTE 保留一个小配额（丢编辑而不丢音符）——两条都待协议/产品裁量。 |
| **触发条件** | 用户报告「拔线/狂按后 FM-1 有挂音」；或上游协议加清音命令。 |
| **参考** | `firmware/components/fm1_ctrl/src/fm1_ctrl.c`（队满丢新、`note_dropped`）、`src/fm1_ctrl_task.c`（NOTE 分支）、`firmware/components/sloop_ui/src/input.c`（`KEY PANIC` 逐条 note-off 经同一可丢队列）；5D-2 Task 2 评审（Important 1 的副作用登记）。 |
| **登记** | 2026-12-06 |

## DI-110: LOCAL 下 Live 页的 CPU 读口没有本地计量

| 项 | 内容 |
|---|---|
| **背景** | 5D-2 Task 3 把 Live 读口（punch / THROW / master / REC 掩码 / 电平表）接到本地引擎，七条 Live 命令（`CMD_LIVE_FX/THROW/MASTER/LIVE_ROLL/LIVE_ERASE/DRUM_TUNE/DECAY`）在 LOCAL 下全部有真动作。唯一剩下的缺口是 **CPU**：上游的 `song.cpu_q8` 由 `audio.c` 的音频 ISR 写（本板音频走 `sloop_hal_tab5` 的 I2S 任务，`audio.c` 不在 `sloop_core` 的 TU 里），本地没有等价的负载计量。`sloop_ui_live_cpu()` 在 LOCAL 下恒回 0。 |
| **影响面** | LOCAL 模式的 Live 页工具条 CPU 读数恒显示 0（页面按 N/A 画）。不影响任何编辑、演奏或 COMPANION 模式（那里读设备 LIVE 回复的 CPU）。 |
| **为何可延迟** | 需要一条新的音频负载埋点（在 `sloop_hal_tab5` 的渲染任务里按块计时，向上暴露一个窄读口），与 Live 页的交互无关；0 也不会被误当成「设备说 0」（页面按模式标 N/A）。 |
| **解决方向** | 在 `sloop_hal_tab5` 的音频任务里按块取 `esp_timer` 差值，做与上游同口径的 IIR 平滑（`(old*15+new)/16`），经 `sloop_core` 暴露 `sloop_core_cpu_q8()`（或直接放进 `sloop_live_t`，与 `sloop_seq_live_read` 同口），`view.c` 的 LOCAL 分支改读它。 |
| **触发条件** | 用户要求 LOCAL 下也看到 CPU；或 5E 的 Recorder/UAC1 需要同一份负载数据。 |
| **参考** | `third_party/sloop-fm1/firmware/src/audio.c:87`（`song.cpu_q8` 的算式）、`editor_live.c:167`（上报口径 `clamp(cpu_q8*100>>8, 0, 127)`）；`firmware/components/sloop_ui/src/view.{h,c}`（`sloop_ui_live_cpu`）；5D-2 Task 3。 |
| **登记** | 2026-12-06（由 DI-109 拆分：DI-109 的其余部分已在 Task 3 解决） |

## DI-111: 联动下 chain commit 会在设备的**下一小节**装载 section——无人值守脚本靠时间窗口避开，不是协议保证

| 项 | 内容 |
|---|---|
| **背景** | 5D-3 Task 3 的 `song.sh` ⑩g 在 loop 走带中提交 2 项 chain（`LIVE op 9 [9,2,…]`）验证 `SYNC LIVE chain=2/0`，随即用 `SEQ APPLY CHAIN COMMIT`（op 9 `[9,0]`）清链。上游 `editor_live.c` case 9 在受理时把首个 section 置 `live_req`，设备会在**下一小节边界**装载它（BPM 82 约 3 s）；脚本是在刚过小节边界时提交、并在同一小节内清链，实测两次都未触发装载。但「提交 → 清链」与「小节边界」之间没有协议保证，只是时间窗口。 |
| **影响面** | 仅 COMPANION 的链测试：若清链晚于设备的下一小节装载，FM-1 的**工作 loop**（四轨图案 / undo 栈）会被用户 section 覆盖；歌曲编排（BK 对象 48..83）本身可经 `FM1 BKGET` / 逆编辑还原。LOCAL 与不带链的 SONG 段不受影响。 |
| **为何可延迟** | 窗口窄（提交点固定在刚过小节边界）且两次运行未触发；与 5D-1b「无人值守不做 section LOAD」的裁决同族——真正的解法要么改变测试时机，要么给脚本一个保真的四轨还原器，都不宜在收口文档里临时改。 |
| **解决方向** | ① 在提交前用 `SYNC LIVE` 读设备步号 / `song.bar`，确认刚过边界且剩余小节时间 > 清链往返（或 `SYNC HOLD` 把清链排在 commit 之后、同一批放行）；② 若仍需在任意时刻测，收口前先做四轨全量捕获（`FM1 STEPDUMP` ×4 + micro/fill/锁 + `FM1 TRACKDUMP`），装载发生后逐项还原；③ 或把 chain 安装/停止拆成「停止态只测拒绝 + 走带中只测 `chain_n` 读回、不实际放行到下一小节」的两段。 |
| **触发条件** | 无人值守 `song.sh` 在链段之后出现 `FM1 STEPDUMP` 与写前捕获不符、或 FM-1 工作 loop 被用户 section 改写；或上游把「chain 首项装载」改成可取消 / 可查询的显式请求时。 |
| **参考** | `scripts/inject/inject.py` 的 `run_song` ⑩g；`.superpowers/sdd/2026-12-07-5d3-song-page/task-3-report.md` §6.2；`third_party/sloop-fm1/firmware/src/editor_live.c`（case 9）、`ui_layers.c`（`layer_key` LY_SONG）；ADR-014 附录 A.9；DI-91 ③ |
| **登记** | 2026-12-07（5D-3 Task 3 报告 §6.2） |

## DI-112: SD 已插时首次 FATFS 目录读取有 ~4KB 内部堆瞬态，可把 `internal_min` 压到 61,440 门限下

| 项 | 内容 |
|---|---|
| **背景** | 5E-1 Task 2（`sloop_fs`）设备验证发现：`FS STAT` 前后 `ENG MEM` 的 `internal_min` 为 65,244 → 65,188（≥61,440，通过）；但随后执行 `FS LS storage /`/`FS LS storage /in` 与 `FS PUT` 的完整序列后，`internal_min` 降到 **60,156–60,244**。逐点测量表明下降发生在 IDF VFS/FatFs 的**首次 `readdir`**（`FS LS`）里，是一次约 4.1KB 的内部堆分配/释放；`internal_free` 基本不变（64.8KB 左右），无泄漏。**5E-2 Task 8 复审（2026-12-08）已定位到具体分配点**：不是 FATFS 每文件缓存，而是 `esp_flash_read()` 对非 DRAM 目标调用 `get_buffer_malloc()`（`components/spi_flash/spi_flash_os_func_app.c`）临时分配 **4 KB 内部 DMA 冲击缓冲**——FATFS 窗口/文件缓存落在 PSRAM（`FF_MAX_SS=4096`、`CONFIG_FATFS_ALLOC_PREFER_EXTRAM=y`），首次 `stat`/`open`/`readdir` 的目录扇区读就会触发；逐阶段读数：`read_all` 前 min 63,468 → 首次 `stat` 后 59,368（−4,100），fopen/fread 只再 −88/−220。`CONFIG_FATFS_PER_FILE_CACHE=n` 实测**不改变**该峰值。**同上轮修复**：SD 已改为按需挂载（`sloop_fs_ensure(FS_SD)`；`FS STAT` 不触发）——开机不挂卡、不探测（`FS STAT` 报 `sd ready=0`，`ENG MEM` `internal_free=66,671 / internal_min=66,160`，SD 已插、FM-1 已接），`FS SD MOUNT`/录音/导入/`FS LS sd` 时一次性付出（挂载态 `internal_free=65,479`，即 **≈−1.2KB**），`FS SD UNMOUNT` 可回收（回到 66,303）。**同轮定位到 12KB 差值的真实来源**：对照构建（临时把 `bsp_sdcard_mount()` 改为固定失败）开机 `internal_free=77,619`，`.iram0.text` 94,950B、`_heap_start=0x4ff22e10`；本修复构建 105,252B、`_heap_start=0x4ff25930`——差值 11,040B 是 **SD 驱动随调用点链接进来的约 10.3KB IRAM 代码**（IRAM 与 low DRAM 同区，等量挤掉堆），**不是**挂载时刻的分配。因此按需挂载只回收挂载态的 ≈1.2KB；开机回到 77–78KB 需要不链接 SD 驱动（录音/采样导入需要它，不可行）。 |
| **影响面** | 仅历史最低值（`internal_min`）读数；`internal_free`、PSRAM、功能与稳定性不受影响。**5E-2 Task 8 复审后**：采样导入的这 4 KB 瞬态已由内部堆余量吸收——`eng_smoke_on/off`（console 诊断渲染缓冲，4 KB）与 `page_params.c` 的 `s_ui`（1.3 KB）移 PSRAM；同一 boot 的 `SMP IMPORT` + 播放/停止实测 `internal_min` 68,720 → 64,112 → 63,896（≥61,440，余量 2.4KB），`internal_free` 69,259→68,971→68,755（导入 −288B、播放/停止后总 −504B，≤512B，无泄漏），`device-selftest` 182/182、`selftest-heap` PASS。**5E-6 Task 30 追加定位（2026-12-09）**：录音写盘时 32 KB 整块 `fwrite`（文件偏移 44 起、PSRAM 源缓冲）会让 `sdmmc_write_sectors` 走 bounce 分支，临时分配 **8 KB 内部 DMA 缓冲**（`unaligned_multi_block_rw_max_chunk_size` = 16×512），`internal_min` 65 388 → **57 848**；写盘任务改为 **512 B 小块**后经 FATFS 扇区缓存转交，`internal_min` 回到 **65 388**（60 s take 实测）。其它 PSRAM 源的大块 SD 写（`FS PUT`、导出）仍可能触发同一 bounce。**console REPL 栈不得再缩**：16,384 → 8,192 的试验在 `TAP 144 646` 触发 `console_repl` 栈保护故障（Guru Meditation，SP 越界 8B）。**LVGL 64KB 池移 PSRAM 的路径已否决**：`work_mem_int` 进 `.ext_ram.bss` 后 182 例 selftest 从第 2 例起全部渲染为 0（PSRAM 布局与 selftest 快照/分配交互；不要重试，除非先定位该交互）。仍在同一 boot 内 `FS SD MOUNT` 且执行 `FS LS`/导入时可能叠加其它瞬态，门禁按 `verification-gates.md` 的「采样导入内部堆峰值」节执行。 |
| **为何可延迟** | 不是泄漏（分配在 `esp_flash_read` 调用内释放）；`internal_free` 仍高于门限，`ENG MEM` 的 min 是历史快照。消除它要么把 FATFS/WL 扇区改成 512（会增加 flash 擦写次数，需重新格式化 `storage`），要么把 FATFS 窗口改内部（永久吃 4–9KB，更差），都属存储后端决策，不宜在 Task 8 临时改。 |
| **解决方向** | ① 已落地（5E-1 Task 2）：SD 按需挂载（开机不挂卡/不探测，`FS STAT` 不触发；挂载态 ≈1.2KB 可 `FS SD UNMOUNT` 回收）。② 已落地（5E-2 Task 8 复审）：导入 job 异步化（`state_apply` 只入队；`sample_job_pump`/`sample_job_service_write` 在 console/LVGL 内部栈推进），并用 `eng_smoke_on/off` + `page_params s_ui` 移 PSRAM 给 4KB 冲击缓冲留余量；门禁口径见 `verification-gates.md`。③ 若要把那 ~11KB 静态 IRAM 还给内部堆，只能让 SD 驱动按需**链接**（独立 app 分区/可选组件），不是挂载时序能解决的——须先有「录音/导入运行期才需要」的取舍裁决。④ 若要彻底去掉 4KB 瞬态：评估 `CONFIG_WL_SECTOR_SIZE_512` + 重新格式化 `storage`（性能/磨损换 RAM，FATFS 窗口与冲击缓冲都降到 512B），或把 FATFS 窗口改内部并接受永久内部占用（当前基线不够）。⑤ 或把 61,440 门限的阅读改为「`internal_free` 持续值 + 无净下降」，保留 `internal_min` 作记录。 |
| **触发条件** | 采样导入（`SMP IMPORT`）或任何首次 FATFS `stat`/`open`/`readdir` 之后，`ENG MEM` 的 `internal_min` <61,440；或内部堆进一步收紧（新增常驻内部分配、把 console/LVGL 栈缩小）后，导入 + 播放/停止的峰值跌破门线。**LVGL 池移 PSRAM 后 182 例 selftest 出现大面积零哈希**也是本条的已知否决分支。 |
| **参考** | `firmware/components/sloop_fs/src/sloop_fs.c`（`sloop_fs_ensure` / `sloop_fs_list` / `sloop_fs_read_all`）、`firmware/components/sloop_sample/src/sample_job.c`（异步 job）、`firmware/main/console.c`（`smp_job_run` / `eng_smoke_*`）、`firmware/components/sloop_ui/src/page_params.c`（`s_ui`）、`firmware/sdkconfig.defaults`（FATFS LFN、WL 默认 4096）；IDF `components/spi_flash/spi_flash_os_func_app.c` 的 `get_buffer_malloc`；5E-1 Task 2 设备转录与修复轮读数；5E-2 Task 8 复审读数（2026-12-08）；ADR-016 §2。 |
| **登记** | 2026-12-08（5E-1 Task 2 验证；同日修复轮更新为按需挂载；5E-2 Task 8 复审补充 4KB 冲击缓冲定位与导入门禁读数） |

## DI-113: ES7210 本机麦克风采集仍未接入（Samples 页的录音走 UAC，不是板载麦克风）

| 项 | 内容 |
|---|---|
| **背景** | DI-34 的 SD/`storage` WAV 导入已由 5E-2 落地（`page_sample` 的 Files/Chop、`sloop_sample` 导入 job、`sloop_fs` 的 `/storage/in` 与 `/sdcard/WAV` 列表）；采样页的 Record 入口按 spec §2/§8 第 7 行复用 5E-6 的 FM-1 UAC 采集环，**不接** Tab5 板载 ES7210 麦克风。 |
| **影响面** | 用户不能对着 Tab5 内置麦克风采样；可用路径是 SD WAV 导入或（5E-6 落地后）从 FM-1 的 USB 音频录音。ES7210 的 I2S 输入通路、通道映射与增益标定都未验证。 |
| **为何可延迟** | spec §2 非目标明确排除「本机麦克风（ES7210）采集」；5E 的目标是 FM-1 的声音。接 ES7210 需要第二条 I2S 输入通路、时钟/增益标定与新的采集消费者，工作量与 UAC 路径无共享。 |
| **解决方向** | ① 在 `sloop_hal_tab5` 增加 ES7210 初始化与 I2S RX（与 ES8388 播放共用 MCLK/BCLK 时核对主从与采样率）；② 采集环复用 `sloop_rec` 的 WAV 写盘/分析器接口，源选择加 `mic`；③ Samples 页 Record 的源选择器按 `rec_source_t` 分 UAC / mic，走同一 `sample_src_add_pcm` 入口；④ 标定增益并用 `REC SELFTEST` 类似的已知信号自检。 |
| **触发条件** | 用户要求「不用 FM-1、只用 Tab5 麦克风采样」；或 5E-6 的 UAC 路径在目标硬件上不可用而需要替代采集源。 |
| **参考** | spec `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md` §2 非目标 / §8 第 7 行；`firmware/components/sloop_sample`（导入 job）、`sloop_rec`（5E-6）、`docs/tab5-hardware.md` 的 ES7210 接线；ADR-016 |
| **登记** | 2026-12-08（5E-2 Task 11 关闭 DI-34 时把麦克风边界另立条目） |

## DI-114: FM6 页的 DX7 SysEx 文件导入/导出仍未做

| 项 | 内容 |
|---|---|
| **背景** | 5E-4 Task 19 重做 FM6 页时只保留槽库（F1..F8 / B1..B27）与 patch 编辑，没有文件卡；spec §8 第 12 行把 DSYN/FM6 的文件导入/导出（Sloop Go 的手机文件系统功能）显式 defer。Task 20 的 `synth.sh` ③ 在场景里打印 `[SKIP] DX7 SysEx 文件卡 …` 并继续其它断言。 |
| **影响面** | 用户不能从 SD/WAV 之外的 `.syx` 文件导入 DX7 patch，也不能把当前 patch 导出成 SysEx 文件；LOCAL 的持久化仍可走 FM6 银行槽（DSU/bank 路径），COMPANION 可走设备银行。 |
| **为何可延迟** | 不丢数据、不阻塞编辑与银行往返；文件格式（SysEx 头/校验/分 bank）会引入第二套交换格式，而主路径是「调音色 → Store」到银行槽。 |
| **解决方向** | ① `sloop_fs` 列出 `/storage/*.syx`；② 在 `sloop_core`/`sloop_sample` 旁加 SysEx DX7 patch 解析（128B packed ↔ 155B，复用 `sloop_core_fm6_patch_unpack`）与导出；③ 页面加载/保存按钮走同一 `CMD_FM6_SET`/页面缓冲路径；④ COMPANION 用 `FM6_PUT` 写设备、LOCAL 写槽；⑤ 加 fixture 与 host 往返用例。 |
| **触发条件** | 用户要求「从 SD 卡导入 DX7 音色」或「把 FM6 音色导出备份」；或 5E 之后的音色交换任务启动。 |
| **参考** | spec `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md` §8 第 12 行；`third_party/sloop-fm1-go/.../Fm6Screen.kt` 的文件入口；`firmware/components/sloop_ui/src/page_fm6p.c`；`scripts/inject/inject.py` 的 `run_synth` ③（显式 SKIP 行） |
| **登记** | 2026-12-09（5E-4 Task 20） |


## DI-115: 录音没有 SD 剩余空间预检，超过 4 GB 的 take 不拒绝（RIFF 长度回绕）

| 项 | 内容 |
|---|---|
| **背景** | 5E-6 Task 30 的 `sloop_rec_record(on)` 只要求 SD 已挂载，不查剩余空间；写盘任务遇 `fwrite` 失败才停写并回 `REC ERR sd_lost`（已写部分保留、头正常回填）。WAV 头是 32 位 RIFF 长度（`media_wav_write_header`），单次 take 超过 4 GB 时 `frames`/`data` 长度会回绕，文件头不再可解析。44.1k 立体声下 4 GB ≈ 6.3 h，SD 写满的耗时取决于卡容量。 |
| **影响面** | 只在「卡快满」或「超长 take」时出现：前者中途 `sd_lost`（数据保留但 take 不完整），后者文件头长度错。正常 60 s take、`REC SELFTEST`、采样桥都不受影响。 |
| **为何可延迟** | 不是数据破坏（已写部分保留）；Recorder 页（Task 31）会显示卡容量/预计体积，用户可见；超长 take 是产品边界而非主路径。空间预检需要 `sloop_fs_stat(FS_SD)` 的剩余字节与「按时长/率估算」的策略（保留余量、多少秒提醒），属页面/产品口径。 |
| **解决方向** | ① `sloop_rec_record(on)` 前用 `sloop_fs_stat(FS_SD)` 检查 `free_bytes`，低于阈值（如 64 MB）回 `REC ERR space`（新错误码，console/页面映射）；② 写盘任务累计 `frames`，接近 4 GB 时主动停止并标记 `RIFF LIMIT`（或改 RF64，但 RIFF 兼容性另议）；③ Recorder 页的「预计体积」与剩余空间同源显示。 |
| **触发条件** | 用户报告「录音中途 `sd_lost`」且卡剩余空间不足；或单次 take 接近/超过 4 GB；或 Recorder 页收口时要求 `NO SD`/`LOW SPACE` 三态。 |
| **参考** | `firmware/components/sloop_rec/src/{sloop_rec.c,writer.c}`（`sloop_rec_record_ex`、`finalize_locked`）、`firmware/components/sloop_media/src/wav_write.c`（RIFF 32 位长度）、`sloop_fs` 的 `sloop_fs_stat`；ADR-015 §决策 6；spec §6.2 |
| **登记** | 2026-12-09（5E-6 Task 30） |


## DI-117: 录音 + SD 写盘期间 LVGL 锁可被占 >1s（`UI QUIESCE on` 回 lock_timeout；录音中的点按可被丢）

| 项 | 内容 |
|---|---|
| **背景** | 5F-3 Task 10 全量矩阵首轮：`recorder-recording` 条目在 `TAP Rec` 后 `UI QUIESCE on` 回 `ERR lock_timeout quiesced=0`，固件日志 `E sloop_ui: 诊断期静默 ON 失败：LVGL 锁超时`（`sloop_ui_quiesce` 的 `bsp_display_lock(1000)`）；`--pages recorder` 单独复跑不复现。5E-7 也实测过一次录音中 `TAP Stop` 撞 `lvgl_lock_timeout`（`inject.rec_page_take` 已按只读重发处理）。录音时 UAC 采集任务（prio 4）与写盘任务（prio 3，32 KB 块）、页面每秒整页 `lv_obj_invalidate` 叠加；LVGL 任务同为 prio 4，持锁期间被同级/更高优先级任务抢占 >1s 是候选根因（未插桩定位）。 |
| **影响面** | 仅录音进行中：真实触摸点按或注入可能因等锁超时被丢（input 侧同样等锁）；console 诊断 `UI QUIESCE on` 与矩阵 `recorder-recording` 前置偶发失败。录音数据/写盘/UAC/音频无影响；停止态与非 Recorder 页不复现。 |
| **为何可延迟** | 瞬时（一次点按丢失，再点即可），不丢已录数据、不破坏状态；脚本侧已有只读重发（`inject.rec_page_take` 的 TAP Stop、`screenshot_matrix.macro_recorder_rec_start` 的 QUIESCE on），门禁可过；修复要先插桩定位持锁方，属性能/调度面改动。 |
| **解决方向** | ① 插桩统计 LVGL 任务持锁时长与抢占源（在 `UI LOCKHOLD` 之外加高水位读口）；② 若确认是录音态整页 invalidate 的重画，改成只失效计时/计数/徽章区；③ 评估把页面 30ms 更新里的 `sloop_rec_*` 读口移出锁内，或在录音态调整写盘/UAC 任务优先级；④ 不要把脚本重试当成修复。 |
| **触发条件** | 用户报「录音时点按没反应」；或录音中触摸/注入类门禁再次偶发红；或 Recorder 页收口/soak 要求录音态交互可靠。 |
| **参考** | `firmware/components/sloop_ui/src/ui.c`（`sloop_ui_quiesce` 的 `bsp_display_lock(1000)`）、`page_recorder.c`（`sloop_ui_recorder_tick` 整页 `lv_obj_invalidate`）、`firmware/components/sloop_rec/src/{writer.c,uac.c}`（优先级 3/4）、`firmware/main/display.c`（LVGL 任务）；`scripts/inject/inject.py`（`rec_page_take`）、`scripts/screenshot_matrix.py`（`macro_recorder_rec_start`）；`docs/dev/verify/5-pf3-20261210/readme.md` §3 |
| **登记** | 2026-12-10（5F-3 Task 10 门禁） |
