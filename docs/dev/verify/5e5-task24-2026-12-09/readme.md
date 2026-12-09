# 5E-5 Task 24 — `page_patterns` + 导航/est 注册 + `PAT` 命令

日期：2026-12-09
分支：`feat/phase5e`（入口 HEAD `6de5c60`）
设备：Tab5（M5Stack Tab5，ESP32-P4），FM-1 已接（`link=ready`、proto 12）

## 门禁读数

- 构建：`scripts/build.sh` 两遍 rc 0，0 warning（第二遍输出仅 `Project build complete`）。
- host：`knob-test`（14 页 / 8 组 / Σest 91,648 + PATTERNS 命中矩形）、`state-test` 70/70、
  `seq-notes-test` 27/27、`screenshot_matrix --selftest` OK、`soak-selftest` PASS。
- 设备 `UI patterns` ⇒ `UI page=patterns (22)`。
- `UI MEM`：`registered=14 built=2 sum_est=91648`；
  `page id=22 title=PATTERNS state=built est=4096 delta=480 build_ms=32`（delta ≤ est）。
- `UI TAB SEQ` 落 SEQ 组；`UI SUB 2` ⇒ `page=patterns (22)`；`UI SUB 3` ⇒ `UI ERR sub 3`。
- `bash scripts/inject/nav.sh` PASS（WARN=0）：14 页 TAB 扁平整轮（…LIVE→PATTERNS→SONG…）、
  SEQ 组三子签与 `UI SUB 3` 越界、有序对矩阵含 `patterns`（SYS→SEQ：min 池剩余 43,076B）、
  `LIVEHASH 26D8039D` 入口==出口。

## PAT 读数（`task-24-device.log`）

- `PAT LIST piano`：FUNK BASS 16/8、MINOR GROOVE 32/12、OCTAVE PULSE 16/16、
  PAD PROGRESSION 64/16；`PAT COUNT piano n=4 bad=0`。
- `PAT LIST drum`：JUNGLE 64/75、TRAP ROLL 32/34、BREAKBEAT 16/18、
  FOUR ON THE FLOOR 16/18；`PAT COUNT drum n=4 bad=0`。
- `PAT LOAD piano 0 0` ⇒ `len=16 dropped=0 status="LOADED"`；
  `SEQ NOTES n=8 (0,2,36) (3,1,36) (5,1,39) (6,1,41) (8,2,36) (11,1,43) (12,1,41) (14,1,39)`
  与种子 `Funk bass` 一致；`PARAM 29` = 16。
- `PAT LOAD piano 3 0`（PAD 64 步）⇒ `len=64`、`SEQ NOTES n=16`、`PARAM 29` = 64（LEN 撑长）。
- 平铺（`task-24-tiling.log`）：轨 0 先 `PARAM 29 64`、清空后 `PAT LOAD piano 0 0`（16 步
  FUNK BASS）⇒ `len=64`、`SEQ NOTES n=32`，四段起点 0/16/32/48 与种子逐音一致。
- `PAT LOAD drum 0 3`（JUNGLE 64 步）⇒ `len=64`、`SEQ DSTEP step=0 on=11,08`（lane 0/4/11）、
  `PARAM 29` = 64。
- 鼓 rat 保留（`task-24-rat-preserve.log`）：先把 step 0 / lane 0 写成 `lvl=NORM rat=x3`
  （`SEQ DSTEP step=0 on=01,00 rat=02,00,00,00`），再 `PAT LOAD drum 0 3`（同 lane 新力度档仍为
  NORM）⇒ 回读 `on=11,08 lvl=00,00,00,00 rat=02,00,00,00`，lane 0 的 `rat` 未被归零。
- `PAT SAVE piano "TST T24" 0` ⇒ `status="SAVED"`；列表首项出现；`PAT RENAME piano 0 "TST T24B"`
  ⇒ `status="RENAMED"`；`PAT DELETE piano 0` ⇒ `status="DELETED"`，列表回 4 首种子。
- 走带中：`SEQ APPLY PLAY` 后 `PAT RENAME` / `PAT DELETE` / `PAT SAVE` 均回 `PAT ERR playing`；
  `SEQ APPLY STOP` 后删除成功。
- TAP：`TAP 682 96` ⇒ `-> PATTERNS kind=drum row=- select`；行/按钮 ⇒
  `row=0 action=select` / `action=load status="LOADING JUNGLE"`；`TAP 510 96` 切回 piano，
  Load 后 `SEQ NOTES` 与 FUNK BASS 一致。
- 收口：`SEQ PATTERN CLEAR 0/3` + `PARAM 29 16` 还原两轨，种子库仍 4+4、`bad=0`。

## 截屏目检（§5.4）

`patterns-default.png` / `patterns-drums.png`（矩阵 `matrix-20261209-063045`，2 条目 / 14 锚点 /
每条目后 `LIVEHASH 26D8039D` 不变）已用图像能力逐张读取：

- 页眉 `MIDI patterns` + `Piano roll` / `Drums` chip（选中实色、未选中 `panel_hi`）；
  上行组签 `SEQ` 与子签 `PATTERNS` 选中态正确。
- 8 行列表区内 4 行种子：缩略图（钢琴金色音符条、鼓橙色 lane 格）、名字、`16 steps - 8 notes`
  一类信息行、右侧 Load/Rename/Delete 三按钮；无花屏、撕裂、错位、缺色或残留脏区。
- 空行（第 5–8 行）为页面底色，符合「列表 8 行可见」设计；无豆腐块（信息行分隔符用 `-`，
  内置 Montserrat 没有 `·` 字形）。

## 与计划的差异（裁决）

1. **TAP 种类编号**：计划/规格写 `SLOOP_TAP_PATTERNS = 54`，但 5E-1 的 `SLOOP_TAP_TEXT` 已是 54。
   按枚举「只增不重排」，本任务追加为 **58**，并在 `sloop_ui.h` 的静态断言与
   `console-and-injection.md` 记录。代价：脚本若按 54 解析需按 58 改（本任务脚本已同步）。
2. **LEN 设置**：计划写「需要时 `CMD_PATTERN` LEN」，但 `CMD_PATTERN` 的 LENGTH 只做 ×2/÷2，
   不能设任意长度；按上游 `applyClip` 的语义改为 `CMD_SET_PARAM{P_SLEN=29}`（spec §2.4 的
   「撑到 clip 长度」）。代价：一条参数写命令，LOCAL/COMPANION 同一路径。
3. **鼓载入**：`CMD_STEP_WRITE` 只能表达合成轨，鼓 pattern 按 `pattern_model` 的约定每步
   一条 `CMD_DRUM_STEP_WRITE`（≤64 条），与卷帘/步对话框同一条状态层路径。
4. **信息行分隔符**：上游 `·` 在内置 Montserrat 14pt 中无字形（首版截图为豆腐块），改为 `-`。

## 文件

- `task-24-device.log` — 设备原始回显（命令 + 响应逐行）。
- `task-24-tiling.log` — 16 步 clip 在 LEN 64 轨上的四段平铺。
- `task-24-rat-preserve.log` — 鼓 pattern 载入时 `rat` 保留的设备复验。
- `patterns-default.png` / `patterns-drums.png` — 截屏证据（已目检）。
