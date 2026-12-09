# 5E-6 Task 31B — Recorder 页（第 9 组 REC / 15 页）

日期：2026-12-09 · 分支 `feat/phase5e` · 入口 HEAD `cfbc84b` · 设备：Tab5 `/dev/ttyACM0`（FM-1 接 USB-A、SD 已插）

## 交付

| 文件 | 变更 |
|---|---|
| `firmware/components/sloop_ui/src/page_recorder.{h,c}` | 新建：页面（单对象 `DRAW_MAIN` 自绘 + 30 ms 拍；分析器快照 PSRAM） |
| `firmware/components/sloop_ui/src/page_recorder_layout.h` | 新建：纯几何 / 命中表 / 旋钮数学（host 单测同源） |
| `firmware/components/sloop_ui/include/sloop_ui.h` | `SLOOP_UI_GROUPS 9`、`SLOOP_TAP_RECORDER = 55`（+ 静态断言）、`SLOOP_REC_CTL_*`、页面 API 声明 |
| `firmware/components/sloop_ui/src/{ui.c,ui_nav.h,input.c}` | 注册页（id 23 / est 8,192）、第 9 组 `X(REC, APP_PAGE_RECORDER)`、←/→ 焦点与 ↑/↓ ±1 |
| `firmware/components/sloop_ui/CMakeLists.txt` | `src/page_recorder.c` |
| `firmware/main/console.c` | `TAP` 的 `SLOOP_TAP_RECORDER` 回显（`-> REC action=…`）；`UI recorder` / `UI TAB REC` 走既有页名与组表 |
| `firmware/components/sloop_ui/test/knob_test.c` | 15 页 / 9 组 / Σest 99,840 + RECORDER 命中矩形与 ZOOM 对数拖动（第 32 例） |
| `scripts/{knob-test.sh,inject/inject.py,soak.py,soak-selftest.py,screenshot_matrix.py}` | `-lm`、页表 15 / 组表 9 / `POOL_RT_REP + rec:recorder`、`recorder default` 矩阵条目（35 条目） |
| `docs/**` | `005-ui-architecture.md`（组表 + §4 TAB 序 + RECORDER 节）、`reference/{console-and-injection,scripts,verification-gates}.md`、`deferred-issues.md`（DI-116）、`AGENTS.md` §5.1/§5.3/§5.4.1 的页表 |

## 机器门禁（本任务）

| 命令 | 结果 |
|---|---|
| `scripts/build.sh` ×2 | rc 0 / 0 警告（第二遍） |
| `scripts/knob-test.sh` | `32 passed, 0 failed` + `VIEW TEST PASSED`（15 页 / 9 组 / Σest 99,840；RECORDER 命中矩形） |
| `scripts/state-test.sh` | `71 passed, 0 failed` |
| `scripts/soak-selftest.py` | PASS（9 组 / 15 页 / 9 张代表页） |
| `scripts/screenshot_matrix.py --selftest` | OK（`MATRIX 35 条目 / 15 页`） |
| host 13 项（`host/seq/sound/seq-notes/synth/media/editor-proto/usb-fm1/fm1-ctrl/fm1-state/fm1-sync`） | 全 rc 0 |
| `scripts/flash.sh` | `Hash of data verified` |

## 设备读数（`device-verify.log` 为原始回显）

- `UI recorder` ⇒ `UI page=recorder (23)`；`UI MEM page id=23 title=RECORDER state=built est=8192 delta=468 build_ms=1`；`registered=15 sum_est=99840`；`GROUP REC built=1 sum_est=8192`。
- `UI TAB REC` ⇒ `UI TAB REC page=recorder (23)`；`UI SUB 0` ⇒ `UI ERR sub 0`（单页组）。
- `TAP 420 116`（Rec）⇒ `-> REC action=rec status="RECORDING"`；`REC INFO recording=1 monitoring=1`；3 s 后 `TAP 420 116`（Stop）⇒ `-> REC action=stop file="/sdcard/REC/FM1_…wav" status="SAVED …"`；`REC INFO recording=0`、file 有值、frames/bytes 非零。
- `TAP 682 116`（Test）⇒ `on=1` / `monitoring=1`；再点 ⇒ `on=0` / `monitoring=0`。
- `TAP 89 244`（THR 环带）⇒ `-> REC action=knob name=thr value=-17`，`REC DYN thr=-17` 同值；`REC DYN SET thr -32` 后同点 ⇒ `value=-31`（-32 + 1，页面读服务真值）。
- `TAP 600 413`（Spectrum 电源）⇒ `ana id=spectrum on=0`（画面 `OFF`，见 `recorder-spectrum-off.png`）；再点 `on=1`。
- `TAP` 的 `+date` / `COMP` / `LIM` / `NAME` 回显齐备；`NAME` 走文本模态（`TEXT STAT active=1` → `TEXT OK` → `REC NAME FM1X`）。
- 键盘：`KEY →` 焦点 0→1，`KEY ↑` 写 `ratio10 30→31`（`REC DYN` 对账）。
- `SEQ↔REC` ×10：`pool_free 49440 → 49440`（Δ0B ≤128）。
- `ENG PERF`：`xrun 4 → 4`（3 s 静默窗口增量 0；4 是本次会话录音/SD 写盘累计）、`min_free_since_boot_internal=64564`（≥61,440）。

## 截屏（像素读数见 `pixel-check.txt`）

- `recorder-default.png`：idle，`READY` 绿徽章、Rec accent、`+ date`、10 旋钮、四张 `NO SIGNAL`。
- `recorder-recording.png`：录音中（`REC START` 起 take，监听关以便稳定取帧），红 `Stop` + `01:00` 计时 + 红 `REC` 徽章。
- `recorder-test.png`：`Test` 开（监听），Spectrum/Waveform 平线、Pan `C 0`、Level 空条 + `GR 0 dB`，状态行 `INPUT TEST`、底部 `Input test: levels only`。
- `recorder-spectrum-off.png`（附加）：Spectrum 电源关 ⇒ 卡内 `OFF`、状态行 `spectrum OFF`，其余三卡仍有数据。

撕裂检测：三张 PNG 的屏幕 y 86..94 全为 `UI_BG`（非底色像素 0）。


## 复审修复（2026-12-09，控制器）

| 提交 | 修复 | 证据 |
|---|---|---|
| `3a21125` | `REC STOP` 改用 `take_frames/take_bytes`（写盘任务真值）：此前监听开着时 take 结束后采集计数仍涨，3 s take 报 185,365 帧、文件里只有 181,523。现在 STOP == 文件 == `REC WAV`（实测 91,732 / 91,732）。 | `device-take.log` |
| `8d4f88d` | `SCR` 拷帧前 `sloop_ui_quiesce(true)`、传完恢复：录音 + 监听（分析器 10 Hz 重画）下截屏不再撕裂（DI-116 关闭）。三张证据图重拍，撕裂带 0。 | `recorder-{default,recording,test}.png`、`pixel-check.txt` |
| `8d4f88d` | 监听预填后 1 s 失锁判定静默窗：起流瞬态不再记 `lock`（此前每次开监听 `lock=2`）。 | 设备实测 2 s/10 s 均 `lock=0 under=0` |

三张重拍图的像素读数（`pixel-check.txt`）：`recorder-default` tear 0 / accent 12,831；`recorder-recording` tear 0 / red **14,740**（红 Stop）；`recorder-test` tear 0 / accent 19,534（Test chip 高亮）。

> DI-116 的原文与 5E-6 Task 31 首轮读数保留在 git 历史（`42d9606` 的 readme）；本条修复后从 `deferred-issues.md` 删除。

## 未覆盖 / 已知边界

- **`NO FM-1` / `NO SD` 分支未在设备上触发**（FM-1 已接、SD 已插；无人值守不拔插）。代码路径是：`uac != 1` ⇒ `NO FM-1` 且不动作；`record_ex` 失败码 `SD/SD_LOST/FULL` ⇒ `NO SD`。
- **录音中 SD 写盘期间 `SCR` 会撕裂**（DI-116）：监听（分析器 10 Hz 重画）开着的 take 中取帧确定性撕裂，故 `recorder-recording.png` 用 `REC START`（不自动开监听）起 take；修法在 `SCR`/显示层，与本页无关。
- 录音中 `monitoring` 关会停止 take（服务语义，不是本页行为）；本页只在开始录音时开监听。
- `recorder.sh`、矩阵 `recorder recording|test` 两态与 3h soak 归 Task 32/33。
