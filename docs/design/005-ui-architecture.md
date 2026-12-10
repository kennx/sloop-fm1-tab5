# ADR-005: 独立模式 UI 架构 — LVGL 原生 1280×720 多屏 + AppState 状态层

> 状态：已接受（阶段 3，D3/D2 形式化）｜ 日期：2026-11-20
> 关联：`docs/superpowers/specs/2026-11-20-phase3-mvp-ui-design.md`

## 背景

独立模式需在 5″ 1280×720 触屏上呈现 SLOOP 的层式操作模型。上游 UI 为 240×240 单色（ui.c 等 11 文件），无法直接复用；引擎（sloop_core）目前只写不读。

## 选项

| 选项 | 评估 |
|---|---|
| **A. LVGL 原生 1280×720 多屏 + AppState 状态层（采纳）** | LVGL/esp_lvgl_port 已在（阶段 1）；原生分辨率清晰、触控目标尺寸合理；状态层纯 C 可 host 单测，阶段 5 远程会话可替换执行端 |
| B. 单 canvas 自绘 | 控件/主题/滚动全自写，成本高，无收益 |
| C. 240×240 放大兼容 | 模糊、浪费 5″ 屏、触控目标过小；且仍需重排层页 |

## 决策

A。UI 组件 `sloop_ui`（LVGL 四屏 + 页签 + InputManager）；状态组件 `sloop_state`（AppState + EditCmd，无 LVGL 依赖）；引擎补只读快照与全量步读写接口（spec §3.1）。渲染 = AppState 副本的纯函数式刷新（脏检查）。物理触摸经 LVGL 控件回调发 EditCmd；注入 `TAP` 走各屏 hit-test 表 → 同一 EditCmd（EditCmd 层等价，非原始指针事件）。

## 落地状态（2026-11-20，阶段 3 Task 4 / Task 5）

`sloop_ui` 组件已落地骨架：单容器屏 + 顶部页签 `PLAY|TRACKS|STEP|TRANSPORT`（页面注册表
`ui_page_t`，页对象首次访问时懒建、切页只改显隐，PLAY 启动即建——ADR-008）、30ms 定时器（`state_sync_from_engine` + 逐页脏检查）、`sloop_ui_switch_page()` 与
console `UI <page>`。全部 LVGL 调用走 `bsp_display_lock`（esp_lvgl_port 递归锁，页签回调/定时器已在
LVGL 任务上下文）；UI 启动失败回退 bring-up 测试图。idle 内部堆门禁实测 ≈120.0KB（≥60KB）。

四页均已落地（Task 4：PLAY/TRANSPORT；Task 5：TRACKS/STEP）：

- **TRACKS**：四轨卡片横排，轨主题色 outline 描边（选中 6px + 亮底，未选中 3px），卡内
  `TRACK n / ENG k PRE p / LEVEL v / MUTE x SOLO y` + 电平条；点击卡发 `CMD_SELECT_TRACK`
  （`cmd_select_track` 同时写 `selected_track` 与 `focus_track`）。
- **STEP**：4 行 × 步窗网格（列数 = `window_len` 1..16，列 c = 引擎绝对步 `window_start+c`；
  P4-0 Task 5），行=轨色；格「亮」=`state_step_is_on()`（n>0 且 time==NOTE，与状态层
  切换共用同一判定）；列号/顶栏 `STEP`/`WIN a..b` 用绝对步号，窗口外的格/列号隐藏（TAP 命不中）；
  播放头把绝对 `step_pos` 映射进窗口（窗口外不显示）；绝对步 ≥ 本轨 LEN 的格暗显。点格
  `state_set_focus()` + `CMD_TOGGLE_STEP`（绝对步号；**阶段 3 时点**鼓轨第 4 行只读，
  展示 `dstep[c].on` 窗口聚合，点击写状态行提示不发命令——P4-C Task 9 起鼓轨逐 lane
  可编辑，见本文末节）。
- **LVGL 内存纪律**：格/标签/卡片共用静态 `lv_style_t`（状态变化走 `lv_obj_replace_style` 换指针），
  卡片内文本合并；仍保留局部样式的只有四张卡的 `pad_all`、四条电平条（main/indicator）与顶栏/状态行
  两个单例标签，量级固定。这样把 64KB 内置 TLSF 池占用从首版的 ≈97%（文本重分配即可能失败）压到
  ≈68%；池扩容到 96KB 会撑爆内部 RAM（实测链接期 `.bss` 溢出），故不走改配置路线。`sloop_ui_start()`
  就绪行固定打印池占用，且该采样（`lv_mem_monitor`）在 `bsp_display_lock` 内执行——30ms 定时器此时
  已创建，无锁遍历 TLSF 池会读到撕裂的块结构。

## TAP hit-test 注入与等价性边界（2026-11-20，阶段 3 Task 7）

console `TAP <x> <y>` 走 `sloop_ui_input_tap()`：取当前页，按页内 hit-test 命中矩形，
执行**与控件事件回调相同的动作函数**。设计要点：

| 页 | 命中矩形来源 | 共同动作函数 | 等价 EditCmd |
|---|---|---|---|
| STEP | 建格同一组宏 `GRID_X0/Y0、CELL_W/H、CELL_STEP_X、ROW_PITCH` 现场推导（行/列各一次区间判定）；鼓行再加 4×4 lane 网格命中（`DRUM_GRID_X0/Y0`、`DRUM_LANE_PITCH`） | 合成轨：`step_activate(r,c)`（`cell_clicked_cb` 的唯一调用体）；鼓轨：`drum_toggle()`（控件回调经 `step_activate` 鼓分支进入，`TAP` 命中 lane 后直接调用同一函数） | 合成轨：`state_set_focus()` + `CMD_TOGGLE_STEP`；鼓轨：`state_set_focus(DRM)` + `CMD_DRUM_STEP_WRITE`（P4-C Task 9 起；不再是「只写状态行」） |
| MIXER | `page_mixer.c` 的布局宏：标题 `MIXER_TITLE_Y/H`、推子带 `MIXER_FADER_Y/H`（可见轨道 `MIXER_TRACK_*`）、按钮 `MIXER_BTN_Y/W/H/PITCH`；命中按「标题行 / 推子区 / 按钮行」三段 + 通道带 x（`MIXER_STRIP_X0/PITCH/W`） | `mixer_select(k)`（标题）/ `mixer_set_level(k, level_from_y(y))`（推子）/ `mixer_toggle(k, solo)`（MUTE/SOLO）/ `sloop_ui_mixer_edit()`（EDIT 未选中轨）；按钮间缝与已选中轨的 EDIT 回 miss | `CMD_SELECT_TRACK` / `CMD_SET_PARAM{P_LEVEL}` / `CMD_MUTE` / `CMD_SOLO` + 切 `sound`（5B-2 起取代 TRACKS 页，页 id 1） |
| TRANSPORT | 走带 4 项：静态表 `{x,y,w,h,kind,v}`（`TRANSPORT_*` 宏）；工具 18 项：`k_chips[]` 同一张表既建控件又做命中（几何/动作/初始文本的唯一来源） | `transport_play()` / `transport_stop()` / `transport_bpm_step(delta)` / `tr_action(act)`（P4-C Task 10；工具 chip 的所有动作） | `CMD_PLAY` / `CMD_STOP` / `CMD_SET_BPM`；工具：`CMD_REC_TOGGLE` / `CMD_FILL_CONTROL` / `CMD_STEP_EDIT` / `CMD_SET_MICRO` / `CMD_DRUM_STEP_WRITE`（鼓 lane LVL/RAT）/ `CMD_PATTERN` |
| PLAY | 无编辑控件（纯呈现 + 音符指示） | — | 恒 `TAP miss` |

**等价性声明（诚实边界）**：物理触摸 = LVGL hit-test → `LV_EVENT_CLICKED` → 回调；
`TAP` = 矩形表 → 同一动作函数。二者在 **EditCmd 层等价**（同一函数、同一 `state_apply`
命令序列、同一状态层/引擎落点），且"每页只有一个 EditCmd 发放点"可由源码核对（`CMD_*`
在各页源码中各出现一次，均在共同动作函数内）。**不声称原始指针事件等价**：按下/长按/
滑动、控件状态的视觉反馈（如按钮 pressed 态）与 LVGL 的事件派发时序不在 `TAP` 覆盖范围。
命中/未命中都可在 console 回显断言（命中打印动作与参数，未命中打印 `TAP miss x,y page=P`
并返回非零）；`sloop_ui_input_tap()` 另有独立的锁超时状态，console 打印
`TAP ERR lvgl_lock_timeout` 并返回非零——锁超时表示**未派发**，脚本不得把它当正常 miss。
`UI <page>` 同理：`sloop_ui_switch_page()` 返回 `ESP_ERR_TIMEOUT` 时 console 打印
`UI ERR lock_timeout`，页断言不会因「回显缺失」而假通过。`scripts/inject/` 三条场景脚本即以此对真机取证。

TAP 在 console 任务里取 `bsp_display_lock`（命中后会写状态行并立即刷新本页）；锁序
（LVGL → state → engine）与控件回调一致，无反转。落表外不写任何状态、不崩溃。

## 触摸准星的角色收敛（Task 7）

bring-up 的触摸十字准星画在 `lv_layer_top()`，会盖住生产页面并出现在截图里。新增
`app_display_touch_feedback_enable(bool)`：`sloop_ui_start()` 成功后由 `main.c` 关闭
（准星 + 坐标日志），UI 启动失败（回退测试图）时保持开启。DI-10 的幽灵按压属 indev
事件问题，不在本处修复——关闭的只是可视反馈。

## 阶段 4 容量决策（LVGL 池预算，2026-11-21 终审登记）

阶段 3 收口实测：四页静态创建一次后，64KB 内置 TLSF 池已用 **≈68%**（`sloop_ui_start()`
就绪行打印；对象/样式按上面「LVGL 内存纪律」共享）。池扩容到 96KB 会撑爆内部 RAM
（实测链接期 `.bss` 溢出），所以阶段 4 的页面增长必须先在下列方案里**作出决策**，
且必须在**第一个参数页（旋钮页）落地之前**完成——不能边加页面边试探池水位：

| 方案 | 要点 | 代价/风险 |
|---|---|---|
| A. 懒建 + 拆页（每页预算） | 页面对象按需创建、离页销毁；每页分配前检查 `lv_mem_monitor()` 剩余，超预算拒绝并记 ERROR | 切页有构建延迟（首帧）；焦点/滚动状态需随页保存 |
| B. 池扩容 | 把 `CONFIG_LV_MEM_SIZE_KILOBYTES` 提到 96KB+ | 阶段 3 已实测内部 RAM 链接溢出，须先找到内部 RAM 的其他减项 |
| C. 共享池化 | 控件/样式模板跨页复用（同构控件共用对象池） | 抽象成本高，页面差异大时收益低 |

决策产出物：一张「页面 × 对象/字节预算」表 + 选型理由（写回本节）。在此之前若临时加页，
须在 `sloop_ui_start()` 就绪行附池占用证据，并确认仍有余量。

**决策（2026-11-21，阶段 4 P4-0 Task 4）：选 A（懒建 + 每页预算），落地为 ADR-008。**

- 页面注册表 `ui_page_t` + `ui_page_register()`：页签由注册表派生；PLAY 启动即建
  （开机非空白），其余页首次进入时建、离页不销毁。
- 实测预算表（`UI MEM` 口径，池 free 减少量）：PLAY 2,492 / TRACKS 6,080 / STEP 21,760 /
  TRANSPORT 3,744 B（STEP 在 P4-0 Task 5 步窗后复测为 21,832 B，见 ADR-008 §3）；est_bytes 分别为 3,072 / 7,168 / 23,040 / 4,608（合计 37,888 B，
  < 池可用 63,120 B；STEP 在九页口径由 24,576→24,064→**23,040** 两次下调，见 ADR-008 §3/§5）。构建前 `free < est` 即拒绝。
- 失败可见：构建失败 → 删除半成品 + ERROR 日志 + 页面区错误状态条 +
  `UI ERR page_build <id>`（console），失败页下次访问重试；`UI FORCEFAIL <page>` 为验证注入。
- 池仍为 64KB（`CONFIG_LV_MEM_SIZE=65536`）；96KB 的 `.bss` 溢出结论不变，扩池路线不重启。
- 阶段 4 参数页沿用同一套：每页一个注册表条目 + 实测 est + `UI_BUILD_CHECK` 分配检查；
  Σ est 逼近池总量时必须先做设计决策（拆页/共享/驱逐），详见 ADR-008。


## 阶段 4 入口条件：16 步视窗抽象（2026-11-21 终审登记；同日 P4-0 Task 5 落地）

此前的 STEP 网格固定 16 列（`APP_STATE_STEPS`），快照只带前 16 列。阶段 4 一旦支持
bank/滚动或 LEN > 16 的编辑，必须**先**在状态层与快照引入一次 `{bank, window_start,
window_len}`，页面布局/hit-test/注入脚本都从它推导，再扩网格列数；禁止在页面里
各自再加一套列偏移。网格渲染须同时把列 ≥ 每轨 `len` 的格暗显（阶段 3 已落地该 dim
位，阶段 4 沿用同一判定）。

**落地（2026-11-21，P4-0 Task 5）**：此前「STEP 网格固定 16 列、快照只带前 16 列」的
状态已由步窗取代——快照仍是一次取 16 列，但基址由 `window_start` 给出（见下）。

- `step_window_t { uint8_t bank, window_start, window_len; }` 由 `sloop_state` 持有
  （UI 局部态，非引擎真值），默认 `{0,0,16}`；`CMD_SET_WINDOW{a=bank(冗余), b=start,
  v=len}` 写、`step_window()` 读。start 16 对齐、0..48（bank = start/16），len 1..16，
  focus_step 夹在窗口内。引擎步号**恒为绝对索引**（命令携带绝对值；`step_window_abs()`
  是「窗口列→绝对步」的唯一映射函数）。
- 快照的 `step[k][c]` / `dstep[c]` 是**窗口列投影**：`state_sync_from_engine` 调
  `sloop_core_read_window(window_start, &snap)`，一次引擎锁内取 16 列（每拍取锁次数
  仍为 1，不逐列 `read_step`）；`CMD_SET_WINDOW` 落窗时立即重取一份投影，避免下一拍
  之前显示旧 bank 的格。
- STEP 页列数 = `window_len`，窗口外的格与列号标签隐藏（TAP 命不中）；列号/顶栏
  `STEP`/`WIN a..b` 均用绝对步号；播放头把绝对 `step_pos` 映射进窗口，窗口外不显示
  （不留残留描边）；dim 仍按「绝对步 ≥ 本轨 LEN」判定。
- 注入几何由 `page_step.c` 的布局宏派生（`step_cell_xy`），列语义对齐 `STATE SNAP`
  的 `window_start/window_len`；console `UI WINDOW [<start> <len>]` 为落窗入口。
  `step_edit.sh`、`transport.sh` 与 `soak.py` 在进入 STEP 前归一到默认窗口（窗口是持久
  UI 状态；transport 的归窗在 P4-0 Task 5 修复轮补上）。

## 后果

- 阶段 4 全页面在此架构上扩展（页面路由+控件复用）；阶段 5 将 `state_apply` 的执行端换成 FM-1 会话即可复用 UI。
- 引擎保持单例+互斥；UI 输入路径的 input 任务已落地（`sloop_ui/src/input.c`：按 tick
  地板轮询 `tab5_kb_poll`——100Hz tick 下 10ms，见 ADR-006；优先级 4）；串口 `KEY <code> <down|up>` 与物理同入口，
  实测派发延迟（含 state_apply 与 PLAY 指示入队）均值 ≈0.51ms、note-on 最大 ≈1.37ms（note-off 最大 1.32ms；Task 6，见 verification-log）。端到端「键→发声」还含轮询（1 tick=10ms）与音频块（5.8ms），听感/手感的人测项按端到端口径复核（ADR-006）。切页走 `sloop_ui_request_page()` 邮箱（派发 22–72µs），输入路径不再等 LVGL 锁。
- 阶段 3 遗留的「选轨与逐轨 mute/solo 由状态层持有」特例已在阶段 4 P4-0 Task 1 删除：引擎落地 `sloop_core_select/set_mute/set_solo`（`song.sel`/`P_MUTE`/`song.solo`），`state_sync_from_engine` 整份取引擎真值、无例外；`STATE SNAP` 与 `ENG SNAP` 对这三类值同源，音频效果即上游 `trk_silent()` 口径（听感人测仍为外部门禁）。

## 导航信息架构（2026-11-21 P4-A 终审登记；P4-B 决策门）

> **已被 5F 取代，见 ADR-018**（`docs/design/018-shell-menu-single-page-scope.md`）：两行页签、
> 组/子签、组作用域生命周期与组有序对容量口径自 5F 起不再有效；TAP 等价性、懒建、est 门槛与
> 失败可见性继续有效。现行模型见文末「5F 现行模型」。

P4-A 把页签从 4 张扩到 9 张（PLAY/TRACKS/STEP/TRANSPORT + GLOBAL/FX/ANALOG/FM6/
SAMPLE），页签条已接近物理极限。**P4-B 在注册第 10 页之前必须先做一次导航信息
架构决策**——当时的池容量条目（已关闭，见下节）只门禁 LVGL 池容量，不覆盖页签宽度/
可发现性。

现状（2026-11-21，P4-A，实测/as-built）：

- 页签宽度 = `min(176, (1280 − 2×16 − 220 − 8×8) / N)`：N=9 时 **107px**，最后一张页签
  右端 x=1043；`TRANSPORT` 的 16pt 标签宽 101.6px（页签新建时 `pad_all=0`，剩 ~5px）。
- 右侧留给 `SLOOP` 标题（右对齐 −24）与层键提示（右对齐 −110）：提示标签盒
  x∈[1051,1170]（16pt，宽度 = 1170 − 页签右端 − 8），**宽度封顶**
  （`LV_LABEL_LONG_DOT`，文本右对齐）：单/双层键完整显示，四层键同按时以省略号
  收尾，绝不压到页签上。P4-A 修复轮之前是 20pt + 无宽度约束（与最后一张页签约
  30px 重叠），见该轮证据（`docs/dev/verify/4-p0-2026-11-21/task-11-reviewfix-*`）。
- **N=10 不可行**：`(1280−32−220−64)/10 = 95px < 101.6px`——`TRANSPORT` 标签已放不下，
  更不用说新增页名。因此第 10 页不是「改个数字」的事。

P4-B 的候选方向（决策时写入本节，选一个再动代码）：

1. **分组导航**：页签只保留组（如 PLAY/EDIT/FX/SYS），组内页用二次页签或页内切换；
2. **两行页签**（占用页面区高度，需重排所有页面布局）；
3. **溢出菜单**：前 N 页常驻 + 其余进 MENU 页（需要新的页面/焦点语义）；
4. **按上下文隐藏页签**（独立/联动模式不同页集）——会破坏「页签 = 全部页面」的
   可发现性，慎用。

在此之前：不得注册第 10 页、不得加宽页签、不得缩小页签字体（16pt 已是可读下限）。

> 上述禁令随 2026-11-21 的决策解除；本节保留为 P4-A 时点的历史记录（9 页实测数据见上），
> 新决策见下节。

### 导航决策（2026-11-21，P4-B Task 1 终审登记）

> **已被 5F 取代，见 ADR-018**：本节 1–5（组与子页、两行页签、组作用域生命周期、`TAB` 组序、
> 组有序对容量不变量）自 5F 起由「壳 + 页菜单 + 单页作用域」取代；以下保留为历史决策记录，
> 不再作为实施依据。

**决策：A（分组页签 + 组内子页签 + 组作用域页面生命周期）。** 依据 P4-B spec §3.3；
本决策同时关闭原「9 页参数页框架已达 LVGL 池容量天花板」延迟条目（条目要求「解决后删除；
方案选型先沉淀 ADR」——即本节）。选择理由：不改现有九页布局、不动页签条高度、不给
「第 10 页」加宽度墙，同时把池内存从「九页平铺 Σ」变成「基础占用 + 单组 Σ」
的确定预算；原条目记录的 LRU 驱逐/拆页/扩池三条方向均被否决（驱逐时机不可预测、拆页
牺牲同页信息密度、扩池已实测链接溢出）。

#### 1. 组与子页

顶层 **9 组**（5E-6 Task 31 起 15 个注册页；PLAY 组与 TRANSPORT 页退役；组表的一处定义在纯数据头 `ui_nav.h` 的
`UI_GROUP_LIST`，ui.c 生成 `k_groups[]`，`scripts/knob-test.sh` 校验顺序/成员/每页可达）：

| 组 | 子页 | Σ est（B） |
|---|---|---|
| MIXER | MIXER（页 id 沿用 TRACKS） | 10,240 |
| EDIT | SOUND（5B-1 起卡片仪表盘，单页） | 8,704 |
| MIX | TOOLS（5B-1 起单页） | 3,584 |
| SYNTH | SAMPLE / DSYN / FM6P | 27,136（5E-4 Task 19：FM6 重做后 est 10,240；SAMPLE 8,192 + DSYN 8,704） |
| SEQ | SEQUENCER / LIVE / PATTERNS（5E-5 Task 24 起三页） | 6,656（1,536 + 1,024 + 4,096） |
| SONG | SONG（P4-C Task 11：独立组，不占 SEQ 稳态） | 1,024（自绘对象；12,288 是 P4-C 的旧读数） |
| FILE | PROJECTS / PRESETS | 20,992 |
| SYS | SYSTEM / DEVICE（5B-3 起两页） | 13,312 |
| REC | RECORDER（5E-6 Task 31 起单页组，页 id 23） | 8,192 |

> **5E-6 Task 31（2026-12-09）**：RECORDER 页（`page_recorder.c`，第 9 组 REC 唯一页、页 id 23）
> = 页眉（Rec/Stop + 计时 + Test + 状态徽章）+ 设置行（NAME / +date / 格式·率·声道·介质·体积）+
> 三张旋钮卡（Comp 6 / Lim 2 / Wave 2）+ 四张分析器卡（Spectrum / Waveform / Pan / Level，各带
> 电源开关）+ 底部状态与提示，est **8,192B**（spec §5.1 计划上限；设备实测 delta 460–488B，分析器
> 快照 `sloop_rec_an_t` 1.8KB 走 PSRAM）⇒ 15 页 Σ est **99,840**；`SLOOP_UI_GROUPS` 8→**9**，
> `TAB` 扁平整轮多一页（… DEVICE→RECORDER→MIXER …）。
>
> **5E-5 Task 24（2026-12-09）**：PATTERNS 页（`page_patterns.c`，SEQ 组第 3 子签、页 id 22）=
> 页眉两个自绘 chip + 8 行列表（缩略图 / 名字 / `steps - notes` / Load·Rename·Delete），
> est **4,096B**（spec §5.1 计划上限；设备实测 delta 476B，缩略图缓存走 PSRAM）⇒ SEQ Σ est
> **6,656**、14 页 Σ est **91,648**；`APP_STATE_PAGES` 24（RECORDER=23 占位、未注册）。
> 组数仍 **8**（`SLOOP_UI_GROUPS` 不动），`TAB` 扁平整轮多一页（… LIVE→PATTERNS→SONG …）。
>
> **5E-2 Task 10（2026-12-08）**：SAMPLE 从参数页框架摘成独立页 `page_sample.c`（槽卡 + 波形 +
> Chop + Files，SYNTH 组第 1 子签，页 id 8 不变）。`PARAM_PAGE_COUNT` 2→1，`page_params.c`
> 的 SAMPLE 分支与槽管理行删除；est 6,144→**8,192**（spec §5.1 计划上限）。
> **5E-3 Task 14（2026-12-08）**：DSYN 重做为四卡 + 16 lane，est 7,168→**8,704**；`UI MEM`
> 设备实测 delta 3,068B（单对象自绘 + 峰值缓存走 PSRAM，不占 LVGL 池）；`page_layout.c`
> 只余 SOUND 一页。
> **5E-4 Task 19（2026-12-08）**：FM6 页重做为库条 + 算法链图 + 6 张算子卡（每卡 21 旋钮画在
> 卡内）+ LFO/PITCH EG，est 7,168→**10,240** ⇒ SYNTH Σ est **27,136**、当时 13 页 Σ est **87,552**
> （5E-5 起 14 页 **91,648**）。
> 设备实测 delta **2,768B**（12 个 LVGL 对象；144 个旋钮/算法图/EG 曲线都在 `DRAW_MAIN` 自绘），
> `SYNTH → PRESETS` 有序对账面 55,656B、余 7,464B（spec §5.2）。
>
> **沿革（5D-3 Task 2，2026-12-07）**：本表与 §5.5 里的 SONG `12,288B` / 35 个 label 是 P4-C
> Task 11 的历史读数。SONG 页已改为**单个无样式自绘对象**：est **1,024B**（实测 456–516B），
> 13 页 Σest **80,896B**；`SEQ → SONG` 的账面随之变宽。现行预算见 ADR-008 的 est 表与
> `UI MEM` 实测。

> **组表重组记录（P4-F 三次，2026-11-24/25；5B-1 一次）**：此前是 8 组（PLAY/TRACKS/EDIT/SYNTH/SEQ/SONG/FILE/
> SYS，EDIT = GLOBAL/FX/ANALOG/FM6）。① **Task 4（裁决 R1）**：参数页 chip 框架给 EDIT 加
> MOD/SCALE/VOICE 后 EDIT 将有 7 个子签，超过 `UI_GROUP_MAX` 5 ⇒ 新增 MIX 组承接 GLOBAL/FX，
> 组顺序改为 `PLAY/TRACKS/EDIT/MIX/SYNTH/SEQ/SONG/FILE/SYS`（MIX 插在 EDIT 与 SYNTH 之间，
> 中间态 18 页见 §5.3）；组表的一处定义同时移到 `ui_nav.h`，几何常量与静态断言随之迁入
> theme.h。② **Task 5**：SOUND 页取代 ANALOG + FM6 两页（ADR-008 §8.10），EDIT 缩为 4 子签
> （17 页，§5.4）。③ **Task 6**：MIX 加第 3 张子签 TOOLS ⇒ 18 页终态（§5.5）。页签宽度
> 随组数 142→122→**104px**（§2）。④ **5B-1 Task 7（2026-11-27）**：SOUND 换成 Sloop-Go 式
> 卡片仪表盘并承载五张族页的全部参数 ⇒ MOD/SCALE/VOICE 与 GLOBAL/FX 退役（页 id 保留为不注册
> 的枚举值，`UI <页名>` 回 `not_registered`），EDIT 与 MIX 各收成单页 ⇒ 13 页（§5.6）；组数、组序、
> 页签几何与单页组「子行留空」规则都不变。

- `app_page_t` 追加 `APP_PAGE_PROJECTS, APP_PAGE_PRESETS`（P4-B），P4-C Task 11 再追加
  `APP_PAGE_SONG`，P4-D Task 8 追加 `APP_PAGE_DSYN, APP_PAGE_FM6P`，P4-E Task 6 追加
  `APP_PAGE_SYSTEM`，P4-F Task 4 在**末尾**追加 `APP_PAGE_MOD=15/SCALE=16/VOICE=17`、Task 6
  追加 `APP_PAGE_TOOLS=18`（`APP_PAGE_FM6`=7 自 Task 5 起是不注册的空位常量，既有 id 全部不变）；
  `APP_STATE_PAGES` 9→11→12→14→15→**19**（P4-F：18 个注册页 + 空位 id 7；5B-1 起同是 19 = 13 个注册页 + 空位 7 + 退役的 GLOBAL/FX/MOD/SCALE/VOICE）；5B-3/5D-1a/5D-2 追加 DEVICE/SEQUENCER/LIVE 后为 **22**（13 个注册页 + 空位 2/7 + 退役 0/3/4/5/15/16/17）。SONG/SYNTH/SYSTEM 的 id 排在最后（既有页 id 不变），页签顺序由组表决定
  （SYNTH 在 EDIT 与 SEQ 之间）。console `UI` 页名表、`UI MEM` 的组字段、注册表顺序同源。
- 页签 = 组签（上行）+ 组内子签（下行）；注册顺序 = 组顺序，组内顺序 = 子页顺序。

#### 2. 两行页签复用现有 72px

- 组行约 34px、子行约 30px（16pt 标签约 20px 高）；**页面区起点仍是 y=72，现有九页布局
  零改动**（参数页 `52+2×298=648` = `UI_H−72`、STEP 底行等像素级布局不重排）。
- 页签命中几何：`TAP` 仍按 y<72 判页签区；组签/子签各自的矩形由同一组布局宏派生。
- 右侧 reserve 继续留给 `SLOOP` 标题（上行）与层键提示（下行）；子行只有 1 页的组留空。
- 组行 P4-B 时 5 个页签：`min(176, (1280 − 32 − 220 − 4×8)/5) = 176px`（最长标签
  `TRACKS` 远小于页签宽）；P4-C Task 11 增至 6 组后取 `min(176, (1280 − 32 − 216 −
  5×8)/6) = 171.5 → **168px**（6×168+5×8=1,048，右端 1,064 = 1,280−**216** reserve）；
  P4-D Task 8 增至 7 组后取 **142px**（7×142+6×8=1,042，右端 16+1,042=**1,058** ≤
  1,064，theme.h 有静态断言；SLOOP 标题起点 ~1,191 仍有 133px）；P4-E Task 6 增至 8 组后取
  **122px**（8×122+7×8=1,032，右端 16+1,032=**1,048** ≤1,064）；**P4-F Task 4 增至 9 组**
  后取 `min(176,(1280−32−216−8×8)/9)=107.5 → 104px`（9×104+8×8=1,000，右端
  16+1,000=**1,016** ≤1,064；`ui_nav.h` 有静态断言；最长标签 `TRACKS` ≈66px 仍放得下，
  `nav` ① 对选中签左右内缘与第 9 张右缘做像素抽检）。子行仍是 176px（5 个
  复用槽，右端 928），**不受组数影响**。**不再受 N=10 时 95px < `TRANSPORT` 101.6px 的
  宽度墙约束**。

#### 3. 组作用域页面生命周期

- 切组顺序固定：**建目标页 → 切到目标页 → 销毁源组的全部已建页**（含刚离开的当前页；
  `lv_obj_del` + `s_page_obj=NULL`、state 回 `UNBUILT`、delta=0）。因此离开组后源组
  `built=0`。顺序不可交换：先销毁会在切页时出现**空白帧**，且跨组切换期间输入路径必须
  始终有可派发的活页；代价是切换瞬间的峰值 = 源组已建 Σ + 目标页 est（由 §5 的峰值
  不变量覆盖，源组页面在切换后才释放，峰值是瞬态）。
- 组内首次访问兄弟页时构建它；同组后续切换只改显隐（零重建）。SEQUENCER（启动页）仍在启动时构建。
- 销毁在 LVGL 锁内执行，先作废待执行的异步切页；同拍输入（`KEY tab` + `KEY PANIC` 等）
  不得访问已销毁对象（`nav.sh` 四用例按新语义覆盖）。
- 构建延迟预算 ≤100ms 适用于**跨组切换**（目标组首建）与**组内首次构建兄弟页**；同组
  后续切换零重建。若实测超限，退化为「每组保留最近 1 页」（不回到无边界 LRU）。
- 焦点/滚动状态由状态层在重建时恢复（与既有懒建路径一致）。

#### 4. `TAB` 扁平轮转新顺序

`TAB` = 按组顺序的扁平轮转，组内最后一页的下一张 = 下一组第一页：

```
MIXER → SOUND → TOOLS → SAMPLE → DSYN → FM6P → SEQ → LIVE → PATTERNS → SONG
      → PROJECTS → PRESETS → SYSTEM → DEVICE → RECORDER → MIXER
```
（5E-6 Task 31 起 15 页 / 9 组；SOUND 的页 id 沿用 6、不按 id 数值排序，DEVICE 属最后的 SYS
组。P4-F Task 6 的 18 页序列、P4-E 的 15 页序列与 5D-1b 的 PLAY/TRANSPORT 序列都已随页面退役作废。）

- 保留现有「tab 轮转」心智与 `nav.sh` 用例形态，只更新期望序列；未注册的页（实施中途）
  轮转到最后一个已注册页即回 MIXER（首个组页；启动页 SEQUENCER 只在开机/ESC 落地）。
- 点顶层页签进入该组并**记住组内上次子页**；点子页签直接切换。
- `ESC` = 回 SEQUENCER（启动页，5D-2 Task 6 起；组与子页同时复位）；弹奏/走带键语义不变。FILE 页的槽选择与 LOAD 见
  P4-B spec §4.5（`←/→` 选槽、`ENTER` = LOAD；SAVE/ERASE 仅触摸按钮 + console）。

#### 5. 容量不变量（取代「九页平铺」口径）

`UI MEM` 口径（TLSF 可用 63,120B），**跨组切换的过渡峰值**（按有序对取最坏）：

```
base + max(源组 Σ est + 目标组首建页 est) + 4KB ≤ 63,120B
```

- `base` = 非页面基础占用（根/两行页签条/错误状态条/字体/LVGL 内部等），**P4-C
  Task 11 最终固件实测 11,624B**（＝ 63,120 − boot `UI MEM` 的 `pool_free 49,016` −
  PLAY delta 2,480）。P4-B 的两行页签（组签/子签都是 `lv_button + 子 label` 两对象）
  同法为 **13,800B**（63,120 − 46,840 − 2,480）；Task 11 把两行 11 个签收敛成
  **单对象可点击 label**（§7.2），基础占用降 **2,176B**。九页平铺页签同法为 13,196B。
  「UI 就绪」那一拍的瞬时值比稳态高 0.3KB 量级，保守上界取 **11,936B**（11,624 +
  312）。本节的旧值 7,016B（= `pool_used 55,064 − Σdelta 48,048`）用 `pool_used` 会
  漏计 TLSF 块头，是低估，已作废。**P4-F 终态重测 ≈14.0KB**（九组组签/18 页注册表/ZOOM
  label 之后；`UI MEM` 的 `pool_used − Σdelta` 在只建 PLAY 的稳态读数 13,95–14,25KB，随会话
  内的池历史浮动），对账面的影响见 §5.5。
- 组 est（P4-C 12 页口径；P4-D Task 8 起 SAMPLE 移入 SYNTH，新表见 §5.1；**P4-F 终态见 §5.5**）：PLAY 3,072 /
  TRACKS 7,168 / EDIT `3×3,584 + 6,144 + 3,072 = 19,968`
  （FM6 自 P4-B Task 13 起含 bank 存取行，est 3,584 → 6,144，实测 delta 4,956–5,100B）/ SEQ
  `STEP 23,040 + TRANSPORT 9,216 = 32,256`（TRANSPORT 自 P4-C Task 10 起含录音/fill/
  聚焦步字段/pattern 工具；实测 delta 8,248–8,716B，见 ADR-008 §3 注）/ SONG `12,288`
  （P4-C Task 11：独立组单页；实测 delta 11,136–11,564B，见 ADR-008 §3 的 SONG 行）/
  FILE `PROJECTS 8,192 + PRESETS 12,800 = 20,992`（P4-B Task 12 按实测定稿：首次构建
  delta 7,764B / 12,260B，est = +5.5% / +4.4%、512 对齐；初版 4,608/5,120 是**下限估算**，
  实测对象数（26/36 个）远超，见 ADR-008 §3 的 FILE 表。构建前实测 est 以 ADR-008 表为准）。
- **有序对按当前 est 表重算**（每条 = 源组全建 Σest + 目标组首建页 est；账面 =
  `base 11,624 + 对值 + 4,096`，不变量 ≤ 63,120；括号内为保守 base 11,936 时的值）：
  1. **SEQ 两页全建 → FILE 首建 PRESETS（最坏）**：`32,256 + 12,800 = 45,056B` ⇒
     账面 **60,776**、余 **2,344B**（61,088、余 2,032B）——TRANSPORT 的 est 9,216 与
     Task 11 的页签单对象化共同留下的余量；实测 peak `pool_free 8,324B`（下条）；
  2. **SEQ 两页全建 → SONG 首建**（P4-C Task 11 新增）：`32,256 + 12,288 = 44,544B` ⇒
     账面 **60,264**、余 **2,856B**（60,576、余 2,544B）——第二坏；
  3. **FILE 两页全建 → SEQ 首建 STEP**：`20,992 + 23,040 = 44,032B` ⇒ 账面
     **59,752**、余 **3,368B**（60,064、余 3,056B）；
  4. **EDIT 全建 → SEQ 首建 STEP**：`19,968 + 23,040 = 43,008B` ⇒ 账面 **58,728**、
     余 **4,392B**（59,040、余 4,080B）——FM6 bank 行把 EDIT 抬到 19,968；
  5. **SEQ 全建 → EDIT 首建 GLOBAL**：`32,256 + 3,584 = 35,840B` ⇒ 账面 51,560。
  6. SONG 出发的最坏对是 SONG→STEP `12,288 + 23,040 = 35,328B` ⇒ 账面 51,048；
     SONG→PRESETS `12,288 + 12,800 = 25,088B` ⇒ 账面 40,808。
  页签单对象化把旧账面最坏对（62,952 / 余 168B）的余量恢复到 **2,344B**；若未来
  再加组/页，仍按有序对与实测 peak 重算。
  （STEP 属 SEQ，所以它不可能是「SEQ 常驻时」的跨组目标；但可以是 EDIT→SEQ /
  FILE→SEQ 的目标——最坏对必须按有序对枚举，旧式「任意单页上限 + 任意最大组」是
  病态上界。）
- **有序对 1 的设备实测（P4-C Task 11 最终固件，`transport` 场景 ⑩j）**：建满
  SEQ（STEP+TRANSPORT，`GROUP SEQ built=2 sum_est=32,256`）后从 SEQ 直接 `UI presets`
  （跨组：目标页构建期间源组仍存活）——构建日志 `页面构建 page=PRESETS(10)
  池增量=12,068B 预算=12,800B 池剩余=8,324B`（`task-11-transport-green4.log`），
  即 **过渡峰值点 `pool_free=8,324B`**（≥4,096B 门禁通过）；过渡后
  `SEQ built=0 / FILE built=1`。PRESETS delta 的归档区间 12,008–12,276B
  （池历史漂移；Task 10 读数 12,276B → 峰值 6,240B）。
- 同批证据另覆盖：`TAP` 回显的 `status="…"` 与屏幕同源、焦点轨 ≠ 选中轨的目标、
  冻结/空步/bank1 窗口的拒绝路径（见本文末节与 `task-10-report.md`）。
- **实测过渡峰值**（构建日志的「池剩余」= 销毁源组之前的 free）：
  2026-11-22 Task 11 最终固件：EDIT 五页全建 `pool_free 34,212B` → 跨组建 STEP
  （delta 21,856B、耗时 30ms）后 **`pool_free 12,356B`**；SEQ 两页全建
  `pool_free 23,376B` → 跨组建 GLOBAL（delta 2,848B）后 `pool_free 20,528B`。
  Task 12（FILE 组落地）：FILE 两页全建 `pool_free 28,424–29,112B` → 跨组建 STEP
  （delta 21,716–21,732B、31ms）后 **`pool_free 7,308–7,840B`**（四次运行）——P4-B 时点
  最坏**实测**峰值（`store` 场景 ⓯ 断言 ≥4,096B），仍是 DI-19 弧线 mask 峰值
  （≈2.6KB，取 4KB 余量）的 2.8 倍。
  **P4-C Task 11（12 页/6 组、页签单对象化）**：`transport` ⑩j 的 SEQ→PRESETS
  构建后 **`pool_free 8,324B`**（PRESETS delta 12,068B）；`song` ⑩ 的 FILE→STEP
  构建后 **`pool_free 9,744–9,860B`**（STEP delta 21,608–21,664B、预算 23,040B）；两处均 ≥4,096B。
  基础占用从 13,800 降到 11,624 后，两次最坏实测峰值从 7.3–7.8KB 抬到 8.3–9.3KB
  （离 4KB 底线更远）。
- **为什么必须按峰值核算**：切组顺序是「建目标页 → 切到目标页 → 销毁源组页面」，源组的
  池占用在**切换之后**才释放；若在切换前释放，会出现空白帧、输入路径在跨组切换期间
  没有活页。因此峰值 = 源组已建 Σ + 目标页实际构建量，是瞬态但必须被上式覆盖；切换
  完成后回落为稳态 `base + max_group Σ est = 11,624 + 32,256 = 43,880B ≤ 63,120B`。
- **P4-C 12 页预算（Task 11 已落地）**：SONG 使用 **独立顶层组** 而不是加入 SEQ，
  组顺序 `PLAY/TRACKS/EDIT/SEQ/SONG/FILE`；TRANSPORT est 上限 **9,216B**（Task 10
  实测 delta 8,248–8,716B，est 保持上限——见 ADR-008 §3 注）、SONG est **12,288B**
  （Task 11 实测 delta 11,136–11,564B，保持初估上限——它不参与最坏有序对，抬 est
  没有收益，收紧也没有必要）。基础占用 11,624B（页签单对象化）下：SEQ→PRESETS
  `45,056B`、账面 **60,776B**、余 **2,344B**（最坏）；SEQ→SONG `44,544B`、账面
  **60,264B**、余 2,856B；FILE→STEP `44,032B`、账面 **59,752B**、余 3,368B；
  SONG→PRESETS `25,088B`、账面 **40,808B**。六个组签仍在 72px 页签条内（168px 宽，
  见 §2），`free ≥ est` 与过渡后 `pool_free ≥4,096B` 门禁不变；超预算先改对象设计，
  不扩池。
- **每页构建前 `free ≥ est` 的检查继续保留**（真门禁不变）；组作用域只是把「同时已建
  页集合」限制在一组内。
- `UI MEM` 增加分组行：`GROUP <name> built=<n> sum_est=<B> sum_delta=<B> build_ms=<ms>`，
  与既有 `page` 行并存（`sum_est` = 组内已注册成员 est，`sum_delta` = 已建成员池增量）；
  九页平铺的实测预算表保留在 ADR-008 §3。
- 池仍为 64KB（`CONFIG_LV_MEM_SIZE=65536`）；扩池路线不重启。
- 构建延迟（`build_ms`）：跨组进入 SEQ（STEP 首建）最终 nav 证据 **33ms**（早期会话
  29–35ms）、EDIT 首建 GLOBAL 7–11ms、PLAY/TRACKS 首入 ≤10ms；同组首建
  FX/ANALOG/FM6/SAMPLE/TRANSPORT 4–9ms——全部 `0 < x ≤100ms`。

#### 5.1 P4-D 14 页/7 组预算（2026-11-23 Task 8 落位；Task 11 实测收口）

- 组顺序 `PLAY/TRACKS/EDIT/SYNTH/SEQ/SONG/FILE`（7 组）；SAMPLE 参数页从 EDIT 移入新的
  SYNTH 组（SAMPLE/DSYN/FM6P），EDIT 缩为 4 页。组签宽 168→**142px**（见 §2），子行
  仍 176×5。`APP_STATE_PAGES` 12→**14**（`APP_PAGE_DSYN=12`、`APP_PAGE_FM6P=13`，既有
  页 id 不变），`TAB` 变 14 页扁平轮转；`UI TAB synth` / `UI SUB 0..2` 与物理组签同路径。
- 组 est：EDIT `3×3,584 + 6,144 = 16,896`（FM6 的 bank 行不变）/ SYNTH
  `SAMPLE 6,144 + DSYN 7,168 + FM6P 7,168 = **20,480**`（SAMPLE 因槽管理行 3,072→6,144；
  DSYN/FM6P 按 spec §4.4 的计划上限落位）。
- **实测（P4-D Task 9–12 归档：设备首建/重建 transcript + soak 预热；每页取跨快照 min–max）**：
  SAMPLE **4,360–4,508B**（`UI MEM` delta；`页面构建` 池增量 4,148–4,508）、DSYN
  **6,344–6,452B**（构建日志 6,100–6,452）、FM6P **6,980–7,124B**（构建日志 6,832–7,124）；
  范围 = Task 9–12 的设备首建/重建 + soak 预热（含 Task 10 fix 的 FM6P 7,124B；
  `UI MEM` delta 与 `页面构建` 是两种口径，逐页都不能超过 est）。
  三页 est 6,144/7,168/7,168 均 ≥ 对应上沿。SYNTH `sum_delta` 单独取 `built=3` 那一拍：
  **17,696–17,936B**（`sum_est` 20,480），`build_ms` 12–13ms（≤100ms）。**三页 delta 来自
  不同快照，区间不相加**（逐页门禁才是 `delta ≤ est`，合计口径只有同一拍的 `sum_delta`）。
  三页 `delta ≤ est` 全部成立；SAMPLE 的 est 是 spec §4.4 的**固定上限**（实测只用到
  71–73%，属预留，不参与最坏有序对的调节）。
- 有序对（§5 的 base 11,624 + 对值 + 4,096 ≤ 63,120）：**SEQ→PRESETS 仍最坏 60,776
  （余 2,344B，不变）**；新增 **SYNTH→STEP** `20,480 + 23,040 = 43,520` ⇒ 账面
  **59,240**、余 3,880B；**EDIT→STEP** `16,896 + 23,040 = 39,936` ⇒ 账面 **55,656**、
  余 7,464B（SAMPLE 移出后 EDIT 不再接近上限）。
- **实测过渡峰值**（`synth` ⑤：SYNTH 三页全建后直接 `UI step`，构建日志
  `页面构建 page=STEP(2) 池增量=22,188B 预算=23,040B 池剩余=11,244B 耗时=31ms`（复跑 27ms，耗时不同、余量相同）⇒
  `pool_free=11,244B ≥ 4,096B`；过渡后稳态 `pool_free 28,800B`（`UI MEM` 实测）。Task 12 最终矩阵同口径的最低跨组余量是 `song` ⑩ 的 FILE→STEP `pool_free 8,924B`（池历史漂移，仍 ≥4,096B）。
  同批 `synth` ⑤ 的 10 轮 SEQ/SONG/FILE/SYNTH 往返（SYNTH 代表页 dsyn/sample/fm6p
  **轮换**）`47,092 → 47,008`（Δ−84B、单次最大下降 92B ≤128B），复跑 `→ 47,044`
  （Δ−48B、单次 80B），Task 12 最终矩阵 `→ 47,028`（Δ−64B）；`nav` ⑧ 的 PLAY↔TRACKS ×10 为 Δ−64B（单次 72B）。跨组池不泄漏口径不变。
- 采样槽管理行（SAMPLE 页底部 `U1..U4` + `ERASE` + 状态行，y=552..596）与 FM6 bank 行
  同几何；状态行单一映射在 `theme.h`（选中槽 `SET U<n>` / `ERASE OK` / `NOT USR` /
  `STOP BEFORE ERASE` / `NO STORAGE` / `ERASE ERROR`）。`sloop_store_sample_info` 是
  文档化只读例外：建页/动作/键变化时立即读，30ms 拍的非强制路径**最短 250ms**、
  key 稳定时 1s（单次最坏 4×80KiB CRC，绝不每 30ms 轮询）。
- 设备证据（P4-D Task 11）：`UI TAB synth` / `UI SUB 0..2`、SYNTH 三页全建
  `built=3 sum_est=20,480`、离开组 `built=0`（三页 unbuilt）；`params` 的
  `EDIT sum_est=16,896`、组作用域后 `pool_free 35,836B`（≥20KB）。

#### 5.2 P4-E 15 页/8 组预算（Task 6）

- 组顺序末尾追加 `SYS{SYSTEM}`；组签宽 142→**122px**（见 §2），`APP_PAGE_SYSTEM=14`、
  `APP_STATE_PAGES=15`，TAB 在 PRESETS 与 PLAY 之间插入 SYSTEM。SYSTEM est **10,240B**，
  首建设备实测 delta **5,468B**、build_ms **9–12ms**。
- 新增有序对：**SEQ→SYS** `32,256+10,240=42,496B` ⇒ 账面 58,016（余 5,104B）；
  **SYS→STEP** `10,240+23,040=33,280B` ⇒ 账面 49,000。最坏有序对仍是
  SEQ→PRESETS 60,776（余 2,344B），EDIT/SYNTH/SEQ 的 est 均不变；`free ≥ est`、
  构建后池剩余 ≥4,096B 与跨组往返 ≤128B 的门禁不变。设备实测（修复轮）SEQ→SYS
  **15,392B**、SYS→STEP **23,164B**，出处为 Task 6 有序对日志
  `docs/dev/verify/4-pe-2026-11-23/task-6-sys-transcript.log` 与断言摘要
  `task-6-sys-stdout.log`；主题重建保留 SYSTEM 最近一次动作状态，TAP 回显不会在重建竞态中
  退化为空串。阶段收口矩阵（2026-11-24，固件 `8963fc8`，同目录 `task-8-*.log`）：SYSTEM
  `UI MEM delta` **5,464B** / GROUP build_ms **10ms**，全部场景 transcript 的页面构建增量
  **5,212–5,504B**、耗时 **7–10ms**；SEQ→SYS **15,396B**、SYS→STEP **23,140B**；最低跨组
  余量仍是 transport 的 SEQ→PRESETS **8,024B**（song 的 FILE→STEP 8,736B、synth 的
  SYNTH→STEP 28,428B），均 ≥4,096B。8 个组签各 **122px**（`sys` ② 对
  第 8 个组签 SYS 的区域 (926,4)–(1048,36) 做高亮色像素抽检）。
- **ZOOM 大读数条**（Task 5，ui.c 全局单对象、首次使用时懒建）不计页 est，按上限 **768B**
  计入 zoom ON 的瞬时占用；最坏对账面 `60,776+768=61,544B`，余 **1,576B ≥0**。默认 zoom OFF
  无此开销，FM6P 的 44B tripwire 与各页 est 不变。

#### 5.3 P4-F Task 4 中间态 18 页/9 组预算（2026-11-24）

- 组顺序 `PLAY/TRACKS/EDIT/MIX/SYNTH/SEQ/SONG/FILE/SYS`；组签 122→**104px**（见 §2）。
  `APP_STATE_PAGES` 15→**18**：`APP_PAGE_MOD=15`、`APP_PAGE_SCALE=16`、`APP_PAGE_VOICE=17`
  追加在 `app_page_t` **末尾**（不接在 GLOBAL..SAMPLE 的参数页 id 段之后——既有 id 不变；
  布局表按 id 查找，`page_layout.c` 不再依赖参数页连续）。`TAB` 变 18 页扁平轮转：
  `PLAY→TRACKS→ANALOG→FM6→MOD→SCALE→VOICE→GLOBAL→FX→SAMPLE→DSYN→FM6P→STEP→TRANSPORT→
  SONG→PROJECTS→PRESETS→SYSTEM→PLAY`。
- 组 est：**EDIT** `ANALOG 3,584 + FM6 6,144 + MOD/SCALE/VOICE 3×3,584 = 20,480`；
  **MIX** `GLOBAL 3,584 + FX 3,584 = 7,168`（本任务只是搬组，两页对象不变）；其余组不变。
  chip 页 est 的来历见 ADR-008 §8.9（首版「每 chip 一个 label」实测 MOD 4,544B，会把
  EDIT→STEP 账面顶到 63,848 > 63,120；chip 行收成单对象后 3,012–3,088B，est 3,584）。
- 有序对（base 11,624 + 对值 + 4,096 ≤ 63,120）：最坏仍是 **SEQ→PRESETS 60,776**（余
  2,344B，不变）。受影响的对：**EDIT→STEP** `20,480 + 23,040 = 43,520` ⇒ 账面 **59,240**
  （余 3,880B；原 16,896 时是 55,656）；**MIX→STEP** `7,168 + 23,040 = 30,208` ⇒ 45,928；
  **SEQ→MIX** `32,256 + 3,584 = 35,840` ⇒ 51,560（原 SEQ→EDIT 同值）；EDIT/MIX→PRESETS
  33,280 / 19,968 ⇒ 49,000 / 35,688。`free ≥ est`、构建后池剩余 ≥4,096B、跨组往返
  ≤128B 的门禁不变。
- **实测（P4-F Task 4 设备探针，`firmware/build/verify/p4f-task4-*`）**：MOD **3,032B**、
  SCALE **3,068B**、VOICE **3,064B**（`UI MEM` delta；跨 boot 另见 3,012–3,088），
  `build_ms` 5–7ms；EDIT 五页全建 → 首建 STEP 的过渡峰值 **`pool_free 11,160B`**、
  MIX 两页全建 → STEP **22,380B**、SEQ 两页全建 → MIX 首建 GLOBAL **25,624B**（均
  ≥4,096B）；20 次切 chip `pool_free` 首末差 **+0B**（MOD/SCALE/VOICE 各 20 次）。

#### 5.4 P4-F Task 5 中间态 17 页/9 组预算（2026-11-24）

- **SOUND 取代 ANALOG + FM6**（ADR-008 §8.10）：页 id 沿用 `APP_PAGE_ANALOG`（6），
  `APP_PAGE_FM6`（7）成为**空位常量**（不注册、不进组表；`APP_STATE_PAGES` 仍为 18）。
  注册页数 18 → **17**，EDIT = SOUND / MOD / SCALE / VOICE（4 子签），MIX 不变。`TAB` 扁平
  轮转：`PLAY→TRACKS→SOUND→MOD→SCALE→VOICE→GLOBAL→FX→SAMPLE→DSYN→FM6P→STEP→TRANSPORT→
  SONG→PROJECTS→PRESETS→SYSTEM→PLAY`。
- 组 est：**EDIT** `SOUND 6,144 + MOD/SCALE/VOICE 3×3,584 = 16,896`（原 20,480；两页并一页
  且 SOUND 带 FM6 的 bank 行）；**MIX** `GLOBAL 3,584 + FX 3,584 = 7,168`（两页改为 chip
  页，est 不变）。
- 有序对（base 11,624 + 对值 + 4,096 ≤ 63,120）：最坏仍是 **SEQ→PRESETS 60,776**（余
  2,344B，不变）。受影响/新增的对：**EDIT→STEP** `16,896 + 23,040 = 39,936` ⇒ 账面
  **55,656**（原 59,240）；**MIX→STEP** `14,336 + 23,040 = 37,376` ⇒ **53,096**（14,336 是
  当时按 TOOLS 上限 7,168 预估的 MIX Σ；终态 TOOLS 取 3,584，见 §5.5）；
  **SEQ→MIX** `32,256 + 3,584（目标页）= 35,840` ⇒ **51,560**（与 Task 4 同值：跨组峰值 =
  源组已建 Σ + 目标页 est，MIX 两页 est 未变）。`free ≥ est`、构建后池剩余 ≥4,096B 的门禁
  不变。
- **实测（P4-F Task 5 设备探针 `p4f-task5-verify` run3，`firmware/build/verify/
  p4f-task5-peaks.txt`）**：SOUND 池增量 **5,360–5,554B**（est 6,144）、GLOBAL
  **2,936–3,080B**、FX **2,916–3,080B**（est 3,584），`build_ms` 4–10ms；EDIT 四页全建 →
  首建 STEP 的过渡峰值 **`池剩余 13,260B`**（Task 4 五页时 11,160B）、MIX 两页全建 → STEP
  **21,692B**、SEQ 两页全建 → MIX 首建 GLOBAL/FX **17,140 / 17,092B**（Task 4 时 25,624B：
  目标页从 3,584 的首建口径不变，差异来自 STEP/TRANSPORT 重建后的池历史），均 ≥4,096B。
  GLOBAL/FX 20 次切 chip `pool_free` 首末差 **+0B**。

#### 5.5 P4-F 终态 18 页/9 组预算（Task 6；Task 7 有序对全矩阵实测，2026-11-25）

§5.3/§5.4 是 Task 4/5 的中间态，本节是 P4-F 终态（取代 §5 的 12 页口径表）；**5B-1 起的
口径（13 页）见 §5.6**，现行口径（5E-6 Task 31 起 15 页）见 §1 的组 est 表与 §5 的 5E-5/5E-6 节。

- **终态** = §5.4 的 17 页 + MIX 的第 3 张子签 TOOLS（`APP_PAGE_TOOLS=18`、`APP_STATE_PAGES=19`）。
  TAB 序见 §4，组表见 §1。
- **组 est**：PLAY `3,072` / TRACKS `7,168` / **EDIT** `SOUND 6,144 + MOD/SCALE/VOICE
  3×3,584 = 16,896` / **MIX** `GLOBAL/FX/TOOLS 3×3,584 = 10,752` / SYNTH `20,480` / SEQ
  `32,256` / SONG `12,288` / FILE `20,992` / SYS `10,240`。页级 est 与实测 delta 见 ADR-008
  §3 与 §8.9–§8.11：chip 页统一 **3,584**（裁决 R7；MOD/SCALE/VOICE 实测 2,904–3,112B、
  GLOBAL/FX 2,904–3,100B、TOOLS 2,520–2,732B）；SOUND 6,144（实测 5,360–5,560B）；TRANSPORT
  的 est 9,216 未抬（REC 配置行改单对象自绘后 8,464–8,876B）。范围口径与来源见 ADR-008 §3 末表。
- **有序对账面**（每条 = 源组全建 Σest + 目标组**最贵目标页** est；`base + 对值 + 4,096 ≤
  63,120`）。下表是对值（B），对角线无此有序对：

| 源＼目标 | PLAY | TRACKS | EDIT | MIX | SYNTH | SEQ | SONG | FILE | SYS |
|---|---|---|---|---|---|---|---|---|---|
| **PLAY** | — | 10,240 | 9,216 | 6,656 | 10,240 | 26,112 | 15,360 | 15,872 | 13,312 |
| **TRACKS** | 10,240 | — | 13,312 | 10,752 | 14,336 | 30,208 | 19,456 | 19,968 | 17,408 |
| **EDIT** | 19,968 | 24,064 | — | 20,480 | 24,064 | 39,936 | 29,184 | 29,696 | 27,136 |
| **MIX** | 13,824 | 17,920 | 16,896 | — | 17,920 | 33,792 | 23,040 | 23,552 | 20,992 |
| **SYNTH** | 23,552 | 27,648 | 26,624 | 24,064 | — | 43,520 | 32,768 | 33,280 | 30,720 |
| **SEQ** | 35,328 | 39,424 | 38,400 | 35,840 | 39,424 | — | 44,544 | 45,056 | 42,496 |
| **SONG** | 15,360 | 19,456 | 18,432 | 15,872 | 19,456 | 35,328 | — | 25,088 | 22,528 |
| **FILE** | 24,064 | 28,160 | 27,136 | 24,576 | 28,160 | 44,032 | 33,280 | — | 31,232 |
| **SYS** | 13,312 | 17,408 | 16,384 | 13,824 | 17,408 | 33,280 | 22,528 | 23,040 | — |

  SYNTH 作目标列取 DSYN/FM6P 的 **7,168**（组内最贵页；终审 C-M1 之前误取 SAMPLE 的 6,144，
  8 格各少记 1,024B）。重算后最坏五条**不变**——SYNTH 作目标的最大一条是 SEQ→SYNTH 39,424
  （账面 55,144），低于第五条 SEQ→SYS 42,496。
  最坏五条按 **P4-C 的 base 11,624** 记账：① SEQ→PRESETS `45,056` ⇒ **60,776**（余 2,344B）；
  ② SEQ→SONG 44,544 ⇒ 60,264（余 2,856B）；③ FILE→STEP 44,032 ⇒ 59,752（余 3,368B）；
  ④ SYNTH→STEP 43,520 ⇒ 59,240（余 3,880B）；⑤ SEQ→SYS 42,496 ⇒ 58,216。EDIT→STEP 39,936
  ⇒ 55,656，MIX→STEP 33,792 ⇒ 49,512，MIX→PRESETS 23,552 ⇒ 39,272。
- **base 重测（P4-F）**：同一定义（`pool_used − Σdelta(已建页)`）在只建 PLAY 的稳态读数为
  **13,95–14,25KB**（固件 `e481469`，Task 7 nav/params/soak 冒烟与 Task 9 soak 冒烟的
  transcript；`docs/dev/verify/4-pf-2026-11-24/task-7-*`、`task-9-*`），比 P4-C Task 11 的
  11,624 高 ≈2.4KB（上行组签 6 → 9 张、18 页注册表、ZOOM label，其余是会话内池历史）。
  取 14,000 记账时，① 变成 **63,152 > 63,120（超 32B）**；按读数区间是 63,104–63,404——只有最低点还余
  16B，其余都超，最多超 284B。② 62,640、
  ③ 62,128、④ 61,616、⑤ 60,592。**即纸面不等式只在最坏的一条上不再成立**；
  实测下条证明实际余量来自 est 表自身的保守量：SEQ Σ + PRESETS 的 est 45,056 对峰值点的
  实际页面占用 ≈41.9KB（`pool_used − base`）有 ≈3KB 余量，抵掉 base 的 ≈2.4KB 增量后仍剩
  2.3KB。加页/加签前必须同时看下条的实测矩阵与这一条，见 DI-56。
- **实测（Task 7 `nav` ⑩ 有序对全矩阵，72/72 组对、144/144 目标页，每个目标页之前把源组
  重新全建，取构建日志「池剩余」= 销毁源组之前的 `pool_free`，门禁 ≥4,096B）**。下表是
  **后一次**运行（评审修复轮的复跑，`task-7-nav-stdout.log`，2026-11-25 10:28）的最小值，
  括号内是**更早**的首轮会话（`task-7-nav-session1-stdout.log`，09:27）的读数——同一固件
  `e481469`，两次逐对差 ≤204B（池历史），全部 ≥4,096B：

| 源＼目标 | PLAY | TRACKS | EDIT | MIX | SYNTH | SEQ | SONG | FILE | SYS |
|---|---|---|---|---|---|---|---|---|---|
| **PLAY** | — | 40,092（40,000） | 40,412（40,416） | 42,896（42,804） | 38,912（38,844） | 24,292（24,088） | 34,444（34,512） | 33,812（33,756） | 40,544（40,504） |
| **TRACKS** | 40,220（40,080） | — | 37,212（37,148） | 39,488（39,516） | 35,464（35,600） | 20,696（20,732） | 30,992（31,104） | 30,272（30,356） | 37,016（37,036） |
| **EDIT** | 31,168（31,276） | 28,096（28,072） | — | 30,828（30,752） | 26,856（26,784） | 12,084（12,092） | 22,492（22,432） | 21,684（21,568） | 28,468（28,400） |
| **MIX** | 37,224（37,164） | 33,996（33,840） | 34,316（34,204） | — | 32,692（32,620） | 17,980（17,832） | 28,248（28,200） | 27,476（27,528） | 34,168（34,248） |
| **SYNTH** | 28,760（28,628） | 25,396（25,352） | 25,612（25,548） | 28,132（28,060） | — | 9,476（9,420） | 19,700（19,548） | 19,124（18,988） | 25,620（25,684） |
| **SEQ** | 16,216（16,128） | 12,780（12,752） | 13,164（13,100） | 15,596（15,612） | 11,636（11,468） | — | 7,212（7,136） | **6,408（6,424）** | 13,160（13,168） |
| **SONG** | 34,788（34,752） | 31,432（31,488） | 31,672（31,716） | 34,148（34,100） | 29,912（30,000） | 15,276（15,236） | — | 24,740（24,760） | 31,404（31,344） |
| **FILE** | 26,952（26,888） | 23,820（23,728） | 24,112（24,096） | 26,620 | 22,512（22,556） | 7,896（7,864） | 18,124（18,144） | — | 24,072（23,996） |
| **SYS** | 40,624（40,596） | 37,368 | 37,660（37,536） | 40,012（39,984） | 35,928（35,976） | 21,224（21,192） | 31,564（31,560） | 30,900（30,840） | — |

  - 最紧四条：**SEQ→PRESETS 6,424 / 6,408B**、EDIT→STEP 12,092 / 12,084B、MIX→STEP
    17,832 / 17,980B、SEQ→MIX 15,612B（fx）/ 15,596B（global）；全矩阵最小值即 6,408B，
    比 4,096B 门禁多 **2.3KB**。实测的紧度排序（SEQ→PRESETS < SEQ→SONG 7,212 < FILE→STEP
    7,896 < SYNTH→STEP 9,476）与账面不同——账面是 est 之和，实测里各页的 est 余量不同。
  - `lvgl_stack_free`（nav 全场景收尾）5,036 / 5,116B（门禁 ≥2,048）。
  - 复现入口：`bash scripts/inject/nav.sh` 的 ⑩；阶段收口矩阵按同一口径重跑。

#### 5.6 5B-1 13 页/9 组预算（Task 7，2026-11-27；当时口径）

五张族页退役（§1 的 ④）之后的账面；§5.5 保留为 P4-F 终态的历史记录。**现行口径（5E-6 Task 31
起）见 §1 的组 est 表与 §5 的 5E-5/5E-6 节：15 页 / 9 组 / Σest 99,840、`APP_STATE_PAGES` 24。**

- **页表** = 13 个注册页（TAB 序见 §4）；`APP_STATE_PAGES` 当时为 19（5E-6 Task 31 起 24）——空位 7 与退役的
  GLOBAL/FX/MOD/SCALE/VOICE（4/5/15/16/17）不注册，console `UI <页名>` 回 `UI ERR not_registered <id>`。
- **组 est（5B-1 时点）**：PLAY 3,072 / TRACKS 7,168 / **EDIT 8,704**（= SOUND）/ **MIX 3,584**（= TOOLS）/ SYNTH 20,480 /
  SEQ 32,256 / SONG 12,288 / FILE 20,992 / SYS 10,240；Σ est **118,784**（`UI MEM sum_est`）。
- **有序对账面**（规则同 §5.5：源组全建 Σ est + 目标组最贵目标页 est；EDIT/MIX 是单页组）：

| 源＼目标 | PLAY | TRACKS | EDIT | MIX | SYNTH | SEQ | SONG | FILE | SYS |
|---|---|---|---|---|---|---|---|---|---|
| **EDIT** | 11,776 | 15,872 | — | 12,288 | 15,872 | 31,744 | 20,992 | 21,504 | 18,944 |
| **MIX** | 6,656 | 10,752 | 12,288 | — | 10,752 | 26,624 | 15,872 | 16,384 | 13,824 |

  EDIT / MIX 作**目标**列（最贵目标页 8,704 / 3,584）：PLAY 11,776 / 6,656、TRACKS 15,872 / 10,752、
  SYNTH 29,184 / 24,064、SEQ **40,960** / 35,840、SONG 20,992 / 15,872、FILE 29,696 / 24,576、
  SYS 18,944 / 13,824；其余行列与 §5.5 相同。最坏五条不变（SEQ→PRESETS 45,056 ⇒ 63,152，DI-56），
  新进入前列的只有 SEQ→EDIT 40,960 ⇒ **59,056** ≤ 63,120。退掉族页后 EDIT→STEP 60,592 → **49,840**、
  MIX→STEP 49,512 → 44,720、SEQ→MIX → 53,936。
- **实测（Task 7 `nav` ⑩ 有序对全矩阵，72 组对 / 104 目标页全部 `池剩余 ≥ 4,096`；固件 `c8305e4`）**：
  最紧四条不变（SEQ→FILE 6,412 / SEQ→SONG 7,228 / FILE→SEQ 7,800 / SYNTH→SEQ 9,416B；P4-F 时点 6,424 / 7,212 /
  7,896 / 9,476B）。涉及
  EDIT/MIX 的：SEQ→EDIT **11428B**（sound；P4-F 时点 13,164）、EDIT→SEQ **19192B**（step；
  P4-F 时点 12,092）、MIX→SEQ **23904B**（原 17,832）、SEQ→MIX **16076B**（tools；原 15,596）、
  MIX→EDIT 38496B、EDIT→MIX 38444B；`lvgl_stack_free` 5116B。
  `UI TAB SEQ` → `UI sound` 的过渡日志：`页面构建 page=SOUND(6) 池增量=7160B 预算=8704B
  池剩余=11428B`；只建 PLAY 的稳态 `UI MEM registered=13`、`sum_est=118784`、
  `GROUP EDIT sum_est=8704`、`GROUP MIX sum_est=3584`。证据 `docs/dev/verify/5-pb1-2026-11-26/task-7-nav-stdout.log、task-7-nav-transcript.log`。

#### 5.7 5E-3 Task 14 DSYN 页重做（2026-12-08；当时口径）

- **版式**：`page_dsyn.c` 重写为「页眉 + 动作卡 + 四张自绘参数卡 + 16 lane 垫条」。
  四张卡各 1 个 LVGL 对象（卡内 27 个旋钮全部 `DRAW_MAIN` 直画），动作卡与 lane 垫各 1
  个对象；几何/扁平序/组合写规则抽到纯数据 `dsyn_layout.{h,c}`（`knob-test` 同源编译）。
- **字段面**：TONE 11 / NOISE 7 / FILTER 5（`ON` 是 `FLT_MODE` 的 ALL 位，与 FILTER 共用
  该虚拟字段）/ OUTPUT 2 + CRUSH/S&H 两个 kit 级伪控件 = 24 虚拟字段 + 2；与 ADR-011 §2
  的 24 字段编号一致。
- **写路径**：单字段 `CMD_DSYN_SET`；CRUSH/S&H `CMD_DSYN_CRUSH`；name `CMD_DSYN_HEAD`
  （新增，LOCAL 置 `dsu_dirty`，COMPANION 下发 DSYN_PUT part 16）；Copy
  `CMD_DSYN_LOAD_KIT`；Reset `CMD_DSYN_RESET_LANE`（新增，只覆盖当前 lane；COMPANION 的
  4-kit 缓存没有工厂 lane，执行端拒绝并显示 `RESET: LOCAL ONLY`）；Store
  `CMD_DSYN_STORE`；lane 试听 `CMD_DSYN_AUDITION`；Use = 选鼓轨 + `CMD_SET_PARAM(P_E0)`。
  页面只读 `sloop_ui_dsyn_*`（`sloop_ui_dsyn_dirty/flush` 是 Task 14 新增的 view 读口）。
- **预算**：est **8,704B**（spec §5.1；原 7,168），设备首建实测 delta **3,068B**、
  build 6ms、`pool_free` 46,720B；当时 SYNTH Σ est 24,064、13 页 Σ est 84,480
  （5E-4 Task 19 起 27,136；5E-6 Task 31 起 15 页 Σ est **99,840**）。
  COM/COMPANION 的 DSYN kit 缓存由 Task 13 提供；Store 横幅的「未落盘」在 LOCAL 读
  `sloop_store_dsu_dirty()`、COMPANION 读 `fm1_dsyn` 的 `unsaved`（成功 STORE rc 0 才清）。
- **TAP 回显**：`-> DSYN kit= lane= card= knob= select` / `-> DSYN kit= lane= card= knob=
  field= value= status="…"` / `-> DSYN kit= lane= action=<STORE|USE|COPY|RESET|NAME|LANE|FROM>
  value= … status="…" [name="…"]`；`UI DSYN KNOB <flat> press|drag <dx> <dy>` 走与物理
  触摸相同的相对拖动换算。`UI DSYN PAGE 0..3` 现在选卡片（TONE/NOISE/FILTER/OUTPUT）。

#### 6. 验证入口

- `UI MEM` 的分组 Σ + 每页 `delta ≤ est`；跨组切换后源组 `built=0`（含原当前页）。
- `nav.sh` 按新顺序与新组语义更新并通过（含跨组销毁时同拍输入安全）。
- `scripts/inject/store.sh` 覆盖 FILE 组：`UI projects/presets` 截屏 + `TAP` 动作 +
  `UI MEM` 组水位断言（FILE Σ ≤ 预算、离开 FILE 后两页回 `UNBUILT`，含原当前页）。
- 九页既有截屏基线只允许页签区差异（页面区像素不变）；差异证据按 AGENTS §5.4 晋升。

#### 7. 落地（P4-B Task 11，2026-11-22）

- 组表 `k_groups[]`（ui.c）：PLAY{PLAY} / TRACKS{TRACKS} / EDIT{GLOBAL,FX,ANALOG,FM6,
  SAMPLE} / SEQ{STEP,TRANSPORT} / FILE{PROJECTS,PRESETS}。组签固定槽位（P4-B 时 5 组 176×32 @ y=4；
  P4-C Task 11 起 6 组、168×32），无已注册页的组隐藏并压缩排布（Task 12 起 FILE 已注册、
  Task 11 起 SONG 已注册，6 个组签常显）；子签固定 5 槽
  复用（176×30 @ y=38），**单页组（PLAY/TRACKS）子行留空**；层键提示在下行右侧
  （x∈[936,1170]，LONG_DOT），SLOOP 标题在上行右侧（−24,6）。页面区仍是 y=72、1280×720。
- `TAP` 对 y<72 一律 miss（页签切换走 LVGL 回调 / `UI` / `KEY tab`）；面板命中几何
  由 `theme.h` 的 UI_GROUP_*/UI_SUB_* 宏与注入脚本 `group_tab_probe/sub_tab_probe` 同源。
- `show_page()` 的组作用域顺序与 `destroy_group_pages()` 落在 ui.c；目标页构建失败也
  销毁源组（否则两个组的页面在错误态下并存）。`s_group_build_ms[]` 记录跨组进入/组内
  首建的耗时（`UI MEM GROUP … build_ms`），每页另有 `build_ms`。
- `sloop_ui_page_order_next()` 是 `TAB` 的唯一顺序来源；`sloop_ui_page_count()` 保留为
  注册表计数（不再用于轮转）。
- 手指路径（R32）：console `UI TAB <group>` / `UI SUB <index>` 与物理组签/子签**共用**
  同一动作函数（`group_select_locked`/`sub_select_locked`）——TAP 对 y<72 一律 miss，
  这是唯一能机器覆盖手指导航的入口；`UI SUB` 在单页组（子行为空）与越界时回
  `UI ERR sub <n>`，`UI TAB` 对未注册页的组回 `UI ERR group <NAME>`。
- 切页作废旧请求（R30）：`show_page()` 顶部 `sloop_ui_cancel_pending_page()`——同一
  30ms 拍内 `KEY tab` 排队后紧跟手指点击时，点击胜出、待切页被丢弃（定时器路径
  邮箱已消费，为 no-op；console 同步切页另有一次幂等清空）。
- 验证：`nav.sh` ①–⑧（⑤ 组作用域：EDIT→SEQ 后 EDIT built=0、同组只改显隐、
  build_ms `0 < x ≤100ms`；⑥ 手指导航：点组进上次子页且记忆跨往返、跨组点组销毁
  源组并建目标首个子页、子签同组切换不重建、同拍 `KEY tab` + `UI TAB` 点击胜出、
  SONG 单页组 built=0；⑦ TAB 全 12 页轮转 `…→TRANSPORT→SONG→PROJECTS→PRESETS→PLAY`，
  异步切页用 `STATE SNAP` 轮询等落地；⑧ PLAY↔TRACKS ×10 的池往返）；`params.sh` 的
  池口径改为组作用域（同时只常驻一个组，`GROUP EDIT sum_delta` + `pool_free ≥20KB`）；
  DI-19 由「store→params 不重启」现场收口；`song.sh` 覆盖 SONG 组（见 §7.2）。

#### 7.1 FILE 组两页落地（P4-B Task 12，2026-11-22）

- `k_builtin_pages[]` 追加 `{APP_PAGE_PROJECTS,"PROJECTS",…,8192}` 与
  `{APP_PAGE_PRESETS,"PRESETS",…,12800}`；FILE 组签从此显示、`TAB` 轮转含两页、
  `UI MEM GROUP FILE` 给 built/sum_est/sum_delta/build_ms。
- 页内只留状态行（页名由下行子签承担）、按钮/格子用**单对象可点击 label**（不带
  `lv_button` 的子 label）：36 个对象（32 格 + 状态 + 3 按钮）压到 12.3KB。样式
  `lv_style_t` 只初始化一次（`static bool done`）——组作用域会反复销毁/重建页面，
  重跑 `lv_style_init` 会漏掉已分配的 props 数组。该纪律现在**全部页面**遵守
  （评审 R34 补齐 TRACKS/STEP；10 次 PLAY↔TRACKS 往返 `pool_free` 变化 0，见 ADR-008 §3 注）。
- `TAP` kind：`SLOOP_TAP_FILE_SLOT`（a=页 b=槽）与 `SLOOP_TAP_FILE_ACTION`
  （a=页 b=槽 v=0 save/1 load/2 erase）；PRESETS 的版面顺序（LOAD/SAVE/ERASE）与
  动作语义（0/1/2）由 `k_btn_act[]` 显式映射（首轮设备实测踩到：按版面当语义 ⇒
  SAVE 按钮发出了 LOAD）。console 回显 `-> FILE <page> slot=k select|action=… status="…"`。
- 状态行 `theme.h` 的 `ui_file_status_text` 单点映射（屏幕文本 + TAP 回显同源）；
  键盘 ←/→ 选槽、`ENTER` = LOAD（`sloop_ui_file_{slot_move,load}`，输入路径不碰控件）。
- 预算与峰值见 §5；实测：`store` 场景 ⓯ 的 FILE sum_delta 19,936B ≤ sum_est 20,992B，
  两页 delta 7,572–7,764 / 12,228–12,276 ≤ 8,192/12,800，过渡峰值 free 7,308–7,840B；
  PLAY↔TRACKS ×10 的 `pool_free` 变化 ≤84B（`styles_init` 每页只跑一次，评审 R34）。

#### 7.2 SONG 页与六组导航（P4-C Task 11，2026-11-23）

- **组表**：`k_groups[]` 插入 `{"SONG", 1, {APP_PAGE_SONG}}`（SEQ 与 FILE 之间）；
  `SLOOP_UI_GROUPS` 5→6，组签宽 176→**168px**（6×168+5×8=1,048，右端 1,064 =
  1,280−216 reserve；子行 5 槽仍是 176px/928）。`APP_STATE_PAGES` 11→12，`APP_PAGE_SONG=11`（id 排在最后，
  既有页 id 不变），console 页名表追加 `song`；`UI TAB song` / `UI SUB` 的令牌不变
  （单页组 `UI SUB 0` 回 `UI ERR sub 0`）。`TAB` = 组顺序扁平轮转
  （…TRANSPORT→SONG→PROJECTS→PRESETS→PLAY）。
- **页面**（`page_song.c`，35 个单对象可点击 label，无 `lv_button` 子对象）：
  - 状态行 (24,20) 20pt 两行：`SONG <SONG|LOOP> <STOP|PLAY> BAR n LIVE <A-D|-> READY
    <ABCD 位掩码>` + `REC <OFF|ARM|REC> CHAIN <n/i|-> LAST <none|NO SONG|N> | <动作结果>`；
    存储未就绪 → `SONG  NO STORAGE`，所有动作只回状态、不发命令。
  - A–D 卡 (24,96) 288×104：`A\nUSED[\nLIVE]`/`A\nEMPTY`，选中 = 6px UI_ACCENT 描边 +
    UI_PANEL_SEL 底；点卡设选中 section（链采集中同一 tap = 追加进临时列表）。
  - 动作行 y=216（140×48 ×4，x=24+i·148）：`STORE`/`LOAD`/`ERASE`/`JUMP`（JUMP =
    live loop 播放中的下一小节 section 请求，**绝不用 project LOAD**）；右侧
    x=640 起：`SONG`（模式切换，SONG 模式黄底）/`CHAIN`（链采集中变 `COMMIT` 并黄底）/
    `CANCEL`（仅采集中显示）/`REC`（SONG REC，armed/recording 黄底）。
  - 16 项歌曲顺序（2×8，148×60，x=24+c·153、y=300+r·70）：`01 A 4`；count 之外
    `01 --` 暗色；选中 = 4px UI_ACCENT 描边。
  - 配置行 y=456（140×52 ×6）：`SCENE`（循环 A→D）/`BARS-`/`BARS+`/`COUNT-`/`COUNT+`/
    `LOOP`（文本随状态 `LOOP ON|OFF`，黄底 = ON）。
- **动作 = 一条状态层命令**：STORE/LOAD/ERASE/JUMP = `CMD_SECTION_*`；SONG =
  `CMD_SONG_MODE`；REC = `CMD_SONG_REC`；CHAIN/CANCEL = `CMD_CHAIN_*`；六个配置 chip
  各一条 `CMD_SONG_SET`（整份 cfg 随命令下发，count 1..16/bars 1..64 由状态层/引擎
  钳位；页面不直接写上游全局）。值一律写后回读，失败显示 `EMPTY/INVALID/BLOCKED/
  FROZEN/ERROR` 并置红字。**COUNT+ 的 seed 规则**：只把结构非法的槽（`scene>3` /
  `bars==0` / `bars>64`）写成 `A4`；合法 tail 原样保留——`COUNT-` 不抹 arrangement 里的
  项，`COUNT+` 放回时不得覆盖已持久化的编辑（设备断言：8 项、项 5=`C9` → COUNT-4 →
  COUNT+5 后项 5–8 仍是原值、只有从未初始化的项 9 才 seed 为 `A4`）。保留 `A4` 的理由：它是上游
  `arr_defaults` 的条目口径（A/4 bars），只用于从未初始化或损坏的槽，不是对合法项的默认覆盖。
- **chain = SAVE 层 begin/commit**：第一次按 CHAIN = `CMD_CHAIN_BEGIN(选中 section)`
  （立即作为普通 `live_req` 排队、清旧 chain）；链中 tap A–D 卡只进 ≤8 项 UI 临时
  列表（空 scene 也在列表里）；再按 = `CMD_CHAIN_COMMIT`（整份校验/原子安装）；
  `CANCEL` = `CMD_CHAIN_CANCEL`。未播放时 begin/commit 由适配层回 blocked（可见
  `CHAIN: BLOCKED`），空 scene 回 `CHAIN: EMPTY`（err not_found）且不装半条 chain。
- **键盘**：←/→ 在 count 内的条目间移动、↑/↓ 在 A–D 卡间移动、ENTER = LOAD 选中
  section（与页面 LOAD chip 同一 `CMD_SECTION_LOAD`）；SAVE/ERASE/CHAIN 只走触摸 +
  console，避免与演奏键冲突（spec §4.5 的同一条取舍）。
- **回显**：`-> SONG card=B select` / `-> SONG entry=1 select scene=0 bars=4` /
  `-> SONG <ACT> [section=A] value=<写后回读> status="<屏幕状态行>"`；失败另带
  `ERR <not_found|blocked|frozen|…>`。`sloop_ui_song_status_text()` 与屏幕同源。
- **预算与实测**（`song` 场景）：SONG delta **11,136–11,564B ≤ est 12,288B**（+6.3%–10.3%
  余量；构建 15–21ms）；SONG↔PLAY ×10 的 `pool_free` 首末差 **+16B**、单次最大下降 28B；
  SEQ↔SONG ×10（SEQ 两页全建 → SONG → 回 PLAY 稳态测量）首末差 **+84B**、单次最大
  下降 28B（无逐次增长）；修复轮复跑为 +68B / −16B（同一脚本的池历史差异，均 ≤128B；终审轮 +36/−8B；各有一轮预热以排除一次性
  文本/字形缓存）；FILE 两页全建 → 首建 STEP 的过渡峰值
  **free 9,744–9,860B ≥4,096B**。
  §5 的有序对按新表重排（SEQ→SONG 账面 60,264B 为次坏，SEQ→PRESETS 60,776B 仍最坏）。
- 文档同时把「本任务只确定预算、不注册 SONG」改为落地口径；`AGENTS` §3/§5.1/§5.4.1/§5.5
  与 ADR-008 §1/§3/§5 同步。
- **未覆盖**：人眼视觉读图（本会话无图像查看工具，用像素区扫描 + 布局几何检查代替，
  见 `task-11-visual-check.txt`）；物理触摸手感/长按不在 TAP 覆盖范围。

## STEP 深度呈现与鼓 lane 编辑（P4-C Task 9，2026-11-22）

spec §4.4 要求 STEP 格呈现 TIE/SLIDE/lvl/rat/micro/fill 并开放鼓轨 lane 编辑，同时
**不增加每格 label、不抬 STEP est（23,040B）**。落地取舍如下。

### 1. 一个自绘层，不是 64 个新对象

- 64 个格对象保持原样（bg/border 共享样式继续表达「有音/暗/焦点/播放头」）。
- 新增**唯一**一个透明、不可点的 overlay 对象覆盖 16 列网格，在 `LV_EVENT_DRAW_MAIN`
  里按每格的 `cell_view_t` 缓存自绘：文字（`lv_draw_label`）与小方块/内框（`lv_draw_rect`）。
  这样没有每格 label / 每格事件回调（64 个 `lv_event_dsc_t` 约 2KB 池，会顶破 est 余量），
  池增量只有 1 个对象量级。
- 文字使用**静态缓冲**（`s_note_txt/s_mic_txt/s_rat_txt`，`text_local=0`），绘制任务只
  引用它们，不在每帧做池分配；文本只在视图签名变化时重写。
- 脏检查：每格保留 1 字节样式状态（原有）+ 1 个 32-bit 视图签名；签名变化才
  `lv_obj_invalidate_area(overlay, 格矩形)`——只重画那一格，不整屏重画。样式变化
  （亮/暗/隐藏/描边）本身会失效该格区域，overlay 在该区域的重入绘制因此同步。
- 样式 `lv_style_t` 仍然只初始化一次（R34）：本任务没有新增共享样式。

### 2. 格内视觉编码（图例写在页面底部两行提示里）

| 状态 | 呈现 |
|---|---|
| NOTE | 轨色实心格 + 音符名（最多 4 个，2×2 槽）；名字颜色 = 每音符 lvl：白 NORM / 黄 HARD / 灰 SOFT / 深灰 GHOST |
| TIE | 空心：格底是面板色 + 轨色内框（inset 3px）+ `TIE` 文本（暗格用 45% 轨色）——与实心 NOTE 明确不同 |
| CONT | 该音符（`SF_CONT(k)`）名字**正下方** 12×2 白色短横线（长音从前一步延续；每音符独立，k=1/3 不会画到 k=0/2 的名字旁）；状态行在音符名后加 `*` |
| SLIDE / ACCENT | 顶条白色 `S` / `A`（`SF_SLIDE` / `SF_ACCENT`） |
| fill | 顶条 `F`（fill-only，黄）/ `N`（no-fill，灰）；normal 不画 |
| micro | 底条 `m±n`（`m+5` / `m-31`，灰） |
| ratchet | 底条 `xN`（N = 该步最大击打数 = rat+1，白） |
| DRM | 4×4 lane 网格：亮 dot 按 lane lvl 着色（橙 NORM / 白 HARD / 灰 SOFT / 深橙 GHOST），空格是暗色小方块（`UI_PANEL_SEL`），选中 lane 有白色 ring；顶/底条同上（鼓步的 fill/micro 由快照 `dstep[].fill/micro` 投影）。鼓格底色**保持空格样式**（不用聚合 `on` 填满鼓轨橙——同色的 NORM dot 会不可见），活动完全由 dot 表达 |

状态行（右上 600px）由**聚焦步派生**（不再是「最后一次动作」）：合成轨
`T1 S3 NOTE C4* E4 LVL H RAT x2 MIC +5 FILL F SLD ACC`（轨色），鼓轨
`DRM S6 LANE 6 OPEN ON LVL N RAT x1 MIC +0 FILL -`（橙）。焦点/选 lane 变化立即可见，
TAP 与键盘走同一投影。

### 3. 鼓 lane 选择与原始位图编辑

- **数据**：`sloop_core_snapshot_t` 追加 `dstep_raw[16]`（窗口列的原始 16 lane
  on/lvl/rat，`sloop_dstep_t` 同型；定义移入 sloop_core.h）与 `dstep[].micro/fill`；
  聚合 `dstep[].on/lvl/rat` 保持原义（`ENG SNAP`/`STATE SNAP FULL` 口径不变）。
- **动作**：触摸点 4×4 网格里的 lane dot = 选中该 lane 并切换该步该位；点格内其它位置
  = 切换当前选中 lane 的位。控件回调经 `step_activate()` 的鼓轨分支进入 `drum_toggle()`；
  `TAP` 命中 lane 后**直接**调 `drum_toggle()`（不经过合成轨分支）——两者最终是同一个
  函数、同一 `CMD_DRUM_STEP_WRITE`（整份 POD，lvl/rat 原样带回）。`drum_toggle()` 复用
  调用方的**一份** AppState 缓冲（读前快照 → 写后回读刷新），输入任务栈上不叠第二份
  ~600B 副本（`KEY STATS` 的 `input_stack_free` 是证据口）。不再只写 "PHASE 4" 提示。
- **键盘**：焦点环 = `T1,T2,T3,DRM L1..L16`（↑/↓；从 T3 下进入 L1、从 T1 上进入 L16、
  L1 上回 T3、L16 下回 T1），`ENTER` = 切换聚焦步的选中 lane 位。lane 是 UI 局部态
  （`page_step.c` 静态字节，跨组重建保留），console `UI LANE [<0..15>]` 读写同一状态
  供脚本断言；非 STEP 页 ENTER/↑/↓ 语义不变（FILE LOAD / 焦点轨）。
- **TAP 回显**：`-> STEP drum step=k lane=n bit=b CMD_DRUM_STEP_WRITE mask=0xNNNN`
  （`sloop_tap_result_t` 的 a=lane b=绝对步 v=mask d=bit err=0）。mask/bit 是**写后
  回读**的状态层真值；写入被拒（诊断冻结等）改回
  `-> STEP drum step=k lane=n ERR <frozen|invalid|blocked|full|error> mask=0xNNNN`，
  其中 mask 是未变的真值——不按本地翻转结果伪造成功（设备用例：`ENG FREEZE ON` 后
  TAP 回 `ERR frozen mask=<写前值>`，`SEQ DSTEP` 不变）。
- **选中 ring 的范围**：白 ring 画在**每个**鼓格的同一 lane 上，不只焦点格——扫一行
  就能看到「下一位会落在哪个 lane」（点格内空白正按选中 lane 写位）；代价是 16 个白框。
- **鼓行观感取舍**：鼓格底色固定「空格」样式（活动只由 lane dot 表达），换取 NORM
  橙色 dot 与格底的对比；失去的是旧版「整格填满鼓轨色 = 该步有 hit」的远看提示。
  逐 lane 可读性优先（spec §4.4 的深度编辑目标）。
- **触摸几何**：`DRUM_GRID_X0/Y0=8/30`、`DRUM_LANE_PITCH=14`、dot 8×8（格内坐标），
  注入脚本 `drum_lane_xy()` 与建/画用同一组宏。

### 4. 容量与验证

- STEP est 保持 **23,040B**；实测 delta 应只比旧值（21,788B）多 1 个 overlay 对象量级。
  若超 est：先减字形/对象，不调大 est 或池（ADR-008 规则）。
- 设备证据：`step_edit` 场景 ②e/②f（TIE≠NOTE 空心、S/F/m±/xN/HARD 像素；2 音符和弦
  上 CONT 在 k=1 的标记必须落在 k=1 名字下方（x+38 起）且 k=0 名下无横线、也无旧实现的格左缘竖条，引擎真值
  `flags==0x10 note=62,60`；鼓 dot 选中+位图往返、键盘 lane 环与 ENTER；`ENG FREEZE ON`
  的 TAP 回 `ERR frozen` 且位图不变；窗口 len=8 的隐藏鼓列 TAP miss；合成轨 ENTER 无
  op；`UI LANE` 越界回 `UI ERR lane`）与 `nav` ②（鼓轨 TAP 写位图、焦点落鼓轨、ENG 只有
  该 dstep 行变化）；PNG 逐像素区扫描 + 人眼视觉读图（像素扫描不能代替人眼），证据按
  §5.4 晋升。
- 未覆盖：CONT 的**演奏时序**（是否真的持续发声）属 host `seq` 门禁与听感项，本页只
  呈现标记；鼓 lane 的 vel（lvl/rat 编辑）留给 TRANSPORT 聚焦步工具（Task 10）。

## TRANSPORT 录音、fill 与 pattern 工具区（P4-C Task 10，2026-11-22；**页面 5D-2 Task 6 已退役**，以下为历史设计——走带在 LIVE 工具条、pattern 工具在 Sequencer 第二行、REC 配置在 TOOLS）

走带三件套（PLAY/STOP/BPM±）保持；**4 个走带按钮也收敛为单对象可点击 label**，新增区全部是**单对象可点击 label**
（18 个 chip：3 录音/fill + 6 聚焦步字段 + 9 pattern 工具），不引入
`lv_button + 子 label`（对象数翻倍，预算装不下）。

### 1. 布局（页面区相对坐标；绝对 y = 页内 y + 72）

| 区 | 几何 | 内容 |
|---|---|---|
| 走带状态 | (48,264) 28pt 单行 | `PLAYING`/`STOPPED`；有工具动作后追加 `   <动作>: <结果>`（失败红字、N/A 黄字、其余主文本色）——**不新增状态行对象**；`status="…"` 的 console 回显与屏幕**同源**（`sloop_ui_transport_status_text`） |
| 聚焦步摘要 | (48,320) 20pt 两行 | 第一行 `TRACK n STEP pos / len`（**选中轨**的播放头/LEN）；第二行 `T<ft+1> S<abs+1> LVL N RAT x1 MIC +0 SPAN 1 SLD -`（鼓轨 `T4 S<n> DRM L<lane> …`）——`T<ft+1>` = **焦点轨**、`S<n>` = 引擎绝对步（**1 起**，与 STEP 页列号同口径；第一行的 `STEP pos / len` 是 step_pos 原值 = 0 起）（工具的目标；与第一行的选中轨可以不同）；label 颜色 = **焦点轨色**（工具写的那条轨） |
| 录音/fill | y=384，56 高 | REC (48,140)：五态文本 `REC OFF`/`REC ARM`/`REC ON T<n>`/`REC CNT T<n>`/`FREE TAKE` + 底色（黄 arm / 红 record / 橙 count-in / 绿 free take）；take 结果（`TAKE n BAR` / `TAKE DROP`）latch 在**同一 chip**（仅 OFF 时显示，下一次 REC 动作清除）——不占用工具状态行，避免与同一拍的动作结果互相覆盖；FILL (200,120) `FILL`→`FILL ON`（黄底）；NEXT (328,120) `NEXT`→`NEXT ARM`（黄底） |
| 聚焦步字段 | y=464，88×56、间距 8（x=24+i·96） | `LVL` `RAT` `MIC-` `MIC+` `SPAN` `SLIDE`；SLIDE 打开时黄底 |
| pattern | x=792 起 | y=292 `ROT-`/`ROT+`/`LEN x2`/`LEN /2`（100 宽）；y=360 `TRANS-`/`TRANS+`（120）+`UNDO`/`REDO`（84）；y=428 `CLEAR T<n>`（432，破坏性动作单独一行，文本显示目标轨=选中轨） |
| BPM | 既有 (900,40)/(880,72)/(860|1000,140) | 不变 |

### 2. 动作（一个 chip 一条 EditCmd；控件回调/TAP/键盘共用一个 `tr_action`）

| chip | 动作 | EditCmd |
|---|---|---|
| REC | 切换 | `CMD_REC_TOGGLE`（状态机在上游：arm/off/record close） |
| FILL | 保持电平切换 | `CMD_FILL_CONTROL a=1-held` |
| NEXT | 脉冲 | `CMD_FILL_CONTROL b=1`（只翻转 `fill_arm`，不读写 held） |
| LVL | 响度循环前进（GHOST<SOFT<NORM<HARD） | `CMD_STEP_EDIT op=lvl`（鼓轨 = `CMD_DRUM_STEP_WRITE`，写选中 lane 的 2-bit 字段） |
| RAT | x1→x2→x3→x4→x1 | `CMD_STEP_EDIT op=rat`（鼓轨同上） |
| MIC-/+ | nudge ±1（-32..31 UI 钳位） | `CMD_SET_MICRO` |
| SPAN | 目标长度 +1（到本轨 LEN 回 1） | `CMD_STEP_EDIT op=span` |
| SLIDE | 切换 | `CMD_STEP_EDIT op=slide` |
| ROT± / TRANS± | ±1 | `CMD_PATTERN rotate/transpose`（选中轨） |
| LEN x2 / LEN /2 | ×2 或 ÷2 | `CMD_PATTERN length arg=±1` |
| CLEAR / UNDO / REDO | — | `CMD_PATTERN clear/undo/redo`（选中轨） |

- **值一律写后回读**（TAP 回显 `value=` 与屏幕状态行同源）：失败时报写前真值 + seq_status，
  不按本地计算结果伪造。`CMD_FILL_CONTROL` 是唯一例外：状态层不重取 rec 投影（`sloop_seq_rec_read`
  会消费一次性 take 结果），回显用命令写入的电平/翻转后的待命。
- **LVL/RAT 作用于聚焦步的第 1 个音符**（`index=0`）：STEP 页没有音符光标；**SPAN 以可见
  TIE 链长度为基准**（POLY 长音在后续和弦下方的 CONT 延伸不在快照里）。两条都记入
  `docs/deferred-issues.md` DI-30，属已知近似而非协议偏差。
- 鼓轨：LVL/RAT 改**选中 lane**（STEP 页 `UI LANE`/↑↓/点 dot 的同一字节）；SPAN/SLIDE
  不适用——不发命令、回 `ignored (not_synth)`、芯片灰字；TRANSPOSE 由上游拒绝（`ERR invalid`）。
- **触摸只保留常用方向**：LVL/RAT 是循环按钮、SPAN 只 +1（到 LEN 回 1）；反向由键盘
  ↑/↓ 提供（见 §3）。MIC 保留 ± 两个 chip（nudge 双向是常用操作）。

### 3. 键盘（ADR-006）

TRANSPORT 页：`←/→` 在 8 个工具字段环上移动（LVL,RAT,MIC,SPAN,SLIDE,ROT,LEN,TRANS），
`↑/↓` 调焦点字段（LVL/RAT 双向循环、MIC ±1、SPAN ±1、SLIDE 切换、ROT ±1、LEN ×2/÷2、
TRANS ±1），`ENTER` = +1/切换——与参数页「焦点 + ↑/↓ 调值」同一模型。焦点画成该字段
chip 的 3px 白描边，是 UI 局部态（跨组重建保留）；console `UI TOOL [<0..7>]` 读写同一状态
供脚本断言。触摸点任一字段 chip 也把焦点落过去。

### 4. 回显（console `TAP`；脚本断言口）

`-> TRANSPORT <CMD> <op> value=<写后回读>`，例如
`-> TRANSPORT CMD_STEP_EDIT lvl value=3` / `-> TRANSPORT CMD_DRUM_STEP_WRITE rat value=1` /
`-> TRANSPORT CMD_PATTERN rotate value=1` / `-> TRANSPORT CMD_FILL_CONTROL hold value=1`；
失败回 `-> TRANSPORT <CMD> <op> ERR <not_found|invalid|full|blocked|frozen|error> value=<写前真值>`，
鼓轨上的 span/slide 回 `-> TRANSPORT CMD_STEP_EDIT span ignored (not_synth) value=0`。
令牌与 STEP 鼓格共用 `seq_status_token()`（同一 `app_seq_status_t` 词表）。

### 5. 容量与验证

- **est 9,216B（计划上限），实测 delta 8,248–8,716B**（21 次首建读数）（`UI MEM`：`页面构建 page=TRANSPORT(3)
  池增量=8668B 预算=9216B 池剩余=38172B 耗时=12ms`）。18 个新对象 + 既有 8 个对象
  = 26 个对象（旧的 4 个 `lv_button` + 4 个子 label 也收敛成 4 个单对象大 chip）。
  余量 +5.7%（对最大 8,716）低于 ADR-008 常态 +10–23%——这是**计划锁定的上限**（SEQ→PRESETS 有序对
  的账面余量只剩 168B），与 FILE 两页（+4.4%/+5.5%）同一处理方式：不抬 est/池，靠
  `free ≥ est` 与实测峰值门禁兜底。
- 设备证据：`transport` 场景 ⑩a–⑩i（REC 五态、fill 两变量、LVL/RAT 循环、MIC ± 与 31
  钳位、SPAN TIE 往返、SLIDE、空步 `ERR not_found` 且逐字段不变、鼓 lane 读改写与
  `not_synth`、pattern 六动作、鼓轨 TRANSPOSE 拒绝、`LIVEHASH` 快照还原、键盘焦点环与
  ↑/↓/ENTER、`UI MEM` 的 est/delta 与 `GROUP SEQ sum_est=32,256`、截屏像素抽检）。
- 未覆盖：人眼视觉读图（本会话无图像查看工具，用 §5.4 的像素区扫描代替，见
  `task-10-visual-check.txt`）；物理触摸手感与长按/连发不在 TAP 覆盖范围。

## MIDI PATTERNS 页（5E-5 Task 24，2026-12-09）

Sloop Go `MidiBrowserScreen.kt` / `ClipUi.kt` 的本机 pattern 库页。定位：**SEQ 组第 3 张子签**
（页 id 22、页名 `patterns`、`UI SUB 2`），用途是「载入某个 MIDI pattern → 去卷帘编辑」；组数仍
8（`SLOOP_UI_GROUPS` 不动），`TAB` 扁平序多一页（… LIVE → PATTERNS → SONG …）。

- **版式**：一个无样式全页自绘对象（`page_patterns.c`，1280×648，`DRAW_MAIN`）：
  页眉 `MIDI patterns` + `Piano roll` / `Drums` 自绘 chip + 右侧状态行；列表 8 行可见
  （行高 70 + 间距 4，触摸上下拖动按行滚动）；每行 = 缩略图 + 名字 + `<steps> steps - <n> notes|hits>`
  + `Load` / `Rename` / `Delete`；空列表显示「从卷帘保存」提示。几何与命中在
  `page_patterns_layout.h`（纯数据，`knob-test` 同源），绘制与命中不另抄坐标。
- **数据边界**：页面只读 `sloop_patterns_list`（文档化只读例外，同 PROJECTS）；缩略图按名字缓存
  （`sloop_patterns_read`：鼓 = 用到的 lane 各行 × 64 列格子，钢琴 = 最低..最高音高归一成 ≤16 行
  的条）；Rename/Delete/Save 经 `sloop_patterns_*`。列表在页面切回时立即重扫、驻留时每 2s 刷新，
  坏文件不阻塞（状态行 `n BAD FILES`）。
- **Load**：目标 = 钢琴当前选中合成轨（选中鼓轨则回 0）/ 鼓轨 3；COMPANION 先 `CMD_SELECT_TRACK`
  并等 `sloop_ui_steps_valid`（≤3s）。`sloop_ui_pattern_apply` 用 `seq_clip_to_track`（整轨替换、
  LEN 撑到 clip 长度），LEN 变了先一条 `CMD_SET_PARAM{P_SLEN=29}`，钢琴一条 `CMD_STEP_WRITE`、
  鼓每步一条 `CMD_DRUM_STEP_WRITE`；丢音数显示在状态行。
- **Rename / Delete**：共享文本模态（≤40，5E-5 把模型上限 32→40）；Delete 3s 内二次点按确认。
  Save/Rename/Delete 走带中拒绝（`sloop_ui_transport_active`，COMPANION 看设备 playing）；
  Load 允许在走带中下发。
- **预算**：est **4,096B**（spec §5.1 计划上限，不得上抬），设备实测首建 delta **476B**
  （单对象 + 缩略图缓存 PSRAM）；SEQ Σ est **6,656**（当时 14 页 Σ est 91,648；5E-6 Task 31
  起 15 页 Σ est **99,840**）。`SLOOP_TAP_PATTERNS`
  按只增不重排追加为 58（spec §5.1 的 54 已被 5E-1 `SLOOP_TAP_TEXT` 占用）。
- **验证**：`knob-test` 的 PATTERNS 命中矩形 + 15 页/9 组/Σest 99,840（5E-6 Task 31B 实测）；设备 `UI patterns` / `UI MEM` /
  `PAT LIST|LOAD|SAVE|RENAME|DELETE` / TAP 全链路；截屏 `patterns default|drums`（含缩略图、行、
  按钮）目检。

## RECORDER 页（5E-6 Task 31，2026-12-09）

Sloop Go `RecorderScreen.kt` / `RecorderEditor.kt` 的录音台：FM-1 的 UAC1 音频 → 监听 / 写 WAV，
压限配置与四张分析器。定位：**第 9 组 REC 的唯一页**（页 id 23、页名 `recorder`、组签 `REC`）。

- **版式**：一个无样式全页自绘对象（`page_recorder.c`，画布 1280×632、屏幕 y∈[88,720)，`DRAW_MAIN`）：
  页眉（`RECORDER` / `Rec|Stop` / `mm:ss` / `Test` / 右上状态徽章 `READY|REC|NO FM-1|NO SD`）+
  设置行（`NAME <prefix>` / `+ date` / 只读 `WAV 44.1k 16 bit 2 ch SD ~10.6 MB/min`）+
  三张旋钮卡（Compressor 6 / Limiter 2 / Waveform 2，卡头 COMP / LIM 开关）+
  四张分析器卡（2×2：Spectrum 192 点折线 / Waveform 256 列 min-max / Pan 半圆 / Level 双条 + clip + GR）+
  底部状态行与 `REC -> /sdcard/REC` / `Input test: levels only` / `NO SD CARD` 提示。
  几何、旋钮格与命中的唯一来源是纯头文件 `page_recorder_layout.h`（`knob-test` 同源）。
- **数据边界**：页面只读 `app_state_t.media_rec` / `sloop_rec_state()`（名字前缀）/ `sloop_rec_dyn()` /
  `sloop_fs_ready(FS_SD)`（**只读、不触发 SD 挂载**）；写只走 `sloop_rec_monitor/record_ex/record/
  set_name/set_date/set_dyn`（媒体服务，与 Samples 页同层），不碰存储与引擎。分析器快照
  `sloop_rec_an_t` 一次 `heap_caps_malloc(MALLOC_CAP_SPIRAM)`，每 100 ms `sloop_rec_analyze` 一次；
  四张卡全关时不调用（省 CPU），每张卡画 `OFF`，`valid=0` 画 `NO SIGNAL`。
- **旋钮**：环带命中（半径 40、带 28..50，中心与格角不响应——与 SOUND/DSYN 同一套数学）+ 相对拖动
  （270° = 整个值域）+ 键盘 ←/→ 焦点、↑/↓ ±1。值域是服务字段原始单位（`ratio10`/`rel10`/`ceil10`/
  `limrel10`），ZOOM 是页内纯显示量（原始单位 10 ms，对数域），SPEED 5..100%。
- **录音**：`Rec` 要求 `uac=1`（否则 `NO FM-1`），先开监听再 `sloop_rec_record_ex(true,false)`（SD 由
  服务内部按需挂载，无卡/IO 失败映射 `NO SD` / `REC ERR <token>`）；`Stop` 关闭文件并显示
  `SAVED <path>`；`Test` 切换监听（`INPUT TEST` / `TEST OFF`）。
- **预算**：est **8,192B**（spec §5.1 计划上限，不得上抬），设备实测首建 delta **460–488B**
  （单对象 + PSRAM 快照）；REC Σ est 8,192、15 页 Σ est **99,840**。`SLOOP_TAP_RECORDER = 55`
  按只增不重排追加（56 起是 SAMPLE_UI / DSYN_ACTION / PATTERNS）。
- **验证**：`knob-test` 的 RECORDER 命中矩形（按钮 / 设置行 / 10 旋钮 / 4 分析器开关 / ZOOM 对数拖动）
  + 15 页/9 组/Σest；设备 `UI recorder` / `UI MEM`（est 8,192、delta ≤ est）/ `UI TAB REC` /
  `UI SUB 0` 越界 / `TAP` 的 Rec·Stop·Test·旋钮·分析器全链路 + `REC INFO`/`REC DYN` 对账；
  截屏 `recorder-default|recording|test` 目检与像素锚点（标题文本 >120、按钮 accent/红 >2,000）。
  **已知限制**：录音中 SD 写盘期间 SCR 取帧会与异步 flush 竞争而撕裂（实测 monitoring 的 10 Hz
  重画时确定性出现），录屏状态截屏须在监听关闭下拍（见 `docs/deferred-issues.md`）。

## 5F 现行模型（取代 §导航信息架构 的页签与组作用域）

5F 起（机器侧 2026-12-10，ADR-018）的导航结论：

- **一条 72px 壳**：左簇播放/停止（48×48）+ `⋮` 页菜单（48×48）+ 页标题，右区主状态
  （链路/执行端/proto/错误）+ 次状态（队列深度 + 层键）。页面区原点仍 y=72，15 页布局与
  TAP 坐标零改动；壳 6 个对象计入 `base`，不占页面 est。
- **页菜单**：`⋮` 或 `Ctrl+TAB` 打开单对象自绘浮层（x=124、y=8、w=400、17 行 × 40px =
  15 页 + 分隔 + Undo/Redo）；打开建、关闭删，面板外点击只关菜单不透传。菜单序 = 新的扁平页序
  （SEQ→LIVE→PATTERNS→SONG→SOUND→MIXER→SAMPLE→DSYN→FM6P→TOOLS→PROJECTS→PRESETS→SYSTEM→DEVICE→RECORDER）。
- **单页作用域**：任何切页 =「建目标页 → 切到目标页 → 销毁其它所有已建页」；同页重入不重建。
  组概念退出生命周期，`SLOOP_UI_GROUPS`/`sloop_ui_group_*` 与 `UI TAB/SUB` 已删除
  （旧令牌回 `UI ERR tab_removed`）。
- **容量不变量**（取代组有序对记账）：`base + est(源页) + est(目标页) + 4,096 ≤ 63,120`。
  实测 `base = 9,400B`（SEQ，`pool_used 10,584 − delta 1,184`）；按 est 的最坏对
  PRESETS 12,800 + FM6P 10,240 = 23,040B ⇒ `9,400 + 23,040 + 4,096 = 36,536B`，余
  **26,584B**。实测 `presets↔fm6p` 峰值 `pool_free` **38,528B**；nav ⑩ 记录的实测最坏对
  `projects→presets` **34,096B**（门限 4,096B）。15×14 = **210/210** 有序对通过。
- **`UI MEM` 口径**：首行 `pool_used/pool_free/pool_total/registered/built/failed/sum_est/
  reserve/page=<console 页名>/lvgl_stack_free`；`built ≤1`、无 GROUP 行；每页仍按注册序打印
  `state/est/delta/build_ms`。`page=` 是当前页，`sum_est` 仍是全部注册页 est 之和（不是占用
  预测），`reserve` 只是展示值。壳/菜单不计入任何页面的 `est`/`delta`。
- **不变量保持**：页面注册表、懒建、`free ≥ est` 构建前门槛、构建失败可见性、TAP 等价性、
  页面数据边界、页 id 与 `APP_STATE_PAGES` 全部不变。

> 详表、选项与迁移见 ADR-018 `docs/design/018-shell-menu-single-page-scope.md`；键盘见
> ADR-006；页面 est 门槛见 ADR-008。
