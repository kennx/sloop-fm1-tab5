# 5E-4 Task 19 — FM6 页重做（库条 + 算法图 + 6 算子卡 + LFO/PEG）

日期：2026-12-08/09。分支 `feat/phase5e`。规格：`docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md`
§2.3 / §5.1。版式对照上游 `third_party/sloop-fm1-go/screenshots/4.png`（已读图）。

## 产出

- 新纯几何模块 `firmware/components/sloop_ui/src/page_fm6p_layout.{h,c}`：144 个旋钮的扁平序/单元矩形/
  环带、六卡两行三列、库条/Voice/页眉控件、槽菜单 35 行、ALG 菜单 32 格、`fm6p_alg_geom`（32 算法图，
  与 `Fm6Diagram.kt` 同摆位）。
- `page_fm6p.c` 重写：12 个 LVGL 对象（页眉/库条/Voice/6 卡/LFO/PEG/两个全页菜单），卡内 21 旋钮 +
  EG 曲线、算法链图、Live/Store 芯片、槽下拉、名字文本模态；LOCAL 走 `CMD_FM6_SET` / 缓冲差量，
  COMPANION 走 `sloop_ui_fm6_send`（Live 150ms 防抖 / Store 单发）。
- `fm1_state` 加工厂槽 F1..F8 缓存与 `fm1_state_task_fm6_factory_get`；`view` 加 factory/bank put/erase/
  refresh/slot_info 读口。
- est 7,168 → **10,240**（`ui.c` / `knob_test.c` / `inject.py` / 005 设计表）。
- `console.c` 的 `UI FM6P <INFO|OP|TRACK|SLOT|MODE|FOCUS>` 与 TAP 回显（`-> FM6P track/slot/action/op/knob/ALG`）。
- 文档：`console-and-injection.md` FM6P 行、`firmware-map.md` page_fm6p 段、`005-ui-architecture.md` SYNTH 表与
  5E-4 注记、`DI-37` FM6 名字余项。

## 验证（无人值守）

### 构建

`task-19-build-clean.log`（`build.sh --clean`，rc 0、`warning:` 0）与 `task-19-build-2.log`（第二遍 rc 0、
`warning:` 0）。`task-19-flash.log`：3× `Hash of data verified`。

### host

- `task-19-knob-test.log`：30 个用例 PASS，含新增 `case_fm6p_layout`（144 旋钮命中/六卡不重叠/控件命中/
  槽菜单/ALG 菜单/算法图/INIT 名）。
- `task-19-synth-test.log`、`task-19-state-test.log`（70/70）、`task-19-fm1-state-test.log`（48/48）rc 0。
- `task-19-matrix-selftest.log`（`screenshot_matrix --selftest` rc 0：30 条目/13 页）与
  `task-19-soak-selftest.log` PASS。

### 设备读数

`task-19-smoke.log`：

```
UI MEM page id=13 title=FM6P state=built est=10240 delta=2768 build_ms=5
UI MEM GROUP SYNTH built=1 sum_est=27136 sum_delta=2768
UI MEM pool ... registered=13 sum_est=87552 group=SYNTH lvgl_stack_free=5628
```

### LOCAL 全控件 + 数据路径

`task-19-transcript.txt`（原始回显；`PASS=46 FAIL=0`，最后附空槽用例）：

- TAP 144/144 旋钮（每个回显 `op=` + `knob=` 与布局标签一致）；Live/Store/三轨 chip/Read/Send/Slot/
  Load/Store/Use/Erase/Name/Init/Random/Random+/ALG ‹›/ALG 菜单/槽菜单/算法图方框。
- `FM6P GET 0` 155B 长度 310 hex；ALG@134、R1@0、OL@16 偏移；`PARAM 63 5` → ALG 写后回 0（宏清）。
- 银行：Store B1 → `LOADED B1` → Send → R1 回到存储值 → Erase；空槽 Load/Erase 回 `EMPTY SLOT`，
  Store 到空槽成功后再擦除。Store 芯片：键盘改 R1 后设备值不变，Send 后改变。
- 硬复位（重新烧录后）`STORE BANK LIST` 仍 `B0 USED`、`STORE BANK GET 0` 可读，随后擦除（同一会话）。

### COMPANION（FM-1 已接）

同一 transcript 的后半段（`PASS=46`）：

- 写前 `FM1 TRACKDUMP 0` 捕获（`fm1-orig-task19.txt`）；Switch 把轨 1 置 FM6，Read 成功。
- Live：改 2 个旋钮 → 150ms 防抖后 `SYNC FM6 0` 读回变化；Store：再改旋钮 → 设备值不变 → Send 单发后
  变化；播放中 Store（B1）→ `SYNC FM6 0 rc=3`（页面 `STOP BEFORE STORE`）。
- 收尾用 `FM6P SET` 还原 R1/OL，`PARAM 63/70` 还原引擎/预置；`SYNC MODE local`。

### 截屏目检

`fm6p-default.png` / `fm6p-ops.png` / `fm6p-lfo.png` / `fm6p-alg.png` 均已用视觉读取：无花屏/撕裂/错位；
页眉、库条、算法图（alg 5：2/4/6 → 1/3/5、橙色反馈、输出总线）、六张算子卡的 21 旋钮 + EG 曲线、LFO/PEG、
焦点框、ALG 菜单高亮与 4.png 的版式一致（Tab5 用黄色主题强调色，上游是绿色）。

## 已知/延期

- DX7 SysEx 文件卡（导入/导出）**defer**：旧 FM6P 页也没有文件卡；本任务按工作量优先保 6 卡 + 算法图，
  文件卡留给后续独立导入任务（不入本任务提交）。
- LOCAL 名字只进编辑缓冲（`sloop_core_fm6_set` 对名字保留哨兵、无整名写入口）；COMPANION 随整 patch
  下发。余项记在 `docs/deferred-issues.md` 的 DI-37。
- `synth.sh` ③ 仍是旧 FM6P 段（BANK/SAVE/PAGE）；Task 20 按本页重写。④ 已随本任务改到新页（OP3 卡 /
  ALG / 键盘 ±1 / SYNTH Σ 27,136）。
