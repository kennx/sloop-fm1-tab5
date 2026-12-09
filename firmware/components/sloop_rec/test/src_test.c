/*
 * sloop_rec 分数步长 SRC host 单测（gcc；纯 C11 + <math.h>，无 FreeRTOS/IDF 依赖）。
 * 覆盖：48k→44.1k 长度比、幅度/频率、跨块相位连续、44.1k 直通、ppm 步长微调。
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../src/src.h"

#define TWO_PI 6.28318530717958647692

static int s_fail;

static void check(int cond, const char *what)
{
    if (!cond) {
        printf("FAIL %s\n", what);
        s_fail++;
    }
}

/* 立体声交错（L/R 相同）正弦。 */
static void fill_sine(int16_t *buf, size_t frames, double freq, double fs, double amp)
{
    for (size_t i = 0; i < frames; i++) {
        const int16_t v = (int16_t)lrint(amp * sin(TWO_PI * freq * (double)i / fs));
        buf[i * 2] = v;
        buf[i * 2 + 1] = v;
    }
}

/* 1. 长度比：48k→44.1k，4800 帧分 3 块喂，累计输出 = 4410（±1）。 */
static void case_length_ratio(void)
{
    enum { NIN = 4800, CHUNK = 1600, CAP = 5000 };
    static int16_t in[NIN * 2];
    static int16_t out[CAP * 2];
    fill_sine(in, NIN, 1000.0, 48000.0, 12000.0);

    rec_src_t s;
    rec_src_init(&s, 48000, 44100);
    size_t total = 0;
    for (size_t off = 0; off < NIN; off += CHUNK) {
        total += rec_src_process(&s, in + off * 2, CHUNK, out + total * 2, CAP - total);
    }
    printf("length: 4800 in -> %zu out\n", total);
    check(total >= 4409 && total <= 4411, "4800 frames at 48k -> 4410 ±1 at 44.1k");
}

/* 2. 幅度与频率：1 kHz 正弦（48k、幅度 12000）→ 44.1k，输出 4096 帧后测 RMS 与过零率。 */
static void case_amplitude_freq(void)
{
    enum { NIN = 4800, CAP = 4096 };
    static int16_t in[NIN * 2];
    static int16_t out[CAP * 2];
    fill_sine(in, NIN, 1000.0, 48000.0, 12000.0);

    rec_src_t s;
    rec_src_init(&s, 48000, 44100);
    const size_t got = rec_src_process(&s, in, NIN, out, CAP);
    check(got == CAP, "4096 output frames produced");

    /* 相同时间窗：4096 / 44100 ≈ 4460 / 48000。 */
    const size_t in_window = 4460;
    double sum_in = 0.0, sum_out = 0.0;
    for (size_t i = 0; i < in_window; i++) sum_in += (double)in[i * 2] * in[i * 2];
    for (size_t i = 0; i < CAP; i++) sum_out += (double)out[i * 2] * out[i * 2];
    const double rms_in = sqrt(sum_in / (double)in_window);
    const double rms_out = sqrt(sum_out / (double)CAP);
    const double db = 20.0 * log10(rms_out / rms_in);
    printf("rms: in=%.1f out=%.1f diff=%.3f dB\n", rms_in, rms_out, db);
    check(fabs(db) <= 0.5, "RMS within 0.5 dB");

    int crossings = 0;
    int prev = out[0] > 0 ? 1 : -1;
    for (size_t i = 1; i < CAP; i++) {
        const int16_t v = out[i * 2];
        if (v == 0) continue;
        const int sign = v > 0 ? 1 : -1;
        if (sign != prev) crossings++;
        prev = sign;
    }
    const double freq = (double)crossings * 44100.0 / (2.0 * (double)CAP);
    printf("zero crossings: %d -> %.1f Hz\n", crossings, freq);
    check(fabs(freq - 1000.0) / 1000.0 <= 0.02, "zero-crossing rate ~1 kHz ±2%");
}

/* 3. 跨块连续：1 帧 / 13 帧 / 其余 三种块长，输出逐样本与一次性处理一致（±1 LSB）。 */
static void case_cross_block(void)
{
    enum { NIN = 4800, CAP = 5000 };
    static int16_t in[NIN * 2];
    static int16_t ref[CAP * 2];
    static int16_t chunked[CAP * 2];
    fill_sine(in, NIN, 1000.0, 48000.0, 12000.0);

    rec_src_t a;
    rec_src_init(&a, 48000, 44100);
    const size_t na = rec_src_process(&a, in, NIN, ref, CAP);
    check(na == 4410, "one-shot produces 4410 frames");

    rec_src_t b;
    rec_src_init(&b, 48000, 44100);
    size_t nb = 0;
    size_t off = 0;
    const size_t chunks[] = { 1, 13, 1601, 0 }; /* 0 = 剩余全部；1601 = 非整周期块 */
    for (size_t c = 0; c < sizeof chunks / sizeof chunks[0]; c++) {
        size_t n = chunks[c] ? chunks[c] : NIN - off;
        if (n == 0) continue;
        nb += rec_src_process(&b, in + off * 2, n, chunked + nb * 2, CAP - nb);
        off += n;
    }
    check(nb == na, "chunked output count matches one-shot");
    const size_t cmp = na < nb ? na : nb;
    int maxdiff = 0;
    for (size_t i = 0; i < cmp * 2; i++) {
        const int d = (int)ref[i] - (int)chunked[i];
        const int ad = d < 0 ? -d : d;
        if (ad > maxdiff) maxdiff = ad;
    }
    printf("cross-block: %zu vs %zu frames, max sample diff %d\n", na, nb, maxdiff);
    check(maxdiff <= 1, "chunked output matches one-shot within ±1 LSB");
}

/* 3b. 连续 1 帧小块：相位在 [-1,0] 附近往返（不无限后退），输出帧数仍 ≈ N/step。 */
static void case_tiny_chunks(void)
{
    enum { NIN = 100, CAP = 200 };
    static int16_t in[NIN * 2];
    static int16_t out[CAP * 2];
    fill_sine(in, NIN, 1000.0, 48000.0, 12000.0);

    rec_src_t s;
    rec_src_init(&s, 48000, 44100);
    size_t total = 0;
    for (size_t i = 0; i < NIN; i++) {
        total += rec_src_process(&s, in + i * 2, 1, out + total * 2, CAP - total);
    }
    printf("tiny chunks: 100 one-frame blocks -> %zu out\n", total);
    /* 100 帧 / 1.0884 ≈ 91.9；允许 ±2 的边界差。 */
    check(total >= 90 && total <= 94, "one-frame chunks produce ~92 frames, phase bounded");
}

/* 4. 直通：44.1k→44.1k 输出与输入逐字节相等（多喂 1 帧作为插值端点的前视）。 */
static void case_passthrough(void)
{
    enum { NIN = 257, CAP = 256 };
    static int16_t in[NIN * 2];
    static int16_t out[CAP * 2];
    fill_sine(in, NIN, 1000.0, 44100.0, 12000.0);

    rec_src_t s;
    rec_src_init(&s, 44100, 44100);
    const size_t got = rec_src_process(&s, in, NIN, out, CAP);
    check(got == CAP, "passthrough produces requested 256 frames");
    check(memcmp(out, in, CAP * 2 * sizeof(int16_t)) == 0, "passthrough is byte-identical");
}

/* 5. ppm：step 是「输入帧/输出帧」，+200 ppm 每帧多消费输入 ⇒ 同一段输入输出略少；
 *    -200 ppm 反之。相对偏差 ≈ 0.02%（±20% 相对容差）。 */
static void case_ppm(void)
{
    enum { NIN = 48000, CAP = 44200 };
    static int16_t in[NIN * 2];
    static int16_t out[CAP * 2];
    fill_sine(in, NIN, 1000.0, 48000.0, 12000.0);

    rec_src_t s;
    rec_src_init(&s, 48000, 44100);
    const size_t nom = rec_src_process(&s, in, NIN, out, CAP);

    rec_src_init(&s, 48000, 44100);
    rec_src_set_ppm(&s, 48000, 44100, 200);
    const size_t plus = rec_src_process(&s, in, NIN, out, CAP);

    rec_src_init(&s, 48000, 44100);
    rec_src_set_ppm(&s, 48000, 44100, -200);
    const size_t minus = rec_src_process(&s, in, NIN, out, CAP);

    const double rel_plus = ((double)nom - (double)plus) / (double)nom;
    const double rel_minus = ((double)minus - (double)nom) / (double)nom;
    printf("ppm: nom=%zu +200=%zu (%.5f%%) -200=%zu (%.5f%%)\n", nom, plus, rel_plus * 100.0,
           minus, rel_minus * 100.0);
    check(rel_plus >= 0.0002 * 0.8 && rel_plus <= 0.0002 * 1.2, "+200 ppm consumes 0.02% more input");
    check(rel_minus >= 0.0002 * 0.8 && rel_minus <= 0.0002 * 1.2, "-200 ppm consumes 0.02% less input");

    /* 钳位：±1e9 ppm 仍只到 ±0.2%。 */
    rec_src_set_ppm(&s, 48000, 44100, 1000000000);
    check(fabs(s.step - (48000.0 / 44100.0) * 1.002) < 1e-9, "ppm clamp +0.2%");
    rec_src_set_ppm(&s, 48000, 44100, -1000000000);
    check(fabs(s.step - (48000.0 / 44100.0) * 0.998) < 1e-9, "ppm clamp -0.2%");
}

/* 3c. 固定块喂法（音频任务的实际路径）：每块按 rec_src_need_in 喂，600 块（≈3.5 s）
 * 的输出与理想正弦逐样本一致，相位始终在 (-1,0]。旧的固定 280 帧/块喂法在这里
 * 会产生 >2e4 LSB 的错位（C1 回归）。 */
static void case_block_feed(void)
{
    enum { BLOCKS = 600, OUT_PER_BLOCK = 256, NIN = 200000 };
    static int16_t in[NIN * 2];
    static int16_t out[BLOCKS * OUT_PER_BLOCK * 2];
    const double step = 48000.0 / 44100.0;
    fill_sine(in, NIN, 1000.0, 48000.0, 12000.0);

    rec_src_t s;
    rec_src_init(&s, 48000, 44100);
    size_t in_pos = 0, out_pos = 0;
    double min_pos = 0.0, max_pos = 0.0;
    for (size_t b = 0; b < BLOCKS; b++) {
        const size_t need = rec_src_need_in(&s, OUT_PER_BLOCK);
        check(need >= 2 && need <= 288, "need_in within the 288-frame scratch");
        check(in_pos + need <= NIN, "input available");
        const size_t got = rec_src_process(&s, in + in_pos * 2, need,
                                           out + out_pos * 2, OUT_PER_BLOCK);
        check(got == OUT_PER_BLOCK, "block produces requested 256 frames");
        in_pos += need;
        out_pos += got;
        check(s.pos > -1.0 - 1e-9 && s.pos <= 1e-6, "phase stays in (-1,0]");
        if (s.pos < min_pos) min_pos = s.pos;
        if (s.pos > max_pos) max_pos = s.pos;
    }
    /* 参考 = 输入流在 g*step 处的精确线性插值（不是理想正弦：线性插值本身
     * 对 1 kHz 有 ~26 LSB 的偏差）。喂法正确时逐样本应只差舍入。 */
    double max_err = 0.0;
    for (size_t g = 0; g < out_pos; g++) {
        const double p = (double)g * step;
        const size_t i = (size_t)floor(p);
        const double fr = p - (double)i;
        const double ref = (1.0 - fr) * (double)in[i * 2] + fr * (double)in[(i + 1) * 2];
        const double e = fabs((double)out[g * 2] - ref);
        if (e > max_err) max_err = e;
    }
    printf("block feed: %zu blocks, in=%zu out=%zu, max err %.2f LSB, pos [%.3f,%.3f]\n",
           (size_t)BLOCKS, in_pos, out_pos, max_err, min_pos, max_pos);
    check(max_err <= 2.0, "block-fed output matches the linear reference within 2 LSB");
}

int main(void)
{
    case_length_ratio();
    case_amplitude_freq();
    case_cross_block();
    case_block_feed();
    case_tiny_chunks();
    case_passthrough();
    case_ppm();

    if (s_fail == 0) printf("SRC TEST PASSED\n");
    return s_fail == 0 ? 0 : 1;
}
