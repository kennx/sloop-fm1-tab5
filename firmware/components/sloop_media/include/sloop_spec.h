/*
 * sloop-fm1-tab5 — sloop_media 频谱：录音页的频谱分析（5E-6 Task 27）
 *
 * 逐行对齐 third_party/sloop-fm1-go/.../audio/Spectrum.kt（105 行）：
 *   - 4096 点 Hann 窗 FFT（位反转 radix-2），取最后 min(n, 4096) 个样本；
 *     不足 4096 时在**前端**补零并按满窗归一（不做分块重算）；
 *   - 192 个显示点，在 20 Hz..20 kHz 的对数频率轴上均匀分布；
 *   - 频带宽于一个 bin 取区间最大值，窄于一个 bin 按小数 bin 线性插值；
 *   - 每点加 3 dB/oct 倾斜（1 kHz 处 0 dB），并钳到 -120 dBFS 底噪。
 *
 * 预计算表（Hann 窗、旋转因子、位反转、位频带表）与 FFT 临时缓冲全部构造在
 * 调用方给的 mem 里（设备侧 PSRAM）。纯 C11 + <math.h>：无 I/O / FreeRTOS /
 * LVGL / ESP-IDF 头，不 malloc，不用 VLA 或大栈数组。
 */
#ifndef SLOOP_SPEC_H
#define SLOOP_SPEC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SLOOP_SPEC_POINTS 192
#define SLOOP_SPEC_SIZE 4096
#define SLOOP_SPEC_F_MIN 20.0f
#define SLOOP_SPEC_F_MAX 20000.0f
#define SLOOP_SPEC_TILT 3.0f /* dB/oct，1 kHz 处 0 dB */
#define SLOOP_SPEC_FLOOR (-120.0f)

typedef struct sloop_spec sloop_spec_t;

/* 预计算表与临时缓冲的总字节数（与 rate 无关：频带表按 rate 在 create 时填）。 */
size_t sloop_spec_bytes(uint32_t rate);

/* 就地构造于 mem（4 字节对齐、长度 ≥ sloop_spec_bytes(rate)）。
 * rate 0、mem 空/未 4 字节对齐、len 不足返回 NULL。 */
sloop_spec_t *sloop_spec_create(uint32_t rate, void *mem, size_t len);

/* 取 mono 的最后 min(n, SLOOP_SPEC_SIZE) 个样本分析；out 写 192 个 dBFS。 */
void sloop_spec_analyze(sloop_spec_t *s, const int16_t *mono, size_t n, float *out);

/* 第 point 个显示点的中心频率 Hz（测试与页面共用）。 */
float sloop_spec_freq(size_t point);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_SPEC_H */
