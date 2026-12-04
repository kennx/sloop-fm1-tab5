/* Sequencer 页（sloop_ui 内部接口；5D-1a，规格 docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md §3.6）。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

lv_obj_t *page_seq_build(lv_obj_t *parent);
void page_seq_update(const app_state_t *st);
void page_seq_forget(void);
/* 命中区（页面区相对坐标）：console TAP 与物理触摸 CLICKED 共用。5D-1a Task 2 页面只读，
 * 没有命中区 ⇒ 恒 false（miss）；鼓格手势与控制条按钮在 Task 3 / Task 4 接入。 */
bool page_seq_tap(int16_t x, int16_t y, sloop_tap_result_t *out);
