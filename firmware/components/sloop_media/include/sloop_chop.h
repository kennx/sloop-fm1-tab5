/*
 * sloop-fm1-tab5 — sloop_media Chop（5E-2 Task 7）
 *
 * 逐行对齐 third_party/sloop-fm1-go/.../proto/Smp.kt:273-447 的 Chop 块：
 *   - HOP=128（5.8 ms 帧）、PRE=32（起音前移 1.5 ms）、FADE_IN=22 / FADE_OUT=132、
 *     一个槽最多 MAX=16 个 chop；
 *   - novelty = 一阶差分对数能量相对前两帧最大值的上升量，l[f] > -3.5 才计；
 *   - hits 阈值 thr = 0.15 + (10-sens)*0.08、门限 -(0.5+sens*0.35)、最小间隔 60 ms，
 *     帧内 >=30% 峰值处再前移 PRE；
 *   - snap 在 ±win（默认 50 ms）内找 novelty > 0.12 的最强帧。
 *
 * 纯函数：无 I/O / LVGL / FreeRTOS；浮点缓冲由调用方提供（设备侧 PSRAM）。
 */
#ifndef SLOOP_CHOP_H
#define SLOOP_CHOP_H

#include <stddef.h>
#include <stdint.h>

#include "sloop_media.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MEDIA_CHOP_HOP 128
#define MEDIA_CHOP_PRE 32
#define MEDIA_CHOP_FADE_IN 22
#define MEDIA_CHOP_FADE_OUT 132
#define MEDIA_CHOP_MAX 16
#define MEDIA_CHOP_RATE 22050

/* 每帧的 onset novelty 与对数功率（0 = 最响）；nov/lvl 各需 ceil(n/HOP) 个 float。 */
typedef struct {
    float *nov;
    float *lvl;
    size_t frames;
} media_novelty_t;

void media_chop_novelty(const int16_t *x, size_t n, media_novelty_t *out);

size_t media_chop_hits(const int16_t *x, size_t n, const media_novelty_t *nv, uint8_t sens,
                       uint32_t *pos, size_t cap);

/* pos 在 ±win_s 内吸附到最强起音；没有 novelty > 0.12 的帧时返回 pos 本身。 */
uint32_t media_chop_snap(const int16_t *x, size_t n, const media_novelty_t *nv, uint32_t pos,
                         float win_s);

size_t media_chop_grid(uint32_t start, uint32_t end, float bpm, float beats, uint32_t *pos,
                       size_t cap);
size_t media_chop_equal(uint32_t start, uint32_t end, uint8_t parts, uint32_t *pos, size_t cap);

typedef struct {
    uint32_t start, end, full;
    uint8_t off, idx;
} media_chop_t;

/* 标记（须已按 start 排序）→ chop：每个到下一个标记为止（最后一个到 total），
 * 可切 maxlen；end 至少 start+1。 */
size_t media_chop_list(const uint32_t *marks, size_t nm, uint32_t total, uint32_t maxlen,
                       media_chop_t *out, size_t cap);

/* mode 0：保留的 chop（off=0）前 MAX 个；mode 1：选中的那一个。 */
size_t media_chop_pick(const media_chop_t *ch, size_t n, uint8_t mode, uint8_t sel,
                       media_chop_t *out, size_t cap);

/* 让 chop（各自切到 L 长）装进 room 的最大公共 L；全装得下返回 UINT32_MAX。 */
uint32_t media_chop_fit(const media_chop_t *ch, size_t n, uint32_t room);

/* chop → 槽 zone：逐 chop 淡入 22 / 淡出 132、整体峰值归一 30 000；
 * mode 0 从 key0 起一键一个（lo=hi=key），mode 1 选中 chop 覆盖全键盘（lo=0,hi=127）。
 * n = chop 数；xlen = x 的采样数（chop 的 end 以它封顶）。
 * 样本紧挨着写入 samples（容量 samples_cap），out 的 s 指向其中；返回 zone 数。 */
size_t media_chop_zones(const int16_t *x, size_t xlen, const media_chop_t *ch, size_t n,
                        uint8_t mode, uint8_t sel, uint8_t key0, uint8_t loop, int16_t *samples,
                        size_t samples_cap, media_zone_t *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_CHOP_H */
