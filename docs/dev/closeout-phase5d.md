# 阶段 5D 收口（累计）

> 切片：5D-0（同步层地基）、5D-1a（Sequencer 骨架 + 鼓格 + Now/Late/SEND）、5D-1b（钢琴卷帘 + 步编辑对话框 + 八度移转 + 退役旧 STEP 页）。规格：`docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md`。
> 5D-2（Live 页）、5D-3（Song 重做 + 收口）未开工。

## 5D-1b（2026-12-05/06，分支 `feat/phase5d1b`，140+ 提交）

**交付**：
- 音符模型 `seq_notes.{h,c}`（纯函数、19 例 host）：平面模型（无 CONT），NOTE + 连续 TIE = 一个音、新起音截断、孤立 TIE ⇒ REST、每步 ≤ 4 音、未变步逐字节保留。
- `CMD_STEP_WRITE` 整批整步写：一个手势一条命令，LOCAL 保留 micro/fill，COMPANION 一组入队（整组预检，被拒不留半截）。
- 钢琴卷帘（`page_seq_roll.{h,c}`）：点加删、拖身移动、右缘时值、左缘起音、长按框选、选择态群移 / 复制拖 / DEL / Q / ±12、键盘音高光标 + ENTER、行高 R±、FIT、粘性键列与表头、播放头列、TIE 显示。
- 步编辑对话框：合成（LENGTH / REST / TIE / ACCENT / SLIDE / 屏上钢琴 / NUDGE / FILL / 锁列表 + 锁选择器）与鼓（16 lane × ON/LVL/RAT）；对话框内实体琴键切音、八度键放行、离页即关。
- 键盘八度移转：`del` − / `backspace` +，−3…+3，同按回 0，松开用按下时的音高（DI-53 关闭）；键列音域括号 + 状态行 `OCT ±n`。
- 联动映射（LIVE op 1/4/5/8/9、op 2 层 6/7）：走带 / REC / fill / section A–D / chain（含停链）/ song 模式与 REC / pattern 工具（undo/redo、rotate/length/transpose）；op 8 自源 RELOAD（主窗 5s + 短窗 300ms 信用）；草稿 `base_changed` 与 SEND 前重载确认对话框；载荷池 64 → 256 块（SEND ALL 四轨同批，DI-86 关闭）。
- 旧 STEP 页退役（页数 15 → 14；SEQ 组 = {SEQUENCER, TRANSPORT}）；`step_edit.sh` 以卷帘重写；新增 `UI DOWN/MOVE/UP` 拆分注入原语。

**门禁（机器侧）**：
- host：seq-notes 19/19、knob 18/18、state 65/65、fm1-sync 43/43、fm1-state 28/28、fm1-ctrl 20/20、snapshot-selftest、matrix/soak `--selftest` 全 rc 0。
- 全门禁三轮 + 末轮修补：第一轮（固件 048ad00）13/14 场景 + 矩阵 27 条目/144 锚点 + heap 182/182 ×2；第二轮的 song/seq 失败为「脚本领先固件」；第三轮（6c939b0）13/14 + 矩阵 + heap，song 红为脚本缺陷；收尾修正后 song / seq / step_edit 在 1a34fe4 上 exit 0（WARN=0）、矩阵 exit 0。逐条日志与固件版本见 `verification-log.md`。
- 已知抖动：DI-96（FM-1 回执超时，重试即过，复跑清）与 DI-71/72（池往返历史敏感，硬复位后过）。

**评审**：每任务评审 + 修复轮全闭合；整分支终审「With fixes」→ 修复波（C1 用户 FM-1 图案的非原子成对写、I1 提示行不刷新、I2 Q 逐档量化、I3 换轨清理无测试、I4 停止态 chain 误报成功 + 小项）→ 复审闭合；M4 末轮后残余一项（控制台断开不清注入按住态）封顶裁决为 DI-106。

**未闭合（都不是「通过」）**：
- 视觉目检：`docs/dev/verify/5-pd1b-2026-12-05/` 的全部 PNG（卷帘点按/选择/拖动/框选/被拒、步对话框三种、八度、重载确认）——本会话无读图能力，待用户。
- 操作员：DI-78（FM-1 面板改一步 ⇒ STEP_CHANGED 刷新）、DI-91（REC armed、section 切段/STORE、链的真机核对）、`fm1-smoke` 5–7、实体琴键路径（输入任务栈 phys=0 未测）。
- 观感待定：对话框芯片文字靠上（`seq_draw_text` 既有）；Store 下草稿音与设备音同色。

**设备状态事故（已告知用户）**：
- Tab5 工作工程轨 0 的步 2/8/12 被写成空休止（原为场景残留字节；写前该轨无发声的音，步 0/1 已还原）；autosave 落盘无回滚。基线 LIVEHASH 现为 88F73284 系。
- 轨 0 的参数向量为预置 0 默认（一次被中断的 synth 运行所致）。
- FM-1 两次被中断的运行留在脏状态，均按当日捕获经执行端还原并四轨核对；最终核对：引擎 0 / 预置 15、BPM 82、静音/独奏 0、链 0/0、stored 0x01（与当日基线一致）。

**流程教训**：长场景不得由有 2h 时限的实施者直接跑（数次被时限打断导致还原缺口）；固件与脚本必须同版验证；跨任务新增的全局状态（选择位图）要先想清楚属哪个任务的所有权。

## 5D-2（2026-12-06/07，分支 `feat/phase5d2`）

**交付**：
- **Live 页**（`page_live.{h,c}`，页 id `APP_PAGE_LIVE`=21，SEQ 组第 2 张子签，est 1,024 = 单对象自绘）：工具条（PLAY/STOP、BPM tap tempo、MST 标签 + 滑条、CPU）；混音卡 5 列 × 7 行（T1..T4 + PERF：STU、DST/CHO/DLY/REV 按住推满、MUTE/SOLO、FILL / NEXT BAR / REV·ECHO THROW）；27 个 punch-in 垫（LOOP/GLITCH/FILTER/MOD，四组固定色）。瞬时控件的 PRESSED/RELEASED 路径（按住滑出、离页、诊断静默都发 up/还原），LOCAL 与 COMPANION 同一套读口。
- **LIVE op 1–12 映射**（`fm1_sync`）：op 1 play/stop/按钮、op 2 层键（section/song/rec/fill/mute/solo）、op 3 punch FX、op 4 REC、op 5 undo/redo、op 6 ROLL、op 7 ERASE、op 8 pattern、op 9 chain、op 10 THROW、op 11 master、op 12 鼓 TUNE/DECAY（op 6/7/12 只有映射与 host 用例，无 UI——上游 Live 也没有）；切换型一律 `NO_RETRY`。
- **原始 MIDI 演奏/录音**：`SYNC_REQ_NOTE`（无回复、fire-and-forget、队满丢新并计 `note_dropped`），`fm1_ctrl` 工作线程翻成 `usb_fm1_send_note` 4 字节包（cable 0、CIN 9/8）；通道取上游默认（合成 1/2/3、鼓 10）与 GM lane 表（DI-107）；REC + 播放中演奏 ⇒ FM-1 步落位（`live.sh` ⑥ 实测 T0 步 1/6/11 = C4/E4）。
- **退役 PLAY 与 TRANSPORT**：13 页 / 8 组、SEQ = {SEQUENCER, LIVE}、启动页与 ESC = SEQUENCER、`APP_PAGE_PLAY`=0 / `APP_PAGE_TRANSPORT`=3 保留空位；TRANSPORT 的 pattern 工具并入 Sequencer 第二行（Task 5）、REC 配置归置 TOOLS（Task 5）、走带在 Live 工具条；`transport.sh` → `live.sh`（仍 14 条场景）。
- 矩阵 28 → **27 条目 / 13 页**（删 play 1 + transport 2，增 live default/playing）。

**门禁（机器侧）**：
- 构建 `scripts/build.sh` ×2 第二遍 **0 警告**；host 全套 rc 0（host-test / knob 19 / state 68 / seq / synth / sound / seq-notes 19 / editor-proto 25 / usb-fm1 12 / fm1-ctrl 21 / fm1-state 28 / fm1-sync 45）；scripts 自测 rc 0（screenshot / sample_upload / gen_settings / matrix / soak / snapshot）。
- 设备：`device-selftest.py` **182/182**、`selftest-heap.py` PASS（−36B）、`desc-check.py` **10/10 + 2/2 + 7/7**；`live.sh` **390 PASS / 0 FAIL / WARN=0**（`LIVEHASH D9290428` 入口==出口，含 COMPANION 原始 MIDI 录音段与 FM-1 四轨逐项还原）；`nav.sh` **485 PASS / 0 FAIL**（13 页 / 8 组 / 8×7 有序对）；截屏矩阵 **26/27 条目**（`device-no-link` 按链路条件 SKIP）、139 锚点、每条目后 LIVEHASH 不变。
- 证据：`docs/dev/verify/5-pd2-2026-12-06/`（Task 3/4）、`docs/dev/verify/5-pd2-2026-12-07/`（6b + 评审修复复跑，`SHA256SUMS` 自校验）。

**未闭合（都不是「通过」）**：
- **视觉目检**：Live 页两态 PNG（`task-6b-live-default/pressed.png`）与矩阵 27 帧——本会话无读图能力，待用户按规格 §3.2 版式与分组色确认。
- **操作员**：DI-91（section STORE 已用槽需两次、链/section 真机核对）、`fm1-smoke` 步骤 5–7、`step_edit.sh` ⑦ STEP_CHANGED（FM-1 面板改一步）。
- **LOCAL CPU N/A**（DI-110）：本地无音频负载计量，Live 工具条按 N/A 画。
- **通道 / DR MAP 不读**（DI-107）：FM-1 改过 MIDI 通道/鼓映射时演奏落点可能不符（与 Sloop Go 一致）。
- **ROLL / ERASE 无 UI**：op 6/7 只有映射与 host 用例；鼓 MUTE mode、可视化在 DI-45/46/47/51。
- **丢弃 note-off 风险**（DI-108）：队满丢新/断链清空可能留挂音，`KEY PANIC` 只清本地按住态。
- **I3（断链延迟释放）**：逻辑与构建覆盖，真机复现需物理拔插 FM-1（console 无强制 stale 钩子）——待操作员。
- `state_apply_local_based()` 暂无产品调用方（保留接口 + host 用例）。
- 合回 `dev` 与 dev→main 不在本片范围。

**终审与修复波（2026-12-07，整分支评审 47bfe92..4272ff7）**：
- 终审「With fixes」：C1（`seq` ⑪ 写 FM-1 T0 未走 `t0_locked` fail-closed）、I1（`sync_restore_fm1`/`run_live` 收口不停走带、关 REC 写反）、I2（切换执行端时按住的音符 note-off 发到新执行端 ⇒ FM-1 挂音）、I3（断链丢弃按住）全部修复；I1/I2 有真机复现（`repro-postfix.out`：I1-d `recs=0x00 flags2&1=0`、I2 双向 PASS），I3 待物理拔插。
- 测试架同步修：`sys` 组签探针按组表派生（8 组）、复位后等 1 s 串口静默 + 解析视图剔除插入行中的 log 段、`seq` ⑨a2 以实读 `SEQ NOTES` + FIT 后 `UI ROLL` 推导手势坐标。

**最终门禁（最终固件 4272ff7+修复，`gate-5d2-final` + 定向重跑）**：
- 16 项全绿：构建 ×2 0 警告、烧录哈希校验；14 条场景（nav/mixer/params/store/song/sequence/synth/sys/sound/device/live/sync/seq/step_edit）各 exit 0（`nav`/`device`/`seq` 首轮因 SCR 帧读超时与卷帘几何各红一次，硬复位重跑 0；`seq` 1297/0 两遍、`live` 396/0）；截屏矩阵 26/27（`device-no-link` SKIP）；`selftest-heap` 182/182 ×2。
- 逐轮日志与固件版本见 `docs/dev/verification-log.md`。
