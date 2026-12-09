/*
 * PATTERNS 页（5E-5 Task 24）的纯几何与命中表：无 LVGL / FreeRTOS，host 单测
 * （scripts/knob-test.sh）与固件同源编译。
 *
 * 页面区（屏幕坐标减去 ui.c 的 72px 页签条）1280×648：
 *  - 页眉 y∈[4,40)：`MIDI patterns` + `Piano roll` / `Drums` 两个 chip；
 *  - 列表 y∈[56,644)：8 行可见（行高 70、间距 4），每行 = 缩略图 + 名字 + `steps · notes`
 *    + Load / Rename / Delete 三个按钮；滚动后行 0 = 列表第 s_first 项。
 * 页面自绘（单对象）与 TAP 命中都只取本文件的宏，禁止另抄坐标。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PAT_PAGE_W 1280
#define PAT_PAGE_H 648

/* 页眉 */
#define PAT_TITLE_X 24
#define PAT_TITLE_Y 4
#define PAT_TITLE_W 360
#define PAT_TITLE_H 36
#define PAT_CHIP_Y 8
#define PAT_CHIP_H 32
#define PAT_CHIP_X0 430
#define PAT_CHIP_W 160
#define PAT_CHIP_GAP 12
#define PAT_STATUS_X 780
#define PAT_STATUS_Y 8
#define PAT_STATUS_W 476
#define PAT_STATUS_H 32

/* 列表与行（页面区相对坐标） */
#define PAT_LIST_X0 16
#define PAT_LIST_Y0 56
#define PAT_ROW_W 1248
#define PAT_ROW_H 70
#define PAT_ROW_GAP 4
#define PAT_ROW_PITCH (PAT_ROW_H + PAT_ROW_GAP)
#define PAT_VISIBLE 8

/* 缩略图 / 文本 / 按钮（行内坐标） */
#define PAT_THUMB_X 8
#define PAT_THUMB_Y 8
#define PAT_THUMB_W 208
#define PAT_THUMB_H 54
#define PAT_NAME_X 228
#define PAT_NAME_Y 8
#define PAT_NAME_W 640
#define PAT_NAME_H 24
#define PAT_INFO_Y 36
#define PAT_INFO_H 18
#define PAT_BTN_X0 912
#define PAT_BTN_Y 17
#define PAT_BTN_W 96
#define PAT_BTN_H 36
#define PAT_BTN_PITCH 104

/* 命中动作（console 回显 `action=` 的数值接口；只增不重排）。 */
enum {
    PAT_ACT_SELECT = 0,
    PAT_ACT_LOAD = 1,
    PAT_ACT_RENAME = 2,
    PAT_ACT_DELETE = 3,
    PAT_ACT_KIND = 4,
};

typedef struct {
    uint8_t kind;   /* 0 piano / 1 drum（kind chip 为目标种类，行内为当前种类） */
    uint8_t row;    /* 列表绝对下标（0 起；kind chip / 越界 = 0xFF） */
    uint8_t action; /* PAT_ACT_* */
} pat_hit_t;

static inline bool pat_in_rect(int16_t x, int16_t y, int32_t rx, int32_t ry, int32_t rw,
                               int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/* 页内坐标命中（调用方 = page_patterns_tap；y 已减掉页签条）。
 * count = 当前种类的项数，first = 列表顶行对应的绝对下标。 */
static inline bool page_patterns_layout_hit(int16_t x, int16_t y, uint8_t kind, uint8_t count,
                                            uint8_t first, pat_hit_t *out)
{
    if (pat_in_rect(x, y, PAT_CHIP_X0, PAT_CHIP_Y, PAT_CHIP_W, PAT_CHIP_H)) {
        if (out != NULL) *out = (pat_hit_t){.kind = 0, .row = 0xFFu, .action = PAT_ACT_KIND};
        return true;
    }
    if (pat_in_rect(x, y, PAT_CHIP_X0 + PAT_CHIP_W + PAT_CHIP_GAP, PAT_CHIP_Y, PAT_CHIP_W,
                    PAT_CHIP_H)) {
        if (out != NULL) *out = (pat_hit_t){.kind = 1, .row = 0xFFu, .action = PAT_ACT_KIND};
        return true;
    }

    for (uint8_t r = 0; r < PAT_VISIBLE; r++) {
        const int32_t ry = PAT_LIST_Y0 + (int32_t)r * PAT_ROW_PITCH;
        if (y < ry || y >= ry + PAT_ROW_H) continue;
        if (x < PAT_LIST_X0 || x >= PAT_LIST_X0 + PAT_ROW_W) return false;
        const uint16_t index = (uint16_t)first + r;
        if (index >= count) return false;
        uint8_t action = PAT_ACT_SELECT;
        if (x >= PAT_LIST_X0 + PAT_BTN_X0 && x < PAT_LIST_X0 + PAT_BTN_X0 + PAT_BTN_W) {
            action = PAT_ACT_LOAD;
        } else if (x >= PAT_LIST_X0 + PAT_BTN_X0 + PAT_BTN_PITCH &&
                   x < PAT_LIST_X0 + PAT_BTN_X0 + PAT_BTN_PITCH + PAT_BTN_W) {
            action = PAT_ACT_RENAME;
        } else if (x >= PAT_LIST_X0 + PAT_BTN_X0 + 2 * PAT_BTN_PITCH &&
                   x < PAT_LIST_X0 + PAT_BTN_X0 + 2 * PAT_BTN_PITCH + PAT_BTN_W) {
            action = PAT_ACT_DELETE;
        }
        if (action != PAT_ACT_SELECT) {
            /* 按钮只在行内的 y 带里；行内其余位置仍是选中。 */
            const int32_t by = ry + PAT_BTN_Y;
            if (y < by || y >= by + PAT_BTN_H) action = PAT_ACT_SELECT;
        }
        if (out != NULL) *out = (pat_hit_t){.kind = kind, .row = (uint8_t)index, .action = action};
        return true;
    }
    return false;
}
