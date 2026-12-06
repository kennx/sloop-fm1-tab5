# 阶段 5D-2 设计：Live 页 + LIVE op 1–12 + 原始 MIDI 演奏 + 退役 TRANSPORT/PLAY

> 上游蓝本：Sloop Go 1.8.0 `LiveScreen.kt`（258 行，**无截图**，版式只能照源码）与 `DeviceController.kt`；协议权威 = 上游 `web/EDITOR_PROTOCOL.md` v12 LIVE + `firmware/src/editor_live.c` / `ui_layers.c` / `seq.c`。整理日期：2026-12-06（只读侦察产出）。
> 总设计：`docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md` §3.1 切片表；5D-1b 已完成并合入 dev（47bfe92）。

## 1. 目标与非目标

**目标**：
1. 新页 `page_live`（页名 `live`）：工具条（PLAY/STOP、BPM·tap tempo、MST 滑条、CPU）+ 混音卡（T1..T4 + PERF：STU、DST/CHO/DLY/REV 按住推满、MUTE/SOLO、FILL / NEXT BAR / REV·ECHO THROW）+ 27 个 punch-in 垫（LOOP/GLITCH/FILTER/MOD 四组）。LOCAL 与 COMPANION 两模式等价（本地能力缺口见 §4）。
2. LIVE op 1–12 全部有映射（op 6 ROLL / op 7 ERASE / op 12 鼓 TUNE·DECAY 只有映射与 host 测试，**不做 UI**——上游 Live 也没有）；原始 USB-MIDI 音符发送（键盘演奏 + 录音录入），**不走 SysEx**。
3. TRANSPORT 的 pattern 工具（ROT / LEN×2÷2 / UNDO / REDO）并入 Sequencer 控制条；CLEAR 已在；REC 配置归置 TOOLS（规格 §4 裁决）；**退役 TRANSPORT 与 PLAY 页**。
4. DI-105：先拆 `page_seq.c`（对话框 + EDIT 层工具），再往上加东西。

**非目标**：pattern 库 / clip 拖放（5E）、Recorder/UAC1（5E）、壳与 ⋮ 菜单（5F）；ROLL/ERASE 的 UI、鼓 MUTE mode、可视化（DI-45/46/47/51）；通道 / DR MAP 配置读取（DI 登记）；固件更新帧（禁止）。

## 2. 上游事实（决定行为的要点）

- **工具条**：BPM 文本 = tap tempo（LIVE op 2 GLO 键 15）；MST：`master == 0` ⇒ `MST KNOB`，否则 `MST <master-1>`，点标签 = op 11 值 127（交还实体 MASTER 旋钮），滑条 160dp、按下/拖动 = op 11 值 `floor(x×126)`；CPU > 85 才变错误色。上游 PLAY 在全局头部（Tab5 无全局头部 ⇒ 工具条加 PLAY/STOP）。
- **混音卡**：5 列等宽（T1..T4 + PERF），每列 7 行；STU = 按住快照并写 `(46,16) (48,127) (45,2)`、松开还原；DST/CHO/DLY/REV = 按住先把原值读存、写描述符最大值、松开还原（合成轨 TRACK_PARAM 33/34/35/36；鼓轨只有 REV/DLY，走全局 26/32，DST/CHO 为空位）；MUTE/SOLO = 点按（op 2 GLO 键 0..3 / 4..7 的 down+up 对）；PERF：FILL（按住，键 8）、FILL NEXT BAR（点按，键 9）、REV THROW（op 10 bits 1）、ECHO THROW（bits 2）。
- **27 垫**：全部瞬时（op 3 `effect, on`），颜色仅本地按压反馈（不读 `live.punch`）；分组 LOOP（绿 `1ECC70`）/ GLITCH（橙 `FF621A`）/ FILTER（蓝 `287CFF`）/ MOD（紫 `B07CFF`）；宽于高时两列（左 LOOP+GLITCH、右 FILTER+MOD）。
  - LOOP：`LOOP 4/8/16`、`LOOP 32`、`LOOP 8T`；GLITCH：`STUTTER/REVERSE/STOP/HALF/REWIND/FREEZE`；FILTER：`LOW/HIGH/PHONE/CRUSH/KILL LOW/KILL MID/KILL HIGH`；MOD：`CRUSH/ALIAS/GATE/ECHO/WOBBLE/OCT UP/FLANGER/AUTO-PAN/MONO/FADE OUT`。
- **LIVE op**（`editor_live.c`）：1 PLAY(0 停/1 播/2 按钮)、2 层键（白键号 = 协议键 − 1）、3 punch FX(0..26,on)、4 REC、5 undo/redo(0/1)、6 ROLL(track,noteOrLane,level 0..3,down)、7 ERASE(track,noteOrLane,down)、8 pattern(track,tool 0/1/2,dir)、9 chain(n≤8；0 停；仅播放中且非 arranger)、10 THROW(bits；0 松)、11 master(0..126；127 交还旋钮)、12 鼓(lane,tune+8,decay+4)。切换型一律 NO_RETRY（协议明确；不抄 Sloop Go 的 retries=1 偏差）。
- **原始 MIDI**：`90|ch note vel` / `80|ch note 0`，cable 0、CIN 9/8，走同一个 Felucca USB-MIDI 口；上游默认通道 合成 1/2/3、鼓 10（可配，0 = OFF），未分配通道按 OTHER=SEL/OFF；note-off 按 note-on 时记的轨路由。录音：REC = op 4，播放中即时量化叠录、停止时 arm 后首音起录。
- **Live 状态**：8 Hz（播放）/ 1 Hz（停止）op 0 轮询；op ≠ 0 的回复也带全量 live 状态（`fm1_sync_result` 已接收）。电平表、REC、punch、CPU、throws、master、BPM 现无 UI 读口，需补窄口。
- **Sloop Go 不发送演奏音符**（没有 UI）；这是协议支持、本切片自接的通路。

## 3. 架构

### 3.1 新命令与请求

| EditCmd | 载荷 | COMPANION 请求 | LOCAL |
|---|---|---|---|
| `CMD_LIVE_FX` | a=0..26、v=on | `LIVE op 3 [3,a,v]` | 本地 punch（midi_fx）适配 |
| `CMD_LIVE_THROW` | a=bits 0..3 | `LIVE op 10 [10,bits]` | thr 适配 |
| `CMD_MASTER` | a=0..127 | `LIVE op 11 [11,a]`（127=旋钮） | 本地 master |
| `CMD_LIVE_ROLL` | a=track、b=note/lane、v=level、n=down | `LIVE op 6 [6,a,b,v,n]` | 本地 roll |
| `CMD_LIVE_ERASE` | a=track、b=note/lane、n=down | `LIVE op 7 [7,a,b,n]` | 本地 erase |
| `CMD_DRUM_TUNE` / `CMD_DRUM_DECAY` | a=lane、v=值 | `LIVE op 12 [12,lane,tune+8,decay+4]`（另一项取 live 状态） | 本地鼓声 |
| `CMD_NOTE_ON/OFF`（已有） | a=track、v=note | **原始 MIDI 包**（不再拒绝） | 不变 |
| `CMD_DRUM_HIT`（已有） | a=lane、v=vel | 原始 MIDI 包（鼓通道 + GM 映射） | 不变 |

- `SYNC_REQ_NOTE`（新 kind）：`scope=通道(1..16)`、`id=note`、`value=velocity`、`arg[0]=on/off`；**无回复**（fire-and-forget，不占用会话请求锁）；`NO_RETRY`；队满丢新并计数（`note_dropped` 入 `SYNC STATS`）；断链清空。
- 执行端只做入队（state 锁内不阻塞）；`fm1_ctrl` 工作线程把这类请求翻成 `usb_fm1_send_note()` 原始 4 字节 USB-MIDI 包（cable 0、CIN 9/8），与既有 Bulk OUT 单在飞纪律一致（有 SysEx 在飞则排队）。
- 通道：合成轨 1/2/3、鼓 10；鼓 lane → GM 音高取上游 `drums.c` 的 canonical 表 `36,35,38,39,42,46,44,37,40,43,48,49,51,70,63,56`。通道 / DR MAP 的设备配置不读（DI）。
- 输入层不动（`act_note` 仍发 `CMD_NOTE_ON/OFF`）；LOCAL 路径不变。

### 3.2 页面与页表

- 新页 `APP_PAGE_LIVE = 21`（`APP_STATE_PAGES = 22`；0 PLAY、3 TRANSPORT 留作未注册空位，同 MOD/SCALE/VOICE 先例），页名 `live`。
- 注册页 14 → **13**；组 9 → **8**：`SEQ = {SEQUENCER, LIVE}`，PLAY 组删除。
- 启动页与 ESC 落点 = **SEQUENCER**；主题重建的临时页 PLAY → SEQUENCER；`ensure_stopped` / `seq_play*` / 矩阵的 play/stop 宏改指 LIVE 的 PLAY/STOP。
- est：Live ≤ 16,384（实测校准）；SEQ 组 = SEQ est + LIVE est；有序对全矩阵通过，不扩池。
- Live 页自绘为主（一个全页 overlay + 少量 label），命中模型 + 瞬时垫的 PRESSED/RELEASED 路径（含「按住滑出/离页也要发 up」）。

### 3.3 两模式

- COMPANION：全部经 `state_apply` → `fm1_sync` → 队列；状态以设备 live 回复与 op 0 轮询为准；`MST`/CPU/BPM/mute/solo/fill/throw 直接反映 live 字段。
- LOCAL：同页同命令，本地引擎适配（上游 seq.c/fx.c 与本组件同 TU，可调）；确实没有本地能力的功能在页上标 N/A 并记 DI，不静默拒绝。
- STU / 发送的「按住推满」是普通参数读写（读存 → 写最大 → 松开还原），两模式都走现有参数路径。

## 4. 裁决（auto 模式）

| 裁决 | 理由 | 若错代价 |
|---|---|---|
| 工具条补 PLAY/STOP | 上游在全局头部，Tab5 无全局头部；PLAY 页退役后需要落点 | 工具条多两个钮 |
| 演奏走原始 MIDI、不经 SysEx | 协议明确「notes are not SysEx」；执行端入队是非阻塞的 | 新一条无回复请求通路 |
| 通道/鼓映射取上游默认，不读设备配置 | INFO/TRACK 不含通道；读配置要新协议 | 非默认通道的 FM-1 演奏落空（DI） |
| op 6/7/12 只做映射不做 UI | 上游 Live 无此 UI；不发明控件 | 少两个演奏手势（DI） |
| 垫组色用 Sloop Go 的四组固定色 | 与上游一致；调色板不动 | 与 MONO 调色板不完全统一 |
| 启动页/ESC = SEQUENCER | 规格 §3.6；PLAY 信息已被覆盖 | 用户习惯改动 |
| PLAY 的音符闪现框随页退役（`sloop_ui_flash_note` 邮箱保留） | PLAY 是纯展示页；闪现可后续落到 Live 工具条 | 少一个瞬时反馈 |
| 场景数保持 14（`transport.sh` → `live.sh`）；矩阵 28 → 27（PLAY 1 + TRANSPORT 2 删、LIVE default/playing 增） | 退役与新增相抵 | 无 |
| LOCAL 能力缺口标 N/A + DI | 不为一页大改引擎 | LOCAL 少几个垫 |

## 5. 验证

- host：op 3/6/7/10/11/12 映射字节与 NO_RETRY；原始 MIDI 包编码（cable/CIN/通道/力度）；`SYNC_REQ_NOTE` 的无回复与队满计数；新命令的 LOCAL/COMPANION 分派；页表/组/knob/state 用例。
- 设备（两态）：`live.sh`（工具条、混音卡、27 垫、MUTE/SOLO、FILL/THROW、MST、CPU、PLAY/STOP）；原始 MIDI：COMPANION 下 REC + 播放 + 实体/注入音符 ⇒ FM-1 出现对应步（`FM1 TRACKSTEP` 直读），写前捕获、收尾还原；`seq.sh` 的 pattern 工具并入段；14 场景、矩阵、heap。
- 视觉：Live 页两态截屏（无上游截图可对照，按本规格 §3.2 版式与分组色目检）。
