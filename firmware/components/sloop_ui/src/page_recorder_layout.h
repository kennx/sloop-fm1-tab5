/*
 * RECORDER 页（5E-6 Task 31）的纯几何、命中表与旋钮数学：无 LVGL / FreeRTOS，
 * host 单测（scripts/knob-test.sh）与固件同源编译。
 *
 * 坐标一律是**屏幕绝对坐标**（任务书 §页面契约 的 y 96/144/192/400/648 即此口径）；
 * 页面对象本身挂在页面区 (0, 16)（画布 1280×632，屏幕 y∈[88,720)），绘制时由
 * page_recorder.c 减去对象原点。命中入口 `page_recorder_layout_hit()` 收的是
 * 页面区相对坐标（与其它页的 `*_tap` 同口径，ui.c 已扣 72px 页签条），内部加回
 * REC_TAB_H。
 *
 * 版式：
 *  - 页眉 y∈[96,136)：`RECORDER` 标题 / `Rec|Stop` 按钮 / 计时 / `Test` / 右上状态徽章；
 *  - 设置行 y∈[144,184)：`NAME <prefix>` / `+ date` / 只读的格式·率·声道·介质·预计体积；
 *  - 三张旋钮卡 y∈[192,392)：Compressor 6（3×2）/ Limiter 2（1×2）/ Waveform 2（1×2），
 *    每卡头有 COMP / LIM 开关（Waveform 无开关）；
 *  - 四张分析器卡 y∈[400,640)：Spectrum / Waveform / Pan / Level，2×2，各带电源开关；
 *  - 底部 y∈[648,720)：动作状态行 + 目的地/监听/无卡提示。
 *
 * 旋钮：每格中心画环（半径 REC_RING_R），命中环带 [R−12, R+10]（与 DSYN 页同一套
 * 「中心与格角不响应」规则）；拖动 = 相对锚点的角度差，270° 扫角对应整个值域
 * （与 knob_math.h 的 KNOB_DRAG_SPAN_DEG 同值）。ZOOM 在对数域上换算（10 ms..60 s）。
 * 旋钮的值域是**服务字段的原始单位**（ratio10 / rel10 / ceil10 / limrel10 同
 * sloop_dyn_cfg_t；THR/ATK/KNEE/GAIN 本就是人读值；SPEED = %）。ZOOM 是页内纯显示量，
 * 原始单位取 **10 ms**（1 = 10 ms、6000 = 60 s；屏幕显示 ms / s，TAP 回显原始值）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <math.h>

/* 页签条高度（theme.h 的 UI_TAB_BAR_H；page_recorder.c 有静态断言比对） */
#define REC_TAB_H 72

#define REC_PAGE_W 1280
#define REC_PAGE_H 632
#define REC_PAGE_Y 88 /* 画布顶的屏幕 y；对象在页面区 (0, REC_PAGE_Y − REC_TAB_H) */

/* ---- 页眉 ---- */
#define REC_HEAD_Y 96
#define REC_HEAD_H 40
#define REC_TITLE_X 24
#define REC_TITLE_W 300
#define REC_BTN_X 360
#define REC_BTN_W 120
#define REC_BTN_H 40
#define REC_TIME_X 496
#define REC_TIME_W 100
#define REC_TEST_X 612
#define REC_TEST_W 140
#define REC_BADGE_X 1000
#define REC_BADGE_W 256
#define REC_RADIUS 8

/* ---- 设置行 ---- */
#define REC_SET_Y 144
#define REC_SET_H 40
#define REC_NAME_X 24
#define REC_NAME_W 220
#define REC_DATE_X 256
#define REC_DATE_W 140
#define REC_INFO_X 420
#define REC_INFO_W 836

/* ---- 三张旋钮卡（一排旋钮：Compressor 6 / Limiter 2 / Waveform 2） ---- */
#define REC_CARD_Y 192
#define REC_CARD_H 200
#define REC_CARD_PAD 8
#define REC_CARD_TITLE_H 26
#define REC_CARD_GRID_Y (REC_CARD_Y + REC_CARD_TITLE_H + 4) /* 222 */
#define REC_CARD_GRID_H (REC_CARD_H - REC_CARD_TITLE_H - 4 - REC_CARD_PAD) /* 162 */
#define REC_TOGGLE_W 56
#define REC_TOGGLE_H 22

#define REC_COMP_X 24
#define REC_COMP_W 700
#define REC_LIM_X 736
#define REC_LIM_W 260
#define REC_WAVE_X 1008
#define REC_WAVE_W 248

#define REC_KNOB_COMP 6u
#define REC_KNOB_LIM 2u
#define REC_KNOB_WAVE 2u
#define REC_KNOB_COUNT (REC_KNOB_COMP + REC_KNOB_LIM + REC_KNOB_WAVE) /* 10 */

#define REC_RING_R 40
#define REC_RING_MIN (REC_RING_R - 12) /* 28 */
#define REC_RING_MAX (REC_RING_R + 10) /* 50 */
#define REC_RING_CY 62                  /* 环心相对格顶（格高 162） */
#define REC_DRAG_SPAN_DEG 270           /* 整圈扫角 = 整个值域（同 knob_math.h） */

/* ---- 四张分析器卡（2×2） ---- */
#define REC_ANA_Y 400
#define REC_ANA_H 116
#define REC_ANA_GAP 8
#define REC_ANA_W 612
#define REC_ANA_X0 24
#define REC_ANA_X1 (REC_ANA_X0 + REC_ANA_W + REC_ANA_GAP) /* 644 */
#define REC_ANA_Y1 (REC_ANA_Y + REC_ANA_H + REC_ANA_GAP)  /* 524 */
#define REC_ANA_TITLE_H 26
#define REC_ANA_PLOT_Y (REC_ANA_Y + REC_ANA_TITLE_H + 4)
#define REC_ANA_PLOT_H (REC_ANA_H - REC_ANA_TITLE_H - 4 - REC_CARD_PAD) /* 78 */
#define REC_ANA_PLOT_PAD 8

/* ---- 底部 ---- */
#define REC_STATUS_Y 648
#define REC_STATUS_H 32
#define REC_HINT_Y 682
#define REC_HINT_H 38

/* 控件编号（= sloop_ui.h 的 SLOOP_REC_CTL_*；page_recorder.c 静态断言比对）。
 * 只增不重排：数值是脚本与日志的接口。 */
enum {
    REC_CTL_REC = 0,
    REC_CTL_STOP = 1,
    REC_CTL_TEST = 2,
    REC_CTL_DATE = 3,
    REC_CTL_NAME = 4,
    REC_CTL_COMP = 5,
    REC_CTL_LIM = 6,
    REC_CTL_KNOB = 7,
    REC_CTL_ANA = 8,
};

/* 命中种类（页内） */
enum {
    REC_HIT_NONE = 0,
    REC_HIT_REC,
    REC_HIT_TEST,
    REC_HIT_DATE,
    REC_HIT_NAME,
    REC_HIT_COMP,
    REC_HIT_LIM,
    REC_HIT_KNOB,
    REC_HIT_ANA,
};

/* 分析器下标（TAP 回显的 id） */
enum { REC_ANA_SPECTRUM = 0, REC_ANA_WAVE, REC_ANA_PAN, REC_ANA_LEVEL, REC_ANA_COUNT };

typedef struct {
    uint8_t kind;  /* REC_HIT_* */
    uint8_t index; /* KNOB = 扁平下标 0..9；ANA = 0..3；其余 0 */
} rec_hit_t;

/* 旋钮定义（值域 = 服务字段原始单位） */
typedef struct {
    const char *name; /* TAP 回显的 name= */
    int16_t min, max;
    uint8_t log; /* 1 = 对数域换算（ZOOM） */
} rec_knob_def_t;

static inline const rec_knob_def_t *rec_knob_def(uint8_t flat)
{
    static const rec_knob_def_t k_defs[REC_KNOB_COUNT] = {
        {"thr", -60, 0, 0},      /* thr_db */
        {"ratio", 10, 200, 0},   /* ratio10 */
        {"atk", 0, 100, 0},      /* atk_ms */
        {"rel", 1, 100, 0},      /* rel10 */
        {"knee", 0, 24, 0},      /* knee_db */
        {"gain", 0, 24, 0},      /* makeup_db */
        {"ceil", -60, 0, 0},     /* ceil10 */
        {"limrel", 1, 100, 0},   /* lim_rel10 */
        {"zoom", 1, 6000, 1},    /* 10 ms 单位（1 = 10 ms、6000 = 60 s；对数域） */
        {"speed", 5, 100, 0},    /* % */
    };
    return flat < REC_KNOB_COUNT ? &k_defs[flat] : NULL;
}

static inline const char *rec_ana_name(uint8_t id)
{
    static const char *const k_names[REC_ANA_COUNT] = {"spectrum", "wave", "pan", "level"};
    return id < REC_ANA_COUNT ? k_names[id] : "?";
}

static inline bool rec_in_rect(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw,
                               int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/* 旋钮格（扁平下标）的矩形：comp 3×2、lim 1×2、wave 1×2。越界 false。 */
static inline bool rec_knob_rect(uint8_t flat, int16_t *x, int16_t *y, int16_t *w, int16_t *h)
{
    int16_t cx, cw, ch, cols;
    uint8_t first, n;
    if (flat < REC_KNOB_COMP) {
        cx = REC_COMP_X;
        cw = REC_COMP_W;
        ch = REC_CARD_H;
        first = 0;
        n = REC_KNOB_COMP;
        cols = 6;
    } else if (flat < REC_KNOB_COMP + REC_KNOB_LIM) {
        cx = REC_LIM_X;
        cw = REC_LIM_W;
        ch = REC_CARD_H;
        first = REC_KNOB_COMP;
        n = REC_KNOB_LIM;
        cols = 2;
    } else if (flat < REC_KNOB_COUNT) {
        cx = REC_WAVE_X;
        cw = REC_WAVE_W;
        ch = REC_CARD_H;
        first = REC_KNOB_COMP + REC_KNOB_LIM;
        n = REC_KNOB_WAVE;
        cols = 2;
    } else {
        return false;
    }
    (void)ch;
    const int16_t cell_w = (int16_t)((cw - 2 * REC_CARD_PAD) / cols);
    const uint8_t slot = (uint8_t)(flat - first);
    if (slot >= n) return false;
    if (x != NULL) *x = (int16_t)(cx + REC_CARD_PAD + (slot % cols) * cell_w);
    if (y != NULL) *y = (int16_t)REC_CARD_GRID_Y;
    if (w != NULL) *w = cell_w;
    if (h != NULL) *h = REC_CARD_GRID_H;
    return true;
}

static inline bool rec_knob_center(uint8_t flat, int16_t *cx, int16_t *cy)
{
    int16_t x, y, w, h;
    if (!rec_knob_rect(flat, &x, &y, &w, &h)) return false;
    if (cx != NULL) *cx = (int16_t)(x + w / 2);
    if (cy != NULL) *cy = (int16_t)(y + REC_RING_CY);
    return true;
}

static inline bool rec_ring_hit(int32_t dx, int32_t dy)
{
    const int32_t r2 = dx * dx + dy * dy;
    return r2 >= REC_RING_MIN * REC_RING_MIN && r2 <= REC_RING_MAX * REC_RING_MAX;
}

/* 格子内的扁平下标；不在任何旋钮格里 −1（格内环外也算命中格子：页面据此设焦点）。 */
static inline int16_t rec_knob_at(int16_t x, int16_t y)
{
    for (uint8_t flat = 0; flat < REC_KNOB_COUNT; flat++) {
        int16_t rx, ry, rw, rh;
        if (!rec_knob_rect(flat, &rx, &ry, &rw, &rh)) continue;
        if (rec_in_rect(x, y, rx, ry, rw, rh)) return (int16_t)flat;
    }
    return -1;
}

static inline int16_t rec_clamp16(int32_t v, int16_t lo, int16_t hi)
{
    return (int16_t)(v < lo ? lo : v > hi ? hi : v);
}

/* 相对拖动的值换算：线性域 = anchor + Δ×span/270（四舍五入、两端钳位，与
 * knob_drag_value 同式）；对数域（ZOOM）= anchor × (max/min)^(Δ/270)（原始单位同滑块）。 */
static inline int16_t rec_knob_drag(uint8_t flat, int16_t anchor, int32_t delta_deg)
{
    const rec_knob_def_t *d = rec_knob_def(flat);
    if (d == NULL) return 0;
    if (d->log) {
        double a = anchor < d->min ? d->min : anchor > d->max ? d->max : anchor;
        double lo = (double)d->min;
        double hi = (double)d->max;
        const double frac = (double)delta_deg / (double)REC_DRAG_SPAN_DEG;
        double v = a * pow(hi / lo, frac);
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        return rec_clamp16((int32_t)(v + 0.5), d->min, d->max);
    }
    const int32_t range = (int32_t)d->max - d->min;
    if (range <= 0) return d->min;
    const int32_t num = delta_deg * range;
    const int32_t dv = num >= 0 ? (num + REC_DRAG_SPAN_DEG / 2) / REC_DRAG_SPAN_DEG
                                : -((-num + REC_DRAG_SPAN_DEG / 2) / REC_DRAG_SPAN_DEG);
    return rec_clamp16((int32_t)anchor + dv, d->min, d->max);
}

/* 键盘 / TAP 的 ±1 步：线性域 = 原始单位 ±1；对数域（ZOOM）= ×/÷1.1（一格 ≈10%，
 * 10 ms 与 60 s 两端都还能动，钳在两端）。 */
static inline int16_t rec_knob_step(uint8_t flat, int16_t value, int8_t delta)
{
    const rec_knob_def_t *d = rec_knob_def(flat);
    if (d == NULL) return 0;
    if (d->log) {
        double v = delta >= 0 ? (double)value * 1.1 : (double)value / 1.1;
        if (v < d->min) v = d->min;
        if (v > d->max) v = d->max;
        return rec_clamp16((int32_t)(v + 0.5), d->min, d->max);
    }
    return rec_clamp16((int32_t)value + delta, d->min, d->max);
}

/* 页内坐标命中（x = 屏幕 x，py = 页面区相对 y；内部加回页签条）。 */
static inline bool page_recorder_layout_hit(int16_t x, int16_t py, rec_hit_t *out)
{
    const int16_t y = (int16_t)(py + REC_TAB_H);
    rec_hit_t h = {.kind = REC_HIT_NONE, .index = 0};

    if (rec_in_rect(x, y, REC_BTN_X, REC_HEAD_Y, REC_BTN_W, REC_BTN_H)) {
        h.kind = REC_HIT_REC;
    } else if (rec_in_rect(x, y, REC_TEST_X, REC_HEAD_Y, REC_TEST_W, REC_BTN_H)) {
        h.kind = REC_HIT_TEST;
    } else if (rec_in_rect(x, y, REC_NAME_X, REC_SET_Y, REC_NAME_W, REC_SET_H)) {
        h.kind = REC_HIT_NAME;
    } else if (rec_in_rect(x, y, REC_DATE_X, REC_SET_Y, REC_DATE_W, REC_SET_H)) {
        h.kind = REC_HIT_DATE;
    } else if (rec_in_rect(x, y, REC_COMP_X + REC_COMP_W - REC_CARD_PAD - REC_TOGGLE_W,
                          REC_CARD_Y + 2, REC_TOGGLE_W, REC_TOGGLE_H)) {
        h.kind = REC_HIT_COMP;
    } else if (rec_in_rect(x, y, REC_LIM_X + REC_LIM_W - REC_CARD_PAD - REC_TOGGLE_W,
                          REC_CARD_Y + 2, REC_TOGGLE_W, REC_TOGGLE_H)) {
        h.kind = REC_HIT_LIM;
    } else {
        const int16_t flat = rec_knob_at(x, y);
        if (flat >= 0) {
            h.kind = REC_HIT_KNOB;
            h.index = (uint8_t)flat;
        } else {
            for (uint8_t id = 0; id < REC_ANA_COUNT; id++) {
                const int32_t ax = (id & 1u) ? REC_ANA_X1 : REC_ANA_X0;
                const int32_t ay = (id >= 2u) ? REC_ANA_Y1 : REC_ANA_Y;
                if (rec_in_rect(x, y, ax + REC_ANA_W - REC_CARD_PAD - REC_TOGGLE_W, ay + 2,
                                REC_TOGGLE_W, REC_TOGGLE_H)) {
                    h.kind = REC_HIT_ANA;
                    h.index = id;
                    break;
                }
            }
        }
    }
    if (h.kind == REC_HIT_NONE) return false;
    if (out != NULL) *out = h;
    return true;
}

/* 分析器卡矩形（绘制与像素锚点同源） */
static inline void rec_ana_rect(uint8_t id, int16_t *x, int16_t *y, int16_t *w, int16_t *h)
{
    if (x != NULL) *x = (id & 1u) ? REC_ANA_X1 : REC_ANA_X0;
    if (y != NULL) *y = (id >= 2u) ? REC_ANA_Y1 : REC_ANA_Y;
    if (w != NULL) *w = REC_ANA_W;
    if (h != NULL) *h = REC_ANA_H;
}

/* 分析器电源开关矩形 */
static inline void rec_ana_toggle_rect(uint8_t id, int16_t *x, int16_t *y)
{
    int16_t ax, ay;
    rec_ana_rect(id, &ax, &ay, NULL, NULL);
    if (x != NULL) *x = (int16_t)(ax + REC_ANA_W - REC_CARD_PAD - REC_TOGGLE_W);
    if (y != NULL) *y = (int16_t)(ay + 2);
}
