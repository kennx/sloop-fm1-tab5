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

## Task 2 — 会话层快照请求 + `fm1_state` 纯函数 + host 测试

受测工作树 = HEAD `940f26d` + Task 2 改动（提交 `d8a23df` 会话层、`4387b3c` 组件）。**不烧录、不碰设备。**

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 RED（实现前） | `bash scripts/fm1-state-test.sh` | rc **1**（`fm1_state.h` / `fm1_state.c` 不存在，编译失败） | `task-2-fm1-state-test-red.log` |
| host 单测 GREEN | `bash scripts/fm1-state-test.sh` | rc **0**，**14/14 PASS** | `task-2-fm1-state-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；编译器 `warning:` 0/0；pass 2 提示 0 | `task-2-build1.log`、`task-2-build2.log` |
| host 门禁回归 | `python3 scripts/fm1-smoke.py --selftest` / `scripts/editor-proto-test.sh` / `scripts/usb-fm1-test.sh` | rc 0 / 0 / 0（SELFTEST OK、12/12、5/5） | `task-2-fm1-smoke-selftest.log`、`task-2-editor-proto-test.log`、`task-2-usb-fm1-test.log` |

`firmware/components/fm1_state/test/fm1_state_test.c` 用例（帧按上游布局手工构造，经 `edp_frame_build` → `edp_frame_parse` → `edp_*_parse`）：

| 用例 | 覆盖 |
|---|---|
| `load_sequence` | begin_load → DUMP（选中轨）→ 三轨 TRACK_DUMP → TRACK_MIX ×4 → LIVE → end_load(true)：valid/stale/failed_step/loads_ok，逐字段装配（Task 2 首版用例；修复轮起 `load_ok` 改为四轨 TRACK_DUMP、与固件同序，见下「修复轮」）；合成轨电平同步进 `p[P_LEVEL]`，鼓轨电平 = `g[G_DRLVL]` |
| `dump_selected_track_only` | DUMP 只落选中轨、全局更新；其余轨逐字节不变；sel 越界 / p_count 128 / 空指针 ⇒ false 且快照逐字节不变 |
| `track_dump_out_of_range` | track 4 / p_count 128 / 空指针 ⇒ false 不动 |
| `track_mix_drum_uses_drlvl` | 鼓轨 ⇒ `globals[G_DRLVL]` + `level`，`p[P_LEVEL]` 不动；合成轨 ⇒ `p[P_LEVEL]` + `level`；mute≠0 ⇒ 1；track 4 拒绝 |
| `push_changed_selected_track` | CHANGED scope 0 落在 `live.sel`（P_LEVEL 同步 level）；scope 1 落全局（G_DRLVL 同步鼓轨 level）；scope 2 / id 越界 / 非推送号 / sel 越界 ⇒ false 不计数不动版本 |
| `push_track_changed` | P_MUTE ⇒ mute、P_LEVEL ⇒ level（鼓轨同时写 G_DRLVL）、P_PAN ⇒ 参数；越界拒绝 |
| `push_reload_and_step` | RELOAD（v3 带选中轨 ⇒ 同步 `live.sel`；v2 不带）⇒ `need_reload` 且快照仍 valid；clear_reload 不清计数；STEP_CHANGED 只计数 |
| `failed_load` | end_load(false) ⇒ valid=0、stale=1、失败步、loads_failed；五个步都能记；之后重载成功恢复 |
| `mark_stale_and_info` | mark_stale ⇒ valid=0、stale=1；set_info |
| `version_monotonic` | 每个成功写入 version +2；失败不写 |
| `copy_consistency` | 副本逐字节相同；奇数版本（写入中）⇒ false 不写出参；空指针 |
| `copy_under_concurrent_writer` | pthread 写线程整份覆盖（全 1 ↔ 全 2）× 20000 次取副本：取到的副本无撕裂（`torn=0`） |
| `param_accessor` / `live_mute_sync` | scope/id 读取与越界；LIVE mutes 位图同步各轨 mute 视图、不回写 `p[P_MUTE]`；op≠0 的 LIVE 拒绝 |

## Task 3 — 轮询壳、console 与设备核对（FM-1 已接，**全程只读**）

受测工作树 = HEAD `4387b3c` + Task 3 改动。设备 Tab5 `/dev/ttyACM0`，FM-1 `FELUCCA SLOOP 2.8.5`（proto 12，P=71/G=50/NTRK=4），
选中轨 = 3（鼓轨）、BPM 82、停止态。本任务**没有向 FM-1 发出任何写帧**：只用 DUMP / TRACK_DUMP / TRACK_MIX 读（只发 track）/
LIVE op 0 / GET / PING（`grep` 自查：`fm1_state` 组件内只有 `fm1_session_dump/track_dump/track_mix_get/live_status`，
LIVE 的 op 常量 `op0 = 0`）。push 上行、8 Hz、拔插三项需要操作员，见「待办」。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| 固件构建 ×2（终版树） | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；`warning:` 0/0；pass 2 提示 0 | `task-3-build1.log`、`task-3-build2.log`（工作壳首次全量编译见 `task-3-build-shell.log`） |
| host 全绿（终版树） | `fm1-state` / `fm1-ctrl` / `editor-proto` / `usb-fm1` / `state` / `knob` / `sound` / `synth` / `seq` / `host` 十个 `*-test.sh`；`fm1-smoke` / `sample_upload` / `gen_settings_fixture` / `screenshot_matrix` 四个 `--selftest` | 14 个脚本 rc **全 0** | `task-3-*-test.log`、`task-3-*-selftest.log` |
| 烧录 | `scripts/flash.sh /dev/ttyACM0` | rc 0，esptool `Hash of data verified` ×3 | `task-3-flash.log` |
| 启动日志 | esptool `flash_id --after hard_reset` 复位后抓 14 s | 无 fatal/abort/backtrace/panic；`fm1_state 工作壳就绪`（4.29 s，栈 6144 + 快照 844 字节在 PSRAM，internal_free 82091 → 81735）；`初载完成: sel=3 engine=12 preset=0 bpm=82 playing=0`（5.31 s）；`main stack hwm=644` | `task-3-boot.log` |
| 设备核对 | 只读会话 `task-3-device-final.log`（原始回显）+ 判定 `task-3-device-verify.txt` | **24/24 PASS** | 见下 |

设备读数（`task-3-device-final.log`，判定脚本逐项比对）：

| 项 | 读数 |
|---|---|
| `SYNC SNAP` 参数 vs `FM1 GET`（10 对） | 选中轨 3（鼓轨，含一对鼓轨/全局）：`GET 0 1/9/25/39/63` = 65/18/0/0/12 = `SNAP T3 p1/p9/p25/p39/p63`；`GET 1 0/1/25/27/29` = 82/0/99/0/0 = `SNAP G g0/g1/g25/g27/g29` —— **10/10 一致** |
| 每轨 level/mute vs TRACK_MIX | 新增只读诊断 `FM1 TRACKMIX <k>`（原先没有 console 读口）：T0 64/0、T1 107/0、T2 104/0、T3 99/0 = `SNAP T0..T3` —— **4/4 一致** |
| `SYNC LIVE` vs FM-1 | bpm 82 = `GET 1 0`；sel=3 与 SNAP 的选中轨标记一致（scope 0 的 GET 落在鼓轨）；playing=0、cpu=17 |
| 轮询负载 | `SYNC LIVE` 的 `polls` 33 → 43（间隔 10.0 s）= **1.00 Hz**（停止态的空闲路径）；期间 `SYNC LOAD` ×3 夹 `FM1 PING` ×6：**ms = 2/1/1/1/1/1**，`FM1 EVENTS timeouts=0 stray=0` 不增长；`SYNC STATS` 不受影响（全 0） |
| 手动触发 | `SYNC LOAD` → `SYNC LOAD ok`（9 次请求，loads 递增）；`SYNC RELOAD` → `need_reload=0`；`SYNC FOO` / `FM1 FOO` 回用法；`FM1 TRACKMIX 4` 被拒 |

**待办（需要操作员，未伪造）**：
1. **push 上行**：FM-1 上拧一个旋钮 ⇒ `SYNC SNAP PUSH changed` 计数、对应参数变化。本次运行 `FM1 EVENTS total=0`。
2. **8 Hz LIVE 路径**：FM-1 处于停止态；启动播放需要向 FM-1 写（LIVE op≠0）或操作员在 FM-1 上按键，本任务只读 ⇒ 未验证。
3. **拔线/重插**：需要物理拔插（5C-1 已记录：`USB5V_EN` 位在本机接法下不切断 FM-1，VBUS 模拟不成立）⇒ `stale=1` / 自动重载未验证；
   代码路径（`worker_task` 的 `!link ⇒ fm1_state_mark_stale`，`link && info_ok && !valid ⇒ load_all`）只有 host 单测覆盖 `mark_stale` 纯函数。

**开发中抓到并修掉的缺陷**（负例证据 `task-3-device-load-fail-deadlock.log`）：首版 `fm1_state_task_load` 用 `lock_started()` 持着工作壳互斥量
再进 `load_all()`，而后者自己取同一把非递归互斥量 ⇒ `SYNC LOAD` 自锁、控制台静默。修法：进 `load_all` 前先释放。

## Task 4 — 文档登记与复核（不改代码、不碰设备）

登记位置：console 回显 `docs/dev/reference/console-and-injection.md`（`SYNC SNAP|LIVE|LOAD|RELOAD`、`FM1 TRACKMIX`）；脚本 `scripts.md`
（`fm1-state-test.sh`、`editor-proto-test.sh` 12 例）；门禁 `verification-gates.md`（两个 host 行 + DeviceState 设备行）；组件现状
`firmware-map.md`（`fm1_state` 节、`fm1_session` 快照类请求、`editor_proto` 调用方）；调研回填 `docs/research/editor-protocol.md` §9；
登记册 `docs/dev/verification-log.md`；路线图 §1/§7/§9。

**复核时发现两处与本包表述不符**（本包的原始日志与判定文件一律不改，只在这里说明）：

1. **冷启动初载缺陷（DI-77；已在下方「修复轮」修掉，原始日志保留不改）**。上面的 24/24 判的是「选中轨 + 全局 + 四轨 level/mute + LIVE + 轮询 + 手动触发」，
   没有检查开机第一份快照本身。对照本包 `task-3-device-final.log`：`loads=1` 的 `SYNC SNAP T0 engine=0 preset=0 … p1=0 p9=0`
   （第 13 行），紧接着第一次 `SYNC LOAD` 后 `T0 engine=2 preset=2 … p1=50 p9=60`（第 110 行）——FM-1 没变、期间没有任何写帧。
   根因在 `firmware/components/fm1_state/src/fm1_state_task.c` 的 `load_all`：冷启动 `sel_hint = 0` ⇒ 跳过轨 0 的 TRACK_DUMP，
   LIVE 报 `sel=3` 后只补轨 3，轨 0 从未被 TRACK_DUMP。FM-1 选中轨 ≠ 0 时每次冷启动必现；level/mute 不受影响。
   判据已补进 `verification-gates.md` 的 DeviceState 行 (a)。
2. **Task 0 事实表「2.8.5 unit 恒空」不对**。静态表 `TP` / `GP` 确实全空（本包 `desc` 用例用的 `LVL` 没问题），但上游
   `eng_noise.c` 的 `NOISE_CLK` 带 unit `"st"`、`params.c` INSERT 的 CRUSH `RATE` 带 `"Hz"`。`edp_desc_parse` 按通用字符串处理
   unit，功能不受影响；只是 host 用例没有覆盖非空 unit。已在 `docs/research/editor-protocol.md` §9 更正。

## 修复轮 — DI-77 冷启动初载漏轨（不改 FM-1 状态，**全程只读**）

受测工作树 = HEAD `493c357` + 修复轮改动。设备 Tab5 `/dev/ttyACM0`，FM-1 `FELUCCA SLOOP 2.8.5`（选中轨 3、BPM 82、停止态，
与 Task 3 同一状态）。修法：`load_all()` 去掉 `sel_hint`，初载一律 DUMP → **四轨** TRACK_DUMP → TRACK_MIX ×4 → LIVE(op 0)（10 次请求）；
`fm1_state_task_copy` 的「无锁、不阻塞」注释改为如实描述（取 `s_mux` 确认已启动，拷贝走无锁版本协议）；`editor_proto.h` 的 DESC
unit 注释改为「不保证为空」并加 host 用例 `desc_unit`。顺带把 host 用例 `load_ok` 改成与固件同序（四轨 TRACK_DUMP）。
没有向 FM-1 发出任何写帧（转录 `grep` 自查：无 `FM1 SET` / `SYNC ENQUE`；LIVE 只经 `SYNC LOAD`/轮询的 op 0）。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 | `fm1-state-test.sh` / `editor-proto-test.sh` / `fm1-ctrl-test.sh` / `usb-fm1-test.sh` | rc 全 0：**14/14**、**13/13**（新增 `desc_unit`）、13/13、5/5 | `fix-di77-fm1-state-test.log`、`fix-di77-editor-proto-test.log`、`fix-di77-fm1-ctrl-test.log`、`fix-di77-usb-fm1-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；`warning:` 0/0；pass 2 提示 0 | `fix-di77-build1.log`、`fix-di77-build2.log` |
| 烧录 | `scripts/flash.sh /dev/ttyACM0` | rc 0，`Hash of data verified` ×3 | `fix-di77-flash.log` |
| 启动日志 | esptool `flash_id --after hard_reset` 复位后抓 14 s | 无 fatal/abort/backtrace；`fm1_state 工作壳就绪`（4.28 s）；`初载完成: sel=3 engine=12 preset=0 bpm=82 playing=0`（5.30 s）；`main stack hwm=644` | `fix-di77-boot.log` |
| 冷启动判据（`verification-gates.md` DeviceState (a)：**开机第一份快照 `loads=1`**） | 复位后第一条命令就是 `SYNC SNAP`（此前没有任何 `SYNC LOAD`）→ `SYNC LIVE` → `SYNC LOAD` → `SYNC SNAP`，判定脚本逐字段比对；随后只读复核 | **36/36 PASS** | `fix-di77-device-coldboot.log`（原始回显）、`fix-di77-device-verify.txt` |

冷启动证据（`fix-di77-device-coldboot.log`，FM-1 选中轨 = 3 ≠ 0，正是缺陷场景）：

| 快照 | T0 | T1 | T2 | T3 | G |
|---|---|---|---|---|---|
| 第一份（`loads=1`，冷启动自动初载） | `engine=2 preset=2 level=64 mute=0 p1=50 p9=60 p25=0 p39=0 p63=0` | `engine=4 preset=10 level=107 mute=0 p1=0 p9=60 p25=0 p39=0 p63=1` | `engine=4 preset=5 level=104 mute=0 p1=12 p9=89 p25=0 p39=-2 p63=5` | `engine=12 preset=0 level=99 mute=0 p1=65 p9=18 p25=0 p39=0 p63=12` | `g0=82 g1=0 g25=99 g27=0 g29=0` |
| `SYNC LOAD` 后（`loads=2`） | 同上 | 同上 | 同上 | 同上 | 同上 |
| Task 3 修复前的第一份（`task-3-device-final.log` 第 13 行） | **`engine=0 preset=0 … p1=0 p9=0`** | 同上 | 同上 | 同上 | 同上 |

第一份快照四轨 + 全局与 `SYNC LOAD` 后逐字段相同，且等于 Task 3 转录里 `SYNC LOAD` 后的已知值（第 110–114 行）。
只读复核：`SYNC SNAP` 对 `FM1 GET` 10/10（选中轨 3 五对 + 全局五对）、对 `FM1 TRACKMIX` 4/4、`SYNC LIVE` bpm = `GET 1 0`、
sel = 3 = SNAP 的选中标记；停止态轮询 `polls` 12 → 22 / 10 s = 1.00 Hz；`SYNC LOAD` ×2 夹 `FM1 PING` ×4 = 1/1/1/1 ms，
`FM1 EVENTS timeouts=0 stray=0`，末份 `loads=4`。非选中轨的参数无法经 `FM1 GET` 直接核对（scope 0 读的是选中轨，改选轨要写 FM-1），
故轨 0–2 的判据 = 「第一份 == post-LOAD == 上一轮已知值」。DI-77 已从 `docs/deferred-issues.md` 删除。

## 评审修复轮 — agent-356 的 I1/I2 与 M1–M9（不改 FM-1 状态，**全程只读**）

受测工作树 = HEAD `0c58e36` + 本轮改动。设备与 FM-1 状态同上（选中轨 3、BPM 82、停止态）。改动摘要（逐项见 `verification-log.md` 行）：

| 项 | 改动 |
|---|---|
| I1 | `load_all()` 在 `begin_load` 时记 `fm1_state_push_seq()`（`changed + track_changed`；STEP_CHANGED 不计——快照没有步数据），结束时变了 ⇒ `fm1_state_request_reload()`；初载期间链路事件（`s_link_seq`）⇒ `mark_stale` |
| I2 | 新增 `fm1_state_task_on_link(present)`：`main.c` 把 `usb_fm1` 的 `on_link` 同时接到 `fm1_session_on_link` 与它；断开 ⇒ 立刻 `mark_stale`，建立 ⇒ 解除连败 WARN 闸与退避；都唤醒工作壳。周期性读链路保留为兜底 |
| M1 | `fm1_session_{track_dump,track_mix_get,live_status}`：回显核对先于解析，回显不符时 `*out` 不动 |
| M2 | 初载失败的 1000ms 退避不被 push / 链路事件唤醒绕过；连败只打一条 WARN（错误码/失败步变了再打）；`fm1_session_need_upgrade()` 为真时初载与轮询都不发 LIVE |
| M3 | TRACK_CHANGED 不再把鼓轨 `p[P_LEVEL]`（上游 `ed_sync` 发的是死参数）写进 `globals[G_DRLVL]`；鼓轨 P_LEVEL push 只进 `params`，`level` 仍 = G_DRLVL |
| M4/M5 | `fm1_state_task.h` / `.c` 文件头：`fm1_state_task_copy` 全程持 `s_mux`；通知来源是 start / push / 链路事件，SYNC LOAD 不通知 |
| M6 | `SYNC LOAD`：工作壳已启动但 INFO 缓存无效 ⇒ `SYNC ERR no_info`（链路在）或 `SYNC LOAD ERR no_link step=none`（链路断）；不再冒充 `not_started` |
| M7 | 本文件 Task 2 表与 `scripts.md` 的三轨表述改为四轨 |
| M8/M9 | `apply_live` 把 `params[P_MUTE]` 同步写成 0/1；`fm1_state_test.c` 鼓轨用例注释更正 |

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 | `fm1-state-test.sh` / `editor-proto-test.sh` / `fm1-ctrl-test.sh` / `usb-fm1-test.sh` | rc 全 0：**15/15**（新增 `push_during_load`；`push_track_changed` / `live_mute_sync` 按 M3/M8 改期望）、13/13、13/13、5/5 | `rev-fm1-state-test.log`、`rev-editor-proto-test.log`、`rev-fm1-ctrl-test.log`、`rev-usb-fm1-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；`warning:` 0/0；pass 2 提示 0 | `rev-build1.log`、`rev-build2.log` |
| 烧录 | `scripts/flash.sh /dev/ttyACM0` | rc 0，`Hash of data verified` ×3 | `rev-flash.log` |
| 启动日志 | esptool 复位后抓 14 s | 无 fatal/abort/backtrace；`fm1_state 工作壳就绪`（4.28 s）；`初载完成: sel=3 engine=12 preset=0 bpm=82 playing=0`（5.69 s）；`main stack hwm=644` | `rev-boot.log` |
| 设备核对（只读） | 冷启动后第一条命令 `SYNC SNAP`（`loads=1`）→ `SYNC LOAD` → 快照比对 → GET/TRACKMIX/LIVE/轮询/LOAD×2 夹 PING | **40/40 PASS** | `rev-device.log`（原始回显）、`rev-device-verify.txt` |

设备读数：第一份快照（`loads=1`、`reload=0`）`T0 engine=2 preset=2 level=64 mute=0 p1=50 p9=60 p25=0 p39=0 p63=0`，与 `SYNC LOAD` 后四轨 + 全局逐字段相同、与已知值相同；
`SYNC SNAP` 对 `FM1 GET` 10/10、对 `FM1 TRACKMIX` 4/4、LIVE bpm/sel 一致；停止态轮询 1.00 Hz；`SYNC LOAD` ×2 夹 `FM1 PING` ×4 全部 1–2 ms，
`timeouts`/`stray` 0，末份 `loads=4 reload=0`。`FM1 EVENTS total=0`（本轮无 push 到达）。

**只在代码审查 / host 层验证、真机未做（不得记通过；DI-78 ④⑤ 与两条不可触发分支）**：on_link 路径（拔插需要物理操作——本轮仍无操作员，
`task-5-push-uplink.txt` 的 75 s 窗口同样没有 push 到达）；初载期间 push ⇒ `reload=1` 的壳编排（纯函数 `push_seq` / `request_reload` 有 host 用例）；
M2 的退避 / WARN 闸 / 需升级门（要旧固件或连续失败）；M6 的 `no_info` / `no_link` 分支（要断链或未协商的链路）。

## 残留 Minor 修复轮 — N1/N2/N3（不改 FM-1 状态，**全程只读**）

受测工作树 = HEAD `6a2f6fb` + 本轮改动。三项：

| 项 | 改动 |
|---|---|
| N2 | 工作壳的退避只在 `!valid` 时压制 `need`，且退避期间不清 `need_reload`——RELOAD push / `request_reload` 落在退避窗口内不再被丢掉；手动 `SYNC LOAD` 成功也清 `s_retry_pending` / `s_fail_warned` |
| N3 | CHANGED scope 0 的 `P_LEVEL` push 在选中鼓轨时不再写 `level`（与 TRACK_CHANGED 同规则；host 断言：`params[P_LEVEL]` 更新、`level` / `G_DRLVL` 不动） |
| N1 | `load_all()` 的 INFO 维数不符分支去掉每次重试都打的 `ESP_LOGW`，由带闸的「初载失败: ESP_ERR_NOT_SUPPORTED step=dump」带出 |

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 | `fm1-state-test.sh` / `editor-proto-test.sh` / `fm1-ctrl-test.sh` / `usb-fm1-test.sh` | rc 全 0：**15/15**（`push_changed_selected_track` 增加选中鼓轨的断言）、13/13、13/13、5/5 | `rev2-fm1-state-test.log`、`rev2-editor-proto-test.log`、`rev2-fm1-ctrl-test.log`、`rev2-usb-fm1-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；`warning:` 0/0；pass 2 提示 0 | `rev2-build1.log`、`rev2-build2.log` |
| 烧录 | `scripts/flash.sh /dev/ttyACM0` | rc 0，`Hash of data verified` ×3 | `rev2-flash.log` |
| 启动日志 | esptool 复位后抓 14 s | 无 fatal/abort/backtrace；`fm1_state 工作壳就绪`（4.28 s）；`初载完成: sel=3 engine=12 preset=0 bpm=82 playing=0`（5.69 s）；`main stack hwm=612` | `rev2-boot.log` |
| 设备核对（只读） | 冷启动后第一条命令 `SYNC SNAP` → `SYNC LOAD` → GET/TRACKMIX/LIVE/轮询/LOAD×2 夹 PING | **34/34 PASS** | `rev2-device.log`、`rev2-device-verify.txt` |

设备读数：第一份快照（`loads=1 reload=0`）`T0 engine=2 preset=2 level=64 mute=0 p1=50 p9=60 p25=0 p39=0 p63=0`，与 `SYNC LOAD` 后四轨 + 全局逐字段相同、与已知值相同；
`SYNC SNAP` 对 `FM1 GET` 10/10、对 `FM1 TRACKMIX` 4/4；停止态轮询 1.00 Hz；`SYNC LOAD` ×2 夹 `FM1 PING` ×4 低毫秒，`timeouts`/`stray` 0，末份 `loads=4 reload=0`。
`FM1 EVENTS total=0`。N2 的两条路径（退避窗口内的 RELOAD push、失败后手动 LOAD 成功解除退避）与 N1 的分支都**未在真机触发**——需要连续失败 / 维数不符的固件，只有代码审查与 host 断言（N3）。

### 操作员窗口（主控，2026-12-03 15:03）

`task-5-push-uplink.txt`：`FM1 EVENTS CLEAR` 后 75s 窗口内 `total=0`，无推送到达（操作员不在设备旁）。DI-78 继续 WAITING_OPERATOR，不计为通过。
