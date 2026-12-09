# 5E 阶段收口门禁（2026-12-10）

- 分支：`feat/phase5e`（只合回 `dev`，不合 `main`）
- 固件：`8ee1af7` 之后的最终构建（`build-clean.log` / `build-2.log` / `flash.log`）
- 关联：`docs/dev/closeout-phase5e.md`、`docs/superpowers/plans/2026-12-08-5e-sound-design-patterns-recorder.md` Task 34/35
- 设备条件：Tab5 `/dev/ttyACM0`；FM-1 已接（`link=ready`、proto 12、`FELUCCA SLOOP 2.8.5`）；SD 已插

## 1. 构建 / 烧录 / host

| 项 | 结果 | 证据 |
|---|---|---|
| `build.sh --clean` | rc 0，`warning:` 0 | `build-clean.log` |
| `build.sh`（第二遍） | rc 0，`warning:` 0 | `build-2.log` |
| `flash.sh` | 3 × `Hash of data verified` | `flash.log` |
| host 14 项 | 全 rc 0：golden 182（0 changed）、`seq` 63 + persist、`state` 71、`knob` 32 + `view` 2、`sound` 4、`seq-notes` 27、`synth`、`media`、`sloop-rec`、`editor-proto`、`usb-fm1` 14、`fm1-ctrl` 22、`fm1-state` 48、`fm1-sync` 45 | `host-*.out` |

## 2. 注入场景（16 条，各前置硬复位 + 35 s）

首轮（`status.txt`）：12 条 PASS；4 条红，均已定位并修复/复跑：

| 场景 | 首轮 | 原因与处理 | 复跑 |
|---|---|---|---|
| `live` | 1 FAIL（④ TAB 下一页） | 5E-5 起 SEQ 组三子签：LIVE 的下一页是 PATTERNS，不是 SONG；断言随之改 | ✅ `live-2.out` |
| `params` | 21 FAIL（SAMPLE 段） | 5E-2 重做后的 SAMPLE 页没有旧的槽管理行/引擎旋钮：段重写为槽下拉（8 行菜单）+ 选槽/擦除 + 页预算 | ✅ `params-2.out` |
| `step_edit` | 4 FAIL（⑥c） | ⑥c 的「没发」基线没有扣 RELOAD 驱动的 SONG 刷新 2 条（`song_service` 用同一个 enqueued）；基线改到刷新落定后 | ✅ `step_edit-2.out` |
| `sync` | 1 FAIL（⑩h `loads`） | op 8 组尾部 RELOAD 被按外源处理（DI-95 的失败方向）⇒ `loads +3`；复跑 +0 | ✅ `sync-2.out` |

`sequence` / `synth` / `sys` / `patterns` 各复跑一次：见 `*-2.out`（全 PASS）。全部场景的 `LIVEHASH` 入口==出口。

`store` 的 DI-68 残余漂移按约定记 WARN（`store-1.out` 末行）；`sync` 的 section LOAD/STORE、有链时的停链与
`step_edit` ⑦ 是 `[操作员待办]`（不计 PASS/FAIL）。

## 3. 设备自检 / 工具 / 矩阵

| 项 | 结果 | 证据 |
|---|---|---|
| `device-selftest.py` ×2 | 182/182 各一次 | `device-selftest-{1,2}.out` |
| `selftest-heap.py` | 第二次 Δ36B、收尾 66,951B（≥61,440） | `selftest-heap.out` |
| `desc-check.py` | 全过（含 live 抽样与越界拒绝） | `desc-check.out` |
| 截屏矩阵 | 38 条目（2 SKIP：`recorder-no-link`、`device-no-link` 需拔 FM-1）/ 232 锚点 / 每条目后 `LIVEHASH` 不变 / 复位重试 0 | `matrix-3.out` |

矩阵首轮曾在 `sound-scrolled`/`sound-collapsed` 红：镜像按「无 FM6 银行行」算（视口顶差 48px），而入口工程
轨 0 是 FM6；三条 SOUND 条目改为 `ensure_engine(r, 0)`（换到非 FM6 轨并在条目后还原）后全绿
（`matrix-sound-2.out` 为 6/6 的定点复验）。`recorder-recording` 的 `UI QUIESCE on` 在录音+写盘时实测 4.6 s，
脚本超时从 3 s 放宽到 12 s（`screenshot_matrix.py`）。

## 4. soak（1800 s / 60 s / save 窗口 900 s）

`soak-3.out`，rc 0：16 次采样（1801 s）、`xrun` 窗口增量 0（含 save 窗口）、`streaming=1`、内部堆
66,503 → 66,479B、`internal_min` 62,408（≥61,440）、`duty_window` 最大 **38.86%**（≤40%）、末次累计
`duty_mean` 21.57%、无 panic/WDT。本轮修了 soak 自身两处测量缺陷（save 窗口后的采样节奏、save 窗口
占空比只记录不判），详见 `docs/dev/closeout-phase5e.md` §6。

## 5. 未覆盖（操作员）

- 矩阵两条 `no-link`（拔 FM-1）、`sync` 的 section LOAD/STORE 与有链停链、`step_edit` ⑦ `STEP_CHANGED`；
- 听音（扬声器 / 耳机 / UAC 48k）、真机触摸手感、PNG 人眼目检（本轮自动化不读图）。

## 6. 合并后复验（`dev`，2026-12-10）

`b844613` 合并到 `dev` 后的合并版固件：`build.sh` rc 0 / `warning:` 0、烧录 3× `Hash of data verified`；
`patterns` ✅、`synth` ✅、`nav` ✅、`recorder` 首轮 TAP Stop 撞 LVGL 锁超时（录音+写盘占锁）→ `4caf8d2`
加有界重试后复跑 ✅。四条场景 `LIVEHASH` 入口==出口；详见 `docs/dev/closeout-phase5e.md` §7。

