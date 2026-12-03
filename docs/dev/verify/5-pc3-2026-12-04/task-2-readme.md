# 5C-3 Task 2 — executor downlink evidence

Device: Tab5 `/dev/ttyACM0`, FM-1 SLOOP 2.8.5 / protocol 12. Final transcript: `task-2-device.txt`.

## Write-before capture and restoration

- `fm1-orig-20261203-153555.txt`: read-only capture before the first FM-1 write. FM-1 selected track 3; track 0 engine 2 / preset 2; BPM 82; drum level 99; all mutes/solo off. Selected-track scope 0 IDs 0..70 and all scope 1 IDs 0..49 were captured with `FM1 GET`.
- `task-2-boot-baseline.txt`: adds complete `TRACKDUMP` for all four tracks before any write.
- Final restore used `FM1 SET` for all scope/id values, the protocol's required paths for preset/track/solo, then `SYNC LOAD` and independent readback. `TRACKDUMP 0` matched all 71 original values; BPM 82 and G_DRLVL 99 matched; TRACK_MIX 0..3 matched levels 64/107/104/99 and mute 0; selection 3, mutes 0, solos 0, engine 2 / preset 2.
- `task-2-final-readback.txt`: the same checks passed after a clean reset.

## Device readings

- `SYNC MODE companion`: `mode=companion valid=1 stale=0`; local `ENG OUT muted=1`, `ENG SNAP playing=0`; local `ENG SNAP` unchanged throughout companion edits. Companion entry/exit LIVEHASH `2DC52C3F` unchanged. After restoring local track 1, LIVEHASH returned to the original `2533129E`.
- `PARAM 1 70`: `FM1 GET scope=0 id=1 value=70` (original 50).
- `PARAM GLOBAL 0 100`: `FM1 GET scope=1 id=0 value=100`.
- `PARAM BATCH 2 71 3 72`: readback `id=2 value=71`, `id=3 value=72`.
- Mixer TAP mute: `FM1 TRACKMIX track=0 level=64 mute=1`, then mute 0 after the second tap.
- Mixer TAP solo: `SYNC LIVE solos=0x1`, then `solos=0x0`; both LIVE requests used `NO_RETRY` with no timeout/drop in the final run.
- Drum path: `PARAM GLOBAL 25 90`, then drum mute readback `track=3 level=90 mute=1`, proving the absolute level came from G_DRLVL rather than dead `P_LEVEL`.
- Sound picker engine 5 and preset 3: RELOAD pushes observed (snapshot push reload counter advanced 5 → 6 for preset; final test/restore sequence reached 8); `SYNC SNAP` showed engine 5 / preset 3 and was refreshed by reload.
- Queue: `enqueued=43 sent=43 acked=43 timed_out=0 retried=0 dropped=0 dropped_on_disconnect=0 queue=0`.
- `SYNC MODE local`: `mode=local`, `ENG OUT muted=0`, local snapshot equal to companion entry, then original local selection/hash restored.

## Gates

- `task-2-host-gates.txt`: fm1-sync 13/13, state 56/56, fm1-ctrl 13/13, fm1-state 15/15, usb-fm1 5/5, editor-proto 13/13, fm1-smoke selftest OK.
- `task-2-host-test.txt`: 182 golden renders, 0 changed/gone; 0 health/voice/CPU/crash failures; ALL HOST TESTS PASSED.
- `task-2-build-pass1.txt` and `task-2-build-pass2.txt`: rc 0, 0 warnings/errors.
- `task-2-flash.txt`: esptool `Hash of data verified`.
- `task-2-clean-boot.txt`: no fatal/abort/backtrace/Guru Meditation/task_wdt.
