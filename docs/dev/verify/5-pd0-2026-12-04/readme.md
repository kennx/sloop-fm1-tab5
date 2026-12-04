# 5D-0 同步层地基 证据包（docs/dev/verify/5-pd0-2026-12-04）

> 阶段 5 / 5D-0「同步层地基（步数据 + 请求载荷 + 回执回灌）」证据包。分支 `feat/phase5d0`（从 `dev` `0496caa` 拉出；不合 main）。
> 规格 `docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md`，计划 `docs/superpowers/plans/2026-12-04-5d0-sync-step-foundation.md`；门禁口径 AGENTS §5.5。
> 设备 Tab5 `/dev/ttyACM0` + FM-1（`FELUCCA SLOOP 2.8.5`，proto 12，接 USB-A）。**本包全程只读向 FM-1**：只发 GET 类请求
> （`STEP_GET` / `TRACK_STEP` 读形态 / `DRUM_STEP` 读形态 / `LOCK_GET` / `MICRO_GET` / `FILL_GET` / `GET` / `TRACKDUMP` / `TRACKMIX`）、`PING` 与 LIVE op 0；
> 没有任何步写、`SET` 或 LIVE op ≠ 0。**Task 5 的例外**：`sync.sh` 是既有门禁，经 companion 执行端写 FM-1 的参数 / 选轨并按写前捕获
> 逐项还原（spec §5 硬规则，`task-5-fm1-orig-sync.txt`）；步数据核对里的两次选轨同样经执行端并还原。全程没有步写、没有 LIVE op ≠ 0。
> `task-N-*` / `fm1-orig-*` 为原始日志，不裁剪；`SHA256SUMS` 覆盖包内其余全部文件（不自含）。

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

未做 / 留给后续：`docs/dev/reference/scripts.md` 与 `verification-gates.md` 的用例数已在 Task 5 统一更新（25 / 17 / 19 / 21 / 24），
`docs/dev/verification-log.md` 的登记见 Task 4 / Task 5 两行；真机无 lvl/rat/TIE/锁/nudge 非零数据（写 FM-1 才能造）；`SYNC STEPS` 只读诊断
见 Task 5；`STEP_CHANGED` 单步刷新与 8 Hz 播放态读数**仍待操作员**。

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


## Task 4 — `fm1_state` 步数据源 + DI-80 回执回灌（提交 `f166044` / `ae46b61`）

受测工作树 = 提交 `f166044` + `ae46b61`（构建时 HEAD 还带着 Task 5 的 console 改动，`App version: 516cc32-dirty`）；host `gcc 15.2.0`，
固件 ESP-IDF 5.5.5 / `esp32p4`。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| `fm1_state` host 单测 | `bash scripts/fm1-state-test.sh` | rc 0，**24/24 PASS**（原 15 + 新 9），编译 0 警告；两套并发用例各 × 20,000 次 `torn=0`（连跑 8 遍） | `task-4-fm1-state-test.log` |
| `fm1_sync` host 单测 | `bash scripts/fm1-sync-test.sh` | rc 0，**21/21 PASS**（原 13 + 新 8；同编真实 `fm1_ctrl` 队列跑回执顺序），编译 0 警告 | `task-4-fm1-sync-test.log` |
| host 门禁回归 | `editor-proto-test` 25/25、`usb-fm1-test` 5 + 12、`fm1-ctrl-test` 19/19、`fm1-smoke.py --selftest` | rc 全 0，编译 0 警告 | `task-4-*.log` |
| 其余 host 门禁 | `state-test` / `seq-test` / `knob-test` / `sound-test` / `synth-test` / `host-test`（182 golden） | 见 `task-4-host-gates.txt` | `task-4-host-gates.txt`、`task-4-host-test.log` |
| 内核纯度 | `grep -rn 'FreeRTOS\|freertos\|usb_fm1\|esp_' components/fm1_state/{include/fm1_state.h,src/fm1_state.c}` | 0 命中 | — |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；编译器 `warning:` 0/0 | `task-4-build1.log`、`task-4-build2.log` |

**开发中抓到的实现缺陷（并发用例先红）**：`fm1_state_t` 的写入协议「进入写入 `version++`、写完再 `version++`」是普通的非原子自增，gcc -O2
按 as-if 规则把两次自增**合并成一次 `+2` 落在数据拷贝之后**（`fm1_state_steps_commit` 的汇编：`movl (%rdx), %eax … addl $2, %eax`，
奇数窗口不可见）。新写的「两份整轨数据来回提交 + 20,000 次取副本」用例在 x86 上每轮读到几百到几千次撕裂；把两个区的 `version`
改成 C11 `_Atomic uint32_t`（大小与布局不变）后 8 遍 × 20,000 次全部 `torn=0`。原有的 `fm1_state_t` 并发用例此前是靠代码生成的运气
通过的（同一类缺陷），一并修掉。另有两处在自审里改掉的设计问题（都没有留下先红的用例）：① 整轨读完成时「全清 pending」会抹掉
**装载期间**到的 `STEP_CHANGED`（那次读可能早于设备的修改）⇒ 改为只清开始读时就在 pending 的位（`fm1_state_steps_trig_done`）；
② `load_all()` 排在 `steps_fail` / `load_steps` 之前导致隐式声明编译失败 ⇒ 前移声明（首次构建的日志被重跑覆盖，未留档）。

**DI-80 机制**（`main.c` `on_sync_result`，登记于 `fm1_ctrl_task_start()` 之后、`state_set_executor` 之前）：`fm1_ctrl` 内核只在队头弹出时
回调（成功 `ack_result` / 重试耗尽 / 断连 / flush 各一次），被合并掉的 SET 从没进过队列、没有回执。成功 ⇒ `fm1_sync_result` 写快照
（SET / TRACK_PARAM 的钳位回显 + 电平 / 静音视图、TRACK_MIX、TRACK 选中轨、PRESET 实际应用的下标、LIVE 整份状态）→
`fm1_sync_result_steps` 写步数据区（读回步 / micro·fill 钳位回显 / 锁表；自源 LOCK_SET 的 rc 0 ⇒ 请求重读 extras）→ TRACK 回执 ⇒
`fm1_state_task_sel_echo`（步数据按设备回显的选中轨重读）；失败只计数（乐观值留着等 push / 重载）。**为什么按序就够**：回执顺序 ==
入队顺序，最后一份回执对应最后一次入队的编辑，快照收敛到设备的最新值；中间的回执可能短暂盖掉更晚编辑的乐观值，但那正是设备此刻
的真实值（host 用例「三条 TRACK_PARAM：回显 127 / 100 / 110」）。锁序只按 `fm1_ctrl` 互斥量 → `fm1_state` 互斥量进入。

## Task 5 — console 只读诊断 + 设备核对 + 文档（提交 `8fde8d5` + 本提交）

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| 烧录 + 启动（最终固件） | `scripts/flash.sh /dev/ttyACM0` → esptool 硬复位后抓 14 s | 3× `Hash of data verified`；`App version: 516cc32-dirty`；无 fatal / abort / backtrace / E 级日志；`fm1_state 工作壳就绪（… 快照 844 + 步数据 1120 + 暂存 1096 字节在 PSRAM）`；`main stack hwm=612`（≥512）；**`步数据装载: track=2 nstep=64 synth 用时 79 ms`** → `初载完成` | `task-5-flash.log`、`task-5-boot.log` |
| 设备只读核对（合成轨 2 + 鼓轨 3） | `task-5-device-verify.py steps`（临时脚本，依赖 `inject.py` 的 `Session` / `sync_device_select`） | **31 PASS / 0 FAIL / 2 操作员待办**（下表） | `task-5-device.transcript.log`、`task-5-device-stdout.txt`、`task-5-device-verify.py` |
| 只读证明 | 烧录前 / 全部设备核对后的写前捕获（`FM1 INFO` / `SYNC SNAP` / `SYNC LIVE` / 4×TRACKDUMP / 4×TRACKMIX / GET 1 ×50 / GET 0 ×71）参数行 `diff` | **536 行逐行相同**；选中轨 2 → 鼓轨 3 → **还原 2**；模式 local 还原 | `fm1-5d0t45-pre.txt`、`fm1-5d0t45-post.txt` |
| `sync.sh`（FM-1 已接） | `bash scripts/inject/sync.sh /dev/ttyACM0` | **148 PASS / 0 FAIL / 3 操作员待办**；`LIVEHASH` 入口==出口 | `task-5-inject-sync.log`、`task-5-inject-sync.transcript.log`、`task-5-fm1-orig-sync.txt`（写前捕获）；同顺序复跑 `task-5-inject-sync-rerun.log` 同为 148 / 0 / 3 |
| LOCAL `sound` / `mixer` / `device` / `nav` | 同上四条 | `mixer` 303 / 0、`device` 144 / 0、`nav` **556 / 0**；`sound` 首跑 423 / **1 FAIL**（DI-71 一类，见下）、同顺序复跑 **425 / 0** | `task-5-inject-mixer.log`、`task-5-inject-device.log`、`task-5-inject-nav.log`、`task-5-inject-sound-fail{,.transcript}.log`、`task-5-inject-sound-rerun{,.transcript}.log` |

**设备读数**（FM-1 SLOOP 2.8.5 proto 12，停止态，BPM 82；全程只发 GET 类 / LIVE op 0，唯一的写是经执行端的两次选轨并还原）：

| 项 | 读数 |
|---|---|
| 开机初载末尾的步装载（工作壳上下文，UI 空闲） | `track=2 nstep=64 synth 用时 79 ms`（启动日志）；`SYNC SNAP … steps_valid=1 steps_track=2` |
| 合成轨 2：`SYNC STEPS` 摘要 | `valid=1 current=1 track=2 sel=2 nstep=64 … failed=0 refresh=0 active=4 first=2 last=13` |
| 合成轨 2：64 步逐字段 vs Task 0 的 `TRACK_STEP` 直接读 | **64/64 相同**（n / note×4 / time / flags / vel / lvl×4 / rat×4 / micro / fill；`task-0-stepdump.log`） |
| `SYNC LOCKS` / `MICRO` / `FILL` | `n=0`；micro 64 个 0；fill 64 个 0（与 Task 0 的 `X` 行一致） |
| `SYNC LOAD` ×2（控制台上下文，各夹 PING ×3） | 两次 `SYNC LOAD ok`、`steps_valid=1 steps_track=2`；步装载 `last_ms=78` / **78 ms**（10 次参数请求另计，主机侧整条 207 ms）；装载前 PING 1/1/2 与 1/1/1 ms、装载后 1 / 1 ms；`FM1 EVENTS timeouts=0 stray=0` |
| 选鼓轨（`SYNC MODE companion` + Sound 页选轨条 TAP = `TRACK 27`） | `SYNC LIVE sel=3` 后轮询到 `steps_valid=1 steps_track=3`；`SYNC STEPS … loads=8 failed=0 last_ms=244 active=16 first=0 last=15` |
| 鼓轨 3：64 步 | idx 0–3 的 `on` 位图 == Task 0 的 `DRUM_STEP` 直接读；64 步的 `on` 按上游 `ed_dstep_old`（`drums.c` `LANE_NOTE`）投影后 == `TRACK_STEP` 直接读（n / 音高 / vel 100 / 无 accent），lvl·rat 全 0 |
| 选轨还原 | `steps_track=2`；`SYNC LIVE sel=2`；`SYNC MODE mode=local`；`SYNC STATS … results_ok=4 results_fail=0`（两条 TRACK 回执 ok） |
| 工作壳上下文 vs 控制台上下文的整轨装载 | UI 重绘期间（Sound 页 TAP 之后）**235 / 244 ms**，空闲 / 控制台 **78–79 ms**——工作壳优先级 3 低于 LVGL 4；都远小于 3 s 门限，PING 在 `fm1_session` 任务里不受影响 |

**耗时的一处出入（如实记录）**：计划按 Task 0 的控制台侧读数写「~115 ms」；真机上工作壳自己触发的装载在 UI 重绘期间约 240 ms
（`fm1_state` 任务优先级 3，被 LVGL / 输入任务抢占），空闲时 79 ms。不需要分批，PING 不受影响；已登记 DI-83 ③。

**`sync.sh` 里的回执回灌**：全程 14 次 `SYNC SNAP` 都是 `steps_valid=1`，`steps_track` 跟着每次选轨（2 → 1 → 0 → 3 → 0 → … → 2）；
`SYNC STATS` 每一行 `results_ok == acked`、`results_fail=0`；场景 ⑤ 的 5 条同 key `SET` 合并成 1 条（`coalesced=4`，`enqueued=25
acked=21`）后 `SYNC SNAP g1` == 末次编辑（被合并的 12/13/14 没有回执可写回）。场景 ⑥「联动下 STEP TAP 被拒」仍成立（映射在 5D-1）。

**操作员待办（WAITING_OPERATOR，不是通过）**：① `STEP_CHANGED` 单步刷新 + 静默对账——要在 FM-1 上录音 / 编辑步；② 回执的钳位 /
失败分支在真机上的可见读数（`sync.sh` 只覆盖「回显 == 请求值」的在序回灌；钳位与失败分支只有 host 用例）；另沿用 5C 的三项
（拧旋钮 push、8 Hz 播放态、拔线 / 重插）。

**验证脚本自身的两次失败**（不是固件失败，留档 `task-5-device-attempt1-fail.transcript.log`）：第一次把 `SYNC STEPS 64` 的回显期望写成
`ERR out_of_range`，实际先被参数范围检查挡下回 `SYNC ERR invalid`；第二次只拿 3 个 lane 试推鼓轨的旧命令投影，49 步「不符」——
读上游 `drums.c` 的 `LANE_NOTE`（16 项）后按 `ed_dstep_old` 全量投影，64/64 一致。最终一遍（上面 31 PASS）是修正脚本后的完整重跑。

**注入回归**（同一 boot：步数据核对 → `sync` → `sound` → `mixer` → `device` → `nav`，全部 0 WARN）：`sync` **148 / 0**（另 3 段
操作员待办）；`mixer` **303 / 0**；`device` **144 / 0**；`nav` **556 / 0**；`sound` 首跑 **423 PASS / 1 FAIL**，同顺序复跑 **425 / 0**。

`sound` ⑪ 的首跑失败：`10 次 SOUND↔STEP 往返后 pool_free 42016 → 41816（Δ=−200B，允许 |Δ| ≤ 128B）`——同段的「单次往返的最大池
下降 80B ≤ 128B（无逐次增长）」PASS、LIVEHASH 入口==出口。这是 DI-71（池首末差对池历史敏感）一类；本次改动不碰 LVGL 池（`sloop_ui`
无改动，步装载在 `fm1_state` 任务里，`sound` 场景在 LOCAL 模式下不触发步装载）。按 DI-71 的口径「记录不隐藏 + 同顺序复跑一次、
两次读数都进证据包、复跑通过不等于门禁稳定」处置：同一 boot 上再跑一遍 `sync`（148 / 0）→ `sound`，读数
`40864 → 40800（Δ=−64B）`、单次最大下降 52B，**425 / 0**。两次的 stdout 与原始 transcript 都在上表（`-fail` / `-rerun`）。

## 评审修复波（agent-369 片评审；提交 `fa33b97` / `0c3bdeb` / `147d0d0` / `28690aa` + 本提交）

受测固件 = `28690aa` 的工作树构建（`App version: 53e53fe-dirty`）；host `gcc 15.2.0`，ESP-IDF 5.5.5 / `esp32p4`。全程只读向 FM-1
（例外同上：`sync.sh` 经执行端写参数并按写前捕获还原）。

| 项 | 修了什么 | 提交 |
|---|---|---|
| 1（重要）| `fm1_sync_result_steps` 的 MICRO / FILL / LOCK 读分支（整轨读）与 LOCK 写分支不比轨号：别轨的回执会让步数据区装着别轨的 extras 却仍 `valid`。三个 case 合并、读写都先 `req->scope == sp->d.track`；`case_result_steps` 加三条 NONE 断言（别轨的 MICRO_GET / FILL_GET / LOCK_SET ⇒ 不写、版本不动） | `fa33b97` |
| 2 | `fm1_ctrl_task` 的 worker 在锁内拷下队头后不持锁发送，`req.payload` 仍指向队列的载荷块，发送窗口里 `fm1_ctrl_task_flush()` 可弹出在飞项并归还该块 ⇒ 锁内把载荷拷进任务私有的 `s_payload`（PSRAM 256 字节）再发 | `147d0d0` |
| 3 | `send()` 的 `replied_engine / rc / nudge / cond` 初始化为 0（会话函数失败时不出参不保证写过）；文件头第 4 步注释改为 `ack_result()` | `147d0d0` |
| 4 | 新增 `s_sel_seq`：`fm1_state_task_sel_echo` 改选中轨时 +1；LIVE 轮询与 `load_all` 在发请求前记下序号，回复到手后序号变了就不拿回复里的旧选中轨回退 `s_dev_sel` 与快照 `live.sel` | `0c3bdeb` |
| 5 | `fm1_ctrl.h` 写明回调不得保留 `req->payload`、`peek()` 指针与载荷的有效期；`fm1_ctrl_ack()` 保留（固件无调用方，host 单测当「不带回执的弹出」用，约 55 处）并注明风险 | `147d0d0` |
| 6 | `edp_step_args` 出参声明 `out[13]` → `out[12]`（调用方 `fm1_session_track_step_set` 传 `args[14]` 的 `args + 1`、线上取前 13 个，行为不变）；DI-82 去掉第三项 | `28690aa` |
| 7 | `firmware-map.md`（`sync_req_t` 16 字节布局、`fm1_ctrl_cfg_t` 含 `payload_free`、`ack_result` 与回灌现状、usb-fm1 17 / editor-proto 25 的用例数、`s_sel_seq`、extras 回灌的轨号条件）；路线图 5C 行与 5C 规格 §保留行把 DI-80 标为已于 5D-0 闭合 | 本提交 |

**变异检查**（`rev-mutation.txt`，脚本 `rev-mutation.py`；编译命令同 `fm1-state-test.sh` / `fm1-sync-test.sh`，-O2；Task 4 的
两个源文件此前没有做过）：`fm1_state.c` 32 条 + `fm1_sync.c` 18 条 = **50 条，杀 49**。存活 1 = 等价变异体（`fm1_sync_result_steps`
的 DRUM_STEP 轨别守卫与下层 `fm1_state_steps_set_drum` 自己的轨别检查重复）。修复项 1 的守卫去掉后被新增断言杀掉；为了让
PRESET 落鼓轨的守卫可被杀死，把该断言改成同时核对版本不动（`fm1_sync_test.c`）。

| 门禁 | 命令 | 结果 | 证据 |
|---|---|---|---|
| host 单测 | `fm1-sync-test.sh`（21 例，含新增 3 条断言）/ `fm1-state-test.sh` 24 / `fm1-ctrl-test.sh` 19 / `editor-proto-test.sh` 25 / `usb-fm1-test.sh` 5 + 12 | rc 全 0，编译 0 警告 | `rev-fm1-sync-test.log`、`rev-fm1-state-test.log`、`rev-fm1-ctrl-test.log`、`rev-editor-proto-test.log`、`rev-usb-fm1-test.log` |
| 其余 host 门禁 | `state-test` / `seq-test` / `knob-test` / `sound-test` / `synth-test` / `host-test`（182 golden，0 changed）/ `fm1-smoke --selftest` | rc 全 0（`state-test.sh` 仍是那条既有告警） | `rev-host-gates.txt`、`rev-host-test.log`、`rev-fm1-smoke-selftest.log` |
| 固件构建 ×2 | `scripts/build.sh && scripts/build.sh` | rc 0 / 0；第二遍编译器 `warning:` 0 | `rev-build1.log`、`rev-build2.log` |
| 烧录 + 启动 | `scripts/flash.sh /dev/ttyACM0`；esptool 硬复位后抓启动日志 | 3× `Hash of data verified`；`App version: 53e53fe-dirty`；无 fatal / abort / backtrace / E 级日志；`main stack hwm=612`；`步数据装载: track=2 nstep=64 synth 用时 78 ms` | `rev-flash.log`、`rev-boot.log` |
| 设备只读 sanity | `rev-device-verify.py steps`（同 Task 5 的脚本） | **32 PASS / 0 FAIL / 2 操作员待办**：`SYNC SNAP steps_valid=1 steps_track=2`；合成轨 64 步逐字段 == Task 0 直接读；`SYNC LOAD` ×2 ok、步装载 78 / 78 ms、PING 1 ms、`timeouts=0`；鼓轨 64 步一致；选轨 / 模式还原 | `rev-device.transcript.log`、`rev-device-stdout.txt`、`rev-device-verify.py` |
| `sync.sh` | `bash scripts/inject/sync.sh /dev/ttyACM0` | **148 PASS / 0 FAIL / 3 操作员待办**；14 次 `SYNC SNAP` 全 `steps_valid=1`；每行 `SYNC STATS` 都是 `results_fail=0` | `rev-inject-sync.log`、`rev-inject-sync.transcript.log` |
| 只读证明 | 全部设备核对之后的 FM-1 参数捕获（536 行）对 Task 5 的写前捕获 `fm1-5d0t45-pre.txt` | **逐行相同**；选中轨 2 | `rev-fm1-orig-post.txt` |

**过程里的一处工具失误（如实记录）**：这一波的「烧录前捕获」与「全部核对后捕获」被验证脚本写进了同一个文件名
（`fm1-orig-5d0t45-rev.txt`，`t45_dev.py pre` / `post` 用同一个 label），后者覆盖前者，脚本随后打印的「536 行逐行相同」是
自己和自己比、**无效**。改用 Task 5 的写前捕获做基线重新 `diff --strip-trailing-cr`（入库文件是 CRLF），结果如上表。
这期间的写只有 `sync.sh`（它自带写前捕获与 ⑨ 的逐项还原核对，本次 PASS）。启动日志第一次抓取也漏了两行
（`wait_boot` 返回后端口关着睡了 1 s），改脚本后重抓才有 `main stack hwm` 那一行。
