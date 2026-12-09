/*
 * wav_write.c — Canonical PCM WAV 头（5E-6 Task 27）
 *
 * 44 字节 RIFF/WAVE/fmt(16)/data 头，小端：RIFF 大小 = 36 + data，
 * data = frames*channels*bits/8。与 sloop_media 的读取侧（wav.c 的
 * media_wav_parse）同一口径：PCM tag 1、fmt 块长 16、bits ∈ {8,16,24,32}。
 */
#include "sloop_media.h"

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

bool media_wav_write_header(uint32_t rate, uint16_t channels, uint16_t bits, uint32_t frames,
                            uint8_t out[44])
{
    if (!out || channels == 0) {
        return false;
    }
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32) {
        return false;
    }

    const uint32_t block_align = (uint32_t)channels * (uint32_t)(bits / 8u);
    const uint32_t byte_rate = rate * block_align;
    const uint32_t data = frames * block_align;

    out[0] = 'R';
    out[1] = 'I';
    out[2] = 'F';
    out[3] = 'F';
    put_u32(out + 4, 36u + data);
    out[8] = 'W';
    out[9] = 'A';
    out[10] = 'V';
    out[11] = 'E';
    out[12] = 'f';
    out[13] = 'm';
    out[14] = 't';
    out[15] = ' ';
    put_u32(out + 16, 16u); /* fmt 块长 */
    put_u16(out + 20, 1u);  /* PCM */
    put_u16(out + 22, channels);
    put_u32(out + 24, rate);
    put_u32(out + 28, byte_rate);
    put_u16(out + 32, (uint16_t)block_align);
    put_u16(out + 34, bits);
    out[36] = 'd';
    out[37] = 'a';
    out[38] = 't';
    out[39] = 'a';
    put_u32(out + 40, data);
    return true;
}
