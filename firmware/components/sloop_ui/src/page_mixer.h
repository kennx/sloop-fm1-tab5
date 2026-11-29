/* Mixer 页（sloop_ui 内部接口；5B-2，规格 §3）。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

lv_obj_t *page_mixer_build(lv_obj_t *parent);
void page_mixer_update(const app_state_t *st);
void page_mixer_forget(void);
bool page_mixer_tap(int16_t x, int16_t y, sloop_tap_result_t *out);
