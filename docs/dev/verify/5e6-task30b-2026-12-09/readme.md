# 5E-6 Task 30B 证据：Samples 页 Record 入口（5 s take → 采样源）

> 关联：5E 计划 Task 30 Step 2（页面入口）、Task 30A 的 `take_to_pcm`、Samples 页
> （`page_sample.c`，5E-2 起的 FILES/CHOP 双模式）。分支 `feat/phase5e`。

## 1. 交付

- `SLOOP_SAMPLE_CTL_RECORD`（只增不重排）+ FILES 动作行 `Record 5s` chip（x=256,y=120,w=112,h=32；
  提示文本区右移 268→380、宽 790→666）。
- 页内 5 s take 状态机：点按 = `sloop_rec_monitor(true)`（仅当原本没开）→
  `sloop_rec_record_ex(true,false)`；`page_sample_update` 每拍检查 5 s 到点 → `rec_finish()`：
  `sloop_rec_record(false)` → `take_to_pcm` → 声道平均 → `media_resample_to(22050)` →
  `media_normalize(30000)` → `sample_src_add_pcm("REC", root 60)`；提前再点 = 提前收尾；
  离页/换模式 = 按完成路径收尾一次。
- chip 文案：idle `Record 5s`、录音中红色 `Stop (n s)`、`uac != 1` 灰；状态行
  `REC`/`ADDED`/`NO FM-1`/`NO SD`/`NO TAKE`/`NO MEM`/`NO ROOM`。
- `console` TAP 回显：`-> SAMPLE action=record state=<1 录 / 2 加入 / 0 空闲 / <0 失败> status="…"`。
- `sloop_ui` 组件新增 `sloop_rec` 依赖（页面用媒体服务，与既有 `sample_src_*` 同层）。

## 2. 验证

| 项 | 结果 | 文件 |
|---|---|---|
| 构建 ×2 | rc 0 / 0，`warning:` 0 | `build-1.log`、`build-2.log` |
| `knob-test` / `state-test` | 通过 / 71/71 | `host-knob.log`、`host-state.log` |
| 设备 TAP | `TAP 312 208` → `-> SAMPLE action=record state=1 status="REC"`；5 s 后状态 `ADDED`，`SMP SRC LIST` 出现 `name="REC" … frames=110313`（5.003 s @22 050） | `device-tap-record.log` |
| 收尾 | `REC INFO recording=0`、`file=/sdcard/REC/FM1_20261209-062733.wav`、`crc=0x8205735d`；`monitoring` 回到点击前的 0 | 同上 |
| 音频 | `ENG PERF xrun=0 late=0`、`duty_mean 10.73%`、`internal_min 65,196` | 同上 |
| 截屏 | `sample-record.png`：chip 矩形（屏 y=208..240、x=256..368）panel 填充 **43.4%**、accent 文本 **672 px** | `pixel-check.txt` |

## 3. 已知边界

- 采样源总容量 `SAMPLE_SRC_MAX_FRAMES = 162,816` 帧（7.38 s @22 050）：**5 s take 只能放一次**，
  第二次点按会 `NO ROOM`（不丢已有源）。这是采样源模型容量，不是录音失败。
- `uac != 1` 的灰 chip 与 `NO FM-1`/`NO SD` 失败路径未在真机触发（需拔 FM-1/SD，无人值守禁止）。
- `rec_finish()` 的停止/转码/追加跑在 LVGL 30 ms 拍里（阻塞 ~几十 ms）；Task 31 的 Recorder 页
  若做同样的事，需要评估是否移到工作壳任务。
- 验证命令 `SMP BUILD 0 chop` 覆盖了 FM-1 的 USR1（上一内容也是本阶段的测试采样
  `TAKE0001`）；这是该命令的固有副作用，已记录。
- SD 上本次产生的 `/REC/FM1_*.wav` 已全部删除。
