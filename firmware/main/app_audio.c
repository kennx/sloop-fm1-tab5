#include "app_audio.h"

#include "sloop_core.h"
#include "sloop_hal.h"
#include "sloop_rec.h"

/* 引擎渲染 → 监听混音。静音态由 sloop_core_output_mute 控制（ADR-014），本包装不判断模式。 */
static void app_audio_render(int32_t *block, uint32_t frames)
{
    sloop_core_render(block, frames);
    sloop_rec_mix(block, frames);
}

esp_err_t app_audio_start(void)
{
    return sloop_hal_audio_start(app_audio_render);
}
