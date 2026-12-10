# 阶段 5F 收口报告：新壳 + 页菜单 + 单页作用域 + 主题 + 字体

- 日期：2026-12-10
- 分支：`feat/phase5f`（从 `dev` 拉出；**不合 `main`**）
- 规格：`docs/superpowers/specs/2026-12-10-phase5f-shell-theme-font-design.md`
- 计划：`docs/superpowers/plans/2026-12-10-5f-shell-theme-font.md`
- ADR：`docs/design/018-shell-menu-single-page-scope.md`（壳/菜单/单页作用域，含 5F-1 实测回填）
- 最终固件：`976337c`（`refactor(components/sloop_ui): 15 页页眉去重与对齐`；其后
  `4aca191` 只改 `scripts/inject/inject.py` 的锚点，`02c8808` 只入证据）
- 证据：
  - 5F-1 壳/导航/soak/矩阵：`docs/dev/verify/5-pf-20261210/`
  - 5F-2 主题：`docs/dev/verify/5-pf2-20261210/`
  - 5F-3 字体：`docs/dev/verify/5-pf3-20261210/`
  - 5F-4 全量门禁：`docs/dev/verify/5-pf4-20261210/`
  - 总索引：`docs/dev/verify/5-pf-closeout-20261210/readme.md`
  - 人眼目检清单：`docs/dev/verify/5-pf4-20261210/human-checklist.md`

## 1. 范围与完成情况

5F 把 5A–5E 已重建的 15 页外壳、主题与字体一次性换成 Sloop Go 的默认外观，**不改 15 页
布局与坐标**：

| 片 | 内容 | 结果 |
|---|---|---|
| 5F-1 | 单条 72px 壳、⋮ 页菜单、单页作用域、`ui_menu.h` 页序表、`UI MENU`、删除 `UI TAB/SUB`、`UI MEM` 新口径；`nav`/`soak`/矩阵/`inject.py` 导航面改写 | ✅ 机器侧（`5-pf-20261210/`） |
| 5F-2 | SLOOP GO 深/浅两档 + 5 个旧档（palette 0..6，默认 5）、探针色与 `theme_derive.h` 同源（`gen-theme-colors.py`）、主题往返 | ✅ 机器侧（`5-pf2-20261210/`） |
| 5F-3 | JetBrains Mono 三档位图字体（14/20/28）入库、159 处字体使用点替换、`gen-fonts.sh --check`、`font-metrics.py` 文本宽度门禁 | ✅ 机器侧（`5-pf3-20261210/`） |
| 5F-4 | 15 页页眉审计/去重/状态右贴、全量截图矩阵 ×2、16 场景复跑、自检/堆/描述符、字体工具复核 | ✅ 机器侧（`5-pf4-20261210/`） |
| 5F-5 | 文档同步、ADR-018 实测回填、收口报告、人眼清单、证据总索引 | ✅ 本文 |

阶段结束形态：**15 页 / 单页作用域 / 1 条 72px 壳 / 7 档 palette（默认 SLOOP GO 深色）/
JetBrains Mono 三档**；`UI TAB/SUB` 已删除，`UI MENU` 与 `UI MEM` 单页口径生效。

## 2. 提交链（5F 主体）

```
352568f feat(components/sloop_ui): 5F 页序表统一菜单与 TAB 顺序
a787634 feat(components/sloop_ui): 用 72px 壳替换两行页签条
d639e28 feat(components/sloop_ui): 单对象页菜单与 UI MENU 注入面
415702d fix(components/sloop_ui): 菜单面板右移，保留 ⋮ 可关
65d8dbc refactor(components/sloop_ui): 生命周期改单页作用域并移除组 API
1464848 fix(firmware): 收口单页作用域评审的 TAB/SUB 令牌与 FORCEFAIL 回收
2bf2802 docs(components/sloop_ui): 修正 UI MEM 行序与单页作用域口径
e80917e test(components/sloop_ui): 校正单页作用域用例标题
21eac32 docs(docs): 压缩 AGENTS 命令表守住 32KB 门禁
7fb5f72 test(scripts): 导航注入面改为壳与页菜单
0a5a380 test(scripts): soak 与截屏矩阵改为壳与单页作用域
fae8426 test(docs/dev): 5F-1 壳与导航门禁证据
efdce2a feat(components/sloop_ui): 新增 SLOOP GO 深浅调色板与默认值
fe4309b test(scripts): 像素探针改由主题表生成
3dff821 test(scripts): mixer 与 sound 的 UI MEM 断言改单页口径
a44ddf3 test(scripts): 全部场景的 UI MEM 断言改单页口径
4fce26e test(scripts): 补齐最后四处菜单导航断言
dcd9eb5 docs(docs/dev/reference): 同步 device/song 场景的菜单导航描述
5cc551d test(docs/dev): 5F-2 主题门禁证据
e06ebb2 feat(components/sloop_ui): 引入 JetBrains Mono 三档位图字体
f13ef20 feat(components/sloop_ui): 全量替换等宽字体并加文本度量门禁
a41ba02 test(scripts): 矩阵补关键文本锚点
be6dc22 test(scripts): 校准字体度量后的矩阵锚点
3562ffe fix(scripts): 矩阵录音态 QUIESCE 锁超时改只读重发
10acc17 test(docs/dev): 5F-3 字体门禁证据
976337c refactor(components/sloop_ui): 15 页页眉去重与对齐   ← 最终固件
4aca191 fix(scripts): 重定 5F 字体/主题换基后的注入锚点
02c8808 test(docs/dev): 5F-4 视觉与交互门禁
```

> 5F-5 的文档提交在本次收口后追加；不改变固件。

## 3. 机器门禁结果（最终固件 `976337c`）

全部证据在 `docs/dev/verify/5-pf4-20261210/`（`task-13-readme.md` 为门禁索引，
`task-13-SHA256SUMS` 为 221 项校验和，目录级 `SHA256SUMS` 为 77 项）。

### 3.1 构建 / 烧录 / 启动

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 构建（清理后） | `scripts/build.sh --clean` | rc 0，`warning:` 0；仅 §5.5 已豁免的 kconfig CMake 提示对 | `task-13-build-clean.log` |
| 构建（第二遍） | `scripts/build.sh` | rc 0，`warning:` 0，无 CMake 提示 | `task-13-build.log` |
| 烧录 | `scripts/flash.sh` | rc 0，3× `Hash of data verified.`（bootloader / partition-table / app；app 2,411,360 B） | `task-13-flash.log` |
| 启动日志 | esptool 硬复位 + 35 s 捕获 | 8,394 B；`fatal`/`abort`/`backtrace`/`Guru Meditation`/`panic` 各 0；`main stack hwm=720`（≥512） | `task-13-boot.log` / `.out` |

### 3.2 设备场景与矩阵

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 16 条注入场景 | `scripts/inject/{nav,mixer,sound,seq,live,song,patterns,synth,params,store,device,sync,sequence,recorder,sys,step_edit}.sh` | **16/16 rc 0、0 FAIL**；`sync` 255 PASS + 3 WARN/3 操作员待办，`step_edit` 379 PASS + 1 操作员待办，`synth` 798 PASS + 1 个 spec 明示 defer SKIP | `task-13-<场景>.{out,log}` |
| 截屏矩阵（第 1 轮） | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out …/task-12-matrix-run1` | rc 0；**36 PASS / 0 FAIL / 2 SKIP / 496 锚点 / 1,001 PASS 行**、PNG 36/38、联系表 16、复位重试 0；每条目后 `LIVEHASH 2B3FB20F` 不变、起点还原 | `task-12-matrix-run1.out` + 目录 |
| 截屏矩阵（第 2 轮） | 同上 → `task-12-matrix-run2` | 与第 1 轮逐项相同；`LIVEHASH 2B3FB20F` 稳定 | `task-12-matrix-run2.out` + 目录 |
| 单页全矩阵 | `nav.sh` ⑩ | **210/210** 有序对（15×14）；`presets↔fm6p` 峰值 `pool_free` 38,528B，实测最坏对 `projects→presets` 34,096B（门限 4,096B） | `task-13-nav.out` / `.log` |

场景计数：`nav 192`、`mixer 307`、`sound 428`、`seq 1,319`、`live 401`、`song 490`、
`patterns 83`、`synth 798`、`params 384`、`store 928`、`device 155`、`sync 255`、
`sequence 542`、`recorder 107`、`sys 367`、`step_edit 379`；各 `.log` 为原始串口回显，
`.out` 为 stdout。全部 `LIVEHASH` 入口==出口。

### 3.3 自检、堆、描述符与工具

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 设备自检 ×2 | `python3 scripts/device-selftest.py` | 182/182 ×2；`identical=182 mismatch=0 health_fail=0 checks=7 deterministic=1` | `task-13-selftest-1.out` / `-2.out` |
| 内部堆泄漏 | `python3 scripts/selftest-heap.py` | run1 −268B、run2 −36B（≤1,024B）；收尾 66,915B（≥61,440） | `task-13-heap.out` |
| 描述符抽样 | `python3 scripts/desc-check.py` | `passed=10/10 live=2/2 negative=7/7 result=PASS` | `task-13-desc.out` |
| 字体度量 | `python3 scripts/font-metrics.py` | rc 0；`labels=22 FAIL=0` | `task-13-tool-font-metrics.out` |
| 字体逐字节 | `scripts/gen-fonts.sh --check` | rc 0；`FONTS CHECK OK（3/3）`（14：38,348B / 20：57,740B / 28：97,212B） | `task-13-tool-gen-fonts.out` |
| 主题色同源 | `python3 scripts/gen-theme-colors.py --check` | rc 0；7 档与 `theme_derive.h` 一致 | `5-pf3-20261210/task-10-tool-gen-theme-colors.out` |
| host 14 项 | `scripts/{host,seq,state,knob,sound,seq-notes,synth,media,sloop-rec,editor-proto,usb-fm1,fm1-ctrl,fm1-state,fm1-sync}-test.sh` | 5F-3 全量：14 项 rc 0（golden 182、state 72、knob 37+view 2、sound 4、seq-notes 27、media 63、editor-proto 34、usb-fm1 7+14、fm1-ctrl 22、fm1-state 48、fm1-sync 45） | `5-pf3-20261210/task-10-host-*.log` |

### 3.4 主题与 soak

| 门禁 | 命令/读数 | 结论 | 证据 |
|---|---|---|---|
| 主题往返 | `STORE SETTINGS INFO` → palette 5/6/4 + `UI system` + `SCR` ×3 → 还原 + `SAVE` → 硬复位 → 读回 | 入口 `palette=5 theme_on=0` → 深/浅/MONO 三张 → 复位读回 `palette=5 theme_on=0 dirty=0` | `5-pf2-20261210/task-7-theme.{out,log,png}` |
| 15 min soak（5F-1） | `soak.py PORT --duration 300 --interval 60` | rc 0；6 采样 / 1,405 PASS / 0 FAIL；`internal_min` **62,624B**（≥61,440）、`xrun=0`、`duty_window` ≤32.36%、池往返 Δ−12B / 单次 −40B | `5-pf-20261210/task-4-soak-pass.{log,summary.txt}` |
| 30 min 阶段 soak | `soak.py PORT --duration 1800 --interval 60 --save-window 900` | rc 0；16 采样 / 1,801 s / 0 FAIL；`internal_min` **62,624 B**（≥61,440）、`internal_free` 66,471→66,471 B、`xrun` 窗口增量 **0**、`duty_window` ≤**17.94%**、池往返 Δ+4 B / 单次 −48 B（含菜单开合 ×3） | `task-15-soak-1800.{log,summary.txt}` |

## 4. 与规格的偏差 / 过程红项

1. **首轮 5 场景红 = 锚点/脚本漂移，不是固件回归**：`seq` 5 条（`jbmono` 笔画变细 +
   旧轨色字面量）、`params` 2 条（`jbmono`）、`nav` 1 条（■ 从 montserrat_20 换 16）、
   `mixer` 1 条（"64" 墨量）、`sync` 1 条（DI-95 `loads 7→10`）。处置：阈值按存在性
   重新标定、硬编码色改由主题表派生；**没有删除或放宽断言**；修脚本后 16/16 绿。
   修复提交 `4aca191`。
2. **`sync` 首轮 `loads 7→10`**：DI-95 已知抖动（长组尾部 RELOAD 超出自源信用窗，
   按外源多读一次，失败方向安全）；复跑 `7→7` PASS，失败证据保留。
3. **`step_edit` 第二轮 1 FAIL**：DI-96 ②（单条写回执超时，重试成功）`timed_out +1`；
   最终轮 `+0` 全绿，失败证据保留。
4. **矩阵 2 条 SKIP**：`device-no-link` / `recorder-no-link` 需**拔掉 FM-1**；本轮 FM-1
   在链，SKIP **不是通过**。
5. **soak 口径**：5F-1 的 300s soak 与本次 1800s 阶段 soak（Task 15 Step 4）均已通过；
   两者是同一 `976337c` 固件源码（补跑时 HEAD 仅多文档提交，重烧 App version `c3ae335`），
   判据未改。
6. **ADR-018 两项对象 delta（2026-12-11 修正闭环）**：5F-1 Task 1/2 未留对象自身的开合读数，
   不推测回填。壳沿用可复算的替代口径：替换前后 `base` 由 11,624B（ADR-005 两行页签）降至
   9,400B，**净降 −2,224B**；菜单以 Task 18 的 50 次开合实测补齐：首末 `UI MEM.pool_free`
   52,332B → 52,332B（总差 **0B**，逐次净下降 0B）。ADR-018 与本报告已统一为同一口径
   （证据 `5-pf4-20261210/task-18-menu50.{log,txt}`）。
7. **「72 对」旧口径**：现行 15 页是 15×14 = **210** 有序对；任务单里的 72 对是旧页数
   口径，证据以 210/210 为准。

## 5. 未闭合项（外部门禁 / 操作员 / DI）

- **人眼目检**：`docs/dev/verify/5-pf4-20261210/human-checklist.md` 逐条待用户执行；
  机器侧只做了抽帧目检（`nav-09-playing`、`params` REC 标题、`seq` 卷帘预览/框选、
  5F-2 三张主题帧、5F-4 15 页页眉帧）。
- **2 条 no-link SKIP**：拔掉 FM-1 后 `--pages device` / `--pages recorder` 补跑。
- **操作员项**：`step_edit` ⑦ `STEP_CHANGED`（FM-1 面板改一步）；`sync` ⑦a/b/c
  （拧旋钮 push / 拔线 / 重插）、section LOAD/STORE、有链停链/提交。
- **30 min 阶段 soak**：已补跑 1800 s 并通过（Task 15 Step 4；读数见 §3.4，
  证据 `task-15-soak-1800.{log,summary.txt}`）。
- **DI-96 ②**：单条 FM-1 请求偶发 400ms 超时仍未定位；harness 只读重发已缓解。
- **DI-117**：录音 + SD 写盘期间 LVGL 锁可被占 >1s（`UI QUIESCE on` 偶发
  `lock_timeout`；矩阵/`rec_page_take` 已有界只读重发，断言未放宽）。
- **ADR-018 对象 delta**：已闭环（2026-12-11）。壳未单独采样，替代读数为 `base` 净降 −2,224B
  （11,624 → 9,400）；菜单 50 次开合首末 `pool_free` 差 0B（Task 18 实测）。
- **DI-81 已关闭并从 `deferred-issues.md` 删除**：5F 壳主状态行显示
  `FM1 READY v12 • LOCAL/COMPANION`，Sound/Mixer 等页不再缺模式标识。

## 6. 阶段 5 完成判据的落实

| 判据（`docs/design/002-port-roadmap.md` §7） | 落实 |
|---|---|
| 1. §5.5「联动协议」门禁全绿 | 5A/5C 已过；5F 全程 `link=ready`、proto 12，但 `fm1-smoke.py PORT` 未在 5F 重跑（无新协议改动） |
| 2. 双向同步场景清单全过 | 16 条注入场景 16/16 rc 0、0 FAIL；`sync` 的 section/chain 与拔插为操作员待办 |
| 3. 音频采集可听 | 5E Recorder 已落地；听感仍是人测项 |
| 4. DI-1 条目删除（ADR-002） | 已删除/落档（5A 前） |
| 5. 新界面对照 Sloop Go 人眼目检 | **未闭合**：见 `human-checklist.md`（`[人测]` 条目） |

## 7. 分支状态

`feat/phase5f` 已完成机器侧收口；**dev → main 仍不合**（用户 2026-11-24 的决定，阶段 5
同样顺延）。本报告不主张 `main` 可合并，只主张 5F 机器侧门禁与文档一致。
