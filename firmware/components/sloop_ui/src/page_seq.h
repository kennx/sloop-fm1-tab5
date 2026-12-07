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
/* 命中区（页面区相对坐标）：console TAP 与物理触摸共用同一命中模型与同一组动作函数——
 * 步号表头 / 鼓轨的格 / lane 名（Task 3）、控制条按钮 / 「未发送的 Store 草稿」对话框（Task 4）。 */

/* 鼓 lane 短名（上游 drums.c 的 LANE_SHORT）：Sequencer 页 lane 名列 / 状态行提示同源（原 TRANSPORT 页的 lane 标签已退役）。 */
const char *sloop_ui_seq_lane_name(uint8_t lane);
bool page_seq_tap(int16_t x, int16_t y, sloop_tap_result_t *out);
/* 诊断注入（console `UI SCROLL x y`；sloop_ui_test_scroll 持 LVGL 锁后调用）：滚动容器滚到 (x, y)。 */
void page_seq_scroll_to(int32_t x, int32_t y);
/* 键盘光标的步（页内局部态 0..63；console `UI ROLL`）。 */
uint8_t page_seq_cursor_step(void);
