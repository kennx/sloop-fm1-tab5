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
- `src.c` 的固定块输入长度由 `rec_src_need_in(s,n)=ceil(pos+n*step)` 决定（256 帧块 =
  278/279 帧）。复审 C1 修正 `0538c88` 删除了 `ff1fefd` 的 -1 钳位：钳位只掩盖
  「固定 280 帧/块」的相位越界（等效 280/256 = +0.49% 变调与 172 Hz 咔哒），不是修复。

## 2. 机器验证

| 项 | 结果 | 文件 |
|---|---|---|
| 构建 ×2 | rc 0 / 0，两遍 `warning:` 0 | `build-1.log`、`build-2.log` |
| `scripts/sloop-rec-test.sh` | **PASS**：环 5 例 + SRC 7 例（长度比 4410±1、1 kHz 幅度/RMS ≤0.5 dB、跨块 ±1 LSB、**256 帧块按 need_in 喂 278/279 帧跑 600 块与线性参考 ≤2 LSB（C1 回归）**、1 帧块相位有界、直通逐字节、±200 ppm） | `src-ring-test.log` |
| `scripts/state-test.sh` | **71/71**（新增模式钩子用例） | `state-test.log` |
| 复审 C1 的隔离检出（`0538c88`） | 构建 ×2 rc 0/0、`warning:` 0/0；`sloop-rec-test`（环 5 + SRC 7，block feed 0.49 LSB）、`state-test` 71/71 | `postfix-{build-1,build-2,sloop-rec-test,state-test}.log` |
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

## 5. 复审 C1（`0538c88`）

`ff1fefd` 的 -1 钳位不是修复：混音按固定 `ceil((n-1)*step)+2 = 280` 帧/块喂入，256 帧
输出只推进 `256*step = 278.64` 帧，每块多 1.36 帧；钳位让相位每块重置，等效
`280/256 = +0.49%` 变调与 172 Hz 咔哒。`0538c88` 改为 `rec_src_need_in`（278/279 帧），
host 600 块与精确线性参考差 **0.49 LSB**、相位恒在 (-1,0]。本证据的 10 分钟设备读数在
`0538c88` 之前采集，但 44.1k 直通路径未受 C1 影响；`0538c88` 在隔离检出上构建 ×2
（0 warning）并跑过 `sloop-rec-test`/`state-test`。

## 6. 已知边界

- `sloop_rec_mix` 的失锁丢弃用 `rec_ring_read` 循环，丢弃本身也会让 `under` 加 1（环读不足）；
  这是既有计数语义，Task 32 的判据按「监听稳态下不持续增长」写。
- `lock` 不区分「欠载」与「溢出」，两者都算失锁（spec 的 `<0.25 s` / `>1.4 s`）。
