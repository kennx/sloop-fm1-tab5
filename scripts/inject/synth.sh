#!/usr/bin/env bash
# synth.sh — SYNTH 组注入矩阵（P4-D Task 11）：采样槽 / DSYN 鼓合成 / FM6 深度 patch
#   ⓪ 归一：STORE AUTO OFF、停走带、轨 0、擦 USR1、DSYN kit 0 = 工厂 808、银行槽 0..2 空、
#      步窗 0/16
#   ① 采样（SMP + scripts/sample_upload.py 的编码器）：上传 2s 正弦 → `SMP INFO` 的
#      name/zones/KB → `ENG TRACK 0 4 0` + `PARAM 63 8` + 按住键 ⇒ `ENG SNAP voices≥1`
#      → `SMP ERASE` ⇒ 静音；BEGIN 不 END（镜像失效）⇒ 静音；CRC 坏数据 ⇒ `SMP ERR crc`
#      且槽仍空；走带中 BEGIN/ERASE ⇒ `SMP ERR playing`
#   ①b 键盘八度移转（5D-1b Task 7，DI-53）：del −1 / backspace +1 / 同按 = 0 / 钳位 ±3（音高 12、108
#      不回绕）/ 按住中换八度不留挂音 / FX 层透明（`KEY` 回显 oct= + STATE SNAP last_note）；
#      Sequencer 卷帘键列的音域括号在 oct 0 / −2 / +2 各截屏一次 + 状态行 OCT 的像素抽检（鼓轨页同样显示）
#   ② DSYN：`DSYN GET 0 0` 22B → SET WAVE/PITCH/DECAY/LEVEL + `DSYN CRUSH` → `DSYN INFO`
#      回读 → `DSYN AUDITION` → `DSYN STORE`（dirty=0）→ 硬复位后 GET 逐字节一致 →
#      `ENG SELFTEST` 后仍一致（DSU reload）
#   ③ FM6P：FM6 轨 `FM6P GET` 155B → SET ALG/OP1 R1/OL → 155B 偏移回读 → `FM6P ALG 0`
#      清 ALG 宏 → 非 FM6 轨 SET ⇒ `locked` 且 patch 不变 → `STORE BANK PUT` + GET==LIVE
#      → 硬复位后银行槽逐字节保持
#   ④ UI：SAMPLE/DSYN/FM6P 三页截屏 + 像素抽检、`UI MEM` 的 SYNTH Σ 20,480 与逐页
#      delta ≤ est、TAP 回显与屏幕状态行同源
#   ⑤ 池：SYNTH 三页全建 → TRANSPORT 首建（旧 STEP 页 5D-1b 退役） `pool_free ≥4,096`；SYNTH/PLAY/SONG/FILE 往返 ≤128B
#   ⑥ 收口：擦 USR1、DSYN 工厂 808 + STORE、银行槽擦除、轨 0/ANALOG、STORE AUTO ON；
#      随后恢复入口轨 0/1 的引擎/预置与参数向量，最后恢复入口选轨
# 用法: bash scripts/inject/synth.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 断言与截屏都在 scripts/inject/inject.py 的 synth 场景里；本脚本只是入口。
# **破坏性**（占用 USR1 / DSYN kit 0 / 银行槽 1，可能改写 autosave 工程），自带归一、可重复。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/inject-synth-<时间戳>.log + PNG（sample/dsyn/fm6p 三页 +
# 八度括号 synth-oct-0 / -m2 / -p2 与鼓轨 synth-oct-drum0 / -drum-p2）。
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario synth --port "$PORT"
