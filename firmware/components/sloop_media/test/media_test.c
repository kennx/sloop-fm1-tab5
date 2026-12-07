/* sloop_media 第一片 host 单测（scripts/media-test.sh）：WAV / resample / normalize / IMA。
 *
 * 期望值来自 scripts/gen_media_fixtures.py 生成的 manifest.txt 与 oracle 字节：
 *   - WAV：sampleio.read_any_wav 的归一化浮点 -> round-half-even -> int16；
 *   - resample：sampleio.resample（浮点域，移动平均 + 线性插值）-> int16；
 *   - IMA：sampleio.ima_encode 的 .adpcm 逐字节比较。
 *
 * 用法：media_test <fixture-dir>（manifest.txt 在其中）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
}

typedef struct {
    char *tok[8];
    int nt;
} line_t;

static bool parse_line(char *line, line_t *out)
{
    out->nt = 0;
    for (char *t = strtok(line, " \t\r"); t && out->nt < 8; t = strtok(NULL, " \t\r")) {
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
            } else {
                printf("FAIL manifest unknown case: %s\n", line);
                g_fail++;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(manifest);

    case_cap_and_invalid(dir);

    printf("%d passed, %d failed\n", g_pass, g_fail);
    if (g_fail == 0) {
        printf("MEDIA TEST PASSED (%d/%d)\n", g_pass, g_pass + g_fail);
        return 0;
    }
    printf("MEDIA TEST FAILED\n");
    return 1;
}
