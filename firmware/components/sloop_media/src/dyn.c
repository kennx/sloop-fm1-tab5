/*
 * dyn.c — 录音链路的压限器（5E-6 Task 27）
 *
 * 逐行对齐 third_party/sloop-fm1-go/.../audio/Dynamics.kt（124 行）：
 * 前馈峰值压缩器（软拐点 + dB 域启动/释放平滑）后接 2 ms 看前砖墙限幅器
 * （窗口内所需增益的最小值、慢释放、窗口平均）。int16 边界做归一 ↔ 反归一，
 * 内核与 Kotlin 逐行同构，不做「优化」。
 *
 * 状态布局（全部在调用方 buf 里，实例头 9 个 float + 工作区 4n 个 float）：
 *   gain[n] | rel[n] | delay[2n]（左右交错）
 */
#include "sloop_dyn.h"

#include <math.h>
#include <string.h>

struct sloop_dyn {
    uint32_t rate;
    uint32_t pos;
    uint32_t n;
    uint8_t ch;
    uint8_t comp_active;
    uint8_t lim_active;
    uint8_t pad;
    float gr;        /* 压缩器增益衰减，dB */
    float env;       /* 压缩器电平跟随，线性 */
    float rel_state; /* 限幅器释放后的最小值 */
    float sum;       /* 限幅器窗口内 rel 之和（Kotlin 用 Double，这里 float） */
    float reduction; /* 上一块的增益衰减，dB（≤0） */
};

#define DYN_HDR_FLOATS (sizeof(struct sloop_dyn) / sizeof(float))

static float *dyn_work(sloop_dyn_t *d)
{
    return (float *)(void *)((uint8_t *)d + sizeof(struct sloop_dyn));
}

static float coef(float seconds, uint32_t rate)
{
    return seconds <= 0.0f ? 0.0f : expf(-1.0f / (seconds * (float)rate));
}

/* Kotlin resetLimiter：gain/rel 填 1、delay 填 0、pos 0、relState 1、sum n。 */
static void reset_limiter(sloop_dyn_t *d)
{
    float *w = dyn_work(d);
    const uint32_t n = d->n;
    for (uint32_t k = 0; k < n; k++) {
        w[k] = 1.0f;
        w[n + k] = 1.0f;
    }
    memset(w + 2u * n, 0, (size_t)(2u * n) * sizeof(float));
    d->pos = 0;
    d->rel_state = 1.0f;
    d->sum = (float)n;
}

/* 反归一 + 四舍五入，钳到 int16 范围；钳位即记一次 clip。 */
static int16_t to_i16(float v, uint8_t *clip)
{
    long r = lrintf(v * 32768.0f);
    if (r > 32767) {
        r = 32767;
        *clip = 1;
    } else if (r < -32768) {
        r = -32768;
        *clip = 1;
    }
    return (int16_t)r;
}

size_t sloop_dyn_size(uint32_t rate)
{
    if (rate == 0) {
        return 0;
    }
    uint32_t n = rate * 2u / 1000u;
    if (n < 8) {
        n = 8;
    }
    return (size_t)DYN_HDR_FLOATS + 4u * (size_t)n;
}

sloop_dyn_t *sloop_dyn_create(uint32_t rate, uint8_t ch, float *buf, size_t len)
{
    const size_t need = sloop_dyn_size(rate);
    if (need == 0 || (ch != 1 && ch != 2) || !buf || len < need) {
        return NULL;
    }
    if (((uintptr_t)buf & 3u) != 0) {
        return NULL;
    }
    memset(buf, 0, need * sizeof(float));
    sloop_dyn_t *d = (sloop_dyn_t *)(void *)buf;
    d->rate = rate;
    d->ch = ch;
    d->n = (uint32_t)((need - DYN_HDR_FLOATS) / 4u);
    sloop_dyn_reset(d);
    return d;
}

void sloop_dyn_reset(sloop_dyn_t *d)
{
    if (!d) {
        return;
    }
    d->gr = 0.0f;
    d->env = 0.0f;
    d->comp_active = 0;
    d->lim_active = 0;
    d->reduction = 0.0f;
    reset_limiter(d);
}

void sloop_dyn_process(sloop_dyn_t *d, int16_t *interleaved, size_t frames,
                       const sloop_dyn_cfg_t *cfg, int8_t *gr_db_out, uint8_t *clip_out)
{
    uint8_t clip = 0;

    if (!d || !interleaved) {
        if (gr_db_out) {
            *gr_db_out = 0;
        }
        if (clip_out) {
            *clip_out = 0;
        }
        return;
    }

    /* cfg 为 NULL：全关（与 comp_on = lim_on = false 等价）。 */
    const bool comp_on = cfg && cfg->comp_on;
    const bool lim_on = cfg && cfg->lim_on;

    if (!comp_on) {
        d->comp_active = 0;
        d->gr = 0.0f;
        d->env = 0.0f;
    } else if (!d->comp_active) {
        d->comp_active = 1;
        d->gr = 0.0f;
        d->env = 0.0f;
    }
    if (!lim_on) {
        d->lim_active = 0;
    } else if (!d->lim_active) {
        d->lim_active = 1;
        reset_limiter(d);
    }

    if (comp_on || lim_on) {
        const float thr = (float)cfg->thr_db;
        float ratio = (float)cfg->ratio10 / 10.0f;
        const float knee = (float)cfg->knee_db;
        const float atk = coef((float)cfg->atk_ms / 1000.0f, d->rate);
        const float rls = coef((float)cfg->rel10 * 10.0f / 1000.0f, d->rate);
        const float det = coef(0.01f, d->rate); /* 电平跟随 10 ms 放掉 */
        const float makeup = powf(10.0f, (float)cfg->makeup_db / 20.0f);
        const float ceil = powf(10.0f, (float)cfg->ceil10 / 200.0f);
        const float lrel = coef((float)cfg->lim_rel10 * 10.0f / 1000.0f, d->rate);

        if (ratio < 1.0f) {
            ratio = 1.0f;
        }

        float *w = dyn_work(d);
        const uint32_t n = d->n;
        float *gain = w;
        float *rel = w + n;
        float *delay = w + 2u * n;
        const uint8_t ch = d->ch;
        float worst = 0.0f;

        for (size_t i = 0; i < frames; i++) {
            float l = (float)interleaved[i * ch] / 32768.0f;
            float r = ch == 2 ? (float)interleaved[2u * i + 1u] / 32768.0f : l;

            if (comp_on) {
                const float al = fabsf(l);
                const float ar = fabsf(r);
                const float peak = al > ar ? al : ar;
                const float decayed = d->env * det;
                d->env = peak > decayed ? peak : decayed;
                const float elvl = d->env > 1e-6f ? d->env : 1e-6f;
                const float lvl = 20.0f * log10f(elvl);
                const float over = lvl - thr;
                float out;
                if (2.0f * over < -knee) {
                    out = lvl;
                } else if (knee > 0.0f && 2.0f * fabsf(over) <= knee) {
                    const float q = over + knee / 2.0f;
                    out = lvl + (1.0f / ratio - 1.0f) * q * q / (2.0f * knee);
                } else {
                    out = thr + over / ratio;
                }
                const float target = out - lvl;
                d->gr = target < d->gr ? atk * d->gr + (1.0f - atk) * target
                                       : rls * d->gr + (1.0f - rls) * target;
                const float g = powf(10.0f, d->gr / 20.0f) * makeup;
                l *= g;
                r *= g;
            }

            float lim_db = 0.0f;
            if (lim_on) {
                const float al = fabsf(l);
                const float ar = fabsf(r);
                const float peak = al > ar ? al : ar;
                gain[d->pos] = peak > ceil ? ceil / peak : 1.0f;
                float m = 1.0f;
                for (uint32_t k = 0; k < n; k++) {
                    if (gain[k] < m) {
                        m = gain[k];
                    }
                }
                d->rel_state =
                    m < d->rel_state ? m : d->rel_state + (m - d->rel_state) * (1.0f - lrel);
                d->sum += d->rel_state - rel[d->pos];
                rel[d->pos] = d->rel_state;
                const float g = d->sum / (float)n;
                delay[2u * d->pos] = l;
                delay[2u * d->pos + 1u] = r;
                const uint32_t rd = (d->pos + 1u) % n;
                l = delay[2u * rd] * g;
                r = delay[2u * rd + 1u] * g;
                if (l > ceil) {
                    l = ceil;
                } else if (l < -ceil) {
                    l = -ceil;
                }
                if (r > ceil) {
                    r = ceil;
                } else if (r < -ceil) {
                    r = -ceil;
                }
                d->pos = rd;
                lim_db = 20.0f * log10f(g > 1e-6f ? g : 1e-6f);
            }

            interleaved[i * ch] = to_i16(l, &clip);
            if (ch == 2) {
                interleaved[2u * i + 1u] = to_i16(r, &clip);
            }

            const float block_db = (comp_on ? d->gr : 0.0f) + lim_db;
            if (block_db < worst) {
                worst = block_db;
            }
        }
        d->reduction = worst < d->reduction ? worst : d->reduction * 0.92f;
    } else {
        d->reduction *= 0.92f;
    }

    if (gr_db_out) {
        long g = lrintf(d->reduction);
        if (g > 0) {
            g = 0;
        } else if (g < -96) {
            g = -96;
        }
        *gr_db_out = (int8_t)g;
    }
    if (clip_out) {
        *clip_out = clip;
    }
}
