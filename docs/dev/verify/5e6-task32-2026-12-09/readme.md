# 5E-6 Task 32 证据：`recorder` 注入场景 + 矩阵三态

> 关联：计划 Task 32、Task 31 的 Recorder 页、`scripts/inject/recorder.sh`、矩阵
> `recorder default|recording|test|no-link`。分支 `feat/phase5e`。

## 1. 交付

- 第 16 条注入场景 `scripts/inject/recorder.sh` + `inject.py` 的 `run_recorder`（11 段：入口快照 /
  服务读数 / 监听 / 自检 / 页面 take（含提前停止）/ 压限 / 分析器开关 / 命名 / 模式顺序 / 收尾）。
- 矩阵 **38 条目 / 15 页**：新增 `recorder recording`、`recorder test`、`recorder no-link`
  （`@recorder_connected` / `@recorder_no_link` 链路条件宏，条件不符 SKIP）。
- 文档：AGENTS §3/§5.1/§5.4.1 与参考三件套；AGENTS 32,752B（≤32,768）。

## 2. 验证

| 项 | 结果 | 文件 |
|---|---|---|
| `bash scripts/inject/recorder.sh /dev/ttyACM0` | **rc 0**，102 PASS / 0 FAIL，`WARN=0`，`LIVEHASH 6D11DE02` 入口==出口 | `scenario.out` |
| `screenshot_matrix.py --selftest` | OK（**MATRIX 38 条目 / 15 页**） | `matrix-selftest.out` |
| `soak-selftest.py` | PASS（9 组 / 15 页） | `soak-selftest.out` |
| `screenshot_matrix.py --pages recorder` | **3 条目 PASS**、19 锚点、复位重试 0；`recorder-no-link` **SKIP（未验证）** | `matrix.out`、`matrix.csv`、`matrix.log`、三张 PNG |
| AGENTS.md | 32,752B（上限 32,768） | `agents-size.txt` |

场景要点（原始回显见 `scenario.out`）：`REC INFO` `uac=1 rate=44100 ch=2 bits=16`；监听 3 s
`frames` 增长且 `xrun` 增量 0；`REC SELFTEST 3` 的字节/帧/`REC WAV` 三者一致；页面 TAP
Rec/Stop 与提前停止两条路径的文件大小 = `bytes+44`；`COMP on + thr -30` ⇒ `gr<0`、关掉 ⇒ 0、
`LIM on` ⇒ `clip=0`；四个分析器电源往返；`TEXT` 改名 `T32TEST` 与 `REC DATE off/on`；
`SYNC MODE companion/local` 的 `monitoring` 与 `ENG OUT` 同步；收尾压限/名字/date/autosave/页
全部回入口。

## 3. 已知边界（与 Task 31 一致，未伪造通过）

- **`recorder no-link` 未运行**：需要拔掉 FM-1，本任务无人值守不拔插 ⇒ 矩阵 SKIP（不是通过）。
  换条件后 `screenshot_matrix.py --pages recorder` 应产出该帧（`NO FM-1` 徽章）。
- **`recorder recording` 的取帧方式**：录音 + SD 写盘并发时 SCR 的 1.8MB 流会尾部超时（监听关也不够）；
  矩阵宏用 `UI QUIESCE on` → console `REC STOP` → SCR → post 删文件并 `QUIESCE off`，
  因此帧是「停止前的红 Stop/计时/REC 徽章」。页面 TAP Stop 的收口由 `recorder.sh` ④ 覆盖。
- **`recorder.sh` 的 `[SKIP]` 分支**（无 FM-1 / 无 SD）未在本会话触发；场景按链路/SD 条件打印 SKIP 并在
  报告里计为未验证。
- 场景的 take_frames 允许最后一个 UAC 包的停止竞态（`0..rate/20`），文件大小与 `WAV frames×4+44` 逐字节
  相等的断言不放宽。
