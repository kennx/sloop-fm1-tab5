# 5C-3 Task 3 — pages drive the FM-1 in companion mode; mode entry points

Device: Tab5 `/dev/ttyACM0`, FM-1 SLOOP 2.8.5 / protocol 12, firmware = this task's tree (build pass 2 = flashed
binary; only docs changed after the flash). Final transcript: `task-3-device-transcript-165430.log` (stdout:
`task-3-device-stdout-run3.txt`, **91 PASS / 0 FAIL**). Script: `task-3-device-script.py` (one-off, not in
`scripts/`; the two earlier runs are kept as `*-164529*` / `*-165102*`).

## Write-before capture and restoration

- `fm1-orig-20261203-164529.txt` — read-only capture **before the first write of this task** (FM-1 selected track 3,
  track 0 engine 2 / preset 2, BPM 82, G_DRLVL 99, all mutes/solos off): `FM1 GET 0 0..70` (selected track), `FM1 GET 1
  0..49`, `FM1 TRACKDUMP 0..3` (71 params × 4), `FM1 TRACKMIX 0..3`, `SYNC SNAP/LIVE`. The two later runs re-captured
  before writing (`fm1-orig-20261203-165102.txt`, `fm1-orig-20261203-165430.txt`); all three captures are identical.
- **Every write went through the companion executor** (UI gestures / `PARAM RAW` / `PARAM GLOBAL` / picker TAPs /
  `SYNC MODE`); no `FM1 SET` was used.
- Run 1 exposed a script bug (the drum-fader TAP leaves track 3 selected, so the "engine picker" was the kit picker and
  changed the FM-1 drum kit 12 → 5). Restored through the kit picker (`task-3-fixkit-164928.log`), then the whole FM-1 was
  re-verified against the first capture: `task-3-restore-verify-164956.log` (0 mismatches). Runs 2/3 restore inside the
  script (`restore:` lines in the transcript): engine 2 / preset 2 via the picker, the one differing param (P0 64) via
  `PARAM RAW`, G_DRLVL 99 via `PARAM GLOBAL 25`, selection back to 3; `SYNC LOAD` then **4×TRACKDUMP 71 params, TRACKMIX×4,
  LIVE sel/mutes/solos, GET scope1×50 all equal** (`mismatches=[]`).
- After a clean reset (`task-3-clean-boot.txt`) the FM-1 was re-verified against the last capture:
  `task-3-restore-verify-165800.log` (0 mismatches; `task-3-restore-verify-165747.log` is the same check after run 3).

## Device readings (companion mode)

- `SYNC MODE companion` ⇒ `mode=companion valid=1 stale=0`; `ENG OUT muted=1` (0 before and after); local `ENG SNAP`
  unchanged throughout; `STORE LIVEHASH` `2DC52C3F` at entry, in companion, after every mode switch and at the end.
- **Sound page shows FM-1 values**: BPM slot 82 (FM-1) while the local project is 132; after the track-cell TAP
  (`TRACKS select track=0` ⇒ device `sel=0`), 86 present slots, **7 TRACK slots page value == `FM1 GET 0`**, and all 8
  engine-slot labels follow the FM-1 engine 2 (local engine is 0) — checked against `ENG DESC engine 2`.
- **Drag** (`UI SOUND KNOB 9 press/drag`): ATK `FM1 GET 0 1` 50 → 8, page value 8.
- **Mixer**: fader TAP track 0 ⇒ `-> MIXER level track=0 value=114`, `FM1 TRACKMIX 0 level=114`, `UI MIXER LEVEL 0` 114;
  MUTE ⇒ `TRACKMIX 0 mute=1` (level kept), MUTE again ⇒ 0; SOLO ⇒ `SYNC LIVE solos=0x1`, again ⇒ 0x0; drum fader ⇒
  `FM1 GET 1 25` = 64 = fader value (G_DRLVL, orig 99). Queue after the gestures: `enqueued=50 acked=50 timed_out=0
  dropped=0`.
- **Picker**: engine 5 (VOICE) ⇒ `SOUND pick engine=5 CMD_SET_ENGINE`, **RELOAD push observed** (`PUSH reload` 4→5,
  `loads` 11→13), `TRACKDUMP 0 engine=5`; the page followed the push (8 engine-slot labels changed, e.g. WAVE/WAVE2/DCW →
  VOWL/VOWL2/TALK). Preset 3 ⇒ RELOAD push 5→6, `TRACKDUMP 0 preset=3`.
- **Rejection hint**: in companion, space (physical PLAY) on the Sound page ⇒ hint line shows `NOT AVAILABLE IN
  COMPANION` (UI_ERROR ink 425 px in the hint row), local engine still stopped.
- **Mode entry points** (all `SYNC MODE` verified + `ENG OUT`): Device button `TAP 1108 611` ⇒ `-> MODE local`;
  TAP next to it still `miss`; `Sym+enter` batch (`layer_held=0x01` while enter is pressed) ⇒ companion, again ⇒ local,
  on the Sound page ⇒ companion; bare ENTER on DEVICE ⇒ local, again ⇒ companion; button again ⇒ local;
  `SYNC MODE` (no arg) echoes local. Default at boot is LOCAL.
- Screenshots (MONO): `task-3-device-local.png` (button + `FM-1 CONNECTED - SWITCH?` + MODE/SYNC/SNAP rows),
  `task-3-device-companion.png` (MODE row accent, no SWITCH? text), `task-3-sound-companion.png`,
  `task-3-mixer-companion.png`, `task-3-sound-engine-picked.png`, `task-3-sound-rejected.png`. Pixel probes passed; a
  human visual pass over the PNGs was not possible from this session (no image viewer tool) — only probes + page-state
  readouts.
- **Pending (operator)**: CHANGED push from turning a knob on the FM-1 (pages following it); `FM-1 NOT CONNECTED`
  hint in companion after unplugging (only the LOCAL/no-link hint row is covered by `device.sh`'s no-link path).

## LOCAL regression (default mode at boot)

`sound.sh` 430 PASS / `mixer.sh` 308 / `device.sh` 149 / `nav.sh` 561, all 0 FAIL, rc 0, LIVEHASH entry == exit
(`task-3-local-*.txt`). Device page: `est=3072 delta=416` (first build) / 396 (rebuild) vs 364–376 before the button —
still one object, est unchanged. Matrix `--pages device,sound,mixer`: 10 entries PASS, 56 anchors, `device-no-link`
SKIP (FM-1 attached), LIVEHASH unchanged (`task-3-matrix.txt`, `task-3-matrix.csv`, `task-3-matrix-device-connected.png`).

## Gates

- `task-3-build-pass1.log` / `-pass1b.log` / `-pass2.log`: rc 0, `warning:` 0, kconfig/CMake hints 0.
- `task-3-flash.log`: 3 × `Hash of data verified`; `task-3-clean-boot.txt`: no fatal/abort/backtrace.
- `task-3-host-gates.log` + `task-3-*-test.log`: state 56/56, fm1-sync 13/13, fm1-state 15/15, fm1-ctrl 13/13,
  editor-proto 13/13, usb-fm1 5/5, knob 16/16, sound 4/4, seq, synth; `screenshot` / `sample_upload` /
  `gen_settings_fixture` / `screenshot_matrix` / `soak-selftest` selftests OK; `fm1-smoke --selftest` OK.
- `task-3-host-test.txt`: golden/DSP host regression (see file).
