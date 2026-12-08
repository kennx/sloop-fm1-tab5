/* sloop_media 第一片 host 单测（scripts/media-test.sh）：WAV / resample / normalize / IMA。
 *
 * 期望值来自 scripts/gen_media_fixtures.py 生成的 manifest.txt 与 oracle 字节：
 *   - WAV：sampleio.read_any_wav 的归一化浮点 -> round-half-even -> int16；
 *   - resample：sampleio.resample（浮点域，移动平均 + 线性插值）-> int16；
 *   - IMA：sampleio.ima_encode 的 .adpcm 逐字节比较。
 *
 * 用法：media_test <fixture-dir>（manifest.txt 在其中）。
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sloop_chop.h"
#include "sloop_media.h"

static int g_pass;
static int g_fail;

static void report(const char *kind, const char *name, bool ok)
{
    if (ok) {
        g_pass++;
        printf("PASS %s %s\n", kind, name);
    } else {
        g_fail++;
        printf("FAIL %s %s\n", kind, name);
    }
}

static uint8_t *load_file(const char *dir, const char *name, size_t *len)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("  cannot open %s\n", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    uint8_t *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[sz] = 0;
    *len = (size_t)sz;
    return buf;
}

static int16_t *load_i16(const char *dir, const char *name, size_t *n)
{
    size_t len = 0;
    uint8_t *raw = load_file(dir, name, &len);
    if (!raw) {
        return NULL;
    }
    *n = len / 2;
    int16_t *v = malloc((*n ? *n : 1) * sizeof(int16_t));
    if (v) {
        memcpy(v, raw, *n * sizeof(int16_t));
    }
    free(raw);
    return v;
}

static void case_wav(const char *dir, const char *name, uint32_t rate, uint16_t ch, uint16_t bits,
                     uint32_t frames)
{
    size_t len = 0;
    uint8_t *d = load_file(dir, name, &len);
    media_wav_info_t info;
    memset(&info, 0, sizeof(info));
    bool ok = d && media_wav_parse(d, len, &info) && info.rate == rate && info.channels == ch &&
              info.bits == bits && info.frames == frames;
    if (d && !ok) {
        printf("  got rate=%u ch=%u bits=%u frames=%u want %u/%u/%u/%u\n", (unsigned)info.rate,
               info.channels, info.bits, (unsigned)info.frames, (unsigned)rate, ch, bits,
               (unsigned)frames);
    }
    free(d);
    report("wav", name, ok);
}

static void case_decode(const char *dir, const char *name, const char *pcm_name, size_t frames)
{
    size_t len = 0, plen = 0;
    uint8_t *d = load_file(dir, name, &len);
    uint8_t *expect = load_file(dir, pcm_name, &plen);
    media_wav_info_t info;
    bool ok = d && expect && plen == frames * 2 && media_wav_parse(d, len, &info);

    int16_t *out = ok ? malloc((frames ? frames : 1) * sizeof(int16_t)) : NULL;
    size_t got_frames = 0;
    uint32_t got_rate = 0;
    if (out) {
        ok = media_wav_decode_mono(d, len, out, frames, &got_frames, &got_rate) &&
             got_frames == frames && got_rate == info.rate &&
             memcmp(out, expect, frames * 2) == 0;
    } else {
        ok = false;
    }
    free(out);
    free(expect);
    free(d);
    report("decode", name, ok);
}

static void case_reject(const char *dir, const char *name)
{
    size_t len = 0;
    uint8_t *d = load_file(dir, name, &len);
    media_wav_info_t info;
    bool ok = d && !media_wav_parse(d, len, &info);
    free(d);
    report("reject", name, ok);
}

static void case_ima(const char *dir, const char *name, const char *adpcm_name, size_t samples,
                     size_t bytes)
{
    size_t len = 0, elen = 0;
    uint8_t *d = load_file(dir, name, &len);
    uint8_t *expect = load_file(dir, adpcm_name, &elen);
    int16_t *pcm = malloc((samples ? samples : 1) * sizeof(int16_t));
    uint8_t *enc = malloc(bytes ? bytes : 1);
    size_t got_frames = 0, got_bytes = 0;
    uint32_t rate = 0;
    bool ok = d && expect && pcm && enc && elen == bytes &&
              media_wav_decode_mono(d, len, pcm, samples, &got_frames, &rate) &&
              got_frames == samples;
    if (ok) {
        got_bytes = media_ima_encode(pcm, samples, samples / 2, enc, bytes);
        ok = got_bytes == bytes && memcmp(enc, expect, bytes) == 0;
    }
    if (!ok) {
        printf("  ima got %u bytes (want %u)\n", (unsigned)got_bytes, (unsigned)bytes);
    }
    free(enc);
    free(pcm);
    free(expect);
    free(d);
    report("ima", name, ok);
}

static void case_resample(const char *dir, const char *in_name, const char *out_name, uint32_t from,
                          uint32_t to, size_t n_in, size_t n_out)
{
    size_t got_in = 0, got_out = 0;
    int16_t *in = load_i16(dir, in_name, &got_in);
    int16_t *expect = load_i16(dir, out_name, &got_out);
    int16_t *out = malloc((n_out ? n_out : 1) * sizeof(int16_t));
    bool ok = in && expect && out && got_in == n_in && got_out == n_out;
    size_t got = 0;
    if (ok) {
        got = media_resample_to(in, n_in, from, to, out, n_out);
        ok = got == n_out && memcmp(out, expect, n_out * 2) == 0;
    }
    if (!ok) {
        printf("  resample got %u samples (want %u)\n", (unsigned)got, (unsigned)n_out);
    }
    free(out);
    free(expect);
    free(in);
    report("resample", in_name, ok);
}

static void print_mismatch(const char *what, const uint8_t *got, const uint8_t *want, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (got[i] != want[i]) {
            printf("  %s diff @%u got=%02x want=%02x\n", what, (unsigned)i, got[i], want[i]);
            return;
        }
    }
}

static void case_slot(const char *dir, const char *bin_name, const char *name, char **args,
                      size_t nz)
{
    size_t elen = 0;
    uint8_t *expect = load_file(dir, bin_name, &elen);
    int16_t *pcm[16] = {0};
    size_t lens[16] = {0};
    media_zone_t z[16];
    memset(z, 0, sizeof(z));
    bool ok = expect && elen >= MEDIA_SLOT_HDR_LEN && nz >= 1 && nz <= 16;

    for (size_t i = 0; ok && i < nz; i++) {
        char **a = args + i * 7;
        pcm[i] = load_i16(dir, a[0], &lens[i]);
        if (!pcm[i]) {
            ok = false;
            break;
        }
        z[i].s = pcm[i];
        z[i].n = lens[i];
        z[i].root = (uint8_t)strtoul(a[1], NULL, 10);
        z[i].lo = (uint8_t)strtoul(a[2], NULL, 10);
        z[i].hi = (uint8_t)strtoul(a[3], NULL, 10);
        z[i].loop = (uint8_t)strtoul(a[4], NULL, 10);
        z[i].ls = strtof(a[5], NULL);
        z[i].le = strtof(a[6], NULL);
    }

    uint8_t hdr[MEDIA_SLOT_HDR_LEN];
    uint8_t *data = ok ? malloc(MEDIA_SLOT_MAX_DATA) : NULL;
    size_t len = 0;
    char nm[8] = {0};
    size_t nl = 0;
    while (nl < 8 && name[nl]) {
        nl++;
    }
    memcpy(nm, name, nl);
    if (ok) {
        ok = data && media_slot_build(nm, z, nz, hdr, data, MEDIA_SLOT_MAX_DATA, &len);
    }
    if (ok) {
        ok = len == elen - MEDIA_SLOT_HDR_LEN;
        if (!ok) {
            printf("  slot data len %u, want %u\n", (unsigned)len,
                   (unsigned)(elen - MEDIA_SLOT_HDR_LEN));
        }
    }
    if (ok && memcmp(hdr, expect, MEDIA_SLOT_HDR_LEN) != 0) {
        print_mismatch("hdr", hdr, expect, MEDIA_SLOT_HDR_LEN);
        ok = false;
    }
    if (ok && memcmp(data, expect + MEDIA_SLOT_HDR_LEN, len) != 0) {
        print_mismatch("data", data, expect + MEDIA_SLOT_HDR_LEN, len);
        ok = false;
    }

    free(data);
    for (size_t i = 0; i < nz && i < 16; i++) {
        free(pcm[i]);
    }
    free(expect);
    report("slot", bin_name, ok);
}

typedef struct {
    size_t n;
    int16_t *x;
    float *nov;
    float *lvl;
    media_novelty_t nv;
} chop_sig_t;

static bool chop_load(const char *dir, chop_sig_t *s)
{
    memset(s, 0, sizeof(*s));
    s->x = load_i16(dir, "chop_drum.raw", &s->n);
    if (!s->x || s->n == 0) {
        return false;
    }
    size_t frames = (s->n + MEDIA_CHOP_HOP - 1) / MEDIA_CHOP_HOP;
    s->nov = malloc(frames * sizeof(float));
    s->lvl = malloc(frames * sizeof(float));
    if (!s->nov || !s->lvl) {
        return false;
    }
    s->nv.nov = s->nov;
    s->nv.lvl = s->lvl;
    s->nv.frames = frames;
    media_chop_novelty(s->x, s->n, &s->nv);
    return true;
}

static void chop_free(chop_sig_t *s)
{
    free(s->nov);
    free(s->lvl);
    free(s->x);
}

/* 期望值来自 Smp.kt:293-372 的 Python 逐行移植（scripts/gen_media_fixtures.py 的
 * gen_chop_drum 生成同一份信号）。 */
static void case_chop_novelty(const char *dir)
{
    chop_sig_t s;
    bool ok = chop_load(dir, &s);
    size_t peak = 0;
    if (ok) {
        for (size_t i = 1; i < s.nv.frames; i++) {
            if (s.nov[i] > s.nov[peak]) {
                peak = i;
            }
        }
        ok = s.nv.frames == 345 && peak == 195;
        if (!ok) {
            printf("  novelty frames=%u peak=%u (want 345/195)\n", (unsigned)s.nv.frames,
                   (unsigned)peak);
        }
    }
    report("chop", "novelty frames and peak", ok);
    if (s.nov) {
        chop_free(&s);
    }
}

static void case_chop_hits(const char *dir)
{
    chop_sig_t s;
    bool ok = chop_load(dir, &s);
    uint32_t pos[64];
    size_t n1 = 0, n5 = 0, n10 = 0;
    if (ok) {
        n1 = media_chop_hits(s.x, s.n, &s.nv, 1, pos, 64);
        const uint32_t want1[] = {1468, 6968, 12968};
        ok = n1 == 3 && memcmp(pos, want1, sizeof(want1)) == 0;
    }
    if (ok) {
        n5 = media_chop_hits(s.x, s.n, &s.nv, 5, pos, 64);
        ok = n5 == 6;
    }
    if (ok) {
        n10 = media_chop_hits(s.x, s.n, &s.nv, 10, pos, 64);
        const uint32_t want10[] = {1468, 6968, 12968, 18968, 24968, 30968};
        ok = n10 == 6 && memcmp(pos, want10, sizeof(want10)) == 0;
    }
    if (!ok) {
        printf("  hits sens1=%u sens5=%u sens10=%u (want 3/6/6)\n", (unsigned)n1,
               (unsigned)n5, (unsigned)n10);
    }
    report("chop", "hits sens 1/5/10", ok);
    if (s.nov) {
        chop_free(&s);
    }
}

static void case_chop_snap(const char *dir)
{
    chop_sig_t s;
    bool ok = chop_load(dir, &s);
    if (ok) {
        ok = media_chop_snap(s.x, s.n, &s.nv, 1500, 0.05f) == 1468 &&
             media_chop_snap(s.x, s.n, &s.nv, 1800, 0.05f) == 1468 &&
             media_chop_snap(s.x, s.n, &s.nv, 7300, 0.05f) == 6968 &&
             media_chop_snap(s.x, s.n, &s.nv, 10000, 0.05f) == 10000;
    }
    report("chop", "snap within +-50 ms", ok);
    if (s.nov) {
        chop_free(&s);
    }
}

static void case_chop_grid_equal_fit(void)
{
    uint32_t pos[64];
    size_t g = media_chop_grid(0, 22050, 120.0f, 1.0f, pos, 64);
    bool ok = g == 2 && pos[0] == 0 && pos[1] == 11025;

    size_t e = media_chop_equal(0, 100, 4, pos, 64);
    ok = ok && e == 4 && pos[0] == 0 && pos[1] == 25 && pos[2] == 50 && pos[3] == 75;
    e = media_chop_equal(0, 10, 3, pos, 2);
    ok = ok && e == 2 && pos[0] == 0 && pos[1] == 3;

    media_chop_t ch[2];
    ch[0].start = 0;
    ch[0].end = 100;
    ch[1].start = 100;
    ch[1].end = 300;
    ok = ok && media_chop_fit(ch, 2, 300) == UINT32_MAX;
    ok = ok && media_chop_fit(ch, 2, 200) == 100;
    ok = ok && media_chop_fit(ch, 2, 50) == 25;
    report("chop", "grid/equal/fit", ok);
}

static void case_chop_list_pick(void)
{
    const uint32_t marks[] = {0, 1000, 3000};
    media_chop_t ch[8];
    size_t n = media_chop_list(marks, 3, 5000, 1500, ch, 8);
    bool ok = n == 3 && ch[0].start == 0 && ch[0].end == 1000 && ch[0].full == 1000 &&
              ch[1].start == 1000 && ch[1].end == 2500 && ch[1].full == 3000 &&
              ch[2].start == 3000 && ch[2].end == 4500 && ch[2].full == 5000;
    n = media_chop_list(marks, 3, 5000, 0, ch, 8);
    ok = ok && n == 3 && ch[1].end == 3000 && ch[2].end == 5000;
    ok = ok && media_chop_list(marks, 3, 5000, 0, ch, 2) == 2;

    n = media_chop_list(marks, 3, 5000, 0, ch, 8);
    media_chop_t pick[8];
    ok = ok && n == 3 && media_chop_pick(ch, n, 0, 0, pick, 8) == 3;
    ch[1].off = 1;
    size_t np = media_chop_pick(ch, n, 0, 0, pick, 8);
    ok = ok && np == 2 && pick[0].idx == 0 && pick[1].idx == 2;
    np = media_chop_pick(ch, n, 1, 2, pick, 8);
    ok = ok && np == 1 && pick[0].idx == 2;
    np = media_chop_pick(ch, n, 1, 9, pick, 8);
    ok = ok && np == 1 && pick[0].idx == 2;
    report("chop", "list/pick", ok);
}

static void case_chop_zones(void)
{
    enum { N = 4096, CH = 1000 };
    int16_t *x = calloc(N, sizeof(int16_t));
    int16_t *samples = malloc(2 * CH * sizeof(int16_t));
    media_zone_t z[4];
    bool ok = x && samples;
    if (ok) {
        for (size_t i = 0; i < CH; i++) {
            x[100 + i] = 1000;
            x[2000 + i] = 2000;
        }
        media_chop_t ch[2] = {
            {100, 1100, 1100, 0, 0},
            {2000, 3000, 3000, 0, 1},
        };
        size_t nz = media_chop_zones(x, N, ch, 2, 0, 0, 60, 0, samples, 2 * CH, z, 4);
        ok = nz == 2 && z[0].n == CH && z[1].n == CH && z[0].root == 60 && z[0].lo == 60 &&
             z[0].hi == 60 && z[1].root == 61 && z[1].lo == 61 && z[1].hi == 61;
        ok = ok && z[0].s == samples && z[1].s == samples + CH;
        ok = ok && samples[0] == 0 && samples[1] == 681 && samples[22] == 15000 &&
             samples[999] == 113;
        ok = ok && samples[CH + 22] == 30000 && samples[CH + 999] == 227;

        nz = media_chop_zones(x, N, ch, 2, 1, 1, 72, 0, samples, 2 * CH, z, 4);
        ok = ok && nz == 1 && z[0].root == 72 && z[0].lo == 0 && z[0].hi == 127 &&
             z[0].n == CH && z[0].s == samples && samples[22] == 30000;
    }
    free(samples);
    free(x);
    report("chop", "zones fade/normalize", ok);
}

static void case_cap_and_invalid(const char *dir)
{
    /* decode cap 截断：双声道 fixture 只取一半帧 */
    size_t len = 0;
    uint8_t *d = load_file(dir, "pcm16_stereo.wav", &len);
    media_wav_info_t info;
    bool ok = d && media_wav_parse(d, len, &info) && info.frames >= 4;
    size_t want = ok ? info.frames / 2 : 0;
    int16_t *out = ok ? malloc((want ? want : 1) * sizeof(int16_t)) : NULL;
    size_t frames = 0;
    uint32_t rate = 0;
    if (ok) {
        ok = media_wav_decode_mono(d, len, out, want, &frames, &rate) && frames == want;
    }
    free(out);
    free(d);
    report("cap", "decode_mono truncates to cap", ok);

    /* 非 WAV / NULL / 空输入一律拒绝 */
    media_wav_info_t junk;
    const uint8_t garbage[16] = {0};
    bool inv = !media_wav_parse(NULL, 0, &junk) && !media_wav_parse(garbage, sizeof(garbage), &junk) &&
               !media_wav_parse((const uint8_t *)"RIFF\0\0\0\0WAVE", 12, &junk);
    report("invalid", "parse rejects non-WAV", inv);

    /* normalize：按峰值到 30000；全零不除零；负峰取绝对值 */
    int16_t x[] = {1000, -2000, 500, 0, -500, 2000};
    media_normalize(x, 6, 30000);
    bool norm = x[0] == 15000 && x[1] == -30000 && x[2] == 7500 && x[3] == 0 && x[4] == -7500 &&
                x[5] == 30000;
    int16_t z[] = {0, 0, 0};
    media_normalize(z, 3, 30000);
    norm = norm && z[0] == 0 && z[1] == 0 && z[2] == 0;
    int16_t n[] = {-32768, 16384};
    media_normalize(n, 2, 30000);
    norm = norm && n[0] == -30000 && n[1] == 15000;
    report("normalize", "peak scale and silent input", norm);

    /* IMA cap 截断：cap 字节只编码 cap*2 个样本 */
    int16_t sig[8] = {0, 100, -100, 50, 0, 20, -20, 10};
    uint8_t enc[2];
    size_t enc_n = media_ima_encode(sig, 8, 0, enc, sizeof(enc));
    report("cap", "ima_encode truncates to cap", enc_n == sizeof(enc));

    /* 槽组装非法输入：0/17 zone、NULL data、cap 不足 */
    uint8_t hdr[480];
    uint8_t sdata[8];
    int16_t one_s = 0;
    media_zone_t one = {&one_s, 1, 60, 0, 127, 0, 0.0f, 1.0f};
    media_zone_t many[17];
    memset(many, 0, sizeof(many));
    size_t slen = 999;
    bool slot_inv = !media_slot_build("x", &one, 0, hdr, sdata, sizeof(sdata), &slen) && slen == 0;
    slot_inv = slot_inv && !media_slot_build("x", many, 17, hdr, sdata, sizeof(sdata), &slen);
    slot_inv = slot_inv && !media_slot_build("x", &one, 1, hdr, NULL, 0, &slen);
    slot_inv = slot_inv && !media_slot_build("x", &one, 1, hdr, sdata, 0, &slen);
    report("invalid", "slot_build rejects bad input", slot_inv);
}

typedef struct {
    char *tok[128];
    int nt;
} line_t;

static bool parse_line(char *line, line_t *out)
{
    out->nt = 0;
    for (char *t = strtok(line, " \t\r"); t && out->nt < 128; t = strtok(NULL, " \t\r")) {
        out->tok[out->nt++] = t;
    }
    return out->nt > 0 && out->tok[0][0] != '#';
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    const char *dir = argv[1];

    size_t mlen = 0;
    char *manifest = (char *)load_file(dir, "manifest.txt", &mlen);
    if (!manifest) {
        fprintf(stderr, "missing manifest.txt in %s\n", dir);
        return 2;
    }
    char *line = manifest;
    while (line) {
        char *nl = strchr(line, '\n');
        if (nl) {
            *nl = '\0';
        }
        line_t L;
        if (parse_line(line, &L)) {
            const char *kind = L.tok[0];
            if (!strcmp(kind, "wav") && L.nt >= 6) {
                case_wav(dir, L.tok[1], (uint32_t)strtoul(L.tok[2], NULL, 10),
                         (uint16_t)strtoul(L.tok[3], NULL, 10),
                         (uint16_t)strtoul(L.tok[4], NULL, 10),
                         (uint32_t)strtoul(L.tok[5], NULL, 10));
            } else if (!strcmp(kind, "decode") && L.nt >= 4) {
                case_decode(dir, L.tok[1], L.tok[2], (size_t)strtoul(L.tok[3], NULL, 10));
            } else if (!strcmp(kind, "reject") && L.nt >= 2) {
                case_reject(dir, L.tok[1]);
            } else if (!strcmp(kind, "ima") && L.nt >= 5) {
                case_ima(dir, L.tok[1], L.tok[2], (size_t)strtoul(L.tok[3], NULL, 10),
                         (size_t)strtoul(L.tok[4], NULL, 10));
            } else if (!strcmp(kind, "resample") && L.nt >= 7) {
                case_resample(dir, L.tok[1], L.tok[2], (uint32_t)strtoul(L.tok[3], NULL, 10),
                              (uint32_t)strtoul(L.tok[4], NULL, 10),
                              (size_t)strtoul(L.tok[5], NULL, 10),
                              (size_t)strtoul(L.tok[6], NULL, 10));
            } else if (!strcmp(kind, "slot") && L.nt >= 4) {
                size_t nz = (size_t)strtoul(L.tok[3], NULL, 10);
                if (nz <= 16 && L.nt >= 4 + (int)(nz * 7)) {
                    case_slot(dir, L.tok[1], L.tok[2], &L.tok[4], nz);
                } else {
                    printf("FAIL manifest bad slot case: %s\n", line);
                    g_fail++;
                }
            } else {
                printf("FAIL manifest unknown case: %s\n", line);
                g_fail++;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(manifest);

    case_chop_novelty(dir);
    case_chop_hits(dir);
    case_chop_snap(dir);
    case_chop_grid_equal_fit();
    case_chop_list_pick();
    case_chop_zones();
    case_cap_and_invalid(dir);

    printf("%d passed, %d failed\n", g_pass, g_fail);
    if (g_fail == 0) {
        printf("MEDIA TEST PASSED (%d/%d)\n", g_pass, g_pass + g_fail);
        return 0;
    }
    printf("MEDIA TEST FAILED\n");
    return 1;
}
