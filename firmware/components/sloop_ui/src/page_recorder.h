/* Recorder 页（sloop_ui 内部接口；5E-6 Task 31，规格 §2.5/§3.1）。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

lv_obj_t *page_recorder_build(lv_obj_t *parent);
void page_recorder_update(const app_state_t *st);
void page_recorder_forget(void);
/* 命中与动作（console TAP 与物理触摸 CLICKED 共用；页面区相对坐标）。 */
bool page_recorder_tap(int16_t x, int16_t y, sloop_tap_result_t *out);
/* 状态行文本（console `TAP -> REC action=… status="…"` 与屏幕同源）。 */
const char *sloop_ui_recorder_status_text(void);
/* 旋钮名 / 分析器名（console 回显的 name= / id=）。 */
const char *sloop_ui_recorder_knob_name(uint8_t flat);
const char *sloop_ui_recorder_ana_name(uint8_t id);
