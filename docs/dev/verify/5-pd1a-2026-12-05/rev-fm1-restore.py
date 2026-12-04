"""一次性：把 FM-1 按 sync ⑨ 中断时的写前捕获（fm1-orig-<ts>.txt）还原并逐项核对。

复用 inject.py 的解析器从捕获文件重建 orig，再调场景自己的 sync_restore_fm1（经 companion 执行端写参数，
不写步数据）；前后各做一次 fm1_diff。用法：python3 rev-fm1-restore.py <capture.txt>"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts" / "inject"))
import inject  # noqa: E402

cap = Path(sys.argv[1])
text = cap.read_text(encoding="utf-8")
recs = {}
for m in re.finditer(r"^\[[^\]]+\] CMD (.+?)\n(.*?)(?=^\[[^\]]+\] CMD |\Z)", text, re.M | re.S):
    recs[m.group(1).strip()] = m.group(2)

td = [inject._fm1_trackdump_parse(recs[f"FM1 TRACKDUMP {k}"], k) for k in range(4)]
mix = [inject._fm1_trackmix_parse(recs[f"FM1 TRACKMIX {k}"], k) for k in range(4)]
g = [inject._fm1_get_parse(recs[f"FM1 GET 1 {i}"], 1, i) for i in range(50)]
scope0 = [inject._fm1_get_parse(recs[f"FM1 GET 0 {i}"], 0, i) for i in range(71)]
live = inject._sync_live_parse(recs["SYNC LIVE"])
orig = {"td": td, "mix": mix, "g": g, "scope0": scope0, "live": live, "sel": live["sel"], "path": cap}
print(f"捕获：sel={orig['sel']} T0 engine={td[0]['engine']} preset={td[0]['preset']} BPM={g[0]} "
      f"DRLVL={g[25]} mix={mix} mutes=0x{live['mutes']:X} solos=0x{live['solos']:X}")

stamp = f"{inject.datetime.now():%Y%m%d-%H%M%S}"
out_dir = cap.parent
s = inject.Session("/dev/ttyACM0", out_dir / f"rev-fm1-restore-{stamp}.log", out_dir, stamp, "rev-fm1-restore")
s.wait_ready()
before = inject.fm1_diff(s, orig)
print(f"还原前不符 {len(before)} 项：{before[:12]}")
ok = inject.sync_restore_fm1(s, orig, "rev 基线还原")
after = inject.fm1_diff(s, orig)
(s.ok if not after else s.fail)(f"rev 基线还原后 fm1_diff：{len(after)} 项不符" + ("" if not after else f" {after[:12]}"))
s.cmd("SYNC MODE local")
s.expect(r"^SYNC MODE mode=local", "rev 基线还原：回 LOCAL")
s.ser.close()
print(f"RESULT {'OK' if (ok and not after) else 'FAIL'} failures={s.failures}")
sys.exit(0 if (ok and not after) else 1)
