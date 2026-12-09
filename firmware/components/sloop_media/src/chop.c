/* sloop_media Chop（5E-2 Task 7）
 *
 * 逐行对齐 third_party/sloop-fm1-go/.../proto/Smp.kt:273-447。
 * 输入为 22 050 Hz 单声道 int16；对数能量比与输入绝对幅度无关，
 * 因此直接在 int16 上算平方和即可得到与 Kotlin DoubleArray 相同的 novelty。
 */
#include "sloop_chop.h"

#include <math.h>
#include <string.h>

/* Kotlin Double.roundToInt(): ties towards positive infinity. */
static long kround(double v)
{
    return (long)floor(v + 0.5);
}

static size_t min_size(size_t a, size_t b)
{
    return a < b ? a : b;
}

static void novelty_frame(const int16_t *x, size_t n, size_t f, double *e_out, double *p_out)
{
    const size_t h = MEDIA_CHOP_HOP;
    double e = 0.0;
    double p = 0.0;
    size_t i = f * h;
    size_t end = min_size(n, i + h);
    while (i < end) {
        double v = (double)x[i];
        double d = v - (i > 0 ? (double)x[i - 1] : 0.0);
        e += d * d;
        p += v * v;
        i++;
    }
    *e_out = e;
    *p_out = p;
}

void media_chop_novelty(const int16_t *x, size_t n, media_novelty_t *out)
{
    if (!out) {
        return;
    }
    const size_t h = MEDIA_CHOP_HOP;
    size_t f0 = (n + h - 1) / h;
    out->frames = f0;
    if (!x || !out->nov || !out->lvl || f0 == 0) {
        return;
    }

    double top = 1e-12;
    double ptop = 1e-12;
    for (size_t f = 0; f < f0; f++) {
        double e, p;
        novelty_frame(x, n, f, &e, &p);
        if (e > top) {
            top = e;
        }
        if (p > ptop) {
            ptop = p;
        }
    }

    for (size_t f = 0; f < f0; f++) {
        double e, p;
        novelty_frame(x, n, f, &e, &p);
        out->nov[f] = (float)log10(e / top + 1e-9);
        out->lvl[f] = (float)log10(p / ptop + 1e-9);
    }

    float prev1 = -9.0f; /* l[f-1], still unmodified by this pass */
    float prev2 = -9.0f; /* l[f-2] */
    for (size_t f = 0; f < f0; f++) {
        float before = prev1;
        if (f > 1 && prev2 > before) {
            before = prev2;
        }
        float l = out->nov[f];
        out->nov[f] = l > -3.5f ? fmaxf(0.0f, l - before) : 0.0f;
        prev2 = prev1;
        prev1 = l;
    }
}

/* the first sample of the hit in frame f: PRE samples before it reaches 30 % of its peak */
static uint32_t chop_attack(const int16_t *x, size_t n, size_t f)
{
    const size_t h = MEDIA_CHOP_HOP;
    size_t a = f > 0 ? (f - 1) * h : 0;
    size_t b = min_size(n, (f + 3) * h);
    double pk = 0.0;
    for (size_t i = a; i < b; i++) {
        double v = fabs((double)x[i]);
        if (v > pk) {
            pk = v;
        }
    }
    for (size_t i = a; i < b; i++) {
        if (fabs((double)x[i]) >= 0.3 * pk) {
            return i > MEDIA_CHOP_PRE ? (uint32_t)(i - MEDIA_CHOP_PRE) : 0;
        }
    }
    return (uint32_t)a;
}

size_t media_chop_hits(const int16_t *x, size_t n, const media_novelty_t *nv, uint8_t sens,
                       uint32_t *pos, size_t cap)
{
    if (!x || !nv || !nv->nov || !nv->lvl || !pos || cap == 0 || nv->frames < 2) {
        return 0;
    }
    unsigned k = sens < 1 ? 1 : (sens > 10 ? 10 : sens);
    double thr = 0.15 + (10.0 - (double)k) * 0.08;
    double gate = -(0.5 + (double)k * 0.35);
    long gap = kround(0.06 * (double)MEDIA_CHOP_RATE / MEDIA_CHOP_HOP);
    size_t f0 = nv->frames;
    size_t count = 0;
    long last = -1000000000L;

    for (size_t f = 0; f + 1 < f0; f++) {
        float nf = nv->nov[f];
        if ((double)nf < thr) {
            continue;
        }
        if (f > 0 && nf < nv->nov[f - 1]) {
            continue;
        }
        if (nf < nv->nov[f + 1]) {
            continue;
        }
        size_t f1 = min_size(f0 - 1, f + 1);
        size_t f2 = min_size(f0 - 1, f + 2);
        double lmax = fmax((double)nv->lvl[f], fmax((double)nv->lvl[f1], (double)nv->lvl[f2]));
        if (lmax < gate) {
            continue;
        }
        if ((long)f - last < gap) {
            if (count > 0 && nf > nv->nov[last]) {
                pos[count - 1] = chop_attack(x, n, f);
                last = (long)f;
            }
            continue;
        }
        if (count < cap) {
            pos[count++] = chop_attack(x, n, f);
            last = (long)f;
        } else {
            break;
        }
    }
    return count;
}

uint32_t media_chop_snap(const int16_t *x, size_t n, const media_novelty_t *nv, uint32_t pos,
                         float win_s)
{
    if (!n) {
        return 0;
    }
    long w = kround((double)win_s * (double)MEDIA_CHOP_RATE / MEDIA_CHOP_HOP);
    if (w < 0) {
        w = 0;
    }
    long c = kround((double)pos / MEDIA_CHOP_HOP);
    long best = -1;
    float bv = 0.12f;
    long f = c - w > 1 ? c - w : 1;
    long hi = nv && nv->nov && nv->frames ? (long)min_size(nv->frames - 1, (size_t)(c + w)) : 0;
    while (f <= hi) {
        if (nv->nov[f] > bv) {
            bv = nv->nov[f];
            best = f;
        }
        f++;
    }
    if (best < 0) {
        long p = kround((double)pos);
        if (p < 0) {
            p = 0;
        }
        if ((size_t)p > n - 1) {
            p = (long)(n - 1);
        }
        return (uint32_t)p;
    }
    return chop_attack(x, n, (size_t)best);
}

size_t media_chop_grid(uint32_t start, uint32_t end, float bpm, float beats, uint32_t *pos,
                       size_t cap)
{
    if (!pos || cap == 0 || !(bpm > 0.0f) || !(beats > 0.0f)) {
        return 0;
    }
    double step = (double)MEDIA_CHOP_RATE * 60.0 / (double)bpm * (double)beats;
    if (!(step > 0.0) || !isfinite(step)) {
        return 0;
    }
    size_t count = 0;
    double p = (double)start;
    while (p < (double)end - step * 0.25 && count < cap && count < 64) {
        pos[count++] = (uint32_t)kround(p);
        p += step;
    }
    return count;
}

size_t media_chop_equal(uint32_t start, uint32_t end, uint8_t parts, uint32_t *pos, size_t cap)
{
    if (!pos || parts == 0 || cap == 0) {
        return 0;
    }
    size_t n = parts < cap ? parts : cap;
    int64_t span = (int64_t)end - (int64_t)start;
    for (size_t it = 0; it < n; it++) {
        double v = (double)start + (double)span * (double)it / (double)parts;
        pos[it] = (uint32_t)kround(v);
    }
    return n;
}

size_t media_chop_list(const uint32_t *marks, size_t nm, uint32_t total, uint32_t maxlen,
                       media_chop_t *out, size_t cap)
{
    if (!marks || !out) {
        return 0;
    }
    size_t n = nm < cap ? nm : cap;
    for (size_t i = 0; i < n; i++) {
        uint32_t start = marks[i];
        uint32_t next = i + 1 < nm ? marks[i + 1] : total;
        uint32_t full = next > start + 1 ? next : start + 1;
        uint32_t e = full;
        if (maxlen > 0 && start + maxlen < e) {
            e = start + maxlen;
        }
        out[i].start = start;
        out[i].end = e > start + 1 ? e : start + 1;
        out[i].full = full;
        out[i].off = 0;
        out[i].idx = (uint8_t)i;
    }
    return n;
}

size_t media_chop_pick(const media_chop_t *ch, size_t n, uint8_t mode, uint8_t sel,
                       media_chop_t *out, size_t cap)
{
    if (!ch || !out || cap == 0) {
        return 0;
    }
    if (mode == 1) {
        if (n == 0) {
            return 0;
        }
        size_t s = sel < n ? sel : n - 1;
        out[0] = ch[s];
        return 1;
    }
    size_t count = 0;
    for (size_t i = 0; i < n && count < cap && count < MEDIA_CHOP_MAX; i++) {
        if (!ch[i].off) {
            out[count++] = ch[i];
        }
    }
    return count;
}

uint32_t media_chop_fit(const media_chop_t *ch, size_t n, uint32_t room)
{
    if (!ch || n == 0) {
        return UINT32_MAX;
    }
    uint32_t maxlen = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t len = ch[i].end > ch[i].start ? ch[i].end - ch[i].start : 0;
        if (len > maxlen) {
            maxlen = len;
        }
    }
    uint64_t all = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t len = ch[i].end > ch[i].start ? ch[i].end - ch[i].start : 0;
        all += len;
    }
    if (all <= room) {
        return UINT32_MAX;
    }
    uint32_t lo = 0;
    uint32_t hi = maxlen;
    while (lo < hi) {
        uint32_t l = (lo + hi + 1) / 2;
        uint64_t sum = 0;
        for (size_t i = 0; i < n; i++) {
            uint32_t len = ch[i].end > ch[i].start ? ch[i].end - ch[i].start : 0;
            sum += len < l ? len : l;
        }
        if (sum <= room) {
            lo = l;
        } else {
            hi = l - 1;
        }
    }
    return lo;
}

size_t media_chop_zones(const int16_t *x, size_t xlen, const media_chop_t *ch, size_t n,
                        uint8_t mode, uint8_t sel, uint8_t key0, uint8_t loop, int16_t *samples,
                        size_t samples_cap, media_zone_t *out, size_t out_cap)
{
    if (!x || !ch || !samples || !out || out_cap == 0) {
        return 0;
    }
    media_chop_t use[MEDIA_CHOP_MAX];
    size_t used = media_chop_pick(ch, n, mode, sel, use, MEDIA_CHOP_MAX);
    if (used == 0) {
        return 0;
    }

    double pk = 1e-9;
    for (size_t j = 0; j < used; j++) {
        size_t s = use[j].start;
        size_t e = use[j].end < xlen ? use[j].end : xlen;
        for (size_t i = s; i < e; i++) {
            double v = fabs((double)x[i]);
            if (v > pk) {
                pk = v;
            }
        }
    }

    size_t off = 0;
    size_t count = 0;
    for (size_t j = 0; j < used && count < out_cap; j++) {
        size_t s = use[j].start;
        size_t e = use[j].end < xlen ? use[j].end : xlen;
        if (s >= e || s >= xlen) {
            continue;
        }
        size_t len = e - s;
        if (len > samples_cap - off) {
            break;
        }
        size_t fi = min_size(MEDIA_CHOP_FADE_IN, len >> 2);
        size_t fo = min_size(MEDIA_CHOP_FADE_OUT, len >> 2);
        for (size_t i = 0; i < len; i++) {
            double g = 1.0;
            if (i < fi) {
                g = (double)i / (double)fi;
            }
            if (i >= len - fo) {
                double g2 = (double)(len - i) / (double)fo;
                if (g2 < g) {
                    g = g2;
                }
            }
            double v = (double)x[s + i] / pk * 30000.0 * g;
            if (v > 32767.0) {
                v = 32767.0;
            } else if (v < -32768.0) {
                v = -32768.0;
            }
            samples[off + i] = (int16_t)(int)v;
        }
        int key = (int)key0 + (mode == 1 ? 0 : (int)j);
        if (key > 127) {
            key = 127;
        }
        out[count].s = samples + off;
        out[count].n = len;
        out[count].root = (uint8_t)key;
        out[count].lo = mode == 1 ? 0 : (uint8_t)key;
        out[count].hi = mode == 1 ? 127 : (uint8_t)key;
        out[count].loop = loop;
        out[count].ls = 0.0f;
        out[count].le = 1.0f;
        off += len;
        count++;
    }
    return count;
}
