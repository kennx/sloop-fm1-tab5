/*
 * Sequencer 页的钢琴卷帘（sloop_ui 内部接口；5D-1b Task 4 / 6a）。page_seq.c 持有控制条第一行 / 鼓格 / 草稿对话框 /
 * 键盘派发与页面节拍（update），步编辑对话框在 page_seq_stepdlg.c；合成轨的卷帘视图、命中、音符表、第二行工具条与选择模型在这里——网格与卷帘的
 * 布局常量也归本文件：绘制与命中只用这一组宏，没有第二份坐标。
 *
 * 工具态（页内静态，不持久化）：SEL 开关、选择位图（key = 音高×64 + 起点）、♪ 新音长、Q 量化档（循环到非 0 档的
 * 那一下施加：有选择量化选中音、否则全轨）、TIE 显示线、行高档、键盘音高光标。写路径只有一条：现读整轨 → seq_notes 纯表操作 →
 * seq_notes_encode → 变化步打包成**一条** CMD_STEP_WRITE（state_apply）；编码不出或提交被拒 ⇒ 什么都不改、只提示。
 *
 * 手势：按压的生命周期在 page_seq.c 的 gesture_*（按下 / PRESSING / LONG_PRESSED / 松手）。点击走 page_seq_roll_tap；
 * 拖动（移动 / 时值 / 起点、选择态的群移与拷贝拖、框选）在这里的状态机（page_seq_roll_gesture_*，见文末），
 * 命中用 page_seq_roll_hit（带 len / edge）；±12 与 Q 的施加也在这里。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"
#include "seq_notes.h"
#include "theme.h"

/* ---- 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）------------------------------------------ */
#define SEQ_W UI_W
#define SEQ_H (UI_H - UI_TAB_BAR_H)

/* 控制条两行：第一行 = 轨 / 模式按钮 / 状态行，第二行 = 工具行（合成轨 14 个：SEL..R+ / STEP n / pattern
 * 工具 + SAVE；鼓轨从 STEP n 起 7 个）。
 * 行高档表 {8,12,16,22,32,44}：FIT 选档、R−/R+ 逐档换。*/
#define SEQ_BAR_H 108
#define SEQ_BAR_ROW1_H 68
#define SEQ_BAR_ROW2_H (SEQ_BAR_H - SEQ_BAR_ROW1_H)

/* 网格视口：滚动容器横跨整页 (0, VIEW_Y, SEQ_W, VIEW_H)；键列 / lane 名列占它最左 SEQ_LANE_W——内容列的
 * 页面区 x = SEQ_VIEW_X + col×格宽 − scroll_x（绘制与命中同一算式） */
#define SEQ_LANE_W 64
#define SEQ_VIEW_Y SEQ_BAR_H
#define SEQ_VIEW_H (SEQ_H - SEQ_VIEW_Y)
#define SEQ_VIEW_X SEQ_LANE_W
#define SEQ_VIEW_W (SEQ_W - SEQ_LANE_W)

#define SEQ_HDR_H 26
#define SEQ_FIT_STEPS 16 /* Fit：一屏 16 步 */
#define SEQ_CW_MIN 4
#define SEQ_CW_MAX 64
#define SEQ_CW_FIT ((SEQ_W - SEQ_LANE_W) / SEQ_FIT_STEPS)
/* 格矩形（绘制 / 命中反算 / 光标描边同一组算式）：origin = 网格对象的左上角 */
static inline int32_t seq_fit_cw(void)
{
    return SEQ_CW_FIT > SEQ_CW_MAX ? SEQ_CW_MAX : (SEQ_CW_FIT < SEQ_CW_MIN ? SEQ_CW_MIN : SEQ_CW_FIT);
}
static inline int32_t seq_col_x(int32_t origin, int32_t col) { return origin + col * seq_fit_cw(); }

/* 钢琴卷帘（合成轨）：128 行、音高 127 在顶。行高档表 k_roll_rh 由 FIT 选（不超过 (VIEW_H−HDR)/span 的最大档，
 * 至少 8）；音符条 = len×cw−3 × rh−4（圆角与把手只在 rh ≥ 12）*/
#define SEQ_ROLL_ROWS 128
#define SEQ_ROLL_MAX_PITCH 127
#define SEQ_ROLL_BODY_H (SEQ_VIEW_H - SEQ_HDR_H)
#define SEQ_ROLL_RH_DEFAULT 16 /* FIT 之前的起始档（页内局部态，首拍合成轨即 FIT）*/
#define SEQ_ROLL_H(rh) (SEQ_HDR_H + SEQ_ROLL_ROWS * (rh)) /* 网格内容高（行高档 rh）*/
#define SEQ_ROLL_RADIUS 4
#define SEQ_ROLL_GRIP_MIN_RH 12
#define SEQ_ROLL_LABEL_MIN_RH 16 /* C 行音名要放得下 14pt 字 */
#define SEQ_EDGE_ZONE_MAX 24     /* 音符两端把手区 = min(0.4×格宽, 24) */

/* ---- 绘制原语（page_seq.c 的控制条 / 鼓格 / 对话框与本文件共用）------------------------------------------ */
void seq_draw_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t radius);
/* 文案指向静态缓冲或字符串字面量。默认：行盒总高居中（多行按 lv_text_get_size 的总高）；
 * _top 版顶部对齐（显式例外）；_area 版直接对传入面积做同一公式。 */
void seq_draw_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                   lv_text_align_t align, const char *text);
void seq_draw_text_top(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w, int32_t h,
                       uint32_t color, lv_text_align_t align, const char *text);
void seq_draw_text_area(lv_layer_t *layer, const lv_font_t *font, const lv_area_t *area, uint32_t color,
                        lv_text_align_t align, const char *text);
void seq_draw_text_area_top(lv_layer_t *layer, const lv_font_t *font, const lv_area_t *area, uint32_t color,
                            lv_text_align_t align, const char *text);
/* 描边（画在矩形内侧 2px；bg 透明）*/
void seq_draw_outline(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color);

/* 半透明压暗（步编辑对话框的模态底；5D-1b Task 8）*/
void seq_draw_dim(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h);

/* ---- 状态 ------------------------------------------------------------------------------------------ */
/* 滚动容器（page_seq.c 建；页面不在时 NULL）：命中读它的滚量 */
lv_obj_t *page_seq_scroll_obj(void);
/* 本拍的行高（卷帘 = s_rh；调用方在鼓轨下用自己的行高）；ready = 已选过档（首拍 FIT 之前为假）*/
uint8_t page_seq_roll_rh(void);
bool page_seq_roll_ready(void);
/* 页面重建（page_seq_build）：行高未选过档 ⇒ 取默认档 */
void page_seq_roll_build(void);

/* 音符表：步数据变了 / 从鼓轨切来 / 页面刚重建时由 page_seq_update 调用（绘制与命中共用这一份）*/
void page_seq_roll_refresh(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len);

/* ---- 绘制（grid_draw 的卷帘部分；cx0 / cy0 = 内容原点 = 网格对象左上角 + 键列宽 / 表头高）------------------- */
void page_seq_roll_draw_body(lv_layer_t *layer, const lv_area_t *v, int32_t cx0, int32_t cy0, int32_t cw, int32_t cols,
                             int32_t rh, int32_t r0, int32_t r1, int32_t c0, int32_t c1);
/* 音符条：steps = 本轨步数据（重音 flags），color = 轨色 */
void page_seq_roll_draw_notes(lv_layer_t *layer, int32_t cx0, int32_t cy0, int32_t cw, int32_t rh, int32_t r0, int32_t r1,
                              uint32_t color, const sloop_ui_step_t *steps);
/* 粘性键列（视口最左 SEQ_LANE_W，不透明盖住滚到底下的内容）+ 键列的角格；drum = 只画页面底与角格。
 * 合成轨另有键盘音域括号（oct = 当前键盘八度，sloop_ui_input_octave）：25 个键盘可达音高的行在键列右缘
 * 的一段强调色竖线 + 两端横线（见 SEQ_ROLL_RANGE_*）。 */
void page_seq_roll_draw_keys(lv_layer_t *layer, const lv_area_t *v, int32_t cy0, int32_t rh, int32_t r0, int32_t r1,
                             bool drum, int8_t oct);
/* 键盘音域括号的几何：竖线宽 3，与键列右缘的分隔线之间留 5px（不压分隔线，也不碰 C 行音名）；
 * 两端横线向左伸到 6 宽、高 2 */
#define SEQ_ROLL_RANGE_W    3
#define SEQ_ROLL_RANGE_GAP  6
#define SEQ_ROLL_RANGE_CAP  6

/* ---- 命中 / FIT ------------------------------------------------------------------------------------ */
typedef enum { SEQ_ROLL_HIT_NONE = 0, SEQ_ROLL_HIT_KEYS, SEQ_ROLL_HIT_NOTE, SEQ_ROLL_HIT_CELL } seq_roll_hit_kind_t;
typedef struct {
    uint8_t step;  /* 列号 0..cols−1（NOTE = 音符的起点步）*/
    uint8_t pitch; /* 0..127 */
    uint8_t len;   /* NOTE：音符长度（步）*/
    int8_t edge;   /* NOTE：−1 左缘把手区 / +1 右缘 / 0 音身；其余 0 */
} seq_roll_hit_t;
/* 合成轨的点 (x,y)（页面区相对坐标）落在卷帘的哪里：x < SEQ_LANE_W ⇒ KEYS{pitch}；表头 ⇒ NONE（调用方先判）；
 * 其余按 (step, pitch) 查音符表——有音 ⇒ NOTE，把手区 = min(0.4×格宽, 24)：左缘只在 len > 1 时算；无音 ⇒ CELL。
 * cols = 网格对象当前的列数。只在 LVGL 上下文调用（读 scroll_x/y）。 */
seq_roll_hit_kind_t page_seq_roll_hit(int32_t x, int32_t y, int32_t cols, seq_roll_hit_t *out);

/* 卷帘 FIT（Sloop Go PianoRoll 的 fit 段）：音符表（[0,LEN) 内解码）的最低 / 最高音高——无音 36..60、
 * 单音 ±12、再各留 2 行（钳进 0..127）⇒ 取不超过 (VIEW_H−HDR)/span 的最大档行高（至少 8）；改行高；
 * sx / sy = 目标滚量：竖向让范围居中、横向到第一个音的列（越界由 lv_obj_scroll_to 钳位）。 */
void page_seq_roll_fit(bool valid, int32_t *sx, int32_t *sy);

/* 行高档表（FIT 选档；R−/R+ 逐档换）*/
extern const uint8_t k_roll_rh[6];
#define SEQ_ROLL_RH_COUNT 6u

/* ---- page_seq.c 提供给卷帘的提示邮箱（状态行提示；console `KEY` / `TAP` 回显同源）-------------------------- */
void page_seq_hint(const char *text, uint8_t error);
/* 执行端拒绝的提示：设备快照不可用时说「没连」，否则明说没发出去 */
void page_seq_hint_reject(const char *what);

/* 控制条动作的结果码（sloop_tap_result_t.err；console 回显据此）：0 成功；1 执行端拒绝；2 SEND 时这一轨没有草稿；
 * 3 禁用态按钮；4 LOCAL 下没有这个功能 */
enum { SEQ_BAR_OK = 0, SEQ_BAR_REJECTED = 1, SEQ_BAR_NO_DRAFT = 2, SEQ_BAR_DISABLED = 3, SEQ_BAR_LOCAL = 4 };

/* ---- 第二行工具条（合成轨；5D-1b Task 6a；`STEP n` 两种轨型都有，Task 8；5D-2 Task 5 并入 pattern 工具）-------- */
/* 合成轨按钮 y∈[SEQ_TOOL_Y, +32)；从左到右 SEL(64) DEL(64) ♪(72) Q(64) TIE(56) R−(56) R+(56) STEP n(88)
 * ROT(56) x2(48) /2(48) UNDO(56) REDO(56) SAVE(56)，间隔 8——`STEP n` 从 x=512 起（n = 页内选中步 + 1），pattern
 * 工具从 x=608 起（右端 960 = 提示区 SEQ_HINT_X）。鼓轨第二行 = `STEP n` + ROT / x2 / /2 / UNDO / REDO / SAVE
 * （pattern 工具两种轨型都有；SEL..R+ 只属于合成轨）。提示文案区在第二行右侧 x ≥ SEQ_HINT_X（第一行的状态行从此不再
 * 被顶替）。按钮下标 = sloop_ui.h 的 SLOOP_SEQ_BTN_*（console 回显的接口）。*/
#define SEQ_TOOL_X0 16
#define SEQ_TOOL_Y (SEQ_BAR_ROW1_H + 4)
#define SEQ_TOOL_H 32
#define SEQ_TOOL_GAP 8
#define SEQ_TOOL_COUNT 14u
#define SEQ_TOOL_STEP_IDX 7u /* = SLOOP_SEQ_BTN_STEP − SLOOP_SEQ_BTN_SEL（鼓轨从这里起画）*/
#define SEQ_HINT_X 960
/* x 落在哪个工具按钮上（页面区坐标；y 已在按钮行内）：SLOOP_SEQ_BTN_* 或 −1。合成轨全部 14 个、鼓轨从 STEP 起 */
int32_t page_seq_roll_tool_hit(int32_t x, bool drum);
/* 画第二行：面板底 + 合成轨的 14 个按钮 / 鼓轨的 `STEP n` + 6 个 pattern 工具（step = 页内选中步）。
 * x0 / y0 = 控制条第二行的页面区左上角 */
void page_seq_roll_tool_draw(lv_layer_t *layer, int32_t x0, int32_t y0, bool drum, uint8_t step);
/* SAVE 的文本模态收尾（page_seq_update 每拍调用；5E-5 Task 25）。 */
void page_seq_roll_poll(void);
/* UNDO / REDO 的可用态（只影响画法；LOCAL 恒可用 = 引擎没有可用性读口）。page_seq_update 每拍写一次
 * （COMPANION 取设备 LIVE flags2 的 UNDO/REDO 位）。 */
void page_seq_roll_undo_avail(uint8_t undo, uint8_t redo);
/* 工具按钮的唯一动作入口（触摸回调与 TAP 共用；btn = SLOOP_SEQ_BTN_SEL..RH_UP 与 pattern 工具
 * ROT/LEN_X2/LEN_D2/UNDO/REDO；STEP 按钮由 page_seq.c 的 seq_bar_action 先行分流）。返回控制条结果码；
 * out->b：SEL / TIE = 新状态，DEL = 删掉的音数，♪ = 新音长，Q = 新档（0 = 关；非 0 时同一下施加量化：有选择量
 * 化选中音、否则全轨；b = 挪动的音数另见 hint）、R−/R+ = 新行高、×2/÷2 = 写后轨 LEN、其余 0。 */
uint8_t page_seq_roll_tool_action(uint8_t btn, sloop_tap_result_t *out);
/* 控制条 ±12（合成轨）：没有选择的 COMPANION-Now ⇒ CMD_PATTERN{TRANSPOSE, ±12}（执行端展开成 12 条每半音的 LIVE
 * op 8）；其余（有选择 / Store 的全轨 / LOCAL 的全轨）⇒ 选中音 / 全轨 seq_notes_transpose 走整步写（LOCAL 的
 * CMD_PATTERN 一次只动一个半音）。out->b = 挪动的音数。返回控制条结果码。 */
uint8_t page_seq_roll_transpose(int8_t semis, sloop_tap_result_t *out);

/* ---- 步编辑对话框的合成轨编辑（5D-1b Task 8；对话框本体 / 命中在 page_seq_stepdlg.c，提示邮箱在 page_seq.c）------ */
/* 都走卷帘的写路径：现读整轨 → 纯表操作 / 整步改 → **一条** CMD_STEP_WRITE（state_apply；COMPANION 由执行端下发）。
 * key_ctx = true 用输入任务的工作区（console KEY / 实体琴键，与 input 互斥串行、不碰音符表）；false 用 LVGL 上下文的
 * 工作区（触摸 / TAP），成功后就地刷新音符表。返回结果码（0 / SLOOP_SEQ_ERR_* / app_seq_status_t），提示由调用方发。 */
/* LENGTH −/+：在该步上响的每个音改长度（seq_notes_set_length：起点不变、钳到 1..LEN−起点）。*len_now = 写后的音长
 * （写前在该步起头的音里最短的那个被改成的长度；没有 ⇒ 0）。 */
uint8_t page_seq_roll_step_length(uint8_t step, int8_t delta, bool key_ctx, uint8_t *len_now);
/* 该步的音长（只读，s_notes 本拍的表）：NOTE 且 n>0 时 = 起点在该步的音里最短的长度；其余 −1。 */
int8_t page_seq_roll_step_len(uint8_t step);
/* 该步此刻是否有音高 pitch 在响（含 TIE 延长的部分；只读 s_notes）。 */
bool page_seq_roll_step_has_pitch(uint8_t step, uint8_t pitch);
/* REST（n = 0、time = REST；Sloop Go 的 rest）/ TIE（time = TIE，其余不动）/ 重音·滑音位翻转：该步整步写。 */
uint8_t page_seq_roll_step_rest(uint8_t step, bool key_ctx);
uint8_t page_seq_roll_step_tie(uint8_t step, bool key_ctx);
uint8_t page_seq_roll_step_flags(uint8_t step, uint8_t flag_xor, bool key_ctx, uint8_t *flags_now);
/* 屏上钢琴 / 实体琴键：在 (step, pitch) 上 toggle，新音长度 1。*added = 写前是不是加音。 */
uint8_t page_seq_roll_step_toggle(uint8_t step, uint8_t pitch, bool key_ctx, bool *added);
/* 加 / 删音结果的提示（`STEP n <音名> ADD|DEL` / MAX 4 / 被拒……与卷帘点按同一套文案）*/
void page_seq_roll_hint_note(uint8_t err, uint8_t step, uint8_t pitch, bool added);

/* ---- 光标 / 点按 / 键盘 ------------------------------------------------------------------------------ */
/* 键盘音高光标（页内局部态，默认 60；键列点选、卷帘点按、↑/↓ 都落在这里）。step 光标在 page_seq.c。 */
uint8_t page_seq_roll_pitch(void);
void page_seq_roll_pitch_set(uint8_t pitch);
/* 提示 `STEP n <音名>`（n = 0 起的步号；合成轨上 ←/→ 与 ↑/↓ 的提示）*/
void page_seq_roll_hint_cursor(uint8_t step);
/* ↑/↓：音高光标 0..127 环绕并把该行滚进视口（输入任务上下文，不取 LVGL 锁；滚动由下一拍 update 落地）。
 * drow = 视觉行位移，与鼓 lane 的 ↑/↓ 同号（input.c 给 ↑ 传 −1）⇒ ↑ = 音高 +1。 */
void page_seq_roll_cursor_pitch_move(int8_t drow, uint8_t step);
/* ENTER：非选择态在光标处 toggle(step, 音高, ♪)；选择态 no-op，只提示用触摸 / TAP 选择。返回结果码。 */
uint8_t page_seq_roll_cursor_toggle(uint8_t step);
/* 卷帘点按的唯一实现（触摸 CLICKED 与 TAP 共用；LVGL 上下文）：on_note = 按在音符上（step = 它的起点步）。
 *  - 非选择态：点空格 ⇒ 加 (step, pitch, 上次命中音长或 ♪)，光标落到该格；点音符 ⇒ 删整音、♪ 记住它的长度；
 *  - 选择态：点音符 ⇒ 切换它的选择位；点空格 ⇒ 清选择（不写步）。
 * edge = 命中的把手区（原样进 out->d）。out：kind = SLOOP_TAP_SEQ_ROLL，a = 音高，b = 绝对步号，v = op（下），d = edge，
 * sel = 选择数，err = 结果码
 * （0 成功 / SLOOP_SEQ_ERR_* / app_seq_status_t；没写成时 op = none）。返回 err。 */
enum { SEQ_ROLL_OP_NONE = 0, SEQ_ROLL_OP_ADD, SEQ_ROLL_OP_REMOVE, SEQ_ROLL_OP_SELECT, SEQ_ROLL_OP_DESELECT, SEQ_ROLL_OP_CLEAR };
uint8_t page_seq_roll_tap(bool on_note, uint8_t step, uint8_t pitch, int8_t edge, sloop_tap_result_t *out);

/* ---- 拖动手势（5D-1b Task 6b；page_seq.c 的 gesture_* 驱动，全部 LVGL 上下文、合成轨才调）------------------ */
/* 按下的生命周期：press → move（每个 PRESSING）→ [long] → end。page_seq.c 只管「本次按压容器滚不滚」（scroll_dir）：
 * 起手返回 true 时它把容器置 NONE、松手恢复。按下点用 page_seq.c 的 seq_hit 结果（kind = seq_hit_kind_t 的
 * SEQ_HIT_NOTE / SEQ_HIT_CELL；音符带起点步 / 音高 / 把手区）。x / y = 页面区相对坐标。
 *  - press：记下按下点（x / y = 按下的页面区坐标 = 抓取点 / 框选的第一个角；hit_kind = SEQ_ROLL_PRESS_*）；
 *    上一次的拖动 / 预览（含 latched 预览）作废。
 *  - move（moved = 已越过移动阈）：没有手势时按按下点起手——非选择态：音身 ⇒ MOVE、右缘 ⇒ RESIZE、len>1 左缘 ⇒ START；
 *    选择态：音符 ⇒ GROUP（未选中的先入选择）、空格 ⇒ MARQUEE；已有手势 ⇒ 更新预览。返回 true = 手势进行中。
 *    非选择态的空格不起手（容器照常滚）。
 *  - long（LONG_PRESSED）：空格 ⇒ MARQUEE 立即起手；选择态的音符 ⇒ GROUP 的拷贝拖（未选中的选择先换成它）；
 *    其余（非选择态的音符、已有手势）不起手。返回 true = 起手。
 *  - end：松手（commit）提交；丢失按压（commit = false）只取消。清预览。调试锁存（latch）开着时松手不提交、
 *    预览留着给截屏（一次性，下一次 press 作废）。
 * 换轨 / 页面重建 / 步数据不可读 ⇒ cancel（page_seq_update 调）：预览清、不提交。 */
enum { SEQ_ROLL_PRESS_NONE = 0, SEQ_ROLL_PRESS_NOTE = 1, SEQ_ROLL_PRESS_CELL = 2 };
bool page_seq_roll_sel_mode(void);
void page_seq_roll_gesture_press(int32_t x, int32_t y, uint8_t hit_kind, uint8_t step, uint8_t pitch, int8_t edge);
bool page_seq_roll_gesture_move(int32_t x, int32_t y, bool moved);
bool page_seq_roll_gesture_long(void);
void page_seq_roll_gesture_end(bool commit);
bool page_seq_roll_gesture_active(void);
void page_seq_roll_gesture_cancel(void);
/* 调试：下一次松手不提交、预览留着（console `UI DRAG … latch`；调用方手势喂完即关）。 */
void page_seq_roll_latch(bool on);
/* 框选矩形（进行中的 MARQUEE：强调色 15% 底 + 2px 描边；cx0 / cy0 = 内容原点，同 draw_notes）。 */
void page_seq_roll_draw_marquee(lv_layer_t *layer, int32_t cx0, int32_t cy0);

/* ---- 页面节拍（page_seq_update，LVGL 上下文）---------------------------------------------------------- */
/* 工具态 / 选择 / 音高光标 / 拖动预览的版本号（任一变了 +1）：page_seq 把它记进脏检查键，变了就重画控制条与网格。 */
uint8_t page_seq_roll_rev(void);
/* 声音数据变了（换轨 / 页面重建）⇒ 清选择：位图的 key 是 (音高, 起点)，对另一条轨没有意义。 */
void page_seq_roll_sel_clear(void);
/* 音高光标行已在视口内 ⇒ −1；否则把它滚进视口的目标 scroll_y（scroll_x 不动）。 */
int32_t page_seq_roll_pitch_scroll_y(void);
/* R−/R+ 换档后的目标滚量：光标音高行竖向居中（scroll_x 不动；越界由 lv_obj_scroll_to 钳位）。 */
void page_seq_roll_rh_center(int32_t *sx, int32_t *sy);
/* 画键盘光标（选中步 × 音高光标的格，2px UI_TEXT 描边；画在音符之后、粘性键列 / 表头之前）。 */
void page_seq_roll_draw_cursor(lv_layer_t *layer, int32_t cx0, int32_t cy0, int32_t cw, int32_t rh, uint8_t step);
/* 调试读口（console `UI ROLL`；LVGL 上下文）*/
typedef struct {
    uint8_t rh, pitch, step, sel_mode, sel_count, new_len, quant, show_tie;
    uint8_t drag; /* 进行中的拖动：0 无 / 1 MOVE / 2 RESIZE / 3 START / 4 GROUP / 5 MARQUEE */
    int32_t scroll_x, scroll_y;
} page_seq_roll_dbg_t;
void page_seq_roll_readout(uint8_t step, page_seq_roll_dbg_t *out);

