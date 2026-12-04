# 5D-1a Task 1 证据：拖动/长按注入原语与步数据读口（2026-12-05）

分支 `feat/phase5d1a`（Task 0 的 DI-84 已入库）。固件 = 本提交；Tab5 `/dev/ttyACM0`，FM-1 已接，本任务对 FM-1 只读。

## 交付
- `ui.c`：`sloop_ui_test_drag(x1,y1,x2,y2,steps)` / `sloop_ui_test_lpress(x,y,ms)`——与 `UI CLICK` 同源的临时 indev；拖动 = 按下 → 分步移动 → 松开；长按 = 按下 → 等 LVGL 时钟走满 ms → 同点松开；坐标经同一旋转反算。
- console：`UI DRAG x1 y1 x2 y2 [steps]` / `UI LPRESS x y [ms]`，回显 `… ok`；参数越界回用法（非零）。
- `view.{h,c}`：步数据读口 `sloop_ui_step/_micro/_fill/_locks/_steps_valid/_seq_len`（LOCAL 取本地 seq；COMPANION 取 5D-0 的步数据源，仅已装载的选中轨）。
- `inject.py`：`ui_drag/ui_lpress` helper；`snapshot-selftest.py` 参数校验用例。

## 门禁
| 门禁 | 结果 |
|---|---|
| 构建两遍 | 0 警告 |
| knob/state/host/fm1-state/fm1-sync/fm1-ctrl/usb-fm1/editor-proto/sound | 全 rc 0 |
| snapshot/matrix/soak/fm1-smoke 自测 | rc 0 |
| 设备健全性（`task-1-device-sanity.txt`） | 长按 Device 模式按钮 600ms ⇒ `ok` 且切换（LVGL 长按后松手仍发 CLICKED，符合预期）；从按钮拖到空白 ⇒ `ok` 不切换；空白长按 ⇒ 不改状态；四种越界参数 ⇒ 用法 |
| `device.sh` | 0 FAIL |
| `sync.sh` | 0 FAIL（操作员待办段不计入） |
