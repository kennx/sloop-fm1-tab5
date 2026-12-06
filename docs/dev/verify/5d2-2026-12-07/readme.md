# 5D-2 Task 6a 证据：退役 PLAY 与 TRANSPORT（固件/nav/console/镜像）

日期：2026-12-07　固件：本目录所属提交（`refactor(components/sloop_ui): 退役 PLAY 与 TRANSPORT 两页`）
设备：Tab5 `/dev/ttyACM0`（FM-1 已接，链路 ready），硬复位后烧录。

## 门禁 → 命令 → 结论

| 门禁 | 命令 | 结论 |
|---|---|---|
| 固件构建（两遍，第二遍 0 警告） | `scripts/build.sh` ×2 | ✅ 退出码 0；第二遍 `warning:` 计数 0（`build-second-pass.log`） |
| host 上游 golden/DSP | `scripts/host-test.sh` | ✅ `ALL HOST TESTS PASSED (subset)`，退出码 0 |
| host 六套 | `knob/state/seq/synth/sound/seq-notes/editor-proto/usb-fm1/fm1-ctrl/fm1-state/fm1-sync` | ✅ 各退出码 0（knob 19/19、state 68/68、seq-notes 19/19、editor-proto 25/25、fm1-sync 45/45…） |
| scripts/ 工具自测 | `screenshot.py --selftest` / `sample_upload.py --selftest` / `gen_settings_fixture.py --selftest` / `screenshot_matrix.py --selftest` / `soak-selftest.py` / `inject/snapshot-selftest.py` | ✅ 全部退出码 0；矩阵自测 27 条目 / 13 页 |
| 烧录 | `scripts/flash.sh` | ✅ `Hash of data verified` |
| 设备页表/导航/走带冒烟 | `/tmp/smoke6a.py`（临时脚本；命令与断言见正文） | ✅ 启动页 seq(20)、`UI play`/`UI transport`/`UI 0`/`UI 3` → `UI ERR page`、13 页 / 8 组、SEQ built=2 sum_est=2,560、LIVE 的 PLAY/STOP 起停、TAB 13 页轮转、esc → seq、`STORE LIVEHASH` = D9290428 |
| 截屏矩阵子集 | `python3 scripts/screenshot_matrix.py /dev/ttyACM0 --pages live,seq` | ✅ 4 条目（seq default/drum、live default/playing）/ 29 锚点，每条目后 LIVEHASH 不变、起点还原（`matrix-live-seq.log`） |
| 设备全量自检 | `python3 scripts/device-selftest.py /dev/ttyACM0` | ✅ 182/182 identical、`result=PASS`、rc 0（`selftest-182.log`） |
| 自检堆泄漏 | `python3 scripts/selftest-heap.py /dev/ttyACM0` | ✅ 两次 182/182，第二次前后 internal_free 差 **36B**（≤1,024），收尾 78,487B（≥61,440），rc 0（`selftest-heap.log`） |
| DESC 抽样 | `python3 scripts/desc-check.py /dev/ttyACM0` | ✅ `passed=10/10 live=2/2 negative=7/7 result=PASS`（`desc-check.log`） |
| 截屏（视觉） | `scripts/screenshot.py` → `6a-seq.png` / `6a-live.png` | ⚠️ PNG 已入库但**未目检**（本执行体无读图能力）；版式由矩阵锚点（PLAY 实色/停止非实色、STOP 底、两卡内边距、卡间缝）代替 |
| 注入场景 `nav.sh` | `bash scripts/inject/nav.sh` | ❌ 退出码 1：① 组签探针引用已删除的 `C_TAB_PLAY`（NameError）。场景体迁移属 Task 6b |

## 设备读数（`UI MEM`，冒烟时点）

```
UI MEM pool_used=14312 pool_free=48332 pool_total=62644 registered=13 built=1 failed=0 sum_est=92160 reserve=-29516 group=SEQ lvgl_stack_free=4780
UI MEM GROUP SEQ built=1 sum_est=2560 sum_delta=1084 build_ms=7
```

## PNG

| 文件 | SHA256 | 内容 |
|---|---|---|
| `6a-seq.png` | `cb33c7ae462ac91746981fcd9fd8d6754fba32ff4894339a1639f5edaa1dbac8` | 启动页 SEQUENCER（13 页 / 8 组页签；SEQ 组两子签） |
| `6a-live.png` | `1cfca167a5de447b7b8b9d4db97721ead00de5d13afb8144dcbfa33718360d7a` | LIVE 页（工具条 PLAY/STOP + 两卡 + 27 垫），停止态 |

## 已知红项（Task 6b）

- `nav.sh` 全部 PLAY/TRANSPORT 引用（`C_TAB_PLAY`、`UI play`、`UI transport`、`C_TAB_TRANSPORT`、`TRANSPORT_*`/`TR_*` 坐标）需迁移；`transport.sh` 场景体同样待迁移为 `live.sh`。
