/*
 * Sequencer 页（5D-1a Task 2/3/4；规格 docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md
 * §3.5/§3.6，ADR-010 音序语义、ADR-014 附录 A.8）：Sloop Go SequencerScreen 的鼓格 + 控制条。Task 2 只读
 * 渲染；Task 3 鼓格手势与键盘编辑；Task 4 控制条动作与 Now / Late（Sloop Go 的 Live / Store）：
 *  - 编辑一律 state_apply：LOCAL 写本地鼓步；COMPANION 由执行端下发（Now 立即入队）或写进 Late 草稿
 *    （不下发）——页面不分叉，读的都是 view 步读口（Late 下它返回草稿）；
 *  - 控制条：LIVE/STORE 芯片切模式（TAP 回显 `-> SEQ mode live|store|dialog`）、SEND（Store 下出现：把选中轨的
 *    草稿整份发出）、CLEAR（两段式确认：再点一次才清）、FIT（横滚归零）、-12/+12 禁用态（5D-1b）；
 *  - 步编辑对话框（5D-1b Task 8；文末「步编辑对话框」）：第二行 `STEP n` 打开选中步——合成轨 = LENGTH / REST·TIE·
 *    ACCENT·SLIDE / 屏上钢琴 C3..B4 / NUDGE / FILL / 锁列表 + 锁选择器，鼓轨 = 16 lane × ON·LVL·RAT；整页压暗 +
 *    一张自绘卡片（≈视口 96%×90%，没有 LVGL 对象），模态规则同下（←/→ = 上一步·下一步、esc 关闭）。
 *  - Store → Live 且还有草稿 ⇒ 页内模态对话框 SEND ALL / DISCARD / CANCEL（画在网格层上；←/→ + ENTER 可操作）。
 *    模态对键盘同样成立（input.c：层键与 ←/→/ENTER 之外的全局键一律吞掉；esc = CANCEL）；对话框的前提是 Late——
 *    切回 Now / 断线 / Sym+enter 去 LOCAL（sloop_ui_seq_late 变 false）⇒ 下一拍自动关闭，选项函数在 COMPANION 之外回 LOCAL。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 * - 控制条 y∈[0,108)：第一行 y∈[0,68) 不变——轨色块 + `T1`/`DRM` + 引擎·预置 / kit 名、`LIVE` 芯片
 *   （Store 下换成 `STORE` 并在右侧出现 `SEND`）、`CLEAR`、`FIT`、`-12`/`+12`（禁用态），右贴状态行
 *   `LEN n | drafts a,b | queue n`（草稿轨号，无草稿 = 0）；第二行 y∈[68,108)：合成轨是卷帘的工具条
 *   （`SEL` `DEL` `♪` `Q` `TIE` `R−` `R+`，page_seq_roll.c；鼓轨只画底），右侧 x ≥ 960 是提示文案区——有提示时
 *   顶替 ≈2.4s（`STEP n <lane> <ON|OFF|力度>`、`STEP n <音名> ADD|DEL`、模式 / 发送 / 清空 / 工具条的结果）；
 * - 网格视口 y∈[108,648)、x∈[0,1280)：滚动容器横跨整页；内容区 x∈[64,1280)——左 64px 是键列 / lane 名列
 *   （固定不滚），右侧是网格：26px 步号表头 + 16 行 × 该轨 LEN 列。格宽 Fit = clamp((1280−64)/16, 4, 64) = 64；
 *   内容宽 = 64 + LEN × 格宽，超出视口靠容器横滚（默认停在步 0）。鼓轨只横滚（`LV_DIR_HOR`）。
 * - 合成轨 = 钢琴卷帘（5D-1b Task 4 / 6a；Sloop Go SequencerScreen.kt:1022 `PianoRoll`；视图、命中、工具态、
 *   点按与键盘音高光标都在 page_seq_roll.c）：128 行（音高 127 在顶）× LEN 列，行高 ∈ {8,12,16,22,32,44}
 *   （FIT 选档、R−/R+ 逐档换，页内局部态不持久化），容器两轴滚（`LV_DIR_ALL`）。`s_names` 隐藏，键列
 *   （黑键行更深、C 行粗线 + 音名）与步号表头在 grid_draw 里按视口**粘性**绘制（不透明，盖住滚到底下的内容）。
 *   点空格加音 / 点音符删整音（一条 CMD_STEP_WRITE）、选择态点音切选择位，走同一命中模型与 gesture_click；
 *   拖动（移动 / 时值 / 起点 / 选择态群移与拷贝拖 / 框选）、Q 的量化与 ±12 是 page_seq_roll 的手势状态机
 *   （5D-1b Task 6b）：这里只管按压生命周期与「本次按压容器滚不滚」。
 *
 * 命中模型：seq_hit() 由布局宏 + 容器当前横滚量反算 (step, lane)——绘制用同一组宏正算格矩形，
 * 没有第二份坐标。console `TAP`、网格/lane 名对象的触摸回调、键盘光标共用下面的动作函数。
 *
 * 手势（Sloop Go SequencerScreen.kt:695-816 的语义；状态机见「手势」段）：
 * - 点格 = 切换该 lane（读-改-写一条 CMD_DRUM_STEP_WRITE；开 ⇒ 该 lane lvl=NORM、rat=x1）；
 *   点表头 = 选中步（列高亮）；点 lane 名 = 选中 lane；
 *   选中步落在步窗内时同步状态层焦点（page_seq_update）——TRANSPORT 页的聚焦步字段由此定位（旧 STEP 页退役）；
 * - 长按（LVGL 阈值 400ms）亮格 + 上下拖 = 力度 4 档（每档 30px；档序 GHOST→SOFT→NORM→HARD，
 *   上拖加档），每换一档写一步、格即时按新力度透明；
 * - 长按空格 = 拖画：首格立即置 on，手指进入新格（不插值）即置 on；
 * - 长按手势起手后横滚容器在本次按压内不滚（scroll_dir 置 NONE，松手恢复）；长按前的普通拖动
 *   （>16px）仍是容器的横滚，之后的松手不算点击；
 * - 卷帘（合成轨）：按在音符上（任意缘）/ 选择态的空格 ⇒ 容器本次按压不滚——越阈即起手：非选择态音身 = 移动、
 *   右缘 = 时值、len>1 左缘 = 起点；选择态音符 = 群移（未选中的先入选择）、空格 = 框选；长按空格 = 框选立即
 *   起手、选择态长按音符 = 拷贝拖；松手提交一条 CMD_STEP_WRITE，丢失按压 / 换轨只取消。非选择态空格的拖动
 *   仍是容器滚动。长按不算点击；点击与 TAP 共用 page_seq_roll_tap（非选择态加 / 删、选择态切选择位 / 清选择）；
 * - 整 lane 拖动（Sloop Go 的长按 lane 名）留 5D-1b：它要读/写整条 lane 的 64 步与预览。
 *
 * 数据：全部经 view.h 的步读口（sloop_ui_selected_track / _seq_len / _steps_valid / _step，绝对步
 * 0..63，不用 sloop_state 的 16 列步窗），COMPANION 下即 FM-1 步数据源（Late 下是有草稿的轨的草稿）——
 * 编辑路径不出现 mode，只有控制条的 LOCAL 判定与拒绝提示读它。播放头 = AppState 的 core.step_pos[轨]，
 * 按 `pos % LEN` 落列、只在走带中画。
 *
 * EDIT 层步工具（原 STEP 页迁入，ADR-006；逻辑见文末「EDIT 层步工具」）：Aa+k / Aa+l 把「本轨最后碰过的参数」
 * 锁到光标步 / 解锁，Aa+9（或 Aa+;）循环该步的 fill 条件，Aa+a–g 按音级擦除光标步的音。目标 = 选中轨 ×
 * 页内选中步（绝对步 0..LEN−1，不经状态层的 16 列步窗），读 view 步读口、写 state_apply（COMPANION 下
 * 由执行端下发，两模式同一行为）；结果进状态行提示邮箱（console `KEY` 回显同源）。
 *
 * 内存（账本 §0.5：STEP 退役后 TRANSPORT 留在 SEQ 组期间，SEQ→FILE / SEQ→SONG 的实测过渡余量 ⇒ 本页实测
 * 池增量须 ≤≈2KB）：四个无样式自绘 lv_obj（控制条 / lane 名列 / 滚动容器 / 网格），文字全部在
 * DRAW_MAIN 里 lv_draw_label 直画，不建 label；步数据与文本缓冲在 PSRAM 静态区。
 *
 * 脏检查：update 每拍把整轨步读进 s_steps 并与上一拍逐字节比较。控制条与网格各有自己的键，变了才
 * 失效各自的对象；只有播放头移动时只失效新旧两列。步数据不可读（COMPANION 初载中 / 快照不可用）
 * 时网格画提示行、格不画。
 */
#include "page_seq.h"
#include "page_seq_roll.h"

#include <esp_attr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "param_ids.h"
#include "seq_notes.h"
#include "sloop_ui.h"
#include "theme.h"
#include "view.h"

/* ---- 布局宏（网格 / 卷帘的视口、表头、格宽在 page_seq_roll.h；这里只剩控制条；页面区相对坐标） ---- */
/* 控制条 */
#define SEQ_BAR_PAD 16
#define SEQ_BAR_BTN_Y 18
#define SEQ_BAR_BTN_H 32
#define SEQ_BAR_RADIUS 8
#define SEQ_BAR_GAP 8
#define SEQ_TRACK_SW 10 /* 轨色块宽 */
#define SEQ_TRACK_X (SEQ_BAR_PAD + SEQ_TRACK_SW + 8)
#define SEQ_TRACK_W 48
#define SEQ_VOICE_X (SEQ_TRACK_X + SEQ_TRACK_W)
#define SEQ_VOICE_W 280
#define SEQ_BTN_X0 368
#define SEQ_STATUS_X 900
#define SEQ_STATUS_W (SEQ_W - SEQ_BAR_PAD - SEQ_STATUS_X)
/* 控制条按钮的点击区 = 按钮矩形（绘制与命中共用 bar_btn_x + k_btn_w）*/
#define SEQ_BAR_BTN_HIT_H SEQ_BAR_BTN_H

/* 「未发送的 Store 草稿」对话框：盖在网格视口正中（绘制用 s_scroll 的屏幕坐标，命中用页面区坐标——同一组宏）*/
#define SEQ_DLG_W 620
#define SEQ_DLG_H 150
#define SEQ_DLG_TITLE_H 56
#define SEQ_DLG_PAD 12
#define SEQ_DLG_BTN_W 184
#define SEQ_DLG_BTN_H 44
#define SEQ_DLG_BTN_GAP 16
#define SEQ_DLG_X (SEQ_VIEW_X + (SEQ_VIEW_W - SEQ_DLG_W) / 2)
#define SEQ_DLG_Y (SEQ_VIEW_Y + (SEQ_VIEW_H - SEQ_DLG_H) / 2)
#define SEQ_DLG_BTN_Y (SEQ_DLG_Y + SEQ_DLG_TITLE_H + SEQ_DLG_PAD)
#define SEQ_DLG_BTN_X(i) \
    (SEQ_DLG_X + (SEQ_DLG_W - (3 * SEQ_DLG_BTN_W + 2 * SEQ_DLG_BTN_GAP)) / 2 + (i) * (SEQ_DLG_BTN_W + SEQ_DLG_BTN_GAP))

#define SEQ_ROWS SLOOP_UI_LANES
#define SEQ_ROW_H ((SEQ_VIEW_H - SEQ_HDR_H) / SEQ_ROWS) /* 鼓轨：32 */
#define SEQ_CELL_INSET 1
#define SEQ_CELL_RADIUS 4
#define SEQ_CELL_PAD 4 /* ratchet 线与格上下缘的距离 */

#define SEQ_FONT_BAR (&lv_font_montserrat_16)
#define SEQ_FONT_GRID (&lv_font_montserrat_14)
#define SEQ_TEXT_LEN 48

/* 手势 / 光标 */
#define SEQ_DRUM (APP_STATE_TRACKS - 1u)
#define SEQ_MOVE_PX 16     /* 按下后移动超过它：不再是点击，长按也不接手势（规格的移动阈） */
#define SEQ_LVL_STEP_PX 30 /* 力度拖动：每档 30px（Sloop Go 30dp） */
#define SEQ_HINT_MS 2400   /* 提示在状态行顶替的时长 */
#define SEQ_CLEAR_ARM_MS 3000u /* CLEAR 的「再点一次」窗口：超时或点了格就重新确认 */
/* 力度拖动的档序（Sloop Go DRUM_LV_ORDER）：上拖加档；k_lvl_rank 是它的逆表 */
static const uint8_t k_lvl_order[4] = {1, 2, 0, 3};
static const uint8_t k_lvl_rank[4] = {2, 0, 1, 3};
static const char *const k_lvl_name[4] = {"GHOST", "SOFT", "NORM", "HARD"};
/* 力度码的名字（view.h：0 NORM / 1 GHOST / 2 SOFT / 3 HARD）——鼓步对话框的 LVL 芯片与提示按**码**取；上面的
 * k_lvl_name 是长按拖动的档序表（k_lvl_order 的下标），两者下标含义不同。 */
static const char *const k_lvl_code[4] = {"NORM", "GHOST", "SOFT", "HARD"};
/* 鼓格写的结果码（页内提示与 sloop_tap_result_t.err 同值）：0 成功；1..7 = app_seq_status_t；
 * 9 执行端拒绝（没下发、本地也没写：设备快照不可用 / 入队或载荷池整组预检没过）；10 步数据不可读 */
#define SEQ_ERR_REJECTED SLOOP_SEQ_ERR_REJECTED
#define SEQ_ERR_UNAVAILABLE SLOOP_SEQ_ERR_UNAVAILABLE

/* Now/Late（Sloop Go 的 Live/Store；规格 §3.5）。真值在 fm1_state（sloop_ui_seq_late），页面只留一份用于绘制的
 * 镜像：update 每拍同步，动作函数切换成功后立即改写——紧随其后的 TAP 才能按新布局（SEND 占位）命中。 */
typedef enum { SEQ_NOW = 0, SEQ_LATE = 1 } seq_store_t;

static const char *const k_btn_text[SLOOP_SEQ_BTN_COUNT] = {"LIVE", "SEND", "CLEAR", "FIT", "-12", "+12"};
static const int32_t k_btn_w[SLOOP_SEQ_BTN_COUNT] = {88, 80, 96, 72, 64, 64};

static EXT_RAM_BSS_ATTR lv_obj_t *s_bar;
static EXT_RAM_BSS_ATTR lv_obj_t *s_names;
static EXT_RAM_BSS_ATTR lv_obj_t *s_scroll;
static EXT_RAM_BSS_ATTR lv_obj_t *s_grid;
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps[SLOOP_UI_NSTEP];
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps_prev[SLOOP_UI_NSTEP];
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps_buf[SLOOP_UI_NSTEP]; /* 整轨读入的暂存 */
static EXT_RAM_BSS_ATTR seq_store_t s_store;
/* 对话框（seq_dlg 值；输入任务与 LVGL 回调都写）、CLEAR 的两段式确认、FIT 请求：都是字节写；FIT 只能由 update
 * （LVGL 上下文）执行滚动，TAP / 键盘只置请求 */
static EXT_RAM_BSS_ATTR uint8_t s_dialog;
static EXT_RAM_BSS_ATTR bool s_clear_armed;
static EXT_RAM_BSS_ATTR uint32_t s_clear_tick;
static EXT_RAM_BSS_ATTR bool s_fit_req;
/* 最近一拍渲染用的键（draw 只读它）；playhead = 播放头列，0xFF = 无；hint 0 无 / 1 提示 / 2 错误；
 * rh = 本拍的行高（鼓轨 = SEQ_ROW_H；卷帘 = s_rh）——行高档变了整格重画；pitch = 卷帘的键盘音高光标；
 * rev = 卷帘工具态 / 选择的版本号（page_seq_roll_rev：工具条按钮态、选中描边、TIE 线、音高光标描边）；
 * oct = 键盘八度（sloop_ui_input_octave：变了 ⇒ 键列的音域括号换行、状态行多一段 OCT）*/
typedef struct {
    uint8_t track, len, queue, playhead, sel_step, sel_lane, hint, drafts, dialog, rh, pitch, rev;
    uint8_t sdstep; /* 步编辑对话框的步（换了 = 标题 / 读数 / 选中列跟着换）*/
    uint32_t hint_seq; /* 正在显示的提示序号：同类的新文案也须让控制条重画一次 */
    bool valid, playing, late, drum;
    int8_t oct;
} seq_key_t;
static EXT_RAM_BSS_ATTR seq_key_t s_key;
static EXT_RAM_BSS_ATTR bool s_key_valid;
static EXT_RAM_BSS_ATTR uint8_t s_cols_shown; /* 网格对象当前的列数 */
static EXT_RAM_BSS_ATTR int32_t s_grid_h;     /* 网格对象当前的高（卷帘随行高变）*/
static EXT_RAM_BSS_ATTR char s_track_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_voice_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_status_shown[SEQ_TEXT_LEN];
/* 页内选中（键盘光标；点表头 / 点格 / 点 lane 名也落在这里）：输入任务写、LVGL 任务读，字节写 */
static EXT_RAM_BSS_ATTR uint8_t s_sel_step, s_sel_lane;

/* 状态行提示邮箱：生产者 = LVGL 回调（触摸/TAP）或输入任务（键盘），消费者 = update。
 * text 是已格式化的整行；seq 每条 +1。 */
typedef struct {
    char text[SEQ_TEXT_LEN];
    uint8_t error;
    uint32_t seq;
} seq_hint_t;
static EXT_RAM_BSS_ATTR seq_hint_t s_hint;
static portMUX_TYPE s_hint_mux = portMUX_INITIALIZER_UNLOCKED;
static EXT_RAM_BSS_ATTR seq_hint_t s_hint_shown;
static EXT_RAM_BSS_ATTR uint32_t s_hint_tick;

/* 鼓格的格矩形与 2 bit 打包字段（lane 在字节 lane/4 的位 2(lane%4)..+1）；卷帘的 seq_fit_cw / seq_col_x 在 page_seq_roll.h */
static inline int32_t seq_row_y(int32_t origin, int32_t lane) { return origin + SEQ_HDR_H + lane * SEQ_ROW_H; }
static inline uint8_t seq_get2(const uint8_t *packed, uint8_t lane)
{
    return (uint8_t)((packed[lane / 4u] >> (2u * (lane % 4u))) & 3u);
}
static inline void seq_set2(uint8_t *packed, uint8_t lane, uint8_t v)
{
    packed[lane / 4u] = (uint8_t)((packed[lane / 4u] & ~(3u << (2u * (lane % 4u)))) | (v << (2u * (lane % 4u))));
}

/* ---- 命中模型 ------------------------------------------------------------------------------------------ */
typedef enum { SEQ_HIT_NONE = 0, SEQ_HIT_HEADER, SEQ_HIT_CELL, SEQ_HIT_LANE, SEQ_HIT_BAR, SEQ_HIT_DIALOG,
               SEQ_HIT_NOTE, SEQ_HIT_KEYS, SEQ_HIT_STEPDLG } seq_hit_kind_t;
typedef struct {
    uint8_t kind;  /* seq_hit_kind_t */
    uint8_t step;  /* 绝对步号 0..63（表头 / 格 / 卷帘空格；音符 = 它的起点步）*/
    uint8_t btn;   /* 控制条按钮（SLOOP_SEQ_BTN_*）/ 对话框选项（SEQ_DLG_*）/ 步对话框控件（SLOOP_SEQ_SD_*）*/
    uint8_t pitch; /* 卷帘行 0..127（CELL 空格 / NOTE / KEYS）/ 步对话框的屏上钢琴键（48..71）*/
    int8_t edge;   /* NOTE：−1 左缘把手区 / +1 右缘 / 0 音身；STEPDLG = 鼓步对话框 LVL / RAT 芯片的档（0..3）；其余 0 */
    uint8_t lane;  /* 格 / lane 名 0..15；STEPDLG = 鼓 lane / 锁列表行 / 锁选择器条目 */
} seq_hit_t;

/* 对话框选项 = s_dialog 的值（0 = 关闭）；焦点默认在 CANCEL 上（误触不会发出或丢弃草稿）*/
/* 5D-1b Task 8：s_dialog ≥ SEQ_DLG_STEP_SYNTH 是步编辑对话框（合成 / 鼓；LOCK_PICK = 合成步对话框上的锁选择器），
 * 它的步 / 轨 / 模式记在 s_dlg_step / s_dlg_track / s_dlg_mode；几何、命中与绘制见文末「步编辑对话框」*/
enum { SEQ_DLG_CLOSED = 0, SEQ_DLG_SEND_ALL = 1, SEQ_DLG_DISCARD = 2, SEQ_DLG_CANCEL = 3,
       SEQ_DLG_STEP_SYNTH = 4, SEQ_DLG_STEP_DRUM = 5, SEQ_DLG_LOCK_PICK = 6 };
static const char *const k_dlg_text[3] = {"SEND ALL", "DISCARD", "CANCEL"};
/* 对话框的两种来路（5D-1b Task 5）：DRAFTS = Store → Live 时有草稿（「UNSENT STORE DRAFTS」）；RELOAD_SEND = 要发的
 * 草稿的基底已变（草稿之后设备重载过，SEND 会盖掉设备上的新图案）——s_dlg_track = APP_STATE_TRACKS 时是
 * Store → Live 的全部草稿（选项同 DRAFTS，只换标题与说明），否则是单轨 SEND 的那一轨（选项 SEND / DISCARD / CANCEL，
 * 发完留在 Store）。几何与命中同 DRAFTS。 */
typedef enum { SEQ_DLG_KIND_DRAFTS = 0, SEQ_DLG_KIND_RELOAD_SEND = 1 } seq_dlg_kind_t;

static seq_dlg_kind_t s_dlg_kind;
static uint8_t s_dlg_track; /* APP_STATE_TRACKS = 全部草稿；否则 = 单轨 SEND 的轨 */

/* 对话框第 i 个选项的文字（重载确认的单轨变体第一个是 SEND）*/
static const char *dlg_text(unsigned i)
{
    return s_dlg_kind == SEQ_DLG_KIND_RELOAD_SEND && s_dlg_track < APP_STATE_TRACKS && i == 0u ? "SEND"
                                                                                                  : k_dlg_text[i];
}

/* 开对话框：焦点落在 CANCEL；kind / 轨记下供选项与绘制用 */
static void seq_dialog_open(seq_dlg_kind_t kind, uint8_t track)
{
    s_dlg_kind = kind;
    s_dlg_track = track;
    s_dialog = SEQ_DLG_CANCEL;
}

/* ---- 步编辑对话框（5D-1b Task 8）：几何与命中 ----------------------------------------------------------------
 * 一张自绘卡片盖在网格视口上（宽 = 页宽 × 96%、高 480，视口 540 上下各留 30；裁在滚动容器里），底下的整页
 * （控制条 + 视口）半透明压暗；没有 LVGL 对象。
 * 合成轨（Sloop Go StepEditor）：标题行 `STEP n` + ◀ ▶ ×；A 行 LENGTH − N + | REST TIE ACCENT SLIDE；
 * B 行 NUDGE − v + | FILL ALWAYS / FILL / NO FILL；两排屏上钢琴 C3..B3 / C4..B4（24 键，间隔 4）；
 * LOCKS 标签行（右侧 `+ LOCK`）+ 最多 8 行「参数名 = 值 ×」。鼓轨（DrumStepEditor）：16 行 lane ×
 * ON | LVL NORM GHOST SOFT HARD | RAT x1..x4。锁选择器 = 合成卡片之上的第二张卡片（3 列 × 14 行）。
 * 以下都是**卡片内**坐标；seq_hit 换算。*/
#define SEQ_SD_W 1228
#define SEQ_SD_H 480
_Static_assert(SEQ_SD_H + 24 <= SEQ_VIEW_H, "步对话框卡片须落在网格视口内（上下各留 12）");
#define SEQ_SD_X ((SEQ_W - SEQ_SD_W) / 2)
#define SEQ_SD_Y (SEQ_VIEW_Y + (SEQ_VIEW_H - SEQ_SD_H) / 2)
#define SEQ_SD_BTN_W 40
#define SEQ_SD_BTN_H 32
#define SEQ_SD_CHIP_H 32
#define SEQ_SD_ROW_A_Y 44
#define SEQ_SD_ROW_B_Y 84
#define SEQ_SD_KEY_Y0 126
#define SEQ_SD_KEY_PITCH 100 /* 键距 = 键宽 96 + 间隔 4 */
#define SEQ_SD_KEY_H 48
#define SEQ_SD_KEY_ROW_PITCH 52
#define SEQ_SD_KEY_BASE 48   /* C3 */
#define SEQ_SD_LOCK_LABEL_Y 236
#define SEQ_SD_LOCK_Y 268
#define SEQ_SD_LOCK_ROW_H 24
#define SEQ_SD_LOCK_ROWS 8
#define SEQ_SD_DRUM_Y0 40
#define SEQ_SD_DRUM_ROW_H 26
#define SEQ_SD_DRUM_ROW_HGT 24
#define SEQ_SD_PICK_W 1000
#define SEQ_SD_PICK_ROWS 14
#define SEQ_SD_PICK_COLS 3
#define SEQ_SD_PICK_H (52 + SEQ_SD_PICK_ROWS * SEQ_SD_DRUM_ROW_H + 12) /* 428 */
#define SEQ_SD_PICK_X (SEQ_SD_X + (SEQ_SD_W - SEQ_SD_PICK_W) / 2)
#define SEQ_SD_PICK_Y (SEQ_SD_Y + (SEQ_SD_H - SEQ_SD_PICK_H) / 2)
#define SEQ_SD_PICK_COL_PITCH 328
#define SEQ_SD_PICK_COL_W 316
/* 锁选择器列表的容量 = 卡片的 3 列 × 14 行。上限的来源：可锁参数（上游 p_lockable）共 42 个 id——TP 0..16（17）、
 * SGATE（1）、DIST..REV（4）、GLIDE / PAN（2）、DETUNE（1）、SLCR..SLDEPTH（4）、TFLT（1）、IA..IMIX（4）、
 * E0..E7（8）——即便每一轨每个 id 都有描述符也正好放满，sd_pick_build 的循环不会截断（循环本身仍以容量为界兜底）；
 * 下面的静态断言把这笔账钉住。 */
#define SEQ_SD_PICK_NMAX (SEQ_SD_PICK_ROWS * SEQ_SD_PICK_COLS)
#define SEQ_SD_LOCKABLE_IDS (17u + 1u + 4u + 2u + 1u + 4u + 1u + 4u + 8u)
_Static_assert(SEQ_SD_LOCKABLE_IDS == SEQ_SD_PICK_NMAX, "锁选择器的格数须 ≥ 可锁参数 id 的个数（否则列表尾部被静默丢弃）");

/* 控件矩形（卡片内 x, y, w, h；绘制与命中共用）：LEN_DN / LEN_UP、NUDGE_DN / NUDGE_UP、REST / TIE / ACCENT / SLIDE、
 * FILL ×3、CLOSE / PREV / NEXT、LOCK_ADD、× （row = 第几行锁）；KEY 的 row = 八度 ×12 + 半音；
 * 鼓步对话框的 ON（row = lane）、LVL / RAT（row = lane×4 + 档）*/
static void sd_rect(uint8_t ctl, int32_t row, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
    *w = SEQ_SD_BTN_W; /* 缺省 = 方按钮（CLOSE / PREV / NEXT 只给 x）*/
    *h = SEQ_SD_CHIP_H;
    switch (ctl) {
    case SLOOP_SEQ_SD_LEN_DN: *x = 120; *y = SEQ_SD_ROW_A_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_LEN_UP: *x = 224; *y = SEQ_SD_ROW_A_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_REST: *x = 290; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_TIE: *x = 386; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_ACCENT: *x = 482; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_SLIDE: *x = 578; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_NUDGE_DN: *x = 120; *y = SEQ_SD_ROW_B_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_NUDGE_UP: *x = 240; *y = SEQ_SD_ROW_B_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_FILL_0: *x = 330; *y = SEQ_SD_ROW_B_Y; *w = 110; break;
    case SLOOP_SEQ_SD_FILL_1: *x = 448; *y = SEQ_SD_ROW_B_Y; *w = 90; break;
    case SLOOP_SEQ_SD_FILL_2: *x = 546; *y = SEQ_SD_ROW_B_Y; *w = 130; break;
    case SLOOP_SEQ_SD_CLOSE: *x = SEQ_SD_W - 56; *y = 4; break;
    case SLOOP_SEQ_SD_NEXT: *x = SEQ_SD_W - 104; *y = 4; break;
    case SLOOP_SEQ_SD_PREV: *x = SEQ_SD_W - 152; *y = 4; break;
    case SLOOP_SEQ_SD_LOCK_ADD: *x = SEQ_SD_W - 152; *y = SEQ_SD_LOCK_LABEL_Y; *w = 136; *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_LOCK_DEL: *x = SEQ_SD_W - 56; *y = SEQ_SD_LOCK_Y + row * SEQ_SD_LOCK_ROW_H; *w = SEQ_SD_BTN_W;
        *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_KEY: *x = 16 + (row % 12) * SEQ_SD_KEY_PITCH; *y = SEQ_SD_KEY_Y0 + (row / 12) * SEQ_SD_KEY_ROW_PITCH;
        *w = 96; *h = SEQ_SD_KEY_H; break;
    case SLOOP_SEQ_SD_DRUM_ON: *x = 180; *y = SEQ_SD_DRUM_Y0 + row * SEQ_SD_DRUM_ROW_H; *w = 64; *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_DRUM_LVL: *x = 312 + (row % 4) * 96; *y = SEQ_SD_DRUM_Y0 + (row / 4) * SEQ_SD_DRUM_ROW_H; *w = 88;
        *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_DRUM_RAT: *x = 752 + (row % 4) * 64; *y = SEQ_SD_DRUM_Y0 + (row / 4) * SEQ_SD_DRUM_ROW_H; *w = 56;
        *h = SEQ_SD_DRUM_ROW_HGT; break;
    default: *x = *y = *w = *h = 0; break;
    }
}

static EXT_RAM_BSS_ATTR uint8_t s_dlg_step; /* 步对话框的步（0..LEN−1；输入任务写、LVGL 读，字节写）*/
static EXT_RAM_BSS_ATTR bool s_dlg_mode;    /* 打开时的执行端（companion）：换了 ⇒ 关闭 */
/* 锁选择器列表（打开时算一次；PSRAM）：可锁参数（上游 p_lockable）且有描述符的 id 与当时的值 */
typedef struct { uint8_t id; int16_t value; } sd_pick_t;
static EXT_RAM_BSS_ATTR struct { uint8_t n; sd_pick_t item[SEQ_SD_PICK_NMAX]; } s_pick;
/* 本拍的对话框读数（update 在 LVGL 上下文写；与上一拍逐字节比较决定是否重画）*/
typedef struct {
    int8_t micro;
    uint8_t fill, time, flags, n, note_len; /* 该步的 time / flags / n、起点在该步的最短音长（0 = 无）*/
    uint8_t nlocks;
    struct { uint8_t param; int16_t value; } lk[SLOOP_UI_NLOCK]; /* 该步的锁（按参数 id 升序）*/
} seq_sd_t;
static EXT_RAM_BSS_ATTR seq_sd_t s_sd, s_sd_shown;
/* 联动下锁写的设备侧结果异步到达（rc 3 ⇒ 下一拍 seq_status = FULL）：发出后这么多拍内盯 seq_status 与锁表 */
static EXT_RAM_BSS_ATTR uint8_t s_lock_wait;
static EXT_RAM_BSS_ATTR uint8_t s_lock_param;

/* 点 (x,y)（页面区相对坐标）落在步号表头 / 格 / lane 名 / 卷帘的哪里。列号含容器当前的横滚量：内容
 * x = 视口 x − scroll_x（卷帘的行号同理含竖滚量——与 grid_draw 加上的滚量是同一对数）。网格对象宽于
 * 「列数×格宽」时的右侧留白 ⇒ NONE。
 *  - 鼓轨：格 ⇒ CELL{step, lane}；lane 名 ⇒ LANE；
 *  - 合成轨（步数据可读时）：x < SEQ_LANE_W 的粘性键列 ⇒ KEYS{pitch}；表头照常 HEADER；其余按 (step, pitch) 查
 *    音符表——有音 ⇒ NOTE{step = 起点, pitch, edge}，把手区 = min(0.4×格宽, 24)：左缘只在 len > 1 时算、
 *    右缘任何长度都算；无音 ⇒ CELL{step, pitch}。
 * 只在 LVGL 上下文调用（读 scroll_x/y）。 */
static int32_t bar_btn_x(uint8_t btn);
static seq_hit_t sd_hit(int32_t x, int32_t y);

static seq_hit_t seq_hit(int32_t x, int32_t y)
{
    seq_hit_t h = {.kind = SEQ_HIT_NONE, .step = 0, .lane = 0, .btn = 0, .pitch = 0, .edge = 0};

    /* 步编辑对话框是模态的（5D-1b Task 8）：只有卡片上的控件响应（锁选择器开着 = 只它响应），其余一律 miss */
    if (s_dialog >= SEQ_DLG_STEP_SYNTH) return sd_hit(x, y);
    /* 对话框是模态的：只有它的三个按钮响应，其余一律 miss（网格手势 / 控制条都被挡住）*/
    if (s_dialog != SEQ_DLG_CLOSED) {
        if (y >= SEQ_DLG_BTN_Y && y < SEQ_DLG_BTN_Y + SEQ_DLG_BTN_H) {
            for (int i = 0; i < 3; i++) {
                const int32_t bx = SEQ_DLG_BTN_X(i);
                if (x >= bx && x < bx + SEQ_DLG_BTN_W) {
                    h.kind = SEQ_HIT_DIALOG;
                    h.btn = (uint8_t)(i + 1);
                }
            }
        }
        return h;
    }
    /* 控制条按钮：只在按钮矩形内（画出来的按钮与命中同源）；第二行工具条合成轨 8 个按钮、鼓轨只有 `STEP n` */
    if (y < SEQ_BAR_H) {
        if (y >= SEQ_TOOL_Y && y < SEQ_TOOL_Y + SEQ_TOOL_H) {
            const int32_t tool = page_seq_roll_tool_hit(x, s_key.drum);
            if (tool >= 0) {
                h.kind = SEQ_HIT_BAR;
                h.btn = (uint8_t)tool;
            }
            return h;
        }
        if (y >= SEQ_BAR_BTN_Y && y < SEQ_BAR_BTN_Y + SEQ_BAR_BTN_HIT_H) {
            for (int btn = 0; btn < SLOOP_SEQ_BTN_COUNT; btn++) {
                if (btn == SLOOP_SEQ_BTN_SEND && s_store != SEQ_LATE) continue;
                const int32_t bx = bar_btn_x(btn);
                if (x >= bx && x < bx + k_btn_w[btn]) {
                    h.kind = SEQ_HIT_BAR;
                    h.btn = (uint8_t)btn;
                }
            }
        }
        return h;
    }
    const int32_t body = y - (SEQ_VIEW_Y + SEQ_HDR_H);
    /* 卷帘的命中要行高与音符表：首拍渲染（s_key）之前按鼓轨的规则走 */
    const bool roll = s_scroll != NULL && !s_key.drum && s_key.valid && page_seq_roll_ready();
    if (roll) { /* 合成轨：键列 / 音符 / 空格都由卷帘判定（表头除外）*/
        if (y >= SEQ_VIEW_Y && y < SEQ_VIEW_Y + SEQ_HDR_H && x >= SEQ_VIEW_X) {
            const int32_t col = (x - SEQ_VIEW_X + lv_obj_get_scroll_x(s_scroll)) / seq_fit_cw();
            if (col >= 0 && col < s_cols_shown) {
                h.kind = SEQ_HIT_HEADER;
                h.step = (uint8_t)col;
            }
            return h;
        }
        seq_roll_hit_t r;
        switch (page_seq_roll_hit(x, y, s_cols_shown, &r)) {
        case SEQ_ROLL_HIT_KEYS: h.kind = SEQ_HIT_KEYS; h.pitch = r.pitch; break;
        case SEQ_ROLL_HIT_NOTE:
            h.kind = SEQ_HIT_NOTE;
            h.step = r.step;
            h.pitch = r.pitch;
            h.edge = r.edge;
            break;
        case SEQ_ROLL_HIT_CELL: h.kind = SEQ_HIT_CELL; h.step = r.step; h.pitch = r.pitch; break;
        default: break;
        }
        return h;
    }
    if (x < SEQ_VIEW_X) {
        if (s_key.drum && body >= 0 && body < (int32_t)SEQ_ROWS * SEQ_ROW_H) {
            h.kind = SEQ_HIT_LANE;
            h.lane = (uint8_t)(body / SEQ_ROW_H);
        }
        return h;
    }
    if (s_scroll == NULL || y < SEQ_VIEW_Y) return h;
    const int32_t sx = lv_obj_get_scroll_x(s_scroll);
    const int32_t col = (x - SEQ_VIEW_X + sx) / seq_fit_cw();
    if (col < 0 || col >= s_cols_shown) return h;
    h.step = (uint8_t)col;
    if (y < SEQ_VIEW_Y + SEQ_HDR_H) {
        h.kind = SEQ_HIT_HEADER;
        return h;
    }
    if (s_key.drum && body >= 0 && body < (int32_t)SEQ_ROWS * SEQ_ROW_H) {
        h.kind = SEQ_HIT_CELL;
        h.lane = (uint8_t)(body / SEQ_ROW_H);
    }
    return h;
}

/* 控制条按钮左缘 x：SEND 只在 Store 下占位，其后的按钮跟着左移 */
static int32_t bar_btn_x(uint8_t btn)
{
    int32_t x = SEQ_BTN_X0;
    for (int i = 0; i < btn; i++) {
        if (i == SLOOP_SEQ_BTN_SEND && s_store != SEQ_LATE) continue;
        x += k_btn_w[i] + SEQ_BAR_GAP;
    }
    return x;
}

static void bar_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t y = a.y1 + SEQ_BAR_BTN_Y;

    /* 轨色块 + 轨名 + 引擎·预置 / kit 名 */
    seq_draw_rect(layer, a.x1 + SEQ_BAR_PAD, y, SEQ_TRACK_SW, SEQ_BAR_BTN_H,
              ui_track_color(s_key.track), 3);
    seq_draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_TRACK_X, y, SEQ_TRACK_W, SEQ_BAR_BTN_H,
              ui_track_color(s_key.track), LV_TEXT_ALIGN_LEFT, s_track_shown);
    seq_draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_VOICE_X, y, SEQ_VOICE_W, SEQ_BAR_BTN_H, UI_TEXT,
              LV_TEXT_ALIGN_LEFT, s_voice_shown);

    /* 按钮：LIVE = 强调色底 + 背景色字（页签/模式按钮同一约定）；-12/+12 鼓轨禁用态 = 页面底 + 次级字（合成轨：
     * 卷帘移调，page_seq_roll_transpose）*/
    for (int btn = 0; btn < SLOOP_SEQ_BTN_COUNT; btn++) {
        if (btn == SLOOP_SEQ_BTN_SEND && s_store != SEQ_LATE) continue;
        const bool selected = btn == SLOOP_SEQ_BTN_LIVE;
        const bool enabled = (btn != SLOOP_SEQ_BTN_TR_DOWN && btn != SLOOP_SEQ_BTN_TR_UP) || !s_key.drum;
        const int32_t x = a.x1 + bar_btn_x(btn);
        seq_draw_rect(layer, x, y, k_btn_w[btn], SEQ_BAR_BTN_H,
                  selected ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_BG, SEQ_BAR_RADIUS);
        seq_draw_text(layer, SEQ_FONT_BAR, x, y, k_btn_w[btn], SEQ_BAR_BTN_H,
                  selected ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER,
                  btn == SLOOP_SEQ_BTN_LIVE ? (s_key.late ? "STORE" : "LIVE") : k_btn_text[btn]);
    }
    /* 状态行：`LEN n | drafts … | queue n`（次级字；5D-1b 起不再被提示顶替）*/
    seq_draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_STATUS_X, y, SEQ_STATUS_W, SEQ_BAR_BTN_H, UI_TEXT_DIM,
              LV_TEXT_ALIGN_RIGHT, s_status_shown);
    /* 第二行：面板底 + 合成轨的工具条（SEL / DEL / ♪ / Q / TIE / R−/R+；鼓轨只画底）+ 提示文案区（右侧，
     * 顶替 ≈2.4s：`STEP n <音名> ADD|DEL`、`MAX 4 NOTES PER STEP`、工具条按钮的结果……）+ 控制条底线 */
    page_seq_roll_tool_draw(layer, a.x1, a.y1 + SEQ_BAR_ROW1_H, s_key.drum, s_key.sel_step);
    if (s_key.hint != 0u) {
        seq_draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_HINT_X, a.y1 + SEQ_BAR_ROW1_H + (SEQ_BAR_ROW2_H - SEQ_BAR_BTN_H) / 2,
                      SEQ_W - SEQ_BAR_PAD - SEQ_HINT_X, SEQ_BAR_BTN_H,
                      s_key.hint == 2u ? UI_ERROR : UI_TEXT, LV_TEXT_ALIGN_RIGHT, s_hint_shown.text);
    }
    seq_draw_rect(layer, a.x1, a.y1 + SEQ_BAR_H - 1, SEQ_W, 1, UI_PANEL_HI, 0);
    /* 步编辑对话框打开（5D-1b Task 8）：整条控制条压暗（整页模态），提示文案重画在压暗之上（结果仍看得见）*/
    if (s_key.dialog >= SEQ_DLG_STEP_SYNTH) {
        seq_draw_dim(layer, a.x1, a.y1, SEQ_W, SEQ_BAR_H);
        if (s_key.hint != 0u) {
            seq_draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_HINT_X, a.y1 + SEQ_BAR_ROW1_H + (SEQ_BAR_ROW2_H - SEQ_BAR_BTN_H) / 2,
                          SEQ_W - SEQ_BAR_PAD - SEQ_HINT_X, SEQ_BAR_BTN_H,
                          s_key.hint == 2u ? UI_ERROR : UI_TEXT, LV_TEXT_ALIGN_RIGHT, s_hint_shown.text);
        }
    }
}

static void names_draw(lv_event_t *e)
{
    if (!s_key.drum || s_key.dialog >= SEQ_DLG_STEP_SYNTH) return; /* 步对话框：lane 名不压在卡片左缘上 */
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    for (uint32_t lane = 0; lane < SEQ_ROWS; lane++) {
        const int32_t y = seq_row_y(a.y1, (int32_t)lane);
        seq_draw_text(layer, SEQ_FONT_GRID, a.x1 + 6, y, SEQ_LANE_W - 8, SEQ_ROW_H, UI_TEXT_DIM,
                  LV_TEXT_ALIGN_LEFT, sloop_ui_seq_lane_name((uint8_t)lane));
    }
}

static void seq_select_lane(uint8_t lane);

/* lane 名列：点击 = 选中该 lane（光标跟过去；与 TAP 的 SEQ_HIT_LANE 同一动作函数） */
static void names_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_DRAW_MAIN) {
        names_draw(e);
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    const seq_hit_t h = seq_hit(p.x, p.y - UI_TAB_BAR_H);
    if (h.kind == SEQ_HIT_LANE) seq_select_lane(h.lane);
}

/* 表头 / 空格的「每 4 步一组」交替底色 */
static uint32_t group_bg(int32_t col)
{
    return (col / 4) % 2 == 0 ? UI_PANEL : UI_PANEL_HI;
}

/* 力度 → 不透明度（Sloop Go：NORM 0.85 / GHOST 0.40 / SOFT 0.65 / HARD 1.0，轨色 alpha） */
static lv_opa_t lvl_opa(uint8_t lvl)
{
    static const lv_opa_t k_opa[4] = {LV_OPA_80, LV_OPA_40, LV_OPA_60, LV_OPA_COVER};
    return k_opa[lvl & 3u];
}

/* 一个格：off = 组交替底；on = 轨色按力度透明，ratchet x2..x4 画 rat 条背景色竖线 */
static void draw_cell(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, int32_t col,
                      bool on, uint8_t lvl, uint8_t rat, uint32_t color)
{
    x += SEQ_CELL_INSET;
    y += SEQ_CELL_INSET;
    w -= 2 * SEQ_CELL_INSET;
    h -= 2 * SEQ_CELL_INSET;
    if (!on) {
        seq_draw_rect(layer, x, y, w, h, group_bg(col), SEQ_CELL_RADIUS);
        return;
    }
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_color = lv_color_hex(color);
    dsc.bg_opa = lvl_opa(lvl);
    dsc.radius = SEQ_CELL_RADIUS;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
    for (uint32_t k = 1; k <= (rat & 3u); k++) {
        seq_draw_rect(layer, x + (int32_t)k * w / ((rat & 3u) + 1u), y + SEQ_CELL_PAD, 2,
                  h - 2 * SEQ_CELL_PAD, UI_BG, 0);
    }
}

/* ------------------------------------------------------------ 动作（触摸 / TAP / 键盘共用） --- */

/* 选中步的列不在视口内就滚容器（列左缘贴视口左 / 列右缘贴视口右）。返回 true = 滚了 */
static bool seq_ensure_visible(uint8_t col)
{
    if (s_scroll == NULL || col >= s_cols_shown) return false;
    const int32_t cw = seq_fit_cw();
    const int32_t sx = lv_obj_get_scroll_x(s_scroll);
    const int32_t x = (int32_t)col * cw;
    if (x < sx) {
        lv_obj_scroll_to_x(s_scroll, x, LV_ANIM_OFF);
        return true;
    }
    if (x + cw > sx + SEQ_VIEW_W) {
        lv_obj_scroll_to_x(s_scroll, x + cw - SEQ_VIEW_W, LV_ANIM_OFF);
        return true;
    }
    return false;
}

static void hint_store(const char *text, uint8_t error)
{
    portENTER_CRITICAL(&s_hint_mux);
    snprintf(s_hint.text, sizeof(s_hint.text), "%s", text);
    s_hint.error = error;
    s_hint.seq++;
    portEXIT_CRITICAL(&s_hint_mux);
}

/* `STEP n <lane> <state>`：state = 给定的力度名，否则该 lane 的 ON/OFF；步不可读时只有前两段 */
static void hint_cell(uint8_t step, uint8_t lane, const char *state)
{
    char text[SEQ_TEXT_LEN];
    const char *name = sloop_ui_seq_lane_name(lane);
    sloop_ui_step_t s;
    if (state == NULL) {
        state = sloop_ui_step(SEQ_DRUM, step, &s) ? (((s.drum.on >> lane) & 1u) ? "ON" : "OFF") : "";
    }
    if (state[0] == '\0') {
        snprintf(text, sizeof(text), "STEP %u %s", (unsigned)step + 1u, name);
    } else {
        snprintf(text, sizeof(text), "STEP %u %s %s", (unsigned)step + 1u, name, state);
    }
    hint_store(text, 0);
}

static void hint_reject(const char *what);

/* 写入结果的提示：成功 = 该格状态；执行端拒绝（9：没下发，本地也没写）= 通用的拒绝提示（`STEP EDIT` + 原因：
 * 快照不可用时说没连，否则说没发出去——鼓写已有映射，不再是「联动下不可用」）；其余按 app_seq_status_t。 */
static void hint_result(uint8_t err, uint8_t step, uint8_t lane)
{
    const char *text;
    switch (err) {
    case 0: hint_cell(step, lane, NULL); return;
    case SEQ_ERR_REJECTED: hint_reject("STEP EDIT"); return;
    case SEQ_ERR_UNAVAILABLE: text = "STEP NOT AVAILABLE"; break;
    case SEQ_STATUS_FROZEN: text = "FROZEN"; break;
    case SEQ_STATUS_BLOCKED: text = "STOP FIRST"; break;
    default: text = "SEQ ERROR"; break;
    }
    hint_store(text, 1);
}

/* 执行端拒绝的提示：设备快照不可用时说「没连」，否则明说没发出去 */
static void hint_reject(const char *what)
{
    if (sloop_ui_view_stale()) {
        char text[SEQ_TEXT_LEN];
        snprintf(text, sizeof(text), "%s: FM-1 NOT CONNECTED", what);
        hint_store(text, 1);
    } else {
        char text[SEQ_TEXT_LEN];
        snprintf(text, sizeof(text), "%s: NOT SENT", what);
        hint_store(text, 1);
    }
}

static uint8_t seq_dialog_choose(uint8_t choice, sloop_tap_result_t *out);

/* LIVE/STORE 芯片：Now → Late 直接切；Late → Now 没有草稿直接切、有草稿弹对话框（本函数不动模式）。
 * LOCAL 下 Late 没有意义（没有可「晚点再发」的设备）：提示、不变。 */
static uint8_t seq_mode_action(sloop_tap_result_t *out)
{
    edit_cmd_t cmd = {.type = CMD_SEQ_STORE};

    if (!sloop_ui_companion()) {
        hint_store("STORE NEEDS COMPANION MODE", 1);
        return SEQ_BAR_LOCAL;
    }
    if (!sloop_ui_seq_late()) {
        cmd.a = 1;
        if (!state_apply(&cmd)) {
            hint_reject("STORE MODE");
            return SEQ_BAR_REJECTED;
        }
        s_store = SEQ_LATE;
        hint_store("STORE: EDITS WAIT FOR SEND", 0);
        if (out != NULL) out->b = 1;
        return SEQ_BAR_OK;
    }
    if (sloop_ui_seq_drafts() != 0u) {
        /* 有草稿的轨里只要有一条基底已变：全部草稿问一次（SEND ALL 会盖掉设备上的新图案）*/
        const bool reload = (sloop_ui_seq_draft_reload() & sloop_ui_seq_drafts()) != 0u;

        seq_dialog_open(reload ? SEQ_DLG_KIND_RELOAD_SEND : SEQ_DLG_KIND_DRAFTS, APP_STATE_TRACKS);
        if (out != NULL) { /* b = 2 弹对话框；d = 2 重载确认 */
            out->b = 2;
            out->d = reload ? 2u : 0u;
        }
        return SEQ_BAR_OK;
    }
    cmd.a = 0;
    if (!state_apply(&cmd)) { /* 执行端再核一次「没有草稿」 */
        hint_reject("LIVE MODE");
        return SEQ_BAR_REJECTED;
    }
    s_store = SEQ_NOW;
    hint_store("LIVE: EDITS SENT NOW", 0);
    if (out != NULL) out->b = 0;
    return SEQ_BAR_OK;
}

/* 这一轨的草稿整份发出（64 条一组），草稿清掉。整组预检没过 ⇒ 不发、草稿还在（重载确认已由调用方做过）。 */
static bool seq_send_track(uint8_t track)
{
    const edit_cmd_t cmd = {.type = CMD_SEQ_SEND, .a = track};
    char text[SEQ_TEXT_LEN];

    if (!state_apply(&cmd)) return false;
    snprintf(text, sizeof(text), "SEND TRACK %u: SENT", (unsigned)track + 1u);
    hint_store(text, 0);
    s_clear_armed = false;
    return true;
}

/* SEND：选中轨的草稿整份发出。没有草稿 / 整组预检没过 ⇒ 不发。这一轨的草稿基底已变（设备重载过）⇒ 先弹重载确认
 * 对话框（SEND / DISCARD / CANCEL），发了才覆盖设备上的新图案。 */
static uint8_t seq_send_action(sloop_tap_result_t *out)
{
    const uint8_t track = sloop_ui_selected_track();

    if (out != NULL) out->b = track;
    if (track >= APP_STATE_TRACKS || (sloop_ui_seq_drafts() & (1u << track)) == 0u) {
        hint_store("NO DRAFT ON THIS TRACK", 1);
        return SEQ_BAR_NO_DRAFT;
    }
    if ((sloop_ui_seq_draft_reload() & (1u << track)) != 0u) {
        seq_dialog_open(SEQ_DLG_KIND_RELOAD_SEND, track);
        hint_store("FM-1 RELOADED: SEND WILL OVERWRITE", 1);
        if (out != NULL) out->d = 1; /* d = 1：弹的是重载确认 */
        return SEQ_BAR_OK;
    }
    if (!seq_send_track(track)) {
        hint_reject("SEND"); /* 队列 / 载荷池整组预检没过：草稿还在，稍后再按 */
        return SEQ_BAR_REJECTED;
    }
    return SEQ_BAR_OK;
}

/* CLEAR：两段式——第一次只武装（状态行 `CLEAR PATTERN? TAP AGAIN`），窗口内再点一次才清选中轨
 * （LOCAL：CMD_PATTERN 清本地图案；COMPANION：Now 下发空步写、Late 只清草稿）。点了格 / 超时 ⇒ 重新确认。 */
static uint8_t seq_clear_action(sloop_tap_result_t *out)
{
    const uint8_t track = sloop_ui_selected_track();
    const uint32_t now = lv_tick_get();
    edit_cmd_t cmd = {.type = CMD_PATTERN, .a = track, .b = SEQ_PATTERN_CLEAR};
    uint8_t status;

    if (out != NULL) out->b = track;
    if (!s_clear_armed || (uint32_t)(now - s_clear_tick) > SEQ_CLEAR_ARM_MS) {
        s_clear_armed = true;
        s_clear_tick = now;
        hint_store(s_store == SEQ_LATE ? "CLEAR DRAFT? TAP AGAIN" : "CLEAR PATTERN? TAP AGAIN", 1);
        return SEQ_BAR_OK; /* d = 0：武装 */
    }
    s_clear_armed = false;
    if (!state_apply(&cmd)) {
        hint_reject("CLEAR");
        return SEQ_BAR_REJECTED;
    }
    status = state_read_seq_status();
    if (status != SEQ_STATUS_OK && status != SEQ_STATUS_IDLE) {
        hint_result(status, s_sel_step, s_sel_lane);
        return status;
    }
    hint_store(s_store == SEQ_LATE ? "DRAFT CLEARED (NOT SENT)" : "PATTERN CLEARED", 0);
    if (out != NULL) out->d = 1; /* 已清 */
    return SEQ_BAR_OK;
}

/* 控制条按钮的唯一动作入口（触摸回调与 TAP 共用） */
static uint8_t seq_bar_action(uint8_t btn, sloop_tap_result_t *out)
{
    if (out != NULL) {
        out->kind = SLOOP_TAP_SEQ_BAR;
        out->a = btn;
        out->b = 0;
    }
    switch (btn) {
    case SLOOP_SEQ_BTN_LIVE: return seq_mode_action(out);
    case SLOOP_SEQ_BTN_SEND: return seq_send_action(out);
    case SLOOP_SEQ_BTN_CLEAR: return seq_clear_action(out);
    case SLOOP_SEQ_BTN_FIT:
        s_fit_req = true;
        hint_store("FIT", 0);
        return SEQ_BAR_OK;
    case SLOOP_SEQ_BTN_TR_DOWN:
    case SLOOP_SEQ_BTN_TR_UP: /* 合成轨的 ±12（卷帘）；鼓轨没有音高 ⇒ 禁用态 */
        if (sloop_ui_selected_track() == SEQ_DRUM) {
            hint_store("TRANSPOSE: INVALID", 1);
            return SEQ_BAR_DISABLED;
        }
        return page_seq_roll_transpose(btn == SLOOP_SEQ_BTN_TR_UP ? 12 : -12, out);
    case SLOOP_SEQ_BTN_STEP: /* 第二行 `STEP n`：打开选中步的步编辑对话框（两种轨型；5D-1b Task 8）*/
        if (!sloop_ui_seq_step_dialog_open(s_sel_step)) return SEQ_BAR_DISABLED;
        if (out != NULL) out->b = s_dlg_step;
        return SEQ_BAR_OK;
    default: /* 第二行工具条（合成轨）⇒ 卷帘 */
        if (btn >= SLOOP_SEQ_BTN_SEL && btn <= SLOOP_SEQ_BTN_RH_UP) return page_seq_roll_tool_action(btn, out);
        return SEQ_BAR_DISABLED;
    }
}

static void seq_drafts_text(uint8_t mask, char *out, size_t cap);

/* 对话框的三选项：SEND ALL = 全部草稿发出后回 Now；DISCARD = 丢弃草稿回 Now（步数据区整轨重读）；
 * CANCEL = 留在 Store。发送没成（后面某一轨被整组拒）⇒ 留在 Store、剩下的草稿还在；前面的轨已经发出去时
 * 提示点名剩下的轨（对比发送前后的草稿位图），不说「一条没发」。对话框只在 COMPANION 的 Late 下有意义：
 * 之外回 SEQ_BAR_LOCAL 并关闭（Sym+enter 切到 LOCAL 后对话框的选项不得假报成功）。 */
static uint8_t seq_dialog_choose(uint8_t choice, sloop_tap_result_t *out)
{
    edit_cmd_t cmd = {.type = CMD_SEQ_SEND, .a = APP_STATE_SEQ_SEND_ALL};
    const char *text;
    uint8_t mask0;

    if (out != NULL) {
        out->kind = SLOOP_TAP_SEQ_BAR;
        out->a = SLOOP_SEQ_BAR_DIALOG;
        out->b = choice;
        out->d = s_dlg_kind == SEQ_DLG_KIND_RELOAD_SEND && s_dlg_track < APP_STATE_TRACKS ? SLOOP_SEQ_BAR_DLG_RELOAD_TRACK
                                                                                          : 0u;
    }
    const seq_dlg_kind_t kind = s_dlg_kind;
    const uint8_t track = s_dlg_track;

    s_dialog = SEQ_DLG_CLOSED;
    if (kind == SEQ_DLG_KIND_RELOAD_SEND && track < APP_STATE_TRACKS) {
        /* 单轨 SEND 的重载确认：SEND = 发这一轨（留在 Store）、DISCARD = 只丢这一轨的草稿、CANCEL = 留着 */
        char text[SEQ_TEXT_LEN];

        if (choice == SEQ_DLG_CANCEL) {
            hint_store("STORE: DRAFT KEPT", 0);
            return SEQ_BAR_OK;
        }
        if (!sloop_ui_companion()) {
            hint_store(choice == SEQ_DLG_DISCARD ? "DISCARD NEEDS COMPANION MODE" : "SEND NEEDS COMPANION MODE", 1);
            return SEQ_BAR_LOCAL;
        }
        if (choice == SEQ_DLG_DISCARD) {
            cmd = (edit_cmd_t){.type = CMD_SEQ_SEND, .a = APP_STATE_SEQ_DISCARD | track};
            if (!state_apply(&cmd)) {
                hint_reject("DISCARD");
                return SEQ_BAR_REJECTED;
            }
            snprintf(text, sizeof text, "DRAFT TRACK %u: DISCARDED", (unsigned)track + 1u);
            hint_store(text, 0);
            return SEQ_BAR_OK;
        }
        if (!seq_send_track(track)) {
            hint_reject("SEND");
            return SEQ_BAR_REJECTED;
        }
        return SEQ_BAR_OK;
    }
    if (choice == SEQ_DLG_CANCEL) {
        hint_store("STORE: DRAFTS KEPT", 0);
        return SEQ_BAR_OK;
    }
    if (!sloop_ui_companion()) { /* 同 seq_mode_action：Store 是联动的功能 */
        hint_store(choice == SEQ_DLG_DISCARD ? "DISCARD NEEDS COMPANION MODE"
                                             : "SEND ALL NEEDS COMPANION MODE", 1);
        return SEQ_BAR_LOCAL;
    }
    if (choice == SEQ_DLG_DISCARD) {
        cmd.type = CMD_SEQ_STORE;
        cmd.a = 2;
        text = "DRAFTS DISCARDED";
    } else {
        text = "SEND ALL: SENT";
    }
    mask0 = sloop_ui_seq_drafts();
    if (!state_apply(&cmd)) {
        const uint8_t left = sloop_ui_seq_drafts();
        if (choice == SEQ_DLG_SEND_ALL && left != mask0) { /* 前面的轨已发出、后面某一轨被整组拒（载荷池被别的带载荷请求占着） */
            char tracks[12], partial[SEQ_TEXT_LEN];
            seq_drafts_text(left, tracks, sizeof tracks);
            snprintf(partial, sizeof partial, "SEND ALL: TRACK %s NOT SENT", tracks);
            hint_store(partial, 1);
        } else {
            hint_reject(choice == SEQ_DLG_DISCARD ? "DISCARD" : "SEND ALL");
        }
        return SEQ_BAR_REJECTED; /* 留在 Store */
    }
    cmd = (edit_cmd_t){.type = CMD_SEQ_STORE, .a = 0};
    if (!state_apply(&cmd)) { /* 草稿都没了却切不回 Now：设备快照刚好不可用——留在 Store */
        hint_reject("LIVE MODE");
        return SEQ_BAR_REJECTED;
    }
    s_store = SEQ_NOW;
    s_clear_armed = false;
    hint_store(text, 0);
    return SEQ_BAR_OK;
}

/* 整步写回（读-改-写的「写」，ADR-010 §8：POD 只在 state_apply 返回前有效）。返回 false = 联动模式
 * 被拒（本地未写）。读与写之间不持引擎锁：实时录音恰好在这一瞬写同一步的 lane 会被整步替换盖掉
 * （与 TRANSPORT 页鼓 lvl/rat 写同一窗口）。 */
static bool seq_dstep_write(uint8_t step, const sloop_ui_step_t *s)
{
    sloop_dstep_t d;
    d.on[0] = (uint8_t)(s->drum.on & 0xFFu);
    d.on[1] = (uint8_t)(s->drum.on >> 8);
    memcpy(d.lvl, s->drum.lvl, sizeof d.lvl);
    memcpy(d.rat, s->drum.rat, sizeof d.rat);
    const edit_cmd_t cmd = {.type = CMD_DRUM_STEP_WRITE, .b = step, .p = &d};
    return state_apply(&cmd);
}

/* 读当前鼓步 → 改一个 lane → 整步写回。set：-1 不动 on 位 / 0 关 / 1 开 / 2 翻转（开 ⇒ 该 lane
 * lvl=NORM、rat=x1，Sloop Go toggleDrum）；lvl：-1 不动 / 0..3 力度；rat：-1 不动 / 0..3 连击 x1..x4。
 * bit/mask（可 NULL）= 写后回读。返回结果码（SEQ_ERR_* / app_seq_status_t）。 */
static uint8_t seq_lane_edit(uint8_t step, uint8_t lane, int8_t set, int8_t lvl, int8_t rat, uint8_t *bit,
                             uint16_t *mask)
{
    sloop_ui_step_t s;
    if (!sloop_ui_step(SEQ_DRUM, step, &s)) return SEQ_ERR_UNAVAILABLE;
    if (set == 2) set = (int8_t)(((s.drum.on >> lane) & 1u) ? 0 : 1);
    if (set >= 0) {
        if (set == 1) {
            if (((s.drum.on >> lane) & 1u) == 0u) {
                seq_set2(s.drum.lvl, lane, 0);
                seq_set2(s.drum.rat, lane, 0);
            }
            s.drum.on = (uint16_t)(s.drum.on | (uint16_t)(1u << lane));
        } else {
            s.drum.on = (uint16_t)(s.drum.on & ~(uint16_t)(1u << lane));
        }
    }
    if (lvl >= 0) seq_set2(s.drum.lvl, lane, (uint8_t)lvl);
    if (rat >= 0) seq_set2(s.drum.rat, lane, (uint8_t)rat);

    uint8_t err;
    if (!seq_dstep_write(step, &s)) {
        err = SEQ_ERR_REJECTED;
    } else {
        const uint8_t status = state_read_seq_status();
        err = status == SEQ_STATUS_OK ? 0u : status;
    }
    /* 写后真值（被拒/失败时步没变，即写前真值） */
    if (!sloop_ui_step(SEQ_DRUM, step, &s)) s.drum.on = 0;
    if (bit != NULL) *bit = (uint8_t)((s.drum.on >> lane) & 1u);
    if (mask != NULL) *mask = s.drum.on;
    return err;
}

/* 点格 = 切换该 lane；光标跟到该格 */
static uint8_t seq_toggle(uint8_t step, uint8_t lane, uint8_t *bit, uint16_t *mask)
{
    s_sel_step = step;
    s_sel_lane = lane;
    s_clear_armed = false; /* 点了格：CLEAR 的确认作废 */
    const uint8_t err = seq_lane_edit(step, lane, 2, -1, -1, bit, mask);
    hint_result(err, step, lane);
    return err;
}

static void seq_select_step(uint8_t step)
{
    s_sel_step = step;
    hint_cell(step, s_sel_lane, NULL);
}

static void seq_select_lane(uint8_t lane)
{
    s_sel_lane = lane;
    hint_cell(s_sel_step, lane, NULL);
}

static bool sd_len_room(uint8_t step, uint8_t len);
static void sd_refresh(uint8_t track, uint8_t step);

/* ------------------------------------------------------------ 步编辑对话框（5D-1b Task 8） ---
 * 命中（页面区坐标 ⇒ 卡片内控件）；动作 = 唯一入口（触摸 CLICKED 与 console TAP 共用，LVGL 上下文）。合成轨的
 * 音 / 时值 / REST·TIE·重音·滑音走卷帘的整步写（page_seq_roll_step_*，一条 CMD_STEP_WRITE）；NUDGE / FILL / 锁是
 * 状态层命令（CMD_SET_MICRO / CMD_SET_FILL / CMD_LOCK_SET·DEL）；鼓步 = seq_lane_edit（读-改-写一条
 * CMD_DRUM_STEP_WRITE）。COMPANION 下都由执行端下发；每一下即时提交。结果进提示邮箱、回显字段进 out。 */
static seq_hit_t sd_hit(int32_t x, int32_t y)
{
    seq_hit_t h = {.kind = SEQ_HIT_NONE, .step = s_dlg_step, .lane = 0, .btn = 0, .pitch = 0, .edge = -1};
    const bool synth = s_dialog != SEQ_DLG_STEP_DRUM;
    int32_t rx, ry, rw, rh;
    bool hit = false;

#define SD_IN(ctl, row) (sd_rect((ctl), (row), &rx, &ry, &rw, &rh), x >= rx && x < rx + rw && y >= ry && y < ry + rh)
    x -= SEQ_SD_X;
    y -= SEQ_SD_Y;
    if (x < 0 || y < 0 || x >= SEQ_SD_W || y >= SEQ_SD_H) return h;
    if (s_dialog == SEQ_DLG_LOCK_PICK) { /* 第二张卡片盖在步对话框上：只有列表响应 */
        x += SEQ_SD_X - SEQ_SD_PICK_X;
        y += SEQ_SD_Y - SEQ_SD_PICK_Y;
        for (uint32_t i = 0; i < s_pick.n && !hit; i++) {
            const int32_t px = 16 + (int32_t)(i / SEQ_SD_PICK_ROWS) * SEQ_SD_PICK_COL_PITCH;
            const int32_t py = 52 + (int32_t)(i % SEQ_SD_PICK_ROWS) * SEQ_SD_DRUM_ROW_H;
            if (x >= px && x < px + SEQ_SD_PICK_COL_W && y >= py && y < py + SEQ_SD_DRUM_ROW_HGT) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_PICK_ITEM;
                h.lane = (uint8_t)i;
                hit = true;
            }
        }
        return h;
    }
    for (uint8_t c = SLOOP_SEQ_SD_CLOSE; c <= SLOOP_SEQ_SD_NEXT && !hit; c++) {
        if (SD_IN(c, 0)) {
            h.kind = SEQ_HIT_STEPDLG;
            h.btn = c;
            hit = true;
        }
    }
    if (synth) {
        static const uint8_t k_fixed[] = {SLOOP_SEQ_SD_LEN_DN, SLOOP_SEQ_SD_LEN_UP, SLOOP_SEQ_SD_REST, SLOOP_SEQ_SD_TIE,
                                          SLOOP_SEQ_SD_ACCENT, SLOOP_SEQ_SD_SLIDE, SLOOP_SEQ_SD_NUDGE_DN, SLOOP_SEQ_SD_NUDGE_UP,
                                          SLOOP_SEQ_SD_FILL_0, SLOOP_SEQ_SD_FILL_1, SLOOP_SEQ_SD_FILL_2, SLOOP_SEQ_SD_LOCK_ADD};
        for (size_t i = 0; i < sizeof k_fixed && !hit; i++) {
            if (SD_IN(k_fixed[i], 0)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = k_fixed[i];
                hit = true;
            }
        }
        for (int32_t k = 0; k < 24 && !hit; k++) { /* 屏上钢琴 C3..B4 */
            if (SD_IN(SLOOP_SEQ_SD_KEY, k)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_KEY;
                h.pitch = (uint8_t)(SEQ_SD_KEY_BASE + k);
                hit = true;
            }
        }
        const uint8_t rows = s_sd_shown.nlocks < SEQ_SD_LOCK_ROWS ? s_sd_shown.nlocks : SEQ_SD_LOCK_ROWS;
        for (int32_t i = 0; i < rows && !hit; i++) {
            if (SD_IN(SLOOP_SEQ_SD_LOCK_DEL, i)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_LOCK_DEL;
                h.lane = (uint8_t)i;
                hit = true;
            }
        }
    } else {
        for (int32_t lane = 0; lane < (int32_t)SEQ_ROWS && !hit; lane++) {
            if (SD_IN(SLOOP_SEQ_SD_DRUM_ON, lane)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_DRUM_ON;
                h.lane = (uint8_t)lane;
                hit = true;
                break;
            }
            for (int32_t k = 0; k < 4 && !hit; k++) {
                if (SD_IN(SLOOP_SEQ_SD_DRUM_LVL, lane * 4 + k)) {
                    h.btn = SLOOP_SEQ_SD_DRUM_LVL;
                    hit = true;
                } else if (SD_IN(SLOOP_SEQ_SD_DRUM_RAT, lane * 4 + k)) {
                    h.btn = SLOOP_SEQ_SD_DRUM_RAT;
                    hit = true;
                }
                if (hit) {
                    h.kind = SEQ_HIT_STEPDLG;
                    h.lane = (uint8_t)lane;
                    h.edge = (int8_t)k;
                }
            }
        }
    }
#undef SD_IN
    return h;
}

/* 可锁参数 = 上游 seq.c 的 p_lockable（乐音参数：TP 0..16、SGATE、DIST..REV、GLIDE、PAN、DETUNE、SLCR..SLDEPTH、
 * TFLT、INSERT 的 IA..IMIX、引擎的 E0..E7）；音序 / 琶音 / 键 / 声部模式的不锁。与 vendored 2.8.5 同表。 */
static bool sd_lockable(uint8_t id)
{
    return id <= L_P_LD_AMP || id == L_P_SGATE || (id >= L_P_DIST && id <= L_P_REV) || id == L_P_GLIDE ||
           id == L_P_PAN || id == L_P_DETUNE || (id >= L_P_SLCR && id <= L_P_SLDEPTH) || id == L_P_TFLT ||
           (id >= L_P_IA && id <= L_P_IMIX) || (id >= L_P_E0 && id <= L_P_E0 + 7);
}

/* 参数短名（描述符的 label；没有描述符 = `P<id>`）*/
static void sd_param_label(uint8_t track, uint8_t id, char *buf, size_t n)
{
    sloop_desc_t d;
    if (id < L_P_E0 + 8u && sloop_ui_desc_track(track, id, &d) && d.label != NULL) snprintf(buf, n, "%s", d.label);
    else snprintf(buf, n, "P%u", (unsigned)id);
}

/* 音序命令的失败提示（鼓格写的 hint_result 同一套 + 锁表的 NOT LOCKABLE / FULL）*/
static void sd_hint_status(uint8_t err, const char *what)
{
    switch (err) {
    case SEQ_ERR_REJECTED: hint_reject(what); break;
    case SEQ_ERR_UNAVAILABLE: hint_store("STEP NOT AVAILABLE", 1); break;
    case SLOOP_SEQ_ERR_MAX4: hint_store("MAX 4 NOTES PER STEP", 1); break;
    case SEQ_STATUS_FROZEN: hint_store("FROZEN", 0); break;
    case SEQ_STATUS_BLOCKED: hint_store("STOP FIRST", 1); break;
    case SEQ_STATUS_NOT_FOUND: hint_store("NO STEP", 1); break;
    default: hint_store("SEQ ERROR", 1); break;
    }
}

static void sd_hint_lock_status(uint8_t err, const char *what)
{
    if (err == SEQ_STATUS_INVALID) hint_store("NOT LOCKABLE", 1);
    else if (err == SEQ_STATUS_FULL) hint_store("LOCK TABLE FULL", 1);
    else if (err == SEQ_STATUS_NOT_FOUND) hint_store("NO LOCK", 1);
    else sd_hint_status(err, what);
}

/* 上一步 / 下一步（0..LEN−1 环绕；页内光标跟着走）。任何上下文可调（字节写 + 提示邮箱）*/
static void sd_step_move(int8_t delta)
{
    const uint8_t len = sloop_ui_seq_len(s_dlg_track);
    char text[SEQ_TEXT_LEN];

    if (len == 0u || delta == 0) return;
    s_dlg_step = (uint8_t)((s_dlg_step + len + delta) % len);
    s_sel_step = s_dlg_step;
    snprintf(text, sizeof(text), "STEP %u", (unsigned)s_dlg_step + 1u);
    hint_store(text, 0);
}

/* 该步是不是起音步（NOTE 且 n>0：重音 / 滑音 / LENGTH 只对它有意义）——读本拍的读数 */
static bool sd_is_note(void) { return s_sd_shown.time == 0u && s_sd_shown.n != 0u; }

/* 锁选择器列表：可锁且有描述符的参数（按 id 升序）与当时的值 */
static void sd_pick_build(uint8_t track)
{
    s_pick.n = 0;
    for (uint8_t id = 0; id <= L_P_E0 + 7u && s_pick.n < SEQ_SD_PICK_NMAX; id++) { /* 以容量为界兜底；静态断言保证不会真截断 */
        if (!sd_lockable(id)) continue;
        s_pick.item[s_pick.n].id = id;
        s_pick.item[s_pick.n].value = sloop_ui_param_value(track, id);
        if (sloop_ui_desc_track(track, id, NULL)) s_pick.n++;
    }
}

/* NUDGE / FILL：状态层命令 → 回读 seq_status；成功 = 值的提示。返回 err，*now = 写后的值（失败 = 写前）*/
static uint8_t sd_extra(edit_cmd_t cmd, const char *ok_fmt, int32_t want, int16_t *now)
{
    if (!state_apply(&cmd)) {
        hint_reject(cmd.type == CMD_SET_MICRO ? "NUDGE" : "FILL");
        return SEQ_ERR_REJECTED;
    }
    const uint8_t status = state_read_seq_status();
    if (status != SEQ_STATUS_OK) {
        sd_hint_status(status, cmd.type == CMD_SET_MICRO ? "NUDGE" : "FILL");
        return status;
    }
    char text[SEQ_TEXT_LEN];
    if (cmd.type == CMD_SET_MICRO) snprintf(text, sizeof(text), ok_fmt, (int)want);
    else snprintf(text, sizeof(text), "%s", ok_fmt);
    hint_store(text, 0);
    *now = want;
    return 0;
}

/* 步对话框动作的唯一实现（LVGL 上下文）。out：kind = SLOOP_TAP_SEQ_STEPDLG，a = 控件，b = 对话框步（移动后 = 新步），
 * v / d / sel 按控件；**sel = 0xFF = 点在禁用态控件上（什么都没发）**。返回 err（写进 out->err）。 */
static uint8_t seq_stepdlg_action(const seq_hit_t *h, sloop_tap_result_t *out)
{
    const uint8_t step = s_dlg_step, track = s_dlg_track;
    sloop_tap_result_t r = {.kind = SLOOP_TAP_SEQ_STEPDLG, .a = h->btn, .b = step, .v = 0, .d = -1, .sel = 0, .err = 0};
    char text[SEQ_TEXT_LEN], label[16];
    edit_cmd_t cmd = {0};

    if (track != sloop_ui_selected_track()) {
        r.err = SEQ_ERR_UNAVAILABLE; /* 起手后换轨：旧对话框的任何控件都不得写新轨 */
        if (out != NULL) *out = r;
        return r.err;
    }

    switch (h->btn) {
    case SLOOP_SEQ_SD_CLOSE: s_dialog = SEQ_DLG_CLOSED; break;
    case SLOOP_SEQ_SD_PREV:
    case SLOOP_SEQ_SD_NEXT:
        sd_step_move(h->btn == SLOOP_SEQ_SD_NEXT ? 1 : -1);
        r.b = s_dlg_step;
        break;
    case SLOOP_SEQ_SD_LEN_DN:
    case SLOOP_SEQ_SD_LEN_UP: {
        const int8_t cur = (int8_t)s_sd_shown.note_len; /* 0 = 该步不是起音步 */
        const int8_t dl = h->btn == SLOOP_SEQ_SD_LEN_UP ? 1 : -1;
        r.v = cur;
        if (cur <= 0 || (dl < 0 ? cur <= 1 : !sd_len_room(step, (uint8_t)cur))) { /* + 的前提见 sd_len_room */
            r.sel = 0xFF;
            break;
        }
        uint8_t len_now = 0;
        r.err = page_seq_roll_step_length(step, dl, false, &len_now);
        if (r.err == 0u) {
            r.v = len_now;
            snprintf(text, sizeof(text), "LEN %u", (unsigned)len_now);
            hint_store(text, 0);
        } else {
            sd_hint_status(r.err, "LENGTH");
        }
        break;
    }
    case SLOOP_SEQ_SD_REST:
    case SLOOP_SEQ_SD_TIE:
        r.err = h->btn == SLOOP_SEQ_SD_REST ? page_seq_roll_step_rest(step, false) : page_seq_roll_step_tie(step, false);
        r.v = h->btn == SLOOP_SEQ_SD_REST ? 2 : 1;
        if (r.err == 0u) hint_store(h->btn == SLOOP_SEQ_SD_REST ? "REST" : "TIE", 0);
        else sd_hint_status(r.err, h->btn == SLOOP_SEQ_SD_REST ? "REST" : "TIE");
        break;
    case SLOOP_SEQ_SD_ACCENT:
    case SLOOP_SEQ_SD_SLIDE: {
        const uint8_t bit = h->btn == SLOOP_SEQ_SD_ACCENT ? 1u : 2u;
        r.v = s_sd_shown.flags;
        if (!sd_is_note()) { /* 非起音步：禁用态 */
            r.sel = 0xFF;
            break;
        }
        uint8_t flags = 0;
        r.err = page_seq_roll_step_flags(step, bit, false, &flags);
        if (r.err == 0u) {
            r.v = flags;
            snprintf(text, sizeof(text), "%s %s", h->btn == SLOOP_SEQ_SD_ACCENT ? "ACCENT" : "SLIDE",
                     (flags & bit) != 0u ? "ON" : "OFF");
            hint_store(text, 0);
        } else {
            sd_hint_status(r.err, "FLAGS");
        }
        break;
    }
    case SLOOP_SEQ_SD_KEY: {
        bool added = true;
        r.d = (int8_t)h->pitch;
        r.err = page_seq_roll_step_toggle(step, h->pitch, false, &added);
        r.v = added ? 1 : 0;
        page_seq_roll_hint_note(r.err, step, h->pitch, added);
        break;
    }
    case SLOOP_SEQ_SD_NUDGE_DN:
    case SLOOP_SEQ_SD_NUDGE_UP: {
        const int32_t cur = s_sd_shown.micro, want = cur + (h->btn == SLOOP_SEQ_SD_NUDGE_UP ? 1 : -1);
        r.v = (int16_t)cur;
        if (want < -32 || want > 31) {
            r.sel = 0xFF;
            break;
        }
        cmd = (edit_cmd_t){.type = CMD_SET_MICRO, .a = track, .b = step, .v = (uint16_t)(int16_t)want};
        r.err = sd_extra(cmd, want > 0 ? "NUDGE +%d" : "NUDGE %d", want, &r.v);
        break;
    }
    case SLOOP_SEQ_SD_FILL_0:
    case SLOOP_SEQ_SD_FILL_1:
    case SLOOP_SEQ_SD_FILL_2: {
        static const char *const k_fill[3] = {"FILL NORMAL", "FILL ONLY", "FILL NO FILL"};
        const uint8_t want = (uint8_t)(h->btn - SLOOP_SEQ_SD_FILL_0), cur = s_sd_shown.fill;
        r.v = cur == 3u ? 0 : cur;
        if (want == r.v) {
            r.sel = 0xFF;
            break;
        }
        cmd = (edit_cmd_t){.type = CMD_SET_FILL, .a = track, .b = step, .v = want};
        r.err = sd_extra(cmd, k_fill[want], want, &r.v);
        break;
    }
    case SLOOP_SEQ_SD_LOCK_DEL: {
        if (h->lane >= s_sd_shown.nlocks) break;
        const uint8_t param = s_sd_shown.lk[h->lane].param;
        r.d = (int8_t)param;
        r.v = s_sd_shown.lk[h->lane].value;
        cmd = (edit_cmd_t){.type = CMD_LOCK_DEL, .a = track, .b = step, .n = param};
        if (!state_apply(&cmd)) {
            hint_reject("UNLOCK");
            r.err = SEQ_ERR_REJECTED;
            break;
        }
        r.err = state_read_seq_status();
        if (r.err == SEQ_STATUS_OK) r.err = 0;
        if (r.err == 0u) hint_store("UNLOCKED", 0);
        else sd_hint_lock_status(r.err, "UNLOCK");
        break;
    }
    case SLOOP_SEQ_SD_LOCK_ADD:
        sd_pick_build(track);
        r.v = s_pick.n;
        if (s_pick.n == 0u) hint_store("NO LOCKABLE PARAM", 1);
        else s_dialog = SEQ_DLG_LOCK_PICK;
        break;
    case SLOOP_SEQ_SD_PICK_ITEM: {
        if (h->lane >= s_pick.n) break;
        const uint8_t param = s_pick.item[h->lane].id;
        sloop_lock_t locks[SLOOP_UI_NLOCK];
        bool has = false;
        const uint8_t n = sloop_ui_locks(track, locks);
        for (uint8_t i = 0; i < n; i++) has = has || (locks[i].step == step && locks[i].param == param);
        s_dialog = SEQ_DLG_STEP_SYNTH; /* 选了就回步对话框（锁表满：关选择器 + 提示）*/
        r.d = (int8_t)param;
        /* 预检：这一键没有锁而锁表（上游 NLOCK）已满 ⇒ 设备必回 rc 3，不发（LOCAL 由引擎判）*/
        if (!has && n >= SLOOP_UI_NLOCK) {
            hint_store("LOCK TABLE FULL", 1);
            r.err = SEQ_STATUS_FULL;
            break;
        }
        /* 锁值 = 该轨当前参数（上游 LOCK 旋钮从现值起）：COMPANION = 设备 TRACK_DUMP 的线上值 */
        r.v = sloop_ui_param_value(track, param);
        cmd = (edit_cmd_t){.type = CMD_LOCK_SET, .a = track, .b = step, .n = param, .v = (uint16_t)r.v};
        if (!state_apply(&cmd)) {
            hint_reject("LOCK");
            r.err = SEQ_ERR_REJECTED;
            break;
        }
        r.err = state_read_seq_status();
        if (r.err == SEQ_STATUS_OK) r.err = 0;
        if (r.err == 0u) {
            sd_param_label(track, param, label, sizeof label);
            snprintf(text, sizeof(text), "LOCKED %s", label);
            hint_store(text, 0);
            if (sloop_ui_companion()) { /* 设备侧结果稍后才到（rc 3 ⇒ seq_status = FULL，update 盯）*/
                s_lock_wait = 80;
                s_lock_param = param;
            }
        } else {
            sd_hint_lock_status(r.err, "LOCK");
        }
        break;
    }
    case SLOOP_SEQ_SD_DRUM_ON: {
        uint8_t bit = 0;
        uint16_t mask = 0;
        r.d = (int8_t)h->lane;
        r.err = seq_lane_edit(step, h->lane, 2, -1, -1, &bit, &mask);
        r.v = (int16_t)mask;
        r.sel = bit;
        hint_result(r.err, step, h->lane);
        break;
    }
    case SLOOP_SEQ_SD_DRUM_LVL:
    case SLOOP_SEQ_SD_DRUM_RAT: {
        const bool lvl = h->btn == SLOOP_SEQ_SD_DRUM_LVL;
        const uint8_t lane = h->lane, k = (uint8_t)h->edge;
        r.d = (int8_t)lane;
        r.v = lvl ? seq_get2(s_steps[step].drum.lvl, lane) : seq_get2(s_steps[step].drum.rat, lane);
        if (((s_steps[step].drum.on >> lane) & 1u) == 0u) { /* 没开的 lane：LVL / RAT 是禁用态——不写、只回显 */
            r.sel = 0xFF;
            break;
        }
        r.err = seq_lane_edit(step, lane, -1, lvl ? (int8_t)k : -1, lvl ? -1 : (int8_t)k, NULL, NULL);
        if (r.err == 0u) {
            r.v = k;
            if (lvl) hint_cell(step, lane, k_lvl_code[k]);
            else {
                snprintf(text, sizeof(text), "STEP %u %s RAT x%u", (unsigned)step + 1u, sloop_ui_seq_lane_name(lane),
                         (unsigned)k + 1u);
                hint_store(text, 0);
            }
        } else {
            hint_result(r.err, step, lane);
        }
        break;
    }
    default: break;
    }
    if (out != NULL) *out = r;
    return r.err;
}

/* ------------------------------------------------------------ 手势 --- */

static void grid_draw(lv_event_t *e);

static uint8_t seq_roll_tap(const seq_hit_t *h, sloop_tap_result_t *out);

typedef enum { SEQ_G_NONE = 0, SEQ_G_LEVEL = 1, SEQ_G_PAINT = 2 } seq_gesture_t;
/* 手势状态只在 LVGL 任务（网格事件回调）里读写 */
static EXT_RAM_BSS_ATTR bool s_g_active; /* 按下成立（有指针、网格对象在） */
static EXT_RAM_BSS_ATTR bool s_g_moved;  /* 按下后移动超过 SEQ_MOVE_PX：不是点击，长按也不接手势 */
static EXT_RAM_BSS_ATTR bool s_g_used;   /* 本次按压已被长按手势或点击消费 */
static EXT_RAM_BSS_ATTR seq_gesture_t s_g_kind;
static EXT_RAM_BSS_ATTR seq_hit_t s_g_hit; /* 按下点 */
static EXT_RAM_BSS_ATTR int32_t s_g_x0, s_g_y0;
static EXT_RAM_BSS_ATTR uint8_t s_g_track;           /* 起手时的选中轨：中途换轨即放弃 */
static EXT_RAM_BSS_ATTR uint8_t s_g_base, s_g_rank;  /* 力度拖动：起手档 / 当前档（k_lvl_order 下标） */
static EXT_RAM_BSS_ATTR uint8_t s_g_step, s_g_lane;  /* 手势正在操作的格（描边） */
static EXT_RAM_BSS_ATTR bool s_g_hold; /* 卷帘：按下点在音符上 ⇒ 本次按压容器不滚（松手 / 丢失时恢复）*/

static void gesture_press(void)
{
    s_g_active = s_grid != NULL;
    s_g_moved = false;
    s_g_used = false;
    s_g_kind = SEQ_G_NONE;
    s_g_hit = (seq_hit_t){.kind = SEQ_HIT_NONE};
    lv_indev_t *indev = lv_indev_active();
    if (!s_g_active || indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    s_g_x0 = p.x;
    s_g_y0 = p.y;
    s_g_track = sloop_ui_selected_track();
    s_g_hit = seq_hit(p.x, p.y - UI_TAB_BAR_H);
    /* 卷帘：按在音符上（任意缘）⇒ 容器本次按压不滚——后面的拖动归音符（移动 / 拉长 / 群移在 page_seq_roll 的
     * 手势状态机：gesture_move 起手与预览、gesture_end 提交），不能先被容器滚走。选择态的空格同样不滚（拖动 =
     * 框选）。非选择态的空格照常是容器的滚动（框选要长按）。 */
    const bool roll = !s_key.drum && s_scroll != NULL;
    s_g_hold = roll && s_g_active &&
               (s_g_hit.kind == SEQ_HIT_NOTE || (s_g_hit.kind == SEQ_HIT_CELL && page_seq_roll_sel_mode()));
    if (roll) {
        const uint8_t press = s_g_hit.kind == SEQ_HIT_NOTE ? SEQ_ROLL_PRESS_NOTE
                           : s_g_hit.kind == SEQ_HIT_CELL ? SEQ_ROLL_PRESS_CELL : SEQ_ROLL_PRESS_NONE;
        page_seq_roll_gesture_press(p.x, p.y - UI_TAB_BAR_H, press, s_g_hit.step, s_g_hit.pitch, s_g_hit.edge);
    }
    if (s_g_hold) lv_obj_set_scroll_dir(s_scroll, LV_DIR_NONE);
}

static bool gesture_point(lv_point_t *p)
{
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) return false;
    lv_indev_get_point(indev, p);
    return true;
}

/* 滚动容器的方向（鼓轨只横滚；卷帘两轴）：长按手势起手时暂置 NONE，松手 / 换轨放弃时按这里恢复 */
/* 步编辑对话框开着 ⇒ NONE：模态期间容器不滚（卡片画在视口坐标上，长按手势松手后的恢复也走这里）*/
static lv_dir_t seq_scroll_dir(void)
{
    return s_dialog >= SEQ_DLG_STEP_SYNTH ? LV_DIR_NONE : s_key.drum ? LV_DIR_HOR : LV_DIR_ALL;
}

/* 长按起手：亮格 ⇒ 力度拖动；空格 ⇒ 拖画（首格立即置 on）。手势接管指针，容器本次按压不滚。
 * 卷帘（合成轨）：长按空格 ⇒ 框选立即起手；选择态长按音符 ⇒ 选中音的拷贝拖（page_seq_roll_gesture_long）；
 * 非选择态长按音符不起手。无论起没起手，本次按压都算已消费——长按后的松手不算点击（不会误删 / 误加音）。 */
static void gesture_begin(void)
{
    if (!s_g_active || s_g_moved || s_g_used || s_dialog != SEQ_DLG_CLOSED) return; /* 对话框（任一种）开着：不起手 */
    if (!s_key.drum) {
        if (s_g_hit.kind != SEQ_HIT_CELL && s_g_hit.kind != SEQ_HIT_NOTE) return;
        s_g_used = true;
        if (s_g_track == sloop_ui_selected_track() && page_seq_roll_gesture_long()) {
            lv_obj_set_scroll_dir(s_scroll, LV_DIR_NONE);
        }
        return;
    }
    if (s_g_hit.kind != SEQ_HIT_CELL) return;
    s_g_used = true;
    sloop_ui_step_t s;
    if (!sloop_ui_step(SEQ_DRUM, s_g_hit.step, &s)) return;
    s_g_step = s_g_hit.step;
    s_g_lane = s_g_hit.lane;
    s_sel_step = s_g_step;
    s_sel_lane = s_g_lane;
    lv_obj_set_scroll_dir(s_scroll, LV_DIR_NONE);
    lv_obj_invalidate(s_grid);
    if (((s.drum.on >> s_g_hit.lane) & 1u) != 0u) {
        s_g_kind = SEQ_G_LEVEL;
        s_g_base = k_lvl_rank[seq_get2(s.drum.lvl, s_g_hit.lane)];
        s_g_rank = s_g_base;
        hint_cell(s_g_step, s_g_lane, k_lvl_name[seq_get2(s.drum.lvl, s_g_lane)]);
        return;
    }
    s_g_kind = SEQ_G_PAINT;
    hint_result(seq_lane_edit(s_g_step, s_g_lane, 1, -1, -1, NULL, NULL), s_g_step, s_g_lane);
}

static void gesture_move(void)
{
    if (!s_g_active) return;
    lv_point_t p;
    if (!gesture_point(&p)) return;
    if (!s_g_moved && (abs(p.x - s_g_x0) > SEQ_MOVE_PX || abs(p.y - s_g_y0) > SEQ_MOVE_PX)) {
        s_g_moved = true;
    }
    if (s_g_kind == SEQ_G_NONE) {
        /* 长按前：横滚归容器，点击归松手。卷帘的拖动（移动 / 拉长 / 起点 / 群移 / 框选的预览）在这里：
         * 越过移动阈（非选择态空格除外——它不起手，容器照常滚）或长按起手之后，手势在 page_seq_roll 的状态机。 */
        if (!s_key.drum && page_seq_roll_gesture_active()) {
            if (sloop_ui_selected_track() != s_g_track) {
                page_seq_roll_gesture_cancel(); /* 中途换轨：放弃，把滚动还给容器 */
                if (s_scroll != NULL) lv_obj_set_scroll_dir(s_scroll, seq_scroll_dir());
                return;
            }
            (void)page_seq_roll_gesture_move(p.x, p.y - UI_TAB_BAR_H, true);
            return;
        }
        if (!s_key.drum && s_g_active && s_g_track == sloop_ui_selected_track() &&
            page_seq_roll_gesture_move(p.x, p.y - UI_TAB_BAR_H, s_g_moved)) {
            s_g_hold = true; /* 起手（音符的移动 / 拉长 / 起点、选择态的框选 / 群移）：容器本次按压不滚 */
            if (s_scroll != NULL) lv_obj_set_scroll_dir(s_scroll, LV_DIR_NONE);
            return;
        }
        if (s_g_hold && s_g_moved && sloop_ui_selected_track() != s_g_track) {
            s_g_hold = false; /* 中途换轨：放弃，把滚动还给容器 */
            if (s_scroll != NULL) lv_obj_set_scroll_dir(s_scroll, seq_scroll_dir());
        }
        return;
    }
    if (sloop_ui_selected_track() != s_g_track) {
        s_g_kind = SEQ_G_NONE;
        lv_obj_set_scroll_dir(s_scroll, seq_scroll_dir());
        lv_obj_invalidate(s_grid);
        return;
    }
    if (s_g_kind == SEQ_G_LEVEL) {
        /* 上拖加档，每档 30px（四舍五入），钳在 GHOST..HARD；换档才写 */
        const int32_t dy = s_g_y0 - p.y;
        const int32_t n = dy >= 0 ? (dy + SEQ_LVL_STEP_PX / 2) / SEQ_LVL_STEP_PX
                                  : (dy - SEQ_LVL_STEP_PX / 2) / SEQ_LVL_STEP_PX;
        int32_t rank = (int32_t)s_g_base + n;
        if (rank < 0) rank = 0;
        if (rank > 3) rank = 3;
        if ((uint8_t)rank == s_g_rank) return;
        s_g_rank = (uint8_t)rank;
        const uint8_t lvl = k_lvl_order[rank];
        const uint8_t err = seq_lane_edit(s_g_step, s_g_lane, -1, (int8_t)lvl, -1, NULL, NULL);
        if (err == 0u) hint_cell(s_g_step, s_g_lane, k_lvl_name[lvl]);
        else hint_result(err, s_g_step, s_g_lane);
        return;
    }
    /* 拖画：只在手指进入新格时写（Sloop Go：不插值），已亮的不动 */
    const seq_hit_t h = seq_hit(p.x, p.y - UI_TAB_BAR_H);
    if (h.kind != SEQ_HIT_CELL || (h.step == s_g_step && h.lane == s_g_lane)) return;
    s_g_step = h.step;
    s_g_lane = h.lane;
    sloop_ui_step_t s;
    if (sloop_ui_step(SEQ_DRUM, h.step, &s) && ((s.drum.on >> h.lane) & 1u) != 0u) {
        lv_obj_invalidate(s_grid);
        return;
    }
    hint_result(seq_lane_edit(h.step, h.lane, 1, -1, -1, NULL, NULL), h.step, h.lane);
    lv_obj_invalidate(s_grid);
}

/* 松手 / 丢失按压：结束手势、把横滚还给容器。moved / used 留给紧随的点击事件（拖过的松手 s_g_moved 为真 ⇒
 * 不算点击；长按框选 s_g_used 为真 ⇒ 同）。卷帘的拖动在这里提交（commit；丢失按压只取消）——未起手的按压
 * 仍是点击，交给紧随的 CLICKED。换轨后的松手只取消，不提交到当前轨。 */
static void gesture_end(bool commit)
{
    if (s_g_kind != SEQ_G_NONE) {
        s_g_kind = SEQ_G_NONE;
        if (s_grid != NULL) lv_obj_invalidate(s_grid);
    }
    if (!s_key.drum) page_seq_roll_gesture_end(commit && s_g_track == sloop_ui_selected_track());
    s_g_hold = false;
    if (s_scroll != NULL) lv_obj_set_scroll_dir(s_scroll, seq_scroll_dir());
    s_g_active = false;
}

/* 点击的唯一入口（SHORT_CLICKED 先于 CLICKED；长按后只有 CLICKED）：没移动过、也没被长按手势
 * 消费的按压才算点击，同一次松手只消费一次。按**按下点**动作。 */
static void gesture_click(void)
{
    const seq_hit_t h = s_g_hit;
    const bool click = !s_g_moved && !s_g_used && h.kind != SEQ_HIT_NONE;
    s_g_used = true;
    s_g_moved = false;
    s_g_hit.kind = SEQ_HIT_NONE;
    if (!click) return;
    if (h.kind == SEQ_HIT_DIALOG) {
        (void)seq_dialog_choose(h.btn, NULL); /* 模态：对话框开着时网格只把点击交给它 */
    } else if (h.kind == SEQ_HIT_STEPDLG && s_g_track == sloop_ui_selected_track()) {
        (void)seq_stepdlg_action(&h, NULL); /* 步编辑对话框：按按下点命中；换轨后的松手不再派发 */
    } else if (h.kind == SEQ_HIT_HEADER) seq_select_step(h.step);
    else if (h.kind == SEQ_HIT_KEYS) page_seq_roll_pitch_set(h.pitch);
    else if (h.kind == SEQ_HIT_CELL && s_key.drum && s_g_track == sloop_ui_selected_track())
        (void)seq_toggle(h.step, h.lane, NULL, NULL);
    else if ((h.kind == SEQ_HIT_CELL || h.kind == SEQ_HIT_NOTE) && s_g_track == sloop_ui_selected_track())
        (void)seq_roll_tap(&h, NULL); /* 卷帘点按（加 / 删 / 选择）；中途换轨的松手不落到新轨 */
}

static void grid_event_cb(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: grid_draw(e); break;
    case LV_EVENT_PRESSED: gesture_press(); break;
    case LV_EVENT_PRESSING: gesture_move(); break;
    case LV_EVENT_LONG_PRESSED: gesture_begin(); break;
    case LV_EVENT_RELEASED: gesture_end(true); break;
    case LV_EVENT_INDEV_RESET: /* 测试 indev 安全取消：与丢失按压一样，只取消、不提交 */
    case LV_EVENT_PRESS_LOST:
        s_g_moved = true; /* 不会再有 CLICKED：也别让残留的标志吞掉下一次点击 */
        gesture_end(false);
        break;
    case LV_EVENT_SHORT_CLICKED:
    case LV_EVENT_CLICKED: gesture_click(); break;
    default: break;
    }
}

/* 对话框：面板 + 标题 + 三个按钮（焦点 = s_dialog；坐标以 s_scroll 的屏幕左上角为基准，与 seq_hit 同一组宏）*/
static void seq_draw_dialog(lv_layer_t *layer, const lv_area_t *v)
{
    const int32_t x = v->x1 + SEQ_VIEW_X + (SEQ_VIEW_W - SEQ_DLG_W) / 2;
    const int32_t y = v->y1 + (SEQ_VIEW_H - SEQ_DLG_H) / 2;

    for (int i = 0; i < 2; i++) { /* 2px 强调色边框 */
        seq_draw_rect(layer, x - 2 + i, y - 2 + i, SEQ_DLG_W + 4 - 2 * i, 2, UI_ACCENT, 0);
        seq_draw_rect(layer, x - 2 + i, y + SEQ_DLG_H + i, SEQ_DLG_W + 4 - 2 * i, 2, UI_ACCENT, 0);
        seq_draw_rect(layer, x - 2 + i, y - 2 + i, 2, SEQ_DLG_H + 4 - 2 * i, UI_ACCENT, 0);
        seq_draw_rect(layer, x + SEQ_DLG_W + i, y - 2 + i, 2, SEQ_DLG_H + 4 - 2 * i, UI_ACCENT, 0);
    }
    seq_draw_rect(layer, x, y, SEQ_DLG_W, SEQ_DLG_H, UI_PANEL, 8);
    if (s_dlg_kind == SEQ_DLG_KIND_RELOAD_SEND) {
        /* 标题 + 说明两行（几何不变：标题行让出一半给 14px 的说明）*/
        seq_draw_text(layer, SEQ_FONT_BAR, x, y + 14, SEQ_DLG_W, 24, UI_TEXT, LV_TEXT_ALIGN_CENTER,
                  "DEVICE RELOADED SINCE THE DRAFT");
        seq_draw_text(layer, SEQ_FONT_GRID, x, y + 40, SEQ_DLG_W, 26, UI_TEXT, LV_TEXT_ALIGN_CENTER,
                  s_dlg_track < APP_STATE_TRACKS ? "SEND OVERWRITES THE RELOADED PATTERN" : "SEND ALL OVERWRITES THE RELOADED PATTERNS");
    } else {
        seq_draw_text(layer, SEQ_FONT_BAR, x, y + 16, SEQ_DLG_W, 32, UI_TEXT, LV_TEXT_ALIGN_CENTER, "UNSENT STORE DRAFTS");
    }
    for (int i = 0; i < 3; i++) {
        const bool focus = s_key.dialog == (uint8_t)(i + 1);
        const int32_t bx = v->x1 + SEQ_DLG_BTN_X(i);
        const int32_t by = v->y1 + (SEQ_DLG_BTN_Y - SEQ_VIEW_Y);
        seq_draw_rect(layer, bx, by, SEQ_DLG_BTN_W, SEQ_DLG_BTN_H, focus ? UI_ACCENT : UI_PANEL_HI, SEQ_BAR_RADIUS);
        seq_draw_text(layer, SEQ_FONT_BAR, bx, by, SEQ_DLG_BTN_W, SEQ_DLG_BTN_H, focus ? UI_BG : UI_TEXT,
                  LV_TEXT_ALIGN_CENTER, dlg_text(i));
    }
}

/* 草稿轨号表（状态行 `drafts 1,3`；无草稿 = 0）*/
static void seq_drafts_text(uint8_t mask, char *out, size_t cap)
{
    size_t n = 0;

    out[0] = '\0';
    for (uint8_t t = 0; t < APP_STATE_TRACKS && n + 3u < cap; t++) {
        if ((mask & (1u << t)) == 0u) continue;
        n += (size_t)snprintf(out + n, cap - n, "%s%u", n != 0u ? "," : "", (unsigned)t + 1u);
    }
    if (n == 0u) snprintf(out, cap, "0");
}

/* ---- 步编辑对话框的绘制（5D-1b Task 8；读 s_sd_shown / s_dlg_step，几何与 sd_hit 同一组宏）------------------ */
static void sd_chip(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, const char *text, bool on, bool enabled)
{
    seq_draw_rect(layer, x, y, w, h, on ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_BG, SEQ_BAR_RADIUS);
    seq_draw_text(layer, SEQ_FONT_BAR, x, y, w, h, on ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, text);
}

/* 卡片：2px 强调色边框 + 面板底（与「未发送草稿」对话框同一外观）*/
static void sd_card(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h)
{
    for (int i = 0; i < 2; i++) {
        seq_draw_rect(layer, x - 2 + i, y - 2 + i, w + 4 - 2 * i, 2, UI_ACCENT, 0);
        seq_draw_rect(layer, x - 2 + i, y + h + i, w + 4 - 2 * i, 2, UI_ACCENT, 0);
        seq_draw_rect(layer, x - 2 + i, y - 2 + i, 2, h + 4 - 2 * i, UI_ACCENT, 0);
        seq_draw_rect(layer, x + w + i, y - 2 + i, 2, h + 4 - 2 * i, UI_ACCENT, 0);
    }
    seq_draw_rect(layer, x, y, w, h, UI_PANEL, 8);
}

/* LENGTH + 的前提（与动作同一判定）：音尾之后还有一步且那一步不是新起音 */
static bool sd_len_room(uint8_t step, uint8_t len)
{
    const uint8_t plen = sloop_ui_seq_len(s_dlg_track);
    return len != 0u && step < plen && step + len < plen &&
           !state_step_is_on(s_steps[step + len].synth.n, s_steps[step + len].synth.time);
}

static void sd_draw_title(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    char text[16];
    int32_t x, y, w, h;
    snprintf(text, sizeof(text), "STEP %u", (unsigned)s_dlg_step + 1u);
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + 4, 200, SEQ_SD_BTN_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, text);
    sd_rect(SLOOP_SEQ_SD_PREV, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "<", false, true);
    sd_rect(SLOOP_SEQ_SD_NEXT, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, ">", false, true);
    sd_rect(SLOOP_SEQ_SD_CLOSE, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "X", false, true);
}

static void sd_draw_synth(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    static const char *const k_name[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const bool k_black[12] = {false, true, false, true, false, false, true, false, true, false, true, false};
    static const char *const k_fill[3] = {"ALWAYS", "FILL", "NO FILL"};
    static const uint8_t k_fill_ctl[3] = {SLOOP_SEQ_SD_FILL_0, SLOOP_SEQ_SD_FILL_1, SLOOP_SEQ_SD_FILL_2};
    char text[32];
    const bool note = sd_is_note();
    const uint8_t len = s_sd_shown.note_len, step = s_dlg_step;
    int32_t x, y, w, h;

    /* A 行：LENGTH − N + | REST TIE ACCENT SLIDE */
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_ROW_A_Y, 96, SEQ_SD_CHIP_H, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
                  "LENGTH");
    snprintf(text, sizeof(text), "%u", (unsigned)len);
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 168, cy + SEQ_SD_ROW_A_Y, 48, SEQ_SD_CHIP_H, len != 0u ? UI_TEXT : UI_TEXT_DIM,
                  LV_TEXT_ALIGN_CENTER, len != 0u ? text : "-");
    sd_rect(SLOOP_SEQ_SD_LEN_DN, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "-", false, len > 1u);
    sd_rect(SLOOP_SEQ_SD_LEN_UP, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "+", false, sd_len_room(step, len));
    sd_rect(SLOOP_SEQ_SD_REST, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "REST", s_sd_shown.time == 2u || (s_sd_shown.time == 0u && s_sd_shown.n == 0u), true);
    sd_rect(SLOOP_SEQ_SD_TIE, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "TIE", s_sd_shown.time == 1u, true);
    sd_rect(SLOOP_SEQ_SD_ACCENT, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "ACCENT", (s_sd_shown.flags & 1u) != 0u, note);
    sd_rect(SLOOP_SEQ_SD_SLIDE, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "SLIDE", (s_sd_shown.flags & 2u) != 0u, note);

    /* B 行：NUDGE − v + | FILL ALWAYS / FILL / NO FILL */
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_ROW_B_Y, 96, SEQ_SD_CHIP_H, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
                  "NUDGE");
    snprintf(text, sizeof(text), "%+d", (int)s_sd_shown.micro);
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 168, cy + SEQ_SD_ROW_B_Y, 64, SEQ_SD_CHIP_H, UI_TEXT, LV_TEXT_ALIGN_CENTER, text);
    sd_rect(SLOOP_SEQ_SD_NUDGE_DN, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "-", false, s_sd_shown.micro > -32);
    sd_rect(SLOOP_SEQ_SD_NUDGE_UP, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "+", false, s_sd_shown.micro < 31);
    const uint8_t fill = s_sd_shown.fill == 3u ? 0u : s_sd_shown.fill; /* raw 3 = NORMAL，按 ALWAYS 显示 */
    for (int i = 0; i < 3; i++) {
        sd_rect(k_fill_ctl[i], 0, &x, &y, &w, &h);
        sd_chip(layer, cx + x, cy + y, w, h, k_fill[i], fill == (uint8_t)i, true);
    }

    /* 屏上钢琴 C3..B3 / C4..B4（Sloop Go 的 Piano：两排 × 12，点 = 该步 toggle）：在该步响着的音 = 轨色 */
    const uint32_t color = ui_track_color(s_dlg_track);
    for (int k = 0; k < 24; k++) {
        const uint8_t pitch = (uint8_t)(SEQ_SD_KEY_BASE + k), semi = (uint8_t)(k % 12);
        const bool on = page_seq_roll_step_has_pitch(step, pitch);
        sd_rect(SLOOP_SEQ_SD_KEY, k, &x, &y, &w, &h);
        seq_draw_rect(layer, cx + x, cy + y, w, h, on ? color : k_black[semi] ? UI_BG : UI_PANEL_HI, 6);
        snprintf(text, sizeof(text), "%s%u", k_name[semi], (unsigned)(pitch / 12u) - 1u);
        seq_draw_text(layer, SEQ_FONT_BAR, cx + x, cy + y, w, h, on ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, text);
    }

    /* LOCKS：标签行（放不下的写在标签里）+ `+ LOCK`；每行「参数名 = 值」+ × */
    if (s_sd_shown.nlocks > SEQ_SD_LOCK_ROWS) {
        snprintf(text, sizeof(text), "LOCKS (+%u MORE)", (unsigned)(s_sd_shown.nlocks - SEQ_SD_LOCK_ROWS));
    } else {
        snprintf(text, sizeof(text), "LOCKS%s", s_sd_shown.nlocks == 0u ? " NONE" : "");
    }
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_LOCK_LABEL_Y, SEQ_SD_W - 200, SEQ_SD_DRUM_ROW_HGT, UI_TEXT_DIM,
                  LV_TEXT_ALIGN_LEFT, text);
    sd_rect(SLOOP_SEQ_SD_LOCK_ADD, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "+ LOCK", false, true);
    for (int i = 0; i < SEQ_SD_LOCK_ROWS && i < s_sd_shown.nlocks; i++) {
        char label[16];
        sd_param_label(s_dlg_track, s_sd_shown.lk[i].param, label, sizeof label);
        snprintf(text, sizeof(text), "%s = %d", label, (int)s_sd_shown.lk[i].value);
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_LOCK_Y + i * SEQ_SD_LOCK_ROW_H, SEQ_SD_W - 96,
                      SEQ_SD_DRUM_ROW_HGT, UI_TEXT, LV_TEXT_ALIGN_LEFT, text);
        sd_rect(SLOOP_SEQ_SD_LOCK_DEL, i, &x, &y, &w, &h);
        sd_chip(layer, cx + x, cy + y, w, h, "X", false, true);
    }
}

static void sd_draw_drum(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    char text[32];
    int32_t x, y, w, h;
    const sloop_ui_step_t *s = &s_steps[s_dlg_step];

    for (int lane = 0; lane < (int32_t)SEQ_ROWS; lane++) {
        const bool on = ((s->drum.on >> lane) & 1u) != 0u;
        const int32_t ry = cy + SEQ_SD_DRUM_Y0 + lane * SEQ_SD_DRUM_ROW_H;
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, ry, 150, SEQ_SD_DRUM_ROW_HGT, on ? UI_TEXT : UI_TEXT_DIM,
                      LV_TEXT_ALIGN_LEFT, sloop_ui_seq_lane_name((uint8_t)lane));
        sd_rect(SLOOP_SEQ_SD_DRUM_ON, lane, &x, &y, &w, &h);
        sd_chip(layer, cx + x, cy + y, w, h, "ON", on, true);
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 264, ry, 44, SEQ_SD_DRUM_ROW_HGT, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT, "LVL");
        for (int k = 0; k < 4; k++) {
            sd_rect(SLOOP_SEQ_SD_DRUM_LVL, lane * 4 + k, &x, &y, &w, &h);
            sd_chip(layer, cx + x, cy + y, w, h, k_lvl_code[k], on && seq_get2(s->drum.lvl, (uint8_t)lane) == (uint8_t)k, on);
        }
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 700, ry, 44, SEQ_SD_DRUM_ROW_HGT, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT, "RAT");
        for (int k = 0; k < 4; k++) {
            sd_rect(SLOOP_SEQ_SD_DRUM_RAT, lane * 4 + k, &x, &y, &w, &h);
            snprintf(text, sizeof(text), "x%u", (unsigned)k + 1u);
            sd_chip(layer, cx + x, cy + y, w, h, text, on && seq_get2(s->drum.rat, (uint8_t)lane) == (uint8_t)k, on);
        }
    }
}

/* 锁选择器：合成卡片之上的第二张卡片（3 列 × 14 行；这一步已有锁的参数 = 选中态；行 = 参数名 + 当时的值）*/
static void sd_draw_pick(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    char text[40], label[16];
    const int32_t x0 = cx + SEQ_SD_PICK_X - SEQ_SD_X, y0 = cy + SEQ_SD_PICK_Y - SEQ_SD_Y;

    sd_card(layer, x0, y0, SEQ_SD_PICK_W, SEQ_SD_PICK_H);
    seq_draw_text(layer, SEQ_FONT_BAR, x0 + 16, y0 + 10, 400, SEQ_SD_BTN_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, "LOCK PARAM");
    seq_draw_text(layer, SEQ_FONT_BAR, x0 + SEQ_SD_PICK_W - 516, y0 + 10, 500, SEQ_SD_BTN_H, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
                  "TAP = LOCK AT CURRENT VALUE");
    for (uint32_t i = 0; i < s_pick.n; i++) {
        const int32_t ix = x0 + 16 + (int32_t)(i / SEQ_SD_PICK_ROWS) * SEQ_SD_PICK_COL_PITCH;
        const int32_t iy = y0 + 52 + (int32_t)(i % SEQ_SD_PICK_ROWS) * SEQ_SD_DRUM_ROW_H;
        const uint8_t id = s_pick.item[i].id;
        bool has = false;
        for (uint8_t k = 0; k < s_sd_shown.nlocks; k++) has = has || s_sd_shown.lk[k].param == id;
        sd_param_label(s_dlg_track, id, label, sizeof label);
        snprintf(text, sizeof(text), "%s  %d", label, (int)s_pick.item[i].value);
        seq_draw_rect(layer, ix, iy, SEQ_SD_PICK_COL_W, SEQ_SD_DRUM_ROW_HGT, has ? UI_ACCENT : UI_PANEL_HI, SEQ_BAR_RADIUS);
        seq_draw_text(layer, SEQ_FONT_BAR, ix + 12, iy, SEQ_SD_PICK_COL_W - 24, SEQ_SD_DRUM_ROW_HGT, has ? UI_BG : UI_TEXT,
                      LV_TEXT_ALIGN_LEFT, text);
    }
}

static void sd_draw(lv_layer_t *layer, const lv_area_t *v)
{
    seq_draw_dim(layer, v->x1, v->y1, v->x2 - v->x1 + 1, v->y2 - v->y1 + 1);
    const int32_t cx = v->x1 + SEQ_SD_X, cy = v->y1 + SEQ_SD_Y - SEQ_VIEW_Y;
    sd_card(layer, cx, cy, SEQ_SD_W, SEQ_SD_H);
    sd_draw_title(layer, cx, cy);
    if (s_key.dialog == SEQ_DLG_STEP_DRUM) sd_draw_drum(layer, cx, cy);
    else {
        sd_draw_synth(layer, cx, cy);
        if (s_key.dialog == SEQ_DLG_LOCK_PICK) sd_draw_pick(layer, cx, cy);
    }
}

static void grid_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a, v;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    lv_obj_get_coords(s_scroll, &v);
    const int32_t cw = seq_fit_cw();
    const int32_t rh = s_key.drum ? SEQ_ROW_H : (int32_t)page_seq_roll_rh();
    const int32_t cols = s_cols_shown;
    /* 粘性原点：网格对象随容器滚走（a = 对象坐标），视口 v 固定。内容列 x = a.x1 + 键列宽 + col×cw
     * （= v.x1 + 键列宽 + col×cw − scroll_x）、行 y = a.y1 + 表头 + row×rh——seq_hit 反算时减去的就是这对滚量 */
    const int32_t cx0 = a.x1 + SEQ_LANE_W;
    const int32_t cy0 = a.y1 + SEQ_HDR_H;
    /* 只画视口内的列（对象宽可达 64×64px + 键列）*/
    int32_t c0 = (v.x1 - cx0) / cw;
    int32_t c1 = (v.x2 - cx0) / cw;
    if (c0 < 0) c0 = 0;
    if (c1 > cols - 1) c1 = cols - 1;
    /* 卷帘的可见行（行 = 127 − 音高）*/
    int32_t r0 = (v.y1 + SEQ_HDR_H - cy0) / rh;
    int32_t r1 = (v.y2 - cy0) / rh;
    if (r0 < 0) r0 = 0;
    if (r1 > SEQ_ROLL_ROWS - 1) r1 = SEQ_ROLL_ROWS - 1;
    const int32_t ph = s_key.playhead; /* 0xFF = 无播放头 */

    if (!s_key.valid) {
        seq_draw_text(layer, SEQ_FONT_BAR, v.x1 + SEQ_LANE_W + 8, v.y1 + SEQ_HDR_H,
                  v.x2 - v.x1 - SEQ_LANE_W - 16, SEQ_ROW_H, UI_ERROR, LV_TEXT_ALIGN_LEFT,
                  sloop_ui_view_stale() ? "FM-1 NOT CONNECTED" : "LOADING");
    } else if (s_key.drum) {
        const uint32_t color = ui_track_color(s_key.track);
        for (uint32_t r = 0; r < SEQ_ROWS; r++) {
            const int32_t y = cy0 + (int32_t)r * SEQ_ROW_H;
            for (int32_t c = c0; c <= c1; c++) {
                const sloop_ui_step_t *s = &s_steps[c];
                const bool on = ((s->drum.on >> r) & 1u) != 0u;
                draw_cell(layer, seq_col_x(cx0, c), y, cw, SEQ_ROW_H, c, on, seq_get2(s->drum.lvl, (uint8_t)r),
                          seq_get2(s->drum.rat, (uint8_t)r), color);
            }
        }
    } else {
        page_seq_roll_draw_body(layer, &v, cx0, cy0, cw, cols, rh, r0, r1, c0, c1);
        page_seq_roll_draw_notes(layer, cx0, cy0, cw, rh, r0, r1, ui_track_color(s_key.track), s_steps);
        page_seq_roll_draw_marquee(layer, cx0, cy0);
    }

    /* 播放头：表头下整列强调色 20%（压在格 / 音符上，Sloop Go 同）*/
    if (ph >= c0 && ph <= c1) {
        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.base.layer = layer;
        dsc.bg_color = lv_color_hex(UI_ACCENT);
        dsc.bg_opa = LV_OPA_20;
        lv_area_t pa = {.x1 = seq_col_x(cx0, ph), .y1 = v.y1 + SEQ_HDR_H,
                        .x2 = seq_col_x(cx0, ph + 1) - 1, .y2 = v.y2};
        lv_draw_rect(layer, &dsc, &pa);
    }

    /* 步号表头（粘在视口顶；画在主体之后，盖住半截滚到它下面的行）*/
    for (int32_t c = c0; c <= c1; c++) {
        const int32_t x = seq_col_x(cx0, c);
        const bool on = c == ph;
        const bool sel = c == s_key.sel_step; /* 选中步：选中态底 + 正常字（播放头优先） */
        char num[12];
        snprintf(num, sizeof(num), "%u", (unsigned)(c + 1));
        seq_draw_rect(layer, x, v.y1, cw, SEQ_HDR_H, on ? UI_ACCENT : sel ? UI_PANEL_SEL : group_bg(c), 0);
        seq_draw_text(layer, SEQ_FONT_GRID, x, v.y1, cw, SEQ_HDR_H,
                  on ? UI_BG : c % 4 == 0 ? UI_ACCENT : sel ? UI_TEXT : UI_TEXT_DIM,
                  LV_TEXT_ALIGN_CENTER, num);
    }
    /* 键列（粘在视口左；鼓轨 = 页面底，lane 名在上层）——合成轨带键盘八度（音域括号）*/
    if (s_key.drum || s_key.valid) page_seq_roll_draw_keys(layer, &v, cy0, rh, r0, r1, s_key.drum, s_key.oct);

    /* 键盘光标（选中步 × 选中 lane）白描边；长按手势正在操作的格用强调色描边（力度拖 / 拖画跟随手指）*/
    if (!s_key.drum && s_key.valid && s_key.rh != 0u) {
        page_seq_roll_draw_cursor(layer, cx0, cy0, cw, rh, s_key.sel_step); /* 键盘光标：选中步 × 音高光标 */
    }
    if (s_key.drum) {
        if (s_g_kind != SEQ_G_NONE) {
            seq_draw_outline(layer, seq_col_x(cx0, s_g_step), cy0 + (int32_t)s_g_lane * SEQ_ROW_H, cw, SEQ_ROW_H, SEQ_CELL_RADIUS,
                         UI_ACCENT);
        }
        if (s_key.valid) {
            seq_draw_outline(layer, seq_col_x(cx0, s_key.sel_step), cy0 + (int32_t)s_key.sel_lane * SEQ_ROW_H, cw,
                         SEQ_ROW_H, SEQ_CELL_RADIUS, UI_TEXT);
        }
    }
    if (s_key.dialog >= SEQ_DLG_STEP_SYNTH) sd_draw(layer, &v); /* 步编辑对话框：整视口压暗 + 卡片 */
    else if (s_key.dialog != SEQ_DLG_CLOSED) seq_draw_dialog(layer, &v);
}

/* 控制条的指针事件：按下点记坐标，松手（CLICKED）时按**按下点**命中——从按钮拖到空白不触发（DEVICE 页同）*/
static lv_point_t s_bar_press; /* 只在 LVGL 任务里读写 */

static void bar_event_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_DRAW_MAIN) {
        bar_draw(e);
        return;
    }
    if (code == LV_EVENT_PRESSED) {
        lv_indev_t *indev = lv_indev_active();
        if (indev != NULL) lv_indev_get_point(indev, &s_bar_press);
        return;
    }
    if (code != LV_EVENT_CLICKED) return;
    const seq_hit_t h = seq_hit(s_bar_press.x, s_bar_press.y - UI_TAB_BAR_H);
    if (h.kind == SEQ_HIT_BAR) (void)seq_bar_action(h.btn, NULL);
}

lv_obj_t *page_seq_build(lv_obj_t *parent)
{
    /* Now/Late 的真值在 fm1_state（不随页面重建复位：草稿还在就不该悄悄回 Live）；首拍 update 同步镜像 */
    s_store = sloop_ui_seq_late() ? SEQ_LATE : SEQ_NOW;
    s_key = (seq_key_t){.playhead = 0xFF};
    s_key_valid = false;
    s_cols_shown = SEQ_FIT_STEPS;
    s_grid_h = SEQ_VIEW_H;
    page_seq_roll_build();
    memset(s_steps_prev, 0, sizeof s_steps_prev);
    s_g_active = false;
    s_g_kind = SEQ_G_NONE;
    s_g_hold = false;
    s_g_hit = (seq_hit_t){.kind = SEQ_HIT_NONE};
    page_seq_roll_gesture_cancel(); /* 页面重建：上一次的拖动 / 预览作废 */
    s_dialog = SEQ_DLG_CLOSED;
    s_lock_wait = 0;
    s_clear_armed = false;
    s_fit_req = false;

    s_bar = lv_obj_create(parent);
    UI_BUILD_CHECK(s_bar);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_scrollable(s_bar, false);
    lv_obj_set_pos(s_bar, 0, 0);
    lv_obj_set_size(s_bar, SEQ_W, SEQ_BAR_H);
    lv_obj_add_event_cb(s_bar, bar_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_bar, bar_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_bar, bar_event_cb, LV_EVENT_CLICKED, NULL);

    s_names = lv_obj_create(parent);
    UI_BUILD_CHECK(s_names);
    lv_obj_remove_style_all(s_names);
    lv_obj_set_scrollable(s_names, false);
    lv_obj_set_pos(s_names, 0, SEQ_VIEW_Y);
    lv_obj_set_size(s_names, SEQ_LANE_W, SEQ_VIEW_H);
    lv_obj_add_event_cb(s_names, names_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_names, names_event_cb, LV_EVENT_CLICKED, NULL);

    /* 滚动容器横跨整页（键列画在它最左的 SEQ_LANE_W 上）：无滚动条、无弹性/惯性/链式滚动（截屏确定）。
     * 方向按轨型在 update 里设（鼓轨只横滚；卷帘两轴）。长按手势起手后 scroll_dir 暂置 NONE
     * （gesture_begin/gesture_end），普通拖动才是滚动 */
    s_scroll = lv_obj_create(parent);
    UI_BUILD_CHECK(s_scroll);
    lv_obj_remove_style_all(s_scroll);
    lv_obj_set_pos(s_scroll, 0, SEQ_VIEW_Y);
    lv_obj_set_size(s_scroll, SEQ_W, SEQ_VIEW_H);
    lv_obj_set_scroll_dir(s_scroll, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(s_scroll, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_elastic(s_scroll, false);
    lv_obj_set_scroll_momentum(s_scroll, false);
    lv_obj_set_scroll_chain(s_scroll, false);
    lv_obj_set_clickable(s_scroll, false);

    /* 网格对象是滚动容器的可点子对象：格手势（点 = 切换、长按 = 力度 / 拖画）挂在它的指针事件上，
     * 长按前的拖动由容器滚动。宽 = max(键列 + 列数×格宽, 页宽)，高随轨型（卷帘随行高）在 update 里落地 */
    s_grid = lv_obj_create(s_scroll);
    UI_BUILD_CHECK(s_grid);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_scrollable(s_grid, false);
    lv_obj_set_pos(s_grid, 0, 0);
    lv_obj_set_size(s_grid, SEQ_W, SEQ_VIEW_H);
    lv_obj_set_clickable(s_grid, true);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_CLICKED, NULL);
    /* 滚动容器（及其子对象网格）横跨整页：lane 名列要盖在它上面——鼓轨的 lane 名画在网格的键列底之上，
     * 触摸按 z 序先落到 s_names（点 lane 名的回调才有人接）。合成轨由 update 隐藏它。*/
    lv_obj_move_foreground(s_names);
    return parent;
}

void page_seq_update(const app_state_t *st)
{
    if (s_grid == NULL) return;
    const uint8_t track = sloop_ui_selected_track();
    const uint8_t len = sloop_ui_seq_len(track);
    const bool drum = track == APP_STATE_TRACKS - 1u;
    /* Now/Late 的镜像每拍与真值对齐（断线会让 fm1_state 回 Now；动作函数已即时改写过的不变）。
     * 草稿对话框的前提是 Late：切回 Now / 断线 / 换到 LOCAL ⇒ 关闭（Sym+enter 之后选项不得再可点）。
     * 步编辑对话框（5D-1b Task 8）不依赖 Late：Now / Late / LOCAL 都能开，前提见下方步数据判定 */
    s_store = sloop_ui_seq_late() ? SEQ_LATE : SEQ_NOW;
    if (s_store != SEQ_LATE && s_dialog <= SEQ_DLG_CANCEL) s_dialog = SEQ_DLG_CLOSED;
    seq_key_t key = {
        .track = track < APP_STATE_TRACKS ? track : 0u,
        .len = len,
        .queue = st->link.queue_len > 255u ? 255u : (uint8_t)st->link.queue_len,
        .playing = st->core.playing,
        .late = s_store == SEQ_LATE,
        .drum = drum,
        .playhead = 0xFF,
        .drafts = sloop_ui_seq_drafts(),
        .dialog = s_dialog,
    };
    /* 光标留在 LEN 内（切到短轨 / 换工程）；提示邮箱有新条目就取走并重新计时 */
    if (len != 0u && s_sel_step >= len) s_sel_step = (uint8_t)(len - 1u);
    /* 焦点跟随光标：旧 STEP 页退役后 TRANSPORT 页的聚焦步字段仍读状态层焦点（窗口列），由本页的光标
     * 承接——光标步落在步窗内才同步（窗口外的列不可聚焦），不同才写（state_set_focus 记一次面板活动，
     * 不能每拍调用）。 */
    if (len != 0u && track < APP_STATE_TRACKS) {
        const int16_t col = (int16_t)s_sel_step - (int16_t)st->window.window_start;
        if (col >= 0 && col < (int16_t)st->window.window_len &&
            (st->focus_track != track || st->focus_step != (uint8_t)col)) {
            state_set_focus(track, (uint8_t)col);
        }
    }
    key.sel_step = s_sel_step;
    key.sel_lane = s_sel_lane;
    key.pitch = page_seq_roll_pitch();
    key.rev = page_seq_roll_rev();
    key.oct = sloop_ui_input_octave();
    seq_hint_t hint;
    portENTER_CRITICAL(&s_hint_mux);
    hint = s_hint;
    portEXIT_CRITICAL(&s_hint_mux);
    if (hint.seq != s_hint_shown.seq) {
        s_hint_shown = hint;
        s_hint_tick = lv_tick_get();
    }
    key.hint = s_hint_shown.seq != 0u && lv_tick_elaps(s_hint_tick) < SEQ_HINT_MS
                   ? (s_hint_shown.error != 0u ? 2u : 1u)
                   : 0u;
    key.hint_seq = key.hint != 0u ? s_hint_shown.seq : 0u;
    if (key.playing && len != 0u) {
        const uint8_t pos = st->core.step_pos[key.track];
        key.playhead = pos < SLOOP_UI_NSTEP ? (uint8_t)(pos % len) : 0xFF;
    }

    /* 整轨步数据一次取进暂存（每拍 1 次整轨读，不是 64 次单步读）；不可读 = COMPANION 初载中 /
     * 快照不可用 / 非设备选中轨 / LEN 0，此时格不画。 */
    key.valid = len != 0u && sloop_ui_steps(track, s_steps_buf);
    /* 步编辑对话框（5D-1b Task 8）的前提：还在 Sequencer 页、同一选中轨、同一执行端、步数据可读、步在 LEN 内——
     * 离页（含同组子页签：本页只是被隐藏，update 照跑）/ 换轨 / 换模式 / 断线 ⇒ 关闭。轨比较用**打开时的轨**
     * （s_dlg_track）对当前选中轨：拿上一拍的 s_key.track 比，会让「同一拍内换轨再开」的对话框被立即关掉。 */
    if (s_dialog >= SEQ_DLG_STEP_SYNTH &&
        (!sloop_ui_seq_page_active() || s_dlg_track != key.track || s_dlg_mode != sloop_ui_companion() ||
         !key.valid || s_dlg_step >= len)) {
        s_dialog = SEQ_DLG_CLOSED;
    }
    const bool stepdlg = s_dialog >= SEQ_DLG_STEP_SYNTH;
    if (s_key_valid && stepdlg != (s_key.dialog >= SEQ_DLG_STEP_SYNTH)) {
        lv_obj_set_scroll_dir(s_scroll, seq_scroll_dir()); /* 模态期间容器不滚；关了还给手势 */
    }
    /* 联动下锁写的设备侧结果：受理时是 OK，rc 3 / 2 稍后才改成 FULL / INVALID（link_provider 每拍交付）*/
    if (s_lock_wait != 0u) {
        sloop_lock_t locks[SLOOP_UI_NLOCK];
        const uint8_t n = sloop_ui_locks(track, locks);
        bool has = false;
        for (uint8_t i = 0; i < n; i++) has = has || (locks[i].step == s_dlg_step && locks[i].param == s_lock_param);
        const uint8_t lock_status = state_read_seq_status(); /* 不与参数 st（AppState 副本）同名 */
        if (has) {
            s_lock_wait = 0;
        } else if (lock_status == SEQ_STATUS_FULL || lock_status == SEQ_STATUS_INVALID) {
            hint_store(lock_status == SEQ_STATUS_FULL ? "LOCK TABLE FULL" : "NOT LOCKABLE", 1);
            s_lock_wait = 0;
        } else {
            s_lock_wait--;
        }
    }
    /* 与上一拍逐字节比较（任一步变了就整格重画） */
    bool steps_changed = false;
    for (uint32_t i = 0; i < SLOOP_UI_NSTEP; i++) {
        sloop_ui_step_t s = {0};
        if (i < len && key.valid) s = s_steps_buf[i];
        if (memcmp(&s, &s_steps_prev[i], sizeof(s)) != 0) steps_changed = true;
        s_steps[i] = s;
    }
    /* 卷帘音符表：步数据变了、从鼓轨切来、或页面刚重建（build 清了 s_steps_prev，全零合成轨的步数据
     * 等于清零的 prev ⇒ steps_changed 为假，不清会留着上一条轨的音符）才重新解码；绘制与 seq_hit 共用这一份 */
    if (!drum && (steps_changed || s_key.drum || !s_key_valid)) page_seq_roll_refresh(s_steps, len);
    /* 换轨 / 页面重建 ⇒ 清选择（位图的 key 是 (音高, 起点)，对另一条轨没有意义）；换轨 / 换轨型 / 步数据不可读
     * （断线、初载中）⇒ 进行中的卷帘拖动与预览作废（不提交）；换轨后的 FIT 见下 */
    if (!drum && (!s_key_valid || s_key.track != key.track || s_key.drum)) page_seq_roll_sel_clear();
    if (!s_key_valid || s_key.track != key.track || s_key.drum != key.drum || !key.valid) page_seq_roll_gesture_cancel();
    key.rev = page_seq_roll_rev();
    /* 步对话框的读数（micro / fill / 该步的 time·flags·音长 / 该步的锁）每拍重取，与上一拍比较 ⇒ 变了才重画 */
    if (stepdlg) sd_refresh(track, s_dlg_step);
    const bool sd_changed = stepdlg && memcmp(&s_sd, &s_sd_shown, sizeof s_sd) != 0;
    key.sdstep = s_dlg_step;

    /* 控制条文案（每拍重排，与已画文本比较；名字/计数变了才失效控制条） */
    char track_text[SEQ_TEXT_LEN], voice_text[SEQ_TEXT_LEN], status_text[SEQ_TEXT_LEN];
    if (drum) {
        snprintf(track_text, sizeof(track_text), "DRM");
        snprintf(voice_text, sizeof(voice_text), "%s", st->sound.kit_name);
    } else {
        snprintf(track_text, sizeof(track_text), "T%u", (unsigned)key.track + 1u);
        snprintf(voice_text, sizeof(voice_text), "%s %s", st->sound.engine_name,
                 st->sound.preset_name);
    }
    char drafts[12];
    seq_drafts_text(key.drafts, drafts, sizeof drafts);
    snprintf(status_text, sizeof(status_text), "LEN %u | drafts %s | queue %u", (unsigned)key.len, drafts,
             (unsigned)key.queue);
    /* 键盘八度 ≠ 0 时追加（鼓轨同样显示：八度键在任何页都生效，当前八度要看得见）*/
    if (key.oct != 0) {
        const int n = (int)strlen(status_text);
        snprintf(status_text + n, sizeof(status_text) - (size_t)n, " | OCT %+d", (int)key.oct);
    }
    const bool first = !s_key_valid;
    /* FIT：卷帘 = FIT 按钮的请求，或选中轨落到合成轨（含首拍）⇒ 按音符范围选行高、竖向居中、横向到第一个音；
     * 行高先于网格尺寸落地。鼓轨的 FIT（横滚归零）在列数落地之后 */
    const bool fit_req = s_fit_req;
    s_fit_req = false;
    int32_t fit_x = 0, fit_y = 0;
    const bool fit_roll = !drum && (fit_req || first || s_key.track != key.track || s_key.drum);
    if (fit_roll) page_seq_roll_fit(key.valid, &fit_x, &fit_y);
    key.rh = drum ? (uint8_t)SEQ_ROW_H : page_seq_roll_rh();

    const bool bar_changed = first || s_key.track != key.track || s_key.drum != key.drum || s_key.rev != key.rev ||
                             s_key.late != key.late || s_key.hint != key.hint || s_key.hint_seq != key.hint_seq ||
                             s_key.drafts != key.drafts ||
                             (s_key.dialog >= SEQ_DLG_STEP_SYNTH) != stepdlg || /* 控制条的压暗随步对话框开关 */
                             strcmp(track_text, s_track_shown) != 0 ||
                             strcmp(voice_text, s_voice_shown) != 0 ||
                             strcmp(status_text, s_status_shown) != 0;
    const bool kind_changed = first || s_key.drum != key.drum; /* 轨型（鼓 / 合成）变了 */
    const bool names_changed = kind_changed;
    const bool grid_changed = first || steps_changed || s_key.track != key.track ||
                              kind_changed || s_key.len != key.len ||
                              s_key.valid != key.valid || s_key.playing != key.playing ||
                              s_key.sel_step != key.sel_step || s_key.sel_lane != key.sel_lane ||
                              s_key.dialog != key.dialog || s_key.rh != key.rh || sd_changed ||
                              s_key.sdstep != key.sdstep ||
                              s_key.pitch != key.pitch || s_key.rev != key.rev || s_key.oct != key.oct;
    const uint8_t old_ph = s_key.playhead;

    const uint8_t cols = len != 0u ? len : SEQ_FIT_STEPS;
    if (cols != s_cols_shown) {
        s_cols_shown = cols;
        const int32_t w = SEQ_LANE_W + (int32_t)cols * seq_fit_cw();
        lv_obj_set_width(s_grid, w > SEQ_W ? w : SEQ_W);
    }
    const int32_t gh = drum ? SEQ_VIEW_H
                            : (SEQ_ROLL_H(key.rh) > SEQ_VIEW_H ? SEQ_ROLL_H(key.rh) : SEQ_VIEW_H);
    if (gh != s_grid_h) {
        s_grid_h = gh;
        lv_obj_set_height(s_grid, gh);
    }
    if (kind_changed) {
        /* 滚动方向与 lane 名列的显隐随轨型；鼓轨不留卷帘的竖滚量（卷帘的键列由 grid_draw 画）*/
        lv_obj_set_scroll_dir(s_scroll, seq_scroll_dir());
        if (drum) {
            lv_obj_set_hidden(s_names, false);
            lv_obj_scroll_to_y(s_scroll, 0, LV_ANIM_OFF);
        } else {
            lv_obj_set_hidden(s_names, true);
        }
    }

    if (bar_changed) {
        snprintf(s_track_shown, sizeof(s_track_shown), "%s", track_text);
        snprintf(s_voice_shown, sizeof(s_voice_shown), "%s", voice_text);
        snprintf(s_status_shown, sizeof(s_status_shown), "%s", status_text);
    }
    /* 卷帘 FIT 的滚量（网格尺寸已落地）；鼓轨 FIT = 横滚归零 */
    bool scrolled = false;
    if (fit_roll) {
        lv_obj_scroll_to(s_scroll, fit_x, fit_y, LV_ANIM_OFF);
        scrolled = true;
    } else if (fit_req) {
        scrolled = seq_ensure_visible(0);
    } else if (!drum && s_key.rh != key.rh) {
        /* R−/R+ 换了行高档：光标的音高行竖向居中（横向不动）*/
        page_seq_roll_rh_center(&fit_x, &fit_y);
        lv_obj_scroll_to(s_scroll, fit_x, fit_y, LV_ANIM_OFF);
        scrolled = true;
    } else if (!drum && s_key.pitch != key.pitch) {
        /* 键盘 ↑/↓ 把音高光标带出视口 ⇒ 该行滚进来（键列点按 / 卷帘点按本来就落在视口内）*/
        const int32_t py = page_seq_roll_pitch_scroll_y();
        if (py >= 0) {
            lv_obj_scroll_to(s_scroll, lv_obj_get_scroll_x(s_scroll), py, LV_ANIM_OFF);
            scrolled = true;
        }
    }
    /* 光标列滚进视口（键盘 ←/→ 把它带出视口时；滚了网格就整格重画）——卷帘 FIT 的那一拍除外（否则首音在
     * 光标列右侧时会被滚回去，违背「横向到第一个音」）*/
    scrolled = scrolled || (!fit_roll && (first || s_key.sel_step != key.sel_step)
                                ? seq_ensure_visible(key.sel_step)
                                : false);
    memcpy(s_steps_prev, s_steps, sizeof(s_steps_prev));
    if (sd_changed) s_sd_shown = s_sd;
    s_key = key;
    s_key_valid = true;

    if (bar_changed) lv_obj_invalidate(s_bar);
    if (names_changed) lv_obj_invalidate(s_names);
    if (grid_changed || scrolled) {
        lv_obj_invalidate(s_grid);
    } else if (old_ph != key.playhead) {
        /* 只有播放头移动：失效新旧两列 */
        lv_area_t a;
        lv_obj_get_coords(s_grid, &a);
        const int32_t cw = seq_fit_cw();
        const uint8_t cols_px[2] = {old_ph, key.playhead};
        for (int i = 0; i < 2; i++) {
            const uint8_t col = cols_px[i];
            if (col >= s_cols_shown) continue;
            lv_area_t ca = {.x1 = a.x1 + SEQ_LANE_W + (int32_t)col * cw, .y1 = a.y1,
                            .x2 = a.x1 + SEQ_LANE_W + (int32_t)(col + 1u) * cw - 1, .y2 = a.y2};
            lv_obj_invalidate_area(s_grid, &ca);
        }
    }
}

/* 诊断注入（console `UI SCROLL x y`）：滚动容器滚到 (x, y)（LVGL 钳位；鼓轨竖向恒 0）。 */
void page_seq_scroll_to(int32_t x, int32_t y)
{
    if (s_scroll == NULL) return;
    lv_obj_scroll_to(s_scroll, x, y, LV_ANIM_OFF);
}

_Static_assert(sizeof(sloop_ui_note_t) == sizeof(seq_note_t), "sloop_ui_note_t 与 seq_note_t 同形");

/* 选中合成轨的音符表（console `SEQ NOTES`）：现读 view 步读口 + seq_notes_decode（与页面绘制同一模型，
 * 不读页面缓存）。返回表内条数（至多 cap 条拷进 out）；鼓轨或步数据不可读 = −1。不取 LVGL 锁。 */
int sloop_ui_seq_notes(sloop_ui_note_t *out, uint16_t cap)
{
    static EXT_RAM_BSS_ATTR sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    static EXT_RAM_BSS_ATTR seq_notes_t notes;
    const uint8_t track = sloop_ui_selected_track();

    if (track >= SEQ_DRUM || !sloop_ui_steps(track, steps)) return -1;
    seq_notes_decode(steps, sloop_ui_seq_len(track), &notes);
    const uint16_t n = notes.count < cap ? notes.count : cap;
    for (uint16_t i = 0; i < n; i++) out[i] = ((const sloop_ui_note_t *)notes.n)[i];
    return notes.count;
}

uint8_t page_seq_cursor_step(void)
{
    return s_sel_step;
}

/* 滚动容器（page_seq_roll 的命中读滚量；页面不在时 NULL）*/
lv_obj_t *page_seq_scroll_obj(void)
{
    return s_scroll;
}

void page_seq_forget(void)
{
    s_bar = NULL;
    s_names = NULL;
    s_scroll = NULL;
    s_grid = NULL;
    s_key_valid = false;
    s_g_active = false;
    s_g_kind = SEQ_G_NONE;
    s_g_hold = false;
    page_seq_roll_gesture_cancel(); /* 页没了：拖动不提交 */
    s_dialog = SEQ_DLG_CLOSED; /* 对话框画在网格对象上：页没了就关掉（含步编辑对话框）*/
    s_lock_wait = 0;
    s_clear_armed = false;
    s_fit_req = false;
}

/* 卷帘点按（触摸 CLICKED 与 TAP 共用）：命中里的 step / pitch / edge 转给卷帘，步光标落到点按处；点了格 ⇒
 * CLEAR 的确认作废（与鼓格同规矩）。out = NULL 时只执行。 */
static uint8_t seq_roll_tap(const seq_hit_t *h, sloop_tap_result_t *out)
{
    s_clear_armed = false;
    s_sel_step = h->step; /* 光标落到点按处（音符 = 它的起点步）；音高光标由卷帘落 */
    return page_seq_roll_tap(h->kind == SEQ_HIT_NOTE, h->step, h->pitch, h->edge, out);
}

/* 卷帘的提示入口（page_seq_roll 经 page_seq_roll.h 调用）：同一邮箱、同一序号 */
void page_seq_hint(const char *text, uint8_t error)
{
    hint_store(text, error);
}

void page_seq_hint_reject(const char *what)
{
    hint_reject(what);
}

/* TAP hit-test（console）：与触摸回调同一命中模型与同一组动作函数（步号表头 / 鼓格 / lane 名 / 控制条两行的
 * 按钮 / 对话框按钮 / 卷帘的键列·空格·音符——点按加删与选择在 page_seq_roll_tap，键列只落音高光标）。 */
bool page_seq_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    const seq_hit_t h = seq_hit(x, y);
    if (h.kind == SEQ_HIT_NONE) return false;
    if (out != NULL) *out = (sloop_tap_result_t){0}; /* 调用方的 r 未初始化：结果字段一律由本函数写全 */
    if (h.kind == SEQ_HIT_BAR) { /* 结果码写进 out->err（命中了控件即算 TAP 命中，失败也回显）*/
        const uint8_t err = seq_bar_action(h.btn, out);
        if (out != NULL) out->err = err;
        return true;
    }
    if (h.kind == SEQ_HIT_DIALOG) {
        const uint8_t err = seq_dialog_choose(h.btn, out);
        if (out != NULL) out->err = err;
        return true;
    }
    if (h.kind == SEQ_HIT_STEPDLG) { /* 步编辑对话框（5D-1b Task 8）：与触摸 CLICKED 同一动作函数 */
        (void)seq_stepdlg_action(&h, out);
        return true;
    }
    if (h.kind == SEQ_HIT_KEYS) { /* 卷帘键列：只落音高光标（不写步）*/
        if (out != NULL) *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SEQ_KEYS, .a = h.pitch};
        page_seq_roll_pitch_set(h.pitch);
        return true;
    }
    if (h.kind == SEQ_HIT_NOTE || (h.kind == SEQ_HIT_CELL && !s_key.drum)) { /* 卷帘点按：与触摸 CLICKED 同一动作函数 */
        const uint8_t err = seq_roll_tap(&h, out);
        if (out != NULL) out->err = err;
        return true;
    }
    if (out != NULL) *out = (sloop_tap_result_t){.a = h.lane, .b = h.step};
    switch (h.kind) {
    case SEQ_HIT_HEADER:
        if (out != NULL) out->kind = SLOOP_TAP_SEQ_HEADER;
        seq_select_step(h.step);
        break;
    case SEQ_HIT_LANE:
        if (out != NULL) out->kind = SLOOP_TAP_SEQ_LANE;
        seq_select_lane(h.lane);
        break;
    default: {
        if (out != NULL) out->kind = SLOOP_TAP_SEQ_CELL;
        const uint8_t err = seq_toggle(h.step, h.lane, out != NULL ? (uint8_t *)&out->d : NULL,
                                       out != NULL ? (uint16_t *)&out->v : NULL);
        if (out != NULL) out->err = err;
        break;
    }
    }
    return true;
}

/* ------------------------------------------------------------ 键盘（输入任务；不取 LVGL 锁） --- */

bool sloop_ui_seq_page_active(void)
{
    return sloop_ui_current_page() == APP_PAGE_SEQUENCER;
}

/* ←/→ 选中步（0..LEN−1 环绕；dstep=±1）/ ↑/↓ 选中 lane（鼓轨，0..15 环绕）或卷帘的音高光标（合成轨，
 * 0..127 环绕；page_seq_roll）。页内局部态，列高亮 / 光标描边 / 滚进视口由 30ms 拍落地。合成轨的提示是
 * `STEP n <音名>`（鼓轨是 `STEP n <lane> <ON|OFF>`）。 */
void sloop_ui_seq_cursor_move(int8_t dstep, int8_t dlane)
{
    if (!sloop_ui_seq_page_active()) return;
    const bool synth = sloop_ui_selected_track() != SEQ_DRUM;
    if (dstep != 0) {
        const uint8_t len = sloop_ui_seq_len(sloop_ui_selected_track());
        if (len == 0u) return;
        s_sel_step = (uint8_t)((s_sel_step + len + dstep) % len);
        if (synth) page_seq_roll_hint_cursor(s_sel_step);
        else hint_cell(s_sel_step, s_sel_lane, NULL);
    } else if (dlane != 0 && !synth) {
        s_sel_lane = (uint8_t)((s_sel_lane + (uint8_t)SEQ_ROWS + dlane) % SEQ_ROWS);
        hint_cell(s_sel_step, s_sel_lane, NULL);
    } else if (dlane != 0) {
        page_seq_roll_cursor_pitch_move(dlane, s_sel_step); /* 同号的视觉行位移 ⇒ ↑ = 音高 +1 */
    }
}

/* ENTER：鼓轨 = 切换光标格的 lane 位；合成轨非选择态 = 在光标处 toggle(步, 音高, ♪)，选择态 = no-op + 提示。 */
void sloop_ui_seq_cursor_toggle(void)
{
    if (!sloop_ui_seq_page_active()) return;
    if (sloop_ui_selected_track() == SEQ_DRUM) (void)seq_toggle(s_sel_step, s_sel_lane, NULL, NULL);
    else (void)page_seq_roll_cursor_toggle(s_sel_step);
}

bool sloop_ui_seq_dialog_open(void)
{
    return sloop_ui_seq_page_active() && s_dialog != SEQ_DLG_CLOSED;
}

/* 步对话框的读数（update，LVGL 上下文）：micro / fill / 该步的 time·flags·n·音长 + 该步的锁（按参数 id 升序）*/
static void sd_refresh(uint8_t track, uint8_t step)
{
    seq_sd_t d = {0};
    int8_t micro = 0;
    uint8_t bitmap[SLOOP_UI_FILL_BYTES] = {0};
    sloop_lock_t locks[SLOOP_UI_NLOCK];

    if (sloop_ui_micro(track, step, &micro)) d.micro = micro;
    if (sloop_ui_fill(track, bitmap)) d.fill = (uint8_t)(seq_get2(bitmap, step) & 3u);
    d.time = s_steps[step].synth.time;
    d.flags = s_steps[step].synth.flags;
    d.n = s_steps[step].synth.n;
    const int8_t len = page_seq_roll_step_len(step);
    d.note_len = len > 0 ? (uint8_t)len : 0u;
    const uint8_t n = sloop_ui_locks(track, locks);
    for (uint8_t i = 0; i < n && d.nlocks < SLOOP_UI_NLOCK; i++) {
        if (locks[i].step != step) continue;
        uint8_t k = d.nlocks;
        while (k > 0u && d.lk[k - 1u].param > locks[i].param) { /* 插入排序：设备回的锁表无序 */
            d.lk[k] = d.lk[k - 1u];
            k--;
        }
        d.lk[k].param = locks[i].param;
        d.lk[k].value = locks[i].value;
        d.nlocks++;
    }
    s_sd = d;
}

bool sloop_ui_seq_step_dialog_active(void)
{
    /* 带页检查：同组子页签切换只是隐藏页面（ui.c 对每个已建页都跑 update），关闭要等 SEQ 页的下一拍 update——
     * 这一拍里模态闸不再挡（闸看的是当前页），琴键分流必须自己判「不在 Sequencer 页就不算开着」。 */
    return sloop_ui_seq_page_active() && s_dialog >= SEQ_DLG_STEP_SYNTH;
}

bool sloop_ui_seq_step_synth_active(void)
{
    return sloop_ui_seq_page_active() && s_dialog == SEQ_DLG_STEP_SYNTH;
}

bool sloop_ui_seq_step_dialog_open(uint8_t step)
{
    const uint8_t track = sloop_ui_selected_track();
    char text[SEQ_TEXT_LEN];

    if (!sloop_ui_seq_page_active() || s_dialog != SEQ_DLG_CLOSED) return false;
    if (step == SLOOP_SEQ_STEP_CURSOR) step = s_sel_step;
    const uint8_t len = sloop_ui_seq_len(track);
    if (len == 0u || !sloop_ui_steps_valid(track)) {
        hint_store("STEP NOT AVAILABLE", 1);
        return false;
    }
    if (step >= len) return false;
    s_dlg_track = track;
    s_dlg_mode = sloop_ui_companion();
    s_dlg_step = step;
    s_sel_step = step; /* 页内光标跟着走（关闭后光标停在最后编辑的步）*/
    s_lock_wait = 0;
    s_dialog = track == SEQ_DRUM ? SEQ_DLG_STEP_DRUM : SEQ_DLG_STEP_SYNTH;
    snprintf(text, sizeof(text), "STEP %u", (unsigned)step + 1u);
    hint_store(text, 0);
    return true;
}

void sloop_ui_seq_step_note_toggle(uint8_t pitch)
{
    bool added = true;

    if (s_dialog != SEQ_DLG_STEP_SYNTH || s_dlg_track != sloop_ui_selected_track() || pitch > 127u) {
        return; /* 鼓步 / 锁选择器 / 起手后换轨：琴键无动作 */
    }
    const uint8_t err = page_seq_roll_step_toggle(s_dlg_step, pitch, true, &added);

    page_seq_roll_hint_note(err, s_dlg_step, pitch, added);
}

void sloop_ui_seq_step_dialog_state(const char **kind, uint8_t *step)
{
    static const char *const k_kind[7] = {"closed", "send_all", "discard", "cancel", "step_synth", "step_drum", "lock_pick"};
    if (kind != NULL) *kind = k_kind[s_dialog < 7u ? s_dialog : 0u];
    if (step != NULL) *step = s_dialog >= SEQ_DLG_STEP_SYNTH ? s_dlg_step : s_sel_step;
}

const char *sloop_ui_seq_stepdlg_desc(const sloop_tap_result_t *r, char *buf, size_t n)
{
    static const char *const k_ctl[] = {"close", "prev", "next", "len dn", "len up", "rest", "tie", "accent", "slide",
                                        "note", "nudge dn", "nudge up", "fill always", "fill fill", "fill no fill",
                                        "lock del", "lock add", "lock", "drum on", "drum lvl", "drum rat"};
    const bool ign = r->sel == 0xFFu;
    const unsigned u = (unsigned)r->a;
    char tail[64];

    tail[0] = '\0';
    if (u < sizeof k_ctl / sizeof k_ctl[0]) {
        switch (r->a) {
        case SLOOP_SEQ_SD_PREV:
        case SLOOP_SEQ_SD_NEXT:
        case SLOOP_SEQ_SD_CLOSE: break;
        case SLOOP_SEQ_SD_KEY:
            snprintf(tail, sizeof(tail), " note=%d op=%s", (int)r->d,
                     r->err != 0u ? "none" : r->v != 0 ? "add" : "remove");
            break;
        case SLOOP_SEQ_SD_ACCENT:
        case SLOOP_SEQ_SD_SLIDE: snprintf(tail, sizeof(tail), " flags=%u", (unsigned)r->v); break;
        case SLOOP_SEQ_SD_LOCK_DEL:
        case SLOOP_SEQ_SD_PICK_ITEM: snprintf(tail, sizeof(tail), " param=%d value=%d", (int)r->d, (int)r->v); break;
        case SLOOP_SEQ_SD_LOCK_ADD: snprintf(tail, sizeof(tail), " items=%d", (int)r->v); break;
        case SLOOP_SEQ_SD_DRUM_ON:
            snprintf(tail, sizeof(tail), " lane=%u bit=%u mask=0x%04X", (unsigned)r->d + 1u, (unsigned)r->sel,
                     (unsigned)(uint16_t)r->v);
            break;
        case SLOOP_SEQ_SD_DRUM_LVL:
        case SLOOP_SEQ_SD_DRUM_RAT: snprintf(tail, sizeof(tail), " lane=%u value=%d", (unsigned)r->d + 1u, (int)r->v); break;
        case SLOOP_SEQ_SD_REST:
        case SLOOP_SEQ_SD_TIE: snprintf(tail, sizeof(tail), " time=%d", (int)r->v); break;
        default: snprintf(tail, sizeof(tail), " value=%d", (int)r->v); break; /* LEN / NUDGE / FILL */
        }
        snprintf(buf, n, "SEQ stepdlg %s step=%u%s%s", k_ctl[u], (unsigned)r->b + 1u, tail, ign ? " ignored (disabled)" : "");
    } else {
        snprintf(buf, n, "SEQ stepdlg ?%u step=%u", u, (unsigned)r->b + 1u);
    }
    return buf;
}

/* ←/→：草稿对话框 = 焦点在三个选项间环绕；步编辑对话框 = 上一步 / 下一步（锁选择器开着无动作）*/
void sloop_ui_seq_dialog_move(int8_t delta)
{
    if (!sloop_ui_seq_dialog_open() || delta == 0) return;
    if (s_dialog >= SEQ_DLG_STEP_SYNTH) {
        if (s_dialog != SEQ_DLG_LOCK_PICK) sd_step_move(delta);
        return;
    }
    s_dialog = (uint8_t)(SEQ_DLG_SEND_ALL + (s_dialog - SEQ_DLG_SEND_ALL + 3u + delta % 3) % 3u);
    {
        char text[SEQ_TEXT_LEN];
        snprintf(text, sizeof(text), "%s%s", dlg_text(s_dialog - 1u), s_dialog == SEQ_DLG_CANCEL ? "" : " ?");
        hint_store(text, 0);
    }
}

/* ENTER：选中焦点项（与 TAP 对话框按钮同一动作函数）；步编辑对话框没有焦点环 ⇒ 无动作（即时提交的控件只认触摸）*/
void sloop_ui_seq_dialog_confirm(void)
{
    if (!sloop_ui_seq_dialog_open() || s_dialog >= SEQ_DLG_STEP_SYNTH) return;
    (void)seq_dialog_choose(s_dialog, NULL);
}

/* esc（模态期间不切页）：草稿对话框 = CANCEL（留在 Store、草稿不动）；锁选择器 ⇒ 回步对话框；步对话框 ⇒ 关闭 */
void sloop_ui_seq_dialog_cancel(void)
{
    if (!sloop_ui_seq_dialog_open()) return;
    if (s_dialog == SEQ_DLG_LOCK_PICK) {
        s_dialog = SEQ_DLG_STEP_SYNTH;
    } else if (s_dialog >= SEQ_DLG_STEP_SYNTH) {
        s_dialog = SEQ_DLG_CLOSED;
    } else {
        (void)seq_dialog_choose(SEQ_DLG_CANCEL, NULL);
    }
}

/* 状态行当前提示（屏幕同源；没有 = NULL）。*seq 是提示序号（每条 +1），console `KEY` 据此只在
 * 有新提示时追加回显。返回指针指向组件内静态缓冲（下一次调用覆盖）。不取 LVGL 锁。 */
const char *sloop_ui_seq_hint_text(uint32_t *seq)
{
    static char text[SEQ_TEXT_LEN];
    uint32_t n = 0;
    text[0] = '\0';
    portENTER_CRITICAL(&s_hint_mux);
    n = s_hint.seq;
    if (n != 0u) snprintf(text, sizeof(text), "%s", s_hint.text);
    portEXIT_CRITICAL(&s_hint_mux);
    if (seq != NULL) *seq = n;
    return text[0] != '\0' ? text : NULL;
}

/* ------------------------------------------------------------ EDIT 层步工具（输入任务 / console；不取 LVGL 锁） --- */

/* 鼓 lane 短名：与上游 drums.c 的 LANE_SHORT 一致（上游是 static 表、没有公共头；这里只做显示，
 * 不把 vendored 头引进 UI。改上游名字时同步这张 16 项表）。 */
static const char *const k_lane_name[16] = {
    "KICK", "KICK2", "SNARE", "CLAP", "HAT", "OPEN", "PEDAL", "RIM",
    "SNR2", "TOM L", "TOM H", "CRASH", "RIDE", "SHAKE", "CONGA", "BELL"};

const char *sloop_ui_seq_lane_name(uint8_t lane)
{
    return lane < 16u ? k_lane_name[lane] : "?";
}

uint8_t sloop_ui_seq_lane_get(void)
{
    return s_sel_lane;
}

void sloop_ui_seq_lane_set(uint8_t lane)
{
    if (lane > 15u) return;
    s_sel_lane = lane;
}

/* EDIT 层步工具的唯一实现（input.c 的 ACT_STEP_* 派发）：目标 = 选中轨 × 页内选中步，一条状态层命令 →
 * 回读 seq_status → 结果文本进提示邮箱（状态行与 console `KEY` 回显同源）。非 SEQUENCER 页为空操作。
 * 读的是 view 步读口（COMPANION = 设备真值）、写走 state_apply（COMPANION 由执行端下发）——与页面的鼓格
 * 编辑同一口径。锁 / fill 的范围 = 光标步在本轨 LEN 之内（R12：不要求有音）；冻结先于其余判定
 * （冻结时锁表读回 0 条，先查会把解锁误报成 NO LOCK）。快照只有 st 这一份（R13：输入任务栈上至多一份
 * app_state_t）。结果码：app_seq_status_t（OK / NOT_FOUND / INVALID / FULL / FROZEN / BLOCKED…）。 */
void sloop_ui_step_tool(uint8_t tool_id)
{
    static const char *const k_fill_name[3] = {"NORMAL", "FILL ONLY", "NO FILL"};
    char text[SEQ_TEXT_LEN];
    uint8_t error = 1, status;

    if (tool_id > SLOOP_STEP_TOOL_FILL || !sloop_ui_seq_page_active()) return;

    app_state_t st;
    state_get_copy(&st);
    const uint8_t track = sloop_ui_selected_track();
    const uint8_t step = s_sel_step;
    const bool in_len = step < sloop_ui_seq_len(track);
    const bool has_param = st.last_param.id != 0xFFu && st.last_param.track == track;

    if (tool_id == SLOOP_STEP_TOOL_FILL) {
        uint8_t bitmap[SLOOP_UI_FILL_BYTES] = {0};
        uint8_t cur = 3u; /* raw 3 = NORMAL（上游同） */
        edit_cmd_t cmd = {.type = CMD_SET_FILL, .a = track, .b = step, .v = 0};
        if (sloop_ui_fill(track, bitmap)) cur = seq_get2(bitmap, step) & 3u;
        cmd.v = (uint16_t)(((cur == 3u ? 0u : cur) + 1u) % 3u);
        if (sloop_seq_frozen()) {
            status = SEQ_STATUS_FROZEN;
        } else if (!in_len) {
            status = SEQ_STATUS_NOT_FOUND; /* 光标步在本轨 LEN 之外 */
        } else {
            state_apply(&cmd);
            status = state_read_seq_status();
        }
        switch (status) {
        case SEQ_STATUS_OK: snprintf(text, sizeof(text), "FILL %s", k_fill_name[cmd.v]); error = 0; break;
        case SEQ_STATUS_NOT_FOUND: snprintf(text, sizeof(text), "NO STEP"); break;
        case SEQ_STATUS_FROZEN: snprintf(text, sizeof(text), "FROZEN"); error = 0; break;
        default: snprintf(text, sizeof(text), "FILL ERROR"); break;
        }
    } else {
        const bool lock = tool_id == SLOOP_STEP_TOOL_LOCK;
        const edit_cmd_t cmd = {.type = lock ? CMD_LOCK_SET : CMD_LOCK_DEL,
                                .a = track, .b = step, .n = st.last_param.id};
        if (sloop_seq_frozen()) {
            status = SEQ_STATUS_FROZEN;
        } else if (!in_len || !has_param) {
            status = SEQ_STATUS_NOT_FOUND;
        } else if (lock) {
            /* 锁值 = 该轨当前参数（上游 LOCK 旋钮从现值起）：COMPANION = 设备 TRACK_DUMP 的线上值 */
            edit_cmd_t set = cmd;
            set.v = (uint16_t)sloop_ui_param_value(track, st.last_param.id);
            state_apply(&set);
            status = state_read_seq_status();
        } else {
            /* 解锁：该键有锁才删（读锁表 = view 步读口） */
            sloop_lock_t locks[SLOOP_UI_NLOCK];
            const uint8_t n = sloop_ui_locks(track, locks);
            bool found = false;
            for (uint8_t i = 0; i < n && !found; i++) found = locks[i].step == step && locks[i].param == st.last_param.id;
            if (!found) {
                status = SEQ_STATUS_NOT_FOUND;
            } else {
                state_apply(&cmd);
                status = state_read_seq_status();
            }
        }
        switch (status) {
        case SEQ_STATUS_OK:
            if (lock) {
                char label[12] = "";
                sloop_desc_t d;
                if (sloop_ui_desc_track(track, st.last_param.id, &d)) snprintf(label, sizeof(label), "%s", d.label);
                snprintf(text, sizeof(text), "LOCKED %s", label);
            } else {
                snprintf(text, sizeof(text), "UNLOCKED");
            }
            error = 0;
            break;
        case SEQ_STATUS_NOT_FOUND:
            snprintf(text, sizeof(text), "%s", !in_len ? "NO STEP" : !has_param ? "NO PARAM" : "NO LOCK");
            break;
        case SEQ_STATUS_INVALID: snprintf(text, sizeof(text), "%s", lock ? "NOT LOCKABLE" : "INVALID"); break;
        case SEQ_STATUS_FULL: snprintf(text, sizeof(text), "LOCK TABLE FULL"); break;
        case SEQ_STATUS_FROZEN: snprintf(text, sizeof(text), "FROZEN"); error = 0; break;
        default: snprintf(text, sizeof(text), "%s ERROR", lock ? "LOCK" : "UNLOCK"); break;
        }
    }
    hint_store(text, error);
}

/* EDIT 层 Aa+a–g：删除光标步里所有该音级的音符（按音级匹配、跨八度；命令按精确音符）。音从 view 步读口读
 * （COMPANION = 设备步），CMD_ERASE_NOTE 显式带绝对步号、经 state_apply（COMPANION 由执行端下发）。
 * 合成轨专用（鼓轨没有音名）；非 SEQUENCER 页为空操作。 */
void sloop_ui_step_erase(uint8_t pitch_class)
{
    if (!sloop_ui_seq_page_active()) return;
    const uint8_t track = sloop_ui_selected_track();
    sloop_ui_step_t s;
    if (track >= SEQ_DRUM || !sloop_ui_step(track, s_sel_step, &s)) return;
    if (!state_step_is_on(s.synth.n, s.synth.time)) return;
    for (uint8_t k = 0; k < s.synth.n && k < 4u; k++) {
        const uint8_t note = s.synth.note[k];
        if (note == 0 || (int8_t)(note % 12u) != (int8_t)pitch_class) continue;
        const edit_cmd_t cmd = {.type = CMD_ERASE_NOTE, .a = track, .b = s_sel_step, .v = note};
        state_apply(&cmd);
    }
}
