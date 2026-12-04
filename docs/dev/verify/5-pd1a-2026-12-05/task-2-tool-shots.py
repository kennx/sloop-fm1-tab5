#!/usr/bin/env python3
"""Task 2 device evidence: SEQ page screenshots + pixel probes (LOCAL drum grid / playhead / synth / scroll,
plus one read-only COMPANION frame). Working project is snapshotted to diagnostic slot 3 and restored
(LIVEHASH-proven) on exit; nothing is written to the FM-1."""
import re
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "scripts/inject"))
import inject  # noqa: E402
from PIL import Image  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
TAG = sys.argv[2] if len(sys.argv) > 2 else "task-2-seq"
OUT = ROOT / "firmware/build/verify"
OUT.mkdir(parents=True, exist_ok=True)
stamp = time.strftime("%Y%m%d-%H%M%S")
s = inject.Session(PORT, OUT / f"{TAG}-{stamp}.log", OUT, stamp, TAG)
s.wait_ready()
C = inject

# page_seq.c 宏同源（屏幕绝对坐标 = 页面区相对 + 72）
TABCAT, CW, RH, HDR, LANE_W, BAR_H = 72, 64, 34, 26, 64, 68
GX, HY, RY = LANE_W, TABCAT + BAR_H, TABCAT + BAR_H + HDR


def cell(c, r, dx=5, dy=5):
    return (GX + c * CW + 1 + dx, RY + r * RH + 1 + dy)


def blend(bg, fg, opa):
    return tuple(round(bg[i] * (1 - opa) + fg[i] * opa) for i in range(3))


ORANGE = C.C_ORANGE
LVL = {0: 0.80, 1: 0.40, 2: 0.60, 3: 1.0}


def px(img, label, xy, want, tol=16):
    got = img.getpixel(xy)
    ok = all(abs(got[i] - want[i]) <= tol for i in range(3))
    (s.ok if ok else s.fail)(f"{label} @{xy} got {got} want {want}±{tol}")


def region(img, label, box, rgb, tol, n):
    s.probe_region(img, label, box, rgb, tol, n)


def playhead_col(img):
    im = img
    best, bx = 0, -1
    for x in range(GX, GX + 16 * CW):
        n = sum(1 for y in range(HY + 2, HY + HDR - 2, 2)
                if all(abs(im.getpixel((x, y))[i] - C.C_YELLOW[i]) <= 12 for i in range(3)))
        if n > best:
            best, bx = n, x
    return (bx - GX) // CW if bx >= 0 else -1, best


def tab_probes(img, tag):
    s.probe(img, f"{tag} 子签 0 选中（SEQ）", *C.C_TAB_SEQ_PAGE, C.C_YELLOW)
    s.probe(img, f"{tag} 子签 1 未选中（STEP）", *C.C_TAB_STEP, C.C_PANEL_HI, 10)
    s.probe(img, f"{tag} 子签 2 未选中（TRANSPORT）", *C.C_TAB_TRANSPORT, C.C_PANEL_HI, 10)
    s.probe(img, f"{tag} 子签槽 3 为空（SEQ 三页）", *C.sub_tab_probe(3), C.C_PANEL, 10)
    s.probe(img, f"{tag} 组签选中（SEQ）", *C.C_TAB_SEQ, C.C_YELLOW)


def bar_probes(img, tag, track_rgb, status_text):
    s.probe(img, f"{tag} 轨色块（轨色）", 16 + 4, TABCAT + 18 + 10, track_rgb)
    region(img, f"{tag} 轨名文字（轨色）", (34, TABCAT + 18, 82, TABCAT + 50), track_rgb, 12, 30)
    region(img, f"{tag} 引擎 / kit 名（UI_TEXT）", (88, TABCAT + 18, 368, TABCAT + 50), C.C_TEXT, 12, 40)
    s.probe(img, f"{tag} LIVE 芯片底（UI_ACCENT）", 368 + 10, TABCAT + 18 + 8, C.C_YELLOW)
    region(img, f"{tag} LIVE 文案（UI_BG）", (380, TABCAT + 22, 444, TABCAT + 46), C.C_BG, 12, 20)
    s.probe(img, f"{tag} CLEAR 芯片底（UI_PANEL_HI）", 464 + 10, TABCAT + 18 + 8, C.C_PANEL_HI, 10)
    region(img, f"{tag} CLEAR 文案（UI_TEXT）", (472, TABCAT + 22, 552, TABCAT + 46), C.C_TEXT, 12, 20)
    s.probe(img, f"{tag} FIT 芯片底（UI_PANEL_HI）", 568 + 10, TABCAT + 18 + 8, C.C_PANEL_HI, 10)
    s.probe(img, f"{tag} -12 禁用态底（UI_BG）", 648 + 6, TABCAT + 18 + 6, C.C_BG, 8)
    s.probe(img, f"{tag} +12 禁用态底（UI_BG）", 720 + 6, TABCAT + 18 + 6, C.C_BG, 8)
    region(img, f"{tag} -12 文案（UI_TEXT_DIM）", (650, TABCAT + 22, 710, TABCAT + 46), C.C_TEXT_DIM, 12, 12)
    region(img, f"{tag} 状态行 {status_text}（UI_TEXT_DIM）", (900, TABCAT + 18, 1264, TABCAT + 50),
           C.C_TEXT_DIM, 12, 40)
    s.probe(img, f"{tag} 控制条分隔线（UI_PANEL_HI）", 1000, TABCAT + BAR_H - 1, C.C_PANEL_HI, 10)


def drum_probes(img, tag):
    """停止态鼓格：格线 / 空格 / 四档力度 / ratchet 线 / lane 名 / 步号。"""
    px(img, f"{tag} 空格（组 0 = UI_PANEL）", cell(1, 0), C.C_PANEL, 10)
    px(img, f"{tag} 空格（组 1 = UI_PANEL_HI）", cell(5, 0), C.C_PANEL_HI, 10)
    px(img, f"{tag} 格间缝（UI_BG）", (GX + CW - 1, RY + 17), C.C_BG, 8)
    px(img, f"{tag} 末行底缘之外（UI_BG）", (GX + 10, RY + 16 * RH + 2), C.C_BG, 8)
    px(img, f"{tag} KICK S1 NORM（轨色 80%）", cell(0, 0, 30, 15), blend(C.C_PANEL, ORANGE, LVL[0]), 20)
    px(img, f"{tag} SNARE S5 HARD（轨色 100%）", cell(4, 2, 30, 15), ORANGE)
    px(img, f"{tag} SNARE S9 HARD（轨色 100%）", cell(8, 2, 30, 15), ORANGE)
    px(img, f"{tag} HAT S3 GHOST（轨色 40%）", cell(2, 4, 8, 15), blend(C.C_PANEL, ORANGE, LVL[1]), 20)
    px(img, f"{tag} HAT S3 ratchet 线（UI_BG 竖线）", (GX + 2 * CW + 1 + 31, RY + 4 * RH + 1 + 15), C.C_BG, 24)
    px(img, f"{tag} HAT S7 GHOST", cell(6, 4, 8, 15), blend(C.C_PANEL_HI, ORANGE, LVL[1]), 20)
    px(img, f"{tag} HAT S11 SOFT（轨色 60%）", cell(10, 4, 8, 15), blend(C.C_PANEL, ORANGE, LVL[2]), 20)
    px(img, f"{tag} CLAP S15 HARD", cell(14, 3, 6, 15), ORANGE)
    region(img, f"{tag} lane 名 KICK（UI_TEXT_DIM）", (6, RY, 62, RY + RH), C.C_TEXT_DIM, 12, 20)
    region(img, f"{tag} lane 名 BELL（UI_TEXT_DIM）", (6, RY + 15 * RH, 62, RY + 16 * RH), C.C_TEXT_DIM, 12, 20)
    # 步号 1/5/9/13（列 0/4/8/12）用强调色，其余次级色；表头整行数墨量（单个「1」字形核心像素很少）
    region(img, f"{tag} 步号 1/5/9/13（UI_ACCENT）", (GX, HY, GX + 16 * CW, HY + HDR), C.C_YELLOW, 12, 16)
    region(img, f"{tag} 步号其余（UI_TEXT_DIM）", (GX + CW, HY, GX + 16 * CW, HY + HDR), C.C_TEXT_DIM, 12, 30)
    px(img, f"{tag} 表头组 0 底（UI_PANEL）", (GX + 4, HY + 3), C.C_PANEL, 10)
    px(img, f"{tag} 表头组 1 底（UI_PANEL_HI）", (GX + 4 * CW + 4, HY + 3), C.C_PANEL_HI, 10)
    px(img, f"{tag} 表头组 2 底（UI_PANEL）", (GX + 8 * CW + 4, HY + 3), C.C_PANEL, 10)
    px(img, f"{tag} 表头组 3 底（UI_PANEL_HI）", (GX + 12 * CW + 4, HY + 3), C.C_PANEL_HI, 10)


def playhead_probes(img, tag, ph):
    """走带中：播放头列 = 表头强调色填充 + 表头下整列强调 20%（压在空格与亮格上）；邻列不受影响。"""
    hx = GX + ph * CW
    px(img, f"{tag} 播放头表头（UI_ACCENT 填充）", (hx + 3, HY + 3), C.C_YELLOW, 12)
    region(img, f"{tag} 播放头表头步号（UI_BG）", (hx + 18, HY + 2, hx + CW - 18, HY + HDR - 2), C.C_BG, 12, 6)
    group = (ph // 4) % 2
    px(img, f"{tag} 播放头列空格 = 空格底 + 强调 20%", cell(ph, 13),
       blend(C.C_PANEL if group == 0 else C.C_PANEL_HI, C.C_YELLOW, 0.20), 24)
    nb = ph + 1 if ph < 15 else ph - 1
    ngroup = (nb // 4) % 2
    px(img, f"{tag} 邻列空格无着色", cell(nb, 13), C.C_PANEL if ngroup == 0 else C.C_PANEL_HI, 10)
    px(img, f"{tag} 邻列表头无强调填充", (GX + nb * CW + 3, HY + 3),
       C.C_PANEL if ngroup == 0 else C.C_PANEL_HI, 10)
    # 播放头压在亮格上：SNARE 列 4/8 若恰为播放头列则亮格被染强调；否则亮格保持纯轨色
    for col in (4, 8):
        want = ORANGE if col != ph else tuple(round(ORANGE[i] * 0.8 + C.C_YELLOW[i] * 0.2) for i in range(3))
        px(img, f"{tag} SNARE 列 {col}（{'播放头染强调 20%' if col == ph else '纯轨色'}）",
           cell(col, 2, 8, 15), want, 20)


def go_seq(track):
    C.select_track(s, track)
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "UI seq")
    time.sleep(0.3)


def stop():
    s.cmd("STATE SNAP")
    if s.snap_int(r"playing=(\d)") != 0:
        s.cmd("UI transport")
        s.cmd(f"TAP {C.TRANSPORT_STOP[0]} {C.TRANSPORT_STOP[1]}")
        s.expect(r"-> TRANSPORT CMD_STOP", "STOP")


try:
    s.cmd("UI")
    m = re.search(r"UI page=(\w+) \((\d+)\)", s.last)
    entry_page = (m.group(1), m.group(2))
    s.cmd("STATE SNAP")
    entry_sel = s.snap_int(r"selected_track=(\d+)")
    entry_focus = None
    try:
        entry_focus = (s.snap_int(r"focus_track=(\d+)"), s.snap_int(r"focus_step=(\d+)"))
    except Exception:  # noqa: BLE001
        pass
    C.ensure_stopped(s)
    s.cmd("SYNC MODE")
    mode0 = re.search(r"mode=(\w+)", s.last).group(1)
    s.cmd("STORE STATS")
    auto0 = s.snap_int(r"autosave=(\d)")
    h0, was_empty = C.proj_snapshot_open(s, "task2.seq", 3, "task-2")
    C.store_cmd(s, "STORE AUTO OFF", r"^STORE AUTO off\r?$", "STORE AUTO OFF（本脚本免自动存档）")
    C.ensure_window(s, 0, 16)

    # ---- ① 合成轨（轨 0）：音符数带 + 占位 ----
    go_seq(0)
    img = s.capture("seq-synth")
    tab_probes(img, "①")
    bar_probes(img, "①", C.C_BLUE, "LEN")
    px(img, "① lane 名列为空（UI_BG）", (32, RY + 17), C.C_BG, 8)
    px(img, "① lane 名列底缘之外（UI_BG）", (32, RY + 500), C.C_BG, 8)
    region(img, "① 占位 PIANO ROLL IN 5D-1B（UI_TEXT_DIM）", (GX + 24, RY + RH + 48, GX + 24 + 1216 - 48,
           RY + RH + 48 + 40), C.C_TEXT_DIM, 12, 60)
    region(img, "① 占位之下无文字（UI_BG）", (GX + 24, RY + RH + 140, GX + 24 + 1168, RY + 500), C.C_BG, 8, 200000)

    # ---- ② 鼓轨：构造 pattern（STEP 页 TAP = 同一 CMD_DRUM_STEP_WRITE；TRANSPORT 芯片 = lvl/rat） ----
    C.select_track(s, 3)
    s.cmd("UI step")
    s.expect(r"UI page=step \(2\)", "UI step")
    plan = [(0, 0, 0, 0), (4, 2, 3, 0), (8, 2, 3, 0), (2, 4, 1, 1), (6, 4, 1, 1), (10, 4, 2, 0), (14, 3, 3, 3)]
    for col, lane, lvl, rat in plan:
        # 点 dot = 选中该 lane + 焦点 (DRM, col) + 翻转该位（一次必到位的焦点/选 lane，位图随后校正）
        x, y = C.drum_lane_xy(col, lane)
        s.cmd(f"TAP {x} {y}")
        s.expect(rf"-> STEP drum step={col} lane={lane} bit=[01] CMD_DRUM_STEP_WRITE",
                 f"TAP 鼓格 S{col + 1} lane {lane}")
        if ((C.seq_dstep(s, col)["on"] >> lane) & 1) == 0:
            s.cmd(f"TAP {x} {y}")
            s.expect(rf"-> STEP drum step={col} lane={lane} bit=1 CMD_DRUM_STEP_WRITE", f"TAP 鼓格 S{col + 1} lane {lane}（开）")
    for col, lane, lvl, rat in plan:
        s.cmd("UI step")
        x, y = C.drum_lane_xy(col, lane)
        s.cmd(f"TAP {x} {y}")  # 位 1→0
        s.cmd(f"TAP {x} {y}")  # 位 0→1：焦点 (DRM, col)、选中 lane = lane，位图净不变
        s.expect(rf"-> STEP drum step={col} lane={lane} bit=1 CMD_DRUM_STEP_WRITE", f"TAP 鼓格 S{col + 1} lane {lane}（选 lane）")
        d = C.seq_dstep(s, col)
        n = {0: 0, 3: 1, 1: 2, 2: 3}[lvl]
        cur = {0: 0, 3: 1, 1: 2, 2: 3}[C.dstep_bits(d["lvl"], lane)]  # 响度序下标
        taps = (n - cur) % 4
        if taps:
            s.cmd("UI transport")
            s.expect(r"UI page=transport \(3\)", "UI transport")
            for _ in range(taps):
                s.cmd(f"TAP {C.TR_LVL[0]} {C.TR_LVL[1]}")
                s.expect(r"-> TRANSPORT CMD_DRUM_STEP_WRITE lvl value=\d", "TAP LVL")
        d = C.seq_dstep(s, col)
        cur_rat = C.dstep_bits(d["rat"], lane)
        taps = (rat - cur_rat) % 4
        if taps:
            s.cmd("UI transport")
            for _ in range(taps):
                s.cmd(f"TAP {C.TR_RAT[0]} {C.TR_RAT[1]}")
                s.expect(r"-> TRANSPORT CMD_DRUM_STEP_WRITE rat value=\d", "TAP RAT")
        s.cmd("UI seq")
        s.expect(r"UI page=seq \(20\)", "UI seq")
        d = C.seq_dstep(s, col)
        (s.ok if C.dstep_bits(d["lvl"], lane) == lvl and C.dstep_bits(d["rat"], lane) == rat
         and ((d["on"] >> lane) & 1) else s.fail)(
            f"② S{col + 1} lane {lane}: on/lvl={C.dstep_bits(d['lvl'], lane)}/rat={C.dstep_bits(d['rat'], lane)}"
            f"（期望 1/{lvl}/{rat}）")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "UI seq（鼓轨）")
    time.sleep(0.4)
    img = s.capture("seq-drum")
    tab_probes(img, "②")
    bar_probes(img, "②", C.C_ORANGE, "LEN")
    drum_probes(img, "②")

    # ---- ③ 播放头：走带中截屏，表头里找强调色列 ----
    s.cmd("UI transport")
    s.cmd(f"TAP {C.TRANSPORT_PLAY[0]} {C.TRANSPORT_PLAY[1]}")
    s.expect(r"-> TRANSPORT CMD_PLAY", "PLAY")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "UI seq（播放中）")
    time.sleep(0.4)
    img = s.capture("seq-drum-playing")
    ph, ink = playhead_col(img)
    (s.ok if 0 <= ph < 16 and ink >= 8 else s.fail)(f"③ 播放头列 = {ph}（表头强调色像素 {ink}）")
    if ph >= 0:
        # 静态探针里落在播放头列的那一格换成邻列同组格
        playhead_probes(img, "③", ph)
    stop()
    time.sleep(0.3)

    # ---- ④ LEN 64 + 横向滚动（UI DRAG 走 LVGL indev：按下网格 → 拖 → 容器滚） ----
    s.cmd("PARAM 29 64")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "UI seq（LEN 64）")
    time.sleep(0.4)
    img = s.capture("seq-drum-len64")
    bar_probes(img, "④", C.C_ORANGE, "LEN 64")
    im = img
    # 视口右缘：第 17 列（下标 16，组 1）的表头底与空格底
    # 视口 1216px = 19 列（下标 0..18）：组交替按列下标 /4 —— 16..18 仍是组 0（PANEL），右缘 x=1279 在第 19 列内
    p16, p18, pe = (im.getpixel(q) for q in ((GX + 16 * CW + 4, HY + 3), (GX + 18 * CW + 4, HY + 3),
                                             (GX + 19 * CW - 1, HY + 3)))
    (s.ok if all(abs(p16[i] - C.C_PANEL[i]) <= 10 and abs(p18[i] - C.C_PANEL[i]) <= 10
                  and abs(pe[i] - C.C_PANEL[i]) <= 10 for i in range(3)) else s.fail)(
        f"④ LEN 64：第 17 列表头 {p16}、第 19 列 {p18}、右缘 {pe}（期望都是组 0 = PANEL；视口 19 列）")
    region(img, "④ LEN 64 状态行（UI_TEXT_DIM）", (900, TABCAT + 18, 1264, TABCAT + 50), C.C_TEXT_DIM, 12, 40)
    s.cmd("UI DRAG 1100 420 260 420 12")
    s.expect(r"UI DRAG .* ok", "UI DRAG（横滚）")
    time.sleep(0.6)
    img = s.capture("seq-drum-scrolled")
    im = img
    # 滚动后内容左移：原第 1 列（KICK 亮格）移出视口，原第 4/5 列的 HAT/SNARE 亮格进入左侧
    kicks = sum(1 for x in range(GX, GX + 64) for y in range(RY, RY + RH, 2)
                if all(abs(im.getpixel((x, y))[i] - ORANGE[i]) <= 40 for i in range(3)))
    (s.ok if kicks < 40 else s.fail)(f"④ 滚动后视口左缘 64px 内 KICK 亮像素 {kicks}（期望 ≈0：内容已左移）")
    # 滚动量：CLAP lane 行（y = RY+3*34+15）里的 HARD 亮格在列 14（x = 64+14*64+1..63）；列 4/8 的 SNARE
    # 滚出视口左缘，不能拿来量。行内取轨色 ±12 的像素（ratchet 线是背景色，不影响首像素）
    lane_y = RY + 3 * RH + 15
    sn = [x for x in range(GX, 1280) if all(abs(im.getpixel((x, lane_y))[i] - ORANGE[i]) <= 12 for i in range(3))]
    first = sn[0] if sn else -1
    scroll = (GX + 14 * CW + 1 - first) if first >= 0 else -1
    if first >= 0:
        # 同一行的下一格（列 15，空格；列 12..15 是组 3 ⇒ PANEL_HI）左缘 = 首像素 + 64：格宽仍是 64
        (s.ok if first + CW < 1280 and all(abs(im.getpixel((first + CW + 2, lane_y))[i] - C.C_PANEL_HI[i]) <= 10
         for i in range(3)) else s.fail)(
            f"④ 滚动后 CLAP 右邻格（列 15）底 {im.getpixel((first + CW + 2, lane_y))}（期望组 3 = PANEL_HI）")
    # lane 名列不随网格滚动：KICK 名墨量不变
    region(img, "④ 滚动后 lane 名列仍在（KICK）", (6, RY, 62, RY + RH), C.C_TEXT_DIM, 12, 20)
    (s.ok if im.getpixel((GX - 1, RY + 17)) == C.C_BG else s.fail)(
        f"④ lane 名列右缘（x=63）仍是页面底色：{im.getpixel((GX - 1, RY + 17))}")
    (s.ok if scroll > 600 else s.fail)(
        f"④ 滚动量 {scroll}px > 600（CLAP 首个亮格 x={first}；拖动 840px 经 LVGL 滚动容器落地）")
    s.cmd("PARAM 29 16")
    s.cmd("UI play")
    s.expect(r"UI page=play \(0\)", "UI play（LEN 回 16）")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "UI seq（重建，滚动复位）")
    time.sleep(0.3)

    # ---- ⑤ COMPANION 只读：FM-1 步数据源（不发任何编辑） ----
    s.cmd("SYNC MODE companion")
    s.expect(r"SYNC MODE mode=companion", "SYNC MODE companion")
    time.sleep(1.2)
    s.cmd("UI play")
    s.cmd("UI seq")
    s.expect(r"UI page=seq \(20\)", "UI seq（COMPANION）")
    time.sleep(0.5)
    img = s.capture("seq-companion")
    s.cmd("UI MEM")
    for ln in s.last.splitlines():
        if "page id=20" in ln or "pool_free=" in ln or "GROUP SEQ" in ln:
            s.ser.note(f"⑤ UI MEM {ln.strip()}")
    s.cmd("SYNC MODE local")
    s.expect(r"SYNC MODE mode=local", "SYNC MODE local")
    s.cmd("UI seq")
    time.sleep(0.3)

    # ---- ⑥ TAP：只读页恒 miss、不改状态 ----
    st1 = C.nav_state_fields(s)
    eng1 = C.nav_eng_snapshot(s)
    for xy in ((96, 183), (412, 106), (500, 400), (640, 719)):
        s.cmd("TAP %d %d" % xy)
        s.expect(rf"TAP miss {xy[0]},{xy[1]} page=20", f"⑥ TAP {xy} → miss")
    C.nav_same(s, "⑥ STATE SNAP", st1, C.nav_state_fields(s))
    C.nav_same(s, "⑥ ENG SNAP", eng1, C.nav_eng_snapshot(s))

    # ---- 收口：工作工程还原（LIVEHASH） ----
    # 首轮（task-2-shots-1）入口槽 3 为空（transcript `PROJ 3 EMPTY`），那一轮在快照之后因脚本错误中止，
    # 本轮 open 看到的槽非空是它自己的快照 ⇒ 显式 erase
    C.proj_snapshot_close(s, "task2.seq", 3, "task-2", erase=True)
    C.store_cmd(s, "STORE AUTO ON" if auto0 else "STORE AUTO OFF", r"^STORE AUTO (?:on|off)\r?$", "autosave 回入口值")
    C.select_track(s, entry_sel)
    if entry_focus is not None:
        s.cmd("UI step")
        for _ in range(32):
            s.cmd("STATE SNAP")
            t, c = s.snap_int(r"focus_track=(\d+)"), s.snap_int(r"focus_step=(\d+)")
            if (t, c) == entry_focus:
                break
            key = 0x4A if c != entry_focus[1] else None
            if key is None:
                break
            s.cmd(f"KEY 0x{key:02X} down")
            s.cmd(f"KEY 0x{key:02X} up")
        s.cmd("STATE SNAP")
        (s.ok if (s.snap_int(r"focus_track=(\d+)"), s.snap_int(r"focus_step=(\d+)")) == entry_focus
         else s.fail)(f"焦点回入口 {entry_focus}")
    s.cmd(f"UI {entry_page[0]}")
    s.expect(rf"UI page={entry_page[0]} \({entry_page[1]}\)", "回入口页")
    s.ser.note(f"入口：页 {entry_page}、选轨 {entry_sel}、mode={mode0}、autosave={auto0}、LIVEHASH {h0:08X}；槽 3 入口{'空' if was_empty else '非空'}")
finally:
    s.ser.close()
print(f"task2 shots: failures={s.failures}")
sys.exit(1 if s.failures else 0)
