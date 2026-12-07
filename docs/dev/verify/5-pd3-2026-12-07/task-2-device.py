#!/usr/bin/env python3
import importlib.util
import re
import time
from pathlib import Path

root = Path('/home/kenn/projects/sloop-fm1-tab5')
spec = importlib.util.spec_from_file_location('inject', root / 'scripts/inject/inject.py')
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
out = root / '.superpowers/sdd/2026-12-07-5d3-song-page'
s = mod.Session('/dev/ttyACM0', out / 'task2-device-transcript.log', out, 'task2', 'song-editor', timeout=5)

def cmd(line, pattern=None):
    print('CMD', line, flush=True)
    s.cmd(line, timeout=8)
    print(s.last.strip(), flush=True)
    if pattern:
        s.expect(pattern, line)
    return s.last

def tap(x, y, name, extra=''):
    return cmd(f'TAP {x} {y}', rf'TAP {x},{y} page=11 -> SONG {re.escape(name)}.*{extra}')

def song():
    text = cmd('STORE SONG')
    m = re.search(r'STORE SONG count=(\d+) loop=(\d+) dirty=(\d)', text)
    entries = [(int(a), int(b)) for _, a, b in re.findall(r'^SONG (\d+) scene=(\d+) bars=(\d+)', text, re.M)]
    return int(m.group(1)), int(m.group(2)), entries

def section():
    text = cmd('SEQ SECTION')
    m = re.search(r'ready=0x([0-9A-F]+) live=(\S+)', text)
    return int(m.group(1), 16), m.group(2)

def key(code):
    cmd(f'KEY {code} down')
    cmd(f'KEY {code} up')

def set_song(count, loop, entries):
    spec_text = ' '.join(f'{a}:{b}' for a, b in entries)
    cmd(f'STORE SONG SET {count} {loop} {spec_text}', rf'STORE SONG SET count={count} loop={loop}')

def stop():
    cmd('UI live')
    cmd('TAP 156 106', r'-> LIVE stop')
    time.sleep(.2)
    cmd('UI song')

original = None
try:
    s.wait_ready()
    cmd('SYNC MODE local', r'SYNC MODE mode=local')
    cmd('STORE AUTO OFF')
    stop()
    cmd('SEQ SONG MODE loop')
    original = song()
    ready0, _ = section()
    if ready0 != 0:
        raise mod.InjectError(f'需要初始空 section 以无人值守还原，ready={ready0:#x}')
    cmd('UI song', r'UI page=song \(11\)')

    for i, letter in enumerate('ABCD'):
        tap(166 + i * 312, 167, rf'card={letter} select')
    tap(166, 167, r'card=A select')
    tap(86, 226, 'STORE', r'.*STORE A: OK')
    assert section()[0] & 1
    tap(234, 226, 'LOAD', r'.*LOAD A: OK')
    assert section()[1] == 'A'
    key('0x4C')
    key('0x4A')
    key('0x4B')
    key('0x3B')
    key('0x3D')
    time.sleep(.2)
    assert section()[1] == 'A'

    tap(710, 226, 'SONG', r'.*MODE: SONG')
    cmd('SEQ SONG', r'mode=song')
    tap(710, 226, 'SONG', r'.*MODE: LOOP')
    cmd('SEQ SONG', r'mode=loop')
    tap(1154, 226, 'REC', r'.*REC: (ARMED|RECORDING)')
    assert mod.song_wait_srec(s, 'armed') or mod.song_wait_srec(s, 'recording')
    tap(1154, 226, 'REC', r'.*REC: OFF')
    assert mod.song_wait_srec(s, 'off')

    cmd('UI live')
    cmd('TAP 60 106', r'-> LIVE play')
    time.sleep(.3)
    cmd('UI song')
    tap(132, 449, 'BARS+ entry=1', r'.*STOP FIRST')
    tap(1050, 642, 'SEND', r'.*STOP FIRST')
    tap(858, 226, 'CHAIN', r'.*CHAIN: A')
    tap(478, 167, r'card=B select')
    tap(858, 226, 'CHAIN', r'ERR')
    tap(1006, 226, 'CANCEL', r'.*CHAIN: CANCEL')
    tap(166, 167, r'card=A select')
    tap(858, 226, 'CHAIN', r'.*CHAIN: A')
    tap(858, 226, 'CHAIN', r'.*CHAIN: A')
    cmd('SEQ CHAIN', r'count=1')
    tap(858, 226, 'CHAIN', r'.*CHAIN: A')
    tap(1006, 226, 'CANCEL', r'.*CHAIN: CANCEL')
    tap(558, 226, 'JUMP', r'.*JUMP A: OK')
    stop()

    set_song(*original)
    tap(830, 642, 'READ', r'.*READ LOCAL')
    assert song() == original
    tap(184, 274, 'SELECT entry=2')
    tap(132, 449, 'BARS+ entry=1', r'.*ENTRY 1 EDIT')
    tap(40, 449, 'BARS- entry=1', r'.*ENTRY 1 EDIT')
    tap(132, 521, 'TIMES+ entry=1', r'.*ENTRY 1 EDIT')
    tap(40, 521, 'TIMES- entry=1', r'.*ENTRY 1 EDIT')
    for x, letter in ((121, 'B'), (53, 'C'), (121, 'D'), (53, 'A')):
        y = 335 if letter in 'AB' else 385
        tap(x, y, 'SECTION entry=1', r'.*ENTRY 1 EDIT')
    tap(101, 274, 'RIGHT entry=1', r'.*ENTRY 2 EDIT')
    tap(217, 274, 'LEFT entry=2', r'.*ENTRY 1 EDIT')
    tap(630, 642, 'ADD', r'.*ADD: 3 STEPS')
    tap(429, 274, 'DELETE entry=3', r'.*ENTRY 2 EDIT')
    tap(430, 642, 'LOOP', r'.*LOOP ON')
    tap(430, 642, 'LOOP', r'.*LOOP OFF')
    tap(830, 642, 'READ', r'.*READ LOCAL')
    assert song() == original

    tap(132, 521, 'TIMES+ entry=1', r'.*ENTRY 1 EDIT')
    tap(1050, 642, 'SEND', r'.*SONG SENT')
    count, loop, entries = song()
    if not (count == original[0] + 1 and entries[:2] == [original[2][0], original[2][0]]):
        s.fail(f'SEND 展开不正确: {count} {entries}')
    else:
        s.ok('SEND 将 TIMES 展开为独立条目')
    img = s.capture('task2-song-sent')
    print('CAPTURE', img)

    tap(630, 642, 'ADD', r'.*ADD: 4 STEPS')
    cmd('UI live')
    cmd('TAP 60 106', r'-> LIVE play')
    time.sleep(.25)
    cmd('UI song')
    tap(1050, 642, 'SEND', r'.*STOP FIRST')
    stop()
    tap(830, 642, 'READ', r'.*READ LOCAL')

    entries16 = [(i % 4, i + 1) for i in range(16)]
    set_song(16, 0, entries16)
    tap(830, 642, 'READ', r'.*READ LOCAL')
    for _ in range(15):
        key('0x4C')
    img = s.capture('task2-song-scrolled')
    print('CAPTURE', img)
    for _ in range(15):
        key('0x4A')

    tap(382, 226, 'ERASE', r'.*ERASE A: OK')
    assert section()[0] == 0
    set_song(*original)
    tap(830, 642, 'READ', r'.*READ LOCAL')
    if song() != original:
        s.fail(f'入口编排未还原: {song()} != {original}')
    else:
        s.ok('入口编排还原')
    cmd('SEQ SONG MODE loop')
    cmd('STORE AUTO ON')
    cmd('STATE SNAP', r'page=11 .*playing=0')
    cmd('UI MEM', r'page id=11 title=SONG state=built')
finally:
    if original is not None:
        try:
            stop()
            set_song(*original)
            cmd('SEQ SONG MODE loop')
            cmd('STORE AUTO ON')
        except Exception as exc:
            print('RESTORE ERROR', exc)
    print(f'RESULT failures={s.failures}')
    s.ser.close()
    if s.failures:
        raise SystemExit(1)
