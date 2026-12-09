/*
 * spec.c — 录音页的频谱分析（5E-6 Task 27）
 *
 * 逐行对齐 third_party/sloop-fm1-go/.../audio/Spectrum.kt（105 行）：
 * Hann 窗（0.5 - 0.5cos(2πi/4096)）、gain = 2/sum(window)、位反转 radix-2 FFT
 * （cosT/sinT 表，sinT 取 -sin）、k = 0..2048 的 dB 谱，再按 192 个对数频带
 * 取区间最大值 / 小数 bin 插值，加 3 dB/oct 倾斜并钳到 -120 dBFS。
 *
 * 全部表与临时缓冲都在调用方的 mem 里（布局 = struct sloop_spec，sizeof 即
 * sloop_spec_bytes()）。纯 C，无 I/O / 动态分配 / 大栈数组。
 */
#include "sloop_spec.h"

#include <math.h>

#define SPEC_PI 3.14159265358979323846

struct sloop_spec {
    uint32_t rate;
    float gain;
    float window[SLOOP_SPEC_SIZE];
    float cos_t[SLOOP_SPEC_SIZE / 2];
    float sin_t[SLOOP_SPEC_SIZE / 2];
    int32_t rev[SLOOP_SPEC_SIZE];
    float re[SLOOP_SPEC_SIZE];
    float im[SLOOP_SPEC_SIZE];
    float db[SLOOP_SPEC_SIZE / 2 + 1];
    int32_t lo[SLOOP_SPEC_POINTS];
    int32_t hi[SLOOP_SPEC_POINTS];
    float at[SLOOP_SPEC_POINTS];
    float tilt[SLOOP_SPEC_POINTS];
};

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

size_t sloop_spec_bytes(uint32_t rate)
{
    (void)rate; /* 表尺寸与采样率无关：频带表按 rate 在 create 时填 */
    return sizeof(struct sloop_spec);
}

float sloop_spec_freq(size_t point)
{
    return SLOOP_SPEC_F_MIN *
           powf(SLOOP_SPEC_F_MAX / SLOOP_SPEC_F_MIN,
                (float)point / (float)(SLOOP_SPEC_POINTS - 1));
}

sloop_spec_t *sloop_spec_create(uint32_t rate, void *mem, size_t len)
{
    if (rate == 0 || !mem || len < sizeof(struct sloop_spec)) {
        return NULL;
    }
    if (((uintptr_t)mem & 3u) != 0) {
        return NULL;
    }

    sloop_spec_t *s = (sloop_spec_t *)mem;

    float wsum = 0.0f;
    for (uint32_t i = 0; i < SLOOP_SPEC_SIZE; i++) {
        const float w =
            (float)(0.5 - 0.5 * cos(2.0 * SPEC_PI * (double)i / (double)SLOOP_SPEC_SIZE));
        s->window[i] = w;
        wsum += w;
    }
    s->gain = 2.0f / wsum;

    for (uint32_t j = 0; j < SLOOP_SPEC_SIZE / 2; j++) {
        const double a = 2.0 * SPEC_PI * (double)j / (double)SLOOP_SPEC_SIZE;
        s->cos_t[j] = (float)cos(a);
        s->sin_t[j] = (float)(-sin(a));
    }

    const unsigned bits = 12; /* 4096 = 2^12 */
    for (uint32_t i = 0; i < SLOOP_SPEC_SIZE; i++) {
        uint32_t src = i;
        uint32_t r = 0;
        for (unsigned b = 0; b < bits; b++) {
            r = (r << 1) | (src & 1u);
            src >>= 1;
        }
        s->rev[i] = (int32_t)r;
    }

    /* 每个显示点：覆盖的 bin 区间，或它落在的小数 bin；1 kHz 处 0 dB 的倾斜。 */
    const float step = powf(SLOOP_SPEC_F_MAX / SLOOP_SPEC_F_MIN,
                            0.5f / (float)(SLOOP_SPEC_POINTS - 1));
    for (uint32_t p = 0; p < SLOOP_SPEC_POINTS; p++) {
        const float f = sloop_spec_freq(p);
        const float bin = f * (float)SLOOP_SPEC_SIZE / (float)rate;
        s->at[p] = clampf(bin, 0.0f, (float)(SLOOP_SPEC_SIZE / 2 - 1));
        s->lo[p] = (int32_t)ceilf(f / step * (float)SLOOP_SPEC_SIZE / (float)rate);
        int32_t hi = (int32_t)floorf(f * step * (float)SLOOP_SPEC_SIZE / (float)rate);
        if (hi > SLOOP_SPEC_SIZE / 2) {
            hi = SLOOP_SPEC_SIZE / 2;
        }
        s->hi[p] = hi;
        s->tilt[p] = SLOOP_SPEC_TILT * logf(f / 1000.0f) / logf(2.0f);
    }

    return s;
}

void sloop_spec_analyze(sloop_spec_t *s, const int16_t *mono, size_t n, float *out)
{
    if (!s || !out) {
        return;
    }
    if (!mono) {
        n = 0;
    }

    /* 取最后 min(n, 4096) 个样本；不足时在前端补零并按满窗归一。 */
    const size_t use = n < SLOOP_SPEC_SIZE ? n : SLOOP_SPEC_SIZE;
    const size_t pad = SLOOP_SPEC_SIZE - use;
    const size_t src = n - use;

    for (uint32_t i = 0; i < SLOOP_SPEC_SIZE; i++) {
        float v = 0.0f;
        if ((size_t)i >= pad) {
            v = (float)mono[src + (size_t)i - pad] / 32768.0f;
        }
        const uint32_t k = (uint32_t)s->rev[i];
        s->re[k] = v * s->window[i];
        s->im[k] = 0.0f;
    }

    uint32_t len = 2;
    while (len <= SLOOP_SPEC_SIZE) {
        const uint32_t half = len / 2;
        const uint32_t tab_step = SLOOP_SPEC_SIZE / len;
        for (uint32_t i = 0; i < SLOOP_SPEC_SIZE; i += len) {
            for (uint32_t j = 0; j < half; j++) {
                const float wr = s->cos_t[j * tab_step];
                const float wi = s->sin_t[j * tab_step];
                const uint32_t a = i + j;
                const uint32_t b = a + half;
                const float tr = s->re[b] * wr - s->im[b] * wi;
                const float ti = s->re[b] * wi + s->im[b] * wr;
                s->re[b] = s->re[a] - tr;
                s->im[b] = s->im[a] - ti;
                s->re[a] += tr;
                s->im[a] += ti;
            }
        }
        len *= 2;
    }

    for (uint32_t k = 0; k <= SLOOP_SPEC_SIZE / 2; k++) {
        const float mag = sqrtf(s->re[k] * s->re[k] + s->im[k] * s->im[k]) * s->gain;
        s->db[k] = 20.0f * log10f(mag > 1e-9f ? mag : 1e-9f);
    }

    for (uint32_t p = 0; p < SLOOP_SPEC_POINTS; p++) {
        float v;
        if (s->hi[p] - s->lo[p] >= 1) {
            float m = -200.0f;
            for (int32_t k = s->lo[p]; k <= s->hi[p]; k++) {
                if (s->db[k] > m) {
                    m = s->db[k];
                }
            }
            v = m;
        } else {
            const uint32_t k0 = (uint32_t)s->at[p];
            const float fr = s->at[p] - (float)k0;
            v = s->db[k0] + (s->db[k0 + 1] - s->db[k0]) * fr;
        }
        out[p] = fmaxf(v + s->tilt[p], SLOOP_SPEC_FLOOR);
    }
}
