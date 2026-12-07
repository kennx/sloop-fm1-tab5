import re, sys, time
from datetime import datetime
from pathlib import Path
import serial

PORT="/dev/ttyACM0"; BAUD=115200
OUT=Path(sys.argv[1]); OUT.parent.mkdir(parents=True, exist_ok=True)
ser=serial.Serial(PORT,BAUD,timeout=0.05); log=bytearray(); fails=[]

def rd(timeout=2.0,prompts=1):
    buf=bytearray(); end=time.monotonic()+timeout
    while time.monotonic()<end:
        k=ser.in_waiting
        if not k: time.sleep(0.0005); continue
        buf.extend(ser.read(k))
        if buf.count(b"sloop>")>=prompts: break
    log.extend(buf); return buf.decode(errors="replace")

def cmd(l,t=4.0):
    ser.reset_input_buffer(); ser.write((l+"\n").encode()); ser.flush(); return rd(t)

def check(label,cond,detail=""):
    print(("  [PASS] " if cond else "  [FAIL] ")+label+("" if cond else "  (%s)"%detail))
    if not cond: fails.append(label)

def num(t,p):
    m=re.search(p,t,re.M); return int(m.group(1)) if m else None

print(cmd("ENG INFO").strip())
r=cmd("ENG AUDIO ON", 8.0); print(r.strip())
check("音频流已起（punch 在音频路径上可观测）","OK" in r or "streaming=1" in r, r)
r=cmd("SEQ APPLY FX 4 1"); print(r.strip())
check("FX 4 按下受理","applied=1" in r, r)
r=cmd("KEY 0x42 down"); print(r.strip())
note=num(cmd("STATE SNAP"), r"last_note=(\d+)")
print("  last_note =", note)
time.sleep(0.4)
r=cmd("ENG SNAP"); print([l for l in r.splitlines() if "trk k=0" in l])
v=num(r, r"ENG SNAP trk k=0 .*voices=(\d+)")
check("按住 z 时轨 0 有声部", v is not None and v>=1, v)
r=cmd("ENG LIVE"); print(r.strip())
m0=num(r, r"meter=(\d+)")
check("punch 生效中电平表非 0（声音在流）", m0 is not None and m0>0, r)
r=cmd("SEQ APPLY FX 4 0"); print(r.strip())
r=cmd("ENG LIVE"); print(r.strip())
check("松开 FX 后 punch=-1","punch=-1" in r, r)
r=cmd("KEY 0x42 up"); print(r.strip())
time.sleep(0.3)
r=cmd("ENG SNAP"); v1=num(r, r"ENG SNAP trk k=0 .*voices=(\d+)")
check("松开键后声部归 0", v1==0, v1)
r=cmd("ENG AUDIO OFF", 6.0); print(r.strip())
OUT.write_text("# 5D-2 Task 3 device: audible-path check (LOCAL)\n# %s\n"%datetime.now().isoformat(timespec="seconds")+log.decode(errors="replace"))
ser.close()
print("RESULT","PASS" if not fails else "FAIL %s"%fails)
print("LOG",OUT)
sys.exit(0 if not fails else 1)
