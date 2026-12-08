#!/usr/bin/env bash
# synth.sh — SYNTH 组注入矩阵（P4-D Task 11）：采样槽 / DSYN 鼓合成 / FM6 深度 patch
#   ⓪ 归一：SYNC MODE local、STORE AUTO OFF、停走带、轨 0、擦 USR1、DSYN kit 0 = 工厂 808、银行槽 0..2 空、
#      步窗 0/16；FM-1 写前捕获（四轨 TRACKDUMP/TRACKMIX/GET/LIVE + 四槽 SMP INFO FM1）
#   ① 采样（Samples 页，5E-2 Task 11）：`FS PUT storage /in/{tone,piano_C4,pad_G5}.wav`（fixture 由
#      scripts/gen_media_fixtures.py 生成）→ `UI SAMPLE OPEN` 文件列表 → `PICK` 3 个 → Files SEND ⇒
#      `SMP INFO` zones=3、键域按根音中点 → Play on 1 + 按住键 ⇒ `ENG SNAP voices≥1` → Grid/Equal
#      页内量归一到 1 bar / 8 份 → Chop 的 add/hits/grid/equal 各 SEND 一次（zones == 该路标记数）
#      → 页面 Erase U1 ⇒ `SMP INFO EMPTY` → 走带中 SEND / `SMP IMPORT` 拒绝；COMPANION：
#      同一批文件 SEND 到 FM-1 空槽 ⇒ `SMP INFO FM1` 的 name/zones、本地槽事实与
#      `LIVEHASH` 不变、`SYNC STATS` 零增量 ⇒ 擦除还原（四轨对写前捕获）
#   ①b 键盘八度移转（5D-1b Task 7，DI-53）：del −1 / backspace +1 / 同按 = 0 / 钳位 ±3（音高 12、108
#      不回绕）/ 按住中换八度不留挂音 / FX 层透明（`KEY` 回显 oct= + STATE SNAP last_note）；
#      Sequencer 卷帘键列的音域括号在 oct 0 / −2 / +2 各截屏一次 + 状态行 OCT 的像素抽检（鼓轨页同样显示）
#   ② DSYN（5E-3 Task 15）：LOCAL——`UI DSYN KIT 0..3` / `LANE 0..15` / `PAGE 0..3`；四卡各 ≥3 个抽样旋钮
#      （TAP 焦点 + 键盘 ±1 + `UI DSYN KNOB` 环带拖动）、CRUSH/S&H；Reset（当前 lane 回工厂）、Copy
#      （工厂 1 → 当前、再工厂 0 复原）、Use on drum track（鼓轨 P_E0 还原）；Store 横幅
#      `Not stored yet`(accent) → `STORE` → `Stored`(绿)；硬复位与 `ENG SELFTEST` 后 16 lane + `DSYN INFO`
#      逐字节一致。COMPANION——`SYNC DSYN 0` 读设备 kit → 改 2 lane（页面拖动 + 键盘，80ms 防抖）→ 读回；
#      播放中 Store ⇒ rc 3 + `STOP BEFORE STORE` + 横幅仍 `Not stored yet`；Reset 回 `RESET: LOCAL ONLY`
#      且不写设备；Use 的设备侧（sel=鼓轨、P_E0=SYN1=42）与 Copy 的设备侧（仅当设备 kit == 本地工厂 808
#      时做工厂 1→0 往返，否则跳过不覆盖用户 kit）；收尾还原 lane/P_E0/选轨并对四轨捕获 `fm1_diff`
#   ③ FM6P（5E-4 Task 20）：LOCAL——`UI FM6P TRACK/SLOT/OP/FOCUS/MODE`；6 卡各抽样 R1/OL
#      （TAP 焦点 + 物理键盘 ↑/↓ + 逐字段 `FM6P GET`）；ALG ‹/›/选择器 17（每次断言 P_E0 清 0）；
#      Init/Random/Random+；银行 B1 Store/Load/Send/Erase、空槽拒绝、硬复位逐字节保持；155B 冒烟。
#      COMPANION——Switch 后 `SYNC FM6 0` == `FM1 FM6GET 0 0`；Live 防抖后读回；Store 缓冲直到
#      Send；非 FM6 五动作 `NOT FM6`；播放中 Store rc=3；原 FM6 patch 备份到设备空槽并还原，
#      收尾按 ⓪ 捕获还原四轨。DX7 SysEx 文件卡 defer（场景显式 SKIP）。
#   ④ UI：SAMPLE/DSYN/FM6P 三页截屏 + 像素抽检、`UI MEM` 的 SYNTH Σ 27,136 与逐页
#      delta ≤ est、TAP 回显与屏幕状态行同源
#   ⑤ 池：SYNTH 三页全建 → LIVE 首建（SEQ 组的 LIVE 子签）`pool_free ≥4,096`；SYNTH/PLAY/SONG/FILE 往返 ≤128B
#   ⑥ 收口：擦 USR1、DSYN 工厂 808 + STORE、银行槽擦除、轨 0/ANALOG、STORE AUTO ON；
#      随后恢复入口轨 0/1 的引擎/预置与参数向量、入口选轨与入口模式，`LIVEHASH` 入口==出口
# 用法: bash scripts/inject/synth.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 断言与截屏都在 scripts/inject/inject.py 的 synth 场景里；本脚本只是入口。
# **破坏性**（占用 USR1 / DSYN kit 0 / 银行槽 1、可能改写 autosave 工程；COMPANION 段写 FM-1 的空槽后擦除），
# 自带归一、可重复。需要 FM-1 已接（`FM1 STATUS link=ready info=yes`）。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/inject-synth-<时间戳>.log + PNG（sample/dsyn/fm6p 三页 +
# 八度括号 synth-oct-0 / -m2 / -p2 与鼓轨 synth-oct-drum0 / -drum-p2）+ fm1-orig-<时间戳>.txt
# （FM-1 写前捕获：四轨 TRACKDUMP/TRACKMIX/GET/LIVE）。
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario synth --port "$PORT"
