#!/usr/bin/env python3
"""5C-3 Task 3 one-off device check: pages drive the FM-1 in companion mode; mode entry points.

Read-only until the capture file fm1-orig-<stamp>.txt is complete. Every FM-1 write goes through the
companion executor (UI gestures / console PARAM RAW / PARAM GLOBAL / SYNC MODE). Transcript: raw serial
bytes (inject.Session) in firmware/build/verify/inject-task3-<stamp>.log; PASS/FAIL on stdout.
"""
import re
import sys
import time
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
VERIFY = ROOT / "firmware" / "build" / "verify"
VERIFY.mkdir(parents=True, exist_ok=True)
STAMP = f"{datetime.now():%Y%m%d-%H%M%S}"
ORIG = VERIFY / f"fm1-orig-{STAMP}.txt"
s = inject.Session(PORT, VERIFY / f"inject-task3-{STAMP}.log", VERIFY, STAMP, "task3", retries=0)
P = s.ok
F = s.fail
orig_lines = []


def rec(cmd, resp):
    orig_lines.append(f"[{datetime.now().isoformat()}] CMD {cmd}\n{resp.strip()}\n")


def trackdump(k):
    s.cmd(f"FM1 TRACKDUMP {k}")
    head = re.search(rf"^FM1 TRACKDUMP track={k} engine=(\d+) preset=(\d+) p_count=(\d+)", s.last, re.M)
    if head is None:
        raise inject.InjectError(f"FM1 TRACKDUMP {k}: {s.last.strip()[-200:]!r}")
    vals = {int(i): int(v) for i, v in re.findall(r"^P(\d+)=(-?\d+)", s.last, re.M)}
    return {"engine": int(head.group(1)), "preset": int(head.group(2)), "p": vals}


def trackmix(k):
    s.cmd(f"FM1 TRACKMIX {k}")
    m = re.search(r"FM1 TRACKMIX track=(\d+) level=(-?\d+) mute=(\d)", s.last)
    if m is None or int(m.group(1)) != k:
        raise inject.InjectError(f"FM1 TRACKMIX {k}: {s.last.strip()[-200:]!r}")
    return (int(m.group(2)), int(m.group(3)))


def live():
    s.cmd("SYNC LIVE")
    m = re.search(r"mutes=0x([0-9A-Fa-f]+) solos=0x([0-9A-Fa-f]+) recs=0x[0-9A-Fa-f]+ sel=(\d)", s.last)
    if m is None:
        raise inject.InjectError(f"SYNC LIVE: {s.last.strip()[-200:]!r}")
    return {"mutes": int(m.group(1), 16), "solos": int(m.group(2), 16), "sel": int(m.group(3))}


def get(scope, i):
    s.cmd(f"FM1 GET {scope} {i}")
    m = re.search(rf"^FM1 GET scope={scope} id={i} value=(-?\d+)", s.last, re.M)
    if m is None:
        raise inject.InjectError(f"FM1 GET {scope} {i}: {s.last.strip()[-200:]!r}")
    return int(m.group(1))


def snap():
    s.cmd("SYNC SNAP")
    head = re.search(r"SYNC SNAP valid=(\d) stale=(\d) reload=(\d) version=(\d+).*?loads=(\d+) failed=(\d+)", s.last)
    push = re.search(r"SYNC SNAP PUSH changed=(\d+) track_changed=(\d+) reload=(\d+) step_changed=(\d+)", s.last)
    trk = {int(k): (int(e), int(pr)) for k, e, pr in
           re.findall(r"SYNC SNAP T(\d) engine=(\d+) preset=(\d+)", s.last)}
    return {"valid": int(head.group(1)), "stale": int(head.group(2)), "loads": int(head.group(5)),
            "push_reload": int(push.group(3)), "push_changed": int(push.group(1)) + int(push.group(2)),
            "trk": trk, "raw": s.last}


def mode():
    s.cmd("SYNC MODE")
    m = re.search(r"SYNC MODE mode=(\w+) valid=(\d) stale=(\d) queue=(\d+)", s.last)
    return {"mode": m.group(1), "valid": int(m.group(2)), "stale": int(m.group(3)), "queue": int(m.group(4))}


def out_muted():
    s.cmd("ENG OUT")
    return int(s.snap_int(r"muted=(\d)"))


def livehash():
    s.cmd("STORE LIVEHASH")
    return int(re.search(r"LIVEHASH ([0-9A-F]{8})", s.last).group(1), 16)


def eng_snap():
    s.cmd("ENG SNAP")
    return [ln for ln in s.last.splitlines() if ln.startswith("ENG SNAP")]


def slot(card, s_i):
    s.cmd(f"UI SOUND CARD {card} SLOT {s_i}")
    m = re.search(r"UI SOUND SLOT card=(\d+) slot=(\d+) flat=(\d+) present=(\d) scope=(-|\d+) id=(-|\d+) "
                  r'label="([^"]*)" locked=(\d+) value=(-?\d+) x=(-?\d+) y=(-?\d+) w=(-?\d+) h=(-?\d+)', s.last)
    if m is None:
        return None
    return {"card": int(m.group(1)), "slot": int(m.group(2)), "flat": int(m.group(3)), "present": int(m.group(4)),
            "scope": m.group(5), "id": int(m.group(6)) if m.group(6) != "-" else None,
            "label": m.group(7), "locked": int(m.group(8)), "value": int(m.group(9)),
            "rect": tuple(int(m.group(i)) for i in range(10, 14))}


def present_slots():
    out = []
    for c in range(13):
        for si in range(8):
            r = slot(c, si)
            if r is None or not r["present"]:
                if r is not None:
                    break
                continue
            out.append(r)
    return out


def wait_snap(pred, timeout=4.0, what=""):
    t0 = time.monotonic()
    last = snap()
    while not pred(last) and time.monotonic() - t0 < timeout:
        time.sleep(0.05)
        last = snap()
    s.ser.note(f"wait {what}: {(time.monotonic() - t0) * 1000:.0f}ms loads={last['loads']} push_reload={last['push_reload']}")
    return last


def fader_set(k, want):
    """Mixer fader TAP to an exact level (UI mixer page): derive y, search ±4 px on the device truth."""
    s.cmd("UI mixer")
    y0 = 72 + 112 + 54 + 12 + round(276 * (1 - want / 127))  # page_mixer.c level_from_y 的反函数
    for dy in (0, 1, -1, 2, -2, 3, -3, 4, -4):
        s.cmd("TAP %d %d" % inject.mixer_fader_xy(k, y0 + dy))
        time.sleep(0.3)
        if trackmix(k)[0] == want:
            return True
    return False


def keys(codes):
    lines = []
    for c in codes:
        lines += [f"KEY 0x{c:02X} down", f"KEY 0x{c:02X} up"]
    s.cmd_batch(lines)
    got = re.findall(r"KEY 0x([0-9A-F]{2}) (down|up) \S+ elapsed_us=\d+", s.last)
    return [(ev, int(c, 16)) for c, ev in got]


def mode_key():
    """Sym(0x30) held + enter(0x3D): batch so the layer is held when enter arrives."""
    s.cmd_batch(["KEY 0x30 down", "STATE SNAP", "KEY 0x3D down", "KEY 0x3D up", "KEY 0x30 up", "STATE SNAP"])
    held = re.findall(r"layer_held=0x([0-9A-F]{2})", s.last)
    got = [(ev, int(c, 16)) for c, ev in re.findall(r"KEY 0x([0-9A-F]{2}) (down|up) \S+ elapsed_us=\d+", s.last)]
    return held, got


BTN = (960 + (1280 - 960 - 24) // 2, 72 + 14 * 36 + 4 + (72 - 9) // 2)  # (1108, 614)
ROW_MODE_BOX = (48, 72 + 14 * 36, 900, 72 + 15 * 36)
ROW_HINT_BOX = (48, 72 + 15 * 36, 900, 72 + 16 * 36)
ROW_SYNC_BOX = (48, 72 + 16 * 36, 1280, 72 + 17 * 36)
ROW_SNAP_BOX = (48, 72 + 17 * 36, 900, 72 + 18 * 36)
BTN_BOX = (968, 72 + 14 * 36 + 8, 1252, 72 + 16 * 36 - 8)
HINT_BOX = (16, 72 + 40 + 6, 700, 72 + 40 + 32)

state = {"orig": None, "h0": None, "eng0": None, "sel_local": None, "restored": False}


def restore_fm1():
    """Restore the FM-1 through the companion executor and verify; idempotent."""
    if state["orig"] is None:
        return
    o = state["orig"]
    m = mode()
    if m["mode"] != "companion":
        s.cmd("SYNC MODE companion")
    s.ser.note("restore: begin")
    # engine/preset of track 0 back via the Sound picker (PRESET/SET paths of the executor)
    s.cmd("UI sound")
    for _ in range(3):
        td = trackdump(0)
        if td["engine"] == o["td"][0]["engine"]:
            break
        s.cmd("TAP %d %d" % inject.SOUND_NAME_ROW0)
        s.expect(r"-> SOUND pick open row=0", "restore: open engine picker")
        inject.sound_pick_tap(s, o["td"][0]["engine"], r"-> SOUND pick engine=\d+ (CMD_SET_ENGINE|unchanged)", "restore: engine row")
        wait_snap(lambda sn: sn["trk"][0][0] == o["td"][0]["engine"], what="restore engine")
    for _ in range(3):
        td = trackdump(0)
        if td["preset"] == o["td"][0]["preset"]:
            break
        s.cmd("TAP %d %d" % inject.SOUND_NAME_ROW1)
        s.expect(r"-> SOUND pick open row=1", "restore: open preset picker")
        inject.sound_pick_tap(s, o["td"][0]["preset"], r"-> SOUND pick preset=\d+ (CMD_SET_PRESET|unchanged)", "restore: preset row")
        wait_snap(lambda sn: sn["trk"][0][1] == o["td"][0]["preset"], what="restore preset")
    # params of track 0 (device sel must be 0 == local sel 0 for console PARAM RAW → TRACK_PARAM[0])
    s.cmd("TAP %d %d" % inject.sound_sel_tap_xy(0))
    s.expect(r"-> TRACKS select track=0 CMD_SELECT_TRACK", "restore: select track 0")
    for _ in range(2):
        lv = live()
        if lv["sel"] == 0:
            break
        time.sleep(0.2)
    td = trackdump(0)
    diff = {i: v for i, v in o["td"][0]["p"].items() if td["p"].get(i) != v}
    s.ser.note(f"restore: track 0 differing ids after preset restore: {diff}")
    for i, v in diff.items():
        s.cmd(f"PARAM RAW {i} {v}")
    # drum kit (P_E0) only via the KIT picker on the device-selected drum track (CMD_SET_PARAM)
    td3 = trackdump(3)
    diff3 = {i: v for i, v in o["td"][3]["p"].items() if td3["p"].get(i) != v}
    if diff3:
        assert set(diff3) == {63}, f"track 3 diffs beyond P_E0: {diff3}"
        s.cmd("UI sound")
        s.cmd("TAP %d %d" % inject.sound_sel_tap_xy(3))
        s.expect(r"-> TRACKS select track=3 CMD_SELECT_TRACK", "restore: select drum track")
        time.sleep(0.5)
        s.cmd("TAP %d %d" % inject.SOUND_NAME_ROW0)
        s.expect(r"-> SOUND pick open row=0", "restore: open kit picker")
        inject.sound_pick_tap(s, diff3[63], rf"-> SOUND pick kit={diff3[63]} CMD_SET_PARAM", "restore: kit row")
        time.sleep(0.5)
    for k in (1, 2):
        tdk = trackdump(k)
        d = {i: v for i, v in o["td"][k]["p"].items() if tdk["p"].get(i) != v}
        assert not d, f"track {k} unexpectedly modified: {d}"
    # levels / mute / solo / selection back through the executor (PARAM GLOBAL = SET scope 1)
    for k in range(4):
        cur = trackmix(k)
        if cur[0] == o["mix"][k][0]:
            continue
        if k == 3:
            s.cmd(f"PARAM GLOBAL 25 {o['mix'][k][0]}")
        elif k == 0:
            s.cmd(f"PARAM RAW 0 {o['mix'][k][0]}")
        else:
            fader_set(k, o["mix"][k][0])
    s.cmd("UI mixer")
    lv = live()
    for k in range(4):
        want_mute = (o["live"]["mutes"] >> k) & 1
        if ((lv["mutes"] >> k) & 1) != want_mute:
            s.cmd("TAP %d %d" % inject.mixer_btn_xy(k, 0))
            s.expect(rf"-> MIXER mute track={k} value={want_mute}", f"restore: mute track {k}")
        want_solo = (o["live"]["solos"] >> k) & 1
        if ((lv["solos"] >> k) & 1) != want_solo:
            s.cmd("TAP %d %d" % inject.mixer_btn_xy(k, 1))
            s.expect(rf"-> MIXER solo track={k} value={want_solo}", f"restore: solo track {k}")
    if live()["sel"] != o["live"]["sel"]:
        s.cmd("UI sound")
        s.expect(r"UI page=sound \(6\)", "restore: UI sound")
        s.cmd("TAP %d %d" % inject.sound_sel_tap_xy(o["live"]["sel"]))
        s.expect(rf"-> TRACKS select track={o['live']['sel']} CMD_SELECT_TRACK", "restore: selection")
    time.sleep(0.5)
    s.cmd("SYNC MODE local")
    verify_restore("restore")


def verify_restore(tag):
    o = state["orig"]
    s.cmd("SYNC LOAD")
    s.expect(r"SYNC LOAD ok", f"{tag}: SYNC LOAD")
    bad = []
    for k in range(4):
        td = trackdump(k)
        if td["engine"] != o["td"][k]["engine"] or td["preset"] != o["td"][k]["preset"]:
            bad.append(f"T{k} engine/preset {td['engine']}/{td['preset']}≠{o['td'][k]['engine']}/{o['td'][k]['preset']}")
        d = {i: (v, td["p"].get(i)) for i, v in o["td"][k]["p"].items() if td["p"].get(i) != v}
        if d:
            bad.append(f"T{k} params {d}")
        if trackmix(k) != o["mix"][k]:
            bad.append(f"T{k} mix {trackmix(k)}≠{o['mix'][k]}")
    lv = live()
    if (lv["sel"], lv["mutes"], lv["solos"]) != (o["live"]["sel"], o["live"]["mutes"], o["live"]["solos"]):
        bad.append(f"LIVE {lv}≠{o['live']}")
    for i in range(50):
        v = get(1, i)
        if v != o["g"][i]:
            bad.append(f"G{i} {v}≠{o['g'][i]}")
    (P if not bad else F)(f"{tag}: FM-1 restored and verified (4×TRACKDUMP 71 params, TRACKMIX×4, LIVE sel/mutes/solos, GET scope1×50) mismatches={bad}")
    rec("VERIFY " + tag, "\n".join(bad) or "all equal")


try:
    # ------------------------------------------------------------------ A. baseline (read-only)
    inject.palette_normalise(s)  # R23：像素探针假定 MONO；finally 还原入口调色板
    s.cmd("UI")
    entry_page = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (entry_page.group(1), entry_page.group(2))
    s.cmd("STATE SNAP")
    state["sel_local"] = s.snap_int(r"selected_track=(\d+)")
    m = mode()
    (P if m["mode"] == "local" and m["valid"] == 1 and m["stale"] == 0 else F)(f"A: boot default SYNC MODE {m}（期望 local / valid=1 / stale=0）")
    (P if out_muted() == 0 else F)("A: LOCAL: ENG OUT muted=0")
    state["eng0"] = eng_snap()
    state["h0"] = livehash()
    s.cmd("FM1 STATUS")
    s.expect(r"FM1 STATUS link=ready .*proto=12 .*need_upgrade=0", "A: FM-1 link ready, proto 12")
    lv0 = live()

    # ------------------------------------------------------------------ B. capture (READ ONLY)
    o = {"live": lv0, "td": [trackdump(k) for k in range(4)], "mix": [trackmix(k) for k in range(4)],
         "g": [get(1, i) for i in range(50)], "scope0": [get(0, i) for i in range(71)]}
    rec("SYNC SNAP", snap()["raw"])
    s.cmd("SYNC LIVE")
    rec("SYNC LIVE", s.last)
    for k in range(4):
        s.cmd(f"FM1 TRACKDUMP {k}")
        rec(f"FM1 TRACKDUMP {k}", s.last)
    for k in range(4):
        s.cmd(f"FM1 TRACKMIX {k}")
        rec(f"FM1 TRACKMIX {k}", s.last)
    for i in range(71):
        rec(f"FM1 GET 0 {i}", (s.cmd(f"FM1 GET 0 {i}"), s.last)[1])
    for i in range(50):
        rec(f"FM1 GET 1 {i}", (s.cmd(f"FM1 GET 1 {i}"), s.last)[1])
    ORIG.write_text(f"# FM-1 original capture (READ ONLY) before first write, started={STAMP}\n" + "\n".join(orig_lines) + "\n")
    state["orig"] = o
    (P if ORIG.exists() else F)(f"B: capture written {ORIG.name} (sel={lv0['sel']} T0 engine={o['td'][0]['engine']} preset={o['td'][0]['preset']} "
                                 f"BPM={o['g'][0]} DRLVL={o['g'][25]} mix={o['mix']})")
    assert lv0["sel"] == 3 and o["td"][0]["engine"] == 2, "unexpected FM-1 start state; adjust the script"

    # ------------------------------------------------------------------ C. Device page LOCAL
    s.cmd("UI device")
    s.expect(r"UI page=device \(19\)", "C: UI device")
    time.sleep(0.2)
    img = s.capture("device-local")
    s.probe(img, "C: mode button fill = accent (left of the label)", 1000, BTN[1], inject.C_YELLOW)
    s.probe_region(img, "C: mode button label ink (UI_BG on accent)", BTN_BOX, inject.C_BG, 16, 20)
    s.probe_region(img, "C: MODE row text", ROW_MODE_BOX, inject.C_TEXT, 16, 20)
    s.probe_region(img, "C: hint 'FM-1 CONNECTED - SWITCH?' (accent)", ROW_HINT_BOX, inject.C_YELLOW, 16, 20)
    s.probe_region(img, "C: SYNC row (dim)", ROW_SYNC_BOX, inject.C_TEXT_DIM, 16, 20)
    s.probe_region(img, "C: SNAP row (dim)", ROW_SNAP_BOX, inject.C_TEXT_DIM, 16, 20)
    s.cmd("UI DEVICE")
    s.expect(r"mode=local snap_valid=1 snap_stale=0 queue=0", "C: UI DEVICE mode/snap/queue projection")

    # ------------------------------------------------------------------ D. SYNC MODE companion
    s.cmd("SYNC MODE companion")
    s.expect(r"SYNC MODE mode=companion valid=1 stale=0", "D: SYNC MODE companion")
    (P if out_muted() == 1 else F)("D: COMPANION: ENG OUT muted=1")
    (P if eng_snap() == state["eng0"] else F)("D: local ENG SNAP unchanged by the switch")
    (P if livehash() == state["h0"] else F)(f"D: LIVEHASH {livehash():08X} == entry {state['h0']:08X} in companion")
    time.sleep(0.2)
    img = s.capture("device-companion")
    s.probe_region(img, "D: MODE row text (accent in companion)", ROW_MODE_BOX, inject.C_YELLOW, 16, 20)
    n_hint = inject.count_region(img, ROW_HINT_BOX, inject.C_YELLOW, 16)
    (P if n_hint < 10 else F)(f"D: hint row has no SWITCH? text in companion (accent px {n_hint})")
    s.probe_region(img, "D: button label ink (UI_BG)", BTN_BOX, inject.C_BG, 16, 20)

    # ------------------------------------------------------------------ E. Sound page shows FM-1 values
    s.cmd("UI sound")
    s.expect(r"UI page=sound \(6\)", "E: UI sound")
    r = slot(0, 0)
    (P if r["value"] == o["g"][0] else F)(f"E: BPM slot shows FM-1 BPM {r['value']} (FM1 GET 1 0 = {o['g'][0]}; local is 132)")
    s.cmd("TAP %d %d" % inject.sound_sel_tap_xy(0))
    s.expect(r"-> TRACKS select track=0 CMD_SELECT_TRACK", "E: TAP track cell 1 (→ device TRACK 0)")
    lv = live()
    t0 = time.monotonic()
    while (lv["sel"] != 0 or mode()["queue"] != 0) and time.monotonic() - t0 < 2:
        time.sleep(0.05)
        lv = live()
    time.sleep(0.3)  # 队列已空：TRACK 27 已被设备应答，GET scope 0 读的是新选中轨
    (P if lv["sel"] == 0 else F)(f"E: FM-1 selected track = {lv['sel']} (TRACK 27 via executor)")
    time.sleep(0.2)
    slots = present_slots()
    (P if len(slots) > 60 else F)(f"E: Sound dashboard after select: {len(slots)} present slots")
    checked = 0
    bad = []
    eng_desc_bad = []
    for r in slots:
        if r["scope"] == "0" and r["id"] is not None and not r["locked"] and checked < 7:
            got = get(0, r["id"])
            checked += 1
            if got != r["value"]:
                bad.append(f"id{r['id']} {r['label']}: page {r['value']} ≠ FM1 GET {got}")
        # engine slots (P_E0..7): label must follow the FM-1 track's engine (2), not the local one (0)
        if r["scope"] == "0" and r["id"] is not None and 63 <= r["id"] <= 70:
            s.cmd(f"ENG DESC engine {o['td'][0]['engine']} {r['id'] - 63}")
            m = re.search(r"^ENG DESC scope=engine .*?label=\"([^\"]*)\"", s.last, re.M)
            if m and m.group(1) != r["label"]:
                eng_desc_bad.append(f"id{r['id']} label {r['label']!r}≠engine {o['td'][0]['engine']} {m.group(1)!r}")
    (P if checked >= 5 and not bad else F)(f"E: {checked} TRACK slots page value == FM1 GET (mismatches {bad})")
    (P if not eng_desc_bad else F)(f"E: engine-slot labels follow FM-1 engine {o['td'][0]['engine']} (mismatches {eng_desc_bad})")
    s.cmd("UI SOUND PICK")
    s.expect(r"UI SOUND PICK open=0", "E: picker closed")
    time.sleep(0.2)
    img = s.capture("sound-companion")

    # ------------------------------------------------------------------ F. drag a slot → FM-1
    r = slot(2, 0)
    assert r["label"] == "ATK", r
    before = get(0, r["id"])
    pr = inject.sound_knob(s, r["flat"], "press", 44, 0)  # 环带 30..52px
    (P if pr[0] == "value" else F)(f"F: knob press accepted in the ring band ({pr[0]})")
    after_page = inject.sound_knob(s, r["flat"], "drag", 0, -44)[1]
    t0 = time.monotonic()
    after = get(0, r["id"])
    while after != after_page and time.monotonic() - t0 < 2:
        time.sleep(0.05)
        after = get(0, r["id"])
    (P if after != before and after == after_page else F)(
        f"F: slot drag ATK: FM1 GET {before} → {after}, page {after_page}")
    s.cmd("SYNC STATS")
    s.expect(r"SYNC STATS enqueued=\d+ .*timed_out=0 .*dropped=0", "F: queue stats after drag (no timeout/drop)")

    # ------------------------------------------------------------------ G. mixer → FM-1
    s.cmd("UI mixer")
    s.expect(r"UI page=mixer \(1\)", "G: UI mixer")
    time.sleep(0.2)
    img = s.capture("mixer-companion")
    y = inject.MIXER_TRACK_TOP + 40
    s.cmd("TAP %d %d" % inject.mixer_fader_xy(0, y))
    m = re.search(r"-> MIXER level track=0 value=(\d+)", s.last)
    v = int(m.group(1)) if m else -1
    (P if m else F)("G: fader TAP → MIXER level")
    tm = trackmix(0)
    (P if tm[0] == v else F)(f"G: FM1 TRACKMIX 0 level={tm[0]} == fader value {v}")
    s.cmd("UI MIXER LEVEL 0")
    s.expect(rf"UI MIXER LEVEL track=0 value={v}", "G: UI MIXER LEVEL 0 == FM-1 level")
    s.cmd("TAP %d %d" % inject.mixer_btn_xy(0, 0))
    s.expect(r"-> MIXER mute track=0 value=1", "G: MUTE TAP")
    tm = trackmix(0)
    (P if tm[1] == 1 else F)(f"G: FM1 TRACKMIX 0 mute={tm[1]} (level kept {tm[0]})")
    s.cmd("TAP %d %d" % inject.mixer_btn_xy(0, 0))
    s.expect(r"-> MIXER mute track=0 value=0", "G: MUTE TAP again")
    s.cmd("TAP %d %d" % inject.mixer_btn_xy(0, 1))
    s.expect(r"-> MIXER solo track=0 value=1", "G: SOLO TAP")
    t0 = time.monotonic()
    lv = live()
    while lv["solos"] != 1 and time.monotonic() - t0 < 2:
        time.sleep(0.05)
        lv = live()
    (P if lv["solos"] == 1 else F)(f"G: FM-1 LIVE solos=0x{lv['solos']:X} after SOLO TAP")
    s.cmd("TAP %d %d" % inject.mixer_btn_xy(0, 1))
    s.expect(r"-> MIXER solo track=0 value=0", "G: SOLO TAP again")
    lv = live()
    (P if lv["solos"] == 0 else F)(f"G: FM-1 LIVE solos=0x{lv['solos']:X} after second SOLO TAP")
    y = inject.MIXER_TRACK_MID
    s.cmd("TAP %d %d" % inject.mixer_fader_xy(3, y))
    m = re.search(r"-> MIXER level track=3 value=(\d+)", s.last)
    dv = int(m.group(1)) if m else -1
    s.cmd("FM1 GET 1 25")
    g = int(re.search(r"value=(-?\d+)", s.last).group(1))
    (P if g == dv and g != o["g"][25] else F)(f"G: drum fader → G_DRLVL: FM1 GET 1 25 = {g} == fader {dv} (orig {o['g'][25]})")
    s.cmd("SYNC STATS")
    s.expect(r"SYNC STATS enqueued=\d+ coalesced=\d+ sent=\d+ acked=\d+ timed_out=0 retried=\d+ dropped=0 dropped_on_disconnect=0", "G: queue after mixer gestures")
    s.ser.note("G: " + [ln for ln in s.last.splitlines() if ln.startswith("SYNC STATS")][0])

    # ------------------------------------------------------------------ H. picker engine/preset → FM-1 (RELOAD push)
    s.cmd("UI sound")
    s.cmd("TAP %d %d" % inject.sound_sel_tap_xy(0))  # 鼓轨推子把设备选中轨留在了 3：先回轨 0
    s.expect(r"-> TRACKS select track=0 CMD_SELECT_TRACK", "H: reselect track 0")
    t0 = time.monotonic()
    while mode()["queue"] != 0 and time.monotonic() - t0 < 2:
        time.sleep(0.05)
    time.sleep(0.3)
    (P if live()["sel"] == 0 else F)("H: FM-1 selected track back to 0")
    sn0 = snap()
    new_engine = 5 if o["td"][0]["engine"] != 5 else 6
    s.cmd("TAP %d %d" % inject.SOUND_NAME_ROW0)
    s.expect(r"-> SOUND pick open row=0", "H: open engine picker")
    names = tuple(inject.sound_pick_row(s, e)["text"] for e in range(12))
    inject.sound_pick_tap(s, new_engine, rf"-> SOUND pick engine={new_engine} CMD_SET_ENGINE", "H: pick engine")
    sn1 = wait_snap(lambda sn: sn["push_reload"] > sn0["push_reload"] and sn["loads"] > sn0["loads"] and sn["trk"][0][0] == new_engine, what="engine RELOAD")
    (P if sn1["push_reload"] > sn0["push_reload"] and sn1["loads"] > sn0["loads"] else F)(
        f"H: RELOAD push observed after CMD_SET_ENGINE: push reload {sn0['push_reload']}→{sn1['push_reload']}, loads {sn0['loads']}→{sn1['loads']}")
    td = trackdump(0)
    (P if td["engine"] == new_engine else F)(f"H: FM1 TRACKDUMP 0 engine={td['engine']} == {new_engine} ({names[new_engine]})")
    time.sleep(0.3)
    slots_new = present_slots()
    labels0 = {(r["scope"], r["id"]): r["label"] for r in slots}
    changed = [(k, labels0.get(k), r["label"], r["value"]) for r in slots_new for k in [(r["scope"], r["id"])]
               if k[0] == "0" and k[1] is not None and k[1] >= 63 and labels0.get(k) != r["label"]]
    (P if changed else F)(f"H: page followed the RELOAD push: engine-slot labels now {len(changed)} differ from engine {o['td'][0]['engine']}'s (e.g. {changed[:3]})")
    img = s.capture("sound-engine-picked")
    new_preset = 3
    s.cmd("TAP %d %d" % inject.SOUND_NAME_ROW1)
    s.expect(r"-> SOUND pick open row=1", "H: open preset picker")
    inject.sound_pick_tap(s, new_preset, rf"-> SOUND pick preset={new_preset} CMD_SET_PRESET", "H: pick preset")
    sn2 = wait_snap(lambda sn: sn["push_reload"] > sn1["push_reload"] and sn["trk"][0][1] == new_preset, what="preset RELOAD")
    (P if sn2["push_reload"] > sn1["push_reload"] else F)(
        f"H: RELOAD push observed after CMD_SET_PRESET: push reload {sn1['push_reload']}→{sn2['push_reload']}")
    td = trackdump(0)
    (P if td["preset"] == new_preset else F)(f"H: FM1 TRACKDUMP 0 preset={td['preset']} == {new_preset}")
    s.cmd("UI SOUND PICK")
    s.expect(r"UI SOUND PICK open=0", "H: picker closed after pick")

    # ------------------------------------------------------------------ I. rejection hint (companion, unsupported edit)
    s.cmd("UI sound")
    keys([0x4D])  # space = physical PLAY → rejected in companion
    time.sleep(0.2)
    img = s.capture("sound-rejected")
    n_err = inject.count_region(img, HINT_BOX, inject.C_ERROR, 16)
    (P if n_err >= 20 else F)(f"I: hint line shows rejection notice (UI_ERROR px {n_err} in {HINT_BOX})")
    (P if "playing=0" in "\n".join(eng_snap()) else F)("I: local engine still stopped after rejected PLAY")

    # ------------------------------------------------------------------ J. mode entry points
    s.cmd("UI device")
    s.expect(r"UI page=device \(19\)", "J: UI device (companion)")
    s.cmd("TAP %d %d" % BTN)
    s.expect(rf"TAP {BTN[0]},{BTN[1]} page=19 -> MODE local", "J: Device button TAP → MODE local")
    m = mode()
    (P if m["mode"] == "local" else F)(f"J: after button TAP SYNC MODE {m}")
    (P if out_muted() == 0 else F)("J: LOCAL after button: ENG OUT muted=0")
    s.cmd("TAP 1000 300")
    s.expect(r"TAP miss 1000,300 page=19", "J: TAP outside the button still misses")
    held, got = mode_key()
    (P if held == ["01", "00"] and got == [("down", 0x30), ("down", 0x3D), ("up", 0x3D), ("up", 0x30)] else F)(
        f"J: Sym+enter batch: layer_held={held} keys={[(e, hex(c)) for e, c in got]}")
    m = mode()
    (P if m["mode"] == "companion" and out_muted() == 1 else F)(f"J: Sym+enter → {m}, ENG OUT muted={out_muted()}")
    mode_key()
    m = mode()
    (P if m["mode"] == "local" and out_muted() == 0 else F)(f"J: Sym+enter again → {m}, ENG OUT muted={out_muted()}")
    s.cmd("UI sound")
    mode_key()
    m = mode()
    (P if m["mode"] == "companion" else F)(f"J: Sym+enter on the Sound page → {m}")
    s.cmd("UI device")
    keys([0x3D])
    m = mode()
    (P if m["mode"] == "local" else F)(f"J: bare ENTER on DEVICE → {m}")
    keys([0x3D])
    m = mode()
    (P if m["mode"] == "companion" else F)(f"J: bare ENTER on DEVICE again → {m}")
    s.cmd("TAP %d %d" % BTN)
    s.expect(rf"TAP {BTN[0]},{BTN[1]} page=19 -> MODE local", "J: Device button TAP → MODE local (second round)")
    (P if mode()["mode"] == "local" else F)("J: SYNC MODE local after second button TAP")
    s.cmd("SYNC MODE")
    s.expect(r"SYNC MODE mode=local", "J: SYNC MODE (no arg) echoes local")
    (P if livehash() == state["h0"] else F)(f"J: LIVEHASH {livehash():08X} == entry {state['h0']:08X} after the round-trips")
    (P if eng_snap() == state["eng0"] else F)("J: local ENG SNAP unchanged after the round-trips")

    # ------------------------------------------------------------------ K. restore FM-1 (companion), verify
    restore_fm1()
    state["restored"] = True
    (P if livehash() == state["h0"] else F)(f"K: LIVEHASH {livehash():08X} == entry {state['h0']:08X} at the end (LOCAL)")
    (P if eng_snap() == state["eng0"] else F)("K: local ENG SNAP == entry at the end")
    (P if out_muted() == 0 else F)("K: ENG OUT muted=0 in LOCAL at the end")
    s.cmd("UI")
    s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "K: back to the entry page")
except inject.InjectError as e:
    F(f"aborted: {e}")
    try:
        restore_fm1()
        state["restored"] = True
    except Exception as e2:  # noqa: BLE001
        F(f"restore failed: {e2}")
finally:
    try:
        if state["orig"] is not None and not state["restored"]:
            try:
                restore_fm1()
            except Exception as e2:  # noqa: BLE001
                F(f"restore in finally failed: {e2}")
    finally:
        try:
            inject.palette_restore(s, s.snapshots.get("palette_entry"))
        finally:
            s.ser.note(f"task3 end failures={s.failures}")
            s.ser.close()
print(f"task3: failures={s.failures}")
sys.exit(1 if s.failures else 0)
