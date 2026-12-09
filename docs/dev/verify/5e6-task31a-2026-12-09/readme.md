# 5E-6 Task 31A 证据：压限配置与分析器快照（`REC DYN` / `REC AN`）

> 关联：5E 计划 Task 31（页面数据面）、`sloop_dyn`（Task 27）、`sloop_spec`（Task 27）。
> 分支 `feat/phase5e`；31B 的页面只读本任务的两组接口。

## 1. 交付

- `sloop_rec_set_dyn(const sloop_dyn_cfg_t*)` / `sloop_rec_dyn(...)`：压限配置（10 个字段），
  每次 `REC START` / `REC SELFTEST` 在开始时快照给写盘任务（take 中改页面不影响本次文件）。
- `sloop_rec_analyze(sloop_rec_an_t*)`：频谱 192 点（`sloop_spec`，4096 点 Hann FFT，15 Hz）、
  波形 256 列单声道 min/max（右缘最新）、声像（左右 RMS 能量差 -100..100）、
  电平双通道峰值（×0.92/周期保持）、clip、valid。
- 采集任务每 ≥66 ms 跑一次分析（FFT 只在这里，不碰音频任务）；监听关闭时 `valid=0`、
  保留最后一帧频谱。
- 分析器缓冲与**快照本身**都在 PSRAM（`b244361`）：内部堆留给 DI-112 的 4KB 冲击缓冲。
- console：`REC AN`、`REC DYN`、`REC DYN COMP|LIM on|off`、`REC DYN SET <field> <int>`
  （范围校验，越界 `REC ERR invalid` 且配置不变）。

## 2. 验证

| 项 | 结果 | 文件 |
|---|---|---|
| 构建 ×3 | rc 0，`warning:` 0 | `build-{1,2,3-psram}.log` |
| host `sloop-rec-test` / `state-test` | PASS / 71/71 | `host-*.log` |
| `REC DYN` 往返 | `comp=1 thr=-30 ratio10=40` 读回一致；`REC SELFTEST 5` → `REC INFO gr=-12`（-12 dBFS 正弦、thr -30、4:1 理论 ≈-13.5，含软拐点） | `device-dyn.log` |
| 关压限 | `REC DYN COMP off` → `REC SELFTEST 5` → `gr=0` | 同上 |
| 越界 | `REC DYN SET ratio10 5` → `REC ERR invalid`（配置不变） | 同上 |
| `REC AN`（监听中，FM-1 空闲） | `valid=1 peak_db=-120.0 level=0,0 pan=0 clip=0`（静音 = 正确） | `device-an.log` |
| `REC AN`（监听关） | `valid=0` | 同上 |
| 内部堆 | 快照留在内部时 `internal_min 63,312`；移 PSRAM 后 `internal_free 66,699 / min 66,176` | `device-psram.log` |

## 3. 已知边界

- **带信号的分析器数值未在设备上观测**：FM-1 空闲输出静音（`peak_db=-120`），放音需要 FM-1
  面板操作（无人值守禁止）。FFT/波形/声像的数学由 Task 27 的 host 用例（sine 峰位/幅度）与
  Task 29 的 SRC 用例间接覆盖；页面像素/数值门禁留 Task 32。
- 波形语义按本任务头注释定为「一列 = 一个分析周期（66 ms）的单声道 min/max」，不是逐帧；
  页面 31B 按此投影。
- `late` 在 5 s take 期间偶有 1–2 次（SD 写盘的单块迟到，`xrun=0`），见 Task 30A 证据。
