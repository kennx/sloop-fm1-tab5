# Device 页模式提示行可点（2026-12-04，用户试用反馈）

用户反馈「进入了 companion 模式但没看出联动、也拧了旋钮」。读数：`FM1 EVENTS total=18 changed=10`——**FM-1 → Tab5 的推送第一次在真机上被观察到**（10 次 CHANGED 全部到达并更新快照）；但设备处于 `mode=local`、`enqueued=0`。复现（真实触摸回调）：Device 按钮进入 companion 并保持 ≥12s、Mixer 推子 TAP ⇒ `FM1 TRACKMIX 1 level=104`、`enqueued=2 acked=2`、无重启。根因（最可能）：Device 页的 `FM-1 CONNECTED - SWITCH?` 是**纯文字提示**，看起来像按钮但点了无反应。

## 修复
- `page_device.c`：提示行改为 `FM-1 CONNECTED - TAP TO SWITCH`，且**文字区域本身可点**（x 48..960、提示行 y 带，仅 LOCAL 且快照可用时命中 `SLOOP_TAP_MODE`）。
- `sync.sh`：新增「点提示行 ⇒ MODE companion / 点按钮 ⇒ MODE local」断言；修两个场景自身的顺序 bug（入口选中轨 ≠ 0 时：「冻结基线」与「本地 ATK」须在归一化到轨 0 之后取；收口哈希对真入口比）。
- 登记 DI-81（Sound/Mixer 页无模式标识 → 5F 壳）。

## 门禁（固件 = 本提交，Tab5 `/dev/ttyACM0`，FM-1 已接）
- 构建两遍 0 警告；knob/sound/host rc 0；matrix/snapshot 自测 rc 0。
- `sync.sh`：run1 8 FAIL、run2 1 FAIL（均为上述场景顺序 bug，失败记录保留），run3 **0 FAIL / 3 段操作员待办**，runner LIVEHASH 入口==出口。
- `device.sh`：0 FAIL（Device 页 TAP miss 探针不受影响）。
- 矩阵 `--pages device`：1 PASS + 1 SKIP（no-link）。
