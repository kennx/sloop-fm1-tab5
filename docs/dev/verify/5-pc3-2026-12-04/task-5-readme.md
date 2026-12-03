# 5C-3 片评审修复波（Task 5）— 构建、host、设备读数

Device: Tab5 `/dev/ttyACM0`, FM-1 SLOOP 2.8.5 / protocol 12 attached to USB-A. Firmware tree =
`21684f0` + this wave (no commit of its own before the device runs; `App version: 21684f0-dirty`).
No operator was present, so `sync.sh` ⑦a/⑦b/⑦c stayed **WAITING_OPERATOR** (3 loud
`[操作员待办]` lines, `pending=3`, not counted in PASS/FAIL).

## Deliverable (per review item)

| # | Item | File (after) | What changed |
|---|---|---|---|
| 1 | ADR-014 Appendix A param ids | `docs/design/014-dual-mode-scheduling.md:104` | `P_PAN`=**39**, `P_MUTE`=**40** (was 41/42), with upstream `core.h:49-73` / `param_ids.h:53-54` |
| 2 | Clamped reply never reaches the snapshot | `docs/design/014-dual-mode-scheduling.md:58-60,110`; `docs/deferred-issues.md:678` (DI-80) | D1 + A.1 now say the snapshot keeps the optimistic value until the next load/RELOAD/GET; DI-80 registered, plumbing left to 5D |
| 3 | COMPANION did not show the FM-1 transport | `sloop_ui/src/view.c:98` | `overlay()` sets read-only `core.playing` from LIVE flags bit0/bit1 |
| M1 | local-only commands wiped `edit_rejected` | `sloop_state/src/cmd.c:1019-1025` | cleared only when `mode == APP_MODE_LOCAL` |
| M2 | multi-request group had no pre-check | `fm1_ctrl/src/fm1_ctrl_task.c:183-207`, `main/main.c:134` | `fm1_ctrl_task_enqueue_group()`: link + `queue_len + n <= 16384` checked for the whole group under the shell mutex, then enqueued at once (one wake) |
| M3 | stale "read-only" comments | `fm1_state/include/fm1_state_task.h:5-9`, `src/fm1_state_task.c:29-30` | distinguishes link-read-only from the `mutate()` snapshot writer |
| M4 | `SYNC` help/hint omitted MODE | `main/console.c:4901-4904` | MODE added to help + hint |
| M5 | `PARAM*` echoed the local engine | `main/console.c:1378-1384` + 6 echo sites | COMPANION appends ` mode=companion` (keeps `applied=`) |
| M6 | mode key while picker open | `sloop_ui/src/input.c:417-424` | cancels the Sound picker first (ESC rule) |
| M7 | `track_level` ignored `track` 0..2 | `sloop_ui/src/view.h:56-58`, `view.c:188-193` | documented the LOCAL contract (only `page_mixer.c` uses it) |
| M8 | drum-kit write reported FROZEN in COMPANION | `sloop_ui/src/page_params.c:970-974`, `page_sound_picker.c:410-415` | FROZEN only when LOCAL and `sloop_seq_frozen()` |
| M9 | preset wrap reply → INVALID_RESPONSE | `usb_fm1/src/fm1_session.c:415-419` | accept `replied <= requested` with engine echo (`preset % npresets`, host has no npresets) |
| M10 | ADR A.3 console diagnostics | `docs/design/014-dual-mode-scheduling.md:139-145` | SEQ/STORE/ENG stay local in COMPANION; LOCAL restore wins |
| M11 | over-strong view.h comment | `sloop_ui/src/view.h:37-38` | pages may still call `state_get_copy` for local-session reads |
| M12 | `AGENTS.md` size | `AGENTS.md` | **32,624 B** (< 32 KiB); also carried the pending 12 → 13 injection-scenario counts |

Commits (code first, then docs):

- `01826f6` fix(components/sloop_ui): 联动下显示设备播放态并收紧模式键 (items 3, M6-M8, M11)
- `d17ab33` fix(components/sloop_state): 联动下本地类命令不清拒绝提示 (M1)
- `ed07bc0` fix(components/fm1_sync): 组请求预检 (M2, M3 + firmware-map)
- `2f51057` fix(firmware/main): SYNC 帮助补 MODE、PARAM 回显标注联动模式 (M4, M5)
- `a23b800` fix(components/usb_fm1): 接受预置回绕的回显 (M9)
- `a899915` docs(design): 更正 ADR-014 参数 id 并登记 DI-80 (items 1, 2, M10)

## Build / boot

- `task-5-build-pass1.log` (clean, `--clean`) rc 0, `warning:` 0, `error:` 0; `task-5-build-pass2.log`
  (no-op) rc 0, 0/0.
- `task-5-flash.log`: 3 × `Hash of data verified`, hard reset OK (this is the reflash of the clean
  rebuild; the device suites below ran on the identical sources before that rebuild — ESP-IDF embeds
  the build timestamp, so the pre/post-clean `.bin` hashes differ).
- `task-5-clean-boot.txt`: `UI 就绪: 14 页注册/1 已建`, `main stack hwm=612`, `初载完成: sel=3 ...
  playing=0`, no fatal/abort/backtrace/panic.
- Post-flash sanity (`task-5-postflash-transcript.log`, `task-5-postflash-{device,sound}.png`):
  `LIVEHASH 2DC52C3F`, `FM1 STATUS link=ready ... proto=12 need_upgrade=0`,
  `SYNC MODE mode=local valid=1 stale=0 queue=0`, snapshot `loads=1 failed=0`.

## Host gates (rc 0)

`task-5-host-counts.txt` + per-suite logs: state **56**, fm1-sync **13**, fm1-state **15**, fm1-ctrl
**13**, editor-proto **13**, usb-fm1 **5**, knob **16**, sound **4**, host-test **182 golden renders
(0 changed/0 gone), 0 health/voice/routing/CPU failures**; offline selftests (screenshot,
sample_upload, gen_settings_fixture, screenshot_matrix, soak-selftest, fm1-smoke, gen_project) rc 0.

## Device — `sync.sh` (non-operator segments)

`task-5-sync-stdout.txt` / `task-5-sync-transcript.log` / capture `task-5-fm1-orig-20261203-201623.txt`:
**148 PASS / 0 FAIL / 3 operator-pending**, rc 0.

- ⓪ capture before the first write (sel=3, T0 engine=2 preset=2, BPM 82, DRLVL 99); `STORE AUTO OFF`.
- ① mode round trip: `ENG OUT muted` 1→0, `ENG SNAP` frozen/restored, LIVEHASH unchanged.
- ② downlink through the executor: select track (TRACK), BPM, ATK drag, batch, mute, solo, drum
  level; `SYNC STATS enqueued 0→11 acked 0→11`, `timed_out=0 dropped=0`.
- ③ optimistic: `SYNC SNAP T0 p1 = 50` while `queue=1` and FM-1 still 92; after `HOLD off` FM-1 = 50.
- ④ engine 5 / preset 3 via the picker ⇒ RELOAD 0→1→2 and `loads` follow (PRESET reply accepted).
- ⑤ coalescing: `enqueued +5`, `coalesced 0→4`, identity `20 − 4 == 16`.
- ⑥ STEP TAP rejected, no queue entry, FM-1 4×TRACKDUMP unchanged, SOUND hint UI_ERROR.
- ⑨ restore through the executor, `SYNC LOAD` then 4×TRACKDUMP (71 params) + TRACKMIX×4 + LIVE +
  GET scope1×50 + GET scope0×71 all equal the capture; LOCAL restore; LIVEHASH entry == exit
  `2DC52C3F`.
- **M5 evidence**: `PARAM ... mode=companion` appears 15× in the transcript (e.g.
  `PARAM GLOBAL id=0 value=89 applied=132 min=40 max=240 mode=companion`), and all pre-existing
  assertions still matched. No `FM1 SET` / `SYNC ENQUE` anywhere (grep 0).

## Device — LOCAL regression

Driver `task-5-sweep-driver.py` (hard reset + 30 s, entry `task-5-sweep-entry.txt`: LIVEHASH
`2DC52C3F`, link ready, `FM1 STATUS` proto 12), then:

| scenario | rc | PASS | FAIL | WARN | LIVEHASH |
|---|---|---|---|---|---|
| sound | 0 | 430 | 0 | 0 | 2DC52C3F == 2DC52C3F |
| mixer | 0 | 308 | 0 | 0 | 2DC52C3F == 2DC52C3F |
| device | 0 | 149 | 0 | 0 | 2DC52C3F == 2DC52C3F |
| nav | 0 | 561 | 0 | 0 | 2DC52C3F == 2DC52C3F |

## Device — screenshot matrix

`screenshot_matrix.py /dev/ttyACM0 --pages device,sound,mixer`: **rc 0, 10/11 entries decoded, 1
SKIP (`device-no-link`, FM-1 connected), 56 anchors, every entry's LIVEHASH unchanged, start
restored**. No anchor needed updating: the new `playing` overlay does not touch DEVICE/SOUND/MIXER
pixels (the probe set was not weakened). Evidence `task-5-matrix.csv`, `task-5-matrix-stdout.txt`,
`task-5-matrix-sheet-{all,sys,mixer}.png`, firmware transcript `task-5-matrix-firmware.log`.

## Device — extra checks for M1 / M6

`task-5-extra-checks.py` (12/12 PASS, rc 0, `task-5-extra-checks-*.log`, `task-5-extra-checks-stdout.txt`):

- **M6**: SOUND picker opened (`TAP` name row) → `KEY 0x30`/`0x3D` (Sym+enter) leaves
  `SYNC MODE mode=local` and `UI SOUND PICK open=0` (picker closed, mode not toggled).
- **M1**: COMPANION → STEP cell `TAP` rejected (`CMD_TOGGLE_STEP`) → SOUND hint UI_ERROR pixels
  **425**; `UI WINDOW 0 16` (local-only `CMD_SET_WINDOW`) → hint still **425** (was wiped before the
  fix); then `SYNC MODE local`, LIVEHASH `2DC52C3F` unchanged. Screenshots
  `task-5-m1-hint-{before,after-window}.png` (pixel probes only — see below).

## Coverage limits (not exercised on device)

- **Item 3 (`playing=1` display)**: showing FM-1 playback needs an operator to start the transport on
  the FM-1 (the proxy must not send LIVE op 1). All COMPANION screenshots here show `playing=0` ⇒
  `STOPPED`; the overlay itself is one read-only assignment from LIVE flags (code review + build).
- **M2 two-request group (TRACK + SET)**: the translation is host-tested in `fm1-sync` (engine on a
  non-selected track inserts TRACK first); the group enqueue is in the FreeRTOS shell (no host
  harness). Today every UI path edits the selected track, so `n > 1` is not reachable from the
  panels; `sync.sh` ④ exercised the single-request (`n == 1`) path.
- **M8 drum kit in COMPANION**: no kit diff existed in `sync.sh` ⑨, so no kit write went through the
  picker in this run; the FROZEN change is code-reviewed only.
- **M9 wrap branch**: see below (no UI path can request a preset ≥ the engine's preset count).

## M9 coverage note

No UI path can request a preset ≥ the engine's preset count (the picker and the Sound header wrap
with the same upstream table), so the wrap branch cannot be reached on this FM-1/UI. `sync.sh` ④
exercises a normal PRESET (engine 5 = FM6, 8 presets, preset 3) and passes; the `<=` acceptance is
covered by code review + the build. It removes the spurious INVALID_RESPONSE/2 retries/dropped count
if the two tables ever differ.

## Visual pass

All image checks in this package are **pixel probes** (matrix anchors, SOUND hint UI_ERROR, Device
mode-button probes in `sync.sh`). No image viewer was available in this session, so a human visual
pass over `task-5-*.png` is still pending (same limitation as Task 3/4 evidence).

## 最终复验（主控，评审后小修：view.c 播放头、M1 回归、sync 入口等初载）

- `sync.sh`：**0 FAIL / 3 段操作员待办**（入口已等初载 ≤20s，注记可见），runner LIVEHASH `2DC52C3F` 入口==出口。证据 `task-6-sync-stdout.log`。
- LOCAL 回归：`sound` / `mixer` / `device` / `nav` 全 0 FAIL（`task-6-<name>-stdout.log`）。
- 矩阵 `--pages device,sound,mixer`：**10/11 解码 + 1 SKIP（device-no-link）**，LIVEHASH 不变、起点还原（`task-6-matrix-stdout.log`）。
- 构建两遍 0 警告、烧录 Hash×3；host：state **57/57**（新增 M1 用例）、fm1-state 15/15、fm1-sync 13/13、fm1-ctrl 13/13、editor-proto 13/13、usb-fm1 5/5、knob 16/16、sound 4/4、host 182 golden。
- 说明：首跑 sync 在烧录后立即起跑，⓪ 在初载完成前执行而假红；已改为有界等待（断言未放宽），失败记录保留在 `task-6-sync-stdout-run1-fail.log`（如未保存则在台账注明）。
