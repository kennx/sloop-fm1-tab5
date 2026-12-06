/* Live 页（sloop_ui 内部接口；5D-2 Task 4，规格 docs/superpowers/specs/2026-12-06-phase5d2-live-page-design.md §2/§3.2）。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

lv_obj_t *page_live_build(lv_obj_t *parent);
void page_live_update(const app_state_t *st);
void page_live_forget(void);
/* 命中与动作（console TAP 与物理触摸共用；页面区相对坐标）。瞬时控件的一次 TAP = 一次按下+松开。 */
bool page_live_tap(int16_t x, int16_t y, sloop_tap_result_t *out);
/* 释放按住态（按住滑出 / 测试 indev 取消与诊断静默的 INDEV_RESET / 离页 / console TAP 前 /
 * 断链恢复后的补 up）——LVGL 上下文的唯一出口，可重复调用。断链期间不在这里：update 只标记
 * 「恢复后补 up」，链路可用后再调本函数（`live_restore` 幂等）。 */
void page_live_release_all(void);
/* 模式切换的唯一入口（`sloop_ui_set_mode` 调它）：hold 互斥内先在有按住的**旧**执行端补 up、
 * 再 `state_set_mode`（互斥覆盖到切换返回），不碰 LVGL 对象（可在 REPL / 输入任务调用）。
 * 不这样做就会把旧端读到的原值当新端的 TRACK_PARAM 写出去。 */
void page_live_set_mode(app_mode_t mode);
/* punch 效果的短标签（27 项；console TAP 回显与屏幕同源，越界回 "?"）——公共声明在 sloop_ui.h。 */
const char *sloop_ui_live_fx_label(uint8_t fx);
