/*
 * Sequencer 页的钢琴卷帘（5D-1b Task 4；Sloop Go SequencerScreen.kt:1022 `PianoRoll`）：合成轨的 128 行 × LEN 列
 * 视图。布局常量、接口与不变量见 page_seq_roll.h；页面节拍（update / 脏检查）、控制条、鼓格与对话框在 page_seq.c。
 *
 * 数据：音符表 s_notes 由 page_seq_update 在步数据变化时解码（view 步读口的整轨 64 步）；绘制与命中共用这一份。
 * 行高 s_rh 是页内局部态（不持久化；跨页面重建保留），FIT 选档。
 *
 * 内存（账本 §0.5）：文字全部在 DRAW_MAIN 里直画，不建 label；音符表在 PSRAM 静态区。
 */
#include "page_seq_roll.h"

#include <esp_attr.h>
#include <stdio.h>

#include "theme.h"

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

void seq_draw_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                   lv_text_align_t align, const char *text)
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

/* ---- 状态 -------------------------------------------------------------------------------------------- */
static EXT_RAM_BSS_ATTR seq_notes_t s_notes;
static EXT_RAM_BSS_ATTR uint8_t s_rh; /* 0 = 未定（build 取默认档）*/

uint8_t page_seq_roll_rh(void)
{
    return s_rh >= k_roll_rh[0] ? s_rh : SEQ_ROLL_RH_DEFAULT;
}

bool page_seq_roll_ready(void)
{
    return s_rh >= k_roll_rh[0];
}

/* 页面重建（page_seq_build）：行高还没选过档 ⇒ 取默认档（其余状态跨重建保留）*/
void page_seq_roll_build(void)
{
    if (s_rh < k_roll_rh[0]) s_rh = SEQ_ROLL_RH_DEFAULT;
}

void page_seq_roll_refresh(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len)
{
    seq_notes_decode(steps, len, &s_notes);
}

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

/* 音符条（Sloop Go 的 note 段）：len×cw−3 × rh−4（最低 1px）居中于行，轨色 = 鼓格「有音」的同一色；圆角与
 * 两端 3px 把手（背景色）只在 rh ≥ 12（左把手仅长音）；重音（起点步 flags bit0）= 顶部亮条（rh < 12 时 1px）。 */
void page_seq_roll_draw_notes(lv_layer_t *layer, int32_t cx0, int32_t cy0, int32_t cw, int32_t rh, int32_t r0, int32_t r1,
                              uint32_t color, const sloop_ui_step_t *steps)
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
        if ((steps[n->start].synth.flags & 1u) != 0u) {
            /* 重音：整条先画成亮色（圆角在上沿），轨色主体从亮条之下起——亮条不盖圆角。
             * 主体 = 圆角矩形 + 其顶角内侧的一小块方角补底（内缩 1px，不出轮廓；圆角矩形自己切出的顶角露出同一轨色）。*/
            const int32_t sh = stripe < h ? stripe : h;
            seq_draw_rect(layer, x, y, w, h, UI_TEXT, radius);
            if (h - sh > 0) {
                seq_draw_rect(layer, x + 1, y + sh, w - 2, h - sh < radius ? h - sh : radius, color, 0);
                seq_draw_rect(layer, x, y + sh, w, h - sh, color, radius);
            }
        } else {
            seq_draw_rect(layer, x, y, w, h, color, radius);
        }
        if (rh >= SEQ_ROLL_GRIP_MIN_RH) {
            const int32_t gy = y + rh * 28 / 100 - 2;
            const int32_t gh = rh * 44 / 100;
            seq_draw_rect(layer, x + w - 6, gy, 3, gh, UI_BG, 0);
            if (n->len > 1) seq_draw_rect(layer, x + 3, gy, 3, gh, UI_BG, 0);
        }
    }
}

/* 粘性键列（视口最左 SEQ_LANE_W，不透明盖住滚到底下的内容）：卷帘 = 行底 + 行线与主体同色、C 行音名
 * （MIDI 60 = C4，ValueFormat.kt noteName）；鼓轨 = 页面底（lane 名由上层的 s_names 画）。角格最后画，
 * 盖住半截在表头下的行。 */
void page_seq_roll_draw_keys(lv_layer_t *layer, const lv_area_t *v, int32_t cy0, int32_t rh, int32_t r0, int32_t r1,
                             bool drum)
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
                snprintf(label, sizeof(label), "%s%u", k_note_name[note % 12u], (unsigned)(note / 12u - 1u));
                seq_draw_text(layer, &lv_font_montserrat_14, v->x1 + 6, y, SEQ_LANE_W - 8, rh, UI_TEXT,
                              LV_TEXT_ALIGN_LEFT, label);
            }
        }
        /* 键列右缘的分隔线 */
        seq_draw_rect(layer, v->x1 + SEQ_LANE_W - 1, v->y1 + SEQ_HDR_H, 1, v->y2 - (v->y1 + SEQ_HDR_H) + 1, UI_TEXT_DIM, 0);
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
