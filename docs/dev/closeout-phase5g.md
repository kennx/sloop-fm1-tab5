# 阶段 5G 收口报告：全局文本垂直居中

- 日期：2026-12-11
- 分支：`feat/phase5g`（从 `dev` 拉出；**不合 `main`，也不合 `dev`**——合回 `dev` 由主控评审后执行）
- 规格：`docs/superpowers/specs/2026-12-11-phase5g-ui-text-vcenter-design.md`
- 计划：`docs/superpowers/plans/2026-12-11-5g-ui-text-vcenter.md`
- 关联 ADR：`docs/design/005-ui-architecture.md`（页面注册表/命中与布局同源）、
  `docs/design/008-param-pages.md`（懒建/est 预算）、`docs/design/018-shell-menu-single-page-scope.md`
  （72px 壳/页菜单/单页作用域）
- 最终固件源码：`9014caa`（`fix(components/sloop_ui): LVGL 页批 B 与多行块按行盒居中`）；
  其后 `68100bf` 只改门禁注册表（非固件）、`3a18620` 只入证据。本轮烧录由 `3a18620` 工作树构建
  （`firmware/` 与 `9014caa` 逐字节相同）。
- 证据：`docs/dev/verify/5-pg-20261211/`（Task 0 基线 + Task 22–25 分片 + 本 Task 26 全量；
  `SHA256SUMS` 校验；人眼清单 `human-checklist.md`）

## 1. 背景与范围

5F 把 15 页一次性挂到同一条 72px 壳下并统一换成 JetBrains Mono 三档位图字体。换字体后，
「盒子相同、文字高低不同」第一次一眼可见：手调 `pad_top` 与手调 `y+6/+7/+8/+18` 的页面整体偏上
（DSYN 16 个鼓垫偏上 32px），而本地 helper 里手抄过 `(h−line)/2` 的 LIVE/PATTERNS/SONG/RECORDER
几乎无偏差。**离群点就是没抄到的页。**

5G 是纯视觉基线：**不改页面结构、协议、命中、对象数或 LVGL 池**，只统一「文本块在给定矩形内按
行盒总高居中」这一条公式，并把 5F 的 15 页 + 菜单/两个对话框纳入像素门禁。

| 片 | 内容 | 结果 |
|---|---|---|
| 5G-1 审计工具 + 基线 | `scripts/ui-center-check.py`（112 条注册表 / 15 页 + 菜单）、5F 基线帧晋升、先红日志 | ✅ 机器侧（2026-12-11，`67563b8`/`27f9d5f`；基线 rc 1：49 FAIL，Task 23 收紧 1px 后 77 FAIL） |
| 5G-2 自绘原语统一 | `seq_draw_text()` 默认行盒居中 + `_top/_area/_area_top`、`theme.h` 的 `ui_text_pad_top[_n]()`、6 个本地 helper 收敛、壳/菜单 | ✅ 机器侧（`eac0696`；LIVE 全帧 diff `None`，PATTERNS/RECORDER 逐框同 5F） |
| 5G-3 SEQ 逐盒 | 控制条/工具条/lane 名/步号表头/卷帘 + Store 与步编辑两个对话框 | ✅ 机器侧（Task 1 已覆盖，Task 23 真机复核；门禁 seq 22/22，对话框 10 盒最大 \|Δ\|=0） |
| 5G-4 LVGL 页批 A/B | MIXER/SOUND/TOOLS/SYSTEM/FM6P/DEVICE + PRESETS/SAMPLE/DSYN/PROJECTS + 文本模态/壳/菜单复核 | ✅ 机器侧（`9c8fb73`、`9014caa`，登记校正 `1ed1714`/`68100bf`；`--require-all` 112/112 PASS） |
| 5G-5 全量收口 | 构建/烧录/启动、16 场景、矩阵、182 自检 ×2、heap、描述符、14 项 host、工具门禁、`UI MEM`、文档与证据 | ✅ 机器侧（本文；人眼清单待操作员） |

阶段结束形态：**一条公式**（`y_off=(box_h−lines×line_height)/2`，下限 0）覆盖自绘与 LVGL 两条路径；
**112 个门禁框 / 16 页 0 FAIL**；15 页 + 菜单最终帧、矩阵、16 场景、自检证据入库；**无产品行为变化**。

## 2. 根因与决策（D1–D8）

三条代码路径同时产生偏差：

1. **自绘原语顶部绘制**：`seq_draw_text()`（`page_seq_roll.c:67`）把整盒 `h` 交给 `lv_draw_label`，
   LVGL 从区域顶部开始画，不做垂直居中——SEQ 控制条/工具条/lane 名/表头、两个对话框全部偏高。
2. **6 个本地单行 helper**：LIVE/PATTERNS/RECORDER/SAMPLE/SONG 与壳/菜单各自手抄
   `(h−line)/2`；抄到的页正确，新页/新控件继续漂移。
3. **LVGL `pad_top` 魔法数**：MIXER/SYSTEM/TOOLS/PRESETS/SAMPLE/DSYN 的固定尺寸 label 用常量
   `pad_top`，与字体行高脱钩。

| # | 决策 | 落实 |
|---|---|---|
| D1 | 唯一定义：`y_off=(box_h−lines×line_height)/2`，多行取 `lv_text_get_size().y`，整数向下取整 | `seq_draw_text`/`ui_text_pad_top` 同一公式；门禁按字体表推导期望 |
| D2 | `seq_draw_text()` 默认居中；新增 `_top/_area/_area_top`，内部一份实现 | `page_seq_roll.{c,h}`；45 处调用点分类（`top-intent` 为空） |
| D3 | 6 个 helper 改传真实盒子（删 `(h−line)/2`、删 `h=line`） | LIVE/PATTERNS/RECORDER/SAMPLE/SONG/壳/菜单；单行输出逐像素不变 |
| D4 | `ui_text_pad_top[_n]()` 替代固定盒 `pad_top` | `theme.h`；MIXER/SYSTEM/TOOLS/PRESETS/SAMPLE/DSYN/文本模态 |
| D5 | 多行/对话框改真实盒子+统一居中 | PRESETS 两行卡、SAMPLE 204×60、SONG 两行卡、DSYN 鼓垫、两个 SEQ 对话框 |
| D6 | 范围 = 15 注册页 + 72px 壳 + ⋮ 菜单 + 两个对话框；非文本绘制不动 | 15 页注册表 + `menu`；未扩围 |
| D7 | 门禁注册表驱动，期望由字体表推导，±1px；`--selftest` 离线 | `scripts/ui-center-check.py`（112 条，8 例自测） |
| D8 | 证据与收口：基线先红 → 全绿 + 矩阵 + 16 场景 + 自检；人眼另列 | 本报告 §3–§5；`human-checklist.md` |

## 3. 提交链（5G）

```
67563b8 docs(docs): 5G 文本垂直居中规格与实施计划
27f9d5f test(scripts): 新增文本垂直居中像素门禁与 5G 基线
eac0696 refactor(components/sloop_ui): 统一自绘文本为行盒居中
85de07b docs(docs): 记录 5G Task 1 自绘居中验收口径
1d0048d test(scripts): 修正居中门禁的降部判定与表头注册项
030db76 test(scripts): 收紧居中门禁期望容差
9b811a8 fix(scripts): 修正居中后的 SEQ 注入锚点与空步候选
36f474c docs(docs): 回填 5G Task 2 SEQ 居中验收
9c8fb73 fix(components/sloop_ui): LVGL 页批 A 文本按行盒居中
1ed1714 fix(scripts): 校正居中门禁两处字体登记
6bb3b6f docs(docs): 回填 5G Task 3 LVGL 页批 A 居中验收
9014caa fix(components/sloop_ui): LVGL 页批 B 与多行块按行盒居中   ← 最终固件
68100bf fix(scripts): 校正居中门禁的 SONG 卡字体与 DSYN 头部登记
3a18620 docs(docs): 回填 5G Task 4 LVGL 页批 B 居中验收
```

> 本 Task 26 的文档与证据提交追加在末尾；不改变固件。
> `1d0048d`/`030db76` 是**门禁自身**的修正（降部判定、容差 2→1px），不是放宽：
> 容差从 2px 收紧到 1px，基线 FAIL 由 49 变为 77；`1ed1714`/`68100bf` 是把字体登记改成
> 控件真实字体（SYSTEM `OFF`=jbmono_20、SOUND `±`=jbmono_28、SONG 卡=jbmono_20），
> 未删条目、未改坐标。

## 4. 逐页结果（门禁 112 框）

| 页 | 框数 | 5F 基线 FAIL（TOL 1px） | 5G 最终 | 本阶段改动 |
|---|---:|---:|---:|---|
| seq | 22 | 20 | 22/22 PASS | `seq_draw_text` 居中；控制条/工具/表头/lane 传真盒 |
| live | 5 | 0 | 5/5 PASS | helper 改传真盒（单行输出不变） |
| patterns | 5 | 0 | 5/5 PASS | 同上 |
| recorder | 3 | 0 | 3/3 PASS | 同上 |
| mixer | 12 | 12 | 12/12 PASS | 12 个按钮 `pad_top` → `ui_text_pad_top(44, jbmono_14)` |
| sound | 8 | 8 | 8/8 PASS | `draw_text` 委托 `seq_draw_text_area`；`±` 用公式 |
| tools | 6 | 6 | 6/6 PASS | 3 大 chip `pad_top` + 内联 label 传真盒 |
| system | 3 | 1 | 3/3 PASS | 行/芯片 `pad_top` 用公式 |
| fm6p | 4 | 1 | 4/4 PASS | `draw_text` 委托；删 `y+6/+7` |
| device | 3 | 3 | 3/3 PASS | 行盒 36px；按钮整盒 |
| presets | 5 | 2 | 5/5 PASS | 两行卡 `pad_top_n(72,·,2)=20`；按钮公式 |
| sample | 8 | 4 | 8/8 PASS | 4 张 204×60 卡两行块居中；芯片行盒 |
| dsyn | 18 | 18 | 18/18 PASS | 16 鼓垫整垫盒；头部 `s_name/s_status` 公式 |
| projects | 3 | 0 | 3/3 PASS | 按钮公式；卡片为自由定位未动 |
| song | 4 | 2 | 4/4 PASS | 多行卡复核（Task 1 已居中） |
| menu | 3 | 0 | 3/3 PASS | 40px 行盒（Task 1） |
| **合计** | **112** | **77** | **112/112 PASS / 0 FAIL** | 阈值 1px，未删条目/未改坐标 |

两个 SEQ 对话框另作真机 10 盒复核（`task-23-*.png`，`task-23-seq-center.out`）：
标题/`SEND ALL`/`DISCARD`/`CANCEL`/`LENGTH`/`ACCENT`/lane 名/`ON` 的 top/bottom 与行盒期望
**最大 \|Δ\|=0**，故未再改固件。

## 5. 最终门禁（命令 → 结论 → 证据）

全部证据在 `docs/dev/verify/5-pg-20261211/`（Task 26 前缀 `task-26-*`；矩阵帧在 `final/`；
`SHA256SUMS` 覆盖本目录全部文件，`sha256sum -c` 全 OK）。

| 门禁 | 命令 | 结论 | 证据 |
|---|---|---|---|
| 构建（清理后 + 第二遍） | `scripts/build.sh --clean && scripts/build.sh` | rc 0 ×2；`warning:` **0/0**（首遍仅 §5.5 豁免的 kconfig 提示对） | `task-26-build-clean.log`、`task-26-build-2.log` |
| 烧录 | `scripts/flash.sh` | rc 0；**3× `Hash of data verified`**；app 2,408,784 B | `task-26-flash.log` |
| 启动 | esptool 硬复位 + 18 s | 无 fatal/abort/backtrace/panic；`main stack hwm=720`；`link=ready` proto 12 | `task-26-boot.{log,out}` |
| 16 条注入场景 | `scripts/inject/{live,mixer,nav,params,store,song,sequence,synth,sys,sound,device,sync,seq,step_edit,patterns,recorder}.sh` | **16/16 rc 0、0 FAIL**；`sync` 3 SKIP + `step_edit` ⑦ + `seq` ⑨a2 + `synth` defer 1，均既有口径；`sync` 前两轮 DI-96 失败证据保留、第 3 轮全绿 | `task-26-scen-*.{out,log}`（含 `sync-run{1,2}-fail`） |
| 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --out /tmp/5g-final` | rc 0；**36 PASS / 0 FAIL / 2 SKIP**（`recorder-no-link`/`device-no-link`，需拔 FM-1）；496 锚点；联系表 16；复位重试 0；每条目 `LIVEHASH 2B3FB20F` 不变 | `task-26-matrix.out`、`final/` |
| 居中门禁 | `python3 scripts/ui-center-check.py --require-all <状态对齐帧>` | **112 PASS / 0 FAIL / 16 页**（阈值 1px） | `task-26-gate-final.{out,json}`；原始矩阵目录的状态口径 FAIL 见 `task-26-gate-raw.out` 与 readme §12.3 |
| 设备自检 ×2 | `python3 scripts/device-selftest.py` | **182/182 ×2**；`identical=182 mismatch=0 health_fail=0 checks=7 deterministic=1` | `task-26-selftest-1.out` / `-2.out` |
| 内部堆泄漏 | `python3 scripts/selftest-heap.py` | PASS；run2 **−36B**（≤1,024），收尾 **66,915B**（≥61,440） | `task-26-heap.out` |
| 描述符抽样 | `python3 scripts/desc-check.py` | `passed=10/10 live=2/2 negative=7/7 PASS` | `task-26-desc.out` |
| 工具门禁 | `ui-center-check --selftest`、`font-metrics`、`gen-fonts --check`、`gen-theme-colors --check`、`screenshot_matrix --selftest`、`soak-selftest` | 全部 rc 0（8/8、22 label、3/3、7 档、38 条目、PASS） | `task-26-tool-*.log` |
| host 14 项 | `scripts/{host,seq,state,knob,sound,seq-notes,synth,media,sloop-rec,editor-proto,usb-fm1,fm1-ctrl,fm1-state,fm1-sync}-test.sh` | **14/14 rc 0** | `task-26-host-*.log` |
| `UI MEM` | `UI seq` → `UI MEM` | `registered=15`、`sum_est=99840`、`built=1` 不变；`pool_used=9920`、`pool_free=53408`、`pool_total=63328`、`SEQ delta=1220` ⇒ **base=8700B** | `task-26-uimem.out` |

场景计数：`live 400`、`mixer 302`、`nav 187`、`params 379`、`store 923`、`song 485`、
`sequence 537`、`synth 795`、`sys 364`、`sound 429`、`device 156`、`sync 258`、`seq 1315`、
`step_edit 382`、`patterns 88`、`recorder 108`（PASS 行；FAIL 0）。

## 6. 未闭合项

- **人眼目检**：`docs/dev/verify/5-pg-20261211/human-checklist.md`（27 条 `[人测]`）待操作员逐页确认；
  机器侧只做了像素门禁与抓帧抽检（`final/`、`task-23-*.png`、`task-25-text-input.png`）。
  **本文不主张人眼已通过。**
- **2 条 no-link SKIP**：`device-no-link` / `recorder-no-link` 需拔掉 FM-1 后补跑；SKIP 不是通过。
- **操作员项**：`step_edit` ⑦（FM-1 面板改一步的 `STEP_CHANGED`）；`sync` ⑦a/b/c（拧旋钮 push /
  拔线 / 重插）与 ⑩b/⑩c（section LOAD/STORE、有链停链）；`seq` ⑨a2 的本轮 SKIP 仅因轨 1 无空步。
- **DI-96（既有）**：`sync` run1 ⑩k 响应未匹配、run2 ⑩j `timed_out 0→1`。两轮所有还原断言通过、
  `LIVEHASH` 回入口；第 3 轮全绿。属既有 FM-1 请求瞬态，**非本阶段文本改动回归**；失败日志保留。
- **DI-117（既有）**：录音 + SD 写盘期间 LVGL 锁可被占 >1s。本轮 `recorder` 场景首轮即绿，
  矩阵 `recorder-recording` 未触发锁超时（复位重试 0），但 DI 本身未关闭。
- **矩阵 `seq-default (70,188)`**：任务书按 5F 基线帧预登记为「同像素即红」。本轮实测
  `(8,12,8)` = 期望 `panel`，**矩阵 PASS（0 FAIL）**；5F 基线帧该像素为 `(32,36,32)`（focused 列）。
  未改坐标、未放宽容差；若将来在 focused 列状态复现，按既有状态口径处理。
- **`base` 噪声**：`UI MEM base=8700B` 比 5F 收口 9,400B 低 700B（>128B）。`base` 由
  `pool_used − 页 delta` 派生，页 delta 本会话 1,220B（Task 24 1,192、Task 25 1,072–1,084，
  5F 自身 9,328–9,580），文本 API 不建对象、`est`/`registered` 未变 ⇒ 属池碎片/取整噪声，
  **不伪造、不调门限**。
- **范围外（不改）**：PROJECTS 卡片字母/详情为自由定位（非固定盒）；DSYN kit/Reset chip 与
  `page_dsyn.c:834` 保留 Montserrat 16 的手调 `pad_top`（理由见规格 §13）。

## 7. 范围外 DI（本阶段未新增，亦未关闭）

- **DI-96**：FM-1 请求偶发超时/回显不匹配（本轮 `sync` 两轮复现，均已保留证据）。
- **DI-117**：录音/SD 写盘期间 LVGL 锁饥饿（本轮未触发，保持开放）。
- **DI-95**：长组尾部 RELOAD 的外源信用窗（本轮 `sync` 未复现）。
- 其余 DI 清单以 `docs/deferred-issues.md` 为准；本阶段只新增「base 池噪声」的说明，
  未登记新 DI（无跨会话风险）。

## 8. 分支状态

`feat/phase5g` 已推送；本报告与证据提交在 `feat/phase5g` 上。**不执行 `git merge`、不切 `dev`**；
`dev → main` 继续顺延（用户 2026-11-24 决定）。合回 `dev` 由主控评审后执行。

## 9. 阶段 5 完成判据的落实

| 判据（`docs/design/002-port-roadmap.md` §7） | 5G 的落实 |
|---|---|
| §5.5 门禁全绿 | 构建 ×2、烧录、16 场景、矩阵、112 框像素门禁、182/182 ×2、heap、desc、14 host、6 工具均绿（§5） |
| 双向同步场景清单 | 16/16 rc 0；操作员段（`sync` ⑦/⑩b/⑩c、`step_edit` ⑦）仍为待办 |
| 音频采集可听 | 非 5G 范围；听感仍为人测项 |
| DI-1 删除 | 已在 5A 前完成（ADR-002） |
| 新界面对照人眼目检 | **未闭合**：`human-checklist.md` 27 条待操作员；机器侧 0 FAIL |
