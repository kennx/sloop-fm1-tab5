# 实施计划：5C-3 执行端切换与编辑页直驱 FM-1

> 规格：`docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md` §3.3/§4「5C-3」/§6；**ADR-014** `docs/design/014-dual-mode-scheduling.md` 是模式语义的权威。
> 分支：`feat/phase5c3`（从 `dev` 拉出；不合 `main`）。子代理驱动、无 worktree、每任务 push。
> 设备：Tab5 `/dev/ttyACM0`，FM-1 已接。**本片第一次真正向 FM-1 写入**——§5「写 FM-1 前先捕获」是硬规则：第一条写之前对将触碰的每个 `scope/id` 逐项 `FM1 GET` 落盘，收尾还原并逐项核对，转录带时间戳只增不改。

## 全局约束

- 联动模式下**本地引擎不出声**（停走带 + 静音），本地会话冻结保留在 RAM；切回独立原样恢复（ADR-014）。
- 断线：清队列、快照 `stale`、**模式保持联动**并提示；重连重做初载。切回独立时队列非空 ⇒ `fm1_ctrl_flush()` 计入 `dropped`，在飞项发完但不回写本地。
- 所有写经 `fm1_ctrl` 队列（单在飞由会话层保证）；**禁止**固件更新帧；步进/音序命令本片不下发（5D），联动模式下这些编辑入口应被拒绝或保持本地——实施时选「拒绝并提示」。
- 乐观更新：入队后立即更新设备快照的对应字段；以 push/下一次读到的设备真值覆盖。
- `sloop_state` 仍不包含 USB/协议头：执行端经**函数指针/弱符号**注入（`state_set_executor()`），host 测试用假执行端。
- 界面文案 ASCII；`AGENTS.md` ≤ 32 KB（当前 32,629 B，**余量 139 B**：本片不改 AGENTS 的行数，场景数等只改数字）。

---

### Task 0：事实核对与映射表

- [x] 从上游 `editor.c` 与 Sloop Go 的 `DeviceController` 抄出「编辑 → 协议请求」映射：参数 `SET scope0 id`；全局 `SET scope1 id`；选轨（cmd 27 TRACK？参数）；mute（TRACK_MIX 写 level+mute，鼓轨 level 用 `G_DRLVL`）；solo（TRACK 尾字节或 LIVE op2 层键——哪一种是 Sloop Go 的做法）；换引擎/预置（`SET scope9 id2/…`）；确认哪些写会触发 RELOAD（换引擎/预置）以及编辑器自身写不产生 push 的规则。
- [x] 核对 `state_apply` 的结构与调用方（UI/input/console）；页面读取参数的路径（Sound 的 `sound_layout` 描述符与 `state_read_p`、Mixer 的 `trk[k].level`、`eng_trk_level`）；联动模式下页面要从 `fm1_state` 快照取值。
- [x] 键盘：模式切换组合键在 6 键层约定里的落点（`docs/design/006-keyboard-mapping.md`）。
- [x] 事实表入账本；映射表写进 `docs/design/014-dual-mode-scheduling.md` 附录或新 ADR-015。
- Verify: 仅 docs。

### Task 1：模式与执行端（状态层）

**Files:** `sloop_state.h/.c`（`app_mode_t`、`app_state_t.mode`、`state_set_executor(fn)`、`state_apply` 分派、`state_set_mode()` 冻结/恢复本地会话）、`state_test.c`（假执行端用例）。

- [x] `state_apply(cmd)`：LOCAL ⇒ 现状；COMPANION ⇒ 先交给执行端回调（返回「已接管/拒绝」），被接管的命令不再写本地引擎；未被映射的命令（步进/音序等）返回拒绝（上层提示）。
- [x] `state_set_mode(COMPANION)`：`sloop_core_play(false)` + 本地静音 + 留存本地会话快照（RAM）；`state_set_mode(LOCAL)`：恢复快照、解除静音（走带保持停止）。
- [x] host：假执行端记录收到的命令；LOCAL 下执行端不被调用；COMPANION 下参数/全局/选轨/mute/solo/引擎/预置被接管、步进命令被拒；模式切换往返后 `ENG SNAP`/`LIVEHASH` 一致。
- Verify: `state-test.sh` rc 0；构建 0 警告；现有全部 host 绿。
- Commit: `feat(components/sloop_state): 新增执行端分派与双模式切换`。

### Task 2：命令翻译、乐观更新与生产者接线

**Files:** 新 `firmware/components/fm1_sync/{include/fm1_sync.h,src/fm1_sync.c}`（纯函数：`fm1_sync_xlate(cmd, reqs[])`、`fm1_sync_optimistic(state, cmd)`）、`test/`、`scripts/fm1-sync-test.sh`；`main.c` 把执行端回调注册为「xlate → `fm1_ctrl_task_enqueue` → 乐观更新」。

- [x] 映射按 Task 0 的表；一个 EditCmd 可产生 0..2 条请求（如 mute = TRACK_MIX level+mute）；换引擎/预置后标记 `need_reload`（RELOAD 会来）。
- [x] host：每条映射的请求字段、未映射命令的拒绝、乐观更新与 push 一致、鼓轨 level → `G_DRLVL`。
- [x] 设备（FM-1 已接；**写前捕获**）：console `SYNC MODE companion` → `PARAM`/`MIXER` 的 TAP 改 FM-1（`FM1 GET` 读回）、本地 `ENG SNAP` 不变；`SYNC MODE local` → 本地恢复；拔线 ⇒ 模式保持、队列清空；重连 ⇒ 初载、后续编辑继续下发。（读回 / 还原一致；**拔线 / 重连段未在真机验证**——DI-76 / DI-78。）
- Verify: `fm1-sync-test.sh` rc 0；`fm1-smoke --selftest`；设备读数入 `docs/dev/verify/5-pc3-<日期>/`（含 `fm1-orig-*.txt`）。
- Commit: `feat(components/fm1_sync): 新增编辑命令到协议请求的翻译与乐观更新`。

### Task 3：页面直驱与模式入口

- [x] Sound / Mixer 在联动模式下从设备快照取值（描述符仍用本地表；锁定态按快照的引擎/鼓轨规则），编辑走同一 `state_apply`；Device 页显示模式、队列长度/统计、快照 `valid/stale`、断线提示「FM-1 NOT CONNECTED」，并加一个模式按钮（`LOCAL`/`COMPANION`）；键盘组合键切换；三个入口调同一个动作函数。
- [x] console：`SYNC MODE local|companion`（已在 Task 2），`SYNC MODE` 无参回显。
- [x] 截屏锚点与注入：`UI MODE`? 不新增——用 `SYNC MODE`；像素锚点在 `sync.sh` 里。
- Verify: 构建 0 警告；联动模式下 `sound.sh`/`mixer.sh` 的既有断言不适用于设备端——它们跑在 LOCAL（默认入口），须确认默认仍为 LOCAL；新页断言进 `sync.sh`。
- Commit: `feat(components/sloop_ui): 联动模式下页面直驱设备并新增模式入口`。

### Task 4：`sync.sh` 同步场景与文档

- [x] `run_sync` + `scripts/inject/sync.sh`：① 模式切换往返（本地 `LIVEHASH` 不变、引擎静音/恢复）；② 编辑下发（参数/全局/选轨/mute/solo/引擎/预置，`FM1 GET` 读回）；③ 乐观更新与 push 一致；④ 队列统计与合并；⑤ 超时/重试（用 `FM1` 侧不可达的方式制造超时须谨慎——优先 host 覆盖，设备只做只读断言）；⑥ **[操作员]** 拧旋钮 → push → Tab5 快照变化；⑦ **[操作员]** 拔线 → 模式保持/队列清空/提示 → 重连重载；⑧ 截屏 + 像素锚点。写前捕获规则在 ⓪。（非操作员段 0 FAIL；**⑥⑦ 的操作员段 WAITING_OPERATOR**。）
- [x] 文档：`console-and-injection.md`、`scripts.md`、`verification-gates.md`、`firmware-map.md`、ADR-014/015、路线图；`AGENTS.md` 只改数字。
- Verify: 离线自测；`sync.sh` 的非操作员段 0 FAIL 且 Tab5 `LIVEHASH` 入口==出口；既有十二条场景在 LOCAL 下全绿。
- Commit: `test(scripts): 新增同步场景` + `docs(dev): …`。

### Task 5：评审与收口

- [x] 全片评审 → 修复轮 → 复审；已接条件全矩阵（5C-4，固件 `879d192`）；收口报告 `docs/dev/closeout-phase5c.md`；合回 `dev`（`879d192`）。
- [ ] 阶段收口 soak —— **主控在最终固件 `879d192`、FM-1 已接条件下起跑；结果回填收口报告 §2.2 与 verification-log**。
- [x] 操作员项（push 上行、拔插重载、fm1-smoke 5–7）如实标注。（已标注为 WAITING_OPERATOR——DI-76 / DI-78；**未执行，不是通过**。）

## Self-Review 检查点

- 联动模式下任何路径都不得让本地引擎出声；`ENG SNAP playing` 在联动期间恒 0。
- 写 FM-1 的设备步骤都有 `fm1-orig-<时间戳>.txt`，且收尾逐项核对。
- 未映射命令（步进等）在联动模式被拒绝并有 UI 提示，而不是静默改本地。
- 断线期间入队的编辑：入队即丢还是排队等重连？——按 ADR：断线清空；断线期间新入队应被拒绝（`fm1_ctrl` 未连接 ⇒ 入队失败并计数）。
