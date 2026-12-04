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
    helper = getattr(inject, "nav_control_tap", None)
    assert helper is not None, "nav must select a verified empty cell or bracket a non-empty cell"

    class NavSession(FakeSession):
        def __init__(self, states):
            super().__init__()
            self.states = states
            self.cmds = []
            self.snapshots = {}
            self.locks = []

        def cmd(self, line):
            self.cmds.append(line)

        def expect(self, *args):
            pass

    def canonical(step):
        return {"k": 0, "i": step, "n": 0, "note0": 0, "note1": 0, "note2": 0, "note3": 0,
                "vel": 0, "time": 2, "flags": 0, "lvl": 0, "rat": 0, "micro": 0, "fill": 0}

    saved = (inject.eng_step, inject.proj_snapshot_open, inject.proj_snapshot_close,
             inject.seq_locks, inject.live_hash)
    hash_calls = []
    try:
        inject.seq_locks = lambda s, _track: (len(s.locks), s.locks)
        inject.live_hash = lambda _s: hash_calls.append(0x1234) or 0x1234
        session = NavSession({2: {"n": 2, "time": 1}, 4: canonical(4)})
        inject.eng_step = lambda s, _track, step: dict(s.states.get(step, {"n": 1, "time": 0}))
        inject.proj_snapshot_open = lambda *args: (_ for _ in ()).throw(AssertionError("empty cell used snapshot"))
        inject.proj_snapshot_close = lambda *args: None
        helper(session)
        assert [c for c in session.cmds if c.startswith("TAP ")] == [
            f"TAP {inject.step_cell_xy(4, 0)[0]} {inject.step_cell_xy(4, 0)[1]}",
            f"TAP {inject.step_cell_xy(4, 0)[0]} {inject.step_cell_xy(4, 0)[1]}",
        ]
        assert hash_calls == [0x1234, 0x1234]
        print("[PASS] nav TAP skips tied cell, chooses step 4, checks LIVEHASH")

        session = NavSession({4: canonical(4), 5: canonical(5)})
        session.locks = [(4, 1, 100)]
        helper(session)
        taps = [c for c in session.cmds if c.startswith("TAP ")]
        assert taps == [f"TAP {inject.step_cell_xy(5, 0)[0]} {inject.step_cell_xy(5, 0)[1]}"] * 2
        print("[PASS] nav TAP excludes locked empty step 4 and uses visible step 5")

        tied = {"k": 0, "i": 2, "n": 2, "note0": 38, "note1": 40, "note2": 0, "note3": 0,
                "vel": 64, "time": 1, "flags": 2, "lvl": 0, "rat": 0, "micro": 0, "fill": 0}
        session = NavSession({step: dict(tied, i=step) for step in range(64)})
        session.states[20] = canonical(20)       # 可见窗口 0..15 之外：不能成为 TAP 目标
        calls = []
        inject.proj_snapshot_open = lambda s, *args: (s.snapshots.__setitem__("nav.step", (1, True)), calls.append("open"))
        inject.proj_snapshot_close = lambda s, *args: (s.snapshots.pop("nav.step"), calls.append("close"))
        helper(session)
        assert calls == ["open", "close"] and len([c for c in session.cmds if c.startswith("TAP ")]) == 2
        assert hash_calls == [0x1234] * 6
        print("[PASS] nav TAP ignores out-of-window empty step 20 and restores fallback")
    finally:
        (inject.eng_step, inject.proj_snapshot_open, inject.proj_snapshot_close,
         inject.seq_locks, inject.live_hash) = saved


def check_step_edit_entry_order() -> None:
    source = Path(inject.__file__).read_text(encoding="utf-8")
    body = source[source.index("def run_step_edit("):source.index("def erase_clear(")]
    i_stop = body.index("ensure_stopped(s)")
    i_open = body.index('proj_snapshot_open(s, "step_edit.erase"')
    i_select = body.index("select_track(s, 0)")
    assert i_stop < i_open < i_select, \
        "step_edit must stop a playing entry, snapshot the real project, then select track 0"
    print("[PASS] step_edit orders stop -> whole-project snapshot -> select track 0")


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


def main() -> None:
    check_close_mismatch()
    check_exception_bracket()
    check_nav_control_tap()
    check_step_edit_entry_order()
    check_guarded_snapshot_load()
    check_runner_livehash_gate()
    check_device_projection()
    check_scr_wait_clean()
    check_ui_gesture_helpers()
    print("snapshot selftest OK")


if __name__ == "__main__":
    main()
