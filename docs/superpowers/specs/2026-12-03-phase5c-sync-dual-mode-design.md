# 阶段 5C 设计：同步层 + 双模式

> 上游蓝本：Sloop Go 1.8.0 的 `DeviceController` / `DeviceState`（`docs/research/sloop-fm1-go.md` §3）与编辑器协议 v12（`docs/research/editor-protocol.md`，权威 = 上游 `web/EDITOR_PROTOCOL.md`）。
> 总设计：`docs/superpowers/specs/2026-11-26-phase5-sloop-go-alignment-design.md` §5.4/§6「5C」。整理日期：2026-12-03。
> **交付记录（2026-12-03，5C 收口，机器侧）**：本规格已落地——5C-1 / 5C-2 / 5C-3 各已合回 `dev`（`ed67794` / `a456497` / `879d192`），
> 收口报告 `docs/dev/closeout-phase5c.md`，受测固件 **`879d192`**（十三条场景 5,628 PASS / 0 FAIL、矩阵 27 PASS + 1 SKIP、182/182 ×2）。
> 交付 = `fm1_ctrl`（§3.2）+ `fm1_state`（§3.4）+ `fm1_sync` 与 `state_apply` 执行端分派（§3.3，映射表 = ADR-014 附录 A）
> + `sloop_ui/src/view.c` 页面覆盖层 + 三个模式入口（Device 页按钮 / `Sym+enter` / Device 页 ENTER）+ `sync.sh`（第十三条场景）
> + console `SYNC STATS/FLUSH/HOLD/ENQUE/MODE/SNAP/LIVE/LOAD/RELOAD`、`FM1 TRACKMIX/TRACKDUMP`、`ENG OUT`。
> 与规格的出入：初载是 **10 次请求**（DUMP → 四轨 TRACK_DUMP → TRACK_MIX ×4 → LIVE；DI-77 之后不再按选中轨提示跳轨）；
> 合并窗口 = **队尾一个待发项**（§3.2 的「队尾窗口」）；LIVE 轮询落在 `fm1_state` 自己的工作壳任务（§8 第二项），链路事件直达该任务；
> `state_apply` 返回 `bool`、执行端经 `state_set_executor()` 注入；冻结用新增的 `sloop_core_output_mute()`（不走 codec 静音——5E 的 FM-1
> 音频走同一 codec）；solo 走 LIVE op 2 层 6 键（切换型不重试，协议没有 solo 的绝对写）；`CMD_SETTINGS_SET` 在联动下**本地生效**
> （Tab5 自身设置，不是 FM-1 工程编辑）。§8 第四项的「未覆盖命令」= 拒绝并提示（ADR-014 A.2）。
> **保留**：30 分钟 soak 已 PASS（第二次；首次因池往返单次下降 132B>128B 判红，同条件重跑通过）；操作员路径（DI-76 / DI-78，`sync.sh` ⑦ 三段 WAITING_OPERATOR）、DI-80、DI-79 未闭合。（2026-12-04 追记：DI-80 已在 5D-0 闭合——`fm1_ctrl` 的回执经 `main.c` 的 `on_sync_result` 回灌快照，条目已从 `deferred-issues.md` 删除；DI-79 / DI-78 / DI-76 仍开放。）

## 1. 目标与非目标

**目标**：FM-1 接入后，Tab5 与 FM-1 成为**同一套 UI 的两个执行端**——
1. Tab5 上的编辑（Sound / Mixer / 选轨）经请求队列即时下发 FM-1；
2. FM-1 上的旋钮/菜单改动经 push 事件反映到 Tab5 的页面；
3. LIVE 轮询让 Tab5 的播放态/播放头跟随真机；
4. 双模式（独立 / 联动）是互斥的编辑会话，切换有明确语义，断线可恢复。

**非目标**（本阶段不做）：Now/Late 两模式与 SEND、音序页（5D）；UAC1 音频采集（5E）；固件升级；App 侧 4 个 LFO 的移植（见 §6 评估项）；独立模式内嵌 `editor.c`（§8）。

## 2. 现状（代码事实）

- 5A 已有：`usb_fm1`（host + bulk 环）、`fm1_session`（INFO 协商、`fm1_session_get/set/watch/ping`，带超时、单在飞由会话任务串行化；`on_frame` 收 push；`fm1_session_stats` 的 total/changed/reload/step_changed/track_changed 与 last 事件）；console `FM1 STATUS/INFO/GET/SET/PING/EVENTS`。
- 5B-3 已有：`state_link_t` 投影（provider 进 AppState）、Device 页、`UI DEVICE`。
- 状态层：`state_apply(edit_cmd_t)` 是全部编辑的唯一入口（UI/input/console 都走它），命令类型见 `sloop_state.h`（`CMD_SET_PARAM/SET_GLOBAL/MUTE/SOLO/SELECT_TRACK/SET_ENGINE/SET_PRESET/…`）；`state_sync_from_engine` 每拍把本地引擎快照同步进 AppState。
- 协议侧：Tab5 的 UI 与本地引擎之间**没有**协议层——编辑直接作用于本地 core。

## 3. 架构

### 3.1 组件划分

| 组件 | 职责 | 依赖 |
|---|---|---|
| `fm1_ctrl`（新） | 请求队列 + 合并 + 超时/重试 + 断连丢弃；把 `sync_req_t`（scope/id/value 类请求）经注入的传输回调逐条发出；纯 C、无 FreeRTOS 依赖的内核 + 薄任务壳 | 无（host 可测） |
| `fm1_state`（新） | DeviceState：不可变快照（参数缓存、DESC 元数据、LIVE 状态、push 计数）；初载（DESC/GET）、push 应用、LIVE 轮询 | `fm1_ctrl`、`editor_proto` |
| `sloop_state`（改） | `app_state_t` 增 `mode`（LOCAL/COMPANION）与 `device` 快照指针；`state_apply` 按模式分派到执行端 | 不含 USB/协议头 |
| `sloop_ui`（改） | Sound/Mixer/Device 页在联动模式下读写设备快照；模式切换提示 | 只读 AppState |

### 3.2 请求队列语义（移植 Sloop Go）

- FIFO 上限 **16,384** 条；单在飞（会话层已保证）。
- **合并**：离散编辑（选轨、mute/solo、步进、预置/引擎切换）保序；**瞬时 SET**（同一 `scope+id` 的连续参数写）只保留最新一条——合并只发生在队尾且仅当被合并项与保序项之间没有依赖（实现：按 key 查队尾窗口）。
- **超时**：单请求超时（默认沿用会话层的 timeout）；超时计入统计并**暂停队列**，由重试策略恢复：同一条最多重试 N=2 次，仍失败则丢弃该条并继续（切换型请求不重发）。
- **断连**：链路断开时清空队列、丢弃未发编辑并计数；重连后由初载重建快照（队列不持久化）。

### 3.3 执行端与双模式

- `app_mode_t { APP_MODE_LOCAL, APP_MODE_COMPANION }`，存 AppState（`mode`），由调度器切换。
- `state_apply(cmd)`：LOCAL ⇒ 本地引擎（现状）；COMPANION ⇒ 翻译成 `sync_req_t` 入队 + 立即更新**乐观快照**（UI 即时反馈，真值以下一次 GET/push 为准）。
- 双模式调度 ADR（ADR-014）定案：
  - 两模式是**互斥编辑会话**；FM-1 接入时**提示**「进入联动模式？」，不自动切换、不打断播放（§5.4）；
  - 切到联动：本地会话**冻结保留在 RAM**（引擎静音、状态快照留存）；切回独立：原样恢复；联动的编辑历史断线即丢；
  - 联动模式本地引擎不出声（采集到 5E）；
  - 断线：队列清空、快照标 `stale`、模式**保持在联动**并提示「FM-1 未连接」（用户可手动切回独立）；重连后重做初载；
  - 切换入口：console `SYNC MODE local|companion`、Device 页的按钮（5C-3）、键盘组合（6 键层约定，实施时定）。

### 3.4 DeviceState 与推送

- 初载（进入联动/重连后）：`DUMP`（选中轨 engine/preset + 71 参数 + 50 全局）→ **四轨** `TRACK_DUMP`（2026-12-03 修复轮 DI-77：不再按「上一份快照的选中轨」提示跳轨——冷启动该提示为 0，FM-1 选中轨 ≠ 0 时轨 0 从未被取；DUMP 只贡献全局与选中轨的先行内容）→ `TRACK_MIX` ×4（**只有 level 与 mute**，没有 solo/pan：solo 取 `LIVE` 快照的 solos 位，pan 是参数 `P_PAN`，已在 DUMP/TRACK_DUMP 里）→ 一次 `LIVE`(op 0)。`DESC` **不在初载里**：Tab5 本地 core 与 FM-1 同版（2.8.5/协议 12），描述符直接用本地表；仅当版本协商不一致时才需要（届时由 5C-3 的版本门处理）。
- `LIVE` 回复 = `op` + **49** 字节状态（上游原文写「op + 50」是把 op 算进去了；早期 32 字节版本同样是含 op）。
- push：`CHANGED`（20ms 合并取最新）→ 更新快照对应字段并使 AppState 失效；`RELOAD` → 重做初载；`STEP_CHANGED/TRACK_CHANGED` → 对应子集刷新。编辑器自己的写不产生 push（上游区分来源），不做回环去重。
- LIVE 轮询：播放态/需要播放头时 ~8Hz，否则 1Hz；快照含播放/REC/段落/链/静音独奏/CPU/每轨步位与电平表/母带/THROW/鼓 TUNE-DECAY（按协议 50 字节）。
- 快照「不可变」：写入侧整结构体生成新版本号，读取侧取副本（ESP-IDF 下用状态层互斥 + 版本号）。

## 4. 子阶段切片

| 切片 | 内容 | 体量 |
|---|---|---|
| **5C-1 控制器骨架** | `fm1_ctrl`（队列/合并/超时/重试/断连丢弃，host 测试）；ADR-014 双模式调度；console `SYNC STATS`；传输接口接到 `fm1_session` 的 get/set | M |
| **5C-2 设备快照** | `fm1_state`：初载、push 应用、LIVE 轮询、TRACK_MIX；AppState.device 快照；console `SYNC SNAP`/`SYNC LIVE` | L |
| **5C-3 执行端切换** | `state_apply` 分派；Sound/Mixer/Device 页直驱 FM-1（含模式切换提示与断线恢复）；console `SYNC MODE`；`sync.sh` 骨架 | L |
| **5C-4 收口** | 同步场景清单（编辑下发/push 上行/超时重试/断连恢复/切换模式）、前后截屏 diff、全矩阵、收口 | M |

Now/Late 与 SEND 随 5D 的音序页落地；`CMD_*` → 协议请求的映射表在 5C-3 定稿（本阶段覆盖参数/全局/选轨/mute/solo/引擎/预置；步进与音序命令留 5D）。

## 5. 验证

- host：`fm1_ctrl` 队列语义（保序、合并、超时重试上限、断连清空、上限 16384）；`fm1_state` 的 push 应用纯函数。
- **写 FM-1 前先捕获**（硬规则，自 5C-1 的参数丢失事故起）：凡向 FM-1 写入的设备核对（`FM1 SET`、`SYNC ENQUE`、`sync.sh`、一次性脚本），第一条写之前对将要触碰的每个 `scope/id`（scope 0 还要记下 FM-1 当前选中轨/引擎/预置）逐项 `FM1 GET` 并落盘到 `build/verify/fm1-orig-<时间戳>.txt`、随证据晋升；收尾 `FM1 SET` 还原并逐项 `GET` 核对；脚本崩溃后先按该文件还原再允许任何重跑；转录文件名带时间戳、只增不改。
- 设备（FM-1 已接）：`sync.sh` —— Tab5 编辑下发后 `FM1 GET` 读回一致；FM-1 旋钮改动 → `SYNC SNAP` 变化；断连→重连→初载恢复；模式切换前后 `ENG SNAP`/`LIVEHASH` 符合 §3.3；队列统计（入队/合并/超时/丢弃）。
- 人眼（外部）：Tab5 操作 → FM-1 屏幕变化；FM-1 操作 → Tab5 截屏变化。

## 6. 评估项（留给 5C-3 定）

- Sloop Go 的 App 侧 4 个 LFO：联动模式下是否在 Tab5 侧算好经队列写出。倾向**不做**（FM-1 引擎自带 LFO 参数；App 侧 LFO 是手机版补足），登记为延迟项而非实现。
- 乐观更新与 push 的冲突策略：以设备真值覆盖乐观值（简单、与 Sloop Go 一致）。

## 7. 裁决（auto 模式）与「若错代价」

| 裁决 | 理由 | 若错代价 |
|---|---|---|
| 控制器内核做成无 FreeRTOS 依赖的纯 C + 注入传输 | 队列语义可在 host 上穷举测试 | 多一层接口 |
| 超时重试上限 N=2、切换型请求不重发 | 与 Sloop Go「切换型只发一次」一致 | 改一个常量 |
| 断线时**保持**联动模式并提示，而非自动切回独立 | 符合 §5.4「不自动切换」；避免断线瞬间本地引擎突然出声 | 用户需手动切回 |
| App 侧 LFO 倾向不做 | 见 §6 | 需要时在 5C-3 追加 |

## 8. 留给后续 spec/实施者决定

- 合并窗口大小与「依赖」的精确定义（同一轨的 SET 与 SELECT_TRACK 之间是否保序）。
- LIVE 轮询的调度位置（会话任务 vs 独立定时器）与 8Hz 对 USB 带宽/PING 保活的影响。
- 模式切换的键盘组合；Device 页的切换按钮几何。
- `CMD_*` → 请求映射表的完整形式与未覆盖命令的拒绝策略。
