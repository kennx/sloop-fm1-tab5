/*
 * FM6 算法链图布局表（5E-4 Task 17；sloop_ui 内部头文件）。
 *
 * 32 个算法（屏幕编号 1..32，数组下标 0..31）的**纯数据**几何：算子方框的
 * 列/行、载波集合、反馈环与调制连线。数据逐条来自 Sloop Go 的
 * `third_party/sloop-fm1-go/android/.../proto/Fm6.kt`：`ALGS`（msfa fm6_core.c
 * 的算法表）经 `alg()` 展开成图、再经 `algLayout()` 摆位；本表的 x/row 就是
 * 那两段 Kotlin 的计算结果（不是另写一套摆位规则）。
 *
 * 本文件与 fm6_alg_layout.c **不含 LVGL**：几何/图关系是纯数据，host 单测
 * （scripts/knob-test.sh）与固件同源编译。绘制在 page_fm6p.c。
 *
 * 坐标约定：
 *  - `x[op-1]`：算子的水平位置，单位是**半列**（2 = 一列）；Sloop Go 的
 *    `algLayout` 会用两个位置的平均值居中，故存在 *.5 列，乘 2 后是整数。
 *  - `cols`：图宽，同样以半列为单位（= 最大 x + 2，即右缘方框再占一列）。
 *  - `row[op-1]`：0 = 载波行（DX7 画法的最下一行）；每个调制者的行号比它调制
 *    的算子大 1，所以连线总是向上走。
 *  - `carriers`：6 位掩码，bit n-1 = 算子 n 是载波（与上游 `Fm6.carriers` 一致）。
 *  - `mods`：调制连线条数；`mod[i] = {from, to}` 表示算子 from 调制算子 to。
 *  - `fb_from` / `fb_to`：反馈环的源/目标算子（1..6；源 = 目标即自环）。
 */
#pragma once

#include <stdint.h>

#define SLOOP_FM6_ALG_COUNT 32
#define SLOOP_FM6_ALG_OPS 6

typedef struct {
    uint8_t rows;
    uint8_t cols;
    int8_t x[6];
    uint8_t row[6];
    uint8_t carriers;
    uint8_t fb_from, fb_to;
    uint8_t mods;
    uint8_t mod[6][2];
} sloop_alg_layout_t;

/* 算法 0..31 的布局；越界返回 NULL。 */
const sloop_alg_layout_t *sloop_fm6_alg_layout(uint8_t alg);
