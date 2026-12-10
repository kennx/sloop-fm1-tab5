/*
 * 单页作用域的生命周期集合（5F D4 / spec §7.4；纯数据，无 LVGL/FreeRTOS）。
 *
 * 切页的顺序固定为「建目标页 → 隐藏全部 → 销毁 keep 之外所有已建/失败页」；
 * ui.c 的 destroy_all_pages() 用本函数决定销毁集合，host 单测（scripts/knob-test.sh）
 * 用同一张表验证「切页后其它页 built=0」。页状态值 = sloop_ui_page_state_t：
 * 0 unbuilt / 1 built / 2 failed。
 */
#pragma once

#include <stdint.h>

#include "sloop_state.h"

/* state 至少 APP_STATE_PAGES 项；out 至少 APP_STATE_PAGES 项。
 * 返回要销毁的页数：keep 之外所有 state != 0 的页（失败页的半成品也回收）。 */
static inline uint8_t page_scope_destroy_set(const uint8_t *state, uint8_t keep,
                                             uint8_t out[APP_STATE_PAGES])
{
    uint8_t n = 0;
    for (uint8_t page = 0; page < APP_STATE_PAGES; page++) {
        if (page == keep || state[page] == 0) continue;
        out[n++] = page;
    }
    return n;
}
