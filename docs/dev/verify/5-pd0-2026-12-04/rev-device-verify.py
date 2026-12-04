#!/usr/bin/env python3
"""TEMP（不入库）：5D-0 Task 4/5 设备只读核对。用法：t45_dev.py pre|boot|steps|post [label]

- pre：烧录前写前捕获（fm1_capture，FM-1 参数 / 选中轨 / LIVE）
- boot：esptool 硬复位 + 抓启动日志
- steps：新固件上的步数据核对（选中合成轨 + 鼓轨；选轨经执行端，事后还原）
- post：烧录后捕获并与 pre 逐参数 diff
全部只读向 FM-1（GET 类 / LIVE op 0 / TRACK 27 选轨经执行端并还原）；transcript 为原始串口字节。
"""
import importlib.util
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
VERIFY = REPO / "firmware" / "build" / "verify"
PORT = "/dev/ttyACM0"
EV = REPO / "docs" / "dev" / "verify" / "5-pd0-2026-12-04"


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


inj = load("inj", REPO / "scripts" / "inject" / "inject.py")
_orig_cmd = inj.Session.cmd


def _cmd(self, line, timeout=None):
    """本脚本的断言按行尾 $ 锚定：回显去掉 \r（inject.py 自己的解析不锚行尾，不受影响）。"""
    r = _orig_cmd(self, line, timeout)
    self.last = self.last.replace("\r", "")
    return r


inj.Session.cmd = _cmd
shot = load("shot", REPO / "scripts" / "screenshot.py")


def session(label):
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    return inj.Session(PORT, VERIFY / f"t45-{label}-{stamp}.transcript.log", VERIFY, stamp, f"t45-{label}")


def wait_snapshot(s, want_track=None, timeout=60.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        s.cmd("SYNC SNAP")
        m = re.search(r"^SYNC SNAP valid=(\d) .*steps_valid=(\d) steps_track=(\d+)$", s.last, re.M)
        if m and m.group(1) == "1" and m.group(2) == "1" and (want_track is None or int(m.group(3)) == want_track):
            return int(m.group(3))
        time.sleep(0.2)
    raise inj.InjectError(f"快照 / 步数据未就绪: {s.last.strip()[-300:]!r}")


def parse_step(text):
    m = re.search(r"^SYNC STEPS idx=(\d+) n=(\d+) note=(\d+),(\d+),(\d+),(\d+) time=(\d+) flags=(\d+) vel=(\d+) "
                  r"lvl=(\d+),(\d+),(\d+),(\d+) rat=(\d+),(\d+),(\d+),(\d+) micro=(-?\d+) fill=(\d+)$", text, re.M)
    if m:
        return ("synth",) + tuple(int(v) for v in m.groups())
    m = re.search(r"^SYNC STEPS idx=(\d+) on=0x([0-9A-F]+) lvl=([0-9,]+) rat=([0-9,]+) micro=(-?\d+) fill=(\d+)$",
                  text, re.M)
    if m:
        return ("drum", int(m.group(1)), int(m.group(2), 16), m.group(3), m.group(4), int(m.group(5)), int(m.group(6)))
    raise inj.InjectError(f"SYNC STEPS idx 回显异常：{text.strip()[-200:]!r}")


def task0_dump():
    """task-0-stepdump.log：每轨两遍 {idx: (n, note0..3, time, flags, vel, lvl, hi, rat)}，两遍须一致。"""
    passes = {}
    for line in (EV / "task-0-stepdump.log").read_text().splitlines():
        m = re.match(r"^T\s+(\d+) argc=13 raw=((?:[0-9A-F]{2} ){12}[0-9A-F]{2}) -> trk=(\d) ", line)
        if not m:
            continue
        raw = [int(v, 16) for v in m.group(2).split(" ")]
        runs = passes.setdefault(int(m.group(3)), [])
        if int(m.group(1)) == 0 or not runs:
            runs.append({})
        runs[-1][int(m.group(1))] = tuple(raw[2:])
    out = {}
    for trk, runs in passes.items():
        assert len(runs) >= 1 and all(r == runs[0] for r in runs) and len(runs[0]) == 64, (trk, len(runs))
        out[trk] = runs[0]
    return out


def task0_drum():
    """task-0-measure.log 的 Q 行（DRUM_STEP 读，raw 14 字节）→ {idx: on}。"""
    out = {}
    for line in (EV / "task-0-measure.log").read_text().splitlines():
        m = re.match(r"^Q\s+(\d+) raw=((?:[0-9A-F]{2} ){13}[0-9A-F]{2})$", line)
        if m:
            raw = [int(v, 16) for v in m.group(2).split(" ")]
            on = raw[1] | raw[2] << 7 | (raw[3] & 3) << 14
            assert int(m.group(1)) not in out or out[int(m.group(1))] == on
            out[int(m.group(1))] = on
    return out


def cmd_pre(label):
    s = session(label)
    s.wait_ready()
    s.ser.note("# ---- 5D-0 Task 5：烧录前写前捕获（只读）----")
    orig = inj.fm1_capture(s, VERIFY / f"fm1-orig-5d0t45-{label}.txt")
    s.cmd("SYNC MODE")
    s.ser.note(f"# [inject] 入口：selected track={orig['sel']} mode 回显见上")
    print(f"selected track={orig['sel']}")


def cmd_boot(label):
    chunks = []
    shot.reset_device(PORT, 115200, on_chunk=chunks.append)
    import serial
    # 不等：wait_boot 返回后端口已关，紧接着的两行（selftest 栈 / main stack hwm）在 ~200ms 内
    with serial.Serial(PORT, 115200, timeout=0.2) as ser:  # 再听 14 s：UI / FM-1 协商 / 初载 / main stack hwm
        end = time.monotonic() + 14
        while time.monotonic() < end:
            chunks.append(ser.read(ser.in_waiting or 1))
    data = b"".join(c if isinstance(c, bytes) else c.encode(errors="replace") for c in chunks)
    (VERIFY / f"t45-{label}-boot.log").write_bytes(data)
    print(f"boot log {len(data)} bytes")


def cmd_steps(label):
    dump, drum = task0_dump(), task0_drum()
    print(f"task-0 基准：TRACK_STEP {sorted(dump)} 轨 × 64 步（各遍一致）；DRUM_STEP 向量 idx={sorted(drum)}")
    s = session(label)
    s.wait_ready()
    s.ser.note("# ---- 5D-0 Task 4/5：步数据源 + 只读诊断（只读向 FM-1；选轨经执行端，事后还原）----")
    s.cmd("FM1 STATUS")
    s.expect(r"^FM1 STATUS link=ready .*info=yes proto=12", "① FM-1 链路 ready / proto 12")
    s.cmd("FM1 INFO")
    s.cmd("SYNC MODE")
    m = re.search(r"^SYNC MODE mode=(\w+)", s.last, re.M)
    mode0 = m.group(1)
    s.cmd("SYNC LIVE")
    sel0 = inj.sync_live(s)["sel"]
    t0 = time.monotonic()
    track = wait_snapshot(s)
    print(f"快照就绪后选中轨 sel0={sel0} steps_track={track}")

    # ---- 入口：选中合成轨 ----
    if track == 3:
        raise inj.InjectError("入口选中轨是鼓轨：先人工切到合成轨再跑")
    s.cmd("SYNC SNAP")
    s.cmd("SYNC STATS")
    s.expect(r"results_ok=0 results_fail=0|results_ok=\d+ results_fail=0", "① 入口 results_fail=0")
    s.cmd("SYNC STEPS")
    m = re.search(r"^SYNC STEPS valid=1 current=1 track=(\d+) sel=(\d+) nstep=(\d+) loads=(\d+) failed=(\d+) refresh=(\d+) "
                  r"last_ms=(\d+) active=(\d+) first=(-?\d+) last=(-?\d+)$", s.last, re.M)
    if m is None:
        raise inj.InjectError(f"SYNC STEPS 摘要回显异常：{s.last.strip()[-300:]!r}")
    (s.ok if int(m.group(1)) == sel0 and int(m.group(2)) == sel0 and int(m.group(3)) == 64 and int(m.group(5)) == 0
     else s.fail)(f"① 合成轨：valid=1 current=1 track=sel={sel0} nstep=64 failed=0（初载末尾装载，用时 {m.group(7)} ms）")
    s.cmd("SYNC LOCKS")
    s.cmd("SYNC MICRO")
    s.cmd("SYNC FILL")
    for name, zeros in (("MICRO", r"^SYNC MICRO valid=1 current=1 track=\d+ sel=\d+ (?:0,){63}0$"),
                        ("FILL", r"^SYNC FILL valid=1 current=1 track=\d+ sel=\d+ (?:0,){63}0$")):
        s.cmd(f"SYNC {name}")
        s.expect(zeros, f"① {name} 整轨 64 个 0（Task 0 实测该轨 micro/fill 全 0）")
    s.cmd("SYNC LOCKS")
    s.expect(r"^SYNC LOCKS valid=1 current=1 track=\d+ sel=\d+ n=0$", "① LOCKS n=0（Task 0 实测无锁）")
    s.cmd("SYNC STEPS 64")
    s.expect(r"^SYNC ERR invalid", "① STEPS idx=64 越界 ⇒ SYNC ERR invalid（用法行）")

    # ---- 64 步逐字段对照 Task 0 的 TRACK_STEP 直接读 ----
    bad = []
    for idx in range(64):
        s.cmd(f"SYNC STEPS {idx}")
        got = parse_step(s.last)
        n, nt, tm, fl, vel, lvl, hi, rat = dump[sel0][idx][0], dump[sel0][idx][1:5], dump[sel0][idx][5], dump[sel0][idx][6], dump[sel0][idx][7], dump[sel0][idx][8], dump[sel0][idx][9], dump[sel0][idx][10]
        want = ("synth", idx, n) + tuple(nt) + (tm, fl, vel) + tuple((lvl >> (2 * k)) & 3 for k in range(4)) + tuple((rat >> (2 * k)) & 3 for k in range(4)) + (0, 0)
        if got != want:
            bad.append((idx, got, want))
    (s.ok if not bad else s.fail)(f"① 合成轨 64 步逐字段 == Task 0 TRACK_STEP 直接读（n/note×4/time/flags/vel/lvl×4/rat×4/micro/fill），不符 {len(bad)}")
    for b in bad[:5]:
        print(f"    idx={b[0]} got={b[1]} want={b[2]}")
    s.cmd("SYNC STEPS 0")
    print(s.last.strip().splitlines()[-2])

    # ---- 整轨装载耗时与 PING：SYNC LOAD ×2，夹 PING ----
    for k in range(2):
        s.cmd("FM1 EVENTS clear")
        for _ in range(3):
            s.cmd("FM1 PING")
        pings = []
        for _ in range(3):
            s.cmd("FM1 PING")
            pings.append(int(re.search(r"^FM1 PING ms=(\d+)$", s.last, re.M).group(1)))
        t = time.monotonic()
        s.cmd("SYNC LOAD")
        ms = (time.monotonic() - t) * 1000
        s.expect(r"^SYNC LOAD ok$", f"② SYNC LOAD #{k + 1} ok")
        lm = re.search(r"steps_valid=1 steps_track=(\d+)", s.last)
        (s.ok if lm and int(lm.group(1)) == sel0 else s.fail)(f"② LOAD #{k + 1} 后 steps_valid=1 steps_track={sel0}")
        s.cmd("SYNC STEPS")
        last_ms = int(re.search(r"last_ms=(\d+)", s.last).group(1))
        (s.ok if 60 <= last_ms <= 400 else s.fail)(f"② LOAD #{k + 1}：整轨装载（64 步 + 3 extras）请求耗时 last_ms={last_ms}（含输出回显的主机侧 {ms:.0f} ms）")
        s.cmd("FM1 PING")
        p_after = int(re.search(r"^FM1 PING ms=(\d+)$", s.last, re.M).group(1))
        (s.ok if p_after <= 5 else s.fail)(f"② LOAD #{k + 1} 后 FM1 PING ms={p_after}（装载前基线 {pings}）")
        s.cmd("FM1 EVENTS")
        to = int(re.search(r"timeouts=(\d+) stray=(\d+)", s.last).group(1))
        (s.ok if to == 0 else s.fail)(f"② LOAD #{k + 1} 期间 FM1 EVENTS timeouts={to}（期望 0）")

    # ---- 鼓轨：选轨经执行端（SYNC MODE companion + Sound 页选轨条 TAP = TRACK 27）----
    s.cmd("SYNC MODE companion")
    s.expect(r"^SYNC MODE mode=companion valid=1 stale=0", "③ 进入 companion（执行端）")
    inj.sync_device_select(s, 3)
    t = time.monotonic()
    trk = wait_snapshot(s, want_track=3, timeout=6)
    lat = (time.monotonic() - t) * 1000
    (s.ok if trk == 3 else s.fail)(f"③ 选鼓轨后步数据区切到 track=3（TRACK 回执触发；轮询到 steps_valid 的主机侧延迟 {lat:.0f} ms）")
    s.cmd("SYNC STEPS")
    m = re.search(r"^SYNC STEPS valid=1 current=1 track=3 sel=3 nstep=64 loads=(\d+) failed=(\d+) refresh=(\d+) last_ms=(\d+) active=(\d+) first=(-?\d+) last=(-?\d+)$", s.last, re.M)
    (s.ok if m and int(m.group(2)) == 0 else s.fail)(f"③ 鼓轨：{m.group(0) if m else s.last.strip()[-200:]}")
    proj_bad, vec_bad = [], []
    lane_note = [36, 35, 38, 39, 42, 46, 44, 37, 40, 43, 48, 49, 51, 70, 63, 56]   # 上游 drums.c LANE_NOTE
    for idx in range(64):
        s.cmd(f"SYNC STEPS {idx}")
        got = parse_step(s.last)
        lanes = [l for l in range(16) if got[2] >> l & 1]
        n, nt, tm, flags, vel = dump[3][idx][0], dump[3][idx][1:5], dump[3][idx][5], dump[3][idx][6], dump[3][idx][7]
        # 上游 ed_dstep_old：前 4 个开着的 lane → LANE_NOTE；n = min(开着的 lane 数, 4)；vel 100 / 0；任一 HARD ⇒ accent
        want_n = min(len(lanes), 4)
        if (n != want_n or list(nt[:want_n]) != [lane_note[l] for l in lanes[:4]] or vel != (100 if lanes else 0)
                or tm != (0 if lanes else 2) or flags != 0 or any(v != "0" for v in got[3].split(","))
                or any(v != "0" for v in got[4].split(","))):
            proj_bad.append((idx, got, dump[3][idx]))
        if idx in drum and got[2] != drum[idx]:
            vec_bad.append((idx, hex(got[2]), hex(drum[idx])))
    (s.ok if not proj_bad else s.fail)(f"③ 鼓轨 64 步：on 位图按上游 ed_dstep_old（LANE_NOTE）投影后 == Task 0 TRACK_STEP 直接读；lvl·rat 全 0；不符 {len(proj_bad)}")
    for b in proj_bad[:5]:
        print(f"    {b}")
    (s.ok if not vec_bad else s.fail)(f"③ 鼓轨 idx {sorted(drum)} 的 on 位图 == Task 0 DRUM_STEP 直接读，不符 {len(vec_bad)} {vec_bad[:3]}")
    s.cmd("SYNC STEPS 0")
    print(s.last.strip().splitlines()[-2])
    s.cmd("SYNC MICRO")
    s.cmd("SYNC FILL")
    s.cmd("SYNC LOCKS")
    s.expect(r"^SYNC LOCKS valid=1 current=1 track=3 sel=3 n=0$", "③ 鼓轨 LOCKS n=0")
    # ---- 还原选中轨（同一执行端路径）----
    inj.sync_device_select(s, sel0)
    trk = wait_snapshot(s, want_track=sel0, timeout=6)
    (s.ok if trk == sel0 else s.fail)(f"④ 选轨还原：steps_track={trk}（入口 {sel0}）")
    s.cmd("SYNC MODE " + ("local" if mode0 == "local" else "companion"))
    s.cmd("SYNC MODE")
    s.expect(rf"^SYNC MODE mode={mode0} ", f"④ 模式还原 {mode0}")
    lv = inj.sync_live(s)
    (s.ok if lv["sel"] == sel0 else s.fail)(f"④ FM-1 选中轨 LIVE sel={lv['sel']}（入口 {sel0}）")
    s.cmd("SYNC SNAP")
    s.cmd("SYNC STATS")
    s.expect(r"results_fail=0", "④ 回执回灌：results_fail=0（选轨两条 TRACK 回执 ok）")
    s.cmd("FM1 EVENTS")
    s.deferred("STEP_CHANGED 单步刷新：需操作员在 FM-1 上录音 / 编辑步（本片只读，不写 FM-1）")
    s.deferred("回执回灌（DI-80）的钳位 / 失败分支：sync.sh ②③⑤ 覆盖在序回灌；钳位与失败分支只有 host 用例")
    print(f"{label}: FAIL={s.failures} WARN={s.warnings} PENDING={s.pending} log={s.log_path}")
    return s.failures


def cmd_post(label):
    s = session(label)
    s.wait_ready()
    s.ser.note("# ---- 5D-0 Task 5：烧录后捕获（只读），与 pre 逐参数 diff ----")
    inj.fm1_capture(s, VERIFY / f"fm1-orig-5d0t45-{label}.txt")
    pre = VERIFY / "fm1-orig-5d0t45-pre.txt"
    post = VERIFY / f"fm1-orig-5d0t45-{label}.txt"
    keep = lambda p: [ln for ln in p.read_text().splitlines() if re.match(r"^(FM1 INFO|FM1 TRACKMIX|FM1 GET |P\d+=)", ln)]
    a, b = keep(pre), keep(post)
    print(f"pre {len(a)} 行 / post {len(b)} 行：{'逐行相同' if a == b else '有差异'}")
    if a != b:
        import difflib
        print(chr(10).join(list(difflib.unified_diff(a, b, lineterm=""))[:40]))
        return 1
    return 0


if __name__ == "__main__":
    rc = {"pre": cmd_pre, "boot": cmd_boot, "steps": cmd_steps, "post": cmd_post}[sys.argv[1]](sys.argv[2] if len(sys.argv) > 2 else sys.argv[1])
    sys.exit(1 if rc else 0)
