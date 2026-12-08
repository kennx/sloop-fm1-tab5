/*
 * FM6 页的几何/控件表与纯函数（5E-4 Task 19；sloop_ui 内部头文件）。
 *
 * 版式对齐 Sloop Go 的 4.png / Fm6Screen.kt：页眉（`FM6 patches` + Live/Store 芯片 +
 * 状态字）+ 库条卡（Track 三轨 chip / Read / Send / Slot 下拉 / Load / Store / Use /
 * Erase / Switch）+ Voice 卡（NAME / Init / Random / Random+ / 算法链图 / ALG / FB /
 * TRNSP / OKS）+ 6 张算子卡（每卡 21 旋钮 + EG 曲线）+ LFO / PITCH EG 并排卡。
 *
 * Tab5 是 1280×648 的固定页面区（不像手机可以上下滚）：6 张算子卡排成 2 行 × 3 列，
 * 每卡 3 行旋钮（8 + 8 + 5，最后一行的 3 个空位放 EG 曲线）。所有控件画在卡对象内，
 * 命中矩形与本表同源（页面 `page_fm6p.c` 只负责绘制/动作）。
 *
 * 本文件与 page_fm6p_layout.c **不含 LVGL**：几何表、扁平序、命中矩形、旋钮字段表
 * 都是纯数据/纯函数，host 单测（scripts/knob-test.sh）与固件同源编译。
 * 坐标 = 页面区相对坐标（页面区 = 屏幕 y − UI_TAB_BAR_H = 72）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "fm6_alg_layout.h"
#include "sloop_core.h"

#define FM6P_PAGE_W 1280
#define FM6P_PAGE_H 648

#define FM6P_OPS 6
#define FM6P_OP_FIELDS SLOOP_FM6_OP_FIELDS /* 21 */
#define FM6P_OP_KNOBS (FM6P_OPS * FM6P_OP_FIELDS)
#define FM6P_VOICE_KNOBS 3
#define FM6P_LFO_KNOBS 7
#define FM6P_PEG_KNOBS 8
#define FM6P_KNOBS (FM6P_OP_KNOBS + FM6P_VOICE_KNOBS + FM6P_LFO_KNOBS + FM6P_PEG_KNOBS)

#define FM6P_FACTORY_SLOTS 8
#define FM6P_BANK_SLOTS 27
#define FM6P_SLOTS (FM6P_FACTORY_SLOTS + FM6P_BANK_SLOTS)

/* ---------------- 页眉 / 状态行（页面区相对坐标） ---------------- */
#define FM6P_TITLE_X 16
#define FM6P_TITLE_Y 4
#define FM6P_TITLE_W 200
#define FM6P_TITLE_H 28
#define FM6P_CHIP_Y 4
#define FM6P_CHIP_H 28
#define FM6P_LIVE_X 232
#define FM6P_MODE_W 72
#define FM6P_STORE_X 312
#define FM6P_STORE_W 80
#define FM6P_STATE_X 1000
#define FM6P_STATE_W 264
#define FM6P_STATUS_X 16
#define FM6P_STATUS_Y 36
#define FM6P_STATUS_W 1248
#define FM6P_STATUS_H 18

/* ---------------- 库条卡 ---------------- */
#define FM6P_LIB_X 8
#define FM6P_LIB_Y 58
#define FM6P_LIB_W 1264
#define FM6P_LIB_H 100

#define FM6P_LIB_LABEL_X 12
#define FM6P_LIB_LABEL_W 56
#define FM6P_LIB_ROW1_Y 6
#define FM6P_LIB_ROW2_Y 42
#define FM6P_LIB_BTN_H 30
#define FM6P_LIB_TRACK_X 72
#define FM6P_LIB_TRACK_W 100
#define FM6P_LIB_TRACK_PITCH 104
#define FM6P_LIB_READ_X 396
#define FM6P_LIB_READ_W 140
#define FM6P_LIB_SEND_X 544
#define FM6P_LIB_SEND_W 140
#define FM6P_LIB_SLOT_X 72
#define FM6P_LIB_SLOT_W 250
#define FM6P_LIB_LOAD_X 330
#define FM6P_LIB_LOAD_W 150
#define FM6P_LIB_STORE_X 488
#define FM6P_LIB_STORE_W 140
#define FM6P_LIB_USE_X 636
#define FM6P_LIB_USE_W 150
#define FM6P_LIB_ERASE_X 794
#define FM6P_LIB_ERASE_W 90
#define FM6P_LIB_HINT_X 12
#define FM6P_LIB_HINT_Y 70
#define FM6P_LIB_HINT_W 760
#define FM6P_LIB_HINT_H 28
#define FM6P_LIB_SWITCH_X 790
#define FM6P_LIB_SWITCH_Y 68
#define FM6P_LIB_SWITCH_W 280
#define FM6P_LIB_SWITCH_H 30

/* ---------------- Voice 卡 ---------------- */
#define FM6P_VOICE_X 8
#define FM6P_VOICE_Y 164
#define FM6P_VOICE_W 1264
#define FM6P_VOICE_H 120

#define FM6P_NAME_LABEL_X 12
#define FM6P_NAME_LABEL_Y 8
#define FM6P_NAME_LABEL_W 52
#define FM6P_NAME_BOX_X 66
#define FM6P_NAME_BOX_Y 4
#define FM6P_NAME_BOX_W 250
#define FM6P_NAME_BOX_H 32
#define FM6P_INIT_X 12
#define FM6P_INIT_W 80
#define FM6P_RANDOM_X 100
#define FM6P_RANDOM_W 116
#define FM6P_RANDOM_PLUS_X 224
#define FM6P_RANDOM_PLUS_W 116
#define FM6P_VOICE_BTN_Y 52
#define FM6P_VOICE_BTN_H 32
#define FM6P_DIAG_X 360
#define FM6P_DIAG_Y 6
#define FM6P_DIAG_W 340
#define FM6P_DIAG_H 108
#define FM6P_ALG_X 720
#define FM6P_ALG_Y 6
#define FM6P_ALG_W 250
#define FM6P_ALG_H 32
#define FM6P_ALG_STEP_W 32
#define FM6P_VOICE_KNOB_X 990
#define FM6P_VOICE_KNOB_W 86
#define FM6P_VOICE_KNOB_Y 36
#define FM6P_VOICE_KNOB_H 80

/* ---------------- 六张算子卡（2 行 × 3 列） ---------------- */
#define FM6P_OPS_X0 8
#define FM6P_OPS_Y0 290
#define FM6P_OP_W 418
#define FM6P_OP_H 132
#define FM6P_OP_PITCH_X 427
#define FM6P_OP_PITCH_Y 136

/* 卡内：标题行 22px，三行旋钮（8 + 8 + 5），最后一行空位放 EG 曲线 */
#define FM6P_CARD_PAD_X 9
#define FM6P_CELL_W 50
#define FM6P_CELL_H 36
#define FM6P_ROW_Y0 22
#define FM6P_RING_CY 22
#define FM6P_RING_R 11
#define FM6P_RING_W 3
#define FM6P_EG_X 259
#define FM6P_EG_Y 94
#define FM6P_EG_W 150
#define FM6P_EG_H 34

/* ---------------- LFO / PITCH EG ---------------- */
#define FM6P_LFO_X 8
#define FM6P_LFO_Y 564
#define FM6P_LFO_W 620
#define FM6P_LFO_H 80
#define FM6P_PEG_X 636
#define FM6P_PEG_Y 564
#define FM6P_PEG_W 636
#define FM6P_PEG_H 80
#define FM6P_BLOCK_TITLE_H 22
#define FM6P_BLOCK_CELL_H 52
#define FM6P_BLOCK_RING_CY 28
#define FM6P_BLOCK_RING_R 15
#define FM6P_LFO_CELL_W 86
#define FM6P_PEG_CELL_W 77

/* ---------------- 槽/算法选择浮层（菜单对象） ---------------- */
#define FM6P_MENU_X 300
#define FM6P_MENU_Y 104
#define FM6P_MENU_W 680
#define FM6P_MENU_TITLE_H 30
#define FM6P_MENU_ROW_H 27
#define FM6P_MENU_ROWS 18
#define FM6P_MENU_COL_W 320
#define FM6P_MENU_COL_GAP 20

/* ALG 选择器：8 列 × 4 行数字格 */
#define FM6P_ALG_MENU_X 300
#define FM6P_ALG_MENU_Y 140
#define FM6P_ALG_MENU_COLS 8
#define FM6P_ALG_MENU_ROWS 4
#define FM6P_ALG_MENU_CELL_W 84
#define FM6P_ALG_MENU_CELL_H 100

/* 控件命中编号（函数返回 int16_t；< 200 = 旋钮扁平下标） */
enum {
    FM6P_CTL_NONE = -1,
    FM6P_CTL_LIVE = 200,
    FM6P_CTL_STORE_MODE,
    FM6P_CTL_TRACK0,
    FM6P_CTL_TRACK1,
    FM6P_CTL_TRACK2,
    FM6P_CTL_READ,
    FM6P_CTL_SEND,
    FM6P_CTL_SLOT,
    FM6P_CTL_LOAD,
    FM6P_CTL_STORE,
    FM6P_CTL_USE,
    FM6P_CTL_ERASE,
    FM6P_CTL_SWITCH,
    FM6P_CTL_NAME,
    FM6P_CTL_INIT,
    FM6P_CTL_RANDOM,
    FM6P_CTL_RANDOM_PLUS,
    FM6P_CTL_ALG_PREV,
    FM6P_CTL_ALG_NEXT,
    FM6P_CTL_ALG_PICK,
    FM6P_CTL_ALG_OP0, /* +0..5 */
    FM6P_CTL_MENU_ROW0 = 240, /* +0..34（槽菜单） / +0..31（ALG 菜单） */
};

typedef struct {
    uint8_t op;        /* 0..5 算子块 / SLOOP_FM6_GLOBAL_OP = 6 全局 */
    uint8_t field;     /* 字段号（op 0..5 = 0..20；op 6 = 0..18） */
    const char *label; /* 屏幕标签（上游 Fm6Screen 的词） */
} fm6p_knob_t;

typedef struct {
    int16_t cx[FM6P_OPS];
    int16_t cy[FM6P_OPS];
    int16_t cell;
    int16_t box;
    int16_t bus_y;
} fm6p_alg_geom_t;

/* 144 个可编辑旋钮的扁平序：0..125 = 6 张算子卡（每卡 21），126..128 = Voice 的
 * FB/TRNSP/OKS，129..135 = LFO（WAVE/SPD/DLY/SYNC/PMD/AMD/PMS），136..143 = PEG。 */
extern const fm6p_knob_t k_fm6p_knobs[FM6P_KNOBS];

/* 上游 `Fm6.INIT_PK`（128B packed；Init 按钮用它还原）。逐字节抄自
 * third_party/sloop-fm1-go/.../proto/Fm6.kt（与固件生成的 FM6_INIT 同源）。 */
extern const uint8_t k_fm6p_init_packed[SLOOP_FM6_PACKED];

/* 第 op 张算子卡的页面区左上角（0..5）。 */
void fm6p_op_card_origin(uint8_t op, int16_t *x, int16_t *y);
/* 旋钮扁平下标的单元矩形/圆心（页面区相对坐标）；越界返回 false。 */
bool fm6p_knob_rect(uint8_t flat, int16_t *x, int16_t *y, int16_t *w, int16_t *h);
bool fm6p_knob_center(uint8_t flat, int16_t *cx, int16_t *cy);
int16_t fm6p_knob_radius(uint8_t flat);
/* 命中的旋钮扁平下标（整个单元，含标签）/ -1。 */
int16_t fm6p_knob_at(int16_t x, int16_t y);
/* 拖拽环带（相对圆心）：按该旋钮半径的 0.65r..1.45r。 */
bool fm6p_ring_hit(uint8_t flat, int32_t dx, int32_t dy);
/* 焦点移动（在 0..143 内环绕）。 */
uint8_t fm6p_flat_move(uint8_t from, int8_t delta);

/* 页面控件命中（库条/页眉/Voice/算法图/旋钮）；< 200 = 旋钮扁平下标。 */
int16_t fm6p_control_at(int16_t x, int16_t y);

/* 算法链图几何（与 Fm6Diagram.kt 同一摆位规则；x 是半列）。 */
void fm6p_alg_geom(uint8_t alg, fm6p_alg_geom_t *out);
/* 命中的算子（1..6）/ 0 = 未命中（命中格 = 中心 ± cell/2，与上游 detectTapGestures 同）。 */
uint8_t fm6p_alg_op_at_alg(uint8_t alg, int16_t x, int16_t y);

/* 槽菜单的行矩形（index 0..34；两列 × 18 行）与 ALG 菜单的格子矩形。 */
bool fm6p_menu_row_rect(uint8_t index, int16_t *x, int16_t *y, int16_t *w, int16_t *h);
bool fm6p_alg_cell_rect(uint8_t index, int16_t *x, int16_t *y, int16_t *w, int16_t *h);

/* 槽名：0..7 = F1..F8，8..34 = B1..B27。 */
void fm6p_slot_name(uint8_t index, char *buf, unsigned n);
