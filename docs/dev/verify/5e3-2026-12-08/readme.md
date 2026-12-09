# 5E-3 Task 14 证据：Drum synth 页重做（kit 行 + 四张参数卡 + 16 lane + Store 横幅 + 命名）

日期：2026-12-08（`feat/phase5e`）。设备：M5Stack Tab5（ESP32-P4，MIPI-DSI）+
FM-1（SLOOP 2.8.5 / proto 12，USB 已接）。

## 门禁读数

| 项 | 结果 |
|---|---|
| 构建 ×2 | rc 0 / 0，第二遍 `warning:` **0**（`build-1.log` / `build-2.log`） |
| 烧录 | 3× `Hash of data verified`（`flash.log`） |
| host | `knob-test` 28 例 + view 2、`sound-test` 4、`synth-test`、`state-test` 70、`fm1-state-test` 44，全部 rc 0 |
| 设备自检 | `device-selftest.py` **182/182** PASS、`selftest-heap.py` PASS、`desc-check.py` 10/10 + live 2/2 + negative 7/7（最终固件含 `d4c234a`） |
| 页面预算 | `UI MEM page id=12 title=DSYN state=built est=8704 delta=3068 build_ms=6`（≤ est） |
| SYNTH / 全表 | SYNTH Σ est **24,064**、13 页 Σ est **84,480**（`inject.py`/`knob_test.c` 镜像） |

## 设备行为（LOCAL）

`dsyn-tap-coverage.log`：kit chip / Use / Reset / From / Copy / Name（模态）/ lane 垫 /
NOISE 旋钮 / `UI DSYN KNOB` 字段写 / Store 全部命中并有 `-> DSYN …` 回显；
`dsyn-all-taps.log`：16/16 lane 垫与 27/27 旋钮逐个 TAP，全部回 `action=LANE` /
`card=… knob=… select`（首轮 24/27 暴露 `sloop_ui_text_tap` 在模态关闭时仍吞
DEL/OK 矩形的问题，已由 `d4c234a` 修复后复跑）。Use 把鼓轨
`P_E0` 写到 43（SYN2）后已还原 42，Store 后 dirty=0。

`dsyn-roundtrip.log`：lane 1 写 WAVE=2/PITCH=12/DECAY=20/LEVEL=180 + CRUSH 85 ⇒
`DSYN GET k=0 l=1 … 02010C000314001460395C16640043235200000000B4` ⇒ `DSYN STORE`（dirty 0）
⇒ esptool 硬复位 ⇒ 同一字节串与 crush=85 保持；lane 0 未被改动。收尾把 kit 0/1 还原为
工厂源并 STORE。

## 设备行为（COMPANION，FM-1 已接）

- `SYNC DSYN 0` 与页面读到的 lane/字段一致（`dsyn-companion-store-rc3.png` 截屏帧）。
- 页面改 lane 1 WAVE：`UI DSYN KNOB` → 防抖 PUT → `SYNC DSYN 0` 读回 `03`；随后用
  `DSYN SET 0 1 0 1` 还原为 `01`（原始 lane 1 字节）。
- 播放中 TAP Store：`SYNC DSYN 0` 读到 `rc=3`，页面状态行 `STOP BEFORE STORE`（截屏）。
- `Reset` 在 COMPANION 回 `RESET: LOCAL ONLY`（不写设备）。

## 截屏目检

已用视觉读图检查 `dsyn-default.png` / `dsyn-noise.png` / `dsyn-lanes.png`：

- 无花屏、撕裂、错位、缺色或残留脏区；
- 页眉 `Drum synth` + `SYN1 ▾` + `808` + `Reset` + 状态行；Store 横幅/动作行/说明与
  `6.png` 的结构一致；
- 四张卡（TONE 11 / NOISE 7 / FILTER 5 / OUTPUT 2 + CRUSH/S&H）名称、环、值与卡内命中
  矩形一致；焦点框在 WAVE（default）、NOISE（noise）、DRIVE（lanes）上；
- 底部 16 lane 垫完整，`KICK`（default）与 `LOW TOM`（lanes）为实色选中；
- `dsyn-companion-store-rc3.png` 的右上状态行为红色 `STOP BEFORE STORE`。

## 未覆盖

- `synth.sh` 全量（SAMPLE/FM6P/COMPANION 段）属 Task 15；本任务只验证 DSYN。
- 物理触摸手感/长按不在 TAP/`UI DSYN KNOB` 注入范围；键盘 ↑/↓ 已在 ④ 的 FCUT 用例覆盖。
- `UI DSYN KNOB` 只覆盖旋钮拖动；TAP 对旋钮只设焦点（与 SOUND 页同一语义）。
