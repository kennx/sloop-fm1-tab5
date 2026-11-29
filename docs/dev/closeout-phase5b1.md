# 阶段 5B-1（Sound 单轨仪表盘）收口报告

> 分支 `feat/phase5b`（**未合 `dev` / `main`**，合并由编排执行）。受测固件 **`4991421`**（终审修复波后的最终固件），
> 脚本 `fe91f37`（runner 级 LIVEHASH 门禁 + chip 行 X 回归）。设备 Tab5 `/dev/ttyACM0`，ESP-IDF 5.5.5，target `esp32p4`。
> **状态：机器侧完成（2026-11-29）。** 主机门禁（clean 构建、八项 host、四项离线自测）、十一条注入场景、全量截屏矩阵、
> 182/182 两次全量自检、30 分钟 soak 全部通过；**三项外部门禁仍未闭合**：① 截屏人眼目检（本项目至今没有任何人工目检），
> ② 手指触摸 / 拖动滚动的真机验证（TAP 与 `UI SOUND KNOB` 都不能产生连续指针事件），③ FM-1 已接冒烟——本次跑到
> 步骤 5 停在操作员提示（见 §6）。5B-2（Mixer）与 5B-3（Device）未开工。
> 证据：`docs/dev/verify/5-pb1-2026-11-26/`（`readme.md` §24 为最终固件的门禁表，`SHA256SUMS` 覆盖全目录）与
> `docs/dev/verification-log.md`。

## 1. 做成了什么

把 SOUND 参数页从「8 个引擎旋钮 + chip 子页」换成 Sloop Go 式的**单轨编辑仪表盘**：一页滚动看尽并编辑选中轨的全部参数，
页眉按轨/引擎/预置（鼓轨为 kit）切换，MOD / SCALE / VOICE / GLOBAL / FX 五张参数页随之退役。

| 任务 | 产出 |
|---|---|
| Task 0 | 文档前置：路线图与阶段 5 总设计改为「页面先行、外壳收尾」（5F 在 5E 之后）；ADR-008 文末新增 Sound 仪表盘预算节 |
| Task 1 | `sound_layout.{h,c}`：13 张卡片的**纯数据成员表**（X 宏，109 个成员）+ 两列 staggered 布局、扁平焦点移动、环带命中；host 测试 `sound-test.sh`（4 例） |
| Task 2 | 页面骨架挂在参数页框架的新特征位 `PARAM_FEAT_DASHBOARD`；5B-0 真机原型测量（池 delta 6,808B、build 11ms、SEQ→SOUND 13,456B），据此把 SOUND est 由 12,288 校准为 **8,704**（ADR-008 §5 规则，两级退路都没用上） |
| Task 3 | 真槽：按上下文（选中轨 / 引擎 / `P_ITYPE` / `P_ESYNC` / `p[P_E0..P_E7]`）解析存在位图，存在的槽显示值、鼓轨按 `drum_ok` 锁定、环带内拖动经状态层 `CMD_SET_PARAM/CMD_SET_GLOBAL` 改值；console `UI SOUND CARD\|SCROLL\|STATS\|KNOB` 与 `TAP` 回显 |
| Task 4 | 键盘焦点（←/→ 扁平序、↑/↓ 调值、ENTER +1、折叠卡跳过、自动滚动可见）、页级 ± 细调、页眉选轨条（4 格）、卡片折叠、ZOOM 读数行 |
| Task 5 | core 只读名字 API：`sloop_core_nengines/engine_name/npresets/preset_name` 与鼓 kit 同名两函数（`synth-test.sh` 覆盖） |
| Task 6 | 选择器：引擎 chip 行 + 预置名列表 + 鼓 kit 列表（按需创建、临时 ≤4KB）；键盘 ↑/↓/←/→/ENTER/ESC；`TAP` 与 `UI SOUND PICK`；R16 预览语义（预览不改变量，ENTER 才落） |
| Task 7 | 退役五张参数页（MOD/SCALE/VOICE/GLOBAL/FX），页表 13 页 / 9 组（`registered=13`、`sum_est=118,784`、EDIT = 8,704、MIX = 3,584），`knob_test` 页表钉值同步；**TRACKS 页留到 5B-2** |
| Task 8 | `sound.sh` / `run_sound` 注入场景（六态 + 逐引擎槽数 + 逐槽标签 + 拖动 + 折叠 + 键盘 + 选择器 + 银行行 + 池读数）；六态截屏矩阵条目 |
| Task 9 | 收口回归与证据：终审修复波（选择器注入 X、上下文发布顺序 / 焦点 NONE / 焦点弧色、runner 级 LIVEHASH 门禁）、全矩阵、最终 soak、本报告 |

合计：13 张卡片 / ANALOG 109 槽（12 引擎实测 `109,107,107,108,106,108,108,108,108,108,108,108`，鼓轨 101）；场景与 harness 硬化
（公共 runner 入口==出口 LIVEHASH 门禁、快照括号、matrix 假 PASS 修复、nav 可逆 TAP）。

## 2. 门禁矩阵（门禁 → 命令 → 证据 → 结论）

最终固件 `4991421` 上的一轮；完整逐项表（含读数与日志行号）见 `docs/dev/verify/5-pb1-2026-11-26/readme.md` §24 与 §21–23。

| 门禁 | 命令 | 证据 | 结论 |
|---|---|---|---|
| 固件代码（构建） | `scripts/build.sh --clean` → `build.sh` ×2 | `task-9-build.log`（clean 全量，leg A）；`task-9-fix4-build-{1,2}.log` | ✅ 两遍 rc=0、第二遍 0 编译警告（第一遍只有 §5.5 豁免的 CMake/kconfig 提示对） |
| 固件代码（烧录 + 启动） | `scripts/flash.sh` + esptool 硬复位抓串口 | `task-9-fix4-flash.log`、`task-9-fix4-boot.log` | ✅ `Hash of data verified` ×3；`App version: 4991421`；fatal / abort / backtrace / panic 0 |
| host 单测（8 项） | `scripts/{host,state,knob,sound,seq,synth,editor-proto,usb-fm1}-test.sh` | `task-9-fix4-*-test.log` | ✅ 全部 rc=0（golden 182 例 0 变化、state 46/0、knob 16/0、sound 4/0、seq/synth/editor-proto/usb-fm1 全过） |
| 离线自测（4 项） | `soak-selftest.py`、`screenshot.py --selftest`、`screenshot_matrix.py --selftest`、`snapshot-selftest.py` | `task-9-fix4-*-selftest.log` | ✅ 全部 rc=0 |
| 十一条注入场景 | `bash scripts/inject/<name>.sh /dev/ttyACM0` | 每个场景 `task-9-fix4-<name>-{stdout,transcript}.log` | ✅ 全部 rc=0、**0 FAIL**、runner 级入口==出口 `F31869BB`（§3 表） |
| 全量截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | `task-9-fix4-matrix-*.log`、`matrix.csv`、`task-9-fix4-sound-*.png`、`task-9-fix4-sheet-*.png` | ✅ `PNG 24/24 张；锚点 123 个；截屏复位重试 0 次`、10 张联系表、起终点 `F31869BB`、AUTO 回 on |
| 设备自检 | `python3 scripts/device-selftest.py` | （终审修复波内置于 `selftest-heap` 两次全量；FM-1 已接的单独一轮见 §3） | ✅ 182/182 |
| 设备自检堆 | `python3 scripts/selftest-heap.py` | `task-9-fix4-selftest-heap.log` | ✅ rc=0、两次 182/182、Δ260 / Δ44（≤1,024）、`internal_min=75,660`（≥61,440） |
| 阶段收口 soak | 硬复位 + 30s → `soak.py --duration 1800 --interval 60` | `task-9-soak3-{stdout,summary,transcript}.txt/log` | ✅ **PASS**：1801s / 31 采样 / 150 轮、`xrun=0`、窗口化占空比最大 14.02%（≤18.88%）、无 panic/WDT、起终点 `F31869BB` |
| 联动协议冒烟（FM-1 已接） | `python3 scripts/fm1-smoke.py /dev/ttyACM0` | `task-9-fm1-smoke-{stdout,transcript}.log` | ⚠️ **未完成**：步骤 1–4 PASS，步骤 5 停在「请在 FM-1 上拧一个声音参数旋钮」60s 超时（`FM1 SMOKE FAIL 4/7`）——外部门禁，见 §6 |
| 设备自检（FM-1 已接） | `device-selftest.py` / `selftest-heap.py` | `task-9-fm1-selftest*.log`、`-rc.txt` | ✅ 182/182（rc=0）；堆 rc=0：Δ260 / Δ44、`internal_min=75,136B` |
| 入口还原 | 复位后读 `STORE LIVEHASH` / `STORE STATS` / `ENG MEM` | `task-9-fm1-final.txt` | ✅ 见 §3、§8 |

## 3. 关键读数

| 项 | 读数 | 口径 / 出处 |
|---|---|---|
| SOUND est | **8,704B**（512 对齐，开工估算 12,288 校准） | ADR-008 §5；`UI MEM page id=6 … est=8704` |
| SOUND 首建池 delta | **6,576–7,308B**（build 9–12ms） | 场景 ②/⑪、`task-9-fix4-sound-stdout.log` |
| SEQ（STEP+TRANSPORT 全建）→ SOUND 过渡 | `池剩余=12,812B`（≥4,096；Task 8 时 12,852B） | `task-9-fix4-sound-stdout.log` ⑪ |
| SOUND↔STEP 往返 ×10 | `pool_free 42076 → 42056`（Δ−20B，\|Δ\| ≤128B） | 同上 |
| 有序对（nav 全矩阵） | 72 组对 / 104 目标页全部 ≥4,096，最紧 SEQ→FILE 6,412B | `task-7-nav-stdout.log` |
| 页表 | 13 页 / 9 组、`sum_est=118,784`、EDIT 8,704、MIX 3,584、`registered=13` | `task-7-ui-mem.txt`、Task 7 门禁 |
| 槽数 | ANALOG **109**；其它合成 107/108（LOFI、VOICE、TRIO、WHEEL、GRAIN、FM6、PHYS、NOISE = 108；DIGITAL、PHASE = 107）；SAMPLE 106；鼓轨 101 | `sound` 场景 ③ 完整元组 |
| 内部堆 | `internal_min=75,660B`（≥61,440）；soak 期间 75,280B；`internal_free` 76,635→76,399B | `task-9-fix4-selftest-heap.log`、soak3 |
| 截屏矩阵 | **24 条目 / 13 页 / 123 锚点 / 10 联系表 / 0 重试** | `task-9-fix4-matrix-stdout.log` |
| 十一条场景 | **5,117 PASS / 0 FAIL**，全部入口==出口（见下表） | `task-9-fix4-*-stdout.log` |
| 渲染占空比 | 窗口化最大 **14.02%**（上限 18.88%，累计末值 13.96%） | soak3（窗口化口径见 DI-63） |
| FM-1 已接自检 | `device-selftest` 182/182（rc=0）；`selftest-heap` Δ260 / Δ44、`internal_min=75,136B`（收尾 free 75,987B） | `task-9-fm1-selftest*.log` |

| 场景 | PASS/FAIL | 入口 → 出口 LIVEHASH |
|---|---:|---|
| sound | 425 / 0 | `F31869BB → F31869BB`（⑧ 含选择器 chip 行 X 回归两轮：`ENG SNAP (0,0)→(1,0)`） |
| nav | 534 / 0 | `F31869BB → F31869BB` |
| params | 397 / 0 | `F31869BB → F31869BB` |
| store | 932 / 0 | `F31869BB → F31869BB`（见 §5 的定点限制） |
| song | 354 / 0 | `F31869BB → F31869BB` |
| sys | 355 / 0 | `F31869BB → F31869BB` |
| tracks | 88 / 0 | `F31869BB → F31869BB` |
| sequence | 568 / 0 | `F31869BB → F31869BB` |
| synth | 815 / 0 | `F31869BB → F31869BB` |
| step_edit | 331 / 0 | `F31869BB → F31869BB` |
| transport | 318 / 0 | `F31869BB → F31869BB` |

## 4. 偏差、裁决与修过的硬伤

1. **est 校准**：SOUND 12,288 → 8,704（ADR-008 §5：实测 + 10–26%、512 对齐）。起因是 Task 2 的 EDIT→STEP 账面断言在
   五页退役前超 1,056B；**没有放宽断言、没有提前退役页面**，只按规则重校准 est（主控裁决，readme §5）。
2. **五张参数页在 5B-1 退役**（比「与 Mixer 一起退役」的直觉更早）：spec §5.6 本就列在 5B-1；TRACKS 页保留到 5B-2。
3. **选择器 chip 行进化为横向滚动**：12 个引擎名一行放不下；手指横向滚动**没有真机验证**（只能断言 TAP 与回显）。
4. **焦点值弧颜色**：spec D8 要求焦点槽值弧 = `UI_ACCENT`，实现里曾误用 `UI_TEXT_DIM`，终审修复 `4991421` 对齐；
   `task-3-pngcheck.py` 的旧断言（"BPM 弧 = 次级文本色"）已标为历史证据，现无专测锚点（DI-69）。
5. **终审修复波的三个固件缺陷**（都在 `4991421` 修掉，修复前有红证据）：
   - 选择器芯片行 TAP 注入把屏幕 X 与页内 X 混用（`061fa75`；修复前 `task-9-fix4-picker-x-red*` 实测「回显 hit 而引擎不变」）；
   - 槽上下文在 `resolve_slots()` 完成前发布（可能用旧槽状态写鼓轨锁定槽）、零存在槽焦点未置 NONE、焦点弧色（`4991421`）；
   - 场景 runner 本身不校验入口==出口 LIVEHASH（`fe91f37`，公共生命周期；store 的 DI-68 打印警告而不是静默通过）。
6. **harness 既有缺陷逐条修掉**（Task 9 的多轮）：`store`/`synth`/`sys`/`step_edit`/`transport` 的入口归一不还原、
   `nav`/`store` 的残余 LIVEHASH 漂移（根因是 `sequence` ⓪/⑨ 清 pattern 无快照，`4c1fcf8` 用诊断槽 D 括号修复、
   入口==出口 21124915 两轮复现）、`screenshot_matrix` 的启动 RebootLost 假 PASS、`nav` 空格/参数锁格的不可逆 TAP、
   `step_edit` 快照晚于选轨、`transport` 中途 LOAD 无身份守卫。**代价**：修复前 `sequence` 已清掉的原始 pattern
   （steps/locks/micro/fill）无快照可恢复——这是 Task 8 之前就累积的永久数据损失，已在 readme §21 与
   verification-log 如实记录，未伪造恢复。

## 5. 残余与延后项

| 编号 | 一句话 | 对 5B-1 结论的影响 |
|---|---|---|
| DI-63 | soak 占空比余量偏紧：起点工程未归一 + 5A 渲染均值 +3.4% 待定位（累计均值启动瞬态已由窗口化口径解决） | 不影响（窗口化后 14.02% ≤ 18.88%）；起点归一与 +3.4% 根因仍开放 |
| DI-66 | `store`/`synth`/`sys`/`params`/`step_edit`/`transport`/`tracks`/`nav` 回退缺场景级 `try/finally` | 正常路径不影响；异常中止时需手动 `STORE PROJ LOAD` 恢复 |
| DI-67 | SOUND 静态值文本缓冲依赖同步软件绘制（`text_local=0`） | 当前配置成立；改异步绘制前必须先处理 |
| DI-68 | `store` 入口恢复没有步/锁/鼓 lane 的通用写回通道 | **重要**：`store` 连续多轮入口==出口 `F31869BB` 只证明「该固定点幂等」，不等于「任意入口逐位不变」（非空步/锁的入口仍可能漂移） |
| DI-69 | 焦点槽值弧 `UI_ACCENT` 无专测像素锚点 | 焦点弧色回归只能靠人眼/截图对比 |
| DI-70 | `s_ctx`/`s_ctx_valid` 跨任务可见性只靠程序顺序 | 后果有界（窄窗口一次错槽写），加固建议待下一次改动该路径 |

另外两个**已关闭的既有问题**（5B-1 范围内修掉，不要再当开放项）：`store` 不留入口的归一化漂移、`nav` 的历史 LIVEHASH 漂移。
harness 的既有性质（**不是本阶段的缺陷，但收口必须写**）：多数场景的归一化写在快照括号之外，只在已归一状态下幂等；
任意用户工程内容（尤其非空步/锁）仍不保证跨场景存活，`store` 还会按设计擦除四个工程槽。

## 6. 仍未闭合的外部门禁

### 6.1 截屏人眼目检（**从未做过**）

需要人眼对照 `third_party/sloop-fm1-go/screenshots/1.png` 的六张 Sound 截屏（`task-9-fix4-sound-{default,scrolled,collapsed,
picker-engine,picker-preset,drum}.png`）与十张联系表（`task-9-fix4-sheet-*.png`）。机器侧只做了：矩阵锚点/区域像素判定、
场景内像素抽检（如高亮 chip 区域强调色 1,049 像素、高亮行条 `UI_PANEL_HI` (32,40,48)）、1280×720 与非空核对。
本会话的代理**没有图像输入能力**，这一项不能由代理代替。

### 6.2 手指触摸与滚动（**没有真机验证**）

TAP 注入与 `UI SOUND KNOB` 都是合成事件，不能产生连续指针。未验证：卡片区拖动滚动（含列间空隙起手）、
环带内拖动中途滑出环带、滚动手势松手后不折叠卡片、选择器 chip 行横向滚动、选择器列表的滑动手感。
这些在 spec §4.3 是「待验证假设」，设备断言只覆盖了它的离散等价路径。

### 6.3 FM-1 已接冒烟（**停在步骤 5，需操作员**）

本次 `fm1-smoke.py /dev/ttyACM0`（`task-9-fm1-smoke-*`，固件 `4991421`，FM-1 在 USB-A 口、`link=ready`、proto 12、
`FELUCCA SLOOP 2.8.5`）结果：**rc=1，`FM1 SMOKE FAIL 4/7`**。

| 步骤 | 内容 | 结果 |
|---|---|---|
| 1 | `FM1 STATUS link=ready` | ✅ |
| 2 | `watch=3 info=yes proto=12 need_upgrade=0` + `FM1 INFO`（12 引擎 / 71 参数 / 50 全局 / 64 步 / 4 轨） | ✅ |
| 3 | `FM1 PING` ×10（1–2ms，中位数 1ms） | ✅ |
| 4 | ATK `GET 0 → SET 1 → GET 1 → SET 0 → GET 0` 并还原确认 | ✅ |
| 5 | 拧旋钮后 `changed ≥ 1` 且 `last=cmd=23` | ❌ **等待中**：脚本提示「请在 FM-1 上拧一个声音参数旋钮（不要切换引擎或预设）」，60s 内无人工操作 ⇒ `changed=0` |
| 6 | 静置 10s 后 changed 续增 | 未执行 |
| 7 | 拔线/重插（`link=none` → `ERR no_link` → 5×PING → 重新 ready） | 未执行 |

FM-1 的 CHANGED 推送只能由**物理拧旋钮**产生：本次另做了一次对照探针（`task-9-fm1-set-echo-probe.log`）——`FM1 EVENTS CLEAR` 后由 Tab5 发
`FM1 SET 0 1 1` 再读 `FM1 EVENTS`，`changed=0`（固件对 SET 做了回显抑制），随后 `SET` 还原 ATK=0。
**所以步骤 5–7 无法用软件自驱**，需要一名操作员在旁完成：拧一次声音参数旋钮 → 静置 10s 再拧一次 → 拔掉 FM-1 →
看到提示后重插。命令与预期见 `docs/dev/reference/console-and-injection.md` 的 FM-1 节与 `scripts/fm1-smoke.py` 的
docstring；跑通后末行应为 `FM1 SMOKE PASS 7/7`，证据按 §5.4 晋升并登记 verification-log。

FM-1 **已接**条件下的 182 与堆门禁本次已完成：`device-selftest.py` **182/182**（`result=PASS`，rc=0）；
`selftest-heap.py` rc=0（325s，run1 Δ260B / run2 Δ44B，`internal_min=75,136B`，收尾 free 75,987B）；
收尾硬复位 + `STORE AUTO ON` 后工作工程回到 autosave（`LIVEHASH A7221AD9` = `autosave_hash`，`autosave_writes=0`）、
`ENG AUDIO streaming=1 xrun=0`（`task-9-fm1-selftest*.log`、`task-9-fm1-final.txt`）。
5B-1 没有改动 `usb_fm1` / `editor_proto` / `fm1_session` 的任何代码（`git diff 65f3e65 4991421 -- firmware/components/usb_fm1 firmware/components/editor_proto` 为空），
所以这条腿是阶段 5「联动协议」门禁的回归复核，不阻塞 5B-1 的 Sound 页结论。

## 7. 下一步：5B-2（Mixer）与 5B-3（Device）的入口

5B-1 留给后续的东西是**可直接复用的四件套**：

1. **仪表盘框架**：`PARAM_FEAT_DASHBOARD` 特征位 + `page_sound.c` 的自绘卡片/滚动容器/手势/折叠/焦点模式——Mixer 的通道条可以共用其中的自绘与命中范式（但不要复制 `page_sound.c` 的静态槽表，Mixer 只有 4×3 个控件）。
2. **布局表**：`sound_layout.{h,c}` 是纯函数 + X 宏成员表，`sound-test.sh` 是 host 门禁模板；Mixer 若需要几何表照此写（同一 `scripts/*-test.sh` 形态，避免设备侧才能发现几何错）。
3. **选择器**：`page_sound_picker.c` 与 `UI SOUND PICK` 的语义（预览不改变量、ENTER 落、上下文变化即关闭）就是 Device/Mixer 页将来「按名选」的参考实现；core 名字 API 已就绪。
4. **harness 门禁**：公共 runner 的入口==出口 LIVEHASH 校验、`proj_snapshot_open/close` 括号、`snapshot-selftest.py`、
   `screenshot_matrix` 的 `MATRIX` 完整性自测——新场景（`mixer.sh` / `device.sh`）**必须**沿用这套生命周期，不要再写不带括号的场景。

5B-2 的具体落点（spec §5.4 / §5.6）：`page_mixer.c`、`APP_PAGE_TRACKS` → 页名 `mixer`（删 `tracks` 别名）、退役 `page_tracks.c`
与 `tracks.sh`、组表加 `X(MIXER, APP_PAGE_TRACKS)`、TAB 扁平序变 14 页、Mixer est 10,240、`inject.py` 的 `select_track()`
把页名从 `tracks` 换成 `mixer`。5B-3：`APP_PAGE_DEVICE` + 链路投影（`state_set_link_provider`）、Device est 3,072、
`device.sh`（FM-1 未接/已接两种状态按真值断言）。两者都要同步 `nav.sh` 的页序与 Σest、`screenshot_matrix.py` 条目表、
`knob_test` 页表钉值、`soak.py` 的 `PAGES`。

## 8. 集成状态与开发机状态

- 分支 `feat/phase5b`，**未合 `dev` / `main`**（合并由编排执行；dev→main 按用户 2026-11-24 的决定顺延）。
- 设备：FM-1 已接在 USB-A 口（`FM1 STATUS link=ready … watch=3 info=yes proto=12`），本腿只读工程、未发任何 `STORE` 写/擦；
  收尾硬复位（只读 `flash_id`）+ `STORE AUTO ON` 后工作工程回到 autosave（`LIVEHASH A7221AD9` = `autosave_hash`、
  `autosave=1`、`autosave_writes=0`）、`UI page=play`、`selected_track=1`、`bpm=137`、`internal_min=75,256B`
  （完整回显见 `task-9-fm1-final.txt`）。
- **一处如实记录的观察**：本次开机的 `LIVEHASH` 是 `A7221AD9`，与 §24 收口时的 `F31869BB` 不同——说明在 §24 之后、
  本腿之前，flash 里的 autosave 对象被写过一次（来源不在本腿：本腿未发任何 `STORE` 写/擦，`autosave_writes=0`，
  硬复位后 RAM 即等于 `autosave_hash`）。本腿开始时没有先读 `STORE STATS`（第一条命令是只读探针），因此「as found 的
  AUTO 开关状态」无法自证；收尾按 §24 的先例恢复为 `autosave=1` 且 RAM == autosave（不产生写入）。
- 幂等/复位：本轮所有设备门禁都以 esptool 硬复位开局；`store` 场景按设计擦除四个工程槽（既有行为，DI-68）。
