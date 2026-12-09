/*
 * Samples 页的几何与命中（5E-2 Task 10）。**纯数据**（无 LVGL），host 单测
 * scripts/knob-test.sh 与固件同源编译：绘制、触摸事件与 console TAP 都读这一张表，
 * 没有第二份坐标。
 *
 * 页面区相对坐标（绝对 y = 页面区 + UI_TAB_BAR_H = 72）。
 */
#pragma once

#include <stdint.h>

#include "sloop_sample_ctl.h"

#define SAMPLE_W 1280
#define SAMPLE_H (720 - 72)

/* 页眉 */
#define SAMPLE_TITLE_X 16
#define SAMPLE_TITLE_W 86
#define SAMPLE_SLOT_X 104
#define SAMPLE_SLOT_W 250
#define SAMPLE_NAME_X 360
#define SAMPLE_NAME_W 180
#define SAMPLE_SEND_X 548
#define SAMPLE_SEND_W 76
#define SAMPLE_PLAYON_LABEL_X 632
#define SAMPLE_PLAYON_LABEL_W 64
#define SAMPLE_PLAYON_X0 700
#define SAMPLE_PLAYON_W 44
#define SAMPLE_PLAYON_PITCH 48
#define SAMPLE_STATUS_X 852
#define SAMPLE_STATUS_W 412
#define SAMPLE_HEAD_Y 4
#define SAMPLE_HEAD_H 32

/* 引擎 6 槽卡 */
#define SAMPLE_ENG_Y 46
#define SAMPLE_ENG_H 60
#define SAMPLE_ENG_X0 16
#define SAMPLE_ENG_W 204
#define SAMPLE_ENG_PITCH 208

/* 主体卡 */
#define SAMPLE_CARD_X 16
#define SAMPLE_CARD_Y 112
#define SAMPLE_CARD_W 1248
#define SAMPLE_CARD_H 480

/* 卡内动作行 */
#define SAMPLE_OPEN_X 32
#define SAMPLE_OPEN_Y 120
#define SAMPLE_OPEN_W 108
#define SAMPLE_OPEN_H 32
#define SAMPLE_CLEAR_X 148
#define SAMPLE_CLEAR_W 100
/* Record 5s（5E-6 Task 30B）：FILES 模式下录 5 s UAC 采集进采样源。 */
#define SAMPLE_REC_X 256
#define SAMPLE_REC_Y 120
#define SAMPLE_REC_W 112
#define SAMPLE_REC_H 32
#define SAMPLE_MODE_Y 120
#define SAMPLE_MODE_W 84
#define SAMPLE_MODE_H 32
#define SAMPLE_FILES_X 1076
#define SAMPLE_CHOP_X 1172
#define SAMPLE_HINT_X 380
#define SAMPLE_HINT_W 666

/* FILES 面板 */
#define SAMPLE_USAGE_X 32
#define SAMPLE_USAGE_Y 162
#define SAMPLE_USAGE_W 900
#define SAMPLE_USAGE_H 14
#define SAMPLE_USAGE_TEXT_X 944
#define SAMPLE_USAGE_TEXT_W 288
#define SAMPLE_FILES_HDR_Y 182
#define SAMPLE_FILES_ROW_Y 206
#define SAMPLE_FILES_ROW_H 40
#define SAMPLE_FILES_ROW_PITCH 44
#define SAMPLE_FILES_ROWS 8
#define SAMPLE_COL_PLAY_X 36
#define SAMPLE_COL_PLAY_W 30
#define SAMPLE_COL_NAME_X 74
#define SAMPLE_COL_NAME_W 360
#define SAMPLE_COL_ROOT_X 440
#define SAMPLE_COL_ROOT_W 100
#define SAMPLE_COL_LOOP_X 548
#define SAMPLE_COL_LOOP_W 140
#define SAMPLE_COL_RANGE_X 696
#define SAMPLE_COL_RANGE_W 110
#define SAMPLE_COL_LEN_X 814
#define SAMPLE_COL_LEN_W 90
#define SAMPLE_COL_DEL_X 1196
#define SAMPLE_COL_DEL_W 44

/* CHOP 面板 */
#define SAMPLE_WAVE_X 32
#define SAMPLE_WAVE_Y 158
#define SAMPLE_WAVE_W 1216
#define SAMPLE_WAVE_H 160
#define SAMPLE_CHOP_INFO_Y 326
#define SAMPLE_CHOP_INFO_H 36
#define SAMPLE_CHOP_PLAY_X 36
#define SAMPLE_CHOP_PLAY_W 30
#define SAMPLE_KEEP_X 1060
#define SAMPLE_KEEP_W 80
#define SAMPLE_CHOP_DEL_X 1196
#define SAMPLE_CHOP_DEL_W 44

#define SAMPLE_LEN_Y 368
#define SAMPLE_LEN_H 32
#define SAMPLE_LEN_DN_X 36
#define SAMPLE_LEN_UP_X 1080
#define SAMPLE_LEN_FULL_X 1130
#define SAMPLE_LEN_FULL_W 80
#define SAMPLE_LEN_BAR_X 84
#define SAMPLE_LEN_BAR_W 820
#define SAMPLE_LEN_TEXT_X 912
#define SAMPLE_LEN_TEXT_W 160
#define SAMPLE_STEP_W 40

#define SAMPLE_POS_Y 404
#define SAMPLE_POS_H 32
#define SAMPLE_POS_X0 36
#define SAMPLE_POS_W 52
#define SAMPLE_POS_PITCH 58

#define SAMPLE_TOOL1_Y 444
#define SAMPLE_TOOL2_Y 484
#define SAMPLE_TOOL_H 32
#define SAMPLE_HITS_X 36
#define SAMPLE_HITS_W 110
#define SAMPLE_SENS_DN_X 152
#define SAMPLE_SENS_UP_X 188
#define SAMPLE_SENS_W 32
#define SAMPLE_GRID_X 280
#define SAMPLE_GRID_W 64
#define SAMPLE_EQUAL_X 422
#define SAMPLE_EQUAL_W 60
#define SAMPLE_EQN_DN_X 486
#define SAMPLE_EQN_UP_X 522
#define SAMPLE_EQN_W 32
#define SAMPLE_KEY_X 570
#define SAMPLE_KEY_W 50
#define SAMPLE_KEY_DN_X 624
#define SAMPLE_KEY_UP_X 660
#define SAMPLE_KEY_STEP_W 32
#define SAMPLE_MODE_X 36
#define SAMPLE_MODE2_W 140
#define SAMPLE_LOOP_X 180
#define SAMPLE_LOOP_W 80
#define SAMPLE_MAXLEN_X 264
#define SAMPLE_MAXLEN_W 100
#define SAMPLE_FIT_X 372
#define SAMPLE_FIT_W 80
#define SAMPLE_ALL_X 460
#define SAMPLE_ALL_W 80
#define SAMPLE_NONE_X 544
#define SAMPLE_NONE_W 80
#define SAMPLE_CLR_X 628
#define SAMPLE_CLR_W 80

/* 底部 chop 键垫 */
#define SAMPLE_PAD_Y 600
#define SAMPLE_PAD_H 44
#define SAMPLE_PAD_X0 16
#define SAMPLE_PAD_W 74
#define SAMPLE_PAD_PITCH 78

/* 下拉菜单（USR1..4 + Erase USR1..4）：菜单从页眉槽按钮下沿开始 */
#define SAMPLE_MENU_ROW_H 28
#define SAMPLE_MENU_ROWS 8

/* 文件选择器覆盖层 */
#define SAMPLE_PICK_X 200
#define SAMPLE_PICK_Y 150
#define SAMPLE_PICK_W 880
#define SAMPLE_PICK_H 400
#define SAMPLE_PICK_ROW_Y 190
#define SAMPLE_PICK_ROW_H 34
#define SAMPLE_PICK_ROWS 8
#define SAMPLE_PICK_CLOSE_X 1004
#define SAMPLE_PICK_CLOSE_Y 156
#define SAMPLE_PICK_CLOSE_W 64
#define SAMPLE_PICK_CLOSE_H 28

typedef struct {
    uint8_t mode;       /* 0 FILES / 1 CHOP */
    uint8_t files;      /* 源列表行数 */
    uint8_t marks;      /* chop 标记数 */
    uint8_t pads;       /* 键垫数 */
    uint8_t pick_open;  /* 文件选择器覆盖层 */
    uint8_t pick_count; /* 可点行数 */
    uint8_t menu_open;  /* 槽下拉菜单 */
} sample_layout_ctx_t;

typedef struct {
    uint8_t ctl;  /* sloop_sample_ctl_t；0xFF = miss */
    uint8_t row;  /* 行 / 序号 */
    int8_t d;     /* 方向（引擎卡 / 步进） */
    int16_t value; /* 波形 x 偏移（WAVE） */
} sample_layout_hit_t;

static inline int sample_layout_inside(int16_t x, int16_t y, int32_t bx, int32_t by, int32_t w,
                                       int32_t h)
{
    return x >= bx && x < bx + w && y >= by && y < by + h;
}

static inline sample_layout_hit_t page_sample_layout_hit(int16_t x, int16_t y,
                                                         const sample_layout_ctx_t *ctx)
{
    sample_layout_hit_t h = {.ctl = 0xFFu, .row = 0xFFu, .d = 0, .value = 0};
    if (ctx == NULL) return h;

    /* 覆盖层优先：文件选择器 → 槽下拉菜单 */
    if (ctx->pick_open) {
        if (sample_layout_inside(x, y, SAMPLE_PICK_CLOSE_X, SAMPLE_PICK_CLOSE_Y,
                                 SAMPLE_PICK_CLOSE_W, SAMPLE_PICK_CLOSE_H)) {
            h.ctl = SLOOP_SAMPLE_CTL_PICK_CLOSE;
            return h;
        }
        for (uint8_t i = 0; i < SAMPLE_PICK_ROWS && i < ctx->pick_count; i++) {
            if (sample_layout_inside(x, y, SAMPLE_PICK_X + 8,
                                     SAMPLE_PICK_ROW_Y + i * SAMPLE_PICK_ROW_H,
                                     SAMPLE_PICK_W - 16, SAMPLE_PICK_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_PICK_ROW;
                h.row = i;
                return h;
            }
        }
        return h;
    }
    if (ctx->menu_open) {
        for (uint8_t i = 0; i < SAMPLE_MENU_ROWS; i++) {
            if (sample_layout_inside(x, y, SAMPLE_SLOT_X, SAMPLE_HEAD_Y + SAMPLE_HEAD_H + 2 + i * SAMPLE_MENU_ROW_H,
                                     SAMPLE_SLOT_W, SAMPLE_MENU_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_SLOT_MENU;
                h.row = i; /* 0..3 选槽；4..7 = Erase USR1..4（页面用 d 区分） */
                h.d = i < 4u ? 0 : 1;
                return h;
            }
        }
        return h;
    }

    /* 页眉 */
    if (sample_layout_inside(x, y, SAMPLE_SLOT_X, SAMPLE_HEAD_Y, SAMPLE_SLOT_W, SAMPLE_HEAD_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_SLOT_MENU;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_NAME_X, SAMPLE_HEAD_Y, SAMPLE_NAME_W, SAMPLE_HEAD_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_NAME;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_SEND_X, SAMPLE_HEAD_Y, SAMPLE_SEND_W, SAMPLE_HEAD_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_SEND;
        return h;
    }
    for (uint8_t i = 0; i < 3; i++) {
        if (sample_layout_inside(x, y, SAMPLE_PLAYON_X0 + i * SAMPLE_PLAYON_PITCH, SAMPLE_HEAD_Y,
                                 SAMPLE_PLAYON_W, SAMPLE_HEAD_H)) {
            h.ctl = SLOOP_SAMPLE_CTL_PLAYON;
            h.row = i;
            return h;
        }
    }

    /* 引擎 6 槽卡：左 1/3 = −1、右 1/3 = +1、中段 = 只设焦点 */
    if (sample_layout_inside(x, y, SAMPLE_ENG_X0, SAMPLE_ENG_Y,
                             SAMPLE_ENG_PITCH * 6 - (SAMPLE_ENG_PITCH - SAMPLE_ENG_W), SAMPLE_ENG_H)) {
        const int cell = (x - SAMPLE_ENG_X0) / SAMPLE_ENG_PITCH;
        if (cell >= 0 && cell < 6) {
            const int rx = x - (SAMPLE_ENG_X0 + cell * SAMPLE_ENG_PITCH);
            h.ctl = SLOOP_SAMPLE_CTL_ENGINE;
            h.row = (uint8_t)cell;
            h.d = rx < SAMPLE_ENG_W / 3 ? -1 : rx >= (SAMPLE_ENG_W * 2) / 3 ? 1 : 0;
            return h;
        }
    }

    /* 卡内动作行 */
    if (sample_layout_inside(x, y, SAMPLE_OPEN_X, SAMPLE_OPEN_Y, SAMPLE_OPEN_W, SAMPLE_OPEN_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_OPEN;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_CLEAR_X, SAMPLE_OPEN_Y, SAMPLE_CLEAR_W, SAMPLE_OPEN_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_CLEAR;
        return h;
    }
    /* Record 5s 只在 FILES 模式画/命中（CHOP 模式下该矩形是提示文本区）。 */
    if (ctx->mode == 0u &&
        sample_layout_inside(x, y, SAMPLE_REC_X, SAMPLE_REC_Y, SAMPLE_REC_W, SAMPLE_REC_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_RECORD;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_FILES_X, SAMPLE_MODE_Y, SAMPLE_MODE_W, SAMPLE_MODE_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_FILES;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_CHOP_X, SAMPLE_MODE_Y, SAMPLE_MODE_W, SAMPLE_MODE_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_CHOP;
        return h;
    }

    if (ctx->mode == 0u) {
        for (uint8_t i = 0; i < SAMPLE_FILES_ROWS && i < ctx->files; i++) {
            const int32_t ry = SAMPLE_FILES_ROW_Y + i * SAMPLE_FILES_ROW_PITCH;
            if (!sample_layout_inside(x, y, SAMPLE_CARD_X + 8, ry, SAMPLE_CARD_W - 16,
                                      SAMPLE_FILES_ROW_H)) {
                continue;
            }
            h.row = i;
            if (sample_layout_inside(x, y, SAMPLE_COL_PLAY_X, ry, SAMPLE_COL_PLAY_W, SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_PLAY;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_ROOT_X, ry, 33, SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_ROOT_DN;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_ROOT_X + 67, ry, 33, SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_ROOT_UP;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_LOOP_X, ry, SAMPLE_COL_LOOP_W,
                                            SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_LOOP;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_RANGE_X, ry, 24, SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_LO_DN;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_RANGE_X + 24, ry, 32,
                                            SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_LO_UP;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_RANGE_X + 56, ry, 26,
                                            SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_HI_DN;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_RANGE_X + 82, ry, 28,
                                            SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_HI_UP;
            } else if (sample_layout_inside(x, y, SAMPLE_COL_DEL_X, ry, SAMPLE_COL_DEL_W,
                                            SAMPLE_FILES_ROW_H)) {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_DEL;
            } else {
                h.ctl = SLOOP_SAMPLE_CTL_FILE_PLAY;
            }
            return h;
        }
        return h;
    }

    /* CHOP：波形 / 信息行 / len / pos / 工具 / 键垫 */
    if (sample_layout_inside(x, y, SAMPLE_WAVE_X, SAMPLE_WAVE_Y, SAMPLE_WAVE_W, SAMPLE_WAVE_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_WAVE;
        h.value = (int16_t)(x - SAMPLE_WAVE_X);
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_CHOP_PLAY_X, SAMPLE_CHOP_INFO_Y, SAMPLE_CHOP_PLAY_W,
                             SAMPLE_CHOP_INFO_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_PAD;
        h.row = 0xFEu; /* 试听选中 chop */
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_KEEP_X, SAMPLE_CHOP_INFO_Y, SAMPLE_KEEP_W,
                             SAMPLE_CHOP_INFO_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_KEEP;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_CHOP_DEL_X, SAMPLE_CHOP_INFO_Y, SAMPLE_CHOP_DEL_W,
                             SAMPLE_CHOP_INFO_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_CHOP_DEL;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_LEN_DN_X, SAMPLE_LEN_Y, SAMPLE_STEP_W, SAMPLE_LEN_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_LEN_DN;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_LEN_UP_X, SAMPLE_LEN_Y, SAMPLE_STEP_W, SAMPLE_LEN_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_LEN_UP;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_LEN_FULL_X, SAMPLE_LEN_Y, SAMPLE_LEN_FULL_W, SAMPLE_LEN_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_FULL;
        return h;
    }
    for (uint8_t i = 0; i < 4; i++) {
        if (sample_layout_inside(x, y, SAMPLE_POS_X0 + i * SAMPLE_POS_PITCH, SAMPLE_POS_Y,
                                 SAMPLE_POS_W, SAMPLE_POS_H)) {
            h.ctl = i == 0 ? SLOOP_SAMPLE_CTL_POS_DN50
                    : i == 1 ? SLOOP_SAMPLE_CTL_POS_DN10
                    : i == 2 ? SLOOP_SAMPLE_CTL_POS_UP10
                             : SLOOP_SAMPLE_CTL_POS_UP50;
            return h;
        }
    }
    if (sample_layout_inside(x, y, SAMPLE_HITS_X, SAMPLE_TOOL1_Y, SAMPLE_HITS_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_HITS;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_SENS_DN_X, SAMPLE_TOOL1_Y, SAMPLE_SENS_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_SENS_DN;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_SENS_UP_X, SAMPLE_TOOL1_Y, SAMPLE_SENS_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_SENS_UP;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_GRID_X, SAMPLE_TOOL1_Y, SAMPLE_GRID_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_GRID;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_EQUAL_X, SAMPLE_TOOL1_Y, SAMPLE_EQUAL_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_EQUAL;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_EQN_DN_X, SAMPLE_TOOL1_Y, SAMPLE_EQN_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_EQUAL;
        h.d = -1;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_EQN_UP_X, SAMPLE_TOOL1_Y, SAMPLE_EQN_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_EQUAL;
        h.d = 1;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_KEY_DN_X, SAMPLE_TOOL1_Y, SAMPLE_KEY_STEP_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_KEY_DN;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_KEY_UP_X, SAMPLE_TOOL1_Y, SAMPLE_KEY_STEP_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_KEY_UP;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_MODE_X, SAMPLE_TOOL2_Y, SAMPLE_MODE2_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_MODE;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_LOOP_X, SAMPLE_TOOL2_Y, SAMPLE_LOOP_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_LOOP;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_MAXLEN_X, SAMPLE_TOOL2_Y, SAMPLE_MAXLEN_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_MAXLEN;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_FIT_X, SAMPLE_TOOL2_Y, SAMPLE_FIT_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_FIT;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_ALL_X, SAMPLE_TOOL2_Y, SAMPLE_ALL_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_ALL;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_NONE_X, SAMPLE_TOOL2_Y, SAMPLE_NONE_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_NONE;
        return h;
    }
    if (sample_layout_inside(x, y, SAMPLE_CLR_X, SAMPLE_TOOL2_Y, SAMPLE_CLR_W, SAMPLE_TOOL_H)) {
        h.ctl = SLOOP_SAMPLE_CTL_CLEAR_MARKS;
        return h;
    }
    for (uint8_t i = 0; i < SLOOP_SAMPLE_MAX_PADS && i < ctx->pads; i++) {
        if (sample_layout_inside(x, y, SAMPLE_PAD_X0 + i * SAMPLE_PAD_PITCH, SAMPLE_PAD_Y,
                                 SAMPLE_PAD_W, SAMPLE_PAD_H)) {
            h.ctl = SLOOP_SAMPLE_CTL_PAD;
            h.row = i;
            return h;
        }
    }
    return h;
}
