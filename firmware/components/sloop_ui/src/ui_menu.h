/*
 * 页序纯数据表（5F D5；sloop_ui 内部头文件，不依赖 LVGL/FreeRTOS）。
 *
 * 菜单顺序 = `TAB` 扁平轮转 = `UI MEM` 行序的唯一来源：
 *   X(页 id, 菜单全名, console 页名)
 * 页 id 用 sloop_state.h 的 app_page_t，不写死数字。ui.c 的
 * sloop_ui_page_order_next() 只查本表（未注册页跳过）；ui_menu_page_at() 越界回 0xFF，
 * ui_menu_index_of() 未知页回 -1。启动页/ESC 落点仍是 SEQUENCER。
 */
#pragma once

#include <stdint.h>

#include "sloop_state.h"

#define UI_MENU_LIST(X)                                                              \
    X(APP_PAGE_SEQUENCER, "SEQ", "seq")                                              \
    X(APP_PAGE_LIVE, "LIVE", "live")                                                 \
    X(APP_PAGE_PATTERNS, "PATTERNS", "patterns")                                     \
    X(APP_PAGE_SONG, "SONG", "song")                                                 \
    X(APP_PAGE_ANALOG, "SOUND", "sound")                                             \
    X(APP_PAGE_TRACKS, "MIXER", "mixer")                                             \
    X(APP_PAGE_SAMPLE, "SAMPLE", "sample")                                           \
    X(APP_PAGE_DSYN, "DSYN", "dsyn")                                                 \
    X(APP_PAGE_FM6P, "FM6P", "fm6p")                                                 \
    X(APP_PAGE_TOOLS, "TOOLS", "tools")                                              \
    X(APP_PAGE_PROJECTS, "PROJECTS", "projects")                                     \
    X(APP_PAGE_PRESETS, "PRESETS", "presets")                                        \
    X(APP_PAGE_SYSTEM, "SYSTEM", "system")                                           \
    X(APP_PAGE_DEVICE, "DEVICE", "device")                                           \
    X(APP_PAGE_RECORDER, "RECORDER", "recorder")

#define UI_MENU_X_COUNT(ID, NAME, CMD) 1 +
#define UI_MENU_COUNT (0 + UI_MENU_LIST(UI_MENU_X_COUNT) 0)

#define UI_MENU_X_ID(ID, NAME, CMD) (uint8_t)(ID),

/* 第 n 项页 id（0 起）；n ≥ UI_MENU_COUNT 回 0xFF。 */
static inline uint8_t ui_menu_page_at(uint8_t n)
{
    static const uint8_t pages[] = {UI_MENU_LIST(UI_MENU_X_ID)};
    return n < UI_MENU_COUNT ? pages[n] : 0xFF;
}

#define UI_MENU_X_NAME(ID, NAME, CMD) NAME,

/* 第 n 项的菜单全名（菜单行文字；5F D3）；越界回 NULL。 */
static inline const char *ui_menu_name_at(uint8_t n)
{
    static const char *const names[] = {UI_MENU_LIST(UI_MENU_X_NAME)};
    return n < UI_MENU_COUNT ? names[n] : NULL;
}

#define UI_MENU_X_CMD(ID, NAME, CMD) CMD,

/* 第 n 项的 console 页名（`UI MENU` 回显用）；越界回 NULL。 */
static inline const char *ui_menu_cmd_at(uint8_t n)
{
    static const char *const cmds[] = {UI_MENU_LIST(UI_MENU_X_CMD)};
    return n < UI_MENU_COUNT ? cmds[n] : NULL;
}

/* 页 id 在表里的下标；未知页回 -1。 */
static inline int ui_menu_index_of(uint8_t page)
{
    static const uint8_t pages[] = {UI_MENU_LIST(UI_MENU_X_ID)};
    for (uint8_t i = 0; i < UI_MENU_COUNT; i++) {
        if (pages[i] == page) return (int)i;
    }
    return -1;
}
