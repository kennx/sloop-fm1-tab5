#include "ring.h"

#include <string.h>

/* 单调字节计数 + 取模容量：容量不必是 2 的幂，回绕由无符号减法自然处理。
 * head/tail 的差值恒 ≤ cap，所以 32 位回绕（178 KB/s 下约 6.7 h）不影响 level。 */

static uint32_t ring_pos(const rec_ring_t *r, uint32_t counter)
{
    return counter % r->cap;
}

static void ring_copy_in(rec_ring_t *r, uint32_t at, const uint8_t *src, uint32_t n)
{
    const uint32_t pos = ring_pos(r, at);
    const uint32_t first = r->cap - pos < n ? r->cap - pos : n;
    memcpy(r->mem + pos, src, first);
    if (n > first) memcpy(r->mem, src + first, n - first);
}

static void ring_copy_out(rec_ring_t *r, uint32_t at, uint8_t *dst, uint32_t n)
{
    const uint32_t pos = ring_pos(r, at);
    const uint32_t first = r->cap - pos < n ? r->cap - pos : n;
    memcpy(dst, r->mem + pos, first);
    if (n > first) memcpy(dst + first, r->mem, n - first);
}

void rec_ring_init(rec_ring_t *r, uint8_t *mem, uint32_t cap, uint32_t frame_bytes)
{
    if (r == NULL) return;
    memset(r, 0, sizeof *r);
    r->mem = mem;
    r->frame_bytes = frame_bytes ? frame_bytes : 1u;
    r->cap = (mem != NULL) ? (cap / r->frame_bytes) * r->frame_bytes : 0u;
}

void rec_ring_reset(rec_ring_t *r)
{
    if (r == NULL) return;
    atomic_store_explicit(&r->head, 0u, memory_order_relaxed);
    atomic_store_explicit(&r->tail, 0u, memory_order_relaxed);
    rec_ring_clear_counters(r);
}

uint32_t rec_ring_write(rec_ring_t *r, const void *src, uint32_t bytes)
{
    if (r == NULL || r->mem == NULL || src == NULL || r->cap == 0) return 0;
    uint32_t frames = bytes / r->frame_bytes;
    if (frames == 0) return 0;
    const uint8_t *in = src;

    /* 单次写比容量还大：只留最后 cap 帧，前面的直接计溢出 */
    const uint32_t cap_frames = r->cap / r->frame_bytes;
    if (frames > cap_frames) {
        const uint32_t skip = frames - cap_frames;
        atomic_fetch_add_explicit(&r->over, skip, memory_order_relaxed);
        in += skip * r->frame_bytes;
        frames = cap_frames;
    }
    const uint32_t n = frames * r->frame_bytes;

    uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
    uint32_t level = head - tail;
    if (n > r->cap - level) {
        /* 丢最旧：前移消费指针。消费端并发推进时只会让实际空闲更多（多丢几帧，
         * 不会写穿仍在读的数据）；计数按本次前移量记。 */
        uint32_t drop = n - (r->cap - level);
        drop -= drop % r->frame_bytes;
        atomic_store_explicit(&r->tail, tail + drop, memory_order_release);
        atomic_fetch_add_explicit(&r->over, drop / r->frame_bytes, memory_order_relaxed);
    }
    ring_copy_in(r, head, in, n);
    atomic_store_explicit(&r->head, head + n, memory_order_release);
    /* 返回值按调用方给的完整帧计（被挤掉的最旧帧也算「已接受」） */
    return (bytes / r->frame_bytes) * r->frame_bytes;
}

uint32_t rec_ring_read(rec_ring_t *r, void *dst, uint32_t frames)
{
    if (r == NULL || r->mem == NULL || dst == NULL || frames == 0) return 0;
    const uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
    const uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);
    uint32_t avail = (head - tail) / r->frame_bytes;
    const uint32_t take = frames < avail ? frames : avail;
    if (take != 0) {
        ring_copy_out(r, tail, dst, take * r->frame_bytes);
        atomic_store_explicit(&r->tail, tail + take * r->frame_bytes, memory_order_release);
    }
    if (take < frames) atomic_fetch_add_explicit(&r->under, 1u, memory_order_relaxed);
    return take;
}

uint32_t rec_ring_level_frames(const rec_ring_t *r)
{
    if (r == NULL || r->frame_bytes == 0) return 0;
    const uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);
    const uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
    return (head - tail) / r->frame_bytes;
}

uint32_t rec_ring_over_frames(const rec_ring_t *r)
{
    return r != NULL ? atomic_load_explicit(&r->over, memory_order_relaxed) : 0;
}

uint32_t rec_ring_under_events(const rec_ring_t *r)
{
    return r != NULL ? atomic_load_explicit(&r->under, memory_order_relaxed) : 0;
}

void rec_ring_clear_counters(rec_ring_t *r)
{
    if (r == NULL) return;
    atomic_store_explicit(&r->over, 0u, memory_order_relaxed);
    atomic_store_explicit(&r->under, 0u, memory_order_relaxed);
}
