/*
 * sloop-fm1-tab5 — sloop_media：WAV / IMA ADPCM / 重采样 / 峰值归一（5E-1）
 *                  + 采样槽组装（5E-2 Task 7）+ WAV 头写出（5E-6 Task 27）
 *
 * 纯函数组件：无 I/O、无 FreeRTOS、无 LVGL、无 ESP-IDF 头，host 可直接编译测试。
 * 数值口径以 third_party/sloop-fm1/tools/sampleio.py 为 oracle：
 *   - resample  = 先按 ratio 做移动平均（降采样），再做线性插值（含端点），
 *                 step = from/to，循环条件 p < n-1；
 *   - ima_encode = predictor 0 / index 0、低半字节先写、4 bit IMA；
 *   - WAV 解码 = 各声道按归一化浮点求和后平均（2 声道 (l+r)/2），
 *                 float 钳位到 int16、8-bit 去 128 偏置；
 *   - user_slot = 480B 头 + ADPCM 数据（FSMP v1、16×28B zone、CRC32 zlib）。
 *
 * 输出缓冲一律由调用方提供（设备侧为 PSRAM）。容量不足时返回实际写入量。
 */
#ifndef SLOOP_MEDIA_H
#define SLOOP_MEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t rate;
    uint16_t channels;
    uint16_t bits;
    uint32_t frames;
} media_wav_info_t;

/* RIFF/WAVE 头解析：接受 PCM 8/16/24/32 与 IEEE float32（含 WAVE_FORMAT_EXTENSIBLE），
 * 拒绝压缩格式；data 截断时 frames 按文件实际可读字节计。 */
bool media_wav_parse(const uint8_t *d, size_t n, media_wav_info_t *out);

/* 44 字节 Canonical PCM WAV 头（RIFF/WAVE/fmt 16/data），frames 为总帧数；
 * bits 只接受 8/16/24/32，其他返回 false。小端。 */
bool media_wav_write_header(uint32_t rate, uint16_t channels, uint16_t bits,
                            uint32_t frames, uint8_t out[44]);

/* 解码为 int16 单声道（多声道混音、float 四舍五入并钳位）；最多写 cap 帧，
 * 实际写入帧数经 frames 返回，rate 为源采样率。 */
bool media_wav_decode_mono(const uint8_t *d, size_t n, int16_t *out, size_t cap,
                           size_t *frames, uint32_t *rate);

/* 线性插值重采样（与 sampleio.resample 同口径）；返回写入 out 的样本数。 */
size_t media_resample_to(const int16_t *in, size_t n, uint32_t from, uint32_t to,
                         int16_t *out, size_t cap);

/* 按绝对值峰值把 x 缩放到 peak（half-to-even 舍入）；全零不除零。 */
void media_normalize(int16_t *x, size_t n, int16_t peak);

/* IMA ADPCM 4-bit 编码（predictor/index 从 0 起，低半字节先写）；返回字节数，
 * 最多编码 cap*2 个样本，奇数样本尾部补 0 半字节。 */
size_t media_ima_encode(const int16_t *x, size_t n, size_t loop_start, uint8_t *out,
                        size_t cap);

/* 同 media_ima_encode，另返回 loop_start 处的 predictor/index（槽头用）；
 * loop_start >= n 时按 (0,0) 返回（与 Smp.kt imaEncode 同口径）。 */
size_t media_ima_encode_state(const int16_t *x, size_t n, size_t loop_start, uint8_t *out,
                              size_t cap, int16_t *loop_pred, uint8_t *loop_idx);

/* 采样槽 zone：int16 PCM @22 050 Hz；loop 0 = one shot、1 = loop、2 = loop+tail
 * （ls/le 为文件的分数位置，loop+tail 且 n >= 2*64 时生效）。lo/hi 为 MIDI 键域。 */
typedef struct {
    const int16_t *s;
    size_t n;
    uint8_t root, lo, hi, loop;
    float ls, le;
} media_zone_t;

#define MEDIA_SLOT_HDR_LEN 480
#define MEDIA_SLOT_RATE 22050
#define MEDIA_SLOT_MAX_DATA 81408

/* 组装采样槽（与 sampleio.user_slot 逐字节同口径）：480B 头写入 hdr，
 * ADPCM 数据写入 data（cap 字节），总数据长经 len 返回。
 * zone 按 root 排序写头、数据保持输入顺序；1..16 个 zone、数据 <= 81 408B，
 * 否则返回 false（len 为 0）。 */
bool media_slot_build(const char name[8], const media_zone_t *z, size_t nz,
                      uint8_t hdr[480], uint8_t *data, size_t cap, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_MEDIA_H */
