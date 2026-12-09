# 5E-6 子阶段门禁证据（2026-12-09）

> **后续（2026-12-09 同日）**：本目录的 `seq` 红项已关闭——根因是 `fm1_state` 整轨装载期间到达的
> `RELOAD` 被装载完成吞掉（DI-96 ①），修复 `1bc635a`，复跑全绿；证据与六轮读数见
> `docs/dev/verify/5e6-task33b-2026-12-09/`。本目录保留的是红项的原始读数。

> 关联：5E 计划 Task 33、`docs/deferred-issues.md` DI-96（`SYNC STEPS` 瞬时不符，**本轮持续复现**）、
> ADR-015。分支 `feat/phase5e`，最终固件 = `774859f`（+ 本提交前的修复组）。

## 结论（诚实状态）

| 门禁项 | 结果 |
|---|---|
| 构建 `--clean` + 第二遍 | **rc 0 / 0**，两遍 `warning:` 0 |
| 烧录 | `Hash of data verified` |
| `recorder.sh` | **PASS**（WARN=0，`LIVEHASH` 入口==出口） |
| `synth.sh` | **PASS**（WARN=0，含修复后的 ③ Load B1→Send） |
| `nav.sh` | **PASS**（WARN=0） |
| `seq.sh` | **❌ 红**（本轮 3 次：2/2/7 条 FAIL，全部落在 DI-96 的两处现象：⑨a `SYNC STEPS == 设备`、⑨a2 拖拽/缓存） |
| `UI MEM` | **PASS**：15 页全部 `0 < delta ≤ est`、`registered=15 sum_est=99840`、`GROUP REC built=1` |
| 10 分钟监听（不在 Recorder 页） | **PASS**：`under=0 over=0 lock=0 xrun=0 late=0`、`internal_min 66,800`、duty 10.42% |
| 10 分钟监听（Recorder 页可见，2 分钟读数） | `xrun+1 late+67`、duty 9.65→20.99% —— 页面重绘+15 Hz FFT 的已知代价（见下） |

## 本轮在门禁中发现并修掉的缺陷（都已入库）

1. `b36a906` **FM6 页 Load→Send 静默不发**（synth ③ 稳定红）：`buf_editor` 的 applied 基线
   改为 live，Load 后 dirty 真实反映差异。
2. `856e0de` **SCR 不再 quiesce 输入**（seq ⑨a2 拖动被取消）：只暂停页面重绘
   （`sloop_ui_render_pause`），截屏仍无撕裂。
3. `bb95ba9` **分析器独立任务 + 44.1k 直通填充度闭环**：FFT 不再占采集任务；FM-1 与 I2S
   的 44.1k 时钟差 ~0.3% 用 ±0.5% 比例修正（整帧补/丢）。
4. `774859f` **分析器只在 Recorder 页可见时跑**：离开页面后台零负载，10 分钟监听
   `xrun` 从 +3 回到 **0**。
5. `bc75eca` seq 的 `SYNC STEPS` 比较改 ≤2 s 有界轮询（DI-96 的时序容差，不放宽断言）。

## 未通过的项：`seq.sh`（DI-96）

三次运行（同一固件、每次硬复位 + 30–45 s）：

- run1：⑨a `SYNC STEPS 4` 与设备不符（note0 61 vs 64）+ ⑨a2 拖拽态提前消失；
- run2：同两处（缓存 57 vs 64）；
- run3：7 条 —— ⑨a 的 +12/-12 之后 **FM-1 的 T0 步数据与 Tab5 缓存/`SEQ NOTES` 互相不一致**
  （设备直读 52、缓存 61），⑨a2 的播种/选择因此全偏。

这与 DI-96（5D-1b 起登记的「`SYNC STEPS` 瞬时不符」）是同一现象，但本轮**持续复现**而不是瞬时。
三次失败运行都执行了场景的 `finally` 还原（`LIVEHASH` 入口==出口 6D11DE02），但 FM-1 的 T0
步数据可能在第一次失败时已偏离，后续运行在偏离的基线上继续。**没有证据表明与 5E-6 的
`sloop_rec`/SCR/FM6 页改动相关**（这些改动不写 FM-1 的步数据；synth/nav/recorder 均绿）。

## 已知边界

- `recorder recording` 的矩阵取帧仍用 `UI QUIESCE on` + console `REC STOP`（录音+SD 写盘时
  SCR 的 1.8 MB 流会尾部超时，见 Task 32 证据）。
- Recorder 页可见 + 监听时，页面重绘 + 15 Hz FFT 会带来偶发 `late`（2 分钟 +67）与一次
  `xrun`；离开页面（分析器关）后 10 分钟零 xrun。若收口要求「页面可见时也 xrun=0」，
  下一步应把页面的分析器重绘降到 10 Hz 或改为脏矩形。
