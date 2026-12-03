# 实施计划：5C-2 设备快照（DeviceState）

> 规格：`docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md` §3.1（`fm1_state`）/§3.4/§4「5C-2」/§5（**写 FM-1 前先捕获**是硬规则）。
> 分支：`feat/phase5c2`（从 `dev` 拉出；不合 `main`）。子代理驱动、无 worktree、每任务 push。
> 设备：Tab5 `/dev/ttyACM0`，**FM-1 已接**（读多写少；任何写都遵守捕获规则）。权威 = 上游 `third_party/sloop-fm1/web/EDITOR_PROTOCOL.md` 与 `firmware/src/editor*.c`。

## 全局约束

- 本切片只做**读路径**：初载、push 应用、LIVE 轮询、快照；不切换执行端、不让编辑页直驱（5C-3）。LIVE 只用 op 0；**禁止**发任何会改变 FM-1 状态的 LIVE op。
- 快照写入只在会话/轮询上下文；读取一律取副本（版本号 + 状态层互斥或组件内互斥）；`sloop_state` 仍不包含 USB/协议头。
- 会话层既有行为（`fm1_session_get/set/watch/ping`、`fm1-smoke.py` 语义）不变；新增函数走同一把请求互斥（单在飞）。
- 轮询预算：LIVE 8Hz 仅在播放态/需要播放头时，否则 1Hz；每次请求受 400ms 会话超时约束，不得让 PING 保活（1s）被挤掉。
- 界面文案 ASCII；新静态数组 `EXT_RAM_BSS_ATTR`；`AGENTS.md` ≤ 32 KB（当前 32,375 B，**余量 393 B**：本切片尽量不改 AGENTS，必要时只改一行）。

---

### Task 0：协议事实核对

- [x] 从上游源码与 `EDITOR_PROTOCOL.md` 抄出精确格式：`DUMP`(4) 回复布局（engine, preset, P_COUNT×v14, G_COUNT×v14）；`TRACK_DUMP`(29) 请求（track）与回复；`TRACK_MIX`(28) 回复；`DESC`(5) 请求/回复（fmt/min/max/def/label/unit/枚举名，pack7 与否）；`LIVE`(77) op 0 回复的 50 字节布局（逐字段偏移与编码，v14/u7/log2 电平等）；push 四条的参数（已知：CHANGED/TRACK_CHANGED scope,id,v14；RELOAD engine,preset[,track]；STEP_CHANGED index）。
- [x] 核对现有 `editor_proto`：`edp_frame_build/parse`、`edp_v14_dec`、`edp_pack7_unpack`、`edp_cmd_is_push`；新增解析函数放 `editor_proto`（纯函数、host 可测）。
- [x] 事实表入账本；若上游格式与 `docs/research/editor-protocol.md` 有出入，以原文为准并回填调研文档。
- Verify: 无代码改动。

### Task 1：协议解析器 + host 测试

**Files:** `firmware/components/editor_proto/include/editor_proto.h`、`src/*.c`（新增 `edp_dump_parse`、`edp_track_mix_parse`、`edp_desc_parse`、`edp_live_parse`、push 参数解析的公共函数）、`test/`（用例）、`scripts/editor-proto-test.sh`。

- [x] 每个解析器：长度不足/多余、cmd 不符 ⇒ false；越界值钳位语义与上游一致（不擅自钳位，记录原值）。
- [x] host 用例：从上游 `web/` 编辑器或 Sloop Go 的测试样例/手工构造帧（F0…F7 编码经 `edp_frame_parse`）覆盖正常、截断、错 cmd、边界值。
- Verify: `scripts/editor-proto-test.sh` rc 0（RED→GREEN）；构建 0 警告。
- Commit: `feat(components/editor_proto): 新增 DUMP/TRACK_MIX/DESC/LIVE 解析器`。

### Task 2：会话层函数 + `fm1_state` 快照

**Files:** `firmware/components/usb_fm1/{include/fm1_session.h,src/fm1_session.c}`（新增 `fm1_session_dump/track_dump/track_mix/desc/live`，同一请求互斥；push 交给订阅者回调——现有 `s_stats` 逻辑不变）；新组件 `fm1_state/{include/fm1_state.h,src/fm1_state.c}`（快照结构、初载、push 应用纯函数、版本号、取副本）。

- [x] `fm1_state_t`：`valid/stale/version`、`info`、`tracks[4] {level, mute, solo?, params[P_COUNT]}`、`globals[G_COUNT]`、`live`（按 50B 布局的具名字段）、`push` 计数与 last。
- [x] 初载 `fm1_state_load()`：DUMP（选中轨+全局）→ 其余轨 TRACK_DUMP ×3 → TRACK_MIX → LIVE(op 0)；每步失败 ⇒ `stale`，记录失败点。（DI-77 之后改为**四轨** TRACK_DUMP + TRACK_MIX ×4，共 10 次请求。）
- [x] push 应用（纯函数，host 可测）：CHANGED(scope,id,v) → 对应轨/全局参数；TRACK_CHANGED → 对应字段；RELOAD ⇒ 标 `need_reload`（由壳触发重载）；STEP_CHANGED → 计数（步数据 5D 再管）。
- [x] host 测试：`scripts/fm1-state-test.sh`（快照纯函数：初载结果装配、push 应用、RELOAD 标记、版本号递增、取副本一致性）。
- Verify: `fm1-state-test.sh` rc 0；构建 0 警告；`fm1-smoke --selftest` 不变。
- Commit: `feat(components/fm1_state): 新增设备快照与初载/push 应用`（会话函数可并入同一提交或单独 `feat(components/usb_fm1)`）。

### Task 3：轮询壳、console 与设备核对

**Files:** `fm1_state/src/fm1_state_task.c`（初载触发：链路 ready 且 INFO 有效；LIVE 轮询 8Hz/1Hz；RELOAD 重载）、`main.c` 启动、`console.c`（`SYNC SNAP`、`SYNC LIVE`、`SYNC LOAD`、`SYNC RELOAD`）。

- [x] console 只读打印快照关键字段（轨 level/mute/solo、全局数、live：flags/bpm/播放段/选中轨/每轨 step+电平、母带）；`SYNC LOAD` 手动触发初载。
- [x] 设备核对（FM-1 已接；**只读**）：`SYNC SNAP` 的参数与 `FM1 GET` 逐项一致（抽 10 项）、轨 level/mute 与 `FM1 GET`/`TRACK_MIX` 一致、`SYNC LIVE` 的 bpm/选中轨/播放态与 `STATE`/FM-1 屏幕一致；拔线 ⇒ `stale=1`、重插 ⇒ 自动重载 `valid=1`；push 上行：**[操作员] 拧一个旋钮** ⇒ `SYNC SNAP` 对应参数变化且 `push.changed` 计数（操作员不在时记为待办，不伪造）。——只读核对 24/24 → 36/36 → 40/40 → 34/34；**push 上行 / 8 Hz 播放态 / 拔线重插三项未做**（DI-78，WAITING_OPERATOR）。
- [x] 轮询负载核对：LIVE 8Hz 时 `FM1 PING` 仍 ≤ 数十 ms、`timeouts` 不增长。
- Verify: 构建 0 警告；host 全绿；设备读数入 `docs/dev/verify/5-pc2-2026-12-04/`。
- Commit: `feat(components/fm1_state): 接入轮询壳并新增 SYNC 快照命令`。

### Task 4：文档与评审

- [x] `console-and-injection.md`（`SYNC SNAP/LIVE/LOAD/RELOAD`）、`scripts.md`（两个新测试）、`verification-gates.md`、`firmware-map.md`、`docs/research/editor-protocol.md`（如有出入回填）、路线图 5C 行；AGENTS 只在必要时改一行。
- [x] 评审 → 修复轮 → 复审 → 合回 `dev`。（复审 Approved；合并点 `a456497`。）
- Commit: `docs(dev): 登记设备快照与 SYNC 快照命令`。

## Self-Review 检查点

- 任何路径都不得发出 LIVE op≠0；`grep` 工作壳里 LIVE 调用的 op 常量。
- 初载在请求互斥下串行，总耗时（约 6 次请求 × ≤400ms）不得阻塞会话 PING 超过 3s（否则推送自动停）。
- 快照取副本不得撕裂：版本号在读前读后各取一次，不同则重读。
- push 事件来自 `fm1_cli` 任务：只做入队/标志，不在回调里做解析以外的工作。
