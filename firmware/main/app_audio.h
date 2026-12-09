/*
 * sloop-fm1-tab5 — 音频渲染包装（唯一的 sloop_hal_audio_start 调用点）
 *
 * 渲染顺序固定：先把引擎块渲染完，再把 FM-1 的 UAC1 监听帧加进去。联动模式下
 * sloop_core_output_mute(true) 让引擎输出为零，UAC 是唯一声源；独立模式监听关闭，
 * sloop_rec_mix 零成本返回（ADR-015 §决策 4/5）。
 */
#ifndef APP_AUDIO_H
#define APP_AUDIO_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 启动音频流（等价 sloop_hal_audio_start(app_audio_render)，含监听混音）。 */
esp_err_t app_audio_start(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_AUDIO_H */
