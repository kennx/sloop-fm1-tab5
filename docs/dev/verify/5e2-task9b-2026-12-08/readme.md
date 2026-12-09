# 5E-2 Task 9b：COMPANION 采样上传的设备首验（2026-12-08）

分支 `feat/phase5e`，入口 HEAD `00b1176`（`fm1_smp` 已就绪）。受测固件 = `00b1176` + 本任务的三处修复（见 §5），`App version` 仍显示 `00b1176`（工作树未提交）。设备 `/dev/ttyACM0`，FM-1 `1209:0001` "Felucca"，SLOOP 2.8.5 / proto 12。

目标槽 = **FM-1 slot 0**（`SMP INFO FM1` 四槽均 `EMPTY`，无需 BKGET 捕获，也未产生任何用户采样捕获文件）。全程 `SYNC MODE companion` + 停止走带；不拔插、不按 FM-1 面板、不做 section LOAD/STORE。

## 1. 门禁 → 命令 → 结论

| 门禁 | 命令 | 证据 | 结论 |
|---|---|---|---|
| 构建 ×2、0 警告 | `scripts/build.sh`（修复前/后 + 最终树连续三次） | `task-9b-build{1,2,3,4,5}.log` | 五次 rc 0，`warning:`/`error:` 0（最终树 build3→5，注释改动后重建） |
| host 状态层 | `scripts/state-test.sh` | `task-9b-state-test.log` | **70 passed / 0 failed**（新增 `case_companion_sample_import_local`） |
| host fm1_state | `scripts/fm1-state-test.sh` | `task-9b-fm1-state-test.log` | 39 passed / 0 failed |
| host FM-1 事务层 | `scripts/usb-fm1-test.sh` | `task-9b-usb-fm1-test.log` | 13 passed / 0 failed |
| host 协议层 | `scripts/editor-proto-test.sh` | `task-9b-editor-proto-test.log` | 29/29 PASS |
| host 队列 / 翻译 | `scripts/fm1-ctrl-test.sh` / `scripts/fm1-sync-test.sh` | `task-9b-fm1-ctrl-test.log` / `task-9b-fm1-sync-test.log` | 22/22、45/45 |
| 烧录 | `scripts/flash.sh` ×4（最后一次 = 最终树） | `task-9b-flash.log` / `-flash2.log` / `-flash3.log` / `-flash-final.log` | 每次 3× `Hash of data verified` |
| 启动 | 烧录后 8 s 串口 | `task-9b-boot-final.log`（另 `-boot{,2,3}.log`） | `App version: 00b1176`、`UI 就绪: 13 页`、`main stack hwm=516`；无 fatal/abort/backtrace |
| 设备首验 | 见 §2 raw 回显 | `task-9b-transcript.log`（原始字节） | 上传 → 设备槽 → 本地不变 → 播放拒绝 → 擦除还原，全部符合 |

## 2. 逐条设备验证（原始回显）

### 2.0 起点（四槽 + 本地槽 + 统计基线）

```
# [task9b] SMP INFO FM1
SMP INFO FM1
SMP FM1 0 EMPTY
SMP FM1 1 EMPTY
SMP FM1 2 EMPTY
SMP FM1 3 EMPTY
# [task9b] SMP INFO
SMP INFO
SMP 0 EMPTY
SMP 1 EMPTY
SMP 2 USED name=TONE.WAV zones=1 kb=0
SMP 3 EMPTY
# [task9b] SYNC STATS
SYNC STATS enqueued=2 coalesced=0 sent=2 acked=2 timed_out=0 retried=0 dropped=0 dropped_on_disconnect=0 note_dropped=0 queue=0/16384 retries=2 results_ok=2 results_fail=0
# [task9b] STORE LIVEHASH
LIVEHASH EF339BB4
# [task9b] ENG MEM
ENG MEM internal_free=69143 internal_min=68596 psram_free=29628484 psram_min=29628484
```

（基线 `enqueued=2` 来自入口切 COMPANION 后的既有 SET；入口 `SEQ APPLY STOP` 在 LOCAL 执行、不入队；导入/擦除走同步 SMP 请求、也不入队，故到 §2.4 之前保持不变。）

### 2.1 `SMP IMPORT 0 /in/tone.wav` → 设备槽

```
# [task9b] SYNC LIVE
SYNC LIVE valid=1 playing=0 play_asked=0 song_mode=0 flags=0x00 flags2=0x02 bpm=82 section=A asked=- chain=0/0 mutes=0x0 solos=0x0 recs=0x0 sel=3 punch=-1 cpu=12 song=0/4 bar=0/4 stored=0x01 master=knob(0) throws=0x00 polls=18
# [task9b] SMP IMPORT 0 /in/tone.wav
SMP IMPORT 0 /in/tone.wav
SMP IMPORT slot=0 path=/in/tone.wav OK
# [task9b] elapsed_ms=91 prompt=1
# [task9b] SMP JOB
SMP JOB state=ok slot=0 kind=files pct=100 msg="ok"
# [task9b] SMP INFO FM1
SMP INFO FM1
SMP FM1 0 USED name=TONE.WAV zones=1 kb=1
SMP FM1 1 EMPTY
SMP FM1 2 EMPTY
SMP FM1 3 EMPTY
```

- `SMP JOB` 是同步 pump：`SMP IMPORT` 返回时 job 已是 `ok`，主机侧看不到中间的 `state=upload` 拍；**上传总时长 = 命令耗时 91 ms**（`/in/tone.wav` 4 044 B，`task-9b-transcript.log` 的 `elapsed_ms=91`）。同一序列在中间固件上复跑为 353 ms，两次都远低于 15 s 预算。
- 目标槽 `name=TONE.WAV zones=1 kb=1`（设备侧数据 1 KiB），其余三槽不变。

### 2.2 本地槽不变 + 统计 + 链路

```
# [task9b] SMP INFO
SMP INFO
SMP 0 EMPTY
SMP 1 EMPTY
SMP 2 USED name=TONE.WAV zones=1 kb=0
SMP 3 EMPTY
# [task9b] SYNC STATS
SYNC STATS enqueued=2 coalesced=0 sent=2 acked=2 timed_out=0 retried=0 dropped=0 dropped_on_disconnect=0 note_dropped=0 queue=0/16384 retries=2 results_ok=2 results_fail=0
# [task9b] FM1 STATUS
FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=118 tx=118 drops=0 open_fail=0 midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0
```

本地槽 0/1/3 仍 `EMPTY`、槽 2 仍 `USED name=TONE.WAV`（与入口逐字相同）；`drops=0`、`timed_out` 与基线相同（差值 0）、`queue=0/16384`；`FM1 STATUS link=ready`。SMP 上传走 `fm1_session` 的同步请求，不占 `fm1_ctrl` 队列，故 `enqueued` 不变。

### 2.3 播放中拒绝（步骤 7）

`SEQ APPLY PLAY` 后 `SYNC LIVE` 读到 `playing=0 play_asked=1`（设备已收到播放请求、尚未开播）；此时对 **另一个空槽 1** 发起导入：

```
# [task9b] SMP IMPORT 1 /in/tone.wav
SMP IMPORT 1 /in/tone.wav
SMP ERR playing
Command returned non-zero error code: 0x1 (ERROR)
# [task9b] elapsed_ms=172 prompt=1
# [task9b] SMP JOB
SMP JOB state=err slot=1 kind=files pct=100 msg="playing"
# [task9b] SMP INFO FM1
SMP FM1 0 USED name=TONE.WAV zones=1 kb=1
SMP FM1 1 EMPTY
SMP FM1 2 EMPTY
SMP FM1 3 EMPTY
```

- Tab5 在开始上传前按 `PLAYING`/`PLAY_ASKED` 拒绝，**没有发出任何 SMP 帧**；槽 1 保持 `EMPTY`。
- 设备本身不会拒绝：上游 `third_party/sloop-fm1/firmware/src/editor.c` 的 `ED_SMP_BEGIN/WRITE/END/ERASE`（`editor.c:805-848`）**不调用** `ed_flash_busy()`（`editor.c:473`，只被 PROJECT save / UP_* / BK_PUT 银行使用）。修复前的运行在 `play_asked=1` 时把 slot 1 写成功（`task-9b-transcript-run1.log`），与本条源码结论一致。本次据此把「走带中拒绝」做成 Tab5 自己的门禁（AGENTS §8 的记录在案差异），并订正 `docs/research/editor-protocol.md` §7 注 4。
- `SEQ APPLY STOP` 后 `SYNC LIVE` 先读到一次 `playing=1`（LIVE 轮询滞后），随后 `playing=0 play_asked=0`（`task-9b-transcript.log`）。

### 2.4 还原（目标是空槽 ⇒ `SMP ERASE`）

```
# [task9b] SMP ERASE 0
SMP ERASE 0
SMP ERASE slot=0 OK
# [task9b] elapsed_ms=333 prompt=1
# [task9b] SMP INFO FM1
SMP INFO FM1
SMP FM1 0 EMPTY
SMP FM1 1 EMPTY
SMP FM1 2 EMPTY
SMP FM1 3 EMPTY
```

四槽回到入口状态（全 `EMPTY`）；槽 1 从未写入。随后 `SYNC MODE local`：

```
# [task9b] SYNC MODE local
SYNC MODE mode=local valid=1 stale=0 queue=0
# [task9b] SYNC STATS
SYNC STATS enqueued=4 coalesced=0 sent=4 acked=4 timed_out=0 retried=0 dropped=0 dropped_on_disconnect=0 note_dropped=0 queue=0/16384 retries=2 results_ok=4 results_fail=0
# [task9b] STORE LIVEHASH
LIVEHASH EF339BB4
# [task9b] ENG MEM
ENG MEM internal_free=68755 internal_min=63860 psram_free=29300800 psram_min=29218876
```

`enqueued=4` 的相对 2 = `SEQ APPLY PLAY` / `STOP` 两条 SET；导入/擦除不入队。`LIVEHASH` 与入口相同（`EF339BB4`）。`internal_free` 69,143 → 68,755（−388 B），`internal_min` 68,596 → 63,860：后者是导入的 FATFS 首读触发 `esp_flash_read` 4 KB 冲击（DI-112 已记录的非泄漏瞬态），**≥ 61,440 门限，余量 2,420 B**。

## 3. 目标槽前后对照

| 对象 | 入口 | 导入后 | 还原后 |
|---|---|---|---|
| FM-1 slot 0 | `EMPTY` | `USED name=TONE.WAV zones=1 kb=1` | `EMPTY` |
| FM-1 slot 1–3 | `EMPTY` | `EMPTY` | `EMPTY` |
| 本地 slot 0 / 1 / 3 | `EMPTY` | `EMPTY` | `EMPTY` |
| 本地 slot 2 | `USED name=TONE.WAV` | `USED name=TONE.WAV` | `USED name=TONE.WAV` |
| `STORE LIVEHASH` | `EF339BB4` | — | `EF339BB4` |

## 4. 失败证据（修复前，保留原样）

`task-9b-transcript-prefix-defect.log`：入口固件（`00b1176`，未含本任务修复）在 COMPANION 下：

```
SMP IMPORT 0 /in/tone.wav
SMP ERR import
SMP JOB state=idle slot=0 kind=files pct=0 msg=""
```

job 从未启动——`CMD_SAMPLE_IMPORT` 被送进 FM-1 执行端（未映射 ⇒ 拒绝），根本没到 `sample_job` 的 COMPANION 分支。

`task-9b-transcript-run1.log`：只修了分派、未加走带门禁的中间固件，在 `play_asked=1` 时把 slot 1 写成功（`SMP FM1 1 USED name=TONE.WAV zones=1 kb=1`），用于界定「设备不查播放态」与修复的必要性。两份日志中的测试数据随后都用 `SMP ERASE` 清回 `EMPTY`。

## 5. 本任务发现并修复的缺陷

1. **COMPANION 下 `CMD_SAMPLE_IMPORT` 走错执行端**（`firmware/components/sloop_state/src/cmd.c`）：`cmd_local_only` 缺这一项，`state_apply` 把它交给 `companion_executor`，未映射 ⇒ 回 false；console 走 `default` 回 `SMP ERR import`。修复 = 列入「两模式本地处理」集合；host 用例 `case_companion_sample_import_local` 先在修复前复现（回调 0 次、执行端 1 次），修复后通过（70/70）。
2. **COMPANION 采样上传缺走带门禁**（`firmware/components/sloop_sample/src/sample_job.c`）：设备 `ED_SMP_*` 不查播放态，走带中擦写会让 FM-1 音频静音 ~50 ms。修复 = 上传前读 `fm1_state` 快照，`PLAYING`/`PLAY_ASKED` ⇒ `msg="playing"`、不发帧；`SMP ERASE` 的 COMPANION 分支同口径。
3. **COMPANION 没有擦 FM-1 槽的路径**（`fm1_state_task_smp_erase` + console `SMP ERASE`）：原命令只走本地状态层，COMPANION 下被执行端拒绝，任务 9b 的还原步骤无法执行。修复 = 新增同步单发 SMP_ERASE（与上传会话互斥），`SMP ERASE <n>` 在 COMPANION 下擦 FM-1、LOCAL 行为不变。

协议文档订正：`docs/research/editor-protocol.md` §7 注 4 与 spec 的 `SMP_*` 行（「播放中 rc 3」对 SMP 不成立，附 `editor.c:473/805-848` 出处）。

## 6. 证据文件

- `task-9b-transcript.log`（**最终固件**的原始串口字节，`# [task9b]` 是工具注记、`elapsed_ms` 为命令耗时）
- `task-9b-transcript-prefix-defect.log`（入口固件的分派缺陷）/ `-run1.log`（分派已修、走带门禁未加的中间固件）/ `-run2-prefinal.log`（最终注释改动前）
- `task-9b-build{1,2,3,4,5}.log`、`task-9b-flash{,2,3,-final}.log`、`task-9b-boot{,2,3,-final}.log`
- `task-9b-{state,fm1-state,usb-fm1,editor-proto,fm1-ctrl,fm1-sync}-test.log`
- `SHA256SUMS`（本目录全部文件；无用户采样捕获文件入库）

## 7. 未覆盖 / 风险

- 真实拔插链路失败路径未在本任务复测（连接保持 `link=ready` 全程）。
- FM-1 侧听感（导入后的采样音准/循环点）未试听；只核对了 `SMP_INFO` 的 name/zones/kb 与上传成功。
- `SMP JOB state=upload` 的中间拍在同步 console 下不可观测，仅记录命令总时长。
