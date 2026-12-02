/* Device 页（sloop_ui 内部接口；5B-3，规格 §3.2）。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

lv_obj_t *page_device_build(lv_obj_t *parent);
void page_device_update(const app_state_t *st);
void page_device_forget(void);
