# 5F-4 全量门禁（Task 12 + Task 13：38 条目矩阵 ×2 + 16 注入场景 + 自检/堆/描述符）

- 日期：2026-12-10
- 分支：`feat/phase5f`（不合 `main`）
- 设备：Tab5 `/dev/ttyACM0`，FM-1 已接（`link=ready`，协议 v12），SD 已插
- 规格 / 计划：`docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`、
  `docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md` Task 12 + Task 13
- 前置（已绿）：5F-1（壳/菜单/单页作用域）、5F-2（主题与探针同源化）、5F-3（三档位图字体）、
  Task 11（15 页页眉去重与对齐：20 条目 / 285 锚点、`patterns`/`synth`/`recorder`/`store` 绿）
- 本任务**不新增功能**；固件未改动（唯一代码改动是 `inject.py` 的字体/主题换基后锚点重定，见 §3，
  单独 `fix` 提交）

## 1. 门禁 → 命令 → 结论

| # | 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|---|
| 1 | 构建（清理后） | `scripts/build.sh --clean` | rc 0，`warning:` 0；仅 §5.5 已豁免的 kconfig CMake 提示对 | `task-13-build-clean.log` |
| 2 | 构建（第二遍） | `scripts/build.sh` | rc 0，`warning:` 0，无 CMake 提示 | `task-13-build.log` |
| 3 | 烧录 | `scripts/flash.sh` | rc 0，3× `Hash of data verified.`（app 2,411,360 B） | `task-13-flash.log` |
| 4 | 启动日志 | esptool 硬复位 + 35 s 串口捕获 | 8,394 B；`fatal`/`abort`/`backtrace`/`Guru Meditation`/`panic` 各 0；`main stack hwm=720 bytes`（≥512） | `task-13-boot.log` / `task-13-boot.out` |
| 5 | 截屏矩阵（第 1 轮，全量 38 条目） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out …/task-12-matrix-run1` | rc 0；**36 PASS / 0 FAIL / 2 SKIP**、**496 锚点**、1,001 PASS 行、PNG 36/38、联系表 16、**复位重试 0**；每条目后 `LIVEHASH 2B3FB20F` 不变、起点还原 | `task-12-matrix-run1.out` + `task-12-matrix-run1/matrix-20261210-184935/` |
| 6 | 截屏矩阵（第 2 轮，全量 38 条目） | 同 #5 → `…/task-12-matrix-run2` | rc 0；**36 PASS / 0 FAIL / 2 SKIP**、**496 锚点**、1,001 PASS 行、PNG 36/38、联系表 16、复位重试 0；`LIVEHASH 2B3FB20F` 不变 | `task-12-matrix-run2.out` + `task-12-matrix-run2/matrix-20261210-190938/` |
| 7 | 工具 `font-metrics` | `python3 scripts/font-metrics.py` | rc 0；`labels=22 FAIL=0` | `task-13-tool-font-metrics.out` |
| 8 | 工具 `gen-fonts --check` | `scripts/gen-fonts.sh --check` | rc 0；`FONTS CHECK OK（3/3 与生成器逐字节一致）`（14：38,348 B / 20：57,740 B / 28：97,212 B） | `task-13-tool-gen-fonts.out` |
| 9 | 16 条注入场景 | 见 §2（逐条 rc / PASS / FAIL） | **16/16 rc 0、0 FAIL**；`step_edit` ⑦ 操作员待办 1 段（不计 PASS）；`synth` 1 条按 spec 明示 defer 的 SKIP | `task-13-<场景>.out` + `task-13-<场景>.log` |
| 10 | 设备自检（第 1 次） | `python3 scripts/device-selftest.py /dev/ttyACM0` | rc 0；`cases=182 identical=182 mismatch=0 health_fail=0 checks=7 check_fail=0 deterministic=1 result=PASS` | `task-13-selftest-1.out` |
| 11 | 设备自检（第 2 次） | 同上 | rc 0；182/182，其余同上 | `task-13-selftest-2.out` |
| 12 | 内部堆泄漏 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | rc 0；run1 −268 B、run2 −36 B（门限 ≤1,024 B），收尾 66,915 B（≥61,440） | `task-13-heap.out` |
| 13 | 描述符抽样 | `python3 scripts/desc-check.py /dev/ttyACM0` | rc 0；`passed=10/10 live=2/2 negative=7/7 result=PASS` | `task-13-desc.out` |
| 14 | 30 min 阶段 soak（Task 15 Step 4 补跑，2026-12-10 23:26–23:57） | `python3 scripts/soak.py /dev/ttyACM0 --duration 1800 --interval 60 --save-window 900` | rc 0；16 采样 / 1,801 s / 断言失败 0 / 判定问题 0；`internal_min` **62,624 B**（≥61,440）、`internal_free` 66,471→66,471 B、`xrun` 0→0（save 窗口增量 **0** ≤16）、`duty_window` 最大 **17.94%**（≤40%）、池往返 Δ+4 B / 单次 −48 B（≤128 B，含菜单开合 ×3 ×10 轮）、无 panic/WDT | `task-15-soak-1800.log` / `task-15-soak-1800.summary.txt`（烧录/启动：`task-15-flash.log` / `task-15-boot.log`） |

## 2. 16 条注入场景（最终轮，2026-12-10 21:03–22:41）

| 场景 | 命令 | PASS / FAIL / WARN | 备注 |
|---|---|---|---|
| `nav` | `bash scripts/inject/nav.sh /dev/ttyACM0` | **192 / 0 / 0** | 壳/菜单/单页作用域；15×14 有序对；`LIVEHASH` 入口==出口 |
| `mixer` | `bash scripts/inject/mixer.sh …` | **307 / 0 / 0** | 推子/MUTE/SOLO/EDIT + 像素 |
| `sound` | `bash scripts/inject/sound.sh …` | **428 / 0 / 0** | 13 卡仪表盘、逐槽、键盘/滚动 |
| `seq` | `bash scripts/inject/seq.sh …` | **1,319 / 0 / 0** | 鼓格/卷帘/框选/群移/COMPANION/Store 草稿 |
| `live` | `bash scripts/inject/live.sh …` | **401 / 0 / 0** | LIVE 页 |
| `song` | `bash scripts/inject/song.sh …` | **490 / 0 / 0** | SONG/section/chain |
| `patterns` | `bash scripts/inject/patterns.sh …` | **83 / 0 / 0** | PATTERNS 页 |
| `synth` | `bash scripts/inject/synth.sh …` | **798 / 0 / 0**（SKIP 1） | SKIP =「DX7 SysEx 文件卡」按 spec §8 第 12 行 defer（无文件卡，明确不纳入断言） |
| `params` | `bash scripts/inject/params.sh …` | **384 / 0 / 0** | SOUND/SAMPLE/FM6P/TOOLS |
| `store` | `bash scripts/inject/store.sh …` | **928 / 0 / 0** | 工程/预置/银行/歌曲/RAW/故障注入 |
| `device` | `bash scripts/inject/device.sh …` | **155 / 0 / 0** | `UI DEVICE` 逐字段 == `FM1 STATUS/INFO/EVENTS` + 像素 |
| `sync` | `bash scripts/inject/sync.sh …` | **255 / 0 / 3**（WARN 3、操作员待办 3） | WARN/待办 = 无人值守裁决：section LOAD/STORE、有链时的停链/chain 提交、⑦a/b/c（拧旋钮/拔插） |
| `sequence` | `bash scripts/inject/sequence.sh …` | **542 / 0 / 0** | 工程/section/chain/SONG 落盘 |
| `recorder` | `bash scripts/inject/recorder.sh …` | **107 / 0 / 0** | 服务读数 / xrun / 压限 / 分析器 / 文本改名 |
| `sys` | `bash scripts/inject/sys.sh …` | **367 / 0 / 0** | 主题/亮度/音量/RGB/SELFTEST ARM |
| `step_edit` | `bash scripts/inject/step_edit.sh …` | **379 / 0 / 0**（待办 1） | 卷帘加删/LEN/深步/擦除/COMPANION 草稿；**⑦ STEP_CHANGED = 操作员待办，未执行、不计 PASS** |

- 每条 `.log` 是**原始串口回显**（仅 `# [inject] …` 工具注记），`.out` 是脚本 stdout。
- 运行顺序：`nav → mixer → sound → seq → live → song → patterns → synth → params → store → device → sync →
  sequence → recorder → sys → step_edit`；同一固件、同一会话，各脚本自归一。
- `step_edit` 的最终轮为单独复跑（run2 因单条写回执超时红，见 §4）；`task-13-step_edit-run2-fail.*` 保留。

## 3. 首轮红项：分类 = 锚点/脚本漂移（字体/主题换基），断言未放宽

第一轮全量 16 场景有 5 个场景红（`seq` 5 条、`params` 2 条、`nav`/`mixer`/`sync` 各 1 条），全部为
**5F-2 主题换色、5F-3 字体/符号字号换基**后脚本侧未跟上的常量，而非固件回归：

| 场景 | 断言（首轮读数） | 归因 | 处置（`inject.py`，见 `fix(scripts)` 提交） |
|---|---|---|---|
| `nav` | ⑨ 播放键 ■ 墨量 **68**（≥70） | 5F-3 把 ▶/■ 从 `montserrat_20` 改 `montserrat_16`（`ui.c: shell_play_draw`）；同帧 ▶ = 16（旧 33），■ = 68（旧 101），比例不变 | 门限 70 → **40**（仍把 68 与 16 分开；`nav-09-playing.png` 目检：方块居中、无裁切） |
| `mixer` | ⑨ 电平读数行 "64" 墨量 **19**（≥20） | 默认字体换 `jbmono_14`，笔画细；旧字体同盒 45；空行 = 0 | 门限 20 → **15**（与矩阵同一盒的锚点门限一致） |
| `seq` | ⓪b 键列音名 17（≥20） | 同上 `jbmono_14`（旧 30–47） | 20 → **10** |
| `seq` | ⑥ 16 个 lane 名 791（≥1200） | 同上（旧 1,276）；缺列/半列仍远低于门限 | 1200 → **700** |
| `seq` | ⑪ ROT 白字 13（≥20） | 同上（旧 30） | 20 → **10** |
| `seq` | ⑧h-4 预览色实测 (32,96,200)，期望字面量 (44,96,172) | 硬编码的是 5F-2 前轨色 `0x3B7BD8` 的 80%；现主题轨 0 = `0x287CFF` | 改为 `blend_alpha(C_BLUE, (0,0,0), 204)` 由主题表派生（期望 (32,96,192)，容差 16 吸收 565 量化） |
| `seq` | ⑧h-5 框选底实测 (8,48,24)，期望字面量 (56,56,32) | 同上：字面量是旧调色板值；实现 = 强调色 `LV_OPA_20` 混 `UI_PANEL` | 改为 `blend_alpha(C_ACCENT, C_PANEL, 51)`（(8,48,24)，与实测逐字节相同） |
| `params` | ⑪ "REC CONFIG" 102（≥120） | 同 `jbmono` 换基（旧字体 435） | 120 → **80** |
| `params` | ⑪ "NOT AVAILABLE IN COMPANION" 红字 198（≥200） | 同上（旧 218） | 200 → **150** |
| `sync` | ⑩h op 8 自源 RELOAD：`SYNC SNAP loads 7→10`（≤2） | **DI-95** 已知抖动（长组尾部 RELOAD 超出自源信用窗 ⇒ 按外源多读一次，失败方向安全）；5E 门禁同现象复跑即过 | 判据不动；复跑 **7→7 PASS** |

- 以上阈值均为「文字/图标存在性」检查，重定后仍保留判别力（缺字/错色/邻居色 = 0；`nav` 的 ▶ 仍远低于门限）；
  没有删除或弱化任何断言，矩阵的锚点/门槛未改。
- 修脚本后 16 场景重跑：**16/16 rc 0、0 FAIL**（§2）。

## 4. 偏差与已知抖动（未改判据）

- **`sync` 首轮 1 FAIL（DI-95）**：`loads 7→10`，其余全绿；复跑 `7→7` PASS。按 DI-95「失败方向安全」处理，
  记录两轮证据（`task-13-sync-run1-fail.*` + `task-13-sync.out`）。
- **`step_edit` 第二轮 1 FAIL（DI-96）**：⑧ 收口 `timed_out +1`（单条写回执超时后重试成功）；第一轮与最终轮
  均 `timed_out +0`、全断言绿。保留 `task-13-step_edit-run2-fail.*`。
- **`sync` 的 3 条 WARN + 3 段操作员待办**：section LOAD/STORE、有链停链/提交为无人值守裁决（会改写 FM-1
  工作图案/编排）；⑦a/b/c 需操作员拧旋钮与拔插线。均不计 PASS。
- **`synth` 1 SKIP**：DX7 SysEx 文件卡按 spec §8 第 12 行 defer（页面本就没有文件卡）。
- 设备收尾状态：`device-selftest.py` 按 DI-20 置 `STORE AUTO OFF`（不恢复）、跑完 `ENG AUDIO ON`；
  `desc-check.py` 写前读原值、finally 写回并复核（结束状态 == 开始状态）。

## 5. 未覆盖 / 人测

- 矩阵 2 条 SKIP：`device-no-link`、`recorder-no-link`（需**拔掉 FM-1**；本轮 FM-1 在链，SKIP 不是通过）。
- `step_edit` ⑦ `STEP_CHANGED` 刷新（需操作员在 FM-1 面板改一步）。
- `sync` ⑦a/b/c（拧旋钮 push / 拔线 / 重插）与 section LOAD/STORE、有链停链 —— 操作员在场补。
- 听感与手指触摸校准不在本任务口径；PNG 抽帧（`nav-09-playing`、`params` 的 REC 标题、`seq` 卷帘预览/框选）
  已本会话读图确认字形/颜色正常，其余矩阵帧未逐张目检。

## 6. 证据清单

| 文件 | 说明 |
|---|---|
| `task-13-build-clean.log` / `task-13-build.log` | 两遍构建（rc / `warning:` 计数） |
| `task-13-flash.log` / `task-13-boot.log` / `task-13-boot.out` | 烧录（3× Hash verified）与启动 35 s（栈高水位/崩溃令牌） |
| `task-12-matrix-run1.out` + `task-12-matrix-run1/matrix-20261210-184935/` | 第 1 轮矩阵原始回显；目录内 36 条目 PNG + 16 联系表 + `matrix.csv` + `matrix.log` |
| `task-12-matrix-run2.out` + `task-12-matrix-run2/matrix-20261210-190938/` | 第 2 轮同上 |
| `task-13-<场景>.out` / `.log` | 16 条场景最终轮（stdout / 原始串口 transcript）；`-run1` 为第一轮，`-run1-fail`/`-run2-fail` 为红项留档 |
| `task-13-step_edit-fm1-orig.txt` | `step_edit` 写 FM-1 前的逐项捕获（还原依据） |
| `task-13-selftest-1.out` / `task-13-selftest-2.out` | 182/182 ×2 |
| `task-13-heap.out` | 两次全量自检的内部堆（−268 / −36 B） |
| `task-13-desc.out` | 描述符 10 项 + live 2 项 + 越界 7 项 |
| `task-13-tool-font-metrics.out` / `task-13-tool-gen-fonts.out` | 字体度量 22/22、三档字体逐字节 |
| `task-15-{flash,boot}.log` / `task-15-soak-1800.{log,summary.txt}` | Task 15 Step 4 补跑：烧录 3× `Hash of data verified`、35 s 硬复位启动无 fatal/panic、1800 s soak PASS（见 §1 #14） |
| `task-13-SHA256SUMS` | 本任务证据（`task-12-*`、`task-13-*`、`task-15-*`）逐项 SHA256（221 项）；目录级 `SHA256SUMS` 追加 task-15 四项（77 项）；`sha256sum -c` 全 OK |

> Task 11 的 `task-11-*` 证据与目录级 `SHA256SUMS` 的既有登记行保持原样（其哈希不因本任务改变）；
> 本任务新增文件同时登记在 `task-13-SHA256SUMS` 与目录级 `SHA256SUMS`（后者追加 4 项，共 77 项）。
