# 5D-1a 证据（2026-12-05）

## Task 1：拖动/长按注入原语与步数据读口

分支 `feat/phase5d1a`（Task 0 的 DI-84 已入库）。固件 = 本提交；Tab5 `/dev/ttyACM0`，FM-1 已接，本任务对 FM-1 只读。

## 交付
- `ui.c`：`sloop_ui_test_drag(x1,y1,x2,y2,steps)` / `sloop_ui_test_lpress(x,y,ms)`——与 `UI CLICK` 同源的临时 indev；拖动 = 按下 → 分步移动 → 松开；长按 = 按下 → 等 LVGL 时钟走满 ms → 同点松开；坐标经同一旋转反算。
- console：`UI DRAG x1 y1 x2 y2 [steps]` / `UI LPRESS x y [ms]`，回显 `… ok`；参数越界回用法（非零）。
- `view.{h,c}`：步数据读口 `sloop_ui_step/_micro/_fill/_locks/_steps_valid/_seq_len`（LOCAL 取本地 seq；COMPANION 取 5D-0 的步数据源，仅已装载的选中轨）。
- `inject.py`：`ui_drag/ui_lpress` helper；`snapshot-selftest.py` 参数校验用例。

## 门禁
| 门禁 | 结果 |
|---|---|
| 构建两遍 | 0 警告 |
| knob/state/host/fm1-state/fm1-sync/fm1-ctrl/usb-fm1/editor-proto/sound | 全 rc 0 |
| snapshot/matrix/soak/fm1-smoke 自测 | rc 0 |
| 设备健全性（`task-1-device-sanity.txt`） | 长按 Device 模式按钮 600ms ⇒ `ok` 且切换（LVGL 长按后松手仍发 CLICKED，符合预期）；从按钮拖到空白 ⇒ `ok` 不切换；空白长按 ⇒ 不改状态；四种越界参数 ⇒ 用法 |
| `device.sh` | 0 FAIL |
| `sync.sh` | 0 FAIL（操作员待办段不计入） |

## Task 2：Sequencer 页骨架（控制条 + 鼓格自绘层，只读）

固件 = `59f6cfd`（`532081e` 页骨架 → `e5ef16a` 注入崩溃修复 → `59f6cfd` est 校准；`3e2c42a` 只改脚本）。Tab5 `/dev/ttyACM0`，FM-1 已接，本任务对 FM-1 **只读**（COMPANION 帧只切模式读步数据源，不发编辑）。工作工程入口 == 出口 `LIVEHASH B9C94F61`（每个脚本自证）。

### 交付
- `page_seq.{h,c}`：四个无样式自绘 `lv_obj`（控制条 / lane 名列 / 横滚容器 / 网格），`APP_PAGE_SEQUENCER`=20、页名 `seq`、子签 `SEQ`（SEQ 组 = SEQ/STEP/TRANSPORT）。Task 2 只读：`page_seq_tap` 恒 miss。
- 布局：控制条 y∈[0,68)，`LIVE` x=368 宽 88 / `CLEAR` 96 / `FIT` 72 / `-12` `+12` 各 64（禁用态），状态行右贴 x≥900；lane 列 64、表头 26、格宽 Fit 64、行高 34；播放头 = `step_pos % LEN`（走带中）。

### 门禁
| 门禁 | 结果 |
|---|---|
| 构建（`task-2-build{1..6}.log`） | 6 次全 rc 0、0 警告（`532081e` 两遍、est 校准、修复、终态两遍） |
| 烧录（`task-2-flash{1,2,3}.log`） | 3 × `Hash of data verified` |
| host（`task-2-host-gates.log`、`task-2-knob-test.log`、`task-2-state-test.log`） | host/seq/state/knob/sound/synth/editor-proto/usb-fm1/fm1-ctrl/fm1-state/fm1-sync + screenshot/sample_upload/gen_settings_fixture/matrix/soak/fm1-smoke/snapshot 自测，全 rc 0（knob 16/16：15 页、SEQ 三成员、SYNTH→SEQ 与 SEQ→SAMPLE/DSYN/FM6P 账面成立；state 57/57：页 id 20） |
| est 实测与校准（`task-2-pairs-raw.log`、nav ⑩ 的构建日志） | SEQ 页 delta **896–1,024B**、构建 2–4ms（组切换 6–7ms）⇒ est **1,536**（上沿 +10% 上取整到 512；开工值 2,048 → 校准后只降不升） |
| 有序对（源组全建 → 目标首建后池剩余） | SYNTH→SEQ 30,352–31,968；**nav ⑩ 全矩阵 72/72 组对全部目标页 ≥4,096，最紧 SEQ→FILE 5,764B**（`task-2-local-nav-stdout.log`）；单测读数：SEQ（三页）→PRESETS 5,604 / SONG 6,444 / FM6P 10,740 / DSYN 11,480 / SAMPLE 13,480 / STEP 25,628–25,976 / PLAY 15,396 |
| 截屏 + 像素（`task-2-seq-stdout.log` 177 PASS / 0 FAIL；`task-2-seq-*.png` 六帧） | 合成轨：音符数带 + `PIANO ROLL IN 5D-1B` 占位（墨点 x 520–824、y 256–272）、lane 列空；鼓轨停止态：KICK S1 NORM（轨色 80% ⇒ (184,88,24)）、SNARE S5/S9 与 CLAP S15 HARD (224,104,24)、HAT S3/S7 GHOST + ratchet 竖线、HAT S11 SOFT、格间缝/底缘页面底色、四组交替底、lane 名 KICK…BELL、步号 1/5/9/13 强调色；走带中：播放头列表头强调填充 + 背景色步号、整列强调 20%（空格 (24,32,32)→(64,64,40)）、邻列无着色；LEN 64：视口 19 列、状态行 `LEN 64`；`UI DRAG 1100 420 260 420 12` ⇒ 横滚 **840px**（CLAP 亮格落到 x=121）、lane 列不动；COMPANION：FM-1 选中轨的步带只读渲染；`TAP` 四点恒 `miss … page=20`、STATE/ENG 不变 |
| 截屏矩阵（`task-2-matrix-seq.log`） | `--pages seq`：`seq default` 8 锚点全中，LIVEHASH 不变 |
| 注入原语回归 | LOCAL `nav` **566/0**（15 页轮转、SEQ 组三页 `UI SUB 0..2`/`UI SUB 3` 越界、`lvgl_stack_free` 4,716B）、`sound` **425/0**、`mixer` **304/0**、`device` **144/0**；四条 runner 级 LIVEHASH 入口==出口 `B9C94F61`，崩溃签名 0 |

### 修复：`UI DRAG` 滚动后的释放后使用（`e5ef16a`）
- 现象：全流程里 `UI DRAG` 横滚后设备偶发重启（`task-2-shots-{3,5}-fail.log`）；定位复现 = SEQ 组三页驻留 + 鼓轨 LEN 64 + 横滚拖动 ⇒ **8/8 重启**（`task-2-drag-repro-before-fix.log`），单页驻留 0/12（`task-2-drag-repro-singlepage.log`、`-loop-scr.log`：释放块未被复用时潜伏）。
- panic（`task-2-panic-stdout.log`、`-raw.log`，此前被主机侧 `reset_input_buffer` 冲掉）：`Core 1 Guru Meditation Error: Load access fault`，MEPC `lv_obj_is_scroll_momentum` ← `lv_indev_scroll_throw_handler` ← `indev_scroll_throw_anim_cb` ← LVGL 定时器。
- 根因：`inj_close` 直接 `lv_indev_delete` 临时 indev；拖动滚动了 LVGL 原生可滚对象时，松手起的滚动惯性动画以该 indev 为 var，`lv_indev_delete`/`lv_indev_reset` 都不取消 ⇒ 下一拍读已释放内存。修复 = 删 indev 前 `lv_anim_delete(indev, NULL)`。修后同一复现 **0/8**（`task-2-drag-repro-after-fix.log`）。物理触摸的常驻 indev 不受影响。
- 附带观察：修前崩溃重启后的 boot 里 `UI MEM lvgl_stack_free=570B`（同一命令序在正常 boot 为 5,660B、修后 8 轮 5,660–5,708B、nav 全场景 4,716B）；修后未再出现，未定性。

### 未做 / 留给后续
- PNG 的人眼目检：本会话无图像查看能力，只有像素探针 + 文本化格图（README 结论均来自探针）；全矩阵（含 `seq default` 之外的鼓格态条目）留 Task 5。
- `transport` / `sys` / `params` / `song` / `sequence` / `synth` / `step_edit` / `store` / `sync` 的页表机械改动（`3e2c42a`）未经设备验证。
- 鼓格手势 / 控制条按钮 / Now-Late 切换：Task 3、Task 4。


## Task 3：鼓格手势与键盘（LOCAL 编辑；COMPANION 惰性）

固件 = `3dd5f1a`（+ `75c8070` 只改脚本）。Tab5 `/dev/ttyACM0`，FM-1 已接（选中轨 T3），本任务对 FM-1 **只读**（COMPANION 段只切模式、读快照；写前/事后各一次 `fm1_capture` 逐项比对）。工作工程入口 == 出口 `LIVEHASH B9C94F61`（脚本自证：诊断槽 3 快照 → 收口 LOAD → 擦槽；autosave 场景内关、收口回入口值；调色板入口归一 MONO 后还原）。

### 交付
- 命中模型 `seq_hit`（`page_seq.c`）：布局宏 + 横滚容器 `scroll_x` 反算 (step, lane)；表头 / 鼓轨的格 / lane 名；合成轨格、控制条、LEN 外 ⇒ miss。
- 手势（网格对象的 LVGL 事件 `grid_event_cb`）：点格 = 切换（一条 `CMD_DRUM_STEP_WRITE` 读-改-写，开 ⇒ lvl=NORM/rat=x1）；点表头 = 选中步；长按（400ms）亮格 + 上下拖 = 力度 4 档（30px/档，GHOST→SOFT→NORM→HARD，上拖加档，换档才写）；长按空格 = 拖画（进入新格即置 on，不插值不擦）；长按手势期间容器不滚；长按前的普通拖动 = 横滚；长按不动 = 不改也不是点击。
- 状态行提示 `STEP n <lane> <ON|OFF|力度>` / `NOT AVAILABLE IN COMPANION`（≈2.4s，错误色）；console `TAP` 回显 `hint="…"`、`KEY` 回显 `seq="…"` 同源。
- 键盘：←/→ 步（0..LEN−1 环绕）、↑/↓ lane（0..15 环绕）、ENTER 切换光标格；表头选中底 + 光标 2px 白描边 + 被带出视口时容器跟随滚。
- `UI DRAG … [steps [hold]]`：hold ≥ 400 ⇒ 长按起手再拖；`inject.ui_drag(…, hold=)`。
- `view.c` 整轨读口 `sloop_ui_steps()`（每拍 1 次整轨读，不是 64 次单步读）；`sloop_state` 窄读 `state_read_seq_status()`。

### 门禁
| 门禁 | 结果 |
|---|---|
| 构建（`task-3-build{1,2}.log`） | 2 次 rc 0、0 警告 |
| 烧录（`task-3-flash5.log`） | `Hash of data verified` ×3 |
| host（`task-3-host-gates.log`） | host / seq / state 57 / knob 16 / sound 4 / synth / editor-proto 25 / usb-fm1 5+12 / fm1-ctrl 19 / fm1-state / fm1-sync 全 rc 0；`snapshot-selftest.py`（含 `ui_drag(hold=)` 用例）rc 0；`screenshot_matrix.py --selftest` rc 0 |
| 设备手势与键盘（`task-3-device.py` → `task-3-device-stdout.log`、`task-3-device.transcript.log`） | **138 PASS / 0 FAIL**：① TAP 格 S1 KICK 开/关（回显 `-> SEQ drum step=1 lane=1 bit=1 CMD_DRUM_STEP_WRITE mask=0x0001 hint="STEP 1 KICK ON"`，真值 `SEQ DSTEP 0` on=0001 lvl=0 rat=0，`seq_status=1`）；② `UI CLICK`（物理触摸 CLICKED 链）S2 开/关；③ 表头 → `SEQ header step=4`、lane 名 → `SEQ lane=3`（不写引擎）；键盘 ↓/↑/←/→ 的 `KEY … seq="STEP n <lane> …"`、ENTER 开/关（真值 `SEQ DSTEP 3` on=0008）、步环绕到 16、lane 环绕到 BELL；④ 拖画 `UI DRAG 352 319 480 319 6 450`（长按 S5 HAT 拖到 S7）⇒ S5/S6/S7 HAT on、没进入的 S8 不写；回拖不擦；⑤ 力度（长按 S5 HAT）：上 30 ⇒ HARD、下 60 ⇒ SOFT、下 30 ⇒ GHOST、再下 90 仍 GHOST（钳位）、上 10 不换档、上 90 ⇒ HARD；on/rat 不动；S6 下 60 ⇒ GHOST、S7 下 30 ⇒ SOFT；⑥ `UI LPRESS` 亮格 600ms 不动 ⇒ 不变；空格 ⇒ 只首格置 on；⑦ 截屏 `task-3-taps.png`：NORM (184,88,24)、HARD (224,104,24)、空格 (24,32,32)、选中表头 (40,52,64) vs 普通表头 (24,32,32)、光标格上缘 (240,244,248)、状态行提示墨点 342 px、错误色 0 px；⑧ LEN 64：普通拖动 `UI DRAG 1100 420 260 420 12` ⇒ 64 步逐字节不变；滚 840px 后 `TAP 504 251` ⇒ `SEQ drum step=21 lane=3`（真值步 21 on=0014）、只改这一步；→ ×19 把光标带到步 20 ⇒ 容器滚 64px（随后 `TAP 96 183` 落在步 2 而不是步 1）；⑨ 截屏 `task-3-levels.png`：HARD (224,104,24) / GHOST (96,52,24) / SOFT (136,68,24) / NORM (184,88,24) 四档各一探针；⑩ COMPANION（FM-1 在合成轨 T3）：格上 TAP/`UI CLICK`/ENTER/`UI LPRESS`/长按拖动后本地 64 步逐字节不变，`SYNC STATS enqueued` 不变、`FM1 EVENTS` changed/reload/step_changed 不变，截屏 `task-3-companion.png`，回 LOCAL 后 `fm1_diff` == 事前捕获（`task-3-fm1-pre.txt`） |
| 每拍整轨读开销（`task-3-tickcost.log`，临时探针 `task-3-tickcost-probe.c`，未提交） | LOCAL 鼓轨 LEN 64：**643 → 133 µs/拍**（min 562 → 122）；LEN 16：154 → 同量级；COMPANION 合成轨 LEN 16：**351–493 → 50 µs/拍**。空闲拍仍读（REC / 设备 push 会改步，没有版本号可比），≈0.4–0.5% 单核 |
| LOCAL 回归（`task-3-local-*-stdout.log` / `.transcript.log`） | `nav` **565/0**（72/72 有序对 ≥4,096，最紧 SEQ→FILE **5,508B**、SEQ→SONG 6,288B；本页零新增 LVGL 对象，est 仍 1,536）、`mixer` **303/0**、`step_edit` **330/0**（鼓 lane 段仍绿）；`sound` 首跑 **423/1**——⑪ 10 次 SOUND↔STEP 往返后 `pool_free` 40920 → 40756（Δ=−164B，判据 |Δ| ≤128B），按 DI-71/DI-72「记录不隐藏 + 同顺序复跑一次、阈值不放宽」复跑 **424/0**（`task-3-local-sound-rerun-stdout.log`）；四条 + 复跑的 LIVEHASH 入口==出口 `B9C94F61`，transcript 崩溃签名 0 |
| 复跑后重跑一遍设备手势脚本 | 未做（回归在最终固件上先跑；手势脚本的结果来自同一固件 `3dd5f1a` 之前的一次烧录，源码只差 `page_seq.h` 的一行注释） |

### 未做 / 留给后续
- **COMPANION 下鼓轨格的 `ERR rejected` + 提示没在设备上走到**：FM-1 停在合成轨 T3，SEQ 页在 COMPANION 显示的是设备选中轨（合成轨 ⇒ 格没有手势，TAP = miss）；把它切到鼓轨要向 FM-1 发 TRACK 27，本任务对 FM-1 只读。同一拒绝机制（`state_apply` 回 false、`edit_rejected=1`）是 `sync.sh` ⑥ 在旧 STEP 页上证明过的那条；鼓轨分支的回显/提示文本由 Task 4 的设备验证覆盖。
- **PNG 人眼目检未做**（会话无图像查看能力）：三帧只有像素探针结论，主控/评审请看 `task-3-{taps,levels,companion}.png`。
- 真手指的触摸手感（长按 400ms、16px 移动阈、30px/档）未由人试；`UI DRAG/LPRESS` 只证明 LVGL 事件链与状态机。
- 整 lane 拖动、ratchet、捏合缩放、控制条按钮：5D-1b / Task 4。读-改-写与实时录音的窗口：DI-85。
- `seq.sh` 全场景与矩阵的鼓格态条目：Task 5。`UI` 用法行里仍没列 `seq/device`（5B-3 起就缺，未改）。

## Task 4：两模式映射 + Now/Late/SEND（2026-12-05，首次向 FM-1 写步数据）

**写前捕获**：`task-4-fm1-orig-<时间戳>.txt`（每轮一份，含四轨 `FM1 STEPDUMP` ×64、`SYNC STEPS`、micro/fill/锁、参数/电平/LIVE/选中轨）；收口经 companion 执行端还原并逐项核对（脚本 `finally` 中执行）。

**设备核对**（`task-4-device.py`；真值 = `FM1 DRUMSTEP/STEPDUMP` 直接读数）：
- run1–run5：脚本自身问题（回显行尾 `\r\n`、步行前缀不统一、`re` 转义、选格扫描），每次均在 `finally` 中还原 FM-1。
- run6：163 PASS / 3 FAIL——3 条均为 KEY 回显跨读窗口被截在提示符上的偶发失配（transcript 中回显正确）。
- **run7（清洁复跑）：166 PASS / 0 FAIL，rc 0**；收口 FM-1 四轨步/extras + 参数/电平/mute·solo/选中轨 == 捕获，`SYNC MODE local`，LIVEHASH 入口==出口。

读数要点：③ 点格 ⇒ 1 条 DRUM_STEP 入队并回执，直接读 == 期望；拖画 3 格 ⇒ 3 条（coalesced +0）；力度 NORM→HARD；自源写不推 STEP_CHANGED；④ micro/fill/lock 各 1 条、读回一致；⑤ PLAY/STOP ⇒ `SYNC LIVE playing` 跟随；⑥ Store 下点格只进草稿（不入队、FM-1 不变）⇒ **SEND ⇒ 正好 64 条** ⇒ FM-1 == 草稿；⑦ 对话框 CANCEL（触摸/键盘）/DISCARD/SEND ALL 三选项；⑧ CLEAR 两段式（Now +16、Store 只清草稿）；⑩ 旧 STEP 页在联动下仍被拒（`sync ⑥` 不变量）。

**host**：fm1-sync 30/30（ASan/UBSan 0 报告）、fm1-state 25/25（草稿仓）、state 61/61；变异 20/20 被杀；其余全绿；构建两遍 0 警告。
**LOCAL 回归**：nav 0 FAIL、step_edit 0 FAIL、sync 0 FAIL（操作员待办不计）；`sound` 423/1（⑪ Δ−152B）与 `mixer` 303/1（⑧ Δ−144B）为 DI-71/72 池漂移，读数保留，同序重跑并入 Task 5 全量。
**延后**：合成轨 TRACK_STEP 写未在设备上执行（本片无 UI 入口，host 覆盖）；整 lane 拖动/ratchet/−12+12/选择模式 → 5D-1b；DI-86（载荷池 64 块 = SEND 一组）、DI-87（联动下合成步语义三处出入 + SPAN/MOVE/COPY 未映射）。PNG 仅像素探针，人眼目检待做。

## Task 5：`seq.sh` 场景、全量回归与矩阵（2026-12-04/05）

**交付**：`run_seq` + `scripts/inject/seq.sh`（第 14 条场景；段 ⓪–⑦：入口与 FM-1 步级写前捕获、页结构与池、LOCAL 鼓格点/表头/lane/拖画/力度/键盘/滚动/CLEAR/FIT、COMPANION 鼓格同上 + micro/fill 立即下发 + PLAY/STOP、Store 草稿与 SEND 正好 64 条 + 对话框三选项、未映射命令拒绝、截屏锚点、FM-1 还原与 runner LIVEHASH）；稳健的 `key()` 等待（KEY 回显跨读窗口时 ≤0.5s 续读）；矩阵新增 `seq drum` 条目（`seq` 页 2 条目 15 锚点）；参考文档（console/脚本/门禁/组件现状）；`song` ⑩b 对 SEQ 组子签的期望更正（Task 2 改组后首次全量回归暴露）。

**全量回归**（硬复位 + 30s，`sound` 先；`task-5-reg-*`）：
| 轮 | 结果 |
|---|---|
| 首轮 | 14 条中 11 条 0 FAIL；`seq` 252/2（① 池往返单次最大下降 136B > 128B，DI-71/72 同族）；`song` 351/3（⑩b 陈旧期望，已修）；`sync` 139/7（见下） |
| FM-1 基线 | `sync` 的 7 条失败根因：**FM-1 在本任务之前就处于脏状态**（T0 engine=5 preset=3 BPM=89、T1 mute+solo = 一次被中断的 `sync.sh` 留下的 ②/④ 编辑）；用 19:42 的干净捕获经执行端还原并逐项核对（`task-5-fm1-baseline-restore-*`，21 PASS / 0 FAIL） |
| 同序重跑（`task-5-reg2-*`） | `sound` 425/0、`seq` 257/0、`sync` 148/0、`song` 355/0，runner LIVEHASH 入口==出口 |
| heap | 182/182 ×2（`task-5-heap-*`） |
| 全矩阵 | 首次在 heap 之后被启动守卫中止（`reboot discarded unsaved edits`：heap 把 live 引擎留在出厂默认，硬复位后回到 autosave —— 已知行为，`task-5-matrix-stdout-abort-after-heap.log`）；硬复位 + 30s 后重跑 **29 条目 PASS + 1 SKIP（`device-no-link`）**（`task-5-matrix-*`，10 张联系表） |

**未验证 / 待办**：`device-no-link` 条目（需拔线）；`STEP_CHANGED` 单步刷新（需在 FM-1 上录音/编辑）；PNG 仅像素探针，人眼目检待做。

## 切片评审修复（2026-12-05，`rev-*`）

**范围**：5D-1a 切片评审（agent-377）的 I1 + M1–M9。固件 = `f89ce0c`（sloop_state）→ `43dd20b`（fm1_sync）→ `550b165`（fm1_state）→ `5f02c89`（`firmware/main`：设备上烧的就是这一版）→ `0f32cab`（sloop_ui：模态闸改到 `dispatch` 顶部后的终态，**设备验证与本文全部读数均基于这一版**）；脚本 = `2ff9308` + `2a8ad29`。Tab5 `/dev/ttyACM0`，FM-1 已接；对 FM-1 的步数据只在 `seq.sh` 内经执行端写（写前捕获 + 收口逐项核对）。

**改动**：
- I1 锁序环：`on_sync_result`（持 `fm1_ctrl` 互斥量）不再取状态锁；锁写回执的设备侧结果经 `fm1_sync_lock_rc_status`（纯函数）存原子槽，`link_provider` 每拍经 `state_link_t.seq_status_rc` 在状态锁内交付、状态层写进 `seq_status` 后清零。`state_set_seq_status` 删除（唯一调用方就是回调）。rc 0 也交付 OK（状态收敛到最后一份回执）。
- M1：步 / 鼓步 / micro / fill 写的失败回执 ⇒ `fm1_state_task_step_refresh(req->id)`（置 `s_trig.pending` 该步位，走既有单步 + extras 重读）。
- M2：`fm1_draft_clear` 播种后 0 步被清 ⇒ 丢弃草稿（空图案的 Late CLEAR 不留幻影）。
- M3：Sequencer 页鼓格被拒（err=9）提示改 `STEP EDIT: NOT SENT` / `STEP EDIT: FM-1 NOT CONNECTED`。
- M4：对话框对键盘模态（`dispatch` 顶部：按下沿除 ←/→、ENTER、esc= CANCEL、页签外一律吞）；`page_seq_update` 在 `!sloop_ui_seq_late()` 时关闭；`seq_dialog_choose` 在 COMPANION 之外回 `SEQ_BAR_LOCAL`。
- M5：SEND ALL 部分失败点名剩余轨（`SEND ALL: TRACK a,b NOT SENT`）。
- M6：`state_apply_local_based` 的音序命令拒绝时 `seq_status = BLOCKED`；`sync` ⑥ 标签改口。
- M7/M8：seq 还原说明改口；`inject.key()` 松开沿回显行尾锚定。
- M9：AGENTS §5.3 页名表补 `seq`（32,628 → **32,632 B**，上限 32,768）。

**门禁**：
| 门禁 | 结果 |
|---|---|
| 构建（`rev-build1.log` / `rev-build2.log`） | 改动的 8 个 TU 重编译 0 警告；第二遍 0 警告；均 rc 0 |
| host（`rev-host-gates.log`、`rev-host-test.log`） | state **62**/62、fm1-state **26**/26、fm1-sync **31**/31、fm1-ctrl 19/19、editor-proto 25/25、usb-fm1 5+12=17、knob 16、sound 4、seq、synth、host **182** golden（0 changed）——全 rc 0 |
| 离线自测（`rev-selftests.log`） | screenshot / sample_upload / gen_settings_fixture / screenshot_matrix / soak-selftest / fm1-smoke / inject snapshot 全 rc 0 |
| 烧录（`rev-flash.log`） | `Hash of data verified` ×3；之后硬复位 + 30s 再跑场景 |
| `seq.sh`（`rev-seq-stdout.log`、`rev-seq.transcript.log`、`rev-seq-fm1-orig.txt`、`rev-seq-*.png`） | **270 PASS / 0 FAIL**，rc 0。新增断言全过：③ 旧 STEP 页鼓格 TAP ⇒ `-> STEP drum step=0 lane=0 ERR blocked mask=0x0000`、不入队；④c 键盘模态——SEL+1 / 空格 / Sym+enter 十条 `KEY` 只回显不动作，`sel 3→3 playing=0`、仍 `companion`、`enqueued` 不变、草稿 `mask=0x08` 不变。收口：FM-1 鼓轨 + 四轨 STEPDUMP + 参数 / 电平 / mute·solo / 选中轨 == 写前捕获；LIVEHASH 入口==出口 `9A0B1FBD`。5 帧 PNG 的像素锚点全中 |
| `seq.sh` 首跑（`rev-seq-run1-fail.transcript.log`） | 269/1：唯一 FAIL 是新加断言按 SEQUENCER 页口径写了 `step=1 lane=1`，旧 STEP 页回显 0 起——脚本期望错（固件回显正确），`2a8ad29` 改正后重跑即上一行 |
| `sync.sh`（`rev-sync-stdout.log`、`rev-sync.transcript.log`、`rev-sync-fm1-orig.txt`、`rev-sync-*.png`） | 硬复位后 **147 PASS / 0 FAIL**，rc 0（3 段操作员待办 WAITING_OPERATOR，不计）。⑥ 新标签通过：`local_based 入口被拒、不入队（ADR-014 A.3）：enqueued 21→21`；⑨ FM-1 逐项还原 == 捕获；LIVEHASH 入口==出口 |
| `sync.sh` 前两跑（见下「异常」） | 跑 1（紧接 `seq.sh` 同一次开机）146/1：`② 无超时/丢弃 timed_out=1`——计数是开机累计：该超时发生在 `seq.sh` ⑦ 还原的写请求里（`rev-seq.transcript.log` 末尾 `enqueued=316 … timed_out=1 retried=1 results_fail=0`，首试超时、重试成功），本场景内没有新的超时，⑥ 等其余全过；跑 2（干净开机）140/1：⑨ 还原中 `FM1 TRACKDUMP 0` 回 `ERR timeout`，**还原中断** |
| FM-1 基线还原（`rev-fm1-restore.py`、`rev-fm1-restore-20261205-010228.log`） | 跑 2 中断后 FM-1 留有 8 项差异（T1 mute+P40、T3 电平 114、G0 89、G1 5、选中轨 0）；按 `rev-sync-run2-fm1-orig.txt` 用场景自己的 `sync_restore_fm1`（经执行端写参数，不写步）还原 ⇒ **0 项不符**；跑 3 的写前捕获头与 00:49 / 00:58 两份逐字相同（sel=2、T0 0/15、BPM 82、DRLVL 99、mix 64/104/104/99、mute/solo 0） |
| `nav.sh`（`rev-nav-stdout.log`、`rev-nav.transcript.log`） | **565 PASS / 0 FAIL**，rc 0（与 Task 2–5 的读数同） |
| `sound.sh`（`rev-sound-stdout.log`、`rev-sound.transcript.log`） | **424 PASS / 0 FAIL**，rc 0；LIVEHASH 入口==出口 `60105A82`（见下「工作工程」）。首次尝试被主机的工具时限在场景中途终止（不是场景失败）：`sound.sh` 不关 autosave，中途的编辑已落盘——见下 |
| 截屏矩阵 `--pages seq`（`rev-matrix-seq-stdout.log`、`rev-matrix-seq-{default,drum}.png`、`rev-matrix-sheet-*.png`、`rev-matrix-seq.csv`） | **2 条目 / 15 锚点全中**，PNG 2/2 解码 1280×720、每条目后 LIVEHASH 不变、起点还原（选轨 / 步窗 / 页 / palette / autosave），rc 0；62 PASS / 0 FAIL |

**异常与归因**：两次 FM-1 请求超时都不在本次改动的路径上（`results_fail` 全程 0，M1 的重读只在失败回执后触发；两次超时分别发生在 `seq.sh` ⑦ 还原的一条步写〔被 fm1_ctrl 重试救回〕与 sync ⑨ 的控制台只读 `FM1 TRACKDUMP`〔紧随预置还原触发的设备 RELOAD，控制台路径没有重试〕）。同一固件硬复位后跑 3 全绿。**未定性**：这是既有的时序脆弱（RELOAD 后立即读 + 工作壳初载并发），不是本次引入；按规则两次失败读数与还原证据均留档。若复现，应给控制台 `FM1` 读在 RELOAD 后加重试或延后——未登记 DI（证据不足）。

**Tab5 工作工程**：`sound.sh` 第一次尝试被主机工具时限（900s）中途终止，场景自己的收口没有跑。它不关 autosave，当时的编辑（T0 引擎被选择器测试换成 10/PHYS）已落盘 ⇒ 之后的工作工程 LIVEHASH 从 `9A0B1FBD` 变成 `60105A82`（第二次 `sound.sh` 与矩阵都在新基线上自证入口==出口）。对照 Task 5 矩阵记录的起点（`9A0B1FBD` = T0 8/0、T1 0/0、T2 4/5、T3 0/0）把轨 0 设回 `ENG TRACK 0 8 0` ⇒ `LIVEHASH 9A0B1FBD`（整工程哈希逐位回到终止前的基线；`STORE STATS autosave_hash=9A0B1FBD` 已重新落盘）。读数：`rev-working-project-check-{1,2,3}.transcript.log`、`rev-console.py`（只读查询 + 这一条 `ENG TRACK`）。教训：长场景须用不禁用超时的后台任务跑完，中断后先核对 `LIVEHASH`。

**未验证 / 留给后续**：PNG 只有像素探针，本会话无图像查看能力，人眼目检待做；M5 的 SEND ALL 部分失败（DI-86：两轨草稿、载荷池被占）与 M4 的「Sym+enter 后下一拍关闭对话框」只有 host/代码路径证据，没有设备复现用例（前者要制造池占用，后者被模态闸挡在前面）；M1 的失败回执重读需要制造一次失败回执（拔线 / 超时），未在设备上触发。
