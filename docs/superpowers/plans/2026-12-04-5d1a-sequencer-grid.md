# 实施计划：5D-1a Sequencer 骨架 + 鼓格（两模式）

> 规格：`docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md` §3.2–§3.7、§4；ADR-014（模式）、ADR-010（音序语义）。
> 分支：`feat/phase5d1a`（从 `dev` 拉出；不合 `main`）。子代理驱动、无 worktree、每任务 push。
> 设备：Tab5 `/dev/ttyACM0`，FM-1 已接。**本片第一次向 FM-1 写步数据**——写前捕获须含 64 步 + micro/fill/lock（扩展 `fm1_capture`），收尾逐项还原；LIVE op 仅允许 1（PLAY/STOP）与 5（undo/redo）在本片使用，其余 op 由 5D-2 设计后再发。

## 全局约束

- 页面只认 AppState + EditCmd；步数据经 `view.c` 单一分叉点（新增步读口）；不 include 引擎私有头、不拼 SysEx。
- Sequencer est ≤ 24,544（SYNTH 组目标页上限），实测校准、不抬 est/不扩池；自绘层为主（一个全页 overlay + 少量 label）；新静态数组进 PSRAM。
- 保序：步类请求不合并；SEND 一次 64 条整组预检；Late 下 micro/fill/lock 立即发送。
- 既有行为不变：LOCAL 下 STEP/TRANSPORT 等旧页与其场景保持绿（STEP 页本片不退役）；`sync.sh` ⑥（联动下旧 STEP 页 TAP 被拒）保持成立。
- `AGENTS.md` 余 144B：只在页表变化时改数字/页名。

---

### Task 0：事实、预算与注入原语设计

- [ ] 本地音序读口：`sloop_seq_*` 中读取某轨 64 步（合成/鼓）、micro/fill/locks 的函数与数据形状；`CMD_TOGGLE_STEP/DRUM_STEP_WRITE/SET_MICRO/SET_FILL/LOCK_*` 的字段约定；步窗（window）与绝对步号的关系。
- [ ] Sloop Go 鼓格度量：lane 列 64dp、步号 26dp、格宽 4..64dp、行高满屏、长按 450ms、力度 30dp/档、拖画对齐；控制条控件清单与文案（Live/Store、SEND、Clear、Fit、−12/+12…）。
- [ ] 多点触摸：本机 ILI9881C+GT911 批次是否上报多点（只读探测；不行为改变），决定捏合缩放还是工具条按钮。
- [ ] 预算：按 1280×720 页面区（y≥72）与 est ≤ 24,544 设计对象清单（overlay + 控制条 label 数）；写进账本。
- [ ] 注入原语设计：`UI DRAG x1 y1 x2 y2 [steps]`（按下→分步移动→松开，走 LVGL indev）、`UI LPRESS x y [ms]`（按下→等→松开）、`UI PINCH …`（若多点可用）；坐标含页签条偏移、旋转反算沿用 `UI CLICK`。
- Verify: 仅 docs/账本；对象清单与 est 预估。

### Task 1：注入原语 + 步读口

**Files:** `sloop_ui/src/ui.c`（`sloop_ui_test_drag/lpress`）、`main/console.c`（`UI DRAG/LPRESS`）、`sloop_ui/src/view.{h,c}`（步读口：`sloop_ui_step(track, idx, &out)`、`_micro/_fill/_locks`、`_steps_valid`、`_seq_mode`（Now/Late））、`inject/inject.py` helper。

- [ ] 原语经 LVGL indev 路径（与 `UI CLICK` 同源）；拖动的分步数与时间间隔可配；回显 `UI DRAG … ok`/`UI LPRESS … ok`。
- [ ] `view.c`：LOCAL ⇒ 本地 seq 读口；COMPANION ⇒ `fm1_state_task_step*`（步数据源）；Now/Late 时 Late 草稿优先（草稿仓在 Task 4 接入，先留接口）。
- [ ] host：`view` 步读口的纯函数部分（如可测）；`inject.py` 的 `ui_drag/ui_lpress` helper + snapshot-selftest。
- Verify: 构建 0 警告；设备上对 Device 页模式按钮做一次 `UI LPRESS`/`UI DRAG`（不改状态）验证原语通路；既有场景不受影响。
- Commit: `feat(components/sloop_ui): 新增拖动与长按注入原语及步数据读口`。

### Task 2：Sequencer 页骨架（控制条 + 鼓格自绘层）

**Files:** 新 `sloop_ui/src/page_seq.{h,c}`；`ui.c` 注册（`APP_PAGE_SEQUENCER` 追加，页名 `seq`，est 待 Task 0 定）；`ui_nav.h`（SEQ 组 = {SEQ, STEP, TRANSPORT} 暂时；5D-1b/2 再收）；`knob_test.c` 页表。

- [ ] 控制条（顶部，y 72..~140）：轨选择（复用 Sound 选轨条几何或下拉）、VOICE/声音名（只读显示，编辑留 5D-1b）、`LIVE/STORE` chip、`SEND`（Store 下出现）、`CLEAR`（两段式确认）、`FIT`、`-12/+12`（5D-1b 接 transpose，先显示禁用态）、状态区（`LEN n · drafts · queue n`）。
- [ ] 鼓格：16 lane × LEN（默认 16 步窗，缩放 4..64px/格，横向滚动）；lane 名列 + 步号表头；格状态（hit/重音/弱音/ratchet 线）；播放头（LIVE `step[]`）；选中态。
- [ ] 只读渲染先行（Task 3 再接手势）：数据来自 `view` 步读口。
- [ ] est 实测（独立构建 + SEQ 组内切换）与有序对（SYNTH→SEQ、SEQ→SAMPLE）核对 ≤ 63,120。
- Verify: 构建 0 警告；`knob-test` 页表用例；设备：`UI seq` 切页、`UI MEM` delta ≤ est、SEQ 组内/跨组切换池读数；截屏 + 像素抽检。
- Commit: `feat(components/sloop_ui): 新增 Sequencer 页骨架与鼓格自绘层`。

### Task 3：鼓格手势与编辑（两模式）

- [ ] 点格 = 切换（`CMD_DRUM_STEP_WRITE` 整步替换：读-改-写）；表头点 = 选中步；长按 hit 上下拖 = 力度（4 档）；长按空格 = 拖画；长按 lane 名 = 整 lane 拖动（5D-1b 也可，若体量大则先做「选中整条 lane + 填充菜单」）。
- [ ] LOCAL：经 `state_apply`（现有 `CMD_DRUM_STEP_WRITE` 语义，注意 ADR-010 的读-改-写与录音并发）；COMPANION：Task 4 的映射。
- [ ] 注入覆盖：`UI DRAG/LPRESS` 对点/拖画/力度的断言 + 像素抽检；键盘：←→选步、↑↓选 lane、ENTER 切换、层键（沿用 EDIT 层约定）。
- Verify: 设备 LOCAL：鼓格点/拖画/力度改本地步（`ENG STEP`/`SEQ DSTEP` 真值）；截屏；`step_edit.sh` 的鼓 lane 段仍绿（旧页未动）。
- Commit: `feat(components/sloop_ui): 鼓格的点选、拖画与力度手势`。

### Task 4：两模式映射 + Now/Late/SEND

**Files:** `fm1_sync/src/fm1_sync.c`（`TOGGLE_STEP/ERASE_NOTE/STEP_EDIT → TRACK_STEP 30`、`DRUM_STEP_WRITE → DRUM_STEP 33`、`SET_MICRO/SET_FILL/FILL_STEP/LOCK_* → 40/42/38`、`PLAY/STOP/PLAY_BUTTON → LIVE op 1`；读-改-写的「读」取自步数据源）、`fm1_state`（Late 草稿仓：按轨 64 步 + SEND；自源 RELOAD 标记接 op 8 之外的场景）、`main.c` 执行端（Late 下步编辑进草稿不入队；micro/fill/lock 立即）、`state_apply` 分类（音序命令不再一律拒绝）。

- [ ] 映射表落 ADR-014 附录 A（更新）；`edit_rejected` 仍覆盖未映射（卷帘/section/chain 留 5D-1b/5D-2）。
- [ ] Now/Late 切换与 SEND 的 UI 语义（Sloop Go：带草稿切回 Live ⇒ `Send all / Discard / Cancel`）；断线丢草稿。
- [ ] 回执：步写用写后读回值回灌（5D-0 已铺）；rc 3/2 ⇒ `seq_status` FULL/INVALID。
- [ ] host：`fm1-sync-test` 新增映射与草稿/SEND 用例（SEND 64 条整组、不被合并）。
- Verify: 设备（写前捕获含 64 步 + extras）：COMPANION 下鼓格点/拖画 ⇒ `DRUM_STEP` 直接读一致；micro/fill/lock 立即；Store 模式下点格只进草稿（FM-1 不变）⇒ `SEND` 后一致；切回 Live 的三选项对话框；`SYNC STATS` 计数；FM-1 还原后逐项核对（64 步 + extras）；LOCAL 回归 `sound/mixer/device/nav/step_edit` 0 FAIL。
- Commit: `feat(components/fm1_sync): 新增步编辑映射与 Now/Late/SEND`。

### Task 5：`seq.sh` 场景 + 文档

- [ ] `run_seq` + `scripts/inject/seq.sh`：⓪ 捕获（步+extras）→ ① 页结构与池 → ② LOCAL 鼓格点/拖画/力度/键盘（真值 `SEQ DSTEP`）→ ③ COMPANION 鼓格同上（真值 `SYNC STEPS` + FM-1 直接读）→ ④ Now/Late/SEND → ⑤ 拒绝提示（未映射命令）→ ⑥ 截屏 + 锚点 → ⑦ 还原与 runner LIVEHASH。
- [ ] 文档：`console-and-injection.md`（`UI seq`、`UI DRAG/LPRESS`、回显）、`scripts.md`、`verification-gates.md`、`firmware-map.md`、ADR-014 附录、路线图；`AGENTS.md` 只改页名/数字。
- Verify: 离线自测；`seq.sh` 0 FAIL；既有场景在 LOCAL 全绿；全矩阵（新页条目）。
- Commit: `test(scripts): 新增 Sequencer 页注入场景` + `docs(dev): …`。

### Task 6：评审、收口与合并

- [ ] 评审 → 修复轮 → 复审；已接条件全矩阵；heap；收口小结进 `closeout-phase5d`（累计）；合回 `dev`。

## Self-Review 检查点

- 读-改-写的「读」在 COMPANION 下必须取自步数据源（不得用本地引擎的步）；写后以回执读回值为准。
- Late 下 micro/fill/lock 不进草稿；SEND 整组 64 条不被合并、不入半组。
- 本片不发 LIVE op ∉ {0,1,5}；op 8（pattern 工具）留 5D-1b。
- STEP 页与其场景保持不变；`sync.sh` ⑥ 仍成立。
