# 5D-2 Task 3：LOCAL 适配（Live 页用到的本地能力）— 证据包

2026-12-06。分支 `feat/phase5d2`。设备 `/dev/ttyACM0`（FM-1 已接，全程 **LOCAL**，未向 FM-1 发任何帧）。

## 门禁 → 命令 → 结论

| 门禁 | 命令 | 结论 |
|---|---|---|
| 构建 | `scripts/build.sh`（两遍） | 第二遍 0 警告 / 0 错误 |
| 烧录 | `scripts/flash.sh` | `Hash of data verified` |
| 启动 | 硬复位后抓 14 s 串口 | 无 fatal/abort/backtrace（`task-3-boot.log`） |
| host：适配层 | `scripts/seq-test.sh` | PASS（`task-3-seq-host.log`；新增 `test_live_fx/throw_master/drum_sound/roll/erase/read`） |
| host：状态层 | `scripts/state-test.sh` | **68/68**（`task-3-state-host.log`；+2 LIVE 用例） |
| host：UI 纯函数 | `scripts/knob-test.sh` / `sound-test.sh` / `seq-notes-test.sh` / `editor-proto-test.sh` | 全 PASS |
| 设备 LOCAL | `python3 task-3-device-check.py <log>` | **33 条断言全中**（`task-3-device.log`） |
| 设备 LOCAL（音频路径） | `python3 task-3-device-audible.py <log>` | **6 条断言全中**（`task-3-device-audible.log`）：`ENG AUDIO ON` 后按住 z、punch 4 生效中 `ENG LIVE meter=118`（声音确实在流），松开键 voices 回 0、`ENG AUDIO OFF` |

## 设备核对覆盖（`task-3-device.log`）

| 能力 | 命令 | 读回证据 |
|---|---|---|
| punch-in FX（LIVE op 3） | `SEQ APPLY FX 4 1` / `FX 4 0` | `ENG LIVE punch=4` → `punch=-1` |
| THROW（op 10） | `SEQ APPLY THROW 3` / `THROW 0` | `ENG LIVE throws=3` → `throws=0` |
| MASTER（op 11） | `SEQ APPLY MASTER 64/126/127` | `ENG LIVE master=65/127/0`（127 = 交还旋钮：编码归 0，电平保持）；收尾 `MASTER 126` 把引擎增益拉回满 |
| 鼓 TUNE（op 12） | `SEQ APPLY DRUMTUNE 5 9` → `5 8` | `STORE LIVEHASH` `88F73284` → `7C4464E4` → `88F73284` |
| 鼓 DECAY（op 12） | `SEQ APPLY DRUMDECAY 6 2` → `6 4` | `STORE LIVEHASH` 同样往返复原 |
| ERASE（op 7） | `SEQ APPLY TOGGLE 0 3` → `LIVEERASE 0 60 1` | `ENG STEP 0 3` 的 `n=1` → `n=0` |
| ROLL（op 6） | `SEQ APPLY ROLL 2 64 1 1` / `… 0` | `ENG SNAP trk k=2 voices` 0 → 1 → 0；之后 `LIVEERASE 0 60 0` 收尾 |
| 越界 | `SEQ APPLY FX 27 1` / `MASTER 128` / `DRUMTUNE 0 16` | 打印用法并返回非零（解析层拒绝，不进状态层） |

**听感**（punch 的实际音色、THROW 的混响/回声、MASTER 的音量）脚本不判，留用户耳确认。
音频路径的**存在性**另见 `task-3-device-audible.log`：punch 生效期间电平表读数 118（非 0）证明 punch 请求确实走进了混音路径；punch 的具体声音听感不在脚本内。

## 文件

- `task-3-device.log` — 原始控制台转录（逐字节，含工具打印的 PASS/FAIL 行标记前面的提示符行）
- `task-3-boot.log` — 烧录后启动日志（14 s）
- `task-3-device-check.py` — 设备核对脚本（pyserial，逐命令断言）
- `task-3-device-audible.log` / `task-3-device-audible.py` — 音频路径核对（流式 + 按住音符 + punch）
- `task-3-seq-host.log` / `task-3-state-host.log` — host 门禁输出
- `SHA256SUMS` — 上述文件的 SHA256

# 5D-2 Task 4：Live 页（工具条 + 混音卡 + 27 垫）— 证据包

2026-12-06。分支 `feat/phase5d2`（首轮 `c852229`…`5128d66`；评审修复见文末）。设备 `/dev/ttyACM0`（FM-1 已接）。
`live-transcript.log` 是**多轮追加**的原始回显（每行都以控制台实际收发为准）：首轮（2026-12-06 21:23）覆盖
工具条/混音卡/27 垫/瞬时与 release-all；评审修复轮（21:45 起）补跑 PLAY/STOP、T4 SOLO、鼓轨 T4 的
REV/DLY 按住推满、LOCAL 与 COMPANION 的 tap tempo、COMPANION 的 MUTE/SOLO/STU，以及第 1 条
Important 的模式切换复现。**本会话未目检 PNG**（无图像查看能力）：版式/颜色只按像素探针核对。

## 门禁 → 命令 → 结论

| 门禁 | 命令 | 结论 |
|---|---|---|
| 构建（两遍） | `scripts/build.sh` ×2 | 第二遍 0 警告 / 0 错误 |
| 烧录 | `scripts/flash.sh` | `Hash of data verified` |
| host | `knob-test` / `state-test` / `seq-notes-test` | 19/19、68/68、19/19 |
| 设备 · LOCAL | `live-transcript.log` 的 `SYNC MODE local` 段 | 下表全部 PASS（逐条回显见下） |
| 设备 · COMPANION | 同 transcript 的 `SYNC MODE companion` 段 | `SYNC STATS` / `SYNC LIVE` / `FM1 TRACKDUMP` 读数见下 |
| `UI MEM` | `UI MEM` | `page id=21 title=LIVE state=built est=1024 delta=424`（本轮；首轮 436；≤ 16,384）；`UI MEM GROUP SEQ built=1 sum_est=11776` |
| 截屏 | `SCR` → `live-default.png` / `live-pressed.png` / `live-companion.png` | 像素探针：空闲 GLITCH 垫 `(700,464)=(56,40,32)`（16% 混合）；按住 STUTTER 同点 `(248,96,24)`（= FF621A 的 rgb565） |

## 逐控件回显（均摘自 `live-transcript.log`）

| 控件 / 场景 | 注入 | 真实回显 / 读回 |
|---|---|---|
| STU 按住推满 | `UI DOWN 84 224` → `PARAM 46/48/45` → `UI UP` | `value=16` / `value=127` / `value=2`；松开后 `value=1` / `value=127` / `value=0`（= 入口） |
| DST 按住推满 | `UI DOWN 84 298` → `PARAM 33` → `UI UP` | `value=127` → 松开后 `value=0`（入口） |
| 发送松开（离页补 up） | 按住 DST 后 `UI play` | 离页后 `PARAM 33 value=0`（入口） |
| FILL（按住） | `UI DOWN 592 224` → `SEQ REC` → `UI UP` | `fill_held=1` → `fill_held=0` |
| REV THROW（按住） | `UI DOWN 592 372` → `ENG LIVE` → `UI UP` | `throws=1` → `throws=0` |
| ECHO THROW（点按） | `TAP 592 446` | `-> LIVE throw_echo pulse`（脉冲后 `throws=0`） |
| 垫（按住 / TAP） | `UI DOWN 728 509` / `TAP <pad>` ×27 | `ENG LIVE punch=4` → `punch=-1`；27/27 回显 `-> LIVE pad fx=… label="…" pulse` |
| PLAY / STOP | `TAP 60 106` / `TAP 156 106` | `STATE SNAP … playing=1` + `ENG SNAP playing=1`；STOP 后两处均 `playing=0` |
| MUTE T1（LOCAL） | `TAP 84 594` ×2 | `-> LIVE mute track=1 value=1` → `value=0` |
| SOLO T1（LOCAL） | `TAP 84 668` ×2 | `-> LIVE solo track=1 value=1` → `value=0` |
| SOLO T4（LOCAL） | `TAP 465 668` ×2 | `-> LIVE solo track=4 value=1` + `STATE SNAP trk k=3 mute=0 solo=1` → `value=0` |
| T4 REV 按住（全局 26） | `UI DOWN 465 446` → `PARAM GLOBAL 26` → `UI UP` | `77 → 127 → 77`（描述符最大值、松开还原） |
| T4 DLY 按住（全局 32） | `UI DOWN 465 520` → `PARAM GLOBAL 32` → `UI UP` | `0 → 127 → 0` |
| BPM tap tempo（LOCAL） | `TAP 281 106` ×2（≈0.5 s） | `-> LIVE bpm value=83`，`STATE SNAP` 的 `bpm=83`（入口 120） |
| master 滑条 / MST 标签 | `TAP 558 106` / `TAP 415 106` | `-> LIVE master value=63`、`ENG LIVE master=64` → `-> LIVE mst knob`、`master=0` |
| 鼓轨 DST/CHO 空位 | `TAP 465 298` / `465 372` | `TAP miss 465,298 page=21` / `TAP miss 465,372 page=21`（返回非零） |
| COMPANION tap tempo | `TAP 281 106` ×2 | `-> LIVE bpm value=58`；`SYNC LIVE … bpm=58`（前 82），`SYNC STATS` 6→8 |
| COMPANION MUTE T1 | `TAP 84 594` ×2 | `SYNC LIVE … mutes=0x1` → `mutes=0x0` |
| COMPANION SOLO T4 | `TAP 465 668` ×2 | `SYNC LIVE … solos=0x8` → `solos=0x0` |
| COMPANION STU 按住/还原 | `UI DOWN 84 224` → `FM1 TRACKDUMP 0` → `UI UP` | `P46=16`（按住中）→ `P46=1`（回到入口） |

## Important 1 复现：持有 STU 时切模式（transcript 前 50 行）

```
UI DOWN 84 224            → PARAM 46 value=16 / 48 value=127 / 45 value=2
SYNC MODE companion       → SYNC MODE mode=companion valid=1 stale=0 queue=0
SYNC STATS                → enqueued=0 … acked=0 … results_fail=0   ← 没有把 LOCAL 的值当 TRACK_PARAM 写到 FM-1
SYNC MODE local           → SYNC MODE mode=local
PARAM 46 / 48 / 45        → value=1 / 127 / 0                       ← 本地引擎已回到入口值
UI UP                     → SYNC STATS 仍 enqueued=0 acked=0
```

反方向（COMPANION 按住 STU → 切 LOCAL）：按住中 `FM1 TRACKDUMP 0` 的 `P46=16`，切换后 `P46=1`（设备侧还原；
`SYNC STATS` 只含按住/还原的 6 条请求，切换本身不产生新请求）。

**被拒还原不跨执行端（Important 2，可区分复现）**：`page_live_release_all` 在写回前比较
`h.companion` 与当前执行端，不同就只丢弃。设备复现用「队列占满」让还原在切换时被拒，再把
「按住 + 切 LOCAL + 松手」压进**同一个 `cmd_batch`**（4 行，行间无主机延迟，远小于 30ms tick）：

1. 在 COMPANION 把 FM-1 的 P46 种子成 `7`（`PARAM 46 7` → `PARAM track=0 id=46 value=7 applied=1 … mode=companion`，
   `FM1 TRACKDUMP 0` 的 `P46=7`）；
2. `SYNC HOLD on` 后以 10 行/批灌满队列（交替 BPM/SWING，值都是现值，即使漏发也无害）：
   `SYNC ENQUE … queue=…` 递增到 `queue=16384/16384`，之后回 `SYNC ENQUE ERR full`；
3. ×5 批：`SYNC MODE companion` / `UI DOWN 84 224`（持有 STU 读存 = FM-1 的 7/…；3 条写被队满拒绝）/
   `SYNC MODE local`（`SYNC MODE mode=local … queue=16384`，还原 3 条被队满拒绝、按住保留）/
   `UI UP`（`UI UP ok`——上一轮的 `no_press` 不再出现）；
4. 每批后读本地 `PARAM 46/48/45` = **1/127/0**（不是 7）：无守卫时这里会变成 FM-1 侧捕获的 7/…
   （本地 STU 值 1/127/0 在冻结/队满路径上从未被改写，所以「不变」有区分力）；
5. `SYNC STATS` 在灌满后与 5 批之后**逐字相同**（`enqueued=18436 … queue=16384/16384`），
   `sent/acked` 未变（27/27）——序列本身没有新增请求；
6. 收口：`SYNC FLUSH` → `queue=0`，`PARAM 46/48/45` 写回 FM-1 原值（`P46=1`），本地仍 1/127/0。

若注入恰好落在 tick 空隙（按住先被丢弃），该批同样读 1/127/0；5 批都要落在空隙里才会假绿
（单批空隙是亚毫秒级），且 `SYNC MODE … queue=16384` 证明还原确实被拒。原始回显见
`live-transcript.log` 本轮追加段（含 36 条 `SYNC ENQUE ERR full` 与 5 段 `UI UP ok`）。

## 已知差异 / 未验证

- tap tempo 走 `CMD_SET_BPM`（本地按间隔算 BPM）而不是上游 op 2 GLO 白键 15：Tab5 没有通用层键命令；
  两模式的结果都在设备上读到了（LOCAL `STATE SNAP bpm`、COMPANION `SYNC LIVE bpm`）。
- 听感（punch / THROW / master 的实际声音）**未验证**——脚本只读数值与状态位。
- 截图**未目检**，只做像素探针。
- MUTE 走绝对 `TRACK_MIX` 写（现有 `CMD_MUTE` 映射），不是 GLO 层键 0..3 的按下/松开对；SOLO 是 GLO 键对。
- 页内没有键盘入口（规格未要求）；演奏/层键仍走全局输入层。

# 5D-2 Task 5：Sequencer 并入 pattern 工具 + REC 配置归置 TOOLS — 证据包

2026-12-06。分支 `feat/phase5d2`。提交分三轮：首轮 `41dc1c3`（固件）/ `0650eb9` + `9c1c701`（脚本）；
复审修复 `301b377`（固件）/ `601e914`（脚本）；**本证据包里的设备读数来自 `301b377`（复审修复后的固件）**，
更早的 1290/408 读数来自 `41dc1c3`，已由下文新读数取代。设备 `/dev/ttyACM0`（FM-1 已接）。

## 门禁 → 命令 → 结论

| 门禁 | 命令 | 结论 |
|---|---|---|
| 构建（两遍） | `scripts/build.sh` ×2 | rc 0 / 0，`warning:` 0 / 0（`task-5-build-{1,2}.log` + `.rc`） |
| host | `knob-test` / `state-test` / `seq-test` / `seq-notes-test` | 19/19、68/68、SEQ HOST + persist 两项 PASS、19/19（`task-5-*-test.log`） |
| 注入场景 · seq | `bash scripts/inject/seq.sh /dev/ttyACM0`（硬复位后） | **1299 PASS / 0 FAIL / WARN=0**，`LIVEHASH 9B7C5B4E` 入口==出口（`task-5-seq.log`；复审修复后的固件） |
| 注入场景 · params | `bash scripts/inject/params.sh /dev/ttyACM0` | **415 PASS / 0 FAIL / WARN=0**，`LIVEHASH 9B7C5B4E` 入口==出口（`task-5-params.log`） |
| 注入场景 · step_edit | `bash scripts/inject/step_edit.sh /dev/ttyACM0` | **379 PASS / 0 FAIL / WARN=0**，入口==出口；1 段操作员待办未执行（`task-5-step-edit.log`） |
| 脚本自测 | `snapshot-selftest.py` / `screenshot_matrix.py --selftest` | rc 0（`task-5-snapshot-selftest.log`、`task-5-matrix-selftest.log`；复审补 `live default` 后 29 条目 / 15 页） |
| 设备 · 截屏矩阵 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0` | rc 0：**28 条目通过 + 1 SKIP**（`device-no-link`，FM-1 已接）、150 锚点（静态 160，跳过的条目 10 个不执行）、10 张联系表、`LIVEHASH 9B7C5B4E` 不变（`task-5-matrix.log` / `task-5-matrix.csv` / `task-5-matrix-stdout.log`） |
| 烧录 / 启动 | `scripts/flash.sh` + 硬复位后 20s 串口 | 3 × `Hash of data verified`；无 fatal/abort/backtrace，`main stack hwm=564`（`task-5-flash.log`、`task-5-boot.log`） |

## ⑪ 段读数（`task-5-seq.log` 中 `⑪` 段）

- COMPANION（FM-1 T0，Now）：清轨 + 步 1/3/5 种 60/64/67 ⇒ TAP `ROT`（`SEQ tool rot` / `ROTATED`）后
  `FM1 TRACKSTEP 0 0..5` = 末步内容 + 原 0..4（步 2 = 60、步 4 = 64、步 6 = 67）⇒ `UNDO` 回到写前 ⇒ `REDO`
  回到转后 ⇒ 再 `UNDO` 回写前 ⇒ `x2`（`SYNC LIVE T0 len=32`）⇒ `/2`（`len=16`）⇒ T0 按写前捕获还原、⑦ 四轨再核。
- LOCAL（合成轨 0，LEN 16）：同一串以 `ENG STEP` 为真值（`ROT` 后步 2 = 60、步 6 = 67、步 1 = 末步 REST；
  `UNDO`/`REDO` 往返 == 写前/转后；`x2` 后 `ENG SNAP len=32` 且步 17 = 复制音 60、`/2` 后 `len=16`）。
- LOCAL 鼓轨：`SEQ DSTEP` 步 1 KICK 开 ⇒ `ROT` 后步 2 == 原步 1、步 1 == 原末步 ⇒ `UNDO` 回位。
- COMPANION `x2` 后 `FM1 TRACKSTEP` 步 17..32 == 步 1..16（复制语义）；LOCAL 鼓轨 `x2` 后 `SEQ DSTEP`
  步 17 == 步 1、`undo` 回位。
- 截屏 `seq-row2-synth` / `seq-row2-drum` + 像素探针：5 个新按钮格底 = `UI_PANEL_HI`、ROT 有白字、
  鼓轨 SEL 位（x=36,y=160）= `UI_PANEL`（合成轨专有按钮不画）。

## REC 配置行（`task-5-params.log` ⑪ 段）

- `UI MEM` TOOLS delta ≤ est 3,584（`task-5-params.log` 的三次构建：首次 2,952B（行 1425）/ 第二次 2,780B（行 1505）/ 末次 2,740B（行 2562），均 ≤ est）。
- 三格 TAP 回显 `-> TOOLS REC quant|mode|start value=<写后回读>`，`SEQ REC` 三项只翻转被点项并回起始值；
  格间缝 `TAP miss`；`ENG FREEZE ON` ⇒ `ERR frozen` 且解除后配置不变。
- 截屏 `task-5-tools-rec.png` + 像素探针（三格 `UI_PANEL_HI`、格内白字、标题行次级文本、格间缝页面底）。
- COMPANION 段（复审补）：格子禁用底 + 标题 `LOCAL ONLY`；点一格 ⇒ `ERR rejected`，紧随的 SCR（跳过
  `scr_wait_clean`）证明标题 2.4s 窗口内为 `UI_ERROR` 红字（`task-5-tools-rec-{companion,rejected}.png`）；
  配置不变。`state-test` 的 `CMD_REC_CONFIG` 用例均为 LOCAL，本段是 COMPANION 拒绝的设备证据。

## 文件

- `task-5-build-1.log` / `task-5-build-2.log` / `.rc` — 构建两遍
- `task-5-{knob,state,seq,seq-notes}-test.log` — host 门禁
- `task-5-seq.log` — seq 场景**串口转录**（含 ⑪ 段；PASS 数见 stdout 汇总 `[PASS] seq: 全部断言…` = **1299**；转录末尾 `failures=0`）
- `task-5-params.log` — params 场景**串口转录**（含 TOOLS REC 配置行；PASS 数见 stdout 汇总 415；转录末尾 `failures=0`）
- `task-5-seq-row2-synth.png` / `task-5-seq-row2-drum.png` — 第二行新按钮（合成轨 / 鼓轨）
- `task-5-tools-rec.png` — TOOLS 页 REC 配置行
- `task-5-tools-rec-companion.png` / `task-5-tools-rec-rejected.png` — COMPANION 禁用态与拒绝红字标题
- `task-5-flash.log` / `task-5-boot.log` — 烧录与启动日志
- `task-5-matrix.log` / `task-5-matrix.csv` / `task-5-matrix-stdout.log` — 截屏矩阵（28 条目 + 1 SKIP）
- `task-5-step-edit.log` — 第二行布局改动的回归场景（379 PASS / 0 FAIL，1 段操作员待办）
- `task-5-snapshot-selftest.log` / `task-5-matrix-selftest.log` — 脚本自测
- `SHA256SUMS` — 包内全部文件（含本行之前 Task 3/4 的文件）

**视觉**：`task-5-*.png` 只经像素探针核对，**未目检**（本会话无图像查看能力）。

**过渡口径**：`AGENTS.md:131` 的「14 页 × 状态 = 28 条目」是矩阵旧口径；本轮补 `live default` 后为
29 条目 / 15 页（静态锚点 160），设备按 FM-1 条件跳过 `device-no-link` 后执行 28 条 / 150 锚点。
Task 6 退役 PLAY/TRANSPORT 后统一为 27 条目 / 14 页；`AGENTS.md` 本轮不动。
