/*
 * sloop_rec 内部接口（不对外安装：src/ 下共享）。
 */
#ifndef SLOOP_REC_INTERNAL_H
#define SLOOP_REC_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "ring.h"
#include "sloop_rec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define REC_RING_BYTES 393216u /* 384 KiB = 2.23 s @44.1k 立体声 int16 */
#define REC_FRAME_BYTES 4u     /* 立体声 16-bit 一帧 */

/* ---- uac.c ----------------------------------------------------------------- */
typedef struct {
    uint8_t uac; /* 0 无 / 1 已开流 / 2 错误 */
    uint32_t rate; uint8_t channels, bits;
    uint32_t xrun; /* 起流/读失败累计 */
} rec_uac_stream_t;

/* 装驱动 + 事件任务 + 采集任务（幂等）。 */
esp_err_t rec_uac_init(void);
/* 常驻流的当前状态（无锁、只读）。 */
void rec_uac_stream(rec_uac_stream_t *out);

/* ---- sloop_rec.c（供 uac.c 的采集任务回调） -------------------------------- */
void rec_capture_feed(const uint8_t *data, uint32_t bytes);
/* 链路消失：清空采集环并关闭监听（避免空环把 under 刷成噪声；录音开关保留供 Task 30 收尾）。 */
void rec_capture_link_down(void);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_REC_INTERNAL_H */
