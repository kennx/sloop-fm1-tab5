/*
 * Drum synth 页布局与写命令组合（纯数据/纯函数；见 dsyn_layout.h）。
 * 坐标是页面区相对坐标（页面区 y 起点 = 屏幕 72）。
 */
#include "dsyn_layout.h"

#include <stddef.h>

const dsyn_layout_card_t k_dsyn_layout_cards[DSYN_LAYOUT_CARDS] = {
    {"TONE", 16, 156, 616, 220, 6, 11},
    {"NOISE", 648, 156, 616, 220, 4, 7},
    {"FILTER", 16, 384, 616, 124, 5, 5},
    {"OUTPUT", 648, 384, 616, 124, 4, 4},
};

const dsyn_layout_knob_t k_dsyn_layout_knobs[DSYN_LAYOUT_KNOBS] = {
    /* TONE 11 */
    {0, SLOOP_DSYN_WAVE, DSYN_LAYOUT_FIELD, 0, 5, "WAVE"},
    {0, SLOOP_DSYN_PITCH, DSYN_LAYOUT_FIELD, 0, 127, "PITCH"},
    {0, SLOOP_DSYN_FINE, DSYN_LAYOUT_FIELD, 0, 15, "FINE"},
    {0, SLOOP_DSYN_BEND, DSYN_LAYOUT_FIELD, 0, 96, "BEND"},
    {0, SLOOP_DSYN_BTIME, DSYN_LAYOUT_FIELD, 0, 127, "B.TIME"},
    {0, SLOOP_DSYN_HOLD, DSYN_LAYOUT_FIELD, 0, 255, "HOLD"},
    {0, SLOOP_DSYN_DECAY, DSYN_LAYOUT_FIELD, 0, 127, "DECAY"},
    {0, SLOOP_DSYN_TLEV, DSYN_LAYOUT_FIELD, 0, 127, "LEVEL"},
    {0, SLOOP_DSYN_T2, DSYN_LAYOUT_FIELD, 0, 255, "2ND"},
    {0, SLOOP_DSYN_T2LEV, DSYN_LAYOUT_FIELD, 0, 127, "2ND LVL"},
    {0, SLOOP_DSYN_CLICK, DSYN_LAYOUT_FIELD, 0, 127, "CLICK"},
    /* NOISE 7 */
    {1, SLOOP_DSYN_SRC, DSYN_LAYOUT_FIELD, 0, 4, "NOISE"},
    {1, SLOOP_DSYN_CLAP, DSYN_LAYOUT_FIELD, 0, 1, "CLAP"},
    {1, SLOOP_DSYN_NLEV, DSYN_LAYOUT_FIELD, 0, 127, "LEVEL"},
    {1, SLOOP_DSYN_NHOLD, DSYN_LAYOUT_FIELD, 0, 255, "HOLD"},
    {1, SLOOP_DSYN_NDEC, DSYN_LAYOUT_FIELD, 0, 127, "DECAY"},
    {1, SLOOP_DSYN_HPF, DSYN_LAYOUT_FIELD, 0, 127, "HPF"},
    {1, SLOOP_DSYN_CHIP, DSYN_LAYOUT_FIELD, 0, 127, "CHIP"},
    /* FILTER 5：FILTER/ON 共用 FLT_MODE（ON = ALL 位） */
    {2, SLOOP_DSYN_FLT_MODE, DSYN_LAYOUT_FLT, 0, 3, "FILTER"},
    {2, SLOOP_DSYN_FLT_MODE, DSYN_LAYOUT_ALL, 0, 1, "ON"},
    {2, SLOOP_DSYN_FCUT, DSYN_LAYOUT_FIELD, 0, 127, "CUTOFF"},
    {2, SLOOP_DSYN_FLT_RES, DSYN_LAYOUT_FIELD, 0, 31, "RES"},
    {2, SLOOP_DSYN_FENV, DSYN_LAYOUT_FIELD, -128, 127, "ENV"},
    /* OUTPUT 2 + 2 kit 级伪控件 */
    {3, SLOOP_DSYN_DRIVE, DSYN_LAYOUT_FIELD, 0, 127, "DRIVE"},
    {3, SLOOP_DSYN_LEVEL, DSYN_LAYOUT_FIELD, 0, 255, "LEVEL"},
    {3, 0xFF, DSYN_LAYOUT_CRUSH, 0, 15, "CRUSH"},
    {3, 0xFF, DSYN_LAYOUT_SH, 0, 15, "S&H"},
};

const char *const k_dsyn_lane_names[DSYN_LAYOUT_LANES] = {
    "KICK", "SNARE", "CLAP", "HAT", "OPEN HAT", "LOW TOM", "HI TOM", "CRASH",
    "RIDE", "SHAKER", "CONGA", "RIM", "COWBELL", "CLAVE", "KICK 2", "SNARE 2",
};

_Static_assert(sizeof(k_dsyn_layout_knobs) / sizeof(k_dsyn_layout_knobs[0]) == DSYN_LAYOUT_KNOBS,
               "dsyn_layout 旋钮表长度与 DSYN_LAYOUT_KNOBS 不同步");

static int16_t clamp_i16(int32_t v, int16_t lo, int16_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return (int16_t)v;
}

bool dsyn_layout_knob_rect(uint8_t flat, int16_t *x, int16_t *y, int16_t *w, int16_t *h)
{
    if (flat >= DSYN_LAYOUT_KNOBS) return false;
    const dsyn_layout_knob_t *k = &k_dsyn_layout_knobs[flat];
    /* 本卡之前的旋钮数 = 本卡首下标 */
    uint8_t first = 0;
    for (uint8_t c = 0; c < k->card; c++) first = (uint8_t)(first + k_dsyn_layout_cards[c].knobs);
    const dsyn_layout_card_t *cd = &k_dsyn_layout_cards[k->card];
    uint8_t slot = (uint8_t)(flat - first);
    int16_t cell_w = (int16_t)((cd->w - 2 * DSYN_CARD_PAD) / cd->cols);
    int16_t rx = (int16_t)(cd->x + DSYN_CARD_PAD + (slot % cd->cols) * cell_w);
    int16_t ry = (int16_t)(cd->y + DSYN_CARD_TITLE_H + (slot / cd->cols) * DSYN_CELL_H);
    if (x != NULL) *x = rx;
    if (y != NULL) *y = ry;
    if (w != NULL) *w = cell_w;
    if (h != NULL) *h = DSYN_CELL_H;
    return true;
}

bool dsyn_layout_knob_center(uint8_t flat, int16_t *cx, int16_t *cy)
{
    int16_t x, y, w, h;
    if (!dsyn_layout_knob_rect(flat, &x, &y, &w, &h)) return false;
    if (cx != NULL) *cx = (int16_t)(x + w / 2);
    if (cy != NULL) *cy = (int16_t)(y + DSYN_RING_CY);
    return true;
}

int16_t dsyn_layout_knob_at(int16_t x, int16_t y)
{
    uint8_t first = 0;
    for (uint8_t c = 0; c < DSYN_LAYOUT_CARDS; c++) {
        const dsyn_layout_card_t *cd = &k_dsyn_layout_cards[c];
        if (x >= cd->x && x < cd->x + cd->w && y >= cd->y && y < cd->y + cd->h) {
            int16_t cell_w = (int16_t)((cd->w - 2 * DSYN_CARD_PAD) / cd->cols);
            int16_t rel_x = (int16_t)(x - (cd->x + DSYN_CARD_PAD));
            int16_t rel_y = (int16_t)(y - (cd->y + DSYN_CARD_TITLE_H));
            if (rel_x < 0 || rel_y < 0) return -1;
            uint8_t col = (uint8_t)(rel_x / cell_w);
            uint8_t row = (uint8_t)(rel_y / DSYN_CELL_H);
            if (col >= cd->cols) return -1;
            uint16_t slot = (uint16_t)(row * cd->cols + col);
            if (slot >= cd->knobs) return -1;
            return (int16_t)(first + slot);
        }
        first = (uint8_t)(first + cd->knobs);
    }
    return -1;
}

int8_t dsyn_layout_card_at(int16_t x, int16_t y)
{
    for (uint8_t c = 0; c < DSYN_LAYOUT_CARDS; c++) {
        const dsyn_layout_card_t *cd = &k_dsyn_layout_cards[c];
        if (x >= cd->x && x < cd->x + cd->w && y >= cd->y && y < cd->y + cd->h) return (int8_t)c;
    }
    return -1;
}

uint8_t dsyn_layout_card_of(uint8_t flat)
{
    if (flat >= DSYN_LAYOUT_KNOBS) return 0xFFu;
    return k_dsyn_layout_knobs[flat].card;
}

uint8_t dsyn_layout_flat_move(uint8_t from, int8_t delta)
{
    int32_t f = (int32_t)from + delta;
    while (f < 0) f += DSYN_LAYOUT_KNOBS;
    while (f >= DSYN_LAYOUT_KNOBS) f -= DSYN_LAYOUT_KNOBS;
    return (uint8_t)f;
}

bool dsyn_layout_ring_hit(int32_t dx, int32_t dy)
{
    int32_t r2 = dx * dx + dy * dy;
    return r2 >= 24 * 24 && r2 <= 46 * 46;
}

void dsyn_layout_compose(uint8_t flat, int16_t field_value, uint8_t crush, int16_t want,
                         dsyn_layout_cmd_t *out)
{
    if (out == NULL) return;
    out->cmd = 0;
    out->field = 0;
    out->value = 0;
    out->crush = 0;
    if (flat >= DSYN_LAYOUT_KNOBS) return;
    const dsyn_layout_knob_t *k = &k_dsyn_layout_knobs[flat];
    int16_t v = clamp_i16(want, k->min, k->max);
    switch (k->kind) {
    case DSYN_LAYOUT_FLT:
        out->field = SLOOP_DSYN_FLT_MODE;
        out->value = (int16_t)((field_value & 4) | (v & 3));
        break;
    case DSYN_LAYOUT_ALL:
        out->field = SLOOP_DSYN_FLT_MODE;
        out->value = (int16_t)((field_value & 3) | (v != 0 ? 4 : 0));
        break;
    case DSYN_LAYOUT_CRUSH:
        out->cmd = 1;
        out->crush = (uint8_t)((crush & 0xF0u) | (uint8_t)(v & 0x0F));
        break;
    case DSYN_LAYOUT_SH:
        out->cmd = 1;
        out->crush = (uint8_t)((crush & 0x0Fu) | (uint8_t)((v & 0x0F) << 4));
        break;
    default:
        out->field = k->field;
        out->value = v;
        break;
    }
}
