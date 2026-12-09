/*
 * writer.h — sloop_rec 的 WAV 写盘环与写盘任务（5E-6 Task 30）
 *
 * 内部接口（不对外安装）：只由 sloop_rec.c 调；采集任务喂原始字节，写盘任务落 SD。
 */
#ifndef SLOOP_REC_WRITER_H
#define SLOOP_REC_WRITER_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "sloop_dyn.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 分配 1 MB PSRAM 写环、32 KB 落盘块、压限器状态与写盘任务（PSRAM 栈 4 096B，
 * 优先级 3）。幂等；失败回错误码。 */
esp_err_t rec_writer_init(void);

/* 开始一次 take：打开 path（覆盖写）、先写 44B 占位头。同一时刻只允许一个 take。 */
esp_err_t rec_writer_begin(const char *path, uint32_t rate, uint8_t channels);

/* 本次 take 的压限配置（5E-6 Task 31）：在 rec_writer_begin 之前调用一次，
 * 由 sloop_rec 从页面配置取快照；NULL = 全关。take 进行中再调不改变本次配置。 */
void rec_writer_set_dyn(const sloop_dyn_cfg_t *cfg);

/* 采集任务喂原始字节（设备格式：channels × 16-bit 帧）：只写环，不做文件 I/O。
 * 返回实际接纳的字节数（0 = 未在写）；环满时丢最旧（见 rec_writer_drops）。 */
uint32_t rec_writer_feed(const uint8_t *data, uint32_t bytes);

/* 结束：停止接纳、排空写环、回填 RIFF/data 长度、flush/close。bytes/frames/crc 回
 * 本次已落盘的量（crc = PCM 数据的 CRC32）。SD 写失败 ⇒ ESP_FAIL（保留已写部分，
 * 头仍回填）；SD 阻塞超时 ⇒ ESP_ERR_TIMEOUT（任务稍后自行收尾）。 */
esp_err_t rec_writer_end(uint32_t *bytes, uint32_t *frames, uint32_t *crc);

bool rec_writer_active(void);

/* 最近一块的压限器读数（dB，≤0）与 clip 位；无块时 0。 */
void rec_writer_dyn(int8_t *gr_db, uint8_t *clip);

/* 本次 take 写环因落盘慢丢掉的帧数。 */
uint32_t rec_writer_drops(void);

/* 写环当前剩余空间（字节）；selftest 用它做背压（rec_ring_write 满时丢最旧）。 */
uint32_t rec_writer_free(void);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_REC_WRITER_H */
