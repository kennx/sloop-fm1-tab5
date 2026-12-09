/*
 * Drum synth 页的卡片/旋钮布局表与纯函数（5E-3 Task 14；sloop_ui 内部头文件）。
 *
 * 版式对齐 Sloop Go 的 DrumSynthScreen：TONE（11）/ NOISE（7）/ FILTER（5）/
 * OUTPUT（2 + CRUSH / S&H）四张自绘卡片 + 底部 16 lane 垫条。Tab5 的 FILTER 卡有
 * 5 个控件，但只有 4 个虚拟字段（ON 是 FLT_MODE 的 ALL 位）；CRUSH / S&H 是 kit 级
 * 伪控件（crush 的低/高 nibble）——合计 24 虚拟字段 + 2。
 *
 * 本文件与 dsyn_layout.c **不含 LVGL**：几何表、扁平序、命中矩形、写命令的位组合
 * 都是纯数据/纯函数，host 单测（scripts/knob-test.sh）与固件同源编译。页面在
 * page_dsyn.c；值文本与 LVGL 绘制留在页面（走 sloop_core_dsyn_text）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sloop_core.h"

#define DSYN_LAYOUT_CARDS 4
#define DSYN_LAYOUT_KNOBS 27
#define DSYN_LAYOUT_LANES 16

/* 卡片几何（页面区相对坐标；页面区 = 屏幕 y − UI_TAB_BAR_H=72）。 */
#define DSYN_CARD_PAD 8
#define DSYN_CARD_TITLE_H 28
#define DSYN_CELL_H 96
#define DSYN_NAME_H 16
#define DSYN_RING_CY 52
#define DSYN_RING_R 36
#define DSYN_RING_W 8

/* 页眉 / 动作卡 / lane 垫条（页面区相对坐标）。 */
#define DSYN_HEAD_Y 4
#define DSYN_HEAD_H 32
#define DSYN_TITLE_X 16
#define DSYN_TITLE_W 130
#define DSYN_KIT_X 150
#define DSYN_KIT_W 96
#define DSYN_NAME_X 254
#define DSYN_NAME_W 170
#define DSYN_RESET_X 432
#define DSYN_RESET_W 84
#define DSYN_STATUS_X 524
#define DSYN_STATUS_W 740

#define DSYN_ACTION_X 16
#define DSYN_ACTION_Y 44
#define DSYN_ACTION_W 1248
#define DSYN_ACTION_H 104

#define DSYN_BTN_Y 30
#define DSYN_BTN_H 32
#define DSYN_STORE_X 12
#define DSYN_STORE_W 92
#define DSYN_USE_X 112
#define DSYN_USE_W 180
#define DSYN_EDITNAME_X 300
#define DSYN_EDITNAME_W 180
#define DSYN_FROM_X 488
#define DSYN_FROM_W 170
#define DSYN_COPY_X 666
#define DSYN_COPY_W 76

#define DSYN_PADS_X 16
#define DSYN_PADS_Y 576
#define DSYN_PADS_H 64
#define DSYN_PAD_W 74
#define DSYN_PAD_PITCH 78

/* 旋钮种类：普通虚拟字段 / FLT_MODE 的 FILTER（低 2 位）/ ON（ALL 位）/
 * kit 级 CRUSH 低 nibble / S&H 高 nibble。 */
typedef enum {
    DSYN_LAYOUT_FIELD = 0,
    DSYN_LAYOUT_FLT,
    DSYN_LAYOUT_ALL,
    DSYN_LAYOUT_CRUSH,
    DSYN_LAYOUT_SH,
} dsyn_layout_kind_t;

typedef struct {
    uint8_t card;  /* 0..3 */
    uint8_t field; /* SLOOP_DSYN_*；CRUSH/SH 为 0xFF */
    uint8_t kind;  /* dsyn_layout_kind_t */
    int16_t min, max;
    const char *label; /* 屏幕标签（上游 DrumSynthScreen 的词） */
} dsyn_layout_knob_t;

typedef struct {
    const char *title;
    int16_t x, y, w, h;
    uint8_t cols;  /* 每行旋钮数 */
    uint8_t knobs; /* 本卡旋钮数 */
} dsyn_layout_card_t;

/* 一次写的形状：cmd 0 = 单虚拟字段（field/value），1 = kit 级 CRUSH（crush）。 */
typedef struct {
    uint8_t cmd;
    uint8_t field;
    int16_t value;
    uint8_t crush;
} dsyn_layout_cmd_t;

extern const dsyn_layout_card_t k_dsyn_layout_cards[DSYN_LAYOUT_CARDS];
extern const dsyn_layout_knob_t k_dsyn_layout_knobs[DSYN_LAYOUT_KNOBS];
extern const char *const k_dsyn_lane_names[DSYN_LAYOUT_LANES];

/* 旋钮的单元矩形/圆心（页面区相对坐标）；越界返回 false。 */
bool dsyn_layout_knob_rect(uint8_t flat, int16_t *x, int16_t *y, int16_t *w, int16_t *h);
bool dsyn_layout_knob_center(uint8_t flat, int16_t *cx, int16_t *cy);
/* 命中的旋钮扁平下标 / 卡片；-1 = 未命中。 */
int16_t dsyn_layout_knob_at(int16_t x, int16_t y);
int8_t dsyn_layout_card_at(int16_t x, int16_t y);
uint8_t dsyn_layout_card_of(uint8_t flat);
/* 扁平序移动（环绕）。 */
uint8_t dsyn_layout_flat_move(uint8_t from, int8_t delta);
/* 拖拽环带：24 ≤ r ≤ 46。 */
bool dsyn_layout_ring_hit(int32_t dx, int32_t dy);

/* 把「这个控件想变成 want」翻译成一条写命令（FILTER/ON 组合 FLT_MODE 的位，
 * CRUSH/S&H 组合 kit 级 crush 的 nibble）。field_value = 当前 FLT_MODE 原始值
 * （仅 FLT/ALL 用），crush = 当前 kit crush（仅 CRUSH/SH 用）。 */
void dsyn_layout_compose(uint8_t flat, int16_t field_value, uint8_t crush, int16_t want,
                         dsyn_layout_cmd_t *out);
