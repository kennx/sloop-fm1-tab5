/* sloop_media WAV 解析与单声道解码（5E-1 Task 3）
 *
 * 口径对齐 third_party/sloop-fm1/tools/sampleio.py：
 *   - wav_chunks：每个 id 取第一次出现，块长度奇数时补 1 字节；
 *   - wav_format：tag 0xFFFE（EXTENSIBLE）的 bits 仍取 offset 14，子格式取 offset 24；
 *   - read_any_wav：各声道先归一到 [-1,1)，再求和/声道数；data 截断按文件可读字节取整。
 * 复数声道混音用 double 左到右累加（Python 的逐道 sum 顺序）。
 */
#include "sloop_media.h"

#include <math.h>
#include <string.h>

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int32_t le24s(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    return (int32_t)((u & 0x800000u) ? (int64_t)u - 0x1000000 : (int64_t)u);
}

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

bool media_wav_parse(const uint8_t *d, size_t n, media_wav_info_t *out)
{
    if (!d || !out || n < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) {
        return false;
    }

    size_t fmt_off = 0, data_off = 0;
    uint32_t data_len = 0;
    bool have_fmt = false, have_data = false;

    size_t i = 12;
    while (i + 8 <= n) {
        const uint8_t *id = d + i;
        uint32_t sz = le32(d + i + 4);
        size_t body = i + 8;
        if (!have_fmt && memcmp(id, "fmt ", 4) == 0) {
            fmt_off = body;
            have_fmt = true;
        }
        if (!have_data && memcmp(id, "data", 4) == 0) {
            data_off = body;
            data_len = sz;
            have_data = true;
        }
        size_t next = body + (size_t)sz + (sz & 1u);
        if (next <= i || next > n) {
            break;
        }
        i = next;
    }

    if (!have_fmt || (size_t)fmt_off + 16 > n) {
        return false;
    }

    uint16_t tag = le16(d + fmt_off);
    uint16_t channels = le16(d + fmt_off + 2);
    uint32_t rate = le32(d + fmt_off + 4);
    uint16_t bits = le16(d + fmt_off + 14);

    if (tag == 0xFFFEu) {
        if ((size_t)fmt_off + 26 > n) {
            return false;
        }
        tag = le16(d + fmt_off + 24);
    }

    if (channels == 0 || rate == 0) {
        return false;
    }
    bool pcm = tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    bool flt = tag == 3 && bits == 32;
    if (!pcm && !flt) {
        return false;
    }

    size_t frame = (size_t)channels * (bits / 8u);
    size_t avail = 0;
    if (have_data && data_off <= n) {
        avail = (size_t)data_len;
        if (avail > n - data_off) {
            avail = n - data_off;
        }
    }

    out->rate = rate;
    out->channels = channels;
    out->bits = bits;
    out->frames = (uint32_t)(avail / frame);
    return true;
}

static double sample_value(uint16_t tag, uint16_t bits, const uint8_t *p)
{
    if (tag == 3) {
        uint32_t u = le32(p);
        float f;
        memcpy(&f, &u, sizeof(f));
        return (double)f;
    }
    switch (bits) {
    case 8:
        return ((double)((int)p[0] - 128)) / 128.0;
    case 16:
        return (double)(int16_t)le16(p) / 32768.0;
    case 24:
        return (double)le24s(p) / 8388608.0;
    default: {
        int32_t s = (int32_t)le32(p);
        return (double)s / 2147483648.0;
    }
    }
}

bool media_wav_decode_mono(const uint8_t *d, size_t n, int16_t *out, size_t cap, size_t *frames,
                           uint32_t *rate)
{
    if (!frames || !rate) {
        return false;
    }

    media_wav_info_t info;
    if (!media_wav_parse(d, n, &info)) {
        return false;
    }

    /* 重新定位 data 块（parse 只给出帧数；这里按同一规则再扫一次，避免暴露内部偏移） */
    size_t data_off = 0;
    bool have_data = false;
    size_t i = 12;
    while (i + 8 <= n) {
        uint32_t sz = le32(d + i + 4);
        size_t body = i + 8;
        if (memcmp(d + i, "data", 4) == 0) {
            data_off = body;
            have_data = true;
            break;
        }
        size_t next = body + (size_t)sz + (sz & 1u);
        if (next <= i || next > n) {
            break;
        }
        i = next;
    }

    size_t n_out = info.frames < cap ? info.frames : cap;
    if (n_out && (!out || !have_data || data_off > n)) {
        return false;
    }

    uint16_t tag = 1;
    size_t fmt_off = 0;
    i = 12;
    while (i + 8 <= n) {
        uint32_t sz = le32(d + i + 4);
        size_t body = i + 8;
        if (memcmp(d + i, "fmt ", 4) == 0) {
            fmt_off = body;
            tag = le16(d + fmt_off);
            if (tag == 0xFFFEu) {
                tag = le16(d + fmt_off + 24);
            }
            break;
        }
        size_t next = body + (size_t)sz + (sz & 1u);
        if (next <= i || next > n) {
            break;
        }
        i = next;
    }

    size_t bps = info.bits / 8u;
    size_t frame_bytes = (size_t)info.channels * bps;
    for (size_t f = 0; f < n_out; f++) {
        const uint8_t *base = d + data_off + f * frame_bytes;
        double acc = 0.0;
        for (uint16_t c = 0; c < info.channels; c++) {
            acc += sample_value(tag, info.bits, base + (size_t)c * bps);
        }
        out[f] = to_i16(acc / (double)info.channels * 32768.0);
    }

    *frames = n_out;
    *rate = info.rate;
    return true;
}
