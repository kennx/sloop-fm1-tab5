# 实施计划：5C-1 同步控制器骨架

> 规格：`docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md` §3.1/§3.2/§3.3（ADR-014）/§4「5C-1」。
> 分支：`feat/phase5c1`（从 `dev` 拉出；不合 `main`）。子代理驱动、无 worktree、每任务 push。
> 设备：Tab5 `/dev/ttyACM0`；Task 2 起需要 FM-1 已接。门禁口径 `AGENTS.md` §5.5（联动协议门禁：`fm1-smoke.py`），提交格式 §7.2。

## 全局约束

- `fm1_ctrl` 内核不包含 FreeRTOS/USB 头（host 可测）；任务壳与传输适配单独成层。
- 队列上限 **16,384** 条；队列存储在固件侧进 PSRAM。
- 单在飞由 `fm1_session` 保证，控制器不得并发发帧；**禁止发送固件更新帧**（项目级非目标）。
- 既有 `fm1_session_get/set/watch/ping` 行为不得改变（5A 的 `fm1-smoke.py` 7/7 语义不变）。
- 界面文案 ASCII；新静态数组 `EXT_RAM_BSS_ATTR`；`AGENTS.md` ≤ 32 KB（当前 31,971 B，**几乎无余量**——本阶段只改必要的一两行）。

---

### Task 0：事实核对 + ADR-014 双模式调度

**Files:** 新 `docs/design/014-dual-mode-scheduling.md`；`docs/design/002-port-roadmap.md`（5C 行 🔶、§9）；`docs/dev/reference/firmware-map.md`（预留条目）。

- [x] 核对：`fm1_session` 任务模型（get/set 如何串行、超时常量、`on_frame`/`on_link` 回调上下文）；`fm1_session_stats`；现有 host 测试骨架（`scripts/usb-fm1-test.sh` 的编译方式、`firmware/components/usb_fm1/test/`）；console `FM1 …` 命令的注册点。
- [x] 写 ADR-014（背景/选项/决策/后果）：互斥编辑会话、接入提示不自动切换、本地会话冻结保留、断线保持联动并提示、重连重做初载、切换入口（console/Device 页/键盘）。
- [x] 路线图：5C 行 🔶 + 变更记录；阶段 5 状态行同步。
- Verify: 文档自洽；`git diff` 仅 docs。
- Commit: `docs(design): 落档双模式调度 ADR-014 并标记 5C 开工`。

### Task 1：`fm1_ctrl` 纯内核 + host 测试

**Files:** 新 `firmware/components/fm1_ctrl/include/fm1_ctrl.h`、`src/fm1_ctrl.c`（纯 C）、`test/fm1_ctrl_test.c`、`scripts/fm1-ctrl-test.sh`、`CMakeLists.txt`。

- [x] 类型：`sync_req_t {kind, scope, id, value, flags}`（`SYNC_REQ_SET/GET/NO_RETRY` 等）；`fm1_ctrl_stats_t {enqueued, coalesced, sent, acked, timed_out, retried, dropped, dropped_on_disconnect, queue_len_max}`。
- [x] API：`fm1_ctrl_init(cfg)`（队列容量、重试上限默认 2）、`fm1_ctrl_enqueue(req)`、`fm1_ctrl_peek()/ack()/nack(timeout)`（供工作壳拉取与回报）、`fm1_ctrl_disconnect()`（清空并计数）、`fm1_ctrl_stats()`。
- [x] 语义：FIFO 保序；**瞬时 SET 合并**——`kind==SET` 且与队尾同 `scope+id` 的待发项合并（只留最新值），但若两者之间夹着保序项（非 SET，或不同 key）则不合并；`NO_RETRY` 标志的请求超时后直接丢弃；超时重试上限 2；队列满 ⇒ 丢弃新项并计数（或丢最旧——选一种并写进注释，倾向丢新）。
- [x] host 测试（照 `knob-test.sh`/`usb-fm1-test.sh` 的做法）：保序、同 key 合并、不同 key 不合并、夹保序项不合并、重试到上限后丢弃并继续、`NO_RETRY` 不重试、断连清空与计数、容量上限与满队列策略、统计自洽。
- Verify: `bash scripts/fm1-ctrl-test.sh` 退出码 0（RED→GREEN）；`scripts/build.sh && scripts/build.sh` 第二遍 0 警告（组件已挂进构建但不被调用）。
- Commit: `feat(components/fm1_ctrl): 新增同步请求队列的纯内核与 host 测试`。

### Task 2：任务壳、传输适配与 console

**Files:** `src/fm1_ctrl_task.c`（FreeRTOS 壳：从队列取 → 经 `fm1_session_set/get` 发送 → ack/nack）、`firmware/main/main.c`（启动）、`firmware/main/console.c`（`SYNC STATS`、`SYNC ENQUE <scope> <id> <value>` 诊断入口）、`fm1_session` 的 link-down 钩子接入（若已有回调则复用，不新增回调则由任务轮询 `link`）。

- [x] 工作壳：阻塞取项 → 发送（带会话超时）→ 成功 ack / 超时 nack；链路断开 ⇒ `fm1_ctrl_disconnect()`；重连后自动恢复出队（初载在 5C-2）。
- [x] console：`SYNC STATS` 打印统计与队列长度；`SYNC ENQUE scope id value` 入队一条 SET（诊断用，用于设备验证）；`SYNC FLUSH` 清空。
- [x] 设备核对（FM-1 已接）：入队 20 条 SET（同 key 连续 5 条 + 不同 key）⇒ 统计 `coalesced` 符合预期；`FM1 GET` 读回最终值；拔线 ⇒ `dropped_on_disconnect` 计数、重连后队列保持清空；`fm1-smoke.py --selftest` 仍过、`FM1 GET/SET` 手测不变。——17/17；**拔线 / 重插段未做**（DI-76，WAITING_OPERATOR）。⚠️ 事故：FM-1 选中轨 id 2..16 原值丢失（`5-pc1-2026-12-03/readme.md`）。
- Verify: 构建 0 警告；`fm1-ctrl-test.sh` rc 0；`python3 scripts/fm1-smoke.py --selftest` rc 0；设备读数入证据 `docs/dev/verify/5-pc1-2026-12-03/`。
- Commit: `feat(components/fm1_ctrl): 接入会话传输与任务壳并新增 SYNC 诊断命令`。

### Task 3：文档与评审

- [x] `console-and-injection.md`（`SYNC …`）、`scripts.md`（`fm1-ctrl-test.sh`）、`verification-gates.md`（host 测试门禁行）、`firmware-map.md`、`AGENTS.md` §3（新组件）与 §5.1（测试脚本行；字节预算极紧，必要时只改一行）。
- [x] 评审（`plan` 子代理）→ 修复轮 → 复审。（评审 Needs fixes 仅文档项，由主控直接修正；复审未单列，合并后门禁通过——`ed67794`。）
- Commit: `docs(dev): 登记同步控制器与 SYNC 诊断命令`。

---

## Self-Review 检查点

- 内核不依赖 FreeRTOS：`grep -n 'FreeRTOS\|freertos' firmware/components/fm1_ctrl/{include,src}` 仅任务壳文件可命中。
- 合并语义的边界（夹保序项不合并）必须有专门用例。
- 断连清空后不得有「幽灵重试」：`nack` 在 disconnect 之后到达必须被忽略。
- `fm1-smoke.py` 的 7/7 语义不能变（5A 的既有门禁）。
