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

