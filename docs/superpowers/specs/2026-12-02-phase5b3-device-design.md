# 阶段 5B-3 规格：Device 页（连接状态表）

> 本文件是 5B-3 的实施依据；总设计 `docs/superpowers/specs/2026-11-26-phase5b-sound-mixer-device-design.md` §5.5 的细节在这里定稿。
> 参照：Sloop Go `DeviceScreen.kt` 与 `screenshots/11.png`。整理日期：2026-12-02。
> **交付记录（2026-12-03，5B-3 收口，机器侧）**：本规格已落地于 `feat/phase5b3`，收口报告 `docs/dev/closeout-phase5b3.md`。
> 交付 = `state_link_t` + `state_set_link_provider`（state-test 49/49）、`page_device.{h,c}`（页 id 19、est 3,072 / 实测 delta 364–380B、
> 14 页 / Σest 124,928）、console `UI DEVICE`（精确大写，§3.4）、`device.sh`（已接 149/0 · 未接 148/0）、矩阵 28 条目。
> 与规格的出入：§3.1 的 INFO 八字段改为只在 `info.valid` 时拷入（Task 7 修正，未接时曾携带陈旧字段）；§5 的升级行判据
> **不含** `need_upgrade` 的版本前缀项（终审 M1，5C 对齐）；Sloop Go 参照物是 `ConnectScreen.kt`（固定副本里没有
> `DeviceScreen.kt`）。附带修掉 DI-74（`AUD VOL` 后 `main` 假栈溢出重启，与规格无直接关系，见收口报告 §5）。
> **保留**：30 分钟 soak 已 PASS（`9ce6688`、FM-1 未接；但 soak 会改动工作工程，DI-75）；最终固件（`152f00c` = `9ce6688` 固件）的已接条件复验已通过（十二条场景 0 FAIL、矩阵 27/28 + 1 SKIP、heap OK）；仍是外部门禁：人眼目检（`screenshots/11.png`）、真机触摸、FM-1 冒烟步骤 5–7。

## 1. 目标与非目标

**目标**：新增只读的 **Device** 页，一屏列出 FM-1 链路状态（连接/设备/接口/版本/协议/升级提示/收发统计）与 Tab5 侧固件信息，让用户不用接串口就能判断「联动为什么没生效」。

**非目标**：不在页面上做任何写操作（不连接/断开/升级——固件升级是项目级非目标）；不做自动刷新以外的轮询加速；不改 USB/会话层行为；5C 的双向同步不在此页。

## 2. 现状（代码事实）

- 链路只读口：`usb_fm1_get_status(usb_fm1_status_t*)`（host_ok/link/vid/pid/product/midi_interface/ep_in/ep_out/rx_frames/tx_frames/rx_drops/open_fail）；`fm1_session_info_cached(fm1_info_t*)`（valid/version/nengines/p_count/g_count/nstep/pe0/ntrk/proto）；`fm1_session_stats(fm1_session_stats_t*)`（pings/timeouts/stray/total/changed/reload/step_changed/track_changed/watch）。
- 状态层已有「外部组件写投影」的先例：`state_set_selftest_result/available`（`sys_selftest.c` 调用）；`app_state_t` 由 `state_get_copy` 给 UI 副本，内部互斥串行化。
- 页表：`app_page_t` 末项 `APP_PAGE_TOOLS`(18)，`APP_STATE_PAGES 19`（`_Static_assert(APP_PAGE_TOOLS + 1 == APP_STATE_PAGES)`）；组表 9 组，`SYS = {SYSTEM}`；扁平序 13 页；Σest 121,856。
- console：`FM1 STATUS` / `FM1 INFO` 已打印同一批字段（真值口）。

## 3. 设计

### 3.1 链路投影（状态层）

- `app_state_t` 新增 `state_link_t link;`：`valid`（投影已至少填充过一次）、`host_ok`、`link`、`vid`、`pid`、`product[32]`、`midi_interface`、`ep_in`、`ep_out`、`rx_frames`、`tx_frames`、`rx_drops`、`open_fail`、`info_valid`、`version[25]`、`nengines`、`p_count`、`g_count`、`nstep`、`pe0`、`ntrk`、`proto`、`pings`、`timeouts`、`stray`、`events_total`、`watch_on`。
- `void state_set_link_provider(void (*fn)(state_link_t *out));`——`main.c` 注册一个只读提供者（读上述三个接口并拷贝）；`state_sync_from_engine()` 每拍在持锁状态下调用它填充 `link`。未注册时 `link` 全零且 `valid=false`。INFO 八字段（`version/nengines/p_count/g_count/nstep/pe0/ntrk/proto`）只在缓存的 `info.valid` 时拷入，否则全零：`fm1_session_on_link(false)` 只清 `valid` 保留旧值，投影须与 `FM1 INFO` 同义（5B-3 Task 7 修正——未接时 `UI DEVICE` 曾携带陈旧 `version`/`proto`）。
- `sloop_state` 不包含任何 USB 头（host 单测不受影响）；5C 把执行端换成 FM-1 时沿这条缝扩展。
- Tab5 侧固件信息不经投影：页面直接读 `esp_app_get_description()->version`（即 git sha）与核心版本（Task 0 核对是否已有 `sloop_core` 版本常量/函数；若无，显示上游基线常量，不新造）。

### 3.2 页面（`page_device.c`）

- 单对象自绘（一个全页 `lv_obj`，`LV_EVENT_DRAW_MAIN`），行高 36、16pt、页区 y=72 起；无焦点、无键盘动作；`TAP` 全部 miss（回显 `TAP miss x,y page=<id>`）。
- 行序（定稿）：连接状态 `● CONNECTED` / `○ NO LINK`（`link`）；设备 `product  VID:PID`；接口 `MIDI if=<n> IN=0x.. OUT=0x..`；SLOOP 版本 `version`；协议 `proto=<n> engines=<n> P=<n> G=<n> STEP=<n> E0=<n> TRK=<n>`；升级提示（`link && (!info_valid || proto != 12)` ⇒ `UPGRADE FM-1 FIRMWARE`，`UI_ERROR` 色）；收发 `rx=<n> tx=<n> drops=<n> to=<n> stray=<n>`；Tab5 `TAB5 <version>  SLOOP CORE <ver>`。未连接时中间各行显示 `-`。
- 重画：30ms 拍比较 `link` 结构签名（`memcmp` 全字段）变化才 `invalidate`；页面不持有链路数据的副本以外的状态。
- 颜色只走 `theme.h`；文案 ASCII；`EXT_RAM_BSS_ATTR`。

### 3.3 页表、组与预算

- `APP_PAGE_DEVICE` 追加在 `app_page_t` 末尾（=19），`APP_STATE_PAGES` 19→20，`_Static_assert` 同步；页名 `device`。
- 组表：`X(SYS, APP_PAGE_SYSTEM, APP_PAGE_DEVICE)`；组签文字不变（`SYS`）。扁平序 **14 页**：`PLAY → MIXER → SOUND → TOOLS → SAMPLE → DSYN → FM6P → STEP → TRANSPORT → SONG → PROJECTS → PRESETS → SYSTEM → DEVICE`。
- 预算：**est 3,072**（单对象；实测 delta ≤ est，不得抬）。

### 3.4 console

- `UI device` 切页；`UI DEVICE`（无参）只读打印投影（每行一个字段，`UI DEVICE link=<0|1> …`），供场景与文档引用；不改任何既有命令。

## 4. 场景与门禁

- `scripts/inject/device.sh` + `run_device`：自动判定 FM-1 当前是否连接（`FM1 STATUS`），按真值断言 `UI DEVICE` 各字段 == `FM1 STATUS`/`FM1 INFO`/`FM1 EVENTS` 的对应字段，截屏并做像素锚点（连接色点/断开色点、`UI_ERROR` 升级行仅在需要时出现）；池：`UI MEM page id=19 title=DEVICE est=3072 delta ≤ est`；`SEQ → DEVICE` ≥ 4,096；`TAP` miss；runner 级 LIVEHASH 入口==出口。
- 两种链路条件各跑一遍（已接 / 未接），证据记录是哪一种。
- 导航：`nav` 改 14 页、SYS 组两成员、Σest = 121,856 + 3,072 = **124,928**；`soak.py`/`soak-selftest.py`/`screenshot_matrix.py`（`device` ×2：connected / no-link）→ 矩阵 **28 条目**。
- host：`state-test` 新增投影用例（未注册 provider 全零、注册后字段拷贝、`valid` 置位、持锁语义不受影响）；`knob-test` 页表 14 页 / est。
- 场景数 **12**。

## 5. 裁决（auto 模式）与「若错代价」

| 裁决 | 理由 | 若错代价 |
|---|---|---|
| 链路经 provider 回调进 AppState（而非页面直接读 USB） | 与 5B 规格 §9 一致；状态层保持可 host 单测；5C 接入点 | 多一层间接 |
| 新增只读 `UI DEVICE` | 文本表无法用像素断言逐字段，需要机读口 | console 多一条只读命令 |
| `TAP` 全 miss、无键盘动作 | 纯信息页 | 需要交互时再加 |
| 升级提示条件 = `link && (!info_valid || proto != 12)` | 只与 `fm1_session_need_upgrade` 的**协议项**同源；**不含**它的版本前缀项（`FELUCCA SLOOP 2.8`）——`state_link_t` 没带版本政策位，proto=12 但版本超范围的 FM-1 不出升级行而 `FM1 STATUS need_upgrade=1`（5B-3 终审 M1 更正；原「与 fm1-smoke.py 同源」表述不准） | 改一个条件；5C 把版本政策位加进投影后与 `need_upgrade` 对齐（`page_device.c` 注释与 `device.sh` ① 同步） |
| 核心版本无现成常量则显示上游基线 | 不新造版本号 | 显示值与真实上游提交不对应（文档注明） |

## 6. 信息来源

`usb_fm1.h`、`fm1_session.h`、`sloop_state.h`/`state.c`、`main.c`、`console.c`（`FM1 STATUS/INFO`）、`ui_nav.h`、`knob_test.c`、`fm1-smoke.py`；Sloop Go `DeviceScreen.kt`。
