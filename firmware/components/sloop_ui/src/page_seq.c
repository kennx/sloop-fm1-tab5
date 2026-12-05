/*
 * Sequencer 页（5D-1a Task 2/3/4；规格 docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md
 * §3.5/§3.6，ADR-010 音序语义、ADR-014 附录 A.8）：Sloop Go SequencerScreen 的鼓格 + 控制条。Task 2 只读
 * 渲染；Task 3 鼓格手势与键盘编辑；Task 4 控制条动作与 Now / Late（Sloop Go 的 Live / Store）：
 *  - 编辑一律 state_apply：LOCAL 写本地鼓步；COMPANION 由执行端下发（Now 立即入队）或写进 Late 草稿
 *    （不下发）——页面不分叉，读的都是 view 步读口（Late 下它返回草稿）；
 *  - 控制条：LIVE/STORE 芯片切模式（TAP 回显 `-> SEQ mode live|store|dialog`）、SEND（Store 下出现：把选中轨的
 *    草稿整份发出）、CLEAR（两段式确认：再点一次才清）、FIT（横滚归零）、-12/+12 禁用态（5D-1b）；
 *  - Store → Live 且还有草稿 ⇒ 页内模态对话框 SEND ALL / DISCARD / CANCEL（画在网格层上；←/→ + ENTER 可操作）。
 *    模态对键盘同样成立（input.c：层键与 ←/→/ENTER 之外的全局键一律吞掉；esc = CANCEL）；对话框的前提是 Late——
 *    切回 Now / 断线 / Sym+enter 去 LOCAL（sloop_ui_seq_late 变 false）⇒ 下一拍自动关闭，选项函数在 COMPANION 之外回 LOCAL。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 * - 控制条 y∈[0,108)：第一行 y∈[0,68) 不变——轨色块 + `T1`/`DRM` + 引擎·预置 / kit 名、`LIVE` 芯片
 *   （Store 下换成 `STORE` 并在右侧出现 `SEND`）、`CLEAR`、`FIT`、`-12`/`+12`（禁用态），右贴状态行
 *   `LEN n | drafts a,b | queue n`（草稿轨号，无草稿 = 0）——有提示时顶替 ≈2.4s（`STEP n <lane> <ON|OFF|力度>`、
 *   模式 / 发送 / 清空的结果）；第二行 y∈[68,108) 是工具行占位（5D-1b：只画底，`R−/R+` 等按钮由后续任务接）；
 * - 网格视口 y∈[108,648)、x∈[0,1280)：滚动容器横跨整页；内容区 x∈[64,1280)——左 64px 是键列 / lane 名列
 *   （固定不滚），右侧是网格：26px 步号表头 + 16 行 × 该轨 LEN 列。格宽 Fit = clamp((1280−64)/16, 4, 64) = 64；
 *   内容宽 = 64 + LEN × 格宽，超出视口靠容器横滚（默认停在步 0）。鼓轨只横滚（`LV_DIR_HOR`）。
 * - 合成轨 = 钢琴卷帘（5D-1b Task 4；Sloop Go SequencerScreen.kt:1022 `PianoRoll`）：128 行（音高 127 在顶）×
 *   LEN 列，行高 s_rh ∈ {8,12,16,22,32,44}（FIT 选档，页内局部态不持久化），容器两轴滚（`LV_DIR_ALL`）。
 *   `s_names` 隐藏，键列（黑键行更深、C 行粗线 + 音名）与步号表头在 grid_draw 里按视口**粘性**绘制
 *   （不透明，盖住滚到底下的内容）。本任务只渲染与命中：点空格 / 音符只回显（TAP）不改步，选中 / 拖动手势
 *   由后续任务接。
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

#include <esp_attr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "seq_notes.h"
#include "sloop_ui.h"
#include "theme.h"
#include "view.h"

/* ---- 布局宏（绘制与命中判定 seq_hit 共用这一组；页面区相对坐标） ---- */
#define SEQ_W UI_W
#define SEQ_H (UI_H - UI_TAB_BAR_H)

/* 控制条 */
#define SEQ_BAR_H 108            /* 两行 */
#define SEQ_BAR_ROW1_H 68        /* 第一行（按钮 / 状态行）；第二行 = 工具行占位 */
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

/* 网格视口：滚动容器横跨整页 (0, VIEW_Y, SEQ_W, VIEW_H)；键列 / lane 名列占它最左 SEQ_LANE_W——内容列的
 * 页面区 x = SEQ_VIEW_X + col×格宽 − scroll_x（绘制与命中同一算式） */
#define SEQ_LANE_W 64
#define SEQ_VIEW_Y SEQ_BAR_H
#define SEQ_VIEW_H (SEQ_H - SEQ_VIEW_Y)
#define SEQ_VIEW_X SEQ_LANE_W
#define SEQ_VIEW_W (SEQ_W - SEQ_LANE_W)

/* 网格内容（滚动容器的子对象；网格对象宽 = max(SEQ_LANE_W + 列数×格宽, SEQ_W)，高见表头 / 行） */
#define SEQ_HDR_H 26
#define SEQ_FIT_STEPS 16 /* Fit：一屏 16 步 */
#define SEQ_CW_MIN 4
#define SEQ_CW_MAX 64
#define SEQ_CW_FIT ((SEQ_W - SEQ_LANE_W) / SEQ_FIT_STEPS)
#define SEQ_ROWS SLOOP_UI_LANES
#define SEQ_ROW_H ((SEQ_VIEW_H - SEQ_HDR_H) / SEQ_ROWS) /* 鼓轨：32 */
#define SEQ_CELL_INSET 1
#define SEQ_CELL_RADIUS 4
#define SEQ_CELL_PAD 4 /* ratchet 线与格上下缘的距离 */

/* 钢琴卷帘（合成轨）：128 行、音高 127 在顶。行高档表 k_roll_rh 由 FIT 选（不超过 (VIEW_H−HDR)/span 的最大档，
 * 至少 8）；音符条 = len×cw−3 × rh−4（圆角与把手只在 rh ≥ 12）*/
#define SEQ_ROLL_ROWS 128
#define SEQ_ROLL_MAX_PITCH 127
#define SEQ_ROLL_BODY_H (SEQ_VIEW_H - SEQ_HDR_H)
#define SEQ_ROLL_RH_DEFAULT 16  /* FIT 之前的起始档（页内局部态，首拍合成轨即 FIT）*/
#define SEQ_ROLL_H(rh) (SEQ_HDR_H + SEQ_ROLL_ROWS * (rh))
#define SEQ_ROLL_RADIUS 4
#define SEQ_ROLL_GRIP_MIN_RH 12
#define SEQ_ROLL_LABEL_MIN_RH 16 /* C 行音名要放得下 14pt 字 */
#define SEQ_EDGE_ZONE_MAX 24     /* 音符两端把手区 = min(0.4×格宽, 24) */
static const uint8_t k_roll_rh[] = {8, 12, 16, 22, 32, 44};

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
 * rh = 本拍的行高（鼓轨 = SEQ_ROW_H；卷帘 = s_rh）——行高档变了整格重画 */
typedef struct {
    uint8_t track, len, queue, playhead, sel_step, sel_lane, hint, drafts, dialog, rh;
    bool valid, playing, late, drum;
} seq_key_t;
static EXT_RAM_BSS_ATTR seq_key_t s_key;
static EXT_RAM_BSS_ATTR bool s_key_valid;
static EXT_RAM_BSS_ATTR uint8_t s_cols_shown; /* 网格对象当前的列数 */
static EXT_RAM_BSS_ATTR int32_t s_grid_h;     /* 网格对象当前的高（卷帘随行高变）*/
static EXT_RAM_BSS_ATTR char s_track_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_voice_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_status_shown[SEQ_TEXT_LEN];
/* 卷帘：音符表（update 在步数据变化时解码；绘制与 seq_hit 共用）+ 行高（FIT 选档，页内局部态；0 = 未定，
 * build 取默认档）*/
static EXT_RAM_BSS_ATTR seq_notes_t s_notes;
static EXT_RAM_BSS_ATTR uint8_t s_rh;
/* 页内选中（键盘光标；点表头 / 点格 / 点 lane 名也落在这里）：输入任务写、LVGL 任务读，字节写 */
static EXT_RAM_BSS_ATTR uint8_t s_sel_step, s_sel_lane;
static EXT_RAM_BSS_ATTR uint8_t s_pitch_cursor; /* 卷帘键列的点选音高：本任务只写，由后续任务读取（加 getter、接键盘光标）*/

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

static inline int32_t seq_fit_cw(void)
{
    return SEQ_CW_FIT > SEQ_CW_MAX ? SEQ_CW_MAX : (SEQ_CW_FIT < SEQ_CW_MIN ? SEQ_CW_MIN : SEQ_CW_FIT);
}
/* 格矩形（绘制 / 命中反算 / 光标描边同一组算式）：origin = 网格对象的左上角 */
static inline int32_t seq_col_x(int32_t origin, int32_t col) { return origin + col * seq_fit_cw(); }
static inline int32_t seq_row_y(int32_t origin, int32_t lane) { return origin + SEQ_HDR_H + lane * SEQ_ROW_H; }
/* 2 bit 打包字段（lane 在字节 lane/4 的位 2(lane%4)..+1） */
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
               SEQ_HIT_NOTE, SEQ_HIT_KEYS } seq_hit_kind_t;
typedef struct {
    uint8_t kind;  /* seq_hit_kind_t */
    uint8_t step;  /* 绝对步号 0..63（表头 / 格 / 卷帘空格；音符 = 它的起点步）*/
    uint8_t lane;  /* 0..15（格 / lane 名）*/
    uint8_t btn;   /* 控制条按钮（SLOOP_SEQ_BTN_*）/ 对话框选项（SEQ_DLG_*）*/
    uint8_t pitch; /* 卷帘行 0..127（CELL 空格 / NOTE / KEYS）*/
    int8_t edge;   /* NOTE：−1 左缘把手区 / +1 右缘 / 0 音身；其余 0 */
} seq_hit_t;

/* 对话框选项 = s_dialog 的值（0 = 关闭）；焦点默认在 CANCEL 上（误触不会发出或丢弃草稿）*/
enum { SEQ_DLG_CLOSED = 0, SEQ_DLG_SEND_ALL = 1, SEQ_DLG_DISCARD = 2, SEQ_DLG_CANCEL = 3 };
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

/* 点 (x,y)（页面区相对坐标）落在步号表头 / 格 / lane 名 / 卷帘的哪里。列号含容器当前的横滚量：内容
 * x = 视口 x − scroll_x（卷帘的行号同理含竖滚量——与 grid_draw 加上的滚量是同一对数）。网格对象宽于
 * 「列数×格宽」时的右侧留白 ⇒ NONE。
 *  - 鼓轨：格 ⇒ CELL{step, lane}；lane 名 ⇒ LANE；
 *  - 合成轨（步数据可读时）：x < SEQ_LANE_W 的粘性键列 ⇒ KEYS{pitch}；表头照常 HEADER；其余按 (step, pitch) 查
 *    音符表——有音 ⇒ NOTE{step = 起点, pitch, edge}，把手区 = min(0.4×格宽, 24)：左缘只在 len > 1 时算、
 *    右缘任何长度都算；无音 ⇒ CELL{step, pitch}。
 * 只在 LVGL 上下文调用（读 scroll_x/y）。 */
static int32_t bar_btn_x(uint8_t btn);

static seq_hit_t seq_hit(int32_t x, int32_t y)
{
    seq_hit_t h = {.kind = SEQ_HIT_NONE, .step = 0, .lane = 0, .btn = 0, .pitch = 0, .edge = 0};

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
    /* 控制条按钮：只在按钮矩形内（画出来的按钮与命中同源）*/
    if (y < SEQ_BAR_H) {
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
    const bool roll = s_scroll != NULL && !s_key.drum && s_key.valid && s_rh >= k_roll_rh[0];
    if (x < SEQ_VIEW_X) {
        if (roll) {
            const int32_t row = (body + lv_obj_get_scroll_y(s_scroll)) / s_rh;
            if (body >= 0 && row < SEQ_ROLL_ROWS) {
                h.kind = SEQ_HIT_KEYS;
                h.pitch = (uint8_t)(SEQ_ROLL_MAX_PITCH - row);
            }
        } else if (s_key.drum && body >= 0 && body < (int32_t)SEQ_ROWS * SEQ_ROW_H) {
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
    if (roll) {
        const int32_t row = (body + lv_obj_get_scroll_y(s_scroll)) / s_rh;
        if (row < 0 || row >= SEQ_ROLL_ROWS) return h;
        h.pitch = (uint8_t)(SEQ_ROLL_MAX_PITCH - row);
        const int32_t i = seq_notes_find(&s_notes, h.step, h.pitch);
        h.kind = SEQ_HIT_CELL;
        if (i >= 0) {
            const seq_note_t *n = &s_notes.n[i];
            const int32_t cw = seq_fit_cw();
            const int32_t zone = cw * 4 / 10 > SEQ_EDGE_ZONE_MAX ? SEQ_EDGE_ZONE_MAX : cw * 4 / 10;
            const int32_t left = SEQ_VIEW_X + (int32_t)n->start * cw; /* 音符两端（未滚的内容坐标）*/
            const int32_t px = x + sx;                                 /* 按下点（同一坐标系）*/
            h.kind = SEQ_HIT_NOTE;
            h.step = n->start;
            h.edge = n->len > 1 && px <= left + zone ? -1 : px >= left + (int32_t)n->len * cw - zone ? 1 : 0;
        }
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

static void draw_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                      int32_t radius)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_color = lv_color_hex(color);
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = radius;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
}

/* 文案指向本文件的静态缓冲或字符串字面量（text_local = 0） */
static void draw_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                      int32_t h, uint32_t color, lv_text_align_t align, const char *text)
{
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.font = font;
    dsc.color = lv_color_hex(color);
    dsc.align = align;
    dsc.text = text;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_label(layer, &dsc, &a);
}

static void bar_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t y = a.y1 + SEQ_BAR_BTN_Y;

    /* 轨色块 + 轨名 + 引擎·预置 / kit 名 */
    draw_rect(layer, a.x1 + SEQ_BAR_PAD, y, SEQ_TRACK_SW, SEQ_BAR_BTN_H,
              ui_track_color(s_key.track), 3);
    draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_TRACK_X, y, SEQ_TRACK_W, SEQ_BAR_BTN_H,
              ui_track_color(s_key.track), LV_TEXT_ALIGN_LEFT, s_track_shown);
    draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_VOICE_X, y, SEQ_VOICE_W, SEQ_BAR_BTN_H, UI_TEXT,
              LV_TEXT_ALIGN_LEFT, s_voice_shown);

    /* 按钮：LIVE = 强调色底 + 背景色字（页签/模式按钮同一约定）；-12/+12 禁用态 = 页面底 + 次级字 */
    for (int btn = 0; btn < SLOOP_SEQ_BTN_COUNT; btn++) {
        if (btn == SLOOP_SEQ_BTN_SEND && s_store != SEQ_LATE) continue;
        const bool selected = btn == SLOOP_SEQ_BTN_LIVE;
        const bool enabled = btn != SLOOP_SEQ_BTN_TR_DOWN && btn != SLOOP_SEQ_BTN_TR_UP;
        const int32_t x = a.x1 + bar_btn_x(btn);
        draw_rect(layer, x, y, k_btn_w[btn], SEQ_BAR_BTN_H,
                  selected ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_BG, SEQ_BAR_RADIUS);
        draw_text(layer, SEQ_FONT_BAR, x, y, k_btn_w[btn], SEQ_BAR_BTN_H,
                  selected ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER,
                  btn == SLOOP_SEQ_BTN_LIVE ? (s_key.late ? "STORE" : "LIVE") : k_btn_text[btn]);
    }
    /* 状态行：平时次级字；提示顶替时正常字，拒绝/失败用错误色 */
    draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_STATUS_X, y, SEQ_STATUS_W, SEQ_BAR_BTN_H,
              s_key.hint == 2u ? UI_ERROR : s_key.hint == 1u ? UI_TEXT : UI_TEXT_DIM,
              LV_TEXT_ALIGN_RIGHT, s_status_shown);
    /* 第二行：工具行占位（面板底；按钮由后续任务接）+ 控制条底线 */
    draw_rect(layer, a.x1, a.y1 + SEQ_BAR_ROW1_H, SEQ_W, SEQ_BAR_H - SEQ_BAR_ROW1_H, UI_PANEL, 0);
    draw_rect(layer, a.x1, a.y1 + SEQ_BAR_H - 1, SEQ_W, 1, UI_PANEL_HI, 0);
}

static void names_draw(lv_event_t *e)
{
    if (!s_key.drum) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    for (uint32_t lane = 0; lane < SEQ_ROWS; lane++) {
        const int32_t y = seq_row_y(a.y1, (int32_t)lane);
        draw_text(layer, SEQ_FONT_GRID, a.x1 + 6, y, SEQ_LANE_W - 8, SEQ_ROW_H, UI_TEXT_DIM,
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
        draw_rect(layer, x, y, w, h, group_bg(col), SEQ_CELL_RADIUS);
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
        draw_rect(layer, x + (int32_t)k * w / ((rat & 3u) + 1u), y + SEQ_CELL_PAD, 2,
                  h - 2 * SEQ_CELL_PAD, UI_BG, 0);
    }
}

/* 格描边（画在格矩形内侧 2px；bg 透明） */
static void draw_outline(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_opa = LV_OPA_TRANSP;
    dsc.radius = SEQ_CELL_RADIUS + 1;
    dsc.border_color = lv_color_hex(color);
    dsc.border_width = 2;
    dsc.border_opa = LV_OPA_COVER;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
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

/* 控制条动作的结果码（sloop_tap_result_t.err；console 回显据此）：0 成功；1 执行端拒绝（设备快照不可用 /
 * 整组预检没过……）；2 SEND 时这一轨没有草稿；3 禁用态按钮；4 LOCAL 下没有这个功能 */
enum { SEQ_BAR_OK = 0, SEQ_BAR_REJECTED = 1, SEQ_BAR_NO_DRAFT = 2, SEQ_BAR_DISABLED = 3, SEQ_BAR_LOCAL = 4 };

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
        hint_store("DEVICE RELOADED SINCE THE DRAFT: SEND OVERWRITES IT", 1);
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
    default: return SEQ_BAR_DISABLED; /* -12 / +12：5D-1b 接 transpose */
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
 * lvl=NORM、rat=x1，Sloop Go toggleDrum）；lvl：-1 不动 / 0..3 力度。bit/mask（可 NULL）= 写后
 * 回读。返回结果码（SEQ_ERR_* / app_seq_status_t）。 */
static uint8_t seq_lane_edit(uint8_t step, uint8_t lane, int8_t set, int8_t lvl, uint8_t *bit,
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
    const uint8_t err = seq_lane_edit(step, lane, 2, -1, bit, mask);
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

/* ------------------------------------------------------------ 手势 --- */

static void grid_draw(lv_event_t *e);
static void roll_fit(bool valid, int32_t *sx, int32_t *sy);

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
}

static bool gesture_point(lv_point_t *p)
{
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) return false;
    lv_indev_get_point(indev, p);
    return true;
}

/* 滚动容器的方向（鼓轨只横滚；卷帘两轴）：长按手势起手时暂置 NONE，松手 / 换轨放弃时按这里恢复 */
static lv_dir_t seq_scroll_dir(void) { return s_key.drum ? LV_DIR_HOR : LV_DIR_ALL; }

/* 长按起手：亮格 ⇒ 力度拖动；空格 ⇒ 拖画（首格立即置 on）。手势接管指针，容器本次按压不滚。
 * 只有鼓轨的格（CELL 且鼓轨）：卷帘的空格 / 音符不接长按（编辑手势由后续任务接）。 */
static void gesture_begin(void)
{
    if (!s_g_active || s_g_moved || s_g_used || !s_key.drum || s_g_hit.kind != SEQ_HIT_CELL ||
        s_dialog != SEQ_DLG_CLOSED)
        return;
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
    hint_result(seq_lane_edit(s_g_step, s_g_lane, 1, -1, NULL, NULL), s_g_step, s_g_lane);
}

static void gesture_move(void)
{
    if (!s_g_active) return;
    lv_point_t p;
    if (!gesture_point(&p)) return;
    if (!s_g_moved && (abs(p.x - s_g_x0) > SEQ_MOVE_PX || abs(p.y - s_g_y0) > SEQ_MOVE_PX)) {
        s_g_moved = true;
    }
    if (s_g_kind == SEQ_G_NONE) return; /* 长按前：横滚归容器，点击归松手 */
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
        const uint8_t err = seq_lane_edit(s_g_step, s_g_lane, -1, (int8_t)lvl, NULL, NULL);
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
    hint_result(seq_lane_edit(h.step, h.lane, 1, -1, NULL, NULL), h.step, h.lane);
    lv_obj_invalidate(s_grid);
}

/* 松手 / 丢失按压：结束手势、把横滚还给容器。moved / used 留给紧随的点击事件 */
static void gesture_end(void)
{
    if (s_g_kind != SEQ_G_NONE) {
        s_g_kind = SEQ_G_NONE;
        if (s_scroll != NULL) lv_obj_set_scroll_dir(s_scroll, seq_scroll_dir());
        if (s_grid != NULL) lv_obj_invalidate(s_grid);
    }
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
    } else if (h.kind == SEQ_HIT_HEADER) seq_select_step(h.step);
    else if (h.kind == SEQ_HIT_KEYS) s_pitch_cursor = h.pitch;
    else if (h.kind == SEQ_HIT_CELL && s_key.drum) (void)seq_toggle(h.step, h.lane, NULL, NULL);
    /* 卷帘的空格 / 音符：本任务不改步（TAP 只回显），选中 / 拖动由后续任务接 */
}

static void grid_event_cb(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: grid_draw(e); break;
    case LV_EVENT_PRESSED: gesture_press(); break;
    case LV_EVENT_PRESSING: gesture_move(); break;
    case LV_EVENT_LONG_PRESSED: gesture_begin(); break;
    case LV_EVENT_RELEASED: gesture_end(); break;
    case LV_EVENT_PRESS_LOST:
        s_g_moved = true; /* 不会再有 CLICKED：也别让残留的标志吞掉下一次点击 */
        gesture_end();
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
        draw_rect(layer, x - 2 + i, y - 2 + i, SEQ_DLG_W + 4 - 2 * i, 2, UI_ACCENT, 0);
        draw_rect(layer, x - 2 + i, y + SEQ_DLG_H + i, SEQ_DLG_W + 4 - 2 * i, 2, UI_ACCENT, 0);
        draw_rect(layer, x - 2 + i, y - 2 + i, 2, SEQ_DLG_H + 4 - 2 * i, UI_ACCENT, 0);
        draw_rect(layer, x + SEQ_DLG_W + i, y - 2 + i, 2, SEQ_DLG_H + 4 - 2 * i, UI_ACCENT, 0);
    }
    draw_rect(layer, x, y, SEQ_DLG_W, SEQ_DLG_H, UI_PANEL, 8);
    if (s_dlg_kind == SEQ_DLG_KIND_RELOAD_SEND) {
        /* 标题 + 说明两行（几何不变：标题行让出一半给 14px 的说明）*/
        draw_text(layer, SEQ_FONT_BAR, x, y + 14, SEQ_DLG_W, 24, UI_TEXT, LV_TEXT_ALIGN_CENTER,
                  "DEVICE RELOADED SINCE THE DRAFT");
        draw_text(layer, SEQ_FONT_GRID, x, y + 40, SEQ_DLG_W, 26, UI_TEXT, LV_TEXT_ALIGN_CENTER,
                  s_dlg_track < APP_STATE_TRACKS ? "SEND OVERWRITES THE RELOADED PATTERN" : "SEND ALL OVERWRITES THE RELOADED PATTERNS");
    } else {
        draw_text(layer, SEQ_FONT_BAR, x, y + 16, SEQ_DLG_W, 32, UI_TEXT, LV_TEXT_ALIGN_CENTER, "UNSENT STORE DRAFTS");
    }
    for (int i = 0; i < 3; i++) {
        const bool focus = s_key.dialog == (uint8_t)(i + 1);
        const int32_t bx = v->x1 + SEQ_DLG_BTN_X(i);
        const int32_t by = v->y1 + (SEQ_DLG_BTN_Y - SEQ_VIEW_Y);
        draw_rect(layer, bx, by, SEQ_DLG_BTN_W, SEQ_DLG_BTN_H, focus ? UI_ACCENT : UI_PANEL_HI, SEQ_BAR_RADIUS);
        draw_text(layer, SEQ_FONT_BAR, bx, by, SEQ_DLG_BTN_W, SEQ_DLG_BTN_H, focus ? UI_BG : UI_TEXT,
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

/* 黑键行（note % 12 ∈ {1,3,6,8,10}）底色更深 */
static bool roll_black_key(uint8_t pitch)
{
    static const bool k_black[12] = {false, true, false, true, false, false, true, false, true, false, true, false};
    return k_black[pitch % 12u];
}

/* 卷帘主体（表头下、LEN 列内）：行底（黑键行更深）+ 每行底线（C 行粗线）+ 每 4 步一粗的竖线。
 * cx0 / cy0 = 内容原点（已含滚量：cx0 = a.x1 + SEQ_LANE_W = 视口左缘 + 键列宽 − scroll_x）；r0..r1 = 可见行 */
static void roll_draw_body(lv_layer_t *layer, const lv_area_t *v, int32_t cx0, int32_t cy0, int32_t cw,
                           int32_t cols, int32_t rh, int32_t r0, int32_t r1, int32_t c0, int32_t c1)
{
    const int32_t right = cx0 + cols * cw < v->x2 + 1 ? cx0 + cols * cw : v->x2 + 1;
    const int32_t w = right - cx0;
    if (w <= 0) return;
    for (int32_t r = r0; r <= r1; r++) {
        const int32_t y = cy0 + r * rh;
        const uint8_t note = (uint8_t)(SEQ_ROLL_MAX_PITCH - r);
        const bool c = note % 12u == 0u;
        draw_rect(layer, cx0, y, w, rh, roll_black_key(note) ? UI_BG : UI_PANEL, 0);
        draw_rect(layer, cx0, y + rh - 1, w, 1, c ? UI_TEXT_DIM : UI_PANEL_HI, 0);
    }
    const int32_t body_h = v->y2 - (v->y1 + SEQ_HDR_H) + 1;
    for (int32_t c = c0; c <= c1 + 1 && c <= cols; c++) {
        draw_rect(layer, cx0 + c * cw, v->y1 + SEQ_HDR_H, 1, body_h, c % 4 == 0 ? UI_TEXT_DIM : UI_PANEL_HI, 0);
    }
}

/* 音符条（Sloop Go 的 note 段）：len×cw−3 × rh−4（最低 1px）居中于行，轨色 = 鼓格「有音」的同一色；圆角与
 * 两端 3px 把手（背景色）只在 rh ≥ 12（左把手仅长音）；重音（起点步 flags bit0）= 顶部亮条（rh < 12 时 1px）。 */
static void roll_draw_notes(lv_layer_t *layer, int32_t cx0, int32_t cy0, int32_t cw, int32_t rh, int32_t r0,
                            int32_t r1, uint32_t color)
{
    const int32_t h = rh - 4 >= 1 ? rh - 4 : 1;
    const int32_t radius = rh >= SEQ_ROLL_GRIP_MIN_RH ? SEQ_ROLL_RADIUS : 0;
    const int32_t stripe = rh >= SEQ_ROLL_GRIP_MIN_RH ? 2 : 1;

    for (uint16_t i = 0; i < s_notes.count && i < SEQ_NOTE_MAX; i++) {
        const seq_note_t *n = &s_notes.n[i];
        const int32_t r = SEQ_ROLL_MAX_PITCH - n->pitch;
        if (r < r0 || r > r1) continue;
        const int32_t x = seq_col_x(cx0, n->start) + 1;
        const int32_t w = (int32_t)n->len * cw - 3;
        const int32_t y = cy0 + r * rh + (rh - h) / 2;
        if ((s_steps[n->start].synth.flags & 1u) != 0u) {
            /* 重音：整条先画成亮色（圆角在上沿），轨色主体从亮条之下起——亮条不盖圆角。
             * 主体 = 圆角矩形 + 其顶角内侧的一小块方角补底（内缩 1px，不出轮廓；圆角矩形自己切出的顶角露出同一轨色）。*/
            const int32_t sh = stripe < h ? stripe : h;
            draw_rect(layer, x, y, w, h, UI_TEXT, radius);
            if (h - sh > 0) {
                draw_rect(layer, x + 1, y + sh, w - 2, h - sh < radius ? h - sh : radius, color, 0);
                draw_rect(layer, x, y + sh, w, h - sh, color, radius);
            }
        } else {
            draw_rect(layer, x, y, w, h, color, radius);
        }
        if (rh >= SEQ_ROLL_GRIP_MIN_RH) {
            const int32_t gy = y + rh * 28 / 100 - 2;
            const int32_t gh = rh * 44 / 100;
            draw_rect(layer, x + w - 6, gy, 3, gh, UI_BG, 0);
            if (n->len > 1) draw_rect(layer, x + 3, gy, 3, gh, UI_BG, 0);
        }
        /* 选中描边 / 拖动预览（后续任务）画在这里：音符之后、播放头着色与粘性键列之前 */
    }
}

/* 粘性键列（视口最左 SEQ_LANE_W，不透明盖住滚到底下的内容）：卷帘 = 行底 + 行线与主体同色、C 行音名
 * （MIDI 60 = C4，ValueFormat.kt noteName）；鼓轨 = 页面底（lane 名由上层的 s_names 画）。角格最后画，
 * 盖住半截在表头下的行。 */
static void roll_draw_keys(lv_layer_t *layer, const lv_area_t *v, int32_t cy0, int32_t rh, int32_t r0, int32_t r1)
{
    static const char *const k_note_name[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

    if (!s_key.drum) {
        for (int32_t r = r0; r <= r1; r++) {
            const int32_t y = cy0 + r * rh;
            const uint8_t note = (uint8_t)(SEQ_ROLL_MAX_PITCH - r);
            const bool c = note % 12u == 0u;
            draw_rect(layer, v->x1, y, SEQ_LANE_W, rh, roll_black_key(note) ? UI_BG : UI_PANEL, 0);
            draw_rect(layer, v->x1, y + rh - 1, SEQ_LANE_W, 1, c ? UI_TEXT_DIM : UI_PANEL_HI, 0);
            if (c && rh >= SEQ_ROLL_LABEL_MIN_RH) {
                char label[8];
                snprintf(label, sizeof(label), "%s%u", k_note_name[note % 12u], (unsigned)(note / 12u - 1u));
                draw_text(layer, SEQ_FONT_GRID, v->x1 + 6, y, SEQ_LANE_W - 8, rh, UI_TEXT,
                          LV_TEXT_ALIGN_LEFT, label);
            }
        }
        /* 键列右缘的分隔线 */
        draw_rect(layer, v->x1 + SEQ_LANE_W - 1, v->y1 + SEQ_HDR_H, 1, v->y2 - (v->y1 + SEQ_HDR_H) + 1,
                  UI_TEXT_DIM, 0);
    } else {
        draw_rect(layer, v->x1, v->y1, SEQ_LANE_W, v->y2 - v->y1 + 1, UI_BG, 0);
    }
    draw_rect(layer, v->x1, v->y1, SEQ_LANE_W, SEQ_HDR_H, s_key.drum ? UI_BG : UI_PANEL, 0);
}

static void grid_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a, v;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    lv_obj_get_coords(s_scroll, &v);
    const int32_t cw = seq_fit_cw();
    const int32_t rh = s_key.drum ? SEQ_ROW_H : (int32_t)(s_rh >= k_roll_rh[0] ? s_rh : SEQ_ROLL_RH_DEFAULT);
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
        draw_text(layer, SEQ_FONT_BAR, v.x1 + SEQ_LANE_W + 8, v.y1 + SEQ_HDR_H,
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
        roll_draw_body(layer, &v, cx0, cy0, cw, cols, rh, r0, r1, c0, c1);
        roll_draw_notes(layer, cx0, cy0, cw, rh, r0, r1, ui_track_color(s_key.track));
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
        draw_rect(layer, x, v.y1, cw, SEQ_HDR_H, on ? UI_ACCENT : sel ? UI_PANEL_SEL : group_bg(c), 0);
        draw_text(layer, SEQ_FONT_GRID, x, v.y1, cw, SEQ_HDR_H,
                  on ? UI_BG : c % 4 == 0 ? UI_ACCENT : sel ? UI_TEXT : UI_TEXT_DIM,
                  LV_TEXT_ALIGN_CENTER, num);
    }
    /* 键列（粘在视口左；鼓轨 = 页面底，lane 名在上层）*/
    if (s_key.drum || s_key.valid) roll_draw_keys(layer, &v, cy0, rh, r0, r1);

    /* 键盘光标（选中步 × 选中 lane）白描边；长按手势正在操作的格用强调色描边（力度拖 / 拖画跟随手指）*/
    if (s_key.drum) {
        if (s_g_kind != SEQ_G_NONE) {
            draw_outline(layer, seq_col_x(cx0, s_g_step), cy0 + (int32_t)s_g_lane * SEQ_ROW_H, cw, SEQ_ROW_H,
                         UI_ACCENT);
        }
        if (s_key.valid) {
            draw_outline(layer, seq_col_x(cx0, s_key.sel_step), cy0 + (int32_t)s_key.sel_lane * SEQ_ROW_H, cw,
                         SEQ_ROW_H, UI_TEXT);
        }
    }
    if (s_key.dialog != SEQ_DLG_CLOSED) seq_draw_dialog(layer, &v);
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
    if (s_rh < k_roll_rh[0]) s_rh = SEQ_ROLL_RH_DEFAULT;
    memset(s_steps_prev, 0, sizeof s_steps_prev);
    s_g_active = false;
    s_g_kind = SEQ_G_NONE;
    s_g_hit = (seq_hit_t){.kind = SEQ_HIT_NONE};
    s_dialog = SEQ_DLG_CLOSED;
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
     * 对话框的前提是 Late：切回 Now / 断线 / 换到 LOCAL ⇒ 关闭（Sym+enter 之后选项不得再可点）*/
    s_store = sloop_ui_seq_late() ? SEQ_LATE : SEQ_NOW;
    if (s_store != SEQ_LATE) s_dialog = SEQ_DLG_CLOSED;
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
    if (key.playing && len != 0u) {
        const uint8_t pos = st->core.step_pos[key.track];
        key.playhead = pos < SLOOP_UI_NSTEP ? (uint8_t)(pos % len) : 0xFF;
    }

    /* 整轨步数据一次取进暂存（每拍 1 次整轨读，不是 64 次单步读）；不可读 = COMPANION 初载中 /
     * 快照不可用 / 非设备选中轨 / LEN 0，此时格不画。 */
    key.valid = len != 0u && sloop_ui_steps(track, s_steps_buf);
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
    if (!drum && (steps_changed || s_key.drum || !s_key_valid)) seq_notes_decode(s_steps, len, &s_notes);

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
    if (key.hint != 0u) {
        snprintf(status_text, sizeof(status_text), "%s", s_hint_shown.text);
    } else {
        char drafts[12];
        seq_drafts_text(key.drafts, drafts, sizeof drafts);
        snprintf(status_text, sizeof(status_text), "LEN %u | drafts %s | queue %u", (unsigned)key.len, drafts,
                 (unsigned)key.queue);
    }
    const bool first = !s_key_valid;
    /* FIT：卷帘 = FIT 按钮的请求，或选中轨落到合成轨（含首拍）⇒ 按音符范围选行高、竖向居中、横向到第一个音；
     * 行高先于网格尺寸落地。鼓轨的 FIT（横滚归零）在列数落地之后 */
    const bool fit_req = s_fit_req;
    s_fit_req = false;
    int32_t fit_x = 0, fit_y = 0;
    const bool fit_roll = !drum && (fit_req || first || s_key.track != key.track || s_key.drum);
    if (fit_roll) roll_fit(key.valid, &fit_x, &fit_y);
    key.rh = drum ? (uint8_t)SEQ_ROW_H : s_rh;

    const bool bar_changed = first || s_key.track != key.track || s_key.drum != key.drum ||
                             s_key.late != key.late || s_key.hint != key.hint || s_key.drafts != key.drafts ||
                             strcmp(track_text, s_track_shown) != 0 ||
                             strcmp(voice_text, s_voice_shown) != 0 ||
                             strcmp(status_text, s_status_shown) != 0;
    const bool kind_changed = first || s_key.drum != key.drum; /* 轨型（鼓 / 合成）变了 */
    const bool names_changed = kind_changed;
    const bool grid_changed = first || steps_changed || s_key.track != key.track ||
                              kind_changed || s_key.len != key.len ||
                              s_key.valid != key.valid || s_key.playing != key.playing ||
                              s_key.sel_step != key.sel_step || s_key.sel_lane != key.sel_lane ||
                              s_key.dialog != key.dialog || s_key.rh != key.rh;
    const uint8_t old_ph = s_key.playhead;

    const uint8_t cols = len != 0u ? len : SEQ_FIT_STEPS;
    if (cols != s_cols_shown) {
        s_cols_shown = cols;
        const int32_t w = SEQ_LANE_W + (int32_t)cols * seq_fit_cw();
        lv_obj_set_width(s_grid, w > SEQ_W ? w : SEQ_W);
    }
    const int32_t gh = drum ? SEQ_VIEW_H
                            : (SEQ_ROLL_H(s_rh) > SEQ_VIEW_H ? SEQ_ROLL_H(s_rh) : SEQ_VIEW_H);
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
    }
    /* 光标列滚进视口（键盘 ←/→ 把它带出视口时；滚了网格就整格重画） */
    /* 光标列滚进视口——卷帘 FIT 的那一拍除外（否则首音在光标列右侧时会被滚回去，违背「横向到第一个音」）*/
    scrolled = scrolled || (!fit_roll && (first || s_key.sel_step != key.sel_step)
                                ? seq_ensure_visible(key.sel_step)
                                : false);
    memcpy(s_steps_prev, s_steps, sizeof(s_steps_prev));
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

/* 卷帘 FIT（Sloop Go PianoRoll 的 fit 段）：音符表（[0,LEN) 内解码）的最低 / 最高音高——无音 36..60、
 * 单音 ±12、再各留 2 行（钳进 0..127）⇒ 取不超过 (VIEW_H−HDR)/span 的最大档行高（至少 8）；改 s_rh；
 * sx / sy = 目标滚量：竖向让范围居中、横向到第一个音的列（越界由 lv_obj_scroll_to 钳位）。 */
static void roll_fit(bool valid, int32_t *sx, int32_t *sy)
{
    int32_t lo = SEQ_ROLL_MAX_PITCH + 1, hi = -1, first = -1;

    if (valid) {
        for (uint16_t i = 0; i < s_notes.count && i < SEQ_NOTE_MAX; i++) {
            const seq_note_t *n = &s_notes.n[i];
            if (n->pitch < lo) lo = n->pitch;
            if (n->pitch > hi) hi = n->pitch;
            if (first < 0 || n->start < first) first = n->start;
        }
    }
    if (lo > hi) {
        lo = 36;
        hi = 60;
    } else if (lo == hi) {
        lo -= 12;
        hi += 12;
    }
    lo -= 2;
    hi += 2;
    if (lo < 0) lo = 0;
    if (hi > SEQ_ROLL_MAX_PITCH) hi = SEQ_ROLL_MAX_PITCH;

    const int32_t span = hi - lo + 1;
    uint8_t rh = k_roll_rh[0];
    for (size_t k = 0; k < sizeof(k_roll_rh); k++) {
        if ((int32_t)k_roll_rh[k] * span <= SEQ_ROLL_BODY_H) rh = k_roll_rh[k];
    }
    s_rh = rh;

    const int32_t content = SEQ_ROLL_H(rh);
    int32_t y = (2 * SEQ_ROLL_MAX_PITCH - hi - lo + 1) * rh / 2 - SEQ_ROLL_BODY_H / 2;
    if (y > content - SEQ_VIEW_H) y = content - SEQ_VIEW_H;
    if (y < 0) y = 0;
    *sx = first >= 0 ? first * seq_fit_cw() : 0;
    *sy = y;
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

void page_seq_forget(void)
{
    s_bar = NULL;
    s_names = NULL;
    s_scroll = NULL;
    s_grid = NULL;
    s_key_valid = false;
    s_g_active = false;
    s_g_kind = SEQ_G_NONE;
    s_dialog = SEQ_DLG_CLOSED; /* 对话框画在网格对象上：页没了就关掉 */
    s_clear_armed = false;
    s_fit_req = false;
}

/* TAP hit-test（console）：与触摸回调同一命中模型与同一组动作函数（步号表头 / 鼓格 / lane 名 / 控制条按钮 /
 * 对话框按钮 / 卷帘的键列·空格·音符——后三者只回显与落音高光标，不写步）。 */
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
    if (h.kind == SEQ_HIT_KEYS) { /* 卷帘键列：只落音高光标（键盘光标由后续任务接）*/
        if (out != NULL) *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SEQ_KEYS, .a = h.pitch};
        s_pitch_cursor = h.pitch;
        return true;
    }
    if (h.kind == SEQ_HIT_NOTE || (h.kind == SEQ_HIT_CELL && !s_key.drum)) { /* 卷帘空格 / 音符：只回显，不改步 */
        if (out != NULL) {
            *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SEQ_ROLL, .a = h.pitch, .b = h.step,
                                        .v = h.kind == SEQ_HIT_NOTE ? 1 : 0, .d = h.edge};
        }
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

/* ←/→ 选中步（0..LEN−1 环绕；dstep=±1）/ ↑/↓ 选中 lane（0..15 环绕；dlane=±1）。页内局部态，
 * 列高亮 / 光标描边 / 滚进视口由 30ms 拍落地。 */
void sloop_ui_seq_cursor_move(int8_t dstep, int8_t dlane)
{
    if (!sloop_ui_seq_page_active()) return;
    if (dstep != 0) {
        const uint8_t len = sloop_ui_seq_len(sloop_ui_selected_track());
        if (len == 0u) return;
        s_sel_step = (uint8_t)((s_sel_step + len + dstep) % len);
        hint_cell(s_sel_step, s_sel_lane, NULL);
    } else if (dlane != 0 && sloop_ui_selected_track() == SEQ_DRUM) {
        s_sel_lane = (uint8_t)((s_sel_lane + (uint8_t)SEQ_ROWS + dlane) % SEQ_ROWS);
        hint_cell(s_sel_step, s_sel_lane, NULL);
    }
}

/* ENTER：切换光标格的 lane 位（与点格同一动作函数的编辑部分）。合成轨（卷帘 5D-1b）无动作。 */
void sloop_ui_seq_cursor_toggle(void)
{
    if (!sloop_ui_seq_page_active() || sloop_ui_selected_track() != SEQ_DRUM) return;
    (void)seq_toggle(s_sel_step, s_sel_lane, NULL, NULL);
}

bool sloop_ui_seq_dialog_open(void)
{
    return sloop_ui_seq_page_active() && s_dialog != SEQ_DLG_CLOSED;
}

/* ←/→：焦点在三个选项间环绕（只在对话框打开时有动作）*/
void sloop_ui_seq_dialog_move(int8_t delta)
{
    if (!sloop_ui_seq_dialog_open() || delta == 0) return;
    s_dialog = (uint8_t)(SEQ_DLG_SEND_ALL + (s_dialog - SEQ_DLG_SEND_ALL + 3u + delta % 3) % 3u);
    {
        char text[SEQ_TEXT_LEN];
        snprintf(text, sizeof(text), "%s%s", dlg_text(s_dialog - 1u), s_dialog == SEQ_DLG_CANCEL ? "" : " ?");
        hint_store(text, 0);
    }
}

/* ENTER：选中焦点项（与 TAP 对话框按钮同一动作函数）*/
void sloop_ui_seq_dialog_confirm(void)
{
    if (!sloop_ui_seq_dialog_open()) return;
    (void)seq_dialog_choose(s_dialog, NULL);
}

/* esc（模态期间不切页）：= CANCEL，留在 Store、草稿不动 */
void sloop_ui_seq_dialog_cancel(void)
{
    if (!sloop_ui_seq_dialog_open()) return;
    (void)seq_dialog_choose(SEQ_DLG_CANCEL, NULL);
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
