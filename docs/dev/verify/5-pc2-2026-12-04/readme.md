# 5C-2 设备快照 证据包（docs/dev/verify/5-pc2-2026-12-04）

> 阶段 5 / 5C-2「`fm1_state` 设备快照」证据包。分支 `feat/phase5c2`（从 `dev` `ed67794` 拉出；不合 main）。
> 规格 `docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md` §3.1/§3.4，计划 `docs/superpowers/plans/2026-12-03-5c2-device-state.md`；门禁口径 AGENTS §5.5。
> **Task 0 / Task 1 不烧录、不碰设备**；`task-N-*` 为原始日志，不裁剪。

## Task 0 — 协议事实核对（无代码改动）

事实表（DUMP / TRACK_DUMP / TRACK_MIX / DESC / LIVE 逐字节布局、push 四条、与调研文档的出入）在子代理账本
`.superpowers/sdd/2026-12-03-5c2-device-state/progress.md`（不入库）；结论摘要随 Task 4 回填 `docs/research/editor-protocol.md`。
与文档的出入：上游 `EDITOR_PROTOCOL.md` 与调研文档写「op 后 50 字节」，实际 **op + 49**（argc 50，上游「早期测试版 32」同样含 op）；
spec §3.4 写 TRACK_MIX 含 solo/pan，实际**只有 level/mute**（solo 掩码在 TRACK(27) 末字节与 LIVE 偏移 9）。

## Task 1 — `editor_proto` 回复解析器 + host 测试

受测工作树 = HEAD `10d3f7c` + Task 1 改动；host `gcc`，固件 ESP-IDF 5.5.5 / `esp32p4`。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 RED（实现前） | `bash scripts/editor-proto-test.sh` | rc **1**（`edp_dump_t` / `EDP_CMD_DUMP` / `edp_dump_parse` 未声明，编译失败） | `task-1-editor-proto-test-red.log` |
| host 单测 GREEN | `bash scripts/editor-proto-test.sh` | rc **0**，**12/12 PASS**（原 6 例 + 新 6 例） | `task-1-editor-proto-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；`editor_proto.c` 重编（`[6/18]`）；编译器 `warning:` 0/0；pass 2 提示 0（pass 1 仅 §5.5 豁免的 kconfig/CMake 提示对） | `task-1-build1.log`、`task-1-build2.log` |
| host 门禁回归 | `scripts/usb-fm1-test.sh` / `scripts/host-test.sh` | 2/2 rc 0（USB FM1 5/5、ALL HOST TESTS PASSED (subset)） | `task-1-usb-fm1-test.log`、`task-1-host-test.log` |

新增用例（`firmware/components/editor_proto/test/editor_proto_test.c`，`run()` 顺序；帧按上游布局手工构造，经 `edp_frame_build` → `edp_frame_parse`）：

| 用例 | 覆盖 |
|---|---|
| `dump` | 维数取真机 INFO 读数 71/50；engine/preset 明文、p/g 顺序；v14 −8192/8191 边界；鼓轨 engine=NENGINES(12)；argc 244 恰好 / 243 截断 / 246 多余容忍；错 cmd；P_COUNT/G_COUNT 128 拒绝；失败不写出参；空入参 |
| `track_dump` | track/engine/preset + p_count×v14（p[63] = P_E0）；145 恰好 / 144 截断 / 146 容忍；错 cmd；P_COUNT 128 拒绝 |
| `track_mix` | track、level v14（0 与 127）、mute 0/1；argc 3 截断；错 cmd；多余字节容忍 |
| `desc` | 非枚举 `LVL`（params.c PD("LVL", F_DB, 0, 127, 104)，unit 恒空）；有符号 `PAN`（−64..63）；枚举 `WAVE`（5 名，`S&H`）；鼓轨 `KIT` 8 字符 label；枚举名上限 64（max−min+1 = 101）；缺 unit 的 0 / 名字缺结尾 0 / 少一个名字 / 63 个名字 ⇒ false；非枚举多余字节容忍；错 cmd |
| `live` | 50 字节逐字段（flags/flags2 原值、BPM、段 +1 偏置 → 2、请求段 0 → −1、链、mutes/solos/recs、选中轨、效果 +1 → 4、CPU、song 位置、每轨 step/len/meter、master、THROW、鼓 TUNE/DECAY 四个角值 −8/+7 与 −4/+3）；argc 50 恰好 / 49（早期测试版）拒绝且不写出参 / 51 容忍；错 cmd；op 回显 |
| `push_args` | CHANGED / TRACK_CHANGED（scope·track, id, v14 −64）；RELOAD 带/不带选中轨字节（`has_track`）、缺 preset ⇒ false；STEP_CHANGED 同理、argc 0 ⇒ false；CHANGED 缺 v14 高字节 ⇒ false；非推送号 ⇒ false；空入参 |

变异检查（临时改 `src/editor_proto.c` 后重跑，副本已删、未入库）：LIVE 段不减偏置 / LIVE len 读错偏移 / 枚举名上限放到 65 /
LIVE argc 少要 1 / push `has_track` 恒真 / DUMP argc 少要 1 / 鼓 DECAY 偏置 −3 / DESC 起始偏移 8 —— **8/8 被杀**。

边界说明：仓库证据里没有 DUMP / TRACK_MIX / DESC / LIVE 的原始 SysEx 抓包（`docs/dev/verify/` 只有解码后的 `FM1 INFO`/`FM1 GET` 文本），
本任务的帧全部手工构造；真机读数留给 Task 3 的设备核对。

未做：`verification-log.md` 登记、`verification-gates.md`、`docs/research/editor-protocol.md` 回填（Task 4）。
