import importlib.util
from pathlib import Path
r=Path('/home/kenn/projects/sloop-fm1-tab5'); p=importlib.util.spec_from_file_location('inject',r/'scripts/inject/inject.py'); m=importlib.util.module_from_spec(p); p.loader.exec_module(m)
s=m.Session('/dev/ttyACM0',r/'.superpowers/sdd/2026-12-07-5d3-song-page/task2-review-repro.log',r/'.superpowers/sdd/2026-12-07-5d3-song-page','review','review')
try:
 s.wait_ready(); print(s.cmd('SYNC MODE local')); print(s.cmd('UI song')); print(s.cmd('TAP 160 300'))
finally: s.ser.close()
