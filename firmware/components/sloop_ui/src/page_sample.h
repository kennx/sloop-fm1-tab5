/*
 * Samples 页（5E-2 Task 10；sloop_ui 内部头文件）。
 *
 * 上游蓝本 Sloop Go 1.8.0 `SamplesScreen.kt` / `SamplesEditor.kt` / `proto/Smp.kt`：
 * 页眉（槽下拉 + 名字 + Send + Play on 1/2/3；页名由 5F 壳承担）、引擎 6 槽卡、Files/Chop 两张
 * 模式、文件列表 / 波形 + Chop 面板、底部 16 个 chop 键垫。一个无样式全页对象自绘
 * （与 SONG/LIVE 同型），几何与命中在 page_sample_layout.h（纯数据，host 同源）。
 *
 * 数据路径：页面只调 sloop_sample 的 source/job 接口（add_path/set/remove/clear/
 * chop_set/build/peaks/chop_*）与状态层命令；Open 的文件列表是文档化只读例外
 * （sloop_fs_list，只列 `/storage/in` 与 `/sdcard/WAV` 的 .wav，不做目录导航）。
 * 页面绝不 sloop_fs_read_all / sloop_store_sample_* / 拼协议。
 *
 * Send：`sample_job_build_slot(slot, kind)`（LOCAL 写本地 USR 槽；COMPANION 在 job 的
 * WRITE 段交给 fm1_state 的 SMP 上传会话，不写本地槽）。BUILD 段由页面 update 的
 * `sample_job_pump()` 推进——console 不在跑时这是唯一调用者（Task 8 遗留缺口）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"

lv_obj_t *page_sample_build(lv_obj_t *parent);
void page_sample_update(const app_state_t *st);
void page_sample_forget(void);
bool page_sample_tap(int16_t x, int16_t y, sloop_tap_result_t *out);
const char *page_sample_status_text(void);
