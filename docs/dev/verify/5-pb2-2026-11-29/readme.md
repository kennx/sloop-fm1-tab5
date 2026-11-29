# 5B-2 Mixer 证据包（docs/dev/verify/5-pb2-2026-11-29）

> 阶段 5 / 5B-2「Mixer 页」证据包（任务链见 `docs/superpowers/plans/2026-11-29-5b2-mixer.md`，
> 规格 `docs/superpowers/specs/2026-11-29-phase5b2-mixer-design.md`）。分支 `feat/phase5b2`，不合 `main`。
> 设备 Tab5 `/dev/ttyACM0`（Task 0–4 与 Task 6），ESP-IDF 5.5.5，target `esp32p4`；门禁口径 AGENTS §5.5。
> 本目录现有 Task 0–4 的原始日志/读数/截屏与 **Task 6 的设备全矩阵证据**（文件名前缀 `task-N-`；Task 6 见 §6）。
> **Task 7（收口报告）与 30 分钟 soak（收口安排）尚未执行**，本包仍不是阶段收口证据。
> **固件复跑范围（终审修复波 `6eac0fb` 后）**：`mixer`（308/0）、`sound`（430/0）、`nav`（539/0）、`sys`（359/0）与矩阵
> `--pages mixer`（3/3）已在本固件复跑；**全矩阵 26 条目、`selftest-heap` 双跑、其余 7 条场景与 30 分钟 soak
> 尚未在本固件复跑**（上一次绿在 `2fff055`）——收口前必须重跑，结果见 §8。
> **人眼目检门禁仍未关闭**：Task 0–6 与终审修复波的全部截屏只做了脚本像素抽检，没有人眼看图
> （Mixer 对照 `third_party/sloop-fm1-go/screenshots/9.png` 的布局/可读性/观感）；该门禁保持
> **OPEN**，不得以机器侧绿色代替。

## Task 5：文档同步（仅 docs + deferred issues，无固件/脚本改动）

- 目的：把 Task 1–4 已落地的 Mixer 事实写进项目文档，并登记 Task 4 复跑暴露的 `sound` 池判据问题（DI-71）。
- 改动面：`AGENTS.md`（§5.1 场景表、§5.3/§5.4/§5.4.1 的 `tracks` 页名（退役））、`docs/deferred-issues.md`（新增 DI-71；
  DI-66 的 `run_tracks` 引用按退役更新）、`docs/dev/reference/{firmware-map,scripts,verification-gates,console-and-injection}.md`、
  `docs/design/{008-param-pages,012-feature-parity-checklist,002-port-roadmap}.md`、计划与规格里的「场景 12 / 矩阵 27 条」笔误
  （改为 11 / 26）。
- 命令与结果：
  - `wc -c AGENTS.md` ⇒ **31,479**（硬上限 32,768）。
  - `grep -rn 'tracks' docs/ AGENTS.md | grep -v -E '历史|退役|tracks.sh|run_tracks|APP_PAGE_TRACKS|TRACKS select'`
    ⇒ **无输出**（无活页引用；剩余命中都在上述白名单内）。
  - `git status` 只含 `docs/` 文件（无 `firmware/`、`scripts/` 改动）。
- 结论：文档与 Task 1–4 的代码/脚本事实一致；本任务不产生设备读数，因此不在 `verification-log.md` 登记新的设备门禁，
  只登记这一行文档复核（见同日「5B-2 Task 5」行）。

## Task 4 遗留（DI-71，进 Task 6 口径）

- `sound` ⑪ 的 SOUND↔STEP 池往返在 **nav/sys 之后**连跑两次均读到 **−140B**（单次最大下降 68/96B ≤128B），
  硬复位后**先跑 `sound`** 读到 **−20B**、425/0 通过（`task-4-fix-sound.txt`、`task-4-fix-sound-run{1,2}-flake.txt`）。
- Task 6 / 收口必须按「**硬复位 + 30s，先跑 `sound`**」的顺序取数并记录；阈值 128B 不放宽（DI-71）。

## 读数速查（Task 1–4）

| 项 | 读数 | 证据 |
|---|---|---|
| `UI MEM`（page 1） | `title=MIXER est=10240 delta=6364–6840 build_ms=9–13`；`GROUP MIXER sum_est=10240 build_ms=14` | `task-1-readings.txt`、`task-1-device.log` |
| 13 页 Σest | `sum_est=121856`（原 118,784），`registered=13` | `task-2-device.log`、`task-3-device.log`、`task-4-mixer.log` |
| `SEQ→MIXER` 池 | 构建日志 `池剩余=13,104–13,432B`（≥4,096） | `task-1-readings.txt`、`task-4-mixer.log` |
| 页名/组 | `UI mixer` ⇒ `UI page=mixer (1)`；`UI tracks`（退役别名）⇒ `UI ERR page`；组签 `MIXER` | `task-1-readings.txt` |
| TAP/键盘/EDIT | 标题留页、推子选轨+电平、MUTE/SOLO 翻转、EDIT 未选中轨 ⇒ `MIXER edit` + `page=sound`、已选中轨 EDIT ⇒ `TAP miss`、ENTER ⇒ sound | `task-2-fix-readings.txt`（24/24） |
| `mixer.sh` | **267 PASS / 0 FAIL**，`LIVEHASH F31869BB→F31869BB` | `task-4-fix-mixer.txt` |
| 全矩阵 | **26 条目 / 134 锚点 / 0 FAIL**，逐条目 `LIVEHASH` 不变 | `task-4-matrix-full.txt` |
| 场景回归 | sound 425 / mixer 223（首轮）→ 267（fix）/ nav 534 / params 397 / store 932 / song 354 / sys 355 / sequence 568 / synth 815 / step_edit 331 / transport 318 | `task-4-scenarios.txt`、`task-4-fix-summary.txt` |
| 截屏 | `mixer` default / muted（轨 2 SOLO 强调色）/ editing 三张 | `task-2-mixer*.png`、`task-4-*-mixer-*.png` |

## Task 6：设备全矩阵（2026-11-29，HEAD `2fff055`）

> 口径 AGENTS §5.5；**顺序按 DI-71 复位锚定**：先构建三遍与 host/离线门禁，烧录后 **esptool 硬复位 + 30 s 再先跑
> `sound`**，其后十条场景同一次开机不中断，再全矩阵、再自检堆，末了硬复位取收尾自证。
> 设备 `/dev/ttyACM0`，FM-1 全程接在 USB-A（未操作）；**30 分钟 soak 不在本任务范围**（收口执行）。
> 固件 = HEAD `2fff055` 的构建；`git diff 7f70156..HEAD -- firmware/ third_party/` 只有 `sloop_ui.h` 一行注释，
> 故功能代码即 `7f70156`，二进制未因 `68bb976`/`2fff055`（scripts/docs）改变。

### 6.1 执行顺序（照流水）

| 步 | 动作 | 结果 |
|---|---|---|
| 1 | `scripts/build.sh --clean` | rc 0；**0 条编译警告**；首遍 configure 只有 §5.5 豁免的提示对（`build.cmake:631` + `project.cmake:765`「Missing kconfig option」） |
| 2 | `scripts/build.sh` | rc 0；22 行 no-op、**0 警告/0 CMake 提示** |
| 3 | `scripts/build.sh` | rc 0；22 行 no-op、**0 警告/0 CMake 提示** |
| 4 | 八套 host + 四项离线自测 | 12 项全 rc 0（见 6.2） |
| 5 | `scripts/flash.sh /dev/ttyACM0` | **3× `Hash of data verified`** |
| 6 | esptool 硬复位 → 抓启动日志 | `App version: 2fff055`、`ELF file SHA256: 26db66eee…`、`UI 就绪: 13 页注册/1 已建`、内部堆 83,527B；无 fatal/abort/backtrace |
| 7 | **硬复位 + 30 s → `bash scripts/inject/sound.sh /dev/ttyACM0`**（首跑） | **425 PASS / 0 FAIL**、`LIVEHASH F31869BB→F31869BB`、⑪ `Δ=−20B` |
| 8 | `mixer` → `nav` → `params` → `store` → `song` → `sys` → `sequence` → `synth` → `step_edit` → `transport` | 9/10 首跑 0 FAIL；`mixer` ⑧ 一次瞬态红（§6.4） |
| 9 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | **26 条目 / 135 锚点 / 0 FAIL / 0 复位重试** |
| 10 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | **182/182 ×2**、`Δ=260/44B`、收尾 76,147B、`internal_min` 最低 75,296B |
| 11 | 硬复位 → `STORE LIVEHASH` / `ENG MEM` / `FM1 STATUS` | `F31869BB`、`internal_min=75,500`、`link=ready`（§6.7） |

### 6.2 门禁 → 命令 → 证据 → 结果

| 门禁 | 命令 | 证据 | 结果 |
|---|---|---|---|
| 固件构建 | `scripts/build.sh --clean` + `scripts/build.sh` ×2 | `task-6-build.txt`、`task-6-build{1,2,3}.log` | ✅ rc 0/0/0；编译警告 **0/0/0**；首遍仅豁免的 CMake/kconfig 提示对 |
| host 八套 | `scripts/{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.sh` | `task-6-host-test.log` … `task-6-usb-fm1-test.log`、`task-6-host.txt` | ✅ 全 rc 0；`ALL HOST TESTS PASSED (subset)`（182 golden 0 changed/0 gone）、state 46/46、knob 16/16、sound 4/4、seq/persist PASS、synth PASS、editor-proto 6/6、usb-fm1 5/5 |
| 离线自测 | `soak-selftest.py`、`screenshot.py --selftest`、`screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py` | `task-6-{soak,screenshot,matrix,snapshot}-selftest.log` | ✅ 全 rc 0（matrix selftest：`MATRIX 26 条目 / 13 页`） |
| 烧录 | `scripts/flash.sh /dev/ttyACM0` | `task-6-flash.log` | ✅ 3× `Hash of data verified` |
| 启动 | esptool 硬复位 + 抓 6.4KB 串口 | `task-6-boot.log`、`task-6-boot-post.log` | ✅ `App version: 2fff055`；fatal/abort/backtrace/Guru/panic 计数 0（首启动与收尾各一次） |
| 注入场景 ×11 | `bash scripts/inject/<name>.sh /dev/ttyACM0`（顺序见 6.1 步 7–8） | `task-6-<name>-{stdout,transcript}.log`、`task-6-sweep-summary.txt` | ⚠️ 10/11 首跑 0 FAIL；`mixer` ⑧ −156B 一次（`task-6-mixer-{stdout,transcript}-fail.log`），同顺序复跑 267/0（`task-6-mixer-{stdout,transcript}.log`）——见 §6.4 |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `task-6-matrix-full-stdout.txt`、`task-6-matrix-full/`（26 PNG + 10 张联系表 + `matrix.csv`/`matrix.log`） | ✅ 26 条目 / **135** 锚点 / 394 PASS / 0 FAIL / 0 重试；逐条目 `LIVEHASH D7141C2A` 不变、收口 `F31869BB` |
| 自检堆 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | `task-6-selftest-heap.txt`、`task-6-selftest-heap-transcript.log` | ✅ rc 0；两次 `182/182 identical=182 health_fail=0 checks=7 deterministic=1`；Δ 260/44B ≤1,024；收尾 76,147B ≥61,440 |
| 收尾自证 | 硬复位 → `STORE LIVEHASH`/`ENG MEM`/`FM1 STATUS`/`ENG SNAP`/`STATE SNAP` | `task-6-restore.txt` | ✅ `F31869BB`（= 入口基线）、`internal_min=75,500`、`FM1 link=ready`、`playing=0`、四轨 `level=104 mute=0 solo=0` |

### 6.3 逐场景（同一次开机，`sound` 首跑；runner 级入口/出口 `LIVEHASH`）

| 场景 | PASS | FAIL | runner 级 LIVEHASH | 备注 |
|---|---|---|---|---|
| `sound`（首跑，复位后第 1 条） | 425 | 0 | `F31869BB → F31869BB` | ⑪ `42076 → 42056（Δ=−20B）`，单次最大下降 36B |
| `mixer`（第 2 条） | 265 | **1** | `F31869BB → F31869BB` | ⑧ `42628 → 42472（Δ=−156B）`——§6.4；复跑 267/0、`Δ=+28B` |
| `nav` | 534 | 0 | `F31869BB → F31869BB` | 13 页轮转 / 9 组 / 有序对 |
| `params` | 397 | 0 | `F31869BB → F31869BB` | SOUND/SAMPLE 页眉、bank 行、别名 |
| `store` | 932 | 0 | `F31869BB → F31869BB` | DI-68 无漂移（本轮不需要 WARN） |
| `song` | 354 | 0 | `F31869BB → F31869BB` | sections/chain/SONG REC |
| `sys` | 355 | 0 | `F31869BB → F31869BB` | SELFTEST chip 内跑 182/182 |
| `sequence` | 568 | 0 | `F31869BB → F31869BB` | 深度步/锁/录音/arranger |
| `synth` | 815 | 0 | `F31869BB → F31869BB` | SAMPLE/DSYN/FM6P |
| `step_edit` | 331 | 0 | `F31869BB → F31869BB` | 网格编辑 |
| `transport` | 318 | 0 | `F31869BB → F31869BB` | 工具区 / 键盘 |

### 6.4 `mixer` ⑧ 的瞬态红（留档，未隐藏、未放宽阈值）

- 首轮（sweep 第 2 条，紧跟 `sound`，`EXIT=1`）：`⑧ 10 次 STEP↔MIXER 往返后 pool_free 变化 42628 → 42472（Δ=-156B，允许 |Δ| ≤ 128B）`。
  逐轮读数 `42628 → 42624 → 42648 → 42596 → 42604 → 42508 → 42504 → 42508 → 42472 → 42504 → 42472`；
  **单次最大下降 96B（≤128B）**，同轮另一条断言 `单次往返的最大池下降 96B ≤ 128B` 为 PASS。
  证据：`task-6-mixer-stdout-fail.log`、`task-6-mixer-transcript-fail.log`。
- 复测（**同一顺序**：硬复位 + 30 s → `sound` → `mixer`）：**267 PASS / 0 FAIL**、`⑧ 42708 → 42736（Δ=+28B，最大单次下降 56B）`、
  `LIVEHASH F31869BB→F31869BB`、`EXIT=0`。同一轮的 `sound` 复跑 425/0，⑪ 仍是 `42076 → 42056（−20B）`——与首跑**逐位相同**，
  说明「复位 + 30 s 后先跑 `sound`」本身是确定性的。
- 判读：与 DI-71 同类（池读数对历史/碎片形态敏感，单次下降都在 128B 内、首末差把零星回落累加），**不是**断言放宽的场合；
  首轮红是真实门禁判定，按「记录而非重跑隐藏」处置。阈值/断言未改，差异登记 DI-72，是否改测量口径由收口裁决。

### 6.5 截屏矩阵

- `26/26 张 PNG`、`锚点 135 个`、`394 PASS / 0 FAIL`、`截屏复位重试 0 次`；每条目后 `LIVEHASH D7141C2A == 归一起点`，
  收口 `F31869BB`、autosave 回 `on`、联系表 10 张（`task-6-matrix-full/`）。
- MIXER 三态锚点全中（共 17 条）：`default` 6 条、`muted` 6 条（含轨 2 SOLO `accent` 3,602 px）、`editing` 5 条。
- **锚点计数偏差（文档侧）**：计划与现行门禁行写 134，Task 6 实测 **135**——`68bb976` 的 `mixer muted` 修复新增
  `ClassCount(box(2,1),"accent",PRESENT,500)` 一条锚点（Task 4 的 134 是修复前读数，`task-4-matrix-full.txt`）。
  本任务把 `verification-gates.md` 与 `008-param-pages.md` 的**现行**计数改为 135（历史读数与日志行保留原值）。

### 6.6 自检堆

- `rc 0`（327s）：run1 `before=76451 after=76191 delta=260`、run2 `before=76191 after=76147 delta=44`（门限 ≤1,024B），
  两次均 `cases=182 identical=182 mismatch=0 health_fail=0 checks=7 check_fail=0 deterministic=1 expected=182 result=PASS`；
  收尾 `internal_free=76,147B`（≥61,440），观测到的 `internal_min` 最低 **75,296B**（≥61,440）。

### 6.7 收尾状态（硬复位后；`task-6-restore.txt`）

- `STORE LIVEHASH F31869BB` —— 与 sweep / 矩阵入口基线逐位相同（场景与矩阵自身还原成立）。
- `ENG MEM internal_free=76491 internal_min=75500 psram_free=30062120 psram_min=30062120`。
- `FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=5 tx=5 drops=0 open_fail=0 midi_if=1 watch=3
  info=yes proto=12 version="FELUCCA SLOOP 2.8.5" need_upgrade=0`（FM-1 全程接在 USB-A，未操作）。
- `ENG SNAP playing=0 bpm=137 sel=1 pos=0,0,0,0`、四轨 `level=104 mute=0 armed=0 solo=0`；`STATE SNAP page=0
  set_dirty=0 set_palette=4`（入口调色板 MONO 已还原）。
- 收尾再启动日志 `task-6-boot-post.log`：`App version: 2fff055`、内部堆 83,527B、无 fatal/abort/backtrace。

### 6.8 与计划口径的偏差

| 项 | 计划 | 实测 | 处置 |
|---|---|---|---|
| 矩阵锚点 | 134 | **135** | 文档现行行改 135 + §6.5 记原因（历史行保留） |
| `mixer` ⑧ | 0 FAIL | 首轮 1 FAIL（−156B）、同顺序复跑 0 FAIL（+28B） | `-fail` 留档 + DI-72 + §6.4；阈值 128B 未放宽 |
| 30 分钟 soak | Task 6 项 | 未跑（本任务明文排除） | 交收口执行 |

## 7. 终审修复波（2026-11-29，Task 7 前的 whole-branch review）

> 触发：`feat/phase5b2` 的最终整支复审（HEAD `efcc5ad`）。修复固件 = `6eac0fb`
> （`fix(components/sloop_ui): 鼓轨推子改用全局鼓音量并接通物理触摸`）、脚本 = `6f29b62`
> （`fix(scripts): Mixer 场景按全局鼓音量取真值并断言触摸回调链`）；本文件所在 docs 提交在其后。
> 受测固件由 `6f29b62` 的工作树构建（`App version: 6f29b62-dirty`——dirty 仅指未提交的 docs；
> `git diff 6eac0fb -- firmware/` 为空）。设备 `/dev/ttyACM0`，FM-1 接在 USB-A（未操作）。

### 7.1 修复内容

| 编号 | 问题 | 修复 |
|---|---|---|
| **C1** | Mixer 的鼓轨推子写 `P_LEVEL`，引擎不读（上游 `drums.c` 的鼓总线增益读全局 `song.g[G_DRLVL]`；`fx.c` 只对 k<NPART 应用 `P_LEVEL`）；`trk[].level` 投影同错 | 固件：鼓轨电平改 `CMD_SET_GLOBAL{L_G_DRLVL}`、显示/回读 `st->g[L_G_DRLVL]`、`UI MIXER LEVEL 3` 与键盘 ↑↓ 同源；轨 0–2 不变。脚本：`mixer_truth`/`mixer_write_level` 轨 3 走 `PARAM GLOBAL 25`，② 每个高度独立回读全局并断言推子不改 `ENG SNAP trk 3 level` |
| **C2** | Mixer 页只挂 `DRAW_MAIN`，物理触摸无回调（TAP 绕过 LVGL，看不见） | 固件：标题/推子/三按钮 `lv_obj_set_clickable` + `CLICKED` 回调，取 indev 逻辑点减 `UI_TAB_BAR_H` 调 `page_mixer_tap`（绘制/TAP/触摸同一动作路径）；新增 `UI CLICK <x> <y>`（临时 pointer indev → LVGL 命中测试 → CLICKED，注入点按 90° 显示旋转反变换回原生坐标）。脚本：⑥c 用 `UI CLICK` 点标题/鼓轨推子/MUTE×2/按钮缝/EDIT |
| **I1** | `UI tracks` ⇒ `UI ERR page` 只在文档里 | ① 加断言（拒绝后回 MIXER） |
| **I2** | 「复位锚定顺序 ⇒ 通过」的表述被 DI-72 反例推翻 | `deferred-issues.md` DI-71/DI-72 增「口径修正」；`verification-gates.md` 的池判据行改为「顺序只降低假红概率、收口不得以单次绿色宣布为绿」 |
| 次要 | 推子映射按整条轨道、滑块中心两端各差 12px（≈5 级）；`inject.py:591` 注释 640 vs 328；`:2345` 文案；`scripts.md` 的「5 轮 SOUND↔MIXER」；spec `:70` 锚点 134、`:62` 场景 11→12、`:16` 构建器位置；roadmap 5B-2 状态；readme 人眼门禁；`console-and-injection.md` 的 `UI MIXER LEVEL [<track>]`；矩阵/⑨ 锚点的带中电平前提；`console.c` 头注释页表 | 见各文件 diff：`level_from_y` 改滑块中心行程；⑨ 与矩阵 `mixer default/muted` 先把轨 0 电平归一 64（收口/条目后还原）；文档数字与措辞同步（矩阵锚点 135） |
| DI-73 | SOUND 的 Voice 卡首槽 `TD(L_P_LEVEL)` 在鼓轨上同样是死参数 | **未修**（修法跨 `sound_slot_t` 成员表、host 测试、`inject.py` 镜像与 `sound.sh` 槽数判据），登记 `docs/deferred-issues.md` DI-73，明确「不得声称已可用」 |

### 7.2 门禁 → 命令 → 证据 → 结果

| 门禁 | 命令 | 证据 | 结果 |
|---|---|---|---|
| 构建 ×2 | `scripts/build.sh --clean` + `scripts/build.sh` | `task-7-fix-build-clean.log`、`task-7-fix-build-second.log` | ✅ rc 0/0；编译警告 **0/0**；首遍仅 §5.5 豁免的 kconfig 提示对 |
| host 六套 | `{host,state,knob,sound,seq,synth}-test.sh` | `task-7-fix-host.log` | ✅ 全 rc 0（`ALL HOST TESTS PASSED (subset)`、state 46/46、knob 16/16、sound 4/4、seq PASS、synth PASS） |
| 离线自测 | `screenshot_matrix.py --selftest`、`inject/snapshot-selftest.py` | `task-7-fix-matrix-selftest.log`、`task-7-fix-snapshot-selftest.log` | ✅ rc 0/0（矩阵 `MATRIX 26 条目 / 13 页`） |
| 烧录 / 启动 | `scripts/flash.sh /dev/ttyACM0`；硬复位抓 8.7KB | `task-7-fix-flash.log`、`task-7-fix-boot.log` | ✅ **3× `Hash of data verified`**；`App version: 6f29b62-dirty`、`UI 就绪: 13 页注册/1 已建`、内部堆 83,619B；fatal/abort/backtrace/Guru/panic 计数 **0** |
| `mixer.sh` | `bash scripts/inject/mixer.sh /dev/ttyACM0` | `task-7-fix-mixer.txt`、`task-7-fix-mixer-transcript.log`、`task-7-fix-mixer-{default,muted,editing}.png` | ✅ **308 PASS / 0 FAIL**、`LIVEHASH 3617F675→3617F675` |
| `sound.sh`（DI-71 顺序：硬复位后先跑） | `bash scripts/inject/sound.sh /dev/ttyACM0` | `task-7-fix-sound.txt`、`task-7-fix-sound-transcript.log` | ✅ **430 PASS / 0 FAIL**；⑪ `41900 → 41852（Δ=−48B）`、单次最大下降 52B |
| `nav.sh` | `bash scripts/inject/nav.sh /dev/ttyACM0` | `task-7-fix-nav.txt`、`task-7-fix-nav-transcript.log` | ✅ **539 PASS / 0 FAIL** |
| `sys.sh` | `bash scripts/inject/sys.sh /dev/ttyACM0` | `task-7-fix-sys.txt`、`task-7-fix-sys-transcript.log` | ✅ **359 PASS / 0 FAIL**（含 ⑤ `device-selftest` 182/182 与 ⑧ SELFTEST chip 全路径） |
| 矩阵 MIXER | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages mixer` | `task-7-fix-matrix-mixer.txt`、`task-7-fix-matrix-mixer/` | ✅ **3/3 条目、17 锚点、0 重试**、`LIVEHASH 3617F675` 不变 |

### 7.3 设备上能证明什么、不能证明什么

- **鼓轨电平是全局**：②/⑥c 的每个鼓轨推子动作后都独立读 `PARAM GLOBAL 25`（与 `UI MIXER LEVEL 3`
  相等），同时断言 `ENG SNAP trk k=3 level` 停在入口值 104——写的是 `song.g[G_DRLVL]`，不是
  `p[P_LEVEL]`。轨 0–2 仍以 `ENG SNAP trk level` 为真值（② 的逐轨交叉断言）。
- **点击路径存在**：`UI CLICK` 不是 TAP 的别名——它建临时 pointer indev 把按下+松手喂给 LVGL，
  由 LVGL 的命中测试决定目标、再派发 `CLICKED` 到控件回调。⑥c 点标题选中轨 2、点鼓轨推子
  `G_DRLVL→127`、点 MUTE 翻转并回翻、点按钮缝无动作、点 EDIT 异步切 SOUND，全部由 `STATE`/
  `ENG`/`PARAM GLOBAL` 断言；控件没接回调时这些断言会红。RED 确实发生过一次：首版 `UI CLICK` 没把逻辑坐标
  反变换回面板原生坐标（90° 旋转的显示由 LVGL 在 indev 里转回逻辑点），LVGL 收到的是页外坐标，
  ⑥c/② 的鼓轨与触摸断言全红；修正后同一场景 308/0。该次 RED 的原始 transcript 未入库
  （同会话内即修，`build.sh --clean` 之前的暂存区已被后续运行覆盖）。
- **仍不能证明**：真实手指按压的手感/多点/长按/惯性；人眼读图（布局/可读性/观感对
  `third_party/sloop-fm1-go/screenshots/9.png`）——**人眼目检门禁保持 OPEN**。
