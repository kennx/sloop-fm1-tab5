#include "src.h"

#include <math.h>

static double src_base_step(uint32_t from, uint32_t to)
{
    if (from == 0u || to == 0u || from == to) return 1.0;
    return (double)from / (double)to;
}

void rec_src_init(rec_src_t *s, uint32_t from, uint32_t to)
{
    if (s == NULL) return;
    s->pos = 0.0;
    s->step = src_base_step(from, to);
    s->last[0] = 0;
    s->last[1] = 0;
    s->primed = 0;
}

size_t rec_src_need_in(const rec_src_t *s, size_t n)
{
    if (s == NULL || n == 0) return 0;
    /* 下一次输出位置 = pos + n*step；喂 ceil(它) 帧后，新 pos ∈ (-1, 0]，
     * 下一次调用就能用 last + in[0] 继续。n<2 的边界用 2 保底（首帧要两个端点）。 */
    const double need = ceil(s->pos + (double)n * s->step);
    if (need < 2.0) return 2u;
    return (size_t)need;
}

/* 相位语义：进入时 pos 相对本次 in[0]；返回时 pos 已减去 n，即相对**下一次** in[0]。
 * 因此 pos 可以落在 (-1, 0]，此时插值端点是上一块的最后一帧（last）与本块 in[0]。
 * 调用方必须按 rec_src_need_in(s, 目标输出帧数) 喂输入，不能按固定 n*step+常数
 * 多喂：多出的帧会被丢弃并把 pos 推过 -1，后续块变成重复/错位帧。 */
size_t rec_src_process(rec_src_t *s, const int16_t *in, size_t n, int16_t *out, size_t cap)
{
    if (s == NULL || in == NULL || n == 0 || out == NULL || cap == 0) return 0;

    if (!s->primed) {
        /* 首块没有「上一帧」：用 in[0] 作为插值端点，保证跨块路径与整块处理同式。 */
        s->last[0] = in[0];
        s->last[1] = in[1];
        s->primed = 1;
    }

    const double step = s->step;
    double pos = s->pos;
    size_t produced = 0;
    while (produced < cap && pos < (double)n - 1.0) {
        const double fl = floor(pos);
        const double fr = pos - fl;
        const long idx = (long)fl;
        int16_t a[2];
        int16_t b[2];
        if (idx < 0) {
            /* pos ∈ [-1, 0)：跨块边界，a = 上一块最后一帧，b = 本块第一帧。 */
            a[0] = s->last[0];
            a[1] = s->last[1];
            b[0] = in[0];
            b[1] = in[1];
        } else {
            a[0] = in[(size_t)idx * 2u];
            a[1] = in[(size_t)idx * 2u + 1u];
            b[0] = in[(size_t)idx * 2u + 2u];
            b[1] = in[(size_t)idx * 2u + 3u];
        }
        out[produced * 2u] = (int16_t)lrint((1.0 - fr) * (double)a[0] + fr * (double)b[0]);
        out[produced * 2u + 1u] = (int16_t)lrint((1.0 - fr) * (double)a[1] + fr * (double)b[1]);
        produced++;
        pos += step;
    }

    s->last[0] = in[(n - 1u) * 2u];
    s->last[1] = in[(n - 1u) * 2u + 1u];
    s->pos = pos - (double)n;
    return produced;
}

void rec_src_set_ppm(rec_src_t *s, uint32_t from, uint32_t to, int32_t ppm)
{
    if (s == NULL) return;
    double corr = 1.0 + (double)ppm * 1e-6;
    if (corr < 0.998) corr = 0.998;
    if (corr > 1.002) corr = 1.002;
    s->step = src_base_step(from, to) * corr;
}
