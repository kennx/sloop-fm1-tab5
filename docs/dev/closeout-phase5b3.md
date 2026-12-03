# 阶段 5B-3（Device 页）收口报告

> 分支 `feat/phase5b3`（从 `dev` `4a0c4cc` 拉出；**未合 `dev` / `main`**，合并由编排执行）。设备 Tab5 `/dev/ttyACM0`，
> ESP-IDF 5.5.5，target `esp32p4`。
> **状态：机器侧完成（2026-12-03），附一条保留**——① 30 分钟 soak ✅ PASS（最终固件 `9ce6688`、FM-1 未接：1801s / 31 采样、
> `xrun=0`、窗口化占空比最大 13.35%、无 panic/WDT），但 **soak 会改动工作工程**（入口 `2DC52C3F` → 出口 `60F6F1F0`、`autosave_writes=1`，见 DI-75）。
> ② 最终固件的 **FM-1 已接条件复验 ✅ 已完成（Task 9，2026-12-03，固件 `152f00c` = `9ce6688` 的 `firmware/`+`scripts/`）**：构建 ×3 / 13 项 host + 离线 /
> 烧录 + 启动 / 十二条场景 **5,559 PASS / 0 FAIL** / 全矩阵 / 182/182 ×2 全部通过（§2.2，readme §6）。
> 已接条件的全矩阵此前跑在 `2f6444a`（DI-74 修复固件）上，终审修复波 `241fbda` 只复跑了受影响的五条场景；**最终固件的两条件全矩阵见 readme §6（已接）与 §5 + Task 8（未接）**。
> 证据：`docs/dev/verify/5-pb3-2026-12-02/`（`readme.md` §3 = 已接全矩阵（`2f6444a`）、§4 = 终审修复波、§5 = 未接修复波、§6 = 最终固件已接全矩阵）、
> `docs/dev/verify/5-pb3-di74-2026-12-03/`（DI-74 根因与修复）、`docs/dev/verification-log.md`。
> **三项外部门禁仍未闭合**：人眼目检（Device 对照 `screenshots/11.png`；Mixer / Sound 同）、真机手指触摸、
> 5B-1 遗留的 FM-1 冒烟步骤 5–7。

## 1. 做成了什么

新增只读的 **Device** 页：一屏列出 FM-1 链路状态（连接 / 设备 / 接口 / 版本 / 协议 / 升级提示 / 收发统计）与 Tab5 侧固件信息，
让用户不接串口也能判断「联动为什么没生效」。页面不写任何东西、不碰 USB 头——链路数据经状态层的**投影 + 提供者回调**进入
`AppState`，这条缝是 5C「可替换执行端」的接入点。

| 任务 | 产出 |
|---|---|
| Task 0 | 事实核对（三个只读口都是 spinlock 保护的 struct 拷贝 ⇒ provider 可在状态锁内调用；`sloop_core` 无版本常量 ⇒ 页面显示上游基线 `2.8.5`；Sloop Go 没有 `DeviceScreen.kt`，对应 `ConnectScreen.kt`）与基线（13 页 Σest 121,856、`SEQ → SYSTEM` 池剩余 14,700–14,760B） |
| Task 1 | `state_link_t`（25 字段）+ `app_state_t.link` + `state_set_link_provider`；`state_sync_from_engine()` 持锁写回段末尾每拍刷新；未注册 ⇒ 全零 `valid=false`；`sloop_state` 不含 USB 头；state-test **+3 ⇒ 49/49** |
| Task 2 | `page_device.{h,c}`：单对象自绘表（7 行 + 按需升级行），签名变化才 invalidate；`APP_PAGE_DEVICE`=**19**（末尾追加）、`APP_STATE_PAGES` 20、SYS = {SYSTEM, DEVICE}；页名 `device`、est **3,072**（未上抬）；console `UI DEVICE`（精确大写）只读打印投影、`UI device` 切页；`TAP` 全 miss |
| Task 3 | `scripts/inject/device.sh` + `run_device`（场景数 **12**）：自动判定链路条件，`UI DEVICE` 真值→投影→真值夹逼逐字段对照、池 / 有序对 / 往返、TAP miss、像素锚点、runner 级 LIVEHASH；`nav` 14 页 / SYS 两成员 / Σest **124,928**；`soak.py`；矩阵 **28 条目**（`device-connected` / `device-no-link`，条件不符时**显式 SKIP、不算通过**） |
| Task 4 | 文档同步：`firmware-map` / `scripts` / `verification-gates` / `console-and-injection`、AGENTS §3/§5.1/§5.3/§5.4.1/§5.5、ADR-008 Device 段、012、路线图 |
| Task 5 | 设备全矩阵：Task 5a（已接，暴露 DI-74）→ DI-74 根因与修复 → Task 5b（修复后已接全矩阵）→ 终审修复波 `241fbda` → Task 7（**未接**条件修复波 `65616ab` / `9ce6688`） |
| Task 6 | 本报告 + 路线图 / 012 / 规格 / 计划 / verification-log 状态 |
| Task 8 | 收口 soak（最终固件 `9ce6688`、FM-1 未接；`task-8-soak-*`；会改动工程哈希——DI-75） |
| Task 9 | 最终固件 `152f00c` 的 **FM-1 已接条件全矩阵**（合并前最后一道门禁；`task-9-*`，readme §6）：构建 ×3 / 13 项 host + 离线 / 烧录 + 启动 / 十二条场景 / 全矩阵 / heap / 收尾自证 |

交付面的关键事实：

- **页与预算**：页 id 19、页名 `device`、组签 `SYS`（两成员）、扁平序 **14 页** / 9 组、Σest **124,928**（= 121,856 + 3,072）、
  SYS 组 Σ 13,312。Device **est 3,072 未上抬**，实测 delta **376 / 364B**、build 2–4ms；`SEQ → DEVICE` 池剩余 **19,476–19,868B**
  （≥4,096，同组同路径下比 `SEQ → SYSTEM` 更宽裕）。
- **投影语义**：INFO 八字段（`version/nengines/p_count/g_count/nstep/pe0/ntrk/proto`）**只在 `info.valid` 时拷入，否则全零**——
  与 `FM1 INFO` 同义。这是 Task 7 修的缺陷（§4 第 1 条）：断链后会话层只清 `valid`、保留旧结构体，首版 provider 无条件拷贝。
  Task 9 在已接条件下复验：`UI DEVICE` 投影仍逐字段 == `FM1 STATUS/INFO/EVENTS`（`device.sh` 149/0）。
- **两种链路条件各有真机证据，且都有最终固件的读数**：`device.sh` 已接 **149 PASS / 0 FAIL**（`2f6444a` / `241fbda` / **`152f00c`**）、未接 **148 PASS / 0 FAIL**
  （`9ce6688`，首跑 114/32）；矩阵 `device-connected` PASS（8 锚点，已接）/ `device-no-link` PASS（11 锚点，未接），
  各自在对方条件下 SKIP。
- **`UI DEVICE` 靠精确大小写区分**：`UI DEVICE` 是只读口，`UI Device` / `UI device` 都是切页（console 其余部分不分大小写）。
  主控裁决接受；若错改成 `UI DEV` 并同步场景 / 文档。

## 2. 门禁矩阵（门禁 → 命令 → 证据 → 结论）

### 2.1 固件谱系（先读这段）

| 固件 | 内容 | 跑过什么 |
|---|---|---|
| `2f6444a` | = `631030b` 的 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（DI-74 修复） | **已接条件全矩阵**：clean 构建 ×3、13 项 host / 离线、烧录、十二条场景、矩阵、heap（readme §3） |
| `241fbda` | + 启动日志 `main stack hwm=` 回归守卫（`main.c` 一行日志 + `page_device.c` 两处注释） | 已接条件**部分**复验：构建 ×2、离线五项、`sys` / `sequence` ×2 / `synth` ×2 / `device`（readme §4）；其余七条场景与矩阵未重跑 |
| `9ce6688`（固件终版） | = `65616ab` 的 provider 修复（`info.valid` 为假时不拷 INFO 字段）+ `9ce6688` 的脚本修复（`-` 行墨量带） | **未接条件**：`device.sh` 148/0、矩阵 `--pages device`、离线四项（readme §5）；30 分钟 soak PASS（Task 8，readme 外的 `task-8-soak-*`） |
| `152f00c`（最终 HEAD，docs-only） | = `9ce6688` 的 `firmware/`+`scripts/`（`git diff 9ce6688..152f00c -- firmware/ scripts/` 为空）；`App version: 152f00c` | **已接条件全矩阵（Task 9，readme §6）**：clean 构建 ×3、13 项 host / 离线、烧录 + 启动、十二条场景、矩阵、heap、收尾自证 |

`241fbda..9ce6688` 的固件改动只有 `main.c` 的 provider 取值与 `sloop_state.h` 注释，`info.valid` 为真时的拷贝路径不变——
Task 9 已把这条推断换成证据：最终固件 `152f00c` 在 FM-1 已接条件下跑完整轮（构建 ×3 / 13 项 host + 离线 / 烧录 + 启动 /
十二条场景 **5,559 PASS / 0 FAIL** / 全矩阵 / heap），与 §2.2 的 `2f6444a` 读数逐条相同（`store` 多一条 DI-68 WARN，来由是入口为 soak 出口）。
结果登记于 §2.2「最终固件已接条件复验」行、readme §6 与 verification-log（2026-12-03 Task 9 六行）。

### 2.2 门禁表

| 门禁 | 命令 | 证据 | 结论 |
|---|---|---|---|
| 固件代码（构建） | `scripts/build.sh --clean && scripts/build.sh && scripts/build.sh`（先 `rm firmware/sdkconfig` 让 DI-74 修复从 defaults 重生成） | `task-5b-build.txt`、`task-5b-build{1,2,3}.log`；`task-6/7-fix-build{1,2}.log` | ✅ rc 0 / 编译警告 **0**；首遍只有 §5.5 豁免的 kconfig 提示对，后两遍 0 提示；`sdkconfig` 重生成后 diff 只有 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（及别名） |
| 固件代码（烧录 + 启动） | `scripts/flash.sh /dev/ttyACM0` + 硬复位抓启动日志 | `task-5b-{flash,boot}.log`、`task-6-{flash,boot}.log`、`task-7-fix-{flash,boot}.log` | ✅ 三次均 3× `Hash of data verified`；`App version` 自报 `2f6444a` / `241fbda` / `9ce6688`（无 `-dirty`）；`UI 就绪: 14 页注册/1 已建`；`main stack hwm=` **612**（`241fbda`）/ **644**（`9ce6688`）≥ 512；fatal / abort / backtrace / Guru / stack overflow **0** |
| host 单测（8 项）+ 离线自测（5 项） | `scripts/{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.sh`；`soak-selftest.py`、`screenshot.py --selftest`、`screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py`、`fm1-smoke.py --selftest` | `task-5b-host-summary.txt`、`task-5b-<suite>-test.log`、`task-5b-*-selftest.log` | ✅ **13/13 rc 0**：host `ALL HOST TESTS PASSED (subset)`（182 golden 0 changed / 0 gone、CPU 超预算 0）、state **49/49**、knob 16/16、sound 4/4、seq(persist) / synth PASS、editor-proto 6/6、usb-fm1 5/5；matrix selftest `MATRIX 28 条目 / 14 页` |
| 十二条注入场景（**FM-1 已接**，固件 `2f6444a`） | 硬复位 + 30s → `sound` 首跑 → 其余十一条同一次开机 | `task-5b-sweep-summary.txt`、`task-5b-sweep-rc.txt`、`task-5b-<name>-{stdout,transcript}.log` | ✅ **0 FAIL、12/12 runner 级 LIVEHASH `2DC52C3F` 入口==出口、崩溃签名 0**：sound 430 / mixer **306/2 → 308/0**（DI-72 同顺序复跑）/ device 149 / nav 561 / params 402 / store 937 / song 359 / sys 361 / sequence 573 / synth 820 / step_edit 336 / transport 323；首轮 11/12 rc 0，合计 5,557 PASS / 2 FAIL → 复跑后 **5,559 PASS / 0 FAIL** |
| 终审修复波场景（FM-1 已接，固件 `241fbda`） | 硬复位 + 30s → `sys` ×1、`sequence` / `synth` 各 ×2、`device` ×1 | `task-6-sweep-summary.txt`、`task-6-<name>-{stdout,transcript}.log` | ✅ 6/6 rc 0、0 FAIL：sys **360**（比 5b 少 1 条 = 入口态条件断言）、sequence 573 ×2、synth 820 ×2、device 149；LIVEHASH `2DC52C3F` 入口==出口 |
| `device.sh`（**FM-1 未接**，固件 `9ce6688`） | 硬复位后 `bash scripts/inject/device.sh /dev/ttyACM0` | `task-7-device-nolink-stdout.log`（首跑红，未改）、`task-7-fix-device-{stdout,transcript}.log` | ✅ rc 0：**148 PASS / 0 FAIL**（首跑 114/32）；① 判定 no-link、`UI DEVICE info_valid=0 version="" … proto=0`；④ 四个 `-` 行墨 4（带 2..64）+ 判别力自证（stats 真实行 415 > 64、空行 0 < 2）；LIVEHASH `2DC52C3F` 入口==出口 |
| 全量截屏矩阵（FM-1 已接，`2f6444a`） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `task-5b-matrix-stdout.log`、`task-5b-matrix-full/`（27 PNG + 10 联系表 + `matrix.csv`） | ✅ rc 0：**27/28 PASS / 0 FAIL、锚点 143、复位重试 0**（424 PASS）；`device-connected` PASS（8 锚点）；`device-no-link` **SKIP**（`needs FM-1 detached`，CSV `verdict=SKIP`，**不是通过**）；逐条目 `LIVEHASH 2DC52C3F == 归一起点` |
| 矩阵 `--pages device`（FM-1 未接，`9ce6688`） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages device` | `task-7-fix-matrix-device-stdout.log`、`task-7-fix-matrix-device/` | ✅ rc 0：**`device-no-link` PASS（11 锚点）**、`device-connected` SKIP（`needs link=ready`）；收口 LIVEHASH == 起点 |
| 设备自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | `task-5b-selftest-heap.txt`、`task-5b-selftest-heap-transcript.log` | ✅ rc 0（323s）：两次 `182/182 identical=182`，Δ 260 / 44B（≤1,024）；`internal_min` 最低 **74,640B**（≥61,440） |
| 入口还原 | 复位后 `STORE LIVEHASH` / `ENG MEM` / `FM1 STATUS` / `STORE STATS` / `UI MEM` | `task-5b-restore.txt`、`task-6-restore.txt`、`task-7-fix-restore.txt` | ✅ `2DC52C3F`（= sweep 入口）、autosave on、palette=0、四工程槽与 32 预置槽 EMPTY、14 页仅 PLAY 已建、`set_dirty=0` |
| 阶段收口 soak（固件 `9ce6688`，FM-1 未接，硬复位 + 30s） | `soak.py --duration 1800 --interval 60` | `task-8-soak-{stdout,transcript,summary,boot,entry,reset,restore}.*` | **✅ PASS（固件 `9ce6688`、FM-1 未接；1801s/31 采样，堆 76,147→75,903B，xrun=0，窗口化占空比最大 13.35%，无 panic/WDT；证据 `5-pb3-2026-12-02/task-8-soak-*`）** |
| 入口还原（soak 后） | soak 结束后读 `STORE LIVEHASH` / `ENG MEM` / `FM1 STATUS` / `STORE STATS` | `task-8-soak-restore.txt` | ⚠️ 出口 `LIVEHASH 60F6F1F0` ≠ 入口 `2DC52C3F`（soak 自身改动工程，`autosave_writes=1`、`autosave_hash=60F6F1F0`）；FM-1 仍 `link=none`；`internal_free=75,931 / min 74,732`——soak 不保证入口==出口，见 DI-75 |
| 最终固件已接条件复验（**FM-1 已接**，固件 `152f00c`；Task 9，2026-12-03） | `rm sdkconfig` → `build.sh --clean && build.sh && build.sh` → host 八套 + 离线五项 → `flash.sh` → 硬复位抓启动日志 → 硬复位 + 30s → 十二条场景（`sound` 首跑）→ `screenshot_matrix.py` → `selftest-heap.py` → 硬复位 + 30s 收尾自证 | `task-9-build.txt`、`task-9-build{1,2,3}.log`、`task-9-{flash,boot}.log`、`task-9-host-summary.txt`、`task-9-<suite>-test.log`、`task-9-*-selftest.log`、`task-9-sweep-{entry,summary,rc}.txt`、`task-9-<name>-{stdout,transcript}.log`、`task-9-matrix-stdout.log`、`task-9-matrix-full/`、`task-9-selftest-heap.txt`、`task-9-selftest-heap-transcript.log`、`task-9-restore.txt`、`task-9-restore-transcript.log` | ✅ **通过**（readme §6）：构建 rc 0/0/0、编译警告 0/0/0、`App version` == HEAD `152f00c`（无 `-dirty`）、`sdkconfig` 由 defaults 重生成且逐字节相同（`CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`）；13/13 rc 0（state 49/49、matrix selftest 28 条目）；3× `Hash of data verified`、**`main stack hwm=612`**（≥512）；十二条场景 **12/12 rc 0、5,559 PASS / 0 FAIL / 1 WARN、崩溃签名 0、无池 flake**（sound 430 / mixer 308 / device 149 / nav 561 / params 402 / store 937 / song 359 / sys 361 / sequence 573 / synth 820 / step_edit 336 / transport 323），runner 级 LIVEHASH 入口==出口 11/12（`store` 为 DI-68 WARN：`60F6F1F0 → 2533129E`）；矩阵 rc 0：**27/28 PASS / 0 FAIL、锚点 143、复位重试 0**，`device-connected` PASS（8 锚点）、`device-no-link` SKIP（FM-1 已接，**不是通过**）；heap rc 0：**182/182 ×2**、Δ 260/44B、`internal_min` 最低 **74,640B**；收尾 `2533129E`（≠ 入口 `60F6F1F0`，仅 store DI-68 漂移）、autosave on、palette=0、槽全空、FM-1 ready |
| UI 视觉（机器侧） | 矩阵锚点 + `device.sh` ④ 像素探针 | `task-5b-matrix-full/device-connected.png`、`task-7-fix-matrix-device/device-no-link.png` | ✅ 机器侧通过；**人眼目检仍 OPEN（§7.1）** |
| 联动协议 | `fm1-smoke.py` | `task-5b-fm1-smoke-selftest.log` rc 0 | ⏳ 5B-3 未触碰 `usb_fm1` / `editor_proto`（分支 diff 为空）；步骤 5–7 仍沿用 5B-1 的「待操作员」 |

### 2.3 池往返读数（DI-71 / DI-72 口径：记录不隐藏，不以单次绿色宣布稳定）

| 判据 | 读数 | 处置 |
|---|---|---|
| `sound` ⑪ SOUND↔STEP ×10 | `42032 → 41920`（Δ **−112B**），单次最大下降 72B | 首跑通过，贴上限（5B-2 为 −48B） |
| `mixer` ⑧ STEP↔MIXER ×10 首轮 | `41968 → 41812`（Δ **−156B** > 128B），单次最大下降 80B | **红**，留档 `task-5b-mixer-{stdout,transcript}-run1-fail.log`；与 5B-2 Task 6 读数同签名 |
| `mixer` ⑧ 同顺序复跑（硬复位 + 30s → `sound` → `mixer`） | `41928 → 41856`（Δ **−72B**） | 通过；两轮读数均入库，**128B 阈值未放宽** |
| `device` ② STEP↔DEVICE ×10（`241fbda`） | `48544 → 48536`（Δ **−8B**），单次最大下降 8B | 通过；同一判据的第三处（DI-71「参考」已登记） |
| 最终固件 `152f00c` 已接全轮（Task 9）：`sound` ⑪ / `mixer` ⑧ / `device` ② | `42032 → 41920`（Δ **−112B**，单次最大 72B）/ `41896 → 41824`（Δ **−72B**，单次最大 80B）/ `49164 → 49168`（Δ **+4B**，单次最大 0B） | 三处**首跑通过、未触发 flake、未复跑**；128B 阈值未放宽，不据此宣称稳定（DI-71/72 原文） |

## 3. 关键读数

| 项 | 读数 | 口径 / 出处 |
|---|---|---|
| Device est | **3,072B**（未上抬）；实测 delta 376 / 364B、build 2–4ms | `UI MEM page id=19 title=DEVICE est=3072`、`task-2-*` |
| `SEQ → DEVICE` 过渡 | 池剩余 **19,476–19,868B**（≥4,096） | ADR-008 Device 段、`device.sh` ② |
| 页表 | 14 页 / 9 组、`registered=14 sum_est=124928`、SYS `sum_est=13312`（SYSTEM 10,240 + DEVICE 3,072） | `UI MEM`、`run_nav` ⑦、`run_sys` ② |
| `UI DEVICE`（已接） | 逐字段 == `FM1 STATUS` / `FM1 INFO` / `FM1 EVENTS`（rx/tx 只判区间，其余逐字相等） | `task-5b-device-transcript.log` |
| `UI DEVICE`（未接） | `info_valid=0 version="" nengines=0 p_count=0 g_count=0 nstep=0 pe0=0 ntrk=0 proto=0 product=- vid=0x0000` | `task-7-fix-device-transcript.log` |
| 注入场景 | 十二条 **5,559 PASS / 0 FAIL**（复跑后）；终审波 6/6；**最终固件 `152f00c` 已接全轮 5,559 PASS / 0 FAIL / 1 WARN（首跑，`store` DI-68）** | `task-5b-sweep-summary.txt`、`task-6-sweep-summary.txt`、`task-9-sweep-summary.txt` |
| 截屏矩阵 | 28 条目 / 14 页；已接 27 PASS + 1 SKIP（143 锚点；`2f6444a` 与最终固件 `152f00c` 两轮同数）；未接 `device-no-link` PASS（11 锚点） | `task-5b-matrix-stdout.log`、`task-7-fix-matrix-device-stdout.log`、`task-9-matrix-stdout.log` |
| 内部堆 | `internal_min` 最低 **74,640B**（≥61,440，余量约 12.9KB；`2f6444a` 与 `152f00c` 两轮同数）；开机 `internal_free` 82,871B（`2f6444a`）/ 76,403B 收尾 | `task-5b-selftest-heap.txt`、`task-9-selftest-heap.txt` |
| `main` 栈高水位 | **612B**（`241fbda` / **`152f00c`**）/ **644B**（`9ce6688`），守卫 ≥512 | 启动日志 `main stack hwm=` |
| 设备入口工程 | 阶段开工 `LIVEHASH 8EBCC64B`（sel=1）→ 收口 **`2DC52C3F`**（sel=0）→ soak 出口 `60F6F1F0`（sel=1，DI-75）→ **Task 9 收尾 `2533129E`（sel=1，`store` DI-68 漂移；选轨归 0 时 hash = `2DC52C3F`）** | 见 §8 的如实记录 |

## 4. 偏差、裁决与修过的硬伤

1. **陈旧 INFO 投影（固件，Task 7 首跑 31 FAIL 的根因①，`65616ab`）**：`fm1_session_on_link(false)` 只清 `s_info.valid`、
   不清结构体；首版 `link_provider()` 无条件拷贝 INFO 八字段 ⇒ 断链后 `UI DEVICE` 仍印 `version="FELUCCA SLOOP 2.8.5" proto=12`，
   与同行 `info_valid=0` 及 `FM1 STATUS info=no proto=-` 自相矛盾。页面因 `link=0` 把中间各行画成 `-`，所以**屏幕没暴露、console
   暴露**。修复：只在 `info.valid` 时拷入，否则留零；`usb_fm1` / 会话层不动（裁决：投影语义本就是「INFO 当前有效才有值」）。
2. **`-` 行像素探针（脚本，根因②，`9ce6688`）**：首版对 `-` 行用「UI_TEXT±16 ≥ 8px」下限，是未验证的估计——16pt Montserrat
   连字符只有一个 4×1 实心核心，实测 **4px**，且下限判没有判别力（真实文字行同样 ≥8，「显示 `-`」无法与「显示陈旧文字」区分）。
   修复：墨量带 `DEV_DASH_INK = (2, 64)`，并在**同一帧**自证判别力（stats 真实行 415–539 > 64、TAB5 之后空行 0 < 2）；
   矩阵 `ClassCount` 新增 `BAND` 判定，`--selftest` 钉住三向判定与已晋升未接帧的离线复判。
3. **DI-74 的第一判断是错的**（详见 §5）：Task 3/5a 把 `sys` ③ 的红归因于「SCR 与延迟 settings 写重叠导致传输停摆」，
   并实现了「SCR 前等 `set_dirty=0`」的规避；A/B 里 A 通过是巧合。修正后的口径：`scr_wait_clean()` 只是**排查口径**
   （把延迟写变量钉死、注记进 transcript），不是规避也不是修复；脚本注释、`snapshot-selftest` 用例、`verification-gates.md`
   的「sys BLOCKED」表述都在终审修复波（I1）改正。
4. **升级行判据与 `need_upgrade` 不同源（终审 M1）**：页面只在 `link && (!info_valid || proto != 12)` 时出升级行，**不含**
   `fm1_session_need_upgrade` 的版本前缀项（`FELUCCA SLOOP 2.8`）——`state_link_t` 没带版本政策位。主控裁决延到 5C 的升级路径
   一起做（改投影结构会牵动 host 测试与页断言，当前设备 proto=12 合规，差异只在异常设备上可见）。规格 §5、`page_device.c`
   注释、`device.sh` ① 文案已改成准确表述。**不得声称 Device 页能替代 `fm1-smoke` 的版本门禁。**
5. **矩阵 SKIP 文案（终审 M2）**：原「needs FM-1 attached」会把「已接但链路未起」误报成「未接」；改为
   `needs link=ready（got none: none = detached or link not established）` / `needs link=none（got ready: FM-1 attached）`。
6. **`UI DEVICE` 的大小写区分**（Task 2 偏差，主控裁决接受）：console 其余部分不分大小写，唯独这个形式是只读口；
   `device.sh` ③ 有 `UI Device` 切页 vs `UI DEVICE` 投影的断言。
7. **保留规格 §3.2 的诊断表、不照搬 Sloop Go `ConnectScreen`**：Go 没有 rx/tx/drops/timeouts/stray 行、没有 VID:PID/端点行、
   没有升级提示行、未连接时不显示固件卡。裁决：Tab5 无串口时需要更多排障字段；若错删几行即可。
8. **`nav` PASS 数 578 → 561**：Task 3 那轮含一次 SCR 传输失败后的首轮断言（`RETRY=1`），正式读数取单轮无重试的 561。
9. **est 未动、池未扩**：单对象实测 376B，est 3,072 余量 >2.6KB。

## 5. DI-74：`sys` / `store` 的红是真崩溃（本阶段最重要的发现）

**症状**：FM-1 已接条件下，`sys` ③ `color-green` 帧 SCR 传输停摆（已收 144–717KB 后 0 字节）、`store` ⑨ `STORE PRESET LOAD 16 0`
尚未回显即失联；esptool 复位重跑同样停摆；断言本身 0 FAIL。dev `4a0c4cc` 不复现。

**走过的弯路**：先归因「SCR 进行中有待落盘的 settings 写」（A/B：先等 8s 让 `dirty=1→0` 再 SCR 则通过）。实现规避后仍 4/4 崩，
且每次起帧前 `set_dirty=0` 已确认——**前提证伪**。用 `screenshot.py save_fail_evidence`（`7457cfb`）从帧体里抽出 panic 文本：
`***ERROR*** A stack overflow in task main has been detected` → `rst:0xc (SW_CPU_RESET)`。第二判断「内存越界写踩了 `main`
栈金丝雀」也被证伪：两核硬件 watchpoint 监听 canary 与 `TCB->pxStack` 均不触发，而 ISR 内的 store 对 trigger 不可见 ⇒ 写者在
中断上下文。

**根因（FreeRTOS RISC-V port 的惰性 FPU 换主）**：

1. `main` 在 `sloop_hal_audio_init` 走 `esp_codec_dev_set_out_vol` 成为 core0 的 FPU 持有者。
2. console 任务的第一条浮点指令（`AUD VOL` → `esp_codec_dev_set_out_vol` → `_get_vol_db`）触发换主：
   `pxPortGetCoprocArea(前一个持有者 = main, allocate=true)` 在 **`main` 的栈底**切出 132B（`sizeof(RvFPUSaveArea)` = 32 个 f 寄存器
   + fcsr）保存区，并把 `TCB->pxStack` 推进 132B。
3. `main` 栈高水位恰为 **132B**（dev 是 228B）< 132 + 16：推进后的 `pxStack[0..3]` 是真实帧数据而不是 canary，
   `taskCHECK_FOR_STACK_OVERFLOW` 在下一次切出 `main`（10s 唤醒网格）时误报 → `esp_system_abort`。
4. 所以 **SCR 不是必要条件**：只发 `AUD VOL 70`，`main` 在下一次唤醒必崩（约 **10s** 后）；`DISP BRIGHT`（同 NVS 路径）不触发
   （不碰 FPU）。「为什么 5B-3 才暴露」：5B-3 把 `main` init 的栈余量压到 132B，两次 HWM 读数不同的差异未二分（终审 M6）。

**修复与守卫**：

| 项 | 落地 | 证据 |
|---|---|---|
| 修复 | `firmware/sdkconfig.defaults` `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`（原 3584）——`631030b` | `fix-build{1,2}.log`、`fix-flash.log` |
| 复现探针（`AUD VOL 70` + 15s 原始读） | 修复前 **2/2 崩** → 修复后 **10/10 不崩** | `task-red-run{1,2}.txt`、`fix-probe-10x.txt` |
| 回归守卫 | `main.c` 启动后打印 `main stack hwm=<bytes>`，烧录验证门禁加 **≥512B**（`241fbda`）；实测 612 / 644 | `task-6-boot.log`、`task-7-fix-boot.log` |
| 其它任务余量 | audio 3168 / LVGL 4796 / input 7848 / sys_selftest 1484，均 ≥148（终审复核 IDF 5.5.5 `port.c` / `stack_macros.h` / `tasks.c`） | 终审记录 |
| 机制全文 | `docs/dev/device-notes.md` §12（含「真假溢出怎么分」） | — |
| `store` 的 3 条红 | 修复验证轮 933/3 = 上次崩溃留下的预置槽 16 残留（已被 ⑨ 收口擦掉），非固件；Task 5b 937/0 无 WARN | `fix-store-stdout.log`、`task-5b-preset16.txt` |

**⚠️ 修复的传播限制（DI-2 再现实录）**：`sdkconfig` 不入库，修复只落在 `sdkconfig.defaults`——**已有构建树的 `sdkconfig`
仍是 3584，构建成功、烧录后 `AUD VOL` 崩溃照旧**。任何已有构建树（含合并 `dev` 后的其它 worktree）必须
**`rm firmware/sdkconfig`** 再重建（`build.sh --clean` 不删它），并以启动日志 `main stack hwm=` ≥ 512B 自证。
`build.sh` 自动重建的解决方向落地前，每次改 defaults 都按 DI-2 手动规避。

裁决轨迹（留档）：「harness 侧规避」→「先定位根因不打补丁」→「加大 main 栈是真修复而非掩盖」（实际占用 3452 + 132B FPU 区 > 3584）。
DI-74 已解决，`deferred-issues.md` 的条目按协议删除。

## 6. 残余与延后项

| 编号 | 一句话 | 对 5B-3 结论的影响 |
|---|---|---|
| DI-71 | `sound` ⑪ 的 SOUND↔STEP 池往返对池历史敏感 | 本轮 −112B 通过（贴上限）；复位锚定顺序只降低假红概率；Task 9 最终固件 −112B 首跑通过 |
| DI-72 | `mixer` ⑧ 同类敏感性 | **本阶段第三次复现**（−156B，恰在锚定顺序上）；复跑 −72B；阈值未放宽；`device` ② 作为同判据第三处已登记在 DI-71「参考」；Task 9 最终固件 −72B 首跑通过（未触发） |
| DI-73 | SOUND 的 Voice 卡首槽 `P_LEVEL` 在鼓轨上是死参数 | 不影响 Device；**不得声称已可用** |
| DI-68 | `store` 入口恢复缺步 / 锁 / 鼓 lane 的通用写回通道 | 5b 937/0 无 WARN（规范入口）；**Task 9 复现**：入口为 soak 出口（含非规范步内容）⇒ 937/0 但 runner WARN `60F6F1F0 → 2533129E`（编排预准）。入口==出口只证明规范固定点幂等 |
| DI-66 | 部分场景回退缺场景级 `try/finally` | 正常路径不影响；`device.sh` 自身有入口快照 + `try/finally` |
| DI-2 | `sdkconfig.defaults` 变更不生效（旧 `sdkconfig` 掩盖） | **本阶段新增「修复传播风险」维度**：DI-74 的修复到不了已有构建树（§5） |
| M1 | Device 升级行判据缺版本前缀，与 `need_upgrade` 不同源 | → 5C（§4 第 4 条） |

5B-1 的残余（DI-63 占空比余量、DI-67 静态文本同步绘制、DI-69 焦点弧色、DI-70 `s_ctx` 跨任务可见性）本轮无新证据，状态不变。

## 7. 仍未闭合的外部门禁

### 7.1 截屏人眼目检（**仍未做，5B 的主门禁**）

对象：`docs/dev/verify/5-pb3-2026-12-02/task-5b-matrix-full/device-connected.png`、
`task-9-matrix-full/device-connected.png`（最终固件 `152f00c`，已接）、`task-7-fix-matrix-device/device-no-link.png`（= `task-7-fix-device.png`）、`task-5b-matrix-full/sheet-sys.png` / `sheet-all.png`；
对照 `third_party/sloop-fm1-go/screenshots/11.png`（Sloop Go `ConnectScreen.kt`）。同一次目检顺带看 5B-1 / 5B-2 的
`sound-default` / `mixer-{default,muted,editing}`（对照 `1.png` / `9.png`）。

机器侧只证明了：尺寸 1280×720、非空、已接帧 8 个锚点（页签两枚、色点、行文字、升级行缺席）、未接帧 11 个锚点
（含四个 `-` 行墨量带）。**不能替代**：七行文字在 16pt 下的可读性、`-` 占位行与真实行的视觉区分、
与 Sloop Go `11.png` 的观感差距（规格行集是 Go 的超集，版式必然不同）。

### 7.2 真机手指触摸（**没有验证**）

Device 页无交互（`TAP` 全 miss），本页没有手指项；但 5B-1 / 5B-2 的 Sound 槽拖动与 Mixer 推子跟手仍是 5B 整体的开放项。

### 7.3 FM-1 冒烟步骤 5–7（5B-1 遗留，需操作员）

`fm1-smoke.py` 仍是「步骤 1–4 PASS、步骤 5–7 待操作员」（拧旋钮 → 静置 10s 再拧 → 拔线/重插）。5B-3 未触碰 `usb_fm1` /
`editor_proto`，跑通后末行应为 `FM1 SMOKE PASS 7/7`。未跑 ≠ 通过。

### 7.4 最终固件的已接条件复验（**已闭合，2026-12-03，Task 9**）

✅ 最终固件 `152f00c`（= `9ce6688` 的 `firmware/`+`scripts/`）在 FM-1 已接条件下跑完整轮并通过，结果见 §2.1 / §2.2 与
readme §6。两条件至此都有最终固件的读数（已接： readme §6；未接：readme §5 + Task 8 soak）。仍开放的外部门禁只剩
§7.1 人眼目检、§7.2 真机手指触摸、§7.3 FM-1 冒烟步骤 5–7。

## 8. 集成状态与开发机状态

- 分支 `feat/phase5b3`，`dev` 分叉点 `4a0c4cc`，**未合 `dev` / `main`**；终审（全分支）Approved，范围内复审 Approved，
  合回 `dev` + 合并后门禁是计划 Task 7 的开放腿。合回后 `dev` 上的构建树同样须 `rm firmware/sdkconfig`（§5）。
- 受测固件谱系见 §2.1；`git diff 9ce6688..HEAD -- firmware/ scripts/` 为空（其后只有证据与 docs）。
- 设备收尾（`task-7-fix-restore.txt`，soak 起跑前）：`LIVEHASH 2DC52C3F`、autosave on、palette=0、四工程槽与 32 预置槽
  EMPTY、`UI MEM registered=14 built=1 sum_est=124928`、FM-1 未接。soak 起跑入口：`LIVEHASH 2DC52C3F`、`internal_min` 75,164。
- **当前设备状态（Task 9 收尾，`task-9-restore.txt`，硬复位 + 30s）**：`LIVEHASH 2533129E`（sel=1）、`autosave_hash=2533129E autosave_writes=0`、
  palette=0 `dirty=0`、四工程槽与 32 预置槽 EMPTY、`UI MEM registered=14 built=1 sum_est=124928`、`ENG MEM internal_free=75835 internal_min=74844`、
  **FM-1 仍接在 USB-A（`link=ready`、proto 12，未拔插）**。入口 `60F6F1F0`（soak 出口）经 `store` 的 DI-68 漂移变为 `2533129E`
  （选轨归 0 时 hash = `2DC52C3F`，即规范入口内容）；**下次以本设备为入口的任务须知入口工程现为 `2533129E`、选轨 1、FM-1 已接**。
- **一条如实记录**：设备入口工程在本阶段由 `8EBCC64B`（Task 0 基线）变为 **`2DC52C3F`**。Task 5a 的 `store` ⑨ 崩溃让 autosave
  把中途工程固化为 `DB55F464`（入口工程无槽 / 快照可 LOAD 回去），矩阵括号归一选轨后得 `F7B284EA`，DI-74 修复验证轮的
  `store` ⑨（DI-68 WARN）落到 `2DC52C3F`。之后所有场景与矩阵都以 `2DC52C3F` 为入口且入口==出口。下次以本设备为入口的任务须知。
- 证据包 `5-pb3-2026-12-02/readme.md` 文首写「30 分钟 soak 不在本任务范围」——那是 Task 7 时点的快照；soak 由主控在收口时
  起跑，结果回填本报告 §2 与 verification-log。

## 9. 下一步：5C（同步层 + 双模式）

5B 的三张页（Sound / Mixer / Device）机器侧齐了，5C 是第一次让这些页**驱动 FM-1 而不是本地引擎**。5C 的入口点
（路线图 §7、阶段 5 规格 §5C / §5.4）：

1. **执行端抽象**：AppState 增加「可替换的执行端」；Sloop Go 的 `DeviceController`（单在飞 FIFO 16384、瞬时 SET 合并、超时、
   断连丢弃）与 `DeviceState`（不可变快照）用 C 移植。
2. **双模式调度 ADR**（互斥编辑会话、接入提示、本地会话冻结保留、联动模式下本地引擎不出声）。
3. **初载与推送**：DESC / GET / DUMP 初载、TRACK_MIX、选轨；CHANGED push → 快照。
4. **页面直驱**：Sound / Mixer / Device / Song 页在联动模式下把编辑命令下发 FM-1；断线恢复。
5. **LIVE 轮询**（~8Hz）与 Now/Late + SEND（随 5D 音序页落地）。

**链路 provider 这条缝给 5C 留下的东西**：

- `state_link_t` 已经是「链路层事实」的单一来源（25 字段、INFO 字段只在 `valid` 时有值），`AppState.link` 每拍在状态锁内
  刷新；页面与 console 读同一份。5C 的「模式」状态（独立 / 联动 / 待确认）应沿同样的 provider 形状进 AppState，而不是另起一条。
- `state_set_link_provider(NULL)` 立即清零投影——5C 断线时「丢弃联动编辑历史、回独立会话」可以复用这个「注销即清空」语义。
- 已知缺口直接进 5C 的清单：**版本政策位不在投影里**（M1）——升级行判据要与 `need_upgrade` 同源，须给 `state_link_t` 加字段
  （牵动 host 测试 49 例、`device.sh` ① 与 `page_device.c` 的条件）；5C 的升级路径一起做。
- 5A / 5B-3 的三个只读口（`usb_fm1_get_status` / `fm1_session_info_cached` / `fm1_session_stats`）都是 spinlock 保护的
  struct 拷贝、无阻塞——5C 在状态锁内追加读队列深度 / 在飞状态时沿用同一约束。
- harness：`device.sh` 的「真值 → 投影 → 真值夹逼」与「按链路条件分支断言」是双模式场景的模板（5C 要多一个模式维度）；
  `fm1-smoke.py --selftest` 与 `snapshot-selftest.py` 已钉住投影对照。
- 5C 开工前的外部前置仍是 §7：人眼目检、真机触摸、FM-1 冒烟 5–7（最终固件的已接条件复验已由 Task 9 闭合）。
