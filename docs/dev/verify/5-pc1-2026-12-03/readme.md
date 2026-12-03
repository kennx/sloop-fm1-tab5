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
| 7 | `no_retry_flag` | `NO_RETRY` 超时直接丢弃；经合并落到待发项上以最新标志为准；GET 同理 |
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
