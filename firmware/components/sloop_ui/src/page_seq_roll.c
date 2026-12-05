/*
 * Sequencer 页的钢琴卷帘（5D-1b Task 4；Sloop Go SequencerScreen.kt:1022 `PianoRoll`）：合成轨的 128 行 × LEN 列
 * 视图。布局常量、接口与不变量见 page_seq_roll.h；页面节拍（update / 脏检查）、控制条、鼓格与对话框在 page_seq.c。
 *
 * 数据：音符表 s_notes 由 page_seq_update 在步数据变化时解码（view 步读口的整轨 64 步）；绘制与命中共用这一份；
 * 点按写成功后用编码结果就地刷新（同一拍内的下一次点按不读到旧表）。行高 s_rh 是页内局部态（不持久化；跨页面
 * 重建保留），FIT 选档、R−/R+ 逐档换。
 *
 * 写路径（点空格 / 点音符 / ENTER / DEL）：现读整轨 64 步 → seq_notes 纯表操作 → seq_notes_encode → 变化步按 idx
 * 升序打包成一条 CMD_STEP_WRITE（a = 轨，n = 变化数，p = sloop_step_batch_t 数组，state_apply 返回前有效）。
 * 编码返回 SEQ_NOTES_ERR_MAX4（某步发声音 > 4）⇒ 提示 `MAX 4 NOTES PER STEP`，什么都不改；执行端拒绝（载荷池
 * 被占满时 64 条的批会被整组拒）⇒ 提示、同样什么都不改——编码是纯函数，提交成功之前没有任何状态被写下。
 * micro / fill 不在本结构里（LOCAL 由状态层保留现值）。选择位图在步数据变化时修剪（被别处删掉的音不再选中）。
 *
 * 并发：点按与 DEL 只在 LVGL 上下文（触摸回调 / console TAP 持 LVGL 锁）运行，写音符表与选择位图；ENTER 在输入
 * 任务（与 console KEY 注入由 input 互斥串行）运行，**不碰**音符表与选择位图（下一拍 update 刷新），各用各的
 * PSRAM 工作区。工具态 / 音高光标是字节写。
 *
 * 内存（账本 §0.5）：文字全部在 DRAW_MAIN 里直画，不建 label；音符表、选择位图、两份工作区在 PSRAM 静态区。
 */
#include "page_seq_roll.h"

#include <esp_attr.h>
#include <stdio.h>
#include <string.h>

#include "theme.h"

#define SEQ_FONT_TOOL (&lv_font_montserrat_16)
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
/* 工具态与选择（页内局部态，不持久化）：选择位图 key = 音高×64 + 起点（pitch 行、start 位的 1 bit）*/
static EXT_RAM_BSS_ATTR uint8_t s_sel[SEQ_ROLL_ROWS][SLOOP_UI_NSTEP / 8];
static EXT_RAM_BSS_ATTR uint8_t s_sel_scratch[SEQ_ROLL_ROWS][SLOOP_UI_NSTEP / 8]; /* 修剪时的重建缓冲 */
static EXT_RAM_BSS_ATTR uint8_t s_sel_count, s_sel_mode, s_new_len, s_quant, s_show_tie;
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

/* 页面重建（page_seq_build）：行高还没选过档 ⇒ 取默认档（其余状态跨重建保留）*/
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
    memset(s_sel, 0, sizeof s_sel);
    if (s_sel_count != 0u) {
        s_sel_count = 0;
        s_rev++;
    }
}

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
 * 两端 3px 把手（背景色）只在 rh ≥ 12（左把手仅长音）；重音（起点步 flags bit0）= 顶部亮条（rh < 12 时 1px）。
 * 画序：音身 → TIE 显示线 → 选中描边（2px UI_TEXT）→ 把手。 */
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
        /* 选中的音：2px UI_TEXT 描边（Sloop Go 换填充色 + 描边；这里只描边）*/
        if (sel_get(n->pitch, n->start)) seq_draw_outline(layer, x, y, w, h, radius, UI_TEXT);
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
                snprintf(label, sizeof(label), "%s%d", k_note_name[note % 12u], (int)(note / 12u) - 1);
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
    default: page_seq_hint("SEQ ERROR", 1); return;
    }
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
    const uint8_t err = roll_toggle(&s_ws_key, step, s_pitch, s_new_len, &added, &len_hit);

    roll_hint_result(err, step, s_pitch, added);
    return err;
}

/* ---- 第二行工具条 ------------------------------------------------------------------------------------ */
/* 按钮宽与固定文字（♪ / Q 的文字随档位变）。下标 = SLOOP_SEQ_BTN_* − SLOOP_SEQ_BTN_SEL */
static const int32_t k_tool_w[7] = {64, 64, 72, 64, 64, 56, 56};
static const char *const k_tool_text[7] = {"SEL", "DEL", NULL, NULL, "TIE", "R-", "R+"};

static int32_t tool_x(uint32_t t)
{
    int32_t x = SEQ_TOOL_X0;
    for (uint32_t i = 0; i < t; i++) x += k_tool_w[i] + SEQ_TOOL_GAP;
    return x;
}

int32_t page_seq_roll_tool_hit(int32_t x)
{
    for (uint32_t t = 0; t < 7u; t++) {
        if (x >= tool_x(t) && x < tool_x(t) + k_tool_w[t]) return (int32_t)(SLOOP_SEQ_BTN_SEL + t);
    }
    return -1;
}

void page_seq_roll_tool_draw(lv_layer_t *layer, int32_t x0, int32_t y0, bool drum)
{
    seq_draw_rect(layer, x0, y0, SEQ_W, SEQ_BAR_ROW2_H, UI_PANEL, 0);
    if (drum) return;
    const int32_t y = y0 + SEQ_TOOL_Y - SEQ_BAR_ROW1_H;
    for (uint32_t t = 0; t < 7u; t++) {
        char text[10];
        const char *label = k_tool_text[t];
        const bool toggle = t == 0u || t == 4u;
        const bool on = t == 0u ? s_sel_mode != 0u : s_show_tie != 0u;
        const bool enabled = t != 1u || s_sel_count != 0u; /* DEL：有选择才可用 */
        const int32_t x = x0 + tool_x(t);
        if (t == 2u) {
            snprintf(text, sizeof(text), "LEN %u", (unsigned)s_new_len); /* ♪ 不在内置字形集里 */
            label = text;
        } else if (t == 3u) {
            label = s_quant != 0u ? (snprintf(text, sizeof(text), "Q %u", (unsigned)s_quant), text) : "Q";
        }
        seq_draw_rect(layer, x, y, k_tool_w[t], SEQ_TOOL_H, toggle && on ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_BG,
                      SEQ_BAR_TOOL_RADIUS);
        seq_draw_text(layer, SEQ_FONT_TOOL, x, y, k_tool_w[t], SEQ_TOOL_H,
                      toggle && on ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, label);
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
        s_quant = cycle_up(k_quant, sizeof k_quant, s_quant);
        if (s_quant != 0u) snprintf(text, sizeof(text), "QUANT %u", (unsigned)s_quant);
        else snprintf(text, sizeof(text), "QUANT OFF");
        if (out != NULL) out->b = s_quant;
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
    default: return SEQ_BAR_DISABLED;
    }
    page_seq_hint(text, 0);
    s_rev++;
    return SEQ_BAR_OK;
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
                                 .step = step};
    out->scroll_x = sc != NULL ? lv_obj_get_scroll_x(sc) : -1;
    out->scroll_y = sc != NULL ? lv_obj_get_scroll_y(sc) : -1;
}
