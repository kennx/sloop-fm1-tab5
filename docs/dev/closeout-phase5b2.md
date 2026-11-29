# 阶段 5B-2（Mixer 页）收口报告

> 分支 `feat/phase5b2`（**未合 `dev` / `main`**，合并由编排执行）。受测固件 **`7f8e854`**（工作树干净，启动自报
> `App version: 7f8e854`，无 `-dirty`；其后只有证据与 docs 提交，`git diff 7f8e854..HEAD -- firmware/ scripts/` 为空）；
> 脚本 `6f29b62`（Mixer 场景按全局鼓音量取真值 + 触摸回调链断言）。设备 Tab5 `/dev/ttyACM0`，ESP-IDF 5.5.5，target `esp32p4`。
> **状态：机器侧完成（2026-11-29）。** AGENTS §5.5 的全部机器门禁在**同一固件**上通过：clean 构建 ×3（0 警告）、八项 host +
> 四项离线自测、烧录/启动、十一条注入场景 5,387 PASS / 0 FAIL、全量截屏矩阵 26 条目 / 135 锚点、182/182 两次全量自检、
> 30 分钟 soak（`xrun=0`、窗口化占空比 13.53%）。
> **三项外部门禁仍未闭合**：① Mixer 截屏人眼目检（对照 `third_party/sloop-fm1-go/screenshots/9.png`；本项目至今没有任何人工目检），
> ② 真机手指触摸/拖动/手感，③ 5B-1 遗留的 FM-1 冒烟步骤 5–7（需操作员）。
> 证据：`docs/dev/verify/5-pb2-2026-11-29/`（`readme.md` §8 / §8.1 为最终固件门禁表，`SHA256SUMS` 覆盖全目录）与
> `docs/dev/verification-log.md`。

## 1. 做成了什么

把 TRACKS 页（四张信息卡）换成 Sloop Go 式的 **Mixer** 页：四条竖向通道条，一屏看齐四轨的电平、Mute/Solo 与编辑入口。
页 id 沿用 `APP_PAGE_TRACKS`（1），页名改为 `mixer`，`tracks` 别名删除（`UI tracks` ⇒ `UI ERR page`）。

| 任务 | 产出 |
|---|---|
| Task 0 | 基线测量与路径核对（TRACKS est 7,168 / delta 5,532–6,040 / build 8–9ms；SEQ→TRACKS 14,088/14,104/14,084；命令事实：console `PARAM` 只作用于选中轨、MUTE/SOLO 无 console 命令、新 TAP 种类从 40 起）；24 对象外推 ≈7,250B ⇒ est 10,240 可行 |
| Task 1 | `page_mixer.{h,c}`：4 条 × 6 对象（标题 / 电平读数 / 自绘轨道+滑块 / MUTE / SOLO / EDIT，三个按钮各为**单个** label），静态数组进 PSRAM；页表 `{APP_PAGE_TRACKS,"MIXER",10240}`、组表 `X(MIXER, APP_PAGE_TRACKS)`、console 页名 `mixer`（`tracks` 删除）；13 页扁平序不变 |
| Task 2 | 交互与键盘：标题 TAP = `SLOOP_TAP_TRACK_CARD`（回显冻结 `-> TRACKS select track=`）；推子 TAP = 选轨 + 按可见轨道（页内 y 166..466）线性 0..127、上下边距钳位；MUTE/SOLO 翻转；EDIT = 选轨 + 异步切 SOUND（已选中轨为 miss）；`SLOOP_TAP_MIXER_{LEVEL,MUTE,SOLO,EDIT}=40..43`；键盘 ←/→ 环绕选轨、↑/↓ ±1、ENTER = EDIT；console `UI MIXER LEVEL <k>` 直读 `st->core.trk[k].level` |
| Task 3 | 退役 `page_tracks.{h,c}`（符号寄生在 `theme.h` 的一并清），CMake 源表与注释改指 MIXER；保留 `ui_track_color` / `SLOOP_TAP_TRACK_CARD` / 冻结回显 |
| Task 4 | 注入 harness：`run_mixer` 11 段 ⓪–⑩ + `scripts/inject/mixer.sh`；**退役 `run_tracks`/`run_tracks_keys`/`tracks.sh`**（mute/solo/选轨/电平/卡几何断言全部迁入 `run_mixer`）；`select_track()` 页名 `mixer`（标题行 y 347→**130**）；`run_nav` 13 页序 / MIXER 组签 / Σest 10,240 / 有序对，`run_sys` 的 CYAN 相邻页探针改 `UI mixer`；`soak.py` 的 `PAGES`/`GROUP_PAGES`/`POOL_RT_REP`；矩阵 `mixer` default/muted/editing（总 **26** 条） |
| Task 5 | 文档同步：AGENTS §5.1/§5.3/§5.4/§5.4.1、`docs/dev/reference/{firmware-map,scripts,verification-gates,console-and-injection}`、ADR-008、012、002、证据包 readme；新增 DI-71 |
| Task 6 | 设备全矩阵（固件 `2fff055`，功能代码 = `7f70156`）：构建 ×3、12 项 host/离线、烧录/启动、十一条场景（`mixer` ⑧ 一次 −156B 瞬态红，同顺序复跑 +28B，登记 DI-72）、矩阵 26/135/394 PASS、heap 182/182 ×2 |
| 终审修复波 | **C1** 鼓轨推子改全局 `G_DRLVL`（`CMD_SET_GLOBAL{L_G_DRLVL}`，读数取 `st->g[L_G_DRLVL]`；轨 0–2 仍 `P_LEVEL`）；**C2** Mixer 物理触摸接线（标题/推子/三按钮 `CLICKED` → 取 indev 逻辑点减 `UI_TAB_BAR_H` → `page_mixer_tap`，绘制/TAP/触摸同一动作路径），新增测试钩子 `UI CLICK <x> <y>`（临时 pointer indev → LVGL 命中测试 → `CLICKED`，注入点按 90° 显示旋转反变换）；I1 `UI tracks` 加断言；I2 池判据口径修正；登记 DI-73（SOUND 鼓轨 Voice 卡死 `P_LEVEL`，本阶段不修） |
| Task 8 | 最终设备 sweep（`7f8e854`）：构建 ×3、12 项 host/离线、烧录/启动、十一条场景 **5,387 PASS / 0 FAIL / 0 WARN**、矩阵 412 PASS、heap 182/182 ×2、30 分钟 soak PASS |
| Task 7 | 本报告 + 路线图 5B-2 ✅ + 012 收口注记 + 规格交付注记 + 计划勾选 + verification-log 收口行 |

交付面的关键事实：

- **页与预算**：页 id 1、页名 `mixer`、组签 `MIXER`、13 页 / 9 组、Σest **121,856**（原 118,784）；Mixer **est 10,240 未上抬**，
  实测 delta 6,364–7,368B（场景 ① 与构建日志；已建多页的上下文峰值 7,532B、`UI MEM` 页行最大 7,404B），
  build 9–16ms。「三按钮拆成 3 对象」的第二退路**没有使用**。
- **池**：`SEQ（STEP+TRANSPORT 全建）→ MIXER` 池剩余 **13,104B**（Task 4）／12,328–12,340B（Task 8 同一次开机多页上下文），
  均 ≥4,096；`STEP↔MIXER` 往返 ⑧ `−48B`（Task 8，单次最大下降 48B ≤128B）。
- **鼓轨语义**：鼓推子写 `song.g[L_G_DRLVL]`，不是 `p[P_LEVEL]`——设备上每个鼓推子动作后 `PARAM GLOBAL 25` == `UI MIXER LEVEL 3`，
  同时 `ENG SNAP trk 3 level` 停在入口值 104（证明死参数未被写）。
- **触摸路径**：`UI CLICK` 不是 `TAP` 的别名——它派发真实 `CLICKED`；⑥c 点标题选轨、点鼓推子改全局电平、点 MUTE 翻转/回翻、
  点按钮缝无动作、点 EDIT 切页全部由 `STATE`/`ENG`/`PARAM GLOBAL` 断言。
- **harness**：`mixer` 场景 **308 PASS / 0 FAIL**，runner 级 `LIVEHASH 3617F675→3617F675`（含 ④b 的 GLO/SEL 层键段与
  `mixer_others_same` 扇出判别）；退役场景的断言无遗漏迁移（`grep -rn 'run_tracks\|tracks\.sh' scripts/` 为空）。

## 2. 门禁矩阵（门禁 → 命令 → 证据 → 结论）

最终固件 `7f8e854` 上的一轮（`readme.md` §8 / §8.1）；完整读数与日志行号见该文件。

| 门禁 | 命令 | 证据 | 结论 |
|---|---|---|---|
| 固件代码（构建 ×3） | `scripts/build.sh --clean` → `build.sh` ×2 | `task-8-build.txt`、`task-8-build{1,2,3}.log` | ✅ rc 0/0/0；编译警告 **0/0/0**；首遍只有 §5.5 豁免的 CMake/kconfig 提示对，后两遍 0 提示 |
| 固件代码（烧录 + 启动） | `scripts/flash.sh /dev/ttyACM0` + esptool 硬复位抓串口 | `task-8-flash.log`、`task-8-boot.log` | ✅ `Hash of data verified` ×3；`App version: 7f8e854`、`ELF file SHA256: bc6a12da7…`、13 页注册/1 已建、内部堆 83,527B；fatal / abort / backtrace / Guru / panic 0 |
| host 单测（8 项） | `scripts/{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.sh` | `task-8-{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.log` | ✅ 全 rc 0：`ALL HOST TESTS PASSED (subset)`（182 golden，0 changed / 0 gone，CPU 超预算 0）、state 46/46、knob 16/16、sound 4/4、seq + persist PASS、synth PASS、editor-proto 6/6、usb-fm1 5/5 |
| 离线自测（4 项） | `soak-selftest.py`、`screenshot.py --selftest`、`screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py` | `task-8-{soak,screenshot,matrix,snapshot}-selftest.log` | ✅ 4/4 rc 0（matrix selftest：`MATRIX 26 条目 / 13 页` + 判定/联系表/CSV 往返回归） |
| 十一条注入场景 | 硬复位 + 30s → `bash scripts/inject/<name>.sh /dev/ttyACM0`（`sound` 首跑，其余十条同一次开机不中断） | `task-8-sweep-summary.txt`、`task-8-sweep-rc.txt`、`task-8-<name>-{stdout,transcript}.log` | ✅ **11/11 rc 0、5,387 PASS / 0 FAIL / 0 WARN**；11 条 runner 级 `LIVEHASH 3617F675→3617F675`；`sound` ⑪ −48B、`mixer` ⑧ −48B，本轮无 flake、无重跑 |
| 全量截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `task-8-matrix-full-stdout.txt`、`task-8-matrix-rc.txt`、`task-8-matrix-full/`（26 PNG + 10 联系表 + `matrix.csv`/`matrix.log`）、`task-8-{sound,mixer}-*.png` | ✅ **412 PASS / 0 FAIL**；26/26 解码、**锚点 135 个**、**复位重试 0**；逐条目 `LIVEHASH D7141C2A == 归一起点`、收口 `3617F675`、autosave 回 `on` |
| 设备自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | `task-8-selftest-heap.txt`、`task-8-selftest-heap-transcript.log` | ✅ rc 0（323s）：两次 `182/182 identical=182 health_fail=0`；Δ **268B / 36B**（≤1,024）；`internal_min` 最低 **75,516B**（≥61,440） |
| 阶段收口 soak | 硬复位 + 30s → `soak.py --duration 1800 --interval 60` | `task-8-soak-{stdout,summary,transcript}.log/.txt`、`task-8-soak-{boot,entry,reset}.*` | ✅ **1801s / 31 采样 / 150 轮**：`xrun=0`、窗口化占空比最大 **13.53%**（≤18.88%，末次累计 13.44%）、内部堆 76,235→75,975B、无 panic/WDT；入口/出口 `LIVEHASH 3617F675` |
| 入口还原 | 复位后 `STORE LIVEHASH`/`ENG MEM`/`FM1 STATUS`/`STORE STATS`/快照 | `task-8-restore.txt`、`task-8-restore-transcript.log` | ✅ `3617F675`（= 入口基线）、`autosave=1 autosave_hash=3617F675`、`FM1 STATUS link=ready`（Felucca 2.8.5 / proto 12，未操作）、`playing=0`、四轨 `level=104 mute=0 solo=0`、`set_palette=3 set_dirty=0`、`UI MEM registered=13 sum_est=121856` |
| UI 视觉（机器侧） | 矩阵锚点 + 场景内像素抽检 | `task-8-matrix-full/mixer-*.png`、`sheet-mixer.png` | ✅ 机器侧通过（MIXER 三态 17 锚点：标题轨色 / 电平文本 / 推子轨道与已选高度 / MUTE 底 / EDITING 文案 / muted 轨 2 SOLO `accent` 3,602px）；**人眼目检仍 OPEN（§6.1）** |
| 联动协议 | `fm1-smoke.py`（5B-2 未触碰 `usb_fm1`/`editor_proto`） | 无（本阶段未跑） | ⏳ 沿用 5B-1 的「步骤 1–4 PASS、步骤 5–7 待操作员」；5B-2 分支对 `firmware/components/{usb_fm1,editor_proto}` 的 diff 为空，属回归复核而非本阶段门禁 |

## 3. 关键读数

| 项 | 读数 | 口径 / 出处 |
|---|---|---|
| Mixer est | **10,240B**（512 对齐，未上抬） | `UI MEM page id=1 title=MIXER est=10240` |
| Mixer 首建 delta | **6,364–7,368B**（场景 ① 与构建日志；build 9–16ms）；已建多页的上下文峰值 7,532B、`UI MEM` 页行最大 7,404B | `task-4/7/8-mixer*` 的 `① MIXER delta=`、`task-8-*-transcript.log` 的 `页面构建 page=MIXER(1)` |
| `SEQ → MIXER` 过渡 | `池剩余=13,104B`（Task 4）／12,328–12,340B（Task 8 多页上下文），≥4,096 | `task-4-mixer.log`、`task-8-mixer-stdout.log` ⑧ |
| `STEP↔MIXER` 往返 ×10 | `41840 → 41792`（Δ−48B，单次最大下降 48B，\|Δ\|≤128B） | 同上 ⑧ |
| 页表 | 13 页 / 9 组、`registered=13`、`sum_est=121,856`、MIXER 组 `sum_est=10240` | `task-8-restore.txt`、`UI MEM` |
| 鼓轨电平 | `PARAM GLOBAL 25` == `UI MIXER LEVEL 3`；`ENG SNAP trk 3 level` 保持入口值 104 | `task-7-fix-mixer.txt` ②/⑥c、`task-8-mixer-stdout.log` |
| 触摸注入 | `UI CLICK` 经 LVGL 命中测试点标题/推子/MUTE/按钮缝/EDIT 全部按预期 | `task-8-mixer-stdout.log` ⑥c |
| 注入场景 | **5,387 PASS / 0 FAIL / 0 WARN**（sound 430 / mixer 308 / nav 539 / params 402 / store 937 / song 359 / sys 360 / sequence 573 / synth 820 / step_edit 336 / transport 323） | `task-8-sweep-summary.txt` |
| 截屏矩阵 | **26 条目 / 13 页 / 135 锚点 / 412 PASS / 0 重试 / 10 联系表** | `task-8-matrix-full-stdout.txt` |
| 内部堆 | `internal_min` 最低 **75,516B**（≥61,440）；soak 期间最低 75,296B；收尾 `internal_free=76,163B` | `task-8-selftest-heap.txt`、soak summary |
| 渲染占空比 | 窗口化最大 **13.53%**（上限 18.88%，累计末值 13.44%） | soak summary |
| soak 池 | PLAY 稳态跨组往返 `46,072 → 46,036`（Δ−36B，单次最小 −56B，容差 ±128B） | soak summary |

## 4. 偏差、裁决与修过的硬伤

1. **页 id/页名**：沿用 `APP_PAGE_TRACKS`(1)、页名 `mixer`、删除 `tracks` 别名——页 id 只增不删，`UI <page>` 是脚本接口；
   所有脚本调用点在同一任务内改完（`grep` 无活引用）。
2. **EDIT 在已选中轨上是 `TAP miss`**：Task 2 首版让 EDIT 无条件切 SOUND；裁决改回规格 §3 与 Sloop Go（`EDITING` 文案 + 不可点），
   键盘 ENTER 仍进 SOUND（显式意图）。若错：改回一个判断即可。
3. **推子映射按「可见轨道」而非整条带**：页内 y 166..466 线性 0..127、上下 54px 边距钳位 127/0。按整条带映射会让轨道顶端只到
   ≈110，滑块离手指最长 54px（Task 1 评审 Important）。终审又修正为**滑块中心行程**（两端各差 12px ≈5 级）。
4. **推子落地语义**：触摸走 `LV_EVENT_CLICKED`（松手落地），`TAP`/`UI CLICK` 注入是按下派发、无拖动跟踪——这是规格 §9 裁决
   「复用 LVGL 点击判据、接线最小」的代价。若真机需要实时跟手，改 `LV_EVENT_PRESSED`/`PRESSING`（已记在注记里，未实现）。
5. **保留 Solo**（上游 `MixerScreen.kt` 没有）：旧 TRACKS 页已展示 Mute/Solo、SLOOP 面板有 SOLO 语义；代价是与 Sloop Go 多一个按钮。
6. **`UI ERR page` token**：`UI <未匹配单 token>` 一律回 `UI ERR page`（不再是 `UI ERR not_registered <id>`）；`UI tracks` 的拒绝
   在 ① 段有断言（I1），不只是文档声明。
7. **`select_track()` 命中点 y 347→130**：347 落在推子区，会在「选轨」时顺手改电平；标题行 y=130 只选轨。x 几何不变，90 处调用方透明。
8. **矩阵 26 条（不是 27）/ 锚点 135（不是 134）/ 场景 11 条（不是 12）**：24 − `tracks` + `mixer`×3 = 26；`68bb976` 给
   `mixer muted` 加 1 条 accent 锚点后为 135；`tracks` 退役 + `mixer` 新增，场景总数不变。规格/计划原文的笔误已在 Task 5/8 修正，
   历史读数保留原值。
9. **终审修复波的两个真硬伤（C1/C2，修复前有红证据）**：
   - **C1**：鼓轨推子写 `P_LEVEL`，而引擎的鼓总线增益读全局 `G_DRLVL`（`fx.c` 只对 `k<NPART` 应用 `P_LEVEL`）——推子对音频无效，且
     `trk[].level` 投影同错使门禁自洽地假绿。修复后设备断言可判别（`PARAM GLOBAL 25` 变、`trk[3].level` 不变）。
   - **C2**：Mixer 只注册 `DRAW_MAIN`，物理触摸完全无效（`TAP` 绕过 LVGL 看不见）。首版 `UI CLICK` 未把逻辑坐标反变换回
     90° 旋转的面板原生坐标，⑥c/② 全红（RED 事实留档于 readme §7.3；原始 transcript 同会话内即修、未入库）。
10. **est 未动、池未扩**：24 对象实测 6,364–7,368B（多页上下文峰值 7,532B），est 10,240 余量 ≥2.7KB；「三按钮并成自绘条」退路未启用。

## 5. 残余与延后项

| 编号 | 一句话 | 对 5B-2 结论的影响 |
|---|---|---|
| DI-71 | `sound` ⑪ 的 SOUND↔STEP 池往返对池历史敏感（同固件 −20B 与 −140B 并存） | 不影响（本轮 ⑪ −48B、单次最大下降 52B）；复位锚定顺序**只降低假红概率**，不是通过保证 |
| DI-72 | `mixer` ⑧ 同类敏感性（Task 6 在锚定顺序上仍读到 −156B，复跑 +28B） | 不影响（Task 8 首跑 −48B）；阈值 128B **未放宽**，下轮改判据前沿用「记录逐轮读数 + 单次最大下降」口径 |
| DI-73 | SOUND 的 Voice 卡首槽 `P_LEVEL` 在鼓轨上仍是死参数（可编辑、不生效） | 不影响 Mixer 结论；**不得声称已可用**；修法跨 `sound_slot_t`/host 测试/`inject.py` 镜像/`sound.sh` 槽数判据 |
| DI-68 | `store` 入口恢复缺步/锁/鼓 lane 的通用写回通道 | 本轮 `store` 937/0 **无 WARN**，但入口==出口只证明「该固定点幂等」，不等于任意入口逐位不变 |
| DI-66 | 部分场景回退缺场景级 `try/finally` | 正常路径不影响；异常中止时需手动 `STORE PROJ LOAD` 恢复（`mixer` 自身已用 `try/finally` 与入口快照） |

5B-1 的残余（DI-63 占空比余量、DI-67 静态文本同步绘制、DI-69 焦点弧色无专测锚点、DI-70 `s_ctx` 跨任务可见性）本轮无新证据，状态不变。

## 6. 仍未闭合的外部门禁

### 6.1 截屏人眼目检（**仍未做，5B-2 的主门禁**）

对象：`docs/dev/verify/5-pb2-2026-11-29/task-8-mixer-{default,muted,editing}.png`（与矩阵副本一致）、
`task-8-matrix-full/sheet-mixer.png`、`sheet-mix.png`、`sheet-all.png`；对照 `third_party/sloop-fm1-go/screenshots/9.png`
（Sloop Go `MixerScreen.kt`）。

机器侧只证明了：尺寸 1280×720、非空、MIXER 三态 17 个锚点（标题用轨色、电平数字、推子轨道 `UI_PANEL_HI` + 已选高度
`UI_ACCENT` + 滑块 `UI_TEXT`、MUTE 开时底 `UI_ERROR`、选中轨 `EDITING` 文案、muted 帧轨 2 SOLO `UI_ACCENT` 3,602 px）。
**不能替代**：整体版式是否像 mixer、四条带的疏密/对齐、20pt 标题与 16pt 读数在真机尺寸下是否可读、主题调色板下的对比度、
与上游 `9.png` 的观感差距。

顺带（不阻塞 5B-2）：矩阵的 `sound-default`/`play-default`/`step-default`/`song-default`/`system-default` 与
`sheet-all.png` 也在同一证据包里，可在同一次目检中一起看。

### 6.2 真机手指触摸与手感（**没有验证**）

`UI CLICK` 与 `TAP` 都是合成事件：能证明「`CLICKED` 回调链存在且动作与 TAP 同一路径」，**不能**证明手指按压的命中容忍度、
推子拖动跟手（当前只在松手时落地）、长按/多点/滑出按钮的边界手感。这些是 spec §4 的「待验证假设」。

### 6.3 FM-1 冒烟步骤 5–7（5B-1 遗留，需操作员）

`fm1-smoke.py` 在 5B-1 读到 `FM1 SMOKE FAIL 4/7`（步骤 5 提示「拧一个声音参数旋钮」后 60s 无操作）。5B-2 未触碰
`usb_fm1`/`editor_proto`（分支 diff 为空），但仍须由操作员完成：拧旋钮 → 静置 10s 再拧 → 拔线/重插，跑通后末行应为
`FM1 SMOKE PASS 7/7` 并按 §5.4 晋升证据。未跑 ≠ 通过。

## 7. 下一步：5B-3（Device 页）

5B-3 的落点（规格 `2026-11-26-phase5b-sound-mixer-device-design.md` §5.7）：**Device 页入口点**——链路投影/提供者
（`state_set_link_provider`，把 `usb_fm1` 的状态/INFO 归一成状态层可读投影）、新增 `APP_PAGE_DEVICE`（第 **14** 页，SYS 组）、
Device est **3,072**；`device.sh` 按 FM-1 未接/已接两种状态断言真值（未接时不得伪造 ready）。

5B-2 留给 5B-3 可直接复用的东西：

1. **页注册范式**：`ui.c` 的 `k_builtin_pages[]` 单行入口（id/标题/build/update/est）+ `UI MEM` 的分组行——加第 14 页只需
   改这一处、`ui_nav.h` 的组表与 `knob_test` 的钉值表。
2. **触摸/注入单一动作路径**：`page_mixer.c` 的 `CLICKED → 逻辑点 − UI_TAB_BAR_H → 页内 tap()` 与 `UI CLICK` 钩子可照抄，
   新页的物理触摸不必再等终审才发现「只有 console 能操作」。
3. **场景生命周期**：`run_mixer` 的入口快照/`try/finally`/runner 级 `LIVEHASH`/`mixer_others_same` 扇出判别/有界轮询，
   是 `device.sh` 的模板（双状态场景尤其需要「状态未变」判别）。
4. **待同步的锚点清单**（页数 13→14）：`run_nav` 的页序/组数/Σest（121,856 + 3,072）/有序对、`knob_test` 页表钉值、
   `soak.py` 的 `PAGES`/`GROUP_PAGES`、`screenshot_matrix.py` 条目表（26 → 27）、AGENTS §5.3/§5.4.1 页名表、
   `console-and-injection.md` 的页名表与 `UI ERR page` 语义、`firmware-map.md`。

## 8. 集成状态与开发机状态

- 分支 `feat/phase5b2`（从 `dev` `d123144` 拉出），**未合 `dev` / `main`**——按编排要求，合并与合并后门禁由编排执行。
  受测固件 `7f8e854`；`git diff 7f8e854..HEAD` 只含证据与 docs（本轮证据包 + 本报告）。
- 设备收尾（`task-8-restore.txt`）：硬复位后 `STORE LIVEHASH 3617F675`（= 入口基线）、`STORE STATS autosave=1
  autosave_hash=3617F675 autosave_writes=0`、`ENG MEM internal_free=76867 internal_min=75676`、
  `FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca … proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0`
  （FM-1 全程接在 USB-A、未操作）、`ENG SNAP playing=0 bpm=137 sel=3`、四轨 `level=104 mute=0 armed=0 solo=0`、
  `STATE SNAP page=0 set_palette=3 set_dirty=0`、`UI MEM registered=13 built=1 sum_est=121856`。
- 证据包 `readme.md` 的文首仍写「Task 7（收口报告）与 30 分钟 soak 尚未执行」，那是 Task 8 时点的快照；为不破坏
  `SHA256SUMS` 未改动该文件，现状以本报告与 `readme.md` §8.1 为准。
- 一条如实记录：本阶段工作工程的 `LIVEHASH` 基线由 Task 6 的 `F31869BB` 变为 **`3617F675`**（自终审修复波的
  `6f29b62-dirty` 起一致）。证据包没有记录该变化的发生时刻与原因，本报告不作归因；可判定的是**不是场景漂移**——
  Task 8 十一条场景的 runner 级入口==出口均为 `3617F675`，矩阵逐条目 `D7141C2A` 也不变。
