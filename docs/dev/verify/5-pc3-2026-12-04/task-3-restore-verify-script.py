import sys, time, re
sys.path.insert(0, 'scripts/inject')
import inject
from pathlib import Path
orig = Path(sys.argv[1]).read_text()
s = inject.Session('/dev/ttyACM0', Path('firmware/build/verify/inject-task3-verify-%s.log' % time.strftime('%Y%m%d-%H%M%S')), Path('firmware/build/verify'), time.strftime('%Y%m%d-%H%M%S'), 'task3-verify', retries=0)
def section(cmd):
    m = re.search(r"\] CMD " + re.escape(cmd) + r"\n(.*?)\n(?=\[|sloop>|\Z)", orig, re.S)
    return m.group(1) if m else None
bad = []
try:
    for k in range(4):
        o = section(f"FM1 TRACKDUMP {k}")
        ov = {int(i): int(v) for i, v in re.findall(r"^P(\d+)=(-?\d+)", o, re.M)}
        oe = re.search(r"engine=(\d+) preset=(\d+)", o)
        s.cmd(f"FM1 TRACKDUMP {k}")
        nv = {int(i): int(v) for i, v in re.findall(r"^P(\d+)=(-?\d+)", s.last, re.M)}
        ne = re.search(r"engine=(\d+) preset=(\d+)", s.last)
        if (oe.group(1), oe.group(2)) != (ne.group(1), ne.group(2)): bad.append(f"T{k} eng/preset {ne.groups()}≠{oe.groups()}")
        d = {i: (ov[i], nv.get(i)) for i in ov if nv.get(i) != ov[i]}
        if d: bad.append(f"T{k} {d}")
    for k in range(4):
        o = re.search(r"level=(-?\d+) mute=(\d)", section(f"FM1 TRACKMIX {k}"))
        s.cmd(f"FM1 TRACKMIX {k}")
        n = re.search(r"level=(-?\d+) mute=(\d)", s.last)
        if o.groups() != n.groups(): bad.append(f"mix{k} {n.groups()}≠{o.groups()}")
    for sc in (0, 1):
        for i in range(71 if sc == 0 else 50):
            o = re.search(r"value=(-?\d+)", section(f"FM1 GET {sc} {i}"))
            s.cmd(f"FM1 GET {sc} {i}")
            n = re.search(r"value=(-?\d+)", s.last)
            if o.group(1) != n.group(1): bad.append(f"GET{sc}/{i} {n.group(1)}≠{o.group(1)}")
    ol = re.search(r"mutes=0x(\w+) solos=0x(\w+) recs=\w+ sel=(\d)", section("SYNC LIVE"))
    s.cmd("SYNC LIVE"); nl = re.search(r"mutes=0x(\w+) solos=0x(\w+) recs=\w+ sel=(\d)", s.last)
    if ol.groups() != nl.groups(): bad.append(f"LIVE {nl.groups()}≠{ol.groups()}")
    print("VERIFY vs", sys.argv[1], "mismatches:", bad)
finally:
    s.ser.close()
