#ifndef SLOOP_STATE_H
#define SLOOP_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sloop_core.h"
#include "sloop_seq.h"

/* 状态层（spec §3.2 / ADR-005）：AppState = 引擎投影（core 快照）+ UI 局部态。
 *
 * 并发规则：两条写路径——input 任务的编辑写（state_apply）与 UI 任务的局部态写
 * （state_set_page/focus/layer）；UI 读一律经 state_get_copy 副本。
 * state_apply/state_sync_from_engine/state_get_copy/state_set_* 由内部互斥锁串行化
 * （HOST_TEST 下为空实现，设备上为 FreeRTOS mutex）。所有函数不得在 ISR 中调用。
 *
 * 执行端（ADR-014）：同一时刻只有一个执行端，由 app_state_t.mode 选择。LOCAL（默认）⇒ 本文件
 * 的分发直接写本地 sloop_core（现状）；COMPANION ⇒ state_apply 先把命令交给已注册的执行端回调
 * （state_set_executor，main.c 注入翻译/入队/乐观更新），回调回 true = 已接管（本地引擎不写），
 * 回 false（或没有注册执行端）⇒ 拒绝：本地也不写，state_apply 回 false 并置 edit_rejected。
 * CMD_SETTINGS_SET 与其它 Tab5 设置在分流到执行端之前本地执行（不是 FM-1 工程编辑）。
 * 本组件不含 USB/协议头；host 单测用假执行端。
 *
 * 双模式（5C-3 Task 1）：切到 COMPANION = 停本地走带 + 本地引擎输出静音（sloop_core_output_mute，
 * 不改 P_MUTE，LIVEHASH 不变）+ 把选中轨/逐轨 mute·solo/走带态记进 app_state_t.local；切回 LOCAL =
 * 把记录经引擎写入口写回（正常情况下与引擎现值相同 ⇒ LIVEHASH 不变）+ 解除静音；走带保持停止。
 *
 * 选轨与逐轨 mute/solo 与其他字段一样是**引擎真值**：state_apply 经引擎写入口
 * （sloop_core_select/set_mute/set_solo）落地后同写投影，state_sync_from_engine
 * 整份覆盖、无状态层例外。串口 `STATE SNAP` 与 `ENG SNAP` 对这三类值同源，
 * 音频效果即上游 trk_silent() 口径。
 *
 * 参数投影 p[]/g[]：p 是**选中轨**的 trk[].p[P_COUNT] 投影、g 是 song.g[G_COUNT]
 * （引擎真值，不重钳位）。state_sync_from_engine 用一次 sloop_core_read_params 与
 * 窗口快照同拍整份覆盖；参数写入命令（CMD_SET_PARAM / CMD_SET_GLOBAL）落地后立即
 * 回读一次——UI 不直接调引擎。选轨变化后 p[] **同拍**换成新选中轨（cmd.c 的
 * cmd_select_track 在引擎选轨落地后立即回读，不等下一拍 sync；参数页按此显示）。
 */

/* 页数：4 基础页 id（PLAY/MIXER/STEP/TRANSPORT；MIXER 自 5B-2 起沿用 TRACKS 的 id 1、页名
 * `mixer`；PLAY(0) / TRANSPORT(3) 自 5D-2 Task 6 起与 STEP(2) 一样是空位 id、不注册任何页面）
 * + 5 参数页（GLOBAL/FX/ANALOG/FM6/
 * SAMPLE，由 sloop_ui 的策展布局表加入，见 ADR-008）+ 2 FILE 页（PROJECTS/PRESETS，
 * P4-B Task 10 扩 id、Task 12 注册页面并接 TAP/键盘）+ SONG 编排页（P4-C Task 11，
 * 独立顶层组）+ 2 SYNTH 页（DSYN/FM6P，P4-D Task 8 扩 id；SAMPLE 参数页随组表移入
 * SYNTH 组）+ SYSTEM 设置页（P4-E Task 6，独立 SYS 组）+ MOD/SCALE/VOICE（P4-F Task 4）
 * + TOOLS（P4-F Task 6，MIX 组）+ DEVICE 链路状态页（5B-3，SYS 组第二页）+ SEQUENCER 音序页
 * （5D-1a，SEQ 组首张子签）+ LIVE 演奏页（5D-2，SEQ 组第二张子签）+ PATTERNS 页（5E-5，SEQ 组
 * 第三张子签）+ RECORDER 占位 id（5E-6 Task 31 才注册）。
 * 新页 id 一律排在最后以保持既有页 id 不变；加页时同步
 * app_page_t、本宏与 console 的页名表（后者有静态断言兜底）。 */
#define APP_STATE_PAGES 24u
#define APP_STATE_TRACKS 4u     /* 三条合成轨 + 鼓轨 */
#define APP_STATE_STEPS 16u     /* 步窗列数 = 一 bank 的步数（引擎共 64 步 = 4 bank） */
#define APP_STATE_NOTE_DEFAULT 60u
#define APP_STATE_VEL_DEFAULT 100u
/* CMD_SET_PARAM_BATCH 单次最多应用的对数（超出部分忽略并告警）。同时是状态层
 * 解包栈缓冲的上限：128 对 = 384B 临时栈（id 128B + 值 256B）。 */
#define APP_STATE_PARAM_BATCH_MAX 128u
/* CMD_SEQ_SEND 的 a：全部有草稿的轨（5D-1a；否则 a = 轨号 0..3）*/
#define APP_STATE_SEQ_SEND_ALL 0xFFu
/* CMD_SEQ_SEND 的 a = APP_STATE_SEQ_DISCARD | 轨：只丢这一轨的草稿、留在 Late（5D-1b Task 5：Sequencer 页重载确认
 * 对话框的 DISCARD）。LOCAL 下无动作。 */
#define APP_STATE_SEQ_DISCARD 0x80u

/* CMD_SET_PARAM_BATCH 的载荷元素：小 POD，字段即引擎批量 API 的 (id, value)。
 * 自然对齐布局，sizeof == 4（id 1B + 1B 填充 + int16 2B；host/xtensa 一致，静态
 * 断言保证）；不要按字节流（编辑器协议 U35/pack7）解读本结构。
 * 生命周期：**同步 apply 语义**——数组只需在 state_apply() 返回前有效，状态层在
 * 同一调用内解包并下发引擎，不保存指针。 */
typedef struct {
    uint8_t id;
    int16_t v;
} sloop_param_pair_t;
_Static_assert(sizeof(sloop_param_pair_t) == 4, "sloop_param_pair_t layout drifted");

/* CMD_STEP_WRITE 的载荷元素（5D-1b Task 2）：一条轨上一个步的**整步**。只用 step 的 n / note[4] / time / flags /
 * vel / lvl / rat；micro / fill 是另一组命令（CMD_SET_MICRO / CMD_SET_FILL），本结构里忽略——LOCAL 保留该步
 * 现有的 micro / fill，COMPANION 不发。生命周期同 sloop_param_pair_t：数组只在 state_apply() 返回前有效。 */
typedef struct {
    uint8_t idx;
    sloop_step_t step;
} sloop_step_batch_t;

/* 步窗（UI 局部态，非引擎真值；5D-1b 旧 STEP 页退役后由聚焦步字段使用，5D-2 Task 6 起写入方 = Sequencer 页）：引擎步号恒为绝对索引 0..63；窗口列 c
 * 显示/编辑引擎步 window_start + c。window_start 16 对齐（0/16/32/48），
 * bank = window_start/16，window_len = 1..16（窗口可窄于一个 bank）。
 * 默认 {0, 0, APP_STATE_STEPS}。由 CMD_SET_WINDOW 写、step_window() 读。 */
typedef struct {
    uint8_t bank, window_start, window_len;
} step_window_t;

/* 窗口列 → 引擎绝对步号。Sequencer 页的选中步（focus_step）、TAP 命中与输入层派发共用本函数，
 * 不得另算一份（窗口列与绝对步号的映射只此一处）。 */
static inline uint8_t step_window_abs(const step_window_t *win, uint8_t col)
{
    return (uint8_t)(win->window_start + col);
}

typedef enum {
    CMD_NOTE_ON, CMD_NOTE_OFF, CMD_PLAY, CMD_STOP, CMD_SELECT_TRACK,
    CMD_TOGGLE_STEP, CMD_SET_BPM, CMD_SET_TRACK, CMD_MUTE, CMD_SOLO,
    CMD_ERASE_NOTE, CMD_SET_WINDOW, CMD_SET_PARAM, CMD_SET_PARAM_BATCH,
    CMD_SET_GLOBAL,
    /* P4-B 存储命令（单写者 = input 任务；返回码映射 app_state_t.store_status） */
    CMD_PROJECT_SAVE, CMD_PROJECT_LOAD, CMD_PROJECT_ERASE,
    CMD_PRESET_STORE, CMD_PRESET_LOAD, CMD_PRESET_ERASE,
    CMD_BANK_PUT, CMD_BANK_ERASE,
    CMD_STEP_EDIT, CMD_PATTERN, CMD_SET_MICRO, CMD_SET_FILL,
    CMD_LOCK_SET, CMD_LOCK_DEL, CMD_DRUM_STEP_WRITE,
    /* P4-C 录音/鼓演奏（Task 6）：REC 状态机、fill 表演控制、16 lane 鼓输入、
     * 物理 PLAY 键（drop 自由录音；与 API PLAY 的 close 分开） */
    CMD_REC_TOGGLE, CMD_REC_CONFIG, CMD_FILL_CONTROL, CMD_DRUM_HIT, CMD_PLAY_BUTTON,
    /* P4-C arranger（Task 8）：live sections、quick chain、SONG 模式/REC/顺序 */
    CMD_SECTION_STORE, CMD_SECTION_LOAD, CMD_SECTION_ERASE, CMD_SECTION_REQUEST,
    CMD_CHAIN_BEGIN, CMD_CHAIN_COMMIT, CMD_CHAIN_CANCEL,
    CMD_SONG_MODE, CMD_SONG_REC, CMD_SONG_SET,
    /* P4-D DSYN / FM6 patch / 采样槽（Task 6）：单字段编辑、工厂 kit、DSU 落盘、
     * 试听、采样擦除。返回码映射 app_state_t.synth_status。 */
    CMD_DSYN_SET, CMD_DSYN_LOAD_KIT, CMD_DSYN_STORE, CMD_DSYN_AUDITION,
    CMD_FM6_SET, CMD_SAMPLE_ERASE,
    /* P4-D Task 9 fix：kit 级 CRUSH（KIT 页可编辑；追加在末尾以保住既有命令编号） */
    CMD_DSYN_CRUSH,
    /* P4-E Task 4：settings 单字段写与平台设置（spec §7；同样追加在末尾）。返回码映射
     * app_state_t.settings_status。 */
    CMD_SETTINGS_SET, CMD_SYS_BRIGHT, CMD_SYS_VOLUME, CMD_SYS_OUTPUT,
    /* P4-E Task 7：SYSTEM 页自检请求（只排队，绝不在调用上下文跑自检） */
    CMD_SELFTEST_RUN,
    /* P4-F Task 5：SOUND 页眉的换引擎 / 换预置（上游 PRESETS 页 KNOB 1/2）。返回码映射
     * app_state_t.sound_status。 */
    CMD_SET_ENGINE, CMD_SET_PRESET,
    /* P4-F Task 6：TOOLS 三动作（返回码映射 app_state_t.tools_status）；LOCK_FOCUS / FILL_STEP 作用于状态层的
     * 聚焦步（窗口列），5D-1b 起页面不再使用（Sequencer 页的步工具走显式步号的 CMD_LOCK_SET/DEL、CMD_SET_FILL），
     * 保留给 console / 状态层单测；返回码映射 seq_status。同样追加在末尾。 */
    CMD_TOOLS, CMD_LOCK_FOCUS, CMD_FILL_STEP,
    /* 5D-1a Task 4：Sequencer 页的 Now/Late 与 SEND（联动模式专用；LOCAL 下无动作）。同样追加在末尾。 */
    CMD_SEQ_STORE, CMD_SEQ_SEND,
    /* 5D-1b Task 2：合成轨整步写（钢琴卷帘手势的结果，整批提交）。同样追加在末尾。 */
    CMD_STEP_WRITE,
    /* 5D-2 Task 2：Live 页的 LIVE op（COMPANION 经执行端下发；LOCAL 适配在 Task 3）。同样追加在末尾。 */
    CMD_LIVE_FX, CMD_LIVE_THROW, CMD_MASTER, CMD_LIVE_ROLL, CMD_LIVE_ERASE, CMD_DRUM_TUNE, CMD_DRUM_DECAY,
    /* 5E-2 Task 8：采样导入（两模式都调 main 注册的 media-import 回调；job 在 COMPANION
     * 下把 hdr/data 交给 SMP 上传会话，不写本地槽——Task 9b 起属「本地处理」集合）。
     * 追加在末尾，既有命令编号不变。 */
    CMD_SAMPLE_IMPORT,
    /* 5E-3 Task 14：DSYN 页的 kit 级 head（name 8 + crush + src）与「从工厂源还原当前
     * lane」。同样追加在末尾。 */
    CMD_DSYN_HEAD, CMD_DSYN_RESET_LANE,
} edit_cmd_type_t;

/* 字段约定（未列出的字段忽略；越界参数不调引擎；音序命令另写 SEQ_STATUS_INVALID）：
 *  CMD_NOTE_ON/OFF   a=track(0..3) v=note(0..127)；NOTE_ON 同时更新 last_note
 *  CMD_PLAY/STOP     （STOP = play(false)）
 *  CMD_SELECT_TRACK  a=track(0..3)：选中轨（与 CMD_SET_TRACK 等价）；副作用：同时把
 *                    focus_track 设为该轨（MIXER 卡片点击依赖它落地「设焦点轨 + 选轨」）
 *  CMD_SET_TRACK     a=track(0..3)：选中轨（控制方裁定：SET_TRACK 的语义即选轨）
 *  CMD_TOGGLE_STEP   a=track(0..2) b=step(0..63)：空 → 开：清空残留字段
 *                    （note[]/lvl/rat/flags）后写 last_note（无则 60）、
 *                    n=1/vel=100/time=NOTE，保留 micro/fill；开→关：分发完整
 *                    SEQ_STEP_CLEAR，由上游处理 CONT/TIE 并清 lock/micro/fill。
 *                    「空/开」判定见 state_step_is_on()：n>0 且 time==NOTE；
 *                    n>0 但 time 为 TIE/REST 的步算空（切换 → 开，不是 → 关）。
 *                    鼓轨（track 3）由 CMD_DRUM_STEP_WRITE / STEP_EDIT(CLEAR) 编辑。
 *  CMD_SET_BPM       v 钳位到 40..240（上游 params.c 的 GP[G_BPM]）后写 G_BPM
 *  CMD_MUTE/CMD_SOLO a=track(0..3)：翻转该轨 mute/solo 位（solo 以整轨掩码写引擎）
 *  CMD_ERASE_NOTE    a=track(0..2) b=step(0..63) v=note(1..127)：从**显式指定的步**
 *                    找到该音高的 index，分发完整 SEQ_STEP_NOTE_DEL（状态层不读
 *                    focus_step、不自行处理 CONT/TIE）；无匹配 = SEQ_STATUS_NOT_FOUND，
 *                    最后一个音符删除后的清步语义由上游动作保证。鼓轨拒绝。
 *  CMD_SET_WINDOW    a=bank（冗余，由 b 派生） b=start v=len：写步窗（UI 局部态）并
 *                    立即重取窗口列投影。start 向下对齐到 16 的倍数、钳位到 0..48；
 *                    bank = start/16；len 钳位到 1..APP_STATE_STEPS；focus_step 被夹到
 *                    窗口内（隐藏列不可聚焦）。引擎不感知本命令（引擎步号恒为绝对）。
 *  CMD_SET_PARAM     a=track(0..3) b=id(0..P_COUNT-1) v=值。值按 16 位补码解读
 *                    （双极参数如 P_PAN 用 (uint16_t)(int16_t)-1 表达 -1）。经批量
 *                    写入口以 N=1 下发，钳位由引擎按描述符做；不可描述的 id 由引擎
 *                    逐条忽略。投影 p[]/g[] 随即回读引擎真值（钳位后的值）。
 *  CMD_SET_PARAM_BATCH a=track(0..3) p=sloop_param_pair_t 数组 n=元素数：一次
 *                    sloop_core_set_params 下发（真批量，参数页/预置加载用）；
 *                    n > APP_STATE_PARAM_BATCH_MAX 时只应用前 MAX 条（设备侧告警）。
 *                    数组只在 state_apply 返回前有效（同步 apply 语义）。
 *  CMD_SET_GLOBAL    a=id(0..SLOOP_CORE_G_COUNT-1) v=值：全局参数（song.g[]），经
 *                    sloop_core_set_global 按 GP[id] 钳位后写引擎；v 按 16 位补码
 *                    解读（双极全局如 G_FILT 用 (uint16_t)(int16_t)x）。写后立即回读
 *                    g[]（投影 = 钳位后的引擎真值）；id == G_BPM 时同拍更新 core.bpm
 *                    （与 CMD_SET_BPM 同一真值，STATE SNAP 不落后一拍）。
 *                    只用于**值参数**——动作类全局（G_LOAD/G_SAVE/G_CLRSEQ…）不得
 *                    经本命令下发（那只会改 song.g[]，不执行动作）。
 *  CMD_STEP_EDIT     p=sloop_step_edit_t：完整 POD（含 op）同步透传
 *                    sloop_seq_step_edit；指针只在 state_apply 返回前有效。
 *  CMD_PATTERN       a=track b=op v=(uint16_t)arg：arg 还原为 int16 后交给
 *                    sloop_seq_pattern；工具算法与钳位不在状态层复制。
 *  CMD_SET_MICRO/FILL a=track b=step v=value：分别分发 sloop_seq_set_micro/fill。
 *  CMD_LOCK_SET/DEL  a=track b=step n=param v=value（DEL 忽略 value；param=P_COUNT
 *                    清该步全部锁）：分发 sloop_seq_lock_set/del。
 *  CMD_DRUM_STEP_WRITE b=step p=sloop_dstep_t：同步透传原始 16-lane 鼓步，不触碰
 *                    合成轨步表。上述命令先拒绝非法轨/步/param（不调引擎），返回码写入
 *                    seq_status；仅 ESP_OK 时同拍重取详细窗口投影。
 *  CMD_REC_TOGGLE    （无参）：分发 sloop_seq_rec_toggle；成功后同拍重取录音快照
 *                    （armed/recording/off 立即可断言，不等下一拍 sync）。
 *  CMD_REC_CONFIG    a=quant_off b=tempo_mode v=count_mode（各 0/1）：运行期配置；
 *                    越界不调引擎，seq_status = invalid。**成功后置 settings dirty**
 *                    （P4-E：REC 三项随 settings 落盘，上游语义；见下方 P4-E 段）。
 *  CMD_FILL_CONTROL  a=held(0/1) b=next_bar(0/1)：b=0 只写 FILL 保持电平（`-` 的
 *                    down/up）；b=1 是 NEXT BAR 的**脉冲**，只翻转 `fill_arm`、不读
 *                    不写 held（按住 FILL 时点 NEXT 不会清保持）。越界不调引擎。
 *  CMD_DRUM_HIT      a=lane(0..15) v=velocity(1..127 击打；**0 = 松开**，结束自由录音
 *                    的鼓音符段)：分发 sloop_seq_drum_hit（上游 drum_input/rec_hit 同一
 *                    路径）。选中鼓轨时**不回退合成轨 0**——本命令从不调 note 入口。
 *                    成功不改 seq_status（演奏不是一次编辑）；越界 = invalid 且不调引擎。
 *  CMD_PLAY_BUTTON   a=1 按下 / a=0 松开：物理 PLAY 键（上游面板按钮口径）。自由录音
 *                    中按下 = **drop**；其余情况请求普通走带。与 CMD_PLAY（API PLAY，
 *                    经过 sloop_core_play）分属两个入口：API PLAY 对自由录音是 close。
 *                    投影的 playing 不在此改写（下一拍 sync 取引擎真值）。
 *  CMD_SECTION_STORE/LOAD/ERASE/REQUEST a=slot(0..3)：分发 sloop_seq_section（STORE、
 *                    LOAD/ERASE）与 sloop_seq_section_request。STORE 播放中也允许
 *                    （RAM 捕获 + dirty，flash 由 1s 任务门限写）；LOAD/ERASE 仅停止态
 *                    （走带中 adapter 回 NOT_ALLOWED → seq_status=BLOCKED）；REQUEST 只在
 *                    live loop 播放中排队、下一小节生效。槽号越界不调 adapter。
 *                    成功后同拍重读 song 快照；LOAD/ERASE 还整份刷新引擎投影（会改轨）。
 *  CMD_CHAIN_BEGIN a=first(0..3)：sloop_seq_chain_begin（立即排队 live_req 并清旧 chain）。
 *  CMD_CHAIN_COMMIT p=uint8_t 数组 n=1..8：一次原子安装（任一 scene 空/非法则整份拒绝）。
 *  CMD_CHAIN_CANCEL = COMMIT count 0：清 chain、保留已排队的 section（单 tap 语义）。
 *  CMD_SONG_MODE a=0|1：SONG/LOOP 模式；SONG REC 中 adapter 回 NOT_ALLOWED（"REC IS ON"）。
 *  CMD_SONG_REC：SONG REC toggle（从下一小节录；再按 = 收尾并按门限落盘）。
 *  CMD_SONG_SET p=sloop_song_config_t：透传 sloop_store_song_set（只改内存 + dirty，
 *                   落盘由同一 1s 任务完成）；指针只在 state_apply 返回前有效。
 *  上述命令的返回码写 seq_status：NOT_ALLOWED → BLOCKED（走带中/SONG 播放中/REC IS ON）、
 *  INVALID_STATE 且 seq_frozen → FROZEN、其余 INVALID_STATE（存储未就绪）→ ERROR；
 *  成功同拍刷新 app_state_t.song（UI 不读上游全局）。
 *  CMD_PROJECT_SAVE/LOAD/ERASE a=slot(0..3)：分发 sloop_store_project_*。槽号越界不调
 *                    存储 API、不改 store_status。否则返回码按 app_store_status_t 映射
 *                    写 store_status；**成功（ESP_OK）后整份刷新投影**（一次窗口快照 +
 *                    一次参数回读，与 state_sync_from_engine 同口径）——工程载入会改
 *                    引擎真值（含选中轨/参数/图案），失败则投影不动。
 *  CMD_PRESET_STORE/LOAD/ERASE a=slot(0..31) b=track(0..3，仅 LOAD 使用；显式给出，
 *                    不从选中轨推断)：STORE 的目标轨是**选中轨**（上游 SAVE >
 *                    USER 语义）；LOAD 的 b 是载入目标合成轨；ERASE 忽略 b。
 *                    ESP_ERR_INVALID_ARG 且目标轨是鼓轨 ⇒ store_status = drum(5)，
 *                    其它无效参数 ⇒ error(4)。成功同工程命令一样整份刷新投影。
 *  CMD_BANK_PUT/ERASE a=slot(0..26)：PUT = 选中轨的 live patch（sloop_store_bank_current
 *                    → sloop_store_bank_put）；选中鼓轨没有 patch ⇒ drum(5)，且在
 *                    **状态层**就拒绝——该路径连 bank_current 都不调，存储未就绪时也
 *                    先回 drum（与预置命令的次序相反，见下）。ERASE 只按槽号擦
 *                    （与选中轨无关）。
 *  存储命令在**状态锁内**直接调存储层（单写者串行化，flash 擦写期间不持引擎锁——
 *  存储层保证，ADR-009 §3）；UI 读副本最多等一次擦写（spec §4.3 接受 ≤150ms 停顿）。
 *
 *  次序（drum vs 未就绪）：预置命令只做槽号/轨号**越界**判定，鼓轨判定依赖存储层的
 *  ESP_ERR_INVALID_ARG ——而 sloop_store.h 的预置入口先判就绪，故「存储未就绪 + 鼓轨」
 *  回 INVALID_STATE（3 = playing）而非 drum；bank PUT 的鼓轨判定在状态层先做，未就绪
 *  时回 drum(5)。两者都是「先发生的检查说话」——调用方不应假设某个固定次序。
 *
 *  P4-D DSYN / FM6 patch / 采样槽（Task 6，spec §4.3）：
 *  CMD_DSYN_SET      a=kit(0..3) b=lane(0..15) n=field(0..23) v=value：单字段写
 *                    （adapter 按字段范围钳位）；越界**不调引擎**、synth_status=INVALID。
 *                    成功同拍按当前选择重取 dsyn 投影（app_state_t.dsyn）——投影口径与
 *                    state_sync_from_engine 相同，UI 正在编辑的选择才是屏幕显示的那个。
 *  CMD_DSYN_LOAD_KIT a=kit(0..3) b=src(工厂 kit 索引)：套用工厂 kit（覆盖该 kit 的编辑，
 *                    置 dsu_dirty）；kit 越界不调 core、src 越界由 core 回 INVALID_ARG。
 *  CMD_DSYN_STORE    （无参）：sloop_store_dsu_store()（把当前 RAM 的 DSU 与歌曲/side 一起
 *                    写进 settings）。走带中 → BLOCKED、诊断冻结 → FROZEN、存储未就绪 →
 *                    ERROR；成功同拍重取 dsyn（dirty 归 0）。
 *  CMD_DSYN_AUDITION a=kit(0..3) b=lane(0..15) v=velocity(1..127)：试听（写上游队列，
 *                    **不改数据、不刷新投影**）；velocity 0/>127 与越界 kit/lane 不调 core。
 *  CMD_DSYN_CRUSH    a=kit(0..3) v=crush(0..255)：kit 级 bit-crush / sample-and-hold
 *                    （上游 `dkit_t.crush`）。越界 kit 或 v>255 不调 core（INVALID）、
 *                    冻结 → FROZEN；成功同拍重取 dsyn 投影（crush 与 dirty）。
 *  CMD_DSYN_HEAD     a=kit(0..3) b=crush(0..255) n=src(0..31) p=NUL 结尾 name（≤8 字节）：
 *                    kit 级 head（上游 DSYN_PUT part 16）。name 取前 8 字节、不足补 0；
 *                    kit 越界 / name 空 / crush>255 / src 越界不调 core（INVALID）、冻结 →
 *                    FROZEN；成功同拍重取 dsyn 投影（name/crush/src/dirty）。
 *  CMD_DSYN_RESET_LANE a=kit(0..3) b=lane(0..15) v=src(0..31)：只把该 lane 还原成工厂
 *                    kit `src` 的同号 lane（name/crush/src 与其余 lane 不动，置 dsu_dirty）。
 *                    越界不调 core（INVALID）、冻结 → FROZEN；成功同拍重取 dsyn 投影。
 *  CMD_FM6_SET       a=track(0..3) b=op(0..6，6=全局) n=field v=value：单字段写；
 *                    非 FM6 轨（含鼓轨）→ LOCKED、越界 op/field → INVALID、冻结 → FROZEN；
 *                    成功同拍重取 fm6p 投影（app_state_t.fm6p）。core 对全部拒绝只回
 *                    SLOOP_FM6_INVALID，故命中哨兵时用一次 sloop_core_fm6_patch 复核
 *                    （INVALID_STATE → FROZEN；INVALID_ARG/NOT_ALLOWED/engine_ok=0 →
 *                    LOCKED；其余 → INVALID）。
 *  CMD_SAMPLE_ERASE  a=slot(0..3)：sloop_store_sample_erase；槽号越界不调存储（INVALID）、
 *                    走带中 → BLOCKED、冻结 → FROZEN、未就绪 → ERROR。
 *  CMD_SAMPLE_IMPORT a=slot(0..3) b=slot_kind(0 FILES / 1 CHOP) p=NUL 结尾路径 n=路径长度
 *                    （不含 NUL，1..95）：状态层不做文件 I/O；路径先拷进栈缓冲再交给
 *                    state_set_sample_import 登记的 LOCAL 执行端（main.c，只**入队**异步 job）。
 *                    槽号/kind 越界或路径空/过长 → INVALID、走带中 → BLOCKED、冻结 → FROZEN、
 *                    存储未就绪/未注册执行端/执行端拒绝 → ERROR；成功入队写 synth_status=OK 并
 *                    立即把 app_state_t.sample_job 置 build（job 的后续状态由 provider 每拍刷新；
 *                    解码/写槽由调用方在 state_apply 返回后 pump）。COMPANION 下同一 job 的写段改走
 *                    fm1_state 的 SMP 上传会话、**不写本地 USR 槽**（5E-2 Task 9a；job 状态经
 *                    upload 前进到 ok/err）。
 *  上述命令的返回码写 synth_status（app_synth_status_t）：越界/INVALID_ARG → INVALID、
 *  NOT_ALLOWED → BLOCKED、INVALID_STATE 按 seq_frozen/存储就绪分成 FROZEN/BLOCKED/ERROR、
 *  其它 → ERROR。存储 API 用 INVALID_STATE 同时表示走带/冻结/未就绪，故必须借
 *  sloop_seq_frozen() 与 sloop_store_ready() 才能把三种状态行文案分开。
 *
 *  P4-E Task 4：设置与平台（spec §7）：
 *  CMD_SETTINGS_SET  a=sloop_set_field_t v=值：值域**在状态层**钳位（palette 0..6、
 *                    lowcut/zoom/theme_on 0|1、lights 0..3、reso 0..10）后下发
 *                    sloop_store_settings_set（只改内存 + 应用上游 static + 置 settings
 *                    dirty；落盘由 1s 任务的静默窗口完成，store/HAL 内部再钳一次）。
 *                    字段越界 ⇒ 不调存储、settings_status = INVALID。成功同拍刷 settings
 *                    投影（palette/theme 由 UI 据此重着色；theme_name 随同一投影刷新，
 *                    供 SYSTEM 页的 COLOR side theme 档显示）。
 *  CMD_SYS_BRIGHT / CMD_SYS_VOLUME / CMD_SYS_OUTPUT v=值：值域在状态层钳位（bright
 *                    10..100、vol 0..100、out 0 speaker|1 headphone）后下发 HAL——平台
 *                    副作用即时生效、NVS 延迟提交（1s tick 的同一静默窗口），不取引擎锁、
 *                    不受走带限制（播放中也可改）。out > 1 ⇒ INVALID 且不入 HAL。
 *                    成功同拍刷 sys 投影（nvs_dirty 取 HAL）。
 *  上述命令的返回码写 settings_status（app_settings_status_t）：ESP_OK → OK、
 *  INVALID_ARG / NOT_SUPPORTED（headphone，本板 speaker-only）→ INVALID、
 *  INVALID_STATE（诊断冻结 / 存储未就绪）→ BLOCKED、其它 → ERROR；失败不改投影。
 *
 *  P4-F Task 5：SOUND 页眉（上游 PRESETS 页 KNOB 1/2 的对应物）：
 *  CMD_SET_ENGINE    a=track(0..2) v=engine(0..NENGINES-1)：分发 sloop_core_set_engine
 *                    （上游 set_engine_of：引擎默认值 + 预置 0，混音/图案等 param_kept 保留）。
 *  CMD_SET_PRESET    a=track(0..2) v=preset(0..npresets-1)：分发 sloop_core_apply_preset
 *                    （预置的整份声音写 p[]）。npresets 按 **a 轨自己**的引擎取
 *                    （sloop_core_sound_read），不是选中轨的。
 *  两者：轨号 ≥ 4、目标是鼓轨（track 3：没有引擎与预置，kit 是 P_E0）、值越界 ⇒
 *  sound_status = INVALID 且**不调引擎**（core 的写入口对这些输入静默丢弃，状态层
 *  不先拒就无法把原因分开）；诊断冻结 ⇒ FROZEN、不调引擎；成功 ⇒ OK 并整份刷新投影
 *  （sound 块与 p[] 各一次回读——换声音会改该轨全部参数）。不受走带限制（上游同）。
 *  鼓轨的 kit 不走这两条命令：SOUND 页的 KIT 行经 CMD_SET_PARAM 写 P_E0。
 *
 *  P4-F Task 6（清单 012 §4；上游 ui_input.c:568-612 的 TOOLS 与 ui_layers.c 的 LOCK/条件）：
 *  CMD_TOOLS         a=action（sloop_tool_t：0 CLRSEQ / 1 INITSOUND / 2 NEWPRJ）：分发
 *                    sloop_core_tools（选中轨；语义与守卫见 sloop_core.h）。a 越界 ⇒
 *                    tools_status = INVALID 且**不调引擎**；其余按返回码映射
 *                    app_tools_status_t（NOT_ALLOWED = 鼓轨的 INIT SOUND 或 SONG 播放中的
 *                    NEW → BLOCKED；INVALID_STATE 只表示诊断冻结 → FROZEN）。成功 ⇒ OK 并
 *                    整份刷新投影（NEW 会改四条轨的参数/步表与全局）。
 *  CMD_LOCK_FOCUS    a=1 加锁 / 0 解锁：目标 = **焦点轨 × 聚焦步**（focus_track、
 *                    focus_step 是窗口列 → 绝对步 window_start + focus_step）× 状态层记录的
 *                    last_param。加锁 = CMD_LOCK_SET(track, step, id, 该轨当前 p[id])，可锁性
 *                    与锁表容量由既有 sloop_seq_lock_set 判定（上游 p_lockable：NOT LOCKABLE
 *                    → INVALID、NO LOCK LEFT → FULL）；解锁 = 该键有锁才 CMD_LOCK_DEL。
 *                    诊断冻结时两者都直接回 FROZEN（先于查锁表：冻结时 lock_list 回 0）。
 *  CMD_FILL_STEP     v=0..3：聚焦步的 fill 条件，= 同一 (track, step) 的 CMD_SET_FILL。
 *                    v > 3 ⇒ INVALID 且不调引擎。
 *  last_param{track,id}：每次 CMD_SET_PARAM / CMD_SET_PARAM_BATCH 之后记录**能生效**且写在
 *                    焦点轨上的最后一对（上游 ui.lock_par「最后碰过的参数」）：非焦点轨的写、
 *                    诊断冻结期间的写、该轨上没有描述符的 id（引擎静默丢弃）都不记；
 *                    id=0xFF = 还没有。它是 UI 局部态：sync/选轨/整份刷新都不改写。
 *                    只覆盖参数写：FM6P 页的 155B patch 字段（CMD_FM6_SET）不是参数、不记
 *                    （上游同样只有参数与 HOME 宏旋钮记 lock_par，ADR-010 §11）。
 *  LOCK_FOCUS / FILL_STEP 的前置（R12，上游 ui_layers.c 的 held-step 循环 `idx < trk_len`）：
 *                    聚焦步必须在本轨 LEN 之内——**不要求有音**（空步、只有 TIE 的步同样
 *                    可锁/可设条件）；LEN 之外回 NOT_FOUND（页面 `NO STEP`）且不调引擎。
 *                    焦点轨没有已记录参数同样 NOT_FOUND（`NO PARAM`），解锁时该键无锁
 *                    NOT_FOUND（`NO LOCK`）。a 越界 INVALID。
 *  两者的成功/失败写 seq_status（成功同拍重取窗口投影，fill 立即可见）。
 *
 *  5D-1a Task 4：音序命令在联动模式下由执行端接管（ADR-014 附录 A.8；LOCAL 行为不变）：
 *  CMD_SEQ_STORE    a=0 Now（控制条 LIVE）/ 1 Late（控制条 STORE）/ 2 丢弃全部草稿并回 Now。只对执行端有意义：
 *                    LOCAL 下无动作（Late 草稿是「晚点才发给设备」，本地引擎没有这个概念）。
 *  CMD_SEQ_SEND     a=轨（发这一轨的草稿）/ APP_STATE_SEQ_SEND_ALL = 全部有草稿的轨 / APP_STATE_SEQ_DISCARD | 轨 =
 *                    只丢这一轨的草稿。LOCAL 下无动作。
 *  5D-1b Task 5（ADR-014 附录 A.9）：transport / section / chain / song / pattern 工具同样由执行端接管——
 *  CMD_REC_TOGGLE（LIVE op 4）、CMD_FILL_CONTROL（GLO 层键 9 / 10）、CMD_SECTION_STORE / LOAD / REQUEST（SAVE 层键
 *  5..8 / 1..4）、CMD_CHAIN_COMMIT（先核对 loop 走带中且 SONG 未播放，否则拒绝；受理后 n ≥ 1 = LIVE op 9）、CMD_CHAIN_CANCEL 与 n = 0 的 COMMIT（设备有链 ⇒ 一条 op 9 [9, 0] 停链，
 *  上游只清 chain_n、排队的 section 保留；无链 ⇒ 只动本地态）、CHAIN_BEGIN（只动本地态）、CMD_SONG_MODE（SAVE 层
 *  键 13；与设备现行模式相同 ⇒ 无操作）、CMD_SONG_REC（键 14）、CMD_PATTERN 的 ROTATE / LENGTH / TRANSPOSE（LIVE op 8）/
 *  UNDO / REDO（op 5）；受理即 seq_status = OK。CMD_SECTION_ERASE 协议没有等价动作 ⇒ 拒绝。
 *  执行端读不到状态层的页内上下文，所以 state_apply 在联动模式下把它们展开进**交给执行端的命令副本**
 *  （调用方给的命令不改）：
 *   - CMD_TOGGLE_STEP  v = last_note（空步「开」时用的音高；0 = 还没弹过）；
 *   - CMD_FILL_STEP    a = 焦点轨、b = 聚焦步的绝对步号（焦点不在窗口内 ⇒ a = 0xFF，执行端拒绝）；
 *   - CMD_LOCK_FOCUS   a = 焦点轨、b = 绝对步号、n = last_param.id、v = 1 加锁 / 0 解锁（没有可锁的参数 ⇒ a = 0xFF）。
 *  被接管的音序命令（TOGGLE_STEP / ERASE_NOTE / STEP_EDIT / DRUM_STEP_WRITE / STEP_WRITE / SET_MICRO / SET_FILL /
 *  FILL_STEP / LOCK_* / PATTERN / REC_TOGGLE / FILL_CONTROL / SECTION_* / CHAIN_* / SONG_MODE / SONG_REC）把 seq_status 写成 OK（= 已受理下发；锁的设备侧结果由回执改写：rc 3 ⇒ FULL、2 ⇒ INVALID——
 *  回执回调经 state_link_t.seq_status_rc 在下一拍 sync 交付，见该字段）。
 *  5D-1b Task 2：CMD_STEP_WRITE a=合成轨(0..2) n=条数(1..64) p=sloop_step_batch_t[n]：一个手势改过的所有步**整批**
 *  一次提交（条目按 idx 升序、idx 不重复）。整批先校验（sloop_step_batch_valid，与 fm1_sync 映射同一份）——n ≤ 4、
 *  time ≤ 2、note / vel ≤ 127、idx < 64 且不重复；flags 取低两位
 *  （ACCENT / SLIDE）——任一条非法 ⇒ 整批不写、seq_status = INVALID（连读都不读）。LOCAL：逐条读当前步、**保留其
 *  micro / fill**、其余字段整份覆盖后 sloop_core_write_step，成功 ⇒ seq_status = OK 并同拍重取窗口投影；
 *  诊断冻结 ⇒ FROZEN（越界先于冻结，与 TOGGLE_STEP 同序）。COMPANION：整批原样交给执行端（载荷指针不拆条），
 *  受理即 seq_status = OK。它以整步为底、不读本地快照，联动下 state_apply 把它交给执行端（不走 local_based）。
 *  以**本地引擎快照**为底做读-改-写的入口（原 TRANSPORT 页；旧 STEP 页及其键盘 5D-1b 已退役；
 *  5D-2 Task 6 退役 TRANSPORT 后暂无产品调用方）须走
 *  state_apply_local_based()：它们的「读」取的是联动下冻结的本地步，不能拿去改写设备；联动下恒拒绝并把
 *  seq_status 写成 BLOCKED（= 没下发——上一次编辑留下的 OK 不得被当成这次的结果回显）。
 *
 *  5D-2 Task 2（Live 页；COMPANION 的字节映射见 fm1_sync，LOCAL 适配由 Task 3 补）：
 *  CMD_LIVE_FX     a=effect(0..26) v=on(0/1)：punch-in FX（LIVE op 3）
 *  CMD_LIVE_THROW  a=bits(0..3，1 reverb / 2 echo，0 松)：THROW（op 10）
 *  CMD_MASTER      a=0..127（127 = 交还 MASTER 旋钮）：页面 master 电平（op 11）
 *  CMD_LIVE_ROLL   a=track b=音高（鼓轨 = lane 0..15） v=level(0..3) n=down：ROLL（op 6；**无 UI**，仅映射）
 *  CMD_LIVE_ERASE  a=track b=音高（鼓轨 = lane） n=down：ERASE（op 7；**无 UI**，仅映射）
 *  CMD_DRUM_TUNE   a=lane(0..15) v=TUNE+8(0..15)：鼓音色 TUNE（op 12；另一项取设备 live 状态的解码值）
 *  CMD_DRUM_DECAY  a=lane v=DECAY+4(0..7)：同上
 *  5D-2 Task 3：LOCAL 侧这七条全部有本地动作（sloop_seq_live_fx/throw/master/roll/erase/drum_tune/
 *  drum_decay，见 sloop_seq.h）。参数越界（fx > 26、bits > 3、master > 127、track ≥ 4、lane ≥ 16、
 *  超出协议值域）⇒ 不调引擎、state_apply 回 false、置 edit_rejected（页面据此标 N/A）；诊断冻结 ⇒
 *  上游回 ESP_ERR_INVALID_STATE，同样回 false。没有「协议有、本地无」的命令级 N/A 了——仅有的
 *  本地缺口是**读口**的 CPU（本地没有音频负载计量，sloop_ui_live_cpu() 恒 0），见 DI-110。
 *  演奏（CMD_NOTE_ON/OFF、CMD_DRUM_HIT）两模式都可用：COMPANION 下执行端把它们翻成原始 MIDI
 *  音符（不是 SysEx），LOCAL 行为不变。
 */
typedef struct {
    edit_cmd_type_t type;
    uint32_t a, b;
    uint16_t v;
    const void *p; /* PARAM_BATCH=pair 数组；STEP_EDIT/DRUM_STEP_WRITE=POD；STEP_WRITE=sloop_step_batch_t 数组（仅 apply 期间有效） */
    uint32_t n;    /* CMD_SET_PARAM_BATCH / CMD_STEP_WRITE：元素个数；CMD_LOCK_SET/DEL：param */
} edit_cmd_t;

/* CMD_STEP_WRITE 的整批载荷校验（5D-1b Task 2）——LOCAL 执行端（cmd.c）与 fm1_sync 映射共用，两模式对非法批的
 * 判定须一致：命令类型、数组非空、条数 1..64，且每条 idx < 64、n ≤ 4、time ≤ REST(2)、note[k] ≤ 127、vel ≤ 127、
 * idx 不重复。只看载荷：轨、冻结与调用方的 out 容量由各执行端自查；flags 高位不判（两执行端都只取低两位）。 */
#define SLOOP_STEP_BATCH_NMAX 64u /* = 引擎步数（上游 NSTEP；editor_proto 的 EDP_NSTEP_MAX 同值） */
#define SLOOP_STEP_TIME_REST 2u  /* 步 time 的最大值 = 休止（上游 core.h 的 ST_NOTE 0 / ST_TIE 1 / ST_REST 2；editor_proto 的 EDP_ST_REST 同值） */
static inline bool sloop_step_batch_valid(const edit_cmd_t *cmd)
{
    if (cmd->type != CMD_STEP_WRITE || cmd->p == NULL || cmd->n == 0u || cmd->n > SLOOP_STEP_BATCH_NMAX) {
        return false;
    }
    const sloop_step_batch_t *batch = cmd->p;
    uint64_t seen = 0;
    for (uint32_t i = 0; i < cmd->n; i++) {
        const sloop_step_t *st = &batch[i].step;
        if (batch[i].idx >= SLOOP_STEP_BATCH_NMAX || st->n > 4u || st->time > SLOOP_STEP_TIME_REST || st->vel > 127u ||
            (seen & (1ull << batch[i].idx)) != 0u) {
            return false;
        }
        for (uint8_t k = 0; k < 4u; k++) {
            if (st->note[k] > 127u) return false;
        }
        seen |= 1ull << batch[i].idx;
    }
    return true;
}

/* 执行端（ADR-014 D1）：联动模式下 state_apply 在写本地引擎**之前**先把命令交给它。
 * 返回 true = 已接管（翻译成协议请求入队 + 乐观更新设备快照，由注入方负责），本地引擎不写；
 * 返回 false = 没有映射（步进/音序/本地存储/设置等本片不下发的命令，或参数非法）⇒ 状态层拒绝
 * （本地也不写）。调用上下文 = state_apply 的调用方任务（input / LVGL 回调 / console），**持状态锁**：
 * 实现须不阻塞（入队是非阻塞的）、不得回调 sloop_state 的写入口（互斥量不递归）、不得发固件
 * 更新帧（AGENTS §1 非目标）。载荷指针（PARAM_BATCH 的 pair 数组等）只在回调返回前有效。 */
typedef bool (*state_executor_fn)(const edit_cmd_t *cmd, void *user);

/* 存储命令的结果（app_state_t.store_status）：UI 状态行按此映射文案
 * （`STOP BEFORE SAVE` / `DRUM TRACK: NO SOUND` …）。0 表示还没有存储命令；
 * 槽号/轨号越界被拒时**不调存储 API、也不改本字段**（命令无效 ≠ 存储失败）。
 * 语义边界：存储 API 用 ESP_ERR_INVALID_STATE **同时**表示「走带中」与「存储未就绪」
 * （分区/mmap/PSRAM 缺失，见 sloop_store.h），因此 3 不是「正在播放」的充分证据；
 * 需要区分 `NO STORAGE` 的调用方必须另查 sloop_store_ready()。 */
typedef enum {
    APP_STORE_STATUS_IDLE = 0,    /* 尚无存储命令 */
    APP_STORE_STATUS_OK = 1,      /* save/load/erase 成功 */
    APP_STORE_STATUS_EMPTY = 2,   /* 槽为空（ESP_ERR_NOT_FOUND） */
    APP_STORE_STATUS_PLAYING = 3, /* 走带中**或存储未就绪**（ESP_ERR_INVALID_STATE） */
    APP_STORE_STATUS_ERROR = 4,   /* 其它失败（擦写/校验/无效格式） */
    APP_STORE_STATUS_DRUM = 5,    /* 鼓轨没有可存/可载的声音（ESP_ERR_INVALID_ARG；
                                   * 或 bank PUT 在状态层直接判鼓轨、不调存储 API） */
} app_store_status_t;

/* 最近一次音序编辑结果：blocked（CONT/目标占用）、full（锁/复制容量）与 frozen
 * （诊断冻结）必须分开；INVALID_STATE 在 sloop_seq 公共 API 中只表示 frozen。 */
typedef enum {
    SEQ_STATUS_IDLE = 0,       /* 尚无音序命令 */
    SEQ_STATUS_OK = 1,         /* 成功且详细窗口已同拍刷新 */
    SEQ_STATUS_NOT_FOUND = 2,  /* 空步/无匹配音/无 undo/空 section/无此 scene */
    SEQ_STATUS_INVALID = 3,    /* 非法轨、步、op、参数或参数值 */
    SEQ_STATUS_FULL = 4,       /* ESP_ERR_NO_MEM */
    SEQ_STATUS_BLOCKED = 5,    /* ESP_ERR_NOT_ALLOWED */
    SEQ_STATUS_FROZEN = 6,     /* ESP_ERR_INVALID_STATE */
    SEQ_STATUS_ERROR = 7,      /* 其它失败 */
} app_seq_status_t;

/* 最近一次 DSYN / FM6 patch / 采样槽命令的结果（spec §4.3）。存储 API 的 INVALID_STATE
 * 同时表示走带/冻结/未就绪三因，状态层借 sloop_seq_frozen() 与 sloop_store_ready()
 * 拆成 BLOCKED / FROZEN / ERROR；LOCKED = 选中轨不是 FM6（含鼓轨），与「值非法」分开。 */
typedef enum {
    APP_SYNTH_STATUS_IDLE = 0,    /* 尚无合成编辑命令 */
    APP_SYNTH_STATUS_OK = 1,      /* 成功（投影已同拍刷新） */
    APP_SYNTH_STATUS_INVALID = 2, /* 越界 kit/lane/field/op/slot/velocity、格式非法 */
    APP_SYNTH_STATUS_FULL = 3,    /* ESP_ERR_NO_MEM（本阶段无来源，保留口径） */
    APP_SYNTH_STATUS_BLOCKED = 4, /* 走带中（ESP_ERR_NOT_ALLOWED / 存储层 INVALID_STATE） */
    APP_SYNTH_STATUS_FROZEN = 5,  /* 诊断冻结（ENG FREEZE / SELFTEST） */
    APP_SYNTH_STATUS_LOCKED = 6,  /* 选中轨不是 FM6（含鼓轨），没有可编辑的 live patch */
    APP_SYNTH_STATUS_ERROR = 7,   /* 存储未就绪、擦写/校验失败等 */
} app_synth_status_t;

/* 最近一次设置 / 平台命令的结果（app_state_t.settings_status；P4-E spec §7）。
 * INVALID 兼表「值非法」「字段越界」与 headphone 的 NOT_SUPPORTED（本板输出路由
 * speaker-only，R19 不另设枚举值）；BLOCKED = 诊断冻结或存储未就绪（存储 API 的
 * INVALID_STATE 两义，本阶段不拆 FROZEN）。 */
typedef enum {
    APP_SETTINGS_IDLE = 0,    /* 尚无设置/平台命令 */
    APP_SETTINGS_OK = 1,      /* 成功（投影已同拍刷新） */
    APP_SETTINGS_INVALID = 2, /* 字段/值越界、输出路由不支持（NOT_SUPPORTED） */
    APP_SETTINGS_BLOCKED = 3, /* 诊断冻结或存储未就绪（ESP_ERR_INVALID_STATE） */
    APP_SETTINGS_ERROR = 4,   /* 其它失败（平台调用失败等） */
} app_settings_status_t;

/* 最近一次 SOUND 页眉命令（CMD_SET_ENGINE / CMD_SET_PRESET）的结果（app_state_t.sound_status）。
 * INVALID 兼表「轨/引擎/预置越界」与「鼓轨没有引擎与预置」（都不调引擎）；FROZEN =
 * 诊断冻结（core 的写入口对冻结静默丢弃，状态层先拒才能把原因分开）。 */
typedef enum {
    APP_SOUND_STATUS_IDLE = 0,
    APP_SOUND_STATUS_OK = 1,      /* 成功（投影已整份刷新） */
    APP_SOUND_STATUS_INVALID = 2, /* 轨号/引擎/预置越界，或目标是鼓轨 */
    APP_SOUND_STATUS_FROZEN = 3,  /* 诊断冻结（ENG FREEZE / SELFTEST） */
} app_sound_status_t;

/* 最近一次 TOOLS 命令（CMD_TOOLS）的结果（app_state_t.tools_status）。INVALID 兼表
 * 「action 越界」；BLOCKED = 选中鼓轨的 INIT SOUND（上游 page_desc 不给鼓轨这一项）或
 * SONG 播放中（arrangement_enabled）的 NEW（"STOP THE SONG FIRST"）——两者都回
 * ESP_ERR_NOT_ALLOWED，页面按「动作 × 选中轨是否鼓轨」选文案；FROZEN = 诊断冻结。 */
typedef enum {
    APP_TOOLS_STATUS_IDLE = 0,
    APP_TOOLS_STATUS_OK = 1,      /* 成功（投影已整份刷新） */
    APP_TOOLS_STATUS_INVALID = 2, /* action 越界（不调引擎）/ ESP_ERR_INVALID_ARG */
    APP_TOOLS_STATUS_BLOCKED = 3, /* 鼓轨 INIT SOUND / SONG 播放中的 NEW（ESP_ERR_NOT_ALLOWED） */
    APP_TOOLS_STATUS_FROZEN = 4,  /* 诊断冻结（ESP_ERR_INVALID_STATE） */
    APP_TOOLS_STATUS_ERROR = 5,   /* 其它失败 */
} app_tools_status_t;

/* 5B-3：FM-1 链路状态只读投影（规格 §3.1）。字段镜像三个只读接口：
 *  usb_fm1_get_status → host_ok/link/vid/pid/product/midi_interface/ep_in/ep_out/rx_frames/
 *  tx_frames/rx_drops/open_fail；fm1_session_info_cached → info_valid/version/nengines/p_count/
 *  g_count/nstep/pe0/ntrk/proto；fm1_session_stats → pings/timeouts/stray/events_total(=total)/
 *  watch_on。info_valid=0 时 version/nengines/p_count/g_count/nstep/pe0/ntrk/proto 全零（空串 / 0）：
 *  fm1_session 拆链后保留旧 INFO 值只清 valid，投影不携带陈旧字段（与 `FM1 INFO` 同义）。
 *  本层不包含任何 USB 头：数据由 main.c 注册的 provider 每拍拷进来（5C 把执行端
 *  换成 FM-1 时沿这条缝扩展）。valid 由状态层在 provider 调用后置 1（= 投影已至少填充过一次，
 *  与链路是否在无关）；未注册 provider 时整块全零、valid=false。
 *  sync（5C-3）：执行端投影——设备快照 valid/stale（fm1_state_task）与同步请求队列（fm1_ctrl_task_stats：
 *  queue_len = 环内条数含在飞）。Device 页的模式/队列/快照行与 `UI DEVICE` 读这里，sloop_ui 不直接
 *  依赖 fm1_state / fm1_ctrl；工作壳未启动时 snap_* = 0、队列计数全零。 */
typedef struct {
    bool valid;
    bool host_ok, link;
    uint16_t vid, pid;
    char product[32];
    uint8_t midi_interface, ep_in, ep_out;
    uint32_t rx_frames, tx_frames, rx_drops, open_fail;
    bool info_valid;
    char version[25];
    uint8_t nengines, p_count, g_count, nstep, pe0, ntrk, proto;
    uint32_t pings, timeouts, stray, events_total;
    bool watch_on;
    bool snap_valid, snap_stale;
    uint32_t queue_len, enqueued, acked, timed_out, dropped, dropped_on_disconnect;
    /* 回执交付缝（5D-1a 评审 I1）：锁写的设备侧结果（app_seq_status_t；0 = 没有）由 provider 写在这里，
     * 状态层在 provider 返回后写进 seq_status 并清零——fm1_ctrl 的回执回调持它自己的互斥量、不得取状态锁
     * （执行端的锁序是 state → fm1_ctrl，反向取会成环），只能经这条每拍、已在状态锁内的缝交付。
     * 投影里不留它（UI DEVICE / state_get_copy 看到的是 0）。 */
    uint8_t seq_status_rc;
} state_link_t;

/* 执行端模式（ADR-014）：LOCAL = 编辑写本地引擎（默认，开机态）；COMPANION = 编辑交给执行端
 * （FM-1），本地会话冻结。互斥：同一时刻只有一个执行端；FM-1 接入不自动切换（只提示）。 */
typedef enum { APP_MODE_LOCAL = 0, APP_MODE_COMPANION = 1 } app_mode_t;

/* 5E-2 Task 8：采样导入 job 的只读投影（provider 每拍整份覆盖）。state 的数值与
 * sloop_sample.h 的 sloop_sample_job_state_t 一致（0 idle / 1 build / 2 write /
 * 3 upload / 4 ok / 5 err）；kind 0 = FILES、1 = CHOP。 */
typedef struct {
    uint8_t state;
    uint8_t slot;
    uint8_t kind;
    uint8_t pct; /* 0..100 */
    char msg[32];
} app_sample_job_t;

/* 5E-6 Task 28：录音/UAC 采集的只读投影（provider 每拍整份覆盖）。字段与
 * sloop_rec_state_t 同义；file 是最近一次 take 的路径（无则空串）。 */
typedef struct {
    uint8_t uac, monitoring, recording, clip;
    uint32_t rate; uint8_t channels, bits;
    uint32_t frames, under, over, xrun;
    uint32_t lock; /* 监听填充度越界 [0.25 s, 1.4 s] 的边沿次数（5E-6 Task 29） */
    uint16_t peak[2]; int16_t gr_db;
    char file[64];
    /* 5E-6 Task 30：本次 take 已落盘字节（停止后与文件一致）与 +date 生效位。 */
    uint32_t bytes;
    uint8_t date;
} app_rec_t;

/* 媒体面投影（spec §3.2 的 app_media_t；patterns_rev 由后续任务追加）。 */
typedef struct {
    app_sample_job_t sample_job;
    app_rec_t rec;
} app_media_t;

/* 切到 COMPANION 那一刻的本地会话记录（ADR-014 §3/§4「冻结保留 / 原样恢复」）：从 AppState
 * 投影捕获，切回 LOCAL 时写回投影并经引擎写入口（set_mute/set_solo/select）落回引擎。
 * 正常情况下联动期间没有任何命令到达本地引擎，写回的值与引擎现值相同（LIVEHASH 不变）；
 * 记录的意义是「恢复以切换那一刻为准」，不依赖「期间没人碰引擎」的假设。
 * was_playing 只作记录：切回后走带保持停止，由用户按 PLAY（ADR-014 §4）。 */
typedef struct {
    bool was_playing;
    uint8_t selected_track;
    uint8_t mute[APP_STATE_TRACKS];
    uint8_t solo[APP_STATE_TRACKS];
} state_local_session_t;

typedef struct {
    sloop_core_snapshot_t core; /* 引擎投影：step[k][c]/dstep[c] 为**步窗列**投影
                                 * （= 引擎步 window_start+c；见 step_window_t） */
    step_window_t window;       /* 步窗（UI 局部态；默认 {0,0,16}） */
    int16_t p[SLOOP_CORE_P_COUNT]; /* 选中轨参数投影（引擎真值，sync/参数命令回读） */
    int16_t g[SLOOP_CORE_G_COUNT]; /* 全局参数投影（上一次 sync 的 song.g[]） */
    uint8_t page;               /* 当前页（app_page_t） */
    uint8_t focus_step;         /* 焦点列 = 步窗列（0..window_len-1）；Sequencer 页的选中步（TRANSPORT 页 5D-2 退役） */
    uint8_t focus_track;        /* 焦点轨（0..3） */
    uint8_t last_note;          /* 最近演奏音；0 = 还没弹过（note 0 不记忆） */
    uint8_t layer_held;         /* 层键位掩码（APP_LAYER_*，InputManager 写、UI 读） */
    uint8_t store_status;       /* 最近一次存储命令的结果（app_store_status_t） */
    uint8_t seq_status;         /* 最近一次音序命令的结果（app_seq_status_t） */
    sloop_rec_snapshot_t rec;   /* 录音状态投影（sloop_seq_rec_read；一次性 take 结果
                                 * 在 sync/命令重取时被消费，见 sloop_seq.h） */
    sloop_song_snapshot_t song; /* arranger 只读投影（enabled/running/index/bar/ready/live/
                                 * dirty/chain/srec + 16 项顺序）：SONG 页的状态行读这里，
                                 * 不直接碰上游全局（Task 8） */
    uint8_t synth_status;       /* 最近一次合成编辑命令的结果（app_synth_status_t） */
    sloop_dsyn_snapshot_t dsyn; /* DSYN 投影（按 kit/lane 选择；dirty = DSU 记账） */
    sloop_fm6_patch_snapshot_t fm6p; /* FM6 live patch 投影（选中轨；engine_ok=0 即锁定） */
    /* P4-E Task 4：settings 生效副本投影（sloop_store_settings()；dirty = 待落盘）与平台
     * 设置投影（HAL 的 RAM 三值 + nvs_dirty）。init / sync / 整份刷新各读一次，对应命令
     * 成功时同拍重取；UI 不直接读 store/HAL。 */
    struct {
        uint8_t palette, lowcut, zoom, lights, theme_on, theme_valid, reso, dirty;
        char theme_name[9];
    } settings;
    struct {
        uint8_t bright, vol, out, nvs_dirty; /* bright 10..100 / vol 0..100 / out 0|1 */
    } sys;
    app_settings_status_t settings_status;   /* 最近一次设置/平台命令的结果 */
    /* P4-E Task 7：SELFTEST chip 的请求与最近一次结果。req 是深度 1 的邮箱，由
     * CMD_SELFTEST_RUN 置位、main 的一次性 worker 用 state_take_selftest_request()
     * 消费；done=0 表示尚无结果或正在运行。ran/failed 是 core 运行器的实际计数，
     * 不假定全量用例数；ran=0 表示没有可用结果。 */
    uint8_t selftest_req, selftest_done;
    uint8_t selftest_unavailable; /* main 的 worker 创建失败：请求立即 FAIL，不排队 */
    uint32_t selftest_ran, selftest_failed;
    /* P4-F Task 5：SOUND 页投影 = **选中轨**的引擎/预置下标、预置数与名字（鼓轨 = kit 名，
     * drum=1；声音来自用户预置时 user = slot+1、preset_name = "USER nn"）。init / sync /
     * 整份刷新 / 选轨各读一次；换引擎/换预置命令成功后同拍重取（两者都清 user）。
     * UI 只读本块，不读上游 ENGINES[]。 */
    sloop_sound_snapshot_t sound;
    uint8_t sound_status; /* 最近一次 CMD_SET_ENGINE/PRESET 的结果（app_sound_status_t） */
    /* P4-F Task 6：TOOLS 的结果与「焦点轨上最后碰过的参数」（CMD_LOCK_FOCUS 的锁参数；
     * id=0xFF = 还没有）。契约见上方 P4-F Task 6 段。 */
    uint8_t tools_status; /* 最近一次 CMD_TOOLS 的结果（app_tools_status_t） */
    struct {
        uint8_t track, id;
    } last_param;
    /* 5B-3：FM-1 链路只读投影（Device 页读这里，不直接读 usb_fm1）。state_sync_from_engine
     * 每拍在状态锁内调用已注册的 provider 整份覆盖；未注册 ⇒ 全零、valid=0。 */
    state_link_t link;
    /* 5E-2 Task 8：采样导入 job 投影（provider 每拍整份覆盖；未注册 ⇒ 全零）。
     * 5E-6 Task 28：录音/UAC 采集投影（同一次 provider 覆盖；命名避开上面的音序录音 rec）。 */
    app_sample_job_t sample_job;
    app_rec_t media_rec;
    /* 5C-3 Task 1（ADR-014）：执行端模式、本地会话冻结记录与联动模式的拒绝结果。
     * edit_rejected = 最近一次命令在联动模式被拒绝（执行端回 false / 未注册执行端）——本地
     * 引擎也没有写；下一次被应用（本地或被接管）的命令清零。UI/console 据此提示。 */
    app_mode_t mode;
    state_local_session_t local;
    uint8_t edit_rejected, edit_rejected_type; /* type = edit_cmd_type_t */
    /* 5D-2 Task 3：LOCAL 的 Live 读口投影（sloop_seq_live_read；init 与每拍 sync 各取一次）。
     * COMPANION 下页面读设备快照（fm1_state 的 live 块），本块不被使用——它照旧是本地引擎的
     * 值（本地引擎在联动期间冻结/静音，值不变）。字段编码与 edp_live_t 的对应项相同
     * （punch = 解码后的效果号，−1 = 无、0..26 = 效果；线上是效果 + 1 且 0 = 无、throws = 1/2 位、
     * master = 0/电平+1、recs = 轨位掩码、
     * meter = 8 log2|peak|）。本地没有 CPU 计量 ⇒ 这里没有 cpu 字段（读口恒 0 = N/A）。 */
    sloop_live_t live;
} app_state_t;

/* layer_held 的位义（ADR-006 层键）：InputManager 维护，UI 显示提示用。 */
#define APP_LAYER_FX   0x01u /* Sym */
#define APP_LAYER_EDIT 0x02u /* Aa：擦除聚焦步音符 */
#define APP_LAYER_SEL  0x04u /* Ctrl：1–4 选轨 */
#define APP_LAYER_GLO  0x08u /* Alt：1–4 静音 / 5–8 独奏 */

typedef enum {
    /* APP_PAGE_PLAY（= 0）是**空位常量**（5D-2 Task 6 退役 PLAY 页：启动页/ESC 落点改为
     * SEQUENCER，信息与音符闪现框随页删除）：不注册任何页面、不进组表，console `UI play` /
     * `UI 0` 回 `UI ERR page`；保留枚举值是为了让其后既有页 id 不移位。 */
    APP_PAGE_PLAY, APP_PAGE_TRACKS,
    /* APP_PAGE_STEP（= 2）是**空位常量**（5D-1b 退役旧 STEP 页：Sequencer 页取代）：不注册任何页面、
     * 不进组表，console `UI step` / `UI 2` 回 not_registered；保留枚举值是为了让其后既有页 id 不移位
     * （工程/脚本/日志里的页号照旧）。 */
    APP_PAGE_STEP,
    /* APP_PAGE_TRANSPORT（= 3）是**空位常量**（5D-2 Task 6 退役 TRANSPORT 页：走带/pattern 工具并入
     * Sequencer 与 Live 页）：不注册任何页面、不进组表，console `UI transport` / `UI 3` 回 `UI ERR page`。 */
    APP_PAGE_TRANSPORT,
    /* 参数页（sloop_ui 的策展布局表注册；id 与页签顺序一致）。
     * APP_PAGE_ANALOG 自 P4-F Task 5 起是 **SOUND** 页（通用引擎页，取代原 ANALOG 与
     * FM6 两页；页 id 与数值不变）。APP_PAGE_FM6（= 7）只是**空位常量**：独立 FM6 页
     * 已删除、该 id 不再注册任何页面，保留枚举值是为了让 SAMPLE 及其后的既有页 id
     * 不移位（工程/脚本/日志里的页号照旧）；它不是 SOUND 的别名——console 的
     * `UI fm6` / `UI analog` 两个页名才是 SOUND 的别名。 */
    APP_PAGE_GLOBAL, APP_PAGE_FX, APP_PAGE_ANALOG, APP_PAGE_FM6, APP_PAGE_SAMPLE,
    /* FILE 组（P4-B：Task 10 扩 id、Task 11 组模型、Task 12 注册页面与页签） */
    APP_PAGE_PROJECTS, APP_PAGE_PRESETS,
    /* SONG 编排页（P4-C Task 11：独立顶层组 `SONG`，页签顺序在 SEQ 与 FILE 之间；
     * id 排在最后，既有页 id 不变） */
    APP_PAGE_SONG,
    /* SYNTH 组（P4-D Task 8：SAMPLE 参数页移入该组；DSYN/FM6P 是 P4-D 的合成编辑页，
     * Task 9/10 填实体，本任务先注册占位页） */
    APP_PAGE_DSYN, APP_PAGE_FM6P,
    /* SYS 组（P4-E Task 6）：SYSTEM 设置页。 */
    APP_PAGE_SYSTEM,
    /* 参数页 chip 框架（P4-F Task 4）：MOD / SCALE / VOICE 三页，属 EDIT 组；id 追加在
     * 最后、不接在 GLOBAL..SAMPLE 的参数页段之后（既有页 id 不变；布局表按 id 查找，
     * page_layout.c 不再依赖参数页连续）。 */
    APP_PAGE_MOD, APP_PAGE_SCALE, APP_PAGE_VOICE,
    /* TOOLS 页（P4-F Task 6）：MIX 组的第 3 张子签（CLEAR SEQ / INIT SOUND / NEW）；id 追加在
     * 最后，既有页 id 不变。 */
    APP_PAGE_TOOLS,
    /* DEVICE 页（5B-3）：FM-1 链路状态的只读信息页，SYS 组的第二张子签；id 追加在最后。 */
    APP_PAGE_DEVICE,
    /* SEQUENCER 页（5D-1a）：Sloop Go 式鼓格 + 控制条，SEQ 组首张子签；id 追加在最后。 */
    APP_PAGE_SEQUENCER,
    /* LIVE 演奏页（5D-2 Task 4）：工具条 + 混音卡 + 27 punch 垫，SEQ 组的第二张子签（5D-2 Task 6
     * 起 SEQ = {SEQUENCER, LIVE}）；id 追加在最后。 */
    APP_PAGE_LIVE,
    /* PATTERNS 页（5E-5 Task 24）：MIDI pattern 库（钢琴/鼓两个入口），SEQ 组的第三张子签；
     * id 追加在最后。RECORDER（5E-6 Task 31）现在只占位常量、不注册任何页面。 */
    APP_PAGE_PATTERNS, APP_PAGE_RECORDER,
} app_page_t;
_Static_assert(APP_PAGE_RECORDER + 1 == APP_STATE_PAGES,
               "app_page_t 与 APP_STATE_PAGES 不同步（加页须同时更新两者）");
_Static_assert(APP_PAGE_SAMPLE - APP_PAGE_GLOBAL + 1 == 5u,
               "既有参数页 id 段（GLOBAL..SAMPLE）连续；MOD/SCALE/VOICE 追加在段外末尾");

/* 「有音」判定，与上游 seq.c 的 sp_on 同口径：n>0 且 time==NOTE（ST_NOTE=0）；
 * n>0 但 time 为 TIE/REST 的步算「空」。状态层的步切换与 Sequencer 页合成步带渲染共用本
 * 判定，两侧口径不得各写一份。 */
static inline bool state_step_is_on(uint8_t n, uint8_t time)
{
    return n > 0 && time == 0;
}

/* 初始化（设备上同时建互斥；须在引擎 init 之后、任何 apply/read 之前调用）。 */
void state_init(void);
/* 执行一条编辑命令：引擎调用 + AppState 投影同步更新。写路径有两条——input 任务
 * 的编辑写（本函数）与 UI 任务的局部态写（state_set_*），都由内部互斥串行化。
 * 返回 true = 已应用（LOCAL：本地引擎；COMPANION：被执行端接管）；false = 没有映射、
 * 被拒绝（本地引擎也未写，app_state_t.edit_rejected=1）。LOCAL 下几乎恒 true：越界参数
 * 由各命令自行忽略；5D-2 的 Live 页命令（CMD_LIVE_FX … CMD_DRUM_DECAY）在 LOCAL 下受理并写
 * 本地引擎，参数越界与诊断冻结才回 false。cmd == NULL 回 false、不改任何状态。 */
bool state_apply(const edit_cmd_t *cmd);
/* 以本地引擎快照为底的读-改-写入口（5D-1a；原调用方 = TRANSPORT 页的步编辑——该页 5D-2 Task 6 退役后
 * 暂无产品调用方，接口与 host 用例保留；旧 STEP 页与其键盘 5D-1b 已退役）：
 * 这些页先读 state_get_copy 的本地步再改再写，联动下读到的是冻结的本地步——拿去下发就会用本地数据覆盖设备。
 * 所以联动模式下恒拒绝（与执行端无映射同一出口：edit_rejected 置位、本地不写、回 false）；音序命令另把
 * seq_status 写成 BLOCKED（被接管的命令才有「结果」：上一次编辑的 OK 不能留给这次回显），其余命令不动它；
 * LOCAL 下与 state_apply 完全相同。走 view 步读口（设备步为底）的 Sequencer 页用 state_apply。 */
bool state_apply_local_based(const edit_cmd_t *cmd);
/* 从执行端拉取快照并合并（UI 定时器 30–60ms 调用）。 */
void state_sync_from_engine(void);
/* 互斥复制一份当前 AppState；UI 只读副本。 */
void state_get_copy(app_state_t *out);
/* 互斥复制步窗（当前 bank/窗口起点/列数）。 */
void step_window(step_window_t *out);

/* 5C-3 Task 1（ADR-014）：执行端与模式。
 * state_set_executor：注册联动模式的执行端（main.c 是唯一注册方；fn == NULL 注销）。只在
 * COMPANION 下被 state_apply 调用；LOCAL 下永不调用。注册/注销不改模式。
 * 不经执行端、两模式都照常本地处理的命令（Tab5 设置/UI/诊断，不是 FM-1 会话编辑）：
 * CMD_SETTINGS_SET、CMD_SET_WINDOW、CMD_SYS_BRIGHT/VOLUME/OUTPUT、CMD_SELFTEST_RUN。
 * state_set_mode：LOCAL → COMPANION = 冻结：记录本地会话（app_state_t.local）、停本地走带
 * （sloop_core_play(false)）、本地引擎输出静音（sloop_core_output_mute(true)）；COMPANION →
 * LOCAL = 恢复：记录里的 mute/solo/选中轨经引擎写入口写回并解除静音，走带保持停止。
 * 同模式重复调用与越界值都是空操作。断线不改模式（ADR-014 §6，由调用方处理）。
 * state_mode：当前模式的窄读（console `SYNC MODE` 回显）。 */
void state_set_executor(state_executor_fn fn, void *user);
/* ADR-015 §5：模式切换的音频钩子（main.c 注册 sloop_rec_monitor）。
 * 进 COMPANION：本地输出静音、停走带**之后**调用（to = COMPANION，开监听）；
 * 回 LOCAL：调用（to = LOCAL，关监听）**之后**才恢复会话并解除静音。
 * 两条路径都在状态锁内执行，实现必须非阻塞（只置标志）、不得 vTaskDelay、
 * 不得回调状态写入口；这样与并发模式切换串行化。fn == NULL 注销（行为与无钩子一致）。 */
typedef void (*state_mode_audio_fn)(app_mode_t to, void *user);
void state_set_mode_audio(state_mode_audio_fn fn, void *user);
void state_set_mode(app_mode_t mode);
app_mode_t state_mode(void);

/* UI 局部态写入口（UI 任务的写路径：无 EditCmd 语义，不进引擎/远端）。
 * state_apply 是 input 任务的编辑写路径；两者都走内部互斥。 */
void state_set_page(uint8_t page);
/* 写焦点：track < 4；step 是**窗口列**，须 < window_len（窗口外的隐藏列被忽略，
 * 焦点不会落在不可见的列上）。窗口缩小后旧焦点由 CMD_SET_WINDOW 夹到窗口内。 */
void state_set_focus(uint8_t track, uint8_t step);
/* 写 DSYN 的 kit/lane 选择（UI 局部态；console `UI DSYN KIT/LANE` 与页面 chip 共用）：
 * 越界钳到 0..3 / 0..15，并在同一把状态锁内按新选择重取 dsyn 投影（22B + name/crush/
 * src/dirty）——TAP 之后的 STATE SNAP/旋钮立即看到新选择，不等下一拍 sync。 */
void state_set_dsyn_select(uint8_t kit, uint8_t lane);
void state_set_layer(uint8_t mask);

/* 窄读访问器（P4-F Task 5 评审 R10）：UI 的点击/键盘回调在 LVGL 任务里跑（栈只有几 KB，
 * app_state_t ≈1.7KB），为读一两个投影字段不值得在栈上放整份副本。取值与 state_get_copy
 * 的副本同源（同一把状态锁内的字节/短读），行为不变；越界 id 回 0。
 *  - state_selected_track：选中轨（0..3）
 *  - state_selected_engine：选中合成轨的引擎号；鼓轨（轨 3）没有引擎，回 0
 *  - state_read_p / state_read_g：选中轨的参数投影 p[id] / 全局投影 g[id]
 *  - state_read_sound：sound 块（49B；选中轨的引擎/预置/kit 名）
 *  - state_sound_status：最近一次 CMD_SET_ENGINE/PRESET 的结果（app_sound_status_t） */
uint8_t state_selected_track(void);
uint8_t state_selected_engine(void);
/* layer_held（层键位掩码）：InputManager 每次按键都要读它来选层，用窄读而不是整份副本
 * （输入任务栈上只留一份 app_state_t 给真正需要快照的动作，R13）。 */
uint8_t state_read_layer_held(void);
int16_t state_read_p(uint8_t id);
int16_t state_read_g(uint8_t id);
void state_read_sound(sloop_sound_snapshot_t *out);
/* 5D-2 Task 3：Live 读口投影的窄读（LOCAL；COMPANION 的页面读设备快照，不用这里）。取值与
 * state_get_copy 的 live 块同源——投影在每拍 sync 里取好，本函数只拷一行；out == NULL 无操作。 */
void state_read_live(sloop_live_t *out);
/* 录音/fill 投影的窄读（5D-2 Task 4）：fill_held / fill_arm 是 Live 页 PERF 列的显示位。读的是
 * state_sync_from_engine 每拍拍好的那份——**不**另外调 sloop_seq_rec_read（那会消费一次性
 * ft_bars / rec_go）。out == NULL 无操作。 */
void state_read_rec(sloop_rec_snapshot_t *out);
uint8_t state_sound_status(void);
/* 最近一次音序命令的结果（app_seq_status_t）；5D-1a Task 3：Sequencer 页鼓格编辑在 LVGL 回调与
 * 输入任务里都要回读它，不为此放整份副本。 */
uint8_t state_read_seq_status(void);

/* 取走一次 SELFTEST 请求（1 = 有请求，取后清零）；worker 完成后写回实际计数并置 done。 */
bool state_take_selftest_request(void);
void state_set_selftest_result(uint32_t ran, uint32_t failed);
/* main 在 worker 创建后上报可用性；false 时 CMD_SELFTEST_RUN 立即写 0/0 FAIL。 */
void state_set_selftest_available(bool available);

/* 5B-3：注册 FM-1 链路投影的只读提供者（main.c 是唯一注册方）。state_sync_from_engine 每拍在
 * 状态锁内调用 fn(&link) 整份覆盖投影——fn 必须**整结构体写入**（不保留旧值）、只做内存读、
 * 不阻塞（三个只读接口都是 spinlock 保护的结构体拷贝）；valid 由状态层在调用后置 1，fn 写入
 * 的 valid 被覆盖。注册本身不改投影（等下一拍 sync）；fn == NULL 注销并**立即**清零投影。 */
void state_set_link_provider(void (*fn)(state_link_t *out));

/* 5E-2 Task 8：媒体投影 provider（main.c 是唯一注册方）。state_sync_from_engine 每拍在
 * 状态锁内调用 fn(&media) 并只采纳 sample_job；fn 必须整份写入、只做内存读、不阻塞
 * （sample_job_status 的内部临界区）。fn == NULL 注销并立即清零投影。 */
void state_set_media_provider(void (*fn)(app_media_t *out, void *arg), void *arg);

/* LOCAL 采样导入执行端（main.c 注册 sample_job_import 的包装）：CMD_SAMPLE_IMPORT 通过
 * 校验后，在状态锁内以**栈上拷贝**的路径调用它。实现只入队（拷路径 + 置 BUILD）并立即
 * 返回；文件解码/组装/写槽由调用方在 state_apply 返回后 pump（实现不得再取状态锁、
 * 不得在状态锁内做文件 I/O）。fn == NULL ⇒ 命令回 ERROR（没有本地导入通道）。 */
typedef bool (*state_sample_import_fn)(uint8_t slot, uint8_t kind, const char *path, void *user);
void state_set_sample_import(state_sample_import_fn fn, void *user);

/* 采样 job 投影的窄读（与 state_get_copy 的 sample_job 同源；out == NULL 无操作）。 */
void state_read_sample_job(app_sample_job_t *out);

#endif
