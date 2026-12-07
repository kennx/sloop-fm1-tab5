import importlib.util, re, time
from pathlib import Path
r=Path('/home/kenn/projects/sloop-fm1-tab5'); w=r/'.superpowers/sdd/2026-12-07-5d3-song-page'
p=importlib.util.spec_from_file_location('inject',r/'scripts/inject/inject.py'); m=importlib.util.module_from_spec(p); p.loader.exec_module(m)
s=m.Session('/dev/ttyACM0',w/'task2-gestures-transcript.log',w,'gestures','gestures')
def c(x):
 print(s.cmd(x,timeout=8).strip(),flush=True)
def restore():
 c('STORE SONG SET 2 0 0:2 1:3'); c('TAP 830 642')
try:
 s.wait_ready(); c('SYNC MODE local'); c('STORE AUTO OFF'); c('UI live'); c('TAP 156 106'); c('UI song')
 restore()
 c('UI DOWN 132 449'); time.sleep(.48); c('UI MOVE 132 449'); time.sleep(.10); c('UI MOVE 132 449'); c('UI UP')
 c('TAP 1050 642'); c('STORE SONG')
 m0=re.search(r'SONG 0 scene=0 bars=(\d+)',s.last)
 if not m0 or int(m0.group(1)) != 6: raise RuntimeError('repeat expected bars=6 from DOWN + repeated MOVE/UP events')
 restore()
 c('STORE SONG SET 16 0 '+' '.join(f'{i%4}:{i+1}' for i in range(16))); c('TAP 830 642')
 c('UI DRAG 800 300 40 300 16'); c('UI DRAG 800 300 40 300 16'); c('TAP 1070 274')
 if 'SONG SELECT entry=16' not in s.last: raise RuntimeError('drag did not reach entry 16')
 restore(); c('STORE AUTO ON'); print('GESTURES PASS')
finally:
 try: restore(); c('STORE AUTO ON')
 except Exception: pass
 s.ser.close()
