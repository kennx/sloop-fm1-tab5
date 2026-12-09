/*
 * sloop_rec — 流式分数步长重采样（立体声交错 int16）
 *
 * 纯 C11（只依赖 <stddef.h>/<stdint.h>）：host 单测直接编译本头与 src.c，无 IDF/
 * FreeRTOS 依赖。消费端从 UAC 采集环按设备率取帧，重采样到 44 100 后加进音频块。
 *
 * step 是「输入帧 / 输出帧」：48k→44.1k = 160/147；同率直通 = 1.0。
 * 跨块保持 pos 与 last：调用方可以按任意块长喂（每次至少 2 帧才能开始产出；
 * 1 帧的块会先攒着，下一块补出）。按固定块输出 n 帧时，**必须**用
 * `rec_src_need_in(s, n)` 决定本次输入帧数（48k 的 256 帧块是 278/279 帧，
 * 随相位在两者间切换）；喂多了会把 pos 推过 -1，后续块产生重复/错位帧。
 * cap 必须 ≥ n（本函数最多写 cap 帧）。
 */
#ifndef SLOOP_REC_SRC_H
#define SLOOP_REC_SRC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double pos;       /* 下一个输出帧在输入流里的位置（跨块连续） */
    double step;      /* from/to；44.1k 直通时 = 1.0 */
    int16_t last[2];  /* 上一输入块的最后一帧（插值端点） */
    uint8_t primed;
} rec_src_t;

void rec_src_init(rec_src_t *s, uint32_t from, uint32_t to);

/* 为产出 n 帧、且让下一次调用的 pos 仍落在 (-1, 0]，本次应喂的输入帧数
 * （= ceil(pos + n*step)，下界 2）。固定块长重采样的调用方必须用它。 */
size_t rec_src_need_in(const rec_src_t *s, size_t n);

/* in/n 是输入帧（立体声交错），out/cap 是输出帧；返回写入帧数（≤ cap）。
 * 跨块保持 pos/last：调用方可以按任意块长喂。n==0 返回 0。
 * 线性插值（输出 = (1-fr)*a + fr*b，fr = pos 的小数部分）。纯函数、无 I/O。 */
size_t rec_src_process(rec_src_t *s, const int16_t *in, size_t n, int16_t *out, size_t cap);

/* 填充度微调：把 step 设到 from/to * (1 + ppm*1e-6)，钳在 ±0.2%。 */
void rec_src_set_ppm(rec_src_t *s, uint32_t from, uint32_t to, int32_t ppm);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_REC_SRC_H */
