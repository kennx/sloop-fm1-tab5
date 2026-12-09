/*
 * sloop-fm1-tab5 — console 通道与 SCR 帧导出（AGENTS.md §5.3）
 *
 * USB-Serial-JTAG REPL（prompt "sloop> "），注册命令：
 *  - SCR：截屏命令。PC 发 "SCR\n" → 固件回 "SCR 1280 720 rgb565 1843200\n" → 1843200 字节
 *    裸帧（小端 rgb565）→ "SCR OK\n"（PC 侧对端 scripts/screenshot.py）。
 *  - KB：Tab5 Keyboard 排障入口（probe 结果/事件计数/解码日志开关）。
 *  - AUD：音频自检入口（AUD TONE 正弦播放，audio_tone.c 后端；AUD VOL [0..100] 与
 *    AUD OUT [speaker|headphone] 是平台设置的音量/输出路由，经 HAL，P4-E Task 3）。
 *  - DISP：DISP BRIGHT [0..100] 背光亮度（经 HAL：钳位 + 立即生效 + NVS 延迟提交）。
 *  - KBD：KBD RGB [off|low|mid|high] 键盘 RGB 档位（白色，经 HAL → tab5_keyboard）。
 *  - SYS：SYS NVS ERASE 删除平台设置三键（诊断；下一次 boot 落默认）；SYS SELFTEST ARM 清
 *    SYSTEM 页 SELFTEST chip 的每 boot 一次标记（R25 诊断注入，让复位后的 chip 重走 worker）。
 *  - ENG：SLOOP 引擎诊断（INFO/SNAP/STEP、SMOKE、同源 SELFTEST、TRACK/PRESET/TRIG、
 *    DESC 描述符投影、PERF、MEM 内部堆水位与 AUDIO ON|OFF 音频流启停，DI-8；POWER 读
 *    INA226（总线/分流电压 + 由原理图分流电阻换算的电流）与芯片温度，power_sensor.c）。
 *    TRACK 换引擎/预置**并载入参数**；PRESET 打印同一「当前 p[] + 引擎 + 预置」的纯写值
 *    向量（71 行 P<id>=<v>，注入侧的机器比对期望，无副作用；冻结态回 `ERR frozen`）；
 *    FREEZE <on|off> 是诊断冻结的手动入口（必须成对，供注入复验冻结拒绝路径）。
 *  - STATE：状态层自检（STATE SNAP：AppState 的页面/焦点/层键/步窗、走带
 *    bpm/playing、seq_status 与引擎真值的选轨/mute/solo，选中轨参数投影 p[]、全局 g[]
 *    的抽样字段，以及每列合成步完整字段与鼓步聚合；与 ENG SNAP 同源）。
 *  - PARAM：参数写诊断注入（阶段 4 P4-A）：PARAM <id> <value> 经状态层
 *    CMD_SET_PARAM 写选中轨（钳位在引擎，回显 applied），PARAM BATCH <id> <value> …
 *    走一次 CMD_SET_PARAM_BATCH；id 在该轨上无描述符时回 PARAM ERR 且不写。
 *    PARAM RAW <id> <value> 跳过 desc 预判直接下发，用于验证引擎「无描述符 id
 *    逐条忽略」的路径（正常 PARAM 在 console 层就拒绝了）。
 *  - UI：切页（UI <mixer|seq|live|sound|sample|dsyn|fm6p|projects|presets|song|system|tools|device>（另：analog/fm6 是 sound 的别名；退役页名与未匹配页名回 `UI ERR page` / `UI ERR not_registered`；PLAY/TRANSPORT 自 5D-2 Task 6 退役，`UI play` / `UI transport` 回 `UI ERR page`））；CLICK <x> <y> 走 LVGL 真实点击路径；SCROLL <x> <y> 滚 Sequencer 页的滚动容器（5D-1b）；无参打印当前页；PAUSE <on|off>
 *    暂停 30ms 页面定时器并禁用触摸 indev 轮询（键盘注入照常，注入脚本用来把换轨与松手压进同一拍）；QUIESCE <on|off>
 *    手动复验诊断期静默；MEM 打印页面注册表/懒建的 LVGL 池水位（每页 est 预算 vs
 *    实测 delta）；WINDOW [<start> <len>] 写步窗（start 16 对齐 0..48、len 1..16，
 *    无参打印当前窗口）；LANE [<0..15>] 读/写 Sequencer 页选中的鼓 lane（页内局部态，
 *    5D-1b 起承接旧 STEP 页；无参打印当前值）；DSYN [KIT <0..3>|LANE <0..15>|PAGE <0..3>|KNOB <0..26> press|drag <dx> <dy>]
 *    读/写 DSYN 页的 kit/lane（状态层 UI 局部态，与页面 chip/垫条共用）、选卡片
 *    （PAGE 0..3）与合成旋钮拖动（5E-3 Task 14）；FORCEFAIL
 *    <page> [on|off] 强制构建失败（验证失败可见性，
 *    ADR-008）：对已建当前页删除控件并立即重建到失败态（注入当场消费，回显
 *    state=failed），对已建非当前页只删除控件回到未建态（回显 state=unbuilt，
 *    注入待命），对未建页挂起到下一次构建；off 只撤销尚未消费的注入，
 *    不重建已失败页。CLICK <x> <y> 是**物理触摸路径**注入（5B-2 终审 C2：临时
 *    pointer indev 喂按下+松手，走 LVGL 命中测试 → CLICKED → 控件回调）；MIXER
 *    LEVEL <k> 读逐轨电平（鼓轨读全局 G_DRLVL）。
 *  - TEXT：共享文本输入模态诊断（5E-1 Task 4）：OPEN/TYPE/OK/CANCEL/STAT，与键盘注入同一
 *    纯模型（字符集/上限/确认/取消）；STAT 逐字 `TEXT active=<0|1> len=<n> text="…"`。
 *  - KEY：键盘注入（KEY <code> <down|up>），与物理键盘同入口
 *    sloop_ui_input_key()；KEY STATS [RESET] 打印注入路径延迟（入口→派发返回，
 *    均值/最大，µs）、输入任务栈余量与诊断期丢弃计数；KEY PANIC 全停（释放已按下
 *    音符、清层键与待切页）。code = tab5_keyboard 事件码（row<<4|col），十进制或 0x。
 *    诊断期静默（UI QUIESCE on / ENG SELFTEST 运行中）KEY 被丢弃并回 "KEY ERR quiesced"。
 *  - TAP：触摸注入 TAP <x> <y>（屏幕绝对坐标，含页签条），经
 *    sloop_ui_input_tap() 按当前页 hit-test 表命中矩形并执行与控件回调相同的
 *    动作函数（EditCmd 层等价，ADR-005）；未命中打印 "TAP miss x,y page=P"，
 *    LVGL 锁超时打印 "TAP ERR lvgl_lock_timeout"，诊断期静默打印
 *    "TAP ERR quiesced"（都返回非零，令牌不同，脚本不得互相误判）。FILE 页
 *    （PROJECTS/PRESETS）回显 "-> FILE <page> slot=k select" 或
 *    "-> FILE <page> slot=k action=save|load|erase status=\"…\""——后者带页面状态行
 *    文本（与屏幕同源），播放中拒绝/鼓轨/NO STORAGE 可被脚本按文本断言。Sequencer 页鼓格
 *    回显 "-> SEQ drum step=<1 起> lane=<1 起> bit=b CMD_DRUM_STEP_WRITE mask=0x…"（5D-1a
 *    Task 3：写的是该步的原始 16 lane 位图；mask/bit 是**写后回读**）。写入被拒
 *    （联动拒绝 / 步不可读 / 诊断冻结等）改回 "-> SEQ drum step=… lane=… ERR <rejected|unavailable|frozen|invalid|…> mask=0x…"，
 *    mask 是未变的真值（不按本地翻转结果伪造）。TRANSPORT 页 5D-2 Task 6 退役后它的
 *    工具回显不再产生；走带/录音在 Live 页回显 "-> LIVE play|stop|…"，pattern 工具在
 *    Sequencer 控制条回显 "-> SEQ …"。
 *    SONG 页（P4-C Task 11）回显 "-> SONG card=B select" / "-> SONG entry=1 select
 *    scene=0 bars=4" / "-> SONG <STORE|LOAD|ERASE|JUMP|SONG|CHAIN|CANCEL|REC|SCENE|
 *    BARS-|…> [section=A] value=<写后回读> status=\"<屏幕状态行>\""（失败另带
 *    "ERR <not_found|blocked|frozen|…>"；空 scene 的 `JUMP C: EMPTY` / `CHAIN: EMPTY`
 *    与 NO STORAGE 都能按文本断言）。
 *  - SEQ：原始鼓步、micro/fill、参数锁、音符跨度与 pattern 工具、录音/鼓演奏诊断
 *    （P4-C，ADR-010）。LOCK SET 的锁满与非法参数分别回 "SEQ ERR full" 与
 *    "SEQ ERR invalid"。`SEQ REC [TOGGLE|CONFIG q t c|FILL HOLD 0|1|FILL NEXT|BUTTON down]`
 *    打印/驱动录音状态机（`SEQ REC` 读即消费一次性 take 结果；FILL HOLD 只写保持电平，
 *    FILL NEXT 是脉冲、只翻转下一小节待命），`SEQ HIT <lane>
 *    [velocity]` 与键盘鼓键同一路径（同一 adapter），`STATE SNAP` 行尾带 rec 投影。
 *    `SEQ SECTION [<A-D> STORE|LOAD|ERASE|REQUEST]`、`SEQ CHAIN [<A-D>…]`、
 *    `SEQ SONG [MODE song|loop|REC]` 与 `SEQ SREC [TOGGLE]` 是 arranger 诊断面
 *    （Task 8）：`SEQ SECTION`/`SEQ SONG`/`SEQ CHAIN` 无参打印 ready/live/dirty/
 *    index/bar/config/chain；STORE 播放中也允许（RAM 捕获 + dirty，flash 由 1s 任务
 *    门限写），LOAD/ERASE 只在停止态，REQUEST 下一小节生效（绝不用 project LOAD 做
 *    播放中切场景）；`SEQ SREC` 打印 srec 状态与最近一次结果（none/no_song/N）。
 *    错误令牌：blocked = 走带中/SONG 播放中/REC IS ON，frozen = 诊断冻结。
 *  - FS：FATFS storage（/storage）与 SD（/sdcard）诊断（5E-1 Task 2）：STAT 两卷容量/剩余/
 *    挂载点；LS 列目录（按名排序）；PUT/DATA/END 分块上传（≤4MB，PSRAM 暂存）；RM 删除。
 *  - STORE：存储/工程诊断（P4-B，ADR-009）。STORE STATS 打印后端与对象状态
 *    （ready/base/span/map/objects/faults/armed）；STORE RAWTEST 对空闲逻辑扇区
 *    0xFB000（分区内 0x64000）做 erase → 写 0x5A 模式 → 校验 → 再 erase
 *    （破坏性）；STORE FAULT <nth> [half] | CLEAR 是 HAL 故障注入入口
 *    （计数只由 erase/prog 递增，arm 期间 read 失败但不计数，Task 8 消费）。
 *    STORE PROJ LIST | SAVE n | LOAD n | ERASE n | HASH n 是工程 A–D 的存读诊断
 *    （与 UI 命令同一套 sloop_store_*）；STORE PROJ SYNTH <fmt1|foreign> 是**测试
 *    专用**的诊断（破坏性：覆盖诊断槽 3）：构造内存工程触发 project_load 的两条
 *    fallback（格式 1 的 preset==0xFF 默认声音 + steps_clear / 未知引擎的
 *    proj_foreign_parts），回读各轨 engine/preset/steps/atk/e0。STORE LIVEHASH 打印
 *    当前引擎状态的捕获 hash（工程往返门禁）。STORE PRESET LIST | SAVE n | LOAD n [track] | ERASE n 是
 *    用户预置 32 槽（upreset.c）的诊断入口：SAVE = 选中轨的声音 → 槽，LOAD 缺省
 *    track = 选中轨；行格式 "PRESET k USED <ENGINE> <NAME>" / "PRESET k EMPTY"，
 *    末尾 "PRESET COUNT used=n total=32"。错误统一回
 *    "STORE ERR <no_storage|playing|empty|invalid|save|drum>"。
 *    STORE STATS 另带自动存档三项（autosave=0|1、autosave_hash、autosave_writes）；
 *    STORE AUTO ON|OFF 是自动存档的诊断开关（默认 ON，测试脚本用：其它场景关掉它，
 *    免得空闲时的一次 flash 擦写干扰断言）。
 *    STORE BANK LIST | PUT n | GET n | LIVE | ERASE n 是 FM6 银行 27 槽
 *    （fm6_bank.c）的诊断入口：PUT = 选中轨的 live patch（fm6_patch 经 fm6_pack）→
 *    槽 n，GET/LIVE 打印 128B packed 记录的 hex；行格式 "B<k> USED|EMPTY" 末尾
 *    "BANK COUNT used=n total=27"；PTCH = 8 + n（< 8 是工厂槽）。播放中 PUT/ERASE 回
 *    "STORE ERR playing"；空槽 GET 回 empty；选中鼓轨时 PUT/LIVE 回 "STORE ERR drum"。
 *    STORE TEST 是设备侧 torn-write 套件（ADR-009 §3；**破坏性**：占用 OBJ_SETTINGS，
 *    快照/恢复该对象的**两个完整 4KB 副本扇区**（提交头 + payload + side record + 擦除态，
 *    逐字节校验；P4-C Task 7 起 settings 有真实写入者，payload-only 的豁免终止）：
 *    六场景全过回 "STORE TEST PASS 6/6"，否则回 "STORE TEST FAIL <name>"。需停走带。
 *    STORE SONG [SET c l s:b…|SAVE|LOAD|INFO] 是 PER3 歌曲顺序的诊断面（Task 7）：
 *    与 Song 页/状态层共用 sloop_store_song_*；SET 只改内存并置 dirty，落盘由 1s 任务的
 *    停止/安静/idle 门限或 SAVE（arrangement_save 同义）完成，INFO 报 flash 对象的
 *    kind/len/side/count（设置对象损坏时 SAVE 回 "STORE ERR invalid" 且不覆盖）。
 *    STORE PROJ FIELDS n 是旧格式/工程字段诊断（spec §6.3）：st_load + proj_import 后
 *    打印固定顺序的 key=value 一行（fmt/sel/bpm/swing/dust/drdly + 4 轨 engine/preset/
 *    P_LEVEL/P_ATK/P_E0/P_E1 + 前 8 步 n:note），**不动引擎/RAM 槽**；空槽回 empty、
 *    对象存在但任何格式都不匹配（截断/损坏）回 invalid。
 *    STORE SETTINGS [INFO|SET <field> <v>|SAVE] 是 settings 生效副本的诊断面（P4-E Task 2）：
 *    INFO 一行报 flash 对象的 kind/len/side + 九个生效字段（palette/lowcut/zoom/lights/
 *    theme_on/reso/rec_tempo/rec_count/rec_quant）+ dirty + theme 名/有效位；SET 直调
 *    sloop_store_settings_set（只改内存 + 应用上游 static + 置 dirty，回显钳位后的写后值）；
 *    SAVE 停止态立即写（与歌曲/DSU 同一次 A/B 提交，播放中回 "STORE ERR playing"）。
 *    落盘的另一条路是 1s 任务的延迟写（settings dirty 与歌曲/段落同一门限）。
 *    STORE RAW BEGIN <len≤3840> | <hex> | END <project> <slot> | ABORT 是分块上传通道
 *    （旧格式 fixture 的唯一入设备通道；一行 ≤240 hex = 120B，受 USJ 驱动 RX 环 256B
 *    约束）：END 以 st_save 原样写入请求的那一个对象（CRC/提交头由 storage.c 生成）；
 *    `END settings 0` 写 OBJ_SETTINGS（现有 side 随新副本保留，随后 settings_reload 生效，
 *    P4-E spec §8.3）。
 *    `STORE RAW SIDE <160 hex>` 单独提交 80B side record（theme/FAVS），payload 不动。
 *    暂存与其它存储操作共用 ⇒ **任何其它 STORE 子命令入口都会 abort 未完成的上传**
 *    （R27；穿插命令后 END 回 invalid，不会把别人的字节写进 flash）。
 *    偏移是上游 flash-map 逻辑偏移，不是芯片绝对地址。
 *  - SMP：采样槽 USR1..USR4（P4-D Task 7，spec §4.5）。SMP INFO 打印槽状态
 *    （"SMP k USED name=… zones=… kb=…" / "SMP k EMPTY"）；BEGIN/DATA/HDR/END 是
 *    scripts/sample_upload.py 的上传对端（DATA 行 ≤120B、槽内绝对偏移 ≥512、逐行连续，
 *    console 攒满 256B 才调 sloop_store_sample_write；END 校验 header/zone/CRC 后提交）；
 *    ERASE 走状态层 CMD_SAMPLE_ERASE（与 SAMPLE 页同一路径）。错误令牌
 *    "SMP ERR <no_storage|playing|frozen|size|header|crc|zones|flash|state>"。
 *  - DSYN：SYN1..SYN4 鼓音色（24 虚拟字段）。INFO 打印当前选择（kit/lane/name/crush/src/
 *    dirty）+ 24 个字段值；GET <kit> <lane> 打印该 lane 的 22B 原始字节；SET/KIT/STORE/
 *    AUDITION 走状态层命令（CMD_DSYN_*，与 DSYN 页同一路径），SET 回显写后回读值。
 *    CRUSH <kit> <0..255> 写 kit 级的 bit-crush/S&H（CMD_DSYN_CRUSH，与 KIT 页同一路径）。
 *    `UI DSYN KIT/LANE/PAGE/KNOB` 与页面的 chip/垫条/卡片/拖动共用同一入口；`TAP` 在
 *    该页回 `-> DSYN kit=.. lane=.. card=..[ knob=..] select` /
 *    `-> DSYN kit=.. lane=.. card=.. knob=.. field=<name> value=<写后回读> status="…"` /
 *    `-> DSYN kit=.. lane=.. action=<STORE|USE|COPY|RESET|NAME|LANE|FROM> … status="…"`
 *    （5E-3 Task 14）。
 *  - FM6P：选中轨（或显式 track）的 155B live patch。INFO 打印 slot/engine_ok/名字/ALG
 *    与 P_E0 宏；GET 打印 155B hex；SET 走 CMD_FM6_SET（非 FM6 轨 → locked）；ALG
 *    <track> <0..32>：0 = PAT（只清 P_E0，patch ALG 不动），1..32 = patch ALG = value-1
 *    并在同一次引擎锁内清 P_E0（写完立即听得到）。`UI FM6P OP/PAGE` 是 FM6P 页的
 *    两个页内选择器（算子 OP1..OP6 / 字段页 EG..LFO）；`TAP` 在该页回
 *    `-> FM6P op=.. page=.. select` / `-> FM6P <field> value=<写后回读> status="…"` /
 *    `-> FM6P BANK slot=k select` / `-> FM6P SAVE status="…"`（P4-D Task 10）。
 *    STATE SNAP 行尾追加 dsyn_kit/dsyn_lane/dsyn_dirty 与 fm6p_slot/fm6p_engine_ok。
 *  - P4-E Task 4：STATE SNAP 行尾再追加平台设置 sys_bright/sys_vol/sys_out 与 settings
 *    投影 set_palette/set_lowcut/set_zoom/set_lights/set_theme（theme_on）/set_reso/
 *    set_dirty，末尾 set_nvs（= HAL 的 nvs_dirty；停止过静默窗口后归 0）。
 *  - SYNC：FM-1 同步请求队列诊断（5C-1 Task 2，fm1_ctrl 工作壳）。STATS 打印内核计数与当前
 *    队列长度（不发帧）；ENQUE <scope> <id> <v> 入队一条 SET（改的是 **FM-1** 的状态，value 范围同
 *    FM1 SET，id 限 0..127）；FLUSH 清空（含在飞项，计 dropped）；HOLD <on|off> 暂停/恢复工作壳
 *    取项（在飞的那条照常完成）。工作壳未启动一律回 "SYNC ERR not_started"。
 *    5C-2 Task 3 追加（设备快照 fm1_state 工作壳，对 FM-1 只读）：SNAP 打印快照头（valid/stale/reload/
 *    version、INFO 维数、初载成败与失败步）+ 每轨 engine/preset/level/mute 与 5 个抽样参数 + 5 个抽样
 *    全局 + push 计数；LIVE 打印人眼相关的 LIVE 字段；LOAD 在控制台任务里同步重做一次初载并打印
 *    `SYNC LOAD ok` 或 `SYNC LOAD ERR <why> step=<step>`；RELOAD 清 need_reload 标记。`FM1 TRACKMIX <k>`
 *    是 TRACK_MIX 的只读诊断（只发 track，不发 level/mute）。
 *    5D-0 Task 5 追加（只读、不发帧；数据取自 fm1_state 的步数据区——设备选中轨的 64 步 + micro / fill / 锁表）：
 *    STEPS [idx] 摘要（valid / current / track / 计数 / 最近整轨装载耗时 / 非空步数与首末下标）+ 抽样步
 *    （步 0 与第一个非空步；带 idx 只打该步）；LOCKS 整张锁表；MICRO / FILL 整轨 64 个值；SNAP 首行追加
 *    steps_valid / steps_track；STATS 等队列统计行尾追加 results_ok / results_fail（回执回灌计数，DI-80）。
 *
 * 帧导出几何（与 display.c 的横屏组装互逆）：
 * DPI 帧缓冲物理为竖扫 720×1280（BSP_LCD_H/V_RES），LVGL 以
 * LV_DISPLAY_ROTATION_90 软旋转把横屏 1280×720 内容写入，映射为
 * FB(px = y, py = SCR_W-1-x)（lv_draw_utils.c rotate90_rgb565 与
 * esp_lvgl_port lvgl_port_rotate_area 的逆推）。SCR 按同一几何反向取出，
 * 保证导出帧与屏幕所见一致（Task 4 像素探针以此判定旋转手性）。
 */
#include "console.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "bsp/m5stack_tab5.h"
#include "audio_tone.h"
#include "display.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_attr.h"
#include "esp_console.h"
#include "esp_err.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "math.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "power_sensor.h"
#include "sloop_core.h"
#include "sloop_fs.h"
#include "sloop_hal.h"
#include "sloop_media.h"
#include "sloop_patterns.h"
#include "sloop_sample.h"
#include "sloop_state.h"
#include "sloop_seq.h"
#include "sloop_store.h"
#include "sloop_ui.h"
#include "tab5_keyboard.h"
#include "fm1_ctrl_task.h"
#include "fm1_session.h"
#include "fm1_state_task.h"
#include "app_audio.h"
#include "sloop_rec.h"
#include "usb_fm1.h"

static const char *TAG = "sloop_console";

/* SCR 导出帧：横屏逻辑分辨率（AGENTS §5.3 头行字段） */
#define SCR_W (1280)
#define SCR_H (720)
#define SCR_FRAME_BYTES (SCR_W * SCR_H * 2)  /* rgb565，2 字节/像素 */
#define SCR_TX_CHUNK (16384)                 /* 分块写出粒度 */

/* 旋转方向修正点（唯一，Task 4 探针若判反只改 scr_rotate_copy 一处下标） */
static void scr_rotate_copy(const uint16_t *fb, uint16_t *out)
{
    for (int32_t y = 0; y < SCR_H; y++) {
        for (int32_t x = 0; x < SCR_W; x++) {
            /* ROTATION_90 几何：px = y、py = SCR_W-1-x；
             * 若需翻转为 ROTATION_270 几何，改为
             * fb[x * BSP_LCD_H_RES + (BSP_LCD_V_RES - 1 - y)] */
            out[y * SCR_W + x] = fb[(SCR_W - 1 - x) * BSP_LCD_H_RES + y];
        }
    }
}

static int scr_command(int argc, char **argv)
{
    esp_lcd_panel_handle_t panel = app_display_panel();
    if (panel == NULL) {
        printf("SCR ERR display_panel_not_ready\n");
        return 1;
    }

    uint16_t *buf = heap_caps_malloc(SCR_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        printf("SCR ERR spiram_malloc_failed\n");
        return 1;
    }

    if (!bsp_display_lock(5000)) {       /* 有限等待：LVGL 任务僵死时不吊死 console 通道 */
        heap_caps_free(buf);
        printf("SCR ERR lvgl_lock_timeout\n");
        return 1;
    }
    /* 动画页（Recorder 分析器、LIVE 表）在 SCR 的 16s 传输期间持续重绘，会让
     * 帧拷贝撞上未完成的 flush（实测 recorder 页撕裂/整帧失败）。诊断期静默
     * 只停定时器/输入、不销毁对象；拷贝前先静默并在传完后恢复。锁是递归的。 */
    const bool scr_render_paused = sloop_ui_render_pause(true);
    vTaskDelay(pdMS_TO_TICKS(40));       /* ≥2 帧，等潜在 flush 收尾 */
    void *fb = NULL;
    esp_err_t ret = esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &fb);
    if (ret != ESP_OK || fb == NULL) {
        if (scr_render_paused) (void)sloop_ui_render_pause(false);
        bsp_display_unlock();
        heap_caps_free(buf);
        printf("SCR ERR get_frame_buffer_failed\n");
        return 1;
    }
    scr_rotate_copy((const uint16_t *)fb, buf);
    bsp_display_unlock();                /* 不长时间锁屏，传输在锁外进行 */

    ESP_LOGI(TAG, "SCR: 传输前 PSRAM 剩余 %u 字节",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    /* 二进制阶段静默日志（防日志字节混入帧流/尾标记前），并临时把
     * USB-Serial-JTAG TX 行尾改为 LF-only——默认 CRLF 模式会把帧内
     * 0x0A 字节翻写为 0x0D 0x0A，破坏字节流（usb_serial_jtag_vfs.c
     * usb_serial_jtag_write 的换行翻译）。 */
    esp_log_level_set("*", ESP_LOG_NONE);
    usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_LF);
    printf("SCR %d %d rgb565 %d\n", SCR_W, SCR_H, SCR_FRAME_BYTES);
    /* 分块写出并在块间 vTaskDelay 让出 CPU：整段一次性 fwrite 会让 REPL 任务
     * 连续占核超过任务看门狗 5s 阈值（CONFIG_ESP_TASK_WDT_TIMEOUT_S，默认
     * 监视 IDLE0/1），看门狗经 esp_rom_printf 打印的寄存器转储绕过日志
     * 静默混入帧流，破坏协议字节流。off 为字节偏移，buf 须按字节步进。 */
    bool ok = true;
    for (size_t off = 0; off < SCR_FRAME_BYTES && ok; off += SCR_TX_CHUNK) {
        size_t n = SCR_FRAME_BYTES - off;
        if (n > SCR_TX_CHUNK) {
            n = SCR_TX_CHUNK;
        }
        ok = fwrite((uint8_t *)buf + off, 1, n, stdout) == n;
        vTaskDelay(1);
    }
    ok = ok && fflush(stdout) == 0;
    /* 尾标记在 LF 模式下打印（线上严格为 "SCR OK\n"，AGENTS §5.3），且须
     * 紧跟帧数据；CRLF 行尾与日志级别的恢复放在其后 */
    printf(ok ? "SCR OK\n" : "SCR ERR stdout_write\n");
    usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
    esp_log_level_set("*", CONFIG_LOG_DEFAULT_LEVEL);
    if (scr_render_paused) (void)sloop_ui_render_pause(false);

    heap_caps_free(buf);
    ESP_LOGI(TAG, "SCR: 传输完成，PSRAM 剩余 %u 字节",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return ok ? 0 : 1;
}

/* KB 排障入口：无参打印 probe 结果与事件计数；ON/OFF 开关解码日志 */
static int kb_command(int argc, char **argv)
{
    if (argc >= 2) {
        if (strcasecmp(argv[1], "on") == 0) {
            tab5_kb_set_log(true);
            printf("KB 解码日志 ON\n");
            return 0;
        }
        if (strcasecmp(argv[1], "off") == 0) {
            tab5_kb_set_log(false);
            printf("KB 解码日志 OFF\n");
            return 0;
        }
        printf("用法: KB [ON|OFF]\n");
        return 1;
    }

    bool present = tab5_keyboard_probe();
    tab5_kb_stats_t st;
    tab5_kb_get_stats(&st);
    printf("KB probe: %s (0x%02X @ G%d/G%d, INT=G%d)\n", present ? "OK" : "NOT FOUND",
           TAB5_KB_I2C_ADDR, TAB5_KB_I2C_SDA_GPIO, TAB5_KB_I2C_SCL_GPIO, TAB5_KB_INT_GPIO);
    if (present) {
        printf("KB fw: 0x%02X, events down=%u up=%u dropped=%u pending=%d, INT=%d\n",
               st.fw_version, (unsigned)st.down_count, (unsigned)st.up_count,
               (unsigned)st.dropped, st.pending, st.int_level);
    }
    return 0;
}

/* 平台设置诊断（P4-E Task 3，spec §9）：读写一律经 HAL（钳位 + 副作用立即 + NVS 延迟
 * 提交），回显 applied= 为钳位后的 RAM 值。数值令牌接受任意整数（越界由 HAL 钳位，
 * 口径同 PARAM），非整数令牌回 ERR invalid；HAL 调用失败回 ERR error。 */
static bool parse_u8_clamped(const char *text, uint8_t *value)
{
    char *end = NULL;
    long v = strtol(text, &end, 10);
    if (end == text || *end != '\0') return false;
    if (v < 0) v = 0;
    if (v > UINT8_MAX) v = UINT8_MAX;
    *value = (uint8_t)v;
    return true;
}

static int disp_command(int argc, char **argv)
{
    if (argc == 2 && strcasecmp(argv[1], "bright") == 0) {
        printf("DISP BRIGHT applied=%u\n", (unsigned)sloop_hal_settings_bright());
        return 0;
    }
    uint8_t v;
    if (argc == 3 && strcasecmp(argv[1], "bright") == 0 && parse_u8_clamped(argv[2], &v)) {
        if (sloop_hal_settings_set_bright(v) == ESP_OK) {
            printf("DISP BRIGHT applied=%u\n", (unsigned)sloop_hal_settings_bright());
            return 0;
        }
        printf("DISP BRIGHT ERR error\n");
        return 1;
    }
    printf("DISP BRIGHT ERR invalid\n用法: DISP BRIGHT [0..100]\n");
    return 1;
}

static const char FM1_USAGE[] = "用法: FM1 STATUS|INFO|GET <scope> <id>|SET <scope> <id> <v>"
                               "|WATCH <0|1|3>|PING|EVENTS [CLEAR]|TRACKMIX <track>|TRACKDUMP <track>"
                               "|BKGET <obj> [off] [count]|FM6GET <target 0..2> <index>|UAC INFO|UAC READ <ms>";

/* 未知子命令 / 参数个数或范围不对：回 invalid 且不发帧 */
static int fm1_invalid(void)
{
    printf("FM1 ERR invalid\n%s\n", FM1_USAGE);
    return 1;
}

/* FM1 子命令（5A Task 5，事务层 fm1_session）：STATUS 只读、不发帧，行尾带 INFO 缓存里的版本串与
 * need_upgrade（版本政策，fm1_session_need_upgrade）；INFO/GET/SET/WATCH/PING 是一问一答（默认超时
 * 400ms），EVENTS 读推送/超时/杂帧计数。 */
static bool seq_int(const char *text, int32_t min, int32_t max, int32_t *value);
static int fm1_fail(const char *sub, esp_err_t err);

/* 一步的线上字段（FM1 DRUMSTEP / TRACKSTEP / STEPDUMP 共用；调用方先打前缀）*/
static void fm1_print_drum_step(const edp_drum_step_t *st)
{
    printf("idx=%u on=0x%04X lvl=", (unsigned)st->idx, (unsigned)st->on);
    for (unsigned l = 0; l < 16; l++) printf("%s%u", l ? "," : "", (unsigned)edp_drum_lvl(st, l));
    printf(" rat=");
    for (unsigned l = 0; l < 16; l++) printf("%s%u", l ? "," : "", (unsigned)edp_drum_rat(st, l));
    printf("\n");
}

static void fm1_print_synth_step(const edp_step_t *st)
{
    printf("idx=%u n=%u note=%u,%u,%u,%u time=%u flags=%u vel=%u lvl=", (unsigned)st->idx, (unsigned)st->n,
           (unsigned)st->note[0], (unsigned)st->note[1], (unsigned)st->note[2], (unsigned)st->note[3],
           (unsigned)st->time, (unsigned)st->flags, (unsigned)st->vel);
    for (unsigned k = 0; k < 4; k++) printf("%s%u", k ? "," : "", (unsigned)((st->lvl >> (2u * k)) & 3u));
    printf(" rat=");
    for (unsigned k = 0; k < 4; k++) printf("%s%u", k ? "," : "", (unsigned)((st->rat >> (2u * k)) & 3u));
    printf("\n");
}

/* FM1 STEPDUMP <track>（5D-1a；只读）：轨 track 的 64 步（合成轨 TRACK_STEP 读 / 鼓轨 DRUM_STEP 读）+ MICRO_GET /
 * FILL_GET / LOCK_GET，逐条原始回显——写 FM-1 步数据前的捕获与事后核对的直接读数（`SYNC STEPS` 读的是 Tab5
 * 侧的步数据区副本）。约 67 次请求（≈0.1 s）。任一请求失败即停（FM1 STEPDUMP ERR …）。*/
static int fm1_stepdump_command(int argc, char **argv, int32_t timeout)
{
    int32_t track;
    esp_err_t err;

    if (argc != 3 || !seq_int(argv[2], 0, EDP_NTRK - 1, &track)) return fm1_invalid();
    const bool drum = track == (int32_t)FM1_STATE_TRK_DRUM;
    printf("FM1 STEPDUMP track=%ld kind=%s\n", (long)track, drum ? "drum" : "synth");
    for (uint8_t i = 0; i < EDP_NSTEP_MAX; i++) {
        if (drum) {
            edp_drum_step_t st;
            err = fm1_session_drum_step_get(i, &st, timeout);
            if (err != ESP_OK) return fm1_fail("STEPDUMP", err);
            printf("FM1 STEPDUMP track=%ld ", (long)track);
            fm1_print_drum_step(&st);
        } else {
            edp_step_t st;
            err = fm1_session_track_step_get((uint8_t)track, i, &st, timeout);
            if (err != ESP_OK) return fm1_fail("STEPDUMP", err);
            printf("FM1 STEPDUMP track=%ld ", (long)track);
            fm1_print_synth_step(&st);
        }
    }
    edp_micro_t micro;
    edp_fill_t fill;
    edp_lock_t locks;
    err = fm1_session_micro_get((uint8_t)track, &micro, timeout);
    if (err != ESP_OK) return fm1_fail("STEPDUMP", err);
    printf("FM1 STEPDUMP track=%ld micro=", (long)track);
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) printf("%s%d", i ? "," : "", micro.all[i]);
    printf("\n");
    err = fm1_session_fill_get((uint8_t)track, &fill, timeout);
    if (err != ESP_OK) return fm1_fail("STEPDUMP", err);
    printf("FM1 STEPDUMP track=%ld fill=", (long)track);
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) printf("%s%u", i ? "," : "", (unsigned)edp_fill_cond(&fill, i));
    printf("\n");
    err = fm1_session_lock_get((uint8_t)track, &locks, timeout);
    if (err != ESP_OK) return fm1_fail("STEPDUMP", err);
    printf("FM1 STEPDUMP track=%ld locks n=%u\n", (long)track, (unsigned)locks.n);
    for (unsigned i = 0; i < locks.n && i < EDP_NLOCK_MAX; i++) {
        printf("FM1 STEPDUMP track=%ld lock %u step=%u param=%u val=%d\n", (long)track, i,
               (unsigned)locks.lock[i].step, (unsigned)locks.lock[i].param, locks.lock[i].val);
    }
    printf("FM1 STEPDUMP track=%ld ok\n", (long)track);
    return 0;
}

/* 请求类子命令的失败出口：会话没起来 no_host；链路不在 no_link；超时 timeout；发送失败或
 * 回复内容不符 bad_reply。ESP_ERR_INVALID_ARG：id 超出协议的 7 位编码（128..199），同参数错误 */
static int fm1_fail(const char *sub, esp_err_t err)
{
    if (err == ESP_ERR_INVALID_ARG) return fm1_invalid();
    const char *why = err == ESP_ERR_NOT_ALLOWED ? "no_host"
                    : err == ESP_ERR_INVALID_STATE ? "no_link"
                    : err == ESP_ERR_TIMEOUT ? "timeout" : "bad_reply";
    printf("FM1 %s ERR %s\n", sub, why);
    return 1;
}

static int fm1_bkget_command(int argc, char **argv)
{
    edp_bk_t list, got;
    const edp_bk_obj_t *object = NULL;
    int32_t id, off = 0, count = -1;
    esp_err_t err;

    if (argc < 3 || argc > 5 || !seq_int(argv[2], 0, 127, &id) ||
        (argc >= 4 && !seq_int(argv[3], 0, 0x1FFFFF, &off)) ||
        (argc == 5 && !seq_int(argv[4], 1, EDP_BK_CHUNK_MAX, &count))) {
        return fm1_invalid();
    }
    /* BK_LIST 会重置设备的备份暂存（上游 editor.c 的 ed_bk_put=0）：与编排 BK 会话并发会把
     * 在飞的写变成 rc 5。诊断读数只在会话空闲时允许（FM1 BKGET 被脚本当只读真值口）。 */
    if (fm1_state_task_song_busy()) {
        printf("FM1 BKGET ERR busy\n");
        return 1;
    }
    err = fm1_session_bk_list(&list, pdMS_TO_TICKS(5000));
    if (err != ESP_OK) return fm1_fail("BKGET", err);
    if (list.list.rc != 0) {
        printf("FM1 BKGET ERR rc=%u\n", (unsigned)list.list.rc);
        return 1;
    }
    for (uint8_t i = 0; i < list.list.count; i++) {
        if (list.list.obj[i].id == (uint8_t)id) object = &list.list.obj[i];
    }
    if (object == NULL || (uint32_t)off >= object->len) {
        printf("FM1 BKGET ERR object=%ld off=%ld\n", (long)id, (long)off);
        return 1;
    }
    if (count < 0) count = (int32_t)(object->len - (uint32_t)off > EDP_BK_CHUNK_MAX ? EDP_BK_CHUNK_MAX
                                                                                    : object->len - (uint32_t)off);
    if ((uint32_t)count > object->len - (uint32_t)off) return fm1_invalid();
    err = fm1_session_bk_get((uint8_t)id, (uint32_t)off, (uint16_t)count, &got, pdMS_TO_TICKS(1500));
    if (err != ESP_OK) return fm1_fail("BKGET", err);
    printf("FM1 BKGET obj=%ld off=%ld count=%ld rc=%u data=", (long)id, (long)off, (long)count,
           (unsigned)got.get.rc);
    if (got.get.rc == 0) {
        for (size_t i = 0; i < got.get.data_len; i++) printf("%02X", got.get.data[i]);
    } else {
        printf("-");
    }
    printf("\n");
    return got.get.rc == 0 ? 0 : 1;
}

static const char *rec_uac_err_name(sloop_rec_uac_err_t err)
{
    switch (err) {
    case SLOOP_REC_UAC_ERR_NO_DEV: return "no_dev";
    case SLOOP_REC_UAC_ERR_OPEN: return "open";
    case SLOOP_REC_UAC_ERR_ALT: return "alt";
    case SLOOP_REC_UAC_ERR_START: return "start";
    case SLOOP_REC_UAC_ERR_READ: return "read";
    default: return "read";
    }
}

/* FM1 UAC INFO|READ <ms>（5E-1 Task 5 首验；5E-6 Task 28 转调 sloop_rec，回显格式不变）：
 * INFO 枚举 alt（常驻流已开则用现句柄，否则临时 open/close）；READ 对常驻采集流取 ms 窗口的
 * 累计差（不另开第二条 UAC 流）。失败令牌固定 no_dev|open|alt|start|read。 */
static int fm1_uac_command(int argc, char **argv)
{
    if (argc == 3 && strcasecmp(argv[2], "info") == 0) {
        sloop_rec_uac_info_t info;
        sloop_rec_uac_err_t err = sloop_rec_uac_info(&info);
        if (err != SLOOP_REC_UAC_OK) {
            printf("FM1 UAC ERR %s\n", rec_uac_err_name(err));
            return 1;
        }
        for (uint8_t i = 0; i < info.n_alt; i++) {
            const sloop_rec_uac_alt_t *a = &info.alt[i];
            printf("FM1 UAC alt=%u rate=%" PRIu32 " ch=%u bits=%u subframe=%u format=%u ", (unsigned)a->alt,
                   a->rate, (unsigned)a->channels, (unsigned)a->bits, (unsigned)a->subframe,
                   (unsigned)a->format);
            if (a->freq_type != 0) {
                printf("freqs=");
                for (uint32_t k = 0; k < a->freq_type && k < SLOOP_REC_UAC_ALT_MAX; k++) {
                    printf("%s%" PRIu32, k ? "," : "", a->freq[k]);
                }
            } else {
                printf("freq=%" PRIu32 "..%" PRIu32, a->freq_lo, a->freq_hi);
            }
            printf("\n");
        }
        printf("FM1 UAC iface=%u alts=%u pick_alt=%u rate=%" PRIu32 " ch=%u bits=%u\n", (unsigned)info.iface,
               (unsigned)info.alts, (unsigned)info.pick_alt, info.rate, (unsigned)info.channels,
               (unsigned)info.bits);
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[2], "read") == 0) {
        int32_t ms = 0;
        if (!seq_int(argv[3], 1, 60000, &ms)) {
            printf("FM1 UAC ERR invalid\n");
            return 1;
        }
        sloop_rec_uac_diag_t st;
        sloop_rec_uac_err_t err = sloop_rec_uac_read((uint32_t)ms, &st);
        if (err != SLOOP_REC_UAC_OK) {
            printf("FM1 UAC ERR %s\n", rec_uac_err_name(err));
            return 1;
        }
        printf("FM1 UAC read frames=%" PRIu32 " bytes=%" PRIu32 " peak=%" PRIu32 " under=%" PRIu32
               " over=%" PRIu32 "\n",
               st.frames, st.bytes, st.peak, st.under, st.over);
        return 0;
    }
    return fm1_invalid();
}

static int fm1_command(int argc, char **argv)
{
    const TickType_t timeout = pdMS_TO_TICKS(400);

    if (argc >= 3 && strcasecmp(argv[1], "uac") == 0) return fm1_uac_command(argc, argv);
    if (argc >= 3 && strcasecmp(argv[1], "bkget") == 0) return fm1_bkget_command(argc, argv);
    if (argc == 2 && strcasecmp(argv[1], "status") == 0) {
        usb_fm1_status_t st;
        usb_fm1_get_status(&st);
        if (!st.host_ok) {
            printf("FM1 STATUS ERR no_host\n");
            return 1;
        }
        printf("FM1 STATUS link=%s vid=0x%04X pid=0x%04X product=%s rx=%u tx=%u drops=%u open_fail=%u",
               st.link ? "ready" : "none", st.vid, st.pid, st.product[0] ? st.product : "-",
               (unsigned)st.rx_frames, (unsigned)st.tx_frames, (unsigned)st.rx_drops,
               (unsigned)st.open_fail);
        if (st.link) {
            printf(" midi_if=%u ep_in=0x%02X ep_out=0x%02X", st.midi_interface, st.ep_in, st.ep_out);
        }
        fm1_info_t info;
        fm1_session_stats_t ss;
        fm1_session_info_cached(&info);
        fm1_session_stats(&ss);
        printf(" watch=%u info=%s proto=", (unsigned)ss.watch_val, info.valid ? "yes" : "no");
        /* 版本政策（spec §6 5A）：INFO 读出的版本如实显示；不在支持范围 ⇒ need_upgrade=1 */
        if (info.valid) {
            printf("%u version=\"%s\" need_upgrade=%d\n", (unsigned)info.proto, info.version,
                   fm1_session_need_upgrade(info.version, info.proto) ? 1 : 0);
        } else {
            printf("- version=- need_upgrade=0\n");
        }
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "info") == 0) {
        fm1_info_t info;
        esp_err_t err = fm1_session_info(&info, timeout);
        if (err != ESP_OK) return fm1_fail("INFO", err);
        printf("FM1 INFO version=\"%s\" nengines=%u p_count=%u g_count=%u nstep=%u pe0=%u ntrk=%u proto=%u engines=",
               info.version, (unsigned)info.nengines, (unsigned)info.p_count, (unsigned)info.g_count,
               (unsigned)info.nstep, (unsigned)info.pe0, (unsigned)info.ntrk, (unsigned)info.proto);
        for (int i = 0; i < info.nengines; i++) {
            printf("%s%s", i ? "|" : "", info.engines[i]);
        }
        printf("\n");
        return 0;
    }
    bool is_get = argc > 1 && strcasecmp(argv[1], "get") == 0;
    bool is_set = argc > 1 && strcasecmp(argv[1], "set") == 0;
    if ((is_get && argc == 4) || (is_set && argc == 5)) {
        int32_t scope, id, v = 0;
        if (!seq_int(argv[2], 0, 1, &scope) || !seq_int(argv[3], 0, 199, &id) ||
            (is_set && !seq_int(argv[4], -8192, 8191, &v))) {
            return fm1_invalid();
        }
        int16_t value = 0;
        esp_err_t err = is_set ? fm1_session_set((uint8_t)scope, (uint8_t)id, (int16_t)v, &value, timeout)
                               : fm1_session_get((uint8_t)scope, (uint8_t)id, &value, timeout);
        if (err != ESP_OK) return fm1_fail(is_set ? "SET" : "GET", err);
        printf("FM1 %s scope=%u id=%u value=%d\n", is_set ? "SET" : "GET", (unsigned)scope,
               (unsigned)id, value);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "watch") == 0) {
        int32_t on;
        if (!seq_int(argv[2], 0, 3, &on) || on == 2) {
            return fm1_invalid();
        }
        uint8_t replied = 0;
        esp_err_t err = fm1_session_watch((uint8_t)on, &replied, timeout);
        if (err != ESP_OK) return fm1_fail("WATCH", err);
        printf("FM1 WATCH on=%u\n", (unsigned)replied);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "trackmix") == 0) {
        int32_t track;
        if (!seq_int(argv[2], 0, EDP_NTRK - 1, &track)) {
            return fm1_invalid();
        }
        edp_track_mix_t mix;
        esp_err_t err = fm1_session_track_mix_get((uint8_t)track, &mix, timeout);
        if (err != ESP_OK) return fm1_fail("TRACKMIX", err);
        printf("FM1 TRACKMIX track=%d level=%d mute=%u\n", (int)track, mix.level, (unsigned)mix.mute);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "trackdump") == 0) {
        int32_t track;
        if (!seq_int(argv[2], 0, EDP_NTRK - 1, &track)) return fm1_invalid();
        edp_track_dump_t dump;
        esp_err_t err = fm1_session_track_dump((uint8_t)track, &dump, timeout);
        if (err != ESP_OK) return fm1_fail("TRACKDUMP", err);
        printf("FM1 TRACKDUMP track=%d engine=%u preset=%u p_count=%u\n", (int)track,
               (unsigned)dump.engine, (unsigned)dump.preset, (unsigned)dump.p_count);
        for (unsigned i = 0; i < dump.p_count; i++) printf("P%u=%d\n", i, dump.p[i]);
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[1], "fm6get") == 0) {
        /* 5E-4 Task 18：只读 FM6_GET（target 0 轨 / 1 银行 / 2 工厂）。与 SYNC FM6 的摘要
         * 字段同源，便于「设备直读」与「工作壳缓存」逐项对照；不执行任何写。 */
        int32_t target, index;
        edp_fm6_get_t get;
        uint8_t patch[SLOOP_FM6_PATCH_SIZE];
        esp_err_t err;

        if (!seq_int(argv[2], 0, EDP_FM6_TARGET_FACTORY, &target) ||
            !seq_int(argv[3], 0, EDP_FM6_BANK_SLOTS - 1, &index) ||
            !edp_fm6_target_valid((uint8_t)target, (uint8_t)index)) {
            return fm1_invalid();
        }
        err = fm1_session_fm6_get((uint8_t)target, (uint8_t)index, &get, timeout);
        if (err != ESP_OK) return fm1_fail("FM6GET", err);
        printf("FM1 FM6GET target=%ld index=%ld rc=%u\n", (long)target, (long)index, (unsigned)get.rc);
        if (get.rc != 0u || !get.has_patch) return get.rc != 0u ? 0 : 1;
        if (!sloop_core_fm6_patch_unpack(get.patch, patch)) return 1;
        {
            char name[11];
            int n = 10;
            for (int i = 0; i < 10; i++) {
                const uint8_t c = patch[145 + i];
                name[i] = (char)(c >= 32u && c <= 126u ? c : ' ');
            }
            while (n > 0 && name[n - 1] == ' ') n--;
            name[n] = '\0';
            printf("FM1 FM6GET name=\"%s\" alg=%d fb=%d transp=%d\n", name,
                   (int)sloop_fm6_field_from_patch(patch, SLOOP_FM6_GLOBAL_OP, SLOOP_FM6_ALG_FIELD),
                   (int)sloop_fm6_field_from_patch(patch, SLOOP_FM6_GLOBAL_OP, 9),
                   (int)sloop_fm6_field_from_patch(patch, SLOOP_FM6_GLOBAL_OP, 18));
        }
        for (unsigned op = 0; op < 6; op++) {
            printf("FM1 FM6GET op=%u r1=%d r2=%d r3=%d r4=%d ol=%d det=%d\n", op,
                   (int)sloop_fm6_field_from_patch(patch, op, 0), (int)sloop_fm6_field_from_patch(patch, op, 1),
                   (int)sloop_fm6_field_from_patch(patch, op, 2), (int)sloop_fm6_field_from_patch(patch, op, 3),
                   (int)sloop_fm6_field_from_patch(patch, op, 16), (int)sloop_fm6_field_from_patch(patch, op, 20));
        }
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "stepdump") == 0) return fm1_stepdump_command(argc, argv, timeout);
    if (argc == 3 && strcasecmp(argv[1], "drumstep") == 0) {
        int32_t idx;
        if (!seq_int(argv[2], 0, EDP_NSTEP_MAX - 1, &idx)) return fm1_invalid();
        edp_drum_step_t st;
        esp_err_t err = fm1_session_drum_step_get((uint8_t)idx, &st, timeout);
        if (err != ESP_OK) return fm1_fail("DRUMSTEP", err);
        printf("FM1 DRUMSTEP ");
        fm1_print_drum_step(&st);
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[1], "trackstep") == 0) {
        int32_t track, idx;
        if (!seq_int(argv[2], 0, EDP_NTRK - 1, &track) || !seq_int(argv[3], 0, EDP_NSTEP_MAX - 1, &idx)) {
            return fm1_invalid();
        }
        edp_step_t st;
        esp_err_t err = fm1_session_track_step_get((uint8_t)track, (uint8_t)idx, &st, timeout);
        if (err != ESP_OK) return fm1_fail("TRACKSTEP", err);
        printf("FM1 TRACKSTEP track=%d ", (int)track);
        fm1_print_synth_step(&st);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "ping") == 0) {
        uint32_t us = 0;
        esp_err_t err = fm1_session_ping(&us, timeout);
        if (err != ESP_OK) return fm1_fail("PING", err);
        printf("FM1 PING ms=%u\n", (unsigned)((us + 500) / 1000));
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "events") == 0) {
        usb_fm1_status_t st;
        fm1_session_stats_t s;
        usb_fm1_get_status(&st);
        if (!st.host_ok) {
            printf("FM1 EVENTS ERR no_host\n");
            return 1;
        }
        fm1_session_stats(&s);
        printf("FM1 EVENTS total=%u changed=%u reload=%u step_changed=%u track_changed=%u timeouts=%u stray=%u last=",
               (unsigned)s.total, (unsigned)s.changed, (unsigned)s.reload, (unsigned)s.step_changed,
               (unsigned)s.track_changed, (unsigned)s.timeouts, (unsigned)s.stray);
        if (s.has_last) {
            printf("cmd=%u scope=%u id=%u value=%d\n", (unsigned)s.last_cmd, (unsigned)s.last_a0,
                   (unsigned)s.last_a1, s.last_v);
        } else {
            printf("none\n");
        }
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "events") == 0 && strcasecmp(argv[2], "clear") == 0) {
        fm1_session_stats_reset();
        printf("FM1 EVENTS cleared\n");
        return 0;
    }
    return fm1_invalid();
}

/* REC INFO|MONITOR on|off|DATE on|off|NAME <prefix>|START [OVERWRITE]|STOP|SELFTEST <1..600>|
 * WAV <path>|TO SAMPLE <name8>（5E-6 Task 28 + 30）。回显字段顺序是注入脚本的契约。 */
static void rec_print_dyn(const sloop_dyn_cfg_t *c)
{
    printf("REC DYN comp=%u thr=%d ratio10=%u atk=%u rel10=%u knee=%u makeup=%d lim=%u ceil10=%d"
           " limrel10=%u\n",
           (unsigned)c->comp_on, (int)c->thr_db, (unsigned)c->ratio10, (unsigned)c->atk_ms,
           (unsigned)c->rel10, (unsigned)c->knee_db, (int)c->makeup_db, (unsigned)c->lim_on,
           (int)c->ceil10, (unsigned)c->lim_rel10);
}

static int rec_command(int argc, char **argv)
{
    if (argc == 2 && strcasecmp(argv[1], "info") == 0) {
        sloop_rec_state_t st;
        sloop_rec_state(&st);
        printf("REC INFO uac=%u rate=%" PRIu32 " ch=%u bits=%u monitoring=%u recording=%u frames=%" PRIu32
               " bytes=%" PRIu32 " peak=%u,%u gr=%d clip=%u xrun=%" PRIu32 " under=%" PRIu32
               " over=%" PRIu32 " file=%s lock=%" PRIu32 " date=%u name=%s crc=0x%08" PRIx32
               " wdrop=%" PRIu32 "\n",
               (unsigned)st.uac, st.rate, (unsigned)st.channels, (unsigned)st.bits,
               (unsigned)st.monitoring, (unsigned)st.recording, st.frames, st.bytes, st.peak[0], st.peak[1],
               (int)st.gr_db, (unsigned)st.clip, st.xrun, st.under, st.over,
               (st.file != NULL && st.file[0] != '\0') ? st.file : "-", st.lock, (unsigned)st.date,
               (st.name != NULL) ? st.name : "-", st.crc, st.wdrop);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "an") == 0) {
        sloop_rec_an_t an;
        sloop_rec_analyze(&an);
        uint32_t peak_bin = 0;
        float peak_db = 0.0f;
        if (an.valid) {
            for (uint32_t i = 1; i < SLOOP_SPEC_POINTS; i++) {
                if (an.spectrum[i] > an.spectrum[peak_bin]) peak_bin = i;
            }
            peak_db = an.spectrum[peak_bin];
        }
        printf("REC AN valid=%u peak_bin=%" PRIu32 " peak_db=%.1f level=%u,%u pan=%d clip=%u\n",
               (unsigned)an.valid, peak_bin, (double)peak_db, (unsigned)an.level[0],
               (unsigned)an.level[1], (int)an.pan, (unsigned)an.clip);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "dyn") == 0) {
        sloop_dyn_cfg_t cfg;
        (void)sloop_rec_dyn(&cfg);
        rec_print_dyn(&cfg);
        return 0;
    }
    if ((argc == 4 || argc == 5) && strcasecmp(argv[1], "dyn") == 0) {
        sloop_dyn_cfg_t cfg;
        (void)sloop_rec_dyn(&cfg);
        if (argc == 4) {
            bool on;
            if (strcasecmp(argv[3], "on") == 0) {
                on = true;
            } else if (strcasecmp(argv[3], "off") == 0) {
                on = false;
            } else {
                printf("REC ERR invalid\n");
                return 1;
            }
            if (strcasecmp(argv[2], "comp") == 0) {
                cfg.comp_on = on;
            } else if (strcasecmp(argv[2], "lim") == 0) {
                cfg.lim_on = on;
            } else {
                printf("REC ERR invalid\n");
                return 1;
            }
            if (sloop_rec_set_dyn(&cfg) != ESP_OK) {
                printf("REC ERR invalid\n");
                return 1;
            }
        } else if (strcasecmp(argv[2], "set") == 0) {
            /* REC DYN SET <thr|ratio10|atk|rel10|knee|makeup|ceil10|limrel10> <int>
             * 范围与页面旋钮一致；越界 ⇒ REC ERR invalid 且配置不变。 */
            char *end = NULL;
            const long v = strtol(argv[4], &end, 10);
            if (end == argv[4] || *end != '\0') {
                printf("REC ERR invalid\n");
                return 1;
            }
            const char *f = argv[3];
            bool ok = true;
            if (strcasecmp(f, "thr") == 0) {
                if (v < -60 || v > 0) ok = false;
                else cfg.thr_db = (int8_t)v;
            } else if (strcasecmp(f, "ratio10") == 0) {
                if (v < 10 || v > 200) ok = false;
                else cfg.ratio10 = (uint8_t)v;
            } else if (strcasecmp(f, "atk") == 0) {
                if (v < 0 || v > 100) ok = false;
                else cfg.atk_ms = (uint8_t)v;
            } else if (strcasecmp(f, "rel10") == 0) {
                if (v < 1 || v > 100) ok = false;
                else cfg.rel10 = (uint8_t)v;
            } else if (strcasecmp(f, "knee") == 0) {
                if (v < 0 || v > 24) ok = false;
                else cfg.knee_db = (uint8_t)v;
            } else if (strcasecmp(f, "makeup") == 0) {
                if (v < 0 || v > 24) ok = false;
                else cfg.makeup_db = (int8_t)v;
            } else if (strcasecmp(f, "ceil10") == 0) {
                if (v < -60 || v > 0) ok = false;
                else cfg.ceil10 = (int16_t)v;
            } else if (strcasecmp(f, "limrel10") == 0) {
                if (v < 1 || v > 100) ok = false;
                else cfg.lim_rel10 = (uint16_t)v;
            } else {
                ok = false;
            }
            if (!ok || sloop_rec_set_dyn(&cfg) != ESP_OK) {
                printf("REC ERR invalid\n");
                return 1;
            }
        } else {
            printf("REC ERR invalid\n");
            return 1;
        }
        rec_print_dyn(&cfg);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "monitor") == 0) {
        bool on;
        if (strcasecmp(argv[2], "on") == 0) {
            on = true;
        } else if (strcasecmp(argv[2], "off") == 0) {
            on = false;
        } else {
            printf("REC ERR invalid\n");
            return 1;
        }
        const esp_err_t ret = sloop_rec_monitor(on);
        if (ret == ESP_ERR_INVALID_STATE) {
            printf("REC ERR no_uac\n");
            return 1;
        }
        /* 44.1k 直通 / 48k SRC 之外（未知率、非立体声 16-bit）仍不支持。 */
        if (ret == ESP_ERR_NOT_SUPPORTED) {
            printf("REC ERR unsupported\n");
            return 1;
        }
        if (ret != ESP_OK) {
            printf("REC ERR invalid\n");
            return 1;
        }
        printf("REC MONITOR %s\n", on ? "on" : "off");
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "date") == 0) {
        printf("REC DATE %s\n", sloop_rec_date() ? "on" : "off");
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "date") == 0) {
        bool on;
        if (strcasecmp(argv[2], "on") == 0) {
            on = true;
        } else if (strcasecmp(argv[2], "off") == 0) {
            on = false;
        } else {
            printf("REC ERR invalid\n");
            return 1;
        }
        (void)sloop_rec_set_date(on);
        printf("REC DATE %s\n", on ? "on" : "off");
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "name") == 0) {
        sloop_rec_state_t st;
        sloop_rec_state(&st);
        printf("REC NAME %s\n", (st.name != NULL) ? st.name : "-");
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "name") == 0) {
        if (sloop_rec_set_name(argv[2]) != ESP_OK) {
            printf("REC ERR invalid\n");
            return 1;
        }
        printf("REC NAME %s\n", argv[2]);
        return 0;
    }
    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "start") == 0) {
        bool overwrite = false;
        if (argc == 3) {
            if (strcasecmp(argv[2], "overwrite") != 0) {
                printf("REC ERR invalid\n");
                return 1;
            }
            overwrite = true;
        }
        const esp_err_t ret = sloop_rec_record_ex(true, overwrite);
        if (ret != ESP_OK) {
            printf("REC ERR %s\n", sloop_rec_err_name(sloop_rec_last_error()));
            return 1;
        }
        printf("REC START\n");
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "stop") == 0) {
        sloop_rec_state_t st;
        sloop_rec_state(&st);
        if (!st.recording) {
            printf("REC ERR invalid\n");
            return 1;
        }
        const esp_err_t ret = sloop_rec_record(false);
        if (ret != ESP_OK) {
            printf("REC ERR %s\n", sloop_rec_err_name(sloop_rec_last_error()));
            return 1;
        }
        sloop_rec_state(&st);
        printf("REC STOP frames=%" PRIu32 " bytes=%" PRIu32 " file=%s crc=0x%08" PRIx32 "\n",
               st.take_frames, st.take_bytes,
               (st.file != NULL && st.file[0] != '\0') ? st.file : "-", st.crc);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "selftest") == 0) {
        char *end = NULL;
        const long sec = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || sec < 1 || sec > 600) {
            printf("REC ERR invalid\n");
            return 1;
        }
        char path[SLOOP_FS_NAME_MAX];
        uint32_t bytes = 0, frames = 0, crc = 0;
        const esp_err_t ret = sloop_rec_selftest((uint32_t)sec, path, sizeof path, &bytes, &frames, &crc);
        if (ret != ESP_OK) {
            printf("REC ERR %s\n", sloop_rec_err_name(sloop_rec_last_error()));
            return 1;
        }
        printf("REC SELFTEST path=%s bytes=%" PRIu32 " frames=%" PRIu32 " crc=0x%08" PRIx32 "\n", path,
               bytes, frames, crc);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "wav") == 0) {
        /* 接受 console 里看到的 "/sdcard/REC/x.wav" 或卷内相对 "/REC/x.wav"。
         * 整个文件读进 PSRAM 再解析（media_wav_parse 按实际可读字节给 frames）；
         * 上限 16 MB ≈ 90 s @48k 立体声，够验证 60 s take（`SLOOP_FS_FILE_MAX` 的
         * 4 MB 是通用单文件策略，不是本诊断口的上限）。 */
        enum { REC_WAV_MAX = 16 * 1024 * 1024 };
        const char *rel = argv[2];
        if (strncmp(rel, "/sdcard", 7) == 0) rel += 7;
        if (rel[0] == '\0' || rel[0] != '/' || strlen(rel) >= SLOOP_FS_PATH_MAX) {
            printf("REC ERR path\n");
            return 1;
        }
        uint8_t *data = NULL;
        size_t len = 0;
        esp_err_t err = sloop_fs_read_all_ext(FS_SD, rel, &data, &len, REC_WAV_MAX, true);
        if (err == ESP_ERR_NOT_FOUND || err == ESP_ERR_INVALID_ARG) {
            printf("REC ERR path\n");
            return 1;
        }
        if (err == ESP_ERR_INVALID_SIZE) {
            printf("REC ERR format\n");
            return 1;
        }
        if (err != ESP_OK) {
            printf("REC ERR io\n");
            return 1;
        }
        media_wav_info_t info;
        const bool ok = media_wav_parse(data, len, &info);
        free(data);
        if (!ok) {
            printf("REC ERR format\n");
            return 1;
        }
        printf("REC WAV rate=%" PRIu32 " ch=%u bits=%u frames=%" PRIu32 "\n", info.rate,
               (unsigned)info.channels, (unsigned)info.bits, info.frames);
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[1], "to") == 0 && strcasecmp(argv[2], "sample") == 0) {
        const char *name = argv[3];
        if (name[0] == '\0' || strlen(name) > 8) {
            printf("REC ERR invalid\n");
            return 1;
        }
        int16_t *take = NULL;
        size_t frames = 0;
        uint32_t rate = 0;
        uint8_t ch = 0;
        if (!sloop_rec_take_to_pcm(&take, &frames, &rate, &ch) || ch != 2u) {
            heap_caps_free(take);
            printf("REC ERR no_take\n");
            return 1;
        }
        /* 22 050 Hz 单声道：先声道平均，再重采样，最后按峰值 30 000 归一。 */
        int16_t *mono = heap_caps_malloc(frames * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        const size_t cap = (size_t)(((uint64_t)frames * SAMPLE_SRC_RATE) / rate) + 2u;
        int16_t *out = heap_caps_malloc(cap * sizeof(int16_t), MALLOC_CAP_SPIRAM);
        size_t got = 0;
        bool ok = mono != NULL && out != NULL;
        if (ok) {
            for (size_t i = 0; i < frames; i++) {
                mono[i] = (int16_t)(((int32_t)take[i * 2u] + (int32_t)take[i * 2u + 1u]) / 2);
            }
            got = rate == SAMPLE_SRC_RATE
                      ? (frames < cap ? frames : cap)
                      : media_resample_to(mono, frames, rate, SAMPLE_SRC_RATE, out, cap);
            if (rate == SAMPLE_SRC_RATE && got != 0u) memcpy(out, mono, got * sizeof(int16_t));
            ok = got != 0u;
        }
        size_t used = 0;
        for (size_t i = 0; ok && i < sample_src_count(); i++) {
            sample_src_info_t info;
            if (sample_src_info(i, &info)) used += info.frames;
        }
        const size_t room = used < SAMPLE_SRC_MAX_FRAMES ? SAMPLE_SRC_MAX_FRAMES - used : 0u;
        if (ok && room == 0u) ok = false;
        if (ok) {
            if (got > room) got = room;
            media_normalize(out, got, 30000);
            ok = sample_src_add_pcm(out, got, name, 60);
        }
        heap_caps_free(take);
        heap_caps_free(mono);
        heap_caps_free(out);
        if (!ok) {
            printf("REC ERR %s\n", room == 0u ? "full" : "io");
            return 1;
        }
        printf("SMP SRC ADD n=%u\n", (unsigned)sample_src_count());
        return 0;
    }
    printf("REC ERR invalid\n");
    return 1;
}

static const char SYNC_USAGE[] =
    "用法: SYNC MODE [local|companion]|STATS|ENQUE <scope> <id> <value>|FLUSH|HOLD <on|off>|SNAP|LIVE|LOAD|RELOAD|"
    "STEPS [idx]|LOCKS|MICRO|FILL|DRAFT [track [idx]]|SIMRELOAD <track=0..3>|SONG|DSYN [kit]|FM6 [track]";

static bool eng_uint(const char *text, uint32_t max, uint32_t *value);

/* 控制台用的快照副本（约 1.5KB）与步数据区副本（约 1.1KB）：静态在 PSRAM，不占 REPL 任务栈 */
static EXT_RAM_BSS_ATTR fm1_state_t s_sync_snap;
static EXT_RAM_BSS_ATTR fm1_state_steps_t s_sync_steps;

/* SYNC SNAP / LIVE / LOAD / STEPS / LOCKS / MICRO / FILL 共用：取不到副本（工作壳未启动，或拷贝期间版本一直变）。
 * 步数据区一并取（版本一直变也照交：诊断口，调用方看 valid / current） */
static bool sync_take_snap(void)
{
    if (!fm1_state_task_copy(&s_sync_snap)) {
        printf("SYNC ERR not_started\n");
        return false;
    }
    (void)fm1_state_task_steps_copy(&s_sync_steps);
    return true;
}

/* 步数据区是否就是快照当前选中轨的有效数据（选轨后约 115 ms 内为 0：数据还是上一轨的） */
static bool sync_steps_current(void)
{
    return s_sync_snap.valid && fm1_state_steps_current(&s_sync_steps, s_sync_snap.live.sel);
}

static const char *sync_step_name(fm1_state_load_step_t step)
{
    switch (step) {
    case FM1_STATE_STEP_NONE: return "none";
    case FM1_STATE_STEP_DUMP: return "dump";
    case FM1_STATE_STEP_TRACK_DUMP: return "track_dump";
    case FM1_STATE_STEP_TRACK_MIX: return "track_mix";
    case FM1_STATE_STEP_LIVE: return "live";
    default: return "?";
    }
}

/* SYNC SNAP（5C-2 Task 3，只读、不发帧）：快照头 + 每轨 engine/preset/level/mute 与 5 个抽样参数
 * （p1 ATK、p9 LRATE、p25 ROOT、p39 PAN、p63 P_E0；轨 3 为鼓轨，p63 = KIT）+ 5 个抽样全局（g0 BPM、
 * g1 SWING、g25 DRLVL、g27 DUST、g29 FILT）+ push 计数。 */
static void sync_print_snap(void)
{
    static const uint8_t pids[5] = {1, 9, 25, 39, 63};
    static const uint8_t gids[5] = {0, 1, 25, 27, 29};

    printf("SYNC SNAP valid=%d stale=%d reload=%d version=%lu info=%s p=%u g=%u loads=%lu failed=%lu step=%s "
           "steps_valid=%d steps_track=%u\n",
           s_sync_snap.valid, s_sync_snap.stale, s_sync_snap.need_reload, (unsigned long)s_sync_snap.version,
           s_sync_snap.info.valid ? "yes" : "no", (unsigned)s_sync_snap.info.p_count,
           (unsigned)s_sync_snap.info.g_count, (unsigned long)s_sync_snap.loads_ok,
           (unsigned long)s_sync_snap.loads_failed, sync_step_name(s_sync_snap.failed_step), sync_steps_current(),
           (unsigned)s_sync_steps.d.track);
    for (unsigned t = 0; t < FM1_STATE_NTRK; t++) {
        const fm1_state_track_t *tr = &s_sync_snap.tracks[t];
        printf("SYNC SNAP T%u engine=%u preset=%u level=%d mute=%d sel=%d", (unsigned)t, (unsigned)tr->engine,
               (unsigned)tr->preset, tr->level, tr->mute, s_sync_snap.live.sel == t);
        for (unsigned i = 0; i < 5; i++) printf(" p%u=%d", (unsigned)pids[i], tr->params[pids[i]]);
        printf("\n");
    }
    printf("SYNC SNAP G");
    for (unsigned i = 0; i < 5; i++) printf(" g%u=%d", (unsigned)gids[i], s_sync_snap.globals[gids[i]]);
    printf("\n");
    printf("SYNC SNAP PUSH changed=%lu track_changed=%lu reload=%lu step_changed=%lu live_polls=%lu last=",
           (unsigned long)s_sync_snap.push.changed, (unsigned long)s_sync_snap.push.track_changed,
           (unsigned long)s_sync_snap.push.reload, (unsigned long)s_sync_snap.push.step_changed,
           (unsigned long)s_sync_snap.live_polls);
    if (s_sync_snap.push.has_last) {
        printf("cmd=%u a0=%u a1=%u value=%d\n", (unsigned)s_sync_snap.push.last.cmd,
               (unsigned)s_sync_snap.push.last.a0, (unsigned)s_sync_snap.push.last.a1,
               s_sync_snap.push.last.value);
    } else {
        printf("none\n");
    }
}

/* SYNC LIVE（只读、不发帧）：人眼相关的 LIVE 字段 */
static void sync_print_live(void)
{
    const edp_live_t *l = &s_sync_snap.live;
    char sec = l->section >= 0 && l->section < 26 ? (char)('A' + l->section) : '-';
    char asked = l->asked >= 0 && l->asked < 26 ? (char)('A' + l->asked) : '-';

    printf("SYNC LIVE valid=%d playing=%d play_asked=%d song_mode=%d flags=0x%02X flags2=0x%02X bpm=%d",
           s_sync_snap.valid, (l->flags & EDP_LIVE_F_PLAYING) != 0, (l->flags & EDP_LIVE_F_PLAY_ASKED) != 0,
           (l->flags & EDP_LIVE_F_SONG_MODE) != 0, (unsigned)l->flags, (unsigned)l->flags2, l->bpm);
    printf(" section=%c asked=%c chain=%u/%u mutes=0x%X solos=0x%X recs=0x%X sel=%u punch=%d cpu=%u",
           sec, asked, (unsigned)l->chain_n, (unsigned)l->chain_i, (unsigned)l->mutes, (unsigned)l->solos,
           (unsigned)l->recs, (unsigned)l->sel, l->punch, (unsigned)l->cpu);
    printf(" song=%u/%u bar=%u/%u stored=0x%02X master=%s(%u) throws=0x%02X polls=%lu\n",
           (unsigned)l->song_entry, (unsigned)l->song_entries, (unsigned)l->song_bar, (unsigned)l->song_bars,
           (unsigned)l->stored, l->master == 0 ? "knob" : "page", (unsigned)l->master, (unsigned)l->throws,
           (unsigned long)s_sync_snap.live_polls);
    for (unsigned t = 0; t < FM1_STATE_NTRK; t++) {
        printf("SYNC LIVE T%u step=%u len=%u meter=%u\n", (unsigned)t, (unsigned)l->step[t],
               (unsigned)l->len[t], (unsigned)l->meter[t]);
    }
    printf("SYNC LIVE drums tune=");
    for (unsigned i = 0; i < 16; i++) printf("%s%d", i ? "," : "", l->drum_tune[i]);
    printf(" decay=");
    for (unsigned i = 0; i < 16; i++) printf("%s%d", i ? "," : "", l->drum_decay[i]);
    printf("\n");
}

static void sync_print_stats(const char *sub)
{
    fm1_ctrl_stats_t s;
    size_t len = 0;

    uint32_t results_ok, results_fail;

    fm1_ctrl_task_stats(&s, &len);
    app_fm1_feedback_stats(&results_ok, &results_fail);
    printf("SYNC %s enqueued=%u coalesced=%u sent=%u acked=%u timed_out=%u retried=%u dropped=%u "
           "dropped_on_disconnect=%u note_dropped=%u queue=%u/%u retries=%u results_ok=%lu results_fail=%lu\n",
           sub, (unsigned)s.enqueued, (unsigned)s.coalesced, (unsigned)s.sent, (unsigned)s.acked,
           (unsigned)s.timed_out, (unsigned)s.retried, (unsigned)s.dropped,
           (unsigned)s.dropped_on_disconnect, (unsigned)s.note_dropped, (unsigned)len,
           (unsigned)FM1_CTRL_CAPACITY_DEFAULT, (unsigned)FM1_CTRL_RETRY_DEFAULT, (unsigned long)results_ok,
           (unsigned long)results_fail);
}

/* SYNC STEPS / LOCKS / MICRO / FILL（5D-0 Task 5，只读、不发帧）：步数据区（sync_take_snap 取的整区副本）。
 * current = 区有效且就是快照选中轨的；不是时照常打印（track 说明它属于谁），由读的人判断。 */
static int sync_invalid(void);

static void sync_print_step(const char *sub, const fm1_state_steps_data_t *d, uint8_t idx)
{
    if (d->track == FM1_STATE_TRK_DRUM) {
        const edp_drum_step_t *st = &d->drum[idx];

        printf("SYNC %s idx=%u on=0x%04X lvl=", sub, (unsigned)idx, (unsigned)st->on);
        for (unsigned l = 0; l < 16; l++) printf("%s%u", l ? "," : "", (unsigned)edp_drum_lvl(st, l));
        printf(" rat=");
        for (unsigned l = 0; l < 16; l++) printf("%s%u", l ? "," : "", (unsigned)edp_drum_rat(st, l));
    } else {
        const edp_step_t *st = &d->synth[idx];

        printf("SYNC %s idx=%u n=%u note=%u,%u,%u,%u time=%u flags=%u vel=%u lvl=", sub, (unsigned)idx, (unsigned)st->n,
               (unsigned)st->note[0], (unsigned)st->note[1], (unsigned)st->note[2], (unsigned)st->note[3],
               (unsigned)st->time, (unsigned)st->flags, (unsigned)st->vel);
        for (unsigned k = 0; k < 4; k++) printf("%s%u", k ? "," : "", (unsigned)((st->lvl >> (2u * k)) & 3u));
        printf(" rat=");
        for (unsigned k = 0; k < 4; k++) printf("%s%u", k ? "," : "", (unsigned)((st->rat >> (2u * k)) & 3u));
    }
    printf(" micro=%d fill=%u\n", d->micro.all[idx], (unsigned)edp_fill_cond(&d->fill, idx));
}

static bool step_is_active(const fm1_state_steps_data_t *d, uint8_t idx)
{
    return d->track == FM1_STATE_TRK_DRUM ? d->drum[idx].on != 0 : d->synth[idx].n != 0;
}

static int sync_steps_command(int argc, char **argv)
{
    const fm1_state_steps_data_t *d = &s_sync_steps.d;
    int active = 0, first = -1, last = -1;

    if (!sync_take_snap()) return 1;
    if (s_sync_steps.valid) {
        for (uint8_t i = 0; i < d->nstep; i++) {
            if (!step_is_active(d, i)) continue;
            active++;
            if (first < 0) first = i;
            last = i;
        }
    }
    printf("SYNC STEPS valid=%d current=%d track=%u sel=%u nstep=%u loads=%lu failed=%lu refresh=%lu last_ms=%lu "
           "active=%d first=%d last=%d\n",
           s_sync_steps.valid, sync_steps_current(), (unsigned)d->track, (unsigned)s_sync_snap.live.sel,
           (unsigned)d->nstep, (unsigned long)s_sync_steps.loads_ok, (unsigned long)s_sync_steps.loads_failed,
           (unsigned long)s_sync_steps.refreshes, (unsigned long)s_sync_steps.last_ms, active, first, last);
    if (!s_sync_steps.valid) return 0;
    if (argc == 3) {
        int32_t idx;

        if (!seq_int(argv[2], 0, EDP_NSTEP_MAX - 1, &idx)) return sync_invalid();
        if ((uint32_t)idx >= d->nstep) {
            printf("SYNC STEPS idx=%ld ERR out_of_range nstep=%u\n", (long)idx, (unsigned)d->nstep);
            return 1;
        }
        sync_print_step("STEPS", d, (uint8_t)idx);
        return 0;
    }
    sync_print_step("STEPS", d, 0);
    if (first > 0) sync_print_step("STEPS", d, (uint8_t)first); /* 抽样：步 0 + 第一个非空步 */
    return 0;
}

/* SYNC DRAFT [track [idx]]（5D-1a；只读、不发帧）：Now/Late 开关与每轨的 Late 草稿——头行 + 每条有草稿的轨一行
 * 摘要；带 track / idx 时打印草稿的那一步（字段同 SYNC STEPS idx）。草稿在 fm1_state 工作壳的互斥内拷出。 */
static int sync_draft_command(int argc, char **argv)
{
    static EXT_RAM_BSS_ATTR fm1_state_steps_data_t draft; /* 约 1.1KB：静态在 PSRAM，不占 REPL 栈 */
    const bool late = fm1_state_task_late();
    const uint8_t mask = fm1_state_task_draft_mask();

    if (!fm1_state_task_copy(&s_sync_snap)) {
        printf("SYNC ERR not_started\n");
        return 1;
    }
    /* reload = 位 t：轨 t 有草稿且基底已变（5D-1b Task 5；SEND 前弹重载确认的轨）*/
    printf("SYNC DRAFT late=%d mask=0x%02X sel=%u reload=0x%02X\n", late ? 1 : 0, (unsigned)mask,
           (unsigned)s_sync_snap.live.sel, (unsigned)fm1_state_task_draft_reload_mask());
    for (uint8_t t = 0; t < FM1_STATE_NTRK; t++) {
        int active = 0, first = -1, last = -1;
        if ((mask & (1u << t)) == 0u || !fm1_state_task_draft_copy(t, &draft)) continue;
        for (uint8_t i = 0; i < draft.nstep; i++) {
            if (!step_is_active(&draft, i)) continue;
            active++;
            if (first < 0) first = i;
            last = i;
        }
        printf("SYNC DRAFT T%u track=%u nstep=%u active=%d first=%d last=%d\n", (unsigned)t, (unsigned)draft.track,
               (unsigned)draft.nstep, active, first, last);
    }
    if (argc >= 4) {
        int32_t track, idx;
        if (argc > 4 || !seq_int(argv[2], 0, FM1_STATE_NTRK - 1, &track) ||
            !seq_int(argv[3], 0, EDP_NSTEP_MAX - 1, &idx)) return sync_invalid();
        if ((mask & (1u << track)) == 0u || !fm1_state_task_draft_copy((uint8_t)track, &draft)) {
            printf("SYNC DRAFT idx=%ld ERR no_draft track=%ld\n", (long)idx, (long)track);
            return 1;
        }
        if ((uint32_t)idx >= draft.nstep) {
            printf("SYNC DRAFT idx=%ld ERR out_of_range nstep=%u\n", (long)idx, (unsigned)draft.nstep);
            return 1;
        }
        sync_print_step("DRAFT", &draft, (uint8_t)idx);
    } else if (argc == 3) {
        return sync_invalid();
    }
    return 0;
}

static int sync_extras_command(int argc, char **argv)
{
    const fm1_state_steps_data_t *d = &s_sync_steps.d;
    const bool micro = strcasecmp(argv[1], "micro") == 0, fill = strcasecmp(argv[1], "fill") == 0;

    if (!sync_take_snap()) return 1;
    printf("SYNC %s valid=%d current=%d track=%u sel=%u ", micro ? "MICRO" : fill ? "FILL" : "LOCKS",
           s_sync_steps.valid, sync_steps_current(), (unsigned)d->track, (unsigned)s_sync_snap.live.sel);
    if (!s_sync_steps.valid) {
        printf("\n");
        return 0;
    }
    if (micro || fill) {
        for (uint8_t i = 0; i < d->nstep; i++) {
            printf("%s%d", i ? "," : "", micro ? d->micro.all[i] : (int)edp_fill_cond(&d->fill, i));
        }
        printf("\n");
    } else {
        printf("n=%u\n", (unsigned)d->locks.n);
        for (unsigned i = 0; i < d->locks.n && i < EDP_NLOCK_MAX; i++) {
            printf("SYNC LOCKS %u step=%u param=%u val=%d\n", i, (unsigned)d->locks.lock[i].step,
                   (unsigned)d->locks.lock[i].param, d->locks.lock[i].val);
        }
    }
    return 0;
}

/* SYNC 子命令（5C-1 Task 2）：STATS/ENQUE/FLUSH/HOLD 只碰 fm1_ctrl 工作壳，不发帧——队列由工作壳经
 * fm1_session 逐条发出（与 FM1 请求、PING 排同一条队）。ENQUE 改的是 FM-1 上的状态，不是 Tab5 的。 */
static int sync_invalid(void)
{
    printf("SYNC ERR invalid\n%s\n", SYNC_USAGE);
    return 1;
}

/* SNAP / LIVE / RELOAD（5C-2 Task 3）：只读设备快照（fm1_state 工作壳），不发帧；LOAD 在控制台任务里
 * 同步做一次初载（只发 DUMP / TRACK_DUMP / TRACK_MIX 读 / LIVE op 0），打印结果与失败步。 */
static int sync_state_command(int argc, char **argv)
{
    if (argc == 2 && strcasecmp(argv[1], "song") == 0) {
        sloop_song_config_t cfg;
        const bool valid = fm1_state_task_song_copy(&cfg);
        printf("SYNC SONG valid=%d busy=%d rc=%u count=%u loop=%u entries=", valid ? 1 : 0,
               fm1_state_task_song_busy() ? 1 : 0, (unsigned)fm1_state_task_song_rc(), valid ? cfg.count : 0u,
               valid ? cfg.loop : 0u);
        if (valid) {
            for (uint8_t i = 0; i < SLOOP_SONG_ENTRIES; i++) {
                printf("%s%u:%u", i ? "," : "", (unsigned)cfg.entry[i].scene, (unsigned)cfg.entry[i].bars);
            }
        } else {
            printf("-");
        }
        printf("\n");
        return 0;
    }
    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "steps") == 0) {
        return sync_steps_command(argc, argv);
    }
    if (argc >= 2 && argc <= 4 && strcasecmp(argv[1], "draft") == 0) {
        return sync_draft_command(argc, argv);
    }
    if (argc == 2 && (strcasecmp(argv[1], "locks") == 0 || strcasecmp(argv[1], "micro") == 0 ||
                      strcasecmp(argv[1], "fill") == 0)) {
        return sync_extras_command(argc, argv);
    }
    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "fm6") == 0) {
        /* 5E-4 Task 18：只读设备副本（68 GET 缓存）。未读 ⇒ 登记一次 GET 并打印 valid=0；
         * 不执行 FM6_PUT / FM6_ERASE。 */
        uint32_t track = 0;
        uint8_t patch[SLOOP_FM6_PATCH_SIZE];

        if (argc == 3 && !eng_uint(argv[2], EDP_FM6_TRACKS - 1u, &track)) return sync_invalid();
        if (!fm1_state_task_fm6_copy((uint8_t)track, patch)) {
            printf("SYNC FM6 track=%u valid=0 busy=%d rc=%u\n", (unsigned)track,
                   fm1_state_task_fm6_busy() ? 1 : 0, (unsigned)fm1_state_task_fm6_rc());
            return 1;
        }
        {
            char name[11];
            int n = 10;
            for (int i = 0; i < 10; i++) {
                const uint8_t c = patch[145 + i];
                name[i] = (char)(c >= 32u && c <= 126u ? c : ' ');
            }
            while (n > 0 && name[n - 1] == ' ') n--;
            name[n] = '\0';
            printf("SYNC FM6 track=%u valid=1 busy=%d rc=%u name=\"%s\" alg=%d fb=%d transp=%d\n",
                   (unsigned)track, fm1_state_task_fm6_busy() ? 1 : 0,
                   (unsigned)fm1_state_task_fm6_rc(),
                   name, (int)sloop_fm6_field_from_patch(patch, SLOOP_FM6_GLOBAL_OP, SLOOP_FM6_ALG_FIELD),
                   (int)sloop_fm6_field_from_patch(patch, SLOOP_FM6_GLOBAL_OP, 9),
                   (int)sloop_fm6_field_from_patch(patch, SLOOP_FM6_GLOBAL_OP, 18));
        }
        for (unsigned op = 0; op < 6; op++) {
            printf("SYNC FM6 op=%u r1=%d r2=%d r3=%d r4=%d ol=%d det=%d\n", op,
                   (int)sloop_fm6_field_from_patch(patch, op, 0), (int)sloop_fm6_field_from_patch(patch, op, 1),
                   (int)sloop_fm6_field_from_patch(patch, op, 2), (int)sloop_fm6_field_from_patch(patch, op, 3),
                   (int)sloop_fm6_field_from_patch(patch, op, 16), (int)sloop_fm6_field_from_patch(patch, op, 20));
        }
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "snap") == 0) {
        if (!sync_take_snap()) return 1;
        sync_print_snap();
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "live") == 0) {
        if (!sync_take_snap()) return 1;
        sync_print_live();
        return 0;
    }
    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "dsyn") == 0) {
        /* 5E-3 Task 13：只读设备副本（DSYN_GET 缓存）。未读 ⇒ 登记一次 GET 并打印 valid=0；
         * 不执行 DSYN_PUT / STORE / PLAY。 */
        uint32_t kit = 0;
        sloop_dsyn_kit_t k;

        if (argc == 3 && !eng_uint(argv[2], SLOOP_DSYN_KITS - 1u, &kit)) return sync_invalid();
        if (!fm1_state_task_dsyn_copy((uint8_t)kit, &k)) {
            printf("SYNC DSYN kit=%u valid=0 busy=%d rc=%u\n", (unsigned)kit,
                   fm1_state_task_dsyn_busy() ? 1 : 0, (unsigned)fm1_state_task_dsyn_rc());
            return 1;
        }
        printf("SYNC DSYN kit=%u valid=1 busy=%d rc=%u name=%.8s crush=%u src=%u\n", (unsigned)kit,
               fm1_state_task_dsyn_busy() ? 1 : 0, (unsigned)fm1_state_task_dsyn_rc(), k.name,
               (unsigned)k.crush, (unsigned)k.src);
        for (unsigned lane = 0; lane < SLOOP_DSYN_LANES; lane++) {
            printf("SYNC DSYN lane=%u", lane);
            for (unsigned b = 0; b < 22; b++) printf(" %02X", (unsigned)k.sound[lane][b]);
            printf("\n");
        }
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "load") == 0) {
        fm1_state_load_step_t step = FM1_STATE_STEP_NONE;
        esp_err_t err = fm1_state_task_load(&step);
        if (err == ESP_ERR_INVALID_STATE && step == FM1_STATE_STEP_NONE) {
            printf("SYNC ERR not_started\n");
            return 1;
        }
        if (err == ESP_ERR_NOT_ALLOWED && step == FM1_STATE_STEP_NONE) {
            /* 工作壳已启动但 INFO 缓存无效：链路已断 ⇒ no_link（走下面的失败格式）；链路在、还没协商完 ⇒ no_info */
            usb_fm1_status_t st;
            usb_fm1_get_status(&st);
            if (st.link) {
                printf("SYNC ERR no_info\n");
                return 1;
            }
            printf("SYNC LOAD ERR no_link step=%s\n", sync_step_name(step));
            return 1;
        }
        if (err != ESP_OK) {
            const char *why = err == ESP_ERR_TIMEOUT ? "timeout"
                            : err == ESP_ERR_NOT_SUPPORTED ? "unsupported"
                            : err == ESP_ERR_INVALID_RESPONSE ? "bad_reply" : "no_link";
            printf("SYNC LOAD ERR %s step=%s\n", why, sync_step_name(step));
            return 1;
        }
        if (!sync_take_snap()) return 1;
        sync_print_snap();
        printf("SYNC LOAD ok\n");
        return 0;
    }
    return -1;
}

static bool eng_uint(const char *text, uint32_t max, uint32_t *value);


static int sync_command(int argc, char **argv)
{
    fm1_ctrl_stats_t s;
    size_t len = 0;
    int state_ret;

    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "mode") == 0) {
        if (argc == 3) {
            /* 与 Device 页按钮 / 键盘 Sym+enter 同一动作函数（sloop_ui_set_mode → state_set_mode） */
            if (strcasecmp(argv[2], "local") == 0) sloop_ui_set_mode(APP_MODE_LOCAL);
            else if (strcasecmp(argv[2], "companion") == 0) sloop_ui_set_mode(APP_MODE_COMPANION);
            else return sync_invalid();
        }
        fm1_state_t snap;
        bool have = fm1_state_task_copy(&snap);
        bool queue_ok = fm1_ctrl_task_stats(&s, &len) == ESP_OK;
        printf("SYNC MODE mode=%s valid=%d stale=%d queue=%u\n",
               state_mode() == APP_MODE_LOCAL ? "local" : "companion", have && snap.valid,
               !have || snap.stale, queue_ok ? (unsigned)len : 0u);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "reload") == 0) { /* 清 need_reload 标记（不清计数） */

        fm1_state_task_clear_reload();
        if (!sync_take_snap()) return 1;
        printf("SYNC RELOAD need_reload=%d\n", s_sync_snap.need_reload);
        return 0;
    }
    state_ret = sync_state_command(argc, argv);
    if (state_ret >= 0) return state_ret;

    if (fm1_ctrl_task_stats(&s, &len) != ESP_OK) {
        printf("SYNC ERR not_started\n");
        return 1;
    }
    if (argc == 2 && strcasecmp(argv[1], "stats") == 0) {
        sync_print_stats("STATS");
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "flush") == 0) {
        size_t cleared = fm1_ctrl_task_flush();
        sync_print_stats("FLUSH");
        printf("SYNC FLUSH cleared=%u\n", (unsigned)cleared);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "simreload") == 0) {
        /* 5D-1b Task 5 测试钩子：给状态任务喂一条外源 RELOAD push（5D-1b；不发帧，见 fm1_state_task.h）*/
        uint32_t track;
        if (!eng_uint(argv[2], FM1_STATE_NTRK - 1u, &track)) return sync_invalid();
        fm1_state_task_sim_reload((uint8_t)track);
        const uint8_t reload = fm1_state_task_draft_reload_mask();
        printf("SYNC SIMRELOAD track=%lu reload=0x%02X%s\n", (unsigned long)track, (unsigned)reload,
               fm1_state_task_late() ? "" : " late=0");
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "hold") == 0) {
        if (strcasecmp(argv[2], "on") != 0 && strcasecmp(argv[2], "off") != 0) return sync_invalid();
        bool on = strcasecmp(argv[2], "on") == 0;
        fm1_ctrl_task_set_hold(on);
        printf("SYNC HOLD %s\n", on ? "on" : "off");
        return 0;
    }
    if (argc == 5 && strcasecmp(argv[1], "enque") == 0) {
        int32_t scope, id, v;
        if (!seq_int(argv[2], 0, 1, &scope) || !seq_int(argv[3], 0, 127, &id) ||
            !seq_int(argv[4], -8192, 8191, &v)) {
            return sync_invalid();
        }
        sync_req_t req = {
            .kind = SYNC_REQ_SET, .scope = (uint8_t)scope, .id = (uint8_t)id, .value = (int16_t)v, .flags = 0};
        if (!fm1_ctrl_task_enqueue(&req)) {
            printf("SYNC ENQUE ERR full\n");
            return 1;
        }
        fm1_ctrl_task_stats(&s, &len);
        printf("SYNC ENQUE scope=%u id=%u value=%d queue=%u\n", (unsigned)scope, (unsigned)id, (int)v,
               (unsigned)len);
        return 0;
    }
    return sync_invalid();
}

/* AUD OUT [speaker|headphone]：applied= 以裸 I2C 读回的输出音量寄存器为准——扬声器所在
 * 通路（LOUT1/ROUT1，见 sys_settings.c）等于开机电平才回 applied，否则报 mismatch。 */
static int aud_out(int argc, char **argv)
{
    if (argc == 3) {
        esp_err_t ret;
        if (strcasecmp(argv[2], "speaker") == 0) {
            ret = sloop_hal_settings_set_output(0);
        } else if (strcasecmp(argv[2], "headphone") == 0) {
            ret = sloop_hal_settings_set_output(1);
        } else {
            printf("AUD OUT ERR invalid\n");
            return 1;
        }
        if (ret == ESP_ERR_NOT_SUPPORTED) {
            printf("AUD OUT ERR not_supported\n");
            return 1;
        }
        if (ret != ESP_OK) {
            printf("AUD OUT ERR error\n");
            return 1;
        }
    } else if (argc != 2) {
        printf("AUD OUT ERR invalid\n用法: AUD OUT [speaker|headphone]\n");
        return 1;
    }
    uint8_t regs[4];
    if (sloop_hal_settings_output_regs(regs) != ESP_OK) {
        printf("AUD OUT ERR readback\n");
        return 1;
    }
    if (regs[0] != SLOOP_HAL_ES8388_OUT_ON || regs[1] != SLOOP_HAL_ES8388_OUT_ON) {
        printf("AUD OUT ERR mismatch l1=0x%02X r1=0x%02X l2=0x%02X r2=0x%02X\n", regs[0],
               regs[1], regs[2], regs[3]);
        return 1;
    }
    printf("AUD OUT applied=%s\n", sloop_hal_settings_output() == 0 ? "speaker" : "headphone");
    return 0;
}

static int aud_vol(int argc, char **argv)
{
    if (argc == 2) {
        printf("AUD VOL applied=%u\n", (unsigned)sloop_hal_settings_volume());
        return 0;
    }
    uint8_t v;
    if (argc == 3 && parse_u8_clamped(argv[2], &v)) {
        if (sloop_hal_settings_set_volume(v) == ESP_OK) {
            printf("AUD VOL applied=%u\n", (unsigned)sloop_hal_settings_volume());
            return 0;
        }
        printf("AUD VOL ERR error\n");
        return 1;
    }
    printf("AUD VOL ERR invalid\n用法: AUD VOL [0..100]\n");
    return 1;
}

/* AUD 排障入口：AUD TONE <hz> [ms=2000] 阻塞播放正弦（hz 域 20..12000，ms 域 1..60000）；
 * AUD REG dump ES8388 寄存器（排障）；AUD VOL / AUD OUT 平台设置的音量与输出路由 */
static int aud_command(int argc, char **argv)
{
    if (argc >= 2 && strcasecmp(argv[1], "vol") == 0) return aud_vol(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "out") == 0) return aud_out(argc, argv);
    if (argc == 2 && strcasecmp(argv[1], "reg") == 0) {
        audio_tone_dump_regs();
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "pa") == 0) {
        audio_tone_dump_pa();
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "l2") == 0) {
        char *end = NULL;
        long v = strtol(argv[2], &end, 0);
        if (end == argv[2] || *end != '\0' || v < 0 || v > 0x21) {
            printf("用法: AUD L2 <0x00..0x21>（LOUT2/ROUT2 音量）\n");
            return 1;
        }
        audio_tone_set_l2vol((uint8_t)v);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "max") == 0) {
        audio_tone_max_all();
        return 0;
    }
    long hz = 0;
    long ms = 2000;
    bool args_ok = argc >= 3 && argc <= 4 && strcasecmp(argv[1], "tone") == 0;

    if (args_ok) {
        char *end = NULL;
        hz = strtol(argv[2], &end, 10);
        args_ok = end != argv[2] && *end == '\0';
    }
    if (args_ok && argc == 4) {
        char *end = NULL;
        ms = strtol(argv[3], &end, 10);
        args_ok = end != argv[3] && *end == '\0';
    }
    if (!args_ok || hz < 20 || hz > 12000 || ms < 1 || ms > 60000) {
        printf("用法: AUD TONE <20..12000> [ms=1..60000]\n");
        return 1;
    }

    printf("AUD TONE %ldHz %ldms 播放中...\n", hz, ms);
    esp_err_t ret = audio_tone_play((uint32_t)hz, (uint32_t)ms);
    if (ret != ESP_OK) {
        printf("AUD TONE 失败: %s\n", esp_err_to_name(ret));
        return 1;
    }
    printf("AUD TONE 完成\n");
    return 0;
}

static const char *const k_kbd_rgb_names[4] = {"off", "low", "mid", "high"};

/* KBD RGB [off|low|mid|high]：键盘 RGB 档位（白色 0xFFFFFF；UI 侧传主题 accent） */
static int kbd_command(int argc, char **argv)
{
    if (argc == 2 && strcasecmp(argv[1], "rgb") == 0) {
        printf("KBD RGB applied=%s\n", k_kbd_rgb_names[sloop_hal_keyboard_rgb_level()]);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "rgb") == 0) {
        for (int level = 0; level < 4; level++) {
            if (strcasecmp(argv[2], k_kbd_rgb_names[level]) != 0) continue;
            if (sloop_hal_keyboard_rgb((uint8_t)level, 0xFFFFFFu) != ESP_OK) {
                printf("KBD RGB ERR error\n");
                return 1;
            }
            printf("KBD RGB applied=%s\n", k_kbd_rgb_names[sloop_hal_keyboard_rgb_level()]);
            return 0;
        }
    }
    printf("KBD RGB ERR invalid\n用法: KBD RGB [off|low|mid|high]\n");
    return 1;
}

/* SYS NVS ERASE：删除平台设置三键（诊断；RAM 值与硬件不变，下一次 boot 落默认）。
 * SYS SELFTEST ARM：清 SYSTEM 页 SELFTEST chip 的每 boot 一次标记与结果缓存（R25 诊断注入；
 * 原 DI-26——同一 boot 内每次全量自检泄漏 ~40KB 内部堆——已修：`cpu1_host` 替身改在自检快照前
 * 预初始化（sloop_core_init），重复全量自检不再泄漏（scripts/selftest-heap.py 守住）。worker 开机
 * 只创建一次、跑完自删不重建，本命令仍是给复位后的重跑用）。 */
static int sys_command(int argc, char **argv)
{
    if (argc == 3 && strcasecmp(argv[1], "nvs") == 0 && strcasecmp(argv[2], "erase") == 0) {
        sloop_hal_settings_erase();
        printf("SYS NVS ERASED\n");
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "selftest") == 0 && strcasecmp(argv[2], "arm") == 0) {
        esp_err_t err = sloop_ui_system_selftest_arm();
        if (err != ESP_OK) {
            printf("SYS SELFTEST ARM ERR busy\n");
            return 1;
        }
        printf("SYS SELFTEST ARMED\n");
        return 0;
    }
    printf("用法: SYS NVS ERASE | SYS SELFTEST ARM\n");
    return 1;
}

#define ENG_SMOKE_FRAMES 256u
/* 诊断渲染缓冲（5E-2 Task 8 复审）：只被 ENG SMOKE 写/读，不参与 DMA，
 * 放 PSRAM 以给采样导入的 FATFS 读 4KB 冲击缓冲留内部堆余量。 */
static EXT_RAM_BSS_ATTR int32_t eng_smoke_on[ENG_SMOKE_FRAMES * 2u];
static EXT_RAM_BSS_ATTR int32_t eng_smoke_off[ENG_SMOKE_FRAMES * 2u];

static uint64_t eng_smoke_hash(const int32_t *samples)
{
    uint64_t hash = 1469598103934665603ULL;
    for (uint32_t i = 0; i < ENG_SMOKE_FRAMES * 2u; i++) {
        uint32_t value = (uint32_t)samples[i];
        for (uint32_t b = 0; b < 4; b++) {
            hash ^= (value >> (b * 8u)) & 0xFFu;
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

static bool eng_uint(const char *text, uint32_t max, uint32_t *value)
{
    char *end = NULL;
    unsigned long parsed = strtoul(text, &end, 0);
    if (end == text || *end != '\0' || parsed > max) return false;
    *value = (uint32_t)parsed;
    return true;
}

static bool seq_int(const char *text, int32_t min, int32_t max, int32_t *value)
{
    char *end = NULL;
    long parsed = strtol(text, &end, 0);
    if (end == text || *end != '\0' || parsed < min || parsed > max) return false;
    *value = (int32_t)parsed;
    return true;
}

static int eng_perf(void)
{
    /* 流式占空比预算 = 引擎块时长（256/44100 = 5804µs）；离线分支用 ENG_SMOKE_FRAMES 的预算。
     * 流式分支的 render_* 由 sloop_hal_audio_render_stats 给出，窗口 = 本次启流
     * （start 清零），首块含冷缓存开销计入 max。 */
    const int64_t stream_budget_us = (int64_t)SLOOP_CORE_FRAMES * 1000000 / sloop_core_rate();
    if (sloop_hal_audio_streaming()) {
        uint32_t mean_us = 0, max_us = 0, blocks = 0;
        sloop_hal_audio_render_stats(&mean_us, &max_us, &blocks);
        printf("ENG PERF streaming=1 xrun=%u late=%u audio_stack_free=%u render_blocks=%u "
               "render_mean_us=%u render_max_us=%u duty_mean=%.2f%% duty_max=%.2f%% "
               "min_free_since_boot_internal=%u min_free_since_boot_psram=%u\n",
               (unsigned)sloop_hal_audio_xruns(), (unsigned)sloop_hal_audio_late(),
               (unsigned)sloop_hal_audio_stack_high_water(),
               (unsigned)blocks, (unsigned)mean_us, (unsigned)max_us,
               (double)mean_us * 100.0 / (double)stream_budget_us,
               (double)max_us * 100.0 / (double)stream_budget_us,
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
        return 0;
    }
    const uint32_t blocks = 100;
    const int64_t budget_us = (int64_t)ENG_SMOKE_FRAMES * 1000000 / sloop_core_rate();
    uint64_t cycles_sum = 0, us_sum = 0;
    uint32_t cycles_max = 0, us_max = 0;
    for (uint32_t i = 0; i < blocks; i++) {
        uint32_t c0 = esp_cpu_get_cycle_count();
        int64_t t0 = esp_timer_get_time();
        sloop_core_render(eng_smoke_on, ENG_SMOKE_FRAMES);
        uint32_t cycles = esp_cpu_get_cycle_count() - c0;
        uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        cycles_sum += cycles;
        us_sum += us;
        if (cycles > cycles_max) cycles_max = cycles;
        if (us > us_max) us_max = us;
    }
    uint32_t cycles_mean = (uint32_t)(cycles_sum / blocks);
    uint32_t us_mean = (uint32_t)(us_sum / blocks);
    printf("ENG PERF blocks=%u cycles_mean=%u cycles_max=%u us_mean=%u us_max=%u budget_us=%lld duty_mean=%.2f%% duty_max=%.2f%% xrun=%u min_free_since_boot_internal=%u min_free_since_boot_psram=%u\n",
           (unsigned)blocks, (unsigned)cycles_mean, (unsigned)cycles_max, (unsigned)us_mean,
           (unsigned)us_max, (long long)budget_us, (double)us_mean * 100.0 / budget_us,
           (double)us_max * 100.0 / budget_us, (unsigned)sloop_hal_audio_xruns(),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    return 0;
}

/* 哨兵打印为 na；调用方按字段各给一个缓冲。 */
static const char *power_text(const char *fmt, int32_t v, char *buf)
{
    if (v == POWER_SENSOR_NA) return "na";
    snprintf(buf, 16, fmt, (long)v);
    return buf;
}

static int eng_power(void)
{
    /* 记录项（无门禁）：INA226 无效 ⇒ ina=err 且三项 na、返回非零；温度失败 ⇒ na */
    power_sample_t p;
    esp_err_t ret = power_sensor_read(&p);
    char vbus[16], shunt[16], cur[16], temp[16];
    if (p.temp_ok) snprintf(temp, sizeof(temp), "%.1f", (double)p.temp_c);
    printf("ENG POWER vbus_mv=%s shunt_uv=%s cur_ma=%s temp_c=%s ina=%s\n",
           power_text("%ld", p.vbus_mv, vbus), power_text("%ld", p.shunt_uv, shunt),
           power_text("%ld", p.cur_ma, cur), p.temp_ok ? temp : "na", p.ina_ok ? "ok" : "err");
    return ret == ESP_OK ? 0 : 1;
}

static int eng_command(int argc, char **argv)
{
    if (argc == 2 && strcasecmp(argv[1], "info") == 0) {
        printf("ENG INFO init=%s rate=%u frames=%u NENGINES=%u P_COUNT=%u G_COUNT=%u\n",
               esp_err_to_name(sloop_core_status()), (unsigned)sloop_core_rate(),
               (unsigned)sloop_core_frames(), (unsigned)SLOOP_CORE_NENGINES,
               (unsigned)SLOOP_CORE_P_COUNT, (unsigned)SLOOP_CORE_G_COUNT);
        return 0;
    }
    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "audio") == 0) {
        /* DI-8：开机即启流（main.c），SELFTEST/AUD TONE/离线 PERF 需先 OFF */
        if (argc == 3 && strcasecmp(argv[2], "on") == 0) {
            if (sloop_core_status() != ESP_OK) {
                printf("ENG AUDIO FAIL init=%s\n", esp_err_to_name(sloop_core_status()));
                return 1;
            }
            esp_err_t ret = app_audio_start();
            if (ret != ESP_OK) {
                printf("ENG AUDIO FAIL audio=%s\n", esp_err_to_name(ret));
                return 1;
            }
            printf("ENG AUDIO streaming=1 xrun=%u OK\n", (unsigned)sloop_hal_audio_xruns());
            return 0;
        }
        if (argc == 3 && strcasecmp(argv[2], "off") == 0) {
            esp_err_t ret = sloop_hal_audio_stop();
            if (ret != ESP_OK) {
                printf("ENG AUDIO FAIL audio=%s\n", esp_err_to_name(ret));
                return 1;
            }
            printf("ENG AUDIO streaming=0 xrun=%u OK\n", (unsigned)sloop_hal_audio_xruns());
            return 0;
        }
        if (argc == 3) {
            printf("用法: ENG AUDIO [ON|OFF]\n");
            return 1;
        }
        printf("ENG AUDIO streaming=%u xrun=%u\n", (unsigned)sloop_hal_audio_streaming(),
               (unsigned)sloop_hal_audio_xruns());
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "smoke") == 0) {
        /* 渲染与音频流互斥（流式时 SMOKE 的块会与渲染任务抢同一引擎锁/状态） */
        if (sloop_hal_audio_streaming()) {
            printf("ENG SMOKE FAIL busy: audio streaming\n");
            return 1;
        }
        if (sloop_core_status() != ESP_OK || sloop_core_frames() != ENG_SMOKE_FRAMES) {
            printf("ENG SMOKE FAIL init=%s frames=%u\n", esp_err_to_name(sloop_core_status()),
                   (unsigned)sloop_core_frames());
            return 1;
        }
        sloop_core_track(0, 0, 0);
        sloop_core_note(0, 60, true);
        sloop_core_render(eng_smoke_on, ENG_SMOKE_FRAMES);
        uint32_t nonzero = 0;
        for (uint32_t i = 0; i < ENG_SMOKE_FRAMES * 2u; i++) nonzero += eng_smoke_on[i] != 0;
        sloop_core_note(0, 60, false);
        sloop_core_render(eng_smoke_off, ENG_SMOKE_FRAMES);
        printf("ENG SMOKE frames=%u on_hash=%016llx off_hash=%016llx nonzero=%u result=%s\n",
               (unsigned)ENG_SMOKE_FRAMES, (unsigned long long)eng_smoke_hash(eng_smoke_on),
               (unsigned long long)eng_smoke_hash(eng_smoke_off), (unsigned)nonzero,
               nonzero ? "PASS" : "FAIL");
        return nonzero ? 0 : 1;
    }
    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "selftest") == 0) {
        /* 诊断模式（静默 UI + 冻结引擎读写）由 sloop_core_selftest 内部成对执行：
         * 全量 182 例跑完后恢复 UI 定时器/输入与引擎读写。UI 未启动时静默为空操作。 */
        return sloop_core_selftest(argc == 3 ? argv[2] : NULL) == 0 ? 0 : 1;
    }
    if (argc == 5 && strcasecmp(argv[1], "track") == 0) {
        uint32_t k, engine, preset;
        if (!eng_uint(argv[2], 2, &k) || !eng_uint(argv[3], SLOOP_CORE_NENGINES - 1u, &engine) ||
            !eng_uint(argv[4], 255, &preset)) {
            printf("用法: ENG TRACK <k=0..2> <engine=0..11> <preset=0..255>（换引擎/预置并载入参数）\n");
            return 1;
        }
        if (sloop_core_status() != ESP_OK) {
            printf("ENG TRACK FAIL init=%s\n", esp_err_to_name(sloop_core_status()));
            return 1;
        }
        sloop_core_track(k, engine, preset);
        printf("ENG TRACK k=%u engine=%u preset=%u OK\n", (unsigned)k, (unsigned)engine, (unsigned)preset);
        return 0;
    }
    if (argc == 5 && strcasecmp(argv[1], "preset") == 0) {
        /* 期望向量（Task 5 注入对端）：同一「当前 p[] + 引擎 + 预置」的**纯写值**，
         * 无副作用（不改引擎/预置、不触发 panic）。`ENG TRACK` 应用后 `PARAM <id>`
         * 逐项回读必须与它 71/71 相同——旧 sloop_core_track 只写索引、p[] 不变。 */
        uint32_t k, engine, preset;
        if (!eng_uint(argv[2], 2, &k) || !eng_uint(argv[3], SLOOP_CORE_NENGINES - 1u, &engine) ||
            !eng_uint(argv[4], 255, &preset)) {
            printf("用法: ENG PRESET <k=0..2> <engine=0..11> <preset=0..255>\n");
            return 1;
        }
        if (sloop_core_status() != ESP_OK) {
            printf("ENG PRESET FAIL init=%s\n", esp_err_to_name(sloop_core_status()));
            return 1;
        }
        int16_t v[SLOOP_CORE_P_COUNT];
        if (!sloop_core_preset_preview(k, engine, preset, v)) {
            /* 诊断冻结（`ENG PRESET` 在 ENG SELFTEST 期间被调用）或越界：不打印零向量，
             * 免得注入侧把全零当成合法期望。 */
            printf("ENG PRESET ERR frozen\n");
            return 1;
        }
        printf("ENG PRESET k=%u engine=%u preset=%u\n", (unsigned)k, (unsigned)engine,
               (unsigned)preset);
        for (uint32_t i = 0; i < SLOOP_CORE_P_COUNT; i++) printf("P%u=%d\n", (unsigned)i, (int)v[i]);
        return 0;
    }
    if (argc == 5 && strcasecmp(argv[1], "trig") == 0) {
        /* 先验参、后启流：参数错误不得启流（否则需先 ENG AUDIO OFF 才能恢复 AUD TONE/离线 PERF） */
        uint32_t a = 0, b = 0;
        bool is_synth = strcasecmp(argv[2], "synth") == 0 && eng_uint(argv[3], 2, &a) &&
                        eng_uint(argv[4], 127, &b);
        bool is_drum = !is_synth && strcasecmp(argv[2], "drum") == 0 && eng_uint(argv[3], 3, &a) &&
                       eng_uint(argv[4], 15, &b);
        if (!is_synth && !is_drum) {
            printf("用法: ENG TRIG synth <track=0..2> <note=0..127> | drum <kit=0..3> <lane=0..15>\n");
            return 1;
        }
        if (sloop_core_status() != ESP_OK) {
            printf("ENG TRIG FAIL init=%s\n", esp_err_to_name(sloop_core_status()));
            return 1;
        }
        esp_err_t ret = app_audio_start();
        if (ret != ESP_OK) {
            printf("ENG TRIG FAIL audio=%s\n", esp_err_to_name(ret));
            return 1;
        }
        if (is_synth) {
            sloop_core_note(a, b, true);
            vTaskDelay(pdMS_TO_TICKS(500));
            sloop_core_note(a, b, false);
            printf("ENG TRIG synth track=%u note=%u duration_ms=500 xrun=%u OK\n",
                   (unsigned)a, (unsigned)b, (unsigned)sloop_hal_audio_xruns());
            return 0;
        }
        sloop_core_hit(a, b, 100);
        vTaskDelay(pdMS_TO_TICKS(100));
        printf("ENG TRIG drum kit=%u lane=%u velocity=100 xrun=%u OK\n",
               (unsigned)a, (unsigned)b, (unsigned)sloop_hal_audio_xruns());
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "snap") == 0) {
        /* 只读快照（阶段 3 状态层同源）：后续任务的注入断言直接解析这些行 */
        sloop_core_snapshot_t s;
        sloop_core_read(&s);
        printf("ENG SNAP playing=%u bpm=%u sel=%u pos=%u,%u,%u,%u\n", (unsigned)s.playing,
               (unsigned)s.bpm, (unsigned)s.selected_track, (unsigned)s.step_pos[0],
               (unsigned)s.step_pos[1], (unsigned)s.step_pos[2], (unsigned)s.step_pos[3]);
        for (uint32_t k = 0; k < 4; k++) {
            printf("ENG SNAP trk k=%u engine=%u preset=%u level=%u mute=%u armed=%u solo=%u len=%u div=%u voices=%u\n",
                   (unsigned)k, (unsigned)s.trk[k].engine, (unsigned)s.trk[k].preset,
                   (unsigned)s.trk[k].level, (unsigned)s.trk[k].mute, (unsigned)s.trk[k].armed,
                   (unsigned)s.trk[k].solo, (unsigned)s.trk[k].len, (unsigned)s.trk[k].div,
                   (unsigned)s.trk[k].voices);
        }
        for (uint32_t i = 0; i < 16; i++) {
            printf("ENG SNAP dstep i=%u on=%u lvl=%u rat=%u\n", (unsigned)i,
                   (unsigned)s.dstep[i].on, (unsigned)s.dstep[i].lvl, (unsigned)s.dstep[i].rat);
        }
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "live") == 0) {
        /* Live 页的本地读口（5D-2 Task 3）：punch/THROW/master/REC 掩码/电平表。编码 = 解码后的
         * 快照字段（**不是**线上 +1：punch 效果号 0..26、−1 = 无；master 0 = 旋钮 / 否则电平 + 1；
         * meter = 8 log2|peak|）。页接口 `sloop_ui_live_punch()` 另以 0 = 无、1..27 = 效果 + 1 编码。
         * 电平表**读即消费**峰值（每拍状态层同步已经读一次，这里是诊断的第二读者）。 */
        sloop_live_t live;
        sloop_seq_live_read(&live);
        printf("ENG LIVE punch=%d throws=%u master=%u recs=0x%02X meter=%u,%u,%u,%u\n",
               (int)live.punch, (unsigned)live.throws, (unsigned)live.master, (unsigned)live.recs,
               (unsigned)live.meter[0], (unsigned)live.meter[1], (unsigned)live.meter[2],
               (unsigned)live.meter[3]);
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[1], "step") == 0) {
        uint32_t k, idx;
        if (!eng_uint(argv[2], 2, &k) || !eng_uint(argv[3], 63, &idx)) {
            printf("用法: ENG STEP <track=0..2> <idx=0..63>\n");
            return 1;
        }
        sloop_step_t st;
        sloop_core_read_step(k, idx, &st);
        printf("ENG STEP k=%u i=%u n=%u note=%u,%u,%u,%u vel=%u time=%u flags=%u lvl=%u rat=%u micro=%d fill=%u\n",
               (unsigned)k, (unsigned)idx, (unsigned)st.n, (unsigned)st.note[0], (unsigned)st.note[1],
               (unsigned)st.note[2], (unsigned)st.note[3], (unsigned)st.vel, (unsigned)st.time,
               (unsigned)st.flags, (unsigned)st.lvl, (unsigned)st.rat, (int)st.micro, (unsigned)st.fill);
        return 0;
    }
    if (argc == 5 && strcasecmp(argv[1], "desc") == 0) {
        /* 描述符投影抽样（scripts/desc-check.py 对端）：scope=track → TP[id]；
         * global → GP[id]；engine → ENGINES[engine]->edit[id]，engine=12 为鼓轨
         * 哨兵（id=0 → DRUM_KIT_DESC）；live → sloop_core_desc_track_live（上游
         * track_desc：随该轨的 P_ITYPE/P_ESYNC/引擎模式的 label/names/unit，第二个
         * 参数是轨号 0..3）。label/unit/first/last 加引号（上游 label
         * 可含空格，如 "INS A"），空单位/无枚举名打印 "-"。 */
        uint32_t engine = 0, id = 0;
        sloop_desc_scope_t scope = SLOOP_DESC_TRACK;
        const char *scope_name = NULL;
        if (strcasecmp(argv[2], "live") == 0) {
            sloop_desc_t d;
            /* 轨/ id 的上界交给 sloop_core_desc_track_live（越界回 ERR，与其它 scope 同一令牌） */
            if (!eng_uint(argv[3], 255, &engine) || !eng_uint(argv[4], 255, &id)) {
                printf("用法: ENG DESC live <track=0..3> <id=0..70>（越界值回 ERR）\n");
                return 1;
            }
            if (!sloop_core_desc_track_live((uint8_t)engine, id, &d)) {
                printf("ENG DESC ERR scope=live track=%u id=%u\n", (unsigned)engine, (unsigned)id);
                return 1;
            }
            printf("ENG DESC scope=live track=%u id=%u label=\"%s\" fmt=%u min=%d max=%d def=%d unit=\"%s\" enums=%u first=\"%s\" last=\"%s\"\n",
                   (unsigned)engine, (unsigned)id, d.label != NULL ? d.label : "-", (unsigned)d.fmt,
                   (int)d.min, (int)d.max, (int)d.def, d.unit != NULL ? d.unit : "-", (unsigned)d.enum_count,
                   d.enum_count > 0 ? d.enums[0] : "-", d.enum_count > 0 ? d.enums[d.enum_count - 1] : "-");
            return 0;
        }
        if (strcasecmp(argv[2], "track") == 0) {
            scope = SLOOP_DESC_TRACK;
            scope_name = "track";
        } else if (strcasecmp(argv[2], "global") == 0) {
            scope = SLOOP_DESC_GLOBAL;
            scope_name = "global";
        } else if (strcasecmp(argv[2], "engine") == 0) {
            scope = SLOOP_DESC_ENGINE;
            scope_name = "engine";
        }
        if (scope_name == NULL || !eng_uint(argv[3], 255, &engine) || !eng_uint(argv[4], 255, &id)) {
            printf("用法: ENG DESC <track|global|engine> <engine=0..12> <id=0..255>|DESC live <track=0..3> <id=0..70>（engine=12 为鼓轨 kit 哨兵；越界值回 ERR）\n");
            return 1;
        }
        sloop_desc_t d;
        if (!sloop_core_desc(scope, engine, id, &d)) {
            printf("ENG DESC ERR scope=%s engine=%u id=%u\n", scope_name, (unsigned)engine, (unsigned)id);
            return 1;
        }
        printf("ENG DESC scope=%s engine=%u id=%u label=\"%s\" fmt=%u min=%d max=%d def=%d unit=\"%s\" enums=%u first=\"%s\" last=\"%s\"\n",
               scope_name, (unsigned)engine, (unsigned)id, d.label != NULL ? d.label : "-", (unsigned)d.fmt,
               (int)d.min, (int)d.max, (int)d.def, d.unit != NULL ? d.unit : "-", (unsigned)d.enum_count,
               d.enum_count > 0 ? d.enums[0] : "-", d.enum_count > 0 ? d.enums[d.enum_count - 1] : "-");
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "out") == 0) {
        printf("ENG OUT muted=%d\n", sloop_core_output_muted() ? 1 : 0);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "mem") == 0) {
        /* 阶段 3 内存门禁：UI 起来后的 idle 内部堆须 ≥60KB（spec §4） */
        printf("ENG MEM internal_free=%u internal_min=%u psram_free=%u psram_min=%u\n",
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "freeze") == 0 &&
        (strcasecmp(argv[2], "on") == 0 || strcasecmp(argv[2], "off") == 0)) {
        /* 诊断（评审 minor 1 的可测入口；**必须成对**）：冻结引擎读写（与 `ENG SELFTEST`
         * 内部同一入口）——冻结期间 read 返回冻结快照、写 API 丢弃、`ENG PRESET` 回
         * `ERR frozen`（不打印零向量）。`ENG SELFTEST` 会自行成对执行，无需手动冻结；
         * 手动 on 之后务必 off，否则引擎编辑/UI 投影停在冻结时刻。 */
        bool on = strcasecmp(argv[2], "on") == 0;
        sloop_core_diag_freeze(on);
        printf("ENG FREEZE %s\n", on ? "on" : "off");
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "perf") == 0) return eng_perf();
    if (argc == 2 && strcasecmp(argv[1], "power") == 0) return eng_power();
    printf("用法: ENG INFO|SNAP|OUT|STEP <track=0..2> <idx=0..63>|SMOKE|SELFTEST [case]|TRACK <k> <engine> <preset>|PRESET <k> <engine> <preset>|TRIG <synth|drum> <a> <b>|DESC <track|global|engine> <engine> <id>|DESC live <track> <id>|PERF|POWER|MEM|AUDIO [ON|OFF]|FREEZE <on|off>（诊断，成对）\n");
    return 1;
}

/* 上游 P_* 与 G_* 枚举镜像（仅诊断回显用；数值与 params.c 的枚举顺序一致，漂移会被
 * ENG DESC/PARAM 与设备断言暴露）。P_E0 = P_COUNT - 8：TP 表末尾 8 个引擎槽的起点。 */
enum {
    CONSOLE_P_LEVEL = 0, CONSOLE_P_ATK = 1, CONSOLE_P_DEC = 2, CONSOLE_P_SUS = 3,
    CONSOLE_P_REL = 4, CONSOLE_P_SLEN = 29, CONSOLE_P_MUTE = 40,
    CONSOLE_P_E0 = 63, /* = SLOOP_CORE_P_COUNT - 8（TP 表之后 8 个引擎槽的起点） */
    CONSOLE_G_BPM = 0, CONSOLE_G_SWING = 1,
};

/* STATE 排障入口：打印 AppState（UI 渲染源），与 ENG SNAP（引擎真值）互补。
 * 选轨/mute/solo 已是引擎真值，两处输出同源（sync 无状态层例外）；参数投影
 * p[]/g[] 抽样打印（P_LEVEL/P_ATK/P_DEC/P_SUS/P_REL/P_SLEN/P_MUTE + G_BPM/G_SWING）。
 * 既有行只在行尾追加 seq_status；`STATE SNAP FULL` 才另起 step/dstep 详细行，默认保持
 * 既有响应体量。P4-E 起行尾另带 settings/平台投影（set_* / sys_*；set_dirty=1 与
 * set_nvs=1 表示等待 1s 任务的静默窗口落盘）。 */
static int state_command(int argc, char **argv)
{
    if ((argc == 2 && strcasecmp(argv[1], "snap") == 0) ||
        (argc == 3 && strcasecmp(argv[1], "snap") == 0 && strcasecmp(argv[2], "full") == 0)) {
        const bool full = argc == 3;
        app_state_t st;
        state_get_copy(&st);
        static const char *const REC_NAME[] = {"off", "armed", "recording", "count_in", "free_take"};
        const char *rec = st.rec.state <= SEQ_REC_FREE_TAKE ? REC_NAME[st.rec.state] : "?";
        printf("STATE SNAP page=%u focus_track=%u focus_step=%u layer_held=0x%02X selected_track=%u last_note=%u bpm=%u playing=%u window_bank=%u window_start=%u window_len=%u seq_status=%u rec=%s rec_track=%u rec_quant=%u rec_tempo=%u rec_count=%u rec_bars=%u dsyn_kit=%u dsyn_lane=%u dsyn_dirty=%u fm6p_slot=%u fm6p_engine_ok=%u sys_bright=%u sys_vol=%u sys_out=%u set_palette=%u set_lowcut=%u set_zoom=%u set_lights=%u set_theme=%u set_reso=%u set_dirty=%u set_nvs=%u selftest_req=%u selftest_done=%u selftest_ran=%u selftest_failed=%u\n",
               (unsigned)st.page, (unsigned)st.focus_track, (unsigned)st.focus_step,
               (unsigned)st.layer_held, (unsigned)st.core.selected_track, (unsigned)st.last_note,
               (unsigned)st.core.bpm, (unsigned)st.core.playing, (unsigned)st.window.bank,
               (unsigned)st.window.window_start, (unsigned)st.window.window_len,
               (unsigned)st.seq_status, rec, (unsigned)st.rec.track,
               (unsigned)st.rec.quant_off, (unsigned)st.rec.tempo_mode,
               (unsigned)st.rec.count_mode, (unsigned)st.rec.take_bars,
               (unsigned)st.dsyn.kit, (unsigned)st.dsyn.lane, (unsigned)st.dsyn.dirty,
               (unsigned)st.fm6p.slot, (unsigned)st.fm6p.engine_ok,
               (unsigned)st.sys.bright, (unsigned)st.sys.vol, (unsigned)st.sys.out,
               (unsigned)st.settings.palette, (unsigned)st.settings.lowcut,
               (unsigned)st.settings.zoom, (unsigned)st.settings.lights,
               (unsigned)st.settings.theme_on, (unsigned)st.settings.reso,
               (unsigned)st.settings.dirty, (unsigned)st.sys.nvs_dirty,
               (unsigned)st.selftest_req, (unsigned)st.selftest_done,
               (unsigned)st.selftest_ran, (unsigned)st.selftest_failed);
        for (uint32_t k = 0; k < 4; k++) {
            printf("STATE SNAP trk k=%u mute=%u solo=%u\n", (unsigned)k,
                   (unsigned)st.core.trk[k].mute, (unsigned)st.core.trk[k].solo);
        }
        printf("STATE SNAP param trk=%u level=%d atk=%d dec=%d sus=%d rel=%d slen=%d mute=%d\n",
               (unsigned)st.core.selected_track, (int)st.p[CONSOLE_P_LEVEL], (int)st.p[CONSOLE_P_ATK],
               (int)st.p[CONSOLE_P_DEC], (int)st.p[CONSOLE_P_SUS], (int)st.p[CONSOLE_P_REL],
               (int)st.p[CONSOLE_P_SLEN], (int)st.p[CONSOLE_P_MUTE]);
        printf("STATE SNAP global bpm=%d swing=%d\n", (int)st.g[CONSOLE_G_BPM],
               (int)st.g[CONSOLE_G_SWING]);
        if (full) {
        for (uint32_t k = 0; k < 3; k++) {
            for (uint32_t c = 0; c < APP_STATE_STEPS; c++) {
                printf("STATE SNAP step k=%u c=%u i=%u n=%u note=%u,%u,%u,%u vel=%u time=%u flags=%u lvl=%u rat=%u micro=%d fill=%u\n",
                       (unsigned)k, (unsigned)c, (unsigned)(st.window.window_start + c),
                       (unsigned)st.core.step[k][c].n, (unsigned)st.core.step[k][c].note[0],
                       (unsigned)st.core.step[k][c].note[1], (unsigned)st.core.step[k][c].note[2],
                       (unsigned)st.core.step[k][c].note[3], (unsigned)st.core.step[k][c].vel,
                       (unsigned)st.core.step[k][c].time, (unsigned)st.core.step[k][c].flags,
                       (unsigned)st.core.step[k][c].lvl, (unsigned)st.core.step[k][c].rat,
                       (int)st.core.step[k][c].micro, (unsigned)st.core.step[k][c].fill);
            }
        }
        for (uint32_t c = 0; c < APP_STATE_STEPS; c++) {
            printf("STATE SNAP dstep c=%u i=%u on=%u lvl=%u rat=%u\n", (unsigned)c,
                   (unsigned)(st.window.window_start + c), (unsigned)st.core.dstep[c].on,
                   (unsigned)st.core.dstep[c].lvl, (unsigned)st.core.dstep[c].rat);
        }
        }
        return 0;
    }
    printf("用法: STATE SNAP [FULL]（AppState 页面/焦点/层键、步窗、seq_status、参数投影；FULL 追加详细步）\n");
    return 1;
}

/* PARAM 诊断注入（阶段 4 P4-A Task 9 的设备断言入口）：走与 UI 编辑相同的状态层
 * 路径（CMD_SET_PARAM / CMD_SET_PARAM_BATCH → sloop_core_set_params），写完回读
 * 引擎真值。`PARAM <id>`（无值）是只读形式：打印当前真值 + 描述符范围（参数页
 * 编辑生效的断言入口，不改任何状态）；`PARAM GLOBAL <id> [<value>]` 是全局参数
 * （song.g[]）的读/写入口（与 GLOBAL 参数页同一状态层命令 CMD_SET_GLOBAL）。
 * id 合法性按 desc 契约预判（TRACK scope
 * 覆盖 id < P_E0；P_E0..P_E7 是引擎槽：鼓轨用哨兵 SLOOP_CORE_NENGINES）——钳位不在
 * 本层做，引擎按同一描述符钳位，回显的 applied 即钳位结果。value 接受任意 int16。 */
static bool param_parse_value(const char *text, int16_t *value)
{
    char *end = NULL;
    long parsed = strtol(text, &end, 0);
    if (end == text || *end != '\0' || parsed < INT16_MIN || parsed > INT16_MAX) return false;
    *value = (int16_t)parsed;
    return true;
}

static bool param_id_valid(uint32_t engine, uint32_t id, sloop_desc_t *desc)
{
    const uint32_t p_e0 = SLOOP_CORE_P_COUNT - 8u; /* 上游 P_E0（8 个引擎槽的起点） */
    if (id < p_e0) return sloop_core_desc(SLOOP_DESC_TRACK, 0, id, desc);
    if (id >= SLOOP_CORE_P_COUNT) return false;
    return sloop_core_desc(SLOOP_DESC_ENGINE, engine, id - p_e0, desc);
}

/* PARAM 的回读永远是本地引擎（联动下是冻结会话）：applied= 不是 FM-1 的真值，回显加 mode 标记；
 * FM-1 真值用 `SYNC SNAP` / `FM1 GET` 读。 */
static const char *param_mode_note(void)
{
    return state_mode() == APP_MODE_COMPANION ? " mode=companion" : "";
}

static int param_command(int argc, char **argv)
{
    sloop_core_snapshot_t snap;
    sloop_core_read(&snap); /* 选中轨与引擎号（鼓轨 = 哨兵）取自引擎真值 */
    uint32_t track = snap.selected_track < APP_STATE_TRACKS ? snap.selected_track : 0;
    uint32_t engine = track == 3u ? SLOOP_CORE_NENGINES : snap.trk[track].engine;
    int16_t p[SLOOP_CORE_P_COUNT], g[SLOOP_CORE_G_COUNT];

    /* PARAM GLOBAL <id> [<value>]：全局参数（song.g[]）的读/写诊断入口。写经状态层
     * CMD_SET_GLOBAL（与 GLOBAL 参数页同一路径，钳位在引擎）；读是只读回显。 */
    if ((argc == 3 || argc == 4) && strcasecmp(argv[1], "global") == 0) {
        uint32_t id;
        sloop_desc_t d;
        if (!eng_uint(argv[2], 0xFFFFu, &id) ||
            !sloop_core_desc(SLOOP_DESC_GLOBAL, 0, id, &d)) {
            printf("PARAM ERR global id=%s reason=invalid_id\n", argv[2]);
            return 1;
        }
        if (argc == 4) {
            int16_t value;
            if (!param_parse_value(argv[3], &value)) {
                printf("用法: PARAM GLOBAL <id> [<value>]\n");
                return 1;
            }
            const edit_cmd_t cmd = { .type = CMD_SET_GLOBAL, .a = id, .v = (uint16_t)value };
            state_apply(&cmd);
            sloop_core_read_params(track, NULL, g);
            printf("PARAM GLOBAL id=%u value=%d applied=%d min=%d max=%d%s\n", (unsigned)id,
                   (int)value, (int)g[id], (int)d.min, (int)d.max, param_mode_note());
            return 0;
        }
        sloop_core_read_params(track, NULL, g);
        printf("PARAM GLOBAL id=%u value=%d min=%d max=%d%s\n", (unsigned)id, (int)g[id],
               (int)d.min, (int)d.max, param_mode_note());
        return 0;
    }

    if (argc == 2 && strcasecmp(argv[1], "batch") != 0) {
        /* 只读：PARAM <id> 打印选中轨该参数的引擎真值与描述符范围（不写） */
        uint32_t id;
        sloop_desc_t d;
        if (!eng_uint(argv[1], 0xFFFFu, &id)) {
            printf("用法: PARAM <id> [<value>] | PARAM GLOBAL <id> [<value>] | PARAM BATCH <id> <value> ... | PARAM RAW <id> <value>\n");
            return 1;
        }
        if (!param_id_valid(engine, id, &d)) {
            printf("PARAM ERR track=%u id=%u reason=invalid_id\n", (unsigned)track, (unsigned)id);
            return 1;
        }
        sloop_core_read_params(track, p, g);
        printf("PARAM track=%u id=%u value=%d min=%d max=%d%s\n", (unsigned)track, (unsigned)id,
               (int)p[id], (int)d.min, (int)d.max, param_mode_note());
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "batch") != 0) {
        uint32_t id;
        int16_t value;
        sloop_desc_t d;
        if (!eng_uint(argv[1], 0xFFFFu, &id) || !param_parse_value(argv[2], &value)) {
            printf("用法: PARAM <id> [<value>] | PARAM GLOBAL <id> [<value>] | PARAM BATCH <id> <value> ... | PARAM RAW <id> <value>\n");
            return 1;
        }
        if (!param_id_valid(engine, id, &d)) {
            printf("PARAM ERR track=%u id=%u reason=invalid_id\n", (unsigned)track, (unsigned)id);
            return 1;
        }
        const edit_cmd_t cmd = { .type = CMD_SET_PARAM, .a = track, .b = id, .v = (uint16_t)value };
        state_apply(&cmd);
        sloop_core_read_params(track, p, g);
        printf("PARAM track=%u id=%u value=%d applied=%d min=%d max=%d%s\n", (unsigned)track,
               (unsigned)id, (int)value, (int)p[id], (int)d.min, (int)d.max, param_mode_note());
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[1], "raw") == 0) {
        uint32_t id;
        int16_t value;
        if (!eng_uint(argv[2], 0xFFFFu, &id) || !param_parse_value(argv[3], &value)) {
            printf("用法: PARAM <id> [<value>] | PARAM GLOBAL <id> [<value>] | PARAM BATCH <id> <value> ... | PARAM RAW <id> <value>\n");
            return 1;
        }
        /* 旁路：不做 desc 预判，直接经状态层命令到引擎批量入口——用于设备上复验
         * 引擎对无描述符 id（越界 / 鼓轨 P_E1..P_E7）的逐条忽略。applied 是回读到
         * 的现有值（id 超出 p[] 范围时打印 n/a），与 value 不同即证明未写。 */
        const edit_cmd_t cmd = { .type = CMD_SET_PARAM, .a = track, .b = id, .v = (uint16_t)value };
        state_apply(&cmd);
        sloop_core_read_params(track, p, g);
        if (id < SLOOP_CORE_P_COUNT) {
            printf("PARAM RAW track=%u id=%u value=%d applied=%d%s\n", (unsigned)track,
                   (unsigned)id, (int)value, (int)p[id], param_mode_note());
        } else {
            printf("PARAM RAW track=%u id=%u value=%d applied=n/a%s\n", (unsigned)track,
                   (unsigned)id, (int)value, param_mode_note());
        }
        return 0;
    }
    if (argc >= 4 && strcasecmp(argv[1], "batch") == 0 && ((argc - 2) % 2) == 0) {
        uint32_t n = (uint32_t)(argc - 2) / 2u;
        sloop_param_pair_t pairs[APP_STATE_PARAM_BATCH_MAX];
        sloop_desc_t d;
        if (n > APP_STATE_PARAM_BATCH_MAX) {
            printf("PARAM ERR n=%u reason=too_many max=%u\n", (unsigned)n,
                   (unsigned)APP_STATE_PARAM_BATCH_MAX);
            return 1;
        }
        for (uint32_t i = 0; i < n; i++) {
            uint32_t id;
            int16_t value;
            if (!eng_uint(argv[2 + 2u * i], 0xFFFFu, &id) ||
                !param_parse_value(argv[3 + 2u * i], &value)) {
                printf("用法: PARAM <id> [<value>] | PARAM GLOBAL <id> [<value>] | PARAM BATCH <id> <value> ... | PARAM RAW <id> <value>\n");
                return 1;
            }
            if (!param_id_valid(engine, id, &d)) {
                printf("PARAM ERR track=%u id=%u reason=invalid_id\n", (unsigned)track, (unsigned)id);
                return 1;
            }
            pairs[i].id = (uint8_t)id;
            pairs[i].v = value;
        }
        const edit_cmd_t cmd = { .type = CMD_SET_PARAM_BATCH, .a = track, .p = pairs, .n = n };
        state_apply(&cmd);
        sloop_core_read_params(track, p, g);
        printf("PARAM BATCH track=%u n=%u", (unsigned)track, (unsigned)n);
        for (uint32_t i = 0; i < n; i++) {
            printf(" id=%u value=%d applied=%d", (unsigned)pairs[i].id, (int)pairs[i].v,
                   (int)p[pairs[i].id]);
        }
        printf("\n");
        return 0;
    }
    printf("用法: PARAM <id> [<value>] | PARAM GLOBAL <id> [<value>] | PARAM BATCH <id> <value> ... | PARAM RAW <id> <value>（选中轨，经状态层参数命令；钳位在引擎；无 value 时只读回显）\n");
    return 1;
}

/* UI 切页（注入用）：UI <mixer|seq|live|sound|analog|fm6|sample|dsyn|fm6p|projects|presets|song|system|tools|device>
 * （PLAY/TRANSPORT/STEP/GLOBAL/FX/MOD/SCALE/VOICE 是退役空位：`UI play` / `UI transport` / `UI tracks` 回
 * `UI ERR page`，`UI step` 等保留的页名回 `UI ERR not_registered <id>`；`UI FORCEFAIL 0/3` 也**不行**——
 * 未注册页的回显是 `UI ERR forcefail (ESP_ERR_INVALID_ARG)`）；无参打印当前页。
 * `analog` / `fm6` 是 SOUND 的别名（P4-F Task 5：独立 FM6 页删除、ANALOG 页改为通用引擎页）。
 * 切页本身在 sloop_ui 内部加 LVGL 锁；这里只做参数解析与回显。
 * UI QUIESCE <on|off>：手动复验诊断期静默（`ENG SELFTEST` 内部同一入口）——
 * 用于验证 KEY/TAP 在静默期被拒、恢复后 UI 定时器重新刷新。
 * UI MEM：页面注册表/懒建池水位（ADR-008；每页 est 预算 vs 实测 delta）。
 * UI SOUND CARD|SCROLL|STATS|KNOB|FOCUS|CARDTOGGLE|PICK：SOUND 仪表盘的槽定位/滚动/统计/槽级旋钮注入/
 * 焦点读写/卡片折叠/引擎·预置·kit 选择器（5B-1 Task 3/4/6，见 ui_sound_command；裸 `UI sound` 仍是切页）。
 * UI MIXER LEVEL <k>：读**任意**轨的电平（5B-2；`PARAM` 只作用于选中轨，读不了别的轨）。
 * UI FORCEFAIL <page> [on|off]：强制该页构建失败（验证失败可见性）。已建当前页
 * 立即重建到失败态（注入当场消费）；已建非当前页回到未建态（注入待命）；未建页挂起
 * 到下一次构建；off 只撤销未消费的注入。
 * UI WINDOW [<start> <len>]：步窗（AppState 的 UI 局部态）——start 为引擎绝对步号
 * （向下对齐 16、钳位 0..48，bank = start/16），len 1..16；无参打印当前窗口。
 * 状态层经 CMD_SET_WINDOW 落地并立即重取窗口列投影，Sequencer 页下一拍刷新。 */
static const char *const k_page_names[APP_STATE_PAGES] = {
    /* PLAY（id 0）/ TRANSPORT（id 3）5D-2 Task 6 退役：`UI play` / `UI transport` 不再匹配
     * ⇒ `UI ERR page`（与 `UI tracks` 同一口径）。槽位放**占位名** `retired0`/`retired3`——它们
     * 可被 `UI retired0` 匹配（回 `UI ERR not_registered 0/3`），只用于页名查找与打印；不是页名，
     * 脚本与用户都不应使用（`UI FORCEFAIL 0/3` 因页未注册回 `UI ERR forcefail …`）。STEP（id 2）5D-1b 退役后页名保留
     * （`UI step` → not_registered），是另一种先例。 */
    "retired0", "mixer",
    /* STEP（id 2）：5D-1b 退役的旧 STEP 页（Sequencer 页取代）——不注册，`UI step` / `UI 2` 回
     * not_registered；页名保留让 id 与日志照旧 */
    "step", "retired3", "global", "fx", "sound", "unused", "sample",
    "projects", "presets", "song",
    /* SYNTH 组（P4-D Task 8：SAMPLE 随组表移入；DSYN 是 Task 9 的实体页，
     * FM6P 由 Task 10 换成实体页） */
    "dsyn", "fm6p", "system",
    /* 5B-1 退役的族页 MOD / SCALE / VOICE（原 EDIT 组 chip 页，P4-F Task 4）：不注册，
     * `UI <页名>` 回 not_registered；页名保留让 id 与日志照旧 */
    "mod", "scale", "voice",
    /* TOOLS（P4-F Task 6）：MIX 组第 3 张子签 */
    "tools",
    /* DEVICE（5B-3）：SYS 组第 2 张子签（FM-1 链路状态只读页）；精确大写的 `UI DEVICE` 是
     * 只读打印子命令（见 ui_command），其它大小写仍是切页 */
    "device",
    /* SEQUENCER（5D-1a）：SEQ 组第 1 张子签（鼓格 + 控制条） */
    "seq",
    /* LIVE（5D-2 Task 4）：SEQ 组第 2 张子签（工具条 + 混音卡 + 27 个 punch 垫；5D-2 Task 6 起
     * SEQ = {SEQUENCER, LIVE}） */
    "live",
    /* PATTERNS（5E-5 Task 24）：SEQ 组第 3 张子签（MIDI pattern 库） */
    "patterns",
    /* RECORDER（5E-6 Task 31）：REC 组唯一页（第 9 组）；`UI recorder` / `UI TAB REC` */
    "recorder",
};
_Static_assert(sizeof(k_page_names) / sizeof(k_page_names[0]) == APP_STATE_PAGES,
               "console 页名表与 app_page_t/APP_STATE_PAGES 不同步");

/* console 页名别名（P4-F Task 5）：SOUND 页（id 沿用 APP_PAGE_ANALOG）取代了独立的
 * ANALOG 与 FM6 两页，旧页名继续指向 SOUND（既有脚本/肌肉记忆不改）。id 7
 * （APP_PAGE_FM6）是空位——k_page_names[7] 只是打印占位，`UI unused`/`UI 7` 回
 * not_registered；别名先于页名表匹配，故 `UI fm6` 不会落到 id 7。 */
static const struct {
    const char *alias;
    uint8_t page;
} k_page_aliases[] = {
    {"analog", APP_PAGE_ANALOG},
    {"fm6", APP_PAGE_ANALOG},
};

/* 页名（不区分大小写；别名优先）或十进制页号 → 页 id；失败返回 false */
static bool ui_parse_page(const char *arg, uint8_t *out)
{
    for (size_t i = 0; i < sizeof(k_page_aliases) / sizeof(k_page_aliases[0]); i++) {
        if (strcasecmp(arg, k_page_aliases[i].alias) == 0) {
            *out = k_page_aliases[i].page;
            return true;
        }
    }
    for (uint8_t i = 0; i < APP_STATE_PAGES; i++) {
        if (strcasecmp(arg, k_page_names[i]) == 0) {
            *out = i;
            return true;
        }
    }
    char *end = NULL;
    unsigned long v = strtoul(arg, &end, 10);
    if (end == arg || *end != '\0' || v >= APP_STATE_PAGES) return false;
    *out = (uint8_t)v;
    return true;
}

static int ui_mem_dump(void)
{
    sloop_ui_pool_stats_t ps;
    esp_err_t ret = sloop_ui_page_pool_stats(&ps);
    if (ret == ESP_ERR_INVALID_STATE) {
        printf("UI ERR not_started\n");
        return 1;
    }
    if (ret == ESP_ERR_TIMEOUT) {
        printf("UI ERR lock_timeout\n");
        return 1;
    }
    if (ret != ESP_OK) {
        printf("UI ERR mem (%s)\n", esp_err_to_name(ret));
        return 1;
    }
    static const char *const states[] = {"unbuilt", "built", "failed"};
    uint32_t sum_est = 0;
    for (uint8_t i = 0; i < ps.registered; i++) sum_est += ps.pages[i].est_bytes;
    printf("UI MEM pool_used=%u pool_free=%u pool_total=%u registered=%u built=%u failed=%u sum_est=%u reserve=%d group=%s lvgl_stack_free=%u\n",
           (unsigned)ps.pool_used, (unsigned)ps.pool_free, (unsigned)ps.pool_total,
           (unsigned)ps.registered, (unsigned)ps.built, (unsigned)ps.failed, (unsigned)sum_est,
           (int)(ps.pool_total - sum_est),
           ps.current_group < ps.group_count ? ps.groups[ps.current_group].name : "-",
           (unsigned)ps.lvgl_stack_free);
    /* 分组水位（ADR-005 §5）：sum_est = 组内已注册成员 est（静态预算），
     * sum_delta = 组内已建成员的池增量；离开组后 built/sum_delta 回 0。
     * build_ms = 最近一次跨组进入/组内首建的耗时（≤100ms 预算口径）。 */
    for (uint8_t g = 0; g < ps.group_count; g++) {
        const sloop_ui_group_stat_t *gr = &ps.groups[g];
        printf("UI MEM GROUP %s built=%u sum_est=%u sum_delta=%u build_ms=%u\n", gr->name,
               (unsigned)gr->built, (unsigned)gr->sum_est, (unsigned)gr->sum_delta,
               (unsigned)gr->build_ms);
    }
    for (uint8_t i = 0; i < ps.registered; i++) {
        const sloop_ui_page_stat_t *p = &ps.pages[i];
        printf("UI MEM page id=%u title=%s state=%s est=%u delta=%d build_ms=%u\n", (unsigned)p->id,
               p->title, states[p->state < 3 ? p->state : 0], (unsigned)p->est_bytes,
               (int)p->delta_bytes, (unsigned)p->build_ms);
    }
    return 0;
}

/* 页状态名（`UI MEM`/`UI FORCEFAIL` 回显共用）；未注册或统计失败返回固定串 */
static const char *ui_page_state_name(uint8_t page)
{
    static const char *const states[] = {"unbuilt", "built", "failed"};
    sloop_ui_pool_stats_t ps;
    if (sloop_ui_page_pool_stats(&ps) != ESP_OK) return "?";
    for (uint8_t i = 0; i < ps.registered; i++) {
        if (ps.pages[i].id != page) continue;
        return states[ps.pages[i].state < 3 ? ps.pages[i].state : 0];
    }
    return "not_registered";
}

/* UI LOCKHOLD <ms>（调试注入，验证 quiesce 失败路径）：辅助任务持 LVGL 锁 ms
 * 毫秒（≥1100），命令等持锁确认后返回；紧随其后的 `ENG SELFTEST` 会在 quiesce
 * 阶段等锁 1s 超时，以 `result=FAIL reason=quiesce` 拒绝（UI 继续运行，不冻结引擎）。 */
static volatile bool s_lockhold_held;

static void lockhold_task(void *arg)
{
    uint32_t ms = (uint32_t)(uintptr_t)arg;
    if (bsp_display_lock(1000)) {
        s_lockhold_held = true;
        vTaskDelay(pdMS_TO_TICKS(ms));
        bsp_display_unlock();
    }
    s_lockhold_held = false;
    vTaskDelete(NULL);
}

static int ui_lockhold_command(const char *arg)
{
    char *end = NULL;
    long ms = strtol(arg, &end, 10);
    if (end == arg || *end != '\0' || ms < 1100 || ms > 30000) {
        printf("用法: UI LOCKHOLD <ms=1100..30000>（辅助任务持 LVGL 锁，quiesce 锁超时探针）\n");
        return 1;
    }
    s_lockhold_held = false;
    if (xTaskCreate(lockhold_task, "ui_lockhold", 2048, (void *)(uintptr_t)ms, 3, NULL) != pdPASS) {
        printf("UI ERR lockhold (task)\n");
        return 1;
    }
    for (int i = 0; i < 100 && !s_lockhold_held; i++) vTaskDelay(pdMS_TO_TICKS(10));
    if (!s_lockhold_held) {
        printf("UI LOCKHOLD ERR not_acquired\n");
        return 1;
    }
    printf("UI LOCKHOLD ms=%ld held=1\n", ms);
    return 0;
}

/* UI SOUND CARD <n> SLOT <m> | SCROLL [<y>] | STATS | KNOB <flat> <press|drag> <dx> <dy>
 * | FOCUS [<flat>] | CARDTOGGLE <n> | PICK [<n>]（5B-1 Task 3/4/6）：SOUND 仪表盘的槽定位、滚动、统计、
 * 槽级旋钮注入、
 * 焦点读写与卡片折叠。槽用成员表的扁平下标；TAP/注入要的矩形是屏幕绝对坐标（含 72px 页签条）。
 * 当前页不是仪表盘 `UI ERR sound (not_dashboard)`、页对象未建 `(not_built)`、参数/下标不合法
 * `(invalid)`、槽在当前上下文不存在（KNOB / FOCUS <n>）或选择器没有这一行（PICK <n>）`(absent)`、
 * 选择器未打开（PICK <n>）`(not_built)`。裸 `UI sound` 仍是**切页**、
 * `UI sound CHIP` 仍走 chip 段（本函数只在第三个词是这些子命令时被调）。 */
static int ui_sound_err(esp_err_t ret)
{
    if (ret == ESP_ERR_TIMEOUT) {
        printf("UI ERR lock_timeout\n");
    } else {
        printf("UI ERR sound (%s)\n", ret == ESP_ERR_INVALID_STATE ? "not_built" : "invalid");
    }
    return 1;
}

/* 焦点不存在（当前上下文没有这个槽 / 没有任何存在槽）：与「参数写错」分开的令牌 */
static int ui_sound_absent(void)
{
    printf("UI ERR sound (absent)\n");
    return 1;
}

/* `UI SOUND FOCUS` 的读回显：焦点槽（页面层保证是存在的槽）+ 卡片/卡内槽 + 名称 */
static int ui_sound_focus_print(void)
{
    uint16_t flat = 0;
    uint8_t card = 0, slot = 0;
    esp_err_t ret = sloop_ui_sound_focus_get(&flat, &card, &slot);
    if (ret == ESP_ERR_NOT_FOUND) return ui_sound_absent();
    const char *label = "-";
    (void)sloop_ui_sound_slot_info(flat, NULL, NULL, NULL, NULL, &label, NULL, NULL);
    printf("UI SOUND FOCUS flat=%u card=%u slot=%u label=\"%s\"\n", (unsigned)flat, (unsigned)card,
           (unsigned)slot, label != NULL ? label : "-");
    return 0;
}

static int ui_sound_command(int argc, char **argv)
{
    if (sloop_ui_quiesced()) {
        printf("UI ERR quiesced\n");
        return 1;
    }
    if (!sloop_ui_sound_dashboard_active()) {
        printf("UI ERR sound (not_dashboard)\n");
        return 1;
    }

    if (argc == 3 && strcasecmp(argv[2], "stats") == 0) {
        int16_t max = 0;
        esp_err_t ret = sloop_ui_sound_scroll_get(NULL, &max);
        if (ret != ESP_OK) return ui_sound_err(ret);
        /* 卡片数 = 槽 0 落在成员表里的最大卡片下标 + 1（越界的卡片回 0xFFFF） */
        uint32_t cards = 0;
        while (cards <= UINT8_MAX && sloop_ui_sound_slot_index((uint8_t)cards, 0) != 0xFFFFu) cards++;
        printf("UI SOUND STATS cards=%u slots=%u scroll_max=%d collapsed=0x%04X\n", (unsigned)cards,
               (unsigned)sloop_ui_sound_slot_total(), (int)max, (unsigned)sloop_ui_sound_collapsed());
        return 0;
    }
    if ((argc == 3 || argc == 4) && strcasecmp(argv[2], "scroll") == 0) {
        if (argc == 4) {
            int32_t y = 0;
            if (!seq_int(argv[3], -100000, 100000, &y)) {
                printf("用法: UI SOUND SCROLL [<y>]（内容坐标的滚动量，钳位到 [0, max]）\n");
                return 1;
            }
            /* 先夹到 int16 再交给页面层钳位到 [0, max]：越界的大数 = 滚到底/顶 */
            if (y > INT16_MAX) y = INT16_MAX;
            if (y < INT16_MIN) y = INT16_MIN;
            esp_err_t ret = sloop_ui_sound_scroll_set((int16_t)y);
            if (ret != ESP_OK) return ui_sound_err(ret);
        }
        int16_t y = 0, max = 0;
        esp_err_t ret = sloop_ui_sound_scroll_get(&y, &max);
        if (ret != ESP_OK) return ui_sound_err(ret);
        printf("UI SOUND SCROLL y=%d max=%d\n", (int)y, (int)max);
        return 0;
    }
    if (argc == 6 && strcasecmp(argv[2], "card") == 0 && strcasecmp(argv[4], "slot") == 0) {
        uint32_t card = 0, slot = 0;
        if (!eng_uint(argv[3], UINT8_MAX, &card) || !eng_uint(argv[5], UINT8_MAX, &slot)) {
            printf("UI ERR sound (invalid)\n");
            return 1;
        }
        uint16_t flat = sloop_ui_sound_slot_index((uint8_t)card, (uint8_t)slot);
        if (flat == 0xFFFFu) {
            printf("UI ERR sound (invalid)\n");
            return 1;
        }
        uint8_t scope = 0, id = 0;
        const char *label = "-";
        bool locked = false;
        int16_t value = 0;
        esp_err_t ret = sloop_ui_sound_slot_info(flat, NULL, NULL, &scope, &id, &label, &locked, &value);
        if (ret == ESP_ERR_NOT_FOUND) {
            /* 成员表里有、当前上下文不存在的槽：回显占位，不算错误 */
            printf("UI SOUND SLOT card=%u slot=%u flat=%u present=0 scope=- id=- label=\"-\" "
                   "locked=0 value=0 x=0 y=0 w=0 h=0\n",
                   (unsigned)card, (unsigned)slot, (unsigned)flat);
            return 0;
        }
        if (ret != ESP_OK) return ui_sound_err(ret);
        int16_t x = 0, y = 0, w = 0, h = 0;
        ret = sloop_ui_sound_slot_rect(flat, &x, &y, &w, &h);
        if (ret != ESP_OK && ret != ESP_ERR_NOT_FOUND) return ui_sound_err(ret);
        printf("UI SOUND SLOT card=%u slot=%u flat=%u present=1 scope=%u id=%u label=\"%s\" locked=%u "
               "value=%d x=%d y=%d w=%d h=%d\n",
               (unsigned)card, (unsigned)slot, (unsigned)flat, (unsigned)scope, (unsigned)id,
               label != NULL ? label : "-", (unsigned)locked, (int)value, (int)x, (int)y, (int)w, (int)h);
        return 0;
    }
    if (argc == 7 && strcasecmp(argv[2], "knob") == 0) {
        /* dx/dy 相对槽圆心，可负；press = 记锚点（不改值），drag = 相对锚点的角度差 → 值差 */
        char *end = NULL;
        long flat = strtol(argv[3], &end, 0);
        bool bad = end == argv[3] || *end != '\0' || flat < 0 || flat > 0xFFFF;
        bool press = strcasecmp(argv[4], "press") == 0;
        long dx = 0, dy = 0;
        if (!bad && (press || strcasecmp(argv[4], "drag") == 0)) {
            end = NULL;
            dx = strtol(argv[5], &end, 0);
            bad = end == argv[5] || *end != '\0' || dx < -1000 || dx > 1000;
            end = NULL;
            dy = strtol(argv[6], &end, 0);
            bad = bad || end == argv[6] || *end != '\0' || dy < -1000 || dy > 1000;
        } else {
            bad = true;
        }
        if (bad) {
            printf("用法: UI SOUND KNOB <flat=成员表扁平下标> <press|drag> <dx> <dy>（dx/dy 相对槽圆心）\n");
            return 1;
        }
        /* 先分流「槽不存在」：它与环带外同为 ESP_ERR_NOT_FOUND，但令牌不同 */
        esp_err_t ret = sloop_ui_sound_slot_info((uint16_t)flat, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        if (ret == ESP_ERR_NOT_FOUND) {
            printf("UI ERR sound (absent)\n");
            return 1;
        }
        if (ret != ESP_OK) return ui_sound_err(ret);
        int16_t value = 0;
        ret = sloop_ui_sound_test_knob((uint16_t)flat, (int32_t)dx, (int32_t)dy, press, &value);
        const char *op = press ? "press" : "drag";
        if (ret == ESP_OK) {
            printf("UI SOUND KNOB flat=%u %s dx=%ld dy=%ld value=%d\n", (unsigned)flat, op, dx, dy,
                   (int)value);
            return 0;
        }
        if (ret == ESP_ERR_NOT_FOUND) {
            printf("UI SOUND KNOB flat=%u %s dx=%ld dy=%ld ignored (ring band)\n", (unsigned)flat, op,
                   dx, dy);
            return 1;
        }
        if (ret == ESP_ERR_NOT_ALLOWED) {
            printf("UI SOUND KNOB flat=%u %s dx=%ld dy=%ld ignored (locked)\n", (unsigned)flat, op, dx,
                   dy);
            return 1;
        }
        return ui_sound_err(ret);
    }
    if ((argc == 3 || argc == 4) && strcasecmp(argv[2], "focus") == 0) {
        if (argc == 4) {
            uint32_t flat = 0;
            if (!eng_uint(argv[3], 0xFFFF, &flat)) {
                printf("UI ERR sound (invalid)\n");
                return 1;
            }
            esp_err_t ret = sloop_ui_sound_focus_set((uint16_t)flat);
            if (ret == ESP_ERR_NOT_FOUND) return ui_sound_absent();
            if (ret != ESP_OK) return ui_sound_err(ret);
        }
        return ui_sound_focus_print();
    }
    /* 只认四种形式：PICK / PICK <n> / PICK press <x> <y> / PICK release <x> <y>，其余一律用法错误 */
    if (argc >= 3 && strcasecmp(argv[2], "pick") == 0) {
        /* 选择器（page_sound_picker.c）：无 n = 状态行；有 n = 列表第 n 行的文字/当前项/屏幕矩形 */
        /* `UI SOUND PICK press|release <x> <y>`：触摸注入（屏幕坐标），走与点击回调相同的按下/松手入口 */
        if (argc == 6 && (strcasecmp(argv[3], "press") == 0 || strcasecmp(argv[3], "release") == 0)) {
            int32_t x = 0, y = 0;
            if (!seq_int(argv[4], INT16_MIN, INT16_MAX, &x) || !seq_int(argv[5], INT16_MIN, INT16_MAX, &y)) {
                printf("UI ERR sound (invalid)\n");
                return 1;
            }
            bool press = strcasecmp(argv[3], "press") == 0;
            int8_t hit = sloop_ui_sound_picker_touch(press, (int16_t)x, (int16_t)y, NULL);
            printf("UI SOUND PICK %s x=%ld y=%ld %s\n", press ? "press" : "release", (long)x, (long)y,
                   hit == SLOOP_PICK_TOUCH_MOVED ? "moved" : hit == SLOOP_PICK_TOUCH_NO_PRESS ? "ignored (no press)"
                   : hit == SLOOP_PICK_TAP_HIT ? "hit" : hit == SLOOP_PICK_TAP_OUTSIDE ? "outside" : "blank");
            return hit == SLOOP_PICK_TAP_HIT ? 0 : 1;
        }
        if (argc != 3 && argc != 4) goto pick_usage;
        uint32_t n = 0;
        if (argc == 4 && !eng_uint(argv[3], UINT8_MAX, &n)) {
            printf("UI ERR sound (invalid)\n");
            return 1;
        }
        if (!sloop_ui_sound_picker_active()) {
            if (argc == 3) {
                printf("UI SOUND PICK open=0\n");
                return 0;
            }
            return ui_sound_err(ESP_ERR_INVALID_STATE);
        }
        uint8_t row = 0, engine = 0, highlight = 0, rows = 0;
        esp_err_t ret = sloop_ui_sound_pick_status(&row, &engine, &highlight, &rows);
        if (ret != ESP_OK) return ui_sound_err(ret);
        if (argc == 3) {
            printf("UI SOUND PICK open=1 row=%u engine=%u highlight=%u rows=%u\n", (unsigned)row,
                   (unsigned)engine, (unsigned)highlight, (unsigned)rows);
            return 0;
        }
        char text[32];
        bool current = false;
        ret = sloop_ui_sound_pick_info((uint8_t)n, text, sizeof(text), &current);
        if (ret == ESP_ERR_NOT_FOUND) return ui_sound_absent();
        if (ret != ESP_OK) return ui_sound_err(ret);
        int16_t x = 0, y = 0, w = 0, h = 0;
        ret = sloop_ui_sound_pick_rect((uint8_t)n, &x, &y, &w, &h);
        if (ret != ESP_OK) return ui_sound_err(ret);
        printf("UI SOUND PICK n=%u text=\"%s\" current=%u x=%d y=%d w=%d h=%d\n", (unsigned)n, text,
               (unsigned)current, (int)x, (int)y, (int)w, (int)h);
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[2], "cardtoggle") == 0) {
        uint32_t card = 0;
        /* 卡片数的判据同 STATS：槽 0 落在成员表里的卡片才存在 */
        if (!eng_uint(argv[3], UINT8_MAX, &card) ||
            sloop_ui_sound_slot_index((uint8_t)card, 0) == 0xFFFFu) {
            printf("UI ERR sound (invalid)\n");
            return 1;
        }
        esp_err_t ret = sloop_ui_sound_card_toggle((uint8_t)card);
        if (ret != ESP_OK) return ui_sound_err(ret);
        printf("UI SOUND CARDTOGGLE card=%u collapsed=%u\n", (unsigned)card,
               (unsigned)((sloop_ui_sound_collapsed() >> card) & 1u));
        return 0;
    }
pick_usage:
    printf("用法: UI SOUND CARD <n> SLOT <m> | SCROLL [<y>] | STATS | KNOB <flat> <press|drag> <dx> <dy>"
           " | FOCUS [<flat>] | CARDTOGGLE <n> | PICK [<n> | press <x> <y> | release <x> <y>]\n");
    return 1;
}

/* UI DEVICE（5B-3）：只读打印 AppState 的链路投影（state_link_t，每拍由 main.c 注册的
 * provider 从 usb_fm1/fm1_session 拷入），Device 页画的就是这份数据。字段名对齐 `FM1 STATUS`/
 * `FM1 INFO`/`FM1 EVENTS` 的真值口便于逐字段对照；只读、不改任何状态、不发帧。 */
static int ui_device_dump(void)
{
    app_state_t st;
    state_get_copy(&st);
    const state_link_t *l = &st.link;
    printf("UI DEVICE valid=%d host_ok=%d link=%d vid=0x%04X pid=0x%04X product=%s "
           "midi_if=%u ep_in=0x%02X ep_out=0x%02X rx=%u tx=%u drops=%u open_fail=%u "
           "info_valid=%d version=\"%s\" nengines=%u p_count=%u g_count=%u nstep=%u pe0=%u "
           "ntrk=%u proto=%u pings=%u timeouts=%u stray=%u events_total=%u watch_on=%d "
           "mode=%s snap_valid=%d snap_stale=%d queue=%u enq=%u acked=%u drop=%u to=%u drop_disconnect=%u\n",
           l->valid ? 1 : 0, l->host_ok ? 1 : 0, l->link ? 1 : 0, (unsigned)l->vid,
           (unsigned)l->pid, l->product[0] ? l->product : "-", (unsigned)l->midi_interface,
           (unsigned)l->ep_in, (unsigned)l->ep_out, (unsigned)l->rx_frames,
           (unsigned)l->tx_frames, (unsigned)l->rx_drops, (unsigned)l->open_fail,
           l->info_valid ? 1 : 0, l->version, (unsigned)l->nengines, (unsigned)l->p_count,
           (unsigned)l->g_count, (unsigned)l->nstep, (unsigned)l->pe0, (unsigned)l->ntrk,
           (unsigned)l->proto, (unsigned)l->pings, (unsigned)l->timeouts, (unsigned)l->stray,
           (unsigned)l->events_total, l->watch_on ? 1 : 0,
           /* 5C-3：执行端投影（Device 页模式块的同一份数据） */
           st.mode == APP_MODE_COMPANION ? "companion" : "local", l->snap_valid ? 1 : 0,
           l->snap_stale ? 1 : 0, (unsigned)l->queue_len, (unsigned)l->enqueued,
           (unsigned)l->acked, (unsigned)l->dropped, (unsigned)l->timed_out,
           (unsigned)l->dropped_on_disconnect);
    return 0;
}

static int ui_menu_print(void)
{
    sloop_ui_menu_stat_t st;
    if (!sloop_ui_menu_stat(&st)) {
        printf("UI ERR not_started\n");
        return 1;
    }
    printf("UI MENU open=%u sel=%u page=%s items=%u\n", st.open ? 1u : 0u, (unsigned)st.sel,
           st.page != NULL ? st.page : "-", (unsigned)st.items);
    return 0;
}

/* UI MENU [OPEN|CLOSE|SEL <0..16>|NEXT|PREV]（5F D3）：页菜单的状态/动作注入面。
 * 无参固定打印 `UI MENU open=<0|1> sel=<n> page=<console 页名> items=17`
 *（page = 选中行的 console 页名；Undo/Redo 行回 "-"）。SEL 只移选中、不改页——
 * 落页靠 `KEY 0x3D`（ENTER）。失败令牌：`UI ERR menu (closed|invalid|lock_timeout)`。 */
static int ui_menu_command(int argc, char **argv)
{
    if (sloop_ui_current_page() >= APP_STATE_PAGES) {
        printf("UI ERR not_started\n");
        return 1;
    }
    if (argc == 2) return ui_menu_print();
    const bool is_sel = argc == 4 && strcasecmp(argv[2], "sel") == 0;
    const bool is_cmd = argc == 3 && (strcasecmp(argv[2], "open") == 0 ||
                                      strcasecmp(argv[2], "close") == 0 ||
                                      strcasecmp(argv[2], "next") == 0 ||
                                      strcasecmp(argv[2], "prev") == 0);
    if (!is_sel && !is_cmd) {
        printf("用法: UI MENU [OPEN|CLOSE|SEL <0..16>|NEXT|PREV]\n");
        return 1;
    }
    esp_err_t ret = ESP_OK;
    if (strcasecmp(argv[2], "open") == 0) {
        ret = sloop_ui_menu_open();
    } else if (strcasecmp(argv[2], "close") == 0) {
        ret = sloop_ui_menu_close();
    } else if (strcasecmp(argv[2], "next") == 0) {
        ret = sloop_ui_menu_next();
    } else if (strcasecmp(argv[2], "prev") == 0) {
        ret = sloop_ui_menu_prev();
    } else {
        char *end = NULL;
        long sel = strtol(argv[3], &end, 0);
        if (end == argv[3] || *end != '\0' || sel < 0 || sel >= 17) {
            printf("UI ERR menu (invalid)\n");
            return 1;
        }
        ret = sloop_ui_menu_select((uint8_t)sel);
    }
    if (ret == ESP_OK) return ui_menu_print();
    if (ret == ESP_ERR_TIMEOUT) printf("UI ERR menu (lock_timeout)\n");
    else if (ret == ESP_ERR_INVALID_ARG) printf("UI ERR menu (invalid)\n");
    else if (ret == ESP_ERR_INVALID_STATE) printf("UI ERR menu (closed)\n");
    else if (ret == ESP_ERR_NO_MEM) printf("UI ERR menu (mem)\n");
    else printf("UI ERR menu (closed)\n");
    return 1;
}

static int ui_command(int argc, char **argv)
{
    if (argc == 1) {
        uint8_t page = sloop_ui_current_page();
        if (page >= APP_STATE_PAGES) {
            printf("UI ERR not_started\n");
            return 1;
        }
        printf("UI page=%s (%u)\n", k_page_names[page], (unsigned)page);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "mem") == 0) return ui_mem_dump();
    if (argc >= 2 && strcasecmp(argv[1], "menu") == 0) return ui_menu_command(argc, argv);
    /* UI DEVICE（无参，**精确大写**）：只读打印链路投影（5B-3）。本命令其余部分不分大小写，
     * 但 `device` 同时是页名：`UI device` / `UI Device` 仍是切页（页名表循环），只有精确的
     * `UI DEVICE` 走这里——两种用途同名，用大小写区分。 */
    if (argc == 2 && strcmp(argv[1], "DEVICE") == 0) return ui_device_dump();
    /* UI SOUND CARD|SCROLL|STATS|KNOB|FOCUS|CARDTOGGLE|PICK …：仪表盘子命令（裸 `UI sound` / `UI sound CHIP` 不走这里） */
    if (argc >= 3 && strcasecmp(argv[1], "sound") == 0 &&
        (strcasecmp(argv[2], "card") == 0 || strcasecmp(argv[2], "scroll") == 0 ||
         strcasecmp(argv[2], "stats") == 0 || strcasecmp(argv[2], "knob") == 0 ||
         strcasecmp(argv[2], "focus") == 0 || strcasecmp(argv[2], "cardtoggle") == 0 ||
         strcasecmp(argv[2], "pick") == 0)) {
        return ui_sound_command(argc, argv);
    }
    if (argc == 6 && strcasecmp(argv[1], "knob") == 0) {
        /* UI KNOB <slot> PRESS|DRAG <dx> <dy>：向当前参数页的旋钮派发合成指针事件
         * （走物理触摸同一路径，ADR-008 §8.2/§8.5）。dx/dy 相对旋钮中心，可负。 */
        char *end = NULL;
        long slot = strtol(argv[2], &end, 0);
        bool bad = end == argv[2] || *end != '\0' || slot < 0 || slot >= 8;
        bool press = strcasecmp(argv[3], "press") == 0;
        long dx = 0, dy = 0;
        if (!bad && (press || strcasecmp(argv[3], "drag") == 0)) {
            end = NULL;
            dx = strtol(argv[4], &end, 0);
            bad = end == argv[4] || *end != '\0' || dx < -1000 || dx > 1000;
            end = NULL;
            dy = strtol(argv[5], &end, 0);
            bad = bad || end == argv[5] || *end != '\0' || dy < -1000 || dy > 1000;
        } else {
            bad = true;
        }
        if (bad) {
            printf("用法: UI KNOB <slot=0..7> <press|drag> <dx> <dy>（dx/dy 相对旋钮中心）\n");
            return 1;
        }
        if (sloop_ui_quiesced()) {
            printf("UI ERR quiesced\n");
            return 1;
        }
        uint8_t page = sloop_ui_current_page();
        if (page >= APP_STATE_PAGES) {
            printf("UI ERR not_started\n");
            return 1;
        }
        if (!sloop_ui_param_page((uint8_t)page)) {
            /* 参数页 = 布局表里的 2 页（SOUND/SAMPLE，page_layout.c）；
             * FILE 组两页（PROJECTS/PRESETS）不是参数页，旋钮注入不适用。 */
            printf("UI ERR not_params\n");
            return 1;
        }
        int16_t value = 0;
        esp_err_t ret = sloop_ui_test_knob((uint8_t)slot, (int32_t)dx, (int32_t)dy, press, &value);
        const char *op = press ? "press" : "drag";
        if (ret == ESP_OK) {
            printf("UI KNOB page=%u slot=%u %s dx=%ld dy=%ld value=%d\n", (unsigned)page,
                   (unsigned)slot, op, dx, dy, (int)value);
            return 0;
        }
        if (ret == ESP_ERR_NOT_FOUND) {
            /* 环带外/无锚点：事件未被接受（值不变）——与 miss 同口径返回非零，令牌独立 */
            printf("UI KNOB page=%u slot=%u %s dx=%ld dy=%ld ignored (ring band)\n",
                   (unsigned)page, (unsigned)slot, op, dx, dy);
            return 1;
        }
        if (ret == ESP_ERR_NOT_ALLOWED) {
            /* 引擎页不适用（选中轨引擎与页声明不符/鼓轨）：旋钮显示 --，事件被拒 */
            printf("UI KNOB page=%u slot=%u %s dx=%ld dy=%ld ignored (locked)\n",
                   (unsigned)page, (unsigned)slot, op, dx, dy);
            return 1;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_INVALID_STATE) {
            printf("UI ERR page_build %u\n", (unsigned)page);
        } else {
            printf("UI ERR knob_slot %ld\n", slot);
        }
        return 1;
    }
    if (argc == 4 && strcasecmp(argv[1], "click") == 0) {
        /* UI CLICK <x> <y>：**物理触摸路径**注入（终审 C2）。屏幕绝对坐标（含页签条），
         * 用临时的 pointer indev 把同一坐标的按下+松手喂给 LVGL：命中测试 → CLICKED →
         * 控件回调（页面回调再调自己的 TAP 动作函数）。`TAP` 直接调页面的 hit-test，
         * 绕过 LVGL 回调——控件没接回调时 TAP 照样绿；本命令走的就是真触摸那条链。
         * 回显只有坐标；命中了什么用 `STATE SNAP`/`ENG SNAP`/`UI` 断言。 */
        uint32_t x = 0, y = 0;
        /* 屏幕横屏逻辑帧 1280×720（display.c 旋转后；页面坐标原点含 72px 页签条） */
        if (!eng_uint(argv[2], 1279, &x) || !eng_uint(argv[3], 719, &y)) {
            printf("用法: UI CLICK <x=0..1279> <y=0..719>（屏幕绝对坐标）\n");
            return 1;
        }
        esp_err_t ret = sloop_ui_test_click((int16_t)x, (int16_t)y);
        if (ret == ESP_OK) {
            printf("UI CLICK x=%u y=%u\n", (unsigned)x, (unsigned)y);
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_INVALID_STATE) {
            printf("UI ERR not_started\n");
        } else {
            printf("UI ERR click (%s)\n", esp_err_to_name(ret));
        }
        return 1;
    }
    const bool inj_down = argc == 4 && strcasecmp(argv[1], "down") == 0;
    const bool inj_move = argc == 4 && strcasecmp(argv[1], "move") == 0;
    const bool inj_up = argc == 2 && strcasecmp(argv[1], "up") == 0;
    if (inj_down || inj_move || inj_up) {
        uint32_t x = 0, y = 0;
        if (!inj_up && (!eng_uint(argv[2], 1279, &x) || !eng_uint(argv[3], 719, &y))) {
            printf("用法: UI DOWN|MOVE <x=0..1279> <y=0..719> | UI UP（屏幕绝对坐标）\n");
            return 1;
        }
        esp_err_t ret = inj_down ? sloop_ui_test_down((int16_t)x, (int16_t)y)
                                 : inj_move ? sloop_ui_test_move((int16_t)x, (int16_t)y) : sloop_ui_test_up();
        if (ret == ESP_OK) {
            if (inj_up) printf("UI UP ok\n");
            else printf("UI %s x=%u y=%u ok\n", inj_down ? "DOWN" : "MOVE", (unsigned)x, (unsigned)y);
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_INVALID_STATE) {
            if (sloop_ui_quiesced()) printf("UI ERR quiesced\n");
            else printf(inj_down ? "UI ERR not_started\n" : "UI ERR no_press\n");
        } else {
            printf("UI ERR %s (%s)\n", inj_down ? "down" : inj_move ? "move" : "up", esp_err_to_name(ret));
        }
        return 1;
    }
    if ((argc == 6 || argc == 7 || argc == 8 || argc == 9) && strcasecmp(argv[1], "drag") == 0) {
        /* UI DRAG <x1> <y1> <x2> <y2> [steps [hold [latch]]]：物理触摸路径的拖动注入（5D-1a Task 1；Task 3 加
         * hold）——按下 →（hold ms ≥ 400 时同点再读一次 = LONG_PRESSED）→ 分 steps 段移动 → 松手，
         * 走与 `UI CLICK` 同一个临时 pointer indev。回显只有参数；拖动了什么用
         * `STATE SNAP`/`ENG STEP`/`SEQ DSTEP`/截屏断言。第 9 个参数 `latch`（5D-1b Task 6b）：Sequencer 页卷帘的
         * 这次拖动松手不提交、预览留在屏幕上给紧随的 `SCR`（一次性；`UI ROLL` 的 drag 读数 ≠ 0）。 */
        uint32_t x1, y1, x2, y2, steps = 8, hold = 0;
        const bool latch = argc == 9;
        if ((argc == 9 && strcasecmp(argv[8], "latch") != 0) ||
            !eng_uint(argv[2], 1279, &x1) || !eng_uint(argv[3], 719, &y1) ||
            !eng_uint(argv[4], 1279, &x2) || !eng_uint(argv[5], 719, &y2) ||
            (argc >= 7 && !eng_uint(argv[6], 64, &steps)) || steps == 0 ||
            (argc >= 8 && !eng_uint(argv[7], 3000, &hold))) {
            printf("用法: UI DRAG <x1=0..1279> <y1=0..719> <x2=0..1279> <y2=0..719> [steps=1..64] [hold=0..3000] [latch]（屏幕绝对坐标）\n");
            return 1;
        }
        esp_err_t ret = sloop_ui_test_drag((int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2, (uint8_t)steps,
                                           hold, latch);
        if (ret == ESP_OK) {
            printf("UI DRAG x1=%u y1=%u x2=%u y2=%u steps=%u hold=%u%s ok\n", (unsigned)x1, (unsigned)y1,
                   (unsigned)x2, (unsigned)y2, (unsigned)steps, (unsigned)hold, latch ? " latch" : "");
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_INVALID_STATE) {
            printf("UI ERR not_started\n");
        } else {
            printf("UI ERR drag (%s)\n", esp_err_to_name(ret));
        }
        return 1;
    }
    if ((argc == 4 || argc == 5) && strcasecmp(argv[1], "lpress") == 0) {
        /* UI LPRESS <x> <y> [ms]：长按注入——按下 → 等 ms → 同点再读 → 松手（ms ≥ 400 时
         * LVGL 发 LONG_PRESSED；松手照发 CLICKED）。 */
        uint32_t x, y, ms = 450;
        if (!eng_uint(argv[2], 1279, &x) || !eng_uint(argv[3], 719, &y) ||
            (argc == 5 && !eng_uint(argv[4], 3000, &ms)) || ms == 0) {
            printf("用法: UI LPRESS <x=0..1279> <y=0..719> [ms=1..3000]（屏幕绝对坐标；默认 450）\n");
            return 1;
        }
        esp_err_t ret = sloop_ui_test_lpress((int16_t)x, (int16_t)y, ms);
        if (ret == ESP_OK) {
            printf("UI LPRESS x=%u y=%u ms=%u ok\n", (unsigned)x, (unsigned)y, (unsigned)ms);
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_INVALID_STATE) {
            printf("UI ERR not_started\n");
        } else {
            printf("UI ERR lpress (%s)\n", esp_err_to_name(ret));
        }
        return 1;
    }
    if (argc == 2 && strcasecmp(argv[1], "roll") == 0) {
        /* UI ROLL：Sequencer 页卷帘的页内局部态读口（5D-1b Task 6a）：行高档、滚动容器的滚量、键盘音高光标与
         * 选中步、SEL / 选择音数、♪、Q、TIE。行高与滚量不依赖 SEQ NOTES——R−/R+ 与 ↑/↓ 的「滚进视口」据此断言。 */
        /* drag（5D-1b Task 6b）：进行中的卷帘拖动（0 无 / 1 移动 / 2 时值 / 3 起点 / 4 群移·拷贝 / 5 框选）——
         * `UI DRAG … latch` 之后 ≠ 0，预览留在屏幕上；下一次按压 / 换轨 / 离开页面清零。 */
        sloop_ui_roll_t r;
        esp_err_t ret = sloop_ui_test_roll(&r);
        if (ret == ESP_OK) {
            printf("UI ROLL rh=%u scroll=%d,%d sel_mode=%u sel=%u new_len=%u quant=%u tie=%u step=%u pitch=%u drag=%u\n",
                   (unsigned)r.rh, (int)r.scroll_x, (int)r.scroll_y, (unsigned)r.sel_mode, (unsigned)r.sel_count,
                   (unsigned)r.new_len, (unsigned)r.quant, (unsigned)r.show_tie, (unsigned)r.step, (unsigned)r.pitch,
                   (unsigned)r.drag);
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_NOT_ALLOWED) {
            printf("UI ERR page %u\n", (unsigned)sloop_ui_current_page());
        } else {
            printf("UI ERR not_started\n");
        }
        return 1;
    }
    if (argc == 4 && strcasecmp(argv[1], "scroll") == 0) {
        /* UI SCROLL x y：Sequencer 页的滚动容器滚到内容坐标 (x, y)（5D-1b Task 4；合成轨卷帘两轴，鼓轨只横滚 ⇒
         * y 恒 0；越界由 LVGL 钳位）。回显只有参数，落点用 `TAP` 的卷帘命中回显 / 截屏断言。 */
        uint32_t x = 0, y = 0;
        if (!eng_uint(argv[2], 8191, &x) || !eng_uint(argv[3], 8191, &y)) {
            printf("用法: UI SCROLL <x=0..8191> <y=0..8191>（Sequencer 页滚动容器的内容坐标）\n");
            return 1;
        }
        esp_err_t ret = sloop_ui_test_scroll((int32_t)x, (int32_t)y);
        if (ret == ESP_OK) {
            printf("UI SCROLL %u %u ok\n", (unsigned)x, (unsigned)y);
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_NOT_ALLOWED) {
            printf("UI ERR page %u\n", (unsigned)sloop_ui_current_page());
        } else {
            printf("UI ERR not_started\n");
        }
        return 1;
    }
    if ((argc == 2 || argc == 4) && strcasecmp(argv[1], "window") == 0) {
        if (argc == 2) {
            step_window_t w;
            step_window(&w);
            printf("UI WINDOW bank=%u start=%u len=%u\n", (unsigned)w.bank,
                   (unsigned)w.window_start, (unsigned)w.window_len);
            return 0;
        }
        uint32_t start = 0, len = 0;
        if (!eng_uint(argv[2], 63, &start) || !eng_uint(argv[3], APP_STATE_STEPS, &len)) {
            printf("用法: UI WINDOW <start=0..63> <len=1..16>（start 向下对齐 16，bank = start/16）\n");
            return 1;
        }
        /* a=bank 冗余（由 start 派生），b=start，v=len：钳位统一在状态层 */
        const edit_cmd_t cmd = { .type = CMD_SET_WINDOW,
                                 .a = start / 16u,
                                 .b = start,
                                 .v = (uint16_t)len };
        state_apply(&cmd);
        step_window_t w;
        step_window(&w); /* 回显落地值（钳位后），脚本据此派生几何 */
        printf("UI WINDOW bank=%u start=%u len=%u\n", (unsigned)w.bank,
               (unsigned)w.window_start, (unsigned)w.window_len);
        return 0;
    }
    if (argc >= 2 && argc <= 4 && strcasecmp(argv[1], "stepdlg") == 0) {
        /* UI STEPDLG [open [step=0..63] | close]：Sequencer 页的步编辑对话框（5D-1b Task 8）。无参只读打印当前状态；
         * open = 打开**选中轨**的光标步（给 step = 该步，0 起、须 < LEN），与第二行 `STEP n` 按钮同一入口
         * （步数据不可读 / 已有别的对话框 / 不在 SEQ 页 ⇒ 回 closed、退出码 1）；close = esc 的同一动作函数
         * （锁选择器 ⇒ 回步对话框）。回显 `UI STEPDLG <kind> step=<1 起>`（kind = closed / step_synth / step_drum /
         * lock_pick；草稿对话框开着 = send_all / discard / cancel）。打开后的压暗 / 滚动锁由下一拍 update 落地。 */
        const char *kind;
        uint8_t step;
        int rc = 0;
        if (argc >= 3) {
            if (strcasecmp(argv[2], "open") == 0) {
                step = SLOOP_SEQ_STEP_CURSOR; /* 不给 step = 页内光标步 */
                if (argc == 4) {
                    uint32_t v;
                    if (!eng_uint(argv[3], 63, &v)) {
                        printf("UI ERR step\n");
                        return 1;
                    }
                    step = (uint8_t)v;
                }
                if (!sloop_ui_seq_step_dialog_open(step)) rc = 1;
            } else if (argc == 3 && strcasecmp(argv[2], "close") == 0) {
                if (sloop_ui_seq_step_dialog_active()) sloop_ui_seq_dialog_cancel();
                else rc = 1; /* 没有步对话框可关（草稿对话框不由这里关）*/
            } else {
                printf("用法: UI STEPDLG [open [step=0..63] | close]（Sequencer 页的步编辑对话框；无参打印当前状态）\n");
                return 1;
            }
        }
        sloop_ui_seq_step_dialog_state(&kind, &step);
        printf("UI STEPDLG %s step=%u\n", kind, (unsigned)step + 1u);
        return rc;
    }
    if ((argc == 2 || argc == 3) && strcasecmp(argv[1], "lane") == 0) {
        /* UI LANE [<n>]：Sequencer 页选中的鼓 lane（页内局部态，0..15；无参打印当前值；5D-1b 起
         * 原 STEP 页的选中 lane 由 Sequencer 页承接）。与网格光标（键盘 ↑/↓、点格 / 点 lane 名）、
         * 网格光标共用同一状态（原 TRANSPORT 页鼓轨 LVL/RAT/MIC 已随页退役）。 */
        if (argc == 2) {
            printf("UI LANE lane=%u\n", (unsigned)sloop_ui_seq_lane_get());
            return 0;
        }
        uint32_t lane = 0;
        if (!eng_uint(argv[2], 15, &lane)) {
            /* 越界/非数字是**取值错误**（与用法不同）：脚本按 `UI ERR lane` 断言，
             * 不改选中 lane。 */
            printf("UI ERR lane\n");
            return 1;
        }
        sloop_ui_seq_lane_set((uint8_t)lane);
        printf("UI LANE lane=%u\n", (unsigned)sloop_ui_seq_lane_get());
        return 0;
    }
    if ((argc == 3 || argc == 4) && strcasecmp(argv[1], "mixer") == 0) {
        /* UI MIXER LEVEL <k>：读任意轨的电平（5B-2）。console 的 `PARAM <id>` 只作用于
         * **选中轨**（没有轨号参数），逐轨读电平只能走这里。轨 0–2 读 `trk[k].level`
         * （引擎写入后回读的投影，与 `ENG SNAP`/`STATE SNAP trk` 同源）；**鼓轨读全局
         * `G_DRLVL`**（`PARAM GLOBAL 25` 同一真值）——鼓总线增益在上游是全局参数，
         * 鼓轨的 `P_LEVEL` 是死参数（drums.c）。裸 `UI mixer` 仍是**切页**（页名表
         * 优先，见本函数末尾的 argc==2 循环）。 */
        if (argc == 3 || strcasecmp(argv[2], "level") != 0) {
            printf("用法: UI MIXER LEVEL <track=0..%u>（裸 `UI mixer` 是切页）\n",
                   (unsigned)(APP_STATE_TRACKS - 1u));
            return 1;
        }
        uint32_t k = 0;
        if (!eng_uint(argv[3], APP_STATE_TRACKS - 1u, &k)) {
            /* 越界/非数字是取值错误（与 UI LANE 同一口径）：不改任何状态 */
            printf("UI ERR mixer\n");
            return 1;
        }
        printf("UI MIXER LEVEL track=%u value=%u\n", (unsigned)k,
               (unsigned)sloop_ui_mixer_level((uint8_t)k));
        return 0;
    }
    if ((argc >= 3 && argc <= 7) && strcasecmp(argv[1], "dsyn") == 0) {
        /* UI DSYN KIT <0..3> | LANE <0..15> | PAGE <0..3> | KNOB <flat> press|drag <dx> <dy>：
         * kit/lane 走状态层的 UI 局部态（与页面 chip 同一入口）；PAGE 选卡片（0..3）；
         * KNOB 用合成点走与物理触摸相同的相对拖动换算（5E-3 Task 14）。
         * 裸 `UI dsyn` 仍是**切页**（页名表优先，见本函数末尾的 argc==2 循环）。 */
        app_state_t st;
        state_get_copy(&st);
        uint8_t kit = st.dsyn.kit, lane = st.dsyn.lane;
        uint8_t page = sloop_ui_dsyn_page_get();
        if (argc == 3) {
            printf("用法: UI DSYN <KIT 0..3 | LANE 0..15 | PAGE 0..3 | "
                   "KNOB <flat> press|drag <dx> <dy>>"
                   "（kit/lane 与页面 chip 共用状态层；裸 `UI dsyn` 是切页）\n");
            return 1;
        }
        if (strcasecmp(argv[2], "knob") == 0) {
            uint32_t flat;
            int32_t dx, dy;
            if (argc != 7 || !eng_uint(argv[3], 26, &flat) ||
                (strcasecmp(argv[4], "press") != 0 && strcasecmp(argv[4], "drag") != 0) ||
                !seq_int(argv[5], -200, 200, &dx) || !seq_int(argv[6], -200, 200, &dy)) {
                printf("用法: UI DSYN KNOB <0..26> press|drag <dx> <dy>\n");
                return 1;
            }
            bool press = strcasecmp(argv[4], "press") == 0;
            int16_t value = 0;
            esp_err_t err = sloop_ui_dsyn_test_knob((uint8_t)flat, dx, dy, press, &value);
            if (err == ESP_ERR_INVALID_STATE) {
                printf("UI DSYN ERR not_active\n");
                return 1;
            }
            if (err == ESP_ERR_NOT_FOUND) {
                printf("UI DSYN KNOB flat=%u ignored\n", (unsigned)flat);
                return 0;
            }
            if (err != ESP_OK) {
                printf("UI DSYN ERR knob\n");
                return 1;
            }
            printf("UI DSYN KNOB flat=%u %s value=%d\n", (unsigned)flat,
                   press ? "press" : "drag", (int)value);
            return 0;
        }
        if (argc == 4) {
            uint32_t v = 0;
            if (strcasecmp(argv[2], "kit") == 0) {
                if (!eng_uint(argv[3], SLOOP_DSYN_KITS - 1u, &v)) {
                    printf("UI ERR dsyn\n");
                    return 1;
                }
                state_set_dsyn_select((uint8_t)v, lane);
                sloop_ui_dsyn_clear_action(); /* 与页面 chip 同语义（P4-D 评审 M6） */
            } else if (strcasecmp(argv[2], "lane") == 0) {
                if (!eng_uint(argv[3], SLOOP_DSYN_LANES - 1u, &v)) {
                    printf("UI ERR dsyn\n");
                    return 1;
                }
                state_set_dsyn_select(kit, (uint8_t)v);
                sloop_ui_dsyn_clear_action(); /* 与页面 chip 同语义（P4-D 评审 M6） */
            } else if (strcasecmp(argv[2], "page") == 0) {
                if (!eng_uint(argv[3], SLOOP_UI_DSYN_PAGES - 1u, &v)) {
                    printf("UI ERR dsyn\n");
                    return 1;
                }
                sloop_ui_dsyn_page_set((uint8_t)v);
            } else {
                printf("用法: UI DSYN [KIT <0..3> | LANE <0..15> | PAGE <0..3> | "
                       "KNOB <flat> press|drag <dx> <dy>]\n");
                return 1;
            }
            state_get_copy(&st);
            kit = st.dsyn.kit;
            lane = st.dsyn.lane;
            page = sloop_ui_dsyn_page_get();
        }
        printf("UI DSYN kit=%u lane=%u page=%u\n", (unsigned)kit, (unsigned)lane, (unsigned)page);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[1], "fm6p") == 0) {
        /* UI FM6P <INFO | OP 0..5 | TRACK 0..2 | SLOT 0..34 | MODE live|store |
         * FOCUS 0..143>：FM6 页的页内选择器（5E-4 Task 19）。都是页内 UI 局部量
         * （不写 patch 字段；改轨会给状态层一条 CMD_SELECT_TRACK）。裸 `UI fm6p`
         * 仍是切页（页名表优先，见本函数末尾）。 */
        uint32_t v = 0;
        if (strcasecmp(argv[2], "info") == 0 && argc == 3) {
            /* 只打印 */
        } else if (argc != 4) {
            printf("用法: UI FM6P <INFO | OP 0..5 | TRACK 0..2 | SLOT 0..34 | "
                   "MODE live|store | FOCUS 0..143>（裸 `UI fm6p` 是切页）\n");
            return 1;
        } else if (strcasecmp(argv[2], "op") == 0) {
            if (!eng_uint(argv[3], SLOOP_UI_FM6P_OPS - 1u, &v)) {
                printf("UI ERR fm6p\n");
                return 1;
            }
            sloop_ui_fm6p_op_set((uint8_t)v);
        } else if (strcasecmp(argv[2], "track") == 0) {
            if (!eng_uint(argv[3], 2u, &v)) {
                printf("UI ERR fm6p\n");
                return 1;
            }
            sloop_ui_fm6p_track_set((uint8_t)v);
        } else if (strcasecmp(argv[2], "slot") == 0) {
            if (!eng_uint(argv[3], SLOOP_UI_FM6P_SLOTS - 1u, &v)) {
                printf("UI ERR fm6p\n");
                return 1;
            }
            sloop_ui_fm6p_slot_set((uint8_t)v);
        } else if (strcasecmp(argv[2], "focus") == 0) {
            if (!eng_uint(argv[3], SLOOP_UI_FM6P_KNOBS - 1u, &v)) {
                printf("UI ERR fm6p\n");
                return 1;
            }
            sloop_ui_fm6p_focus_set((uint8_t)v);
        } else if (strcasecmp(argv[2], "mode") == 0) {
            if (strcasecmp(argv[3], "live") == 0) sloop_ui_fm6p_mode_set(true);
            else if (strcasecmp(argv[3], "store") == 0) sloop_ui_fm6p_mode_set(false);
            else {
                printf("UI ERR fm6p\n");
                return 1;
            }
        } else {
            printf("用法: UI FM6P <INFO | OP 0..5 | TRACK 0..2 | SLOT 0..34 | "
                   "MODE live|store | FOCUS 0..143>\n");
            return 1;
        }
        printf("UI FM6P track=%u slot=%u op=%u focus=%u live=%u\n",
               (unsigned)sloop_ui_fm6p_track_get(), (unsigned)sloop_ui_fm6p_slot_get(),
               (unsigned)sloop_ui_fm6p_op_get(), (unsigned)sloop_ui_fm6p_focus_get(),
               sloop_ui_fm6p_mode_get() ? 1u : 0u);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[1], "sample") == 0) {
        /* UI SAMPLE ...：Samples 页的注入/验证选择器（5E-2 Task 10）。裸 `UI sample` 仍是切页
         * （页名表优先，见本函数末尾）。子命令只调页面动作函数（与 TAP/控件同一路径）。 */
        if (strcasecmp(argv[2], "chip") == 0) {
            /* SAMPLE 自 5E-2 Task 10 起是独立页，不再有参数页 chip 框架。 */
            printf("UI ERR not_registered %u\n", (unsigned)APP_PAGE_SAMPLE);
            return 1;
        }
        if (argc == 3 && strcasecmp(argv[2], "state") == 0) {
            printf("UI SAMPLE slot=%u mode=%s name=\"%s\" sens=%u\n",
                   (unsigned)sloop_ui_sample_slot_get(),
                   sloop_ui_sample_mode_get() == 0u ? "files" : "chop",
                   sloop_ui_sample_name(), (unsigned)sloop_ui_sample_sens_get());
            return 0;
        }
        if (argc == 4 && strcasecmp(argv[2], "slot") == 0) {
            uint32_t v = 0;
            if (!eng_uint(argv[3], SLOOP_STORE_SAMPLES - 1u, &v)) {
                printf("UI ERR sample\n");
                return 1;
            }
            sloop_ui_sample_slot_set((uint8_t)v);
            printf("UI SAMPLE slot=%u\n", (unsigned)sloop_ui_sample_slot_get());
            return 0;
        }
        if (argc == 4 && strcasecmp(argv[2], "mode") == 0) {
            if (strcasecmp(argv[3], "files") == 0) sloop_ui_sample_mode_set(0u);
            else if (strcasecmp(argv[3], "chop") == 0) sloop_ui_sample_mode_set(1u);
            else {
                printf("UI ERR sample\n");
                return 1;
            }
            printf("UI SAMPLE mode=%s\n",
                   sloop_ui_sample_mode_get() == 0u ? "files" : "chop");
            return 0;
        }
        if (argc == 3 && strcasecmp(argv[2], "open") == 0) {
            printf("UI SAMPLE open files=%u\n", (unsigned)sloop_ui_sample_open_count());
            return 0;
        }
        if (argc == 4 && strcasecmp(argv[2], "pick") == 0) {
            uint32_t v = 0;
            if (!eng_uint(argv[3], SLOOP_SAMPLE_MAX_FILES - 1u, &v)) {
                printf("UI ERR sample\n");
                return 1;
            }
            bool ok = sloop_ui_sample_open_pick(v);
            printf("UI SAMPLE pick=%u %s\n", (unsigned)v, ok ? "ok" : "err");
            return ok ? 0 : 1;
        }
        if (argc == 3 && strcasecmp(argv[2], "send") == 0) {
            bool ok = sloop_ui_sample_send();
            printf("UI SAMPLE send %s\n", ok ? "ok" : "err");
            return ok ? 0 : 1;
        }
        if (argc == 3 && strcasecmp(argv[2], "clear") == 0) {
            bool ok = sloop_ui_sample_mark(0xFEu, 0, 0); /* 0xFE = clear list（页面动作） */
            printf("UI SAMPLE clear %s\n", ok ? "ok" : "err");
            return ok ? 0 : 1;
        }
        if (argc >= 4 && strcasecmp(argv[2], "mark") == 0) {
            uint8_t op = 0xFFu;
            uint32_t idx = 0, delta = 0;
            bool bad = false;
            if (strcasecmp(argv[3], "add") == 0) {
                op = 0u;
                if (argc == 5) {
                    char *end = NULL;
                    long p = strtol(argv[4], &end, 0);
                    bad = end == argv[4] || *end != '\0' || p < -1 || p > 2000000;
                    delta = p < 0 ? 0xFFFFFFFFu : (uint32_t)p;
                }
            } else if (strcasecmp(argv[3], "move") == 0) {
                op = 1u;
                if (argc != 6 || !eng_uint(argv[4], SLOOP_SAMPLE_MAX_MARKS - 1u, &idx)) bad = true;
                else {
                    char *end = NULL;
                    long d = strtol(argv[5], &end, 0);
                    bad = end == argv[5] || *end != '\0' || d < -2000000 || d > 2000000;
                    delta = (uint32_t)(int32_t)d;
                }
            } else if (strcasecmp(argv[3], "del") == 0) {
                op = 2u;
                if (argc != 5 || !eng_uint(argv[4], SLOOP_SAMPLE_MAX_MARKS - 1u, &idx)) bad = true;
            } else if (strcasecmp(argv[3], "hits") == 0) {
                op = 3u;
            } else if (strcasecmp(argv[3], "grid") == 0) {
                op = 4u;
            } else if (strcasecmp(argv[3], "equal") == 0) {
                op = 5u;
            } else {
                bad = true;
            }
            if (bad || op == 0xFFu) {
                printf("UI ERR sample\n");
                return 1;
            }
            bool ok = sloop_ui_sample_mark(op, (uint8_t)idx, (int32_t)delta);
            printf("UI SAMPLE mark %s %s\n", argv[3], ok ? "ok" : "err");
            return ok ? 0 : 1;
        }
        printf("用法: UI SAMPLE [STATE | SLOT <0..3> | MODE files|chop | OPEN | PICK <n> | "
               "SEND | MARK add <pos>|move <idx> <delta>|del <idx>|hits|grid|equal]\n");
        return 1;
    }
    /* UI <参数页名> CHIP [<n>]：参数页 chip 框架的选择器 + 逐槽诊断（P4-F Task 4；5B-1
     * 退役族页后没有 chip 页，入口只剩只读诊断）。与页面 chip 行共用页内 UI 局部态；写
     * 入口在 LVGL 锁内立即重配刷新（零分配）。条件 chip 在当前上下文隐藏（如非 ANALOG 轨上
     * 的 FILTER）回 `UI ERR chip (hidden)` 且不改选择。旧式整页（SAMPLE）没有 chip 行：
     * 只读（`CHIP <n>` 回 `UI ERR chip`），逐槽行照打（鼓轨逐槽规则的机读口）；SOUND 仪表盘
     * 恒回 `chip=255` 且无逐槽行（卡片槽的机读口是 `UI SOUND CARD/SLOT`）。裸 `UI <页名>`
     * 仍是**切页**（页名表优先，见本函数末尾的 argc==2 循环；退役页名回 not_registered）。 */
    {
        uint8_t chip_page = 0;
        if ((argc == 3 || argc == 4) && strcasecmp(argv[2], "chip") == 0 &&
            ui_parse_page(argv[1], &chip_page) && sloop_ui_param_page(chip_page)) {
            uint8_t nchips = sloop_ui_param_chip_count(chip_page);
            uint32_t v = 0;
            if (argc == 4) {
                if (nchips <= 1u || !eng_uint(argv[3], nchips - 1u, &v)) {
                    printf("UI ERR chip\n");
                    return 1;
                }
                /* 与兄弟 UI 命令同一令牌：诊断期静默时不落成 INVALID_STATE 的 esp_err 名（终审 B） */
                if (sloop_ui_quiesced()) {
                    printf("UI ERR quiesced\n");
                    return 1;
                }
                esp_err_t ret = sloop_ui_param_chip_set(chip_page, (uint8_t)v);
                if (ret == ESP_ERR_NOT_ALLOWED) {
                    printf("UI ERR chip (hidden)\n");
                    return 1;
                }
                if (ret != ESP_OK) {
                    printf("UI ERR chip (%s)\n", esp_err_to_name(ret));
                    return 1;
                }
            }
            uint8_t chip = sloop_ui_param_chip_get(chip_page);
            printf("UI %s chip=%u\n", k_page_names[chip_page], (unsigned)chip);
            /* 生效 chip 的逐槽行（脚本把 label 与 `ENG DESC live <track> <id>` 对照）：
             * label 是旋钮正在显示的名称；`locked=1` 的槽显示 -- 且拒绝编辑 */
            for (uint8_t slot = 0; slot < 8; slot++) {
                uint8_t id = 0;
                const char *label = "-";
                bool locked = false;
                if (sloop_ui_param_slot_info(chip_page, chip, slot, &id, &label, &locked)) {
                    printf("UI %s slot=%u id=%u label=\"%s\" locked=%u\n",
                           k_page_names[chip_page], (unsigned)slot, (unsigned)id,
                           label != NULL ? label : "-", (unsigned)locked);
                }
            }
            return 0;
        }
    }
    if ((argc == 3 || argc == 4) && strcasecmp(argv[1], "forcefail") == 0) {
        uint8_t page = 0;
        if (!ui_parse_page(argv[2], &page)) {
            printf("UI ERR page (want=mixer|sound|analog|fm6|sample|dsyn|"
                   "fm6p|projects|presets|song|system|tools|seq|live|device|0..%u)\n",
                   (unsigned)(APP_STATE_PAGES - 1));
            return 1;
        }
        bool on = argc == 3 || strcasecmp(argv[3], "on") == 0;
        if (argc == 4 && !on && strcasecmp(argv[3], "off") != 0) {
            printf("用法: UI FORCEFAIL <page> [on|off]\n");
            return 1;
        }
        esp_err_t ret = sloop_ui_force_page_build_failure(page, on);
        if (ret == ESP_ERR_INVALID_STATE) {
            printf("UI ERR not_started\n");
            return 1;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
            return 1;
        }
        if (ret != ESP_OK) {
            printf("UI ERR forcefail (%s)\n", esp_err_to_name(ret));
            return 1;
        }
        /* 回显注入**之后**的页状态：已建当前页会立即重建到失败态（注入当场被消费），
         * 已建非当前页回到 unbuilt、注入仍待命，未建页同样保持 unbuilt 等下一次
         * 构建失败——不打印会误导的 armed 标志。 */
        printf("UI FORCEFAIL page=%s (%u) %s state=%s\n", k_page_names[page], (unsigned)page,
               on ? "on" : "off", ui_page_state_name(page));
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "pause") == 0 &&
        (strcasecmp(argv[2], "on") == 0 || strcasecmp(argv[2], "off") == 0)) {
        /* 只暂停 30ms 页面定时器（页面 update / 重绘），不动输入：按键 / 触摸照常处理。
         * 注入脚本用它把「换轨 + UI UP」压进同一拍，验证松手时的轨守卫（gesture_end）而不是
         * update-time 取消——后者会让守卫用例假通过。 */
        bool on = strcasecmp(argv[2], "on") == 0;
        if (sloop_ui_current_page() >= APP_STATE_PAGES) {
            printf("UI ERR not_started\n");
            return 1;
        }
        if (!sloop_ui_input_pause(on)) {
            printf("UI PAUSE %s ERR lock_timeout\n", on ? "on" : "off");
            return 1;
        }
        printf("UI PAUSE %s\n", on ? "on" : "off");
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "quiesce") == 0 &&
        (strcasecmp(argv[2], "on") == 0 || strcasecmp(argv[2], "off") == 0)) {
        bool on = strcasecmp(argv[2], "on") == 0;
        if (sloop_ui_current_page() >= APP_STATE_PAGES) {
            printf("UI ERR not_started\n");
            return 1;
        }
        if (!sloop_ui_quiesce(on)) {
            /* 未达到目标态（取锁超时）：ON 已回滚输入静默（UI 仍在跑），OFF 保持
             * 静默态（可重试）。与成功回显分开，脚本不得把失败当已落地。 */
            printf("UI QUIESCE %s ERR lock_timeout quiesced=%u\n", on ? "on" : "off",
                   (unsigned)sloop_ui_quiesced());
            return 1;
        }
        printf("UI QUIESCE %s quiesced=%u\n", on ? "on" : "off",
               (unsigned)sloop_ui_quiesced());
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "lockhold") == 0) {
        return ui_lockhold_command(argv[2]);
    }
    if (argc == 2) {
        /* 只按页名/别名匹配（十进制页号留给 FORCEFAIL）：目标页 id = 匹配到的表项 */
        uint8_t want = APP_STATE_PAGES;
        for (uint8_t i = 0; i < APP_STATE_PAGES && want == APP_STATE_PAGES; i++) {
            if (strcasecmp(argv[1], k_page_names[i]) == 0) want = i;
        }
        for (size_t a = 0; a < sizeof(k_page_aliases) / sizeof(k_page_aliases[0]); a++) {
            if (strcasecmp(argv[1], k_page_aliases[a].alias) == 0) want = k_page_aliases[a].page;
        }
        if (want < APP_STATE_PAGES) {
            uint8_t i = want;
            esp_err_t ret = sloop_ui_switch_page(i);
            if (ret == ESP_ERR_TIMEOUT) {
                /* 与 miss 区分：锁超时没有落地，脚本的 miss/页断言不得误判为通过 */
                printf("UI ERR lock_timeout\n");
                return 1;
            }
            if (ret == ESP_ERR_NO_MEM) {
                /* 目标页构建失败：页面已切到错误状态条（可见），与「未启动」区分 */
                printf("UI ERR page_build %u\n", (unsigned)i);
                return 1;
            }
            if (ret == ESP_ERR_INVALID_ARG) {
                /* 页 id 合法但注册表里没有（扩页时忘了 ui_page_register）：与未启动区分 */
                printf("UI ERR not_registered %u\n", (unsigned)i);
                return 1;
            }
            if (ret != ESP_OK) {
                printf("UI ERR not_started (want=%s)\n", k_page_names[i]);
                return 1;
            }
            uint8_t page = sloop_ui_current_page();
            if (page != i) {
                printf("UI ERR not_started (want=%s)\n", k_page_names[i]);
                return 1;
            }
            printf("UI page=%s (%u)\n", k_page_names[page], (unsigned)page);
            return 0;
        }
        /* 未匹配任何页名/别名：显式令牌（退役页名 `UI tracks` 也走这里），不落到用法串 */
        printf("UI ERR page\n");
        return 1;
    }
    /* UI TAB <group> / UI SUB <index>：与物理组签/子签点击同一动作函数（R32）。
     * TAP 对 y<72 一律 miss，这是唯一能机器覆盖手指导航路径的入口。 */
    if (argc == 3 && strcasecmp(argv[1], "tab") == 0) {
        if (sloop_ui_current_page() >= APP_STATE_PAGES) {
            printf("UI ERR not_started\n");
            return 1;
        }
        uint8_t found = 0xFF;
        for (uint8_t g = 0; g < sloop_ui_group_count(); g++) {
            const char *name = sloop_ui_group_name(g);
            if (name != NULL && strcasecmp(argv[2], name) == 0) {
                found = g;
                break;
            }
        }
        if (found == 0xFF) {
            printf("UI ERR group %s\n", argv[2]);
            return 1;
        }
        esp_err_t ret = sloop_ui_group_select(found);
        uint8_t page = sloop_ui_current_page();
        if (ret == ESP_OK) {
            printf("UI TAB %s page=%s (%u)\n", sloop_ui_group_name(found),
                   page < APP_STATE_PAGES ? k_page_names[page] : "?", (unsigned)page);
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_NO_MEM) {
            printf("UI ERR page_build %u\n", (unsigned)page);
        } else if (ret == ESP_ERR_INVALID_STATE) {
            printf("UI ERR not_started\n");
        } else {
            /* 组存在但没有已注册页：组签也不显示，不可点击（空组） */
            printf("UI ERR group %s\n", sloop_ui_group_name(found));
        }
        return 1;
    }
    if (argc == 3 && strcasecmp(argv[1], "sub") == 0) {
        if (sloop_ui_current_page() >= APP_STATE_PAGES) {
            printf("UI ERR not_started\n");
            return 1;
        }
        char *end = NULL;
        long idx = strtol(argv[2], &end, 0);
        /* 下行子签固定 5 个槽位（ui_nav.h UI_GROUP_MAX=5；最大的组 EDIT = 4 页）：
         * 0..4 之外的 index 一律用法错误（与 sloop_ui_sub_select 的上界同口径）。 */
        if (end == argv[2] || *end != '\0' || idx < 0 || idx > 4) {
            printf("用法: UI SUB <index=0..4>（当前组的子签下标；组内最多 5 页）\n");
            return 1;
        }
        esp_err_t ret = sloop_ui_sub_select((uint8_t)idx);
        uint8_t page = sloop_ui_current_page();
        if (ret == ESP_OK) {
            printf("UI SUB %ld page=%s (%u)\n", idx,
                   page < APP_STATE_PAGES ? k_page_names[page] : "?", (unsigned)page);
            return 0;
        }
        if (ret == ESP_ERR_TIMEOUT) {
            printf("UI ERR lock_timeout\n");
        } else if (ret == ESP_ERR_NO_MEM) {
            printf("UI ERR page_build %u\n", (unsigned)page);
        } else if (ret == ESP_ERR_INVALID_STATE) {
            printf("UI ERR not_started\n");
        } else {
            /* 下标越界或单页组（子行为空，没有可点的子签） */
            printf("UI ERR sub %ld\n", idx);
        }
        return 1;
    }
    printf("用法: UI <mixer|seq|live|sound|analog|fm6|sample|dsyn|fm6p|projects|presets|song|system|tools|device> | UI MEM | UI MENU [OPEN|CLOSE|SEL <0..16>|NEXT|PREV] | UI WINDOW [<start> <len>] | "
           "UI MIXER LEVEL <track=0..3> | "
           "UI LANE [<lane=0..15>]（Sequencer 页选中 lane） | UI STEPDLG [open [step] | close]（步编辑对话框） | "
           "UI DSYN [KIT <0..3> | LANE <0..15> | PAGE <0..3>] | "
           "UI FM6P [OP <0..5> | PAGE <0..5>] | UI SOUND|SAMPLE CHIP [<n>] | "
           "UI KNOB <slot> <press|drag> <dx> <dy> | UI CLICK <x> <y> | UI DOWN <x> <y> | UI MOVE <x> <y> | UI UP | "
           "UI DRAG <x1> <y1> <x2> <y2> [steps [hold [latch]]] | UI LPRESS <x> <y> [ms] | "
           "UI SCROLL <x> <y>（Sequencer 页滚动容器） | UI ROLL（Sequencer 页卷帘读口） | "
           "UI TAB <group> | UI SUB <index=0..4> | "
           "UI FORCEFAIL <page> [on|off] | UI QUIESCE <on|off> | UI LOCKHOLD <ms>（无参打印当前页）\n"
           "WINDOW: start 向下对齐 16（bank = start/16，0..48），len 1..16；无参打印当前窗口\n"
           "LANE: Sequencer 页选中的鼓 lane（0..15，页内局部态）；无参打印当前值\n"
           "TAB/SUB: 与物理组签/子签点击同一路径（TAP 不路由页签；TAB 进上次子页，SUB 切当前组子签）\n"
           "FORCEFAIL: 已建当前页立即重建到失败态（回显 state=failed）；已建非当前页回到未建态"
           "（state=unbuilt，注入待命）；未建页下一次构建失败；"
           "off 只撤销未消费的注入\n"
           "LOCKHOLD: 辅助任务持 LVGL 锁 ms 毫秒，紧随的 ENG SELFTEST 应回 result=FAIL reason=quiesce\n");
    return 1;
}

/* TEXT（5E-1 Task 4）：共享文本输入模态的诊断入口。字符串参数可带引号——esp_console 的分词
 * 只按空白切、引号原样留在 token 里：OPEN 的 title / initial 各取一个 token（标题不含空格），
 * TYPE 把剩余 token 用空格拼回一行再剥引号（`TEXT TYPE "AB CDE"` ⇒ `AB CDE`）。字符过滤与
 * 上限在 sloop_ui 的纯模型里（text_input.h），本命令只做分词与回显。
 * 回显：OPEN `TEXT OPEN active=1 title="…" max=<n> charset=<n> len=<n> text="…"`；
 * TYPE `TEXT TYPE len=<n> text="…"`；OK `TEXT OK active=0 len=<n> text="…" pending=1`；
 * CANCEL `TEXT CANCEL active=0`；STAT `TEXT active=<0|1> len=<n> text="…"`（逐字固定）。 */
static void text_strip_quotes(char *s)
{
    const size_t n = strlen(s);
    if (n == 0) return;
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        memmove(s, s + 1, n - 2);
        s[n - 2] = '\0';
    } else if (s[0] == '"') {
        memmove(s, s + 1, n);
    } else if (s[n - 1] == '"') {
        s[n - 1] = '\0';
    }
}

static int text_command(int argc, char **argv)
{
    if (argc >= 2 && strcasecmp(argv[1], "open") == 0) {
        if (argc != 5 && argc != 6) {
            printf("TEXT ERR invalid\n");
            return 1;
        }
        char targ[SLOOP_UI_TEXT_TITLE_MAX * 2 + 1];
        char iarg[64];
        snprintf(targ, sizeof(targ), "%s", argv[2]);
        text_strip_quotes(targ);
        /* 标题不静默截断：超 24 字节直接拒绝（屏幕与 STAT 都显示完整标题） */
        if (strlen(targ) > SLOOP_UI_TEXT_TITLE_MAX) {
            printf("TEXT ERR invalid\n");
            return 1;
        }
        size_t in = strlen(argv[3]);
        if (in >= sizeof(iarg)) in = sizeof(iarg) - 1u;
        memcpy(iarg, argv[3], in);
        iarg[in] = '\0';
        text_strip_quotes(iarg);
        char *end = NULL;
        unsigned long max = strtoul(argv[4], &end, 0);
        if (end == argv[4] || *end != '\0' || max == 0 || max > 255) {
            printf("TEXT ERR invalid\n");
            return 1;
        }
        unsigned long charset = 0;
        if (argc == 6) {
            charset = strtoul(argv[5], &end, 0);
            if (end == argv[5] || *end != '\0') {
                printf("TEXT ERR invalid\n");
                return 1;
            }
        }
        if (!sloop_ui_text_open(targ, iarg, (uint8_t)max, (uint8_t)charset)) {
            printf("TEXT ERR invalid\n");
            return 1;
        }
        sloop_ui_text_stat_t st;
        (void)sloop_ui_text_stat(&st);
        printf("TEXT OPEN active=1 title=\"%s\" max=%u charset=%u len=%u text=\"%s\"\n", st.title,
               (unsigned)st.max_len, (unsigned)st.charset, (unsigned)st.len, st.text);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[1], "type") == 0) {
        if (!sloop_ui_text_active()) {
            printf("TEXT ERR not_active\n");
            return 1;
        }
        /* 把剩余 token 拼回一行（引号内空格在分词后丢了或变成了分词边界，拼回一致） */
        char text[SLOOP_UI_TEXT_MAX * 2 + 1] = "";
        size_t used = 0;
        for (int i = 2; i < argc && used + 1 < sizeof(text); i++) {
            const size_t n = strlen(argv[i]);
            if (i > 2 && used + 1 < sizeof(text)) text[used++] = ' ';
            const size_t take = n < sizeof(text) - 1 - used ? n : sizeof(text) - 1 - used;
            memcpy(text + used, argv[i], take);
            used += take;
        }
        text[used] = '\0';
        text_strip_quotes(text);
        /* 逐字符喂同一个纯模型（console TYPE 与键盘路由同源：字符集与上限一致） */
        for (const char *p = text; *p != '\0'; p++) (void)sloop_ui_text_type(*p);
        sloop_ui_text_stat_t st;
        (void)sloop_ui_text_stat(&st);
        printf("TEXT TYPE len=%u text=\"%s\"\n", (unsigned)st.len, st.text);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "ok") == 0) {
        if (!sloop_ui_text_active()) {
            printf("TEXT ERR not_active\n");
            return 1;
        }
        sloop_ui_text_confirm();
        sloop_ui_text_stat_t st;
        (void)sloop_ui_text_stat(&st);
        printf("TEXT OK active=0 len=%u text=\"%s\" pending=%u\n", (unsigned)st.len, st.text,
               st.pending ? 1u : 0u);
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "cancel") == 0) {
        if (!sloop_ui_text_active()) {
            printf("TEXT ERR not_active\n");
            return 1;
        }
        sloop_ui_text_cancel();
        printf("TEXT CANCEL active=0\n");
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "stat") == 0) {
        sloop_ui_text_stat_t st;
        (void)sloop_ui_text_stat(&st);
        printf("TEXT active=%u len=%u text=\"%s\"\n", st.active ? 1u : 0u, (unsigned)st.len,
               st.text);
        return 0;
    }
    printf("用法: TEXT OPEN <title> <initial> <max=1..32> [charset=0|1|2] | TEXT TYPE <text> | "
           "TEXT OK | TEXT CANCEL | TEXT STAT\n"
           "字符串可带引号；charset 0 = A-Z 0-9 space - _ . # + ( ) &（默认），1 = 名字集，"
           "2 = 可打印 ASCII\n");
    return 1;
}

/* KEY（InputManager 注入）：与物理键盘同一入口 sloop_ui_input_key()。
 * 延迟口径 = 命令入口 → 该调用返回（含 state_apply 的状态互斥与引擎写），
 * 每条命令打印 elapsed_us，KEY STATS 给出累计均值/最大。 */
static uint32_t s_key_calls;
static uint64_t s_key_us_sum;
static uint32_t s_key_us_max;
static uint32_t s_key_seq_seq;  /* 上一次已回显的 SEQUENCER 页提示序号（0 = 无） */

static int key_command(int argc, char **argv)
{
    if (argc == 2 && strcasecmp(argv[1], "stats") == 0) {
        /* phys = input 任务自己从键盘轮询派发的事件数（物理按键）。input_stack_free 是 input
         * 任务循环里采样的栈高水位最小值：只有物理按键走过深路径（快照 + 命令体）才会下降，
         * console 的 KEY 注入跑在 console 任务上、量不到它——phys=0 时该读数只说明轮询循环
         * 很浅，脚本不得据此判输入路径的栈安全（R13）。 */
        printf("KEY STATS count=%u mean_us=%u max_us=%u input_stack_free=%u phys=%u quiesce_dropped=%u\n",
               (unsigned)s_key_calls, (unsigned)(s_key_calls ? s_key_us_sum / s_key_calls : 0),
               (unsigned)s_key_us_max, (unsigned)sloop_ui_input_stack_free(),
               (unsigned)sloop_ui_input_physical_events(),
               (unsigned)sloop_ui_input_quiesce_dropped());
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "panic") == 0) {
        sloop_ui_input_panic();
        printf("KEY PANIC OK（音符/层键/待切页已清）\n");
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[1], "stats") == 0 && strcasecmp(argv[2], "reset") == 0) {
        s_key_calls = 0;
        s_key_us_sum = 0;
        s_key_us_max = 0;
        printf("KEY STATS reset\n");
        return 0;
    }
    if (argc == 3) {
        char *end = NULL;
        unsigned long code = strtoul(argv[1], &end, 0);
        bool down = strcasecmp(argv[2], "down") == 0;
        if (end != argv[1] && *end == '\0' && code <= 0x7F && (down || strcasecmp(argv[2], "up") == 0)) {
            int64_t t0 = esp_timer_get_time();
            sloop_ui_input_key((uint8_t)code, down);
            uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
            if (sloop_ui_quiesced()) {
                /* 诊断期：与物理键盘同入口被丢弃（计数在 input 侧，KEY STATS
                 * quiesce_dropped 可回读）；独立令牌与正常回显区分 */
                printf("KEY ERR quiesced\n");
                return 1;
            }
            s_key_calls++;
            s_key_us_sum += us;
            if (us > s_key_us_max) s_key_us_max = us;
            /* SEQUENCER 页光标 / ENTER / EDIT 层步工具（Aa+k / Aa+l / Aa+9；5D-1b 随旧 STEP 页迁入）：
             * 有新提示时在行尾追加（与屏幕状态行同源：sloop_ui_seq_hint_text）。行尾 `oct=` = 当前键盘
             * 八度（DI-53；任何键的注入都带，不发声即可读）。*/
            uint32_t seq_seq = 0;
            const char *seq_txt = sloop_ui_seq_hint_text(&seq_seq);
            if (seq_txt != NULL && seq_seq != s_key_seq_seq) {
                s_key_seq_seq = seq_seq;
                printf("KEY 0x%02lX %s %s elapsed_us=%u seq=\"%s\" oct=%d\n", code,
                       down ? "down" : "up", tab5_kb_key_name((uint8_t)code), (unsigned)us,
                       seq_txt, (int)sloop_ui_input_octave());
                return 0;
            }
            printf("KEY 0x%02lX %s %s elapsed_us=%u oct=%d\n", code, down ? "down" : "up",
                   tab5_kb_key_name((uint8_t)code), (unsigned)us, (int)sloop_ui_input_octave());
            return 0;
        }
    }
    printf("用法: KEY <code=十进制|0xhex> <down|up> | KEY STATS [RESET] | KEY PANIC\n"
           "code = tab5_keyboard 事件码 (row<<4|col)：sym=0x30 Aa=0x31 ctrl=0x40 alt=0x41 "
           "z=0x42 space=0x4D esc=0x00 tab=0x20\n"
           "PANIC = 全停（释放已按下音符、清层键与待切页）\n");
    return 1;
}

/* TAP（触摸注入）：TAP <x> <y>，屏幕绝对坐标（含页签条，与触摸 indev 同口径）。
 * 按当前页 hit-test 表派发与控件回调相同的动作函数（ADR-005：EditCmd 层等价，
 * 不声称原始指针事件等价）。命中打印动作与参数；未命中打印
 * "TAP miss x,y page=P" 并返回 1（不改状态、不崩溃）。坐标上界取 SCR_W/SCR_H
 * （与截屏帧同一屏幕几何）。sloop_ui 未导出宽高，其私有 theme.h 的 UI_W/UI_H
 * 即同值 1280×720；main 不跨组件包含 sloop_ui/src 的私有头，故此处沿用 SCR_W/SCR_H。 */

/* app_seq_status_t → console 令牌（TAP 的鼓格 / Sequencer 控制条 / SONG 回显共用）。 */
static const char *seq_status_token(uint8_t status)
{
    static const char *const tok[] = {"idle", "ok", "not_found", "invalid",
                                      "full", "blocked", "frozen", "error"};
    return status < sizeof(tok) / sizeof(tok[0]) ? tok[status] : "error";
}

/* FM6 页动作编号 → console 令牌（sloop_fm6p_act_t；只读映射）。 */
static const char *fm6p_act_name(uint8_t act)
{
    static const char *const tok[] = {"read", "send", "load",  "store", "use",   "erase", "switch",
                                      "live", "store_mode", "name", "init", "random", "alg"};
    return act < sizeof(tok) / sizeof(tok[0]) ? tok[act] : "?";
}

static int tap_command(int argc, char **argv)
{
    long x = 0, y = 0;
    bool args_ok = argc == 3;
    if (args_ok) {
        char *end = NULL;
        x = strtol(argv[1], &end, 10);
        args_ok = end != argv[1] && *end == '\0' && x >= 0 && x < SCR_W;
    }
    if (args_ok) {
        char *end = NULL;
        y = strtol(argv[2], &end, 10);
        args_ok = end != argv[2] && *end == '\0' && y >= 0 && y < SCR_H;
    }
    if (!args_ok) {
        printf("用法: TAP <x=0..%d> <y=0..%d>（屏幕绝对坐标，含 72px 页签条；按当前页 hit-test 表）\n",
               SCR_W - 1, SCR_H - 1);
        return 1;
    }

    sloop_tap_result_t r;
    sloop_tap_result_status_t status = sloop_ui_input_tap((int16_t)x, (int16_t)y, &r);
    unsigned page = (unsigned)sloop_ui_current_page();
    if (status == SLOOP_TAP_RESULT_LOCK_TIMEOUT) {
        /* 锁超时 = 没派发：单独的错误令牌，避免被脚本的 miss 断言当成「正常未命中」 */
        printf("TAP ERR lvgl_lock_timeout\n");
        return 1;
    }
    if (status == SLOOP_TAP_RESULT_QUIESCED) {
        /* 诊断期静默 = 没派发（与 miss/lock_timeout 分开） */
        printf("TAP ERR quiesced\n");
        return 1;
    }
    if (status != SLOOP_TAP_RESULT_OK) {
        if (page == 0xFF) {
            printf("TAP miss %ld,%ld page=n/a\n", x, y);
        } else {
            printf("TAP miss %ld,%ld page=%u\n", x, y, page);
        }
        return 1;
    }
    switch (r.kind) {
    case SLOOP_TAP_TRACK_CARD:
        printf("TAP %ld,%ld page=%u -> TRACKS select track=%u CMD_SELECT_TRACK\n", x, y, page,
               (unsigned)r.a);
        break;
    case SLOOP_TAP_PARAM_STEP:
        printf("TAP %ld,%ld page=%u -> PARAM slot=%u id=%u delta=%+d value=%d\n", x, y, page,
               (unsigned)r.a, (unsigned)r.b, (int)r.d, (int)r.v);
        break;
    case SLOOP_TAP_PARAM_FOCUS:
        printf("TAP %ld,%ld page=%u -> PARAM slot=%u focus\n", x, y, page, (unsigned)r.a);
        break;
    case SLOOP_TAP_PARAM_LOCKED:
        /* 引擎页不适用（选中轨引擎 ≠ 页声明/鼓轨）或鼓轨逐槽规则锁定的槽：未下发命令 */
        printf("TAP %ld,%ld page=%u -> PARAM slot=%u locked (page or slot N/A)\n", x, y, page,
               (unsigned)r.a);
        break;
    case SLOOP_TAP_PARAM_CHIP:
        printf("TAP %ld,%ld page=%u -> PARAMS %s chip=%u select\n", x, y, page,
               r.a < APP_STATE_PAGES ? k_page_names[r.a] : "?", (unsigned)r.b);
        break;
    case SLOOP_TAP_FILE_SLOT:
        /* FILE 页（PROJECTS/PRESETS）：槽位选中。状态行文本/引擎结果另由 STORE/STATE
         * 断言（槽列表与 hash 才是存储真值）。 */
        printf("TAP %ld,%ld page=%u -> FILE %s slot=%u select\n", x, y, page,
               page < APP_STATE_PAGES ? k_page_names[page] : "?", (unsigned)r.b);
        break;
    case SLOOP_TAP_FILE_ACTION: {
        /* 动作按钮：把页面状态行文本一起回显（与屏幕同源：sloop_ui_file_status_text）
         * ——播放中拒绝（STOP BEFORE SAVE）、鼓轨（DRUM TRACK: NO SOUND）、NO STORAGE
         * 都能被脚本按文本断言，而不是只看像素。 */
        static const char *const acts[] = {"save", "load", "erase"};
        const char *text = sloop_ui_file_status_text();
        printf("TAP %ld,%ld page=%u -> FILE %s slot=%u action=%s status=\"%s\"\n", x, y, page,
               page < APP_STATE_PAGES ? k_page_names[page] : "?", (unsigned)r.b,
               (unsigned)r.v < 3 ? acts[r.v] : "?", text != NULL ? text : "?");
        break;
    }
    case SLOOP_TAP_TEXT: {
        /* 共享文本输入模态（5E-1 Task 4）：DEL / OK / CANCEL（b = 操作后长度、v = active）*/
        static const char *const acts[] = {"del", "ok", "cancel"};
        printf("TAP %ld,%ld page=%u -> TEXT %s len=%u active=%u\n", x, y, page,
               r.a < sizeof(acts) / sizeof(acts[0]) ? acts[r.a] : "?", (unsigned)r.b,
               (unsigned)r.v);
        break;
    }
    case SLOOP_TAP_SOUND_ENGINE:
    case SLOOP_TAP_SOUND_PRESET:
    case SLOOP_TAP_SOUND_KIT: {
        /* SOUND 页眉行（P4-F Task 5）：value = 写后回读的下标（引擎/预置/kit 号），name
         * 取自状态层投影（与屏幕同源：app_state_t.sound）。err = sound_status（KIT 行的
         * 0 = 已下发，CMD_SET_PARAM 没有独立的状态字段）；失败（冻结，未调引擎）另带
         * ERR 令牌。 */
        static const char *const what[] = {"ENGINE", "PRESET", "KIT"};
        static const char *const status_txt[] = {"OK", "OK", "INVALID", "FROZEN"};
        static const char *const err_txt[] = {NULL, NULL, "invalid", "frozen"};
        app_state_t st;
        state_get_copy(&st);
        const char *name = r.kind == SLOOP_TAP_SOUND_KIT ? st.sound.kit_name
                          : r.kind == SLOOP_TAP_SOUND_PRESET ? st.sound.preset_name
                                                             : st.sound.engine_name;
        uint8_t kind = (uint8_t)(r.kind - SLOOP_TAP_SOUND_ENGINE);
        uint8_t err = r.err <= APP_SOUND_STATUS_FROZEN ? r.err : 0u;
        if (err_txt[err] != NULL) {
            printf("TAP %ld,%ld page=%u -> SOUND %s value=%u name=\"%s\" ERR %s status=\"%s\"\n",
                   x, y, page, what[kind], (unsigned)r.a, name, err_txt[err], status_txt[err]);
        } else {
            printf("TAP %ld,%ld page=%u -> SOUND %s value=%u name=\"%s\" status=\"%s\"\n", x, y,
                   page, what[kind], (unsigned)r.a, name, status_txt[err]);
        }
        break;
    }
    case SLOOP_TAP_BANK_SLOT:
        /* SOUND 页 bank 目标槽 ±（仅 FM6 引擎时行可见）：只改目标槽（不写存储/引擎），
         * 回显落地槽号 */
        printf("TAP %ld,%ld page=%u -> BANK slot=%u delta=%+d\n", x, y, page, (unsigned)r.b,
               (int)r.d);
        break;
    case SLOOP_TAP_BANK_STORE:
    case SLOOP_TAP_BANK_ERASE: {
        /* BANK SAVE/ERASE：与 FILE 页动作按钮同一回显形态（动作 + 状态行文本同源，
         * 播放中 STOP BEFORE SAVE / 未就绪 NO STORAGE / 鼓轨都能按文本断言）。 */
        const char *text = sloop_ui_bank_status_text();
        printf("TAP %ld,%ld page=%u -> BANK slot=%u action=%s status=\"%s\"\n", x, y, page,
               (unsigned)r.b, r.kind == SLOOP_TAP_BANK_STORE ? "save" : "erase",
               text != NULL ? text : "?");
        break;
    }
    case SLOOP_TAP_SAMPLE_SLOT: {
        /* SAMPLE 页槽管理行：选中槽 = 把 SET 宏写到 base + 槽号。v=0 = 页面拒绝
         * （锁定页/描述符不可用，未下发命令），回显走 `status="…"` 形式（BANK 行同形）。 */
        const char *text = sloop_ui_sample_status_text();
        if (r.v == 0) {
            printf("TAP %ld,%ld page=%u -> SAMPLE slot=- select status=\"%s\"\n", x, y, page,
                   text != NULL ? text : "?");
        } else {
            printf("TAP %ld,%ld page=%u -> SAMPLE slot=%u select\n", x, y, page, (unsigned)r.b);
        }
        break;
    }
    case SLOOP_TAP_SAMPLE_ACTION: {
        /* ERASE chip：与 BANK 行同一回显形态（动作 + 状态行文本同源：
         * sloop_ui_sample_status_text）。`NOT USR`（当前 SET 不在 USR1..USR4）、
         * `STOP BEFORE ERASE`（走带中）、`NO STORAGE`（存储未就绪）都能按文本断言。 */
        const char *text = sloop_ui_sample_status_text();
        /* b = 当前 SET 指向的槽；`NOT USR` 时没有槽号（页面未下发命令）→ 回显 `slot=-` */
        if (r.b < SLOOP_STORE_SAMPLES) {
            printf("TAP %ld,%ld page=%u -> SAMPLE slot=%u action=erase status=\"%s\"\n", x, y,
                   page, (unsigned)r.b, text != NULL ? text : "?");
        } else {
            printf("TAP %ld,%ld page=%u -> SAMPLE slot=- action=erase status=\"%s\"\n", x, y,
                   page, text != NULL ? text : "?");
        }
        break;
    }
    case SLOOP_TAP_SAMPLE_UI: {
        /* Samples 页其余控件（5E-2 Task 10）：a=sloop_sample_ctl_t、b=行/序号、
         * v=写后回读值、d=方向（WAVE：1=加标记 / 0=选中标记）、err=2 命令失败。
         * 状态行文本与屏幕同源（sloop_ui_sample_status_text）。 */
        const char *text = sloop_ui_sample_status_text();
        const char *st = text != NULL ? text : "?";
        const uint8_t ctl = r.a;
        const uint8_t row = r.b;
        const int v = (int)r.v;
        switch (ctl) {
        case SLOOP_SAMPLE_CTL_SLOT_MENU:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=slot open=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_NAME:
            printf("TAP %ld,%ld page=%u -> SAMPLE name value=\"%s\" len=%d\n", x, y, page,
                   sloop_ui_sample_name(), v);
            break;
        case SLOOP_SAMPLE_CTL_SEND:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=send slot=%u kind=%s status=\"%s\"\n",
                   x, y, page, (unsigned)sloop_ui_sample_slot_get(),
                   sloop_ui_sample_mode_get() == 0u ? "files" : "chop", st);
            break;
        case SLOOP_SAMPLE_CTL_PLAYON:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=playon track=%u value=%d status=\"%s\"\n",
                   x, y, page, (unsigned)(row + 1u), v, st);
            break;
        case SLOOP_SAMPLE_CTL_FILES:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=files mode=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_CHOP:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=chop mode=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_OPEN:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=open files=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_CLEAR:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=clear files=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_PICK_ROW:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=open pick=%u files=%d status=\"%s\"\n",
                   x, y, page, (unsigned)row, v, st);
            break;
        case SLOOP_SAMPLE_CTL_PICK_CLOSE:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=open close\n", x, y, page);
            break;
        case SLOOP_SAMPLE_CTL_FILE_PLAY:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=play row=%u status=\"%s\"\n", x, y, page,
                   (unsigned)row, st);
            break;
        case SLOOP_SAMPLE_CTL_FILE_ROOT_DN:
        case SLOOP_SAMPLE_CTL_FILE_ROOT_UP:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=root row=%u value=%d delta=%+d\n", x, y,
                   page, (unsigned)row, v,
                   ctl == SLOOP_SAMPLE_CTL_FILE_ROOT_UP ? 1 : -1);
            break;
        case SLOOP_SAMPLE_CTL_FILE_LOOP:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=loop row=%u value=%d status=\"%s\"\n", x,
                   y, page, (unsigned)row, v, st);
            break;
        case SLOOP_SAMPLE_CTL_FILE_LO_DN:
        case SLOOP_SAMPLE_CTL_FILE_LO_UP:
        case SLOOP_SAMPLE_CTL_FILE_HI_DN:
        case SLOOP_SAMPLE_CTL_FILE_HI_UP:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=range row=%u value=%d delta=%+d\n", x, y,
                   page, (unsigned)row, v,
                   (ctl == SLOOP_SAMPLE_CTL_FILE_LO_UP || ctl == SLOOP_SAMPLE_CTL_FILE_HI_UP) ? 1
                                                                                               : -1);
            break;
        case SLOOP_SAMPLE_CTL_FILE_DEL:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=delete row=%u files=%d\n", x, y, page,
                   (unsigned)row, v);
            break;
        case SLOOP_SAMPLE_CTL_WAVE:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=%s mark=%d d=%+d%s status=\"%s\"\n", x, y,
                   page, r.d > 0 ? "add" : "select", v, (int)r.d, r.err != 0u ? " ERR" : "", st);
            break;
        case SLOOP_SAMPLE_CTL_KEEP:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=keep value=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_LEN_DN:
        case SLOOP_SAMPLE_CTL_LEN_UP:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=len value=%d delta=%+d\n", x, y, page, v,
                   ctl == SLOOP_SAMPLE_CTL_LEN_UP ? 1 : -1);
            break;
        case SLOOP_SAMPLE_CTL_POS_DN50:
        case SLOOP_SAMPLE_CTL_POS_DN10:
        case SLOOP_SAMPLE_CTL_POS_UP10:
        case SLOOP_SAMPLE_CTL_POS_UP50:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=pos value=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_FULL:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=full\n", x, y, page);
            break;
        case SLOOP_SAMPLE_CTL_CHOP_DEL:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=del marks=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_HITS:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=hits marks=%d status=\"%s\"\n", x, y,
                   page, v, st);
            break;
        case SLOOP_SAMPLE_CTL_SENS_DN:
        case SLOOP_SAMPLE_CTL_SENS_UP:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=sens value=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_GRID:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=grid div=%d status=\"%s\"\n", x, y, page,
                   v, st);
            break;
        case SLOOP_SAMPLE_CTL_EQUAL:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=equal value=%d status=\"%s\"\n", x, y,
                   page, v, st);
            break;
        case SLOOP_SAMPLE_CTL_KEY_DN:
        case SLOOP_SAMPLE_CTL_KEY_UP:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=key value=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_MODE:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=mode value=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_LOOP:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=loop value=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_MAXLEN:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=maxlen value=%d\n", x, y, page, v);
            break;
        case SLOOP_SAMPLE_CTL_FIT:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=fit value=%d status=\"%s\"\n", x, y,
                   page, v, st);
            break;
        case SLOOP_SAMPLE_CTL_ALL:
        case SLOOP_SAMPLE_CTL_NONE:
        case SLOOP_SAMPLE_CTL_CLEAR_MARKS:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=%s marks=%d\n", x, y, page,
                   ctl == SLOOP_SAMPLE_CTL_ALL ? "all"
                   : ctl == SLOOP_SAMPLE_CTL_NONE ? "none"
                                                  : "clear",
                   v);
            break;
        case SLOOP_SAMPLE_CTL_PAD:
            printf("TAP %ld,%ld page=%u -> SAMPLE chop op=pad index=%u note=%d status=\"%s\"\n", x,
                   y, page, (unsigned)row, v, st);
            break;
        case SLOOP_SAMPLE_CTL_ENGINE:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=engine slot=%u value=%d delta=%+d\n", x,
                   y, page, (unsigned)row, v, (int)r.d);
            break;
        case SLOOP_SAMPLE_CTL_RECORD:
            printf("TAP %ld,%ld page=%u -> SAMPLE action=record state=%d status=\"%s\"\n", x, y,
                   page, v, st);
            break;
        default:
            printf("TAP %ld,%ld page=%u -> SAMPLE ctl=%u value=%d\n", x, y, page, (unsigned)ctl,
                   v);
            break;
        }
        break;
    }
    case SLOOP_TAP_DSYN_SEL:
        /* DSYN 页选择：kit chip / lane 垫（lane 垫见 ACTION） / 卡片旋钮（只设焦点）。
         * card = 卡片 0..3（TONE/NOISE/FILTER/OUTPUT）；v = 旋钮扁平下标（卡片命中 -1）。 */
        if (r.v >= 0) {
            printf("TAP %ld,%ld page=%u -> DSYN kit=%u lane=%u card=%u knob=%d select\n", x, y,
                   page, (unsigned)r.kit, (unsigned)r.lane, (unsigned)(uint8_t)r.d, (int)r.v);
        } else {
            printf("TAP %ld,%ld page=%u -> DSYN kit=%u lane=%u card=%u select\n", x, y, page,
                   (unsigned)r.kit, (unsigned)r.lane, (unsigned)(uint8_t)r.d);
        }
        break;
    case SLOOP_TAP_DSYN_FIELD: {
        /* 单字段写（拖动 / 键盘 / UI DSYN KNOB）：字段名来自页面模块（0x80/0x81 是
         * CRUSH / S&H 伪控件），value 是写后回读，status 与屏幕状态行同源。 */
        const char *name = sloop_ui_dsyn_field_name(r.a);
        const char *text = sloop_ui_dsyn_status_text();
        if (r.err != 0u) {
            printf("TAP %ld,%ld page=%u -> DSYN kit=%u lane=%u card=%u knob=%d field=%s "
                   "value=%d ERR error status=\"%s\"\n", x, y, page, (unsigned)r.kit,
                   (unsigned)r.lane, (unsigned)r.b, (int)r.d, name != NULL ? name : "?",
                   (int)r.v, text != NULL ? text : "");
        } else {
            printf("TAP %ld,%ld page=%u -> DSYN kit=%u lane=%u card=%u knob=%d field=%s "
                   "value=%d status=\"%s\"\n", x, y, page, (unsigned)r.kit, (unsigned)r.lane,
                   (unsigned)r.b, (int)r.d, name != NULL ? name : "?", (int)r.v,
                   text != NULL ? text : "");
        }
        break;
    }
    case SLOOP_TAP_DSYN_ACTION: {
        /* 动作卡 / lane 垫（5E-3 Task 14）：a=sloop_dsyn_act_t、b=kit、d=lane、
         * v=结果（STORE=rc / LANE=velocity / 其它 0/1）、err=0 成功 / 1 被拒。 */
        static const char *const act_names[] = {"STORE", "USE", "COPY", "RESET", "NAME", "LANE",
                                                "FROM"};
        const char *act = r.a < sizeof(act_names) / sizeof(act_names[0]) ? act_names[r.a] : "?";
        const char *text = sloop_ui_dsyn_status_text();
        char name[24] = "";
        sloop_dsyn_kit_t kit;
        if (r.a == SLOOP_DSYN_ACT_NAME && sloop_ui_dsyn_kit(r.b, &kit)) {
            snprintf(name, sizeof(name), " name=\"%.8s\"", kit.name);
        }
        printf("TAP %ld,%ld page=%u -> DSYN kit=%u lane=%u action=%s value=%d%s%s status=\"%s\"\n",
               x, y, page, (unsigned)r.b, (unsigned)(uint8_t)r.d, act, (int)r.v,
               r.err != 0u ? " ERR error" : "", name, text != NULL ? text : "");
        break;
    }
    case SLOOP_TAP_DSYN_STORE: {
        /* 空位（5E-3 Task 14 起 Store 走 ACTION）：保留旧回显给历史日志。 */
        const char *text = sloop_ui_dsyn_status_text();
        printf("TAP %ld,%ld page=%u -> DSYN STORE status=\"%s\"\n", x, y, page,
               text != NULL ? text : "?");
        break;
    }
    case SLOOP_TAP_DSYN_AUDITION:
        printf("TAP %ld,%ld page=%u -> DSYN AUDITION lane=%u\n", x, y, page, (unsigned)r.b);
        break;
    case SLOOP_TAP_DSYN_KIT: {
        const char *text = sloop_ui_dsyn_status_text();
        if (r.err != 0u) {
            printf("TAP %ld,%ld page=%u -> DSYN KIT src=%d ERR error status=\"%s\"\n", x, y, page,
                   (int)r.v, text != NULL ? text : "");
        } else {
            printf("TAP %ld,%ld page=%u -> DSYN KIT src=%d\n", x, y, page, (int)r.v);
        }
        break;
    }
    case SLOOP_TAP_FM6P_SEL: {
        /* 选择：轨道 chip / 槽菜单 / 算子卡 / 旋钮焦点（页内 UI 局部态）。 */
        if (r.v >= 0 && r.v < (int16_t)SLOOP_UI_FM6P_KNOBS) {
            const char *name = sloop_ui_fm6p_field_name(r.kit, r.lane);
            printf("TAP %ld,%ld page=%u -> FM6P track=%u slot=%u op=%u knob=%s select\n", x, y, page,
                   (unsigned)r.a, (unsigned)r.b, (unsigned)(r.d + 1), name != NULL ? name : "?");
        } else {
            printf("TAP %ld,%ld page=%u -> FM6P track=%u slot=%u op=%u select\n", x, y, page,
                   (unsigned)r.a, (unsigned)r.b, (unsigned)(r.d + 1));
        }
        break;
    }
    case SLOOP_TAP_FM6P_FIELD: {
        /* 单字段写：ALG 用独立回显（脚本按值判），其余给旋钮名 + 写后回读。 */
        const char *text = sloop_ui_fm6p_status_text();
        if (r.a == SLOOP_FM6_GLOBAL_OP && r.b == (uint8_t)SLOOP_FM6_ALG_FIELD) {
            printf("TAP %ld,%ld page=%u -> FM6P ALG value=%d%s status=\"%s\"\n", x, y, page,
                   (int)r.v, r.err != 0u ? " ERR" : "", text != NULL ? text : "");
        } else {
            const char *name = sloop_ui_fm6p_field_name((uint8_t)r.a, (uint8_t)r.b);
            printf("TAP %ld,%ld page=%u -> FM6P op=%u knob=%s value=%d%s status=\"%s\"\n", x, y,
                   page, (unsigned)(r.a + 1u), name != NULL ? name : "?", (int)r.v,
                   r.err != 0u ? " ERR" : "", text != NULL ? text : "");
        }
        break;
    }
    case SLOOP_TAP_FM6P_BANK:
        /* 槽下拉：只改页内目标槽（不写存储/引擎） */
        printf("TAP %ld,%ld page=%u -> FM6P slot=%u select\n", x, y, page, (unsigned)r.a);
        break;
    case SLOOP_TAP_FM6P_SAVE: {
        /* 库条/Voice 动作结果：a=sloop_fm6p_act_t b=槽 v=rc err=0/1，文本与屏幕同源。 */
        const char *text = sloop_ui_fm6p_status_text();
        printf("TAP %ld,%ld page=%u -> FM6P track=%u slot=%u action=%s value=%d err=%u status=\"%s\"\n",
               x, y, page, (unsigned)r.kit, (unsigned)r.b, fm6p_act_name((uint8_t)r.a), (int)r.v,
               (unsigned)r.err, text != NULL ? text : "");
        break;
    }
    case SLOOP_TAP_SONG_SECTION:
        /* SONG 页 A–D 卡：只改 UI 局部选中（不写引擎）；链采集中同一 tap 也会把该
         * section 追加进临时列表（页面状态行给出 `CHAIN: …` 预览）。 */
        printf("TAP %ld,%ld page=%u -> SONG card=%c select\n", x, y, page,
               (unsigned)r.b < 4u ? (char)('A' + r.b) : '?');
        break;
    case SLOOP_TAP_SONG_ENTRY: {
        /* 歌曲条目选中：count 内的槽回显其 scene/bars（与 STORE SONG 同源的真值）；
         * count 之外的槽只回 entry 号（屏幕上是 `NN --`）。 */
        sloop_song_snapshot_t s;
        sloop_seq_song_read(&s);
        if (r.b < s.config.count) {
            printf("TAP %ld,%ld page=%u -> SONG entry=%u select scene=%u bars=%u\n", x, y, page,
                   (unsigned)r.b, (unsigned)s.config.entry[r.b].scene,
                   (unsigned)s.config.entry[r.b].bars);
        } else {
            printf("TAP %ld,%ld page=%u -> SONG entry=%u select\n", x, y, page, (unsigned)r.b);
        }
        break;
    }
    case SLOOP_TAP_SONG_ACTION: {
        /* SONG 页动作 chip：动作名 + 落点 section + 写后回读值 + 状态行文本（与屏幕
         * 同源 `sloop_ui_song_status_text`）。失败时另给 ERR 令牌（app_seq_status_t，
         * 与 STEP 鼓格共用词表），脚本按文本断言空 scene 的可见拒绝。 */
        static const char *const names[SLOOP_SONG_ACT_COUNT] = {
            "STORE", "LOAD", "ERASE", "JUMP", "SONG", "CHAIN", "CANCEL", "REC",
            "SCENE", "BARS-", "BARS+", "COUNT-", "COUNT+", "LOOP",
        };
        const char *name = r.b < SLOOP_SONG_ACT_COUNT ? names[r.b] : "?";
        const char *text = sloop_ui_song_status_text();
        char where[16] = "";
        if (r.b <= SLOOP_SONG_JUMP) {
            snprintf(where, sizeof(where), " section=%c",
                     r.d >= 0 && r.d < 4 ? (char)('A' + r.d) : '?');
        }
        if (r.err != 0u) {
            printf("TAP %ld,%ld page=%u -> SONG %s%s ERR %s value=%d status=\"%s\"\n", x, y,
                   page, name, where, seq_status_token(r.err), (int)r.v,
                   text != NULL ? text : "");
        } else {
            printf("TAP %ld,%ld page=%u -> SONG %s%s value=%d status=\"%s\"\n", x, y, page, name,
                   where, (int)r.v, text != NULL ? text : "");
        }
        break;
    }
    case SLOOP_TAP_SONG_EDIT: {
        static const char *const names[] = {"SELECT", "LEFT", "RIGHT", "DELETE", "SECTION",
                                            "BARS-", "BARS+", "TIMES-", "TIMES+",
                                            "LOOP", "ADD", "READ", "SEND"};
        const char *name = r.a < sizeof(names) / sizeof(names[0]) ? names[r.a] : "?";
        const char *text = sloop_ui_song_status_text();
        printf("TAP %ld,%ld page=%u -> SONG %s", x, y, page, name);
        if (r.b != 0xFFu) printf(" entry=%u", (unsigned)r.b + 1u);
        printf(" value=%d", (int)r.v);
        if (r.err != 0u) printf(" ERR %s", seq_status_token(r.err));
        printf(" status=\"%s\"\n", text != NULL ? text : "");
        break;
    }
    case SLOOP_TAP_TOOLS: {
        /* TOOLS 页三张 chip（P4-F Task 6）：v=1 = 本次点按只进入/保持**预备态**（未执行，
         * 1.5s 内再点同一 chip 才执行）；v=0 = 已执行（一条 CMD_TOOLS）。status 与屏幕状态行
         * 同源（ui_tools_status_text）：`AGAIN TO CONFIRM` / `PATTERN CLEARED` /
         * `SOUND INIT` / `NEW LOOP, A-D KEPT` / `STOP THE SONG FIRST` /
         * `DRUM TRACK: NO SOUND` / `FROZEN`。
         * 5D-2 Task 5：a=3..5 = REC 配置行（3 QNT / 4 MODE / 5 START；原 TRANSPORT 页，该页 5D-2 Task 6 退役）——
         * v = **写后回读**的原始值（quant_off / tempo_mode / count_mode），err 非 0 = 未成（执行端拒绝
         * 或 app_seq_status_t；COMPANION 无 REC_CONFIG 映射 ⇒ ERR rejected）。 */
        static const char *const acts[] = {"CLRSEQ", "INITSOUND", "NEWPRJ"};
        static const char *const rec[] = {"quant", "mode", "start"};
        const char *text = sloop_ui_tools_status_text();
        if (r.a >= 3u && r.a < 6u) {
            printf("TAP %ld,%ld page=%u -> TOOLS REC %s value=%u", x, y, page, rec[r.a - 3u], (unsigned)r.v);
            /* err 1 = 页面结果码（执行端拒绝），不是 app_seq_status_t 的 OK */
            if (r.err != 0u) printf(" ERR %s", r.err == 1u ? "rejected" : seq_status_token(r.err));
            printf("\n");
            break;
        }
        const char *name = r.a < 3u ? acts[r.a] : "?";
        if (r.v != 0u) {
            printf("TAP %ld,%ld page=%u -> TOOLS %s armed status=\"%s\"\n", x, y, page, name,
                   text != NULL ? text : "?");
        } else {
            printf("TAP %ld,%ld page=%u -> TOOLS %s value=%u status=\"%s\"\n", x, y, page, name,
                   (unsigned)r.a, text != NULL ? text : "?");
        }
        break;
    }
    case SLOOP_TAP_SYSTEM: {
        static const char *const rows[] = {
            "COLOR", "ZOOM", "BRIGHT", "LIGHTS", "VOLUME", "OUTPUT", "LOWCUT", "RESO",
            "SELFTEST",
        };
        const char *row = r.a < sizeof(rows) / sizeof(rows[0]) ? rows[r.a] : "?";
        const char *text = sloop_ui_system_status_text();
        if (r.a == 8u) {
            printf("TAP %ld,%ld page=%u -> SYS SELFTEST status=\"%s\"\n", x, y, page,
                   text != NULL ? text : "");
        } else if (r.a == 1u || r.a == 6u) {
            printf("TAP %ld,%ld page=%u -> SYS %s value=%s status=\"%s\"\n", x, y, page, row,
                   r.v ? "ON" : "OFF", text != NULL ? text : "");
        } else if (r.a == 0u) {
            static const char *const palettes[] = {"GREEN", "AMBER", "CYAN", "RED", "MONO"};
            app_state_t st;
            state_get_copy(&st);
            const char *value = r.v == 5 ? st.settings.theme_name
                                         : (r.v >= 0 && r.v < 5 ? palettes[r.v] : "?");
            printf("TAP %ld,%ld page=%u -> SYS COLOR value=%s status=\"%s\"\n", x, y, page, value,
                   text != NULL ? text : "");
        } else {
            printf("TAP %ld,%ld page=%u -> SYS %s value=%d status=\"%s\"\n", x, y, page, row,
                   (int)r.v, text != NULL ? text : "");
        }
        break;
    }
    case SLOOP_TAP_SOUND_FOCUS: {
        /* 命中的是**存在**的槽（不存在的槽 miss）：只设焦点、不发命令。命令名/锁定态取槽
         * 当前的作用域与鼓轨逐槽规则（与屏幕同源），表示这个槽拖动时会走哪条状态层命令 */
        uint8_t scope = 0;
        bool locked = false;
        (void)sloop_ui_sound_slot_info((uint16_t)r.v, NULL, NULL, &scope, NULL, NULL, &locked, NULL);
        printf("TAP %ld,%ld page=%u -> SOUND focus card=%u slot=%u flat=%d CMD_%s%s\n", x, y, page,
               (unsigned)r.a, (unsigned)r.b, (int)r.v,
               scope == SLOOP_DESC_GLOBAL ? "SET_GLOBAL" : "SET_PARAM", locked ? " locked=1" : "");
        break;
    }
    case SLOOP_TAP_SOUND_CARD:
        printf("TAP %ld,%ld page=%u -> SOUND card=%u collapsed=%u\n", x, y, page, (unsigned)r.a,
               (unsigned)r.v);
        break;
    case SLOOP_TAP_SOUND_PICK_OPEN:
        /* SOUND 页眉行的名字区（5B-1 Task 6）：a = 行（0 = ENGINE / 鼓轨 KIT，1 = PRESET） */
        printf("TAP %ld,%ld page=%u -> SOUND pick open row=%u\n", x, y, page, (unsigned)r.a);
        break;
    case SLOOP_TAP_SOUND_PICK: {
        /* SOUND 选择器（5B-1 Task 6）：a = 0 引擎（d=1 ⇒ 鼓 kit）/ 1 预置，b = 下标。下发时带命令名
         * （一条 CMD_SET_ENGINE / CMD_SET_PARAM 写鼓轨 P_E0 / CMD_SET_PRESET）；没下发的情形由 err
         * 分开：只移动 chip 高亮 / 预览别的引擎时点预置行 / 确认的就是当前项 / 上下文已变 / 冻结·越界。 */
        const char *what = r.d != 0 ? "kit" : r.a == 0u ? "engine" : "preset";
        const char *cmd = r.d != 0 ? "CMD_SET_PARAM" : r.a == 0u ? "CMD_SET_ENGINE" : "CMD_SET_PRESET";
        const char *note = NULL;
        if (r.err == SLOOP_PICK_ERR_PREVIEW) {
            /* R16：chip 高亮 ≠ 当前引擎时列表只读——回显高亮的引擎，不带命令 */
            uint8_t hl = 0;
            (void)sloop_ui_sound_pick_status(NULL, NULL, &hl, NULL);
            printf("TAP %ld,%ld page=%u -> SOUND pick preview engine=%u\n", x, y, page, (unsigned)hl);
            break;
        }
        switch (r.err) {
        case SLOOP_PICK_ERR_HIGHLIGHT: note = "highlight"; break;
        case SLOOP_PICK_ERR_CURRENT: note = "unchanged"; break;
        case SLOOP_PICK_ERR_CONTEXT: note = "ignored (context)"; break;
        default: break;
        }
        if (r.err == SLOOP_PICK_ERR_FROZEN || r.err == SLOOP_PICK_ERR_INVALID) {
            printf("TAP %ld,%ld page=%u -> SOUND pick %s=%u ERR %s\n", x, y, page, what, (unsigned)r.b,
                   r.err == SLOOP_PICK_ERR_FROZEN ? "frozen" : "invalid");
        } else {
            printf("TAP %ld,%ld page=%u -> SOUND pick %s=%u %s\n", x, y, page, what, (unsigned)r.b,
                   note != NULL ? note : cmd);
        }
        break;
    }
    case SLOOP_TAP_MIXER_LEVEL:
        /* MIXER 推子（5B-2）：value = 写后回读的电平（命中同时已选中该轨） */
        printf("TAP %ld,%ld page=%u -> MIXER level track=%u value=%d\n", x, y, page,
               (unsigned)r.a, (int)r.v);
        break;
    case SLOOP_TAP_MIXER_MUTE:
        printf("TAP %ld,%ld page=%u -> MIXER mute track=%u value=%d\n", x, y, page,
               (unsigned)r.a, (int)r.v);
        break;
    case SLOOP_TAP_MIXER_SOLO:
        printf("TAP %ld,%ld page=%u -> MIXER solo track=%u value=%d\n", x, y, page,
               (unsigned)r.a, (int)r.v);
        break;
    case SLOOP_TAP_MIXER_EDIT:
        /* 已选中该轨并发起切页（异步：紧随的 `UI` 读到 page=sound (6)） */
        printf("TAP %ld,%ld page=%u -> MIXER edit track=%u\n", x, y, page, (unsigned)r.a);
        break;
    case SLOOP_TAP_MODE:
        /* DEVICE 页模式按钮（5C-3）：a = 切换后的模式 */
        printf("TAP %ld,%ld page=%u -> MODE %s\n", x, y, page, r.a ? "companion" : "local");
        break;
    case SLOOP_TAP_SEQ_HEADER:
        /* SEQUENCER 页步号表头（5D-1a Task 3）：页内选中步，不写引擎 */
        printf("TAP %ld,%ld page=%u -> SEQ header step=%u\n", x, y, page, (unsigned)r.b + 1u);
        break;
    case SLOOP_TAP_SEQ_LANE:
        printf("TAP %ld,%ld page=%u -> SEQ lane=%u\n", x, y, page, (unsigned)r.a + 1u);
        break;
    case SLOOP_TAP_SEQ_BAR: {
        /* SEQUENCER 页控制条 / 对话框（5D-1a Task 4）：a=按钮 SLOOP_SEQ_BTN_*（或 SLOOP_SEQ_BAR_DIALOG），err=0 成功 /
         * 1 拒绝 / 2 没有草稿 / 3 禁用态 / 4 LOCAL 下不可用；b：芯片 0 live / 1 store / 2 弹对话框，SEND / CLEAR
         * = 轨号（CLEAR 已清时 d=1）；提示与屏幕同源。 */
        static const char *const k_dlg[4] = {"", "send_all", "discard", "cancel"};
        const char *hint = sloop_ui_seq_hint_text(NULL);
        const bool err = r.err != 0u;
        char what[48];
        if (r.a == SLOOP_SEQ_BAR_DIALOG) {
            snprintf(what, sizeof(what), "SEQ dialog %s", r.d == SLOOP_SEQ_BAR_DLG_RELOAD_TRACK && r.b == 1u ? "send"
                                                                                                        : k_dlg[r.b & 3u]);
        } else {
            switch (r.a) {
            case SLOOP_SEQ_BTN_LIVE:
                /* b：0 live / 1 store / 2 弹对话框 */
                snprintf(what, sizeof(what), "SEQ mode %s%s", r.b == 1u ? "store" : r.b == 2u ? "dialog" : "live",
                         r.b == 2u && r.d == SLOOP_SEQ_BAR_DLG_RELOAD_ALL ? " reload" : "");
                break;
            /* d = 1：这一轨的草稿基底已变，弹的是重载确认（SEND / DISCARD / CANCEL）*/
            case SLOOP_SEQ_BTN_SEND:
                snprintf(what, sizeof(what), "SEQ send track=%u%s", (unsigned)r.b,
                         r.d == SLOOP_SEQ_BAR_DLG_RELOAD_TRACK ? " confirm" : "");
                break;
            case SLOOP_SEQ_BTN_CLEAR: /* b=轨；d=1 已清（0 = 第一次点：武装，等再点一次）*/
                snprintf(what, sizeof(what), "SEQ clear track=%u%s", (unsigned)r.b, r.d == 1 ? " cleared" : "");
                break;
            case SLOOP_SEQ_BTN_FIT: snprintf(what, sizeof(what), "SEQ fit"); break;
            /* 第二行工具条（5D-1b Task 6a）：b = 新状态 / 新档 / 删掉的音数 */
            case SLOOP_SEQ_BTN_SEL: snprintf(what, sizeof(what), "SEQ tool sel %s", r.b ? "on" : "off"); break;
            case SLOOP_SEQ_BTN_DEL: snprintf(what, sizeof(what), "SEQ tool del n=%u", (unsigned)r.b); break;
            case SLOOP_SEQ_BTN_LEN: snprintf(what, sizeof(what), "SEQ tool len %u", (unsigned)r.b); break;
            case SLOOP_SEQ_BTN_QUANT: snprintf(what, sizeof(what), "SEQ tool quant %u", (unsigned)r.b); break;
            case SLOOP_SEQ_BTN_TIE: snprintf(what, sizeof(what), "SEQ tool tie %s", r.b ? "on" : "off"); break;
            case SLOOP_SEQ_BTN_RH_DOWN:
            case SLOOP_SEQ_BTN_RH_UP: snprintf(what, sizeof(what), "SEQ tool rh %u", (unsigned)r.b); break;
            /* 第二行 `STEP n`（5D-1b Task 8）：b = 打开的步对话框步（1 起）；没开成 = ERR disabled（步数据不可读）*/
            case SLOOP_SEQ_BTN_STEP: snprintf(what, sizeof(what), "SEQ step button step=%u", (unsigned)r.b + 1u); break;
            /* pattern 工具（5D-2 Task 5，两种轨型）：ROT = 轮转一步；×2/÷2 的 b = 写后回读轨 LEN；UNDO/REDO 各一步 */
            case SLOOP_SEQ_BTN_ROT: snprintf(what, sizeof(what), "SEQ tool rot"); break;
            case SLOOP_SEQ_BTN_LEN_X2: snprintf(what, sizeof(what), "SEQ tool lenx2 len=%u", (unsigned)r.b); break;
            case SLOOP_SEQ_BTN_LEN_D2: snprintf(what, sizeof(what), "SEQ tool lend2 len=%u", (unsigned)r.b); break;
            case SLOOP_SEQ_BTN_UNDO: snprintf(what, sizeof(what), "SEQ tool undo"); break;
            case SLOOP_SEQ_BTN_REDO: snprintf(what, sizeof(what), "SEQ tool redo"); break;
            case SLOOP_SEQ_BTN_SAVE: snprintf(what, sizeof(what), "SEQ tool save"); break;
            default: snprintf(what, sizeof(what), "SEQ %s", r.a == SLOOP_SEQ_BTN_TR_DOWN ? "-12" : "+12"); break;
            }
        }
        printf("TAP %ld,%ld page=%u -> %s", x, y, page, what);
        if (err) {
            /* 2 = SEND 没有草稿；pattern 工具的 2 是 app_seq_status_t 的 NOT_FOUND（无 undo / 无 redo） */
            const bool pattern = r.a >= SLOOP_SEQ_BTN_ROT && r.a < SLOOP_SEQ_BTN_MAX;
            printf(" ERR %s", r.err == 1u ? "rejected" : r.err == 2u && !pattern ? "no_draft" : r.err == 3u ? "disabled"
                                                   : r.err == 4u ? "local_only" : seq_status_token(r.err));
        }
        if (hint != NULL) printf(" hint=\"%s\"", hint);
        printf("\n");
        break;
    }
    case SLOOP_TAP_SEQ_CELL: {
        /* SEQUENCER 页鼓格（5D-1a Task 3）：a=lane b=步号（回显 1 起）d=写后回读 bit v=写后回读位图
         * err=0 成功 / 9 联动拒绝（未下发）/ 10 步不可读 / 1..7 app_seq_status_t；提示与屏幕同源。 */
        const char *hint = sloop_ui_seq_hint_text(NULL);
        const char *what = r.err == SLOOP_SEQ_ERR_REJECTED ? "rejected"
                           : r.err == SLOOP_SEQ_ERR_UNAVAILABLE ? "unavailable"
                           : r.err != 0u ? seq_status_token(r.err) : NULL;
        printf("TAP %ld,%ld page=%u -> SEQ drum step=%u lane=%u bit=%u %s mask=0x%04X", x, y, page,
               (unsigned)r.b + 1u, (unsigned)r.a + 1u, (unsigned)(r.d & 1),
               what != NULL ? "" : "CMD_DRUM_STEP_WRITE", (unsigned)(uint16_t)r.v);
        if (what != NULL) printf(" ERR %s", what);
        if (hint != NULL) printf(" hint=\"%s\"", hint);
        printf("\n");
        break;
    }
    case SLOOP_TAP_SEQ_ROLL: {
        /* SEQUENCER 页合成轨卷帘的点按（5D-1b Task 4 / 6a）：step 回显 1 起（音符 = 起点步）、note = MIDI 音高、
         * op = add|remove（非选择态：一条 CMD_STEP_WRITE 写成的结果）| select|deselect|clear（选择态，不写步）|
         * none（没写成：拒绝 / 不可读 / MAX 4 / 冻结…）、sel = 写后的选择音数、edge = 命中的把手区；
         * err ≠ 0 时追加 ERR 令牌；提示与屏幕同源。 */
        static const char *const k_op[6] = {"none", "add", "remove", "select", "deselect", "clear"};
        const char *hint = sloop_ui_seq_hint_text(NULL);
        const char *what = r.err == SLOOP_SEQ_ERR_REJECTED ? "rejected"
                           : r.err == SLOOP_SEQ_ERR_UNAVAILABLE ? "unavailable"
                           : r.err == SLOOP_SEQ_ERR_MAX4 ? "max4"
                           : r.err != 0u ? seq_status_token(r.err) : NULL;
        printf("TAP %ld,%ld page=%u -> SEQ roll step=%u note=%u op=%s sel=%u edge=%d", x, y, page,
               (unsigned)r.b + 1u, (unsigned)r.a, k_op[r.v < 0 || r.v > 5 ? 0 : r.v], (unsigned)r.sel, (int)r.d);
        if (what != NULL) printf(" ERR %s", what);
        if (hint != NULL) printf(" hint=\"%s\"", hint);
        printf("\n");
        break;
    }
    case SLOOP_TAP_LIVE: {
        /* LIVE 页（5D-2 Task 4）：a = 控件（sloop_live_ctl_t）、b = 轨 / punch 效果、v = 主值、d = 相位
         * （0 点按 / 3 脉冲 = console TAP 的按下+松开）。瞬时控件（垫 / THROW / FILL / STU / 发送）的 TAP 会
         * 发一对 down+up，回显 pulse；err=1 = 命令被执行端拒绝（快照不可用 / 诊断冻结）。 */
        static const char *const k_phase[] = {"tap", "down", "up", "pulse"};
        const char *phase = r.d < 4 ? k_phase[r.d] : "?";
        const char *tail = r.err != 0u ? " ERR rejected" : "";
        switch (r.a) {
        case SLOOP_LIVE_CTL_PLAY:
            printf("TAP %ld,%ld page=%u -> LIVE play value=%d%s\n", x, y, page, (int)r.v, tail);
            break;
        case SLOOP_LIVE_CTL_STOP: printf("TAP %ld,%ld page=%u -> LIVE stop%s\n", x, y, page, tail); break;
        case SLOOP_LIVE_CTL_BPM:
            printf("TAP %ld,%ld page=%u -> LIVE bpm value=%d%s\n", x, y, page, (int)r.v, tail);
            break;
        case SLOOP_LIVE_CTL_MST:
            if (r.v == 0) {
                printf("TAP %ld,%ld page=%u -> LIVE mst knob%s\n", x, y, page, tail);
            } else {
                printf("TAP %ld,%ld page=%u -> LIVE mst value=%d%s\n", x, y, page, (int)r.v - 1, tail);
            }
            break;
        case SLOOP_LIVE_CTL_MASTER:
            printf("TAP %ld,%ld page=%u -> LIVE master value=%d%s\n", x, y, page, (int)r.v, tail);
            break;
        case SLOOP_LIVE_CTL_STU:
            printf("TAP %ld,%ld page=%u -> LIVE stu track=%u %s%s\n", x, y, page, (unsigned)r.b + 1u, phase, tail);
            break;
        case SLOOP_LIVE_CTL_SEND:
            printf("TAP %ld,%ld page=%u -> LIVE send track=%u id=%u %s%s\n", x, y, page, (unsigned)r.b + 1u,
                   (unsigned)r.v, phase, tail);
            break;
        case SLOOP_LIVE_CTL_MUTE:
            printf("TAP %ld,%ld page=%u -> LIVE mute track=%u value=%d%s\n", x, y, page, (unsigned)r.b + 1u,
                   (int)r.v, tail);
            break;
        case SLOOP_LIVE_CTL_SOLO:
            printf("TAP %ld,%ld page=%u -> LIVE solo track=%u value=%d%s\n", x, y, page, (unsigned)r.b + 1u,
                   (int)r.v, tail);
            break;
        case SLOOP_LIVE_CTL_FILL:
            printf("TAP %ld,%ld page=%u -> LIVE fill %s%s\n", x, y, page, phase, tail);
            break;
        case SLOOP_LIVE_CTL_FILL_NEXT:
            printf("TAP %ld,%ld page=%u -> LIVE fill_next pulse%s\n", x, y, page, tail);
            break;
        case SLOOP_LIVE_CTL_THROW_REV:
            printf("TAP %ld,%ld page=%u -> LIVE throw_rev %s%s\n", x, y, page, phase, tail);
            break;
        case SLOOP_LIVE_CTL_THROW_ECHO:
            printf("TAP %ld,%ld page=%u -> LIVE throw_echo %s%s\n", x, y, page, phase, tail);
            break;
        case SLOOP_LIVE_CTL_PAD:
            printf("TAP %ld,%ld page=%u -> LIVE pad fx=%u label=\"%s\" %s%s\n", x, y, page, (unsigned)r.b,
                   sloop_ui_live_fx_label((uint8_t)r.b), phase, tail);
            break;
        default: printf("TAP %ld,%ld page=%u -> LIVE ?%s\n", x, y, page, tail); break;
        }
        break;
    }
    case SLOOP_TAP_SEQ_KEYS:
        /* SEQUENCER 页卷帘的粘性键列：note = 该行音高（落页内音高光标，不写步） */
        printf("TAP %ld,%ld page=%u -> SEQ keys note=%u\n", x, y, page, (unsigned)r.a);
        break;
    case SLOOP_TAP_SEQ_STEPDLG: {
        /* Sequencer 页的步编辑对话框（5D-1b Task 8）：控件 / 步（1 起）/ 按控件的值由 sloop_ui_seq_stepdlg_desc
         * 给出（与动作同一处）；err ≠ 0 追加 ERR 令牌；禁用态控件 = `ignored (disabled)`（没发命令）；
         * 提示与屏幕同源。 */
        char what[96];
        const char *hint = sloop_ui_seq_hint_text(NULL);
        const char *tok = r.err == SLOOP_SEQ_ERR_REJECTED ? "rejected"
                          : r.err == SLOOP_SEQ_ERR_UNAVAILABLE ? "unavailable"
                          : r.err == SLOOP_SEQ_ERR_MAX4 ? "max4" : r.err != 0u ? seq_status_token(r.err) : NULL;
        printf("TAP %ld,%ld page=%u -> %s", x, y, page, sloop_ui_seq_stepdlg_desc(&r, what, sizeof what));
        if (tok != NULL) printf(" ERR %s", tok);
        if (hint != NULL) printf(" hint=\"%s\"", hint);
        printf("\n");
        break;
    }
    case SLOOP_TAP_PATTERNS: {
        /* PATTERNS 页（5E-5 Task 24）：a=kind，b=列表下标（chip = 0xFF），d=动作
         * （0 select / 1 load / 2 rename / 3 delete / 4 kind）。status 与屏幕同源。 */
        const char *kind = r.a == 1u ? "drum" : "piano";
        const char *status = sloop_ui_patterns_status_text();
        if (r.d == 4) {
            printf("TAP %ld,%ld page=%u -> PATTERNS kind=%s row=- select status=\"%s\"\n", x, y, page,
                   kind, status != NULL ? status : "");
            break;
        }
        const char *act = r.d == 1 ? "load" : r.d == 2 ? "rename" : r.d == 3 ? "delete" : "select";
        printf("TAP %ld,%ld page=%u -> PATTERNS kind=%s row=%u action=%s status=\"%s\"", x, y, page,
               kind, (unsigned)r.b, act, status != NULL ? status : "");
        if (r.err != 0u) printf(" ERR %u", (unsigned)r.err);
        printf("\n");
        break;
    }
    case SLOOP_TAP_RECORDER: {
        /* RECORDER 页（5E-6 Task 31）：a = SLOOP_REC_CTL_*；status 与屏幕同源
         * （sloop_ui_recorder_status_text）。file/name 是服务侧写后值（sloop_rec_state）。 */
        const char *status = sloop_ui_recorder_status_text();
        sloop_rec_state_t rs;
        sloop_rec_state(&rs);
        switch (r.a) {
        case SLOOP_REC_CTL_REC:
            printf("TAP %ld,%ld page=%u -> REC action=rec status=\"%s\"\n", x, y, page,
                   status != NULL ? status : "");
            break;
        case SLOOP_REC_CTL_STOP:
            printf("TAP %ld,%ld page=%u -> REC action=stop file=\"%s\" status=\"%s\"\n", x, y, page,
                   (rs.file != NULL && rs.file[0] != '\0') ? rs.file : "-",
                   status != NULL ? status : "");
            break;
        case SLOOP_REC_CTL_TEST:
            printf("TAP %ld,%ld page=%u -> REC action=test on=%u\n", x, y, page, (unsigned)r.v);
            break;
        case SLOOP_REC_CTL_DATE:
            printf("TAP %ld,%ld page=%u -> REC action=date on=%u\n", x, y, page, (unsigned)r.v);
            break;
        case SLOOP_REC_CTL_NAME:
            printf("TAP %ld,%ld page=%u -> REC action=name value=\"%s\"\n", x, y, page,
                   rs.name != NULL ? rs.name : "");
            break;
        case SLOOP_REC_CTL_COMP:
            printf("TAP %ld,%ld page=%u -> REC action=comp on=%u\n", x, y, page, (unsigned)r.v);
            break;
        case SLOOP_REC_CTL_LIM:
            printf("TAP %ld,%ld page=%u -> REC action=lim on=%u\n", x, y, page, (unsigned)r.v);
            break;
        case SLOOP_REC_CTL_KNOB:
            printf("TAP %ld,%ld page=%u -> REC action=knob name=%s value=%d\n", x, y, page,
                   sloop_ui_recorder_knob_name(r.b), (int)r.v);
            break;
        case SLOOP_REC_CTL_ANA:
            printf("TAP %ld,%ld page=%u -> REC action=ana id=%s on=%u\n", x, y, page,
                   sloop_ui_recorder_ana_name(r.b), (unsigned)r.v);
            break;
        default: printf("TAP %ld,%ld page=%u -> REC ?\n", x, y, page); break;
        }
        break;
    }
    default:
        printf("TAP %ld,%ld page=%u -> (unknown)\n", x, y, page);
        break;
    }
    return 0;
}

/* STORE：存储与工程诊断（P4-B）：后端状态 + 空闲扇区擦写自检 + 故障注入 +
 * 工程 A–D 的存/读/擦/hash（后续任务在同一 handler 里扩展 PRESET/BANK/TEST）。 */
#define STORE_RAWTEST_OFF 0xFB000u /* 逻辑 flash-map 偏移：空闲扇区，sloopstore 内 0x64000 */
#define STORE_RAWTEST_SECTOR 0x1000u
#define STORE_RAWTEST_PATTERN 0x5Au
#define STORE_RAWTEST_CHUNK 256u

static int store_stats(void)
{
    sloop_store_stats_t st;
    sloop_store_stats(&st);
    printf("STORE STATS ready=%u base=0x%X span=0x%X map=0x%lX objects=%u faults=%u armed=%u "
           "autosave=%u autosave_hash=%08lX autosave_writes=%u last_xrun=%d last_save_ms=%u "
           "fs=0x%X\n",
           st.ready ? 1u : 0u, (unsigned)sloop_hal_storage_base(),
           (unsigned)sloop_hal_storage_span(), (unsigned long)(uintptr_t)sloop_hal_storage_map(),
           (unsigned)st.objects_ok, (unsigned)st.faults_taken, (unsigned)st.faults_armed,
           st.autosave_on ? 1u : 0u, (unsigned long)st.autosave_hash,
           (unsigned)st.autosave_writes, (int)st.last_save_xrun, (unsigned)st.last_save_ms,
           (unsigned)((sloop_fs_ready(FS_STORAGE) ? 1u : 0u) | (sloop_fs_ready(FS_SD) ? 2u : 0u)));
    return 0;
}

/* 走 mmap 读回（与 Task 3 的 ST_XIP_PTR 同源）：顺带验证擦写后 cache 已失效 */
static bool store_rawtest_verify(void)
{
    uint8_t buf[STORE_RAWTEST_CHUNK];
    for (uint32_t off = 0; off < STORE_RAWTEST_SECTOR; off += sizeof buf) {
        if (sloop_hal_storage_read(STORE_RAWTEST_OFF + off, buf, sizeof buf) != 0) return false;
        for (uint32_t i = 0; i < sizeof buf; i++) {
            if (buf[i] != STORE_RAWTEST_PATTERN) return false;
        }
    }
    return true;
}

static int store_rawtest(void)
{
    if (!sloop_hal_storage_ready()) {
        printf("STORE ERR no_storage\n");
        return 1;
    }

    uint8_t pattern[STORE_RAWTEST_CHUNK];
    memset(pattern, STORE_RAWTEST_PATTERN, sizeof pattern);

    const char *step = NULL;
    if (sloop_hal_storage_erase(STORE_RAWTEST_OFF) != 0) {
        step = "erase";
    }
    for (uint32_t off = 0; step == NULL && off < STORE_RAWTEST_SECTOR; off += sizeof pattern) {
        if (sloop_hal_storage_prog(STORE_RAWTEST_OFF + off, pattern, sizeof pattern) != 0) {
            step = "prog";
        }
    }
    if (step == NULL && !store_rawtest_verify()) step = "verify";
    /* 无论成败都恢复空闲扇区（0xFF） */
    if (sloop_hal_storage_erase(STORE_RAWTEST_OFF) != 0 && step == NULL) step = "cleanup";
    if (step != NULL) {
        printf("STORE RAWTEST FAIL off=0x%X step=%s\n", (unsigned)STORE_RAWTEST_OFF, step);
        return 1;
    }
    printf("STORE RAWTEST PASS off=0x%X part_off=0x%X\n", (unsigned)STORE_RAWTEST_OFF,
           (unsigned)(STORE_RAWTEST_OFF - sloop_hal_storage_base()));
    return 0;
}

/* 故障注入（torn-write 套件入口，Task 8 消费）：计数只由 erase/prog 递增；
 * arm 期间 read 返回 -1 但不消耗序号（spec §4.1「第 n 次写操作」）。 */
static int store_fault(int argc, char **argv)
{
    if (argc == 3 && strcasecmp(argv[2], "clear") == 0) {
        uint32_t taken = sloop_hal_storage_fault_taken();
        sloop_hal_storage_fault_clear();
        printf("STORE FAULT cleared taken=%u\n", (unsigned)taken);
        return 0;
    }
    uint32_t nth = 0;
    bool half = false;
    if ((argc == 3 || argc == 4) && eng_uint(argv[2], 9999, &nth) && nth >= 1) {
        half = argc == 4 && strcasecmp(argv[3], "half") == 0;
        if (argc == 3 || half) {
            sloop_hal_storage_fault_arm(nth, half);
            printf("STORE FAULT armed nth=%u half=%u\n", (unsigned)nth, half ? 1u : 0u);
            return 0;
        }
    }
    printf("用法: STORE FAULT <nth=1..9999> [half] | STORE FAULT CLEAR\n");
    return 1;
}

/* 工程 A–D（0..3）：RAM 槽（PSRAM）+ flash 双层。console 是诊断执行器（ADR-009 §3）：
 * 与 UI 命令共用 sloop_store_* 与同一套锁，只是能把返回码变成脚本可断言的回显。
 * 错误令牌：no_storage（未就绪）/playing（走带中）/empty（空槽或空提交 len=0）/
 * invalid（槽号或对象名越界；或对象存在但 proj_import 不认识它的格式——截断/损坏，
 * 与 empty 分开）/save（flash 擦写或回读校验失败）/size（STORE RAW 的长度/块越界）。 */
static const char *store_err(esp_err_t err)
{
    if (!sloop_store_ready()) return "no_storage";
    switch (err) {
    case ESP_ERR_INVALID_STATE: return "playing";
    case ESP_ERR_NOT_FOUND: return "empty";
    case ESP_ERR_NOT_FINISHED: return "save";
    case ESP_ERR_INVALID_SIZE: return "size"; /* STORE RAW 的长度/块越界 */
    default: return "invalid";
    }
}

static int store_err_print(esp_err_t err)
{
    printf("STORE ERR %s\n", store_err(err));
    return 1;
}

/* `STORE PROJ FIELDS n`（spec §6.3）：stored 对象 → FUN6 视图的固定顺序 key=value 一行。
 * 只读 flash（st_load + proj_import），**不动引擎/RAM 槽**；脚本按
 * gen_project_fixtures.py 的 field_keys() 顺序逐项比对（顺序错也算失败）。 */
static int store_fields(uint32_t slot)
{
    sloop_store_fields_t f;
    esp_err_t err = sloop_store_project_fields(slot, &f);
    if (err != ESP_OK) return store_err_print(err);
    printf("PROJ %u FIELDS fmt=%u sel=%u bpm=%d swing=%d dust=%d drdly=%u", (unsigned)slot,
           (unsigned)f.fmt, (unsigned)f.sel, (int)f.bpm, (int)f.swing, (int)f.dust,
           (unsigned)f.drdly);
    for (uint32_t k = 0; k < 4u; k++) {
        printf(" t%u.eng=%u t%u.pre=%u t%u.lvl=%d t%u.atk=%d t%u.e0=%d t%u.e1=%d", (unsigned)k,
               (unsigned)f.trk[k].engine, (unsigned)k, (unsigned)f.trk[k].preset, (unsigned)k,
               (int)f.trk[k].level, (unsigned)k, (int)f.trk[k].atk, (unsigned)k,
               (int)f.trk[k].e0, (unsigned)k, (int)f.trk[k].e1);
        for (uint32_t i = 0; i < 8u; i++)
            printf(" t%u.s%u=%u:%u", (unsigned)k, (unsigned)i, (unsigned)f.trk[k].n[i],
                   (unsigned)f.trk[k].v[i]);
    }
    printf("\n");
    return 0;
}

static int store_proj(int argc, char **argv)
{
    if (argc == 3 && strcasecmp(argv[2], "list") == 0) {
        if (!sloop_store_ready()) return store_err_print(ESP_ERR_INVALID_STATE);
        for (uint32_t i = 0; i < SLOOP_STORE_PROJECTS; i++) {
            if (sloop_store_project_used(i))
                printf("PROJ %u USED hash=%08X\n", (unsigned)i, (unsigned)sloop_store_project_hash(i));
            else
                printf("PROJ %u EMPTY\n", (unsigned)i);
        }
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[2], "synth") == 0) {
        /* 诊断（P4-B Task 5 评审 R18，测试专用；**破坏性：覆盖诊断槽 3**，槽 0–2 不碰）：
         * 构造内存工程并触发 project_load 的两条 fallback（fmt1 / foreign），回读各轨
         * engine/preset/steps/atk/e0 供注入断言。实现在 store_tab5.c（需要 project_t）。 */
        sloop_store_synth_t r;
        esp_err_t err = sloop_store_project_synth(argv[3], &r);
        if (err != ESP_OK) return store_err_print(err);
        printf("PROJ 3 SYNTH case=%s OK\n", argv[3]);
        for (uint32_t k = 0; k < 4; k++)
            printf("PROJ 3 SYNTH case=%s trk k=%u engine=%u preset=%u steps=%u atk=%d e0=%d\n",
                   argv[3], (unsigned)k, (unsigned)r.trk[k].engine, (unsigned)r.trk[k].preset,
                   (unsigned)r.trk[k].steps, (int)r.trk[k].atk, (int)r.trk[k].e0);
        return 0;
    }
    if (argc == 4 && strcasecmp(argv[2], "fields") == 0) {
        /* 旧格式/工程字段（spec §6.3）：只读 flash 对象（st_load + proj_import），
         * 不动引擎与 RAM 槽；固定顺序的 key=value 一行（gen_project_fixtures.py 的
         * expected.json 按同一顺序逐项比对）。 */
        uint32_t slot;
        if (!eng_uint(argv[3], SLOOP_STORE_PROJECTS - 1u, &slot))
            return store_err_print(ESP_ERR_INVALID_ARG);
        return store_fields(slot);
    }
    if (argc != 4) {
        printf("用法: STORE PROJ LIST | SAVE n | LOAD n | ERASE n | HASH n（n = 0..3）| "
               "FIELDS n | SYNTH <fmt1|foreign>（诊断：覆盖诊断槽 3）\n");
        return 1;
    }
    uint32_t slot;
    if (!eng_uint(argv[3], SLOOP_STORE_PROJECTS - 1u, &slot)) return store_err_print(ESP_ERR_INVALID_ARG);
    esp_err_t err;
    if (strcasecmp(argv[2], "save") == 0) {
        if ((err = sloop_store_project_save(slot)) != ESP_OK) return store_err_print(err);
        printf("PROJ %u SAVED hash=%08X\n", (unsigned)slot, (unsigned)sloop_store_project_hash(slot));
        return 0;
    }
    if (strcasecmp(argv[2], "load") == 0) {
        if ((err = sloop_store_project_load(slot)) != ESP_OK) return store_err_print(err);
        printf("PROJ %u LOADED hash=%08X\n", (unsigned)slot, (unsigned)sloop_store_live_hash());
        return 0;
    }
    if (strcasecmp(argv[2], "erase") == 0) {
        if ((err = sloop_store_project_erase(slot)) != ESP_OK) return store_err_print(err);
        printf("PROJ %u ERASED\n", (unsigned)slot);
        return 0;
    }
    if (strcasecmp(argv[2], "hash") == 0) {
        if (!sloop_store_ready()) return store_err_print(ESP_ERR_INVALID_STATE);
        if (!sloop_store_project_used(slot)) return store_err_print(ESP_ERR_NOT_FOUND);
        printf("PROJ %u HASH=%08X\n", (unsigned)slot, (unsigned)sloop_store_project_hash(slot));
        return 0;
    }
    printf("用法: STORE PROJ LIST | SAVE n | LOAD n | ERASE n | HASH n（n = 0..3）| "
           "FIELDS n | SYNTH <fmt1|foreign>（诊断：覆盖诊断槽 3）\n");
    return 1;
}

/* 工程往返门禁（spec §6.3）：当前引擎状态的捕获 hash，不写 flash */
static int store_livehash(void)
{
    if (!sloop_store_ready()) return store_err_print(ESP_ERR_INVALID_STATE);
    printf("LIVEHASH %08X\n", (unsigned)sloop_store_live_hash());
    return 0;
}

/* 上游 params.c 的 N_ENGNAME（12 个引擎；FELUCCA_SLICE 关闭，故无 SLICE 项）。引擎名
 * 没有进 sloop_core 的公共 API，LIST 行需要文本故在此镜像；数量由下面的静态断言锁死
 * 与 SLOOP_CORE_NENGINES 一致，名字漂移由 ENG DESC / 参数页的既有断言暴露。 */
static const char *const STORE_ENGINE_NAMES[] = {"ANALOG", "DIGITAL", "PHASE", "LOFI", "SAMPLE", "VOICE",
                                                 "TRIO",   "WHEEL",   "GRAIN", "FM6",  "PHYS",   "NOISE"};
_Static_assert(sizeof(STORE_ENGINE_NAMES) / sizeof(STORE_ENGINE_NAMES[0]) == SLOOP_CORE_NENGINES,
               "引擎名表与 SLOOP_CORE_NENGINES 一致");

static const char *store_engine_name(uint8_t engine)
{
    return engine < SLOOP_CORE_NENGINES ? STORE_ENGINE_NAMES[engine] : "-";
}

/* 鼓轨（槽/轨号已在 console 层校验过）：存/载都没有「声音」可写可读——令牌与槽号越界
 * 的 invalid 分开，脚本据此区分拒绝原因（upstream: "DRUM TRACK: NO SOUND"）。 */
static int store_err_drum(void)
{
    printf("STORE ERR drum\n");
    return 1;
}

/* 预置/工程命令的轨号上限用 APP_STATE_TRACKS（0..3，含鼓轨）；引擎快照的 trk[] 由
 * sloop_core_read 按上游 NTRK 填满，二者必须相等——否则鼓轨（3）可能在一边合法、在另一边
 * 越界，drum 与 invalid 两个令牌就会随实现漂移。 */
_Static_assert(sizeof(((const sloop_core_snapshot_t *)0)->trk) /
                       sizeof(((const sloop_core_snapshot_t *)0)->trk[0]) == APP_STATE_TRACKS,
               "APP_STATE_TRACKS 与引擎快照的轨数（上游 NTRK）一致");

/* 用户预置 32 槽（upreset.c，P4-B Task 4）。console 诊断执行器口径同 PROJ：与 UI
 * 命令共用 sloop_store_* 与同一套锁。行格式见文件头；鼓轨（存/载没有声音）回
 * "STORE ERR drum"——与槽/轨号越界的 invalid 分开，脚本据此区分拒绝原因。 */
static int store_preset(int argc, char **argv)
{
    if (argc == 3 && strcasecmp(argv[2], "list") == 0) {
        if (!sloop_store_ready()) return store_err_print(ESP_ERR_INVALID_STATE);
        for (uint32_t k = 0; k < SLOOP_STORE_PRESETS; k++) {
            char name[13];
            if (!sloop_store_preset_name(k, name)) {
                printf("PRESET %u EMPTY\n", (unsigned)k);
                continue;
            }
            printf("PRESET %u USED %s %s\n", (unsigned)k,
                   store_engine_name(sloop_store_preset_engine(k)), name);
        }
        printf("PRESET COUNT used=%u total=%u\n", (unsigned)sloop_store_preset_count(),
               (unsigned)SLOOP_STORE_PRESETS);
        return 0;
    }
    if (argc != 4 && argc != 5) {
        printf("用法: STORE PRESET LIST | SAVE n | LOAD n [track] | ERASE n（n = 0..31）\n");
        return 1;
    }
    uint32_t slot;
    if (!eng_uint(argv[3], SLOOP_STORE_PRESETS - 1u, &slot)) return store_err_print(ESP_ERR_INVALID_ARG);
    esp_err_t err;
    if (strcasecmp(argv[2], "save") == 0 && argc == 4) {
        if ((err = sloop_store_preset_store(slot)) != ESP_OK) {
            return err == ESP_ERR_INVALID_ARG ? store_err_drum() : store_err_print(err);
        }
        char name[13];
        sloop_store_preset_name(slot, name);
        printf("PRESET %u SAVED %s %s\n", (unsigned)slot,
               store_engine_name(sloop_store_preset_engine(slot)), name);
        return 0;
    }
    if (strcasecmp(argv[2], "load") == 0) {
        uint32_t track;
        if (argc == 5) {
            if (!eng_uint(argv[4], APP_STATE_TRACKS - 1u, &track)) {
                return store_err_print(ESP_ERR_INVALID_ARG);
            }
        } else {
            sloop_core_snapshot_t snap;
            sloop_core_read(&snap); /* 缺省 = 选中轨（与 UI 同一真值源） */
            track = snap.selected_track < APP_STATE_TRACKS ? snap.selected_track : 0u;
        }
        if ((err = sloop_store_preset_load(slot, track)) != ESP_OK) {
            return err == ESP_ERR_INVALID_ARG ? store_err_drum() : store_err_print(err);
        }
        printf("PRESET %u LOADED track=%u\n", (unsigned)slot, (unsigned)track);
        return 0;
    }
    if (strcasecmp(argv[2], "erase") == 0 && argc == 4) {
        if ((err = sloop_store_preset_erase(slot)) != ESP_OK) return store_err_print(err);
        printf("PRESET %u ERASED\n", (unsigned)slot);
        return 0;
    }
    printf("用法: STORE PRESET LIST | SAVE n | LOAD n [track] | ERASE n（n = 0..31）\n");
    return 1;
}

/* FM6 银行 27 槽（上游 fm6_bank.c，P4-B Task 7）。console 诊断执行器口径同 PROJ/PRESET：
 * 与 UI 命令共用 sloop_store_* 与同一套锁。
 *   STORE BANK LIST     -> 27 行 "B<k> USED|EMPTY" + "BANK COUNT used=n total=27"
 *   STORE BANK PUT n    -> "BANK n SAVED"（选中轨的 live patch；播放中 playing）
 *   STORE BANK GET n    -> "BANK n GET <128B hex>"；空槽 empty
 *   STORE BANK LIVE     -> "BANK LIVE <128B hex>"（选中轨当前 patch，不写 flash）
 *   STORE BANK ERASE n  -> "BANK n ERASED"
 * 选中鼓轨时 PUT/LIVE 回 "STORE ERR drum"：fm6_patch 只对 NPART 个合成轨存在，鼓轨没有
 * patch 可存（与预置的 DRUM TRACK: NO SOUND 同一类拒绝，令牌与槽号越界分开）。
 * LIVE 只读引擎状态，故**不要求存储就绪**（其余子命令都需要）。 */
static void store_hex(const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) printf("%02X", p[i]);
}

static bool store_drum_selected(void)
{
    sloop_core_snapshot_t snap;
    sloop_core_read(&snap); /* 选中轨取自引擎真值（与 PARAM/PRESET 同源） */
    return snap.selected_track >= APP_STATE_TRACKS - 1u;
}

static int store_bank(int argc, char **argv)
{
    if (argc == 3 && strcasecmp(argv[2], "list") == 0) {
        if (!sloop_store_ready()) return store_err_print(ESP_ERR_INVALID_STATE);
        uint32_t used = 0;
        for (uint32_t k = 0; k < SLOOP_STORE_BANK_SLOTS; k++) {
            bool u = sloop_store_bank_used(k);
            printf("B%u %s\n", (unsigned)k, u ? "USED" : "EMPTY");
            used += u ? 1u : 0u;
        }
        printf("BANK COUNT used=%u total=%u\n", (unsigned)used, (unsigned)SLOOP_STORE_BANK_SLOTS);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[2], "live") == 0) {
        /* 只读引擎状态（sloop_store_bank_current 不依赖存储就绪）：无存储时也能导出当前音色 */
        if (store_drum_selected()) return store_err_drum();
        uint8_t pk[SLOOP_STORE_BANK_PACKED];
        sloop_store_bank_current(pk);
        printf("BANK LIVE ");
        store_hex(pk, sizeof pk);
        printf("\n");
        return 0;
    }
    if (argc != 4) {
        printf("用法: STORE BANK LIST | PUT n | GET n | LIVE | ERASE n（n = 0..%u；"
               "PTCH = 8 + n）\n", (unsigned)(SLOOP_STORE_BANK_SLOTS - 1u));
        return 1;
    }
    uint32_t slot;
    if (!eng_uint(argv[3], SLOOP_STORE_BANK_SLOTS - 1u, &slot)) {
        return store_err_print(ESP_ERR_INVALID_ARG);
    }
    esp_err_t err;
    if (strcasecmp(argv[2], "put") == 0) {
        if (store_drum_selected()) return store_err_drum();
        uint8_t pk[SLOOP_STORE_BANK_PACKED];
        sloop_store_bank_current(pk);
        if ((err = sloop_store_bank_put(slot, pk)) != ESP_OK) return store_err_print(err);
        printf("BANK %u SAVED\n", (unsigned)slot);
        return 0;
    }
    if (strcasecmp(argv[2], "get") == 0) {
        uint8_t pk[SLOOP_STORE_BANK_PACKED];
        if (!sloop_store_bank_get(slot, pk)) return store_err_print(ESP_ERR_NOT_FOUND);
        printf("BANK %u GET ", (unsigned)slot);
        store_hex(pk, sizeof pk);
        printf("\n");
        return 0;
    }
    if (strcasecmp(argv[2], "erase") == 0) {
        if ((err = sloop_store_bank_erase(slot)) != ESP_OK) return store_err_print(err);
        printf("BANK %u ERASED\n", (unsigned)slot);
        return 0;
    }
    printf("用法: STORE BANK LIST | PUT n | GET n | LIVE | ERASE n（n = 0..%u；"
           "PTCH = 8 + n）\n", (unsigned)(SLOOP_STORE_BANK_SLOTS - 1u));
    return 1;
}

/* 歌曲顺序（PER3 子集，P4-C Task 7）。console 是诊断执行器：与 Song 页/状态层共用
 * sloop_store_song_*，只是能把字节级结果变成脚本可断言的回显。
 *   STORE SONG                       -> "STORE SONG count=.. loop=.. dirty=.." + 每项一行
 *                                       "SONG <i> scene=<s> bars=<b>"（i < count）
 *   STORE SONG SET <count> <loop> <scene:bars>… -> "STORE SONG SET count=.. loop=.. dirty=1"
 *                                       （只改 0..count-1，其余项保留当前值；落盘由
 *                                       1s 任务的停止/安静/idle 门限或 STORE SONG SAVE 完成）
 *   STORE SONG SAVE                  -> "STORE SONG SAVED len=<n> side=<0|1>"（上游
 *                                       arrangement_save 同义：播放中回 "STORE ERR playing"）
 *   STORE SONG LOAD                  -> 从 settings 读回（**以 flash 为准**、清 dirty；
 *                                       读不到/对象损坏 → 上游默认歌曲，字节不覆盖、回 invalid）
 *   STORE SONG INFO                  -> flash 对象的事实：kind=per3|per2|per1|empty|invalid、
 *                                       len、side（side record 是否自校验通过）、count/loop
 * 设置对象损坏（未知 magic/长度）时 SAVE 回 "STORE ERR invalid" 且不覆盖。 */
static const char *const STORE_SONG_KINDS[] = {"empty", "per3", "per2", "per1", "invalid"};

static int store_song_usage(void)
{
    printf("用法: STORE SONG | SET <count=1..16> <loop=0|1> <scene=0..3:bars=1..64>… | "
           "SAVE | LOAD | INFO\n");
    return 1;
}

static int store_song(int argc, char **argv)
{
    sloop_song_config_t cfg;
    esp_err_t err;
    if (argc == 2) {
        if ((err = sloop_store_song_get(&cfg)) != ESP_OK) return store_err_print(err);
        printf("STORE SONG count=%u loop=%u dirty=%u\n", (unsigned)cfg.count, (unsigned)cfg.loop,
               sloop_store_song_dirty() ? 1u : 0u);
        for (uint32_t i = 0; i < cfg.count && i < SLOOP_SONG_ENTRIES; i++)
            printf("SONG %u scene=%u bars=%u\n", (unsigned)i, (unsigned)cfg.entry[i].scene,
                   (unsigned)cfg.entry[i].bars);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[2], "info") == 0) {
        sloop_store_song_info_t info;
        if ((err = sloop_store_song_info(&info)) != ESP_OK) return store_err_print(err);
        printf("STORE SONG INFO kind=%s len=%u side=%u count=%u loop=%u\n",
               STORE_SONG_KINDS[info.kind < 5u ? info.kind : 4u], (unsigned)info.len,
               (unsigned)info.side, (unsigned)info.count, (unsigned)info.loop);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[2], "save") == 0) {
        if ((err = sloop_store_song_save()) != ESP_OK) return store_err_print(err);
        sloop_store_song_info_t info;
        if ((err = sloop_store_song_info(&info)) != ESP_OK) return store_err_print(err);
        printf("STORE SONG SAVED len=%u side=%u\n", (unsigned)info.len, (unsigned)info.side);
        return 0;
    }
    if (argc == 3 && strcasecmp(argv[2], "load") == 0) {
        err = sloop_store_song_reload();
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) return store_err_print(err);
        if ((err = sloop_store_song_get(&cfg)) != ESP_OK) return store_err_print(err);
        printf("STORE SONG LOAD count=%u loop=%u dirty=%u\n", (unsigned)cfg.count, (unsigned)cfg.loop,
               sloop_store_song_dirty() ? 1u : 0u);
        return 0;
    }
    if (argc >= 5 && strcasecmp(argv[2], "set") == 0) {
        if (argc - 5 > (int)SLOOP_SONG_ENTRIES) return store_song_usage();
        uint32_t count, loop;
        if (!eng_uint(argv[3], SLOOP_SONG_ENTRIES, &count) || count == 0 ||
            !eng_uint(argv[4], 1u, &loop))
            return store_err_print(ESP_ERR_INVALID_ARG);
        if ((err = sloop_store_song_get(&cfg)) != ESP_OK) return store_err_print(err);
        cfg.count = (uint8_t)count;
        cfg.loop = (uint8_t)loop;
        for (int i = 0; i < argc - 5; i++) {
            unsigned scene, bars;
            if ((uint32_t)i >= count || sscanf(argv[5 + i], "%u:%u", &scene, &bars) != 2)
                return store_err_print(ESP_ERR_INVALID_ARG);
            cfg.entry[i].scene = (uint8_t)scene;
            cfg.entry[i].bars = (uint8_t)bars;
        }
        if ((err = sloop_store_song_set(&cfg)) != ESP_OK) return store_err_print(err);
        printf("STORE SONG SET count=%u loop=%u dirty=%u\n", (unsigned)cfg.count, (unsigned)cfg.loop,
               sloop_store_song_dirty() ? 1u : 0u);
        return 0;
    }
    return store_song_usage();
}

/* settings 生效副本（P4-E Task 2，spec §5 D4/D5/D7、§9）。console 是诊断执行器：直调
 * sloop_store_settings_*（与 STORE SONG SET 同模式），只是能把 RAM 副本/flash 事实变成
 * 脚本可断言的回显。
 *   STORE SETTINGS [INFO] -> 一行：flash 对象的 kind/len/side（与 STORE SONG INFO 同源）+
 *                            九个生效字段 + dirty + theme 名/有效位
 *   STORE SETTINGS SET <field> <v> -> "STORE SETTINGS SET <field>=<钳位后的写后值> dirty=1"
 *                            （field = palette|lowcut|zoom|lights|reso|theme_on；只改内存 +
 *                            应用，不写 flash；播放中也允许）
 *   STORE SETTINGS SAVE   -> "STORE SETTINGS SAVED len=<n> side=<0|1>"（停止态立即写，
 *                            与歌曲/DSU 同一次 A/B 提交 + NVS flush；播放中回 "STORE ERR playing"）
 * 错误令牌沿用 STORE ERR <no_storage|playing|invalid|save>（字段名不认识 = invalid）。 */
static const struct {
    const char *name;
    sloop_set_field_t field;
} STORE_SET_FIELDS[SLOOP_SET_FIELD_COUNT] = {
    {"palette", SLOOP_SET_PALETTE}, {"lowcut", SLOOP_SET_LOWCUT}, {"zoom", SLOOP_SET_ZOOM},
    {"lights", SLOOP_SET_LIGHTS},   {"reso", SLOOP_SET_RESO},     {"theme_on", SLOOP_SET_THEME_ON},
};

static uint32_t store_set_value(const sloop_settings_t *st, sloop_set_field_t field)
{
    switch (field) {
    case SLOOP_SET_PALETTE: return st->f.palette;
    case SLOOP_SET_LOWCUT: return st->f.lowcut;
    case SLOOP_SET_ZOOM: return st->f.zoom;
    case SLOOP_SET_LIGHTS: return st->f.lights_lvl;
    case SLOOP_SET_RESO: return st->f.flt_reso;
    case SLOOP_SET_THEME_ON: return st->f.theme_on;
    default: return 0;
    }
}

static int store_settings_usage(void)
{
    printf("用法: STORE SETTINGS [INFO] | SET <palette|lowcut|zoom|lights|reso|theme_on> <v> | SAVE\n");
    return 1;
}

static int store_settings_info(void)
{
    sloop_store_song_info_t info;
    esp_err_t err = sloop_store_song_info(&info);
    if (err != ESP_OK) return store_err_print(err);
    const sloop_settings_t *st = sloop_store_settings();
    printf("STORE SETTINGS INFO kind=%s len=%u side=%u palette=%u lowcut=%u zoom=%u lights=%u "
           "theme_on=%u reso=%u rec_tempo=%u rec_count=%u rec_quant=%u dirty=%u theme=%s theme_valid=%u\n",
           STORE_SONG_KINDS[info.kind < 5u ? info.kind : 4u], (unsigned)info.len, (unsigned)info.side,
           (unsigned)st->f.palette, (unsigned)st->f.lowcut, (unsigned)st->f.zoom,
           (unsigned)st->f.lights_lvl, (unsigned)st->f.theme_on, (unsigned)st->f.flt_reso,
           (unsigned)st->f.rec_tempo, (unsigned)st->f.rec_count, (unsigned)st->f.rec_quant_off,
           sloop_store_settings_dirty() ? 1u : 0u, st->theme_valid ? st->theme_name : "none",
           st->theme_valid ? 1u : 0u);
    return 0;
}

static int store_settings(int argc, char **argv)
{
    esp_err_t err;
    if (argc == 2 || (argc == 3 && strcasecmp(argv[2], "info") == 0)) return store_settings_info();
    if (argc == 3 && strcasecmp(argv[2], "save") == 0) {
        if ((err = sloop_store_settings_save()) != ESP_OK) return store_err_print(err);
        sloop_store_song_info_t info;
        if ((err = sloop_store_song_info(&info)) != ESP_OK) return store_err_print(err);
        printf("STORE SETTINGS SAVED len=%u side=%u\n", (unsigned)info.len, (unsigned)info.side);
        return 0;
    }
    if (argc == 5 && strcasecmp(argv[2], "set") == 0) {
        sloop_set_field_t field = SLOOP_SET_FIELD_COUNT;
        const char *name = NULL; /* 表里的规范名（输入不分大小写，回显不照抄 argv） */
        uint32_t v;
        for (uint32_t i = 0; i < SLOOP_SET_FIELD_COUNT; i++) {
            if (strcasecmp(argv[3], STORE_SET_FIELDS[i].name) == 0) {
                field = STORE_SET_FIELDS[i].field;
                name = STORE_SET_FIELDS[i].name;
            }
        }
        if (field == SLOOP_SET_FIELD_COUNT || !eng_uint(argv[4], 0xFFFFu, &v))
            return store_err_print(ESP_ERR_INVALID_ARG);
        if ((err = sloop_store_settings_set(field, v)) != ESP_OK) return store_err_print(err);
        printf("STORE SETTINGS SET %s=%u dirty=%u\n", name,
               (unsigned)store_set_value(sloop_store_settings(), field),
               sloop_store_settings_dirty() ? 1u : 0u);
        return 0;
    }
    return store_settings_usage();
}

/* 设备侧 torn-write 套件（ADR-009 §3，**破坏性**：占用 OBJ_SETTINGS，前后快照/恢复
 * **两个完整 4KB 副本扇区**并逐字节校验——settings 的 side record（扇区 64..255）与
 * payload 48..83 的歌曲顺序、DSU/MIDI 尾段都不丢；P4-C Task 7 起替换 payload-only 快照）。
 * 六场景全部通过回 `STORE TEST PASS 6/6`；失败回 `STORE TEST FAIL <name>`（不打印其它
 * 令牌，脚本按这两个前缀断言）。未就绪/走带中沿用 `STORE ERR <no_storage|playing>`。 */
static int store_test_cmd(void)
{
    sloop_store_test_t r;
    esp_err_t err = sloop_store_test(&r);
    if (err == ESP_OK) {
        printf("STORE TEST PASS %u/%u\n", (unsigned)r.passed, (unsigned)r.cases);
        return 0;
    }
    if (r.fail_case != NULL) {
        printf("STORE TEST FAIL %s\n", r.fail_case);
        return 1;
    }
    return store_err_print(err);
}

/* STORE RAW：分块上传任意对象 payload（spec §4.4；旧格式 fixture 的唯一入设备通道）。
 *   BEGIN <len>        → "STORE RAW BEGIN len=<n>"（len 1..SLOOP_STORE_RAW_MAX = 3,840 =
 *                        一个 flash 对象的 payload 上限；超限当场回 size，不等到 END 的 save）
 *   <hex>（≤240 字符） → "STORE RAW received=<n>"（累计字节数；超过 BEGIN 的 len ⇒ size）
 *   END <obj> <slot>   → "STORE RAW END <obj> <slot> saved len=<n>"（obj = project
 *                        <slot=0..3>，或 settings 0：原样写 OBJ_SETTINGS、现有 side 随新
 *                        副本保留（没有则写默认 80B），随后 settings_reload 立即生效；
 *                        其它槽号回 invalid）
 *   SIDE <160 hex>     → 单独提交 OBJ_SETTINGS 的 80B side record，payload 原样保留，
 *                        回 "STORE RAW SIDE saved len=80"，随后按 R15 重载歌曲/DSU/settings
 *   ABORT              → "STORE RAW ABORTED"
 * 其它 STORE 子命令入口会先 sloop_store_raw_abort()（R27 的会话互斥；RAW 已有独立
 * 暂存（P4-D 评审 I1），这条不再为缓冲安全所必需，保留为诊断面的确定性约定）。
 * 一行 ≤240 hex = 120B：真正的上限不是 console 行缓冲（256），而是 USB-Serial-JTAG
 * **驱动 RX 环 256B**——整行要在一次突发里装进环里，否则设备忙（LVGL/音频）时环溢出、
 * 字符被静默丢掉（实测 490 字符的行被截到 256 字符）。240 hex + "STORE RAW " + '\n'
 * = 251B < 256B，故与调度时序无关。 */
#define STORE_RAW_HEX_MAX 240u
#define STORE_RAW_BUF (STORE_RAW_HEX_MAX / 2u)
#define STORE_RAW_SIDE_LEN 80u

static int store_hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int store_raw_usage(void)
{
    printf("用法: STORE RAW BEGIN <len=1..%u> | STORE RAW <hex≤%u> | "
           "STORE RAW END <project> <slot=0..%u> | STORE RAW END settings 0 | "
           "STORE RAW SIDE <160 hex> | STORE RAW ABORT\n",
           (unsigned)SLOOP_STORE_RAW_MAX, (unsigned)STORE_RAW_HEX_MAX,
           (unsigned)(SLOOP_STORE_PROJECTS - 1u));
    return 1;
}

static int store_raw(int argc, char **argv)
{
    if (argc >= 3 && strcasecmp(argv[2], "begin") == 0) {
        uint32_t len;
        if (argc != 4) return store_raw_usage();
        if (!eng_uint(argv[3], SLOOP_STORE_RAW_MAX, &len) || len == 0)
            return store_err_print(ESP_ERR_INVALID_SIZE);
        esp_err_t err = sloop_store_raw_begin(len);
        if (err != ESP_OK) return store_err_print(err);
        printf("STORE RAW BEGIN len=%u\n", (unsigned)len);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[2], "side") == 0) {
        if (argc != 4) return store_raw_usage();
        const char *hex = argv[3];
        uint8_t side[STORE_RAW_SIDE_LEN];
        if (strlen(hex) != 2u * sizeof side) return store_err_print(ESP_ERR_INVALID_ARG);
        for (size_t i = 0; i < sizeof side; i++) {
            int hi = store_hex_nibble(hex[2u * i]), lo = store_hex_nibble(hex[2u * i + 1u]);
            if (hi < 0 || lo < 0) return store_err_print(ESP_ERR_INVALID_ARG);
            side[i] = (uint8_t)((hi << 4) | lo);
        }
        esp_err_t err = sloop_store_raw_side(side);
        if (err != ESP_OK) return store_err_print(err);
        printf("STORE RAW SIDE saved len=%u\n", (unsigned)sizeof side);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[2], "end") == 0) {
        uint32_t slot;
        if (argc != 5) return store_raw_usage();
        if (!eng_uint(argv[4], SLOOP_STORE_PROJECTS - 1u, &slot)) {
            sloop_store_raw_abort();
            return store_err_print(ESP_ERR_INVALID_ARG);
        }
        uint32_t len = sloop_store_raw_received(); /* 成功时 == 声明长度（end 已校验） */
        esp_err_t err = sloop_store_raw_end(argv[3], slot);
        if (err != ESP_OK) return store_err_print(err);
        printf("STORE RAW END %s %u saved len=%u\n", argv[3], (unsigned)slot, (unsigned)len);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[2], "abort") == 0) {
        if (argc != 3) return store_raw_usage();
        sloop_store_raw_abort();
        printf("STORE RAW ABORTED\n");
        return 0;
    }
    if (argc == 3) {
        const char *hex = argv[2];
        size_t n = strlen(hex);
        uint8_t buf[STORE_RAW_BUF];
        if (n == 0 || (n & 1u) != 0u || n / 2u > sizeof buf) return store_err_print(ESP_ERR_INVALID_SIZE);
        for (size_t i = 0; i < n; i += 2u) {
            int hi = store_hex_nibble(hex[i]), lo = store_hex_nibble(hex[i + 1u]);
            if (hi < 0 || lo < 0) return store_err_print(ESP_ERR_INVALID_ARG);
            buf[i / 2u] = (uint8_t)((hi << 4) | lo);
        }
        esp_err_t err = sloop_store_raw_append(buf, (uint32_t)(n / 2u));
        if (err != ESP_OK) return store_err_print(err);
        printf("STORE RAW received=%u\n", (unsigned)sloop_store_raw_received());
        return 0;
    }
    return store_raw_usage();
}

/* FS：FATFS storage / SD 诊断（5E-1 Task 2，ADR-016）。
 *   FS STAT                         → 两行：`FS storage ready=… total=… free=… mount=/storage`
 *                                     与 `FS sd ready=… … mount=/sdcard`（未挂载 ready=0，不报错、不触发挂载）
 *   FS SD MOUNT                     → 显式按需挂载 SD：`FS SD MOUNT ok mount=/sdcard total=… free=…`
 *   FS SD UNMOUNT                   → `FS SD UNMOUNT ok`（未挂载回 `FS ERR sd`）
 *   FS LS [sd|storage] [<dir>]      → 头行 `FS LS vol=… dir=… count=… shown=…` +
 *                                     每条 `FS LS name="…" size=… dir=0|1`（按名字排序；sd 先按需挂载）
 *   FS PUT <vol> <path> BEGIN <len> → `FS PUT BEGIN len=<n>`（len 1..4 MB，PSRAM 暂存）
 *   FS DATA <hex≤240>               → `FS PUT received=<累计字节>`（单行受 USJ RX 环 256B 限制）
 *   FS END                          → 校验累计 == BEGIN 声明的 len 后整份写盘：
 *                                     `FS PUT saved vol=… path=… len=<n>`
 *   FS PUT ABORT                    → `FS PUT ABORTED`
 *   FS RM <vol> <path>              → `FS RM <vol> <path> removed`
 * 错误统一 `FS ERR <mount|sd|path|io|size>`（mount = storage 未挂载、sd = SD 未挂载）。
 * 非 DATA/END/ABORT 的子命令入口会丢弃未完成的上传（会话确定性）。 */
#define FS_PUT_HEX_MAX 240u
#define FS_PUT_BUF (FS_PUT_HEX_MAX / 2u)
#define FS_LS_MAX 64u

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t got;
    sloop_fs_vol_t vol;
    char path[SLOOP_FS_PATH_MAX + 1u];
} fs_put_t;

static fs_put_t s_fs_put;

static void fs_put_abort(void)
{
    free(s_fs_put.buf);
    memset(&s_fs_put, 0, sizeof s_fs_put);
}

static const char *fs_vol_name(sloop_fs_vol_t vol)
{
    return vol == FS_STORAGE ? "storage" : "sd";
}

static bool fs_parse_vol(const char *text, sloop_fs_vol_t *vol)
{
    if (strcasecmp(text, "storage") == 0) {
        *vol = FS_STORAGE;
        return true;
    }
    if (strcasecmp(text, "sd") == 0) {
        *vol = FS_SD;
        return true;
    }
    return false;
}

static int fs_err(sloop_fs_vol_t vol, esp_err_t err)
{
    const char *token = err == ESP_ERR_INVALID_STATE ? (vol == FS_STORAGE ? "mount" : "sd")
                        : err == ESP_ERR_INVALID_SIZE ? "size"
                        : (err == ESP_ERR_INVALID_ARG || err == ESP_ERR_NOT_FOUND ||
                           err == ESP_ERR_NOT_ALLOWED) ? "path"
                                                     : "io";
    printf("FS ERR %s\n", token);
    return 1;
}

static int fs_stat(void)
{
    for (int i = 0; i < 2; i++) {
        const sloop_fs_vol_t vol = (sloop_fs_vol_t)i;
        sloop_fs_stat_t st = {0};
        const bool ready = sloop_fs_ready(vol);
        const esp_err_t err = sloop_fs_stat(vol, &st);
        printf("FS %s ready=%u total=%llu free=%llu mount=%s\n", fs_vol_name(vol),
               ready ? 1u : 0u, (unsigned long long)(err == ESP_OK ? st.total_bytes : 0),
               (unsigned long long)(err == ESP_OK ? st.free_bytes : 0),
               st.mount != NULL ? st.mount : "-");
    }
    return 0;
}

static int fs_ls_usage(void)
{
    printf("用法: FS LS [sd|storage] [<dir>（缺省 /）]\n");
    return 1;
}

static int fs_sd_mount(void)
{
    const esp_err_t err = sloop_fs_ensure(FS_SD);
    if (err != ESP_OK) return fs_err(FS_SD, err);

    sloop_fs_stat_t st = {0};
    (void)sloop_fs_stat(FS_SD, &st);
    printf("FS SD MOUNT ok mount=%s total=%llu free=%llu\n", st.mount != NULL ? st.mount : "-",
           (unsigned long long)st.total_bytes, (unsigned long long)st.free_bytes);
    return 0;
}

static int fs_sd_unmount(void)
{
    const esp_err_t err = sloop_fs_unmount(FS_SD);
    if (err != ESP_OK) return fs_err(FS_SD, err);
    printf("FS SD UNMOUNT ok\n");
    return 0;
}

static int fs_ls(int argc, char **argv)
{
    sloop_fs_vol_t vol = FS_STORAGE;
    int idx = 2;
    if (argc > 2 && fs_parse_vol(argv[2], &vol)) idx = 3;
    const char *dir = argc > idx ? argv[idx] : "/";
    if (argc > idx + 1) return fs_ls_usage();

    sloop_fs_entry_t *entries = heap_caps_malloc(FS_LS_MAX * sizeof *entries, MALLOC_CAP_SPIRAM);
    if (entries == NULL) return fs_err(vol, ESP_ERR_NO_MEM);

    size_t count = 0;
    const esp_err_t err = sloop_fs_list(vol, dir, NULL, entries, FS_LS_MAX, &count);
    if (err != ESP_OK) {
        free(entries);
        return fs_err(vol, err);
    }
    const size_t shown = count < FS_LS_MAX ? count : FS_LS_MAX;
    printf("FS LS vol=%s dir=%s count=%u shown=%u\n", fs_vol_name(vol), dir, (unsigned)count,
           (unsigned)shown);
    for (size_t i = 0; i < shown; i++) {
        printf("FS LS name=\"%s\" size=%u dir=%u\n", entries[i].name, (unsigned)entries[i].size,
               entries[i].is_dir ? 1u : 0u);
    }
    free(entries);
    return 0;
}

static int fs_rm(int argc, char **argv)
{
    sloop_fs_vol_t vol = FS_STORAGE;
    if (argc != 4 || !fs_parse_vol(argv[2], &vol)) {
        printf("用法: FS RM <sd|storage> <path>\n");
        return 1;
    }
    const esp_err_t err = sloop_fs_remove(vol, argv[3]);
    if (err != ESP_OK) return fs_err(vol, err);
    printf("FS RM %s %s removed\n", fs_vol_name(vol), argv[3]);
    return 0;
}

static int fs_put_usage(void)
{
    printf("用法: FS PUT <sd|storage> <path> BEGIN <len=1..%u> | FS DATA <hex≤%u> | "
           "FS END | FS PUT ABORT\n",
           (unsigned)SLOOP_FS_FILE_MAX, (unsigned)FS_PUT_HEX_MAX);
    return 1;
}

static int fs_put_begin(int argc, char **argv)
{
    sloop_fs_vol_t vol = FS_STORAGE;
    uint32_t len = 0;
    if (argc != 6 || !fs_parse_vol(argv[2], &vol)) return fs_put_usage();
    if (strlen(argv[3]) > SLOOP_FS_PATH_MAX) return fs_err(vol, ESP_ERR_INVALID_ARG);
    if (!eng_uint(argv[5], SLOOP_FS_FILE_MAX, &len) || len == 0)
        return fs_err(vol, ESP_ERR_INVALID_SIZE);

    fs_put_abort();
    uint8_t *buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) buf = heap_caps_malloc(len, MALLOC_CAP_8BIT);
    if (buf == NULL) return fs_err(vol, ESP_ERR_NO_MEM);

    s_fs_put.buf = buf;
    s_fs_put.len = len;
    s_fs_put.vol = vol;
    snprintf(s_fs_put.path, sizeof s_fs_put.path, "%s", argv[3]);
    printf("FS PUT BEGIN len=%u\n", (unsigned)len);
    return 0;
}

static int fs_put_data(int argc, char **argv)
{
    if (argc != 3) return fs_put_usage();
    if (s_fs_put.buf == NULL) {
        printf("FS ERR io\n");
        return 1;
    }

    const char *hex = argv[2];
    const size_t n = strlen(hex);
    if (n == 0 || (n & 1u) != 0u || n / 2u > FS_PUT_BUF) return fs_err(s_fs_put.vol, ESP_ERR_INVALID_SIZE);
    if (s_fs_put.got + n / 2u > s_fs_put.len) return fs_err(s_fs_put.vol, ESP_ERR_INVALID_SIZE);

    for (size_t i = 0; i < n; i += 2u) {
        const int hi = store_hex_nibble(hex[i]);
        const int lo = store_hex_nibble(hex[i + 1u]);
        if (hi < 0 || lo < 0) return fs_err(s_fs_put.vol, ESP_ERR_INVALID_ARG);
        s_fs_put.buf[s_fs_put.got + i / 2u] = (uint8_t)((hi << 4) | lo);
    }
    s_fs_put.got += n / 2u;
    printf("FS PUT received=%u\n", (unsigned)s_fs_put.got);
    return 0;
}

static int fs_put_end(void)
{
    if (s_fs_put.buf == NULL) {
        printf("FS ERR io\n");
        return 1;
    }
    if (s_fs_put.got != s_fs_put.len) {
        fs_put_abort();
        return fs_err(s_fs_put.vol, ESP_ERR_INVALID_SIZE);
    }

    const sloop_fs_vol_t vol = s_fs_put.vol;
    const size_t len = s_fs_put.len;
    const esp_err_t err = sloop_fs_write_file(vol, s_fs_put.path, s_fs_put.buf, len);
    if (err != ESP_OK) {
        fs_put_abort();
        return fs_err(vol, err);
    }
    printf("FS PUT saved vol=%s path=%s len=%u\n", fs_vol_name(vol), s_fs_put.path, (unsigned)len);
    fs_put_abort();
    return 0;
}

static int fs_command(int argc, char **argv)
{
    if (argc >= 2 && strcasecmp(argv[1], "data") == 0) return fs_put_data(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "end") == 0) {
        if (argc != 2) return fs_put_usage();
        return fs_put_end();
    }
    if (argc >= 2 && strcasecmp(argv[1], "put") == 0) {
        if (argc == 3 && strcasecmp(argv[2], "abort") == 0) {
            fs_put_abort();
            printf("FS PUT ABORTED\n");
            return 0;
        }
        if (argc >= 5 && strcasecmp(argv[4], "begin") == 0) return fs_put_begin(argc, argv);
        return fs_put_usage();
    }

    /* 其它 FS 子命令与未完成的上传互斥（与 STORE RAW 的会话确定性约定同口径）。 */
    fs_put_abort();

    if (argc == 2 && strcasecmp(argv[1], "stat") == 0) return fs_stat();
    if (argc == 3 && strcasecmp(argv[1], "sd") == 0) {
        if (strcasecmp(argv[2], "mount") == 0) return fs_sd_mount();
        if (strcasecmp(argv[2], "unmount") == 0) return fs_sd_unmount();
    }
    if (argc >= 2 && strcasecmp(argv[1], "ls") == 0) return fs_ls(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "rm") == 0) return fs_rm(argc, argv);

    printf("用法: FS STAT | FS SD MOUNT | FS SD UNMOUNT | FS LS [sd|storage] [<dir>] | "
           "FS PUT <sd|storage> <path> BEGIN <len> | FS DATA <hex≤%u> | FS END | "
           "FS PUT ABORT | FS RM <sd|storage> <path>\n",
           (unsigned)FS_PUT_HEX_MAX);
    return 1;
}

static int store_command(int argc, char **argv)
{
    /* R27：RAW 上传与其它存储诊断互斥——非 RAW 子命令一进来就丢弃未完成的上传。
     * P4-D 评审 I1 之后 RAW 有独立暂存（不再与 proj_tmp 共用），这条保留为会话
     * 确定性约定（避免半截上传跨过无关命令后仍可 END）。RAW 自己的
     * BEGIN/hex/END/ABORT 不走这里的分支。 */
    if (argc >= 2 && strcasecmp(argv[1], "raw") == 0) return store_raw(argc, argv);
    sloop_store_raw_abort();

    if (argc == 2 && strcasecmp(argv[1], "stats") == 0) return store_stats();
    if (argc == 2 && strcasecmp(argv[1], "rawtest") == 0) return store_rawtest();
    if (argc == 2 && strcasecmp(argv[1], "livehash") == 0) return store_livehash();
    if (argc == 2 && strcasecmp(argv[1], "test") == 0) return store_test_cmd();
    if (argc >= 2 && strcasecmp(argv[1], "fault") == 0) return store_fault(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "proj") == 0) return store_proj(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "preset") == 0) return store_preset(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "bank") == 0) return store_bank(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "song") == 0) return store_song(argc, argv);
    if (argc >= 2 && strcasecmp(argv[1], "settings") == 0) return store_settings(argc, argv);
    if (argc == 3 && strcasecmp(argv[1], "auto") == 0) {
        bool on;
        if (strcasecmp(argv[2], "on") == 0) {
            on = true;
        } else if (strcasecmp(argv[2], "off") == 0) {
            on = false;
        } else {
            printf("用法: STORE AUTO <on|off>\n");
            return 1;
        }
        printf("STORE AUTO %s\n", sloop_store_autosave_enable(on) ? "on" : "off");
        return 0;
    }
    printf("用法: STORE STATS | STORE RAWTEST（破坏：擦写空闲扇区 0x%X） | "
           "STORE PROJ LIST|SAVE n|LOAD n|ERASE n|HASH n|FIELDS n|SYNTH <fmt1|foreign> | "
           "STORE PRESET LIST|SAVE n|LOAD n [track]|ERASE n | "
           "STORE BANK LIST|PUT n|GET n|LIVE|ERASE n | STORE SONG [SET c l s:b…|SAVE|LOAD|INFO] | "
           "STORE SETTINGS [INFO|SET <field> <v>|SAVE] | "
           "STORE LIVEHASH | "
           "STORE RAW BEGIN|hex|END|SIDE|ABORT（分块上传对象 payload / 80B side） | "
           "STORE AUTO <on|off> | STORE TEST（破坏：占用 OBJ_SETTINGS，快照/恢复两个 "
           "完整 4KB 副本扇区） | "
           "STORE FAULT <nth=1..9999> [half] | STORE FAULT CLEAR\n",
           (unsigned)STORE_RAWTEST_OFF);
    return 1;
}

static int seq_err_print(esp_err_t err)
{
    const char *token = err == ESP_ERR_NO_MEM ? "full" :
                        err == ESP_ERR_INVALID_ARG ? "invalid" :
                        err == ESP_ERR_NOT_ALLOWED ? "blocked" :
                        err == ESP_ERR_NOT_FOUND ? "not_found" :
                        err == ESP_ERR_NOT_FINISHED ? "save" :
                        err == ESP_ERR_INVALID_STATE ? "frozen" : esp_err_to_name(err);
    printf("SEQ ERR %s\n", token);
    return 1;
}

static void seq_dstep_print(uint32_t step)
{
    sloop_dstep_t d;
    sloop_seq_read_dstep(step, &d);
    printf("SEQ DSTEP step=%u on=%02X,%02X lvl=%02X,%02X,%02X,%02X rat=%02X,%02X,%02X,%02X\n",
           (unsigned)step, d.on[0], d.on[1], d.lvl[0], d.lvl[1], d.lvl[2], d.lvl[3],
           d.rat[0], d.rat[1], d.rat[2], d.rat[3]);
}

/* 录音状态行（P4-C Task 6）：读一次快照即消费一次性 take 结果（sloop_seq.h）。
 * take 结果：none / dropped / <n>bar；与 STATE SNAP 的 rec_* 字段同一投影。 */
static void seq_rec_print(void)
{
    static const char *const STATE_NAME[] = {"off", "armed", "recording", "count_in", "free_take"};
    sloop_rec_snapshot_t r;
    sloop_seq_rec_read(&r);
    const char *state = r.state <= SEQ_REC_FREE_TAKE ? STATE_NAME[r.state] : "?";
    char take[16] = "none";
    if (r.take_bars == 0xFFu)
        snprintf(take, sizeof(take), "dropped");
    else if (r.take_bars != 0u)
        snprintf(take, sizeof(take), "%ubar", (unsigned)r.take_bars);
    printf("SEQ REC state=%s track=%u quant=%s tempo=%s count=%s take=%s fill_held=%u fill_arm=%u\n",
           state, (unsigned)r.track, r.quant_off ? "off" : "on", r.tempo_mode ? "tempo" : "free",
           r.count_mode ? "count" : "note", take, (unsigned)r.fill_held, (unsigned)r.fill_arm);
}

/* ------------------------------------------------- P4-C Task 8: sections / chain / SONG ---
 * console 是诊断执行器：与 SONG 页/状态层共用 sloop_seq_section/chain/song_* 与
 * sloop_store_song_*，只把运行态变成脚本可断言的回显。错误令牌沿用 SEQ 族：
 * blocked = 走带中/SONG 播放中/REC IS ON，frozen = 诊断冻结，invalid = 参数/槽号，
 * not_found = 空 section/无此音；存储未就绪的 INVALID_STATE 明确回 no_storage。 */
static int seq_song_err(esp_err_t err)
{
    if (err == ESP_ERR_INVALID_STATE && !sloop_seq_frozen()) {
        printf("SEQ ERR %s\n", sloop_store_ready() ? "playing" : "no_storage");
        return 1;
    }
    return seq_err_print(err);
}

static const char *seq_scene_name(uint8_t scene, char *buf)
{
    if (scene < 4u) {
        buf[0] = (char)('A' + scene);
        buf[1] = 0;
        return buf;
    }
    return "-";
}

static bool seq_scene_arg(const char *text, uint32_t *out)
{
    if (text[0] != 0 && text[1] == 0) {
        if (text[0] >= 'A' && text[0] <= 'D') {
            *out = (uint32_t)(text[0] - 'A');
            return true;
        }
        if (text[0] >= 'a' && text[0] <= 'd') {
            *out = (uint32_t)(text[0] - 'a');
            return true;
        }
    }
    return eng_uint(text, 3, out);
}

static const char *const SEQ_SREC_NAME[] = {"off", "armed", "recording"};

static void seq_song_print(void)
{
    sloop_song_snapshot_t s;
    char live[2];
    sloop_seq_song_read(&s);
    const char *srec = s.srec <= 2u ? SEQ_SREC_NAME[s.srec] : "?";
    printf("SEQ SONG mode=%s running=%u index=%u bar=%u ready=0x%02X live=%s dirty=%u "
           "chain=%u srec=%s count=%u loop=%u\n",
           s.enabled ? "song" : "loop", (unsigned)s.running, (unsigned)s.index, (unsigned)s.bar,
           (unsigned)s.ready, seq_scene_name(s.live, live), (unsigned)s.dirty,
           (unsigned)s.chain_count, srec, (unsigned)s.config.count, (unsigned)s.config.loop);
    for (uint32_t i = 0; i < s.config.count && i < SLOOP_SONG_ENTRIES; i++)
        printf("SEQ SONG %u scene=%u bars=%u\n", (unsigned)i, (unsigned)s.config.entry[i].scene,
               (unsigned)s.config.entry[i].bars);
}

/* SONG REC 状态与最近一次结果（0 = 无、0xFF = NO SONG、否则项数）。 */
static void seq_srec_print(void)
{
    sloop_song_snapshot_t s;
    char last[16] = "none";
    sloop_seq_song_read(&s);
    if (s.srec_done == 0xFFu)
        snprintf(last, sizeof last, "no_song");
    else if (s.srec_done != 0u)
        snprintf(last, sizeof last, "%u", (unsigned)s.srec_done);
    printf("SEQ SREC srec=%s last=%s\n",
           s.srec <= 2u ? SEQ_SREC_NAME[s.srec] : "?", last);
}

static void seq_chain_print(void)
{
    sloop_song_snapshot_t s;
    sloop_seq_song_read(&s);
    printf("SEQ CHAIN count=%u index=%u bars=%u\n", (unsigned)s.chain_count,
           (unsigned)s.chain_index, (unsigned)s.chain_bars);
    for (uint32_t i = 0; i < s.chain_count && i < 8u; i++)
        printf("SEQ CHAIN %u scene=%u\n", (unsigned)i, (unsigned)s.chain_scenes[i]);
}

static void seq_section_print(void)
{
    sloop_song_snapshot_t s;
    char live[2];
    sloop_seq_song_read(&s);
    printf("SEQ SECTION ready=0x%02X live=%s dirty=%u index=%u bar=%u\n", (unsigned)s.ready,
           seq_scene_name(s.live, live), (unsigned)s.dirty, (unsigned)s.index, (unsigned)s.bar);
}

/* SEQ APPLY 的用法（seq_apply_usage 与 SEQ 的总用法共用）*/
static const char SEQ_APPLY_USAGE[] =
        "用法: SEQ APPLY TOGGLE <track=0..2> <step> | ERASE <track=0..2> <step> <note=1..127> | "
        "STEPEDIT <track=0..3> <step> <op=0..7> <index> <target> <value> | DSTEP <step> <on=0..65535> <lvl32> <rat32> | "
        "MICRO <track=0..3> <step> <v=-32..31> | FILL <track=0..3> <step> <v=0..3> | "
        "LOCK <track> <step> <param=0..70> <value> | LOCKDEL <track> <step> <param=0..70> | "
        "LOCKFOCUS <0|1> | FILLSTEP <v=0..3> | MODE <0|1|2> | SEND <track|255=全部> | PLAY | STOP | PLAYBUTTON <0|1> | "
        "PATTERN <track=0..3> <op=0..5> [arg：UNDO / REDO 可省] | SECTION <op=0..3> <slot=0..3> | CHAIN BEGIN <first=0..3> | CHAIN CANCEL | "
        "CHAIN COMMIT [s1=0..3 … s8] | SONGMODE <0|1> | SONGREC | RECTOGGLE | FILLCTRL <held=0|1> <next=0|1> | "
        "FX <fx=0..26> <on=0|1> | THROW <bits=0..3> | MASTER <v=0..127> | ROLL <track=0..3> <note=0..127> <level=0..3> <down=0|1> | "
        "LIVEERASE <track=0..3> <note=0..127> <down=0|1> | DRUMTUNE <lane=0..15> <TUNE+8=0..15> | DRUMDECAY <lane> <DECAY+4=0..7> | "
        "STEPWRITE <track=0..2> <step> <n=0..4> <n1> <n2> <n3> <n4> <time=0..2> <flags=0..3> <vel=0..127> [lvl rat]（lvl / rat = 每音符 2bit 打包 0..255）";

static int seq_apply_usage(void)
{
    printf("%s\n", SEQ_APPLY_USAGE);
    return 1;
}


/* SEQ APPLY（5D-1a）：经**状态层**（state_apply）下发一条音序编辑——LOCAL 写本地引擎，COMPANION 交执行端
 * （Now 入队 / Late 进草稿）。SEQ 的其它子命令直调引擎 / 适配器，是本地诊断；这里是页面 / 键盘走的同一条链路，
 * 供脚本驱动还没有 UI 入口的命令（micro / fill / lock / 合成步 / 整步鼓写 / Now·Late·SEND / 走带），以及事后
 * **经执行端**把 FM-1 的步数据还原成写前捕获。
 * 回显：SEQ APPLY <WHAT> applied=0|1 seq=<seq_status> mode=<local|companion> late=0|1 drafts=0x<mask>
 * （applied=0：COMPANION 下被拒——设备快照不可用 / 越界 / 没有草稿 / 整组预检没过；LOCAL 下只有
 * 参数越界与诊断冻结会回 0）。
 * 5D-2 Task 3：FX / THROW / MASTER / ROLL / LIVEERASE / DRUMTUNE / DRUMDECAY = Live 页的
 * CMD_LIVE_* 七条（LIVE op 3 / 10 / 11 / 6 / 7 / 12）。LOCAL 下查引擎侧效果用 `ENG LIVE`
 * （punch/throws/master/recs/meter 的读口），听感仍由用户确认。
 * DSTEP：on = 16 位位图，lvl32 / rat32 = 32 位打包值（lane l 在位 2l..2l+1），与 `FM1 DRUMSTEP` 的逐 lane 读数对应。
 * STEPWRITE：合成轨整步写（CMD_STEP_WRITE）的一条载荷（n 与音高、time、flags、vel；lvl / rat 不给时写 0——
 * 给了就按每音符 2bit 打包写入〔`FM1 STEPDUMP` 合成轨步的同值，5D-1b Task 6b 的 FM-1 合成轨还原用〕；micro / fill 不动）；
 * 解析范围就是单条载荷的合法域（n=0 是休止写），越界打印用法并返回 1——一条载荷走不到状态层的整批校验。
 * 5D-1b Task 5：PATTERN / SECTION / CHAIN / SONGMODE / SONGREC / RECTOGGLE / FILLCTRL（原 TRANSPORT / SONG 页发出的同一批
 * EditCmd；LOCAL 写本地引擎，COMPANION 经执行端映射成 LIVE op，ADR-014 附录 A.9）。SECTION_ERASE 联动下恒被拒
 * （applied=0：协议没有等价动作）；CHAIN BEGIN / CANCEL 与 n = 0 的 COMMIT、与设备现行模式相同的 SONGMODE 联动下
 * 受理但**不发请求**。 */
static int seq_apply_command(int argc, char **argv)
{
    static sloop_dstep_t dstep; /* state_apply 返回后不再被引用；静态免占 REPL 栈 */
    static sloop_step_batch_t stepw;
    edit_cmd_t cmd = {0};
    sloop_step_edit_t edit = {0};
    uint32_t u[12]; /* STEPWRITE 的可选 lvl/rat 用到 u[10]/u[11] */
    int32_t s;
    const char *what = argc >= 3 ? argv[2] : "";
    char name[12];

    if (argc == 5 && strcasecmp(what, "TOGGLE") == 0 && eng_uint(argv[3], 3, &u[0]) && eng_uint(argv[4], 63, &u[1])) {
        cmd = (edit_cmd_t){.type = CMD_TOGGLE_STEP, .a = u[0], .b = u[1]};
    } else if (argc == 6 && strcasecmp(what, "ERASE") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 63, &u[1]) && eng_uint(argv[5], 127, &u[2])) {
        cmd = (edit_cmd_t){.type = CMD_ERASE_NOTE, .a = u[0], .b = u[1], .v = (uint16_t)u[2]};
    } else if (argc == 9 && strcasecmp(what, "STEPEDIT") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 63, &u[1]) && eng_uint(argv[5], (uint32_t)SEQ_STEP_CLEAR, &u[2]) &&
               eng_uint(argv[6], 255, &u[3]) && eng_uint(argv[7], 255, &u[4]) && seq_int(argv[8], -32768, 32767, &s)) {
        edit = (sloop_step_edit_t){.track = (uint8_t)u[0], .step = (uint8_t)u[1], .op = (sloop_step_op_t)u[2],
                                   .index = (uint8_t)u[3], .target = (uint8_t)u[4], .value = (int16_t)s};
        cmd = (edit_cmd_t){.type = CMD_STEP_EDIT, .p = &edit};
    } else if (argc == 7 && strcasecmp(what, "DSTEP") == 0 && eng_uint(argv[3], 63, &u[0]) &&
               eng_uint(argv[4], 0xFFFFu, &u[1]) && eng_uint(argv[5], 0xFFFFFFFFu, &u[2]) &&
               eng_uint(argv[6], 0xFFFFFFFFu, &u[3])) {
        dstep = (sloop_dstep_t){0}; /* lane l 在字节 l/4 的位 2(l%4)..+1 */
        dstep.on[0] = (uint8_t)u[1];
        dstep.on[1] = (uint8_t)(u[1] >> 8);
        for (uint32_t lane = 0; lane < 16; lane++) {
            dstep.lvl[lane / 4u] |= (uint8_t)(((u[2] >> (2u * lane)) & 3u) << (2u * (lane % 4u)));
            dstep.rat[lane / 4u] |= (uint8_t)(((u[3] >> (2u * lane)) & 3u) << (2u * (lane % 4u)));
        }
        cmd = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = u[0], .p = &dstep};
    } else if (argc == 6 && strcasecmp(what, "MICRO") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 63, &u[1]) && seq_int(argv[5], -32, 31, &s)) {
        cmd = (edit_cmd_t){.type = CMD_SET_MICRO, .a = u[0], .b = u[1], .v = (uint16_t)(int16_t)s};
    } else if (argc == 6 && strcasecmp(what, "FILL") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 63, &u[1]) && eng_uint(argv[5], 3, &u[2])) {
        cmd = (edit_cmd_t){.type = CMD_SET_FILL, .a = u[0], .b = u[1], .v = (uint16_t)u[2]};
    } else if (argc == 7 && strcasecmp(what, "LOCK") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 63, &u[1]) && eng_uint(argv[5], FM1_STATE_P_COUNT - 1u, &u[2]) &&
               seq_int(argv[6], -8192, 8191, &s)) {
        cmd = (edit_cmd_t){.type = CMD_LOCK_SET, .a = u[0], .b = u[1], .n = u[2], .v = (uint16_t)(int16_t)s};
    } else if (argc == 6 && strcasecmp(what, "LOCKDEL") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 63, &u[1]) && eng_uint(argv[5], FM1_STATE_P_COUNT - 1u, &u[2])) {
        cmd = (edit_cmd_t){.type = CMD_LOCK_DEL, .a = u[0], .b = u[1], .n = u[2]};
    } else if (argc == 4 && strcasecmp(what, "LOCKFOCUS") == 0 && eng_uint(argv[3], 1, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_LOCK_FOCUS, .a = u[0]};
    } else if (argc == 4 && strcasecmp(what, "FILLSTEP") == 0 && eng_uint(argv[3], 3, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_FILL_STEP, .v = (uint16_t)u[0]};
    } else if (argc == 4 && strcasecmp(what, "MODE") == 0 && eng_uint(argv[3], 2, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_SEQ_STORE, .a = u[0]};
    } else if (argc == 4 && strcasecmp(what, "SEND") == 0 && eng_uint(argv[3], APP_STATE_SEQ_SEND_ALL, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_SEQ_SEND, .a = u[0]};
    } else if (argc == 3 && strcasecmp(what, "PLAY") == 0) {
        cmd.type = CMD_PLAY;
    } else if (argc == 3 && strcasecmp(what, "STOP") == 0) {
        cmd.type = CMD_STOP;
    } else if (argc == 4 && strcasecmp(what, "PLAYBUTTON") == 0 && eng_uint(argv[3], 1, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_PLAY_BUTTON, .a = u[0]};
    } else if ((argc == 5 || argc == 6) && strcasecmp(what, "PATTERN") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], (uint32_t)SEQ_PATTERN_REDO, &u[1]) &&
               (argc == 5 ? u[1] >= (uint32_t)SEQ_PATTERN_UNDO : seq_int(argv[5], -32768, 32767, &s))) {
        /* op = sloop_pattern_op_t：0 ROTATE / 1 LENGTH / 2 TRANSPOSE / 3 CLEAR / 4 UNDO / 5 REDO（Sequencer 第二行的同一命令）；
         * UNDO / REDO 没有 arg（argc == 5），其余必须给 */
        if (argc == 5) s = 0; /* UNDO / REDO 没有 arg */
        cmd = (edit_cmd_t){.type = CMD_PATTERN, .a = u[0], .b = u[1], .v = (uint16_t)(int16_t)s};
    } else if (argc == 5 && strcasecmp(what, "SECTION") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 3, &u[1])) {
        /* op：0 STORE / 1 LOAD / 2 ERASE / 3 REQUEST（edit_cmd_type_t 的 CMD_SECTION_* 序）；slot = A..D */
        static const edit_cmd_type_t k_section[4] = {CMD_SECTION_STORE, CMD_SECTION_LOAD, CMD_SECTION_ERASE,
                                                     CMD_SECTION_REQUEST};
        cmd = (edit_cmd_t){.type = k_section[u[0]], .a = u[1]};
    } else if (argc == 4 && strcasecmp(what, "CHAIN") == 0 && strcasecmp(argv[3], "CANCEL") == 0) {
        cmd.type = CMD_CHAIN_CANCEL;
    } else if (argc == 5 && strcasecmp(what, "CHAIN") == 0 && strcasecmp(argv[3], "BEGIN") == 0 &&
               eng_uint(argv[4], 3, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_CHAIN_BEGIN, .a = u[0]};
    } else if (argc >= 4 && argc <= 11 && strcasecmp(what, "CHAIN") == 0 && strcasecmp(argv[3], "COMMIT") == 0) {
        /* 1..8 个 section；不带 section（argc == 4）= n 0：清 chain、保留已排队的 section */
        static uint8_t chain[8]; /* state_apply 返回后不再被引用；静态免占 REPL 栈 */
        for (int i = 4; i < argc; i++) {
            if (!eng_uint(argv[i], 3, &u[i - 4])) return seq_apply_usage();
            chain[i - 4] = (uint8_t)u[i - 4];
        }
        cmd = (edit_cmd_t){.type = CMD_CHAIN_COMMIT, .p = chain, .n = (uint32_t)(argc - 4)};
    } else if (argc == 4 && strcasecmp(what, "SONGMODE") == 0 && eng_uint(argv[3], 1, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_SONG_MODE, .a = u[0]};
    } else if (argc == 3 && strcasecmp(what, "SONGREC") == 0) {
        cmd.type = CMD_SONG_REC;
    } else if (argc == 3 && strcasecmp(what, "RECTOGGLE") == 0) {
        cmd.type = CMD_REC_TOGGLE;
    } else if (argc == 5 && strcasecmp(what, "FILLCTRL") == 0 && eng_uint(argv[3], 1, &u[0]) &&
               eng_uint(argv[4], 1, &u[1])) {
        cmd = (edit_cmd_t){.type = CMD_FILL_CONTROL, .a = u[0], .b = u[1]};
    } else if (argc == 5 && strcasecmp(what, "FX") == 0 && eng_uint(argv[3], SLOOP_LIVE_NFX - 1u, &u[0]) &&
               eng_uint(argv[4], 1, &u[1])) {
        /* 5D-2 Task 3：Live 页的 27 个 punch 垫（LIVE op 3）——LOCAL 走 midi_fx 的同一路径 */
        cmd = (edit_cmd_t){.type = CMD_LIVE_FX, .a = u[0], .v = (uint16_t)u[1]};
    } else if (argc == 4 && strcasecmp(what, "THROW") == 0 && eng_uint(argv[3], 3, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_LIVE_THROW, .a = u[0]};
    } else if (argc == 4 && strcasecmp(what, "MASTER") == 0 && eng_uint(argv[3], 127, &u[0])) {
        cmd = (edit_cmd_t){.type = CMD_MASTER, .a = u[0]};
    } else if (argc == 7 && strcasecmp(what, "ROLL") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 127, &u[1]) && eng_uint(argv[5], 3, &u[2]) && eng_uint(argv[6], 1, &u[3])) {
        /* LIVE op 6（无 UI）：track / 音高（鼓轨 = lane）/ level / down */
        cmd = (edit_cmd_t){.type = CMD_LIVE_ROLL, .a = u[0], .b = u[1], .v = (uint16_t)u[2], .n = u[3]};
    } else if (argc == 6 && strcasecmp(what, "LIVEERASE") == 0 && eng_uint(argv[3], 3, &u[0]) &&
               eng_uint(argv[4], 127, &u[1]) && eng_uint(argv[5], 1, &u[2])) {
        /* LIVE op 7（无 UI）：ERASE 已被 CMD_ERASE_NOTE 占用，这里叫 LIVEERASE */
        cmd = (edit_cmd_t){.type = CMD_LIVE_ERASE, .a = u[0], .b = u[1], .n = u[2]};
    } else if (argc == 5 && strcasecmp(what, "DRUMTUNE") == 0 && eng_uint(argv[3], 15, &u[0]) &&
               eng_uint(argv[4], 15, &u[1])) {
        /* LIVE op 12 的 TUNE 半边（值 = TUNE + 8） */
        cmd = (edit_cmd_t){.type = CMD_DRUM_TUNE, .a = u[0], .v = (uint16_t)u[1]};
    } else if (argc == 5 && strcasecmp(what, "DRUMDECAY") == 0 && eng_uint(argv[3], 15, &u[0]) &&
               eng_uint(argv[4], 7, &u[1])) {
        /* LIVE op 12 的 DECAY 半边（值 = DECAY + 4） */
        cmd = (edit_cmd_t){.type = CMD_DRUM_DECAY, .a = u[0], .v = (uint16_t)u[1]};
    } else if ((argc == 13 || argc == 15) && strcasecmp(what, "STEPWRITE") == 0 && eng_uint(argv[3], 2, &u[0]) &&
               eng_uint(argv[4], 63, &u[1]) && eng_uint(argv[5], 4, &u[2]) && eng_uint(argv[6], 127, &u[3]) &&
               eng_uint(argv[7], 127, &u[4]) && eng_uint(argv[8], 127, &u[5]) && eng_uint(argv[9], 127, &u[6]) &&
               eng_uint(argv[10], 2, &u[7]) && eng_uint(argv[11], 3, &u[8]) && eng_uint(argv[12], 127, &u[9]) &&
               (argc == 13 || (eng_uint(argv[13], 255, &u[10]) && eng_uint(argv[14], 255, &u[11])))) {
        /* 末尾两个可选参数 lvl / rat（5D-1b Task 6b）：每音符 2bit 打包（槽 k 在位 2k..2k+1，与 `FM1 STEPDUMP`
         * 合成轨步的 lvl= / rat= 同值）；不给 = 0。 */
        stepw = (sloop_step_batch_t){
            .idx = (uint8_t)u[1],
            .step = {.n = (uint8_t)u[2],
                     .note = {(uint8_t)u[3], (uint8_t)u[4], (uint8_t)u[5], (uint8_t)u[6]},
                     .time = (uint8_t)u[7],
                     .flags = (uint8_t)u[8],
                     .vel = (uint8_t)u[9],
                     .lvl = (uint8_t)(argc == 15 ? u[10] : 0u),
                     .rat = (uint8_t)(argc == 15 ? u[11] : 0u)}};
        cmd = (edit_cmd_t){.type = CMD_STEP_WRITE, .a = u[0], .n = 1, .p = &stepw};
    } else {
        return seq_apply_usage();
    }
    const bool applied = state_apply(&cmd);
    for (size_t i = 0; i < sizeof name - 1u && what[i] != '\0'; i++) {
        name[i] = (char)(what[i] >= 'a' && what[i] <= 'z' ? what[i] - 'a' + 'A' : what[i]);
        name[i + 1u] = '\0';
    }
    printf("SEQ APPLY %s applied=%d seq=%u mode=%s late=%d drafts=0x%02X\n", name, applied ? 1 : 0,
           (unsigned)state_read_seq_status(), state_mode() == APP_MODE_LOCAL ? "local" : "companion",
           sloop_ui_seq_late() ? 1 : 0, (unsigned)sloop_ui_seq_drafts());
    return applied ? 0 : 1;
}

/* PAT 的名字 token 解析在文件后半（PAT 命令段）；SEQ PATTERN SAVE 先用到，前置声明。 */
static bool pat_name_arg(const char *arg, char out[SLOOP_PATTERN_NAME_MAX + 1]);

static int seq_command(int argc, char **argv)
{
    if (argc >= 3 && strcasecmp(argv[1], "APPLY") == 0) return seq_apply_command(argc, argv);
    /* 5E-5 Task 25：卷帘第二行 SAVE 的 console 对应口径（与页面同一 `sloop_ui_pattern_save`）。 */
    if (argc == 5 && strcasecmp(argv[1], "PATTERN") == 0 && strcasecmp(argv[2], "SAVE") == 0) {
        uint32_t track;
        char name[SLOOP_PATTERN_NAME_MAX + 1];
        if (!eng_uint(argv[4], APP_STATE_TRACKS - 1u, &track) || !pat_name_arg(argv[3], name))
            return seq_err_print(ESP_ERR_INVALID_ARG);
        const uint8_t kind = track == APP_STATE_TRACKS - 1u ? SLOOP_PATTERN_KIND_DRUM
                                                            : SLOOP_PATTERN_KIND_PIANO;
        char status[16] = "";
        const bool ok = sloop_ui_pattern_save(kind, name, (uint8_t)track, status, sizeof status);
        printf("SEQ PATTERN SAVE track=%u \"%s\" status=\"%s\"\n", (unsigned)track, name,
               status[0] ? status : "error");
        return ok ? 0 : 1;
    }
    if (argc == 2 && strcasecmp(argv[1], "NOTES") == 0) {
        /* SEQ NOTES：选中**合成轨**的卷帘音符表（5D-1b Task 4）——view 步读口 + seq_notes_decode，与 Sequencer 页
         * 绘制同一模型：`SEQ NOTES n=<k> (start,len,pitch) …`（start 0 起、len 步数、MIDI 音高，按步序 / 槽序）。
         * 鼓轨或步数据不可读 ⇒ unavailable（只读诊断，不写任何状态）。 */
        static EXT_RAM_BSS_ATTR sloop_ui_note_t notes[SLOOP_UI_NOTE_MAX]; /* 768B：静态在 PSRAM，不占 REPL 栈 */
        const int n = sloop_ui_seq_notes(notes, SLOOP_UI_NOTE_MAX);
        if (n < 0) {
            printf("SEQ NOTES unavailable\n");
            return 1;
        }
        printf("SEQ NOTES n=%d", n);
        for (int i = 0; i < n && i < SLOOP_UI_NOTE_MAX; i++) {
            printf(" (%u,%u,%u)", (unsigned)notes[i].start, (unsigned)notes[i].len, (unsigned)notes[i].pitch);
        }
        printf("\n");
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "DSTEP") == 0) {
        uint32_t step;
        if (argc == 2) {
            for (step = 0; step < 64u; step++) seq_dstep_print(step);
            return 0;
        }
        if (argc == 3 && eng_uint(argv[2], 63, &step)) {
            seq_dstep_print(step);
            return 0;
        }
        return seq_err_print(ESP_ERR_INVALID_ARG);
    }
    if (argc == 5 && strcasecmp(argv[1], "MICRO") == 0) {
        uint32_t track, step;
        int32_t value;
        if (!eng_uint(argv[2], 3, &track) || !eng_uint(argv[3], 63, &step) ||
            !seq_int(argv[4], -32, 31, &value))
            return seq_err_print(ESP_ERR_INVALID_ARG);
        esp_err_t ret = sloop_seq_set_micro(track, step, (int8_t)value);
        if (ret != ESP_OK) return seq_err_print(ret);
        printf("SEQ MICRO track=%u step=%u value=%ld OK\n", (unsigned)track, (unsigned)step, (long)value);
        return 0;
    }
    if (argc == 5 && strcasecmp(argv[1], "FILL") == 0) {
        uint32_t track, step, value;
        if (!eng_uint(argv[2], 3, &track) || !eng_uint(argv[3], 63, &step) ||
            !eng_uint(argv[4], 3, &value))
            return seq_err_print(ESP_ERR_INVALID_ARG);
        esp_err_t ret = sloop_seq_set_fill(track, step, (uint8_t)value);
        if (ret != ESP_OK) return seq_err_print(ret);
        printf("SEQ FILL track=%u step=%u value=%u OK\n", (unsigned)track, (unsigned)step, (unsigned)value);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[1], "EDIT") == 0) {
        sloop_step_edit_t cmd = {0};
        const char *op = argv[2];
        if (strcasecmp(op, "SPAN") == 0)
            cmd.op = SEQ_STEP_SPAN;
        else if (strcasecmp(op, "DEL") == 0)
            cmd.op = SEQ_STEP_NOTE_DEL;
        else if (strcasecmp(op, "MOVE") == 0)
            cmd.op = SEQ_STEP_NOTE_MOVE;
        else if (strcasecmp(op, "COPY") == 0)
            cmd.op = SEQ_STEP_NOTE_COPY;
        else if (strcasecmp(op, "LVL") == 0)
            cmd.op = SEQ_STEP_LVL;
        else if (strcasecmp(op, "RAT") == 0)
            cmd.op = SEQ_STEP_RAT;
        else if (strcasecmp(op, "SLIDE") == 0)
            cmd.op = SEQ_STEP_SLIDE;
        else if (strcasecmp(op, "CLEAR") == 0)
            cmd.op = SEQ_STEP_CLEAR;
        else
            return seq_err_print(ESP_ERR_INVALID_ARG);
        uint32_t track, step, a, b;
        if (argc < 5 || !eng_uint(argv[3], 3, &track) || !eng_uint(argv[4], 63, &step))
            return seq_err_print(ESP_ERR_INVALID_ARG);
        cmd.track = (uint8_t)track;
        cmd.step = (uint8_t)step;
        switch (cmd.op) {
        case SEQ_STEP_SPAN:
            if (argc != 6 || !eng_uint(argv[5], 64, &a) || a == 0)
                return seq_err_print(ESP_ERR_INVALID_ARG);
            cmd.value = (int16_t)a;
            break;
        case SEQ_STEP_NOTE_DEL:
            if (argc != 6 || !eng_uint(argv[5], 3, &a))
                return seq_err_print(ESP_ERR_INVALID_ARG);
            cmd.index = (uint8_t)a;
            break;
        case SEQ_STEP_NOTE_MOVE:
        case SEQ_STEP_NOTE_COPY:
            if (argc != 6 || !eng_uint(argv[5], 63, &a))
                return seq_err_print(ESP_ERR_INVALID_ARG);
            cmd.target = (uint8_t)a;
            break;
        case SEQ_STEP_LVL:
        case SEQ_STEP_RAT:
            if (argc != 7 || !eng_uint(argv[5], 3, &a) || !eng_uint(argv[6], 3, &b))
                return seq_err_print(ESP_ERR_INVALID_ARG);
            cmd.index = (uint8_t)a;
            cmd.value = (int16_t)b;
            break;
        case SEQ_STEP_SLIDE:
            if (argc != 6 || !eng_uint(argv[5], 1, &a))
                return seq_err_print(ESP_ERR_INVALID_ARG);
            cmd.value = (int16_t)a;
            break;
        case SEQ_STEP_CLEAR:
            if (argc != 5) return seq_err_print(ESP_ERR_INVALID_ARG);
            break;
        default:
            return seq_err_print(ESP_ERR_INVALID_ARG);
        }
        esp_err_t ret = sloop_seq_step_edit(&cmd);
        if (ret != ESP_OK) return seq_err_print(ret);
        printf("SEQ EDIT %s track=%u step=%u OK\n", op, (unsigned)track, (unsigned)step);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[1], "PATTERN") == 0) {
        sloop_pattern_op_t op;
        int need_arg;
        if (strcasecmp(argv[2], "ROTATE") == 0)
            op = SEQ_PATTERN_ROTATE, need_arg = 1;
        else if (strcasecmp(argv[2], "LENGTH") == 0)
            op = SEQ_PATTERN_LENGTH, need_arg = 1;
        else if (strcasecmp(argv[2], "TRANSPOSE") == 0)
            op = SEQ_PATTERN_TRANSPOSE, need_arg = 1;
        else if (strcasecmp(argv[2], "CLEAR") == 0)
            op = SEQ_PATTERN_CLEAR, need_arg = 0;
        else if (strcasecmp(argv[2], "UNDO") == 0)
            op = SEQ_PATTERN_UNDO, need_arg = 0;
        else if (strcasecmp(argv[2], "REDO") == 0)
            op = SEQ_PATTERN_REDO, need_arg = 0;
        else
            return seq_err_print(ESP_ERR_INVALID_ARG);
        uint32_t track;
        int32_t arg = 0;
        if (argc != (need_arg ? 5 : 4) || !eng_uint(argv[3], 3, &track) ||
            (need_arg && !seq_int(argv[4], -32768, 32767, &arg)))
            return seq_err_print(ESP_ERR_INVALID_ARG);
        esp_err_t ret = sloop_seq_pattern(track, op, arg);
        if (ret != ESP_OK) return seq_err_print(ret);
        printf("SEQ PATTERN %s track=%u arg=%ld OK\n", argv[2], (unsigned)track, (long)arg);
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "LOCK") == 0) {
        if (argc == 4 && strcasecmp(argv[2], "LIST") == 0) {
            uint32_t track;
            if (!eng_uint(argv[3], 3, &track)) return seq_err_print(ESP_ERR_INVALID_ARG);
            sloop_lock_t locks[24];
            uint32_t n = sloop_seq_lock_list(track, locks, 24);
            for (uint32_t i = 0; i < n; i++)
                printf("SEQ LOCK step=%u param=%u value=%d\n", locks[i].step, locks[i].param, locks[i].value);
            printf("SEQ LOCK LIST track=%u count=%u\n", (unsigned)track, (unsigned)n);
            return 0;
        }
        uint32_t track, step, param;
        if (argc == 7 && strcasecmp(argv[2], "SET") == 0) {
            int32_t value;
            if (!eng_uint(argv[3], 3, &track) || !eng_uint(argv[4], 63, &step) ||
                !eng_uint(argv[5], SLOOP_CORE_P_COUNT - 1u, &param) ||
                !seq_int(argv[6], -32768, 32767, &value))
                return seq_err_print(ESP_ERR_INVALID_ARG);
            esp_err_t ret = sloop_seq_lock_set(track, step, param, (int16_t)value);
            if (ret != ESP_OK) return seq_err_print(ret);
            printf("SEQ LOCK SET track=%u step=%u param=%u value=%ld OK\n",
                   (unsigned)track, (unsigned)step, (unsigned)param, (long)value);
            return 0;
        }
        if (argc == 6 && strcasecmp(argv[2], "DEL") == 0) {
            if (!eng_uint(argv[3], 3, &track) || !eng_uint(argv[4], 63, &step) ||
                !eng_uint(argv[5], SLOOP_CORE_P_COUNT, &param))
                return seq_err_print(ESP_ERR_INVALID_ARG);
            esp_err_t ret = sloop_seq_lock_del(track, step, param);
            if (ret != ESP_OK) return seq_err_print(ret);
            printf("SEQ LOCK DEL track=%u step=%u param=%u OK\n", (unsigned)track, (unsigned)step, (unsigned)param);
            return 0;
        }
    }
    if (argc >= 2 && strcasecmp(argv[1], "REC") == 0) {
        if (argc == 2) {
            seq_rec_print();
            return 0;
        }
        if (argc == 3 && strcasecmp(argv[2], "TOGGLE") == 0) {
            esp_err_t ret = sloop_seq_rec_toggle();
            if (ret != ESP_OK) return seq_err_print(ret);
            seq_rec_print();
            return 0;
        }
        if (argc == 6 && strcasecmp(argv[2], "CONFIG") == 0) {
            uint32_t q, t, c;
            if (!eng_uint(argv[3], 1, &q) || !eng_uint(argv[4], 1, &t) || !eng_uint(argv[5], 1, &c))
                return seq_err_print(ESP_ERR_INVALID_ARG);
            const edit_cmd_t cmd = {.type = CMD_REC_CONFIG, .a = q, .b = t, .v = c};
            state_apply(&cmd); /* 与 UI 同路径：成功后置 settings dirty（P4-E） */
            app_state_t st;
            state_get_copy(&st);
            if (st.seq_status != SEQ_STATUS_OK) {
                return seq_err_print(st.seq_status == SEQ_STATUS_FROZEN ? ESP_ERR_INVALID_STATE
                                                                      : ESP_ERR_INVALID_ARG);
            }
            seq_rec_print();
            return 0;
        }
        if (argc == 5 && strcasecmp(argv[2], "FILL") == 0 && strcasecmp(argv[3], "HOLD") == 0) {
            uint32_t held;
            if (!eng_uint(argv[4], 1, &held)) return seq_err_print(ESP_ERR_INVALID_ARG);
            esp_err_t ret = sloop_seq_fill_control(held != 0u, false);
            if (ret != ESP_OK) return seq_err_print(ret);
            printf("SEQ REC FILL HOLD %u OK\n", (unsigned)held);
            return 0;
        }
        if (argc == 4 && strcasecmp(argv[2], "FILL") == 0 && strcasecmp(argv[3], "NEXT") == 0) {
            /* 脉冲：只翻转下一小节待命，不读不写 held（上游两个独立变量） */
            esp_err_t ret = sloop_seq_fill_control(false, true);
            if (ret != ESP_OK) return seq_err_print(ret);
            printf("SEQ REC FILL NEXT OK\n");
            return 0;
        }
        if (argc == 4 && strcasecmp(argv[2], "BUTTON") == 0) {
            uint32_t down;
            if (!eng_uint(argv[3], 1, &down)) return seq_err_print(ESP_ERR_INVALID_ARG);
            esp_err_t ret = sloop_seq_play_button(down != 0u);
            if (ret != ESP_OK) return seq_err_print(ret);
            printf("SEQ REC BUTTON down=%u OK\n", (unsigned)down);
            return 0;
        }
        return seq_err_print(ESP_ERR_INVALID_ARG);
    }
    if ((argc == 3 || argc == 4) && strcasecmp(argv[1], "HIT") == 0) {
        uint32_t lane, vel = 100;
        if (!eng_uint(argv[2], 15, &lane) || (argc == 4 && !eng_uint(argv[3], 127, &vel)))
            return seq_err_print(ESP_ERR_INVALID_ARG);
        esp_err_t ret = sloop_seq_drum_hit(lane, vel);
        if (ret != ESP_OK) return seq_err_print(ret);
        printf("SEQ HIT lane=%u velocity=%u OK\n", (unsigned)lane, (unsigned)vel);
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "SECTION") == 0) {
        if (argc == 2) {
            seq_section_print();
            return 0;
        }
        uint32_t slot;
        if (argc != 4 || !seq_scene_arg(argv[2], &slot)) return seq_err_print(ESP_ERR_INVALID_ARG);
        const char *act = NULL;
        esp_err_t ret;
        if (strcasecmp(argv[3], "store") == 0) {
            act = "STORE";
            ret = sloop_seq_section(slot, true, false);
        } else if (strcasecmp(argv[3], "load") == 0) {
            act = "LOAD";
            ret = sloop_seq_section(slot, false, false);
        } else if (strcasecmp(argv[3], "erase") == 0) {
            act = "ERASE";
            ret = sloop_seq_section(slot, false, true);
        } else if (strcasecmp(argv[3], "request") == 0) {
            act = "REQUEST";
            ret = sloop_seq_section_request(slot);
        } else {
            return seq_err_print(ESP_ERR_INVALID_ARG);
        }
        if (ret != ESP_OK) return seq_song_err(ret);
        char name[2];
        printf("SEQ SECTION %s %s OK\n", seq_scene_name((uint8_t)slot, name), act);
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "CHAIN") == 0) {
        if (argc == 2) {
            seq_chain_print();
            return 0;
        }
        if (argc > 10) return seq_err_print(ESP_ERR_INVALID_ARG); /* 1..8 个 scene */
        uint8_t scenes[8];
        uint32_t n = (uint32_t)argc - 2u;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t scene;
            if (!seq_scene_arg(argv[2 + i], &scene)) return seq_err_print(ESP_ERR_INVALID_ARG);
            scenes[i] = (uint8_t)scene;
        }
        esp_err_t ret = sloop_seq_chain_begin(scenes[0]);
        if (ret == ESP_OK && n >= 2u) ret = sloop_seq_chain_commit(scenes, n);
        if (ret != ESP_OK) return seq_song_err(ret);
        seq_chain_print();
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "SONG") == 0) {
        if (argc == 2) {
            seq_song_print();
            return 0;
        }
        if (argc == 3 && strcasecmp(argv[2], "REC") == 0) {
            esp_err_t ret = sloop_seq_song_rec();
            if (ret != ESP_OK) return seq_song_err(ret);
            seq_srec_print();
            return 0;
        }
        if (argc == 4 && strcasecmp(argv[2], "MODE") == 0) {
            bool enabled;
            if (strcasecmp(argv[3], "song") == 0 || strcmp(argv[3], "1") == 0)
                enabled = true;
            else if (strcasecmp(argv[3], "loop") == 0 || strcmp(argv[3], "0") == 0)
                enabled = false;
            else
                return seq_err_print(ESP_ERR_INVALID_ARG);
            esp_err_t ret = sloop_seq_song_mode(enabled);
            if (ret != ESP_OK) return seq_song_err(ret);
            printf("SEQ SONG mode=%s\n", enabled ? "song" : "loop");
            return 0;
        }
        return seq_err_print(ESP_ERR_INVALID_ARG);
    }
    if (argc >= 2 && strcasecmp(argv[1], "SREC") == 0) {
        if (argc == 2) {
            seq_srec_print();
            return 0;
        }
        if (argc == 3 && strcasecmp(argv[2], "TOGGLE") == 0) {
            esp_err_t ret = sloop_seq_song_rec();
            if (ret != ESP_OK) return seq_song_err(ret);
            seq_srec_print();
            return 0;
        }
        return seq_err_print(ESP_ERR_INVALID_ARG);
    }
    printf("用法: SEQ APPLY <TOGGLE|ERASE|STEPEDIT|DSTEP|MICRO|FILL|LOCK|LOCKDEL|LOCKFOCUS|FILLSTEP|MODE|SEND|PLAY|STOP|"
           "PLAYBUTTON|PATTERN|SECTION|CHAIN|SONGMODE|SONGREC|RECTOGGLE|FILLCTRL|STEPWRITE> …（经状态层；详见 SEQ APPLY） | "
           "SEQ DSTEP [step=0..63] | SEQ NOTES（选中合成轨的卷帘音符表） | SEQ MICRO <track=0..3> <step=0..63> <v=-32..31> | "
           "SEQ FILL <track=0..3> <step=0..63> <v=0..3> | SEQ LOCK LIST <track=0..3> | "
           "SEQ LOCK SET <track> <step> <param=0..%u> <value> | "
           "SEQ LOCK DEL <track> <step> <param=0..%u；%u=整步清除> | "
           "SEQ EDIT <SPAN|DEL|MOVE|COPY|LVL|RAT|SLIDE|CLEAR> <track> <step> [index|target|value] | "
           "SEQ PATTERN <ROTATE|LENGTH|TRANSPOSE> <track> <arg> | "
           "SEQ PATTERN <CLEAR|UNDO|REDO> <track> | "
           "SEQ PATTERN SAVE \"<name>\" <track> | "
           "SEQ REC [TOGGLE | CONFIG <quant 0|1> <tempo 0|1> <count 0|1> | "
           "FILL HOLD <0|1> | FILL NEXT | BUTTON <0|1>] | "
           "SEQ HIT <lane=0..15> [velocity=1..127；0=松开] | "
           "SEQ SECTION [<A-D|0..3> STORE|LOAD|ERASE|REQUEST] | "
           "SEQ CHAIN [<A-D|0..3>…] | "
           "SEQ SONG [MODE <song|loop>|REC] | SEQ SREC [TOGGLE]\n",
           (unsigned)SLOOP_CORE_P_COUNT - 1u, (unsigned)SLOOP_CORE_P_COUNT, (unsigned)SLOOP_CORE_P_COUNT);
    return 1;
}

/* ---------------------------------- P4-D Task 7: SMP / DSYN / FM6P ---
 * console 是诊断执行器（与 STORE/SEQ 同口径）：采样槽的写入口是存储层
 * `sloop_store_sample_*`（上传会话只存在于 console），DSYN/FM6P 的编辑与采样擦除走
 * 状态层命令（CMD_DSYN_SET/LOAD_KIT/STORE/AUDITION、CMD_FM6_SET、CMD_SAMPLE_ERASE，
 * 与 UI 页面同一条路径）；只读投影直查 core/store（STATE SNAP 与页面读同一投影）。
 *
 * SMP 上传（scripts/sample_upload.py 的对端）两个 console 侧细节：
 *   - 存储 API 的 write 要求 off 256 对齐、n ≤ 256，而 console 一行只有 ≤120B ⇒ DATA
 *     先攒进 256B 块，满块（以及 END 时的余量）才调 sloop_store_sample_write；任何一次
 *     flush 失败都结束会话（清块与偏移，重试必须重新 BEGIN——否则偏移不再 256 对齐）；
 *   - END 的 ESP_ERR_INVALID_ARG 同时表示 header 与 zone 非法，console 只镜像 header 的
 *     前 32 字节（magic/version/nz/data_len）把令牌分派成 header 或 zones——校验本身
 *     仍只在 adapter（不在这里重复 zone 判据）。
 * 错误令牌：SMP ERR <no_storage|playing|frozen|size|header|crc|zones|flash|state>；
 * DSYN/FM6P ERR <invalid|locked|frozen|playing|error>（synth_status 的投影）。 */
#define SMP_HDR_MAGIC   0x504D5346u /* 上游 eng_sample.c 的 SMP_USER_MAGIC（"FSMP"） */
#define SMP_HDR_LEN     480u        /* smp_user_hdr_t（32 + 16×28） */
#define SMP_HDR_FIXED   32u         /* magic/version/nz/name/data_len/crc 段 */
#define SMP_LINE_MAX    240u        /* console 一行 hex 字符上限（= 120B） */
#define SMP_LINE_BUF    (SMP_LINE_MAX / 2u)
#define SMP_BLOCK       256u        /* sloop_store_sample_write 的 off 对齐粒度 */
#define SMP_UNUSED      ((uint8_t)SLOOP_STORE_SAMPLES)
/* op 6（全局块）末尾 SLOOP_FM6_NAME_FIELDS 项 = 名字的 10 个字节：29 - 10 = 19。 */
#define FM6P_NAME_FIELD0 (SLOOP_FM6_GLOBAL_FIELDS - SLOOP_FM6_NAME_FIELDS)

static uint8_t s_smp_open_slot = SMP_UNUSED; /* console 侧会话标记（与 adapter 的 open slot 同值） */
static uint8_t s_smp_fixed[SMP_HDR_FIXED];   /* header 前 32 字节镜像（只为分派错误令牌） */
static uint32_t s_smp_hdr_seen;              /* 已交给 hdr_append 的字节数 */
static uint8_t s_smp_blk[SMP_BLOCK];         /* 攒块（write 的 off 必须 256 对齐） */
static uint32_t s_smp_blk_n;
static uint32_t s_smp_blk_off;
static uint32_t s_smp_expect;                /* 下一块的槽内绝对偏移（连续上传） */

static void smp_session_reset(uint8_t slot)
{
    s_smp_open_slot = slot;
    s_smp_hdr_seen = 0;
    s_smp_blk_n = 0;
    s_smp_blk_off = SLOOP_STORE_SAMPLE_DATA;
    s_smp_expect = SLOOP_STORE_SAMPLE_DATA;
}

static bool store_playing_now(void)
{
    sloop_core_snapshot_t snap;
    sloop_core_read(&snap);
    return snap.playing;
}

/* END 的 INVALID_ARG：header 长度不是恰好 480B、或固定段坏了 = header；固定段合法但
 * adapter 仍拒绝 = zones（zone 判据只在 adapter，不在这里重复）。 */
static const char *smp_end_token(void)
{
    uint32_t magic = 0, data_len = 0;
    uint16_t version = 0;
    if (s_smp_hdr_seen != SMP_HDR_LEN) return "header";
    memcpy(&magic, s_smp_fixed, sizeof magic);
    memcpy(&version, s_smp_fixed + 4, sizeof version);
    memcpy(&data_len, s_smp_fixed + 16, sizeof data_len);
    if (magic != SMP_HDR_MAGIC || version != 1u || s_smp_fixed[6] == 0u || s_smp_fixed[6] > 16u ||
        data_len > SLOOP_STORE_SAMPLE_SIZE - SLOOP_STORE_SAMPLE_DATA)
        return "header";
    return "zones";
}

static int smp_err(esp_err_t err, bool end)
{
    const char *token;
    switch (err) {
    case ESP_ERR_INVALID_STATE:
        if (!sloop_store_ready()) token = "no_storage";
        else if (sloop_seq_frozen()) token = "frozen";
        else if (store_playing_now()) token = "playing";
        else token = "state"; /* 没有对应的 open slot（未 BEGIN / 槽号不符 / 偏移不连续） */
        break;
    case ESP_ERR_INVALID_SIZE: token = "size"; break;
    case ESP_ERR_INVALID_CRC: token = "crc"; break;
    case ESP_ERR_NOT_FINISHED: token = "flash"; break;
    case ESP_ERR_INVALID_ARG: token = end ? smp_end_token() : "state"; break;
    default: token = "state"; break;
    }
    printf("SMP ERR %s\n", token);
    return 1;
}

static bool smp_uint32(const char *text, uint32_t *value)
{
    char *end = NULL;
    unsigned long parsed = strtoul(text, &end, 0);
    if (end == text || *end != '\0' || parsed > 0xFFFFFFFFul) return false;
    *value = (uint32_t)parsed;
    return true;
}

static bool smp_hex_decode(const char *hex, uint8_t *buf, uint32_t cap, uint32_t *n)
{
    size_t len = strlen(hex);
    if (len == 0 || (len & 1u) != 0u || len / 2u > cap) return false;
    for (size_t i = 0; i < len; i += 2u) {
        int hi = store_hex_nibble(hex[i]), lo = store_hex_nibble(hex[i + 1u]);
        if (hi < 0 || lo < 0) return false;
        buf[i / 2u] = (uint8_t)((hi << 4) | lo);
    }
    *n = (uint32_t)(len / 2u);
    return true;
}

/* 攒满 256B（或 END 的余量）才真正写 flash：API 要求 off 256 对齐。 */
static esp_err_t smp_block_flush(uint8_t slot)
{
    if (s_smp_blk_n == 0) return ESP_OK;
    esp_err_t err = sloop_store_sample_write(slot, s_smp_blk_off, s_smp_blk, s_smp_blk_n);
    if (err == ESP_OK) s_smp_blk_n = 0;
    return err;
}

/* 每槽一行；`sloop_store_sample_info` 真失败（未就绪/状态异常）与「未使用」分开回显——
 * 前者是 SMP ERR <no_storage|state>，后者才是 EMPTY（读不出槽信息不等于空槽）。 */
static int smp_info_print(void)
{
    for (uint32_t k = 0; k < SLOOP_STORE_SAMPLES; k++) {
        sloop_store_sample_info_t info;
        esp_err_t err = sloop_store_sample_info(k, &info);
        if (err != ESP_OK) return smp_err(err, false);
        if (!info.used)
            printf("SMP %u EMPTY\n", (unsigned)k);
        else
            printf("SMP %u USED name=%s zones=%u kb=%u\n", (unsigned)k, info.name,
                   (unsigned)info.zones, (unsigned)info.data_kb);
    }
    return 0;
}

/* 采样导入 job 的 console 侧泵：state_apply 只入队（状态锁内不做文件 I/O），
 * 这里在 REPL 任务（内部 RAM 栈）里推进 build+write，直到 OK/ERR 或超时。
 * 与 LVGL tick 的 sample_job_pump() 同一函数；两边同时调用时由 job 互斥量去重。 */
static bool smp_job_run(uint32_t timeout_ms)
{
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    for (;;) {
        sample_job_pump();
        if (sample_job_done()) break;
        if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) break;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    sloop_sample_job_stat_t job;
    sample_job_status(&job);
    return job.state == SLOOP_SAMPLE_JOB_OK;
}

static int smp_command(int argc, char **argv)
{
    /* 5E-2 Task 9a：只读 FM-1 的四槽（SMP_INFO）。不 BEGIN/WRITE/END，不碰本地 USR 槽。 */
    if (argc == 3 && strcasecmp(argv[1], "INFO") == 0 && strcasecmp(argv[2], "FM1") == 0) {
        for (uint32_t k = 0; k < (uint32_t)EDP_SMP_SLOTS; k++) {
            sloop_store_sample_info_t info;
            if (!fm1_state_task_smp_info((uint8_t)k, &info)) {
                printf("SMP INFO FM1 ERR link\n");
                return 1;
            }
            if (!info.used)
                printf("SMP FM1 %u EMPTY\n", (unsigned)k);
            else
                printf("SMP FM1 %u USED name=%s zones=%u kb=%u\n", (unsigned)k, info.name,
                       (unsigned)info.zones, (unsigned)info.data_kb);
        }
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "INFO") == 0 && argc == 2) {
        if (!sloop_store_ready()) return smp_err(ESP_ERR_INVALID_STATE, false);
        return smp_info_print();
    }
    if (argc >= 2 && strcasecmp(argv[1], "BEGIN") == 0) {
        uint32_t slot;
        if (argc != 3 || !eng_uint(argv[2], SLOOP_STORE_SAMPLES - 1u, &slot)) {
            printf("用法: SMP BEGIN <slot=0..%u>\n", (unsigned)(SLOOP_STORE_SAMPLES - 1u));
            return 1;
        }
        esp_err_t err = sloop_store_sample_begin(slot);
        /* 失败时 adapter 可能已把 open slot 清掉（BEGIN 的擦除步骤失败），本地也回 UNUSED：
         * 保守地要求重新 BEGIN，而不是把后续 DATA 攒进一个没有 open slot 的会话。 */
        smp_session_reset(err == ESP_OK ? (uint8_t)slot : SMP_UNUSED);
        if (err != ESP_OK) return smp_err(err, false);
        printf("SMP BEGIN slot=%u OK\n", (unsigned)slot);
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "DATA") == 0) {
        uint32_t slot, off, n;
        uint8_t buf[SMP_LINE_BUF];
        if (argc != 5 || !eng_uint(argv[2], SLOOP_STORE_SAMPLES - 1u, &slot) ||
            !smp_uint32(argv[3], &off)) {
            printf("用法: SMP DATA <slot=0..%u> <off≥%u> <hex≤%u>\n",
                   (unsigned)(SLOOP_STORE_SAMPLES - 1u), (unsigned)SLOOP_STORE_SAMPLE_DATA,
                   (unsigned)SMP_LINE_MAX);
            return 1;
        }
        if (!smp_hex_decode(argv[4], buf, sizeof buf, &n)) return smp_err(ESP_ERR_INVALID_SIZE, false);
        /* off < 512（或与上一行不连续）按设计回 state：size 只表示长度/块越界的语法错误，
         * 槽内偏移错位是会话错误（重新 BEGIN 才能对齐）。 */
        if (s_smp_open_slot != slot || off != s_smp_expect) return smp_err(ESP_ERR_INVALID_STATE, false);
        /* 护栏：块只可能因 flush 失败停在 256（那条路径已结束会话），这里再拒一次，
         * 保证 `s_smp_blk[s_smp_blk_n++]` 永远不会写到 256+。 */
        if (s_smp_blk_n >= SMP_BLOCK) return smp_err(ESP_ERR_INVALID_STATE, false);
        for (uint32_t i = 0; i < n; i++) {
            if (s_smp_blk_n == 0) s_smp_blk_off = s_smp_expect + i;
            s_smp_blk[s_smp_blk_n++] = buf[i];
            if (s_smp_blk_n == SMP_BLOCK) {
                esp_err_t err = smp_block_flush((uint8_t)slot);
                if (err != ESP_OK) {
                    /* flush 失败时块里仍是最多 256B 未落盘的数据：结束会话（block 清空、
                     * expect 回 512），重试必须重新 BEGIN——否则下一次写入会从 256+ 越界。 */
                    smp_session_reset(SMP_UNUSED);
                    return smp_err(err, false);
                }
            }
        }
        s_smp_expect += n;
        printf("SMP DATA slot=%u off=%u n=%u OK\n", (unsigned)slot, (unsigned)off, (unsigned)n);
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "HDR") == 0) {
        uint32_t n;
        uint8_t buf[SMP_LINE_BUF];
        if (argc != 3) {
            printf("用法: SMP HDR <hex≤%u>（4 行 × 120B = %uB header）\n", (unsigned)SMP_LINE_MAX,
               (unsigned)SMP_HDR_LEN);
            return 1;
        }
        if (!smp_hex_decode(argv[2], buf, sizeof buf, &n)) return smp_err(ESP_ERR_INVALID_SIZE, false);
        esp_err_t err = sloop_store_sample_hdr_append(buf, n);
        if (err != ESP_OK) return smp_err(err, false);
        uint32_t take = s_smp_hdr_seen < SMP_HDR_FIXED ? SMP_HDR_FIXED - s_smp_hdr_seen : 0u;
        if (take > n) take = n;
        if (take) memcpy(s_smp_fixed + s_smp_hdr_seen, buf, take);
        s_smp_hdr_seen += n;
        printf("SMP HDR n=%u total=%u OK\n", (unsigned)n, (unsigned)s_smp_hdr_seen);
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "END") == 0) {
        uint32_t slot;
        if (argc != 3 || !eng_uint(argv[2], SLOOP_STORE_SAMPLES - 1u, &slot)) {
            printf("用法: SMP END <slot=0..%u>\n", (unsigned)(SLOOP_STORE_SAMPLES - 1u));
            return 1;
        }
        if (s_smp_open_slot != slot) return smp_err(ESP_ERR_INVALID_STATE, false);
        esp_err_t err = smp_block_flush((uint8_t)slot);
        if (err != ESP_OK) {
            smp_session_reset(SMP_UNUSED); /* 同上：余量没落盘，会话结束，重试重新 BEGIN */
            return smp_err(err, false);
        }
        err = sloop_store_sample_end(slot);
        smp_session_reset(SMP_UNUSED);
        if (err != ESP_OK) return smp_err(err, true);
        printf("SMP END slot=%u OK\n", (unsigned)slot);
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "ERASE") == 0) {
        uint32_t slot;
        app_state_t st;
        if (argc != 3 || !eng_uint(argv[2], SLOOP_STORE_SAMPLES - 1u, &slot)) {
            printf("用法: SMP ERASE <slot=0..%u>\n", (unsigned)(SLOOP_STORE_SAMPLES - 1u));
            return 1;
        }
        /* 5E-2 Task 9b：COMPANION 下擦的是 **FM-1** 的槽（SMP_ERASE 请求，不写本地 USR 槽）。
         * 走带中按 Tab5 的安全口径拒绝——设备的 SMP_* 处理器自己不查播放状态（见
         * docs/research/editor-protocol.md §7 注 4），擦写会让音频静音 ~50ms。 */
        if (state_mode() == APP_MODE_COMPANION) {
            fm1_state_t snap;
            uint8_t rc = 0;
            if (fm1_state_task_copy(&snap) && snap.valid && !snap.stale &&
                (snap.live.flags & (EDP_LIVE_F_PLAYING | EDP_LIVE_F_PLAY_ASKED)) != 0) {
                printf("SMP ERR playing\n");
                return 1;
            }
            esp_err_t err = fm1_state_task_smp_erase((uint8_t)slot, &rc);
            if (err == ESP_ERR_NOT_ALLOWED) {
                printf("SMP INFO FM1 ERR link\n");
                return 1;
            }
            if (err == ESP_ERR_INVALID_STATE) {
                printf("SMP ERR busy\n");
                return 1;
            }
            if (err != ESP_OK) {
                printf("SMP ERR timeout\n");
                return 1;
            }
            if (rc != 0) {
                printf("SMP ERR rc=%u\n", (unsigned)rc);
                return 1;
            }
            printf("SMP ERASE slot=%u OK\n", (unsigned)slot);
            return 0;
        }
        /* 与 SAMPLE 页的 ERASE chip 同一条状态层命令（不是直接调存储层）。 */
        edit_cmd_t cmd = {.type = CMD_SAMPLE_ERASE, .a = slot};
        state_apply(&cmd);
        state_get_copy(&st);
        switch (st.synth_status) {
        case APP_SYNTH_STATUS_OK:
            /* 只有擦除真的落地才结束本槽的上传会话：被拒（走带中/冻结）时 adapter 的
             * open slot 仍可重试（END 的 CRC 失败重发路径），console 侧不得抢先清掉。 */
            if (s_smp_open_slot == slot) smp_session_reset(SMP_UNUSED);
            printf("SMP ERASE slot=%u OK\n", (unsigned)slot);
            return 0;
        case APP_SYNTH_STATUS_BLOCKED: return smp_err(ESP_ERR_INVALID_STATE, false);
        case APP_SYNTH_STATUS_FROZEN:
            printf("SMP ERR frozen\n");
            return 1;
        case APP_SYNTH_STATUS_INVALID:
            printf("SMP ERR state\n");
            return 1;
        default:
            printf("SMP ERR %s\n", sloop_store_ready() ? "flash" : "no_storage");
            return 1;
        }
    }
    if (argc >= 2 && strcasecmp(argv[1], "IMPORT") == 0) {
        uint32_t slot;
        app_state_t st;
        if (argc != 4 || !eng_uint(argv[2], SLOOP_STORE_SAMPLES - 1u, &slot)) {
            printf("用法: SMP IMPORT <slot=0..%u> <path>\n",
                   (unsigned)(SLOOP_STORE_SAMPLES - 1u));
            return 1;
        }
        edit_cmd_t cmd = { .type = CMD_SAMPLE_IMPORT, .a = slot, .b = 0u,
                           .p = argv[3], .n = (uint32_t)strlen(argv[3]) };
        (void)state_apply(&cmd);
        state_get_copy(&st);
        switch (st.synth_status) {
        case APP_SYNTH_STATUS_OK: {
            /* 入队成功：在 REPL 任务（内部栈）里推进 build+write，完成后再回 OK。 */
            if (smp_job_run(15000u)) {
                printf("SMP IMPORT slot=%u path=%s OK\n", (unsigned)slot, argv[3]);
                return 0;
            }
            sloop_sample_job_stat_t job;
            sample_job_status(&job);
            if (strcmp(job.msg, "playing") == 0) printf("SMP ERR playing\n");
            else if (strcmp(job.msg, "frozen") == 0) printf("SMP ERR frozen\n");
            else if (strcmp(job.msg, "no_storage") == 0) printf("SMP ERR no_storage\n");
            else printf("SMP ERR import\n");
            return 1;
        }
        case APP_SYNTH_STATUS_BLOCKED:
            printf("SMP ERR playing\n");
            return 1;
        case APP_SYNTH_STATUS_FROZEN:
            printf("SMP ERR frozen\n");
            return 1;
        case APP_SYNTH_STATUS_INVALID:
            printf("SMP ERR state\n");
            return 1;
        default:
            printf("SMP ERR import\n");
            return 1;
        }
    }
    /* 5E-2 Task 10 的 `SMP BUILD <slot> [files|chop]`：把当前源列表组装成槽并写本地
     * USR 槽（与页面 Send 同一入口 sample_job_build_slot；console 任务是内部 RAM 栈，
     * 可直接泵 job）。缺省 files；chop 需要至少一个标记。 */
    if (argc >= 3 && strcasecmp(argv[1], "BUILD") == 0) {
        uint32_t slot = 0;
        uint8_t kind = 0;
        bool bad = !eng_uint(argv[2], SLOOP_STORE_SAMPLES - 1u, &slot);
        if (argc == 4) {
            if (strcasecmp(argv[3], "chop") == 0) kind = 1;
            else if (strcasecmp(argv[3], "files") == 0) kind = 0;
            else bad = true;
        } else if (argc > 4) {
            bad = true;
        }
        if (bad) {
            printf("SMP ERR state\n");
            return 1;
        }
        if (!sample_job_build_slot((uint8_t)slot, kind)) {
            sloop_sample_job_stat_t job;
            sample_job_status(&job);
            printf("SMP BUILD slot=%u kind=%s state=err msg=\"%s\"\n", (unsigned)slot,
                   kind == 1 ? "chop" : "files", job.msg);
            return 1;
        }
        const bool ok = smp_job_run(20000);
        sloop_sample_job_stat_t job;
        sample_job_status(&job);
        printf("SMP BUILD slot=%u kind=%s state=%s msg=\"%s\"\n", (unsigned)slot,
               kind == 1 ? "chop" : "files", ok ? "ok" : "err", job.msg);
        if (!ok) return 1;
        sloop_store_sample_info_t info;
        if (sloop_store_sample_info((uint8_t)slot, &info) == ESP_OK && info.used) {
            printf("SMP BUILD slot=%u zones=%u kb=%u\n", (unsigned)slot, (unsigned)info.zones,
                   (unsigned)info.data_kb);
        }
        return 0;
    }
    if (argc == 2 && strcasecmp(argv[1], "JOB") == 0) {
        static const char *const names[] = {"idle", "build", "write", "upload", "ok", "err"};
        sloop_sample_job_stat_t job;
        sample_job_status(&job);
        const char *name = job.state < sizeof names / sizeof names[0] ? names[job.state] : "?";
        printf("SMP JOB state=%s slot=%u kind=%s pct=%u msg=\"%s\"\n", name,
               (unsigned)job.slot, job.kind == 1u ? "chop" : "files", (unsigned)job.pct,
               job.msg);
        return 0;
    }
    if (argc >= 3 && strcasecmp(argv[1], "SRC") == 0) {
        if (strcasecmp(argv[2], "LIST") == 0) {
            size_t n = sample_src_count();
            if (n == 0u) {
                printf("SMP SRC EMPTY\n");
                return 0;
            }
            for (size_t i = 0; i < n; i++) {
                sample_src_info_t info;
                if (!sample_src_info(i, &info)) continue;
                printf("SMP SRC %u name=\"%s\" root=%u lo=%u hi=%u loop=%u frames=%u\n",
                       (unsigned)i, info.name, (unsigned)info.root, (unsigned)info.lo,
                       (unsigned)info.hi, (unsigned)info.loop, (unsigned)info.frames);
            }
            return 0;
        }
        if (strcasecmp(argv[2], "CLEAR") == 0) {
            sample_src_clear();
            printf("SMP SRC CLEAR OK\n");
            return 0;
        }
    }
    printf("用法: SMP INFO [FM1] | BEGIN <slot=0..%u> | DATA <slot> <off≥%u> <hex≤%u> | "
           "HDR <hex≤%u> | END <slot> | ERASE <slot> | IMPORT <slot> <path> | JOB | "
           "BUILD <slot> [files|chop] | SRC LIST | SRC CLEAR\n",
           (unsigned)(SLOOP_STORE_SAMPLES - 1u), (unsigned)SLOOP_STORE_SAMPLE_DATA,
           (unsigned)SMP_LINE_MAX, (unsigned)SMP_LINE_MAX);
    return 1;
}

static const char *const SYNTH_STATUS_NAMES[] = {"idle", "ok", "invalid", "full",
                                                 "blocked", "frozen", "locked", "error"};

static const char *synth_status_name(uint8_t status)
{
    return status < sizeof(SYNTH_STATUS_NAMES) / sizeof(SYNTH_STATUS_NAMES[0])
               ? SYNTH_STATUS_NAMES[status]
               : "?";
}

/* 状态层 synth_status → spec §4.5 的错误令牌（FULL 本阶段无来源，归入 error）。
 * who 是命令族（"DSYN"/"FM6P"），令牌按 spec 的 `DSYN/FM6P ERR <…>` 回显。 */
static int synth_err(const char *who, uint8_t status)
{
    const char *token = "error";
    switch (status) {
    case APP_SYNTH_STATUS_INVALID: token = "invalid"; break;
    case APP_SYNTH_STATUS_LOCKED: token = "locked"; break;
    case APP_SYNTH_STATUS_FROZEN: token = "frozen"; break;
    case APP_SYNTH_STATUS_BLOCKED: token = "playing"; break;
    default: break;
    }
    printf("%s ERR %s\n", who, token);
    return 1;
}

static void dsyn_fields_print(const uint8_t sound[22])
{
    printf("f=");
    for (uint32_t i = 0; i < SLOOP_DSYN_FIELDS; i++)
        printf("%s%d", i ? "," : "", (int)sloop_dsyn_field_from_sound(sound, i));
}

static int dsyn_info(void)
{
    app_state_t st;
    state_get_copy(&st);
    printf("DSYN INFO kit=%u lane=%u name=%s crush=%u src=%u dirty=%u ",
           (unsigned)st.dsyn.kit, (unsigned)st.dsyn.lane, st.dsyn.name, (unsigned)st.dsyn.crush,
           (unsigned)st.dsyn.src, (unsigned)st.dsyn.dirty);
    dsyn_fields_print(st.dsyn.sound);
    printf("\n");
    return 0;
}

static int dsyn_get(uint32_t kit, uint32_t lane)
{
    sloop_dsyn_sound_t snd;
    char name[SLOOP_DSYN_NAME + 1];
    uint8_t crush = 0, src = 0;
    esp_err_t err = sloop_core_dsyn_read(kit, lane, &snd, name, &crush, &src);
    if (err != ESP_OK) {
        if (err == ESP_ERR_INVALID_STATE) {
            printf("DSYN ERR frozen\n");
            return 1;
        }
        printf("DSYN ERR invalid\n");
        return 1;
    }
    printf("DSYN GET k=%u l=%u name=%s crush=%u src=%u dirty=%u sound=", (unsigned)kit,
           (unsigned)lane, name, (unsigned)crush, (unsigned)src,
           sloop_store_dsu_dirty() ? 1u : 0u);
    store_hex(snd.sound, sizeof snd.sound);
    printf("\n");
    return 0;
}

/* 一次状态层命令后回读 synth_status：DSYN/FM6P 的写入口共用。 */
static uint8_t synth_apply(const edit_cmd_t *cmd)
{
    app_state_t st;
    state_apply(cmd);
    state_get_copy(&st);
    return st.synth_status;
}

static int dsyn_command(int argc, char **argv)
{
    if (argc >= 2 && strcasecmp(argv[1], "INFO") == 0 && argc == 2) return dsyn_info();
    if (argc >= 2 && strcasecmp(argv[1], "GET") == 0) {
        uint32_t kit, lane;
        if (argc != 4 || !eng_uint(argv[2], SLOOP_DSYN_KITS - 1u, &kit) ||
            !eng_uint(argv[3], SLOOP_DSYN_LANES - 1u, &lane))
            goto usage;
        return dsyn_get(kit, lane);
    }
    if (argc >= 2 && strcasecmp(argv[1], "SET") == 0) {
        uint32_t kit, lane, field;
        int32_t value;
        if (argc != 6 || !eng_uint(argv[2], SLOOP_DSYN_KITS - 1u, &kit) ||
            !eng_uint(argv[3], SLOOP_DSYN_LANES - 1u, &lane) ||
            !eng_uint(argv[4], SLOOP_DSYN_FIELDS - 1u, &field) ||
            !seq_int(argv[5], -32768, 32767, &value))
            goto usage;
        edit_cmd_t cmd = {.type = CMD_DSYN_SET, .a = kit, .b = lane, .n = field, .v = (uint16_t)value};
        uint8_t status = synth_apply(&cmd);
        if (status != APP_SYNTH_STATUS_OK) return synth_err("DSYN", status);
        printf("DSYN SET k=%u l=%u f=%u value=%d status=\"%s\"\n", (unsigned)kit, (unsigned)lane,
               (unsigned)field, (int)sloop_core_dsyn_field(kit, lane, field), synth_status_name(status));
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "KIT") == 0) {
        uint32_t kit, src;
        if (argc != 4 || !eng_uint(argv[2], SLOOP_DSYN_KITS - 1u, &kit) ||
            !eng_uint(argv[3], SLOOP_DSYN_FACTORY_KITS - 1u, &src))
            goto usage;
        edit_cmd_t cmd = {.type = CMD_DSYN_LOAD_KIT, .a = kit, .b = src};
        uint8_t status = synth_apply(&cmd);
        if (status != APP_SYNTH_STATUS_OK) return synth_err("DSYN", status);
        printf("DSYN KIT k=%u src=%u status=\"%s\"\n", (unsigned)kit, (unsigned)src,
               synth_status_name(status));
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "STORE") == 0 && argc == 2) {
        edit_cmd_t cmd = {.type = CMD_DSYN_STORE};
        uint8_t status = synth_apply(&cmd);
        if (status != APP_SYNTH_STATUS_OK) return synth_err("DSYN", status);
        printf("DSYN STORE dirty=%u status=\"%s\"\n", sloop_store_dsu_dirty() ? 1u : 0u,
               synth_status_name(status));
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "CRUSH") == 0) {
        /* kit 级 CRUSH（0..255）：状态层命令 CMD_DSYN_CRUSH（与 KIT 页旋钮同一路径），
         * 范围在解析处先卡住（越界 = 用法/取值错误，不下发）。 */
        uint32_t kit, crush;
        if (argc != 4 || !eng_uint(argv[2], SLOOP_DSYN_KITS - 1u, &kit) ||
            !eng_uint(argv[3], 255, &crush))
            goto usage;
        edit_cmd_t cmd = {.type = CMD_DSYN_CRUSH, .a = kit, .v = (uint16_t)crush};
        uint8_t status = synth_apply(&cmd);
        if (status != APP_SYNTH_STATUS_OK) return synth_err("DSYN", status);
        /* 回读**目标 kit**（不是选中 kit 的投影）：`DSYN CRUSH 2 40` 后投影仍停在
         * 原来的选择上，读 st.dsyn.crush 会回一个与该命令无关的值。 */
        uint8_t applied = 0;
        if (sloop_core_dsyn_read(kit, 0u, NULL, NULL, &applied, NULL) != ESP_OK) {
            printf("DSYN ERR error\n");
            return 1;
        }
        printf("DSYN CRUSH k=%u crush=%u status=\"%s\"\n", (unsigned)kit, (unsigned)applied,
               synth_status_name(status));
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "AUDITION") == 0) {
        uint32_t kit, lane, vel = APP_STATE_VEL_DEFAULT;
        if ((argc != 4 && argc != 5) || !eng_uint(argv[2], SLOOP_DSYN_KITS - 1u, &kit) ||
            !eng_uint(argv[3], SLOOP_DSYN_LANES - 1u, &lane) ||
            (argc == 5 && (!eng_uint(argv[4], 127, &vel) || vel == 0)))
            goto usage;
        edit_cmd_t cmd = {.type = CMD_DSYN_AUDITION, .a = kit, .b = lane, .v = (uint16_t)vel};
        uint8_t status = synth_apply(&cmd);
        if (status != APP_SYNTH_STATUS_OK) return synth_err("DSYN", status);
        printf("DSYN AUDITION k=%u l=%u vel=%u status=\"%s\"\n", (unsigned)kit, (unsigned)lane,
               (unsigned)vel, synth_status_name(status));
        return 0;
    }
usage:
    printf("用法: DSYN INFO | GET <kit=0..3> <lane=0..15> | SET <kit> <lane> <field=0..23> <value> | "
           "KIT <kit> <src> | CRUSH <kit> <0..255> | STORE | AUDITION <kit> <lane> [vel=1..127]\n");
    return 1;
}

/* FM6P：选中轨（或缺省参数）的 155B live patch。锁定的非 FM6 合成轨仍可读（engine_ok=0），
 * 鼓轨/越界轨没有 live patch ⇒ invalid。ALG 的语义见 fm6p_alg()。 */
static esp_err_t fm6p_snapshot(uint32_t track, sloop_fm6_patch_snapshot_t *out)
{
    return sloop_core_fm6_patch(track, out);
}

static int fm6p_err(esp_err_t ret)
{
    if (ret == ESP_ERR_INVALID_STATE) {
        printf("FM6P ERR frozen\n");
        return 1;
    }
    if (ret == ESP_ERR_NOT_ALLOWED) {
        printf("FM6P ERR locked\n");
        return 1;
    }
    printf("FM6P ERR invalid\n");
    return 1;
}

static int fm6p_info(uint32_t track)
{
    sloop_fm6_patch_snapshot_t s;
    esp_err_t ret = fm6p_snapshot(track, &s);
    if (ret != ESP_OK && ret != ESP_ERR_NOT_ALLOWED) return fm6p_err(ret);
    char name[SLOOP_FM6_NAME_FIELDS + 1];
    for (uint32_t i = 0; i < SLOOP_FM6_NAME_FIELDS; i++) {
        /* 走公开的纯解码入口（op 6 的 19..28 = 名字字节），不硬编码 FP_NAME 的绝对偏移 */
        int c = sloop_fm6_field_from_patch(s.patch, SLOOP_FM6_GLOBAL_OP, FM6P_NAME_FIELD0 + i);
        name[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '.';
    }
    name[SLOOP_FM6_NAME_FIELDS] = '\0';
    for (int i = SLOOP_FM6_NAME_FIELDS - 1; i >= 0 && name[i] == ' '; i--) name[i] = '\0';
    int16_t p[SLOOP_CORE_P_COUNT];
    sloop_core_read_params(track, p, NULL);
    printf("FM6P INFO track=%u slot=%u engine_ok=%u name=\"%s\" alg=%d macro=%u\n", (unsigned)track,
           (unsigned)s.slot, (unsigned)s.engine_ok, name,
           (int)sloop_fm6_field_from_patch(s.patch, SLOOP_FM6_GLOBAL_OP, 8),
           (unsigned)p[CONSOLE_P_E0 /* ALG 宏，0 = PAT */]);
    return 0;
}

static int fm6p_get(uint32_t track)
{
    sloop_fm6_patch_snapshot_t s;
    esp_err_t ret = fm6p_snapshot(track, &s);
    if (ret != ESP_OK && ret != ESP_ERR_NOT_ALLOWED) return fm6p_err(ret);
    printf("FM6P GET track=%u slot=%u engine_ok=%u ", (unsigned)track, (unsigned)s.slot,
           (unsigned)s.engine_ok);
    store_hex(s.patch, sizeof s.patch);
    printf("\n");
    return 0;
}

/* FM6P ALG <track> <0..32>（spec §4.1「ALG 宏覆盖」）：
 *   0      = PAT：只把 P_E0（ALG 宏）置 0，patch 的 FP_ALG 不动（音色回到深度页的值）；
 *   1..32  = patch 的 ALG 写 value-1，并在同一次引擎锁内清 P_E0=0（ADD 的 CMD_FM6_SET
 *            语义），写完立即听得到。 */
static int fm6p_alg(uint32_t track, uint32_t value)
{
    sloop_fm6_patch_snapshot_t s;
    esp_err_t ret = fm6p_snapshot(track, &s);
    if (ret == ESP_ERR_NOT_ALLOWED || (ret == ESP_OK && !s.engine_ok)) {
        printf("FM6P ERR locked\n");
        return 1;
    }
    if (ret != ESP_OK) return fm6p_err(ret);
    if (value == 0) {
        /* PAT：CMD_SET_PARAM 不写 synth_status，故按写后回读的 P_E0 派生结果。冻结时
         * read_params 返回全零（看起来「写成功」），所以前后各查一次冻结。 */
        if (sloop_seq_frozen()) return fm6p_err(ESP_ERR_INVALID_STATE);
        edit_cmd_t cmd = {.type = CMD_SET_PARAM, .a = track, .b = CONSOLE_P_E0, .v = 0};
        state_apply(&cmd);
    } else {
        edit_cmd_t cmd = {.type = CMD_FM6_SET, .a = track, .b = SLOOP_FM6_GLOBAL_OP,
                          .n = SLOOP_FM6_ALG_FIELD, .v = (uint16_t)(value - 1u)};
        uint8_t status = synth_apply(&cmd);
        if (status != APP_SYNTH_STATUS_OK) return synth_err("FM6P", status);
    }
    int16_t p[SLOOP_CORE_P_COUNT];
    sloop_core_read_params(track, p, NULL);
    if (sloop_seq_frozen()) return fm6p_err(ESP_ERR_INVALID_STATE);
    if (p[CONSOLE_P_E0] != 0) {
        printf("FM6P ERR error\n"); /* P_E0 没被清掉：写被丢弃（不应发生） */
        return 1;
    }
    printf("FM6P ALG track=%u value=%u alg=%d macro=%u status=\"%s\"\n", (unsigned)track,
           (unsigned)value, (int)sloop_core_fm6_field(track, SLOOP_FM6_GLOBAL_OP, 8),
           (unsigned)p[CONSOLE_P_E0], synth_status_name(APP_SYNTH_STATUS_OK));
    return 0;
}

static int fm6p_command(int argc, char **argv)
{
    sloop_core_snapshot_t snap;
    sloop_core_read(&snap);
    uint32_t selected = snap.selected_track < APP_STATE_TRACKS ? snap.selected_track : 0u;
    if (argc >= 2 && strcasecmp(argv[1], "INFO") == 0) {
        uint32_t track = selected;
        if (argc == 3 && !eng_uint(argv[2], APP_STATE_TRACKS - 1u, &track)) goto usage;
        if (argc > 3) goto usage;
        return fm6p_info(track);
    }
    if (argc >= 2 && strcasecmp(argv[1], "GET") == 0) {
        uint32_t track = selected;
        if (argc == 3 && !eng_uint(argv[2], APP_STATE_TRACKS - 1u, &track)) goto usage;
        if (argc > 3) goto usage;
        return fm6p_get(track);
    }
    if (argc >= 2 && strcasecmp(argv[1], "SET") == 0) {
        uint32_t track, op, field;
        int32_t value;
        if (argc != 6 || !eng_uint(argv[2], APP_STATE_TRACKS - 1u, &track) ||
            !eng_uint(argv[3], SLOOP_FM6_GLOBAL_OP, &op) ||
            !eng_uint(argv[4], (op == SLOOP_FM6_GLOBAL_OP ? SLOOP_FM6_GLOBAL_FIELDS
                                                          : SLOOP_FM6_OP_FIELDS) - 1u,
                      &field) ||
            !seq_int(argv[5], -32768, 32767, &value))
            goto usage;
        edit_cmd_t cmd = {.type = CMD_FM6_SET, .a = track, .b = op, .n = field,
                          .v = (uint16_t)value};
        uint8_t status = synth_apply(&cmd);
        if (status != APP_SYNTH_STATUS_OK) return synth_err("FM6P", status);
        printf("FM6P SET track=%u op=%u field=%u value=%d status=\"%s\"\n", (unsigned)track,
               (unsigned)op, (unsigned)field, (int)sloop_core_fm6_field(track, op, field),
               synth_status_name(status));
        return 0;
    }
    if (argc >= 2 && strcasecmp(argv[1], "ALG") == 0) {
        uint32_t track, value;
        if (argc != 4 || !eng_uint(argv[2], APP_STATE_TRACKS - 1u, &track) ||
            !eng_uint(argv[3], 32, &value))
            goto usage;
        if (track >= APP_STATE_TRACKS - 1u) return fm6p_err(ESP_ERR_NOT_ALLOWED); /* 鼓轨无 patch */
        return fm6p_alg(track, value);
    }
usage:
    printf("用法: FM6P INFO [track=0..3] | GET [track] | SET <track> <op=0..6（6=全局）> "
           "<field> <value> | ALG <track> <0..32>（0 = PAT：只清 P_E0；1..32 = patch ALG "
           "= value-1 并清 P_E0）\n");
    return 1;
}

/* ---------------------------------------------------------------- PAT --- */
/* MIDI pattern 库诊断（5E-5 Task 24）：列表 + 载入/保存/改名/删除。 */
#define PAT_CLI_MAX 32u

static const char *pat_kind_token(uint8_t kind)
{
    return kind == SLOOP_PATTERN_KIND_DRUM ? "drum" : "piano";
}

static bool pat_kind_parse(const char *arg, uint8_t *kind)
{
    if (strcasecmp(arg, "piano") == 0) {
        *kind = SLOOP_PATTERN_KIND_PIANO;
        return true;
    }
    if (strcasecmp(arg, "drum") == 0) {
        *kind = SLOOP_PATTERN_KIND_DRUM;
        return true;
    }
    return false;
}

/* `"<name>"` 或裸 token；只剥一层引号（console 分词只按空白切）。 */
static bool pat_name_arg(const char *arg, char out[SLOOP_PATTERN_NAME_MAX + 1])
{
    if (arg == NULL) return false;
    size_t n = strlen(arg);
    if (n >= 2u && arg[0] == '"' && arg[n - 1u] == '"') {
        arg++;
        n -= 2u;
    }
    if (n == 0u || n > SLOOP_PATTERN_NAME_MAX) return false;
    memcpy(out, arg, n);
    out[n] = '\0';
    return true;
}

/* 选中轨并等到步数据可读（COMPANION 选轨后约 80–240ms 整轨装载）。 */
static bool pat_track_ready(uint8_t track)
{
    if (sloop_ui_selected_track() != track) {
        const edit_cmd_t cmd = {.type = CMD_SELECT_TRACK, .a = track};
        (void)state_apply(&cmd);
    }
    for (unsigned i = 0; i < 150u; i++) {
        if (sloop_ui_steps_valid(track)) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}

static int pat_list(uint8_t kind)
{
    sloop_pattern_info_t info[PAT_CLI_MAX];
    const int total = sloop_patterns_list(kind, info, PAT_CLI_MAX);
    const int shown = total > (int)PAT_CLI_MAX ? (int)PAT_CLI_MAX : total;
    for (int i = 0; i < shown; i++) {
        printf("PAT %s %d \"%s\" steps=%u notes=%u\n", pat_kind_token(kind), i, info[i].name,
               (unsigned)info[i].steps, (unsigned)info[i].notes);
    }
    printf("PAT COUNT %s n=%d bad=%u\n", pat_kind_token(kind), total,
           (unsigned)sloop_patterns_bad_count());
    return 0;
}

static bool pat_find(uint8_t kind, uint32_t index, char name[SLOOP_PATTERN_NAME_MAX + 1])
{
    sloop_pattern_info_t info[PAT_CLI_MAX];
    const int total = sloop_patterns_list(kind, info, PAT_CLI_MAX);
    if (index >= (uint32_t)total || index >= PAT_CLI_MAX) return false;
    if (total <= 0) return false;
    snprintf(name, SLOOP_PATTERN_NAME_MAX + 1, "%s", info[index].name);
    return true;
}

static int pat_command(int argc, char **argv)
{
    if (argc >= 2 && strcasecmp(argv[1], "LIST") == 0) {
        uint8_t kind;
        if (argc != 3 || !pat_kind_parse(argv[2], &kind)) goto usage;
        return pat_list(kind);
    }

    if (argc >= 2 && strcasecmp(argv[1], "LOAD") == 0) {
        uint8_t kind;
        uint32_t index, track;
        if (argc != 5 || !pat_kind_parse(argv[2], &kind) ||
            !eng_uint(argv[3], PAT_CLI_MAX - 1u, &index) ||
            !eng_uint(argv[4], APP_STATE_TRACKS - 1u, &track))
            goto usage;
        if ((kind == SLOOP_PATTERN_KIND_DRUM && track != 3u) || (kind != SLOOP_PATTERN_KIND_DRUM && track >= 3u)) {
            printf("PAT ERR invalid\n");
            return 1;
        }
        char name[SLOOP_PATTERN_NAME_MAX + 1];
        if (!pat_find(kind, index, name)) {
            printf("PAT ERR invalid\n");
            return 1;
        }
        if (!pat_track_ready((uint8_t)track)) {
            printf("PAT ERR read\n");
            return 1;
        }
        uint8_t len = 0;
        uint16_t dropped = 0;
        char status[16] = "";
        if (!sloop_ui_pattern_apply(kind, name, (uint8_t)track, &len, &dropped, status,
                                    sizeof status)) {
            printf("PAT ERR %s\n", status[0] ? status : "error");
            return 1;
        }
        printf("PAT LOAD %s %u track=%u len=%u dropped=%u status=\"%s\"\n", pat_kind_token(kind),
               (unsigned)index, (unsigned)track, (unsigned)len, (unsigned)dropped, status);
        return 0;
    }

    if (argc >= 2 && strcasecmp(argv[1], "SAVE") == 0) {
        uint8_t kind;
        uint32_t track;
        char name[SLOOP_PATTERN_NAME_MAX + 1];
        if (argc != 5 || !pat_kind_parse(argv[2], &kind) || !pat_name_arg(argv[3], name) ||
            !eng_uint(argv[4], APP_STATE_TRACKS - 1u, &track))
            goto usage;
        if ((kind == SLOOP_PATTERN_KIND_DRUM && track != 3u) || (kind != SLOOP_PATTERN_KIND_DRUM && track >= 3u)) {
            printf("PAT ERR invalid\n");
            return 1;
        }
        if (!pat_track_ready((uint8_t)track)) {
            printf("PAT ERR read\n");
            return 1;
        }
        char status[16] = "";
        if (!sloop_ui_pattern_save(kind, name, (uint8_t)track, status, sizeof status)) {
            printf("PAT ERR %s\n", status[0] ? status : "error");
            return 1;
        }
        printf("PAT SAVE %s track=%u \"%s\" status=\"%s\"\n", pat_kind_token(kind),
               (unsigned)track, name, status);
        return 0;
    }

    if (argc >= 2 && strcasecmp(argv[1], "RENAME") == 0) {
        uint8_t kind;
        uint32_t index;
        char name[SLOOP_PATTERN_NAME_MAX + 1];
        if (argc != 5 || !pat_kind_parse(argv[2], &kind) ||
            !eng_uint(argv[3], PAT_CLI_MAX - 1u, &index) || !pat_name_arg(argv[4], name))
            goto usage;
        if (sloop_ui_transport_active()) {
            printf("PAT ERR playing\n");
            return 1;
        }
        char old[SLOOP_PATTERN_NAME_MAX + 1];
        if (!pat_find(kind, index, old)) {
            printf("PAT ERR invalid\n");
            return 1;
        }
        if (!sloop_patterns_rename(kind, old, name)) {
            printf("PAT ERR rename\n");
            return 1;
        }
        printf("PAT RENAME %s %u \"%s\" -> \"%s\" status=\"RENAMED\"\n", pat_kind_token(kind),
               (unsigned)index, old, name);
        return 0;
    }

    if (argc >= 2 && strcasecmp(argv[1], "DELETE") == 0) {
        uint8_t kind;
        uint32_t index;
        if (argc != 4 || !pat_kind_parse(argv[2], &kind) ||
            !eng_uint(argv[3], PAT_CLI_MAX - 1u, &index))
            goto usage;
        if (sloop_ui_transport_active()) {
            printf("PAT ERR playing\n");
            return 1;
        }
        char name[SLOOP_PATTERN_NAME_MAX + 1];
        if (!pat_find(kind, index, name)) {
            printf("PAT ERR invalid\n");
            return 1;
        }
        if (!sloop_patterns_delete(kind, name)) {
            printf("PAT ERR delete\n");
            return 1;
        }
        printf("PAT DELETE %s %u \"%s\" status=\"DELETED\"\n", pat_kind_token(kind),
               (unsigned)index, name);
        return 0;
    }

usage:
    printf("用法: PAT LIST <piano|drum> | PAT LOAD <kind> <index=0..31> <track> | "
           "PAT SAVE <kind> \"<name>\" <track> | PAT RENAME <kind> <index> \"<name>\" | "
           "PAT DELETE <kind> <index>\n");
    return 1;
}

esp_err_t app_console_init(void)
{
    (void)sloop_ui_test_inject_reset();
    /* 存储后端在 sloop_core_init → sloop_store_init 里初始化（ADR-009 §5 启动顺序：
     * 工厂态快照之后才 fetch）；REPL 任务虽先起，但 STORE 命令经 sloop_store_* 的
     * 「未初始化 → no_storage」门控，不会碰到未映射的分区。 */

    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "sloop> ";
    repl_cfg.max_history_len = 16;
    /* 16,384：TAP/深命令路径实测可越过 8–10KB（5E-2 Task 8 复审的 8,192 试验在
     * `TAP 144 646` 上触发 `Stack protection fault`），不可再缩。内部堆门线的
     * 4KB FATFS 读冲击改由 LVGL 池移 PSRAM 吸收（见 sdkconfig.defaults）。 */
    repl_cfg.task_stack_size = 16384;

    esp_console_dev_usb_serial_jtag_config_t dev_cfg = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    esp_console_repl_t *repl = NULL;
    esp_err_t ret = esp_console_new_repl_usb_serial_jtag(&dev_cfg, &repl_cfg, &repl);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "创建 USB-Serial-JTAG REPL 失败: %s", esp_err_to_name(ret));
        return ret;
    }

    /* 先注册命令后启动 REPL（SCR/KB/AUD/ENG/STATE/UI） */
    const esp_console_cmd_t scr_cmd = {
        .command = "SCR",
        .help = "导出帧缓冲（AGENTS §5.3 截屏协议，screenshot.py 对端）",
        .hint = NULL,
        .func = &scr_command,
    };
    ret = esp_console_cmd_register(&scr_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 SCR 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    /* KB（Tab5 Keyboard 排障） */
    const esp_console_cmd_t kb_cmd = {
        .command = "KB",
        .help = "键盘状态/事件计数；KB ON|OFF 开关解码日志",
        .hint = "[ON|OFF]",
        .func = &kb_command,
    };
    ret = esp_console_cmd_register(&kb_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 KB 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    /* AUD（音频自检；VOL/OUT = 平台设置） */
    const esp_console_cmd_t aud_cmd = {
        .command = "AUD",
        .help = "音频自检；AUD TONE <20..12000> [ms=1..60000] 播放正弦纯音；AUD VOL [0..100] 音量、"
                "AUD OUT [speaker|headphone] 输出路由（经 HAL，NVS 延迟提交）",
        .hint = "TONE <hz> [ms] | VOL [0..100] | OUT [speaker|headphone]",
        .func = &aud_command,
    };
    ret = esp_console_cmd_register(&aud_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 AUD 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t disp_cmd = {
        .command = "DISP",
        .help = "背光亮度读写：DISP BRIGHT [0..100]（钳位 10..100，经 HAL，NVS 延迟提交）",
        .hint = "BRIGHT [0..100]",
        .func = &disp_command,
    };
    ret = esp_console_cmd_register(&disp_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 DISP 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t fm1_cmd = {
        .command = "FM1",
        .help = "FM-1 联动诊断：STATUS 链路与收发计数；INFO/GET/SET/WATCH/PING 一问一答；EVENTS 推送计数（ADR-002）；UAC INFO|READ 转调 sloop_rec",
        .hint = "STATUS|INFO|GET <scope> <id>|SET <scope> <id> <v>|WATCH <0|1|3>|PING|EVENTS [CLEAR]|TRACKMIX <track>|UAC INFO|READ <ms>",
        .func = &fm1_command,
    };
    ret = esp_console_cmd_register(&fm1_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 FM1 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t rec_cmd = {
        .command = "REC",
        .help = "录音/UAC 采集（5E-6）：INFO 状态投影；MONITOR on|off 监听混音（联动下唯一声源）；"
                "DATE on|off 文件名加时间戳；NAME <prefix> 前缀；START [OVERWRITE]/STOP 写 SD；"
                "SELFTEST <1..600> 合成正弦自检；WAV <path> 读 WAV 头；TO SAMPLE <name8> 转采样源；"
                "AN 分析器快照；DYN 压限配置",
        .hint = "INFO|MONITOR <on|off>|DATE [on|off]|NAME [<prefix>]|START [OVERWRITE]|STOP|"
                "SELFTEST <sec>|WAV <path>|TO SAMPLE <name8>|AN|DYN [COMP|LIM on|off]|"
                "DYN SET <thr|ratio10|atk|rel10|knee|makeup|ceil10|limrel10> <int>",
        .func = &rec_command,
    };
    ret = esp_console_cmd_register(&rec_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 REC 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t sync_cmd = {
        .command = "SYNC",
        .help = "FM-1 同步诊断（5C-1/5C-2/5C-3）：MODE [local|companion] 执行端模式；STATS 队列计数；ENQUE 入队一条 SET（改 FM-1 状态）；FLUSH 清空；HOLD 暂停/恢复工作壳；SNAP 设备快照；LIVE 设备 LIVE 状态；LOAD 重做初载（只读）；RELOAD 清重载标记；DSYN [kit] 设备 DSYN kit 副本（只读）",
        .hint = "MODE [local|companion]|STATS|ENQUE <scope> <id> <v>|FLUSH|HOLD <on|off>|SNAP|LIVE|LOAD|RELOAD|DSYN [kit]",
        .func = &sync_command,
    };
    ret = esp_console_cmd_register(&sync_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 SYNC 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t kbd_cmd = {
        .command = "KBD",
        .help = "键盘 RGB 档位：KBD RGB [off|low|mid|high]（白色，经 HAL → tab5_keyboard）",
        .hint = "RGB [off|low|mid|high]",
        .func = &kbd_command,
    };
    ret = esp_console_cmd_register(&kbd_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 KBD 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t sys_cmd = {
        .command = "SYS",
        .help = "平台诊断：SYS NVS ERASE 删除平台设置三键（亮度/音量/路由，下一次 boot 落默认）；"
               "SYS SELFTEST ARM 清自检 chip 的一次性标记",
        .hint = "NVS ERASE",
        .func = &sys_command,
    };
    ret = esp_console_cmd_register(&sys_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 SYS 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t eng_cmd = {
        .command = "ENG",
        .help = "SLOOP 引擎诊断：INFO/SMOKE/SELFTEST/TRACK/TRIG/DESC/PERF/POWER/MEM/AUDIO/SNAP/LIVE",
        .hint = "INFO|SMOKE|SELFTEST [case]|TRACK <k> <engine> <preset>|TRIG <synth|drum> <a> <b>|DESC <track|global|engine> <engine> <id>|DESC live <track> <id>|PERF|POWER|MEM|AUDIO [ON|OFF]|SNAP|LIVE",
        .func = &eng_command,
    };
    ret = esp_console_cmd_register(&eng_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 ENG 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t state_cmd = {
        .command = "STATE",
        .help = "状态层自检：STATE SNAP [FULL] 打印 AppState（FULL 含详细步；引擎真值与 ENG SNAP 同源）",
        .hint = "SNAP [FULL]",
        .func = &state_command,
    };
    ret = esp_console_cmd_register(&state_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 STATE 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t param_cmd = {
        .command = "PARAM",
        .help = "参数写诊断：PARAM <id> <value> 经状态层写选中轨；PARAM BATCH <id> <value> ... 真批量；PARAM RAW 跳过 desc 预判",
        .hint = "<id> <value> | BATCH <id> <value> ... | RAW <id> <value>",
        .func = &param_command,
    };
    ret = esp_console_cmd_register(&param_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 PARAM 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t ui_cmd = {
        .command = "UI",
        .help = "UI 切页/查询当前页/池水位/诊断期静默（sloop_ui 页面注册表，ADR-008 懒建）",
        .hint = "<mixer|seq|live|patterns|recorder|sound|analog|fm6|sample|dsyn|fm6p|projects|presets|song|system|tools|device>|DEVICE|MEM|KNOB <slot> <press|drag> <dx> <dy>|FORCEFAIL <page> [on|off]|QUIESCE <on|off>",
        .func = &ui_command,
    };
    ret = esp_console_cmd_register(&ui_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 UI 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t key_cmd = {
        .command = "KEY",
        .help = "键盘注入（与物理同入口）：KEY <code> <down|up>；KEY STATS [RESET]；KEY PANIC 全停",
        .hint = "<code> <down|up> | STATS [RESET] | PANIC",
        .func = &key_command,
    };
    ret = esp_console_cmd_register(&key_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 KEY 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t tap_cmd = {
        .command = "TAP",
        .help = "触摸注入：TAP <x> <y> 按当前页 hit-test 表派发（与控件回调同一动作函数）",
        .hint = "<x=0..1279> <y=0..719>",
        .func = &tap_command,
    };
    ret = esp_console_cmd_register(&tap_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 TAP 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t text_cmd = {
        .command = "TEXT",
        .help = "共享文本输入模态诊断：OPEN/TYPE/OK/CANCEL/STAT（与键盘注入同一纯模型）",
        .hint = "OPEN <title> <initial> <max=1..32> [charset=0|1|2] | TYPE <text> | OK | CANCEL | STAT",
        .func = &text_command,
    };
    ret = esp_console_cmd_register(&text_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 TEXT 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t seq_cmd = {
        .command = "SEQ",
        .help = "音序诊断：DSTEP/MICRO/FILL/LOCK；EDIT 音符工具；PATTERN 工具与 undo/redo；"
                "REC/HIT 录音与鼓演奏；SECTION/CHAIN/SONG/SREC arranger（live section、"
                "quick chain、SONG 模式与 SONG REC）",
        .hint = "DSTEP [step]|MICRO/FILL <track> <step> <v>|LOCK ...|EDIT <op> <track> <step> [args]|"
                "PATTERN <op> <track> [arg]|REC ...|HIT <lane> [vel]|SECTION [<A-D> STORE|LOAD|ERASE|REQUEST]|"
                "CHAIN [<A-D>…]|SONG [MODE song|loop|REC]|SREC [TOGGLE]",
        .func = &seq_command,
    };
    ret = esp_console_cmd_register(&seq_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 SEQ 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t pat_cmd = {
        .command = "PAT",
        .help = "MIDI pattern 库诊断（5E-5）：LIST 列表；LOAD 应用到轨（钢琴 0..2 / 鼓 3）；"
                "SAVE 采集当前轨；RENAME/DELETE（走带中拒绝）",
        .hint = "LIST <piano|drum>|LOAD <kind> <index> <track>|SAVE <kind> \"<name>\" <track>|"
                "RENAME <kind> <index> \"<name>\"|DELETE <kind> <index>",
        .func = &pat_command,
    };
    ret = esp_console_cmd_register(&pat_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 PAT 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t smp_cmd = {
        .command = "SMP",
        .help = "采样槽上传/诊断（USR1..USR4）：SMP INFO 槽状态；BEGIN/DATA/HDR/END 分块上传"
                "（scripts/sample_upload.py 对端）；ERASE 走状态层 CMD_SAMPLE_ERASE；"
                "IMPORT <slot> <path> 异步导入（SMP JOB 轮询）、BUILD <slot> [files|chop] 组装当前源、"
                "SRC LIST/CLEAR 源列表",
        .hint = "INFO [FM1]|BEGIN <0..3>|DATA <slot> <off≥512> <hex≤240>|HDR <hex≤240>|END <slot>|ERASE <slot>|"
                "IMPORT <slot> <path>|JOB|BUILD <slot> [files|chop]|SRC LIST|SRC CLEAR",
        .func = &smp_command,
    };
    ret = esp_console_cmd_register(&smp_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 SMP 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t dsyn_cmd = {
        .command = "DSYN",
        .help = "DSYN 鼓音色诊断（P4-D）：INFO/GET 只读投影；SET/KIT/CRUSH/STORE/AUDITION 走"
                "状态层命令（与 DSYN 页同一路径）",
        .hint = "INFO|GET <kit=0..3> <lane=0..15>|SET <kit> <lane> <field=0..23> <value>|"
                "KIT <kit> <src>|STORE|AUDITION <kit> <lane> [vel=1..127]",
        .func = &dsyn_command,
    };
    ret = esp_console_cmd_register(&dsyn_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 DSYN 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t fm6p_cmd = {
        .command = "FM6P",
        .help = "FM6 155B patch 诊断（P4-D）：INFO/GET 只读 live patch；SET 走 CMD_FM6_SET；"
                "ALG 0 = PAT（只清 P_E0），1..32 = patch ALG = value-1 并清 P_E0",
        .hint = "INFO [track=0..3]|GET [track]|SET <track> <op=0..6> <field> <value>|"
                "ALG <track> <0..32>（0=PAT）",
        .func = &fm6p_command,
    };
    ret = esp_console_cmd_register(&fm6p_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 FM6P 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t fs_cmd = {
        .command = "FS",
        .help = "FATFS storage/SD 诊断（5E-1）：STAT 容量与挂载；SD MOUNT/UNMOUNT 按需挂载；LS 列目录；PUT/DATA/END 分块上传；RM 删除",
        .hint = "STAT|LS [sd|storage] [dir]|PUT <vol> <path> BEGIN <len>|DATA <hex>|END|RM <vol> <path>",
        .func = &fs_command,
    };
    ret = esp_console_cmd_register(&fs_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 FS 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    const esp_console_cmd_t store_cmd = {
        .command = "STORE",
        .help = "存储/工程诊断：STORE STATS 后端与对象状态；STORE PROJ LIST|SAVE n|LOAD n|ERASE n|HASH n；"
                "STORE PROJ SYNTH <fmt1|foreign> 触发 project_load 的两条 fallback（诊断，覆盖槽 3）；"
                "STORE BANK LIST|PUT n|GET n|LIVE|ERASE n（FM6 银行 27 槽，PTCH = 8 + n）；"
                "STORE LIVEHASH 当前工程捕获 hash；STORE RAWTEST 空闲扇区 0xFB000 擦写校验（破坏性）；"
                "STORE TEST 设备 torn-write 套件（破坏性：占用 OBJ_SETTINGS，快照/恢复两个完整 4KB "
                "副本扇区并逐字节校验，arrangement/DSU/尾段/side 都不丢；需停走带）；"
                "STORE SONG [SET c l s:b…|SAVE|LOAD|INFO] PER3 歌曲顺序（SET 只改内存、按门限落盘）；"
                "STORE SETTINGS [INFO|SET <palette|lowcut|zoom|lights|reso|theme_on> <v>|SAVE] "
                "settings 生效副本（SET 只改内存并应用、按门限落盘；INFO 报 flash 对象与九个字段）；"
                "STORE AUTO on|off 自动存档开关（默认 on）；STORE FAULT <nth> [half]|CLEAR 故障注入",
        .hint = "STATS|PROJ LIST|PROJ SAVE n|PROJ LOAD n|PROJ ERASE n|PROJ HASH n|PROJ SYNTH <fmt1|foreign>|BANK LIST|BANK PUT n|BANK GET n|BANK LIVE|BANK ERASE n|SONG [SET c l s:b…|SAVE|LOAD|INFO]|SETTINGS [INFO|SET <field> <v>|SAVE]|LIVEHASH|RAWTEST|TEST|AUTO on|off|FAULT <nth> [half]|FAULT CLEAR",
        .func = &store_command,
    };
    ret = esp_console_cmd_register(&store_cmd);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册 STORE 命令失败: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_console_start_repl(repl);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "启动 REPL 失败: %s", esp_err_to_name(ret));
        return ret;
    }
    return ESP_OK;
}
