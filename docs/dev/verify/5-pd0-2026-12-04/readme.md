# 5D-0 同步层地基 证据包（docs/dev/verify/5-pd0-2026-12-04）

> 阶段 5 / 5D-0「同步层地基（步数据 + 请求载荷 + 回执回灌）」证据包。分支 `feat/phase5d0`（从 `dev` `0496caa` 拉出；不合 main）。
> 规格 `docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md`，计划 `docs/superpowers/plans/2026-12-04-5d0-sync-step-foundation.md`；门禁口径 AGENTS §5.5。
> 设备 Tab5 `/dev/ttyACM0` + FM-1（`FELUCCA SLOOP 2.8.5`，proto 12，接 USB-A）。**本包全程只读向 FM-1**：只发 GET 类请求
> （`STEP_GET` / `TRACK_STEP` 读形态 / `DRUM_STEP` 读形态 / `LOCK_GET` / `MICRO_GET` / `FILL_GET` / `GET` / `TRACKDUMP` / `TRACKMIX`）、`PING` 与 LIVE op 0；
> 没有任何步写、`SET` 或 LIVE op ≠ 0。`task-N-*` / `fm1-orig-*` 为原始日志，不裁剪。

## Task 0 — 格式与预算（提交 `c911d62`）

**格式表**：上游 `third_party/sloop-fm1/firmware/src/editor.c`（+ `core.h` / `drums.c` / `seq.c` / `project.c`）逐字节抄出，交叉核对
Sloop Go `proto/Requests.kt` / `Replies.kt` / `Backup.kt` 与真机抓取；已回填 `docs/research/editor-protocol.md` §2 各行 + 新 §10
（11 条出入，含本仓库 5D 规格 §3.3 步模型 `time[4]/flags[4]/vel[4]` 是笔误——上游每步各一个）。与计划/brief 不同的事实：
`LOCK_GET 37` 是**整张锁表**（`track, n, n × (step, param, v14)`），不是单步；`LOCK_SET 38` 回复 **7** 字节；`STEP_GET/SET` 作用于
**选中轨**，任意轨走 `TRACK_STEP 30`（回复多一个 track 回显，13 字节）；步回复的 v5 三字节（lvl, hi, rat）**恒在**。

**测量**（`task-0-measure.log`，3 遍；`task-0-stepdump.log`，4 轨 × 64 步 `TRACK_STEP` 读 ×2 遍）。现有 `FM1` 命令没有原始步读口，
用**临时** console `FM1 STEPTIME` / `FM1 STEPDUMP <track>`（经 `fm1_session` 同一把请求互斥；代码未入库，提交前已删，见 Task 1 的
`task-1-device.transcript.log` 末尾 `FM1` 用法行）：

| 项 | 读数 |
|---|---|
| 64 × `STEP_GET`（选中轨 2，停止态）整段墙钟（含每 16 步一个 PING 与 64 行诊断 printf） | 116 / 115 / 115 ms |
| 64 × `DRUM_STEP` 整段墙钟（同上） | 107 / 110 / 110 ms |
| 单次 `STEP_GET`（192 样本） | min 0.67 / 中位 0.99 / p95 2.09 / p99 2.24 / max 2.70 ms |
| 单次 `DRUM_STEP`（192 样本） | min 0.56 / 中位 1.14 / p95 2.15 / p99 2.35 / max 2.42 ms |
| 夹在扫描里的 PING（12 次）/ 全程 39 个 PING 的最大值 | 0.63–2.19 ms / **2 ms**（基线 0.70–1.03 ms） |
| `MICRO_GET` / `FILL_GET` / `LOCK_GET`（各 6 次） | 1.44–2.47 / 0.84–2.08 / 0.65–1.98 ms |
| `FM1 EVENTS` timeouts / stray 增量 | 0 / 0；64 步扫描 fails = 0 |

结论：整轨装载纯请求 ≈ 65–80 ms + extras ≈ 5 ms，带诊断输出也 ≤ 0.12 s——计划自检项「64 次单步请求不得饿死 PING（≤ 3 s 或分批）」
以大余量成立，**不需要分批**；USB 全速 1 ms 帧量化使单次请求呈 1 ms / 2 ms 两档。

真机抓到的回复原字节（`R` / `Q` / `X` / `T` 行）钉进了 host 用例 `device_vectors`。FM-1 当前图案没有 lvl / rat / TIE / 锁 / 非零 nudge
的数据——这些路径只有源码向量（造数据要写 FM-1，超出本片只读约束）。

**尺寸**（`task-0-sizes.txt`；目标编译器 riscv32-esp-elf-gcc esp-14.2.0，本工程 P4 app core）：`sizeof(fm1_state_t)` = **844**（= 启动日志
「快照 844 字节」）；`sizeof(sync_req_t)` = **8**（规格 §2 写「6 字节」，实为 int16 对齐后的 8）；`edp_step_t` 14 / `edp_drum_step_t` 12 /
`edp_lock_t` 106 / `edp_micro_t` 68 / `edp_fill_t` 20 / `edp_bk_t` 276。步数据 4 轨 × 64 步：合成形状 **3,584 B**、鼓形状 3,072 B（取 3,584）；
extras：micro 256 B、fill 64 B、locks 384 B；单选中轨装载集合成 1,090 B / 鼓 962 B——全部放独立 PSRAM 静态区即可。

**只读证明**：`fm1-orig-steptime-pre.txt`（测量前）与 `fm1-orig-steptime-post.txt`（最终固件启动、链路与初载就绪后）的 121 条 `FM1 GET` +
4 `TRACKMIX` + 4 `TRACKDUMP`（284 行参数）`diff` 为空。

## Task 1 — `editor_proto` 解析器 + 构造器 + host 测试（本提交）

受测工作树 = 本提交；host `gcc 15.2.0`，固件 ESP-IDF 5.5.5 / `esp32p4`（app core riscv32）。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 RED（实现前） | `bash scripts/editor-proto-test.sh` | rc **1**（`edp_step_t` 等类型未定义，编译失败） | `task-1-editor-proto-test-red.log` |
| host 单测 GREEN | `bash scripts/editor-proto-test.sh` | rc **0**，**25/25 PASS**，编译 0 警告 | `task-1-editor-proto-test.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；两遍编译器 `warning:` **0/0**，无 CMake / kconfig 提示（未触发 reconfigure） | `task-1-build1.log`、`task-1-build2.log` |
| host 门禁回归 | `usb-fm1-test.sh` / `host-test.sh` / `fm1-state-test.sh`（另跑 `fm1-sync-test.sh` / `fm1-ctrl-test.sh` / `fm1-smoke.py --selftest`） | 6/6 rc 0，编译 0 警告 | `task-1-host-gates.txt`、`task-1-*.log` |
| 内核头文件门禁 | `grep -rn 'FreeRTOS\|freertos\|usb_fm1\|esp_' firmware/components/editor_proto/{include,src}` | 0 命中 | — |
| 烧录 + 启动（最终固件） | `scripts/flash.sh /dev/ttyACM0` | 3× `Hash of data verified`；`App version: 4e007e6-dirty`，无 fatal/abort/backtrace，`fm1_session 就绪` + `fm1_state 工作壳就绪` | `task-1-flash.log`、`task-1-boot.log` |
| 最终固件只读核对 | 等 `link=ready` + `SYNC SNAP valid=1` 后重抓 | `watch=3 info=yes proto=12`、`loads=1 failed=0`；FM-1 状态与 pre 抓取逐字节相同（上节） | `task-1-device.transcript.log`、`fm1-orig-steptime-post.txt` |
| 变异检查 | 对 `src/editor_proto.c` 的临时副本逐条变异后重跑同一套用例（副本未入库） | **42 条杀 41**；存活 1 = 等价变异体（`on` 是 16 位，`>>14` 后本就 ≤ 3，掩 3 与掩 0x7F 同值） | `task-1-mutation.txt` |

用例清单（`firmware/components/editor_proto/test/editor_proto_test.c`，原 13 例保持，`run()` 追加 12 例）：

| 用例 | 覆盖 |
|---|---|
| `step` | STEP_GET 12 字节：双音 TIE + accent/slide、`hi` 不对称向量（只有 rat 借位 / 只有 lvl 借位）、四音全 HARD x4、空步 REST、越域原值不钳（n=7 / time=9 / flags=0x7F）；argc 恰好 / 截断 / 多余容忍 / 错 cmd / 空指针 / 失败不写出参 |
| `track_step` | TRACK_STEP 的 track 回显与 `has_track`；同样的 13 字节按 cmd 6 读 = 尾字节多余；按 30 截断为 12 ⇒ false |
| `step_args` | 构造器黄金向量（n 7→4、note &0x7F、time 9→REST、flags &3、vel &0x7F、hi 不对称）；`with_ext=false` 9 字节；构造 → 帧 → 解析往返（STEP_SET 与 TRACK_STEP） |
| `drum_step` | 全 16 lane 各异 lvl/rat（`on=0xFFFF`，第 3 字节 = 3）逐 lane 取值；字面量（`on=0x8001`、lane 15 HARD → 第 5 字节 0x0C、lane 12 x2 → 第 4 字节 8）；空步；argc / 错 cmd / 空指针 / 失败不写出参 |
| `drum_step_args` | 构造器黄金向量 + 往返（14 字节帧） |
| `lock_get` | 整张锁表：2 项（v14 ± 边界）、无锁、满表 24、少一字节、n=25 且帧长给足 ⇒ false；SET 字段清零 |
| `lock_set` | rc 0（带值）/ 1（越界：has 0、v14(0)=`00 40`）/ 2（仍回报现有锁）/ 3 / 删锁后 has 0；argc 7 恰好 / 6 截断；构造器带值 5 字节、删锁 3 字节（出参先下毒） |
| `micro` | MICRO_GET 65 字节（−32 / 31 / 0 / 越域 −64、63 原样）；MICRO_SET 钳位回显 ± 边界；构造器钳到 −32..31；往返 |
| `fill` | FILL_GET pack7 19 → 16（借位字节非零）；逐步条件 0/1/2/3 原值；FILL_SET 回显；构造器 `% 3`（3→0、4→1、5→2）；往返 |
| `bk` | BK_LIST（2 项 u35、rc 4、满表 16、17 项 ⇒ false、少一字节）；BK_GET（pack7 数据往返、rc 5、rc≠0 却带 count/数据 ⇒ 不理、声称 257 字节 ⇒ false）；BK_PUT（commit rc 0/2/3/5）；构造器黄金向量（get / begin / data 36 与 256 字节、超 256 与容量不足 ⇒ 0 / commit / abort） |
| `bk_song` | 设置对象 48..83 → 16 项（保留字节忽略）；len < 84 ⇒ false；encode 写 0 保留字节；往返 |
| `device_vectors` | 真机原始回复：四音和弦、鼓轨经旧命令的 GM 投影、空步、单音、三段鼓步、MICRO/FILL/LOCK 的空表 |

裁量（写在头文件注释里）：GET/SET 两条命令回复形状不同 ⇒ 一个解析器按 `reply->cmd` 分派并回填 `cmd`（同 `edp_push_t`），会话层（Task 2）
核对 cmd；多余尾字节一律容忍（沿用本文件既有口径）；鼓步存打包的 `on/lvl/rat` 三个字 + `edp_drum_lvl/rat` 取值（线形状与上游内存形状），
不是每 lane 一个数组；构造器对设备必钳的量先掩好（同 Sloop Go），FILL 用 `% 3` 同上游；读请求的参数只有 idx / track，不设构造器。

开发中修正的实现缺陷（测试先红）：`edp_lock_parse` 的 LOCK_SET 分支首版按 8 字节判长，上游是 `ed_b`×5 + `ed_v` = 7 字节——按上游改回。
修正过的测试期望（实现未因之改）：帧内字节须 ≤ 0x7F、v14(0) 的线上字节是 `00 40`、`0xFF` 的 2 bit 值是 3、`hi=3` 的对称向量查不出 lvl/rat
位对调（改用不对称向量）、出参先下毒（否则「没写到」的字节可能恰为 0 蒙混）。

未做 / 留给后续：`docs/dev/reference/scripts.md` 与 `verification-gates.md` 的 editor_proto 行仍写「13 例」（Task 5 文档任务统一改）；
`docs/dev/verification-log.md` 的登记归 Task 5；真机无 lvl/rat/TIE/锁/nudge 非零数据（写 FM-1 才能造）；`STEP_CHANGED` 单步刷新、
8 Hz 播放态读数与 `SYNC STEPS` 只读诊断归 Task 4/5。

## Task 2 — `fm1_session` 步 / 锁 / 微调 / 填充 / 通用 LIVE / 备份请求 + host 用例

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 | `bash scripts/usb-fm1-test.sh` | rc 0：`midi_stream` 5/5 + **`fm1_session` 12/12**，编译 0 警告 | `task-2-usb-fm1.log` |
| 变异检查 | 对 `src/fm1_session.c` 的临时副本逐条变异后重跑同一套用例（副本未入库） | **16/16 杀** | `task-2-session-mutation.txt` |
| host 门禁回归 | `fm1-ctrl-test` / `fm1-state-test` / `fm1-sync-test` / `editor-proto-test` / `host-test` / `fm1-smoke --selftest` | 6/6 rc 0，编译 0 警告 | `task-2-host-gates.txt`、`task-2-*.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；编译器 `warning:` 0/0 | `task-2-build1.log`、`task-2-build2.log` |

`fm1_session.c` 原样编译进 host 用例：ESP-IDF / FreeRTOS 头由 `test/stub/` 替身顶替，传输由假 `usb_fm1_send_frame` 顶替（记请求帧、按脚本回一帧或不应答）。
请求字节按上游 `editor.c` 手写（v14 = 值 + 8192），失败路径断言出参不动、参数非法不发帧。

这套用例在落地前抓到的实现缺陷：① `request()` 的发送缓冲改成指针后容量仍写 `sizeof frame`（= 指针大小），多于 2 个参数的请求全部
`INVALID_ARG` 发不出去；② `fm1_session_bk_put_end` 残留旧签名的 `bk_put` 调用；③ `bk_put` 的 `rc` 空指针判断写在发帧之后（写请求会先发给设备
再报参数错）；④ TRACK_STEP 写多带一个未初始化的字节（`edp_step_args` 实写 12 字节，线上 13 个参数）。

设备核对（只读）与工作壳分派见 Task 3 小节；真机没有 lvl / rat / TIE / 锁 / 非零 nudge 的数据，这些路径仍只有 host 向量。

## Task 3 — `fm1_ctrl` 请求载荷 / 保序 / 回执 / 整组入队 + 工作壳分发

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 | `bash scripts/fm1-ctrl-test.sh` | rc 0：原 13 例 + **新增 6 例 = 19/19**，编译 0 警告 | `task-3-fm1-ctrl-test.log` |
| 变异检查 | 对 `src/fm1_ctrl.c` / `src/fm1_ctrl_payload.c` 的临时副本逐条变异（副本未入库） | **23/23 杀** | `task-3-ctrl-mutation.txt` |
| host 门禁 | `usb-fm1-test`（5 + 12）/ `fm1-state-test` / `fm1-sync-test` / `editor-proto-test` / `host-test` / `fm1-smoke --selftest` | 7/7 rc 0，编译 0 警告 | `task-3-host-gates.txt`、`task-3-*.log` |
| 内核纯度 | `grep -rn 'FreeRTOS\|freertos\|usb_fm1\|esp_' components/fm1_ctrl/{include/fm1_ctrl.h,src/fm1_ctrl.c,src/fm1_ctrl_payload.c}` | 0 命中 | — |
| 固件构建 ×2（最终固件） | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；编译器 `warning:` 0/0，第二遍无 CMake / kconfig 提示 | `task-3-build1.log`、`task-3-build2.log` |
| 烧录 + 启动（最终固件） | `scripts/flash.sh /dev/ttyACM0` | 3× `Hash of data verified`；`App version: 0372a2e-dirty`，无 fatal / abort / backtrace，无 E 级日志；启动行 `队列 16384 条 + 载荷池 64×256 字节在 PSRAM` | `task-3-flash.log`、`task-3-boot.log` |
| 最终固件只读核对 | `FM1 STATUS` / `SYNC SNAP` / `SYNC STATS` / `FM1 PING` ×3 / `SYNC LOAD` / `FM1 EVENTS` | `link=ready … proto=12`；`SYNC SNAP valid=1 stale=0 loads=1 failed=0`；PING 1 / 2 / 1 ms；**`SYNC LOAD ok`**（loads=2 failed=0）；队列全 0；timeouts=0 stray=0 | `task-3-device.transcript.log` |
| 只读证明 | 抓取前后各 129 行（121 `FM1 GET` + 4 `TRACKMIX` + 4 `TRACKDUMP`）`diff` | **逐字节相同**（临时诊断固件之后一次、最终固件再一次） | `fm1-5d0t23-pre.txt`、`fm1-5d0t23-post.txt` |

**新请求路径的真机核对**（`task-3-device-temp.transcript.log`；用**临时** console `FM1 S5D …` / `SYNC S5D …`，代码未入库、最终固件已删除并重烧——同 Task 0 的
`FM1 STEPTIME` 做法）。全程只发 GET 类请求与 LIVE op 0，没有任何步写 / `SET` / LIVE op ≠ 0 / BK PUT：

| 路径 | 读数 |
|---|---|
| `fm1_session_track_step_get(2, 5)` | `has_track=1 n=1 note=77 vel=96`；单次 0.75–1.76 ms（`ECHO 8`） |
| `fm1_session_drum_step_get(5)` | `on=0010`；64 步 `DRUM_STEP` 读 79 ms |
| 64 步 `TRACK_STEP` 读（轨 2） | 104 ms，fails=0 |
| `lock_get` / `micro_get` / `fill_get` ×4 轨 | 全 `ESP_OK`；n=0、nonzero=0、cond=64/0/0/0 |
| `fm1_session_live(0, NULL, 0)` | `op=0 bpm=82 sel=2 step=7,6,7,6` |
| `fm1_session_bk_list` / `bk_get(1, 48, 36)` | rc=0 count=14（`0:3816 1:88 2:3816 9:1464 …`）；get rc=0 off=48 count=36 len=36（1 ms） |
| 工作壳分派（读形态）：STEP / DRUM_STEP / MICRO / FILL / LOCK / LIVE_OP 0 / BK LIST / BK GET | 每条 `results=1 ok=1 err=0`，`SYNC STATS` acked 递增、timed_out=0 |
| 64 条 `SYNC_REQ_STEP` 读整组入队 | `results=64`、末条 id=63、`coalesced=0`、acked=72、timeouts=0 stray=0 |

真机仍没有 lvl / rat / TIE / 锁 / 非零 nudge 的数据（写 FM-1 才能造），这些路径只有 host 向量；BK 的 `song=decode_failed` 是临时命令只取了
36 字节（解码器要整个 88 字节对象），不是缺陷。写形态（步写 / MICRO_SET / FILL_SET / LOCK_SET / BK PUT）在真机上**未执行**（本片只读），只有 host 的帧构造用例。

