/*
 * sloop-fm1-tab5 — sloop_rec 的 PSRAM 采集环（单生产 / 单消费）
 *
 * 纯 C（只依赖 <stdatomic.h>）：host 单测直接编译本文件，无 FreeRTOS/IDF 依赖。
 * 字节环按「帧」对齐（帧 = 一个立体声 int16 采样对）；head/tail 是单调递增的字节
 * 计数，实际地址取模容量，所以容量不必是 2 的幂。
 *
 * 消费（音频任务）只写 tail；生产（UAC 读任务）只写 head。两者都可能**原子推进**
 * tail（消费取数 / 生产溢出丢最旧），因此 tail 用 fetch_add，绝不用 store 覆盖。
 * 溢出时生产端前移 tail（丢最旧），并累加 `over`（帧数）；消费端取不满请求时
 * 累加一次 `under`（欠载事件，不是帧数）。`rec_ring_reset()` 只把 tail 推到 head，
 * 调用方须先让生产/消费停下（见实现注释）。
 */
#ifndef SLOOP_REC_RING_H
#define SLOOP_REC_RING_H

#include <stdatomic.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *mem;
    uint32_t cap;         /* 字节容量（帧对齐） */
    uint32_t frame_bytes; /* 一帧的字节数 */
    _Atomic uint32_t head;
    _Atomic uint32_t tail;
    _Atomic uint32_t over;  /* 溢出丢掉的帧数 */
    _Atomic uint32_t under; /* 消费欠载事件数 */
} rec_ring_t;

void rec_ring_init(rec_ring_t *r, uint8_t *mem, uint32_t cap, uint32_t frame_bytes);
void rec_ring_reset(rec_ring_t *r); /* 清空数据与两个计数 */
/* 写入 bytes 字节（不足一帧的尾巴忽略）；返回实际写入的字节数。溢出丢最旧。 */
uint32_t rec_ring_write(rec_ring_t *r, const void *src, uint32_t bytes);
/* 读最多 frames 帧；返回实际读到的帧数（数据不足时不足部分由调用方补静音）。 */
uint32_t rec_ring_read(rec_ring_t *r, void *dst, uint32_t frames);
uint32_t rec_ring_level_frames(const rec_ring_t *r);
uint32_t rec_ring_over_frames(const rec_ring_t *r);
uint32_t rec_ring_under_events(const rec_ring_t *r);
void rec_ring_clear_counters(rec_ring_t *r);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_REC_RING_H */
