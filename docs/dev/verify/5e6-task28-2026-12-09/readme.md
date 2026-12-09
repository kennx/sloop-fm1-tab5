# 5E-6 Task 28 证据：`sloop_rec`（UAC1 采集环 + 监听混音 + `REC` 诊断）

> 关联：5E 规格 §3.2/§6.1、5E 计划 Task 28、`docs/design/015-uac-audio-path.md`（本任务定稿）、
> `docs/deferred-issues.md` DI-112/DI-113（未在本任务关闭）。分支 `feat/phase5e`。

## 1. 交付

- 新组件 `firmware/components/sloop_rec/`：`sloop_rec.c`（生命周期/状态/监听混音）、`uac.c`
  （唯一 UAC 打开路径：install → open(VID/PID 0x1209:0x0001, iface 2) → alt 选率 → start →
  连续 read）、`ring.c`（PSRAM 单产单消环，393,216B ≈ 2.18 s @44.1k 立体声）。
- 新 `firmware/main/app_audio.{h,c}`：全仓库唯一的 `sloop_hal_audio_start` 调用点，
  渲染顺序 = `sloop_core_render` → `sloop_rec_mix`（联动下引擎已被 mute，UAC 是唯一声源）。
- 删除 `firmware/main/uac_probe.{h,c}`；`grep -rn "uac_probe" firmware/` 无结果。
- `console`：`REC INFO | MONITOR on|off | START | STOP`；`FM1 UAC INFO|READ` 保留原回显，
  转调 `sloop_rec`（同一常驻流）。
- `app_media_t.rec`（`app_rec_t`）投影：`state_refresh_media_locked` 每拍整份拷贝。
- 类型避让：`sloop_seq.h` 的 `sloop_rec_state_t`（音序录音）改名 `seq_rec_state_t`，
  枚举常量不变——与 `sloop_rec.h` 的新类型同名冲突，C 只有一个命名空间。
- 监听预填：`REC MONITOR on` 先攒 2048 帧（46 ms @44.1k，上限 300 ms）再开消费；
  否则起流头 10 s 会有 4–5 次欠载（实测）。
- 断链：`usb_fm1_get_status()` 的 `link` 消失 ⇒ stop/close、清环、**关监听**
  （避免空环把 `under` 刷成噪声）。

## 2. 机器验证

| 项 | 结果 | 文件 |
|---|---|---|
| 构建 ×2（+ 复审修复后一遍） | rc 0 / 0 / 0，三遍 `warning:` 0 | `build-1.log`、`build-2.log`、`build-3-review-fix.log` |
| `scripts/sloop-rec-test.sh`（新） | **PASS**（写读/回绕/溢出丢最旧/欠载） | `ring-test.log` |
| `scripts/state-test.sh` | 70/70 PASS | `state-test.log` |
| `device-selftest.py` | **182/182**（identical 182 / mismatch 0 / health 0） | `device-selftest.out` |
| 唯一 open 路径 | `sloop_hal_audio_start` 只剩 `app_audio.c:16`；`uac_host_*` 只在 `sloop_rec/uac.c` | 见 §3 |

## 3. 设备读数（FM-1 已接 USB-A，无人值守）

```
REC INFO uac=1 rate=44100 ch=2 bits=16 monitoring=0 recording=0 frames=0 bytes=0 peak=0,0 gr=0 clip=0 xrun=0 under=0 over=0 file=-
FM1 UAC alt=1 rate=44100 ch=2 bits=16 subframe=2 format=1 freqs=44100,48000
FM1 UAC iface=2 alts=1 pick_alt=1 rate=44100 ch=2 bits=16

# REC MONITOR on → 10 s 后
REC INFO ... monitoring=1 frames=444718 bytes=1778872 ... xrun=0 under=0 over=0

# 10 分钟监听（opencode 会话，601 s）
frames=26517213（≈44,120 帧/秒）under=0 over=0 xrun=0
ENG PERF xrun 0→0，duty_mean 9.80% → 9.99%，internal_min 68,112

# REC START → 5 s → REC STOP
REC STOP frames=223148 bytes=892592          # ≈ 44.6k 帧/秒
# 本机复核（另一 boot）
REC STOP frames=225005 bytes=900020
FM1 UAC READ 1000 → frames=44079 bytes=176316 peak=0 under=0 over=0
FM1 STATUS link=ready（采集流不影响 MIDI 会话）
ENG MEM internal_free=68439 internal_min=68252
```

`peak=0` 是 FM-1 空闲输出静音（不是读失败，与 5E-1 口径一致）。

## 4. 操作员待办（未验证，未伪造）

- 拔掉 USB-A（FM-1 不在）⇒ `REC INFO` 应 `uac=0 rate=0`、`REC MONITOR on` 应
  `REC ERR no_uac`。
- 把 FM-1 的 `AUDIO > USB RATE` 改成 48 kHz ⇒ `REC MONITOR on` 应
  `REC ERR unsupported`（Task 29 补 SRC 后可用）。
- 扬声器听音：`REC MONITOR on` 后 FM-1 播放应从 Tab5 扬声器听到（本任务的自动化只证明
  frames 增长 + `xrun=0`）。

## 5. 未覆盖 / 已知边界

- 48 kHz 设备的监听（SRC）与模式切换顺序（进 COMPANION 静音→开监听；回 LOCAL 关监听→
  解除静音）留给 Task 29。
- `REC SELFTEST`、WAV 写盘、`sloop_rec_analyze`（频谱/波形/声像/电平）留给 Task 30/31。
- `internal_min` 68,112（门线 61,440）；UAC 驱动安装 −396B 内部、两条 PSRAM 任务栈与 TCB
  −712B，自有常驻 ≤512B。
