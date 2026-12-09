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
#include "sloop_dyn.h"
#include "sloop_media.h"
#include "sloop_patterns.h"
#include "sloop_smf.h"
#include "sloop_spec.h"

#include "pattern_seed.h"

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
    char bad_name[8] = "x"; /* media_slot_build 的 name 是 char[8]：字面量会触发 stringop-overread */
    bool slot_inv =
        !media_slot_build(bad_name, &one, 0, hdr, sdata, sizeof(sdata), &slen) && slen == 0;
    slot_inv = slot_inv && !media_slot_build(bad_name, many, 17, hdr, sdata, sizeof(sdata), &slen);
    slot_inv = slot_inv && !media_slot_build(bad_name, &one, 1, hdr, NULL, 0, &slen);
    slot_inv = slot_inv && !media_slot_build(bad_name, &one, 1, hdr, sdata, 0, &slen);
    report("invalid", "slot_build rejects bad input", slot_inv);
}

/* ---- SMF / pattern（5E-5 Task 22） ---- */

typedef struct {
    uint32_t tick;
    uint8_t status, d1, d2;
} raw_ev_t;

static size_t smf_raw_header(uint8_t *out, uint16_t format, uint16_t ntrk, uint16_t ppq)
{
    memcpy(out, "MThd", 4);
    out[4] = 0;
    out[5] = 0;
    out[6] = 0;
    out[7] = 6;
    out[8] = (uint8_t)(format >> 8);
    out[9] = (uint8_t)format;
    out[10] = (uint8_t)(ntrk >> 8);
    out[11] = (uint8_t)ntrk;
    out[12] = (uint8_t)(ppq >> 8);
    out[13] = (uint8_t)ppq;
    return 14;
}

static size_t smf_raw_vlq(uint8_t *out, uint32_t v)
{
    uint8_t tmp[5];
    size_t k = 0;
    tmp[k++] = (uint8_t)(v & 0x7Fu);
    v >>= 7;
    while (v > 0) {
        tmp[k++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    for (size_t i = 0; i < k; i++) {
        out[i] = tmp[k - 1 - i];
    }
    return k;
}

/* 测试侧独立构造 MTrk（事件须按 tick 升序）；EOT 落在 eot_tick。 */
static size_t smf_raw_track(uint8_t *out, const raw_ev_t *ev, size_t n, uint32_t eot_tick)
{
    memcpy(out, "MTrk", 4);
    size_t p = 8;
    uint32_t last = 0;
    for (size_t i = 0; i < n; i++) {
        p += smf_raw_vlq(out + p, ev[i].tick - last);
        last = ev[i].tick;
        out[p++] = ev[i].status;
        out[p++] = ev[i].d1;
        const uint8_t hi = (uint8_t)(ev[i].status & 0xF0u);
        if (hi != 0xC0u && hi != 0xD0u) {
            out[p++] = ev[i].d2;
        }
    }
    p += smf_raw_vlq(out + p, eot_tick - last);
    out[p++] = 0xFF;
    out[p++] = 0x2F;
    out[p++] = 0x00;
    const uint32_t len = (uint32_t)(p - 8);
    out[4] = (uint8_t)(len >> 24);
    out[5] = (uint8_t)(len >> 16);
    out[6] = (uint8_t)(len >> 8);
    out[7] = (uint8_t)len;
    return p;
}

static bool note_is(const sloop_clip_note_t *n, uint8_t start, uint8_t len, uint8_t pitch,
                    uint8_t vel)
{
    return n->start == start && n->len == len && n->pitch == pitch && n->vel == vel;
}

/* 无序比较（解析按 note-off 顺序出音符，和作者给出的顺序可以不同）。 */
static bool clip_notes_same(const sloop_clip_t *a, const sloop_clip_note_t *an,
                            const sloop_clip_t *b, const sloop_clip_note_t *bn)
{
    if (a->count != b->count || a->length != b->length || a->kind != b->kind) {
        return false;
    }
    bool used[SLOOP_SMF_MAX_NOTES];
    memset(used, 0, sizeof(used));
    for (size_t i = 0; i < a->count; i++) {
        bool found = false;
        for (size_t j = 0; j < b->count; j++) {
            if (!used[j] && note_is(&an[i], bn[j].start, bn[j].len, bn[j].pitch, bn[j].vel)) {
                used[j] = true;
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

static void case_smf_format0_ppq(void)
{
    uint8_t b[256];
    size_t n = smf_raw_header(b, 0, 1, 480);
    const raw_ev_t ev[] = {
        {0, 0x90, 60, 100}, {120, 0x90, 64, 90},
        {240, 0x80, 60, 0}, {360, 0x80, 64, 0},
    };
    n += smf_raw_track(b + n, ev, sizeof(ev) / sizeof(ev[0]), 480);

    sloop_clip_t c;
    sloop_clip_note_t notes[8];
    memset(&c, 0, sizeof(c));
    memset(notes, 0, sizeof(notes));
    bool ok = smf_parse(b, n, 0, &c, notes, 8) && c.kind == 0 && c.length == 4 && c.count == 2 &&
              note_is(&notes[0], 0, 2, 60, 100) && note_is(&notes[1], 1, 2, 64, 90);
    if (!ok) {
        printf("  format0 got len=%u count=%u\n", c.length, c.count);
    }

    /* 半拍进位：tick 180 起 / 300 止 ⇒ step 2、len 1；EOT 360 ⇒ 3 步。 */
    size_t n2 = smf_raw_header(b, 0, 1, 480);
    const raw_ev_t ev2[] = {{180, 0x90, 67, 64}, {300, 0x80, 67, 0}};
    n2 += smf_raw_track(b + n2, ev2, 2, 360);
    memset(&c, 0, sizeof(c));
    ok = ok && smf_parse(b, n2, 0, &c, notes, 8) && c.length == 3 && c.count == 1 &&
         note_is(&notes[0], 2, 1, 67, 64);
    report("smf", "format 0 / 480 PPQ / tick rounding", ok);
}

static void case_smf_format1(void)
{
    uint8_t b[256];
    size_t n = smf_raw_header(b, 1, 2, 480);
    const raw_ev_t t1[] = {{0, 0x90, 60, 100}, {120, 0x80, 60, 0}};
    const raw_ev_t t2[] = {{0, 0x90, 67, 80}, {120, 0x80, 67, 0}};
    n += smf_raw_track(b + n, t1, 2, 240);
    n += smf_raw_track(b + n, t2, 2, 120);

    sloop_clip_t c;
    sloop_clip_note_t notes[8];
    memset(&c, 0, sizeof(c));
    bool ok = smf_parse(b, n, 0, &c, notes, 8) && c.length == 2 && c.count == 2 &&
              note_is(&notes[0], 0, 1, 60, 100) && note_is(&notes[1], 0, 1, 67, 80);
    if (!ok) {
        printf("  format1 got len=%u count=%u\n", c.length, c.count);
    }
    report("smf", "format 1 merges tracks", ok);
}

static void case_smf_drum(void)
{
    sloop_clip_t c = {1, 16, 16};
    sloop_clip_note_t notes[16];
    for (uint8_t i = 0; i < 16; i++) {
        notes[i].start = i;
        notes[i].len = 1;
        notes[i].pitch = i;
        notes[i].vel = (i % 3u == 0) ? 127 : (i % 3u == 1) ? 70 : 45;
    }
    uint8_t b[2048];
    size_t n = smf_write(&c, notes, "Drums", b, sizeof(b));
    bool ok = n > 0;
    bool ch_on = false, ch_off = false;
    for (size_t i = 14; ok && i < n; i++) {
        if (b[i] == 0x99) ch_on = true;
        if (b[i] == 0x89) ch_off = true;
    }
    ok = ok && ch_on && ch_off;

    sloop_clip_t pc;
    sloop_clip_note_t pn[16];
    memset(&pc, 0, sizeof(pc));
    ok = ok && smf_parse(b, n, 1, &pc, pn, 16) && pc.kind == 1 && pc.length == 16 &&
         pc.count == 16;
    for (size_t i = 0; ok && i < 16; i++) {
        ok = note_is(&pn[i], (uint8_t)i, 1, (uint8_t)i, notes[i].vel);
    }
    if (!ok) {
        printf("  drum write=%u len=%u count=%u ch_on=%d ch_off=%d\n", (unsigned)n, pc.length,
               pc.count, (int)ch_on, (int)ch_off);
    }

    /* GM 音高 → lane：35 = lane 1、38 = lane 2（独立于 writer 的读路径）。 */
    size_t n2 = smf_raw_header(b, 0, 1, 480);
    const raw_ev_t ev[] = {{0, 0x99, 35, 100}, {0, 0x99, 38, 64}, {60, 0x89, 35, 0},
                           {60, 0x89, 38, 0}};
    n2 += smf_raw_track(b + n2, ev, 4, 120);
    sloop_clip_t dc;
    memset(&dc, 0, sizeof(dc));
    ok = ok && smf_parse(b, n2, 1, &dc, pn, 16) && dc.count == 2 &&
         note_is(&pn[0], 0, 1, 1, 100) && note_is(&pn[1], 0, 1, 2, 64);
    report("smf", "drum channel 10 and GM lane table", ok);
}

static void case_smf_long(void)
{
    uint8_t b[256];
    size_t n = smf_raw_header(b, 0, 1, 480);
    const raw_ev_t ev[] = {
        {7560, 0x90, 62, 100}, /* step 63，持续 4 步 */
        {8040, 0x80, 62, 0},
        {8400, 0x90, 60, 100}, /* step 70：超 64 步，丢弃 */
        {8520, 0x80, 60, 0},
    };
    n += smf_raw_track(b + n, ev, 4, 9600); /* 80 步 */

    sloop_clip_t c;
    sloop_clip_note_t notes[8];
    memset(&c, 0, sizeof(c));
    bool ok = smf_parse(b, n, 0, &c, notes, 8) && c.length == 64 && c.count == 1 &&
              note_is(&notes[0], 63, 1, 62, 100);
    if (!ok) {
        printf("  long got len=%u count=%u\n", c.length, c.count);
    }
    report("smf", "over 64 steps truncates", ok);
}

static void case_smf_per_step(void)
{
    uint8_t b[256];
    size_t n = smf_raw_header(b, 0, 1, 480);
    raw_ev_t ev[10];
    size_t k = 0;
    for (uint8_t i = 0; i < 5; i++) {
        ev[k++] = (raw_ev_t){0, 0x90, (uint8_t)(60 + i), 100};
    }
    for (uint8_t i = 0; i < 5; i++) {
        ev[k++] = (raw_ev_t){120, 0x80, (uint8_t)(60 + i), 0};
    }
    n += smf_raw_track(b + n, ev, k, 240);

    sloop_clip_t c;
    sloop_clip_note_t notes[8];
    memset(&c, 0, sizeof(c));
    bool ok = smf_parse(b, n, 0, &c, notes, 8) && c.length == 2 && c.count == 4;
    for (size_t i = 0; ok && i < 4; i++) {
        ok = note_is(&notes[i], 0, 1, (uint8_t)(60 + i), 100);
    }
    report("smf", "piano keeps 4 notes per step", ok);
}

static void case_smf_roundtrip(void)
{
    sloop_clip_t c = {0, 8, 6};
    sloop_clip_note_t notes[] = {
        {0, 2, 60, 100}, {0, 2, 64, 90}, {2, 1, 67, 127},
        {3, 4, 72, 1},   {7, 1, 36, 100}, {2, 2, 62, 80},
    };
    uint8_t b[2048], b2[2048];
    size_t n = smf_write(&c, notes, "Round trip", b, sizeof(b));
    sloop_clip_t pc;
    sloop_clip_note_t pn[16];
    memset(&pc, 0, sizeof(pc));
    bool ok = n > 0 && smf_parse(b, n, 0, &pc, pn, 16) &&
              clip_notes_same(&c, notes, &pc, pn);
    size_t n2 = ok ? smf_write(&pc, pn, "Round trip", b2, sizeof(b2)) : 0;
    ok = ok && n2 == n && memcmp(b, b2, n) == 0;
    if (!ok) {
        printf("  roundtrip write=%u rewrite=%u len=%u count=%u\n", (unsigned)n, (unsigned)n2,
               pc.length, pc.count);
    }

    /* 空 clip 也要往返（EOT 就是 pattern 末）。 */
    sloop_clip_t empty = {0, 4, 0};
    size_t en = smf_write(&empty, NULL, "Empty", b, sizeof(b));
    memset(&pc, 0, sizeof(pc));
    ok = ok && en > 0 && smf_parse(b, en, 0, &pc, pn, 16) && pc.length == 4 && pc.count == 0;
    size_t en2 = ok ? smf_write(&pc, pn, "Empty", b2, sizeof(b2)) : 0;
    ok = ok && en2 == en && memcmp(b, b2, en) == 0;

    /* 非法参数：length 0/65、count>0 但 notes=NULL、容量不足。 */
    sloop_clip_t bad0 = {0, 0, 0};
    sloop_clip_t bad65 = {0, 65, 0};
    ok = ok && smf_write(&bad0, NULL, "x", b, sizeof(b)) == 0 &&
         smf_write(&bad65, NULL, "x", b, sizeof(b)) == 0 &&
         smf_write(&c, NULL, "x", b, sizeof(b)) == 0 &&
         smf_write(&c, notes, "x", b, 10) == 0;
    report("smf", "write/parse byte round-trip", ok);
}

static void case_smf_bad(void)
{
    uint8_t b[256];
    size_t n = smf_raw_header(b, 0, 1, 480);
    const raw_ev_t ev[] = {{0, 0x90, 60, 100}, {0, 0x90, 64, 90}, {120, 0x80, 60, 0},
                           {120, 0x80, 64, 0}};
    n += smf_raw_track(b + n, ev, 4, 240);

    sloop_clip_t c;
    sloop_clip_note_t notes[8];
    memset(&c, 0, sizeof(c));
    bool b_null = !smf_parse(NULL, 0, 0, &c, notes, 8);
    bool ok = b_null;
    bool b_trunc = !smf_parse(b, n - 1, 0, &c, notes, 8); /* MTrk 声明长度超出数据 */
    bool b_notrack = !smf_parse(b, 14, 0, &c, notes, 8);  /* 声明 1 轨但没有 MTrk */
    bool b_cap = !smf_parse(b, n, 0, &c, notes, 1);       /* notes cap 不足 */

    uint8_t bad[256];
    memcpy(bad, b, n);
    bad[0] = 'X';
    bool b_magic = !smf_parse(bad, n, 0, &c, notes, 8);

    size_t n0 = smf_raw_header(bad, 0, 1, 0);
    n0 += smf_raw_track(bad + n0, ev, 2, 240);
    bool b_div0 = !smf_parse(bad, n0, 0, &c, notes, 8);

    size_t ns = smf_raw_header(bad, 0, 1, 0x8000); /* SMPTE division */
    ns += smf_raw_track(bad + ns, ev, 2, 240);
    bool b_smpte = !smf_parse(bad, ns, 0, &c, notes, 8);

    /* 事件数据被截断（声明长度仍完整）。 */
    size_t nt = smf_raw_header(bad, 0, 1, 480);
    memcpy(bad + nt, "MTrk\0\0\0\3\x00\x90\x3C", 11);
    nt += 11;
    bool b_event = !smf_parse(bad, nt, 0, &c, notes, 8);

    ok = ok && b_trunc && b_notrack && b_cap && b_magic && b_div0 && b_smpte && b_event;
    if (!ok) {
        printf("  bad: null=%d trunc=%d notrack=%d cap=%d magic=%d div0=%d smpte=%d "
               "event=%d\n",
               (int)b_null, (int)b_trunc, (int)b_notrack, (int)b_cap, (int)b_magic, (int)b_div0,
               (int)b_smpte, (int)b_event);
    }

    report("smf", "bad files rejected", ok);
}

static void case_pattern_name(void)
{
    static const struct {
        const char *in;
        bool ok;
        const char *out;
    } cases[] = {
        {"Four on the floor", true, "FOUR ON THE FLOOR"},
        {"  foo   bar  ", true, "FOO BAR"},
        {"a/b", false, ""},
        {"a\\b", false, ""},
        {"..", false, ""},
        {"a..b", false, ""},
        {"\x01x", false, ""},
        {"caf\xC3\xA9", false, ""},
        {"", false, ""},
        {"   ", false, ""},
        {"Hi! There?", true, "HI THERE"},
        {"A-Z_0.#+()&", true, "A-Z_0.#+()&"},
        {"foo.mid", true, "FOO.MID"},
    };
    bool ok = true;
    char out[SLOOP_PATTERN_NAME_MAX + 1];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memset(out, 0, sizeof(out));
        const bool got = sloop_pattern_name_clean(cases[i].in, out);
        const bool match = got == cases[i].ok && (!got || strcmp(out, cases[i].out) == 0);
        if (!match) {
            printf("  clean(\"%s\") = %d \"%s\"\n", cases[i].in, (int)got, out);
        }
        ok = ok && match;
    }

    char long_in[60];
    memset(long_in, 'x', 50);
    long_in[50] = '\0';
    char long_out[SLOOP_PATTERN_NAME_MAX + 1];
    ok = ok && sloop_pattern_name_clean(long_in, long_out) &&
         strlen(long_out) == SLOOP_PATTERN_NAME_MAX && strspn(long_out, "X") == SLOOP_PATTERN_NAME_MAX;

    ok = ok && sloop_pattern_mtime_cmp(200, "c", 100, "a") < 0 &&
         sloop_pattern_mtime_cmp(100, "b", 100, "A") > 0 &&
         sloop_pattern_mtime_cmp(100, "A", 100, "a") < 0 &&
         sloop_pattern_mtime_cmp(100, "a", 100, "a") == 0;
    report("pattern", "clean/order rules", ok);
}

static void case_pattern_seeds(void)
{
    bool ok = true;
    size_t total = 0;
    for (uint8_t kind = 0; kind < 2; kind++) {
        const size_t n = sloop_pattern_seed_count(kind);
        ok = ok && n >= 1;
        for (size_t i = 0; ok && i < n; i++) {
            const sloop_pattern_seed_t *s = sloop_pattern_seed_at(kind, i);
            char cleaned[SLOOP_PATTERN_NAME_MAX + 1];
            ok = s != NULL && s->name != NULL && s->notes != NULL &&
                 s->clip.kind == kind && s->clip.length >= 1 &&
                 s->clip.length <= SLOOP_SMF_MAX_STEPS &&
                 s->clip.count <= SLOOP_SMF_MAX_NOTES &&
                 sloop_pattern_name_clean(s->name, cleaned);
            uint8_t per_step[SLOOP_SMF_MAX_STEPS] = {0};
            for (size_t j = 0; ok && j < s->clip.count; j++) {
                const sloop_clip_note_t *note = &s->notes[j];
                ok = note->vel >= 1 && note->vel <= 127 && note->len >= 1 &&
                     note->start < s->clip.length &&
                     (uint16_t)note->start + note->len <= s->clip.length;
                if (ok && kind == SLOOP_PATTERN_KIND_PIANO) {
                    ok = ++per_step[note->start] <= SLOOP_SMF_MAX_PIANO_PER_STEP;
                }
                if (ok && kind == SLOOP_PATTERN_KIND_DRUM) {
                    ok = note->pitch < SLOOP_SMF_LANE_COUNT;
                }
            }
            if (!ok) {
                printf("  seed kind=%u #%u (%s) invalid\n", kind, (unsigned)i,
                       s && s->name ? s->name : "-");
                break;
            }

            uint8_t b[4096], b2[4096];
            size_t m = smf_write(&s->clip, s->notes, s->name, b, sizeof(b));
            sloop_clip_t pc;
            sloop_clip_note_t pn[SLOOP_SMF_MAX_NOTES];
            memset(&pc, 0, sizeof(pc));
            ok = m > 0 && smf_parse(b, m, kind, &pc, pn, SLOOP_SMF_MAX_NOTES) &&
                 clip_notes_same(&s->clip, s->notes, &pc, pn);
            size_t m2 = ok ? smf_write(&pc, pn, s->name, b2, sizeof(b2)) : 0;
            ok = ok && m2 == m && memcmp(b, b2, m) == 0;
            if (!ok) {
                printf("  seed kind=%u #%u (%s) round-trip failed: write=%u rewrite=%u "
                       "len=%u/%u count=%u/%u\n",
                       kind, (unsigned)i, s->name, (unsigned)m, (unsigned)m2, pc.length,
                       s->clip.length, pc.count, s->clip.count);
                if (ok && m2 == m) {
                    print_mismatch("seed", b2, b, m);
                }
                if (!clip_notes_same(&s->clip, s->notes, &pc, pn)) {
                    for (size_t j = 0; j < pc.count; j++) {
                        printf("    got {%u,%u,%u,%u}\n", pn[j].start, pn[j].len, pn[j].pitch,
                               pn[j].vel);
                    }
                }
                break;
            }
            total++;
        }
    }
    printf("  seeds=%u\n", (unsigned)total);
    report("pattern", "seed clips valid and round-trip", ok);
}

/* ---- 压限器 / 频谱 / WAV 头（5E-6 Task 27） ---- */

#define TEST_PI 3.14159265358979323846

static void fill_sine(int16_t *x, size_t frames, uint16_t ch, double amp, double freq,
                      uint32_t rate)
{
    for (size_t i = 0; i < frames; i++) {
        long v = lrint(amp * sin(2.0 * TEST_PI * freq * (double)i / (double)rate));
        if (v > 32767) {
            v = 32767;
        } else if (v < -32768) {
            v = -32768;
        }
        for (uint16_t c = 0; c < ch; c++) {
            x[i * ch + c] = (int16_t)v;
        }
    }
}

static double rms_i16(const int16_t *x, size_t from, size_t to)
{
    double sum = 0.0;
    for (size_t i = from; i < to; i++) {
        sum += (double)x[i] * (double)x[i];
    }
    return to > from ? sqrt(sum / (double)(to - from)) : 0.0;
}

/* 1 kHz / -6 dBFS 正弦，压缩器后应降 8 dB（thr -18、3:1、软拐点 6 dB）。 */
static void case_dyn_comp_curve(void)
{
    enum { RATE = 44100, FRAMES = 44100, BLK = 512 };
    const size_t need = sloop_dyn_size(RATE);
    int16_t *x = malloc(FRAMES * sizeof(int16_t));
    float *buf = malloc(need * sizeof(float));
    sloop_dyn_t *d = (x && buf) ? sloop_dyn_create(RATE, 1, buf, need) : NULL;
    bool ok = d != NULL;
    if (ok) {
        fill_sine(x, FRAMES, 1, 16384.0, 1000.0, RATE);
        const double in_rms = rms_i16(x, FRAMES / 2, FRAMES);
        const sloop_dyn_cfg_t cfg = {
            .comp_on = true,  .thr_db = -18,  .ratio10 = 30, .atk_ms = 10,
            .rel10 = 15,      .knee_db = 6,   .makeup_db = 0, .lim_on = false,
            .ceil10 = -10,    .lim_rel10 = 10,
        };
        for (size_t p = 0; p < FRAMES; p += BLK) {
            const size_t n = FRAMES - p < BLK ? FRAMES - p : BLK;
            int8_t gr = 0;
            uint8_t clip = 0;
            sloop_dyn_process(d, x + p, n, &cfg, &gr, &clip);
        }
        const double out_rms = rms_i16(x, FRAMES / 2, FRAMES);
        const double gain_db = 20.0 * log10(out_rms / in_rms);
        ok = fabs(gain_db + 8.0) <= 1.0;
        if (!ok) {
            printf("  comp curve gain %.2f dB (want -8 +-1)\n", gain_db);
        }
    }
    free(buf);
    free(x);
    report("dyn", "comp_curve", ok);
}

/* 32000 幅度（约 -0.2 dBFS）正弦过 -1 dBFS 限幅器：每个样本都不越天花板。
 * 天花板 ceil = 10^(-10/200) 归一化后经 ×32768 四舍五入即 29205（ceil*32768 =
 * 29204.51）；任务书里的 29197 与 0.8912509*32767 的换算口径都不一致。 */
static void case_dyn_limiter(void)
{
    enum { RATE = 44100, FRAMES = 22050, BLK = 512 };
    const int bound = (int)lrintf(0.8912509 * 32768.0);
    const size_t need = sloop_dyn_size(RATE);
    int16_t *x = malloc(FRAMES * 2 * sizeof(int16_t));
    float *buf = malloc(need * sizeof(float));
    sloop_dyn_t *d = (x && buf) ? sloop_dyn_create(RATE, 2, buf, need) : NULL;
    bool ok = d != NULL;
    if (ok) {
        fill_sine(x, FRAMES, 2, 32000.0, 1000.0, RATE);
        const sloop_dyn_cfg_t cfg = {
            .comp_on = false, .thr_db = -18, .ratio10 = 30, .atk_ms = 10,
            .rel10 = 15,      .knee_db = 6,  .makeup_db = 0, .lim_on = true,
            .ceil10 = -10,    .lim_rel10 = 10,
        };
        bool clipped = false;
        int peak = 0;
        int peak2 = 0;
        for (size_t p = 0; p < FRAMES; p += BLK) {
            const size_t n = FRAMES - p < BLK ? FRAMES - p : BLK;
            int8_t gr = 0;
            uint8_t clip = 0;
            sloop_dyn_process(d, x + p * 2, n, &cfg, &gr, &clip);
            clipped = clipped || clip != 0;
            for (size_t i = 0; i < n * 2; i++) {
                const int s = x[p * 2 + i];
                const int v = s < 0 ? -s : s;
                if (v > peak) {
                    peak = v;
                }
                if (p + i / 2 >= FRAMES / 2 && v > peak2) {
                    peak2 = v;
                }
            }
        }
        ok = !clipped && peak <= bound && peak2 >= (int)(0.85 * 29196.0);
        if (!ok) {
            printf("  limiter peak=%d bound=%d second_half=%d clipped=%d\n", peak, bound, peak2,
                   (int)clipped);
        }
    }
    free(buf);
    free(x);
    report("dyn", "limiter_ceiling", ok);
}

/* 三档输入幅度：越响压得越多（gr 单调不增）。 */
static void case_dyn_gr_monotonic(void)
{
    enum { RATE = 44100, FRAMES = 44100, BLK = 512 };
    const int16_t amps[3] = {2048, 8192, 32768};
    int8_t gr[3] = {0, 0, 0};
    bool ok = true;
    for (size_t a = 0; a < 3; a++) {
        const size_t need = sloop_dyn_size(RATE);
        int16_t *x = malloc(FRAMES * sizeof(int16_t));
        float *buf = malloc(need * sizeof(float));
        sloop_dyn_t *d = (x && buf) ? sloop_dyn_create(RATE, 1, buf, need) : NULL;
        ok = ok && d != NULL;
        if (d) {
            fill_sine(x, FRAMES, 1, (double)amps[a], 1000.0, RATE);
            const sloop_dyn_cfg_t cfg = {
                .comp_on = true, .thr_db = -18, .ratio10 = 30, .atk_ms = 10,
                .rel10 = 15,     .knee_db = 6,  .makeup_db = 0, .lim_on = false,
                .ceil10 = -10,   .lim_rel10 = 10,
            };
            for (size_t p = 0; p < FRAMES; p += BLK) {
                const size_t n = FRAMES - p < BLK ? FRAMES - p : BLK;
                uint8_t clip = 0;
                sloop_dyn_process(d, x + p, n, &cfg, &gr[a], &clip);
            }
        }
        free(buf);
        free(x);
    }
    ok = ok && gr[0] >= gr[1] && gr[1] >= gr[2] && gr[0] >= -1 && gr[2] <= -10;
    if (!ok) {
        printf("  gr amp2048=%d amp8192=%d amp32768=%d\n", gr[0], gr[1], gr[2]);
    }
    report("dyn", "gr_monotonic", ok);
}

/* 全关：输出逐样本不变，gr 归零。 */
static void case_dyn_bypass(void)
{
    enum { RATE = 44100, FRAMES = 1000 };
    const size_t need = sloop_dyn_size(RATE);
    int16_t *x = malloc(FRAMES * 2 * sizeof(int16_t));
    int16_t *ref = malloc(FRAMES * 2 * sizeof(int16_t));
    float *buf = malloc(need * sizeof(float));
    sloop_dyn_t *d = (x && ref && buf) ? sloop_dyn_create(RATE, 2, buf, need) : NULL;
    bool ok = d != NULL;
    if (ok) {
        uint32_t seed = 12345u;
        for (size_t i = 0; i < FRAMES * 2; i++) {
            seed = seed * 1664525u + 1013904223u;
            x[i] = (int16_t)(seed >> 16);
        }
        memcpy(ref, x, FRAMES * 2 * sizeof(int16_t));
        const sloop_dyn_cfg_t cfg = {
            .comp_on = false, .thr_db = -18, .ratio10 = 30, .atk_ms = 10,
            .rel10 = 15,      .knee_db = 6,  .makeup_db = 0, .lim_on = false,
            .ceil10 = -10,    .lim_rel10 = 10,
        };
        int8_t gr = -1;
        uint8_t clip = 1;
        sloop_dyn_process(d, x, FRAMES, &cfg, &gr, &clip);
        ok = memcmp(x, ref, FRAMES * 2 * sizeof(int16_t)) == 0 && gr == 0 && clip == 0;
        if (!ok) {
            printf("  bypass gr=%d clip=%u\n", gr, clip);
        }
    }
    free(buf);
    free(ref);
    free(x);
    report("dyn", "bypass_untouched", ok);
}

static void case_dyn_invalid(void)
{
    const size_t need = sloop_dyn_size(44100);
    float *buf = malloc(need * sizeof(float));
    bool ok = buf != NULL && sloop_dyn_size(0) == 0 && need >= 4u * 88u &&
              sloop_dyn_size(48000) - need == 32u;
    ok = ok && sloop_dyn_create(0, 1, buf, need) == NULL &&
         sloop_dyn_create(44100, 0, buf, need) == NULL &&
         sloop_dyn_create(44100, 3, buf, need) == NULL &&
         sloop_dyn_create(44100, 1, NULL, need) == NULL &&
         sloop_dyn_create(44100, 1, buf, need - 1) == NULL &&
         sloop_dyn_create(44100, 2, buf, need) != NULL;
    free(buf);
    report("dyn", "create_rejects_bad_input", ok);
}

/* 频谱：峰位落在信号频率的一个显示点间距内；1 kHz 另验幅度。 */
static void case_spec_peak(double freq_hz, const char *name, bool check_amp)
{
    enum { RATE = 44100 };
    const size_t bytes = sloop_spec_bytes(RATE);
    void *mem = malloc(bytes);
    int16_t *mono = malloc(SLOOP_SPEC_SIZE * sizeof(int16_t));
    float out[SLOOP_SPEC_POINTS];
    bool ok = mem && mono;
    sloop_spec_t *s = ok ? sloop_spec_create(RATE, mem, bytes) : NULL;
    ok = ok && s != NULL;
    if (ok) {
        fill_sine(mono, SLOOP_SPEC_SIZE, 1, 16384.0, freq_hz, RATE);
        sloop_spec_analyze(s, mono, SLOOP_SPEC_SIZE, out);
        size_t pk = 0;
        for (size_t p = 1; p < SLOOP_SPEC_POINTS; p++) {
            if (out[p] > out[pk]) {
                pk = p;
            }
        }
        const float fpk = sloop_spec_freq(pk);
        const float spacing =
            pk + 1 < SLOOP_SPEC_POINTS
                ? sloop_spec_freq(pk + 1) - sloop_spec_freq(pk)
                : sloop_spec_freq(SLOOP_SPEC_POINTS - 1) - sloop_spec_freq(SLOOP_SPEC_POINTS - 2);
        ok = fabs((double)fpk - freq_hz) <= (double)spacing;
        if (check_amp) {
            ok = ok && fabs((double)out[pk] + 6.02) <= 2.0;
        }
        if (!ok) {
            printf("  %s peak %.1f Hz %.2f dB (want %.0f Hz)\n", name, (double)fpk,
                   (double)out[pk], freq_hz);
        }
    }
    free(mono);
    free(mem);
    report("spec", name, ok);
}

static void case_spec_silence_and_invalid(void)
{
    enum { RATE = 44100 };
    const size_t bytes = sloop_spec_bytes(RATE);
    void *mem = malloc(bytes);
    int16_t *mono = calloc(SLOOP_SPEC_SIZE, sizeof(int16_t));
    float out[SLOOP_SPEC_POINTS];
    bool ok = mem && mono;
    sloop_spec_t *s = ok ? sloop_spec_create(RATE, mem, bytes) : NULL;
    ok = ok && s != NULL;
    if (ok) {
        sloop_spec_analyze(s, mono, SLOOP_SPEC_SIZE, out);
        sloop_spec_analyze(s, mono, 1000, out); /* 短块：前端补零，同样落到地板 */
        for (size_t p = 0; p < SLOOP_SPEC_POINTS; p++) {
            if (out[p] > SLOOP_SPEC_FLOOR + 0.01f) {
                ok = false;
                printf("  silence point %u = %.2f dB\n", (unsigned)p, (double)out[p]);
                break;
            }
        }
    }
    free(mono);
    free(mem);
    report("spec", "silence_floor", ok);

    void *m2 = malloc(bytes);
    const bool inv = m2 != NULL && sloop_spec_bytes(0) == bytes &&
                     sloop_spec_create(0, m2, bytes) == NULL &&
                     sloop_spec_create(RATE, NULL, bytes) == NULL &&
                     sloop_spec_create(RATE, m2, bytes - 1) == NULL;
    free(m2);
    report("spec", "create_rejects_bad_input", inv);
}

static uint16_t hdr_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t hdr_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void case_wav_write_header(void)
{
    enum { RATE = 44100, CH = 2, BITS = 16 };
    const uint32_t frames = RATE * 2; /* 2 s */
    const uint32_t block = CH * (BITS / 8);
    const uint32_t data = frames * block;
    uint8_t h[44];
    bool ok = media_wav_write_header(RATE, CH, BITS, frames, h);

    ok = ok && memcmp(h, "RIFF", 4) == 0 && hdr_u32(h + 4) == 36u + data &&
         memcmp(h + 8, "WAVE", 4) == 0 && memcmp(h + 12, "fmt ", 4) == 0 &&
         hdr_u32(h + 16) == 16 && hdr_u16(h + 20) == 1 && hdr_u16(h + 22) == CH &&
         hdr_u32(h + 24) == RATE && hdr_u32(h + 28) == RATE * block &&
         hdr_u16(h + 32) == block && hdr_u16(h + 34) == BITS &&
         memcmp(h + 36, "data", 4) == 0 && hdr_u32(h + 40) == data;

    const size_t total = 44u + data;
    uint8_t *file = ok ? malloc(total) : NULL;
    if (file) {
        memcpy(file, h, 44);
        memset(file + 44, 0, data);
        media_wav_info_t info;
        memset(&info, 0, sizeof(info));
        ok = media_wav_parse(file, total, &info) && info.rate == RATE && info.channels == CH &&
             info.bits == BITS && info.frames == frames;
        if (!ok) {
            printf("  wav round-trip %u/%u/%u/%u\n", (unsigned)info.rate, info.channels,
                   info.bits, (unsigned)info.frames);
        }
    } else {
        ok = false;
    }
    free(file);

    uint8_t bad[44];
    ok = ok && !media_wav_write_header(RATE, CH, 12, frames, bad) &&
         !media_wav_write_header(RATE, 0, BITS, frames, bad);
    report("wav", "write_header fields and round-trip", ok);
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
    case_smf_format0_ppq();
    case_smf_format1();
    case_smf_drum();
    case_smf_long();
    case_smf_per_step();
    case_smf_roundtrip();
    case_smf_bad();
    case_pattern_name();
    case_pattern_seeds();
    case_dyn_comp_curve();
    case_dyn_limiter();
    case_dyn_gr_monotonic();
    case_dyn_bypass();
    case_dyn_invalid();
    case_spec_peak(1000.0, "peak_1k", true);
    case_spec_peak(100.0, "peak_100", false);
    case_spec_peak(8000.0, "peak_8k", false);
    case_spec_silence_and_invalid();
    case_wav_write_header();

    printf("%d passed, %d failed\n", g_pass, g_fail);
    if (g_fail == 0) {
        printf("MEDIA TEST PASSED (%d/%d)\n", g_pass, g_pass + g_fail);
        return 0;
    }
    printf("MEDIA TEST FAILED\n");
    return 1;
}
