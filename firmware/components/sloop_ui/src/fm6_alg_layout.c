/*
 * FM6 算法链图的 32 组纯数据布局（5E-4 Task 17；来源见 fm6_alg_layout.h）。
 *
 * 表体逐条照 Sloop Go `proto/Fm6.kt` 的 `ALGS` / `alg()` / `algLayout()` 输出：
 * 载波行在 row 0、调制者逐级上移、两个位置之间的调制者居中（x 为半列）；
 * `carriers` 与上游 `Fm6.carriers` 的集合逐位一致。改表前先跑
 * scripts/knob-test.sh 的 fm6_alg 段（32 算法不变量 + alg 17 载波集）。
 */
#include "fm6_alg_layout.h"

#include <stddef.h>

static const sloop_alg_layout_t k_sloop_fm6_alg_layouts[SLOOP_FM6_ALG_COUNT] = {
    /* alg 1 */
    { .rows = 4, .cols = 4, .x = {0, 0, 2, 2, 2, 2}, .row = {0, 1, 0, 1, 2, 3},
      .carriers = 0x05, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 4}, {6, 5}} },
    /* alg 2 */
    { .rows = 4, .cols = 4, .x = {0, 0, 2, 2, 2, 2}, .row = {0, 1, 0, 1, 2, 3},
      .carriers = 0x05, .fb_from = 2, .fb_to = 2, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 4}, {6, 5}} },
    /* alg 3 */
    { .rows = 3, .cols = 4, .x = {0, 0, 0, 2, 2, 2}, .row = {0, 1, 2, 0, 1, 2},
      .carriers = 0x09, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {3, 2}, {5, 4}, {6, 5}} },
    /* alg 4 */
    { .rows = 3, .cols = 4, .x = {0, 0, 0, 2, 2, 2}, .row = {0, 1, 2, 0, 1, 2},
      .carriers = 0x09, .fb_from = 4, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {3, 2}, {5, 4}, {6, 5}} },
    /* alg 5 */
    { .rows = 2, .cols = 6, .x = {0, 0, 2, 2, 4, 4}, .row = {0, 1, 0, 1, 0, 1},
      .carriers = 0x15, .fb_from = 6, .fb_to = 6, .mods = 3,
      .mod = {{2, 1}, {4, 3}, {6, 5}} },
    /* alg 6 */
    { .rows = 2, .cols = 6, .x = {0, 0, 2, 2, 4, 4}, .row = {0, 1, 0, 1, 0, 1},
      .carriers = 0x15, .fb_from = 5, .fb_to = 6, .mods = 3,
      .mod = {{2, 1}, {4, 3}, {6, 5}} },
    /* alg 7 */
    { .rows = 3, .cols = 6, .x = {0, 0, 3, 2, 4, 4}, .row = {0, 1, 0, 1, 1, 2},
      .carriers = 0x05, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 3}, {6, 5}} },
    /* alg 8 */
    { .rows = 3, .cols = 6, .x = {0, 0, 3, 2, 4, 4}, .row = {0, 1, 0, 1, 1, 2},
      .carriers = 0x05, .fb_from = 4, .fb_to = 4, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 3}, {6, 5}} },
    /* alg 9 */
    { .rows = 3, .cols = 6, .x = {0, 0, 3, 2, 4, 4}, .row = {0, 1, 0, 1, 1, 2},
      .carriers = 0x05, .fb_from = 2, .fb_to = 2, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 3}, {6, 5}} },
    /* alg 10 */
    { .rows = 3, .cols = 6, .x = {0, 0, 0, 3, 2, 4}, .row = {0, 1, 2, 0, 1, 1},
      .carriers = 0x09, .fb_from = 3, .fb_to = 3, .mods = 4,
      .mod = {{2, 1}, {3, 2}, {5, 4}, {6, 4}} },
    /* alg 11 */
    { .rows = 3, .cols = 6, .x = {0, 0, 0, 3, 2, 4}, .row = {0, 1, 2, 0, 1, 1},
      .carriers = 0x09, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {3, 2}, {5, 4}, {6, 4}} },
    /* alg 12 */
    { .rows = 2, .cols = 8, .x = {0, 0, 4, 2, 4, 6}, .row = {0, 1, 0, 1, 1, 1},
      .carriers = 0x05, .fb_from = 2, .fb_to = 2, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 3}, {6, 3}} },
    /* alg 13 */
    { .rows = 2, .cols = 8, .x = {0, 0, 4, 2, 4, 6}, .row = {0, 1, 0, 1, 1, 1},
      .carriers = 0x05, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 3}, {6, 3}} },
    /* alg 14 */
    { .rows = 3, .cols = 6, .x = {0, 0, 3, 3, 2, 4}, .row = {0, 1, 0, 1, 2, 2},
      .carriers = 0x05, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 4}, {6, 4}} },
    /* alg 15 */
    { .rows = 3, .cols = 6, .x = {0, 0, 3, 3, 2, 4}, .row = {0, 1, 0, 1, 2, 2},
      .carriers = 0x05, .fb_from = 2, .fb_to = 2, .mods = 4,
      .mod = {{2, 1}, {4, 3}, {5, 4}, {6, 4}} },
    /* alg 16 */
    { .rows = 3, .cols = 6, .x = {2, 0, 2, 2, 4, 4}, .row = {0, 1, 1, 2, 1, 2},
      .carriers = 0x01, .fb_from = 6, .fb_to = 6, .mods = 5,
      .mod = {{2, 1}, {3, 1}, {5, 1}, {4, 3}, {6, 5}} },
    /* alg 17 */
    { .rows = 3, .cols = 6, .x = {2, 0, 2, 2, 4, 4}, .row = {0, 1, 1, 2, 1, 2},
      .carriers = 0x01, .fb_from = 2, .fb_to = 2, .mods = 5,
      .mod = {{2, 1}, {3, 1}, {5, 1}, {4, 3}, {6, 5}} },
    /* alg 18 */
    { .rows = 4, .cols = 6, .x = {2, 0, 2, 4, 4, 4}, .row = {0, 1, 1, 1, 2, 3},
      .carriers = 0x01, .fb_from = 3, .fb_to = 3, .mods = 5,
      .mod = {{2, 1}, {3, 1}, {4, 1}, {5, 4}, {6, 5}} },
    /* alg 19 */
    { .rows = 3, .cols = 6, .x = {0, 0, 0, 2, 4, 3}, .row = {0, 1, 2, 0, 0, 1},
      .carriers = 0x19, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {3, 2}, {6, 4}, {6, 5}} },
    /* alg 20 */
    { .rows = 2, .cols = 8, .x = {0, 2, 1, 5, 4, 6}, .row = {0, 0, 1, 0, 1, 1},
      .carriers = 0x0B, .fb_from = 3, .fb_to = 3, .mods = 4,
      .mod = {{3, 1}, {3, 2}, {5, 4}, {6, 4}} },
    /* alg 21 */
    { .rows = 2, .cols = 8, .x = {0, 2, 1, 4, 6, 5}, .row = {0, 0, 1, 0, 0, 1},
      .carriers = 0x1B, .fb_from = 3, .fb_to = 3, .mods = 4,
      .mod = {{3, 1}, {3, 2}, {6, 4}, {6, 5}} },
    /* alg 22 */
    { .rows = 2, .cols = 8, .x = {0, 0, 2, 4, 6, 4}, .row = {0, 1, 0, 0, 0, 1},
      .carriers = 0x1D, .fb_from = 6, .fb_to = 6, .mods = 4,
      .mod = {{2, 1}, {6, 3}, {6, 4}, {6, 5}} },
    /* alg 23 */
    { .rows = 2, .cols = 8, .x = {0, 2, 2, 4, 6, 5}, .row = {0, 0, 1, 0, 0, 1},
      .carriers = 0x1B, .fb_from = 6, .fb_to = 6, .mods = 3,
      .mod = {{3, 2}, {6, 4}, {6, 5}} },
    /* alg 24 */
    { .rows = 2, .cols = 10, .x = {0, 2, 4, 6, 8, 6}, .row = {0, 0, 0, 0, 0, 1},
      .carriers = 0x1F, .fb_from = 6, .fb_to = 6, .mods = 3,
      .mod = {{6, 3}, {6, 4}, {6, 5}} },
    /* alg 25 */
    { .rows = 2, .cols = 10, .x = {0, 2, 4, 6, 8, 7}, .row = {0, 0, 0, 0, 0, 1},
      .carriers = 0x1F, .fb_from = 6, .fb_to = 6, .mods = 2,
      .mod = {{6, 4}, {6, 5}} },
    /* alg 26 */
    { .rows = 2, .cols = 8, .x = {0, 2, 2, 5, 4, 6}, .row = {0, 0, 1, 0, 1, 1},
      .carriers = 0x0B, .fb_from = 6, .fb_to = 6, .mods = 3,
      .mod = {{3, 2}, {5, 4}, {6, 4}} },
    /* alg 27 */
    { .rows = 2, .cols = 8, .x = {0, 2, 2, 5, 4, 6}, .row = {0, 0, 1, 0, 1, 1},
      .carriers = 0x0B, .fb_from = 3, .fb_to = 3, .mods = 3,
      .mod = {{3, 2}, {5, 4}, {6, 4}} },
    /* alg 28 */
    { .rows = 3, .cols = 6, .x = {0, 0, 2, 2, 2, 4}, .row = {0, 1, 0, 1, 2, 0},
      .carriers = 0x25, .fb_from = 5, .fb_to = 5, .mods = 3,
      .mod = {{2, 1}, {4, 3}, {5, 4}} },
    /* alg 29 */
    { .rows = 2, .cols = 8, .x = {0, 2, 4, 4, 6, 6}, .row = {0, 0, 0, 1, 0, 1},
      .carriers = 0x17, .fb_from = 6, .fb_to = 6, .mods = 2,
      .mod = {{4, 3}, {6, 5}} },
    /* alg 30 */
    { .rows = 3, .cols = 8, .x = {0, 2, 4, 4, 4, 6}, .row = {0, 0, 0, 1, 2, 0},
      .carriers = 0x27, .fb_from = 5, .fb_to = 5, .mods = 2,
      .mod = {{4, 3}, {5, 4}} },
    /* alg 31 */
    { .rows = 2, .cols = 10, .x = {0, 2, 4, 6, 8, 8}, .row = {0, 0, 0, 0, 0, 1},
      .carriers = 0x1F, .fb_from = 6, .fb_to = 6, .mods = 1,
      .mod = {{6, 5}} },
    /* alg 32 */
    { .rows = 1, .cols = 12, .x = {0, 2, 4, 6, 8, 10}, .row = {0, 0, 0, 0, 0, 0},
      .carriers = 0x3F, .fb_from = 6, .fb_to = 6, .mods = 0,
      .mod = {{0, 0}} },
};

const sloop_alg_layout_t *sloop_fm6_alg_layout(uint8_t alg)
{
    if (alg >= SLOOP_FM6_ALG_COUNT) {
        return NULL;
    }
    return &k_sloop_fm6_alg_layouts[alg];
}
