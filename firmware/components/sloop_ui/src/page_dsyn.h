/*
 * DSYN 鼓合成编辑页（sloop_ui 内部头文件；5E-3 Task 14）。
 *
 * 一页 = 页眉（`Drum synth` / SYNn / kit 名 / Reset / 状态行）+ 动作卡（Store 横幅、
 * Store / Use on drum track / 名字输入 / From + Copy）+ 四张自绘参数卡（TONE 11 /
 * NOISE 7 / FILTER 5 / OUTPUT 2 + CRUSH / S&H）+ 底部 16 lane 垫条。几何与组合写规则
 * 在 dsyn_layout.{h,c}（纯数据/纯函数，host 单测）；卡片/垫条各自只有 1 个 LVGL 对象。
 *
 * 值路径：读 `sloop_ui_dsyn_*`（LOCAL = core 的 4 kit，COMPANION = fm1_state 缓存）；
 * 写一条状态层命令：单字段 `CMD_DSYN_SET`、CRUSH/S&H `CMD_DSYN_CRUSH`、name
 * `CMD_DSYN_HEAD`、Copy `CMD_DSYN_LOAD_KIT`、Reset `CMD_DSYN_RESET_LANE`、Store
 * `CMD_DSYN_STORE`、lane 试听 `CMD_DSYN_AUDITION`、Use = 选鼓轨 + `CMD_SET_PARAM(P_E0)`。
 * 拖动中的 80 ms 防抖与松手 flush 由执行端 / `sloop_ui_dsyn_flush()` 负责。
 *
 * 线程：build/update/tap/forget 由 ui.c 在 LVGL 锁内调用；`sloop_ui_dsyn_*` 键盘路由在
 * 输入任务上下文（不取 LVGL 锁，只写状态层/页内局部态，控件由 30ms 定时器刷新）；
 * `page_dsyn_status_text` 可从 console（REPL 任务）调用（内部临界区拷贝）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

/* 页构建/刷新（ui_page_t 的 build/update）。 */
lv_obj_t *page_dsyn_build(lv_obj_t *parent);
void page_dsyn_update(const app_state_t *st);
/* 页面控件已销毁（组作用域 / 强制失败重建）：清本页控件指针（状态文本访问器的
 * 「未建 → NULL」契约依赖它）。 */
void page_dsyn_forget(void);

/* TAP 注入（坐标为页面区相对坐标；调用方已扣页签条）：与控件回调同一动作函数。 */
bool page_dsyn_tap(int16_t x, int16_t y, sloop_tap_result_t *out);

/* 最近一次动作的状态行文本（console `TAP` 回显与屏幕同源：两处都读本页同一缓冲）。
 * 页未建/已随组作用域销毁返回 NULL。 */
const char *page_dsyn_status_text(void);

/* 调试注入（console `UI DSYN KNOB <flat> press|drag <dx> <dy>`）：合成点 = 旋钮中心 +
 * dx/dy，走与物理触摸相同的相对拖动换算；drag 结束立即 flush（注入没有松手沿）。
 * 返回 ESP_OK / INVALID_STATE（无锚点）/ NOT_FOUND（未知控件或点不在环带）。 */
esp_err_t page_dsyn_test_knob(uint8_t flat, int32_t dx, int32_t dy, bool press, int16_t *value);

/* 字段码 → 显示名（console `TAP` 回显的 `field=`）：0..23 取 core 描述符的 label，
 * 0x80 / 0x81 = CRUSH / S&H。未知码返回 NULL。 */
const char *sloop_ui_dsyn_field_name(uint8_t code);
