# 实施计划：5D-0 同步层地基（步数据 + 请求载荷 + 回执回灌）

> 规格：`docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md` §3.2–§3.5、§3.7、§4；ADR-014（模式语义）、ADR-010（音序语义）。
> 分支：`feat/phase5d0`（从 `dev` 拉出；不合 `main`）。子代理驱动、无 worktree、每任务 push。
> 设备：Tab5 `/dev/ttyACM0`，FM-1 已接。本片**只读**向 FM-1（步读、LIVE op 0、GET 类）；不发任何步写/LIVE op≠0。写前捕获规则仍适用于任何意外写。

## 全局约束

- 单在飞由 `fm1_session` 保证；所有新请求走同一把请求互斥与超时。
- `editor_proto`/`fm1_ctrl`/`fm1_state` 内核不含 FreeRTOS/USB 头（host 可测）；新静态数组进 PSRAM；`fm1_state_t` 已被 LVGL 栈吃紧——步数据放独立 PSRAM 静态区、取副本走既有版本号机制。
- 既有行为不变：`fm1-smoke --selftest`、`sync.sh`（非操作员段）、LOCAL 十三条场景必须保持绿。
- `AGENTS.md` 余 144B：本片不改 AGENTS；文档进 `docs/dev/reference/`。

---

### Task 0：事实与预算

- [ ] 从上游 `editor.c`/`editor_live.c`/`EDITOR_PROTOCOL.md` 抄出精确线上格式：`STEP_GET 6`/`STEP_SET 7`（idx → idx,n,note0..3,time,flags,vel[,lvl,hi,rat]；v5 三字节缺省行为）、`TRACK_STEP 30`、`DRUM_STEP 33`（on 16bit/3×7bit、lvl/rat 32bit/5×7bit；idx≥NSTEP 不回）、`LOCK_GET 37`/`LOCK_SET 38`（rc 0..3）、`MICRO 39/40`（nudge+64；GET 回 NSTEP 字节）、`FILL 41/42`（cond 3→0；GET 16 字节 pack7=19B）、`BK_LIST/GET/PUT 34–36`（对象 1 = settings；歌曲顺序 48..83；PUT 三段式、rc 2/3）。
- [ ] 实测（只读）：选中轨 64 次 `STEP_GET`/`DRUM_STEP` + 3 个 extras 的总耗时与 PING 影响；当前 `fm1_state_t` 大小、`fm1_ctrl` 请求大小；步数据所需内存（4 轨 × 64 步合成/鼓两种形状的最大者）。
- [ ] 把格式表入账本；与调研文档出入处回填 `docs/research/editor-protocol.md`。
- Verify: 仅 docs/账本。

### Task 1：协议解析器 + host 测试

**Files:** `editor_proto/{include/editor_proto.h,src/editor_proto.c,test/editor_proto_test.c}`、`scripts/editor-proto-test.sh`。

- [ ] 枚举与解析：`edp_step_parse`（6/7/30 回复）、`edp_drum_step_parse`、`edp_lock_parse`（含 `rc`）、`edp_micro_parse`（单步钳位回显 + 64 字节 GET）、`edp_fill_parse`、`edp_bk_parse`（对象 1 的 48..83 → 16 项顺序）；请求帧构造 helper（`edp_step_args`、`edp_drum_step_args` 等，复用 `edp_frame_build`）。
- [ ] host：正常/截断/错 cmd/边界（n=0..4、TIE/REST、lvl/rat 7bit 边界、锁 rc 四值、pack7 长度、BK rc）。
- Verify: `editor-proto-test.sh` rc 0（RED→GREEN）；构建 0 警告。
- Commit: `feat(components/editor_proto): 新增步/锁/微调/填充/备份的解析与构造`。

### Task 2：会话请求

**Files:** `usb_fm1/{include/fm1_session.h,src/fm1_session.c}`、`usb-fm1-test.sh` 用例。

- [ ] `fm1_session_track_step_get/set(track, idx, …)`、`drum_step_get/set(idx,…)`、`lock_get/set`、`micro_get/set`、`fill_get/set`、`fm1_session_live(op, args, n, reply)`（通用；op 0 既有函数改为调用它）、`bk_get/bk_put(obj, …)`；回显校验（idx/track/op）；同一互斥。
- [ ] host：帧构造与回显校验逻辑（用假传输）。
- Verify: `usb-fm1-test.sh` rc 0；`fm1-smoke --selftest` 不变；构建 0 警告。
- Commit: `feat(components/usb_fm1): 新增步/锁/微调/填充/备份与通用 LIVE 请求`。

### Task 3：请求载荷扩展与保序

**Files:** `fm1_ctrl/{include/fm1_ctrl.h,src/fm1_ctrl.c,src/fm1_ctrl_task.c,test/…}`、`fm1-ctrl-test.sh`。

- [ ] `sync_req_t` 扩为 `{kind, scope, id, value, flags, arg[3], payload}`；新增 kind：`STEP`、`DRUM_STEP`、`MICRO`、`FILL`、`LOCK`、`LIVE_OP`、`BK`；步载荷走 **PSRAM 块池**（固定块、出队归还；`fm1_ctrl_task` 持有池，内核通过 `payload` 指针 + 释放回调保持 RTOS-free）。
- [ ] 保序：只有 `SET` 与队尾同 key 合并；新 kind 一律不合并；`NO_RETRY` 语义沿用；组入队 `enqueue_group` 对含载荷请求同样整组预检。
- [ ] 工作壳：按 kind 调用会话函数；**回执回执值带回**（value/rc/clamped）给上层（回调 `on_result(req, result)`，为 Task 4 的 DI-80 回灌铺路；被合并掉的中间值不产生回执）。
- [ ] host：载荷请求保序、池块归还（ack/nack/drop/disconnect 四条路径）、池耗尽时入队失败且整组回滚、合并只作用于 SET、回执回调顺序 == 实际发出顺序。
- Verify: `fm1-ctrl-test.sh` rc 0；构建 0 警告。
- Commit: `feat(components/fm1_ctrl): 扩展请求载荷并区分保序与合并`。

### Task 4：`fm1_state` 步数据源 + DI-80 回执回灌

**Files:** `fm1_state/{include/fm1_state.h,src/fm1_state.c,src/fm1_state_task.c,test/…}`、`fm1-state-test.sh`、`main.c` 接线。

- [ ] `fm1_state_steps_t`（PSRAM 静态区）：选中轨 64 步（合成/鼓联合体按轨别）+ `micro[64]` + `fill` 位图 + `locks[]`（数量上限按 LOCK_GET 回复）；版本号并入既有 `version`。
- [ ] 初载末尾加载选中轨步（64 + extras）；`STEP_CHANGED(idx)` ⇒ 单步重读 + extras；push 静默 1.2s ⇒ 整轨对账；选轨变化（LIVE `sel` 或 TRACK 回显）⇒ 重读新轨。
- [ ] 自源 RELOAD：标记 `self_reload`（LIVE op 8 / 换预置等由 Tab5 触发）⇒ 只重读步 + 参数（不重做 10 请求初载）——本片只需为 op 8 预留入口（op 8 本身不发）。
- [ ] DI-80：执行端的乐观写改为「入队 → 回执到达 → 以回执值回灌快照」；参数类回执走既有 `mutate`，步类回执用写后读回值；host 覆盖与合并的交互。
- [ ] 播放头：`view.c` 已取 LIVE `step[]`；确认 8 Hz 路径在步数据存在时的开销（只读实测）。
- [ ] host：步装载序列、单步刷新、对账、选轨重读、自源重载、回执回灌、版本号、取副本一致性（含步区）。
- Verify: `fm1-state-test.sh` rc 0；`fm1-sync-test.sh`（若回执改动触及）rc 0；构建 0 警告；`sync.sh` 非操作员段仍 0 FAIL。
- Commit: `feat(components/fm1_state): 新增步数据源与回执回灌`。

### Task 5：console 只读诊断、设备核对、文档

- [ ] console：`SYNC STEPS`（选中轨 64 步摘要 + 抽样步字段）、`SYNC LOCKS`、`SYNC MICRO`、`SYNC FILL`（只读打印）；`SYNC SNAP` 增 `steps_valid`。
- [ ] 设备（只读）：选中合成轨与鼓轨各做一次步装载，`SYNC STEPS` 抽样步 == 上游 `STEP_GET`/`DRUM_STEP` 语义（用 console `FM1` 侧只读命令或新诊断对照）；装载耗时与 PING；`STEP_CHANGED` 单步刷新需操作员在 FM-1 上录音/编辑——记为待办；`sync.sh`、`sound`/`mixer`/`device`/`nav` 复跑 0 FAIL。
- [ ] 文档：`firmware-map.md`、`console-and-injection.md`、`scripts.md`（测试行）、`verification-gates.md`（host 门禁行 + 只读设备证据行 + 操作员待办）、`docs/research/editor-protocol.md` 回填；路线图 5D 行 🔶。
- [ ] 评审 → 修复轮 → 复审。
- Commit: `feat(firmware/main): 新增 SYNC 步数据只读诊断` + `docs(dev): 登记 5D-0 同步层地基`。

---

## Self-Review 检查点

- 本片不得发出任何步写或 LIVE op≠0（`grep` 会话调用点的 op 常量与 kind）。
- 64 次单步请求的装载不得饿死 PING（≤ 3s 内完成或分批让出）。
- 被合并的中间值不得产生回执（否则 DI-80 回灌会把旧值写回）。
- `sync.sh` ⑥「联动下 STEP TAP 被拒」在 5D-0 仍成立（映射在 5D-1 才接）。
