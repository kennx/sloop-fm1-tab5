# 002 — sloop-fm1 → Tab5 移植路线图（分阶段计划）

> 状态：生效中（阶段 0 已完成）｜ 制定日期：2026-11-19
> 关联：AGENTS.md §1（产品目标）、§5（构建/烧录/验证门禁）、§7.4（分支与里程碑）；`docs/research/`（上游调研）；设计规格 `docs/superpowers/specs/2026-11-19-sloop-tab5-port-design.md` 与阶段 1 实施计划 `docs/superpowers/plans/2026-11-19-phase1-bringup.md`
> 性质：移植主计划。各阶段开工/完成时更新本文状态列；阶段内产生的新决策按 AGENTS §6 沉淀为 ADR 并在本文登记。

## 0. 总原则

1. **正确性优先于性能**（AGENTS §4）：引擎逐样本对齐上游之后才允许性能优化。
2. **host 先行、golden 锚定**：SLOOP 核心本就支持 PC/WASM 构建（上游 `host/preview.c`）。先把引擎在 PC 上跑起来并固化 golden 基线（渲染/音频哈希），再交叉编译上 Tab5；设备侧只需证明「搬运无损」。
3. **截屏驱动 UI 验证**（AGENTS §5.3/§5.4）：阶段 1 落地 `SCR` 后，一切 UI 改动以「截图 + 视觉检查」为完成条件；阶段 3 增加串口输入注入，使 UI 状态可脚本化复现、可前后对比；**门禁证据按 §8 晋升入库**，合并主张以登记证据为准。
4. **每阶段收尾即里程碑候选**：阶段完成 = §5.5 对应门禁全绿，即可作为 dev→main 合并点（§7.4 的示例即「bring-up 完成」「sloop_core 首版可听」）；阶段 5（联动可用）同样只是里程碑候选，dev→main 合并（含阶段 5）一律顺延，时机由用户决定。**阶段 4（用户 2026-11-24 的决定）**：dev→main 按用户 2026-11-24 的决定**不在本阶段执行**——顺延，时机由用户另行决定（阶段 4 的完成判据因此不含合并，见 §6）。
5. **开工先核对上游**：上游迭代快，每阶段开工先核对 sloop-fm1 / sloop-fm1-go / `EDITOR_PROTOCOL.md` 最新版本，更新 `docs/research/` 版本基线后再写代码。
6. **双模式共享状态抽象**（AGENTS §1）：阶段 3 起建立「状态快照 + 编辑命令」归一模型，阶段 5 的联动模式直接复用，避免两套 UI 逻辑。

## 1. 阶段总览

| # | 主题 | 一句话目标 | 核心验证手段 | 状态 |
|---|---|---|---|---|
| 0 | 工程骨架 | 仓库/文档/脚本/构建烧录链路就绪 | 构建 + 烧录 + 启动日志 | ✅ 完成（基线 7f7543d） |
| 1 | 平台 bring-up | Tab5 成为**可观测、可验证**的目标机：屏/触摸/键盘/音频/截屏/分区 | SCR 截屏视觉检查；按键触摸日志；听音 | 🔶 机器侧完成 + 听音✅；余 3 项人测（见下注） |
| 2 | sloop_core 引擎移植 | 上游引擎在 Tab5 上**正确**运行（golden 对齐） | `host-test.sh`；设备哈希/误差度量比对；可听触发 | 🔶 机器侧完成（设备/host 182/182 同源哈希 + PERF；人耳待办，见下注） |
| 3 | 独立模式 MVP | 可玩闭环：选 kit → 键盘演奏 → 步进编排 → 循环出声 | 截屏矩阵 + 注入式交互 + 端到端试玩 | 🔶 机器侧完成（2026-11-21，`feat/mvp-ui` → dev）；人测 4 项（见下注） |
| 4 | 独立模式功能对齐 | 完整 SLOOP 体验（全页面/全特性/预置存取） | 全页面截屏套件 + 稳定性 soak | 🔶 P4-0/P4-A 完成（2026-11-21，`feat/phase4`）；P4-B 完成（2026-11-22，`feat/phase4b`）；P4-C **机器侧完成**（2026-11-23，`feat/phase4c`；ADR-010）；P4-D **机器侧完成**（2026-11-23，`feat/phase4d`；ADR-011）；P4-E **机器侧完成**（2026-11-24，`feat/phase4e`；ADR-005 §5.2 / ADR-009 §6.4；收口复核缺口已在修复轮关闭）；P4-F **机器侧完成**（2026-11-26，`feat/phase4f`：Task 0–10 完成；最终设备矩阵在终审后的固件 `d317a72` 上通过——十场景 5,007/0、10c3 最终回归 **5,017/0**、截屏矩阵 481/0、最终 3h soak PASS；人测项待办、dev→main 不在本阶段；收口报告 `docs/dev/closeout-phase4.md`；ADR-005 §5.5 / ADR-008 §8.9–§8.12 / ADR-010 §11 / 012） |
| 5 | 联动模式 | 对齐 Sloop Go（界面重构 + 联动模式） | 真机协议冒烟 + 前后截屏 diff | ✅ **机器侧**（人测/操作员项见下注；5A ✅，2026-11-26；5B 🔶 **三页机器侧齐备**：5B-1/5B-2 ✅ 机器侧，2026-11-29，`feat/phase5b`/`feat/phase5b2`；5B-3 ✅ 机器侧，2026-12-03，`feat/phase5b3`（收口 soak PASS 但会改动工程哈希——DI-75；最终固件 `152f00c` 的已接条件复验 ✅ 2026-12-03 Task 9：十二条场景 5,559/0、全矩阵、182/182 ×2）；人眼目检 / 真机触摸 / FM-1 冒烟步骤 5–7 仍是 5B 整体的外部门禁；5C ✅ **机器侧**（2026-12-03：5C-1 / 5C-2 / 5C-3 各已合回 `dev`——`ed67794` / `a456497` / `879d192`；5C-4 收口报告 `docs/dev/closeout-phase5c.md`，最终固件 `879d192`：十三条场景 5,628/0、矩阵 27 PASS + 1 SKIP、182/182 ×2；**30 分钟 soak PASS（第二次）**；操作员核对 DI-76 / DI-78、联动截图人眼目检、真机触摸仍是外部门禁；音序 / SONG 不同步是 5D（5D-0 同步层地基 ✅ 2026-12-04，`feat/phase5d0`；5D-1a / 5D-1b ✅ 机器侧 2026-12-05/06，`feat/phase5d1a` / `feat/phase5d1b`；5D-2 ✅ 机器侧 2026-12-07，`feat/phase5d2`；5D-3 ✅ 机器侧 2026-12-07，`feat/phase5d3`，收口报告 `docs/dev/closeout-phase5d.md`；五片均未合 `dev`；5E ✅ **机器侧**（2026-12-10，`feat/phase5e`：5E-1…5E-6，15 页 / 9 组 / Σest 99,840、16 注入场景、矩阵 38 条目；详细行见 §7、收口报告 `docs/dev/closeout-phase5e.md`）；5F ✅ **机器侧**（2026-12-10，`feat/phase5f`，最终固件 `976337c`：单条 72px 壳 + ⋮ 页菜单 + 单页作用域 + SLOOP GO 深/浅主题 + JetBrains Mono 三档 + 15 页页眉归一；16/16 场景、矩阵 36 PASS + 2 SKIP、182/182 ×2、210/210 页对；收口报告 `docs/dev/closeout-phase5f.md`；人眼目检/2 条 no-link SKIP/操作员项与 30 min soak 仍未闭合，dev→main 不合）），联动下 Tab5 不出声由 5E 解决）） |

> 排序与门禁优先于日历估时（不设假精度的工期）：阶段 2 与阶段 4 体量最大（引擎对齐 / 功能对齐），阶段 1、3 次之，阶段 5 含 DI-1 驱动自研的不确定面。
>
> **阶段 1 状态**：🔶 机器侧完成 + 听音人测通过（2026-11-19，es8388 无声缺陷已修 4278509）；余 3 项人测：DI-4 键盘 70 键矩阵、触摸五点校准、测试图目检（清单 `docs/dev/verify/1-bringup-2026-11-19/human-checklist.md`）。阶段 2 运行于 `feat/sloop-core`（2026-11-20）。
>
> **阶段 2 状态**：🔶 机器侧完成（2026-11-20，`feat/sloop-core`）：设备与 host 同源 regress **182/182 哈希全等**（同源编译上游 `tests/regress.c`，golden 机械嵌入）；PERF 静默渲染均值 9.44%/最大 11.73%、xrun=0（口径见 `docs/dev/verify/2-engine-2026-11-20/`）；CC0 资产随树 283KB/8 集；人耳待办：合成轨/鼓/SAMPLE 预置听音（收尾清单）。
>
> **阶段 3 状态**：🔶 机器侧完成（2026-11-21，`feat/mvp-ui` → dev）：四屏 PLAY/TRACKS/STEP/TRANSPORT 截屏矩阵 + 像素抽检、`KEY`/`TAP`/`UI` 注入与三条场景脚本（`scripts/inject/`）、EditCmd 层等价性（ADR-005）与切页确定性（ADR-006）全绿；`host-test` / `state-test` / `screenshot.py --selftest` 全绿；30min soak（`scripts/soak.py`）内部堆非单调下降、xrun=0、无 WDT/panic（`docs/dev/verify/3-mvp-2026-11-21/`）。**人测待办**：① 真实键盘弹奏手感与 70 键矩阵（DI-4）；② 物理触摸（四角校准 + DI-10 幽灵按压复核）；③ 四屏目检（§5.4(2) 人眼复看可读性/观感）；④ 听感（合成/鼓/采样，DI-7 收尾）。
>
> **阶段 4 状态**：🔶 P4-0 + P4-A 完成（2026-11-21，`feat/phase4`，Task 11 收口）。P4-0：全量 `ENG SELFTEST` 182/182 在 **UI live** 下通过（诊断期 quiesce，157s，DI-11 删除）、懒建/每页预算框架落地（9 页全建池 free 2,816B）、步窗抽象与 `nav.sh` 四导航用例绿、SCR 重试硬化、DI-9/DI-5 闭环。P4-A：描述符驱动参数页框架证明——**3 个引擎页（ANALOG/FM6/SAMPLE）+ GLOBAL + 家族页 FX** 可编辑生效（TAP ±/键盘/触摸相对拖拽，`PARAM`/`STATE SNAP` 断言），五页截屏 + 像素抽检 + 九页池水位证据入库（`docs/dev/verify/4-p0-2026-11-21/task-10-*`、`task-11-*`）；`knob-test`/`state-test`/`host-test`/`desc-check`/五条注入脚本/soak 120s 全绿。**9 页曾是 LVGL 池的容量天花板**（原延迟条目，已随 P4-B 导航决策关闭）。人测项延续阶段 3 清单（键盘手感/物理触摸/目检/听感）+ 参数页旋钮物理手感（DI-16）。**P4-B 开工**（2026-11-21，`feat/phase4b`）：导航/容量决策落 ADR-005（分组页签 + 组作用域，5 组/11 页；不变量 `base + max(源组 Σest + 目标组首建页 est) + 4KB ≤ 63,120`，按有序对取最坏，见 ADR-005 §5），存储后端落 ADR-009（原始分区 `sloopstore` + mmap/XIP），原 9 页池容量天花板条目关闭。**P4-B Task 0–12 已落地**（2026-11-22）：存储全链路（工程/预置/FM6 银行/自动存档/torn-write/旧格式）+ 状态层存储命令 + 分组导航 + **全部 11 页注册**（FILE 组 PROJECTS/PRESETS 接 TAP/键盘，`TAB` 走最终 11 页顺序）；最坏过渡对变为 FILE 全建 → 首建 STEP（账面 61,928 ≤ 63,120，实测 free 7,308–7,840B）；跨组往返（PLAY↔TRACKS ×10）pool_free 变化 ≤84B（评审 R34 修复了样式重初始化的 268B/往返泄漏）。

> **P4-B 完成（2026-11-22，`feat/phase4b` Task 14 收口）**：存储全链路 + 状态层命令 + 分组导航 + 11 页的机器门禁全绿，证据包 `docs/dev/verify/4-pb-2026-11-21/`（`readme.md` 门禁→命令→结论、`SHA256SUMS`）+ verification-log 登记。关键结论：① **工程 A–D 往返 hash 一致**（RAM 槽 + flash 双层；重启后 `STORE PROJ HASH` 仍等于保存值，即开机 fetch 的证据）；② **torn-write 设备套件 `STORE TEST PASS 6/6`**（擦除失败 / payload 半写 / 头写失败三种掉电窗口下旧副本完整可读、写后破坏 payload 报 CRC 错而非坏数据、空提交、两次提交取 seq 大者；套件可重复跑）；③ **旧格式兼容 3 种**（FUN5/FUN4/FUN1 fixture 经 `STORE RAW` 上传，`PROJ FIELDS` 62 项逐字段与独立 Python 实现 + vendored `project.c` 交叉校验一致；截断对象回 `invalid` 且不动引擎）；④ **自动存档/上电恢复**（idle 2.5s + gap 20s + 停走带 + 无发声四门，硬复位后 hash/bpm/步表恢复且第一拍不重写）；⑤ **换预置/引擎真正换声音**（`ENG PRESET` 期望向量 vs `ENG TRACK` 应用 p[] 71/71，含独立上游表 oracle 防同源假绿；发声时换预置 voices 归 0）；⑥ **FILE 组预算**（PROJECTS delta ≤ 8,192 / PRESETS ≤ 12,800；FILE 全建 → 首建 STEP 的过渡余量实测 ≥4KB）；⑦ **组作用域**收口 DI-19（注入脚本之间无需重启）与 DI-25（跨组往返 pool_free Δ ≤84B）、两行页签 5 组/11 页；⑧ soak 新判据落地：`--save-window`（窗口内 SAVE/LOAD 的 xrun 增量 ≤16、窗口后 streaming=1、窗口外不增长）+ 跨组池往返检查（≤128B）。人测项延续（键盘/触摸/目检/听感/旋钮手感：DI-4/7/10/16/39）。

> **P4-C 完成（2026-11-23，`feat/phase4c` Task 13 收口；机器侧）**：音序与编排全链路落地——64 步/四 bank 分窗编辑、micro/fill、每轨 24 个参数锁、span/note/pattern 工具与有限 undo、实时录音（arm/overdub/count-in/free take）、16 lane 鼓输入、live sections A–D + dirty 延迟写、quick chain、SONG 播放/loop/REC 与工作 loop 恢复、PER3 歌曲顺序持久化（硬复位恢复、旧 PER1/2 迁移）。所有入口经公共 API + 状态层（`CMD_STEP_EDIT`/`CMD_PATTERN`/`CMD_LOCK_*`/`CMD_REC_*`/`CMD_FILL_CONTROL`/`CMD_DRUM_*`/`CMD_SECTION_*`/`CMD_CHAIN_*`/`CMD_SONG_*`），UI 为 STEP 深度步/鼓 lane、TRANSPORT 工具区、SONG 页与六组导航（12 页）。证据包 `docs/dev/verify/4-pc-2026-11-22/`（`readme.md` 门禁→命令→结论、`SHA256SUMS` 127 项）：构建 clean+增量 **0 警告**、烧录三段 `Hash of data verified`、设备 `ENG SELFTEST` **182/182**、八条注入场景同会话 **2,580 PASS / 0 FAIL**（288/196/11/140/149/903/331/562）、复位后 `soak.py --duration 1800 --interval 60 --save-window 900` **PASS**（内部堆 −20B、xrun 0、占空比 ≤12.54%、池往返 −52B）。人测项延续（键盘手感 DI-4、物理触摸 DI-10/16、目检、听感 DI-7/39）；DI-26（自检堆泄漏，~40KB/次）仍须在 P4-F 前处理；DI-32/33 为本阶段新增的真实遗留。**P4-D 入口**：USR 采样槽上传/编辑、DSYN 22 参数面、FM6 patch 深度编辑（ADR-010 §9 的诊断面已就位）。

> **P4-D 完成（2026-11-23，`feat/phase4d` Task 12 收口；机器侧）**：声音设计面落地——USR1–4 采样槽（flash 原始槽 + PSRAM 镜像、串口 `SMP` 上传、CRC/zone 校验、开机/上传收尾/自检收尾同步）、DSYN 4 kit × 16 lane × 22B 编辑面（24 虚拟字段、工厂 kit、试听、DSU 随 PER3 持久化）、FM6 155B 深度 patch（6×21+29 字段、ALG 同锁清宏、bank 27 槽持久化），新增 **SYNTH 组**（SAMPLE/DSYN/FM6P，14 页/7 组）。证据包 `docs/dev/verify/4-pd-2026-11-23/`（`readme.md` 门禁→命令→结论、`SHA256SUMS`）：构建 clean+增量 **0 警告**、烧录三段 `Hash of data verified`、设备 `ENG SELFTEST` **182/182**、九条注入场景同会话 **3,455 PASS / 0 FAIL**（transport 286 / step_edit 196 / tracks 11 / nav 156 / params 197 / store 903 / song 354 / sequence 562 / synth 790）、复位后 `soak.py --duration 1800 --interval 60 --save-window 900` **PASS**（详细数值见证据包 readme）。SYNTH 组 Σ est 20,480B（实测 `sum_delta` 17,696–17,936B），SYNTH→STEP 峰值 `pool_free 11,244B`，最终矩阵最低跨组余量 `song` ⑩ FILE→STEP **8,924B**（≥4,096B）。人测项延续（键盘 DI-4、触摸 DI-10/16、目检、听感 DI-7/39）；新增遗留 DI-34（WAV/SD 导入）、DI-38（DSYN-only 延迟写）、DI-36（FM6 live patch 掉电语义）、DI-37（名称文本输入）；DI-26（自检堆泄漏）仍须 P4-F 前处理。**P4-E 入口**：设置页（SCREEN/AUDIO/SYSTEM/LIGHTS，`OBJ_SETTINGS` 上游格式）。

> **P4-E 完成（2026-11-24，`feat/phase4e` Task 8 收口；机器侧）**：设置面落地——SYS 组 / SYSTEM 页（COLOR 内置 5 档 + side theme、ZOOM、BRIGHT、LIGHTS、VOLUME、OUTPUT、LOWCUT、FILTER RESO、SELFTEST chip；15 页/8 组，组签 122px）、settings 生效副本随 PER3 持久化（palette/lowcut/zoom/lights/reso/theme_on/REC 三项，owned-bits RMW、尾段 byte38 RMW）、NVS 平台三键延迟提交、键盘 RGB（lights_lvl + accent）、运行时 palette/theme 与 ZOOM 大读数、D7 golden 归零与自检收尾重载、`STORE SETTINGS` / `DISP` / `AUD VOL|OUT` / `KBD RGB` / `SYS NVS` 诊断面；输出路由按原理图降级 speaker-only（DI-39）。证据包 `docs/dev/verify/4-pe-2026-11-23/`（`readme.md` 门禁→命令→结论、`SHA256SUMS` 141 项）：构建 clean+增量 **0 警告**、烧录 ×3 各三段 `Hash of data verified`、设备 `ENG SELFTEST` **182/182**、十条注入场景同会话 **3,794 PASS / 0 FAIL**（transport 312 / step_edit 196 / tracks 11 / nav 157 / params 197 / store 903 / song 354 / sequence 562 / synth 790 / sys 312；sequence/synth/sys 复跑 1,664/0，合计 5,458/0）、复位后 `soak.py --duration 1800 --interval 60 --save-window 900` **PASS**（内部堆 Δ−16B、min 66,016B、xrun 0、duty_mean ≤12.41%、池往返 Δ+32B、save 窗口 xrun 增量 0）。SYSTEM est 10,240 / delta 5,464B，SEQ→SYS/SYS→STEP 池余量 15,396/23,140B，最低跨组 8,024B。**复核缺口已在修复轮关闭（2026-11-24，干净树 `86711a4` 重跑 store 902/0、sys 328/0、182/182、soak PASS）**：DI-40 根因 = 全量自检泄漏 ~40KB（DI-26）后音频任务 4KB 栈被 `xTaskCreate` 落到 P4 LP SRAM（DSP 慢 ~24×），修复为显式 `INTERNAL|DMA` 常驻 L2MEM 栈 + 静态 TCB（`c62823e`，ADR-007）；DI-42 属实并修复（默认 palette 归 4，`f67e58c`）；DI-41 由诊断 `SYS SELFTEST ARM` 补齐 chip 全路径证据（`7e386ca`）。人测项延续（键盘 DI-4、触摸 DI-10/16、目检、听感 DI-7/39、亮度/音量/RGB 可视可听）；DI-26 仍须 P4-F 前处理。
> **P4-F 机器侧完成（2026-11-26，`feat/phase4f`；Task 0–10 完成，人测项与 dev→main 除外）**：已落地——DI-26 定位并修复
> （Task 2：host 替身 `cpu1_host` 的懒初始化落在自检快照窗口内；`scripts/selftest-heap.py` 守「第二次全量前后
> 差 ≤1KB」，实测 −268/−36B；DI-43(1) worker 栈 16,384→5,632B）；功能对齐清单落成（`docs/design/
> 012-feature-parity-checklist.md`，64 行：✅42 / ◐5 / ○9 / 非目标 8，**无未处置行**，余项全部有 DI 或
> 非目标处置）；参数族覆盖（chip 框架 + MOD/SCALE/VOICE、SOUND 通用引擎页含 ENGINE/PRESET 页眉与鼓轨
> KIT 行、GLOBAL/FX chip 页、TOOLS 页、TRANSPORT REC 配置行、键盘参数锁/fill 条件）；导航重组为
> **18 页 / 9 组**（MIX 组，组签 104px）；全页面截屏矩阵 `scripts/screenshot_matrix.py`（33 条目 /
> 18 页，逐条目 `LIVEHASH` 幂等闸门）；`ENG POWER`（INA226 + 芯片温度）。**最终设备矩阵已在
> `1e8587b` 上通过（Task 10b，2026-11-25）**：host 全绿（第二、三遍构建 0 warning、MANIFEST 233/233）、
> 烧录 ×3、`ENG SELFTEST` 182/182、`selftest-heap.py` PASS（−260/−44B）、`desc-check` 10/10 + 2/2 + 7/7、
> 十条注入场景首轮 **4,954 PASS / 0 FAIL**（transport 288 / step_edit 314 / tracks 84 / nav 583 / params 713 /
> store 908 / song 354 / sequence 562 / synth 794 / sys 354），`sequence`/`synth`/`sys`/`nav` 复跑 2,293/0；
> 截屏矩阵 run 3 **475/0**（33 条目 / 158 锚点 / 33 条 LIVEHASH 不变；run 1/2 各 468/1 是 `step-playing`
> 锚点撞播放头的工具问题，裁决 R16，修正 `e488b75`）；有序对最紧 SEQ→PRESETS 6,436B、`lvgl_stack_free`
> 最小 5,052B、开机 `internal_free` ≈70.3KB。**终审修复波之后的最终固件是 `d317a72`，Task 10c 在它上面重跑了
> 全矩阵并全绿（2026-11-25）**：构建 0 warning、host 全绿、烧录 ×3、182/182、`selftest-heap.py` PASS（−268/−36B）、
> `desc-check` 全过、十场景首轮 **5,007 PASS / 0 FAIL**（params 768 / step_edit 312 / tracks 84 / nav 583 /
> transport 288 / store 908 / song 354 / sequence 562 / synth 794 / sys 354）、复跑 sequence 562 / synth 794 /
> nav 583 / sys 354、截屏矩阵 **481/0**（33 条目 / 166 锚点，播放头存在性锚点首次在设备上命中）、有序对最紧
> 6,620B、`lvgl_stack_free` 5,116B；终审修复波的欠账验证 a–f 通过；`step_edit` ②g 的发声前提自归一（裁决 R20，
> 只改脚本：轨 0 静音的入口上 321/0）、CYAN 入口红按裁决 R23 修（只改脚本：场景入口归一 MONO 并在收尾还原）。
> **最终 3h soak PASS**（2026-11-26，固件 `d317a72`：实测 10801s / 181 采样 / 断言失败 0；内部堆 69,747→69,731B、
> xrun 0、duty_mean ≤12.78%、池往返 Δ−12B、save 窗口 xrun 增量 0）。**10c3 最终回归（2026-11-26，HEAD `03798f1`，固件与 `d317a72`
> 逐字节同一）**：R23 的 CYAN 入口判别运行 `step_edit` 326/0 且入口 palette 被还原、CYAN 入口的 `store` 911/0、十场景同一会话
> **5,017 PASS / 0 FAIL**（transport 288 / step_edit 323 / tracks 84 / nav 583 / params 768 / store 907 / song 354 / sequence 562 / synth 794 / sys 354）、截屏矩阵 33 条目 / 166 锚点 / 481 PASS 行 / 0 FAIL、
> `device-selftest.py` 182/182。**仍未做的只有人测项**（收口报告 §5）与 dev→main（用户 2026-11-24 明示不在本阶段）；
> 收口报告 `docs/dev/closeout-phase4.md`。证据 `docs/dev/verify/4-pf-2026-11-24/`（§6 = 10b、§7 = 10c）。**硬件限制（裁决 R15）**：INA226 的测量点在电池侧（VBUS 引脚 = `SYS_BAT_PRE`），
> USB-C 供电时读 ≈0.9V/0mA，**USB 输入功率不可观测**；soak 的功耗/温度列仅记录，装上 NP-F550 后才有
> 意义（人测项）。**账目提示**：LVGL 池 base 重测 ≈14.0KB（原 11,624），最坏有序对 SEQ→PRESETS 的纸面
> 账略超 63,120，实测 72/72 对全部 ≥4,096B（最紧 6,408–6,424B）——ADR-005 §5.5、DI-56。任务栈：
> LVGL 10,240B / input 8,192B（R10/R13），输入路径余量未被机器验证（人测项）。

## 2. 阶段 0 — 工程骨架（✅ 已完成，2026-11-19）

仓库与协作文档（AGENTS.md、docs/ 全套）、`scripts/` 构建烧录截屏链路、`firmware/` ESP-IDF 骨架（BSP 1.3.3；P4 v1.3 样片与 ST7121 批次适配）、LICENSE、分支策略。真机烧录验证通过。

## 3. 阶段 1 — 平台 bring-up

**目标**：把 Tab5 变成一台「处处可观测」的目标机——屏幕点亮并确认 ST7121 批次探测、SCR 截屏闭环打通（§5.4 验证体系上线）、Tab5 Keyboard 真机验证、ES8388 出声、分区表为引擎与资产腾好空间。**本阶段不含任何 SLOOP 代码。**

| 任务 | 内容 | 验证 |
|---|---|---|
| P1-1 分区表 | `partitions.csv`：**OTA 姿态定为单 factory app（无 A/B 槽）**——开发期 USB 常在，回滚路径 = esptool 重烧；未来确需 OTA 时再重划分区（资产重烧成本已知，可接受）。示例布局：factory app 8MB + FATFS 资产 ~7.9MB + NVS（实现时定稿并回写本文）；FATFS 取大值，使 P2-5 无论资产主力在 flash 还是 SD 均容纳（SD 为独立硬件，后加无损现有分区）。**P4-B 按 ADR-009 落定**：`sloopstore`（data/0x99）`0x810000/0x68000` 承载上游 flash map，FAT 让位到 `0x878000/0x788000`（不再承载 SLOOP 数据） | 烧录后分区日志正常；app 摆脱 1MB 默认上限 |
| P1-2 显示点亮 | `bsp_display_start()`（MIPI-DSI + esp_lvgl_port）；确认日志 `Discovered board version 3 (LCD ST7121…)`（批次探测，见 device-notes §1）；画测试图（彩条 + 几何图形 + 文本标签） | SCR 截屏视觉检查：彩条颜色顺序正确、无花屏撕裂、文本可读 |
| P1-3 SCR 命令 | console 注册 `SCR`（§5.3 协议）：从显示控制器取完整稳定帧，rgb565 小端输出；LVGL 双缓冲下取非活动帧避免撕裂；扩展 `scripts/screenshot.py` 支持像素抽检（如 `--check <x>,<y>,<r>,<g>,<b>`），已知色块可机检 | `screenshot.py` 出图且像素抽检通过（程序化 + 视觉检查；scripts 门禁 selftest 仍须过） |
| P1-4 触摸 | BSP 触摸 indev；触摸处画十字准星 + 坐标日志 | 点四角/中心 → 截屏中准星位置与手指一致（坐标映射无旋转/镜像错误） |
| P1-5 Tab5 Keyboard | 独立 I2C 总线 G0/G1 探测 0x6D；INT=G50；按键解码（参考 M5Tab5-UserDemo 与协议 PDF）；启动自检；**全 70 键逐键 + 修饰键/多键同按典型组合**解码核对 | 全键矩阵逐键日志核对；探测成功后 device-notes §2 更新为 ✅ |
| P1-6 音频 | BSP 音频（esp_codec_dev，ES8388）：console `AUD TONE` 播 440Hz 正弦；I2S/codec 实际采样率确认为 **44.1kHz**（上游假设，见 research；48k 时钟配 44.1k 数据会整体音高偏高约 8%，440Hz 试音兼作人工校验） | 扬声器/耳机可听、无爆音；codec 配置回读 44.1kHz；听感音高正确 |
| P1-7 验证链路收口 | 本阶段所有验证走 `scripts/verify.sh`；截图先落暂存区 `firmware/build/verify/`，**门禁证据按 §8 晋升入库并登记** | verify.sh 一键全绿 + verification-log 登记 |

**完成判据（阶段门禁）**：
1. §5.5「固件代码」全部行绿（第二次构建零新增警告、烧录 Hash verified、启动无 fatal/abort/backtrace）；
2. 测试图截屏通过 §5.4 视觉检查——**项目第一次真实 UI 截图验证**；
3. 键盘自检通过（0x6D 应答 + 70 键全矩阵逐键 + 典型组合解码正确）；
4. 触摸四角校准截图通过；
5. `AUD TONE` 听音通过（人工确认，音高正确）；
6. 验证证据按 §8 晋升入库并在 verification-log 登记（第一次完整闭环）；
7. 里程碑候选：bring-up 完成（可合 main，§7.4）。

**风险与对策**：
- ST7121 批次差异 → BSP 1.3.3 运行时自动分流已核验（device-notes §1），日志确认即闭环；
- 键盘 I2C 协议细节（寄存器/中断语义）未知面 → 以 M5Tab5-UserDemo 出厂固件源码为权威参考；
- 屏幕复位时序坑（tab5-hardware §6.1）→ 全程走 BSP 初始化，不自写面板序列。

## 4. 阶段 2 — sloop_core 引擎移植（正确性优先）

**目标**：上游 SLOOP 引擎（DSP + 音序器 + 状态）作为 `sloop_core` 组件在 Tab5 上运行，且与 PC host 构建逐样本/逐帧一致。**本阶段不做 UI**——设备侧用 console 命令驱动与验证。

| 任务 | 内容 | 验证 |
|---|---|---|
| P2-1 上游引入 | 开工先核对上游最新版本（§0.5）并更新 research 基线；以固定 commit 引入上游代码（机制小 ADR：submodule vs vendoring+补丁，遵 §8「补丁/适配层隔离」）；GPL 声明与子模块许可（Dexed msfa / DaisySP / Mutable 等）完整保留 | 引入物清单 + 许可核查记录入 docs |
| P2-2 host 基线 | PC 构建 host/preview；复用/补齐 golden 回归（渲染哈希、音频块哈希）；落 `scripts/host-test.sh`（§5.5 该门禁自此生效）；golden 基线值入库。**数值编译约定（ADR）**：host/device 双侧 `-ffp-contract=off`、禁 `-ffast-math`，工具链版本与编译 flags 随 golden 基线一并入库（保证基线换机可复现） | host-test.sh 退出码 0 |
| P2-3 组件拆分 | `sloop_core`（引擎，尽量不改上游文件）+ `sloop_hal_tab5`（hal 落地：I2S/ES8388 音频、FATFS 存储、定时器、日志）。决策点（ADR）：本地是否复用上游 editor 命令语义作为统一编辑入口（为双模式归一铺路） | 组件交叉编译零新增警告；I2S 实测输出采样率 44.1kHz、音频块大小与上游一致；依赖边界入 ADR |
| P2-4 设备侧自检命令 | console：`ENG SELFTEST`（跑 golden 子集，回传**每用例哈希 + 对内嵌参考向量的 max\|err\|/SNR**，使「容差内通过」可计算可记录）、`ENG TRIG <kit> <note>`（出声）、`ENG PERF`（每音频块 CPU 周期） | 设备哈希 == host 哈希；不等时按误差度量走容差通道（见下「浮点等价」） |
| P2-5 样本资产 | 工厂 kit 样本来源与格式核实（⚠️ 上游 release 资产 / loader 打包 / FM-1 flash 镜像，开工时定）；**资产再分发许可核查**——结论入 docs，不可再分发则资产不入库，改为 fetch-from-upstream 脚本 + 本地烧录流程；烧入 FATFS 分区或 SD 卡（flash-vs-SD 微型 ADR）；loader 移植、kit 枚举 | `ENG TRIG` 采样 kit 出声正确；许可结论与资产入库方式入档 |
| P2-6 性能基线 | 记录每块 CPU 周期/内存水位，对照 FM-1（pi32v2 ~120MHz）→ P4（360MHz 双核）预算 | 数据记 docs/dev 并登记 verification-log；确认余量充足 |

**完成判据**：
1. `scripts/host-test.sh` 全绿（PC 基线固化，工具链/flags 随基线入库）；
2. `ENG SELFTEST` 设备哈希与 host 一致；不一致时在文档化容差内（max\|err\|/SNR 度量）通过并记录成因与差异源；
3. `ENG TRIG` 至少一个合成 kit + 一个采样 kit 听音正确；
4. 性能基线数据入档；构建零新增警告；
5. 里程碑候选：「sloop_core 首版可听」（可合 main，§7.4）。

**浮点等价风险**：除 libm 超越函数的 ULP 差异外，**FP contraction 是更早的分叉源**——GCC 默认 `-ffp-contract=fast`，RV32F 会把 `a*b+c` 收缩为 `fmadd` 指令，而 x86-64 基线（SSE2，未开 `-mfma`）不会，普通 DSP 乘加行即分叉。对策（P2-2 ADR）：双侧 `-ffp-contract=off` + 禁 `-ffast-math`，工具链与 flags 随基线入库；残余差异（libm 等）用 `ENG SELFTEST` 的误差度量判定——**哈希不等 ≠ 失败，走可计算的容差通道并留痕**。

## 5. 阶段 3 — 独立模式 MVP（可玩闭环）

**目标**：最小但完整的一圈：触摸/键盘输入 → 状态模型 → 引擎 → 音频出声，UI 呈现 MVP 四屏。

| 任务 | 内容 | 验证 |
|---|---|---|
| P3-1 输入抽象与映射 | InputManager：触摸控件 / Tab5 Keyboard /（未来）遥控事件 → SLOOP 层式操作模型动作；70 键 → 演奏区 + 功能层映射表（等价 FM-1 的 27 键 + 6 编码器操作），映射 ADR + 映射表文档 | 映射表评审 + 按键注入测试 |
| P3-2 UI 架构 ADR | UI 用 LVGL（BSP esp_lvgl_port）；决策：1280×720 原生重排版（推荐，参考 Sloop Go 屏设）vs 240×240 放大兼容；页面路由对应 SLOOP 层级；视觉规范（四轨主题色 蓝/绿/黄/橙 等） | ADR 落档 |
| P3-3 MVP 四屏 | PLAY（kit 信息 + 演奏触发指示）、TRACKS（四轨选择着色）、STEP（步进网格编辑）、TRANSPORT（播放/停/BPM） | 每屏截屏过 §5.4 |
| P3-4 状态模型 | AppState 快照 + 编辑命令归一抽象（本地引擎执行；阶段 5 同一抽象直发 FM-1） | 状态层单测（host 可跑）+ 设备行为 |
| P3-5 串口输入注入 | console `KEY <code>` / `TAP <x> <y>` 与 `SCR` 组合，UI 状态可脚本复现；同步更新 AGENTS §5.3/§5.4 与 screenshot.py（含 §5.4 预留的 `SCR <page>` 参数化一并评估） | 注入脚本驱动的截屏序列。`SCR <page>` 已评估**未采纳**：`UI <page>` 同步切页（回显即落地页）+ 无参 `SCR` 已覆盖全部验证场景，新增参数只会让截屏协议多一条路径（Task 7/8 实证） |

**完成判据**：
1. 端到端人工试玩：选 kit → Tab5 Keyboard 演奏出声 → 步进写入 → 循环播放（听感正确、无爆音卡顿）；
2. MVP 四屏截屏全部过 §5.4 视觉检查（布局/着色/可读性）；
3. 注入式测试：至少 3 条脚本化交互流（如「选轨→改步→截屏」）稳定复现；
4. host-test.sh 仍全绿；短时 soak（≥30min）：最小剩余堆水位稳定（不随时间单调下降）、日志无 task watchdog/backtrace/重启。

## 6. 阶段 4 — 独立模式功能对齐

**目标**：独立模式达到与 FM-1 上 SLOOP 等价的完整体验。

任务（先从上游手册/界面整理**功能对齐清单**，逐项编 **P4-x** 任务号，再逐项打勾）：
- 全部页面：kit/参数编辑器（旋钮页）、pattern/编曲、采样槽管理（USR/SYN）、设置页等；
- **入口条件（阶段 3 终审登记）**：动第一个参数页之前先完成 ADR-005「阶段 4 容量决策」
  （LVGL 池 68% 已用：懒建拆页/扩容/共享池化三选一 + 每页预算表）；扩 STEP 网格之前先在
  状态层/快照引入 `{bank, window_start, window_len}` 视窗抽象（页面、hit-test、注入脚本同源，
  列 ≥ LEN 的格沿用阶段 3 的 dim 判定）；
- 引擎特性补齐：TIE/SLIDE/SLICER、FM6/DSYN 参数面、用户预置存取（原始分区 + mmap，ADR-009）；
- 视觉：全页面截屏套件（页面 × 关键状态矩阵），证据按 §8 晋升入库；
- 稳定性：长时 soak（数小时，量化口径同阶段 3）+ 堆/PSRAM 水位记录；顺带记录 INA226 电流与芯片温度（板载即有，tab5-hardware §3.6）；供电姿态：标准版无 NP-F550 电池，长 soak 须外接电源；（**P4-F 实测修正，2026-11-25**：INA226 的 VBUS 引脚接电池侧节点 `SYS_BAT_PRE`，USB-C 供电且未装电池时读 ≈0.9V / 0mA——它量不到 USB 输入功耗，`vbus_mv`/`cur_ma` 两列只有装电池后才有信息；soak 的功耗/温度列因此**仅记录、不设门禁**。芯片温度读数有效。见 ADR-007 的「诊断/HAL 附注」与 device-notes §10；）
- 仅在此之后做性能优化（§0.1）。

**完成判据**：功能对齐清单全绿；全页面截屏套件通过且证据入库；soak 量化判据通过；~~强制里程碑：dev → main 合并~~ **dev → main 不属于本阶段的完成判据**（用户 2026-11-24 明示不合并 main：顺延、由用户另行决定；届时 §5.5 全门禁在合并提交上重跑）。

## 7. 阶段 5 — 联动模式（Companion）

**目标**：刷 SLOOP 的 FM-1 经 USB 接入后，达到 Sloop Go 级别的双机同步体验（AGENTS §1.2）。

阶段 5 同时把界面对齐 Sloop Go（设计规格 `docs/superpowers/specs/2026-11-26-phase5-sloop-go-alignment-design.md`，子阶段划分见其 §6）。原 P5-0…P5-5 任务表拆成 5A–5G 七个子阶段（5F 为 2026-11-26 增补、5G 为 2026-12-11 增补，均排在 5E 之后），连接先行：

| 子阶段 | 目标 | 对应原任务 | 状态 |
|---|---|---|---|
| **5A 连接打通** | FM-1 插入 USB-A → Tab5 识别设备 → INFO 版本协商 → WATCH/PING 保活，设备上的旋钮改动以 CHANGED 推送到 Tab5；全部状态经 console 命令可读、可脚本断言。不做 UI 页面 | P5-0、P5-1、P5-2 的编解码/INFO 子集 | ✅（2026-11-26，`715fdae`，证据 `docs/dev/verify/5-pa-2026-11-26/`；收口报告 `docs/dev/closeout-phase5a.md`） |
| **5B Sound + Mixer + Device 页** | Sound 单轨仪表盘 + Mixer + Device 页；外壳/主题/字体移出（→ 5F）。三张新页挂进现有页签条；旧 SOUND/MOD/SCALE/VOICE/GLOBAL/FX 与 TRACKS 页退役 | P5-4 的连接状态页；其余为新增的界面重构 | 🔶 机器侧三页齐备（5B-1/2/3 ✅ 机器侧；人眼目检 / 真机触摸 / FM-1 冒烟 5–7 为开放项；soak PASS（DI-75）、最终固件已接复验 ✅ 均已闭合；合回 `dev` 由编排执行）：**5B-1 ✅ 机器侧**（2026-11-29，固件 `4991421`，Sound 仪表盘 + 选择器 + 五页退役 + `sound.sh`，收口报告 `docs/dev/closeout-phase5b1.md`；人眼目检与 FM-1 冒烟腿仍为外部门禁）；**5B-2 ✅ 机器侧**（2026-11-29，固件 `7f8e854`，`feat/phase5b2`：Mixer 页取代 TRACKS（页 id 1/页名 `mixer`、组签 `MIXER`、`tracks` 别名删除）、鼓轨推子改全局 `G_DRLVL`、物理触摸接通 + `UI CLICK` 注入、`mixer.sh` 308 PASS / 0 FAIL、矩阵 26 条目/135 锚点、182/182 ×2、30 分钟 soak PASS，收口报告 `docs/dev/closeout-phase5b2.md`；人眼目检与真机手指触摸仍为外部门禁）；**5B-3 🔶 机器侧进行中**（2026-12-02，固件 `eb0303e`，`feat/phase5b3`，Task 0–4 完成：Device 页（`APP_PAGE_DEVICE`=19 末尾追加、SYS 组第 2 页、页名 `device`、est 3,072 实测 delta 364–380B；扁平序 **14 页**、Σest **124,928**）、状态层链路投影 `state_link_t` + `state_set_link_provider`（state-test 49/49）、console `UI DEVICE` 只读投影（精确大写；`UI device` 切页）、`device.sh` **149 PASS / 0 FAIL**（FM-1 已接条件；未接条件分支已实现待操作员步）、`nav`/`sys` 同步 14 页 / SYS 两成员、矩阵 **28 条目**（`device-connected` / `device-no-link` 按链路条件 SKIP）；设备全矩阵两条件、soak、收口报告待 Task 5–7）；**5B-3 ✅ 机器侧**（2026-12-03，`feat/phase5b3`，固件 `2f6444a` 已接全矩阵 / `9ce6688` 未接修复波：链路投影 `state_link_t` + `state_set_link_provider`（state-test 49/49）、Device 页（页 id 19 末尾追加、SYS 组第 2 页、est 3,072 / 实测 delta 364–380B）、14 页 / Σest 124,928、`UI DEVICE` 只读投影、`device.sh` 已接 **149/0** · 未接 **148/0**、十二条场景 **5,559 PASS / 0 FAIL**（`mixer` ⑧ DI-72 首轮 −156B 复跑 −72B）且 LIVEHASH 入口==出口、矩阵 28 条目（已接 27 PASS + `device-no-link` SKIP；未接 `device-no-link` PASS 11 锚点）、182/182 ×2（`internal_min` 74,640B）；修掉 **DI-74**（`AUD VOL` 后 `main` 任务假栈溢出重启——惰性 FPU 换主在 `main` 栈底切 132B 保存区；修复 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`，**已有构建树须 `rm firmware/sdkconfig`**）、陈旧 INFO 投影（`65616ab`）与 `-` 行像素探针（`9ce6688`），收口报告 `docs/dev/closeout-phase5b3.md`。**一条保留 + 一条已闭合**：30 分钟 soak 已 PASS 但会改动工程哈希（DI-75）；最终固件的已接条件复验 ✅（2026-12-03 Task 9，固件 `152f00c` = `9ce6688` 的 `firmware/`+`scripts/`，FM-1 已接：构建 ×3 / 13 项 host + 离线 / 烧录 + 启动 `main stack hwm=612` / 十二条场景 **5,559 PASS / 0 FAIL**（`store` DI-68 WARN ×1，入口为 soak 出口）/ 矩阵 27 PASS + `device-no-link` SKIP（143 锚点）/ 182/182 ×2，`internal_min` 74,640B；`task-9-*`）；外部门禁同 5B-1/2） |
| **5C 同步层 + 双模式** | DeviceController / DeviceState 语义移植（请求队列、瞬时 SET 合并、断连丢弃）；双模式调度 ADR；编辑页直驱 FM-1；LIVE 轮询 | P5-2 的 one-in-flight 队列与 LIVE 遥控、P5-3、P5-4 | ✅ **机器侧完成**（2026-12-03 开工、同日收口；规格 `docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md`；收口报告 `docs/dev/closeout-phase5c.md`。**5C-1 控制器骨架** ✅（`feat/phase5c1`，合回 `dev` `ed67794`）：ADR-014 双模式调度（`docs/design/014-dual-mode-scheduling.md`）+ `fm1_ctrl` 队列内核（16,384 条、队尾同 key 瞬时 SET 合并、重试上限 2、断连清空）+ 工作壳 + `SYNC STATS/FLUSH/HOLD/ENQUE`（`fm1-ctrl-test` 13/13）。**5C-2 设备快照** ✅（`feat/phase5c2`，合回 `dev` `a456497`）：`editor_proto` 回复解析器、`fm1_state` 快照（10 次请求初载、push 应用、LIVE 播放 8 Hz / 空闲 1 Hz、链路事件 ⇒ stale、RELOAD 重载）+ `SYNC SNAP/LIVE/LOAD/RELOAD`、`FM1 TRACKMIX`（`fm1-state-test` 15/15）；冷启动初载漏轨 DI-77 与两轮评审缺陷已修。**5C-3 执行端切换** ✅（`feat/phase5c3`，合回 `dev` `879d192`）：ADR-014 附录 A 映射表、`state_apply` 执行端分派（`bool` + `edit_rejected`）与冻结 / 恢复（输出静音，LIVEHASH 不变）、`fm1_sync` 翻译 / 乐观更新、`view.c` 页面覆盖层、三个模式入口、`SYNC MODE` / `ENG OUT` / `FM1 TRACKDUMP`、`sync.sh`（148 PASS / 0 FAIL / 3 操作员待办）。**5C-4 收口** 🔶 机器侧完成（`feat/phase5c4`，未合 `dev`；最终固件 `879d192`：构建 0 警告、host 全绿、十三条场景 **5,628 PASS / 0 FAIL** 且 LIVEHASH `301767D8` 入口==出口 ×13、矩阵 27 PASS + 1 SKIP（143 锚点）、182/182 ×2（`internal_min` 73,524B）；**30 分钟 soak PASS（第二次；首次因跨组往返单次下降 132B>128B 判红、同条件重跑通过）**）。**未闭合**：操作员路径（DI-76 拔插、DI-78 push 上行 / 8 Hz 播放态 / 拔插）、DI-80 钳位回显（**已于 5D-0 闭合**：`fm1_sync_result` 回执回灌，见 5D 行）、DI-79 标签与提示（→ 5D）、`fm1-smoke` 5–7、联动截图人眼目检、真机触摸。音序 / SONG 不同步（5D），联动下 Tab5 不出声（5E）） |
| **5D Sequencer + Live + Song** | 音序页（鼓格 / 钢琴卷帘）、Live 页（punch-in 垫、混音卡）、Song 页；旧 STEP / TRANSPORT / PLAY / TOOLS 页退役；吸收阶段 4 的大部分 DI | LIVE 遥控的 Now/Late 与 SEND 随音序页落地；其余为新增的界面重构 | ✅ 机器侧完成（收口报告 `docs/dev/closeout-phase5d.md`；规格 `docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md`，计划 `docs/superpowers/plans/2026-12-04-5d0-sync-step-foundation.md`。**5D-0 同步层地基 ✅**（2026-12-04，`feat/phase5d0`，未合 `dev`；提交 `c911d62` / `f2c811c` / `0372a2e` / `9be330a` / `f166044` / `ae46b61` / `8fde8d5`）：协议解析（25 例）+ 会话请求（+12 例）+ 请求载荷 / 保序 / 回执（19 例）+ `fm1_state` 步数据源（24 例）+ DI-80 回执回灌（`fm1-sync` 21 例）+ 只读诊断 `SYNC STEPS\|LOCKS\|MICRO\|FILL`；真机只读：合成轨 64 步逐字段 == 直接读、鼓轨 `on` 位图 == `DRUM_STEP` 向量、整轨装载空闲 79 ms / UI 重绘时 240 ms、PING 不抬升、`sync.sh` 148/0、LOCAL 四条 0 FAIL（`sound` ⑪ 池首末差一次 −200B，DI-71 一类，同顺序复跑见证据包）。**未闭合（操作员）**：`STEP_CHANGED` 单步刷新 / 静默对账、回执钳位与失败分支的真机读数、DI-76 / DI-78。**5D-1a ✅ 机器侧完成**（`feat/phase5d1a`，2026-12-05）：Sequencer 页骨架 + 鼓格自绘层（est 1,536）、`UI DRAG/LPRESS` 注入原语（修了拖动删 indev 的 UAF）、鼓格点选/拖画/力度/键盘、两模式步编辑映射（`DRUM_STEP` 整步写、micro/fill/lock 立即、走带 LIVE op 1）、Now/Late 草稿仓与 SEND（正好 64 条）、Store→Live 三选项对话框、`seq.sh`（第 14 条场景）；全量回归 14 条（FM-1 基线还原后同序重跑全 0 FAIL）、矩阵 29 PASS + 1 SKIP、heap 182/182 ×2；**首次向 FM-1 写步数据**（写前捕获 + 逐项还原）。**5D-1b ✅ 机器侧完成**（`feat/phase5d1b`，2026-12-05/06，未合 `dev`）：旧 STEP 页退役（14 页 / 9 组）；整步写 `CMD_STEP_WRITE`（两模式共用 `sloop_step_batch_valid`）与 console `SEQ APPLY STEPWRITE`；钢琴卷帘（点按加删 / 第二行工具条 / 选择 / 拖动·框选·群移·拷贝拖 / Q / ±12，LOCAL 与 COMPANION-Now·Late）+ 键盘八度移转（DI-53）+ 步编辑对话框（LENGTH·REST·TIE·重音·滑音 / 屏上钢琴 / NUDGE·FILL / 锁与锁选择器 / 鼓步对话框）；transport·section·chain·SONG·pattern 的联动映射与 SEND 前重载确认（`SYNC SIMRELOAD` 钩子）；注入套件回到 14 条（`seq.sh` + 卷帘版 `step_edit.sh`），逐任务读数见 `docs/dev/verification-log.md` 的 5D-1b 各行与证据包 `docs/dev/verify/5-pd1b-2026-12-05/`（PNG 均为「未目检」）。评审加强后的 `step_edit.sh` ⑤a / ⑥c（播种对照、轨 1 草稿的 DISCARD）**设备重跑待确认**。**未闭合（操作员）**：`STEP_CHANGED` 单步刷新（`step_edit.sh` ⑦）、section LOAD / STORE、链的线上验证（DI-78 / DI-91…）；**已知抖动**：FM-1 请求回执偶发超时（DI-96，重跑即过）。待：评审后合回 `dev`。**5D-2 ✅ 机器侧完成**（2026-12-07，`feat/phase5d2`）：Live 页（工具条 + 混音卡 + 27 垫）+ LIVE op 1–12 映射 + 原始 MIDI 演奏/录音 + 退役 TRANSPORT/PLAY（**13 页 / 8 组**、启动页/ESC = SEQUENCER、SEQ = {SEQUENCER, LIVE}、Σ est 92,160、矩阵 27 条目/13 页）；`live.sh`/`nav.sh` 0 FAIL、全量门禁见 `docs/dev/closeout-phase5d.md` §5D-2；未闭合：视觉目检、操作员项、LOCAL CPU N/A（DI-110）等）。**5D-3 ✅ 机器侧完成**（2026-12-07，`feat/phase5d3`，未合 `dev`）：Song 页重做为编排编辑器（`page_song.{h,c}`，页 id 11 / 页名 `song`、est **1,024**、单对象自绘；section 卡 + STORE/LOAD/ERASE/JUMP + SONG/CHAIN/REC + 1..16 编排卡 + READ/SEND + 两行状态行，COMPANION 的 ENTRY/BAR/LIVE 跟随 8 Hz LIVE 轮询）；`CMD_SONG_SET` 走 BK 工作流（LIST→GET→CRC→改 48..83→PUT→重读；busy/rc、commit `NO_RETRY` 5 s、未提交写可取消、断链丢弃）；`SYNC SONG` / `FM1 BKGET` 读口；`song.sh` 两模式（复审后 **436 PASS / 0 FAIL**、`LIVEHASH 9B397099` 入口==出口）、`sequence.sh` 537/0、`nav.sh` 485/0、矩阵 `--pages song` 1 条目 / 6 锚点；全表 Σ est 降至 **80,896**。收口报告 `docs/dev/closeout-phase5d.md`；未闭合：PNG 目检、操作员项（DI-76/78/91/97）、DI-111（chain 下一小节装载窗口）、合回 `dev`） |
| **5E 声音设计页 + Pattern 库 + Recorder** | Drum synth / FM6 / Samples（含 Chop）页、MIDI patterns、Recorder（UAC1 采集 → WAV，FLAC 可选） | P5-5 | ✅ 机器侧完成（2026-12-10，`feat/phase5e`，收口报告 `docs/dev/closeout-phase5e.md`；规格 `docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md`）：5E-1 媒体/采样 · 5E-2 SAMPLE 独立页 · 5E-3 DSYN 重做 · 5E-4 FM6 重做 · 5E-5 PATTERNS 页 · 5E-6 Recorder 页 + 第 9 组 REC ⇒ 15 页 / 9 组 / Σest 99,840、16 注入场景、矩阵 38 条目（2 条 no-link 需拔 FM-1）；ADR-015/016/017 已定稿；阶段收口 2026-12-10 通过（16 场景 + 矩阵 38 条目/2 SKIP + 自检 182/182 ×2 + 30min soak PASS；人眼/操作员项待补） |
| **5F 新壳 + 主题 + 字体** | 页面全部重建后一次性换壳：Sloop Go 的壳（左上固定簇 + 下拉页菜单 + 每页页眉）、Sloop Go 主题、等宽字体；脚本只围绕最终导航模型改写一次。入口条件：5D、5E 的页面全部过门禁，旧页清零 | 新增的界面重构（原 5B 的壳/主题/字体后移） | ✅ **机器侧完成**（2026-12-10，`feat/phase5f`，最终固件 `976337c`；规格 `docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`、计划 `docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md`、ADR-018 `docs/design/018-shell-menu-single-page-scope.md`、收口报告 `docs/dev/closeout-phase5f.md`）：单条 72px 壳 + ⋮ 页菜单 + 单页作用域；`UI TAB/SUB` 删除、`UI MENU`/`UI MEM` 新口径；SLOOP GO 深/浅 + 5 旧档主题、JetBrains Mono 三档、15 页页眉归一。**机器门禁**：构建 ×2 0 警告、烧录 3× `Hash of data verified`（app 2,411,360 B）、启动无 fatal/panic；16/16 注入场景 rc 0（0 FAIL；`sync` 3 WARN/3 操作员待办、`step_edit` ⑦ 操作员待办、`synth` 1 个 spec 明示 defer SKIP）；截屏矩阵 ×2 各 **36 PASS / 0 FAIL / 2 SKIP / 496 锚点 / 1,001 PASS 行**；182/182 ×2、heap −268/−36B（收尾 66,915B）、`desc-check` 10/10+2/2+7/7、`font-metrics` 22/22、`gen-fonts --check` 3/3；`nav` ⑩ 单页全矩阵 **210/210**；`UI MEM` base 9,400B、最坏 est 对余 26,584B、`presets↔fm6p` 峰值 38,528B；5F-1 soak 300s PASS（6 采样，`internal_min` 62,624B、`xrun=0`、池 Δ−12B）。证据 `docs/dev/verify/5-pf{,2,3,4}-20261210/` + 总索引 `5-pf-closeout-20261210/`。**未闭合（外部门禁）**：人眼目检（`5-pf4-20261210/human-checklist.md`）、2 条 no-link SKIP（需拔 FM-1）、`step_edit` ⑦/`sync` ⑦a–c 操作员项、30 min 阶段 soak 未在本批执行；**dev→main 仍不合** |
| **5G 全局文本垂直居中** | 5F 换字体后统一「文本块在给定矩形内按行盒总高居中」（`y_off=(box_h−text_h)/2`）：自绘 `seq_draw_text()` 默认居中 + 6 个本地 helper 收敛（`page_live/patterns/recorder/sample/song/ui.c`）；LVGL label 用 `theme.h` 的 `ui_text_pad_top[_n]()` 替代手调 `pad_top`；SEQ/MIXER/SOUND/TOOLS/SYSTEM/FM6P/DEVICE/PRESETS/SAMPLE/DSYN/PROJECTS 逐盒修；像素门禁 `scripts/ui-center-check.py`（注册表，actual vs 字体表行盒期望 ±1px，`--selftest` 离线） | 5F 的视觉收尾（不改页面结构/协议/命中/池） | ✅ **机器侧完成**（2026-12-11，`feat/phase5g`，最终固件源码 `9014caa`；已合回 `dev`（合并提交 `589af77`，其后复验 nav 193/0、42/42 框）；`68100bf` 只改门禁注册表、`3a18620` 只入证据）：规格 `docs/superpowers/specs/2026-12-11-phase5g-ui-text-vcenter-design.md`、计划 `docs/superpowers/plans/2026-12-11-5g-ui-text-vcenter.md`；根因三条（`page_seq_roll.c:67` 顶部绘制、6 个本地单行 helper、LVGL `pad_top` 魔法数）→ 一条行盒公式。**机器门禁**：构建 `--clean` + 第二遍 rc 0/0、`warning:` 0/0；烧录 3× `Hash of data verified`（app 2,408,784 B）；启动无 fatal/abort/backtrace、`main stack hwm=720`；**16/16 注入场景 rc 0、0 FAIL**（`sync` 3 SKIP/`step_edit` ⑦/`seq` ⑨a2/`synth` defer 均既有口径；`sync` 前两轮 DI-96 瞬态保留证据、第 3 轮全绿）；矩阵 **36 PASS / 0 FAIL / 2 SKIP / 496 锚点**（`recorder-no-link`/`device-no-link` 需拔 FM-1）；居中门禁 **112 框 / 16 页 / 112 PASS / 0 FAIL（TOL 1px）**；182/182 ×2、heap −36B（收尾 66,915B）、desc 10/10+2/2+7/7、14 项 host 与 6 项工具 rc 0；两个 SEQ 对话框 10 盒最大 \|Δ\|=0。`UI MEM` `registered=15`/`sum_est=99840`/`built=1` 不变，`base=8700B`（比 5F 9,400 低 700B，池碎片噪声，收口报告 §6 解释）。证据 `docs/dev/verify/5-pg-20261211/`（`final/` 15 页 + 菜单 + 矩阵 CSV/transcript；`SHA256SUMS`），收口报告 `docs/dev/closeout-phase5g.md`。**未闭合（外部门禁）**：人眼清单 27 条 `[人测]`、2 条 no-link SKIP、`step_edit` ⑦/`sync` ⑦a–c 与 ⑩b/⑩c 操作员项、DI-96/DI-117 保留；`dev→main` 仍不合 |

> 阶段 5 的决策登记：**ADR-002** USB-MIDI host 选型（`docs/design/013-usb-midi-host.md`，5A Task 0 落档，关闭 DI-1 的选型部分）；**ADR-014** 双模式调度（`docs/design/014-dual-mode-scheduling.md`，5C-1 Task 0 落档：互斥编辑会话、接入只提示不自动切换、本地会话冻结保留、断线保持联动并提示、重连重做初载；出处 = 阶段 5 规格 §5.4）。**ADR-018** 壳 + 页菜单 + 单页作用域（`docs/design/018-shell-menu-single-page-scope.md`，5F 立项落档；5F 规格 D1–D6/D10）。硬件前置不变：USB-A 口须先使能 VBUS（PI4IO 0x44 E2.P3 `USB5V_EN`，不开则总线无电、表现为静默无设备，tab5-hardware §3.11）；FM-1 接入状态登记在 `docs/dev/device-notes.md` §3。

**完成判据**：
1. §5.5「联动协议」门禁生效并全绿（连接 → INFO 版本协商 → WATCH push 可达，冒烟脚本化）；
2. 双向同步场景清单全过（编辑下发 / 推送上行 / LIVE 遥控 / 断连恢复）；
3. 音频采集可听；
4. DI-1 条目删除（ADR-002 已沉淀）；**dev → main 合并顺延，时机由用户决定**（见 §0 第 4 条）；
5. 新界面的人眼对照目检通过（对照 `third_party/sloop-fm1-go/screenshots/`，由用户目检）。

## 8. 横切事项（全阶段）

- **验证证据入库**：`firmware/build/verify/` 仅为**抓取暂存**（被 .gitignore 覆盖，`build.sh --clean` 会整目录删除）；门禁判定所用证据（通过代表图、全部失败图、soak 摘要、`ENG PERF` 数据、协议冒烟 transcript）晋升至 `docs/dev/verify/<阶段>-<日期>/`，并在 `docs/dev/verification-log.md` 登记（阶段/门禁/日期/提交号/证据 SHA256/结论）。阶段 5 的完成主张同样**以登记证据为准**；dev→main 合并（含阶段 5）按用户 2026-11-24 的决定**顺延**——不在任何阶段的收口里执行，时机由用户另行决定（见 §0 第 4 条与 §6）；届时是否合并同样以登记证据为准。
- **分支**（§7.4）：阶段内工作在 `feat/<主题>` 分支推进、合回 dev；每阶段收尾重跑 §5.5 对应门禁，均可作为合并 main 的候选点。
- **门禁激活时点**：UI 截屏门禁自阶段 1 第一次截图起生效；`host-test.sh` 门禁自阶段 2 生效；「联动协议」门禁自阶段 5 生效。
- **文档同步**（§6）：新组件/新 ADR/环境坑随任务同提交；上游版本跟进先改 research 基线。
- **deferred issues**：阶段推进中发现的可延迟缺口随时登记 `docs/deferred-issues.md`，解决即删。
- **永久排除**（AGENTS §1 非目标）：FM-1 刷机/更新帧、BLE MIDI。

## 9. 变更记录

| 日期 | 变更 |
|---|---|
| 2026-11-19 | 首版：阶段 0–5 划分、任务编号（P1-x…P5-x）与各阶段完成判据 |
| 2026-11-19 | 评审修订（1 Critical + 3 Important + 7 Minor）：证据入库策略（§8/P1-7/阶段 4，配套 AGENTS §5.4 与 verification-log）；浮点等价可执行化（FP contraction 对策 + 误差度量容差通道）；分区 OTA 姿态定稿（单 factory app，算术自洽）；资产再分发许可核查；44.1kHz 对齐（P1-6/P2-3）；USB-A VBUS 使能（P5-0）；双模式调度 ADR（P5-0）；soak 判据量化；70 键全矩阵核对；阶段 4 补 P4-x 编号约定 |
| 2026-11-21 | 阶段 3 收口：§1 阶段 3 → 🔶 机器侧完成（四屏截屏矩阵 + 三条注入脚本 + 30min soak），列人测 4 项；P3-5 记录 `SCR <page>` 已评估未采纳；soak 工具落地为 `scripts/soak.py`（AGENTS §5.1/§5.5） |
| 2026-11-26 | 阶段 5 规划改写（设计规格 `2026-11-26-phase5-sloop-go-alignment-design.md`）：§1 阶段 5 目标改为「对齐 Sloop Go（界面重构 + 联动模式）」；§7 的 P5-0…P5-5 任务表改为 5A–5E 子阶段表（5A 连接打通开工）；完成判据追加「新界面的人眼对照目检通过」；ADR-002 USB-MIDI host 选型落档（`013-usb-midi-host.md`） |
| 2026-11-26 | 5A 连接打通收口：§7 的 5A 行 → ✅、§1 阶段 5 → 进行中（5A ✅）。受测固件 `715fdae`：FM-1 未接条件的全矩阵通过（含硬复位后的 30min soak PASS），证据 `docs/dev/verify/5-pa-2026-11-26/`，收口报告 `docs/dev/closeout-phase5a.md`；FM-1 已接条件的冒烟 `FM1 SMOKE PASS 7/7` + 182 + 堆门禁亦已通过（同日补证） |
| 2026-11-26 | 阶段 5 子阶段重排为「页面先行、外壳收尾」（用户确认；5B 规格 `2026-11-26-phase5b-sound-mixer-device-design.md` §4.1/§5.1）：§7 的 5B 行改为 Sound 单轨仪表盘 + Mixer + Device 页（外壳/主题/字体移出）并开工（5B-1，`feat/phase5b`），5E 之后新增 5F 行「新壳 + 主题 + 字体」（子阶段 5A–5E → 5A–5F）；§1 阶段 5 → 进行中（5A ✅；5B 进行中）。Sound 仪表盘的池预算登记在 ADR-008 文末 |
| 2026-11-29 | 5B-1 收口（机器侧）：§7 的 5B 行状态改为「5B-1 ✅ 机器侧、5B-2/5B-3 待开工」。受测固件 `4991421`（`feat/phase5b`）：十一条注入场景 5,117 PASS / 0 FAIL 且 runner 级入口==出口 LIVEHASH、截屏矩阵 24 条目 / 123 锚点、182/182 ×2、soak PASS（1801s，窗口化占空比 14.02% ≤ 18.88%）；证据 `docs/dev/verify/5-pb1-2026-11-26/`，收口报告 `docs/dev/closeout-phase5b1.md`。外部门禁未闭合：截屏人眼目检、手指触摸/滚动真机验证、FM-1 冒烟（步骤 5 拧旋钮起需操作员） |
| 2026-11-29 | 5B-2 文档同步（机器侧待 Task 6）：§7 的 5B 行状态改为「5B-2 🔶 机器侧进行中」——Mixer 页取代 TRACKS（TRACKS 页退役；页 id 1 不变、页名 `mixer`、组签 `MIXER`、`tracks` 别名删除 ⇒ `UI tracks` 回 `UI ERR page`，13 页 / 9 组、Σest 121,856）；`mixer.sh` 267 PASS / 0 FAIL，矩阵 26 条目 / 134 锚点；见 `docs/dev/verify/5-pb2-2026-11-29/`，设备全矩阵与收口报告待 Task 6/7 |
| 2026-11-29 | 5B-2 收口（机器侧）：§7 的 5B 行改为「5B-2 ✅ 机器侧」、§1 阶段 5 状态同步。受测固件 `7f8e854`（`feat/phase5b2`，工作树干净）：构建 ×3 / 编译警告 0；八项 host + 四项离线自测 rc 0；`Hash of data verified` ×3、启动无 fatal/abort/backtrace；十一条注入场景 **5,387 PASS / 0 FAIL / 0 WARN** 且 runner 级入口==出口 `3617F675`；矩阵 **26 条目 / 135 锚点 / 412 PASS**；182/182 ×2（`internal_min` 75,516B）；soak **PASS**（1801s / 31 采样，`xrun=0`，窗口化占空比 13.53% ≤ 18.88%）。修复硬伤 C1（鼓轨推子改全局 `G_DRLVL`）/ C2（物理触摸接线 + `UI CLICK`）；残余 DI-71/72（池往返历史敏感）、DI-73（SOUND 鼓轨 Voice 死参数）、DI-68/66。证据 `docs/dev/verify/5-pb2-2026-11-29/`，收口报告 `docs/dev/closeout-phase5b2.md`。外部门禁未闭合：Mixer 截屏人眼目检、真机手指触摸/手感、5B-1 遗留的 FM-1 冒烟步骤 5–7 |
| 2026-12-02 | 5B-3 文档同步（机器侧 Task 3 完成）：§7 的 5B 行状态改为「5B-3 🔶 机器侧进行中」——Device 页（页 id 19、SYS 组第 2 页、页名 `device`、est 3,072 / 实测 delta 364–380B；14 页 / 9 组、Σest 124,928、SYS Σ 13,312），链路投影经 `state_set_link_provider` 进 `AppState.link`（state-test 49/49），console `UI DEVICE`（精确大写）只读投影；`device.sh` 149 PASS / 0 FAIL（FM-1 已接 `link=ready`、proto 12），矩阵 28 条目（device 两条按链路条件 SKIP、不是通过）。证据 `docs/dev/verify/5-pb3-2026-12-02/task-3-*`；未接条件、设备全矩阵、soak、收口报告待 Task 5–7 |
| 2026-12-03 | 5B-3 收口（机器侧）：§7 的 5B 行改为「5B-1/2/3 ✅ 机器侧」、§1 阶段 5 状态同步（5B 三页机器侧齐备，5C 待开工）。受测固件谱系：已接条件全矩阵在 `2f6444a`（= `631030b` 的 DI-74 修复），终审修复波 `241fbda` 只复跑五条场景，最终固件 `9ce6688`（= `65616ab` provider 修复）只跑了未接条件。已接：clean 构建 ×3 / 编译警告 0；13 项 host + 离线 rc 0；十二条场景 **5,559 PASS / 0 FAIL**（`mixer` ⑧ DI-72 首轮 −156B、同顺序复跑 308/0）且 runner 级入口==出口 `2DC52C3F`；矩阵 **28 条目 / 143 锚点**（27 PASS + `device-no-link` SKIP）；182/182 ×2（`internal_min` 74,640B）。未接：`device.sh` 148/0、`device-no-link` PASS（11 锚点）。修掉 **DI-74**（惰性 FPU 换主在 `main` 栈底切 132B ⇒ `AUD VOL` 后约 10s 假栈溢出重启；修复 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096` + 启动守卫 `main stack hwm=` ≥512B，探针 10/10；**已有构建树须 `rm firmware/sdkconfig`**，DI-2 新增传播风险）、陈旧 INFO 投影、`-` 行像素探针（墨量带 2..64）。残余 DI-71/72/73/68/66/2 + M1（升级行判据缺版本前缀 → 5C）。证据 `docs/dev/verify/5-pb3-2026-12-02/`、`docs/dev/verify/5-pb3-di74-2026-12-03/`，收口报告 `docs/dev/closeout-phase5b3.md`。30 分钟 soak PASS（会改动工程哈希，DI-75）；`9ce6688` 已接条件复验见下一行；**待操作员**：人眼目检（Device 对照 `screenshots/11.png`）、真机触摸、FM-1 冒烟步骤 5–7 |
| 2026-12-03 | 5B-3 Task 9：最终固件的 FM-1 已接条件全矩阵（合并前最后一道门禁）。受测二进制 `152f00c`（= `9ce6688` 的 `firmware/`+`scripts/`，其后仅 docs；`App version` == HEAD，无 `-dirty`），FM-1 全程接在 USB-A（`link=ready`、proto 12）。clean 构建 ×3 / 编译警告 0（`rm sdkconfig` 后由 defaults 重生成且逐字节相同，`CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096`）；13 项 host + 离线 rc 0（state 49/49、matrix selftest 28 条目）；3× `Hash of data verified`、`main stack hwm=612`（≥512）；十二条场景 **12/12 rc 0、5,559 PASS / 0 FAIL / 1 WARN、崩溃签名 0、无池 flake**（sound 430 / mixer 308 / device 149 / nav 561 / params 402 / store 937 / song 359 / sys 361 / sequence 573 / synth 820 / step_edit 336 / transport 323；runner 级入口==出口 11/12——`store` DI-68 WARN `60F6F1F0 → 2533129E`，因入口是 soak 出口、含 soak 写的步内容）；矩阵 **28 条目 / 143 锚点**（27 PASS + `device-no-link` SKIP，`device-connected` PASS 8 锚点）；182/182 ×2（`internal_min` 74,640B）。收尾：`LIVEHASH 2533129E`（sel=1；≠ 入口 `60F6F1F0`，仅 store DI-68 漂移；选轨归 0 时 hash = `2DC52C3F`）、autosave on、槽全空、FM-1 仍接。最终固件的已接 / 未接两条件至此都有完整读数。证据 `docs/dev/verify/5-pb3-2026-12-02/task-9-*`（readme §6）、`docs/dev/closeout-phase5b3.md` §2 / §7.4；**仍待操作员**：人眼目检、真机触摸、FM-1 冒烟步骤 5–7 |
| 2026-12-03 | 5C 开工：§7 的 5C 行 → 🔶（5C-1 进行中，`feat/phase5c1`）、§1 阶段 5 状态同步；**ADR-014 双模式调度**落档（`docs/design/014-dual-mode-scheduling.md`，5C-1 Task 0；出处 = 阶段 5 规格 §5.4）：两模式为互斥编辑会话、FM-1 接入只提示「进入联动模式？」不自动切换也不打断播放、切到联动冻结保留本地会话（停走带 + 静音，`LIVEHASH` 不变）且切回原样恢复、联动编辑历史断线即丢、断线时队列清空 + 快照 stale + **模式保持联动**并提示「FM-1 not connected」、重连重做初载；切换入口 = console `SYNC MODE` / Device 页按钮 / 键盘组合（后两者 5C-3）。决策登记行由「随 5C 落档」改为指向 ADR-014 |
| 2026-12-03 | 5C-2 设备快照登记：§7 的 5C 行拆出 5C-1（已合回 `dev`，`ed67794`）与 5C-2（进行中，`feat/phase5c2`：Task 0–3 代码 `f7cf045` / `d8a23df` / `4387b3c` / `258dd02` + Task 4 文档）各自的状态，并把该行末尾掉到表格之外的「Task 2」残句并回单元格；§1 阶段 5 状态同步。**协议事实更正**回填 `docs/research/editor-protocol.md` §9（按上游 2.8.5 源码）：LIVE 回复 = `op` + 49 字节（原文「`op` 后 50 字节」是把 op 算了进去）、TRACK_MIX 回复无 solo/pan、DESC 字符串每个 ≤ 8 字符且 unit **不保证为空**（NOISE 的 CLK = `"st"`、INSERT 的 CRUSH RATE = `"Hz"`；Task 0 事实表的「unit 恒空」只对了静态表）、坏参数的请求不回复。**DI-77 已修**（修复轮：冷启动初载漏掉提示轨的 TRACK_DUMP——Task 4 文档复核从 Task 3 转录里发现；初载改为四轨都取 TRACK_DUMP，冷启动复验 36/36，条目已从 `deferred-issues.md` 删除）。**未闭合**：DI-78（push 上行 / 8 Hz 播放态 / 拔插三项 WAITING_OPERATOR，不是通过） |
| 2026-12-03 | 5C-2 修复轮：DI-77（冷启动初载按 `sel_hint = 0` 跳过轨 0 的 TRACK_DUMP）修掉——`load_all()` 改为一律 DUMP → 四轨 TRACK_DUMP → TRACK_MIX ×4 → LIVE（10 次请求），`sel_hint` 逻辑删除；冷启动复验：`loads=1` 的首份快照与 `SYNC LOAD` 后逐字段相同、与上一轮已知值一致，只读复核 36/36（证据 `docs/dev/verify/5-pc2-2026-12-04/fix-di77-*`）；§7 的 5C-2 行「未闭合」去掉 DI-77，`deferred-issues.md` 删条目。顺带：`editor_proto.h` DESC unit 注释改为「不保证为空」+ host 用例 `desc_unit`（13/13）、`fm1_state_task_copy` 注释如实化 |
| 2026-12-03 | 5C-2 评审修复轮（agent-356）：I1 初载期间的参数 push 触发重载（`fm1_state_push_seq` / `request_reload`）、I2 链路事件直达快照工作壳（`fm1_state_task_on_link`，`main.c` 转发 `on_link`）、M1 `fm1_session` 回显核对先于解析、M2 退避不被唤醒绕过 + 连败 WARN 闸 + 需升级固件不发 LIVE、M3 鼓轨 P_LEVEL push 不冲 G_DRLVL、M6 `SYNC LOAD` 的 `no_info`、M8 LIVE 同步写 `params[P_MUTE]`；host 15/15 + 13/13 + 13/13 + 5/5，构建 ×2 0 警告，只读设备回归 40/40（证据 `docs/dev/verify/5-pc2-2026-12-04/rev-*`）；on_link / 初载期间 push 两条仍只有代码审查与纯函数依据，并入 DI-78 ④⑤ |
| 2026-12-03 | 5C-3 Task 4：`sync.sh` 同步场景落地（第十三条注入场景；`run_sync` + `scripts/inject/sync.sh` + `SCENARIOS["sync"]`）：⓪ 写前捕获（spec §5 硬规则）→ ① 模式往返（muted / ENG SNAP 冻结 / LIVEHASH）→ ② 选轨·BPM·ATK 拖动·批量·mute·solo·鼓轨电平逐项 `FM1 GET` / `TRACKMIX` / `SYNC LIVE` 读回、队列 0 超时 0 丢弃、Tab5 不变 → ③ `SYNC HOLD` 下乐观更新先于到达 → ④ 选择器换引擎/预置 ⇒ RELOAD push + `loads` → ⑤ 瞬时 SET 合并 `coalesced +4`（TRACK_PARAM 不合并——只对 `SYNC_REQ_SET`）→ ⑥ STEP 格 TAP 被拒（不入队、Tab5/FM-1 不变、`NOT AVAILABLE IN COMPANION`）→ ⑧ Device 两模式 + Sound 截屏像素 → ⑨ 经执行端还原并对捕获逐项核对、`LIVEHASH` 入口==出口；⑦ 操作员三段（拧旋钮 push / 拔线 / 重插）无人时 `[操作员待办]` + `Session.pending`，不计入 PASS/FAIL。读数与证据见 `docs/dev/verification-log.md` 5C-3 Task 4 行；`AGENTS.md` 只改场景数与列表（32,624 B） |
| 2026-12-03 | 5C-3 片评审修复波：ADR-014 附录 A 参数 id 更正（`P_PAN`/`P_MUTE` = 39/40）、DI-80 登记（编辑器自身写的钳位回显不回灌快照，5D 接 ack 反馈）、联动下 `core.playing` 只读覆盖（LIVE flags bit0/bit1，STEP 播放头仍取本地）、Sym+enter 在选择器打开时只关面板、`fm1_ctrl_task_enqueue_group` 整组预检（链路 + 容量）、`fm1_session_preset` 接受回绕回显、`edit_rejected` 只由 LOCAL 或被接管的编辑清除、`PARAM*` 回显加 `mode=companion`、`fm1_state_task` 注释如实化。门禁：构建 ×2 0 警告、host state 56 / fm1-sync 13 / fm1-state 15 / fm1-ctrl 13 / editor-proto 13 / usb-fm1 5 / knob 16 / sound 4 / host 182 golden；`sync.sh` **148 PASS / 0 FAIL / 3 操作员待办**；LOCAL sound 430 / mixer 308 / device 149 / nav 561（0 FAIL）；矩阵 10/11 + 1 SKIP、56 锚点；M1/M6 设备核对 12/12。证据 `docs/dev/verify/5-pc3-2026-12-04/task-5-*` |
| 2026-12-03 | 5C 收口（机器侧）：§7 的 5C 行改为 5C-1/2/3 ✅（各已合回 `dev`：`ed67794` / `a456497` / `879d192`）+ 5C-4 机器侧完成（soak 第二次 PASS；首次因跨组往返单次下降 132B>128B 判红、同条件重跑通过，DI-71/72 同族）、§1 阶段 5 状态同步。最终固件 `879d192` 在 FM-1 已接条件下：构建 ×3 编译警告 0、11 项 host + 8 项离线 rc 0（state 57、fm1-state 15、fm1-sync 13、fm1-ctrl 13、editor-proto 13、usb-fm1 5、host 182 golden）、十三条场景 **5,628 PASS / 0 FAIL** 且 runner 级入口==出口 `301767D8` ×13（`sync` 另 3 段操作员待办）、矩阵 27 PASS + `device-no-link` SKIP（143 锚点）、182/182 ×2（`internal_min` 73,524B）。协议事实更正：LIVE = op + 49、TRACK_MIX 无 solo/pan、DESC 字符串 ≤ 8 字符且 unit 不保证为空、`P_PAN`/`P_MUTE` = 39/40。残余 DI-80 / 79 / 78 / 76 / 75 / 68 / 71 / 72 不变（DI-80 其后在 5D-0 闭合）。证据 `docs/dev/verify/5-pc{1,2,3,4}-*/`，收口报告 `docs/dev/closeout-phase5c.md`。**待操作员**：`sync.sh` ⑦ 三段、`fm1-smoke` 5–7、联动截图人眼目检、真机触摸；**soak 结果待主控回填** |
| 2026-12-07 | 5D 收口（机器侧）：5D-0…5D-3 全部完成（Sequencer + Live + Song），13 页 / 8 组 / Σest 80,896，收口报告 `docs/dev/closeout-phase5d.md`；未闭合项（PNG 目检、操作员 DI-76/78/91/97、DI-111、合回 `dev`）仍在 §7 的 5D 行 |
| 2026-12-10 | 5E 收口（机器侧）：5E-1…5E-6 完成（媒体/采样 → SAMPLE → DSYN → FM6 → PATTERNS → Recorder + 第 9 组 REC），15 页 / 9 组 / Σest 99,840、16 注入场景、矩阵 38 条目（2 条 no-link 需拔 FM-1），收口报告 `docs/dev/closeout-phase5e.md` |
| 2026-12-10 | 5F 开工：§7 的 5F 行 → 🔶（入口条件已满足：5D/5E 收口、旧页清零），规格 `docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`、计划 `docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md`、ADR-018 `docs/design/018-shell-menu-single-page-scope.md` 落档；§1 阶段 5 状态同步。内容 = 单条 72px 壳 + 页菜单 + 单页作用域 + SLOOP GO 深/浅主题 + JetBrains Mono 三档 + 页眉归一；`UI TAB/SUB` 删除、`UI MENU` 新增；dev→main 仍不合 |
| 2026-12-10 | 5F 收口（机器侧）：§7 的 5F 行 → ✅、§1 阶段 5 → ✅ 机器侧。最终固件 `976337c`（`feat/phase5f`，其后 `4aca191` 只改 `inject.py` 锚点、`02c8808` 只入证据）：构建 ×2 0 警告、烧录 3× `Hash of data verified`（app 2,411,360 B）、启动无 fatal/panic；16/16 场景 **0 FAIL**（`sync` 3 WARN/3 待办、`step_edit` ⑦ 待办、`synth` 1 defer SKIP）；矩阵 ×2 各 **36 PASS / 0 FAIL / 2 SKIP / 496 锚点 / 1,001 PASS 行**；182/182 ×2、heap −268/−36B、`desc-check`、`font-metrics` 22/22、`gen-fonts --check` 3/3；`nav` 210/210；`UI MEM` base 9,400B、最坏 est 对余 26,584B、`presets↔fm6p` 38,528B；5F-1 soak 300s PASS。ADR-018 实测回填、005/006/008/参考文档同步；证据包 `5-pf{,2,3,4}-20261210/` + 总索引 `5-pf-closeout-20261210/`，收口报告 `docs/dev/closeout-phase5f.md`。未闭合：人眼目检、2 条 no-link SKIP、操作员项、30 min soak；dev→main 仍不合 |
| 2026-12-11 | 5G 立项：§7 新增 5G 行「全局文本垂直居中」（🔶 计划），规格 `docs/superpowers/specs/2026-12-11-phase5g-ui-text-vcenter-design.md`、计划 `docs/superpowers/plans/2026-12-11-5g-ui-text-vcenter.md` 落档；§7 前言子阶段数 5A–5F → 5A–5G。内容 = 统一行盒垂直居中公式（自绘 `seq_draw_text` + 6 个本地 helper；LVGL `ui_text_pad_top[_n]()`）、离群页逐盒修、像素门禁 `scripts/ui-center-check.py`（基线先红后绿）。本任务只写文档：不改产品代码/脚本/烧录；§1 阶段 5 状态不变，待 5G 收口再回填；dev→main 仍不合 |
| 2026-12-11 | 5G 收口（机器侧）：§7 的 5G 行 → ✅。最终固件源码 `9014caa`（`feat/phase5g`，其后 `68100bf` 只改门禁注册表、`3a18620` 只入证据）：构建 `--clean` + 第二遍 rc 0/0、`warning:` 0/0；烧录 3× `Hash of data verified`（app 2,408,784 B）；启动无 fatal/abort/backtrace、`main stack hwm=720`；16/16 场景 **0 FAIL**（`sync` 3 SKIP、`step_edit` ⑦、`seq` ⑨a2、`synth` defer 均既有口径；`sync` 前两轮 DI-96 瞬态保留证据、第 3 轮全绿）；矩阵 **36 PASS / 0 FAIL / 2 SKIP / 496 锚点**；居中门禁 **112 框 / 16 页 / 112 PASS / 0 FAIL（TOL 1px）**；182/182 ×2、heap −36B（收尾 66,915B）、desc 3 段、14 项 host + 6 项工具 rc 0；`UI MEM` `registered=15`/`sum_est=99840`/`built=1` 不变、`base=8700B`（池碎片噪声，收口报告 §6 解释）。证据 `docs/dev/verify/5-pg-20261211/`（`final/`、`SHA256SUMS`）、收口报告 `docs/dev/closeout-phase5g.md`。未闭合：人眼清单 27 条、2 条 no-link SKIP、操作员项、DI-96/DI-117；dev→main 仍不合 |
| 2026-12-11 | 5G 合回 `dev`：合并提交 `589af77`（`--no-ff`，来自 `feat/phase5g`）。合并后复验：增量构建 0 警告、烧录 3× `Hash of data verified`、`nav` **193 PASS / 0 FAIL**（`LIVEHASH 2B3FB20F` 入口==出口）、`seq/mixer/live` 矩阵 7 条目全绿、居中门禁 **42/42**（TOL 1px）；5G-5 证据已入 `5-pg-20261211/`；`main` 仍不动 |
