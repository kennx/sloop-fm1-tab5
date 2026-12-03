# 阶段 5C（同步层 + 双模式）收口报告

> 分支 `feat/phase5c4`（从 `dev` `879d192` 拉出；**未合 `dev` / `main`**，合并由编排执行）。5C-1 / 5C-2 / 5C-3 已各自合回 `dev`
> （合并点 `ed67794` / `a456497` / `879d192`）。设备 Tab5 `/dev/ttyACM0`，FM-1 SLOOP 2.8.5 / 协议 12 接 USB-A 且全程在位，
> ESP-IDF 5.5.5，target `esp32p4`。规格 `docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md`。
> **状态：机器侧完成（2026-12-03）**——30 分钟 soak **PASS（第二次）**：首次以「跨组往返单次最大下降 132B > 128B」判红（0 断言失败；DI-71/72 同族的池历史噪声），硬复位 + 30s 后同条件重跑通过，失败读数保留。最终固件 `879d192`、FM-1 已接。
> 证据：`docs/dev/verify/5-pc1-2026-12-03/`（5C-1）、`5-pc2-2026-12-04/`（5C-2，含 DI-77 修复轮与两轮评审修复）、
> `5-pc3-2026-12-04/`（5C-3，Task 2–5 的 `task-{2,3,4,5}-readme.md` 与最终复验 `task-6-*`）、`5-pc4-2026-12-04/`（5C-4 设备全矩阵，`readme.md`）。
> **四项外部门禁仍未闭合**：操作员的拧旋钮 / 拔插核对（DI-76 / DI-78）、`fm1-smoke` 步骤 5–7、联动截图人眼目检、真机手指触摸。

## 1. 做成了什么

5C 让 Sound / Mixer 两张页与选轨、引擎、预置选择器在**联动模式**下直接驱动 FM-1：编辑经请求队列下发，FM-1 的改动经 push
回到 Tab5 的页面，模式切换有明确的冻结 / 恢复语义。5B 的三张页从「只读链路投影」第一次变成「可替换执行端」的客户端。

| 切片 | 产出 | 合回 `dev` |
|---|---|---|
| **5C-1 控制器骨架** | **ADR-014** 双模式调度（互斥编辑会话；接入只提示不自动切换；切到联动 = 本地会话冻结保留；断线保持联动并提示；重连重做初载）；`fm1_ctrl` 纯内核（FIFO 上限 16,384、**队尾同 key 瞬时 SET 合并**、超时重试上限 2、`NO_RETRY`、队满丢新、断连清空并计数、`flush`）+ 任务壳；console `SYNC STATS/ENQUE/FLUSH/HOLD`；`fm1-ctrl-test` 13/13 | `ed67794` |
| **5C-2 设备快照** | `editor_proto` 回复解析器（DUMP / TRACK_DUMP / TRACK_MIX / DESC / LIVE / push，`editor-proto-test` 13/13）；`fm1_session` 快照类请求 + push 订阅者；`fm1_state` 快照（**10 次请求初载**：DUMP → 四轨 TRACK_DUMP → TRACK_MIX ×4 → LIVE op 0；CHANGED / TRACK_CHANGED / RELOAD / STEP_CHANGED 的 push 应用；版本号 + 无撕裂取副本）；工作壳（LIVE 轮询**播放 8 Hz / 空闲 1 Hz**；链路事件 ⇒ `stale`；RELOAD ⇒ 重载）；console `SYNC SNAP/LIVE/LOAD/RELOAD`、只读 `FM1 TRACKMIX`；`fm1-state-test` 15/15 | `a456497` |
| **5C-3 执行端切换** | ADR-014 **附录 A**（EditCmd → 协议映射表）；`sloop_state`：`app_mode_t` + 执行端注入（`state_apply` 改回 `bool`，未映射命令 ⇒ 拒绝并置 `edit_rejected`）、`state_set_mode()` 冻结 / 恢复；新组件 `fm1_sync`（翻译 + 乐观更新，`fm1-sync-test` 13/13）；`main.c` 执行端接线；`sloop_ui/src/view.c` 页面覆盖层（参数值 / 走带 / 播放头只读跟随设备）；**三个模式入口**（Device 页按钮、`Sym+enter`、Device 页 ENTER）与拒绝提示；console `SYNC MODE`、只读 `ENG OUT`、`FM1 TRACKDUMP`；`sync.sh`（第十三条场景） | `879d192` |
| **5C-4 收口** | 本报告 + 路线图 / 规格 / 计划 / verification-log 状态；最终固件 `879d192` 的设备全矩阵（`5-pc4-2026-12-04/`） | 未合 |

交付面的关键事实：

- **冻结靠输出静音，不靠逐轨 `P_MUTE`**：`sloop_core_output_mute(true)` 让渲染照常跑引擎、只在出口清零输出块，
  所以联动期间本地 `LIVEHASH` 不变（`P_MUTE` 在 `proj_capture` 里，用它会让 hash 变化，违反 ADR-014）。切回独立时
  写回 mute / solo / 选中轨并解除静音，**走带保持停止**（SLOOP 没有 pause）。`ENG OUT muted` 是这条路径的只读口。
- **已验证可下发的编辑**（`sync.sh` ②–⑤，`FM1 GET` / `TRACKMIX` / `SYNC LIVE` 读回一致）：选轨、BPM 与其它全局、
  参数拖动与批量、mute（`TRACK_MIX` 绝对写）、solo（`LIVE` op 2 层 6 键，切换型不重试）、鼓轨电平（`G_DRLVL`）、
  换引擎 / 换预置（触发 RELOAD，快照随之刷新）；瞬时 SET 合并（`coalesced +4`）；`SYNC HOLD` 下乐观更新先于到达。
- **联动下被拒绝的命令**：步进 / 音序 / 走带 / 音符 / 声音设计 / 本地存储（ADR-014 A.2），不写本地也不入队，
  Sound 页提示 `NOT AVAILABLE IN COMPANION`。这些是 5D 的范围，**现在没有同步**。
- **`sync.sh`**：写前捕获 → 模式往返 → 下发读回 → 乐观更新 → RELOAD → 合并 → 拒绝 → 截屏 → 经执行端还原并对捕获逐项核对。
  5C-3 终版读数 **148 PASS / 0 FAIL / 3 段操作员待办**（入口 `2DC52C3F`）；5C-4 整轮同场景 **142 PASS / 0 FAIL / 3 待办**
  （入口 `palette=4`，调色板归一 / 还原的断言行不打印，无断言丢失）。
- **写 FM-1 的纪律已固化为硬规则**（规格 §5）：5C-1 的一次事故（§4 末）之后，凡写 FM-1 的设备核对在第一条写之前逐项捕获
  `fm1-orig-<时间戳>.txt`，收尾还原并逐项核对。5C-2 只读；5C-3 / 5C-4 的每一次写都有捕获且还原核对 0 差异。

## 2. 门禁矩阵（门禁 → 命令 → 证据 → 结论）

### 2.1 固件谱系（先读这段）

| 固件 | 内容 | 跑过什么 |
|---|---|---|
| `f0d907a`（5C-1） | `fm1_ctrl` 内核 + 工作壳 + `SYNC` 诊断 | host 13/13、设备 17 项断言（`5-pc1-*`）；拔插未做（DI-76） |
| `258dd02` → `493c357`+ → `0c58e36`+ → `6a2f6fb`+（5C-2） | 解析器、`fm1_state`、工作壳；DI-77 修复轮；评审修复轮（I1/I2、M1–M9）；残留 N1–N3 | 每轮 host + 构建 ×2 + 烧录 + 只读设备核对 24/24 → 36/36 → 40/40 → 34/34（`5-pc2-*`）；全程未向 FM-1 写 |
| `719b707` … `ac06e6f` → `01826f6` … `c98cc2d`（5C-3） | 状态层分派 → `fm1_sync` → 页面直驱 → `sync.sh` → 片评审修复波 → 评审后小修 | 首次经执行端写 FM-1（写前捕获）：Task 2 读回一致、Task 3 设备 91/0、Task 4 `sync` 148/0/3、修复波 `sync` 148/0/3 + LOCAL 四场景 + 矩阵三页 + M1/M6 12/12、最终复验 `task-6-*`（`5-pc3-*`） |
| **`879d192`（最终固件）** | 5C-3 合回 `dev` 的合并点；`git diff 879d192..HEAD -- firmware/ scripts/` 为空 | **5C-4 设备全矩阵**（下表，`5-pc4-2026-12-04/readme.md`）；`App version: 879d192`，无 `-dirty` |

5C-3 的设备读数跑在合并前的分支树上；5C-4 在合并后的 `879d192` 上重跑了整套（构建 / host / 十三条 / 矩阵 / heap），
所以最终固件有自己的完整读数，不靠「合并没改代码」的推断。

### 2.2 门禁表（固件 `879d192`，FM-1 已接）

| 门禁 | 命令 | 证据 | 结论 |
|---|---|---|---|
| 固件代码（构建） | `scripts/build.sh --clean && scripts/build.sh && scripts/build.sh` | `build-rc.txt`、`build-pass{1-clean,2,3}.log` | ✅ rc 0/0/0；pass 2、3 编译警告 **0**、CMake 提示 0；pass 1 仅 §5.5 豁免的 kconfig 提示对 |
| 固件代码（烧录 + 启动） | `scripts/flash.sh /dev/ttyACM0` + `boot-capture.py`（硬复位，不写 flash） | `flash.log`、`clean-boot.txt`、`clean-boot-transcript.log` | ✅ 3 × `Hash of data verified`；`App version: 879d192`；`main stack hwm=612`（≥512）；`UI 就绪: 14 页注册/1 已建`；`fm1_state 工作壳就绪` + `初载完成: sel=3 engine=12 preset=0 bpm=82 playing=0`；崩溃签名 0 |
| host 单测（11 套）+ 离线自测 | `host-gates.sh` → 11 个 `*-test.sh`；screenshot / sample_upload / gen_settings_fixture / screenshot_matrix / soak-selftest / fm1-smoke / snapshot-selftest / gen_project_fixtures `--host-check` | `host-gates.txt`、`host-*-test.log`、`host-*-selftest.log` | ✅ 全 rc 0：state **57**、fm1-state **15**、fm1-sync **13**、fm1-ctrl **13**、editor-proto **13/13**、usb-fm1 **5/5**、knob 16、sound 4、seq / synth 0 failures、host-test **182 golden**（0 changed / 0 gone）、0 health/voice/routing/CPU failures |
| 十三条注入场景 | `sweep-driver.py run1`：硬复位 + 30 s，`sound` 起，按下方顺序 | `run1-sweep-summary.txt`、`run1-entry.txt`、`run1-<场景>-{stdout,transcript}.log` | ✅ **13/13 rc 0，5,628 PASS / 0 FAIL / 0 WARN / 0 RETRY**，runner `LIVEHASH 301767D8` **入口==出口 ×13**，崩溃 / 重启签名 0；`sync` 另有 **3 段操作员待办**（WAITING_OPERATOR，不计入） |
| 全量截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `matrix-stdout.log`、`matrix/`（27 PNG + 10 联系表 + `matrix.csv` + 固件转录 `matrix.log`）、`matrix-summary.txt` | ✅ rc 0：**28 条目 = 27 PASS + 1 SKIP**（`device-no-link`：FM-1 已接，大声 SKIP，**不是通过**）；**143 锚点**全中；截屏复位重试 0；逐条目 LIVEHASH 不变，起点还原 `301767D8` |
| 设备自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | `selftest-heap-{stdout,transcript}.log` | ✅ rc 0：**182/182 ×2**（identical=182、mismatch=0）；第二次前后 `internal_free` 差 36B（≤1,024）；收尾 74,111B、`internal_min` **73,524B**（门限 61,440） |
| 入口还原 | `restore-capture.py`（只读）+ 一次硬复位 | `restore.txt`、`restore-reset-transcript.log`；复位前读数 `restore-before-reset-livehash-mismatch.txt` | ✅ `LIVEHASH 301767D8` == 入口；`SYNC MODE mode=local valid=1 stale=0 queue=0`；`FM1 STATUS link=ready … proto=12 need_upgrade=0`；`autosave_hash=301767D8 autosave_writes=0`；`streaming=1 xrun=0` |
| 阶段收口 soak（固件 `879d192`，FM-1 已接，硬复位 + 30 s） | `soak.py --duration 1800 --interval 60`（主控起跑；入口 `LIVEHASH 301767D8`、`internal_min` 74,056、`mode=local valid=1`） | `5-pc4-2026-12-04/soak-{stdout,transcript,summary,entry,boot}.*`；首次 `soak-run1-*-fail.log` | **run2 ✅ PASS**：1801s / 31 采样，堆 74,207→73,967B（min 73,812）、`xrun=0`、窗口化占空比最大 **14.40%**（上限 18.88%）、无 panic/WDT。**run1 ❌ 1 判定问题**：跨组往返单次最大下降 132B（> 128B），0 断言失败、堆 min 73,812、`xrun=0`、占空比 14.25% —— DI-71/72 同族，阈值未动 |
| 入口还原（soak 后） | soak 结束后读 `STORE LIVEHASH` / `ENG MEM` / `SYNC MODE` / `STORE STATS` | `5-pc4-2026-12-04/soak-restore.txt` | ⚠️ 出口 `LIVEHASH C2A8AC73` ≠ 入口 `301767D8`、`autosave_writes=1`（soak 自身改动工程，DI-75）；`mode=local valid=1 stale=0`、`internal_min` 73,812 |
| UI 视觉（机器侧） | 矩阵 143 锚点 + `sync.sh` ⑧ 的 Device / Sound 像素探针 | `matrix/sheet-*.png`、`run1-inject-sync-*-{device-local,device-companion,sound-companion,sound-rejected}.png` | ✅ 机器侧通过；**人眼目检仍 OPEN（§6）** |
| 联动协议 | `python3 scripts/fm1-smoke.py` | `host-fm1-smoke-selftest.log` rc 0 | ⏳ 步骤 5–7（拧旋钮 → 静置再拧 → 拔插）仍「待操作员」，未跑 ≠ 通过 |

十三条场景逐条（PASS 不含末行汇总行）：

| # | 场景 | rc | PASS | FAIL | LIVEHASH（runner 级） |
|---|---|---|---|---|---|
| 1 | sound | 0 | 423 | 0 | `301767D8` == `301767D8` |
| 2 | mixer | 0 | 302 | 0 | 同上 |
| 3 | device | 0 | 143 | 0 | 同上 |
| 4 | sync | 0 | 142（+3 段操作员待办） | 0 | 同上 |
| 5 | nav | 0 | 555 | 0 | 同上 |
| 6 | params | 0 | 396 | 0 | 同上 |
| 7 | store | 0 | 931（无 DI-68 漂移） | 0 | 同上 |
| 8 | song | 0 | 353 | 0 | 同上 |
| 9 | sys | 0 | 355 | 0 | 同上 |
| 10 | sequence | 0 | 567 | 0 | 同上 |
| 11 | synth | 0 | 814 | 0 | 同上 |
| 12 | step_edit | 0 | 330 | 0 | 同上 |
| 13 | transport | 0 | 317 | 0 | 同上 |

池往返读数（DI-71 / DI-72 口径，本轮均绿、未复跑、阈值 128B 未放宽）：`sound` ⑪ `42076 → 42056`（Δ **−20B**）、
`mixer` ⑧ `41916 → 41948`（Δ **+32B**）、`device` ② `49152 → 49148`（Δ **−4B**）。

两条如实记录：

- **`sys` 转录里有一条 DI-64 `task_wdt`**（`run1-sys-transcript.log` 第 4199 行起，`CPU 0: sys_selftest`）：SELFTEST chip 的
  182 例 golden 渲染连续占用 CPU0 > 5 s，IDLE0 喂不上狗；`CONFIG_ESP_TASK_WDT_PANIC` 未开 ⇒ 只打印、不复位。WDT 之后
  自检照常 `182/182 … result=PASS`，`sys` rc 0。sweep 驱动的第一版把 `task_wdt` 算进崩溃签名，于是在 `sys` 之后**在主机侧**
  停了一次（已完成 9/13）；核对设备未复位后改掉该正则、以 resume 模式续跑后四条，`run1-sweep-summary.txt` 保留了
  `# HARD_STOP` / `# resume` 两行。设备在两段之间约 2 分钟空闲，复位锚定只发生在 sweep 起点。
- **heap 之后 live 引擎处于工厂态**：`selftest-heap.py` 收尾读数 `LIVEHASH 5FB1EDD1`、`bpm=90`、四轨 `engine=0 preset=0`。
  原因是控制台 `ENG SELFTEST` 路径在 `STORE AUTO OFF` 下的既有行为（自检回滚引擎，AUTO OFF 不恢复以保护工作工程）；
  flash 上的 autosave 对象完好（`autosave_hash=301767D8 autosave_writes=0`）。处置 = 一次硬复位（不写 flash），复位后
  `301767D8` == 入口（上表「入口还原」行）。

## 3. 协议事实更正（以原文 / 源码为准，已回填）

| 事实 | 原先的写法 | 更正与出处 |
|---|---|---|
| LIVE 回复长度 | 上游 `EDITOR_PROTOCOL.md` 与调研文档写「op 后 50 字节」 | **`op` + 49 字节**（argc 50；原文把 op 算了进去，「早期测试版 32」同样含 op）——`docs/research/editor-protocol.md` §9 |
| TRACK_MIX 回复 | 规格 §3.4 初稿写含 solo / pan | **只有 level 与 mute**；solo 掩码在 TRACK(27) 尾字节与 LIVE 偏移 9（只读，无绝对写），pan 是参数 `P_PAN`——同上 + 规格 §3.4 已改 |
| DESC 字符串与 unit | Task 0 事实表写「字符串 ≤ 8 字符、unit 恒空」 | 字符串每个 ≤ 8 字符成立；**unit 不保证为空**（NOISE 的 CLK = `"st"`、INSERT 的 CRUSH RATE = `"Hz"`）——同上；host 用例 `desc_unit` |
| `P_PAN` / `P_MUTE` | ADR-014 附录 A 初版写成 41 / 42 | **39 / 40**（上游 `core.h:49-73`、`param_ids.h:53-54`），片评审 Important ① 更正 |

附录 A 另外钉住、此前文档没写清的三条：编辑器**自身**的写不产生 push（`ed_shadow` / `ed_known`），Tab5 不需要回环去重；
编辑器发起的选轨**不推 RELOAD**（host 要自己重读新选中轨）；坏参数的请求不回复。

## 4. 缺陷：发现与修复

| # | 缺陷 | 发现于 | 修复 | 证据 |
|---|---|---|---|---|
| 1 | **冷启动初载漏掉轨 0**（DI-77，已删条目）：`load_all` 按 `sel_hint = 0` 跳过轨 0 的 TRACK_DUMP，LIVE 报 `sel=3` 后只补轨 3 ⇒ 开机第一份快照里轨 0 的 engine / preset / 参数全 0；FM-1 选中轨 ≠ 0 时每次冷启动必现 | 5C-2 Task 4 文档复核，从 Task 3 转录里看出 | 初载一律 DUMP → **四轨** TRACK_DUMP → TRACK_MIX ×4 → LIVE（10 次请求），`sel_hint` 删除 | 冷启动第一份快照 == `SYNC LOAD` 后 == 已知值，只读复核 36/36（`5-pc2-*/fix-di77-*`）；`verification-gates.md` DeviceState (a) 加「开机第一份快照」判据 |
| 2 | **`SYNC LOAD` 自锁**：`fm1_state_task_load` 持着工作壳互斥量再进 `load_all`，后者取同一把非递归互斥量 ⇒ 控制台静默 | 5C-2 Task 3 设备核对首跑 | 进 `load_all` 前先释放 | `task-3-device-load-fail-deadlock.log`（负例）→ 24/24 |
| 3 | **初载期间的 push 被旧数据覆盖**：初载取到的值可能早于刚到达的 push，装载结束把新值盖掉 | 5C-2 评审 I1 | `fm1_state_push_seq()`：装载期间 changed + track_changed 计数变了 ⇒ `request_reload()` | host `push_during_load`（15/15）；真机未触发（DI-78 ⑤） |
| 4 | **短于轮询周期的拔插看不到**：链路只靠周期读检测 | 5C-2 评审 I2 | `fm1_state_task_on_link()`：`usb_fm1` 的 `on_link` 直达快照工作壳，断开立刻 `stale`、建立解除退避并重载 | 代码审查 + 构建；真机拔插未做（DI-78 ④） |
| 5 | **鼓轨 `P_LEVEL` push 写进 `G_DRLVL`**：上游对鼓轨发的 `P_LEVEL` 是死参数，却把鼓轨电平冲掉 | 5C-2 评审 M3；残留轮 N3 把 CHANGED 路径补齐 | TRACK_CHANGED 与 CHANGED 两条路径都让鼓轨 `P_LEVEL` 只进 `params`，`level` 仍 = `G_DRLVL` | host 断言（`push_track_changed` / `push_changed_selected_track`） |
| 6 | **RELOAD 落在退避窗口被丢**：初载失败的 1000 ms 退避期间清掉了 `need_reload` | 5C-2 复审 N2 | 退避只在 `!valid` 时压制 `need`，期间不清 `need_reload`；手动 LOAD 成功解除退避 | host + 代码审查；真机未触发（需连续失败） |
| 7 | **被接管的命令同时被本地执行**：`state_apply` 里 `to_local` / `applied` 两个布尔混用 ⇒ 联动编辑也写了本地引擎，破坏冻结 | 5C-3 Task 1 host 用例 ②③ 首跑红 | 分派逻辑修正（提交前） | state-test 56/56；变异「关分派 / 去冻结静音 / 去切回 select 写回」各杀 3 / 2 / 1 例 |
| 8 | **solo 第二次按下的回复被当坏回显**：solo 是键按下翻转，第二次 down 合法地回 `solos=0`，首版判 INVALID_RESPONSE ⇒ `NO_RETRY` 丢一条 | 5C-3 Task 2 设备 RED | `fm1_session` 的 `live_key` 回显核对接受翻转后的值 | Task 2 设备最终读数（`solos=0x1` → `0x0`，0 timeout / drop） |
| 9 | **Sound 选择器在联动下报 `ERR invalid` 且根本不入队**：选择器读 `state_sound_status()`，执行端接管后必须写 OK | 5C-3 Task 2 设备 | 执行端写回 sound 状态；state host 新断言 RED→GREEN | 换引擎 / 预置 ⇒ RELOAD，读回一致 |
| 10 | **组请求部分入队**：两请求命令（非选中轨换引擎 = TRACK + SET）逐条入队，队满或断链时可能只进一条 | 5C-3 片评审 M2 | `fm1_ctrl_task_enqueue_group()`：链路 + 容量整组预检后一次入队 | 代码审查 + 构建；`n > 1` 的路径当前无 UI 可达（页面只编辑选中轨） |
| 11 | **预置回绕的回显导致 INVALID_RESPONSE**：PRESET 回复是 `preset % npresets` | 5C-3 片评审 M9 | 接受 `replied <= requested` 且引擎回显一致 | 代码审查 + 构建；回绕分支无 UI 路径可达 |
| 12 | **工作壳出队慢**：入队通知是累积位，worker 取完一件回到 200 ms 等待 ⇒ 16 条要约 3 s | 5C-1 Task 2 设备实测 | 队列非空且未 HOLD 时不等待 | 16 条 ≤ 463 ms（`5-pc1-*/task-2-device-check.log`） |
| 13 | 片评审修复波（5C-3） | agent-361 评审 | ADR 参数 id（§3）；联动下页面不显示 FM-1 播放态 ⇒ `view.c` 只读覆盖 `playing`；`edit_rejected` 被本地类命令清掉；选择器打开时模式键未先取消；联动下鼓 kit 写误报 FROZEN；`SYNC` 帮助缺 MODE；`PARAM*` 回显本地值（加 `mode=companion`）；STEP 播放头取设备实时步号 | `5-pc3-*/task-5-readme.md`、`task-6-*`；M1/M6 专项 12/12；state 57/57 |

**事故（须告知用户）**：5C-1 Task 2 的设备脚本经 `SYNC ENQUE` 改了 FM-1 选中轨的 id 1..16。id 1（ATK）= 65 已核实为原值并还原，
**id 2..16 的测试前原值丢失**（首轮脚本崩溃、未走到还原，转录在重跑时被覆盖），现值 12、13、13、14、15、16、17、18、3、20–25。
若该轨音色是用户调过的，需在 FM-1 上重载预置 / 工程（`5-pc1-2026-12-03/readme.md`「FM-1 状态」）。裁决：把「写 FM-1 前先逐项捕获原值
并落盘、崩溃后不得覆盖首轮转录」记为硬规则（规格 §5），`sync.sh` ⓪ 即其落地。

## 5. 残余与延后项

| 编号 | 一句话 | 对 5C 结论的影响 |
|---|---|---|
| DI-80 | 联动下设备钳位后的回显值不回灌快照（编辑器自身写没有 push，也没有跟进 GET） | 目前无 UI 路径可达（页面写入已按同一份描述符钳位）；5D 接 ack 反馈时一起做 |
| DI-79 | TP / INSERT / ESYNC 与引擎钩子的动态标签在联动下仍取本地轨；拒绝提示只在 Sound 页 | 标签只在两机同号轨的 ITYPE / ESYNC 不同时可见；STEP / TRANSPORT / SONG 被拒时静默——5D 接管这些命令时落 |
| DI-78 | 操作员路径未验证：push 上行、8 Hz 播放态轮询、拔线 / 重插（含 on_link、初载期间 push） | `sync.sh` ⑦a/⑦b/⑦c WAITING_OPERATOR；真机上 `FM1 EVENTS total=0`，push 应用链从未跑过 |
| DI-76 | `fm1_ctrl` 断链 / 重连只有 host 覆盖 | `dropped_on_disconnect` / 队列清空 / 重连后可用在真机上无读数；VBUS 断电模拟不成立 |
| DI-75 | soak 会改动工作工程 | 本次 soak 出口 `C2A8AC73`（入口 `301767D8`，`autosave_writes=1`）；下次以本设备为入口的任务从 `C2A8AC73` 起算 |
| DI-64 | `ENG SELFTEST` 期间的 task-watchdog 报告 | 本轮 `sys` 一次、heap 两次，只打印不复位 |
| DI-68 / 71 / 72 | `store` 入口恢复缺通用写回；`sound` ⑪ / `mixer` ⑧ 池往返对池历史敏感 | 本轮 store 无漂移、池读数 −20 / +32 / −4B 首跑通过；状态不变 |
| AGENTS.md | 32,624 B（上限 32,768 B，**余量 144 B**） | 本收口未改 AGENTS.md（无事实变化）；后续新增内容只能进 `docs/dev/reference/` |

## 6. 仍未闭合的外部门禁

1. **操作员在场的联动核对**（`bash scripts/inject/sync.sh`，⑦ 三段）：在 FM-1 上拧旋钮 ⇒ `SYNC SNAP PUSH changed ≥ 1` 且页面跟随；
   拔线 ⇒ `stale=1`、队列清空、`FM-1 NOT CONNECTED` 提示；重插 ⇒ `valid=1` 重载、新编辑到达。另需 FM-1 上按 PLAY 后看
   `SYNC LIVE polls` ≈ 8 Hz 与 PING 毫秒数。`fm1-smoke.py PORT` 跑通后末行应为 `FM1 SMOKE PASS 7/7`。未跑 ≠ 通过。
2. **联动截图人眼目检**：`5-pc4-2026-12-04/run1-inject-sync-*-{device-local,device-companion,sound-companion,sound-rejected}.png`
   与 `matrix/sheet-*.png`（对照 `third_party/sloop-fm1-go/screenshots/`）。机器侧只有像素锚点 / 探针：Device 的模式按钮与
   `FM-1 CONNECTED - SWITCH?` 提示行、MODE 行着色、Sound 的拒绝提示行墨量。**所有联动截图都是 `playing=0`**——
   显示 FM-1 播放态需要操作员在 FM-1 上起播（代理不得发 LIVE op 1）。
3. **真机手指触摸**：Sound 槽拖动、Mixer 推子、Device 模式按钮的跟手感；5B 整体的开放项。
4. **`device-no-link` 矩阵条目**：FM-1 已接 ⇒ SKIP，需拔掉 FM-1 后补跑 `--pages device`（5B-3 未接条件下 PASS 过，本固件未重跑）。

## 7. 对用户意味着什么

- **联动模式（已验证的部分）**：FM-1 接入 Tab5 后，在 Device 页按模式按钮（或 `Sym+enter`、Device 页 ENTER）进入联动，
  Tab5 上对**音色与混音**的编辑——Sound 页的参数槽、Mixer 的推子 / mute / solo、选轨、换引擎、换预置、BPM——会即时下发到 FM-1
  并在 FM-1 上生效；FM-1 的同名值显示在 Tab5 页面上。切回独立，本地工程原样恢复（走带保持停止）。这些是机器侧经
  `FM1 GET` 读回验证的，**尚未经人眼对照两块屏幕确认**。
- **没有同步的部分**：**音序与编排（步进、pattern、section / chain、SONG、走带）不同步**——联动模式下这些编辑在 Tab5 上被拒绝
  （不写本地、不发给 FM-1），只在 Sound 页有提示。这是 5D 的范围。
- **Tab5 在联动模式下不出声**：本地引擎被静音，FM-1 的 USB 音频采集（UAC1）是 5E；现在声音只从 FM-1 出。
- **FM-1 上拧旋钮 → Tab5 跟随**这条路径代码与 host 用例齐备，但**真机上从未有 push 到达过**（无操作员），请勿当作已验证。
- **断线行为**（模式保持联动、队列清空、重连重载）只有 host 覆盖，真机拔插未做。

## 8. 集成状态与设备状态

- 分支 `feat/phase5c4`，`dev` 分叉点 `879d192`，**未合 `dev` / `main`**；合回 `dev` + 合并后门禁由编排执行。
  5C-1 / 5C-2 / 5C-3 的合并后门禁各自通过（构建 0 警告、host 全 rc 0）。
- 受测固件谱系见 §2.1；`git diff 879d192..HEAD -- firmware/ scripts/` 为空。
- **设备状态（5C-4 收尾，`restore.txt`，soak 起跑前）**：`LIVEHASH 301767D8`（`bpm=132`、`sel=0`）、`palette=4`（MONO）、
  `fm6p_slot=80`、`mode=local valid=1 stale=0 queue=0`、`ENG MEM internal_free=74443 internal_min=73856`、autosave on
  （`autosave_hash=301767D8`、`writes=0`、`STORE STATS objects=0`）、**FM-1 仍接在 USB-A（`link=ready`、proto 12；FM-1 侧 `sel=3 engine=12 preset=0 bpm=82`，
  自 `sync` ⑨ 核对后无任何写入）**。**soak 正在运行**，其出口状态由主控回填 §2.2。
- **一条如实记录**：设备入口工程在本阶段由 `2533129E` / `2DC52C3F`（5C-3 全部读数的入口）变为 **`301767D8`**，
  调色板 0 → 4、`fm6p_slot` 0 → 80。`ENG SNAP` 的 bpm / 选轨 / 走带相同，差异在步内容；变化发生在 5C-3 最终复验与 5C-4 入口之间，
  **没有二分**。两轮各自入口==出口。下次以本设备为入口的任务须知入口现为 `301767D8`、调色板 MONO。
- 与 5C-3 读数的差（sound 430 → 423、mixer 308 → 302、device 149 → 143、sync 148 → 142）是入口 `palette=4` 下调色板归一 / 还原的
  断言行不打印，无断言丢失（`5-pc4-*/readme.md` §2）。

## 9. 下一步：5D（Sequencer + Live + Song）

1. **步进 / pattern / SONG 的请求映射**：在 `fm1_sync` 上按 ADR-014 附录 A 的形式补 `STEP_SET` / `TRACK_STEP` / `DRUM_STEP` /
   `LOCK_SET` / `MICRO_SET` / `FILL_SET` 与 `LIVE` op 1–12；现在被拒绝的命令届时改为接管。
2. **ack 反馈（DI-80）**：`fm1_ctrl` 的 ack 带回 `TRACK_PARAM` / `SET` 的钳位回显，执行端按入队顺序回灌快照。
3. **Now/Late 两模式与 SEND**、音序页重做（旧 STEP / TRANSPORT / PLAY / TOOLS 退役）。
4. **LIVE op**：本阶段只用了 op 0（轮询）与 op 2 层 6 的 solo 键（Sloop Go 同法）。**其余 LIVE op 在 5D 设计它们之前仍然禁止**
   （走带 op 1、pattern op 8 …）；代理与脚本不得用 LIVE op ≠ 0 让 FM-1 起播。
5. 随 5D 落的提示：被拒命令的页面级提示扩到各页状态行（DI-79 的后半）。

开工 5D 前建议先清 §6 的操作员项：5D 要把现在「只有 host 覆盖」的断连 / 重载路径变成用户日常路径。
