# 5E-6 Task 29 证据：监听 SRC（48k→44.1k）、失锁纪律与模式切换顺序

> 关联：5E 计划 Task 29、`docs/design/015-uac-audio-path.md`（本任务定稿 §5/§7）、
> `docs/deferred-issues.md` DI-112（FATFS 4KB，未关闭）。分支 `feat/phase5e`。

## 1. 交付

- 新 `sloop_rec/src/src.{h,c}`：流式分数步长重采样（`rec_src_process` 跨块保持插值相位，
  `rec_src_set_ppm` 把步长钳在 ±0.2%）。纯 C11 + `<math.h>`，host 直接编译。
- `sloop_rec_mix`：44.1k 直通；48k 走 160/147 分数步长；缺输入补零（静音，不静音切换）；
  填充度 `[0.25 s, 1.4 s]` 越界**边沿**计 `lock`，>1.4 s 丢到 ~0.5 s，区间内每 64 块
  ±200 ppm 微调（不逐块抖动）。
- `REC MONITOR on` **非阻塞**：只开采集端、清计数，预填（22,050 帧 = 0.5 s @44.1k）由音频任务
  在 `sloop_rec_mix` 判断——console/UI/状态锁上下文都可调用（Task 31 的页面与 `state_set_mode`
  都要用）。
- `sloop_state` 新增模式切换音频钩子 `state_set_mode_audio`：进 COMPANION = 静音 → 停走带 →
  钩子（开监听）；回 LOCAL = 钩子（关监听）→ 恢复会话 → 解除静音。`main.c` 注册
  `sloop_rec_monitor(to == APP_MODE_COMPANION)`。
- `REC INFO` 追加 `lock=<n>`；`app_rec_t` 追加 `lock`（只增字段）。
- `src.c` 的相位下界钳在 -1（复审修复 `ff1fefd`）：连续 1 帧小块不再无限后退。

## 2. 机器验证

| 项 | 结果 | 文件 |
|---|---|---|
| 构建 ×2 | rc 0 / 0，两遍 `warning:` 0 | `build-1.log`、`build-2.log` |
| `scripts/sloop-rec-test.sh` | **PASS**：环 5 例 + SRC 6 例（长度比 4410±1、1 kHz 幅度/RMS ≤0.5 dB、跨块 ±1 LSB、1 帧块相位有界、直通逐字节、±200 ppm） | `src-ring-test.log` |
| `scripts/state-test.sh` | **71/71**（新增模式钩子用例） | `state-test.log` |
| 设备 `REC INFO` / `MONITOR` | 见 §3 | `device-check.log` |
| 10 分钟监听（opencode 会话） | **under=0 over=0 lock=0 xrun=0**，601 s `frames=26 522 511`；`duty_mean` 9.70%→9.92%，`late=0` | `opencode-10min-monitor.txt` |

## 3. 设备读数（FM-1 已接，44.1k，无人值守）

```
REC INFO uac=1 rate=44100 ch=2 bits=16 monitoring=0 ... lock=0
REC MONITOR on                     # 立即返回（非阻塞）
REC INFO ... monitoring=1 ... lock=0
10s 后 REC INFO ... frames=450006 ... under=0 over=0 lock=0
SYNC MODE companion → mode=companion；REC INFO monitoring=1；ENG OUT muted=1   # 先静音后开监听
SYNC MODE local     → mode=local；    REC INFO monitoring=0；ENG OUT muted=0   # 先关监听后解除静音
ENG MEM internal_free=68411 internal_min=68120
FM1 STATUS link=ready（采集流不影响 MIDI 会话）
```

## 4. 未覆盖 / 操作员待办

- **48 kHz 端到端**：SRC 数学由 host 用例覆盖；设备侧只有 44.1k 直通。把 FM-1 的
  `AUDIO > USB RATE` 改成 48 kHz 后 `REC MONITOR on` 应仍出声、`lock/under/over` 不持续增长
  —— 属面板设置，无人值守不改，列为操作员待办。
- 听音（监听混音实际听到 FM-1 的声音）仍是操作员项。
- 失锁的极端场景（拔掉/重插、FM-1 停止供流）未制造；`lock` 边沿计数只在 host 与代码评审层验证。

## 5. 已知边界

- `sloop_rec_mix` 的失锁丢弃用 `rec_ring_read` 循环，丢弃本身也会让 `under` 加 1（环读不足）；
  这是既有计数语义，Task 32 的判据按「监听稳态下不持续增长」写。
- `lock` 不区分「欠载」与「溢出」，两者都算失锁（spec 的 `<0.25 s` / `>1.4 s`）。
