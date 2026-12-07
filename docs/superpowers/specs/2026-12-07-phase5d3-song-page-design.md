# 阶段 5D-3 设计：Song 页重做（编排编辑器）+ SONG_SET 走 BK + 阶段 5D 收口

> 上游蓝本：Sloop Go 1.8.0 `SongScreen.kt`（255 行）+ `proto/Backup.kt` + `DeviceController.kt` 的 songRead/songWrite；协议权威 = 上游 `web/EDITOR_PROTOCOL.md` BK 段 + `firmware/src/editor.c`（BK 状态机）、`project.c`（PER3 校验与 commit 效果）。整理日期：2026-12-07（只读侦察产出）。
> 重要事实订正：Sloop Go 的 Song 页**只有编排编辑器**——没有 A–D 段落卡、没有 pattern 缩略图、没有播放位置、没有 chain / SONG mode / SONG REC 控件。本页以它为蓝本，同时保留 Tab5 已有的段落捕获 / chain / SONG REC（总设计 §4 裁决：不因为对齐而丢功能）。

## 1. 目标与非目标

**目标**：
1. `page_song` 重做：状态行（SONG|LOOP 模式、播放、当前 entry/bar、chain、REC）+ 段落行（A–D 卡 + STORE/LOAD/ERASE/JUMP）+ SONG / CHAIN / CANCEL / REC 动作 + **编排编辑器**（条目卡：序号、左右移动、删除、2×2 A/B/C/D、BARS 步进、TIMES 步进）+ 控制条（展开步数、总小节、LOOP、ADD、READ、SEND）。
2. `SONG_SET` 在 COMPANION 下走 **BK_GET(1) → 改 48..83 → CRC32 → BK_PUT(1)**；READ/SEND 两模式统一；SEND 后重读。
3. 播放位置（entry/bar）、chain、SONG REC、ready 位图两模式同源。
4. `song.sh` 重写为两模式；nav / soak / matrix / sequence 同步；阶段 5D 收口（全量门禁 + soak 30 min + 终审 + 合回 dev）。

**非目标**：pattern 缩略图（上游没有；读 4 段×4 轨×64 步代价高）；section ERASE 的联动（无协议等价，继续拒绝）；section STORE/LOAD 的无人值守真机验证（沿用 5D-1b 裁决，列操作员）；dev→main；5E/5F。

## 2. 上游事实（决定行为的要点）

- **对象**：BK id 1 = settings（FM-1 上是 88 字节 `persist_t`；84 也合法）。magic `PER3` 在 0..3；编排在 **48..83**：`48=count(1..16)`、`49=loop`、`50..51=保留(写 0)`、`52+2i=scene(0..3)`、`53+2i=bars(1..64)`（i=0..15）。未用条目规范化为 `scene=i%4, bars=4`。
- **读取**：`BK_LIST` 取对象长度 → 顺序 `BK_GET`（≤256 字节/块）→ 校验 magic 与范围。
- **写入**：`BK_PUT begin(op0, id, len u35, crc u35)` → 顺序 `data(op1, id, offset u35, pack7)`（≤256 未打包字节/块）→ `commit(op2, id)`；`abort(op3)` 存在。回复 `(op,id,rc)`：rc 0 OK、1 参数、2 对象/CRC、3 **先停走带**、4 flash、5 begin 缺失/过期。Sloop Go：begin/data 1500ms/1 次重试、**commit 5000ms/不重试**；commit 后再读一次。
- **commit 的效果**：写 flash 后立即把新编排复制进 `arrangement`、置 `sync_reload=1`（⇒ RELOAD push）；播放中或走带有请求且编排有变化 ⇒ rc 3（不写）。对象在 RAM 里 staging、commit 才落盘（不会写半个对象）。
- **编辑器交互**：相邻同 section 同 bars 的条目在 UI 上折叠成一行 + TIMES；SEND 时展开回逐条。条目卡：序号、◀ ▶ 移位、删除、2×2 A/B/C/D、BARS 1..64、TIMES 1..剩余容量（展开后 ≤16）。底部：展开步数、总小节（`Σ bars×times`）、Loop 开关、Add（沿用上一行 bars、section 轮转）、Read、Send（dirty 时 `Send *`）。步进器长按 450ms 后每 90ms 连发。
- **BK_LIST/BK_GET 不触发 RELOAD**；读不影响设备状态。

## 3. 架构

### 3.1 数据流

```
Song 页编辑缓冲 ── SEND ──► state_apply(CMD_SONG_SET)
                              LOCAL: 现有 sloop_store_song_set（RAM + dirty）
                              COMPANION: 执行端 → fm1_state_task_song_request_write(cfg)
                                                 │（异步，state 锁外）
                                                 ▼
                              fm1_state 任务：BK_LIST/GET 全对象 → 校验 → 改 48..83 → CRC32
                                                 → PUT begin/data/commit（失败 best-effort abort）
                                                 → 重读 → song_cfg 生效副本 + rc/忙碌位
页面 READ：LOCAL 重读 AppState.song.config；COMPANION 触发 song refresh（BK_GET）
```

- 执行端只登记（不阻塞）；同一时刻至多一个 outstanding 写；忙碌 ⇒ 拒绝并提示。
- `view` 提供 `sloop_ui_song_config(out)` / `_song_valid()` / `_song_busy()` / `_song_rc()`（两模式同源）；`AppState.song` 的 LOCAL 路径不变。
- CRC32 本地实现（zlib 多项式，查表），不引入依赖。
- commit 请求：`NO_RETRY` + 5s 超时（DI-82 关闭）；begin/data 1.5s；失败时 best-effort `abort`。
- 设备 RELOAD push 后，fm1_state 除既有重载外补一次 song refresh（保持编排副本新鲜）。

### 3.2 页面

- 页 id 11 不变、SONG 组不变；est 实测校准（原 12,288，自绘为主应下降；镜像 knob/inject/soak 同步）。
- 编辑缓冲 + dirty；READ 覆盖缓冲；SEND 成功后重读并清 dirty；SEND 被拒（rc 3 / 忙碌 / 链路）保留缓冲与 dirty。
- 段落区：卡 = stored/empty 高亮；动作 STORE/LOAD/ERASE/JUMP（COMPANION ERASE 拒绝并提示）；CHAIN 采集与提交保留现有交互；SONG / REC / CANCEL 保留。
- 键盘：←/→ 选条目、↑/↓ 选 section、ENTER = LOAD 选中 section（沿用），编辑器控件的键盘可达性不做新增（ADR-006 只改必要行）。

## 4. 裁决（auto 模式）

| 裁决 | 理由 | 若错代价 |
|---|---|---|
| 以 Sloop Go 的编排编辑器为主体，保留 Tab5 段落卡/chain/REC | 侦察订正了 spec 的设想；总设计要求保留既有功能 | 页内容比上游多一屏 |
| 不做 pattern 缩略图 | 上游没有；链路读 1024 步代价高 | 少一个装饰 |
| 两模式统一 READ/SEND 编辑缓冲 | 与 Sloop Go 一致；LOCAL 只是发送目标不同 | 多一个 READ 钮 |
| BK 工作流放 `fm1_state` 任务（异步），执行端只登记 | state 锁内不能阻塞；BK 是多请求会话 | 新一个状态机 |
| commit NO_RETRY + 5s，失败 best-effort abort | 协议与 Sloop Go 口径；DI-82 | 关闭 DI-82 |
| 只改 48..83，其余字节原样写回 | 不碰 palette/panel/灯等设置 | 必须先读全对象 |
| 场景收尾恢复**入口编排**（而不是写默认 A4/B4/C4/D4） | 用户的编排不该被场景覆盖 | 场景多一步捕获 |

## 5. 验证

- host：CRC32 与 48..83 编解码、请求字段/超时/NO_RETRY、失败即 abort、忙碌拒绝、view 读口、执行端接管；`SONG_SET` 的 LOCAL 行为不变。
- 设备（两态）：`song.sh` —— LOCAL 段落/编排/chain/REC 原覆盖迁移；COMPANION：BK 读 ⇒ 编排显示与设备一致；编辑 ⇒ SEND ⇒ `FM1 BKGET 1` 的 48..83 与编辑一致、**对象其余字节与写前逐字节相同**；READ 还原；rc 3（播放中改编排）提示；chain / song mode / REC 往返；收尾恢复入口编排。
- 全量门禁（14 场景 + 矩阵 + heap）+ soak 30 min（无人值守）；视觉对照 `7.png` 的编辑器布局（无段落卡是上游本就如此）。
