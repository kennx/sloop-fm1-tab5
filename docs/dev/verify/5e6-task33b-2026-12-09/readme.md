# 5E-6 Task 33 收口：DI-96 ① 根因与修复（`seq` 步数据区与设备不符）+ 门禁用例去抖

- 日期：2026-12-09
- 分支：`feat/phase5e`（不合 `main`）
- 关联：`docs/dev/verify/5-pe6-2026-12-09/`（Task 33 首轮门禁：`seq` 三轮 2/2/7 FAIL 的原始读数）、
  `docs/deferred-issues.md` 的 DI-96（本文关闭 ①，② 保留）

## 1. 现象

Task 33 门禁里 `seq.sh` 连续三轮红（2 / 2 / 7 FAIL），失败全部落在 ⑨a 与 ⑨a2：

- `⑨a 设备全轨上移/回原音高：Tab5 步数据区 SYNC STEPS 4 == 设备`：设备 `FM1 TRACKSTEP` 直读是 64（+12 后）/
  52（−12 后），Tab5 的步数据区读到 57 / 61 / 61 —— 正好是转调过程中的中间值（52+5、64−3、52+9）。
- ⑨a2 的「播种后 SEQ NOTES」「点音入选」「换轨前群移」全部由同一个错的音符表推导，连带红。
- 设备侧数据始终正确；三次 `finally` 的 `LIVEHASH` 都回入口 6D11DE02。

## 2. 根因（`1bc635a`）

`fm1_state` 的步数据刷新用 `fm1_state_step_trig_t.full` 记「待整轨重读」。整轨装载一次约 115 ms
（64 次 `TRACK_STEP` + 3 个 extras），±12 一类的 op 8 是 12 条请求、每条都由设备回一条 `RELOAD` push。
装载进行中到达的 `RELOAD` 会把 `full` 再置一次，但 `load_steps()` 完成时调用的
`fm1_state_steps_trig_done(full = true, …)` **无条件**清 `full` —— 装载期间那条请求被吞掉，
步数据区就停在装载中途读到的快照上。此后没有新的整轨触发（`RELOAD` 不置 `quiet`，对账路径不跑），
缓存一直错到下一次别的事件让它重读。

修复：给触发器加 `full_seq` 代际号（`trig_reload` / 越界或他轨的 `trig_step` 置 `full` 时 ++），
`load_steps()` 开始时快照、完成时交回；`trig_done()` 只在序号未变时清 `full`。装载期间的新请求留着，
下一轮再读。host 用例覆盖两种形态（装载期间 `RELOAD`、装载期间他轨步 push）。

## 3. 修复期间的两次 flake（各自独立处理）

| 轮次 | 结果 | 原因 | 处理 |
|---|---|---|---|
| run1 | ✅ 1394 条 PASS / 0 FAIL / WARN=0 | `1bc635a` 后首轮 | 作为修复证据（`seq-fix-run1-green.out`） |
| run2 | ❌ 场景中断 @ ⓪ 写前捕获 | `FM1 GET 1 29` 回 `ERR timeout`（DI-96 ②：单条只读请求 400 ms 超时；`drops=0`） | harness 只读命令有界重发 3 次（`84f9d8b`）；设备侧计数仍可见 |
| run3 | ⛔ 被工具 600 s 上限杀掉 @ ⑩b | 后台任务超时（非场景失败） | 按该轮的写前捕获 `fm1-orig-20261209-222657.txt` 整轨还原四轨并逐项核对（T0..T3 == 捕获），见 §5 |
| run4 | ❌ 1 FAIL | `⑧h-5b UI UP 之前拖动仍在`：换轨后手势已被取消（PRESSING 路径） | 见 §4：`UI PAUSE` 调试钩 |
| run5 | ❌ 3 FAIL | 同上 + 一次写回执 `timed_out=1`（DI-96 ②） | 同上；写回执超时留作 DI-96 ② |
| run6 | ✅ 1394 条 PASS / 0 FAIL / WARN=0 | 最终固件（`fd4a30c` + `4e42abb`） | 本证据的最终通过轮 |

## 4. 门禁用例去抖：`UI PAUSE`（`fd4a30c` + `4e42abb`）

`⑧h-5b` / `⑨a2` 的守卫用例要的是「保持按下 → Ctrl+2 换轨 → 松手」时 `gesture_end` 的轨守卫决定不写新轨。
但松手前有两条取消路径会抢跑：

1. `page_seq.c:1397`：30 ms 页面 update 发现 `s_key.track != key.track` ⇒ 作废拖动；
2. `page_seq.c:960`：LVGL 的 indev 轮询在按压期间持续喂 `PRESSING`，`gesture_move` 发现选中轨变了 ⇒
   「中途换轨：放弃」。

任何一条先到，「UI ROLL 仍 drag≠0」的断言都会红（实测 3/6 轮）。新增 console 调试钩
`UI PAUSE <on|off>`（`sloop_ui_input_pause`）：暂停 30 ms 页面定时器 + `lv_indev_enable(NULL, !on)`，
键盘注入（`sloop_ui_input_key`）照常。用例改成
`UI PAUSE on → 按键 → STATE SNAP → UI ROLL → UI PAUSE off → UI UP` 的单批；`off` 必须在 `UI UP` 之前
（indev 禁用时 `lv_indev_read` 直接返回，release 喂不进去）。断言本身未放宽。

## 5. run3 被工具杀掉的收尾

run3 在 ⑩b（步编辑对话框的 console 预置锁表）被 SIGKILL，`finally` 未跑。按该轮写前捕获
`firmware/build/verify/fm1-orig-20261209-222657.txt` 用 `fm1_restore_all_tracks` 还原四轨：

```
[PASS] restore：FM-1 T0 步已按捕获还原 / T1 / T2 / 鼓轨步 + micro / fill / 锁已按捕获还原
T0 == 捕获  T1 == 捕获  T2 == 捕获  T3 == 捕获
```

run4 的入口/出口 `LIVEHASH` 一致（2AB3B573 —— run3 被杀时工作工程已偏离入口 6D11DE02，run4 以当时状态为新入口）；run5/run6 的入口/出口又都是 6D11DE02，最终 run6 全绿。教训：长跑用 `disable_timeout`，不要把场景挂在工具的 600 s 上限上。

## 6. 复跑命令与读数

```
bash scripts/fm1-state-test.sh            # 48 passed / 0 failed（含 full_seq 两条竞态用例）
bash scripts/build.sh                     # rc 0，warning: 0
bash scripts/flash.sh                     # 3 × Hash of data verified
bash scripts/inject/seq.sh /dev/ttyACM0    # run6：全部断言与像素抽检通过；WARN=0
```

run6 关键行：

```
[PASS] ⑧h-5b UI UP 之前拖动仍在（排除 update-time 取消造成的假通过）
[PASS] ⑨a 设备全轨上移八度：Tab5 步数据区 SYNC STEPS 4 == 设备（n=1 note0=64）
[PASS] ⑨a 设备全轨回原音高：Tab5 步数据区 SYNC STEPS 4 == 设备（n=1 note0=52）
[PASS] ⑨a2 播种后 SEQ NOTES == N/M（设备读回 [(4, 3, 52), (12, 3, 44)]）
[PASS] ⑨a2 UI UP 之前拖动仍在（排除 update-time 取消造成的假通过）
[PASS] LIVEHASH 入口 6D11DE02 == 出口 6D11DE02
[PASS] seq: 全部断言与像素抽检通过；WARN=0
```

## 7. 未覆盖 / 残余

- DI-96 ②（单条请求 400 ms 超时）仍未定位；harness 只读重发只是让场景不中断，设备侧 `FM1 EVENTS timeouts`
  仍会计数（`sync` ② 会因此 WARN）。
- run5 的写回执 `timed_out=1` 未复现（重试后 `results_ok` 齐全，场景只在 ⑦ 记一条 FAIL）。
- 本文的 PNG 未目检（自动化轮次不读图）；页面外观由 5E-6 Task 31B/32 的目检覆盖。
