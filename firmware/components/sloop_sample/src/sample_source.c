/* sloop_sample 的采样源模型：PSRAM PCM 列表 + WAV 解码/重采样 + 槽组装。
 * 逐行口径见 sloop_sample.h 与 sloop_media.h；本文件只做内存与文件读取。 */
#include "sloop_sample.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "sloop_chop.h"
#include "sloop_fs.h"
#include "sloop_media.h"

typedef struct {
    char name[41];
    uint8_t root, lo, hi, loop;
    uint32_t off;   /* 在 s_pcm 里的帧偏移 */
    uint32_t frames;
} src_t;

static src_t s_src[SAMPLE_SRC_MAX];
static size_t s_nsrc;
static size_t s_frames;
static int16_t *s_pcm;

static uint32_t s_marks[MEDIA_CHOP_MAX];
static size_t s_marks_n;
static uint8_t s_chop_loop;
static uint32_t s_chop_maxlen;
static uint8_t s_chop_mode;
static uint8_t s_chop_sel;
static uint8_t s_chop_key0;
static char s_build_name[8];
static uint32_t s_rev = 1u;

static void src_bump(void)
{
    s_rev++;
}

static StaticSemaphore_t s_mux_buf;
static SemaphoreHandle_t s_mux;
static portMUX_TYPE s_mux_init = portMUX_INITIALIZER_UNLOCKED;

static SemaphoreHandle_t src_mux(void)
{
    taskENTER_CRITICAL(&s_mux_init);
    if (s_mux == NULL) s_mux = xSemaphoreCreateMutexStatic(&s_mux_buf);
    SemaphoreHandle_t m = s_mux;
    taskEXIT_CRITICAL(&s_mux_init);
    return m;
}

static void src_lock(void)
{
    SemaphoreHandle_t m = src_mux();
    if (m != NULL) xSemaphoreTake(m, portMAX_DELAY);
}

static void src_unlock(void)
{
    SemaphoreHandle_t m = src_mux();
    if (m != NULL) xSemaphoreGive(m);
}

static bool pcm_ensure(void)
{
    if (s_pcm != NULL) return true;
    s_pcm = heap_caps_malloc(SAMPLE_SRC_MAX_FRAMES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    return s_pcm != NULL;
}

static void base_name(const char *path, char out[41])
{
    const char *p = path ? path : "";
    const char *slash = strrchr(p, '/');
    if (slash != NULL) p = slash + 1;
    size_t n = strlen(p);
    if (n > 40) n = 40;
    memcpy(out, p, n);
    out[n] = '\0';
}

bool sample_src_add_path(const char *path, uint8_t root, uint8_t lo, uint8_t hi, uint8_t loop)
{
    if (path == NULL || path[0] == '\0' || root == 0 || loop > 2u) return false;

    uint8_t *file = NULL;
    size_t flen = 0;
    esp_err_t err = sloop_fs_read_all(FS_STORAGE, path, &file, &flen, SLOOP_FS_FILE_MAX);
    if (err != ESP_OK) err = sloop_fs_read_all(FS_SD, path, &file, &flen, SLOOP_FS_FILE_MAX);
    if (err != ESP_OK) return false;

    media_wav_info_t info;
    if (!media_wav_parse(file, flen, &info) || info.frames == 0u || info.rate == 0u) {
        free(file);
        return false;
    }

    /* 先按 resample 的输出上界判定容量（失败不改列表；也避免分配超大临时缓冲）。 */
    const uint64_t need = ((uint64_t)info.frames * SAMPLE_SRC_RATE) / info.rate + 2u;

    src_lock();
    bool ok = false;
    size_t got = 0;
    size_t off = s_frames;
    const size_t room = SAMPLE_SRC_MAX_FRAMES - s_frames;
    if (s_nsrc < SAMPLE_SRC_MAX && need <= room && pcm_ensure()) {
        if (info.rate == SAMPLE_SRC_RATE) {
            uint32_t rate = 0;
            ok = media_wav_decode_mono(file, flen, s_pcm + off, room, &got, &rate) &&
                 got == info.frames;
        } else {
            int16_t *tmp = heap_caps_malloc(info.frames * sizeof(int16_t), MALLOC_CAP_SPIRAM);
            uint32_t rate = 0;
            if (tmp != NULL) {
                ok = media_wav_decode_mono(file, flen, tmp, info.frames, &got, &rate) &&
                     got == info.frames;
                if (ok) {
                    got = media_resample_to(tmp, got, rate, SAMPLE_SRC_RATE, s_pcm + off, room);
                    ok = got > 0u;
                }
                free(tmp);
            }
        }
        if (ok) {
            media_normalize(s_pcm + off, got, 30000);
            src_t *z = &s_src[s_nsrc];
            base_name(path, z->name);
            z->root = root;
            z->lo = lo;
            z->hi = hi;
            z->loop = loop;
            z->off = (uint32_t)off;
            z->frames = (uint32_t)got;
            s_nsrc++;
            s_frames += got;
            src_bump();
        }
    }
    src_unlock();
    free(file);
    return ok;
}

bool sample_src_add_pcm(const int16_t *pcm, size_t frames, const char name[8], uint8_t root)
{
    if (pcm == NULL || frames == 0u || root == 0) return false;
    src_lock();
    bool ok = false;
    if (s_nsrc < SAMPLE_SRC_MAX && frames <= SAMPLE_SRC_MAX_FRAMES - s_frames && pcm_ensure()) {
        memcpy(s_pcm + s_frames, pcm, frames * sizeof(int16_t));
        src_t *z = &s_src[s_nsrc];
        memset(z, 0, sizeof *z);
        if (name != NULL) {
            size_t n = strnlen(name, 8);
            memcpy(z->name, name, n);
            z->name[n] = '\0';
        }
        z->root = root;
        z->lo = 0;
        z->hi = 127;
        z->loop = 0;
        z->off = (uint32_t)s_frames;
        z->frames = (uint32_t)frames;
        s_nsrc++;
        s_frames += frames;
        ok = true;
        src_bump();
    }
    src_unlock();
    return ok;
}

bool sample_src_set(size_t i, uint8_t root, uint8_t lo, uint8_t hi, uint8_t loop)
{
    if (root == 0 || loop > 2u) return false;
    src_lock();
    bool ok = i < s_nsrc;
    if (ok) {
        s_src[i].root = root;
        s_src[i].lo = lo;
        s_src[i].hi = hi;
        s_src[i].loop = loop;
        src_bump();
    }
    src_unlock();
    return ok;
}

void sample_src_remove(size_t i)
{
    src_lock();
    if (i < s_nsrc) {
        /* 压缩 PCM：删掉的源之后的样本整体前移，保持其余源的 off 有效。 */
        src_t *z = &s_src[i];
        const size_t tail = s_frames - (z->off + z->frames);
        if (tail > 0u) memmove(s_pcm + z->off, s_pcm + z->off + z->frames, tail * sizeof(int16_t));
        for (size_t k = i + 1; k < s_nsrc; k++) s_src[k].off -= z->frames;
        for (size_t k = i; k + 1 < s_nsrc; k++) s_src[k] = s_src[k + 1];
        s_nsrc--;
        s_frames -= z->frames;
        src_bump();
    }
    src_unlock();
}

void sample_src_clear(void)
{
    src_lock();
    s_nsrc = 0;
    s_frames = 0;
    s_marks_n = 0;
    s_chop_maxlen = 0;
    s_chop_mode = 0;
    s_chop_sel = 0;
    s_chop_key0 = 0;
    src_bump();
    src_unlock();
}

size_t sample_src_count(void)
{
    src_lock();
    size_t n = s_nsrc;
    src_unlock();
    return n;
}

bool sample_src_info(size_t i, sample_src_info_t *out)
{
    if (out == NULL) return false;
    src_lock();
    bool ok = i < s_nsrc;
    if (ok) {
        memset(out, 0, sizeof *out);
        memcpy(out->name, s_src[i].name, sizeof out->name);
        out->root = s_src[i].root;
        out->lo = s_src[i].lo;
        out->hi = s_src[i].hi;
        out->loop = s_src[i].loop;
        out->frames = s_src[i].frames;
    }
    src_unlock();
    return ok;
}

void sample_src_chop_set(const uint32_t *marks, size_t n, uint8_t loop)
{
    if (loop > 2u) return;
    src_lock();
    if (marks == NULL || n == 0u) {
        s_marks_n = 0;
    } else {
        if (n > MEDIA_CHOP_MAX) n = MEDIA_CHOP_MAX;
        memcpy(s_marks, marks, n * sizeof(uint32_t));
        s_marks_n = n;
    }
    s_chop_loop = loop;
    src_bump();
    src_unlock();
}

void sample_src_set_name(const char *name)
{
    src_lock();
    memset(s_build_name, 0, sizeof s_build_name);
    if (name != NULL) {
        size_t n = strnlen(name, sizeof s_build_name);
        memcpy(s_build_name, name, n);
    }
    src_unlock();
}

void sample_src_chop_maxlen(uint32_t maxlen)
{
    src_lock();
    s_chop_maxlen = maxlen;
    src_unlock();
}

void sample_src_chop_style(uint8_t mode, uint8_t sel, uint8_t key0)
{
    src_lock();
    s_chop_mode = mode != 0u ? 1u : 0u;
    s_chop_sel = sel;
    s_chop_key0 = key0;
    src_unlock();
}

uint32_t sample_src_rev(void)
{
    src_lock();
    uint32_t rev = s_rev;
    src_unlock();
    return rev;
}

size_t sample_src_peaks(uint8_t src, int16_t *out, size_t buckets)
{
    if (out == NULL || buckets == 0u) return 0;
    src_lock();
    size_t got = 0;
    if (src < s_nsrc && s_src[src].frames > 0u && s_pcm != NULL) {
        const int16_t *x = s_pcm + s_src[src].off;
        const uint32_t n = s_src[src].frames;
        for (size_t b = 0; b < buckets; b++) {
            uint32_t s0 = (uint32_t)(((uint64_t)n * b) / buckets);
            uint32_t s1 = (uint32_t)(((uint64_t)n * (b + 1u)) / buckets);
            if (s1 <= s0) s1 = s0 + 1u;
            if (s1 > n) s1 = n;
            int16_t lo = 32767, hi = -32768;
            for (uint32_t i = s0; i < s1; i++) {
                if (x[i] < lo) lo = x[i];
                if (x[i] > hi) hi = x[i];
            }
            out[b * 2u] = lo;
            out[b * 2u + 1u] = hi;
        }
        got = buckets;
    }
    src_unlock();
    return got;
}

/* 第一行的 novelty 分析（临时缓冲在 PSRAM；失败返回 false 且不改 out）。 */
static bool novelty_build(media_novelty_t *nv, int16_t **x_out, uint32_t *n_out)
{
    if (s_nsrc == 0u || s_pcm == NULL) return false;
    const src_t *src = &s_src[0];
    const size_t frames = (src->frames + MEDIA_CHOP_HOP - 1u) / MEDIA_CHOP_HOP;
    if (frames == 0u) return false;
    nv->nov = heap_caps_malloc(frames * sizeof(float), MALLOC_CAP_SPIRAM);
    nv->lvl = heap_caps_malloc(frames * sizeof(float), MALLOC_CAP_SPIRAM);
    nv->frames = frames;
    if (nv->nov == NULL || nv->lvl == NULL) {
        free(nv->nov);
        free(nv->lvl);
        nv->nov = nv->lvl = NULL;
        nv->frames = 0;
        return false;
    }
    media_chop_novelty(s_pcm + src->off, src->frames, nv);
    *x_out = s_pcm + src->off;
    *n_out = src->frames;
    return true;
}

static void novelty_free(media_novelty_t *nv)
{
    free(nv->nov);
    free(nv->lvl);
    nv->nov = nv->lvl = NULL;
    nv->frames = 0;
}

size_t sample_src_chop_hits(uint8_t sens, uint32_t *pos, size_t cap)
{
    if (pos == NULL || cap == 0u) return 0;
    src_lock();
    size_t n = 0;
    media_novelty_t nv = {0};
    int16_t *x = NULL;
    uint32_t frames = 0;
    if (novelty_build(&nv, &x, &frames)) {
        n = media_chop_hits(x, frames, &nv, sens, pos, cap);
        novelty_free(&nv);
    }
    src_unlock();
    return n;
}

uint32_t sample_src_chop_snap(uint32_t pos, float win_s)
{
    src_lock();
    uint32_t out = pos;
    media_novelty_t nv = {0};
    int16_t *x = NULL;
    uint32_t frames = 0;
    if (novelty_build(&nv, &x, &frames)) {
        out = media_chop_snap(x, frames, &nv, pos, win_s);
        novelty_free(&nv);
    }
    src_unlock();
    return out;
}

size_t sample_src_chop_grid(float bpm, float beats, uint32_t *pos, size_t cap)
{
    if (pos == NULL || cap == 0u) return 0;
    src_lock();
    size_t n = 0;
    if (s_nsrc > 0u) {
        const uint32_t total = s_src[0].frames;
        n = media_chop_grid(0u, total, bpm, beats, pos, cap);
    }
    src_unlock();
    return n;
}

size_t sample_src_chop_equal(uint8_t parts, uint32_t *pos, size_t cap)
{
    if (pos == NULL || cap == 0u || parts == 0u) return 0;
    src_lock();
    size_t n = 0;
    if (s_nsrc > 0u) {
        n = media_chop_equal(0u, s_src[0].frames, parts, pos, cap);
    }
    src_unlock();
    return n;
}

uint32_t sample_src_chop_fit(uint32_t room)
{
    src_lock();
    uint32_t fit = 0;
    if (s_nsrc > 0u && s_marks_n > 0u) {
        media_chop_t ch[MEDIA_CHOP_MAX];
        size_t n = media_chop_list(s_marks, s_marks_n, s_src[0].frames, 0u, ch, MEDIA_CHOP_MAX);
        fit = media_chop_fit(ch, n, room);
    }
    src_unlock();
    return fit;
}

/* FILES：每源一 zone（数据按列表顺序、键域取源里的值）。CHOP：第一行切标记。 */
static bool build_files(uint8_t hdr[480], uint8_t *data, size_t *len)
{
    if (s_nsrc == 0u) return false;
    media_zone_t z[SAMPLE_SRC_MAX];
    for (size_t i = 0; i < s_nsrc; i++) {
        z[i].s = s_pcm + s_src[i].off;
        z[i].n = s_src[i].frames;
        z[i].root = s_src[i].root;
        z[i].lo = s_src[i].lo;
        z[i].hi = s_src[i].hi;
        z[i].loop = s_src[i].loop;
        z[i].ls = 0.0f;
        z[i].le = 1.0f;
    }
    return media_slot_build(s_build_name[0] != '\0' ? s_build_name : s_src[0].name, z, s_nsrc,
                            hdr, data, MEDIA_SLOT_MAX_DATA, len);
}

static bool build_chop(uint8_t hdr[480], uint8_t *data, size_t *len)
{
    if (s_nsrc == 0u || s_marks_n == 0u) return false;
    const src_t *src = &s_src[0];
    media_chop_t ch[MEDIA_CHOP_MAX];
    media_chop_t picked[MEDIA_CHOP_MAX];
    media_zone_t zones[MEDIA_CHOP_MAX];
    size_t n = media_chop_list(s_marks, s_marks_n, src->frames, s_chop_maxlen, ch, MEDIA_CHOP_MAX);
    n = media_chop_pick(ch, n, 0u, 0u, picked, MEDIA_CHOP_MAX);
    if (n == 0u) return false;
    int16_t *tmp = heap_caps_malloc(src->frames * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (tmp == NULL) return false;
    const uint8_t key0 = s_chop_key0 != 0u ? s_chop_key0 : src->root;
    size_t nz = media_chop_zones(s_pcm + src->off, src->frames, picked, n, s_chop_mode,
                                 s_chop_sel, key0, s_chop_loop, tmp, src->frames, zones,
                                 MEDIA_CHOP_MAX);
    bool ok = nz > 0u &&
              media_slot_build(s_build_name[0] != '\0' ? s_build_name : src->name, zones, nz, hdr,
                               data, MEDIA_SLOT_MAX_DATA, len);
    free(tmp);
    return ok;
}

bool sample_src_build(uint8_t slot_kind, uint8_t hdr[480], uint8_t *data, size_t *len)
{
    if (hdr == NULL || data == NULL || len == NULL || slot_kind > 1u) return false;
    *len = 0;
    src_lock();
    bool ok = slot_kind == 1u ? build_chop(hdr, data, len) : build_files(hdr, data, len);
    src_unlock();
    return ok;
}
