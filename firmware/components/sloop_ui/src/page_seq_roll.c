/*
 * Sequencer 页的钢琴卷帘（5D-1b Task 4；Sloop Go SequencerScreen.kt:1022 `PianoRoll`）：合成轨的 128 行 × LEN 列
 * 视图。布局常量、接口与不变量见 page_seq_roll.h；页面节拍（update / 脏检查）、控制条、鼓格与草稿对话框在 page_seq.c，
 * 步编辑对话框在 page_seq_stepdlg.c。
 *
 * 数据：音符表 s_notes 由 page_seq_update 在步数据变化时解码（view 步读口的整轨 64 步）；绘制与命中共用这一份；
 * 点按写成功后用编码结果就地刷新（同一拍内的下一次点按不读到旧表）。行高 s_rh 是页内局部态（不持久化；跨页面
 * 重建保留），FIT 选档、R−/R+ 逐档换。
 *
 * 写路径（点空格 / 点音符 / ENTER / DEL / 拖动松手 / Q 的量化 / 有选择的 ±12 / Store 下的全轨 ±12 / 步编辑对话框）：现读整轨 64 步 →
 * seq_notes 纯表操作 → seq_notes_encode → 变化步按 idx 升序打包成一条 CMD_STEP_WRITE（a = 轨，n = 变化数，
 * p = sloop_step_batch_t 数组，state_apply 返回前有效）。拖动的预览表 = 音符表 + 同一个纯表操作的结果（预览即落点）。
 * 编码返回 SEQ_NOTES_ERR_MAX4（某步发声音 > 4）⇒ 提示 `MAX 4 NOTES PER STEP`，什么都不改；执行端拒绝（载荷池
 * 被占满时 64 条的批会被整组拒）⇒ 提示、同样什么都不改——编码是纯函数，提交成功之前没有任何状态被写下。
 * micro / fill 不在本结构里（LOCAL 由状态层保留现值）。选择位图在步数据变化时修剪（被别处删掉的音不再选中）。
 *
 * 并发：点按与 DEL 只在 LVGL 上下文（触摸回调 / console TAP 持 LVGL 锁）运行，写音符表与选择位图；ENTER 在输入
 * 任务（与 console KEY 注入由 input 互斥串行）运行，非选择态用独立 PSRAM 工作区写步、不碰音符表；选择态 ENTER
 * 只发提示，不读音符表、不碰选择位图。工具态 / 音高光标是字节写。
 *
 * 内存（账本 §0.5）：文字全部在 DRAW_MAIN 里直画，不建 label；音符表、选择位图、两份工作区在 PSRAM 静态区。
 */
#include "page_seq_roll.h"

#include <esp_attr.h>
#include <stdio.h>
#include <string.h>

#include "theme.h"
#include "input_map.h"
#include "sloop_patterns.h"
#include "text_input.h"

#define SEQ_FONT_TOOL (&jbmono_14)
#define SEQ_ROLL_TEXT_LEN 40
#define SEQ_DRUM (APP_STATE_TRACKS - 1u)
#define SEQ_BAR_TOOL_RADIUS 8

const uint8_t k_roll_rh[SEQ_ROLL_RH_COUNT] = {8, 12, 16, 22, 32, 44};
static const uint8_t k_new_len[] = {1, 2, 3, 4, 6, 8, 16};
static const uint8_t k_quant[] = {0, 2, 4, 8, 16};

/* 一次编辑的工作区（整轨读入 / 编码输出 / 变化步批 / 音符表 / DEL 的 key 表），PSRAM，不放任务栈 */
typedef struct {
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    sloop_step_batch_t batch[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint16_t keys[SEQ_NOTE_MAX];
} roll_ws_t;
static EXT_RAM_BSS_ATTR roll_ws_t s_ws_ui;  /* 触摸 / TAP（LVGL 上下文）*/
static EXT_RAM_BSS_ATTR roll_ws_t s_ws_key; /* ENTER（输入任务 / console KEY，input 互斥串行）*/

/* ---- 绘制原语 ---------------------------------------------------------------------------------------- */
void seq_draw_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t radius)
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

/* 自绘文本的唯一实现：text_h = 实际排版高度（多行含行距），在盒内按行盒总高居中；
 * 空文本退回盒高；盒矮于文本时取 0（顶部），不产生负偏移。顶部版只跳过 y_off。 */
static void seq_draw_text_impl(lv_layer_t *layer, const lv_font_t *font, const lv_area_t *box, uint32_t color,
                               lv_text_align_t align, const char *text, bool top)
{
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.font = font;
    dsc.color = lv_color_hex(color);
    dsc.align = align;
    dsc.text = text;

    const int32_t box_h = box->y2 - box->y1 + 1;
    int32_t text_h = box_h;
    if (!top && text != NULL && text[0] != '\0') {
        lv_point_t sz;
        lv_text_get_size(&sz, text, font, 0, 0, box->x2 - box->x1 + 1, LV_TEXT_FLAG_NONE);
        if (sz.y > 0) text_h = sz.y;
    }
    const int32_t off = (!top && box_h > text_h) ? (box_h - text_h) / 2 : 0;
    lv_area_t a = *box;
    a.y1 = box->y1 + off;
    a.y2 = a.y1 + text_h - 1;
    lv_draw_label(layer, &dsc, &a);
}

void seq_draw_text_area(lv_layer_t *layer, const lv_font_t *font, const lv_area_t *area, uint32_t color,
                        lv_text_align_t align, const char *text)
{
    seq_draw_text_impl(layer, font, area, color, align, text, false);
}

void seq_draw_text_area_top(lv_layer_t *layer, const lv_font_t *font, const lv_area_t *area, uint32_t color,
                            lv_text_align_t align, const char *text)
{
    seq_draw_text_impl(layer, font, area, color, align, text, true);
}

void seq_draw_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                   lv_text_align_t align, const char *text)
{
    const lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    seq_draw_text_area(layer, font, &a, color, align, text);
}

void seq_draw_text_top(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w, int32_t h,
                       uint32_t color, lv_text_align_t align, const char *text)
{
    const lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    seq_draw_text_area_top(layer, font, &a, color, align, text);
}

void seq_draw_outline(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_opa = LV_OPA_TRANSP;
    dsc.radius = radius + 1;
    dsc.border_color = lv_color_hex(color);
    dsc.border_width = 2;
    dsc.border_opa = LV_OPA_COVER;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
}

/* 半透明压暗（步编辑对话框的整页模态底；page_seq.c 的控制条 / 网格两层各画自己那一片）*/
void seq_draw_dim(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_color = lv_color_black();
    dsc.bg_opa = LV_OPA_50;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
}

/* ---- 状态 -------------------------------------------------------------------------------------------- */
static EXT_RAM_BSS_ATTR seq_notes_t s_notes;
static EXT_RAM_BSS_ATTR uint8_t s_rh; /* 0 = 未定（build 取默认档）*/
/* 工具态与选择（页内局部态，不持久化）：选择位图 key = 音高×64 + 起点（pitch 行、start 位的 1 bit）*/
static EXT_RAM_BSS_ATTR uint8_t s_sel[SEQ_ROLL_ROWS][SLOOP_UI_NSTEP / 8];
static EXT_RAM_BSS_ATTR uint8_t s_sel_scratch[SEQ_ROLL_ROWS][SLOOP_UI_NSTEP / 8]; /* 修剪时的重建缓冲 */
static EXT_RAM_BSS_ATTR uint8_t s_sel_count, s_sel_mode, s_new_len, s_quant, s_show_tie;
static EXT_RAM_BSS_ATTR bool s_quant_armed; /* 非 0 档刚换上：同档再点才施加；施加后下一下继续循环 */
static EXT_RAM_BSS_ATTR uint8_t s_pitch; /* 键盘音高光标（默认 60；s_pitch_set = 已落过）*/
static EXT_RAM_BSS_ATTR bool s_pitch_set;
static EXT_RAM_BSS_ATTR uint8_t s_rev;   /* 工具态 / 选择 / 音高光标的版本号 */

uint8_t page_seq_roll_rh(void)
{
    return s_rh >= k_roll_rh[0] ? s_rh : SEQ_ROLL_RH_DEFAULT;
}

bool page_seq_roll_ready(void)
{
    return s_rh >= k_roll_rh[0];
}

/* 页面重建（page_seq_build）：行高还没选过档 ⇒ 取默认档；音高光标还没落过 ⇒ 60。其余工具态跨重建保留 */
void page_seq_roll_build(void)
{
    if (s_rh < k_roll_rh[0]) s_rh = SEQ_ROLL_RH_DEFAULT;
    if (s_new_len == 0u) s_new_len = 1;
    if (!s_pitch_set) {
        s_pitch = 60;
        s_pitch_set = true;
    }
}

/* 选择位的读写（计数随位同步；rev 只在计数变化时由调用方推进）*/
static bool sel_get(uint8_t pitch, uint8_t start)
{
    return (s_sel[pitch][start >> 3] & (uint8_t)(1u << (start & 7u))) != 0u;
}
static void sel_put(uint8_t pitch, uint8_t start, bool on)
{
    uint8_t *b = &s_sel[pitch][start >> 3];
    const uint8_t m = (uint8_t)(1u << (start & 7u));
    if (on) {
        if ((*b & m) == 0u) s_sel_count++;
        *b |= m;
    } else {
        if ((*b & m) != 0u) s_sel_count--;
        *b &= (uint8_t)~m;
    }
}

void page_seq_roll_sel_clear(void)
{
    page_seq_roll_gesture_cancel();
    memset(s_sel, 0, sizeof s_sel);
    if (s_sel_count != 0u) {
        s_sel_count = 0;
        s_rev++;
    }
}

/* ---- 拖动手势的状态与几何（实现见文末「拖动手势」；绘制要读它们）------------------------------------- */
/* 列 / 行号 = 内容坐标（含容器滚量，与 page_seq_roll_hit 同一算式）；MARQUEE 的两角是内容像素（相对内容原点）*/
typedef enum { ROLL_G_NONE = 0, ROLL_G_MOVE, ROLL_G_RESIZE, ROLL_G_START, ROLL_G_GROUP, ROLL_G_MARQUEE } roll_g_kind_t;
static EXT_RAM_BSS_ATTR struct {
    uint8_t kind;      /* roll_g_kind_t */
    uint8_t press_kind; /* 按下点：1 = 音符 / 2 = 空格（seq_hit_kind_t 的 NOTE / CELL）*/
    uint8_t step, pitch, len, plen; /* 抓取的音（起点步 / 音高 / 长度）与起手时的 LEN */
    int8_t edge;       /* 按下点的把手区 */
    uint8_t copy;      /* GROUP：拷贝拖（长按选中的音）*/
    int32_t grab_col, grab_row; /* 抓取点的列 / 行 */
    int32_t px, py;    /* 按下点的页面区坐标（抓取点 / 框选的第一个角）*/
    int32_t x, y;      /* 手指当前的页面区坐标 */
    int32_t mx0, my0, mx1, my1; /* MARQUEE 的两角（内容像素）*/
} s_drag;
static EXT_RAM_BSS_ATTR seq_notes_t s_prev;      /* 预览表（s_prev_on 时 draw_notes 画它）*/
static EXT_RAM_BSS_ATTR uint16_t s_prev_keys[SEQ_NOTE_MAX]; /* 群移预览的选中音 key 表 */
static EXT_RAM_BSS_ATTR bool s_prev_on;
static EXT_RAM_BSS_ATTR bool s_latch; /* 调试：下一次松手不提交（console `UI DRAG … latch`）*/
static EXT_RAM_BSS_ATTR bool s_sel_mark[SEQ_NOTE_MAX]; /* 选择音在表里的下标（选择跟着音走）*/

/* 音符表重新解码 + 选择修剪：位图里 (音高, 起点) 在新表里没有对应音的位清掉（音被删除 / 被规范化截断 /
 * CLEAR / 录音……）。重建进 scratch 再整份拷回：中途不留半新半旧的位图。 */
void page_seq_roll_refresh(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len)
{
    seq_notes_decode(steps, len, &s_notes);
    memset(s_sel_scratch, 0, sizeof s_sel_scratch);
    uint8_t count = 0;
    for (uint16_t i = 0; i < s_notes.count && i < SEQ_NOTE_MAX; i++) {
        const seq_note_t *n = &s_notes.n[i];
        if (n->pitch < SEQ_ROLL_ROWS && !sel_get(n->pitch, n->start)) continue;
        s_sel_scratch[n->pitch][n->start >> 3] |= (uint8_t)(1u << (n->start & 7u));
        count++;
    }
    memcpy(s_sel, s_sel_scratch, sizeof s_sel);
    if (count != s_sel_count) {
        s_sel_count = count;
        s_rev++;
    }
    /* 正在拖的音没了（草稿丢弃 / 重载 / 别处删掉）⇒ 手势作废（预览不再指向任何音，松手也没有可提交的）*/
    if (s_drag.kind >= ROLL_G_MOVE && s_drag.kind <= ROLL_G_GROUP && seq_notes_find(&s_notes, s_drag.step, s_drag.pitch) < 0) {
        page_seq_roll_gesture_cancel();
    }
}

static int32_t roll_floor(int32_t a, int32_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/* 页面区坐标 ⇒ 列 / 行（内容坐标，可为负 / 越界）*/
static void roll_pos(int32_t x, int32_t y, int32_t *col, int32_t *row)
{
    lv_obj_t *sc = page_seq_scroll_obj();
    const int32_t sx = sc != NULL ? lv_obj_get_scroll_x(sc) : 0;
    const int32_t sy = sc != NULL ? lv_obj_get_scroll_y(sc) : 0;
    *col = roll_floor(x - SEQ_VIEW_X + sx, seq_fit_cw());
    *row = roll_floor(y - (SEQ_VIEW_Y + SEQ_HDR_H) + sy, page_seq_roll_rh());
}

/* 框选矩形碰到音条吗（Sloop Go Marquee.hits：条与矩形相交即选；矩形两角换算成步 / 行，千分位定点）*/
static bool roll_marquee_hits(const seq_note_t *n)
{
    const int32_t rh = page_seq_roll_rh() * 1000;
    const int32_t xa = s_drag.mx0 * 1000, xb = s_drag.mx1 * 1000, ya = s_drag.my0 * 1000, yb = s_drag.my1 * 1000;
    const int32_t xmin = (xa < xb ? xa : xb), xmax = xa < xb ? xb : xa;
    const int32_t ymin = ya < yb ? ya : yb, ymax = ya < yb ? yb : ya;
    return n->start * 1000 < xmax / seq_fit_cw() && (int32_t)(n->start + n->len) * 1000 > xmin / seq_fit_cw() &&
           (SEQ_ROLL_MAX_PITCH - n->pitch) * rh < ymax && (SEQ_ROLL_ROWS - n->pitch) * rh > ymin;
}

static EXT_RAM_BSS_ATTR seq_notes_t s_cmp; /* 移调 / 量化的「变换前」比较缓冲 */

/* 黑键行（note % 12 ∈ {1,3,6,8,10}）底色更深 */
static bool roll_black_key(uint8_t pitch)
{
    static const bool k_black[12] = {false, true, false, true, false, false, true, false, true, false, true, false};
    return k_black[pitch % 12u];
}

/* ---- 绘制 -------------------------------------------------------------------------------------------- */
/* 卷帘主体（表头下、LEN 列内）：行底（黑键行更深）+ 每行底线（C 行粗线）+ 每 4 步一粗的竖线。
 * cx0 / cy0 = 内容原点（已含滚量：cx0 = a.x1 + SEQ_LANE_W = 视口左缘 + 键列宽 − scroll_x）；r0..r1 = 可见行 */
void page_seq_roll_draw_body(lv_layer_t *layer, const lv_area_t *v, int32_t cx0, int32_t cy0, int32_t cw, int32_t cols,
                             int32_t rh, int32_t r0, int32_t r1, int32_t c0, int32_t c1)
{
    const int32_t right = cx0 + cols * cw < v->x2 + 1 ? cx0 + cols * cw : v->x2 + 1;
    const int32_t w = right - cx0;
    if (w <= 0) return;
    for (int32_t r = r0; r <= r1; r++) {
        const int32_t y = cy0 + r * rh;
        const uint8_t note = (uint8_t)(SEQ_ROLL_MAX_PITCH - r);
        const bool c = note % 12u == 0u;
        seq_draw_rect(layer, cx0, y, w, rh, roll_black_key(note) ? UI_BG : UI_PANEL, 0);
        seq_draw_rect(layer, cx0, y + rh - 1, w, 1, c ? UI_TEXT_DIM : UI_PANEL_HI, 0);
    }
    const int32_t body_h = v->y2 - (v->y1 + SEQ_HDR_H) + 1;
    for (int32_t c = c0; c <= c1 + 1 && c <= cols; c++) {
        seq_draw_rect(layer, cx0 + c * cw, v->y1 + SEQ_HDR_H, 1, body_h, c % 4 == 0 ? UI_TEXT_DIM : UI_PANEL_HI, 0);
    }
}

/* 拖动预览里的一个音是不是「被改动的」（音符表里没有同音高·同起点·同长度的音）：按 80% 亮度画，其余照常 */
static bool roll_preview_edited(const seq_note_t *n)
{
    if (!s_prev_on) return false;
    for (uint16_t i = 0; i < s_notes.count && i < SEQ_NOTE_MAX; i++) {
        const seq_note_t *o = &s_notes.n[i];
        if (o->pitch == n->pitch && o->start == n->start && o->len == n->len) return false;
    }
    return true;
}

static uint32_t roll_dim(uint32_t color)
{
    return ((color >> 16 & 0xFFu) * 4 / 5 << 16) | ((color >> 8 & 0xFFu) * 4 / 5 << 8) | (color & 0xFFu) * 4 / 5;
}

/* 音符条（Sloop Go 的 note 段）：len×cw−3 × rh−4（最低 1px）居中于行，轨色 = 鼓格「有音」的同一色；圆角与
 * 两端 3px 把手（背景色）只在 rh ≥ 12（左把手仅长音）；重音（起点步 flags bit0）= 顶部亮条（rh < 12 时 1px）。
 * 拖动中（MOVE / RESIZE / START / GROUP）画的是预览表 s_prev：被改动的音按 80% 亮度、不画重音亮条。
 * 画序：音身 → TIE 显示线 → 选中描边（2px UI_TEXT）→ 把手。 */
void page_seq_roll_draw_notes(lv_layer_t *layer, int32_t cx0, int32_t cy0, int32_t cw, int32_t rh, int32_t r0, int32_t r1,
                              uint32_t color, const sloop_ui_step_t *steps)
{
    const int32_t h = rh - 4 >= 1 ? rh - 4 : 1;
    const int32_t radius = rh >= SEQ_ROLL_GRIP_MIN_RH ? SEQ_ROLL_RADIUS : 0;
    const int32_t stripe = rh >= SEQ_ROLL_GRIP_MIN_RH ? 2 : 1;
    const seq_notes_t *const tbl = s_prev_on ? &s_prev : &s_notes;

    for (uint16_t i = 0; i < tbl->count && i < SEQ_NOTE_MAX; i++) {
        const seq_note_t *n = &tbl->n[i];
        const int32_t r = SEQ_ROLL_MAX_PITCH - n->pitch;
        if (r < r0 || r > r1) continue;
        const int32_t x = seq_col_x(cx0, n->start) + 1;
        const int32_t w = (int32_t)n->len * cw - 3;
        const int32_t y = cy0 + r * rh + (rh - h) / 2;
        const bool edited = roll_preview_edited(n);
        if (edited) seq_draw_rect(layer, x, y, w, h, roll_dim(color), radius);
        else if ((steps[n->start].synth.flags & 1u) != 0u) {
            /* 重音：整条先画成亮色（圆角在上沿），轨色主体从亮条之下起——亮条不盖圆角。
             * 主体 = 方角补底 + 圆角矩形：补底**不内缩**——圆角矩形在自己顶角切出的缺口由它补成轨色
             * （内缩时缺口只补上一半，亮条正下方两端各露出 1px 亮色）。*/
            const int32_t sh = stripe < h ? stripe : h;
            seq_draw_rect(layer, x, y, w, h, UI_TEXT, radius);
            if (h - sh > 0) {
                seq_draw_rect(layer, x, y + sh, w, h - sh < radius ? h - sh : radius, color, 0);
                seq_draw_rect(layer, x, y + sh, w, h - sh, color, radius);
            }
        } else {
            seq_draw_rect(layer, x, y, w, h, color, radius);
        }
        /* TIE 显示线（Sloop Go 的 tie path 的简化）：多步音的音身下 1/5 处一条 2px 深色线，跨过第一个步之后
         * 下移 2px——第一段 [x+2, 步界)、其余 [步界, 右端内缩 3)。太矮 / 太窄的音不画。 */
        if (s_show_tie && n->len > 1 && w >= 8 && h >= 5) {
            int32_t yb = y + h * 8 / 10;
            int32_t ya;
            if (yb > y + h - 3) yb = y + h - 3;
            ya = yb - 2;
            if (ya < y + 1) ya = y + 1;
            lv_draw_rect_dsc_t dsc;
            lv_draw_rect_dsc_init(&dsc);
            dsc.base.layer = layer;
            dsc.bg_color = lv_color_hex(UI_BG);
            dsc.bg_opa = LV_OPA_50;
            const int32_t split = x + cw - 1; /* 第 2 步的左缘 = 第 1 步的右界 */
            lv_area_t a1 = {.x1 = x + 2, .y1 = ya, .x2 = split - 1, .y2 = ya + 1};
            lv_area_t a2 = {.x1 = split, .y1 = yb, .x2 = x + w - 3, .y2 = yb + 1};
            lv_draw_rect(layer, &dsc, &a1);
            lv_draw_rect(layer, &dsc, &a2);
        }
        /* 选中的音：2px UI_TEXT 描边（Sloop Go 换填充色 + 描边；这里只描边）；框选进行中 ⇒ 矩形碰到的音也描 */
        if (sel_get(n->pitch, n->start) || (s_drag.kind == ROLL_G_MARQUEE && roll_marquee_hits(n)))
            seq_draw_outline(layer, x, y, w, h, radius, UI_TEXT);
        if (rh >= SEQ_ROLL_GRIP_MIN_RH) {
            const int32_t gy = y + rh * 28 / 100 - 2;
            const int32_t gh = rh * 44 / 100;
            seq_draw_rect(layer, x + w - 6, gy, 3, gh, UI_BG, 0);
            if (n->len > 1) seq_draw_rect(layer, x + 3, gy, 3, gh, UI_BG, 0);
        }
    }
}

/* 框选矩形（Sloop Go 的 marquee 段的简化）：强调色 15% 底 + 2px 描边；两角是内容像素坐标（相对内容原点）*/
void page_seq_roll_draw_marquee(lv_layer_t *layer, int32_t cx0, int32_t cy0)
{
    if (s_drag.kind != ROLL_G_MARQUEE) return;
    const int32_t x0 = s_drag.mx0 < s_drag.mx1 ? s_drag.mx0 : s_drag.mx1;
    const int32_t y0 = s_drag.my0 < s_drag.my1 ? s_drag.my0 : s_drag.my1;
    const int32_t w = (s_drag.mx0 < s_drag.mx1 ? s_drag.mx1 - s_drag.mx0 : s_drag.mx0 - s_drag.mx1);
    const int32_t h = (s_drag.my0 < s_drag.my1 ? s_drag.my1 - s_drag.my0 : s_drag.my0 - s_drag.my1);
    if (w < 2 || h < 2) return;
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_color = lv_color_hex(UI_ACCENT);
    dsc.bg_opa = LV_OPA_20;
    dsc.border_color = lv_color_hex(UI_ACCENT);
    dsc.border_width = 2;
    dsc.border_opa = LV_OPA_COVER;
    lv_area_t a = {.x1 = cx0 + x0, .y1 = cy0 + y0, .x2 = cx0 + x0 + w - 1, .y2 = cy0 + y0 + h - 1};
    lv_draw_rect(layer, &dsc, &a);
}

/* 键盘音域括号（DI-53）：当前 25 个键盘可达音高（基音 + oct×12 … +24）的行，在键列右缘画一条强调色竖线，
 * 两端各一小段向左的横线；端行滚出视口时那一端的横线不画，竖线只画视口内的部分。 */
static void roll_draw_range(lv_layer_t *layer, const lv_area_t *v, int32_t cy0, int32_t rh, int8_t oct)
{
    const int32_t r_hi = SEQ_ROLL_MAX_PITCH - (int32_t)(INPUT_BASE_NOTE + INPUT_NOTE_SPAN) - (int32_t)oct * 12;
    const int32_t r_lo = r_hi + (int32_t)INPUT_NOTE_SPAN;
    const int32_t y_top = cy0 + r_hi * rh, y_bot = cy0 + (r_lo + 1) * rh;
    const int32_t vy0 = v->y1 + SEQ_HDR_H, vy1 = v->y2 + 1;
    if (y_bot <= vy0 || y_top >= vy1) return;
    const int32_t x = v->x1 + SEQ_LANE_W - SEQ_ROLL_RANGE_GAP - SEQ_ROLL_RANGE_W;
    const int32_t y0 = y_top > vy0 ? y_top : vy0;
    const int32_t y1 = y_bot < vy1 ? y_bot : vy1;
    seq_draw_rect(layer, x, y0, SEQ_ROLL_RANGE_W, y1 - y0, UI_ACCENT, 0);
    if (y_top >= vy0) seq_draw_rect(layer, x + SEQ_ROLL_RANGE_W - SEQ_ROLL_RANGE_CAP, cy0 + r_hi * rh + rh / 2 - 1,
                                    SEQ_ROLL_RANGE_CAP, 2, UI_ACCENT, 0);
    if (y_bot <= vy1) seq_draw_rect(layer, x + SEQ_ROLL_RANGE_W - SEQ_ROLL_RANGE_CAP, cy0 + r_lo * rh + rh / 2 - 1,
                                    SEQ_ROLL_RANGE_CAP, 2, UI_ACCENT, 0);
}

/* 粘性键列（视口最左 SEQ_LANE_W，不透明盖住滚到底下的内容）：卷帘 = 行底 + 行线与主体同色、C 行音名
 * （MIDI 60 = C4，ValueFormat.kt noteName）+ 键盘音域括号（oct = 当前键盘八度）；鼓轨 = 页面底
 * （lane 名由上层的 s_names 画）。角格最后画，盖住半截在表头下的行。 */
void page_seq_roll_draw_keys(lv_layer_t *layer, const lv_area_t *v, int32_t cy0, int32_t rh, int32_t r0, int32_t r1,
                             bool drum, int8_t oct)
{
    static const char *const k_note_name[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

    if (!drum) {
        for (int32_t r = r0; r <= r1; r++) {
            const int32_t y = cy0 + r * rh;
            const uint8_t note = (uint8_t)(SEQ_ROLL_MAX_PITCH - r);
            const bool c = note % 12u == 0u;
            seq_draw_rect(layer, v->x1, y, SEQ_LANE_W, rh, roll_black_key(note) ? UI_BG : UI_PANEL, 0);
            seq_draw_rect(layer, v->x1, y + rh - 1, SEQ_LANE_W, 1, c ? UI_TEXT_DIM : UI_PANEL_HI, 0);
            if (c && rh >= SEQ_ROLL_LABEL_MIN_RH) {
                char label[8];
                snprintf(label, sizeof(label), "%s%d", k_note_name[note % 12u], (int)(note / 12u) - 1);
                seq_draw_text(layer, &jbmono_14, v->x1 + 6, y, SEQ_LANE_W - 8, rh, UI_TEXT,
                              LV_TEXT_ALIGN_LEFT, label);
            }
        }
        /* 键列右缘的分隔线 */
        seq_draw_rect(layer, v->x1 + SEQ_LANE_W - 1, v->y1 + SEQ_HDR_H, 1, v->y2 - (v->y1 + SEQ_HDR_H) + 1, UI_TEXT_DIM, 0);
        roll_draw_range(layer, v, cy0, rh, oct);
    } else {
        seq_draw_rect(layer, v->x1, v->y1, SEQ_LANE_W, v->y2 - v->y1 + 1, UI_BG, 0);
    }
    seq_draw_rect(layer, v->x1, v->y1, SEQ_LANE_W, SEQ_HDR_H, drum ? UI_BG : UI_PANEL, 0);
}

/* ---- 命中 / FIT -------------------------------------------------------------------------------------- */
seq_roll_hit_kind_t page_seq_roll_hit(int32_t x, int32_t y, int32_t cols, seq_roll_hit_t *out)
{
    seq_roll_hit_t h = {.step = 0, .pitch = 0, .len = 0, .edge = 0};
    seq_roll_hit_kind_t kind = SEQ_ROLL_HIT_NONE;

    /* 行号含容器当前的竖滚量（与 grid_draw 加上的滚量是同一对数）*/
    const int32_t body = y - (SEQ_VIEW_Y + SEQ_HDR_H);
    if (x < SEQ_VIEW_X) {
        const int32_t row = (body + lv_obj_get_scroll_y(page_seq_scroll_obj())) / page_seq_roll_rh();
        if (body >= 0 && row < SEQ_ROLL_ROWS) {
            kind = SEQ_ROLL_HIT_KEYS;
            h.pitch = (uint8_t)(SEQ_ROLL_MAX_PITCH - row);
        }
    } else if (page_seq_scroll_obj() != NULL && y >= SEQ_VIEW_Y) {
        const int32_t sx = lv_obj_get_scroll_x(page_seq_scroll_obj());
        const int32_t col = (x - SEQ_VIEW_X + sx) / seq_fit_cw();
        if (col >= 0 && col < cols) {
            const int32_t row = (body + lv_obj_get_scroll_y(page_seq_scroll_obj())) / page_seq_roll_rh();
            if (row >= 0 && row < SEQ_ROLL_ROWS) {
                h.step = (uint8_t)col;
                h.pitch = (uint8_t)(SEQ_ROLL_MAX_PITCH - row);
                kind = SEQ_ROLL_HIT_CELL;
                const int32_t i = seq_notes_find(&s_notes, h.step, h.pitch);
                if (i >= 0) {
                    const seq_note_t *n = &s_notes.n[i];
                    const int32_t cw = seq_fit_cw();
                    const int32_t zone = cw * 4 / 10 > SEQ_EDGE_ZONE_MAX ? SEQ_EDGE_ZONE_MAX : cw * 4 / 10;
                    const int32_t left = SEQ_VIEW_X + (int32_t)n->start * cw; /* 音符两端（未滚的内容坐标）*/
                    const int32_t px = x + sx;                                 /* 按下点（同一坐标系）*/
                    kind = SEQ_ROLL_HIT_NOTE;
                    h.step = n->start;
                    h.len = n->len;
                    h.edge = n->len > 1 && px <= left + zone ? -1 : px >= left + (int32_t)n->len * cw - zone ? 1 : 0;
                }
            }
        }
    }
    *out = h;
    return kind;
}

void page_seq_roll_fit(bool valid, int32_t *sx, int32_t *sy)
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

#define SEQ_ROLL_ERR_NO_ROOM 0xFDu /* roll_apply 的 op 拒绝（页内结果码：提示 NO ROOM IN NOTE TABLE；不与 SEQ_STATUS_FULL 混用）*/

/* ---- 提示 -------------------------------------------------------------------------------------------- */
/* `STEP n <音名> ADD|DEL`：n 0 起；音名与键列的 C 行同源（MIDI 60 = C4）*/
static const char *roll_note_name(uint8_t pitch, char buf[6])
{
    static const char *const k_name[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    snprintf(buf, 6, "%s%d", k_name[pitch % 12u], (int)(pitch / 12u) - 1); /* C−1..G9（八度号带符号）*/
    return buf;
}

void page_seq_roll_hint_cursor(uint8_t step)
{
    char text[SEQ_ROLL_TEXT_LEN], name[6];
    snprintf(text, sizeof(text), "STEP %u %s", (unsigned)step + 1u, roll_note_name(s_pitch, name));
    page_seq_hint(text, 0);
}

/* 编辑结果 ⇒ 提示：成功 = 该步的音名 + ADD / DEL；MAX 4 / 不可用 / 冻结 / 停走带 / 执行端拒绝（屏幕同源）*/
static void roll_hint_result(uint8_t err, uint8_t step, uint8_t pitch, bool add)
{
    char text[SEQ_ROLL_TEXT_LEN], name[6];
    switch (err) {
    case 0:
        snprintf(text, sizeof(text), "STEP %u %s %s", (unsigned)step + 1u, roll_note_name(pitch, name), add ? "ADD" : "DEL");
        page_seq_hint(text, 0);
        return;
    case SLOOP_SEQ_ERR_MAX4: page_seq_hint("MAX 4 NOTES PER STEP", 1); return;
    case SLOOP_SEQ_ERR_REJECTED: page_seq_hint_reject("STEP EDIT"); return;
    case SLOOP_SEQ_ERR_UNAVAILABLE: page_seq_hint("STEP NOT AVAILABLE", 1); return;
    case SEQ_STATUS_FROZEN: page_seq_hint("FROZEN", 1); return;
    case SEQ_STATUS_BLOCKED: page_seq_hint("STOP FIRST", 1); return;
    case SEQ_ROLL_ERR_NO_ROOM: page_seq_hint("NO ROOM IN NOTE TABLE", 1); return;
    default: page_seq_hint("SEQ ERROR", 1); return;
    }
}

/* 编辑结果 ⇒ 提示的对外包装（步编辑对话框的加 / 删音与卷帘点按同一套文案）*/
void page_seq_roll_hint_note(uint8_t err, uint8_t step, uint8_t pitch, bool added)
{
    roll_hint_result(err, step, pitch, added);
}

/* ---- 写路径 ------------------------------------------------------------------------------------------ */
/* sloop_ui_step_t（合成的 10 字节布局）⇒ sloop_step_t 的整步载荷：只带 n / note / time / flags / vel / lvl / rat。 */
static sloop_step_batch_t roll_batch_entry(uint8_t idx, const sloop_ui_step_t *s)
{
    sloop_step_batch_t e = {.idx = idx};
    e.step.n = s->synth.n;
    memcpy(e.step.note, s->synth.note, sizeof e.step.note);
    e.step.vel = s->synth.vel;
    e.step.time = s->synth.time;
    e.step.flags = s->synth.flags;
    e.step.lvl = s->synth.lvl;
    e.step.rat = s->synth.rat;
    return e;
}

/* 把音符表编回整轨步并提交：ws->steps = 写前整轨（plen = 它的 LEN），变化步按 idx 升序打包成一条 CMD_STEP_WRITE。
 * ws->out = 编码后的整轨步。返回结果码（0 / SLOOP_SEQ_ERR_* / app_seq_status_t）。*/
static uint8_t roll_commit(uint8_t track, uint8_t plen, const seq_notes_t *ns, roll_ws_t *ws)
{
    uint64_t changed = 0;
    const int n = seq_notes_encode(ws->steps, plen, ns, ws->out, &changed);

    if (n == SEQ_NOTES_ERR_MAX4) return SLOOP_SEQ_ERR_MAX4;
    if (n == 0) return 0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < SLOOP_UI_NSTEP && count < (uint32_t)n; i++) {
        if ((changed & (1ull << i)) == 0u) continue;
        ws->batch[count++] = roll_batch_entry((uint8_t)i, &ws->out[i]);
    }
    const edit_cmd_t cmd = {.type = CMD_STEP_WRITE, .a = track, .n = count, .p = ws->batch};
    if (!state_apply(&cmd)) return SLOOP_SEQ_ERR_REJECTED;
    const uint8_t status = state_read_seq_status();
    return status == SEQ_STATUS_OK ? 0u : status;
}

/* 现读整轨 → 解码。步数据不可读（COMPANION 初载中 / 快照不可用 / LEN 0）/ 鼓轨 ⇒ false */
static bool roll_load(roll_ws_t *ws, uint8_t *track, uint8_t *plen)
{
    *track = sloop_ui_selected_track();
    *plen = sloop_ui_seq_len(*track);
    if (*track >= SEQ_DRUM || *plen == 0u || !sloop_ui_steps(*track, ws->steps)) return false;
    seq_notes_decode(ws->steps, *plen, &ws->ns);
    return true;
}

/* 在 (step, pitch) 上 toggle：命中 ⇒ 删整音（len_hit = 它的长度）；否则加 (step, pitch, len)。added = 写前是否
 * 是加音。返回结果码。 */
static uint8_t roll_toggle(roll_ws_t *ws, uint8_t step, uint8_t pitch, uint8_t len, bool *added, uint8_t *len_hit)
{
    uint8_t track, plen;

    *added = true;
    if (!roll_load(ws, &track, &plen)) return SLOOP_SEQ_ERR_UNAVAILABLE;
    const int i = seq_notes_find(&ws->ns, step, pitch);
    if (i >= 0) {
        *added = false;
        *len_hit = ws->ns.n[i].len;
    }
    if (!seq_notes_toggle(&ws->ns, step, pitch, len, plen)) return SEQ_STATUS_FULL; /* 音符表满（256）*/
    return roll_commit(track, plen, &ws->ns, ws);
}

/* 点按的唯一实现（LVGL 上下文；触摸 CLICKED 与 console TAP 共用）。契约见头文件。 */
uint8_t page_seq_roll_tap(bool on_note, uint8_t step, uint8_t pitch, int8_t edge, sloop_tap_result_t *out)
{
    uint8_t err = 0, op = SEQ_ROLL_OP_NONE;

    if (out != NULL) *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SEQ_ROLL, .a = pitch, .b = step, .d = edge};

    /* 光标落到点按处（选择态也一样）*/
    s_pitch = pitch;
    s_pitch_set = true;

    if (s_sel_mode) {
        if (on_note) {
            const bool was = sel_get(pitch, step);
            sel_put(pitch, step, !was);
            op = was ? SEQ_ROLL_OP_DESELECT : SEQ_ROLL_OP_SELECT;
        } else {
            memset(s_sel, 0, sizeof s_sel);
            s_sel_count = 0;
            op = SEQ_ROLL_OP_CLEAR;
        }
        s_rev++;
    } else {
        bool added = true;
        uint8_t len_hit = 0;
        /* 点在音符上（任意缘）⇒ ♪ 记住它的长度（Sloop Go：lastLen = h.len）*/
        err = roll_toggle(&s_ws_ui, step, pitch, s_new_len, &added, &len_hit);
        if (err == 0u) {
            if (!added) s_new_len = len_hit;
            page_seq_roll_refresh(&s_ws_ui.out[0], sloop_ui_seq_len(sloop_ui_selected_track()));
            op = added ? SEQ_ROLL_OP_ADD : SEQ_ROLL_OP_REMOVE;
        }
        roll_hint_result(err, step, pitch, added);
    }
    if (out != NULL) {
        out->v = (int16_t)op;
        out->sel = s_sel_count;
        out->err = err;
    }
    return err;
}

/* 选中音的 key 表（表里实际存在的选中音，按表序）；返回条数 */
static uint16_t roll_keys_of(const seq_notes_t *ns, uint16_t *keys)
{
    uint16_t n = 0;
    for (uint16_t i = 0; i < ns->count && i < SEQ_NOTE_MAX; i++) {
        if (sel_get(ns->n[i].pitch, ns->n[i].start) && n < SEQ_NOTE_MAX) keys[n++] = SEQ_NOTE_KEY(ns->n[i].pitch, ns->n[i].start);
    }
    return n;
}

/* 选中音在表里的下标记进 mark（变换前）*/
static void roll_sel_mark(const seq_notes_t *ns, bool *mark)
{
    memset(mark, 0, SEQ_NOTE_MAX);
    for (uint16_t i = 0; i < ns->count && i < SEQ_NOTE_MAX; i++) {
        mark[i] = sel_get(ns->n[i].pitch, ns->n[i].start);
    }
}

/* 原位变换（place 不拷贝 / quantize / transpose：下标不变）或拷贝（副本接在表尾、按选中下标序）之后：选择跟着
 * 音走——同一下标（拷贝 = base + 第几个选中）的新 (音高, 起点) 重建位图。 */
static void roll_sel_follow(const seq_notes_t *ns, const bool *mark, uint16_t base)
{
    uint16_t k = 0, count = 0;

    memset(s_sel, 0, sizeof s_sel);
    for (uint16_t i = 0; i < ns->count && i < SEQ_NOTE_MAX; i++) {
        if (!mark[i]) continue;
        const uint16_t idx = base != 0u ? (uint16_t)(base + k++) : i;
        if (idx >= ns->count || idx >= SEQ_NOTE_MAX) break;
        const seq_note_t *n = &ns->n[idx];
        if (n->pitch >= SEQ_ROLL_ROWS || n->start >= SLOOP_UI_NSTEP) continue;
        const uint8_t m = (uint8_t)(1u << (n->start & 7u));
        if ((s_sel[n->pitch][n->start >> 3] & m) == 0u) count++;
        s_sel[n->pitch][n->start >> 3] |= m;
    }
    if (count != s_sel_count) {
        s_sel_count = count;
        s_rev++;
    }
}

/* ---- 整表变换的提交仪式（Q 的量化 / ±12 / 拖动松手共用）-------------------------------------------------- */
/* op 对现读整轨的音符表做**原位**变换（拷贝的副本接在表尾：op 先把 s_follow_base 设成变换前的表长，其余留 0）；
 * 返回 false = 请求被拒（表满等），什么都不改。流程：现读整轨 → 记选中音下标 → 变换 → 与变换前（s_cmp）逐条比较，
 * 有变化才提交一条整步写 → 选择跟着音走 → 就地刷新。*moved = 变化条数（空操作 = 0，不写步）。
 * 返回结果码（0 成功含空操作 / SEQ_ROLL_ERR_NO_ROOM = op 拒绝 / SLOOP_SEQ_ERR_* / app_seq_status_t）。 */
typedef bool (*roll_op_t)(seq_notes_t *ns, uint8_t plen);
static EXT_RAM_BSS_ATTR uint16_t s_follow_base;
static EXT_RAM_BSS_ATTR int8_t s_op_semis;
static EXT_RAM_BSS_ATTR struct { int32_t start, pitch, len; } s_tgt; /* 单音拖动的落点 */

static uint8_t roll_apply(roll_op_t op, uint16_t *moved)
{
    roll_ws_t *const ws = &s_ws_ui;
    uint8_t track, plen;

    *moved = 0;
    if (!roll_load(ws, &track, &plen)) return SLOOP_SEQ_ERR_UNAVAILABLE;
    roll_sel_mark(&ws->ns, s_sel_mark);
    s_cmp = ws->ns;
    s_follow_base = 0;
    if (!op(&ws->ns, plen)) return SEQ_ROLL_ERR_NO_ROOM; /* op 拒绝（不是状态层的 SEQ_STATUS_FULL）*/
    const uint16_t base = s_follow_base; /* op（拷贝）刚设的变换前表长：选择跟到表尾的副本上 */
    for (uint16_t i = 0; i < ws->ns.count && i < SEQ_NOTE_MAX; i++) {
        const seq_note_t *a = &ws->ns.n[i], *b = &s_cmp.n[i];
        if (i >= s_cmp.count || a->start != b->start || a->pitch != b->pitch || a->len != b->len) (*moved)++;
    }
    if (*moved == 0u) return 0u;
    const uint8_t err = roll_commit(track, plen, &ws->ns, ws);
    if (err != 0u) return err;
    roll_sel_follow(&ws->ns, s_sel_mark, base);
    page_seq_roll_refresh(ws->out, plen);
    return 0u;
}

static bool roll_op_quantize(seq_notes_t *ns, uint8_t plen)
{
    return seq_notes_quantize(ns, s_ws_ui.keys, roll_keys_of(ns, s_ws_ui.keys), s_quant, plen);
}

static bool roll_op_transpose(seq_notes_t *ns, uint8_t plen)
{
    return seq_notes_transpose(ns, s_ws_ui.keys, roll_keys_of(ns, s_ws_ui.keys), s_op_semis, plen);
}

/* Q 施加（循环到非 0 档的那一下）：选中音的起点取最近格；没有选择 ⇒ 全轨。返回结果码；提示由这里发 */
static uint8_t roll_quantize(void)
{
    uint16_t moved;
    const uint8_t err = roll_apply(roll_op_quantize, &moved);

    if (err != 0u) {
        if (err == SLOOP_SEQ_ERR_UNAVAILABLE) page_seq_hint("STEP NOT AVAILABLE", 1);
        else roll_hint_result(err, 0, 0, false);
        return err;
    }
    char text[SEQ_ROLL_TEXT_LEN];
    if (moved == 0u) snprintf(text, sizeof(text), "QUANT %u", (unsigned)s_quant);
    else snprintf(text, sizeof(text), "QUANT %u: %u MOVED", (unsigned)s_quant, (unsigned)moved);
    page_seq_hint(text, 0);
    return 0u;
}

uint8_t page_seq_roll_transpose(int8_t semis, sloop_tap_result_t *out)
{
    char text[SEQ_ROLL_TEXT_LEN];

    if (out != NULL) out->b = 0;
    if (s_sel_count == 0u && sloop_ui_companion() && !sloop_ui_seq_late()) {
        /* 没有选择的 COMPANION-Now：图案级移调（执行端展开成每半音一条 LIVE op 8 = 整个八度）*/
        const edit_cmd_t cmd = {.type = CMD_PATTERN, .a = sloop_ui_selected_track(), .b = SEQ_PATTERN_TRANSPOSE,
                                .v = (uint16_t)(int16_t)semis};
        if (!state_apply(&cmd)) {
            page_seq_hint("TRANSPOSE: NOT SENT", 1);
            return SEQ_BAR_REJECTED;
        }
        const uint8_t status = state_read_seq_status();
        if (status != SEQ_STATUS_OK) {
            roll_hint_result(status, 0, 0, false);
            return status;
        }
        snprintf(text, sizeof(text), "TRANSPOSE %s%d", semis > 0 ? "+" : "", (int)semis);
        page_seq_hint(text, 0);
        return SEQ_BAR_OK;
    }
    /* 有选择（两模式）/ Store 的全轨 / LOCAL 的全轨：音符表移调，一条整步写（Store 下进草稿）。LOCAL 不走
     * CMD_PATTERN：本地引擎的 TRANSPOSE 一次只动一个半音（上游 pattern_transpose 只取 arg 的符号）。*/
    uint16_t moved;
    s_op_semis = semis;
    const uint8_t err = roll_apply(roll_op_transpose, &moved);
    if (err != 0u) {
        roll_hint_result(err, 0, 0, false);
        return err;
    }
    snprintf(text, sizeof(text), "TRANSPOSE %s%d: %u NOTE%s", semis > 0 ? "+" : "", (int)semis, (unsigned)moved,
             moved == 1u ? "" : "S");
    page_seq_hint(text, 0);
    if (out != NULL) out->b = (uint8_t)(moved > 255u ? 255u : moved);
    return SEQ_BAR_OK;
}

/* DEL：删全部选中的音（一条整步写）。没有选择 ⇒ 禁用态。 */
static uint8_t roll_delete(sloop_tap_result_t *out)
{
    roll_ws_t *const ws = &s_ws_ui;
    uint8_t track, plen, err;
    uint16_t nkeys = 0;

    if (s_sel_count == 0u) {
        page_seq_hint("NOTHING SELECTED", 1);
        return SEQ_BAR_DISABLED;
    }
    if (!roll_load(ws, &track, &plen)) {
        err = SLOOP_SEQ_ERR_UNAVAILABLE;
    } else {
        for (uint16_t i = 0; i < ws->ns.count && i < SEQ_NOTE_MAX && nkeys < SEQ_NOTE_MAX; i++) {
            if (sel_get(ws->ns.n[i].pitch, ws->ns.n[i].start)) ws->keys[nkeys++] = SEQ_NOTE_KEY(ws->ns.n[i].pitch, ws->ns.n[i].start);
        }
        (void)seq_notes_delete(&ws->ns, ws->keys, nkeys);
        err = roll_commit(track, plen, &ws->ns, ws);
        if (err == 0u) page_seq_roll_refresh(ws->out, plen);
    }
    if (err == 0u) {
        char text[SEQ_ROLL_TEXT_LEN];
        snprintf(text, sizeof(text), "DELETED %u NOTE%s", (unsigned)nkeys, nkeys == 1u ? "" : "S");
        page_seq_hint(text, 0);
        if (out != NULL) out->b = (uint8_t)nkeys;
    } else {
        roll_hint_result(err, 0, 0, false); /* 只删不加 ⇒ 不会有 MAX 4 */
        if (out != NULL) out->b = 0;
    }
    return err == 0u ? SEQ_BAR_OK : err == SLOOP_SEQ_ERR_REJECTED ? SEQ_BAR_REJECTED : err;
}

/* ---- 拖动手势（5D-1b Task 6b；Sloop Go SequencerScreen.kt:1096-1268 的 roll handler）--------------------- */
/* 状态机见 page_seq_roll.h。预览与提交用同一个纯表操作：预览表 s_prev = 音符表 + 对抓取音 / 选中音的结果，
 * 松手对现读的整轨做同一件事再 roll_commit——预览即落点（中途数据变了由 refresh 作废手势）。 */

bool page_seq_roll_sel_mode(void)
{
    return s_sel_mode != 0u;
}

bool page_seq_roll_gesture_active(void)
{
    return s_drag.kind != ROLL_G_NONE;
}

void page_seq_roll_gesture_cancel(void)
{
    const bool on = s_prev_on || s_drag.kind != ROLL_G_NONE;

    s_drag.kind = ROLL_G_NONE;
    s_prev_on = false;
    s_latch = false;
    if (on) s_rev++;
}

void page_seq_roll_latch(bool on)
{
    s_latch = on;
}

void page_seq_roll_gesture_press(int32_t x, int32_t y, uint8_t hit_kind, uint8_t step, uint8_t pitch, int8_t edge)
{
    const bool had = s_prev_on || s_drag.kind != ROLL_G_NONE;

    s_drag.kind = ROLL_G_NONE;
    s_prev_on = false;
    s_drag.press_kind = hit_kind;
    s_drag.step = step;
    s_drag.pitch = pitch;
    s_drag.edge = edge;
    s_drag.px = x;
    s_drag.py = y;
    s_drag.x = x;
    s_drag.y = y;
    roll_pos(x, y, &s_drag.grab_col, &s_drag.grab_row);
    if (had) s_rev++;
}

static void roll_content_px(int32_t x, int32_t y, int32_t *px, int32_t *py)
{
    lv_obj_t *sc = page_seq_scroll_obj();
    const int32_t sx = sc != NULL ? lv_obj_get_scroll_x(sc) : 0;
    const int32_t sy = sc != NULL ? lv_obj_get_scroll_y(sc) : 0;
    *px = x - SEQ_VIEW_X + sx;
    *py = y - (SEQ_VIEW_Y + SEQ_HDR_H) + sy;
}

/* 起手：抓取点 = 按下点（MOVE / RESIZE / START / GROUP）；框选的第一个角 = 按下点 */
static void roll_drag_begin(roll_g_kind_t kind)
{
    int32_t col, row;

    s_drag.kind = (uint8_t)kind;
    s_drag.copy = 0u;
    if (kind == ROLL_G_MARQUEE) {
        roll_content_px(s_drag.px, s_drag.py, &s_drag.mx0, &s_drag.my0);
        s_drag.mx1 = s_drag.mx0;
        s_drag.my1 = s_drag.my0;
    } else {
        const int i = seq_notes_find(&s_notes, s_drag.step, s_drag.pitch);
        s_drag.len = i >= 0 ? s_notes.n[i].len : 1u;
        s_drag.plen = sloop_ui_seq_len(sloop_ui_selected_track());
        roll_pos(s_drag.px, s_drag.py, &col, &row); /* 抓取点 = 按下点（不是越阈时的手指位置）*/
        s_drag.grab_col = col;
        s_drag.grab_row = row;
    }
}

/* 单音手势的落点（抓取音的起点 / 音高 / 长度；钳位与 seq_notes_place / set_length / toggle 的加音一致）*/
static void roll_drag_targets(const seq_notes_t *ns)
{
    int32_t col, row;
    int32_t *const start = &s_tgt.start, *const pitch = &s_tgt.pitch, *const len = &s_tgt.len;

    roll_pos(s_drag.x, s_drag.y, &col, &row);
    const int i = seq_notes_find(ns, s_drag.step, s_drag.pitch);
    *start = s_drag.step;
    *pitch = s_drag.pitch;
    *len = i >= 0 ? ns->n[i].len : (int32_t)s_drag.len;
    if (i < 0) return;
    if (s_drag.kind == ROLL_G_MOVE) {
        *start += col - s_drag.grab_col;
        if (*start < 0) *start = 0;
        if (*start > s_drag.plen - *len) *start = s_drag.plen - *len;
        *pitch = row < 0 ? SEQ_ROLL_MAX_PITCH : row > SEQ_ROLL_MAX_PITCH ? 0 : SEQ_ROLL_MAX_PITCH - row;
    } else if (s_drag.kind == ROLL_G_RESIZE) {
        int32_t end = s_drag.step + *len - 1 + col - s_drag.grab_col;
        if (end < s_drag.step) end = s_drag.step;
        if (end > s_drag.plen - 1) end = s_drag.plen - 1;
        *len = end - s_drag.step + 1;
    } else { /* START：起点改、终点不变 */
        *start += col - s_drag.grab_col;
        if (*start < 0) *start = 0;
        if (*start > s_drag.step + *len - 1) *start = s_drag.step + *len - 1;
    }
}

/* GROUP 的位移：抓取点到手指的列 / 行差（行向下 = 音高降），钳进 int8_t；钳位其余交给 seq_notes_place */
static void roll_group_delta(int8_t *dstep, int8_t *dpitch)
{
    int32_t col, row;

    roll_pos(s_drag.x, s_drag.y, &col, &row);
    *dstep = (int8_t)(col - s_drag.grab_col < -64 ? -64 : col - s_drag.grab_col > 64 ? 64 : col - s_drag.grab_col);
    *dpitch = (int8_t)(row - s_drag.grab_row < -64 ? 64 : row - s_drag.grab_row > 64 ? -64 : s_drag.grab_row - row);
}

/* 更新预览表（每个 PRESSING）*/
static void roll_drag_update(void)
{
    s_prev = s_notes;
    if (s_drag.kind == ROLL_G_MARQUEE) {
        roll_content_px(s_drag.x, s_drag.y, &s_drag.mx1, &s_drag.my1);
    } else if (seq_notes_find(&s_prev, s_drag.step, s_drag.pitch) >= 0) {
        if (s_drag.kind == ROLL_G_GROUP) {
            int8_t ds, dp;
            const uint16_t nkeys = roll_keys_of(&s_prev, s_prev_keys);
            roll_group_delta(&ds, &dp);
            (void)seq_notes_place(&s_prev, s_prev_keys, nkeys, ds, dp, s_drag.copy != 0u, s_drag.plen);
        } else {
            roll_drag_targets(&s_prev);
            const int32_t start = s_tgt.start, pitch = s_tgt.pitch, len = s_tgt.len;
            if (s_drag.kind == ROLL_G_RESIZE) { /* 与 seq_notes_set_length 同：这一步上响的每个音 */
                for (uint16_t i = 0; i < s_prev.count; i++) {
                    if (s_drag.step >= s_prev.n[i].start && s_drag.step < s_prev.n[i].start + s_prev.n[i].len) s_prev.n[i].len = (uint8_t)len;
                }
            } else {
                const int i = seq_notes_find(&s_prev, s_drag.step, s_drag.pitch);
                s_prev.n[i].start = (uint8_t)start;
                s_prev.n[i].pitch = (uint8_t)pitch;
            }
        }
        s_prev_on = true;
    }
    s_rev++;
}

bool page_seq_roll_gesture_move(int32_t x, int32_t y, bool moved)
{
    s_drag.x = x;
    s_drag.y = y;
    if (s_drag.kind != ROLL_G_NONE) {
        roll_drag_update();
        return true;
    }
    if (!moved || s_drag.press_kind == SEQ_ROLL_PRESS_NONE || page_seq_scroll_obj() == NULL) return false;
    const int i = seq_notes_find(&s_notes, s_drag.step, s_drag.pitch);
    if (s_drag.press_kind == SEQ_ROLL_PRESS_CELL) {
        if (!s_sel_mode) return false; /* 非选择态的空格：拖动归容器滚动；框选要长按 */
        roll_drag_begin(ROLL_G_MARQUEE);
    } else if (i < 0) {
        return false; /* 按下之后这个音没了 */
    } else if (s_sel_mode) {
        if (!sel_get(s_drag.pitch, s_drag.step)) { /* 未选中的音：先加入选择再群移（位图的 key = 音高 × 起点步）*/
            sel_put(s_drag.pitch, s_drag.step, true);
            s_rev++;
        }
        roll_drag_begin(ROLL_G_GROUP);
    } else if (s_drag.edge == 0) {
        roll_drag_begin(ROLL_G_MOVE);
    } else if (s_drag.edge > 0) {
        roll_drag_begin(ROLL_G_RESIZE);
    } else if (s_notes.n[i].len > 1) {
        roll_drag_begin(ROLL_G_START);
    } else {
        return false;
    }
    roll_drag_update();
    return true;
}

bool page_seq_roll_gesture_long(void)
{
    if (s_drag.kind != ROLL_G_NONE || s_drag.press_kind == SEQ_ROLL_PRESS_NONE || page_seq_scroll_obj() == NULL) {
        return false;
    }
    if (s_drag.press_kind == SEQ_ROLL_PRESS_CELL) {
        roll_drag_begin(ROLL_G_MARQUEE); /* 长按空格：立即框选 */
    } else if (s_sel_mode && seq_notes_find(&s_notes, s_drag.step, s_drag.pitch) >= 0) {
        /* 长按音符（选择态）：带着选择拷贝拖；抓的不是选中的音 ⇒ 选择先换成它（Sloop Go 同）*/
        if (!sel_get(s_drag.pitch, s_drag.step)) {
            memset(s_sel, 0, sizeof s_sel);
            s_sel_count = 0;
            sel_put(s_drag.pitch, s_drag.step, true);
        }
        roll_drag_begin(ROLL_G_GROUP);
        s_drag.copy = 1u;
    } else {
        return false; /* 非选择态长按音符：不起手（松手也不算点击）*/
    }
    roll_drag_update();
    return true;
}

static bool roll_op_group(seq_notes_t *ns, uint8_t plen)
{
    int8_t ds, dp;

    roll_group_delta(&ds, &dp);
    if (s_drag.copy != 0u) s_follow_base = ns->count; /* 副本接在表尾：选择跟到副本上 */
    return seq_notes_place(ns, s_ws_ui.keys, roll_keys_of(ns, s_ws_ui.keys), ds, dp, s_drag.copy != 0u, plen);
}

static bool roll_op_move(seq_notes_t *ns, uint8_t plen)
{
    const uint16_t key = SEQ_NOTE_KEY(s_drag.pitch, s_drag.step);

    roll_drag_targets(ns);
    if (s_tgt.start == s_drag.step && s_tgt.pitch == s_drag.pitch) return true;
    return seq_notes_place(ns, &key, 1, (int8_t)(s_tgt.start - s_drag.step), (int8_t)(s_tgt.pitch - s_drag.pitch), false,
                           plen);
}

static bool roll_op_resize(seq_notes_t *ns, uint8_t plen)
{
    roll_drag_targets(ns);
    return s_tgt.len == s_drag.len ? true : seq_notes_set_length(ns, s_drag.step, (uint8_t)s_tgt.len, plen);
}

static bool roll_op_start(seq_notes_t *ns, uint8_t plen)
{
    roll_drag_targets(ns);
    if (s_tgt.start == s_drag.step) return true;
    (void)seq_notes_toggle(ns, s_drag.step, s_drag.pitch, s_drag.len, plen);
    return seq_notes_toggle(ns, (uint8_t)s_tgt.start, s_drag.pitch, s_drag.len, plen);
}

/* 松手提交（Sloop Go release）：按手势种类对现读的整轨做与预览同一个纯表操作，一条整步写 */
static void roll_drag_commit(void)
{
    roll_ws_t *const ws = &s_ws_ui;
    const roll_g_kind_t kind = (roll_g_kind_t)s_drag.kind;
    if (kind == ROLL_G_MARQUEE) {
        uint16_t n = 0;
        for (uint16_t i = 0; i < s_notes.count && i < SEQ_NOTE_MAX; i++) { /* 矩形碰到的音 = 新选择（替换）*/
            if (roll_marquee_hits(&s_notes.n[i])) ws->keys[n++] = SEQ_NOTE_KEY(s_notes.n[i].pitch, s_notes.n[i].start);
        }
        memset(s_sel, 0, sizeof s_sel);
        s_sel_count = 0;
        for (uint16_t i = 0; i < n; i++) {
            const uint8_t pitch = (uint8_t)(ws->keys[i] >> 6), start = (uint8_t)(ws->keys[i] & 0x3Fu);
            sel_put(pitch, start, true);
        }
        s_rev++;
        char text[SEQ_ROLL_TEXT_LEN];
        snprintf(text, sizeof(text), "SELECTED %u NOTE%s", (unsigned)n, n == 1u ? "" : "S");
        page_seq_hint(text, 0);
        return;
    }

    if (kind == ROLL_G_GROUP && s_drag.copy != 0u) { /* 零位移的拷贝拖：什么都不做（不复制、不提示）*/
        int8_t ds, dp;
        roll_group_delta(&ds, &dp);
        if (ds == 0 && dp == 0) return;
    }
    const roll_op_t op = kind == ROLL_G_GROUP ? roll_op_group
                        : kind == ROLL_G_MOVE ? roll_op_move
                        : kind == ROLL_G_RESIZE ? roll_op_resize : roll_op_start;
    uint16_t moved;
    const uint8_t err = roll_apply(op, &moved);
    if (err == SEQ_ROLL_ERR_NO_ROOM) { /* op 自己拒绝（拷贝放不进 256 条的音符表等）：与状态层的 NO_MEM 分开 */
        page_seq_hint("NO ROOM IN NOTE TABLE", 1);
        return;
    }
    if (err != 0u) {
        roll_hint_result(err, 0, 0, false);
        return;
    }
    if (kind == ROLL_G_GROUP) {
        char text[SEQ_ROLL_TEXT_LEN];
        snprintf(text, sizeof(text), "%s %u NOTE%s", s_drag.copy != 0u ? "COPIED" : "MOVED", (unsigned)moved,
                 moved == 1u ? "" : "S");
        page_seq_hint(text, 0);
    } else if (kind == ROLL_G_RESIZE) {
        if (moved == 0u) return;
        s_new_len = (uint8_t)s_tgt.len; /* ♪ 记住拉出来的长度（与点音符删音同规矩）*/
        char text[SEQ_ROLL_TEXT_LEN];
        snprintf(text, sizeof(text), "LEN %u", (unsigned)s_tgt.len);
        page_seq_hint(text, 0);
    } else {
        if (kind == ROLL_G_MOVE && moved != 0u) { /* 键盘音高光标跟着落点（与点按落光标同规矩）*/
            s_pitch = (uint8_t)s_tgt.pitch;
            s_pitch_set = true;
        }
        page_seq_roll_hint_cursor((uint8_t)s_tgt.start); /* 移动 / 起点改：`STEP n <音名>` */
    }
}

void page_seq_roll_gesture_end(bool commit)
{
    if (s_drag.kind == ROLL_G_NONE) return;
    if (commit && s_latch) { /* 调试锁存：不提交，预览留给截屏；下一次 press 作废 */
        s_latch = false;
        return;
    }
    if (commit) roll_drag_commit(); /* 提交里读 s_drag 的抓取音与手指位置；成功后 refresh 就地刷新音符表 */
    s_drag.kind = ROLL_G_NONE;
    s_prev_on = false;
    s_latch = false;
    s_rev++;
}

/* ---- 键盘（输入任务 / console KEY；不取 LVGL 锁，不碰音符表与选择位图）---------------------------------- */
uint8_t page_seq_roll_pitch(void)
{
    return s_pitch;
}

void page_seq_roll_pitch_set(uint8_t pitch)
{
    if (pitch > SEQ_ROLL_MAX_PITCH || pitch == s_pitch) return;
    s_pitch = pitch;
    s_pitch_set = true;
    s_rev++;
}

void page_seq_roll_cursor_pitch_move(int8_t drow, uint8_t step)
{
    /* drow = 视觉行位移（与鼓 lane 的 ↑/↓ 同号：↑ = −1）——行号 = 127 − 音高，往上走音高加 */
    s_pitch = (uint8_t)((s_pitch + SEQ_ROLL_ROWS - drow) % SEQ_ROLL_ROWS);
    s_pitch_set = true;
    s_rev++;
    page_seq_roll_hint_cursor(step);
}

uint8_t page_seq_roll_cursor_toggle(uint8_t step)
{
    bool added = true;
    uint8_t len_hit = 0;

    if (s_sel_mode) {
        /* 输入任务不得读音符表 / 改写选择位图：它们属于 LVGL 侧，选择只认触摸 / TAP。 */
        page_seq_hint("SEL MODE: TAP TO SELECT", 0);
        return 0;
    }
    const uint8_t err = roll_toggle(&s_ws_key, step, s_pitch, s_new_len, &added, &len_hit);

    roll_hint_result(err, step, s_pitch, added);
    return err;
}

/* ---- 第二行工具条 ------------------------------------------------------------------------------------ */
/* 按钮宽与固定文字（♪ / Q / STEP 的文字随状态变）。下标 = SLOOP_SEQ_BTN_* − SLOOP_SEQ_BTN_SEL。
 * 5D-2 Task 5：末尾 5 个 = TRANSPORT 的 pattern 工具（ROT / LEN ×2 / LEN ÷2 / UNDO / REDO）。
 * 5E-5 Task 25：末尾追加 SAVE（保存当前轨为 pattern；打开名字模态）。`x2` / `/2` 用 ASCII
 * ——内置 Montserrat 子集没有 × / ÷ 字形（与 ♪ 同一取舍）。宽度收紧后总右端 = SEQ_HINT_X。 */
static const int32_t k_tool_w[SEQ_TOOL_COUNT] = {64, 64, 72, 64, 56, 56, 56, 88, 56, 48, 48, 56, 56, 56};
static const char *const k_tool_text[SEQ_TOOL_COUNT] = {"SEL", "DEL", NULL, NULL, "TIE", "R-", "R+", NULL,
                                                        "ROT", "x2", "/2", "UNDO", "REDO", "SAVE"};
/* UNDO / REDO 的可用态（page_seq_update 每拍写；LOCAL 恒 1）*/
static uint8_t s_undo_avail = 1, s_redo_avail = 1;
/* SAVE（5E-5 Task 25）：文本模态打开后由 page_seq_roll_poll 接走名字并保存。 */
static uint8_t s_save_active, s_save_kind, s_save_track;

void page_seq_roll_undo_avail(uint8_t undo, uint8_t redo)
{
    if (undo == s_undo_avail && redo == s_redo_avail) return;
    s_undo_avail = undo;
    s_redo_avail = redo;
    s_rev++; /* 按钮的可用底色变了：控制条重画 */
}

static int32_t tool_x(uint32_t t)
{
    int32_t x = SEQ_TOOL_X0;
    for (uint32_t i = 0; i < t; i++) x += k_tool_w[i] + SEQ_TOOL_GAP;
    return x;
}

int32_t page_seq_roll_tool_hit(int32_t x, bool drum)
{
    for (uint32_t t = drum ? SEQ_TOOL_STEP_IDX : 0u; t < SEQ_TOOL_COUNT; t++) {
        if (x >= tool_x(t) && x < tool_x(t) + k_tool_w[t]) return (int32_t)(SLOOP_SEQ_BTN_SEL + t);
    }
    return -1;
}

static void tool_button(lv_layer_t *layer, int32_t x0, int32_t y, uint32_t t, const char *label, bool on, bool enabled)
{
    const bool toggle = t == 0u || t == 4u;
    seq_draw_rect(layer, x0, y, k_tool_w[t], SEQ_TOOL_H, toggle && on ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_BG,
                  SEQ_BAR_TOOL_RADIUS);
    seq_draw_text(layer, SEQ_FONT_TOOL, x0, y, k_tool_w[t], SEQ_TOOL_H,
                  toggle && on ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, label);
}

void page_seq_roll_tool_draw(lv_layer_t *layer, int32_t x0, int32_t y0, bool drum, uint8_t step)
{
    seq_draw_rect(layer, x0, y0, SEQ_W, SEQ_BAR_ROW2_H, UI_PANEL, 0);
    const int32_t y = y0 + SEQ_TOOL_Y - SEQ_BAR_ROW1_H;
    /* 鼓轨：`STEP n` 起的 6 个按钮（pattern 工具两种轨型都有；SEL..R+ 只属于合成轨）*/
    const uint32_t first = drum ? SEQ_TOOL_STEP_IDX : 0u;
    for (uint32_t t = first; t < SEQ_TOOL_COUNT; t++) {
        char text[10];
        const char *label = k_tool_text[t];
        const bool on = t == 0u ? s_sel_mode != 0u : t == 4u ? s_show_tie != 0u : false;
        const bool enabled = (t != 1u || s_sel_count != 0u) && /* DEL：有选择才可用 */
                             (t != (uint32_t)(SLOOP_SEQ_BTN_UNDO - SLOOP_SEQ_BTN_SEL) || s_undo_avail != 0u) &&
                             (t != (uint32_t)(SLOOP_SEQ_BTN_REDO - SLOOP_SEQ_BTN_SEL) || s_redo_avail != 0u);
        if (t == 2u) {
            snprintf(text, sizeof(text), "LEN %u", (unsigned)s_new_len); /* ♪ 不在内置字形集里 */
            label = text;
        } else if (t == 3u) {
            label = s_quant != 0u ? (snprintf(text, sizeof(text), "Q %u", (unsigned)s_quant), text) : "Q";
        } else if (t == SEQ_TOOL_STEP_IDX) {
            snprintf(text, sizeof(text), "STEP %u", (unsigned)step + 1u);
            label = text;
        }
        tool_button(layer, x0 + tool_x(t), y, t, label, on, enabled);
    }
}

/* 表里第一个 > cur 的档；没有 ⇒ 回第一档（循环）*/
static uint8_t cycle_up(const uint8_t *table, uint8_t n, uint8_t cur)
{
    for (uint8_t i = 0; i < n; i++) {
        if (table[i] > cur) return table[i];
    }
    return table[0];
}

uint8_t page_seq_roll_tool_action(uint8_t btn, sloop_tap_result_t *out)
{
    char text[SEQ_ROLL_TEXT_LEN];

    if (out != NULL) out->b = 0;
    switch (btn) {
    case SLOOP_SEQ_BTN_SEL:
        s_sel_mode = !s_sel_mode;
        snprintf(text, sizeof(text), "SEL MODE %s", s_sel_mode ? "ON" : "OFF");
        if (out != NULL) out->b = s_sel_mode;
        break;
    case SLOOP_SEQ_BTN_DEL: {
        const uint8_t rc = roll_delete(out);
        if (rc != SEQ_BAR_OK) return rc;
        s_rev++;
        return SEQ_BAR_OK;
    }
    case SLOOP_SEQ_BTN_LEN:
        s_new_len = cycle_up(k_new_len, sizeof k_new_len, s_new_len);
        snprintf(text, sizeof(text), "NEW NOTE LEN %u", (unsigned)s_new_len);
        if (out != NULL) out->b = s_new_len;
        break;
    case SLOOP_SEQ_BTN_QUANT:
        if (s_quant != 0u && s_quant_armed) {
            s_quant_armed = false; /* 同一非 0 档只施加一次；再点恢复循环 */
            if (out != NULL) out->b = s_quant;
            s_rev++;
            const uint8_t rc = roll_quantize();
            if (rc == 0u) return SEQ_BAR_OK;
            return rc == SLOOP_SEQ_ERR_REJECTED ? SEQ_BAR_REJECTED : rc;
        }
        s_quant = cycle_up(k_quant, sizeof k_quant, s_quant);
        s_quant_armed = s_quant != 0u;
        if (out != NULL) out->b = s_quant;
        if (s_quant == 0u) {
            snprintf(text, sizeof(text), "QUANT OFF");
            break;
        }
        snprintf(text, sizeof(text), "QUANT %u: TAP AGAIN TO APPLY", (unsigned)s_quant);
        break;
    case SLOOP_SEQ_BTN_TIE:
        s_show_tie = !s_show_tie;
        snprintf(text, sizeof(text), "TIE LINES %s", s_show_tie ? "ON" : "OFF");
        if (out != NULL) out->b = s_show_tie;
        break;
    case SLOOP_SEQ_BTN_RH_DOWN:
    case SLOOP_SEQ_BTN_RH_UP: {
        uint8_t idx = 0;
        for (uint8_t i = 0; i < SEQ_ROLL_RH_COUNT; i++) {
            if (k_roll_rh[i] == s_rh) idx = i;
        }
        const int32_t next = (int32_t)idx + (btn == SLOOP_SEQ_BTN_RH_UP ? 1 : -1);
        if (next >= 0 && next < (int32_t)SEQ_ROLL_RH_COUNT) idx = (uint8_t)next; /* 两端钳位 */
        s_rh = k_roll_rh[idx];
        snprintf(text, sizeof(text), "ROW HEIGHT %u", (unsigned)s_rh);
        if (out != NULL) out->b = s_rh;
        break;
    }
    /* 5D-2 Task 5：TRANSPORT 的 pattern 工具（同一条 CMD_PATTERN；两种轨型）。ROT 一下 = 轮转一步（+1）；LEN ×2 / ÷2
     * = arg ±1（LOCAL pattern_length / COMPANION 的 op 8 都按符号解释）；UNDO / REDO 各一步（全局栈）。
     * 写后按状态层回读：×2/÷2 报轨 LEN，其余报 0；拒绝 / NOT_FOUND 由调用方按结果码提示。 */
    case SLOOP_SEQ_BTN_ROT:
    case SLOOP_SEQ_BTN_LEN_X2:
    case SLOOP_SEQ_BTN_LEN_D2:
    case SLOOP_SEQ_BTN_UNDO:
    case SLOOP_SEQ_BTN_REDO: {
        uint8_t op = (uint8_t)SEQ_PATTERN_ROTATE;
        int16_t arg = 1;
        const char *what = "ROTATED";
        if (btn == SLOOP_SEQ_BTN_LEN_X2 || btn == SLOOP_SEQ_BTN_LEN_D2) {
            op = (uint8_t)SEQ_PATTERN_LENGTH;
            arg = btn == SLOOP_SEQ_BTN_LEN_X2 ? 1 : -1;
            what = "LEN";
        } else if (btn == SLOOP_SEQ_BTN_UNDO || btn == SLOOP_SEQ_BTN_REDO) {
            op = (uint8_t)(btn == SLOOP_SEQ_BTN_UNDO ? SEQ_PATTERN_UNDO : SEQ_PATTERN_REDO);
            arg = 0;
            what = btn == SLOOP_SEQ_BTN_UNDO ? "UNDONE" : "REDONE";
        }
        const uint8_t track = sloop_ui_selected_track();
        const edit_cmd_t cmd = {.type = CMD_PATTERN, .a = track, .b = op, .v = (uint16_t)arg};
        if (!state_apply(&cmd)) return SEQ_BAR_REJECTED;
        const uint8_t status = state_read_seq_status();
        if (status != SEQ_STATUS_OK && status != SEQ_STATUS_IDLE) {
            if (status == SEQ_STATUS_NOT_FOUND && arg == 0)
                page_seq_hint(op == (uint8_t)SEQ_PATTERN_UNDO ? "NOTHING TO UNDO" : "NOTHING TO REDO", 1);
            return status;
        }
        if (arg != 0) {
            if (btn == SLOOP_SEQ_BTN_ROT) {
                snprintf(text, sizeof(text), "%s", what);
            } else if (sloop_ui_companion()) {
                /* 设备 LEN 由 RELOAD / LIVE 回复更新：本拍读到的是写前值，不往屏幕上写旧数字 */
                snprintf(text, sizeof(text), "%s SENT", what);
            } else {
                const uint8_t len = sloop_ui_seq_len(track);
                snprintf(text, sizeof(text), "%s %u", what, (unsigned)len);
                if (out != NULL) out->b = len;
            }
        } else {
            snprintf(text, sizeof(text), "%s", what);
        }
        break;
    }
    /* 5E-5 Task 25：把当前轨保存成 pattern（文件在 Tab5 本地，两模式同一路径）。名字用共享文本
     * 模态输入，确认后由 page_seq_roll_poll 调 sloop_ui_pattern_save（走带中拒绝）。 */
    case SLOOP_SEQ_BTN_SAVE: {
        const uint8_t track = sloop_ui_selected_track();
        if (sloop_ui_transport_active()) {
            page_seq_hint("STOP BEFORE SAVE", 1);
            return SEQ_BAR_REJECTED;
        }
        if (!sloop_ui_text_open("SAVE PATTERN", "", SLOOP_PATTERN_NAME_MAX, SLOOP_TEXT_CHARSET_NAME))
            return SEQ_BAR_DISABLED;
        s_save_active = 1;
        s_save_kind = track == SEQ_DRUM ? SLOOP_PATTERN_KIND_DRUM : SLOOP_PATTERN_KIND_PIANO;
        s_save_track = track;
        snprintf(text, sizeof(text), "NAME: ENTER TEXT");
        break;
    }
    default: return SEQ_BAR_DISABLED;
    }
    page_seq_hint(text, 0);
    s_rev++;
    return SEQ_BAR_OK;
}

/* 文本模态确认（page_seq_update 每拍调用）：SAVE 的轨迹跨拍保存在页内静态量里。 */
void page_seq_roll_poll(void)
{
    if (!s_save_active) return;
    char text[SLOOP_PATTERN_NAME_MAX + 1];
    char status[16] = "";
    if (sloop_ui_text_poll(text, sizeof text)) {
        s_save_active = 0;
        if (sloop_ui_pattern_save(s_save_kind, text, s_save_track, status, sizeof status)) {
            page_seq_hint("PATTERN SAVED", 0);
        } else {
            char buf[48];
            snprintf(buf, sizeof buf, "SAVE ERROR: %s", status[0] ? status : "?");
            page_seq_hint(buf, 1);
        }
    } else if (!sloop_ui_text_active()) {
        s_save_active = 0; /* 取消 / tab 关闭：没有结果 */
    }
}

/* ---- 步编辑对话框的合成轨编辑（5D-1b Task 8）----------------------------------------------------------- */
/* 工作区：触摸 / TAP 用 s_ws_ui，键盘（输入任务）用 s_ws_key */
static roll_ws_t *step_ws(bool key_ctx) { return key_ctx ? &s_ws_key : &s_ws_ui; }

/* 单步整步写：ws->steps（写前整轨）里只有 step 换成 mod ⇒ 一条单条批的 CMD_STEP_WRITE。LVGL 上下文下成功后就地
 * 刷新音符表（out = 整轨）。返回结果码。 */
static uint8_t roll_step_commit(roll_ws_t *ws, uint8_t track, uint8_t plen, uint8_t step, bool key_ctx,
                                const sloop_ui_step_t *mod)
{
    memcpy(ws->out, ws->steps, sizeof(ws->out[0]) * SLOOP_UI_NSTEP);
    ws->out[step] = *mod;
    ws->batch[0] = roll_batch_entry(step, &ws->out[step]);
    const edit_cmd_t cmd = {.type = CMD_STEP_WRITE, .a = track, .n = 1, .p = ws->batch};
    if (!state_apply(&cmd)) return SLOOP_SEQ_ERR_REJECTED;
    const uint8_t status = state_read_seq_status();
    if (status != SEQ_STATUS_OK) return status;
    if (!key_ctx) page_seq_roll_refresh(ws->out, plen);
    return 0;
}

/* 现读整轨 + 步在 LEN 内。失败 ⇒ 结果码（UNAVAILABLE / NOT_FOUND） */
static bool roll_step_load(roll_ws_t *ws, uint8_t step, uint8_t *track, uint8_t *plen)
{
    if (!roll_load(ws, track, plen)) return false;
    return step < *plen;
}

/* 该步的音长：起点在该步的音里最短的那个；没有 ⇒ 0 */
static uint8_t step_len_in(const seq_notes_t *ns, uint8_t step)
{
    uint8_t len = 0;
    for (uint16_t i = 0; i < ns->count && i < SEQ_NOTE_MAX; i++) {
        if (ns->n[i].start == step && (len == 0u || ns->n[i].len < len)) len = ns->n[i].len;
    }
    return len;
}

int8_t page_seq_roll_step_len(uint8_t step)
{
    if (step >= SLOOP_UI_NSTEP) return -1;
    return (int8_t)step_len_in(&s_notes, step);
}

bool page_seq_roll_step_has_pitch(uint8_t step, uint8_t pitch)
{
    return step < SLOOP_UI_NSTEP && pitch <= SEQ_ROLL_MAX_PITCH && seq_notes_find(&s_notes, step, pitch) >= 0;
}

static uint8_t roll_step_edit(uint8_t step, bool key_ctx, uint8_t *out_len, uint8_t *out_flags,
                              uint8_t rest, uint8_t flag_xor, int8_t len_delta)
{
    roll_ws_t *const ws = step_ws(key_ctx);
    uint8_t track, plen;

    if (out_len != NULL) *out_len = 0;
    if (!roll_step_load(ws, step, &track, &plen)) return SLOOP_SEQ_ERR_UNAVAILABLE;
    uint8_t err;
    if (len_delta != 0) {
        const int32_t cur = step_len_in(&ws->ns, step);
        if (cur == 0u) return SEQ_STATUS_NOT_FOUND;
        if (len_delta < 0 && cur == 1u) return 0; /* 已经最短：空操作（按钮本应禁用）*/
        (void)seq_notes_set_length(&ws->ns, step, (uint8_t)(cur + len_delta), plen);
        if (out_len != NULL) *out_len = (uint8_t)(cur + len_delta);
        err = roll_commit(track, plen, &ws->ns, ws);
        if (err == 0u && !key_ctx) {
            page_seq_roll_refresh(ws->out, plen);
            if (out_len != NULL) *out_len = step_len_in(&s_notes, step);
        }
        return err;
    }
    sloop_ui_step_t mod = ws->steps[step];
    if (rest != 0u) {
        mod.synth.n = 0;
        mod.synth.time = 2; /* REST */
    } else if (flag_xor == 0xFFu) {
        mod.synth.time = 1; /* TIE：其余字段不动（Sloop Go 的 tie）*/
    } else {
        mod.synth.flags = (uint8_t)(mod.synth.flags ^ flag_xor);
    }
    if (out_flags != NULL) *out_flags = mod.synth.flags;
    return roll_step_commit(ws, track, plen, step, key_ctx, &mod);
}

uint8_t page_seq_roll_step_length(uint8_t step, int8_t delta, bool key_ctx, uint8_t *len_now)
{
    return roll_step_edit(step, key_ctx, len_now, NULL, 0, 0, delta);
}

uint8_t page_seq_roll_step_rest(uint8_t step, bool key_ctx)
{
    return roll_step_edit(step, key_ctx, NULL, NULL, 1, 0, 0);
}

uint8_t page_seq_roll_step_tie(uint8_t step, bool key_ctx)
{
    return roll_step_edit(step, key_ctx, NULL, NULL, 0, 0xFFu, 0);
}

uint8_t page_seq_roll_step_flags(uint8_t step, uint8_t flag_xor, bool key_ctx, uint8_t *flags_now)
{
    return roll_step_edit(step, key_ctx, NULL, flags_now, 0, flag_xor, 0);
}

uint8_t page_seq_roll_step_toggle(uint8_t step, uint8_t pitch, bool key_ctx, bool *added)
{
    uint8_t len_hit = 0;
    roll_ws_t *const ws = step_ws(key_ctx);
    const uint8_t err = roll_toggle(ws, step, pitch, 1, added, &len_hit);
    if (err == 0u && !key_ctx) page_seq_roll_refresh(ws->out, sloop_ui_seq_len(sloop_ui_selected_track()));
    return err;
}

/* ---- 页面节拍 --------------------------------------------------------------------------------------- */
uint8_t page_seq_roll_rev(void)
{
    return s_rev;
}

int32_t page_seq_roll_pitch_scroll_y(void)
{
    lv_obj_t *sc = page_seq_scroll_obj();
    if (sc == NULL || s_rh < k_roll_rh[0]) return -1;
    const int32_t rh = s_rh;
    const int32_t top = SEQ_HDR_H + (SEQ_ROLL_MAX_PITCH - s_pitch) * rh; /* 行顶的内容坐标 */
    const int32_t sy = lv_obj_get_scroll_y(sc);
    if (top >= sy + SEQ_HDR_H && top + rh <= sy + SEQ_VIEW_H) return -1;
    return top - SEQ_HDR_H; /* 贴视口顶（表头下）；越界由 lv_obj_scroll_to 钳位 */
}

void page_seq_roll_rh_center(int32_t *sx, int32_t *sy)
{
    lv_obj_t *sc = page_seq_scroll_obj();
    const int32_t content = SEQ_ROLL_H(page_seq_roll_rh());
    *sx = sc != NULL ? lv_obj_get_scroll_x(sc) : 0;
    *sy = (SEQ_HDR_H + (SEQ_ROLL_MAX_PITCH - s_pitch) * s_rh + s_rh / 2) - SEQ_VIEW_H / 2;
    if (*sy > content - SEQ_VIEW_H) *sy = content - SEQ_VIEW_H;
    if (*sy < 0) *sy = 0;
}

void page_seq_roll_draw_cursor(lv_layer_t *layer, int32_t cx0, int32_t cy0, int32_t cw, int32_t rh, uint8_t step)
{
    seq_draw_outline(layer, seq_col_x(cx0, step), cy0 + (SEQ_ROLL_MAX_PITCH - s_pitch) * rh, cw, rh, 0, UI_TEXT);
}

void page_seq_roll_readout(uint8_t step, page_seq_roll_dbg_t *out)
{
    lv_obj_t *sc = page_seq_scroll_obj();
    *out = (page_seq_roll_dbg_t){.rh = page_seq_roll_rh(), .pitch = s_pitch, .sel_mode = s_sel_mode,
                                 .sel_count = s_sel_count, .new_len = s_new_len, .quant = s_quant, .show_tie = s_show_tie,
                                 .step = step, .drag = s_drag.kind};
    out->scroll_x = sc != NULL ? lv_obj_get_scroll_x(sc) : -1;
    out->scroll_y = sc != NULL ? lv_obj_get_scroll_y(sc) : -1;
}
