# 5D-1b 钢琴卷帘 + 步编辑对话框 + 八度移转 + 退役 STEP 页 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Sequencer 页在合成轨上提供 Sloop Go 口径的钢琴卷帘（加删音符 / TIE 时值 / 移动 / 框选 / 量化 / ±12）与步编辑对话框，两执行端等价；补齐 transport / section / chain / song 的联动映射；实现键盘八度移转；删除旧 STEP 页。

**Architecture:** 卷帘不逐条复刻本地步命令，而是走 Sloop Go 的路线：把 64 步**解码成音符表**（起点 / 长度 / 音高），手势只改音符表，再**编码回整步**，只把变化的步经新命令 `CMD_STEP_WRITE`（`a=track b=step p=&sloop_step_t`）整步写出——LOCAL 由 `sloop_state` 读-改-写本地步（保留 micro/fill），COMPANION 翻成一条 `TRACK_STEP 30`（Late 进草稿）。页面代码两模式不分叉，DI-87 的三处语义出入随之关闭。

**Tech Stack:** ESP-IDF 5.5.5 / LVGL 自绘（`page_seq.c` 既有四个 style-less 对象）/ 纯 C 音符模型（host 可测）/ `fm1_sync` + `fm1_ctrl` + `usb_fm1` 既有链路。

**Spec:** `docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md` §3.3–§3.7、§4（5D-1b 切片）；ADR-014 附录 A；DI-53、DI-87。

**分支：** `feat/phase5d1b`（从 `dev` 拉；只合回 `dev`，不合 `main`）。子代理驱动、无 worktree、每任务 push。

## 全局约束

- 页面只认 AppState + EditCmd；步数据经 `view.c` 读口；不 include 引擎私有头、不拼 SysEx。
- 一个音符手势 = 一组 `CMD_STEP_WRITE`（≤ 64 条）；入队整组预检失败 ⇒ 页面提示 `REJECTED`、**不留下半截编辑**（编码是纯计算，入队前不出状态）。
- Late 下步编辑只进草稿；micro / fill / lock 立即发送；SEND 一次 64 条。
- LIVE op 本片只允许：1（PLAY）、4（REC）、5（undo/redo）、8（pattern，`NO_RETRY` + 自源 RELOAD 标记）、9（chain）、2 层 6 键 8/9（fill）、2 层 7 键 1–8/13/14（section / song）。禁止固件更新帧。
- 池预算：页面数 15 → 14；SEQ 组 = {SEQUENCER, TRANSPORT}；Sequencer est 按实测校准（目标 ≤ 24,544），有序对全矩阵须通过，不扩池。
- `AGENTS.md` ≤ 32,768B（现 32,637B）：只改页名 / 页数 / 场景数。
- 写 FM-1 前：现有 `inject.fm1_capture` / `fm1_restore_steps` 捕获还原；section STORE 的验证只做「LOAD 某槽后把同一内容 STORE 回该槽」（幂等）。
- 提交格式 AGENTS §7.2；代码与文档分提；`git add docs` 不含根目录 `AGENTS.md`。

## 裁决（auto 模式）

| 裁决 | 理由 | 若错代价 |
|---|---|---|
| **平面音符模型（无 CONT）**：每步 ≤ 4 音；NOTE + 其后连续 TIE = 一个音；下一个 NOTE 步截断前面的音；变化步之外的步逐字节保留 | 上游写步本就不带 CONT（`applySynthBatch` 剥掉），且解码/编码规则确定、可 host 测 | 录进去的 CONT 重叠在卷帘里按平面显示 |
| 关音 / 删音只把该步写成休止，**不动锁·微调·填充**（两模式一致） | Sloop Go 同；两模式不分叉 | 旧 STEP 页「清步连带清锁」的本地语义随页退役 |
| 键位列宽沿用 64（Sloop Go 44dp） | 与鼓格共用 `SEQ_VIEW_X` 几何 | 键列多 20px |
| 竖向缩放 = 工具条 `R−`/`R+`（行高 8/12/16/22/32/44）；不做边缘自动滚动 | DI-84：多点触控到不了 LVGL | 长距离拖动要先平移再拖 |
| 控制条两行（68 → 108px，网格区 580 → 540） | 一行放不下选择 / 时值 / 量化 / TIE / 步编辑 | 鼓格像素锚点下移 40px（`seq.sh` 同步改） |
| SEL 开 ⇒ 空格拖动 = 框选；否则拖空格 = 平移；长按空格 = 框选；拖键列 / 表头 = 平移 | 无双指平移，需保留带选择时的平移手段 | 多一个「SEL 开关」心智 |
| 步编辑对话框即时提交（无 OK/Cancel，同 Sloop Go）；对话框内实体琴键 = 切换该步的音 | 与上游一致；琴键比屏上钢琴快 | 误触即生效（可 undo） |
| 八度键 `del`（−）/ `backspace`（+），范围 −3…+3，同按回 0 | ADR-006 的建议键位；两键在任何层都空闲 | 改两处键表 |
| `SECTION_ERASE` 联动下拒绝；`CHAIN_BEGIN/CANCEL` 为本地态（不发请求）；`SONG_SET` 留 5D-3 | 协议无对应写 | 多一条拒绝提示 |
| STEP 页在卷帘之前退役（Task 3），`step_edit` 场景暂下线、Task 9 重写 | 23,040B est 先腾出来，卷帘页增量才有余量 | 特性分支上有一段合成轨只能经 console 编辑 |
| 工具状态（♪ 时值 / Q / TIE 显示 / 行高）不持久化 | 上游只持久化 showTies；属壳的偏好（5F） | 重启回默认 |

## Review Focus

1. **TIE 延续步上的点 / 拖**：点在音的任一格都删除整条音；len=1 的音拖右端可拉长；len>1 才能拖左端。（Task 6 测试）
2. **手势中途换轨 / 断线**：选择与音符拖动预览清空、对话框关闭；换轨后自动 FIT。（Task 6、Task 8 测试）
3. **LEN < 64 的图案**：编码只改 idx < LEN 的步；在末步加 ♪=4 的音被截到 1 步。（Task 1 测试）
4. **入队被拒 / 冻结**：COMPANION 载荷池不足 ⇒ 提示 REJECTED 且步数据与草稿不变；LOCAL 冻结 ⇒ `seq_status=FROZEN` 不写。（Task 2、Task 6 测试）
5. **选择里的音被设备端改掉**（联动 Now 下 STEP_CHANGED）：按 key（`pitch*64+start`）找不到的音直接跳过，不崩溃、不误删别的音。（Task 1 测试 `seq_notes_place` 对失配 key）

---

### Task 1：音符模型 `seq_notes`（纯函数 + host 测试）

**Files:** 新 `firmware/components/sloop_ui/src/seq_notes.{h,c}`（加入 `CMakeLists.txt` SRCS）、新 `firmware/components/sloop_ui/test/seq_notes_test.c`、新 `scripts/seq-notes-test.sh`（仿 `sound-test.sh`；若 `scripts/host-test.sh` 枚举套件则登记）。

**Interfaces（Produces）:**
```c
#define SEQ_NOTE_MAX 256                       /* 64 步 × 4 音 */
#define SEQ_NOTE_KEY(pitch, start) ((uint16_t)((pitch) << 6 | (start)))
typedef struct { uint8_t start, len, pitch; } seq_note_t;
typedef struct { seq_note_t n[SEQ_NOTE_MAX]; uint16_t count; } seq_notes_t;
#define SEQ_NOTES_ERR_MAX4 (-1)

void seq_notes_decode(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len, seq_notes_t *out);
/* 产出完整新步数组（未变步逐字节复制）；*changed = 变化步位图（仅 idx < len）。
 * 返回变化步数；任一步发声音 > 4 ⇒ SEQ_NOTES_ERR_MAX4、out/changed 不动。 */
int seq_notes_encode(const sloop_ui_step_t old[SLOOP_UI_NSTEP], uint8_t len, const seq_notes_t *ns,
                     sloop_ui_step_t out[SLOOP_UI_NSTEP], uint64_t *changed);
int seq_notes_find(const seq_notes_t *ns, uint8_t step, uint8_t pitch);   /* 在 (step,pitch) 上响的音下标，无 ⇒ -1 */
bool seq_notes_toggle(seq_notes_t *ns, uint8_t start, uint8_t pitch, uint8_t len, uint8_t plen); /* 命中 ⇒ 删整音；否则加（start+len ≤ plen） */
bool seq_notes_set_length(seq_notes_t *ns, uint8_t step, uint8_t len, uint8_t plen);             /* 在 step 上响的每个音改为 len（起点不变） */
/* keys = SEQ_NOTE_KEY 数组；nkeys = 0 ⇒ 全部音 */
bool seq_notes_place(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t dstep, int8_t dpitch, bool copy, uint8_t plen);
bool seq_notes_delete(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys);
bool seq_notes_resize_group(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t delta, uint8_t plen); /* 右端 ±delta */
bool seq_notes_quantize(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, uint8_t grid, uint8_t plen);      /* 起点取最近格，长度不变 */
bool seq_notes_transpose(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t semis, uint8_t plen);     /* 出 0..127 或与不动音同高重叠的音跳过 */
```

- [ ] 解码规则：`time==NOTE && n>0` 的每个 `note[k]` ⇒ 一个音，`len = 1 + 其后连续 time==TIE 的步数`（只数到 len）。
- [ ] 编码规则（Sloop Go `NoteModel.kt:287-342`）：逐步算旧 / 新发声音集合；集合与「新起音」都相同 ⇒ 复制旧步；空集 ⇒ 休止空步 `n=0,notes=0,time=REST,flags=0,vel=0,lvl=0,rat=0`；与上一步同集且无新起音 ⇒ 空步 `time=TIE`；否则 `time=NOTE`，槽位 = 旧步留下的音在前（`lvl/rat` 2bit 字段跟槽走）、新音按音高升序追加，`flags = 旧步为 NOTE ? 旧flags & 3 : 0`，`vel = 旧步为 NOTE ? 旧vel : 96`，新音 lvl/rat = 0。
- [ ] host 测试（先写、先失败）：`decode_ties_and_chords`（步 0 NOTE{60}、1 TIE、2 REST、3 NOTE{64,67}、4 NOTE{60} ⇒ `(0,2,60) (3,1,64) (3,1,67) (4,1,60)`）；`encode_roundtrip_untouched`（对夹具逐一 `encode(old, decode(old))` ⇒ changed == 0）；`toggle_add_writes_note_plus_ties`（在步 10 加 72 号音 len 3 ⇒ changed = 位 10/11/12，`out[10]={n=1,note[0]=72,NOTE,flags=0,vel=96}`，`out[11]` 为空 TIE，`out[0..9]` 与旧逐字节相同）；`toggle_remove_clears_ties`（删 `(0,60)` ⇒ 位 0/1 都是休止空步）；`add_inside_tie_cuts_held_note`（旧 `(0,4,60)`，在步 2 加 67 ⇒ 音变为 `(0,2,60),(2,1,67)`：位 2 `NOTE{67} vel=96`、位 3 休止空步）、`add_to_chord_step_keeps_vel_flags`（旧 `(0,4,60)` vel 100 accent，在步 0 加 67 ⇒ 只改位 0：`NOTE{60,67}`，vel 仍 100、accent 保留）；`next_attack_cuts`（`(0,4,60)` + 在步 2 加 `(2,4,64)` ⇒ 位 2 `NOTE{64}`、位 3 TIE）；`fifth_note_rejected`（同一步 4 音再加 ⇒ `SEQ_NOTES_ERR_MAX4`，out 不变）；`len_clamp`（plen=16，在步 15 toggle len 3 ⇒ 音长 1；夹具 64 步中 idx ≥ 16 的步永不进 changed）；`place_clamps_group`（`(0,2,60),(4,1,64)` 选中，dstep=+14 dpitch=+70 ⇒ `(11,2,60),(15,1,64)`；`copy=true` ⇒ 4 个音）；`place_skips_stale_keys`（key 指向不存在的音 ⇒ 跳过，其余照移）；`quantize_nearest`（起点 3/6/9、grid 4 ⇒ 4/8/8，长度不变）；`transpose_clamps_and_skips_overlap`（120 号 +12 不动；只有 key(48,0) 选中、另有不动的 `(2,1,60)` ⇒ 该音跳过）；`set_length_chord`（步 3 的两个音一起改 len）。
- [ ] Verify: `bash scripts/seq-notes-test.sh` ⇒ `SEQ NOTES TEST PASSED`（13 例）。
- [ ] Commit: `feat(components/sloop_ui): 新增钢琴卷帘音符模型`；`test(scripts): 新增音符模型 host 测试`。

### Task 2：`CMD_STEP_WRITE` 整步写（两执行端）

**Files:** `firmware/components/sloop_state/include/sloop_state.h`（枚举末尾追加 `CMD_STEP_WRITE`）、`sloop_state/src/cmd.c`（`cmd_step_write`、`cmd_seq_taken_over`）、`firmware/components/fm1_sync/src/fm1_sync.c`（`fm1_sync_is_step_cmd`、新 `fm1_sync_step_write_requests`）、`firmware/main/main.c`（`exec_step_edit` / `step_cmd_track`）、`firmware/main/console.c`（`SEQ APPLY STEPWRITE`）、host：`sloop_state/test/*`、`fm1_sync/test/fm1_sync_test.c`。

**Interfaces:**
- 命令载荷（**整批**，一个手势的所有变化步一次提交，才可能整组预检）：`a = track(0..2)、n = 条数(1..64)、p = &sloop_step_batch_t[n]`，`typedef struct { uint8_t idx; sloop_step_t step; } sloop_step_batch_t;`（定义在 `sloop_state.h`）；只用 `n / note[4] / time / flags / vel / lvl / rat`，`micro / fill` 字段忽略。条目按 idx 升序、idx 不重复。
- `size_t fm1_sync_step_write_requests(const edit_cmd_t *cmd, sync_req_t *out, edp_step_t *payloads, size_t max);` ⇒ 每条 `SYNC_REQ_STEP{scope=track, id=idx, flags=SYNC_REQ_WRITE, payload=&payloads[i]}`，返回条数（非法 ⇒ 0）。

- [ ] LOCAL：`cmd_step_write` 的守卫与 `cmd_toggle_step`（`cmd.c:94-125`）一致（越界 ⇒ `INVALID`、`sloop_seq_frozen()` ⇒ `FROZEN`）；先整批校验（`n ≤ 4`、`time ≤ 2`、`flags &= 3`、idx < 64 且不重复），任一条非法 ⇒ 整批不写；然后逐条 `sloop_core_read_step` 取当前步，**保留其 micro / fill**，覆盖其余字段后 `sloop_core_write_step`；成功 ⇒ `state_seq_result(ESP_OK)`。
- [ ] `cmd_seq_taken_over` 加入 `CMD_STEP_WRITE`（COMPANION 接管 ⇒ `seq_status=OK`）。
- [ ] main.c：`step_cmd_track` 对 `CMD_STEP_WRITE` 取 `cmd->a`；`exec_step_edit` 开头分支：`CMD_STEP_WRITE` ⇒ 不读设备步，`fm1_sync_step_write_requests` 到 PSRAM 静态载荷数组后与现路径同（Late ⇒ 逐条 `fm1_state_task_draft_put`；否则**一组**入队 + `fm1_state_task_steps_mutate(feedback_bulk, &n)`），整组被拒 ⇒ 草稿与步数据都不动。
- [ ] console：`SEQ APPLY STEPWRITE <track> <step> <n> <n1> <n2> <n3> <n4> <time> <flags> <vel>`，回显 `SEQ APPLY STEPWRITE applied= seq= mode= late= drafts=`。
- [ ] host（先失败再过）：state-test —— 写 `n=2 note{60,64} NOTE` 后读回一致且 micro/fill 保持原值；`n=5` ⇒ 拒绝、步不变；冻结 ⇒ `FROZEN`。fm1-sync-test —— xlate 字段（scope/id/WRITE/payload 逐字段、`flags & 3`）；Now 下 3 条整步写一组入队、顺序与条数不变；Late 下只进草稿。
- [ ] Verify（设备 LOCAL）：`SEQ APPLY STEPWRITE 1 5 1 60 0 0 0 0 0 0 96` ⇒ `ENG STEP 1 5` 读到 `n=1 note=60 time=NOTE`；写入前存值后还原。
- [ ] Commit: `feat(components/sloop_state): 新增合成轨整步写命令`、`feat(components/fm1_sync): 整步写映射为 TRACK_STEP`、`feat(firmware/main): 执行端与 console 接入整步写`、`test(...)`。

### Task 3：退役旧 STEP 页

**Files:** 删 `sloop_ui/src/page_step.c`（`CMakeLists.txt`、`ui.c:108` 注册、`ui.c:988` TAP 路由）；`sloop_state.h:541-562`（`APP_PAGE_STEP` 保留枚举值、按 MOD/SCALE/VOICE 先例标注未注册）；`ui_nav.h:31`（`X(SEQ, APP_PAGE_SEQUENCER, APP_PAGE_TRANSPORT)`）；`page_seq.{h,c}`（迁入 `page_step_lane_name` ⇒ `sloop_ui_seq_lane_name(uint8_t lane)`、`sloop_ui_step_tool/_step_tool_text` 实现改用 `state_apply`）；`theme.h:61-62,444,446`、`page_transport.c:379`、`input.c:374-375,410-411,437-439`、`input_map.h:118,149`、`sloop_ui.h:202-205,393-404,515-527,556-573`、`console.c:1795-1797,2392-2428,2773-2777,2845-2855,2996-3013`（`UI LANE n` 保留并改指 Sequencer 页选中 lane；`UI WINDOW` 保留——TRANSPORT 仍用）；`knob_test.c`（`case_nav_groups` SEQ = 2 成员 / 扁平 14 页、`case_layout_pages` 去 `UI_STEP_EST`、`UI_SEQ_SUM_EST = 9216 + SEQ est`、有序对改为 `seq`、`case_step_tool_keys` 页名改）；`scripts/inject/inject.py`、`soak.py`、`screenshot_matrix.py`、`snapshot-selftest.py`。

- [ ] 注入机械迁移：`NAV_ORDER`、`NAV_GROUP_PAGES["SEQ"]=("seq","transport")`、`SEQ_SUM_EST`/`NAV_SUM_EST`、`C_TAB_STEP`、`STEP_GRID_*`/`step_cell_xy`/`playhead_columns` 中只服务旧页的删除、其余引用（transport / mixer ⑧ / nav / params / store / song / synth / sys / sound / device / seq :13870,:14080）改指 `seq` 或组内另一页；soak 的 PAGES/GROUPS、矩阵的 `step default/playing` 条目、snapshot-selftest 同步。
- [ ] `step_edit` 从 `SCENARIOS`（`inject.py:14291-14306`）与 `scripts/inject/step_edit.sh` 暂时移除（Task 9 以卷帘重写）；`sync.sh ⑥` 改为「COMPANION 下 TOOLS 页 INIT SOUND 的 TAP 被拒（`edit_rejected=1`）」。
- [ ] EDIT 层工具（k 锁 / l 解锁 / 9 / ; 填充 / a–g 按音名擦除聚焦步）在 Sequencer 页聚焦步上照常可用，且**不再走 `state_apply_local_based`**。
- [ ] Verify: 构建 0 警告；`knob-test` 全过；设备：`nav`、`seq`、`transport`、`mixer`、`params`、`store`、`song`、`synth`、`sys`、`sound`、`device`、`sync` 0 FAIL；矩阵（14 页）重跑；`UI MEM` 有序对读数 ≤ 63,120。
- [ ] Commit: `refactor(components/sloop_ui): 退役旧 STEP 页并把步工具迁入 Sequencer 页`、`refactor(firmware/main): console 去掉旧 STEP 页专用命令`、`test(scripts): 注入场景迁离旧 STEP 页`。

### Task 4：卷帘视图（几何 / 滚动 / 行高 / 绘制 / 命中）

**Files:** `sloop_ui/src/page_seq.{h,c}`、`sloop_ui/include/sloop_ui.h`（`seq_hit_t` 增 `int8_t edge; uint8_t pitch;`、kind 增 `SEQ_HIT_NOTE` / `SEQ_HIT_KEYS`；`sloop_ui_test_scroll`）、`sloop_ui/src/ui.c`（est 校准）、`main/console.c`（`UI SCROLL x y`、`SEQ NOTES`）、`scripts/inject/inject.py`（`ui_scroll` helper、`seq.sh` 新段 ⓪b 卷帘渲染）。

- [ ] 几何：128 行（音高 127 在顶），行高 `s_rh ∈ {8,12,16,22,32,44}`；`SEQ_FIT`：扫描 `[0,LEN)` 内解码音符的最低 / 最高音高（无音 ⇒ 36..60；单音 ⇒ ±12；再各留 2 行）⇒ 取不超过 `(VIEW_H−HDR)/span` 的最大档行高；竖向居中、横向滚到第一个音。合成轨时 `s_names` 隐藏，键列与表头在 `grid_draw` 里按 `lv_obj_get_scroll_x/y` **粘性**绘制（不透明盖住内容）；`s_scroll` 合成轨 `LV_DIR_ALL`、鼓轨仍 `LV_DIR_HOR`。
- [ ] 绘制：黑键行底色更深、C 行粗线 + 左侧音名（MIDI 60 = C4）、每 4 步竖线；播放头列 20% 着色；音符条 = `len×cw−3` × `rh−4`（inset 1/2px，圆角 4，rh ≥ 12 才画圆角与两端 3px 把手），重音在顶部画亮条；选中音加 2px 白描边。拖动预览（Task 6 用）以 80% 亮度画在目标位置。
- [ ] 命中：`seq_hit` 对合成轨回 `SEQ_HIT_CELL{step,pitch}` / `SEQ_HIT_NOTE{step,pitch,edge}`，`edge = −1`（左缘 24px 且 len>1）/ `+1`（右缘 24px）/ `0`，边缘区 `min(0.4·cw, 24)`；键列 / 表头 ⇒ `SEQ_HIT_KEYS` / `SEQ_HIT_HEADER`。`page_seq_tap` 本任务只回显 `-> SEQ roll step= note= hit=note|empty edge=`。
- [ ] 控制条第二行（高 68 → 108，`SEQ_VIEW_H` 580 → 540，鼓 `SEQ_ROW_H` = 32）：本任务只画占位，按钮 Task 6 接。
- [ ] `UI SCROLL x y` ⇒ `esp_err_t sloop_ui_test_scroll(int32_t x, int32_t y)`（`lv_obj_scroll_to(s_scroll, x, y, LV_ANIM_OFF)`，仅 Sequencer 页）；`SEQ NOTES` ⇒ `SEQ NOTES n=<k> (start,len,pitch) …`（选中轨，经 view 读口 + `seq_notes_decode`）。
- [ ] est 实测校准；`seq.sh` ⓪b：轨 1 加音后截屏 + 像素抽检（音符条、键列 C 行、播放头）；`UI MEM` 有序对。
- [ ] Verify: 构建 0 警告；`knob-test`；`seq` 0 FAIL；矩阵通过。
- [ ] Commit: `feat(components/sloop_ui): Sequencer 页合成轨钢琴卷帘视图`、`feat(firmware/main): 新增 UI SCROLL 与 SEQ NOTES 诊断命令`、`test(scripts): seq 场景补卷帘渲染段`。

### Task 5：联动映射（transport / section / chain / song / pattern）+ SEND 前确认

**Files:** `fm1_sync/src/fm1_sync.c`（新映射，表头注释更新）、`fm1_state/include/fm1_draft.h` + `src/fm1_draft.c`（`bool base_changed;`）、`fm1_state/src/fm1_state_task.c`（RELOAD push 落在有草稿的轨 ⇒ 置位；SEND 成功 / DISCARD / drop ⇒ 清）、`main/main.c`（op 8 后 `fm1_state_task_mark_self_reload()`；SEND 成功清标记）、`console.c`（`SEQ APPLY` 增 `PATTERN t op arg` / `SECTION op slot` / `CHAIN …` / `SONGMODE a` / `SONGREC` / `RECTOGGLE` / `FILLCTRL a b`；`SYNC SIMRELOAD t` 测试钩子）、`page_seq.c`（`SEQ_DLG_RELOAD_SEND`：SEND / DISCARD / CANCEL）、host：`fm1_sync_test.c`、`fm1_state_test.c`、`scripts/inject/sync.sh` + `inject.py`（新段 ⑦）。

**映射（依据 `third_party/sloop-fm1/web/EDITOR_PROTOCOL.md:446-460` 与上游 `firmware/src/editor*.c` 的 op 处理，实施时以原文核对并写入 ADR-014 附录 A）：**

| EditCmd | 请求 | flags |
|---|---|---|
| `SECTION_LOAD` / `SECTION_REQUEST` a=slot | `LIVE op 2 [7, 1+slot, 1]` 按下 + `[7, 1+slot, 0]` 松开（播放中 = 下一小节，停止 = 立即） | `NO_RETRY` |
| `SECTION_STORE` a=slot | 同上，键 `5+slot` | `NO_RETRY` |
| `SECTION_ERASE` | 拒绝（无协议等价） | — |
| `CHAIN_BEGIN` / `CHAIN_CANCEL` | 本地态，不发请求（返回 true） | — |
| `CHAIN_COMMIT` p,n | `n==0` ⇒ 无请求；否则 `LIVE op 9 [9, n, s1..sn]` | `NO_RETRY` |
| `CMD_SONG_MODE` a | `LIVE op 2 [7, 13, 1]` + 松开 | `NO_RETRY` |
| `CMD_SONG_REC` | `LIVE op 2 [7, 14, 1]` + 松开 | `NO_RETRY` |
| `CMD_REC_TOGGLE` | `LIVE op 4` | `NO_RETRY` |
| `CMD_FILL_CONTROL{a,b}` | `LIVE op 2 [6, 8, a]` / `[6, 9, b]` | — |
| `PATTERN` TRANSPOSE / ROTATE / LENGTH（每半音一条） | `LIVE op 8`，随后 `fm1_state_task_mark_self_reload()` | `NO_RETRY` |
| `PATTERN` UNDO / REDO | `LIVE op 5` | `NO_RETRY` |

- [ ] 一个命令翻成「按下 + 松开」两条 ⇒ 经 `fm1_sync_xlate` 返回多条，沿用整组入队。
- [ ] `fm1_draft_track_t.base_changed`：RELOAD push（非自源）落在有草稿的轨 ⇒ 置位；`exec_send` 成功、`drafts_discard`、`draft_drop` ⇒ 清。页面 `seq_send_action` 遇到带标记的轨（SEND / SEND ALL）先开 `SEQ_DLG_RELOAD_SEND`；SEND ALL 时只对带标记的轨问一次。
- [ ] host（先失败再过）：fm1-sync-test —— 上述每条映射的字节与 `NO_RETRY`；`SECTION_ERASE` ⇒ false；CHAIN n=0 不出请求；op 8 后自源标记为真。fm1-state-test —— `base_changed` 的置位 / 清除三条路径。
- [ ] `sync.sh ⑦`（COMPANION）：LOAD A → `FM1 LIVE` 的 section 一致；LOAD 后原槽 STORE（幂等）；chain 提交后 `chain_n` 一致再 `CHAIN n=0` 停；SONG 模式开 → 关；REC 开 → 关；op 5 undo / redo 各一次；`SEQ APPLY PATTERN 1 TRANSPOSE 12` 后 `-12`（步数据回到原样，`SYNC STEPS` 比对）；`SYNC SIMRELOAD` + Store 草稿 ⇒ SEND 出确认对话框；全程 `SYNC STATS` 无 drops，结束态与入口捕获逐项一致。
- [ ] 文档：ADR-014 附录 A 更新（映射表 + RELOAD 确认）；`console-and-injection.md` 补新 `SEQ APPLY` / `SYNC SIMRELOAD`。
- [ ] Verify: 两套 host 测试；`sync` 0 FAIL；LOCAL 下 `song`、`transport` 回归 0 FAIL。
- [ ] Commit: `feat(components/fm1_sync): 新增 transport/section/chain/song/pattern 联动映射`、`feat(components/fm1_state): 草稿记基底已变并在 SEND 前确认`、`feat(components/sloop_ui): SEND 前的重载确认对话框`、`feat(firmware/main): …`、`test(scripts): sync 场景补联动映射段`、`docs(design): ADR-014 …`。

### Task 6：卷帘手势 + 第二行工具条 + 键盘光标 + ±12

**Files:** `page_seq.c`（手势、选择、工具态）、`sloop_ui.h`（`SLOOP_TAP_SEQ_NOTE`、`sloop_tap_result_t` 字段、`sloop_ui_seq_cursor_toggle` 合成轨语义）、`input.c`（ENTER / ↑↓ 路由注释）、`console.c`（TAP / KEY 回显）、`inject.py`（`seq.sh` 新段 ⑧ LOCAL 卷帘手势、⑨ COMPANION 卷帘 + Now/Late/SEND）、`docs/design/006-keyboard-mapping.md`（SEQUENCER 节）。

**工具态（页内静态，不持久化）：** `s_sel_mode`（SEL）、`s_sel[128][8]`（PSRAM 位图，key = 音高×64+起点）、`s_new_len ∈ {1,2,3,4,6,8,16}`（♪，默认 1；点中已有音后记住其长度）、`s_quant ∈ {0,2,4,8,16}`（Q，0 = 关）、`s_show_tie`（TIE）、`s_rh`、光标 `s_sel_step` × `s_sel_pitch`（默认 60）。第二行按钮：`SEL`(64) `DEL`(64) `♪ n`(72) `Q`(64) `TIE`(64) `R−`(56) `R+`(56) `STEP n`(96)；鼓轨只显示 `STEP n`。提示文案区移到第二行右侧（x ≥ 960）。

**手势（`seq_notes` 操作 ⇒ `seq_notes_encode` ⇒ 变化步打包成**一条** `CMD_STEP_WRITE`（`a=track, n=变化数, p=批量数组`）`state_apply`；`SEQ_NOTES_ERR_MAX4` ⇒ 提示 `MAX 4 NOTES PER STEP`、不改状态）：**

- [ ] 非选择态：点空格 ⇒ `toggle(step, pitch, 上次命中音长或 ♪)` 并把光标移到该步；点音 ⇒ `toggle`（删除整音）；拖音身 ⇒ 移动预览，松手 `place([key], 1, dstep, dpitch, false)`；拖右缘 ⇒ `set_length` 到松手列；len>1 拖左缘 ⇒ 起点改、终点不变（经 `toggle` 删后以新起点 `toggle` 加，长度不变）；长按空格 ⇒ 立即框选；拖键列 / 表头 ⇒ 平移。
- [ ] 选择态（SEL 开）：点音 ⇒ 切换选择；点空格 ⇒ 清选择；从选中的音拖 ⇒ `place(sel, …, false)` 群移；从未选中的音拖 ⇒ 先加入选择再群移；长按选中的音 ⇒ `copy=true`；空格拖动 ⇒ 框选（矩形与音条相交即选）；`DEL` ⇒ `delete(sel)`；`Q` 非 0 时点 `Q` ⇒ `quantize(sel 或全部)`。
- [ ] `±12`：有选择 ⇒ `transpose(sel, ±12)` 走整步写；无选择：LOCAL ⇒ `CMD_PATTERN{TRANSPOSE, ±12}`；COMPANION Now ⇒ op 8 ×12（Task 5）；COMPANION Store ⇒ 全轨 `transpose` 进草稿。
- [ ] 手势期间 `scroll_dir = LV_DIR_NONE`，结束恢复；换轨 / 断线 / 草稿丢弃 ⇒ 清选择与预览，换轨后 FIT。
- [ ] 键盘：`←/→` 步光标（已有）、`↑/↓` 音高光标（合成轨，0..127 环绕，带出视口）、ENTER = 在光标处 `toggle(step, pitch, ♪)`。
- [ ] TAP 回显 `-> SEQ roll step= note= op=add|remove sel=`；KEY 回显 `seq="STEP n <音名> ADD|DEL"`。
- [ ] `seq.sh`：⑧ LOCAL——点加（`ENG STEP` 两步 NOTE+TIE）、点删、拖右缘拉长、拖身移动、长按框选 + DEL、Q、±12、ENTER 键盘加删，全程 `SEQ NOTES` 与 `ENG STEP` 真值；⑨ COMPANION——同一串手势，真值 `SYNC STEPS` 与 `FM1 TRACKSTEP` 直读；Store 下点格只进草稿 ⇒ SEND 后一致；载荷池被占满时（先入队一组无关请求）整组被拒、步数据不变。
- [ ] Verify: 构建 0 警告；`seq` 0 FAIL；截屏（卷帘 / 选择 / 拖动预览）视觉检查并入库 `docs/dev/verify/5-pd1b-<日期>/`；LOCAL `transport`、`song` 回归。
- [ ] Commit: `feat(components/sloop_ui): 钢琴卷帘的加删、移动、时值、框选与工具条`、`docs(design): ADR-006 补 Sequencer 合成轨键盘`、`test(scripts): seq 场景补卷帘手势段`。

### Task 7：键盘八度移转（DI-53）

**Files:** `sloop_ui/src/input.c`（`s_oct`、`act_note` 加 `oct*12`）、`sloop_ui/src/input_map.h`（基础层 `del 0x0D` / `backspace 0x2D`）、`sloop_ui.h`（`int8_t sloop_ui_input_octave(void)`）、`page_seq.c`（键列画出当前 25 键音域的括号；八度 ≠ 0 时状态区显示 `OCT n`）、`docs/design/006-keyboard-mapping.md:46-48`、`docs/deferred-issues.md`（删 DI-53）、`inject.py`（`synth.sh` 新段）。

- [ ] 规则：`del` −1、`backspace` +1，钳位 −3…+3；两键同按 ⇒ 0；松开用按下时的音高（沿用 `s_note_val`，不重新计算）；鼓轨不受影响；联动下音符命令仍被拒（5D-2 前不变）。
- [ ] 设备断言：`KEY 0x42 down`（z）⇒ `STATE SNAP last_note` 音高 48；`del` 后 ⇒ 36；两次 `backspace` ⇒ 60；`del`+`backspace` 同按后 ⇒ 48；到 −3 后再 `del` 不变；按下 z 后换八度再松开 ⇒ 不留挂音（voices 回 0）。
- [ ] Verify: 构建 0 警告；`knob-test`（键表用例若覆盖基础层则更新）；`synth` 0 FAIL；截屏看键列括号随八度移动。
- [ ] Commit: `feat(components/sloop_ui): 键盘八度移转`、`docs(design): ADR-006 键表补八度键`、`docs(deferred-issues): 关闭 DI-53`、`test(scripts): synth 场景补八度段`。

### Task 8：步编辑对话框（合成 / 鼓 / 锁选择器）

**Files:** `page_seq.c`（`SEQ_DLG_STEP_SYNTH` / `SEQ_DLG_STEP_DRUM` / `SEQ_DLG_LOCK_PICK` 的绘制与命中）、`sloop_ui.h`（`sloop_ui_seq_dialog_open` 对外、新 kind 枚举）、`console.c`（`UI STEPDLG [open|close]` 注入、回显）、`inject.py`。

- [ ] 入口：第二行 `STEP n`（n = 选中步，默认跟随光标）。模态：触摸 / 键盘（SEL 1–4、空格、Sym+enter 失效），`esc` 关闭，`←/→` 上一步 / 下一步（0..LEN−1 环绕）；断线 / 换 LOCAL / 换轨 ⇒ 关闭。
- [ ] 合成步对话框（即时提交）：`LENGTH − N +`（`seq_notes_set_length`）；`REST` / `TIE` / `ACCENT` / `SLIDE` 芯片（直接改该步 `time` / `flags` 后整步写；非 NOTE 步时后两者禁用）；两排屏上钢琴 C3..B4（24 键，点 = `toggle(step, pitch, 1)`）；`NUDGE −32..+31`（`CMD_SET_MICRO`）；`FILL` Always / Fill / No fill（`CMD_SET_FILL 0|1|2`）；锁列表（参数名 + 值 + × ⇒ `CMD_LOCK_DEL`）与 `+ LOCK` ⇒ 锁选择器（列可锁参数，点 = 以当前值 `CMD_LOCK_SET`；rc 3 ⇒ 提示 `LOCK TABLE FULL`）。
- [ ] 对话框打开时实体琴键（合成轨）= 切换该步的该音高（0..127，经 `seq_notes_toggle(step, pitch, 1)`），不发 NOTE_ON。
- [ ] 鼓步对话框：16 行 lane × `ON` / `LVL`(NORM/GHOST/SOFT/HARD) / `RAT`(x1..x4) 芯片，点 = 读-改-写 `CMD_DRUM_STEP_WRITE`（与 `seq_lane_edit` 同路径）。
- [ ] `seq.sh` ⑩：LOCAL 与 COMPANION 各一轮——LENGTH 改长、REST、ACCENT、屏上钢琴加音、NUDGE / FILL（`SEQ MICRO` / `SEQ FILL`、`SYNC MICRO/FILL` 真值）、加锁 / 删锁（`SEQ LOCK`、`SYNC LOCKS`）、鼓步对话框改 RAT（`SEQ DSTEP` / `FM1 DRUMSTEP`）；键盘 `←/→` 与 `esc`；联动下 rc 3 的 FULL 提示（console 预置锁表）。
- [ ] Verify: 构建 0 警告；`seq` 0 FAIL；对话框截屏入库。
- [ ] Commit: `feat(components/sloop_ui): 步编辑对话框（合成/鼓/锁选择器）`、`test(scripts): seq 场景补步编辑对话框段`。

### Task 9：重写 `step_edit.sh` + 文档 + 全门禁

- [ ] `scripts/inject/step_edit.sh` + `run_step_edit`（卷帘版，两模式）：默认窗口加删、`UI WINDOW`/LEN 变化（LEN 8 / 32 下的滚动与末步截断）、深步态显示（SPAN / SLIDE / ACCENT / fill / micro 在卷帘上的样子）、`STEP_CHANGED` 刷新（设备端改一步 ⇒ 卷帘重画）、播放头列、`RELOAD` 后 SEND 确认、还原与 runner `LIVEHASH`。重新登记到 `SCENARIOS`（13 → 14）。
- [ ] 文档：`console-and-injection.md`、`firmware-map.md`、`scripts.md`、`verification-gates.md`、`002-port-roadmap.md`（5D-1b 完成）、ADR-014 附录收口；`deferred-issues.md`：DI-87 改写为「已由音符模型关闭」后删除，新增 DI（CONT 重叠按平面显示；无边缘自动滚动；工具状态不持久化；`SONG_SET` 待 5D-3）；`AGENTS.md`（页数 14、页名去 `step`、场景 14）。
- [ ] Verify: 全部 14 条场景 0 FAIL（矩阵**不要**紧跟 `selftest-heap` 跑，见既定教训）；矩阵；182/182 ×2；`seq-notes` / `fm1-sync` / `fm1-state` / `knob` / `state` host 测试；人眼对照 `third_party/sloop-fm1-go/screenshots/3.png`（本机调色板为 MONO/橙，只比布局）。
- [ ] Commit: `test(scripts): 以卷帘重写 step_edit 场景`、`docs(dev): …`、`docs(AGENTS.md): …`。

### Task 10：评审、收口与合并

- [ ] 计划评审 → 修复轮 → 复审；合并前 `dev` 无新提交则直接合，否则先 rebase 重跑门禁；合回 `dev` + push；合并后门禁（构建 / 烧录 / 启动日志 / `seq` / `sync`）；收口小结进 `closeout-phase5d`；烧录合并版。

## Self-Review 检查点

- 规格覆盖：卷帘（Task 4/6）、步编辑对话框（Task 8）、八度 DI-53（Task 7）、transport/section/chain/song 映射（Task 5）、退役 STEP + `step_edit.sh` 迁移（Task 3/9）、RELOAD 后 SEND 确认（Task 5）——均有任务。
- 依赖顺序：Task 1 → 2 → 3（预算）→ 4 → 5（op 8 供 Task 6 的 ±12）→ 6 → 7 → 8 → 9 → 10；类型与名字在任务间一致（`seq_notes_*`、`CMD_STEP_WRITE`、`fm1_sync_step_write_requests`、`SEQ_DLG_*`）。
- Review Focus 五条各落在 Task 1 / 2 / 6 / 8 的测试里。
