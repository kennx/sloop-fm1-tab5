# 5B-2 Mixer 证据包（docs/dev/verify/5-pb2-2026-11-29）

> 阶段 5 / 5B-2「Mixer 页」证据包（任务链见 `docs/superpowers/plans/2026-11-29-5b2-mixer.md`，
> 规格 `docs/superpowers/specs/2026-11-29-phase5b2-mixer-design.md`）。分支 `feat/phase5b2`，不合 `main`。
> 设备 Tab5 `/dev/ttyACM0`（Task 0–4），ESP-IDF 5.5.5，target `esp32p4`；门禁口径 AGENTS §5.5。
> 本目录现有 Task 0–4 的原始日志/读数/截屏（文件名前缀 `task-N-`）；**Task 6（设备全矩阵）与 Task 7（收口报告）尚未执行**，
> 本包不是阶段收口证据。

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
