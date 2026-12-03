#!/usr/bin/env python3
"""Task 7 修正波：Device 未接行的墨量测量（临时探针，不入库源码树）。

读 FM1 STATUS / UI DEVICE，切到 DEVICE 页截一帧，逐行打印 C_TEXT±16 / C_TEXT_DIM±16 / 非底色像素数
与行内色直方图。入口调色板归一为 MONO 并在 finally 还原（与 runner 同纪律）。"""
import sys
import time
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[3] / "scripts"
sys.path.insert(0, str(SCRIPTS))
sys.path.insert(0, str(SCRIPTS / "inject"))

import inject  # noqa: E402

port = sys.argv[1]
out_dir = Path(__file__).resolve().parent
stamp = f"{time.strftime('%Y%m%d-%H%M%S')}"
s = inject.Session(port, out_dir / f"task-7-fix-ink-probe-{stamp}.log", out_dir, stamp, "probe")
try:
    s.wait_ready()
    entry = inject.live_hash(s)
    inject.palette_normalise(s)
    s.cmd("FM1 STATUS")
    print(s.last.strip())
    s.cmd("UI DEVICE")
    print(s.last.strip())
    s.cmd("UI device")
    print(s.last.strip().splitlines()[-1])
    time.sleep(0.3)
    img = s.capture("probe")
    upgrade = False
    rows = ["link", "product", "iface", "version", "proto", "stats", "tab5"]
    for row in rows:
        box = inject.device_row_box(row, upgrade)
        c_text = inject.count_region(img, box, inject.C_TEXT, 16)
        c_dim = inject.count_region(img, box, inject.C_TEXT_DIM, 16)
        ink = (box[2] - box[0]) * (box[3] - box[1]) - inject.count_region(img, box, inject.C_BG, 2)
        hist = sorted(img.crop(box).getcolors(1 << 20), reverse=True)[:8]
        print(f"ROW {row:8s} box={box} text±16={c_text:4d} dim±16={c_dim:4d} ink={ink:4d} "
              f"hist={hist}")
    last = inject.device_row_box("tab5", upgrade)
    empty = (0, last[3], 1280, last[3] + inject.DEV_ROW_H)
    print(f"ROW after-tab5 box={empty} ink={1280 * inject.DEV_ROW_H - inject.count_region(img, empty, inject.C_BG, 2)}")
    # `-` 的实际像素位置（product 行）
    box = inject.device_row_box("product", upgrade)
    crop = img.crop(box)
    px = crop.load()
    xs, ys = [], []
    for y in range(crop.size[1]):
        for x in range(crop.size[0]):
            p = px[x, y]
            if max(abs(p[0] - inject.C_TEXT[0]), abs(p[1] - inject.C_TEXT[1]), abs(p[2] - inject.C_TEXT[2])) <= 16:
                xs.append(x)
                ys.append(y)
    if xs:
        print(f"DASH bbox rel x={min(xs)}..{max(xs)} y={min(ys)}..{max(ys)}  abs x={box[0]+min(xs)}..{box[0]+max(xs)} y={box[1]+min(ys)}..{box[1]+max(ys)}")
        for y in range(min(ys), max(ys) + 1):
            line = "".join("#" if max(abs(px[x, y][0] - 240), abs(px[x, y][1] - 244), abs(px[x, y][2] - 248)) <= 16 else "." for x in range(min(xs) - 2, max(xs) + 3))
            print(f"   y={box[1]+y:3d} {line}")
finally:
    inject.palette_restore(s, s.snapshots.get("palette_entry"))
    try:
        exit_h = inject.live_hash(s)
        print(f"LIVEHASH entry {entry:08X} exit {exit_h:08X}")
    finally:
        s.ser.close()
