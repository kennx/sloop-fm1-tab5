/*
 * PATTERNS 页（5E-5 Task 24；sloop_ui 内部头文件）。
 *
 * 上游蓝本 Sloop Go 1.8.0 `MidiBrowserScreen.kt` / `ClipUi.kt`：页眉 `Piano roll` /
 * `Drums` 两个 chip（页名由 5F 壳承担，页内不再重复）；每个 pattern 一行 = 缩略图（鼓 = 每 lane 一行 × 步列
 * 格子；钢琴 = 音高区间的音符条）+ 名字 + `<steps> steps · <n> notes|hits` +
 * Load / Rename / Delete。空态给出「从卷帘保存」的提示。
 *
 * 一个无样式全页对象自绘（与 SONG/LIVE/SAMPLE 同型），几何与命中在
 * page_patterns_layout.h（纯数据，host 同源）。列表只读 `sloop_patterns_list`（文档化
 * 只读例外，同 PROJECTS）；改名/删除/保存经 `sloop_patterns_*`；Load 走状态层命令。
 * Register in ui.c after LIVE（SEQ 组第三张子签）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

lv_obj_t *page_patterns_build(lv_obj_t *parent);
void page_patterns_update(const app_state_t *st);
void page_patterns_forget(void);
bool page_patterns_tap(int16_t x, int16_t y, sloop_tap_result_t *out);
