/*
 * sloop-fm1-tab5 — sloop_media 动态处理：录音链路的压限器（5E-6 Task 27）
 *
 * 逐行对齐 third_party/sloop-fm1-go/.../audio/Dynamics.kt（124 行）：
 *   - 前馈峰值压缩器：软拐点 + dB 域启动/释放一阶平滑；
 *   - 2 ms 看前砖墙限幅器：每帧所需增益取窗口最小值、慢释放后在窗口内平均，
 *     增益恰好在峰值到达被延迟的音频时降到位，绝不放过一个峰值；
 *   - 限幅器开启时音频整体延迟 2 ms（与上游一致）。
 *
 * int16 边界 ↔ 浮点内核：内部一律 x/32768 归一，处理完乘回并四舍五入，
 * 钳到 [-32768, 32767]（钳位即 clip_out = 1）。
 *
 * 纯 C11 + <math.h>：无 I/O / FreeRTOS / LVGL / ESP-IDF 头，不 malloc；
 * 状态全在调用方给的 buf 里（设备侧 PSRAM），不使用文件级静态可变状态。
 */
#ifndef SLOOP_DYN_H
#define SLOOP_DYN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool comp_on;     /* 压缩器开关 */
    int8_t thr_db;    /* 阈值 dB，默认 -18 */
    uint8_t ratio10;  /* 比率 ×10，30 = 3.0:1 */
    uint8_t atk_ms;   /* 启动 ms */
    uint8_t rel10;    /* 释放 ×10ms，15 = 150 ms */
    uint8_t knee_db;  /* 软拐点宽度 dB */
    int8_t makeup_db; /* 补偿增益 dB */
    bool lim_on;
    int16_t ceil10;      /* 限幅天花板 ×10dB：-10 = -1.0 dBFS */
    uint16_t lim_rel10;  /* 限幅释放 ×10ms */
} sloop_dyn_cfg_t;

typedef struct sloop_dyn sloop_dyn_t;

/* 看前窗 n = max(8, rate*2/1000) 帧：增益 n + 释放 n + 延迟 2n = 4n 个 float，
 * 48 kHz 时 384 个 float（1 536 B）——SLOOP_DYN_FLOATS 即该标称工作区规模。
 * 另需实例头 9 个 float，故实际分配一律用 sloop_dyn_size(rate)（= 9 + 4n），
 * buf 至少这么多 float 且 4 字节对齐。 */
#define SLOOP_DYN_FLOATS 384

/* 所需 float 数（含实例头）；rate 0 返回 0。 */
size_t sloop_dyn_size(uint32_t rate);

/* 在 buf 上就地构造实例；rate 0、buf 空/未 4 字节对齐、len 不足、
 * ch 非 1/2 返回 NULL。 */
sloop_dyn_t *sloop_dyn_create(uint32_t rate, uint8_t ch, float *buf, size_t len);

/* 清空全部状态（增益/包络/限幅器窗口与延迟线、reduction）。 */
void sloop_dyn_reset(sloop_dyn_t *d);

/* 原地处理 frames 帧交错 int16。
 * 返回本次块的增益衰减（dB，≤0，四舍五入到 int8 并钳在 -96..0）；clip_out 置 1
 * 表示处理后有样本被钳到 ±32767。cfg 为 NULL 等价于全关。 */
void sloop_dyn_process(sloop_dyn_t *d, int16_t *interleaved, size_t frames,
                       const sloop_dyn_cfg_t *cfg, int8_t *gr_db_out, uint8_t *clip_out);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_DYN_H */
