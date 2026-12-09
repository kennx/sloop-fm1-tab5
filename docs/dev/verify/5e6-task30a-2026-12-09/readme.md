# 5E-6 Task 30A 证据：WAV 写 SD、命名、`REC SELFTEST`、`take_to_pcm`

> 关联：5E 计划 Task 30、`docs/design/015-uac-audio-path.md`、`docs/research/m-wave-fm1-hardware.md`（UAC 事实）。
> 分支 `feat/phase5e`；设备 `feat/phase5e` + 本任务提交。

## 1. 交付

- `sloop_rec/src/writer.{h,c}`：1 MB PSRAM 写环 + 写盘任务（PSRAM 栈 4,096B、优先级 3），
  32 KB 一块、按 512 B 小块 `fwrite`（避开 SDMMC 的 8 KB 内部 bounce），`sloop_dyn` 在写盘任务里
  处理（默认全关，页面开关留 Task 31），停止时排空 → 回填 44 B 头 → flush/close，PCM 增量 CRC32。
- `sloop_rec/src/name.{h,c}`：`<prefix>_<yyyymmdd-hhmmss>`（`+date` + 有效时钟）或 `<prefix>_<NNNN>`
  序号回退；前缀 1..24 字符 `[A-Za-z0-9_-]`，默认 `FM1`；`REC START OVERWRITE` 才允许覆盖。
- `firmware/main/rtc_clock.{h,c}`：RX8130CE @0x32（板载 I2C G31/G32、BCD 0x10..0x16），
  范围校验后作为命名时间源；设备实测时间有效（`REC INFO date=1`）。
- `sloop_rec_record_ex(on, overwrite)`、`sloop_rec_take_to_pcm`（前 ≤10 s，设备率立体声，PSRAM）、
  `sloop_rec_selftest(sec)`、`REC INFO` 追加 `date/name/crc/wdrop`、`REC WAV <path>` 校验头、
  `REC TO SAMPLE <name8>`（→ 22 050 Hz 单声道 → `sample_src_add_pcm`）。
- `sloop_fs_read_all_ext(..., allow_oversize)`：只给 `REC WAV` 读 60 s take（≈10.6 MB），
  4 MB 通用上限保持不变。
- 自检/连续写盘每 8 块让出 1 tick（复审修复 `8ce0bc9`）：修复自检把 IDLE 饿到 `task_wdt`。

## 2. 验证

| 项 | 结果 | 文件 |
|---|---|---|
| 构建 ×2 | rc 0 / 0，`warning:` 0 | `build-final.log` |
| `scripts/sloop-rec-test.sh` | **PASS**（环 + SRC + 命名） | `host-sloop-rec.log` |
| `scripts/state-test.sh` | 71/71 | `host-state.log` |
| 设备：`REC SELFTEST 5` | 882,000 B = 220,500 帧 = **5 s**，crc 非零 | `device-final.log` |
| 设备：`REC START` 20 s → `REC STOP` | 888,515 帧 / 3,554,060 B；文件 3,554,104 = +44 | 同上 |
| 设备：`REC WAV` | `rate=44100 ch=2 bits=16 frames=888515`（与 STOP 一致） | 同上 |
| 设备：`FS LS sd /REC` | 两个文件，size = bytes + 44 | 同上 |
| 设备：`REC TO SAMPLE` | `SMP SRC ADD n=1`，样例 162,816 帧 @22 050（见 §4） | 同上 |
| 设备：`ENG MEM` / `ENG PERF` | `internal_min 65,208`（门线 61,440）；`xrun=0`、`late=2`、duty 11.58% | 同上 |
| 无 `task_wdt` | 20 s 自检 ×2 干净（修复前日志见 `device-wdt-before-fix.log`） | `device-wdt-after-fix.log` |

首轮（opencode）读数：`REC SELFTEST` 1 s 的旧 bug 已修（`176400` → `882000` B @5 s）；
60 s take 10,588,576 B、`REC WAV` 2,647,133 帧；`REC TO SAMPLE` 151,349 帧（6.86 s take 的 1/2）。
见 `opencode-first-run.txt`。

## 3. 命名与时钟

- 设备 RTC 有效：`REC INFO … date=1 name=FM1`，文件名 `FM1_20261209-060332.wav`。
- RTC 无效/未注册 ⇒ `FM1_0001.wav` 序号回退（host `name_test` 覆盖格式与校验；设备未制造无 RTC 条件）。

## 4. 已知边界

- **`REC TO SAMPLE` 的样例上限是 `SAMPLE_SRC_MAX_FRAMES = 162,816` 帧（@22 050 = 7.38 s）**，
  比 take 的 10 s 短：这是采样源模型的总容量（`14 MB` 槽数据的 2 倍），不是录音丢帧；
  WAV 文件里仍是完整 take。Samples 页（30B）应显示截断提示。
- `late=2`：SD 写盘期间有两次单块超预算（DMA 吸收，`xrun=0`）。写盘任务优先级 3 已低于音频 5；
  极端慢卡时 `REC STOP` 有 10 s 排空超时（回 `REC ERR io`）。
- 60 s take 的 `REC WAV` 读 10.6 MB 到 PSRAM；`psram_min` 会掉到 ≈22.7 MB（仍充裕）。
- Samples 页的录制入口与页面级 5 s take 状态机是 **Task 30B**，本任务只交付控制台桥与
  `take_to_pcm`。
- 无 SD / 无 FM-1 的负路径没有在本会话制造（不拔卡、不拔线）；代码路径与错误码已就位，
  门禁由 Task 32 的条件 SKIP 覆盖。
