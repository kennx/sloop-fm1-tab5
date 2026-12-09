/*
 * FM6 页的几何/控件表与纯函数（5E-4 Task 19；来源见 page_fm6p_layout.h）。
 *
 * 表体：144 个可编辑旋钮 = 6 张算子卡（每卡 21 = SLOOP_FM6_OP_FIELDS）+ Voice 的 3
 * 个全局旋钮 + LFO 7 + PEG 8。字段号与上游 fm6 的 155B 偏移一一对应（见
 * sloop_core.h 的 FM6 段）；标签是 Sloop Go Fm6Screen 的屏幕词（WAVE/SPD/...），
 * 与 core 描述符的缩写（LFW/LFS）不同，绘制时用本表、范围/枚举用 core 描述符。
 *
 * 算法链图几何逐条照 Fm6Diagram.kt 的 algGeom：cell 上限 40px、载波行下再留 0.1
 * 行给输出总线；x 是半列（见 fm6_alg_layout.h），故实际列坐标 = x / 2。
 */
#include "page_fm6p_layout.h"

#include <stdio.h>

#include "fm6_alg_layout.h"

/* ---- 旋钮扁平序 ---------------------------------------------------------- */
#define OP_KNOBS(op)                                                                             \
    {op, 0, "R1"}, {op, 1, "R2"}, {op, 2, "R3"}, {op, 3, "R4"}, {op, 4, "L1"}, {op, 5, "L2"},  \
        {op, 6, "L3"}, {op, 7, "L4"}, {op, 8, "BP"}, {op, 9, "LD"}, {op, 10, "RD"},              \
        {op, 11, "LC"}, {op, 12, "RC"}, {op, 13, "RS"}, {op, 14, "AMS"}, {op, 15, "KVS"},        \
        {op, 16, "OL"}, {op, 17, "MODE"}, {op, 18, "FC"}, {op, 19, "FF"}, {op, 20, "DET"}

const fm6p_knob_t k_fm6p_knobs[FM6P_KNOBS] = {
    OP_KNOBS(0), OP_KNOBS(1), OP_KNOBS(2), OP_KNOBS(3), OP_KNOBS(4), OP_KNOBS(5),
    /* Voice：FB / TRNSP / OKS（全局字段 9 / 18 / 10） */
    {SLOOP_FM6_GLOBAL_OP, 9, "FB"},
    {SLOOP_FM6_GLOBAL_OP, 18, "TRNSP"},
    {SLOOP_FM6_GLOBAL_OP, 10, "OKS"},
    /* LFO：WAVE/SPD/DLY/SYNC/PMD/AMD/PMS = LFW/LFS/LFD/LKS/LPMD/LAMD/LPMS */
    {SLOOP_FM6_GLOBAL_OP, 16, "WAVE"},
    {SLOOP_FM6_GLOBAL_OP, 11, "SPD"},
    {SLOOP_FM6_GLOBAL_OP, 12, "DLY"},
    {SLOOP_FM6_GLOBAL_OP, 15, "SYNC"},
    {SLOOP_FM6_GLOBAL_OP, 13, "PMD"},
    {SLOOP_FM6_GLOBAL_OP, 14, "AMD"},
    {SLOOP_FM6_GLOBAL_OP, 17, "PMS"},
    /* PITCH EG：PR1..PR4 / PL1..PL4（全局 0..7） */
    {SLOOP_FM6_GLOBAL_OP, 0, "PR1"},
    {SLOOP_FM6_GLOBAL_OP, 1, "PR2"},
    {SLOOP_FM6_GLOBAL_OP, 2, "PR3"},
    {SLOOP_FM6_GLOBAL_OP, 3, "PR4"},
    {SLOOP_FM6_GLOBAL_OP, 4, "PL1"},
    {SLOOP_FM6_GLOBAL_OP, 5, "PL2"},
    {SLOOP_FM6_GLOBAL_OP, 6, "PL3"},
    {SLOOP_FM6_GLOBAL_OP, 7, "PL4"},
};

const uint8_t k_fm6p_init_packed[SLOOP_FM6_PACKED] = {
    99, 99, 99, 99, 99, 99, 99, 0, 39, 0, 0, 0, 56, 0, 0, 2,
    0, 99, 99, 99, 99, 99, 99, 99, 0, 39, 0, 0, 0, 56, 0, 0,
    2, 0, 99, 99, 99, 99, 99, 99, 99, 0, 39, 0, 0, 0, 56, 0,
    0, 2, 0, 99, 99, 99, 99, 99, 99, 99, 0, 39, 0, 0, 0, 56,
    0, 0, 2, 0, 99, 99, 99, 99, 99, 99, 99, 0, 39, 0, 0, 0,
    56, 0, 0, 2, 0, 99, 99, 99, 99, 99, 99, 99, 0, 39, 0, 0,
    0, 56, 0, 99, 2, 0, 99, 99, 99, 99, 50, 50, 50, 50, 0, 8,
    35, 0, 0, 0, 49, 24, 73, 78, 73, 84, 32, 86, 79, 73, 67, 69,
};

/* ---- 几何 ---------------------------------------------------------------- */void fm6p_op_card_origin(uint8_t op, int16_t *x, int16_t *y)
{
    if (op >= FM6P_OPS) {
        if (x != NULL) *x = 0;
        if (y != NULL) *y = 0;
        return;
    }
    if (x != NULL) *x = (int16_t)(FM6P_OPS_X0 + (op % 3u) * FM6P_OP_PITCH_X);
    if (y != NULL) *y = (int16_t)(FM6P_OPS_Y0 + (op / 3u) * FM6P_OP_PITCH_Y);
}

static bool knob_cell(uint8_t flat, int16_t *x, int16_t *y, int16_t *w, int16_t *h, int16_t *cx,
                      int16_t *cy, int16_t *r)
{
    if (flat >= FM6P_KNOBS) return false;
    int16_t rx, ry, rw, rh, kx, ky, kr;
    if (flat < FM6P_OP_KNOBS) {
        const uint8_t op = (uint8_t)(flat / FM6P_OP_FIELDS);
        const uint8_t s = (uint8_t)(flat % FM6P_OP_FIELDS);
        int16_t ox, oy;
        fm6p_op_card_origin(op, &ox, &oy);
        rx = (int16_t)(ox + FM6P_CARD_PAD_X + (s % 8u) * FM6P_CELL_W);
        ry = (int16_t)(oy + FM6P_ROW_Y0 + (s / 8u) * FM6P_CELL_H);
        rw = FM6P_CELL_W;
        rh = FM6P_CELL_H;
        kx = (int16_t)(rx + rw / 2);
        ky = (int16_t)(ry + FM6P_RING_CY);
        kr = FM6P_RING_R;
    } else if (flat < FM6P_OP_KNOBS + FM6P_VOICE_KNOBS) {
        const uint8_t i = (uint8_t)(flat - FM6P_OP_KNOBS);
        rx = (int16_t)(FM6P_VOICE_KNOB_X + i * FM6P_VOICE_KNOB_W);
        ry = (int16_t)(FM6P_VOICE_Y + FM6P_VOICE_KNOB_Y);
        rw = FM6P_VOICE_KNOB_W;
        rh = FM6P_VOICE_KNOB_H;
        kx = (int16_t)(rx + rw / 2);
        ky = (int16_t)(ry + 40);
        kr = 16;
    } else if (flat < FM6P_OP_KNOBS + FM6P_VOICE_KNOBS + FM6P_LFO_KNOBS) {
        const uint8_t i = (uint8_t)(flat - FM6P_OP_KNOBS - FM6P_VOICE_KNOBS);
        rx = (int16_t)(FM6P_LFO_X + i * FM6P_LFO_CELL_W);
        ry = (int16_t)(FM6P_LFO_Y + FM6P_BLOCK_TITLE_H);
        rw = FM6P_LFO_CELL_W;
        rh = FM6P_BLOCK_CELL_H;
        kx = (int16_t)(rx + rw / 2);
        ky = (int16_t)(ry + 28);
        kr = FM6P_BLOCK_RING_R;
    } else {
        const uint8_t i = (uint8_t)(flat - FM6P_OP_KNOBS - FM6P_VOICE_KNOBS - FM6P_LFO_KNOBS);
        rx = (int16_t)(FM6P_PEG_X + i * FM6P_PEG_CELL_W);
        ry = (int16_t)(FM6P_PEG_Y + FM6P_BLOCK_TITLE_H);
        rw = FM6P_PEG_CELL_W;
        rh = FM6P_BLOCK_CELL_H;
        kx = (int16_t)(rx + rw / 2);
        ky = (int16_t)(ry + 28);
        kr = FM6P_BLOCK_RING_R;
    }
    if (x != NULL) *x = rx;
    if (y != NULL) *y = ry;
    if (w != NULL) *w = rw;
    if (h != NULL) *h = rh;
    if (cx != NULL) *cx = kx;
    if (cy != NULL) *cy = ky;
    if (r != NULL) *r = kr;
    return true;
}

bool fm6p_knob_rect(uint8_t flat, int16_t *x, int16_t *y, int16_t *w, int16_t *h)
{
    return knob_cell(flat, x, y, w, h, NULL, NULL, NULL);
}

bool fm6p_knob_center(uint8_t flat, int16_t *cx, int16_t *cy)
{
    return knob_cell(flat, NULL, NULL, NULL, NULL, cx, cy, NULL);
}

int16_t fm6p_knob_radius(uint8_t flat)
{
    int16_t r = 0;
    if (!knob_cell(flat, NULL, NULL, NULL, NULL, NULL, NULL, &r)) return 0;
    return r;
}

static bool rect_hit(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

int16_t fm6p_knob_at(int16_t x, int16_t y)
{
    for (uint8_t flat = 0; flat < FM6P_KNOBS; flat++) {
        int16_t rx, ry, rw, rh;
        if (!fm6p_knob_rect(flat, &rx, &ry, &rw, &rh)) continue;
        if (rect_hit(x, y, rx, ry, rw, rh)) return (int16_t)flat;
    }
    return -1;
}

bool fm6p_ring_hit(uint8_t flat, int32_t dx, int32_t dy)
{
    const int16_t r = fm6p_knob_radius(flat);
    if (r <= 0) return false;
    const int64_t d2 = (int64_t)dx * dx + (int64_t)dy * dy;
    const int32_t lo = (int32_t)((int64_t)r * 65 / 100);
    const int32_t hi = (int32_t)((int64_t)r * 145 / 100);
    return d2 >= (int64_t)lo * lo && d2 <= (int64_t)hi * hi;
}

uint8_t fm6p_flat_move(uint8_t from, int8_t delta)
{
    if (from >= FM6P_KNOBS) from = 0;
    int32_t v = (int32_t)from + delta;
    while (v < 0) v += FM6P_KNOBS;
    while (v >= (int32_t)FM6P_KNOBS) v -= FM6P_KNOBS;
    return (uint8_t)v;
}

/* ---- 算法链图 ------------------------------------------------------------ */
static void alg_geom_local(uint8_t alg, fm6p_alg_geom_t *out)
{
    const sloop_alg_layout_t *l = sloop_fm6_alg_layout(alg);
    if (l == NULL || out == NULL) return;
    const float w = (float)FM6P_DIAG_W;
    const float h = (float)FM6P_DIAG_H;
    const float rows = (float)l->rows + 0.1f;
    const float cols = (float)l->cols / 2.0f;
    float cell = w / (cols + 0.05f);
    const float by_h = h / rows;
    if (by_h < cell) cell = by_h;
    if (cell > 40.0f) cell = 40.0f;
    const float ox = (w - cell * cols) / 2.0f;
    const float oy = (h - cell * rows) / 2.0f;
    out->cell = (int16_t)(cell + 0.5f);
    out->box = (int16_t)(cell * 0.68f + 0.5f);
    out->bus_y = (int16_t)(FM6P_VOICE_Y + FM6P_DIAG_Y + oy + (float)l->rows * cell + 0.5f);
    for (uint8_t op = 0; op < FM6P_OPS; op++) {
        const float x = (float)l->x[op] / 2.0f;
        const float y = (float)(l->rows - 1 - l->row[op]);
        out->cx[op] = (int16_t)((float)FM6P_DIAG_X + ox + (x + 0.5f) * cell + 0.5f);
        out->cy[op] = (int16_t)((float)FM6P_VOICE_Y + FM6P_DIAG_Y + oy + (y + 0.5f) * cell + 0.5f);
    }
}

void fm6p_alg_geom(uint8_t alg, fm6p_alg_geom_t *out)
{
    if (out == NULL) return;
    alg_geom_local(alg, out);
}

uint8_t fm6p_alg_op_at_alg(uint8_t alg, int16_t x, int16_t y)
{
    fm6p_alg_geom_t g;
    alg_geom_local(alg, &g);
    if (g.cell <= 0) return 0;
    const int16_t half = (int16_t)(g.cell / 2);
    for (uint8_t op = 0; op < FM6P_OPS; op++) {
        if (x >= g.cx[op] - half && x <= g.cx[op] + half && y >= g.cy[op] - half &&
            y <= g.cy[op] + half) {
            return (uint8_t)(op + 1u);
        }
    }
    return 0;
}

/* ---- 页面控件命中 -------------------------------------------------------- */
int16_t fm6p_control_at(int16_t x, int16_t y)
{
    /* 页眉 Live / Store */
    if (rect_hit(x, y, FM6P_LIVE_X, FM6P_CHIP_Y, FM6P_MODE_W, FM6P_CHIP_H)) return FM6P_CTL_LIVE;
    if (rect_hit(x, y, FM6P_STORE_X, FM6P_CHIP_Y, FM6P_STORE_W, FM6P_CHIP_H)) return FM6P_CTL_STORE_MODE;

    /* 库条 */
    for (uint8_t t = 0; t < 3u; t++) {
        if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_TRACK_X + t * FM6P_LIB_TRACK_PITCH,
                     FM6P_LIB_Y + FM6P_LIB_ROW1_Y, FM6P_LIB_TRACK_W, FM6P_LIB_BTN_H)) {
            return (int16_t)(FM6P_CTL_TRACK0 + t);
        }
    }
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_READ_X, FM6P_LIB_Y + FM6P_LIB_ROW1_Y,
                 FM6P_LIB_READ_W, FM6P_LIB_BTN_H)) return FM6P_CTL_READ;
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_SEND_X, FM6P_LIB_Y + FM6P_LIB_ROW1_Y,
                 FM6P_LIB_SEND_W, FM6P_LIB_BTN_H)) return FM6P_CTL_SEND;
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_SLOT_X, FM6P_LIB_Y + FM6P_LIB_ROW2_Y,
                 FM6P_LIB_SLOT_W, FM6P_LIB_BTN_H)) return FM6P_CTL_SLOT;
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_LOAD_X, FM6P_LIB_Y + FM6P_LIB_ROW2_Y,
                 FM6P_LIB_LOAD_W, FM6P_LIB_BTN_H)) return FM6P_CTL_LOAD;
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_STORE_X, FM6P_LIB_Y + FM6P_LIB_ROW2_Y,
                 FM6P_LIB_STORE_W, FM6P_LIB_BTN_H)) return FM6P_CTL_STORE;
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_USE_X, FM6P_LIB_Y + FM6P_LIB_ROW2_Y,
                 FM6P_LIB_USE_W, FM6P_LIB_BTN_H)) return FM6P_CTL_USE;
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_ERASE_X, FM6P_LIB_Y + FM6P_LIB_ROW2_Y,
                 FM6P_LIB_ERASE_W, FM6P_LIB_BTN_H)) return FM6P_CTL_ERASE;
    if (rect_hit(x, y, FM6P_LIB_X + FM6P_LIB_SWITCH_X, FM6P_LIB_Y + FM6P_LIB_SWITCH_Y,
                 FM6P_LIB_SWITCH_W, FM6P_LIB_SWITCH_H)) return FM6P_CTL_SWITCH;

    /* Voice */
    if (rect_hit(x, y, FM6P_VOICE_X + FM6P_NAME_BOX_X, FM6P_VOICE_Y + FM6P_NAME_BOX_Y,
                 FM6P_NAME_BOX_W, FM6P_NAME_BOX_H)) return FM6P_CTL_NAME;
    if (rect_hit(x, y, FM6P_VOICE_X + FM6P_INIT_X, FM6P_VOICE_Y + FM6P_VOICE_BTN_Y, FM6P_INIT_W,
                 FM6P_VOICE_BTN_H)) return FM6P_CTL_INIT;
    if (rect_hit(x, y, FM6P_VOICE_X + FM6P_RANDOM_X, FM6P_VOICE_Y + FM6P_VOICE_BTN_Y,
                 FM6P_RANDOM_W, FM6P_VOICE_BTN_H)) return FM6P_CTL_RANDOM;
    if (rect_hit(x, y, FM6P_VOICE_X + FM6P_RANDOM_PLUS_X, FM6P_VOICE_Y + FM6P_VOICE_BTN_Y,
                 FM6P_RANDOM_PLUS_W, FM6P_VOICE_BTN_H)) return FM6P_CTL_RANDOM_PLUS;
    if (rect_hit(x, y, FM6P_VOICE_X + FM6P_ALG_X, FM6P_VOICE_Y + FM6P_ALG_Y, FM6P_ALG_STEP_W,
                 FM6P_ALG_H)) return FM6P_CTL_ALG_PREV;
    if (rect_hit(x, y, FM6P_VOICE_X + FM6P_ALG_X + FM6P_ALG_W - FM6P_ALG_STEP_W,
                 FM6P_VOICE_Y + FM6P_ALG_Y, FM6P_ALG_STEP_W, FM6P_ALG_H)) return FM6P_CTL_ALG_NEXT;
    if (rect_hit(x, y, FM6P_VOICE_X + FM6P_ALG_X + FM6P_ALG_STEP_W, FM6P_VOICE_Y + FM6P_ALG_Y,
                 FM6P_ALG_W - 2 * FM6P_ALG_STEP_W, FM6P_ALG_H)) return FM6P_CTL_ALG_PICK;

    /* 旋钮（卡片内） */
    const int16_t flat = fm6p_knob_at(x, y);
    if (flat >= 0) return flat;

    /* 算子卡标题行：点标题选卡（与算法图方框同一动作）。 */
    for (uint8_t op = 0; op < FM6P_OPS; op++) {
        int16_t ox, oy;
        fm6p_op_card_origin(op, &ox, &oy);
        if (rect_hit(x, y, ox, oy, FM6P_OP_W, 20)) return (int16_t)(FM6P_CTL_ALG_OP0 + op);
    }

    return FM6P_CTL_NONE;
}

/* ---- 菜单矩形 ------------------------------------------------------------ */
bool fm6p_menu_row_rect(uint8_t index, int16_t *x, int16_t *y, int16_t *w, int16_t *h)
{
    if (index >= FM6P_SLOTS) return false;
    const uint8_t col = (uint8_t)(index / FM6P_MENU_ROWS);
    const uint8_t row = (uint8_t)(index % FM6P_MENU_ROWS);
    if (col > 1u) return false;
    if (x != NULL) {
        *x = (int16_t)(FM6P_MENU_X + 20 + col * (FM6P_MENU_COL_W + FM6P_MENU_COL_GAP));
    }
    if (y != NULL) *y = (int16_t)(FM6P_MENU_Y + FM6P_MENU_TITLE_H + row * FM6P_MENU_ROW_H);
    if (w != NULL) *w = FM6P_MENU_COL_W;
    if (h != NULL) *h = FM6P_MENU_ROW_H;
    return true;
}

bool fm6p_alg_cell_rect(uint8_t index, int16_t *x, int16_t *y, int16_t *w, int16_t *h)
{
    if (index >= SLOOP_FM6_ALG_COUNT) return false;
    const uint8_t col = (uint8_t)(index % FM6P_ALG_MENU_COLS);
    const uint8_t row = (uint8_t)(index / FM6P_ALG_MENU_COLS);
    if (x != NULL) *x = (int16_t)(FM6P_ALG_MENU_X + col * FM6P_ALG_MENU_CELL_W);
    if (y != NULL) *y = (int16_t)(FM6P_ALG_MENU_Y + row * FM6P_ALG_MENU_CELL_H);
    if (w != NULL) *w = FM6P_ALG_MENU_CELL_W;
    if (h != NULL) *h = FM6P_ALG_MENU_CELL_H;
    return true;
}

void fm6p_slot_name(uint8_t index, char *buf, unsigned n)
{
    if (buf == NULL || n == 0u) return;
    if (index < FM6P_FACTORY_SLOTS) {
        snprintf(buf, n, "F%u", (unsigned)(index + 1u));
    } else if (index < FM6P_SLOTS) {
        snprintf(buf, n, "B%u", (unsigned)(index - FM6P_FACTORY_SLOTS + 1u));
    } else {
        snprintf(buf, n, "--");
    }
}
