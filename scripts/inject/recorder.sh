#!/usr/bin/env bash
# recorder.sh — RECORDER 页 / UAC1 录音注入（5E-6 Task 32；**需要 FM-1 已接**——服务段读 UAC 并切模式）
#   ⓪ 入口：`FM1 STATUS` 记录链路；`UI recorder`（页 23）；`STORE LIVEHASH`；`STORE AUTO OFF`；
#      `REC MONITOR off`、`REC DYN` / `REC DATE` / `REC NAME` 初值、`FS LS sd /REC` 清单
#   ① 服务读数：uac=1、rate=44100|48000、ch=2 bits=16；`REC AN valid=0`（未监听）
#   ② 监听：`REC MONITOR on` ⇒ monitoring=1；3 s 后 frames 增长、xrun 增量 0，under/over/lock
#      实测记录（后 1 s 稳态不增长）；`REC AN` valid=1、pan=0、level ≤32767；再 off ⇒ monitoring=0
#   ③ 自检：`REC SELFTEST 3` ⇒ bytes ≈ 3×rate×4（±5%）、crc≠0、path 在 /REC；`REC WAV` frames 对账；
#      `FS LS` size == bytes+44；删文件
#   ④ 页面 take：TAP Rec/Stop（2 s、1 s 各一次）⇒ recording 1→0、WAV frames == STOP 后采集
#      frames（允许最后一个 UAC 包 0..rate/20）、目录项 size == frames×4+44；删文件
#   ⑤ 压限：COMP on + thr -30 + ratio10 40 ⇒ self-test 的 `REC INFO gr < 0`；COMP off + LIM on +
#      ceil10 -10 ⇒ 新 self-test 的 gr=0 / clip=0；越界 `REC DYN SET ratio10 5` ⇒ `REC ERR invalid`
#   ⑥ 分析器开关：Spectrum/Waveform/Pan/Level 四张卡的电源各 off→on（页内 TAP，不截屏）
#   ⑦ 命名：TAP NAME ⇒ 文本模态 → `TEXT TYPE T32TEST` + `TEXT OK` ⇒ `REC INFO name=T32TEST`；
#      `REC DATE` off ⇒ date=0，再 on 还原
#   ⑧ 模式顺序：COMPANION ⇒ monitoring=1 且 `ENG OUT muted=1`；LOCAL ⇒ monitoring=0、muted=0
#   ⑨ 收口：停录音/关监听、`REC DYN`/`REC NAME`/`REC DATE`/autosave 回入口、按入口清单 diff 删除新增
#      `/REC` 文件、`LIVEHASH` 入口==出口、回入口页
#   条件分支：FM-1 非 link=ready ⇒ ①②③④⑤⑦⑧ 打 `[SKIP]`（未验证，退出码不红）；SD 不可用
#      （`REC START` 回 `REC ERR sd`）⇒ ③④⑤ 打 `[SKIP]`。⑥ 不依赖链路。
# 用法: bash scripts/inject/recorder.sh [PORT]   （PORT 缺省自动探测 ttyACM*）
#
# 只读 FM-1（本场景不写设备）；SD 只写 `/REC`，测试文件全部删除。
# 断言与收口都在 scripts/inject/inject.py 的 run_recorder 里；本脚本只是入口。
# 产物：$SLOOP_TAB5_PROJECT/build/verify/inject-recorder-<时间戳>.log
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../env.sh
. "$SCRIPT_DIR/../env.sh"

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(detect_port)" || die "未检测到串口设备。请插入 Tab5（USB-C），或显式传入 PORT"
fi

exec python3 "$SCRIPT_DIR/inject.py" --scenario recorder --port "$PORT"
