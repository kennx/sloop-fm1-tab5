#!/usr/bin/env python3
"""Task 2 measurement: SEQ page delta / build_ms per ordered pair (source group fully built → target first build)."""
import re
import sys
import time

sys.path.insert(0, ".superpowers/sdd/2026-12-04-5d1a-grid")
import importlib

import task2_dev as d  # noqa: E402

GROUPS = {
    "PLAY": ("play",), "MIXER": ("mixer",), "EDIT": ("sound",), "MIX": ("tools",),
    "SYNTH": ("sample", "dsyn", "fm6p"),
    "SEQ": ("seq", "step", "transport"),
    "SONG": ("song",), "FILE": ("projects", "presets"), "SYS": ("system", "device"),
}
BUILD = re.compile(r"页面构建 page=(\w+)\((\d+)\) 池增量=(\d+)B 预算=(\d+)B 池剩余=(\d+)B 耗时=(\d+)ms")


def build_of(text, name):
    m = BUILD.search(text)
    if m is None or m.group(1).lower() != name:
        return None
    return tuple(int(m.group(i)) for i in (3, 4, 5, 6))


def transition(src, dst):
    for p in GROUPS[src]:
        d.cmd(f"UI {p}", settle=0.2)
    t = d.cmd(f"UI {dst}", settle=0.5)
    r = build_of(t, dst)
    if r is None:
        print(f"  !! {src}→{dst}: no build log")
        return None
    print(f"  {src}→{dst}: delta={r[0]} est={r[1]} free_after={r[2]} build_ms={r[3]}")
    return r


if __name__ == "__main__":
    mode = sys.argv[1] if len(sys.argv) > 1 else "all"
    d.cmd("SYNC MODE")
    d.cmd("UI play")
    seq_deltas = []
    print("== target seq (source group fully built)")
    for src in GROUPS:
        if src == "SEQ":
            continue
        r = transition(src, "seq")
        if r:
            seq_deltas.append(r[0])
    print("== source SEQ (3 pages built) → targets")
    for dst in ("sample", "dsyn", "fm6p", "step", "transport", "song", "projects", "presets",
                "system", "device", "mixer", "sound", "tools", "play"):
        transition("SEQ", dst)
    print("== repeat: PLAY→seq ×5 (delta stability)")
    for _ in range(5):
        d.cmd("UI play", settle=0.2)
        t = d.cmd("UI seq", settle=0.5)
        r = build_of(t, "seq")
        print(f"  PLAY→seq delta={r[0] if r else None} build_ms={r[3] if r else None}")
    d.cmd("UI play")
    print(f"seq deltas: {seq_deltas} max={max(seq_deltas) if seq_deltas else None}")
