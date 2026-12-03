# 5C-3 Task 4 — `sync.sh` (dual mode + edits through the companion executor) and the LOCAL regression

Device: Tab5 `/dev/ttyACM0`, FM-1 SLOOP 2.8.5 / protocol 12 attached to USB-A, firmware = this task's tree (the
binary flashed for Task 3 = `ac06e6f`; only `scripts/` and docs changed since). No operator was present: the three
⑦ segments are **WAITING_OPERATOR** (loud `[操作员待办]` lines, `pending=3`, not counted in PASS/FAIL).

## Deliverable

- `scripts/inject/inject.py`: `run_sync` + helpers (`fm1_capture` / `fm1_diff` / `sync_restore_fm1` / read-back parsers
  for `FM1 GET|TRACKDUMP|TRACKMIX|EVENTS`, `SYNC SNAP|LIVE|MODE|STATS`), `SCENARIOS["sync"]`, `Session.pending` /
  `Session.deferred()` (operator-pending segments), final line reports the pending count.
- `scripts/inject/sync.sh` (13th scenario wrapper). Scenario count 12 → 13 in `AGENTS.md` (32,624 B), `scripts.md`,
  `verification-gates.md` (new row), `console-and-injection.md`, roadmap 5C row / §1 / changelog, DI-76 / DI-78.

## Hard rule: capture before the first write, restore and verify each

- `fm1-orig-20261203-175706.txt` (final run) — read-only capture **before the first write**: `FM1 STATUS` / `FM1 INFO` /
  `SYNC SNAP` / `SYNC LIVE` (sel=3, mutes 0, solos 0) / `FM1 TRACKDUMP 0..3` (engine 2 preset 2 on track 0, 71 params
  × 4) / `FM1 TRACKMIX 0..3` (64 / 107 / 104 / 99, all unmuted) / `FM1 GET 1 0..49` (BPM 82, G_DRLVL 99) / `FM1 GET 0 0..70`,
  one timestamped record per command. The two earlier runs that wrote re-captured first
  (`fm1-orig-20261203-174731.txt`, `fm1-orig-20261203-175103.txt`); all three captures are identical.
- **Every FM-1 write went through the companion executor** (`SYNC MODE`, Sound slot drag, `PARAM` / `PARAM GLOBAL` /
  `PARAM BATCH` / `PARAM RAW`, picker TAPs, Mixer fader / MUTE / SOLO / title TAP, Sound select-strip TAP). No `FM1 SET`,
  no `SYNC ENQUE`, no `LIVE op ≠ 0` anywhere in the transcripts.
- Restore (`⑨`, `sync_restore_fm1`): engine 2 / preset 2 via the picker, param diffs via `PARAM RAW`, G_DRLVL via
  `PARAM GLOBAL 25`, BPM / G_SWING via `PARAM GLOBAL`, mute / solo via Mixer, selection back to 3; `SYNC LOAD` then
  **4×TRACKDUMP 71 params, TRACKMIX×4, LIVE sel/mutes/solos, GET scope1×50, GET scope0×71 all equal** (`fm1_diff` →
  `mismatches=[]`, transcript `restore:` notes). Run 2 (aborted by a parser bug after ②③) and run 4 (3 FAILs, script
  bugs) restored the FM-1 the same way in `finally`.

## Final run: `task-4-sync-stdout-run5.txt` (transcript `task-4-sync-transcript-175706.log`, 8,692 raw lines)

**148 PASS / 0 FAIL / 3 operator-pending**, rc 0, elapsed 200 s (60 s of it the ⑦a poll), 4 screenshots.

- ⓪ entry LOCAL, snapshot valid=1 stale=0; local entry: page play, autosave=1, `LIVEHASH 2DC52C3F`; capture written;
  `STORE AUTO OFF`; local selection → 0 (console `PARAM` targets the **local** selected track).
- ① `SYNC MODE companion` ⇒ `ENG OUT muted=1`, local `ENG SNAP` 21 lines frozen, `playing=0`, LIVEHASH unchanged;
  `SYNC MODE local` ⇒ muted=0, `ENG SNAP` == entry, LIVEHASH == entry.
- ② downlink / read-backs (FM-1 truth):
  - track select: Mixer title TAP track 1 ⇒ `SYNC LIVE sel=1`;
  - BPM: `PARAM GLOBAL 0 89` (applied=132 = local untouched) ⇒ `FM1 GET 1 0 = 89`, `SYNC SNAP g0 = 89`;
  - param: Sound ATK slot drag (+90°) 50 → 92 ⇒ `FM1 GET 0 1 = 92`, `SYNC SNAP T0 p1 = 92`;
  - batch: `PARAM BATCH 2 91 3 106` ⇒ `FM1 GET 0 2/3 = (91, 106)`;
  - mute: Mixer MUTE track 1 ⇒ `FM1 TRACKMIX 1 = (107, 1)` (level kept), `SYNC SNAP T1 mute=1`;
  - solo: Mixer SOLO track 1 ⇒ `SYNC LIVE solos=0x2`;
  - drum level: Mixer drum-fader TAP value 114 ⇒ `FM1 GET 1 25 = 114` (orig 99), `UI MIXER LEVEL 3 = 114`,
    `SYNC SNAP T3 level = 114`;
  - queue: `enqueued 0→11 acked 0→11`, `timed_out=0 dropped=0`; Tab5 `ENG SNAP` unchanged; local ATK / BPM unchanged.
- ③ optimistic: `SYNC HOLD on` ⇒ drag 92 → 50: `SYNC SNAP T0 p1 = 50` while `queue=1` and `FM1 GET 0 1 = 92` (old);
  `HOLD off` ⇒ `FM1 GET 0 1 = 50`.
- ④ picker engine 5 ⇒ `FM1 EVENTS reload 4→5`, `SYNC SNAP PUSH reload 4→5 loads 11→13`, `TRACKDUMP 0 engine=5`;
  preset 3 ⇒ reload 5→6, loads 13→15, `TRACKDUMP 0 = 5/3`.
- ⑤ coalescing (`PARAM GLOBAL 1` = G_SWING ×5 under HOLD): enqueued +5, **coalesced 0→4**, `queue=1`, `SYNC SNAP g1 = 5`,
  after `HOLD off` `FM1 GET 1 1 = 5`, `73 − 4 == 69`.
- ⑧ screenshots + probes: `device-local` (button accent, button label ink 246 px, MODE row text, `FM-1 CONNECTED -
  SWITCH?` accent 481 px, SYNC/SNAP dim), `device-companion` (label ink 109 px ≠ 246, MODE row accent 375 px, no
  SWITCH? text (accent 0 px), SYNC/SNAP dim), `sound-companion` (hint row dim, no UI_ERROR, BPM focus ring, BPM slot =
  89 = `FM1 GET 1 0`). **Pixel probes only — no image viewer in this session; a human visual pass over the 4 PNGs is
  still pending** (same as Task 3).
- ⑥ rejection: STEP cell TAP echoes `CMD_TOGGLE_STEP` but `ENG SNAP` / `ENG STEP` / LIVEHASH unchanged, `enqueued
  74→74`, FM-1 4×TRACKDUMP unchanged; Sound hint row `NOT AVAILABLE IN COMPANION` (UI_ERROR 425 px).
- ⑦ **WAITING_OPERATOR**: ⑦a knob push (60 s poll, `FM1 EVENTS changed=0`), ⑦b unplug, ⑦c replug — three
  `[操作员待办]` lines, `pending=3`.
- ⑨ restore + verification as above; `SYNC MODE local`, `ENG OUT muted=0`, `ENG SNAP` == entry, LIVEHASH
  `2DC52C3F` == entry, selection / page / autosave restored; runner `LIVEHASH 入口 == 出口`.

Earlier runs (script bugs, kept as evidence): run 1 (`-run1-stdout-fail`) and run 3 crashed in a parser before the
first write; run 2 crashed after ③ (`fm1_events` group index) — FM-1 restored in `finally`; run 4 (`-run4-stdout-fail`,
transcript `task-4-sync-transcript-175103-run4-fail.log`) had 3 FAILs, all script-side: `_sync_snap_parse` read `g`
instead of `loads` (off-by-one), ⑤ used a **track** param (fm1_ctrl coalesces only `SYNC_REQ_SET`, i.e. global writes —
TRACK_PARAM is order-preserving by design; `coalesced 0→0` with `queue=5` is the correct kernel behaviour), and the ⑧
focus-ring probe used the ATK slot's rect instead of the BPM slot's.

## LOCAL regression (default mode; reset-anchored sweep, `sound` first)

`task-4-sweep-{entry,summary,rc}.txt`, per scenario `task-4-<name>-{stdout,transcript}.log`, driver
`task-4-sweep-driver.py`. Entry after hard reset + 30 s: `LIVEHASH 2DC52C3F`, `FM1 STATUS link=ready`.

sound 430 / mixer **306/2 → 308/0** (DI-72, see below) / device 149 / nav 561 / params 402 / store 937 / song 359 /
sys 361 / sequence 573 / synth 820 / step_edit 336 / transport 323 — **11/12 rc 0 on the first pass, 5,557 PASS /
2 FAIL**, runner LIVEHASH `2DC52C3F` entry == exit on all 12 (store had no DI-68 drift this time), crash signature 0.
The only red: `mixer` ⑧ `10 次 STEP↔MIXER 往返后 pool_free 41912 → 41764（Δ=-148B）` (single-trip max 84 B) — the
known pool-history sensitivity **DI-72** (5B-3 sweep: −156 B first pass, −72 B rerun). Same-order rerun
(`task-4-rerun-*`: hard reset + 30 s → sound → mixer): sound 430, **mixer 308/0, `41888 → 41908（Δ=+20B）`**, single-trip
max 52 B. Threshold 128 B not widened; both readings kept. sound ⑪ −112 B first pass (DI-71 range), device ② +4 B.

## Offline gates

`task-4-py_compile.txt` (rc 0, `-W error`), `task-4-screenshot_matrix-selftest.log` (MATRIX 28 entries, OK),
`task-4-soak-selftest-selftest.log` (PASS), `task-4-inject-snapshot-selftest.log` (OK), `task-4-fm1-smoke-selftest.log`
(SELFTEST OK) — all rc 0.

## Matrix / heap

See `task-4-matrix-stdout.log`, `task-4-matrix-full/`, `task-4-selftest-heap{,2}.txt` and the final FM-1 re-verification
`task-4-restore-verify-*.log` (section completed in the verification-log row).

## 全矩阵与 heap（本轮补跑，2026-12-03 19:42–19:55）

- 全矩阵 `screenshot_matrix.py /dev/ttyACM0`：**rc 0，27 条目全部解码、锚点命中、每条目后 LIVEHASH 不变、起点还原；1 条 SKIP（`device-no-link`，FM-1 已接）**。证据 `task-4-matrix-stdout.log`、`task-4-matrix-rc.txt`、`firmware/build/verify/matrix-20261203-194229/`（联系表 10 张，抓取暂存）。
- `selftest-heap.py`：**rc 0**（`task-4-selftest-heap2.txt`，同一轮：`matrix rc=0` / `heap rc=0`）。
