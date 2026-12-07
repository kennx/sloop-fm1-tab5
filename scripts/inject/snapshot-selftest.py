#!/usr/bin/env python3
"""工程快照安全路径的离线回归；不需要设备。"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import inject  # noqa: E402


class FakeSession:
    def __init__(self):
        self.snapshots = {"case": (0x1234, True)}
        self.events = []

    def ok(self, text):
        self.events.append(("ok", text))

    def fail(self, text):
        self.events.append(("fail", text))


def check_close_mismatch() -> None:
    s = FakeSession()
    calls = []
    names = ("proj_slot_state", "store_cmd", "live_hash", "proj_erase")
    saved = {name: getattr(inject, name) for name in names}
    try:
        inject.proj_slot_state = lambda _s, _slot: 0x1234
        inject.store_cmd = lambda *args, **kwargs: calls.append(args[1])
        inject.live_hash = lambda _s: 0x9999
        inject.proj_erase = lambda *args, **kwargs: calls.append("erase")
        try:
            inject.proj_snapshot_close(s, "case", 3, "TEST")
        except inject.InjectError as e:
            message = str(e)
        else:
            raise AssertionError("hash mismatch did not raise InjectError")
        assert "不会擦除" in message and "STORE PROJ LOAD 3" in message
        assert calls == ["STORE PROJ LOAD 3"]
        assert s.snapshots["case"] == (0x1234, True)
    finally:
        for name, value in saved.items():
            setattr(inject, name, value)
    print("[PASS] LOAD hash mismatch raises, preserves D, names recovery command")


def check_exception_bracket() -> None:
    saved_body = inject._run_sequence_body
    saved_cleanup = inject._sequence_cleanup_on_error
    try:
        cleanups = []
        inject._sequence_cleanup_on_error = lambda _s: cleanups.append("cleanup")
        inject._run_sequence_body = lambda _s: (_ for _ in ()).throw(inject.ScenarioRestart("retry"))
        try:
            inject.run_sequence(object())
        except inject.ScenarioRestart:
            pass
        else:
            raise AssertionError("ScenarioRestart swallowed")
        assert cleanups == []
        print("[PASS] ScenarioRestart skips exception cleanup")

        inject._run_sequence_body = lambda _s: (_ for _ in ()).throw(inject.InjectError("original timeout"))
        try:
            inject.run_sequence(object())
        except inject.InjectError as e:
            assert str(e) == "original timeout"
        else:
            raise AssertionError("original exception swallowed")
        assert cleanups == ["cleanup"]
        print("[PASS] exception cleanup runs and original InjectError re-raises")
    finally:
        inject._run_sequence_body = saved_body
        inject._sequence_cleanup_on_error = saved_cleanup


def check_nav_control_tap() -> None:
    """nav 对照组（5D-1b 起：Sequencer 页鼓格 TAP 两次，旧 STEP 页的合成轨格退役）：必须用整份工程
    快照包住往返（鼓位点亮会改 lane 的 lvl/rat）、同一格点两次、LIVEHASH 前后各读一次、恢复入口选中轨。"""
    helper = getattr(inject, "nav_control_tap", None)
    assert helper is not None, "nav needs a TAP control group bracketed by a project snapshot"

    class NavSession(FakeSession):
        def __init__(self):
            super().__init__()
            self.cmds = []
            self.snapshots = {}
            self.last = "STATE SNAP selected_track=3"
            self.notes = []
            self.ser = type("Ser", (), {"note": staticmethod(self.notes.append)})()

        def cmd(self, line):
            self.cmds.append(line)

        def expect(self, *args):
            pass

        def snap_int(self, pattern):
            return 3

    session = NavSession()
    calls, masks, selected, hash_calls = [], [0, 1, 0, 0], [], []
    saved = (inject.proj_snapshot_open, inject.proj_snapshot_close, inject.seq_dstep_mask,
             inject.live_hash, inject.select_track, inject.time.sleep)
    try:
        inject.proj_snapshot_open = lambda s, *args: (s.snapshots.__setitem__("nav.seqcell", (1, True)), calls.append("open"))
        inject.proj_snapshot_close = lambda s, *args: (s.snapshots.pop("nav.seqcell"), calls.append("close"))
        inject.seq_dstep_mask = lambda _s, _step: masks.pop(0) if len(masks) > 1 else 0
        inject.live_hash = lambda _s: hash_calls.append(0x1234) or 0x1234
        inject.select_track = lambda _s, track: selected.append(track)
        inject.time.sleep = lambda _s: None
        helper(session)
        x, y = inject.seq_cell_xy(0, 0)
        assert [c for c in session.cmds if c.startswith("TAP ")] == [f"TAP {x} {y}"] * 2, session.cmds
        assert "UI seq" in session.cmds and not any(c == "UI step" for c in session.cmds)
        assert calls == ["open", "close"] and session.snapshots == {}
        assert selected == [inject.SEQ_DRUM, 3], selected
        assert hash_calls == [0x1234, 0x1234]
        assert [k for k, _ in session.events] == ["ok"] * 3, session.events
        assert not session.notes, session.notes   # 两次 TAP 位图回入口 ⇒ LIVEHASH 一致，不记漂移注记
        print("[PASS] nav control: SEQ drum cell TAP x2 bracketed by snapshot, selection restored")
    finally:
        (inject.proj_snapshot_open, inject.proj_snapshot_close, inject.seq_dstep_mask,
         inject.live_hash, inject.select_track, inject.time.sleep) = saved


def check_guarded_snapshot_load() -> None:
    helper = getattr(inject, "proj_snapshot_load", None)
    assert helper is not None, "intermediate LOAD must share the snapshot identity guard"
    s = FakeSession()
    calls = []
    saved = inject.proj_slot_state, inject.store_cmd
    try:
        inject.proj_slot_state = lambda _s, _slot: 0x9999
        inject.store_cmd = lambda *args: calls.append(args[1])
        try:
            helper(s, "case", 3, "MID")
        except inject.InjectError as e:
            assert "不 LOAD 来历不明" in str(e)
        else:
            raise AssertionError("unknown slot content was not rejected")
        assert calls == []
        inject.proj_slot_state = lambda _s, _slot: 0x1234
        assert helper(s, "case", 3, "MID") == 0x1234
        assert calls == ["STORE PROJ LOAD 3"]
    finally:
        inject.proj_slot_state, inject.store_cmd = saved
    print("[PASS] guarded intermediate LOAD rejects unknown content before store_cmd")


def check_runner_livehash_gate() -> None:
    helper = getattr(inject, "scenario_hash_check", None)
    assert helper is not None, "common runner needs a LIVEHASH close check"

    class Ser:
        def note(self, _text):
            pass

    class HashSession(FakeSession):
        def __init__(self, scenario):
            super().__init__()
            self.scenario = scenario
            self.warnings = 0
            self.ser = Ser()

        def warn(self, text):
            self.warnings += 1
            self.events.append(("warn", text))

    saved = inject.live_hash
    try:
        s = HashSession("nav")
        inject.live_hash = lambda _s: 0x1234
        helper(s, 0x1234)
        assert [kind for kind, _ in s.events] == ["ok"]

        s = HashSession("nav")
        inject.live_hash = lambda _s: 0x9999
        helper(s, 0x1234)
        assert [kind for kind, _ in s.events] == ["fail"]

        s = HashSession("store")
        helper(s, 0x1234)
        assert s.warnings == 1 and [kind for kind, _ in s.events] == ["warn"]
        assert "DI-68" in s.events[0][1]
    finally:
        inject.live_hash = saved

    source = Path(inject.__file__).read_text(encoding="utf-8")
    body = source[source.index("def main() -> None:"):]
    assert body.count("entry_hash = live_hash(s)") == 1
    assert body.index("entry_hash = live_hash(s)") < body.index("while True:")
    print("[PASS] runner LIVEHASH gate: match, non-store drift failure, DI-68 warning, stable baseline")


def check_device_projection() -> None:
    """device 场景（5B-3）：`UI DEVICE` 投影对照的夹逼顺序（真值 → 投影 → 真值）、逐字段判定、
    保活计数器只要求落在两次真值之间（样例 = 设备原始回显，FM-1 已接 / proto 12）。"""
    helper = getattr(inject, "device_projection", None)
    assert helper is not None, "device 场景需要投影对照 helper"

    class Ser:
        def note(self, _text):
            pass

    status = ("FM1 STATUS link=ready vid=0x1209 pid=0x0001 product=Felucca rx=%d tx=%d drops=0 open_fail=0 "
              "midi_if=1 ep_in=0x81 ep_out=0x01 watch=3 info=yes proto=12 "
              'version="FELUCCA SLOOP 2.8.5" need_upgrade=0\nsloop>')
    info = ('FM1 INFO version="FELUCCA SLOOP 2.8.5" nengines=12 p_count=71 g_count=50 nstep=64 pe0=63 '
            'ntrk=4 proto=12 engines=ANALOG|DIGITAL\nsloop>')
    events = "FM1 EVENTS total=0 changed=0 reload=0 step_changed=0 track_changed=0 timeouts=0 stray=0 last=none\nsloop>"
    device = ("UI DEVICE valid=1 host_ok=1 link=1 vid=0x1209 pid=0x0001 product=Felucca midi_if=1 ep_in=0x81 "
              "ep_out=0x01 rx=%s tx=%s drops=0 open_fail=0 info_valid=1 version=\"FELUCCA SLOOP 2.8.5\" "
              "nengines=12 p_count=71 g_count=50 nstep=64 pe0=63 ntrk=4 proto=%s pings=39 timeouts=0 stray=0 "
              "events_total=0 watch_on=1\nsloop>")

    class ReplaySession(FakeSession):
        def __init__(self, responses):
            super().__init__()
            self.responses = list(responses)
            self.cmds = []
            self.ser = Ser()

        def cmd(self, line):
            self.cmds.append(line)
            self.last = self.responses.pop(0)
            return self.last

    truth = lambda rx: [status % (rx, rx), info, events]  # noqa: E731
    s = ReplaySession(truth(41) + [device % (42, 41, 12)] + truth(43))
    proj, hi = helper(s, "T")
    assert s.cmds == ["FM1 STATUS", "FM1 INFO", "FM1 EVENTS", "UI DEVICE",
                      "FM1 STATUS", "FM1 INFO", "FM1 EVENTS"], s.cmds
    assert proj["_bad"] == [] and [k for k, _ in s.events] == ["ok"] * len(s.events), s.events
    assert hi["status"]["rx"] == "43" and proj["rx"] == "42"
    print("[PASS] device projection: truth -> UI DEVICE -> truth bracket, all fields match, rx/tx in [lo,hi]")

    s = ReplaySession(truth(41) + [device % (40, 41, 11)] + truth(43))
    proj, _ = helper(s, "T")
    assert sorted(proj["_bad"]) == ["proto", "rx"], proj["_bad"]
    fails = [t for k, t in s.events if k == "fail"]
    assert len(fails) == 2 and any("proto=11" in t for t in fails) and any("rx=40" in t for t in fails), fails
    print("[PASS] device projection: wrong proto and out-of-bracket rx are reported as FAIL")


def check_scr_wait_clean() -> None:
    """SCR 起帧前的 DI-74 排查口径（公共 runner；根因已修，见 device-notes §12）：`STATE SNAP set_dirty=0` 才起帧；clean 时不注记、
    只读一次；dirty 时有界轮询并写 `scr-wait dirty …`；超时照旧返回（不吞随后的传输失败）；
    `self.last` 保持调用前的值（场景在 capture 前后的 expect 不受影响）。"""
    helper = getattr(inject.Session, "scr_wait_clean", None)
    assert helper is not None, "common runner needs the SCR dirty-wait diagnostic bracket"

    class Ser:
        def __init__(self):
            self.notes = []

        def note(self, text):
            self.notes.append(text)

    snap = lambda dirty: ("STATE SNAP page=0 bpm=132 set_palette=0 set_dirty=%d set_nvs=0 selftest_req=0\nsloop> "
                          % dirty)  # noqa: E731

    class WaitSession(FakeSession):
        SCR_WAIT_S = 0.3
        snap_int = inject.Session.snap_int  # 真实现（正则取 self.last）

        def __init__(self, replies):
            super().__init__()
            self.responses = list(replies)
            self.cmds = []
            self.ser = Ser()
            self.last = "kept"

        def cmd(self, line):
            self.cmds.append(line)
            self.last = self.responses.pop(0)
            return self.last

    s = WaitSession([snap(0)])
    helper(s, "clean")
    assert s.cmds == ["STATE SNAP"] and s.ser.notes == [], (s.cmds, s.ser.notes)
    assert s.last == "kept", s.last

    s = WaitSession([snap(1), snap(1), snap(0)])
    helper(s, "color-green")
    assert s.cmds == ["STATE SNAP"] * 3 and len(s.ser.notes) == 2, (s.cmds, s.ser.notes)
    assert s.ser.notes[0].startswith("scr-wait dirty=1 color-green") and "DI-74 排查口径" in s.ser.notes[0], s.ser.notes
    assert "根因已修" in s.ser.notes[0] and "未修" not in s.ser.notes[0], s.ser.notes
    assert s.ser.notes[1].startswith("scr-wait dirty=0") and "ms" in s.ser.notes[1], s.ser.notes
    assert s.last == "kept", s.last

    s = WaitSession([snap(1)] * 10)
    helper(s, "timeout")
    assert 2 <= len(s.cmds) <= 5 and len(s.ser.notes) == 2, (s.cmds, s.ser.notes)
    assert s.ser.notes[1].startswith("scr-wait dirty=1") and "超时" in s.ser.notes[1], s.ser.notes
    assert s.last == "kept", s.last
    assert inject.Session.SCR_WAIT_S <= 3.0, inject.Session.SCR_WAIT_S
    print("[PASS] scr-wait: clean no-note, dirty polled with scr-wait notes, timeout bounded, last preserved")


def check_ui_gesture_helpers() -> None:
    """`UI DRAG` / `UI LPRESS` helper（5D-1a Task 1）：命令行与回显正则钉住固件回显的字面形式、参数恒显式；
    越界在主机侧拒绝（不发命令）；回显不匹配 ⇒ FAIL；timeout 随 steps / ms 放宽。"""
    drag_cmd = getattr(inject, "ui_drag_cmd", None)
    assert drag_cmd is not None, "inject needs the UI DRAG / UI LPRESS helpers"

    class GestureSession(FakeSession):
        def __init__(self, reply):
            super().__init__()
            self.reply = reply
            self.cmds = []
            self.timeouts = []
            self.timeout = 3.0
            self.last = ""
            self.failures = 0

        expect = inject.Session.expect  # 真实现（正则取 self.last）

        def cmd(self, line, timeout=None):
            self.cmds.append(line)
            self.timeouts.append(timeout)
            self.last = self.reply
            return self.last

    saved_sleep = inject.time.sleep
    inject.time.sleep = lambda _s: None
    try:
        assert drag_cmd(1108, 611, 300, 400) == "UI DRAG 1108 611 300 400 8", drag_cmd(1108, 611, 300, 400)
        assert drag_cmd(0, 72, 1279, 719, 64) == "UI DRAG 0 72 1279 719 64"
        # hold（5D-1a Task 3）：>0 才出现在命令行；回显恒带 hold=
        assert drag_cmd(300, 300, 300, 240, 4, inject.UI_DRAG_HOLD_MS) == "UI DRAG 300 300 300 240 4 450"
        assert inject.ui_lpress_cmd(1108, 611) == "UI LPRESS 1108 611 450"
        assert inject.ui_lpress_cmd(1108, 611, 1) == "UI LPRESS 1108 611 1"
        drag_echo = re.compile(inject.ui_drag_echo(1108, 611, 300, 400), re.MULTILINE)
        assert drag_echo.search("UI DRAG x1=1108 y1=611 x2=300 y2=400 steps=8 hold=0 ok\nsloop> ")
        assert not drag_echo.search("UI DRAG x1=1108 y1=611 x2=300 y2=400 steps=8 ok\nsloop> ")  # 旧回显
        assert not drag_echo.search("UI DRAG x1=1108 y1=611 x2=301 y2=400 steps=8 hold=0 ok\nsloop> ")
        assert not drag_echo.search("UI DRAG x1=1108 y1=611 x2=300 y2=400 steps=9 hold=0 ok\nsloop> ")
        assert re.search(inject.ui_drag_echo(300, 300, 300, 240, 4, 450),
                        "UI DRAG x1=300 y1=300 x2=300 y2=240 steps=4 hold=450 ok\nsloop> ")
        assert not re.search(inject.ui_drag_echo(300, 300, 300, 240, 4, 450),
                             "UI DRAG x1=300 y1=300 x2=300 y2=240 steps=4 hold=0 ok\nsloop> ")
        assert not drag_echo.search("用法: UI DRAG <x1=0..1279> …\nsloop> ")
        assert not drag_echo.search("UI ERR drag (ESP_ERR_NO_MEM)\nsloop> ")
        lpress_echo = re.compile(inject.ui_lpress_echo(1108, 611, 600), re.MULTILINE)
        assert lpress_echo.search("UI LPRESS x=1108 y=611 ms=600 ok\nsloop> ")
        assert not lpress_echo.search("UI LPRESS x=1108 y=611 ms=60 ok\nsloop> ")
        assert not lpress_echo.search("UI ERR not_started\nsloop> ")
        print("[PASS] UI DRAG/LPRESS: command lines explicit, echoes pinned to firmware text")

        s = GestureSession("UI DRAG x1=1108 y1=611 x2=300 y2=400 steps=8 hold=0 ok\nsloop> ")
        inject.ui_drag(s, 1108, 611, 300, 400)
        assert s.cmds == ["UI DRAG 1108 611 300 400 8"] and s.events == [("ok", "UI DRAG (1108,611)→(300,400) ×8")]
        assert s.timeouts[0] == 3.0, s.timeouts  # 8 段：默认超时够用
        s = GestureSession("UI DRAG x1=300 y1=300 x2=300 y2=240 steps=4 hold=450 ok\nsloop> ")
        inject.ui_drag(s, 300, 300, 300, 240, 4, hold=450, label="level drag")
        assert s.cmds == ["UI DRAG 300 300 300 240 4 450"] and s.events == [("ok", "level drag")]
        assert s.timeouts[0] == 3.0, s.timeouts  # 450ms + 4 段仍在默认超时内
        s = GestureSession("UI DRAG x1=300 y1=300 x2=300 y2=240 steps=4 hold=3000 ok\nsloop> ")
        inject.ui_drag(s, 300, 300, 300, 240, 4, hold=3000)
        assert s.timeouts[0] == 4.04, s.timeouts  # hold/1000 + steps×0.01 + 1
        s = GestureSession("UI LPRESS x=1108 y=611 ms=600 ok\nsloop> ")
        inject.ui_lpress(s, 1108, 611, 600, label="mode button long press")
        assert s.cmds == ["UI LPRESS 1108 611 600"]
        assert s.events == [("ok", "mode button long press")] and s.timeouts[0] == 3.0, (s.events, s.timeouts)
        s = GestureSession("UI LPRESS x=1108 y=611 ms=3000 ok\nsloop> ")
        inject.ui_lpress(s, 1108, 611, 3000)
        assert s.events[0][0] == "ok" and s.timeouts[0] == 4.0, (s.events, s.timeouts)  # ms/1000 + 1
        print("[PASS] UI DRAG/LPRESS: helpers send one command, assert echo, widen timeout")

        s = GestureSession("用法: UI DRAG <x1=0..1279> <y1=0..719> <x2=0..1279> <y2=0..719> [steps=1..64]（屏幕绝对坐标）\nsloop> ")
        inject.ui_drag(s, 1108, 611, 300, 400)
        assert s.events[0][0] == "fail", s.events
        s = GestureSession("UI ERR not_started\nsloop> ")
        inject.ui_lpress(s, 1108, 611)
        assert s.events[0][0] == "fail", s.events
        print("[PASS] UI DRAG/LPRESS: usage line / ERR token fail the assertion")

        s = GestureSession("UI DOWN x=1108 y=611 ok\nsloop> ")
        inject.ui_down(s, 1108, 611, label="press without release")
        assert s.cmds == ["UI DOWN 1108 611"] and s.events == [("ok", "press without release")]
        s = GestureSession("UI MOVE x=300 y=400 ok\nsloop> ")
        inject.ui_move(s, 300, 400, label="move while pressed")
        assert s.cmds == ["UI MOVE 300 400"] and s.events == [("ok", "move while pressed")]
        s = GestureSession("UI UP ok\nsloop> ")
        inject.ui_up(s, label="release after track change")
        assert s.cmds == ["UI UP"] and s.events == [("ok", "release after track change")]
        for reply in ("UI ERR no_press\nsloop> ", "UI ERR quiesced\nsloop> "):
            s = GestureSession(reply)
            inject.ui_up(s)
            assert s.events[0][0] == "fail", s.events
        print("[PASS] UI DOWN/MOVE/UP: split gestures keep press and release under script control")

        s = GestureSession("never read")
        for bad in ((1280, 611, 300, 400), (1108, 720, 300, 400), (1108, 611, -1, 400), (1108, 611, 300, -1)):
            try:
                inject.ui_drag(s, *bad)
            except inject.InjectError:
                pass
            else:
                raise AssertionError(f"out-of-range UI DRAG {bad} was sent")

        for bad_steps in (0, 65):
            try:
                inject.ui_drag(s, 1108, 611, 300, 400, steps=bad_steps)
            except inject.InjectError:
                pass
            else:
                raise AssertionError(f"out-of-range UI DRAG steps {bad_steps} was sent")
        for bad_hold in (-1, 3001):
            try:
                inject.ui_drag(s, 1108, 611, 300, 400, hold=bad_hold)
            except inject.InjectError:
                pass
            else:
                raise AssertionError(f"out-of-range UI DRAG hold {bad_hold} was sent")
        for bad_ms in (0, 3001):
            try:
                inject.ui_lpress(s, 1108, 611, bad_ms)
            except inject.InjectError:
                pass
            else:
                raise AssertionError(f"out-of-range UI LPRESS ms {bad_ms} was sent")
        assert s.cmds == [], s.cmds
        print("[PASS] UI DRAG/LPRESS: out-of-range args rejected on the host, nothing sent")
    finally:
        inject.time.sleep = saved_sleep


def check_sync_pattern_capture_gate() -> None:
    helper = getattr(inject, "sync_pattern_capture_restorable", None)
    assert helper is not None, "sync pattern pairs need a fail-closed capture predicate"
    cap = {"dump": {k: {"steps": [{"flags": 0} for _ in range(64)]} for k in range(4)}}
    assert helper(cap) and helper(cap, 1)
    cap["dump"][1]["steps"][4]["flags"] = 4
    assert not helper(cap) and not helper(cap, 1)
    assert helper(cap, 0) and helper(cap, 2)
    assert not helper({}) and not helper(None)
    print("[PASS] sync undo/redo capture gate rejects unwritable synth flags and missing steps")


def check_warn_summary() -> None:
    helper = getattr(inject, "scenario_summary", None)
    assert helper is not None, "runner needs a testable WARN summary"

    class Result:
        scenario = "seq"
        resets = 0
        pending = 0
        warnings = 0

    result = Result()
    summary, warning = helper(result)
    assert "WARN=0" in summary and warning is None
    result.warnings = 3
    summary, warning = helper(result)
    assert "WARN=3" in summary
    assert warning == "[WARN] 3 条降级为跳过（见上）——门禁须人工确认"
    print("[PASS] runner summary always reports WARN count and surfaces degraded skips")


def check_ui_injection_lifecycle_contract() -> None:
    """拆分 indev 安全取消的源码契约；LVGL 回调行为另由代码审查与设备 seq 覆盖。"""
    root = Path(inject.__file__).resolve().parents[2]
    ui = (root / "firmware/components/sloop_ui/src/ui.c").read_text(encoding="utf-8")
    console = (root / "firmware/main/console.c").read_text(encoding="utf-8")
    page_seq = (root / "firmware/components/sloop_ui/src/page_seq.c").read_text(encoding="utf-8")
    assert "lv_indev_reset(s_inj_held, NULL);" in ui
    assert "esp_err_t sloop_ui_test_inject_reset(void)" in ui
    assert ui.count("inj_cancel_locked();") >= 3  # inj_open / 公共复位 / quiesce ON
    for name in ("sloop_ui_test_move", "sloop_ui_test_up"):
        body = re.search(rf"esp_err_t {name}\([^)]*\)\n\{{.*?\n\}}", ui, re.S)
        assert body is not None and "if (!s_started)" in body.group(0) and "if (s_quiesced)" in body.group(0), name
    up = re.search(r"esp_err_t sloop_ui_test_up\(void\)\n\{.*?\n\}", ui, re.S)
    assert up is not None and "sloop_ui_test_inject_reset()" in up.group(0)
    assert "case LV_EVENT_INDEV_RESET:" in page_seq
    assert "(void)sloop_ui_test_inject_reset();" in console
    print("[PASS] UI injection lifecycle: reset-not-release, quiesce guards, console/session cleanup contracts")


def check_fm1_quiesce_rec() -> None:
    """`fm1_quiesce`：STOP 之后重读再判 REC（STOP 前的快照不能把 REC 重新 armed）。

    I1 复审的根因用例：入口 playing=1 + REC 开，上游 STOP 自己清 rec/rec_wait ⇒ 不得再发
    op 4；REC 真开着（停止态 armed / recording）时才 toggle 一次，已经关了就一条命令都不发。"""
    class QuiesceSession(FakeSession):
        def __init__(self, live_state):
            super().__init__()
            self.state = live_state
            self.cmds = []

        def cmd(self, line, timeout=None):
            self.cmds.append(line)
            return ""

        def expect(self, pattern, label=""):
            return None

    saved = {name: getattr(inject, name) for name in
             ("sync_mode", "sync_live", "seq_apply", "sync_wait_queue", "sync_wait")}
    mode = {"mode": "companion", "valid": 1, "stale": 0, "queue": 0}
    try:
        inject.sync_mode = lambda _s: dict(mode)
        inject.sync_live = lambda s: dict(s.state)
        inject.sync_wait = lambda read, pred, timeout: read()

        def fake_queue(_s, timeout=None):
            return {}

        def fake_apply(_s, line, label, applied=1):
            _s.cmds.append(f"SEQ APPLY {line}")
            if line == "STOP":          # 上游 seq.c：STOP 清 song.rec 与 rec_wait
                _s.state.update(playing=0, recs=0, flags2=_s.state["flags2"] & ~1)
            elif line == "RECTOGGLE":   # 上游 rec_toggle：置位时按一次全清
                _s.state.update(recs=0, flags2=_s.state["flags2"] & ~1)

        inject.sync_wait_queue = fake_queue
        inject.seq_apply = fake_apply

        # A. 走带中 + REC 开：STOP 清 rec ⇒ 只发 STOP，RECTOGGLE 一条都不发
        s = QuiesceSession({"playing": 1, "recs": 0x01, "flags2": 0x01})
        inject.fm1_quiesce(s, "A")
        assert s.cmds == ["SEQ APPLY STOP"], s.cmds
        assert not [e for e in s.events if e[0] == "fail"], s.events
        assert any(e[0] == "ok" and "playing=0 recs=0x00" in e[1] for e in s.events), s.events

        # B. 停止态 armed：重读后仍在 ⇒ toggle 一次并断言已关
        s = QuiesceSession({"playing": 0, "recs": 0x00, "flags2": 0x01})
        inject.fm1_quiesce(s, "B")
        assert s.cmds == ["SEQ APPLY RECTOGGLE"], s.cmds
        assert not [e for e in s.events if e[0] == "fail"], s.events

        # C. 已静默：不发任何命令，只报读数
        s = QuiesceSession({"playing": 0, "recs": 0x00, "flags2": 0x02})
        inject.fm1_quiesce(s, "C")
        assert s.cmds == [], s.cmds
        assert any(e[0] == "ok" and "flags2=0x02" in e[1] for e in s.events), s.events
    finally:
        for name, value in saved.items():
            setattr(inject, name, value)
    print("[PASS] fm1_quiesce: STOP-then-reread (no re-arm), toggle only when REC is on, no-op when clean")


def main() -> None:
    check_sync_pattern_capture_gate()
    check_warn_summary()
    check_close_mismatch()
    check_exception_bracket()
    check_nav_control_tap()
    check_guarded_snapshot_load()
    check_runner_livehash_gate()
    check_device_projection()
    check_scr_wait_clean()
    check_ui_gesture_helpers()
    check_ui_injection_lifecycle_contract()
    check_fm1_quiesce_rec()
    print("snapshot selftest OK")


if __name__ == "__main__":
    main()
