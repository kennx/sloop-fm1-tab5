/* sloop_media 线性插值重采样与峰值归一（5E-1 Task 3）
 *
 * 逐行对齐 third_party/sloop-fm1/tools/sampleio.py 的 resample()：
 *   - 降采样时先做 ratio 窗口移动平均（k==2 时 (a+b)/2 且尾样本 x[-1]/2，
 *     k>2 时左到右累加后除以 k，尾部不足 k 也除以 k）；
 *   - 再做 step = from/to 的线性插值，循环条件 p < n-1（端点不输出）。
 * 输入 int16 直接参与 double 运算（与 Python 的 /32768 归一化只差 2 的幂缩放，
 * 结果逐位一致），输出用 half-to-even 舍入并钳位。
 */
#include "sloop_media.h"

#include <math.h>
#include <string.h>

static int16_t to_i16(double v)
{
    long r = lrint(v);
    if (r > 32767) {
        r = 32767;
    } else if (r < -32768) {
        r = -32768;
    }
    return (int16_t)r;
}

/* 移动平均后的第 i 个样本（Python 的 x 经过 anti-alias 之后的列表） */
static double avg_at(const int16_t *x, size_t n, int k, size_t i)
{
    if (k <= 1) {
        return (double)x[i];
    }
    if (k == 2) {
        if (i + 1 < n) {
            return ((double)x[i] + (double)x[i + 1]) / 2.0;
        }
        return (double)x[i] / 2.0;
    }
    size_t end = i + (size_t)k;
    if (end > n) {
        end = n;
    }
    double acc = 0.0;
    for (size_t j = i; j < end; j++) {
        acc += (double)x[j];
    }
    return acc / (double)k;
}

size_t media_resample_to(const int16_t *in, size_t n, uint32_t from, uint32_t to, int16_t *out,
                         size_t cap)
{
    if (!in || !out || from == 0 || to == 0) {
        return 0;
    }
    if (from == to) {
        size_t m = n < cap ? n : cap;
        memcpy(out, in, m * sizeof(int16_t));
        return m;
    }
    if (n == 0) {
        return 0;
    }

    int k = 1;
    if (from > to) {
        k = (int)rint((double)from / (double)to);
        if (k < 1) {
            k = 1;
        }
    }

    double step = (double)from / (double)to;
    double last = (double)n - 1.0;
    double p = 0.0;
    size_t wrote = 0;
    while (p < last && wrote < cap) {
        size_t i = (size_t)p;
        double f = p - (double)i;
        double a = avg_at(in, n, k, i);
        double b = avg_at(in, n, k, i + 1);
        out[wrote++] = to_i16(a * (1.0 - f) + b * f);
        p += step;
    }
    return wrote;
}

void media_normalize(int16_t *x, size_t n, int16_t peak)
{
    if (!x || n == 0 || peak <= 0) {
        return;
    }
    int32_t pk = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t v = x[i] < 0 ? -(int32_t)x[i] : (int32_t)x[i];
        if (v > pk) {
            pk = v;
        }
    }
    if (pk == 0) {
        return;
    }
    double scale = (double)peak / (double)pk;
    for (size_t i = 0; i < n; i++) {
        x[i] = to_i16((double)x[i] * scale);
    }
}
