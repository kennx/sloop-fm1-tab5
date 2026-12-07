/* sloop_media IMA ADPCM 4-bit 编码（5E-1 Task 3）
 *
 * 逐行对齐 third_party/sloop-fm1/tools/sampleio.py 的 ima_encode()：
 * predictor 0 / index 0 起，低半字节先写；尾样本奇数补 0 半字节。
 * steps / index 调整表与上游完全一致。
 */
#include "sloop_media.h"

static const int16_t ima_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55,
    60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337,
    371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
    1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
    22385, 24623, 27086, 29794, 32767
};

static const int8_t ima_index[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static uint8_t ima_nibble(int16_t sample, int32_t *pred, int *idx)
{
    int32_t step = ima_step[*idx];
    int32_t diff = (int32_t)sample - *pred;
    uint8_t code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }
    int32_t vd = step >> 3;
    if (diff >= step) {
        code |= 4;
        diff -= step;
        vd += step;
    }
    if (diff >= (step >> 1)) {
        code |= 2;
        diff -= step >> 1;
        vd += step >> 1;
    }
    if (diff >= (step >> 2)) {
        code |= 1;
        vd += step >> 2;
    }
    *pred = (code & 8) ? *pred - vd : *pred + vd;
    if (*pred > 32767) {
        *pred = 32767;
    } else if (*pred < -32768) {
        *pred = -32768;
    }
    *idx += ima_index[code & 7];
    if (*idx < 0) {
        *idx = 0;
    } else if (*idx > 88) {
        *idx = 88;
    }
    return code;
}

size_t media_ima_encode(const int16_t *x, size_t n, size_t loop_start, uint8_t *out, size_t cap)
{
    (void)loop_start; /* Task 3 的接口不返回 loop 状态；Task 7 组装槽头时另取 */
    if (!x || !out || cap == 0 || n == 0) {
        return 0;
    }

    int32_t pred = 0;
    int idx = 0;
    size_t i = 0;
    size_t wrote = 0;
    while (i < n && wrote < cap) {
        uint8_t lo = ima_nibble(x[i++], &pred, &idx);
        uint8_t hi = 0;
        if (i < n) {
            hi = ima_nibble(x[i++], &pred, &idx);
        }
        out[wrote++] = (uint8_t)(lo | (uint8_t)(hi << 4));
    }
    return wrote;
}
