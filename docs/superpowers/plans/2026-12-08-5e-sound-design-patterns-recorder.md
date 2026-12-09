# 阶段 5E（声音设计三页 + MIDI patterns + Recorder）实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
> 子代理驱动、**无 worktree**、每任务 push。
> **复选框回填（2026-12-10）**：Task 0–33 按 `docs/dev/verification-log.md` / `docs/dev/verify/` /
> git log 的证据回填；逐任务证据见登记行。

**Goal:** 把 Sloop Go 的 Samples / Drum synth / FM6 / MIDI patterns / Recorder 五块体验移植到 Tab5：三张声音设计页重做并打通 COMPANION 读写，新增本机 pattern 库与 UAC1 录音/监听，收口「联动下 Tab5 不出声」。

**Architecture:** 新增三个纯函数/服务层组件（`sloop_media` 媒体编解码 + `sloop_fs` 文件系统 + `sloop_rec` UAC 采集）与一个异步导入任务（`sample_job`）；页面只经 AppState 投影/窄读口取值、经 EditCmd 或页面动作函数写；COMPANION 的三族协议（`SMP_*`/`DSYN_*`/`FM6_*`）补在 `editor_proto` 与 `fm1_state`，执行端只登记不阻塞。导航保持两行页签：SEQ 加 PATTERNS 子签、新增第 9 组 `REC`（单页）。

**Tech Stack:** ESP-IDF 5.5.5 / LVGL 自绘 / 既有 `sloop_state`、`sloop_store`、`sloop_core`、`usb_fm1`、`editor_proto`、`fm1_ctrl`、`fm1_state`、`fm1_sync`；新增 `espressif/usb_host_uac`（UAC 1.0 host）与 FATFS/SD（BSP `bsp_sdcard_mount`）。

**Spec:** `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md`（上游事实、裁决、est/有序对、协议表）；ADR-015（音频通路）/ADR-016（媒体资产与 pattern 库）由 Task 0/5 落地。

**分支：** `feat/phase5e`（从 `dev` 拉，`dev` HEAD = `3c487d8`；只合回 `dev`，不合 `main`）。每个 Task 结束即 push。

**用户可能不在设备旁——无人值守纪律（每个设备任务都适用）：**
不物理拔插 USB、不在 FM-1 面板上按键/拧旋钮、不做 section LOAD/STORE；任何写 FM-1 之前先捕获（`fm1-orig-<时间戳>.txt`）并在 `finally` 里逐项还原核对；需要人手的段落打印 `[操作员待办]` 并计入 pending，**不计 PASS**；长设备运行（≥5 min）一律后台 + 日志；设备命令只经 `scripts/`。

## 全局约束

- **页面只认 AppState + EditCmd**：不 include 引擎私有头、不拼 SysEx、不做文件 I/O；协议编解码只在 `editor_proto`/`fm1_state`，存储编解码只在 `sloop_store`/`sloop_patterns`。只读列表可走文档化例外（同 `page_projects` 的 `sloop_store_project_*`）。
- **池预算**：est 上限见 Spec §5.1（SAMPLE 8 192 / DSYN 8 704 / FM6P 10 240 / PATTERNS 4 096 / RECORDER 8 192）；`free ≥ est` 与 `delta ≤ est` 都成立，**est 只降不升**；超限先改对象设计。全有序对按 Spec §5.2（最坏 SYNTH→PRESETS 39 936 对值，余 7 464B）。
- **`AGENTS.md` ≤ 32 768B**（现 32 757B）：Task 0 **先腾字节**（删 §5.1 四行重复），之后才允许改索引；每次编辑后 `wc -c AGENTS.md` 复核。
- **提交格式 AGENTS §7.2**：`<type>(<模块路径>): <中文祈使摘要>`，type ∈ feat/fix/refactor/chore/docs/test；body 只含 `[Motivation]/[Change_Set]/[Impact_AST]/[Infra_State]`（`fix` 另加 `[Root_Cause]/[Blast_Radius]`）。代码与文档分提、按逻辑单元拆。
- **音频线程纪律**（ADR-007）：音频任务栈恒在内部 L2MEM；UAC/写盘/分析任务栈用 `xTaskCreateWithCaps(..., MALLOC_CAP_SPIRAM)`；音频任务里不跑 FFT/写盘；内部堆门线 `internal_min ≥ 61 440`。
- **走带中拒绝重写**：采样上传（已有 `SMP ERR playing`）、pattern 保存/改名/删除、WAV 起录（新检查）都回 `STOP BEFORE …`，不静默。
- **每任务一轮**：构建两遍 0 警告 + 该任务点名的 host 门禁；设备任务另加硬复位后复跑（破坏性场景自带归一、可重复）。**每个 Task 必须能在一次会话内完成**——超出就把版本/文件/验证拆到下一个 Task，而不是把多个子系统塞进一个 Task。
- **不删旧页**：三张页在重做通过门禁前保持可达（就地重排，不新增占位页）；PATTERNS/RECORDER 新页注册即带可用内容。

## Review Focus

1. **UAC1 双时钟 / 丢样 / 内部堆**：48 kHz 设备 + 44.1 kHz I2S 靠分数步长 SRC 与 1.5 s 环吸收漂移；UAC 驱动后台任务栈默认落内部 RAM。期望：监听 10 min `under/over` 不增、`xrun` 增量 0、`internal_min ≥ 61 440`。（Task 5/28/29）
2. **录音写盘卡顿与 xrun**：写 SD 与音频 DMA 并行；期望 60 s take 期间 `ENG PERF` xrun 增量 0、文件头/长度正确、停止后立即可播。（Task 30）
3. **池预算**：三页重做后 SYNTH Σest 27 136，SYNTH→PRESETS 账面 55 656（余 7 464）；期望设备 72 对全矩阵 ≥4 096、组往返 ≤128B。（Task 6/12/16/21/26/33）
4. **ADPCM/Chop 与 Python oracle 逐字节一致**：IMA 编码、`round-half-even`、峰值 30 000、480B 头 CRC——期望 `sampleio.user_slot` 与 C 侧输出同字节（否则设备上听到的与脚本上传的不同）。（Task 3/7）
5. **Pattern 掉电与坏文件**：FATFS 半写/断电后 `smf_parse` 失败必须只跳过该文件并显示 `n BAD FILES`，不得让页面崩溃、不得改动工作工程。（Task 22/24）
6. **重做页与既有场景/证据兼容**：`synth.sh` 790 断言、TAP 坐标、像素锚点、`soak.py`/`nav.sh` 页表在 est/几何变化后必须同步；旧断言不放宽。（Task 11/15/20/25/32）

---

## 5E-1 地基 + UAC1 首验（7 个任务，含门禁）

### Task 0：AGENTS 腾字节 + 5E 落位文档

**Files:**
- Modify: `AGENTS.md`（§5.1 删 4 行重复：`scripts/inject/{song,sequence,synth,sys}.sh` 单独行；`scripts/` 目录注释里的「十四条」暂不动）
- Modify: `docs/design/002-port-roadmap.md`（§7 的 5E 行状态：⬜ → 🔶 开工，登记分支与 spec 路径）
- Create: `docs/design/015-uac-audio-path.md`（ADR-015 骨架：背景/选项/决策占位，决策数值由 Task 5 填）
- Create: `docs/design/016-media-assets-and-patterns.md`（ADR-016：FATFS/SD 职责、pattern 库对象、SMF 交换、seed 语义、坏文件策略）
- Modify: `docs/deferred-issues.md`（DI-34/37/59 加「5E 计划内，见 spec」注记，暂不删）

**Interfaces:** Consumes: 无。Produces: `AGENTS.md` 释放约 600B；ADR-015/016 文件存在且被 spec §11 引用。

- [x] **Step 1:** 删 `AGENTS.md` §5.1 的 `scripts/inject/{song,sequence,synth,sys}.sh` 四行（内容已在 `docs/dev/reference/scripts.md`），`wc -c AGENTS.md` 记录前后字节。
- [x] **Step 2:** 写 ADR-015/016 骨架（只写背景/选项/待填决策表，不写数值）。
- [x] **Step 3:** 更新 roadmap 5E 行与 DI 注记。
- [x] **Step 4:** Verify: `wc -c AGENTS.md` ≤ 32 300；`grep -c "inject/song.sh" AGENTS.md` = 0。
- [x] **Step 5:** Commit: `docs(docs): 5E 开工落位与 ADR 骨架`。

### Task 1：`EDP_ARGS_MAX` 扩容（关 DI-59）

**Files:**
- Modify: `firmware/components/editor_proto/include/editor_proto.h:20`（384 → 600）
- Modify: `firmware/components/editor_proto/src/editor_proto.c`（解析上限跟随宏）
- Modify: `firmware/components/usb_fm1/src/fm1_session.c`（三处栈上 `edp_frame_t reply`：复核栈高水位）
- Modify: `scripts/editor-proto-test.sh`（+ 416 / 549 / 600 / 601 用例；`midi_stream` 1 024B 帧上限复核）
- Modify: `docs/deferred-issues.md`（删除 DI-59）

**Interfaces:** Consumes: `edp_frame_t` / `edp_frame_parse`。Produces: `EDP_ARGS_MAX == 600`；`editor_proto` 能解析 549B SMP header 帧与 416B DSYN 回复。

- [x] **Step 1:** 改宏与注释（写明 549 = 480+69 的 pack7 上界、600 = 上游 `ed_out[600]`）。
- [x] **Step 2:** `scripts/editor-proto-test.sh` 加边界用例（416/549/600 接受、601 拒绝、`len=390` 旧边界仍过）。
- [x] **Step 3:** 量 console/`main` 任务栈余量（`KEY STATS`/启动日志或临时 `uxTaskGetStackHighWaterMark` 打印），必要时把回复槽改为 PSRAM 堆。
- [x] **Step 4:** Verify: `scripts/editor-proto-test.sh` rc 0；`scripts/build.sh` 两遍 0 警告；烧录后 `FM1 STATUS` 正常、`FM1 INFO` 正常。
- [x] **Step 5:** Commit: `feat(components/editor_proto): 参数上限扩到 600 并关闭 DI-59`。

### Task 2：`sloop_fs`（FATFS storage + SD + LFN + `FS` 诊断）

**Files:**
- Create: `firmware/components/sloop_fs/{CMakeLists.txt,include/sloop_fs.h,src/sloop_fs.c}`
- Modify: `firmware/sdkconfig.defaults`（FATFS 长文件名：`CONFIG_FATFS_LFN_HEAP=y` + `CONFIG_FATFS_MAX_LFN=128`）
- Modify: `firmware/main/CMakeLists.txt`（依赖）、`firmware/main/main.c`（`sloop_fs_init()` 在存储就绪后调用，失败只 WARN）、`firmware/main/console.c`（`FS` 命令）
- Modify: `firmware/partitions.csv` 注释（`storage` 由「不承载」改为「pattern 库与测试文件」）
- Modify: `docs/dev/reference/console-and-injection.md`（`FS` 行）、`docs/dev/reference/scripts.md`（fixture 上传用法）

**Interfaces:** Produces:
`esp_err_t sloop_fs_init(void)`；`bool sloop_fs_ready(sloop_fs_vol_t)`；`esp_err_t sloop_fs_stat(sloop_fs_vol_t, sloop_fs_stat_t*)`；`sloop_fs_list/read_all/write_file/remove`（签名见 spec §3.2）。console：`FS STAT` → `FS storage ready=1 total=… free=… mount=/storage` / `FS sd ready=0`；`FS LS [sd|storage] <dir>`；`FS PUT <vol> <path> BEGIN <len>|DATA <hex>|END`；`FS RM <vol> <path>`。

- [x] **Step 1:** `firmware/sdkconfig.defaults` 加 `CONFIG_FATFS_LFN_HEAP=y` 与 `CONFIG_FATFS_MAX_LFN=128`，注释写明理由（pattern 名 ≤40 字符、录音名带 `_yyyymmdd-hhmmss`，8.3 放不下；选 HEAP 因为 `main` 栈 4 096B、hwm 仅 612B）。已有构建树先 `rm firmware/sdkconfig` 再构建（DI-2）。
- [x] **Step 2:** 挂 `storage`（`esp_vfs_fat_spiflash_mount_rw_wl`，`format_if_mount_failed=true`）；挂 SD（`bsp_sdcard_mount()`，失败不阻断）。
- [x] **Step 3:** 实现 list/read_all/write_file/remove（路径长度上限 96，`..` 拒绝，文件 ≤4 MB）。
- [x] **Step 4:** console `FS` 四子命令 + `STORE STATS` 增 `fs=` 一行；错误令牌 `FS ERR <mount|sd|path|io|size>`。
- [x] **Step 5:** Verify: `rm firmware/sdkconfig` 后构建两遍 0 警告（第二遍不得再出 kconfig 提示）；设备 `FS STAT` 报 `storage ready=1 total=7897088 free=…`；**LFN 用例**：`FS PUT storage /in/<40 字符>.mid …` → `FS LS storage /in` 同名列出 → `FS RM` 后消失（8.3 下这一步必然失败）；`FS PUT storage /in/probe.bin BEGIN <len>` + `DATA <hex>` + `END` 后 `FS LS storage /in` 见文件、`FS RM` 后消失；无 SD 时 `FS sd ready=0` 且不崩；**堆账**：`ENG MEM` 记 `FS STAT` 前后的 `internal_free` 差值，`internal_min ≥ 61 440`。
- [x] **Step 6:** Commit: `feat(components/sloop_fs): 挂载 storage 与 SD 并启用 LFN`。

### Task 3：`sloop_media` 第一片（WAV / ADPCM / resample）+ host oracle

**Files:**
- Create: `firmware/components/sloop_media/{CMakeLists.txt,include/sloop_media.h,src/{wav.c,adpcm.c,resample.c}}`
- Create: `firmware/components/sloop_media/test/media_test.c`
- Create: `scripts/media-test.sh`；`scripts/gen_media_fixtures.py`（用 `third_party/sloop-fm1/tools/sampleio.py` 生成期望字节）
- Modify: `docs/dev/reference/scripts.md`、`AGENTS.md` §5.5（host 门禁表加 `media-test.sh`）

**Interfaces:** Produces: `media_wav_parse/decode_mono`、`media_resample_to`、`media_normalize`、`media_ima_encode`（签名见 spec §3.2）。**不改** `sloop_store`。

- [x] **Step 1:** 写失败用例（`media_test.c`）：8/16/24/32/float WAV、双声道混音、`resample` 22050、`normalize` 峰值 30000、`ima_encode` 对 3 个 fixture 的期望字节。
- [x] **Step 2:** 跑 `scripts/media-test.sh` 确认失败（符号未定义）。
- [x] **Step 3:** 实现三 TU；`ima_encode` 的 predictor/index 初值、低位先写、`pyRound`（half-to-even）照 `sampleio.py`。
- [x] **Step 4:** Verify: `scripts/media-test.sh` rc 0（含逐字节比较 `cmp`）；`scripts/host-test.sh` rc 0。
- [x] **Step 5:** Commit: `feat(components/sloop_media): WAV/ADPCM/重采样与 host oracle`。

### Task 4：共享文本输入模态（关 DI-37 的 UI 部分）

**Files:**
- Create: `firmware/components/sloop_ui/src/text_input.{h,c}`
- Modify: `firmware/components/sloop_ui/src/input.c`（模态优先吞键：`A–Z/0–9/space/del/backspace/enter/esc`；`tab` 透传并关闭）
- Modify: `firmware/components/sloop_ui/include/sloop_ui.h`（`sloop_ui_text_*` 公共入口：`open/active/poll/stat`）
- Modify: `firmware/main/console.c`（`TEXT OPEN|TYPE|OK|CANCEL|STAT`）
- Modify: `firmware/components/sloop_ui/test/knob_test.c`（字符集/退格/上限的纯函数用例）、`scripts/knob-test.sh`
- Modify: `docs/dev/reference/console-and-injection.md`（`TEXT` 行）

**Interfaces:** Produces: `bool sloop_ui_text_open(const char *title, const char *initial, uint8_t max_len, uint8_t charset)`、`bool sloop_ui_text_active(void)`、`bool sloop_ui_text_poll(char *out, size_t cap)`（true = 刚确认，页面在 update 接走）；console `TEXT STAT` → `TEXT active=<0|1> len=<n> text="…"`。

- [x] **Step 1:** 纯函数模型（插入/退格/过滤/上限）与 host 用例先行。
- [x] **Step 2:** 模态对象（标题 + 输入框 + `OK`/`CANCEL`）+ 命中矩形 + 与 `TAP`/`KEY` 同一路径。
- [x] **Step 3:** 输入任务优先路由；其它页键盘行为不变（回归 `knob-test` 的键表唯一性）。
- [x] **Step 4:** Verify: `scripts/knob-test.sh` rc 0；设备 `TEXT OPEN "NAME" "AB" 8` → `TEXT TYPE "CDE"` → `TEXT STAT text="ABCDE"`；`esc` 取消；`tab` 切页并关闭。
- [x] **Step 5:** Commit: `feat(components/sloop_ui): 共享文本输入模态与 TEXT 诊断`。

### Task 5：UAC1 首验（组件引入 + 只读命令 + ADR-015 数值）

**Files:**
- Modify: `firmware/main/idf_component.yml`（`espressif/usb_host_uac`，pin 具体版本）、`firmware/dependencies.lock`
- Create: `firmware/main/uac_probe.{h,c}`（首验用：install/open/alt params/start/read N ms/stop；不接页面）
- Modify: `firmware/main/{main.c,CMakeLists.txt,console.c}`（`FM1 UAC INFO|READ <sec>` 只读）
- Modify: `docs/design/015-uac-audio-path.md`（实测数值：alt 参数、率、界面、内部堆差、xrun）
- Modify: `docs/dev/reference/console-and-injection.md`（`FM1 UAC` 行）

**Interfaces:** Produces: `esp_err_t app_uac_probe_init(void)`、`void app_uac_probe_info(...)`、`bool app_uac_probe_read(uint32_t ms, ...)`；console `FM1 UAC INFO` → `FM1 UAC iface=2 alt=1 rate=44100 ch=2 bits=16 [...]`；`FM1 UAC READ 1000` → `FM1 UAC read frames=<n> bytes=<n> peak=<n> under=<n> over=<n>`。

- [x] **Step 1:** `idf.py add-dependency` 或手写 `idf_component.yml` + `dependencies.lock`（组件 `usb`/`cmake_utilities` 版本不冲突）。
- [x] **Step 2:** 在 `usb_fm1` 已 install 的 host 上 install UAC 驱动（不要二次 `usb_host_install`）；枚举到 `1209:0001` 时打开接口 2（按 `RX_CONNECTED` 事件给的 `iface_num` 匹配）。
- [x] **Step 3:** 打印 alt 参数（率列表/连续区间、声道、位深）→ 选率 → start → 读 1 s → 统计 → stop（**不持久**、不影响 MIDI）。
- [x] **Step 4:** 量 `ENG MEM` 前后 `internal_free/internal_min`、`ENG PERF` xrun、`FM1 STATUS`；写入 ADR-015。若无 FM-1 在场：打印 `[操作员待办]` 并把数值留空（不编造）。
- [x] **Step 5:** Verify: 构建两遍 0 警告；FM-1 已接时 `FM1 UAC INFO` 与 `FM1 UAC READ 1000` 有读数；`internal_min ≥ 61 440`；MIDI 仍 `link=ready`、`FM1 PING` 正常。
- [x] **Step 6:** Commit: `feat(firmware/main): UAC1 host 首验与实测登记`。

### Task 6：5E-1 子阶段门禁（不新增功能）

**Interfaces:** Consumes: 5E-1 全部产出；Produces: `docs/dev/verify/5-pe-…/` 证据与 `verification-log.md` 登记行。

**Files:** `docs/dev/verify/5-pe-2026-12-XX/readme.md`（新建证据目录）、`docs/dev/verification-log.md`、`docs/dev/reference/verification-gates.md`（新增 media-test / FS / UAC 行）

- [x] **Step 1:** 后台跑：`scripts/build.sh --clean && scripts/build.sh`（0 警告）、`scripts/flash.sh`（`Hash of data verified`）。
- [x] **Step 2:** 跑全部 host：`host-test.sh`、`media-test.sh`、`editor-proto-test.sh`、`state-test.sh`、`knob-test.sh`、`seq-test.sh`、`synth-test.sh`、`fm1-ctrl/state/sync-test.sh`、`usb-fm1-test.sh`（均 rc 0）。
- [x] **Step 3:** 设备：`device-selftest.py` 182/182、`selftest-heap.py` PASS、`bash scripts/inject/nav.sh` rc 0（页表未变，回归即可）。
- [x] **Step 4:** Verify: 上述命令逐条 rc 0；`docs/dev/verify/5-pe-…/` 有读数与 SHA256；`verification-log.md` 有 5E-1 行。
- [x] **Step 5:** Commit: `test(docs/dev): 5E-1 门禁证据与登记`。

---

## 5E-2 Samples 页（6 个任务，含门禁）

### Task 7：`sloop_media` 第二片（Chop + 采样槽组装）

**Files:**
- Create: `firmware/components/sloop_media/src/{chop.c,slot.c}`、`include/sloop_chop.h`
- Modify: `firmware/components/sloop_media/test/media_test.c`（novelty/hits/snap/grid/equal/list/pick/fit/zones + slot 头/CRC）
- Modify: `scripts/gen_media_fixtures.py`（用 `sampleio.user_slot` 生成 2 槽期望：单 zone 正弦、三 zone 键域）
- Modify: `AGENTS.md` §5.5（media-test 覆盖段描述，±1 行）

**Interfaces:** Produces: `media_chop_*` 与 `media_slot_build(const char name[8], const media_zone_t*, size_t, uint8_t hdr[480], uint8_t*, size_t, size_t*)`；常量 `MEDIA_CHOP_HOP=128 / PRE=32 / FADE_IN=22 / FADE_OUT=132 / MAX=16`。

- [x] **Step 1:** 失败用例：`chopNovelty` 对合成鼓点的帧数/峰值位置、`chopHits` 在 sens 1/5/10 的条数、`chopSnap` ±50 ms、`chopFit` 二分结果。
- [x] **Step 2:** 实现（逐行照 `Smp.kt:331-430`）；slot 组装逐字节对 `sampleio.user_slot`。
- [x] **Step 3:** Verify: `scripts/media-test.sh` rc 0；`cmp` fixture 逐字节相同。
- [x] **Step 4:** Commit: `feat(components/sloop_media): Chop 与采样槽组装`。

### Task 8：采样源模型 + 导入 job（LOCAL）+ `CMD_SAMPLE_IMPORT`

**Files:**
- Create: `firmware/components/sloop_sample/{CMakeLists.txt,include/sloop_sample.h,src/{sample_source.c,sample_job.c}}`（spec §8 第 21 行：放组件而非 `firmware/main`，要 host 可测）
- Modify: `firmware/components/sloop_state/include/sloop_state.h`（`CMD_SAMPLE_IMPORT`：`a=slot`、`b=slot_kind`（0 FILES / 1 CHOP），投影 `sample_job`）、`src/{cmd.c,state.c}`（`state_set_media_provider`）
- Modify: `firmware/main/{CMakeLists.txt,main.c}`（执行端：`CMD_SAMPLE_IMPORT` → `sample_job_build_slot`）、`console.c`（`SMP SRC ADD|LIST|DEL|CLEAR|CHOP`、`SMP BUILD <slot> <files|chop>`、`SMP JOB`；`SMP IMPORT` 保留为 `SRC CLEAR + ADD + BUILD files` 的糖）
- Modify: `firmware/components/sloop_ui/src/view.{h,c}`（`sloop_ui_sample_src_*` 行只读口 + `sloop_ui_sample_job(...)`）
- Modify: `docs/dev/reference/firmware-map.md`（新组件一行）、`docs/dev/reference/console-and-injection.md`（`SMP SRC|BUILD|JOB`）
- Modify: `scripts/state-test.sh`（命令校验/越界/走带拒绝）

**Interfaces:** Produces: `sample_src_add_path/add_pcm/set/remove/clear/count/info/chop_set/build`、`sample_job_build_slot(uint8_t slot, uint8_t slot_kind)`、`sample_job_status(sloop_sample_job_stat_t*)`（签名见 spec §3.2）；`app_state_t.sample_job`（`state/slot/kind/pct/msg`）。console `SMP SRC LIST` → `SMP SRC <i> name="…" root=<n> lo=<n> hi=<n> loop=<n> frames=<n>`；`SMP JOB` → `SMP JOB state=<idle|build|write|upload|ok|err> slot=<n> kind=<files|chop> pct=<0..100> msg="…"`。

- [x] **Step 1:** source 模型：PSRAM 缓冲 + 上限（≤16 源、总 162 816 帧 @22 050 Hz）；`sample_src_add_path` = `sloop_fs_read_all` → `media_wav_decode_mono` → `media_resample_to(22 050)` → `media_normalize(30 000)` → 追加一行；`add_pcm` 同路径但跳过解码/重采样（Record 桥用）。
- [x] **Step 2:** `sample_src_chop_set`（单源 + 标记）+ `sample_src_build`：FILES = 每源一 zone、按根音排序取中点算 `lo/hi`；CHOP = `media_chop_list/pick` 每标记一 zone；再 `media_slot_build` 出 480B 头 + data（CRC32）。
- [x] **Step 3:** job 状态机（同一时刻一个）：**LOCAL 顺序必须是 `sloop_store_sample_begin` → `sloop_store_sample_hdr_append(hdr, 480)` → `sloop_store_sample_write(off, data, 256 倍数)` → `sloop_store_sample_end`**（`sound_tab5.c:583-620`；头可分块）。走带中拒绝（回 `SMP ERR playing`），失败不回滚半槽（BEGIN 已擦头 ⇒ 槽保持空）。
- [x] **Step 4:** 投影与 console（`SMP SRC|BUILD|JOB`）、`CMD_SAMPLE_IMPORT` 校验、`sloop_ui` 只读口。
- [x] **Step 5:** Verify: 设备 `FS PUT storage /in/{a,b,c}.wav …` → `SMP SRC ADD /in/a.wav` ×3 → `SMP SRC LIST` 3 行 → `SMP BUILD 0 files` 至 `SMP JOB state=ok` → `SMP INFO` 的 `name/zones=3/kb` 与 fixture 期望一致；**键域按根音中点**（`SMP SRC LIST` 与 `SMP INFO` 对照）；`SMP SRC DEL 1` + 重发 ⇒ `zones=2`；`SMP SRC CLEAR` + `SMP SRC ADD` + `SMP SRC CHOP 0 1 2 …`（8 标记）+ `SMP BUILD 1 chop` ⇒ `SMP INFO zones=8`；**头 CRC 与 `sample_job` 的期望逐字节相同**（host fixture `cmp`）；`PARAM 63` 指向 USR1 后按键出声（`ENG SNAP voices≥1`）；走带中 `SMP BUILD` 回 `SMP ERR playing`。
- [x] **Step 6:** Commit: `feat(components/sloop_sample): 采样源模型与导入 job`。

### Task 9：COMPANION 采样上传（`SMP_*` 11–15）

**Files:**
- Modify: `firmware/components/editor_proto/{include/editor_proto.h,src}`（`EDP_CMD_SMP_BEGIN/WRITE/END/ERASE/INFO` 常量、pack7 编码、回复解析）
- Create: `firmware/components/fm1_state/src/fm1_smp.{h,c}`（上传会话：begin → 256B 串行 write → end；忙碌位/rc/重试）
- Modify: `firmware/components/fm1_state/src/fm1_state_task.c`（会话步骤 + RELOAD/断链清理）
- Modify: `firmware/main/main.c`（COMPANION 下 `CMD_SAMPLE_IMPORT` 复用 `sample_src_build` 的 hdr/data → 上传会话；**不走 `sloop_store_sample_*`**）
- Modify: `firmware/components/sloop_ui/src/view.c`（`sample_job` 在 COMPANION 下读设备槽信息：`SMP INFO` 投影）
- Modify: `scripts/editor-proto-test.sh`、`scripts/fm1-state-test.sh`
- Modify: `docs/research/editor-protocol.md`（§6 就地订正槽号 0..3，注明来源 `eng_sample.c:43`）

**Interfaces:** Produces: `edp_smp_begin/write/end/erase/info_*`（构造与解析）；`bool fm1_state_task_smp_upload(uint8_t slot, const uint8_t hdr[480], const uint8_t *data, size_t len)`、`bool fm1_state_task_smp_busy(void)`、`bool fm1_state_task_smp_info(uint8_t slot, sloop_store_sample_info_t*)`。

- [x] **Step 1:** 帧用例：`SMP_END` 的 549B 参数帧、`SMP_WRITE` 256B pack7、非法 offset/长度。
- [x] **Step 2:** 会话状态机：一次一个 outstanding；`SMP_ERASE` 的 ~1 s 超时；失败 best-effort 停止并报 rc。
- [x] **Step 3:** COMPANION 分支只调 `sample_src_build`/`media_slot_build` 取 hdr/data：**绝不调用 `sloop_store_sample_begin/hdr_append/write/end`**，上传失败也不得改动本地 USR 槽（spec §3.3 / §8 第 5 行）。
- [x] **Step 4:** 协议文档订正：`docs/research/editor-protocol.md` §6 写明「固件 4 槽、`slot 0..3`；上游 `EDITOR_PROTOCOL.md:65` 的 0..2 是 USR4 之前的陈旧值」，Task 8 的源路径按 0..3。
- [x] **Step 5:** Verify: 先记本地 `SMP INFO`（USR1..4 全 `EMPTY` 或逐槽 name/zones/kb）与 `STORE LIVEHASH`；FM-1 已接时 `SYNC MODE companion` → `SMP SRC ADD /in/tone.wav` → `SMP BUILD 1 files` → `SMP JOB state=ok` → `SMP INFO fm1`（新增的只读设备槽信息）与本地编码逐字节同源；**导入后本地 `SMP INFO` 逐字段不变（空槽仍 `EMPTY`）、`STORE LIVEHASH` 不变**；`SYNC STATS` 无积压；播放中导入回 `STOP FIRST`；故意断链后再导入一次，本地 USR 槽仍不变。
- [x] **Step 6:** Commit: `feat(components/fm1_state): 采样槽的 SMP 上传会话`。

### Task 10：`page_sample` 重做（独立页）

**Files:**
- Create: `firmware/components/sloop_ui/src/page_sample.{h,c}`（重写为独立页；从 `page_layout.c` 摘出 `APP_PAGE_SAMPLE`，`PARAM_PAGE_COUNT` 2→1）
- Modify: `firmware/components/sloop_ui/src/{ui.c（注册/est）,page_params.c（移除 SAMPLE 分支）,sloop_ui.h（复用 `SLOOP_TAP_SAMPLE_SLOT/ACTION` 的槽选择/擦除语义，新增 `SLOOP_TAP_SAMPLE_UI = 56` 覆盖其余控件）,view.c（`sloop_ui_sample_*` 读口）}`
- Modify: `firmware/main/console.c`（`UI SAMPLE ...`、`TAP` 回显、`UI MEM` 镜像）
- Modify: `firmware/components/sloop_ui/test/{knob_test.c,sound_layout_test.c}`（`PARAM_PAGE_COUNT`、SAMPLE est、TAP 矩形）
- Modify: `scripts/knob-test.sh`、`scripts/sound-test.sh`

**Interfaces:** Consumes: `sloop_ui_sample_job()`、`sloop_ui_sample_info(slot)`、`CMD_SAMPLE_IMPORT`、`CMD_SAMPLE_ERASE`、`sloop_ui_text_*`。Produces: TAP 回显 `-> SAMPLE slot=<k> select`、`-> SAMPLE action=<open|record|send|playon|chop|files|erase> …`、`-> SAMPLE chop op=<add|move|del|snap|grid|equal|fit> …`、`-> SAMPLE name value="…"`。

- [x] **Step 1:** 版式：页眉（槽下拉/名字/Send/Play on 1–3）+ 引擎 6 槽卡 + Files/Chop 切换 + 波形画布（PSRAM 位图，仅在标记/载入变化时重绘）+ chop 面板（keep/len/pos/Full）+ 工具行 + 用量/Fit + 16 个 chop 键垫。
- [x] **Step 2:** Files 面板 = `sample_source` 的行（`sloop_fs_list` 只列 `/sdcard/WAV/` 与 `/storage/in/` 的 `.wav`，read-only 例外）：每行 = 一个 zone（播放 / 文件名 / 根音 / loop 模式 / 键域 `lo–hi` / 时长 / 删除）+ `Clear list`；`Open` 只调 `sample_src_add_path`（**不写槽**）；`Send` 才发 `CMD_SAMPLE_IMPORT` → `sample_job_build_slot(slot, FILES)`。Chop 面板 = 单源 + 三路标记（hits/grid/equal）+ snap + 拖标记（`UI DRAG` 路径）；`Send` 走 kind=CHOP。
- [x] **Step 3:** 进度/错误状态行与 `Sample` 引擎 6 槽的锁定规则（鼓轨/走带）保持既有语义。
- [x] **Step 4:** Verify: 构建两遍 0 警告；`knob-test`、`sound-test` rc 0；设备 `UI MEM page id=8 title=SAMPLE est=8192 delta ≤ est`；`TAP` 全控件回显；**Files：3 个 WAV → 3 行 → `Send` ⇒ `SMP INFO zones=3`、键域按根音中点；删 1 行重发 ⇒ `zones=2`；Chop：8 个标记 → `Send` ⇒ `zones=8`**；截屏 `sample default|chop|files`。
- [x] **Step 5:** Commit: `feat(components/sloop_ui): Samples 页重做为槽卡+波形+Chop`。

### Task 11：`synth.sh` ① 重写 + 文档/镜像

**Interfaces:** Consumes: `page_sample` 的 TAP 回显与 `UI MEM` 读数；Produces: `run_synth` ①/④ 段与矩阵 `sample` 条目。

**Files:** `scripts/inject/inject.py`（`run_synth` ①/④ 段）、`scripts/inject/synth.sh` 头注释、`scripts/screenshot_matrix.py`（`sample` 条目锚点）、`docs/dev/reference/{console-and-injection,scripts}.md`、`docs/deferred-issues.md`（删 DI-34）

- [x] **Step 1:** ① 段改为「文件导入（3 个 WAV → 3 zone、删 1 行重发 → 2 zone）→ 槽 → 出声 → Chop 三路（8 标记 → 8 zone）→ 擦除 → 走带拒绝」；④ 段按新坐标/锚点。
- [x] **Step 2:** 矩阵 `sample default/chop/files` 三个状态；`--selftest` 更新。
- [x] **Step 3:** Verify: `bash scripts/inject/synth.sh PORT` rc 0（LOCAL；COMPANION 段在 Task 9 已具备时同跑）；`python3 scripts/screenshot_matrix.py --selftest` rc 0；`--pages sample` rc 0。
- [x] **Step 4:** Commit: `test(scripts): synth 场景的采样段重写`、`docs(deferred-issues): 关闭 DI-34`。

### Task 12：5E-2 子阶段门禁

**Interfaces:** Consumes: 5E-2 全部产出；Produces: 5E-2 证据包与登记行。

- [x] **Step 1:** 后台：构建×2、烧录、`synth.sh`（LOCAL + COMPANION）、`nav.sh`、`sound.sh`。
- [x] **Step 2:** 设备：`UI MEM` 逐页 delta ≤ est、SAMPLE 8 192、SYNTH Σest **22 528**、13 页 Σest **82 944**、SYNTH→PRESETS 过渡 `池剩余 ≥ 4 096`、组往返 ≤128B。
- [x] **Step 3:** Verify: 以上 rc 0；证据入 `docs/dev/verify/5-pe2-…/`；`verification-log.md` 登记；PNG 标「未目检」。
- [x] **Step 4:** Commit: `test(docs/dev): 5E-2 门禁证据`。

---

## 5E-3 Drum synth 页（4 个任务，含门禁）

### Task 13：COMPANION DSYN 读写（73/74）

**Files:** `firmware/components/editor_proto/{include,src}`（`DSYN_GET/PUT` 编解码）、`firmware/components/fm1_state/src/fm1_dsyn.{h,c}`（kit 缓存 + lane 脏集 + 80 ms 防抖 + flush/重试）、`fm1_state_task.c`、`firmware/main/main.c`（`CMD_DSYN_*` 在 COMPANION 接管）、`firmware/components/sloop_ui/src/view.c`（`sloop_ui_dsyn_*` 在 COMPANION 读设备副本）、`scripts/{editor-proto-test.sh,fm1-state-test.sh}`

**Interfaces:** Produces: `bool fm1_state_task_dsyn_copy(uint8_t kit, sloop_dsyn_kit_t *out)`、`bool fm1_state_task_dsyn_set(uint8_t kit, uint8_t lane, const uint8_t sound[22])`（排队/合并）、`bool fm1_state_task_dsyn_head(uint8_t kit, const char name[8], uint8_t crush, uint8_t src)`、`bool fm1_state_task_dsyn_store(void)`、`bool fm1_state_task_dsyn_busy(void)`、`uint8_t fm1_state_task_dsyn_rc(void)`。

- [x] **Step 1:** 帧用例：`DSYN_GET` 416 参数回复、`DSYN_PUT` part 0..17、rc 1/2 错误。
- [x] **Step 2:** 防抖与合并（同 lane 多次改动只发最后一份；松手立刻 flush）、忙碌拒绝、失败 rc 保留。
- [x] **Step 3:** Verify: FM-1 已接，`DSYN GET 0 0`（本地）与 `SYNC DSYN`（新只读口）在载入后逐字节一致；`DSYN SET` 后 `SYNC DSYN` 与 `FM1` 侧 `DSYN_GET` 一致；`SYNC STATS results_fail=0`。
- [x] **Step 4:** Commit: `feat(components/fm1_state): DSYN kit 的联动读写`。

### Task 14：`page_dsyn` 重做

**Files:** `firmware/components/sloop_ui/src/page_dsyn.{h,c}`（重写；自绘卡片）、`ui.c`（est 8 704）、`sloop_ui.h`（TAP 种类/动作）、`console.c`（`UI DSYN` 选择器保留、TAP 回显）、`test/knob_test.c`、`docs/dev/reference/console-and-injection.md`

**Interfaces:** Consumes: `sloop_core_dsyn_*`、`CMD_DSYN_*`、`sloop_ui_text_*`、`fm1_state_task_dsyn_*`（经执行端，不直接调）。Produces: TAP `-> DSYN kit=<k> lane=<n> card=<0..3> knob=<0..n> value=<写后回读> …`、`-> DSYN STORE|USE|RESET|COPY …`。

- [x] **Step 1:** 版式：kit 行（SYN1–4 + 名字 + Store 横幅）+ 动作行（Store/Use on drum track/Reset/From+Copy/名字）+ 四张卡（TONE 11 / NOISE 7 / FILTER 5 / OUTPUT 2 + CRUSH、S&H）+ 16 lane 垫条。
- [x] **Step 2:** 卡内旋钮命中/拖动/键盘焦点（沿用 SOUND 的扁平序与 ±1）；横幅 `Not stored yet …` ↔ `Stored`；视频/磁盘语义不变。
- [x] **Step 3:** Verify: `UI MEM page id=12 title=DSYN est=8704 delta ≤ est`；LOCAL 22B 往返 + Store + 硬复位保持；`synth.sh` ② 段通过（Task 15 前先跑 LOCAL 部分）。
- [x] **Step 4:** Commit: `feat(components/sloop_ui): Drum synth 页重做为 kit 卡与 16 lane`。

### Task 15：`synth.sh` ② 段 + 文档

**Interfaces:** Consumes: `page_dsyn` 的 TAP 回显；Produces: `run_synth` ② 段与 `dsyn` 矩阵条目。

**Files:** `scripts/inject/inject.py`（`run_synth` ②/④）、`scripts/screenshot_matrix.py`（`dsyn` 锚点）、`docs/dev/reference/*`、`docs/deferred-issues.md`（DI-36/38 改为已关闭，理由写 ADR-011 修订）

- [x] **Step 1:** ② 段覆盖：kit/lane 选择、四卡逐旋钮（抽样）、CRUSH/S&H、Reset/Copy/Use、Store 横幅、两模式、硬复位与 SELFTEST 后一致。
- [x] **Step 2:** Verify: `bash scripts/inject/synth.sh PORT` rc 0（LOCAL + COMPANION）；`--pages dsyn` 矩阵 rc 0。
- [x] **Step 3:** Commit: `test(scripts): synth 场景的 DSYN 段重写`、`docs(deferred-issues): 以可见性收口 DI-36/38`。

### Task 16：5E-3 子阶段门禁

**Interfaces:** Consumes: 5E-3 全部产出；Produces: 5E-3 证据包与登记行。

- [x] 构建×2 + 烧录 + `synth.sh`/`nav.sh`/`sound.sh`/`seq.sh` + `UI MEM` 预算 + 证据晋升 + 登记。
- [x] Verify: 各 rc 0；DSYN 8 704、SYNTH Σest **24 064**、13 页 Σest **84 480** 与有序对过门禁；Commit: `test(docs/dev): 5E-3 门禁证据`。

---

## 5E-4 FM6 页（5 个任务，含门禁）

### Task 17：算法布局纯数据（32 算法）+ host 断言

**Files:**
- Create: `firmware/components/sloop_ui/src/fm6_alg_layout.{h,c}`（纯数据，无 LVGL）
- Modify: `firmware/components/sloop_ui/test/knob_test.c`（每算法：6 算子全部出现、载波数 ≥1、反馈源/目标合法、行列不重叠、`alg 17` 的载波集）
- Modify: `scripts/knob-test.sh`（编译新纯数据 TU）
- Reference: `third_party/sloop-fm1-go/.../proto/Fm6.kt` 的 `algLayout`（逐算法 boxes/mods/fb）

**Interfaces:** Produces: `const sloop_alg_layout_t *sloop_fm6_alg_layout(uint8_t alg /*0..31*/)`（`rows/cols/x[6]/row[6]/carriers/mods/fb_from/fb_to`）。

- [x] **Step 1:** 从 `Fm6.kt` 抄 32 组布局（纯数据表，加来源注释）。
- [x] **Step 2:** host 用例：32 算法 × 不变量；`alg 17` 的载波集与上游 `Fm6.carriers` 对照。
- [x] **Step 3:** Verify: `scripts/knob-test.sh` rc 0（新增 `fm6_alg` 段）；`scripts/synth-test.sh` rc 0。
- [x] **Step 4:** Commit: `feat(components/sloop_ui): FM6 32 算法布局表`。

### Task 18：COMPANION FM6 读写（68–71）+ 128/155 转换

**Files:** `firmware/components/sloop_core/{include/sloop_core.h,src/sound_tab5.c}`（暴露 `sloop_core_fm6_patch_pack/unpack`，转调上游 static `fm6_pack/fm6_unpack/fm6_sanitize`，不改语义）、`scripts/synth-test.c` + `scripts/synth-test.sh`（host 用例）、`editor_proto`（`FM6_GET/PUT/LIST/ERASE`）、`fm1_state/src/fm1_fm6.{h,c}`（patch 副本 + 银行列表 + Live 150 ms 防抖 + Store 模式单发）、`fm1_state_task.c`、`main.c`（`CMD_FM6_SET`/`CMD_BANK_*` 在 COMPANION 接管）、`view.c`、host 测试两个。

**Interfaces:** Produces: `void sloop_core_fm6_patch_pack(const uint8_t patch[155], uint8_t packed[128])`、`bool sloop_core_fm6_patch_unpack(const uint8_t packed[128], uint8_t patch[155])`（spec §3.2）；`bool fm1_state_task_fm6_copy(uint8_t track, uint8_t patch[155])`、`bool fm1_state_task_fm6_send(uint8_t track, const uint8_t patch[155], bool live)`、`bool fm1_state_task_fm6_bank_get/put/erase/list(...)`、`bool fm1_state_task_fm6_busy(void)`。

- [x] **Step 1:** 暴露 pack/unpack 纯函数（含 sanitize 语义；packed 未用位忽略）并加 host 用例：`FM6_INIT` 往返、155B 已知向量 pack、`128→155→128` 稳定、`sloop_store_bank_current` 的 packed 与 `sloop_core_fm6_patch_pack` 逐字节一致。
- [x] **Step 2:** 帧用例：128B packed patch 原样（全 7-bit）、`target` 0/1/2、rc 1/2/3。`fm1_state_task_fm6_copy/send` 在边界处做 pack/unpack（设备 ⇄ packed ⇄ 155B），**页面与 `fm1_state` 内部只见 155B**。
- [x] **Step 3:** Live 防抖与 Store 单发；`ALG` 写仍走 `CMD_FM6_SET` 的同锁清宏语义（本地/设备各一份）。
- [x] **Step 4:** Verify: `scripts/synth-test.sh` rc 0（四组转换用例）；`SYNC FM6` 只读口与 `FM1` 侧 `FM6_GET` 一致；`FM6P SET` 后设备读回；`STORE BANK PUT` → `FM6_GET 1 k` 一致；播放中 `FM6_PUT` rc 3 提示。
- [x] **Step 5:** Commit: `feat(components/sloop_core): FM6 packed 与 live patch 转换并接入联动`。

### Task 19：`page_fm6p` 重做

**Files:** `page_fm6p.{h,c}`（重写）、`ui.c`（est 10 240）、`sloop_ui.h`（TAP 种类）、`console.c`、`test/knob_test.c`、`docs/dev/reference/console-and-injection.md`

**Interfaces:** Consumes: `sloop_core_fm6_*`、`CMD_FM6_SET`、`CMD_BANK_*`、`sloop_ui_text_*`、`sloop_fm6_alg_layout`。Produces: TAP `-> FM6P track=<n> slot=<n> action=<load|store|use|erase|read|send>`、`-> FM6P op=<1..6> knob=<name> value=<写后回读>`、`-> FM6P ALG value=<n>`。

- [x] **Step 1:** 库条（Track chips/Read/Send/Slot/Load/Store/Use/Erase/Switch track）+ 状态行（`live` / `unsent edits`）。
- [x] **Step 2:** Voice 卡（名字/Init/Random/Random+/ALG/FB/TRNSP/OKS）+ 算法图（自绘，可点选算子）+ 6 张算子卡（各 21 旋钮画在卡内，EG 曲线）+ LFO/PEG 卡。
- [x] **Step 3:** 拖动/键盘/TAP 三路；Live/Store 芯片；`NOT FM6`、空槽、播放中 Store 的可见拒绝。
- [x] **Step 4:** Verify: `UI MEM page id=13 title=FM6P est=10240 delta ≤ est`；`synth.sh` ③ 本地段通过；截屏 `fm6p default|ops|lfo`。
- [x] **Step 5:** Commit: `feat(components/sloop_ui): FM6 页重做为库条+算法图+算子卡`。

### Task 20：`synth.sh` ③ 段 + 文档

**Interfaces:** Consumes: `page_fm6p` 的 TAP 回显；Produces: `run_synth` ③ 段与 `fm6p` 矩阵条目。

- [x] ③ 段覆盖：patch 往返、6 卡抽样旋钮、ALG/清宏、bank load/store/erase、Live 防抖、非 FM6 轨拒绝、两模式、硬复位保持。
- [x] Verify: `bash scripts/inject/synth.sh PORT` rc 0；`--pages fm6p` 矩阵 rc 0。
- [x] Commit: `test(scripts): synth 场景的 FM6 段重写`。

### Task 21：5E-4 子阶段门禁

**Interfaces:** Consumes: 5E-4 全部产出；Produces: 5E-4 证据包与登记行。

- [x] 构建×2 + 烧录 + `synth.sh`/`nav.sh`/`sound.sh`/`device.sh` + 预算 + 证据 + 登记；Verify 各 rc 0，FM6P 10 240、SYNTH Σest **27 136**、13 页 Σest **87 552**、SYNTH→PRESETS 账面 55 656（余 7 464）。
- [x] Commit: `test(docs/dev): 5E-4 门禁证据`。

---

## 5E-5 MIDI patterns（5 个任务，含门禁）

### Task 22：SMF 编解码 + `sloop_patterns` 库

**Files:** `sloop_media/src/smf.c` + `include/sloop_smf.h` + host 用例；`firmware/components/sloop_patterns/{CMakeLists.txt,include,src}`；`firmware/main/main.c`（`sloop_patterns_seed()`）；`scripts/media-test.sh`；`docs/design/016-media-assets-and-patterns.md` 定稿

**Interfaces:** Produces: `smf_parse/smf_write`；`sloop_patterns_list/read/save/rename/delete/seed`（签名见 spec §3.2）；路径 `/storage/midi/{piano,drum}`。

- [x] **Step 1:** SMF 用例：format 0/1、PPQ 480、鼓通道 10、超 64 步截断、坏文件返回 false、round-trip 逐字节（同参数）。
- [x] **Step 2:** 库：列表按 mtime 降序；`clean(name)` = 只保留 ASCII 白名单（大写 `A–Z`、`0–9`、`space`、`-`、`_`、`.`、`#`、`+`、`(`、`)`、`&`；小写先折成大写）、去首尾空格、截到 **≤40 字符**；**禁止 `/`、`\`、`..`、任何控制字符与非 ASCII**（命中即拒绝，不做替换）；文件名映射 = `<clean>.mid`（不带路径）。重名拒绝，且 **FAT 大小写不敏感**：判重前把名字折叠成大写再比（`Foo.mid` 与 `foo.mid` 在 FAT 上是同一文件，必须判重而不是互覆）。坏文件跳过并计数。
- [x] **Step 3:** 种子只播一次（`.seeded` 标记）；删除后不重播。
- [x] **Step 4:** Verify: `media-test.sh` rc 0；设备 `FS LS storage /midi/piano` 见种子曲；`PAT LIST piano` 与之一致（Task 24 的命令）。
- [x] **Step 5:** Commit: `feat(components/sloop_patterns): SMF 与 pattern 库`。

### Task 23：clip ↔ 步模型（tile / 整轨替换 / 鼓力度档）

**Files:** `firmware/components/sloop_ui/src/seq_notes.c`（或新 `pattern_model.c`，纯函数）+ `test/seq_notes_test.c`；`scripts/seq-notes-test.sh`；`docs/dev/reference/firmware-map.md`（模型位置）

**Interfaces:** Produces: `size_t seq_clip_to_track(const sloop_clip_t*, const sloop_clip_note_t*, uint8_t track_len, sloop_step_batch_t *out, uint8_t *len_out, uint16_t *dropped)`；`size_t seq_track_to_clip(const sloop_step_t*, ...)`（≤64 步；鼓 lane→0..15、vel→lvl 档）。

- [x] **Step 1:** 用例：16 步 clip 平铺到 64、clip 长于 LEN 时 `len_out = clip.length`、每步 >4 音丢低 4、鼓 rat 保留规则（lvl 不变）、空 clip。
- [x] **Step 2:** 实现（复用 `seq_notes` 的 decode/encode）。
- [x] **Step 3:** Verify: `scripts/seq-notes-test.sh` rc 0。
- [x] **Step 4:** Commit: `feat(components/sloop_ui): clip 与轨道步的互换模型`。

### Task 24：`page_patterns` + 导航/est 注册

**Files:** `page_patterns.{h,c}`（新）、`ui.c`（注册 + est 4 096 + 组表）、`ui_nav.h`（SEQ 追加 `APP_PAGE_PATTERNS`；**组数仍 8、`SLOOP_UI_GROUPS` 不动**）、`sloop_ui.h`（TAP `SLOOP_TAP_PATTERNS = 54`）、`sloop_state.h`（`APP_PAGE_PATTERNS=22`、`APP_PAGE_RECORDER=23`（先占位常量、不注册）、`APP_STATE_PAGES=24`；**同时把 `sloop_state.h:667` 的 `_Static_assert(APP_PAGE_LIVE + 1 == APP_STATE_PAGES, …)` 改为 `APP_PAGE_RECORDER + 1 == APP_STATE_PAGES`**——RECORDER 到 Task 31 才注册，常量现在就必须占位，否则本任务加完 PATTERNS 后断言必失败）、`console.c`（`UI patterns`、`PAT` 命令）、`test/knob_test.c`（**14 页/8 组/Σest**）、`scripts/{knob-test.sh,inject/inject.py,soak.py}` 的页表

**Interfaces:** Produces: `UI patterns` → `UI page=patterns (22)`；`PAT LIST <piano|drum>` → `PAT <k> "<name>" steps=<n> notes=<m>`；`PAT LOAD <kind> <index> <track>`；`PAT SAVE <kind> "<name>" <track>`；`PAT RENAME/DELETE`；TAP `-> PATTERNS kind=<piano|drum> row=<n>`、`-> PATTERNS action=<load|rename|delete> …`。

- [x] **Step 1:** 页：kind chips + 列表（缩略图自绘：鼓格 / 钢琴音高条）+ `steps · notes` + 三按钮 + 空态；改名走文本模态。
- [x] **Step 2:** 载入 = `seq_clip_to_track` → 一条 `CMD_STEP_WRITE`（≤64）+ 需要时 `CMD_PATTERN` LEN + 状态行（`dropped` 提示）；LOCAL/COMPANION 同一命令路径。
- [x] **Step 3:** 注册与镜像：组表/页表/est/矩阵/soak/nav/`knob_test`；`UI MEM` 报 **14 页 Σest 91 648**、SEQ Σest **6 656**；复核 `sloop_state.h` 的静态断言已是 `APP_PAGE_RECORDER + 1 == APP_STATE_PAGES`（RECORDER 常量占位、未注册）。
- [x] **Step 4:** Verify: 构建两遍 0 警告；`knob-test`、`state-test` rc 0；设备 `UI patterns` 落页（`UI page=patterns (22)`）、`UI MEM` `est=4096 delta ≤ est`、`UI TAB SEQ`/`UI SUB 2`、`UI SUB 3` 越界；`PAT LIST` 见种子；`TAP` 回显；截屏 `patterns default|drums`。
- [x] **Step 5:** Commit: `feat(components/sloop_ui): MIDI patterns 页与导航落位`。

### Task 25：`patterns.sh` + 卷帘保存入口 + 矩阵/soak

**Interfaces:** Consumes: `page_patterns`/`sloop_patterns`/`seq_clip_to_track`；Produces: `run_patterns` 场景、`SEQ PATTERN SAVE` 动作、29 条目矩阵。

**Files:** `scripts/inject/{patterns.sh,inject.py}`（`run_patterns`）、`scripts/inject/seq.sh`（保存入口段）、`screenshot_matrix.py`、`soak.py`、`docs/dev/reference/{scripts,console-and-injection}.md`、`AGENTS.md`（§5.1 场景数 14→15、§5.4.1 页名）

**Interfaces:** Produces: 场景 `patterns`（`SCENARIOS` 注册 + 包装脚本）；卷帘的 `SAVE PATTERN` 动作（TAP + console `SEQ PATTERN SAVE "<name>"`）。

- [x] **Step 1:** 场景：列表/改名/删除/种子幂等、载入钢琴（平铺/LEN/丢音提示）、载入鼓（力度档/rat 保留）、坏文件跳过、两模式、入口工程快照还原、`LIVEHASH` 入口==出口。
- [x] **Step 2:** 矩阵 **29 条目**（+`patterns default|drums`）与 `--selftest` 的 `len(MATRIX)==29`、`PAGES` 断言；soak 页表 **14/8** 与代表页。
- [x] **Step 3:** Verify: `bash scripts/inject/patterns.sh PORT` rc 0；`bash scripts/inject/seq.sh PORT` rc 0；`python3 scripts/screenshot_matrix.py --selftest` rc 0；`python3 scripts/soak-selftest.py` rc 0。
- [x] **Step 4:** Commit: `test(scripts): patterns 场景与新页矩阵镜像`、`docs(AGENTS): 场景数与页名索引`。

### Task 26：5E-5 子阶段门禁

**Interfaces:** Consumes: 5E-5 全部产出；Produces: 5E-5 证据包与登记行。

- [x] 构建×2 + 烧录 + `patterns.sh`/`seq.sh`/`nav.sh`/`soak.py --duration 300` + 预算 + 证据。
- [x] Verify: rc 0；`UI MEM` **14 页 Σest 91 648**；有序对全矩阵 ≥4 096。Commit: `test(docs/dev): 5E-5 门禁证据`。

---

## 5E-6 Recorder（7 个任务，含门禁）

### Task 27：`sloop_media` 第三片（压限 / 频谱 / WAV 写）

**Files:** `sloop_media/src/{dyn.c,spec.c,wav_write.c}` + 头 + host 用例；`scripts/media-test.sh`

**Interfaces:** Produces: `sloop_dyn_{size,create,reset,process}`（看前窗状态在调用方缓冲里）、`sloop_spec_{bytes,create,analyze,freq}`、`media_wav_write_header(rate,ch,bits,frames,uint8_t out[44])`。

- [x] **Step 1:** 用例：压缩器静态曲线（阈值/比率/拐点）、限幅器不越 ceiling、`GR` 单调；正弦频谱峰值位置与幅度（±1 格）；WAV 头字段。
- [x] **Step 2:** 实现（照 `Dynamics.kt` / `Spectrum.kt`）；FFT 表与缓冲由调用方给 PSRAM。
- [x] **Step 3:** Verify: `scripts/media-test.sh` rc 0；`scripts/host-test.sh` rc 0。
- [x] **Step 4:** Commit: `feat(components/sloop_media): 压限器/频谱/WAV 头`。

### Task 28：`sloop_rec`（UAC 客户端 + 环 + 投影 + `REC` 诊断）

**Files:** Create `firmware/components/sloop_rec/{CMakeLists.txt,include/sloop_rec.h,src/{sloop_rec.c,uac.c,ring.c}}`；**Delete `firmware/main/uac_probe.{h,c}`（Task 5 的首验代码，能力并入 `sloop_rec`；不得同时存在两条 UAC open 路径）**；`main.c`（`sloop_rec_init()` + render 包装 + `state_set_media_provider`；`FM1 UAC INFO|READ` 改由 `sloop_rec` 提供或随 probe 删除）；`sloop_state.h`（`app_media_t.rec`，结构体只增字段）；`console.c`（`REC INFO|MONITOR|START|STOP`；`SELFTEST` 留到 Task 30）；`docs/design/015-uac-audio-path.md`（定稿）；`docs/dev/reference/{firmware-map,console-and-injection}.md`（probe 行删除/改写）

**Interfaces:** Produces: `sloop_rec_init/state/monitor/record/mix/ring_level` + `sloop_rec_uac_info/read`（`analyze` 留到 Task 31，随页面接 `sloop_spec`）。

- [x] **Step 1:** 删除 `firmware/main/uac_probe.{h,c}` 并把它做的 install/open/alt/read 逻辑移进 `sloop_rec`；全仓库 grep 确认只有 `sloop_rec` 调 `uac_host_install/device_open/device_start`（唯一 open 路径），`FM1 UAC` 诊断若保留必须转调 `sloop_rec`。
- [x] **Step 2:** UAC 客户端：按 `RX_CONNECTED` 打开接口、alt 参数选率、start/stop、断链清理；未接设备时空转。
- [x] **Step 3:** PSRAM 环（≥1.5 s）+ 生产/消费计数 + `under/over`；`REC INFO` 打印全部字段。
- [x] **Step 4:** 监听混音接进 render 包装（引擎块已静音；未监听时零成本返回）。
- [x] **Step 5:** Verify: 设备 `REC INFO` 报 `uac=1 rate=<device>`（未接 = `uac=0`）；`REC MONITOR on` 后 FM-1 播放可从 Tab5 扬声器听到（无人值守下用 `REC INFO` 的 `frames` 增长 + `xrun=0` 代替；听音是操作员项）；`internal_min ≥ 61 440`；`grep -rn "uac_probe" firmware/` 无结果。
- [x] **Step 6:** Commit: `feat(components/sloop_rec): UAC1 采集环与监听混音（删除 uac_probe 首验代码）`。

### Task 29：监听纪律与失锁统计

**Files:** `sloop_rec/src/{ring.c,sloop_rec.c}`、`state.c`（模式切换顺序）、`docs/design/015-uac-audio-path.md`

- [x] **Step 1:** 分数步长 SRC（48k→44.1k）与填充度微调；失锁阈值（<0.25 s 或 >1.4 s）计数并补零/丢弃，不静默。
- [x] **Step 2:** 模式切换顺序：进 COMPANION → 静音 → 开监听；回 LOCAL → 关监听 → 解除静音（写成注释与 ADR）。
- [x] **Step 3:** Verify: 10 min 监听后 `under/over` 不持续增长（≤1/min 允许，记录实测）、`xrun` 增量 0、`duty_mean ≤ 18.88%`。
- [x] **Step 4:** Commit: `feat(components/sloop_rec): 监听 SRC 与失锁纪律`。

### Task 30：WAV 写 SD + 命名/覆盖 + `REC SELFTEST` + 采样桥

**Files:** `sloop_rec/src/{writer.c}`、`sloop_rec.h`、`firmware/main/main.c`（`CMD_SAMPLE_RECORD`/采样页 Record 入口的桥：`sloop_rec` 只出 PCM，`sloop_sample` 收 PCM，两者互不依赖）、`page_sample.c`（Record 入口从禁用转为可用）、`console.c`、`docs/dev/reference/console-and-injection.md`

**Interfaces:** Produces: `esp_err_t sloop_rec_record(bool on)`（无 SD ⇒ `ESP_ERR_INVALID_STATE`）；`sloop_rec_state_t.file`；`REC SELFTEST <sec>`；`bool sloop_rec_take_to_pcm(int16_t **out, size_t *frames)`（≤10 s，设备率立体声）；桥接由 `main.c` 调 **`sample_src_add_pcm()`**（spec §3.2；22 050 Hz 单声道，重采样/归一在 `sloop_sample` 内）。

- [x] **Step 1:** 写盘任务（PSRAM 栈 + 1 MB 缓冲）、头回填、停止/异常关闭、`+date` 命名与覆盖确认标志（`REC RECORD on OVERWRITE`）。
- [x] **Step 2:** `REC SELFTEST 5` 合成正弦走压限+写盘，报告 `path/bytes/frames/crc`；采样页 Record 用 `take_to_pcm`（≤10 s）→ `main.c` 桥 → `sample_src_add_pcm`（进 Chop 源，不直接写槽；写槽仍走 `Send`/`sample_src_build`）。
- [x] **Step 3:** Verify: 有 SD 时 `REC RECORD on` → 60 s → `off` ⇒ `REC INFO` 的 bytes ≈ 率×2×2×60、文件在 `FS LS sd /REC`、头 rate/ch/bits 正确；无 SD ⇒ `REC ERR sd` 且不建文件；`REC SELFTEST 5` rc 0；60 s take 期间 `ENG PERF xrun` 增量 0；Record → `SMP SRC LIST` 多出一行、`SMP BUILD 0 chop` 出槽（`zones` 与标记数一致）。
- [x] **Step 4:** Commit: `feat(components/sloop_rec): WAV 写盘与录音自检`。

### Task 31：`page_recorder` + 第 9 组

**Files:** `page_recorder.{h,c}`（新）、`ui.c`（注册 + est 8 192 + 组表）、`ui_nav.h`（**组数 8→9**：末尾追加 `X(REC, APP_PAGE_RECORDER)`）、`sloop_ui.h`（`SLOOP_UI_GROUPS 9`、TAP `SLOOP_TAP_RECORDER = 55`）、`sloop_state.h`（复核 Task 24 改过的 `_Static_assert(APP_PAGE_RECORDER + 1 == APP_STATE_PAGES, …)`）、`console.c`（`UI recorder`、`UI TAB REC`）、`test/knob_test.c`（**15 页/9 组/Σest**）、`scripts/{inject.py,soak.py}` 页表

**Interfaces:** Consumes: `sloop_rec_*`、`sloop_ui_text_*`、AppState 的媒体投影。Produces: TAP `-> REC action=<rec|stop|test|format> …`、`-> REC view=<spectrum|wave|pan|level> on|off`、`-> REC dyn=<comp|lim> knob=<name> value=<n>`、`-> REC name value="…"`。

- [x] **Step 1:** 页：页眉（Rec/Stop/Test/计时）+ 设置行（名字/+date/目的地/格式/率/声道/Comp/Lim/预计体积）+ 三张旋钮卡（Comp 6 / Lim 2 / Wave 2）+ 四个分析器卡（电源开关）+ 底部提示（`Input test: levels only` 等）。
- [x] **Step 2（页面入口留 30B）:** 全自绘（分析器 = 1 对象 + PSRAM 数据）；30 ms 拍只读投影；`NO FM-1` / `NO SD` / `REC` 三态。
- [x] **Step 3:** Verify: 构建两遍 0 警告（含 `sloop_state.h` 的 `_Static_assert(APP_PAGE_RECORDER + 1 == APP_STATE_PAGES, …)` 复核）；`UI recorder` 落页（`UI page=recorder (23)`）；`UI MEM page id=23 title=RECORDER est=8192 delta ≤ est`；`UI TAB REC` 与 `UI SUB 0` 越界；`knob-test` rc 0（15 页/9 组/Σest **99 840**）；截屏 `recorder connected|no-link`。
- [x] **Step 4:** Commit: `feat(components/sloop_ui): Recorder 页与分析器`。

### Task 32：`recorder.sh` + 矩阵/文档

**Interfaces:** Consumes: `page_recorder`/`sloop_rec`；Produces: `run_recorder` 场景、38 条目矩阵与 `recording/test/no-link` 三条件条目。

**Files:** `scripts/inject/{recorder.sh,inject.py}`（`run_recorder`）、`screenshot_matrix.py`（`recording/test/no-link` 三条件条目）、`docs/dev/reference/{scripts,console-and-injection,verification-gates}.md`、`AGENTS.md` §5.1（场景数 15→16）、`AGENTS.md` §5.4.1（`recorder` 页名）

- [x] **Step 1:** 场景：`REC INFO` 两条件、监听开关与 `xrun`、`REC SELFTEST`、SD take（有卡时）与无卡禁用、压限器开关、分析器开关、文本改名、模式切换静音顺序、入口还原。
- [x] **Step 2:** Verify: `bash scripts/inject/recorder.sh PORT` rc 0（无 FM-1/无 SD 段打印 SKIP + 操作员项）；`screenshot_matrix.py --selftest` rc 0（`len(MATRIX)==38`）；矩阵 `--pages recorder` 两条件各跑一遍。
- [x] **Step 3:** Commit: `test(scripts): recorder 场景与矩阵三态`、`docs(AGENTS): 场景数索引`。

### Task 33：5E-6 子阶段门禁

**Interfaces:** Consumes: 5E-6 全部产出；Produces: 5E-6 证据包与登记行。

- [x] 构建×2 + 烧录 + `recorder.sh`/`synth.sh`/`seq.sh`/`nav.sh` + `UI MEM` + 10 min 后台监听 + 证据。
- [x] Verify: 各 rc 0；`internal_min ≥ 61 440`；xrun 0；`UI MEM` 15 页 Σest 99 840；证据入 `docs/dev/verify/5-pe6-…/`。Commit: `test(docs/dev): 5E-6 门禁证据`。收口：`seq` 的三轮红由 DI-96 ①（`fm1_state` 整轨装载期间的 RELOAD 被吞）在 `1bc635a` 修掉，复跑全绿（`5e6-task33b-2026-12-09/`）。

---

## 5E-7 阶段收口（2 个任务）

### Task 34：全量门禁 + soak + 证据晋升

**Interfaces:** Consumes: 全部子阶段；Produces: `docs/dev/verify/5-pe-2026-12-XX/`、`closeout-phase5e.md`、登记行。

- [x] 硬复位 + 30 s 起跑，后台串行：16 条注入场景（14 + `patterns` + `recorder`；`sequence`/`synth`/`sys`/`patterns` 各复跑一次）→ 矩阵 38 条目 → `device-selftest.py` 182/182 ×2 → `selftest-heap.py` → `desc-check.py`。
- [x] `soak.py --duration 1800 --interval 60 --save-window 900`（含访问新页；无人值守）。
- [x] 证据晋升 `docs/dev/verify/5-pe-2026-12-10/`（含 `SHA256SUMS`）+ `verification-log.md` 登记 + `docs/dev/closeout-phase5e.md`。
- [x] Verify: 每个脚本 rc 0；末行 PASS 汇总；`LIVEHASH` 入口==出口（`store` 的 DI-68 WARN 允许）；soak 的 `internal_min`/xrun/duty 读数在文档里。
- [x] Commit: `test(docs/dev): 5E 全量门禁与收口报告`。

### Task 35：文档收尾 + 终审 + 合回 `dev`

**Interfaces:** Consumes: 全部证据；Produces: 定稿文档、`dev` 合并提交与合并后复验读数。

- [x] 文档：`docs/design/{002,005,008,011,015,016}.md` 定稿；`docs/dev/reference/{firmware-map,console-and-injection,scripts,verification-gates}.md` 同步；`AGENTS.md` 仅必要索引（页名/场景数/est/组数），`wc -c ≤ 32 768`（32,744B）。
- [x] 整分支终审 → 修复波 → 复审；`docs/deferred-issues.md` 增删核对（DI-34/36/38/59 已删；DI-37 缩围保留；DI-96 缩围）。
- [x] 合回 `dev` + push；合并后复验（构建/烧录/`patterns.sh`/`recorder.sh`/`synth.sh`/`nav.sh`）+ 烧录合并版。
- [x] Verify: 合并后命令 rc 0；`git log --oneline` 见合并；向用户汇报裁决与待办。
- [x] Commit: `docs(docs): 5E 收口文档与索引` + 合并提交（`merge(feat/phase5e): …`）。

## Self-Review 检查点

- **规格覆盖**：§1 的 7 条目标分别落在 5E-2（Samples/DI-34）、5E-3（DSYN/DI-38/36）、5E-4（FM6）、5E-5（patterns）、5E-6（Recorder/联动出声）、5E-1（DI-37/59/文件系统/UAC 首验）、5E-7（收口）。
- **Review Focus 6 条**：1→Task 5/28/29，2→Task 30，3→Task 6/12/16/21/26/33，4→Task 3/7，5→Task 22/24，6→Task 11/15/20/25/32。
- **接口一致**：`sloop_media_*` / `sloop_fs_*` / `sloop_sample_*` / `sloop_rec_*` / `sloop_patterns_*` / `sloop_core_fm6_patch_*` / `fm1_state_task_{dsyn,fm6,smp}_*` / `sloop_ui_text_*` 在定义任务之后被后续任务按同名同签名使用；`APP_PAGE_PATTERNS=22` / `APP_PAGE_RECORDER=23` / `APP_STATE_PAGES=24` / `SLOOP_UI_GROUPS=9` 在 Task 24 定义，Task 31/33/34 沿用。
- **审核补正（2026-12-08）落点**：C1 LFN → Task 2 + Task 22；C2 FM6 128/155 → Task 18；C3 采样头顺序 → Task 8 Step 3；C4 COMPANION 不写本地槽 → Task 9；C5 sample_source/Files 多 zone → Task 8/10/30；C6 静态断言 → Task 24（复核 Task 31）；C7 槽号 0..3 → Task 9；C8 UAC 单一路径 → Task 28。
- **不做**：FLAC、DSYN/FM6 文件导入导出、pattern 拖入手势、麦克风采集、5F 换壳、`main` 合并。
