# 5C-1 同步控制器骨架 证据包（docs/dev/verify/5-pc1-2026-12-03）

> 阶段 5 / 5C-1「`fm1_ctrl` 控制器骨架」证据包。分支 `feat/phase5c1`（从 `dev` `a9de426` 拉出；不合 main）。
> 规格 `docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md`，计划 `docs/superpowers/plans/2026-12-03-5c1-controller.md`；门禁口径 AGENTS §5.5。
> **Task 0 / Task 1 不烧录、不碰设备**（FM-1 保持接在 USB-A，未操作）；`task-N-*` 为原始日志，不裁剪。

## Task 0 — ADR-014 双模式调度（纯文档，提交 `4400260`）

无设备读数。事实核对表（`fm1_session` 串行化/超时/回调上下文、host 测试骨架、console 注册点）见
`docs/design/014-dual-mode-scheduling.md`「背景」；ADR 选项 D1–D5 与决策见同文件。路线图 5C 行 → 🔶。

## Task 1 — `fm1_ctrl` 纯内核 + host 测试

受测工作树 = 本提交（HEAD `4400260` + Task 1 改动）；host `gcc`，固件 ESP-IDF 5.5.5 / `esp32p4`。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 RED（实现前） | `bash scripts/fm1-ctrl-test.sh` | rc **1**（`fm1_ctrl.h`/`fm1_ctrl.c` 不存在，编译失败） | `task-1-fm1-ctrl-test-red.log` |
| host 单测 GREEN | `bash scripts/fm1-ctrl-test.sh` | rc **0**，**12/12 PASS** | `task-1-fm1-ctrl-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；`libfm1_ctrl.a` 进构建；pass 2 **0 警告**（pass 1 仅 §5.5 豁免的 kconfig/CMake 提示对——新增组件触发 reconfigure；编译器 `warning:` 0/0） | `task-1-build1.log`、`task-1-build2.log` |
| host 门禁回归 | `scripts/knob-test.sh` / `sound-test.sh` / `usb-fm1-test.sh` / `host-test.sh` | 4/4 rc 0（KNOB / SOUND LAYOUT / USB FM1 / ALL HOST TESTS PASSED） | `task-1-host-gates.txt`、`task-1-{knob,sound,usb-fm1,host}-test.log` |
| 内核头文件门禁 | `grep -rn 'FreeRTOS\|freertos\|usb_fm1\|esp_' firmware/components/fm1_ctrl/{include,src}` | **0 命中** | — |

用例清单（`firmware/components/fm1_ctrl/test/fm1_ctrl_test.c`，`run()` 顺序）：

| k | 用例 | 覆盖 |
|---|---|---|
| 1 | `uninitialized` | 从未 init：入队拒绝、peek NULL、ack/nack/disconnect 无操作、统计全零 |
| 2 | `ordering` | FIFO 保序；同 key 中间夹 GET 不合并；连续 peek 幂等；空队列 ack/nack 无操作 |
| 3 | `coalesce_same_key` | 队尾同 key 连续 SET 只留最新值（coalesced=3、只发 1 条） |
| 4 | `no_coalesce_different_key` | 同 scope 异 id / 同 id 异 scope / GET 都不合并，逐项核对顺序 |
| 5 | `no_coalesce_with_ordered_item_between` | 队尾是 GET 不合并；在飞项、超时待重发项不算待发项 |
| 6 | `retry_to_limit_then_drop_continue` | nack ×3 ⇒ 重试 2 次后丢弃并继续下一条；重试后成功；`retry_limit 0` 永不重试 |
| 7 | `no_retry_flag` | `NO_RETRY` 超时直接丢弃；经合并落到待发项上 flags 取或（NO_RETRY 只会粘住）；GET 同理 |
| 8 | `disconnect_clears_counts_ignores_late_nack` | 清空含在飞项、`dropped_on_disconnect` 计数、之后 nack/ack 忽略、重连后新项不被误伤、重试计数清零 |
| 9 | `capacity_limit_full_policy` | 满 ⇒ 丢新并计数；队满仍可合并；腾槽后恢复；容量 1 |
| 10 | `default_capacity_16384` | `capacity 0` ⇒ 16,384 条全入、第 16,385 条丢弃 |
| 11 | `init_invalid_keeps_state` | cfg/slots 为空回 false 且不改既有状态；重新 init 清零 |
| 12 | `stats_consistency` | 120 步随机操作（SET/GET/peek/ack/nack/disconnect）与测试内独立模型逐步对照 9 个计数；收尾恒等式 |

变异检查（临时改 `src/fm1_ctrl.c` 后重跑，副本已删、未入库）：去掉合并 / 合并进已发队头 / 忽略 `NO_RETRY` / 无重试上限 /
迟到 nack 不忽略 / 迟到 ack 不忽略 / disconnect 不清队列 / 队满丢最旧 / 重试也计 `sent` / disconnect 不清重试计数
——**10/10 被杀**。

开发中修正的测试期望（实现未因此改动）：k=5 最初把「在飞头 + 后面还有同 key 待发项」误当作不应合并（队尾待发项合并是
对的，改为单条队列验证在飞规则）；k=6 漏了 nack 前的 peek；k=12 的收尾恒等式漏减队满丢弃（头文件注释同步更正）；
k=5 的 `queue_len_max` 期望误按回落后计算（它是高水位）。

未做：设备侧读数（Task 2）；`scripts.md` / `verification-gates.md` / `AGENTS.md` §3、§5.1 的登记（Task 3）。

## Task 2 — 工作壳、`fm1_session` 传输与 `SYNC` 诊断命令

受测工作树 = 提交 `f0d907a`（HEAD `ab4010d` + Task 2 改动；本节与 `task-2-*` 证据随 Task 3 的 docs 提交补齐）；设备 Tab5 `/dev/ttyACM0` +
FM-1（`FELUCCA SLOOP 2.8.5`，proto 12）接在 USB-A。
`task-2-*` 为原始日志：`device-check.log` 是串口逐字节转录（回显 + 回复 + 提示符），只夹 `# [pc1-task2] …` 工具注记；
设备侧驱动脚本是一次性的（未入库），序列见下表「步骤」列。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| 内核 host 单测（新增 `queue_len`/`flush`） | `bash scripts/fm1-ctrl-test.sh` | rc **0**，**13/13 PASS**（k=9 `queue_len_and_flush` 新增；k=13 模型每步对照 `queue_len`） | `task-2-fm1-ctrl-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；编译器 `warning:` **0/0**，kconfig/CMake 提示 **0/0** | `task-2-build1.log`、`task-2-build2.log` |
| host 门禁回归 | `knob-test.sh` / `sound-test.sh` / `usb-fm1-test.sh` / `host-test.sh` | 4/4 rc 0 | `task-2-{knob,sound,usb-fm1,host}-test.log` |
| 联动协议离线自测 | `python3 scripts/fm1-smoke.py --selftest` | rc 0（`FM1 SMOKE SELFTEST OK`，14 组样例） | `task-2-smoke-selftest.log` |
| 烧录 | `scripts/flash.sh /dev/ttyACM0` | rc 0，3 × `Hash of data verified` | `task-2-flash.log` |
| 启动 | 烧录/复位后串口启动日志 | `fm1_ctrl 工作壳就绪（栈 4096 字节在 PSRAM，队列 16384 条在 PSRAM）: internal_free 82699 -> 82343`；INFO + WATCH 完成；`main stack hwm=612`；Guru/abort/Backtrace/`E (` **0**；`App version: f0d907a-dirty`——`-dirty` 只是烧录时工作树里尚未提交的本包文档，固件源码 = `f0d907a` | `task-2-boot.log`、`task-2-device-check.log` / `task-2-final-smoke.log` 头部 |
| 设备核对（FM-1 已接） | 一次性脚本，17 项断言 | **17/17 PASS**，读数见下表 | `task-2-device-check.log` |
| 提交固件复验（VBUS 试验回退后重烧 `f0d907a`） | 干净启动 → `SYNC ENQUE 0 1 66` → `acked=1 queue=0`、`FM1 GET 0 1`=66 → `FM1 SET 0 1 65` 还原 → `FM1 PING ms=1` → `LIVEHASH 2533129E` 不变 | 通过 | `task-2-final-smoke.log` |

设备核对步骤与读数（入口 `STORE LIVEHASH` = `LIVEHASH 2533129E`，出口相同 ⇒ Tab5 自身状态未被改动；`FM1 …` 命令行为未变）：

| # | 步骤 | 读数 |
|---|---|---|
| 1 | 基线 `SYNC STATS` | 全零，`queue=0/16384 retries=2` |
| 2 | `SYNC HOLD on`（诊断闸：工作壳不取新项，入队时序与合并无关）→ 逐条 `SYNC ENQUE` 20 条 SET：id 2..8 ← 11..17、**(0,1) × 5 连续** ← 61..65、id 9..16 ← 18..25 | 20 条回显 `queue=` 依次 1..7、8、8、8、8、8、9..16（同 key 5 条只占 1 槽） |
| 3 | `SYNC STATS`（仍 HOLD） | `enqueued=20 coalesced=4 sent=0 acked=0 timed_out=0 retried=0 dropped=0 dropped_on_disconnect=0 queue=16/16384 retries=2`；再等 600ms（> 200ms 链路轮询）仍是 `sent=0 queue=16` |
| 4 | `SYNC HOLD off` → 轮询到 `queue=0` | `sent=16 acked=16 timed_out=0 retried=0 dropped=0 dropped_on_disconnect=0`；16 条 ≤ 463ms（含 ~70ms 轮询粒度） |
| 5 | `FM1 GET 0 1` | **65**（同 key 5 条的最终值） |
| 6 | `FM1 GET 0 2..16` | 15 个不同 key 全部等于写入值（id 10 = `P_LWAVE`，FM-1 侧枚举 0..4，写 3） |
| 7 | FIFO 三明治（HOLD）：`ENQUE 0 1 70`、`ENQUE 0 2 80`、`ENQUE 0 1 90` → off | `coalesced` 仍 4（中间夹了 key 2，不合并）；GET：`(0,1)=90 (0,2)=80`（若非 FIFO 则 `(0,1)` 会是 70） |
| 8 | HOLD 下入队 3 条 → `SYNC FLUSH` | `SYNC FLUSH cleared=3`，统计行 `dropped=3 queue=0`；off 后 `FM1 GET 0 1` 仍 90（清掉的没发） |
| 9 | 工作壳空闲时 `FM1 PING` / `FM1 GET 0 1` | `FM1 PING ms=1`；`value=90` |
| 10 | 非法参数：`SYNC ENQUE 2 1 5`、`SYNC ENQUE 0 128 5`、`SYNC ENQUE 0 1 9000`、`SYNC BOGUS`、`SYNC HOLD maybe` | 全部 `SYNC ERR invalid`，`queue=0` |
| 11 | 还原 FM-1：`FM1 SET 0 <id> <原值>` × 16 并 `FM1 GET` 核对 | 还原结果见下「FM-1 状态」——**并非全部还原**：ATK 已回原值 65，ids 2..16 的原值在首轮崩溃后丢失（见该小节） |

补充读数（`task-2-latency.log`）：控制台 `FM1 SET` 往返 ~100ms/条；工作壳 10 条不同 key 入队后 ~100ms 内排空（受同一会话互斥量排队，`timed_out=0`）。

**保序证据的边界**：不同 key 的 SET 之间**没有可观察的先后**（终态与顺序无关，SLOOP 对编辑器自己的写不推 push），设备侧只能证明
「全部送达」+「相对同 key 标记项保序」（#7）；纯 FIFO 顺序由 host 用例 k=2/k=4/k=5 覆盖。

**未做（WAITING_OPERATOR）**：物理拔线/重插——`dropped_on_disconnect` 计数、`queue=0`、重连后 `link=ready` 且新 `SYNC ENQUE` 可用。
执行本任务的代理无法物理拔插。曾尝试用**临时、未入库**的 console 命令切 USB-A 口供电（`bsp_feature_enable(BSP_FEATURE_USB, false)`，
与 `usb_fm1_start` 同一个 IO 扩展位）来模拟拔线：IO 扩展写成功（`VBUS off rc=0`）但 FM-1 保持 `link=ready`，**该位在本机接法下不切断 FM-1**，
模拟不成立；临时命令已回退（`git checkout`），设备已重烧提交固件（`task-2-final-smoke.log`）。试验转录 `task-2-disconnect-sim.log`。
5C-1 收口或操作员在场时按 `fm1-smoke.py` 步骤 7 的口径补做（建议序列：`SYNC HOLD on` → 入队 5 条 → 拔线 ⇒ `dropped_on_disconnect=5 queue=0` →
插回 ⇒ `link=ready watch=3 info=yes`、队列仍 0 → `HOLD off` → 新 `SYNC ENQUE` 送达）。

试验的副产物（`task-2-disconnect-sim.log` 尾部，真实设备路径）：`HOLD off` 后工作壳已发出 2 条、第 3 条在飞时执行 `SYNC FLUSH` →
`cleared=3`，在飞那条稍后的 ack 被内核忽略，计数自洽（`enqueued 5 = acked 2 + dropped 3`），且在飞的 SET 实际已落到 FM-1（`GET 0 1`=11）。

**FM-1 状态（需操作员知悉）**：测试改的是 FM-1 选中轨的参数。id 1（ATK）= 65 已核实为测试前原值并还原；id 2..16 的测试前原值
**未被记录**（首轮脚本在 burst 后崩溃、未走到还原，其转录在重跑时被覆盖），当前值（`task-2-final-smoke.log` 末段 `FM1 GET` 逐项读回）：
id 2..16 = 12、13、13、14、15、16、17、18、3、20、21、22、23、24、25。
若 FM-1 上该轨的音色是用户调过的，请在 FM-1 上重载预置/工程。
