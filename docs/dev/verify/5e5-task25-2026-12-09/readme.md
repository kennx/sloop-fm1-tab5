# 5E-5 Task 25 — `patterns.sh` + 卷帘保存入口 + 矩阵镜像

日期：2026-12-09
分支：`feat/phase5e`（入口 HEAD `870101a`）
设备：Tab5（M5Stack Tab5，ESP32-P4），FM-1 已接（`link=ready`、proto 12）

## 门禁读数

- 构建：`scripts/build.sh` 第二遍 rc 0，0 warning；烧录 `Hash of data verified`。
- host/工具自测：`python3 -m py_compile`（inject / selftest / matrix / soak）OK；
  `python3 scripts/inject/snapshot-selftest.py` 全部 PASS；`scripts/knob-test.sh` 31/31 + view 2/2；
  `python3 scripts/screenshot_matrix.py --selftest` OK（`MATRIX` **34 条目 / 14 页**）；
  `python3 scripts/soak-selftest.py` PASS（soak 页表已是 **14 页 / 8 组**，本任务不改表）。
- 设备（硬复位 + 30s 后）：
  - `bash scripts/inject/patterns.sh /dev/ttyACM0` → **77 PASS / 0 FAIL / WARN=0**，末行
    `[PASS] patterns: 全部断言与像素抽检通过；WARN=0`，`LIVEHASH 4DE586E9` 入口==出口；
    复跑一次同样通过（`task-25-patterns.out` / `.log`）。
  - `bash scripts/inject/seq.sh /dev/ttyACM0` → **1314 PASS / 0 FAIL / WARN=0**，末行
    `[PASS] seq: 全部断言与像素抽检通过；WARN=0`，`LIVEHASH 4DE586E9` 入口==出口
    （`task-25-seq.out` / `.log`）。
  - `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages seq` → **2 条目 / 20 锚点 /
    0 SKIP**，每个条目后 `LIVEHASH` 不变、起点还原；`seq-default` / `seq-drum` 两张 PNG。

## 新增覆盖

- `patterns.sh`（⑤E-5 Task 25 第十五条场景）：种子幂等（`.seeded` + 4+4 首各一次、重列不变）、
  `PAT SAVE` / `RENAME` / `DELETE` 往返、FUNK BASS 16 步平铺到 LEN 64（32 条）与 PAD 把 LEN
  16 撑到 64、JUNGLE 鼓载入的 on/lvl/rat（同 lvl 保留 `rat=x3`）、四档 lvl（45/70/127/100 ⇄
  1/2/3/0）保存/清轨/载回、非 SMF `bad.mid` 被跳过且 `bad=1` 后删除归零、COMPANION 下
  `PAT LOAD` 经 `CMD_STEP_WRITE` 下发（`enqueued` 增加、`FM1 TRACKSTEP` 与 clip 一致、收尾
  按写前捕获还原 T0 与 LEN），收尾 `STORE PROJ LOAD 3` + `LIVEHASH` 入口==出口。
- 卷帘保存入口：第二行 `SAVE`（x 904..960，两种轨型都有）⇒ `SAVE PATTERN` 文本模态 ⇒
  `sloop_ui_pattern_save`；console `SEQ PATTERN SAVE "<name>" <track>` 同一路径。`seq.sh` ⑫
  两条路径各做一次保存→载回→`SEQ NOTES` 相等→删除。
- 矩阵镜像：第二行宽度收紧（`TIE` 64→56、`STEP n` 96→88、`UNDO`/`REDO` 64→56、新增 `SAVE` 56）
  后，seq 的 600..608 缝隙探针与 `SAVE` 锚点同步；`seq-drum` 的力度拖动先把目标 lane 归一到
  NORM，避免入口遗留力度档让「上拖一档 = HARD」变成 SOFT。

## 失败与修复（日志保留，断言未放宽）

1. `seq` 首轮：入口鼓轨 LEN 为上一轮遗留的 64，⑪ 的 `LEN ×2` 期望 128 越界 ⇒ 3 FAIL。
   修复：⑪ 本地鼓轨在 `LEN > 32` 时先归一为 16（工程快照收口还原入口值）。原始回显：
   `task-25-seq-run1-fail.log`。
2. `seq` 次轮：新增的 `seq_tool_tap` 调用漏了 `s` 参数，`TypeError` 在 ⑫ 入口中断（⑪ 全绿）。
   修复后复跑通过。原始回显：`task-25-seq-run2-fail.log`。
3. `screenshot_matrix --pages seq` 首跑：旧的 612 缝隙探针落在收紧后的 `ROT` 上（panel_hi），
   改为 604；`seq-drum` 的 HARD 锚点因入口 lane 力度档不稳定，改成先写 NORM 再拖。
   两次失败均由断言暴露，未放宽任何像素/状态判据。

## 截屏目检（§5.4）

已用图像能力读取 `seq-default.png` / `seq-drum.png`：

- `seq-default`：第二行 `SEL DEL LEN 1 Q TIE R- R+ STEP 3 ROT x2 /2 UNDO REDO SAVE` 完整可见，
  `SAVE` 右端 960 与右侧状态文案区不重叠；钢琴卷帘音符条 / 光标步 / 表头选中态正常，无花屏、
  撕裂、错位或残留脏区。
- `seq-drum`：鼓轨第二行从 `STEP 3` 起画 7 个按钮（含 `SAVE`），右侧 `STEP 3 HAT NORM` 提示行
  不被遮挡；KICK 步 1 = HARD 实色、HAT 步 3 = SOFT、空格组底与 lane 名正常。

## 文件

- `task-25-patterns.out` / `task-25-patterns.log` — patterns 场景主机断言与串口原始回显。
- `task-25-seq.out` / `task-25-seq.log` — seq 场景最终通过轮。
- `task-25-seq-run{1,2}-fail.log` — 两轮失败原始回显（保留，不删）。
- `matrix.log` / `seq-default.png` / `seq-drum.png` — `screenshot_matrix --pages seq` 产物。
- `SHA256SUMS` — 本目录全部证据的 SHA256。
