# 5E-2 Task 10 — Samples 页重做（独立页）证据

日期：2026-12-08　分支：`feat/phase5e`　页：`APP_PAGE_SAMPLE`（id 8，SYNTH 组第 1 子签）

## 门禁结果

| 项 | 命令 | 结果 |
|---|---|---|
| 构建 ×2 | `scripts/build.sh` ×2 | rc 0 / 0；第二遍 `warning:` **0**（`build-1.log`、`build-2.log`） |
| host | `scripts/knob-test.sh` | 27 passed / 0 failed + view 2/2（`host-knob.log`） |
| host | `scripts/sound-test.sh` | 4 / 0（`host-sound.log`） |
| host | `scripts/state-test.sh` | 70 / 0（`host-state.log`） |
| host | `scripts/media-test.sh` | 43 / 0（`host-media.log`；含 `media_chop_zones` 的 `xlen` 修正用例） |
| 设备 | `UI MEM` | `page id=8 title=SAMPLE est=8192 delta=476`（≤ est）；`GROUP SYNTH sum_est=22528`、Σ 13 页 `sum_est=82944`、`registered=13` |
| 设备 | `UI TAB SYNTH` / `UI SUB 0` | `page=sample (8)`；`UI SAMPLE CHIP` → `UI ERR not_registered 8` |
| 设备 | 键盘 | `KEY 0x4C`（→）⇒ slot 1；`KEY 0x4A`（←）⇒ slot 0（`UI SAMPLE STATE`） |
| 设备 | Files 导入 | `UI SAMPLE OPEN` → 4 个 `.wav` → `PICK 0/1/2` → `SMP SRC` 根音 41/79/60、键域 `0–50 / 70–127 / 51–69` → `SEND` ⇒ `SMP JOB state=ok kind=files`、`SMP 0 USED name=BASSF2WA zones=3 kb=8` |
| 设备 | Chop 导入 | `UI SAMPLE MODE chop` + `MARK equal`（8 标记）→ `SEND` ⇒ `SMP JOB state=ok kind=chop`、`SMP 0 USED zones=8` |
| 设备 | 出声 | 轨 1 `engine=4`、`PARAM 63 8`；同拍 `KEY 0x42 down` + `ENG SNAP` ⇒ `trk k=1 … voices=1` |
| 设备 | TAP 全控件 | `transcript-tap-clean.txt`：槽下拉/菜单选槽与擦除、名字、Send、Play on、引擎卡、Files/Chop、Open/Pick/Close、Clear、文件播放/根音 ±/loop/键域 ±/删除、波形加/选标记、keep、len ±/Full、pos ±、Chop hits/sens/Grid/Equal/键垫基音/mode/loop/max len/Fit/All/None/Clear、键垫、删除标记——全部命中并回显 `-> SAMPLE …` |
| 视觉 | `sample-default.png` / `sample-files.png` / `sample-chop.png` | 已读 PNG 目检：页眉/引擎 6 槽卡/模式 chip/文件行/波形 + 标记 + 键垫无花屏、撕裂、错位；键域显示 `C-1-D3` / `A#4-G9` / `D#3-A4`；Chop 8 标记与 8 个实色键垫一致。对照 `third_party/sloop-fm1-go/screenshots/5.png` 的结构（页眉槽名/Send/Play on、Files/Chop、波形 + 选中 chop 面板、底部键垫）一致 |

## 已知差异 / 说明

- 波形用 `sample_src_peaks` 的 304 桶 min/max 缓存（PSRAM 静态）按需重画，而不是像素位图；
  可见结果相同、内存更省（单次绘制 304 根竖线）。
- 文件行播放 / Chop 试听只改状态行（当前没有采样预览 API）；实际出声走引擎的 SAMPLE
  zone（已用 `voices=1` 验证）。
- `media_chop_zones` 修正：原 `n` 参数被同时当成 chop 数与采样数，第二个起的所有 chop 被
  `s >= e` 跳过（8 标记只产出 1 zone）。改为显式 `xlen`；`media-test` 43/43 覆盖。

## 原始回显

- `transcript-task10.txt`：页/预算/键盘/Files 与 Chop 导入/出声。
- `transcript-tap-clean.txt`：Files 与 Chop 的全控件 TAP 回显 + 文本模态 STAT。
- `fix-tap-echo.log`：复审修复后的补测——空白波形回 `op=add d=+1`；文件行键域
  `hi −` / `hi +` 两段都命中（`range value=49 delta=-1` / `value=50 delta=+1`）。
