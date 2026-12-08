/* sloop_media 采样槽组装（5E-2 Task 7）
 *
 * 逐字节对齐 third_party/sloop-fm1/tools/sampleio.py 的 user_slot()：
 *   - 480B 头：FSMP / v1 / zone 数 / 8B 名字 / 数据长 / CRC32(zlib) / 16×28B zone；
 *   - ADPCM 数据按输入顺序拼接，zone 头按 root 排序（off 保持数据里的位置）；
 *   - rate = round(RATE/44100*65536) = 32768；zone 里 root*16、loop start/end、
 *     predictor/index 取循环点、lo/hi/looped（loop != 0 → 2）。
 * loop+tail（loop=2，n >= 2*64）的循环区间与 sampleio.user_slot 的组合方式见
 * scripts/gen_media_fixtures.py（user_slot 本身只输出 one shot）。
 */
#include "sloop_media.h"

#include <string.h>

#define ZONE_COUNT_MAX 16
#define ZONE_BYTES 28
#define LOOP_MIN 64

typedef struct {
    uint32_t off, n, ls, le;
    int16_t pred;
    uint8_t idx, root, lo, hi, looped;
} zone_meta_t;

static uint32_t crc32_zlib(const uint8_t *d, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)(v >> 24);
}

static void loop_range(const media_zone_t *z, uint32_t *ls, uint32_t *le)
{
    size_t n = z->n;
    if (n == 0) {
        *ls = 0;
        *le = 0;
        return;
    }
    if (z->loop != 2 || n < 2 * LOOP_MIN) {
        *ls = 0;
        *le = (uint32_t)(n - 1);
        return;
    }
    long a = (long)(z->ls * (float)n);
    long b = (long)(z->le * (float)n);
    long maxa = (long)(n - LOOP_MIN - 1);
    if (a < 0) {
        a = 0;
    } else if (a > maxa) {
        a = maxa;
    }
    if (b < a + LOOP_MIN - 1) {
        b = a + LOOP_MIN - 1;
    }
    if (b > (long)(n - 1)) {
        b = (long)(n - 1);
    }
    *ls = (uint32_t)a;
    *le = (uint32_t)b;
}

static void slot_name(const char *name, uint8_t out[8])
{
    size_t k = 0;
    for (size_t i = 0; i < 8 && name && name[i]; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c >= 'a' && c <= 'z') {
            c = (unsigned char)(c - 'a' + 'A');
        }
        if (c >= 0x20 && c <= 0x7E && k < 8) {
            out[k++] = c;
        }
    }
    while (k < 8) {
        out[k++] = 0;
    }
}

bool media_slot_build(const char name[8], const media_zone_t *z, size_t nz, uint8_t hdr[480],
                      uint8_t *data, size_t cap, size_t *len)
{
    if (len) {
        *len = 0;
    }
    if (!hdr || !data || !z || nz < 1 || nz > ZONE_COUNT_MAX) {
        return false;
    }

    size_t total = 0;
    for (size_t i = 0; i < nz; i++) {
        if (z[i].n > 0 && !z[i].s) {
            return false;
        }
        total += (z[i].n + 1) / 2;
    }
    if (total > MEDIA_SLOT_MAX_DATA || total > cap) {
        return false;
    }

    zone_meta_t meta[ZONE_COUNT_MAX];
    size_t off = 0;
    for (size_t i = 0; i < nz; i++) {
        uint32_t ls, le;
        int16_t pred = 0;
        uint8_t idx = 0;
        loop_range(&z[i], &ls, &le);
        size_t want = (z[i].n + 1) / 2;
        size_t got = media_ima_encode_state(z[i].s, z[i].n, ls, data + off, total - off, &pred,
                                            &idx);
        if (got != want) {
            return false;
        }
        meta[i].off = (uint32_t)off;
        meta[i].n = (uint32_t)z[i].n;
        meta[i].ls = ls;
        meta[i].le = le;
        meta[i].pred = pred;
        meta[i].idx = idx;
        meta[i].root = z[i].root;
        meta[i].lo = z[i].lo;
        meta[i].hi = z[i].hi;
        meta[i].looped = z[i].loop != 0 ? 2 : 0;
        off += want;
    }

    /* stable insertion sort by root (sampleio.user_slot keeps the data order) */
    for (size_t i = 1; i < nz; i++) {
        zone_meta_t v = meta[i];
        size_t j = i;
        while (j > 0 && meta[j - 1].root > v.root) {
            meta[j] = meta[j - 1];
            j--;
        }
        meta[j] = v;
    }

    memset(hdr, 0, MEDIA_SLOT_HDR_LEN);
    put_u32(hdr + 0, 0x504D5346u); /* "FSMP" */
    put_u16(hdr + 4, 1);
    hdr[6] = (uint8_t)nz;
    hdr[7] = 0;
    slot_name(name, hdr + 8);
    put_u32(hdr + 16, (uint32_t)off);
    put_u32(hdr + 20, crc32_zlib(data, off));
    /* hdr[24..31] = 0 */

    for (size_t i = 0; i < nz; i++) {
        uint8_t *p = hdr + 32 + i * ZONE_BYTES;
        put_u32(p + 0, meta[i].off);
        put_u32(p + 4, meta[i].n);
        put_u32(p + 8, meta[i].ls);
        put_u32(p + 12, meta[i].le);
        put_u32(p + 16, 32768u); /* round(22050 / 44100 * 65536) */
        put_u16(p + 20, (uint16_t)((uint16_t)meta[i].root * 16u));
        put_u16(p + 22, (uint16_t)meta[i].pred);
        p[24] = meta[i].idx;
        p[25] = meta[i].lo;
        p[26] = meta[i].hi;
        p[27] = meta[i].looped;
    }

    if (len) {
        *len = off;
    }
    return true;
}
