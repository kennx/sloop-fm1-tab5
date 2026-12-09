/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * host 单测替身：sloop_core_fm6_patch_pack / _unpack（scripts/fm1-state-test.sh 用）。
 *
 * 真实实现在 sloop_core 的翻译单元里（sound_tab5.c，转调上游 eng_fm6.c 的 static
 * fm6_pack/fm6_unpack），那个 TU 需要整个引擎（hostsim）、存储层与 HAL，不能编进
 * fm1_state 的 host 单测。本文件是上游 eng_fm6.c:82-146 的逐行摘录（fm6_max /
 * fm6_sanitize / fm6_unpack / fm6_pack），只给会话层用例做「边界处 155 ⇄ 128」的判据；
 * 转换本身的逐字节正确性由 scripts/synth-test.sh 对**真实实现**验证（手工向量、
 * FM6_INIT 往返、与 sloop_store_bank_current 同口径）。改动上游布局时两处都要跟。
 */
#include <string.h>

#include "sloop_core.h"

/* 上游 fm6_core.c 的 FP_* 枚举（私有于那个 TU，这里按同一布局重列；主机单测的
 * `_Static_assert` 在 fm1_state_test.c 里对公开常量核对 155 / 21 / 126 / 145）。 */
enum {
    FP_R1 = 0, FP_L1 = 4, FP_BP = 8, FP_LD, FP_RD, FP_LC, FP_RC, FP_RS, FP_AMS, FP_KVS, FP_OL, FP_MODE, FP_FC, FP_FF,
    FP_DET, FP_OP = 21,
    FP_PR1 = 126, FP_PL1 = 130, FP_ALG = 134, FP_FB, FP_OKS, FP_LFS, FP_LFD, FP_LPMD, FP_LAMD, FP_LKS, FP_LFW,
    FP_LPMS, FP_TRNSP, FP_NAME, FP_SIZE = 155
};

_Static_assert(FP_SIZE == SLOOP_FM6_PATCH_SIZE && FP_OP == SLOOP_FM6_OP_FIELDS && FP_NAME == 145,
               "FM6 host double mirrors the public 155B layout");

#define FM6_PACKED_HOST 128u

static uint32_t fm6_max_host(uint32_t i)
{
    static const uint8_t OPMAX[21] = {99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 3, 3, 7, 3, 7, 99, 1, 31, 99, 14};
    static const uint8_t VMAX[19] = {99, 99, 99, 99, 99, 99, 99, 99, 31, 7, 1, 99, 99, 99, 99, 1, 5, 7, 48};
    if (i < 126u) return OPMAX[i % 21u];
    if (i < FP_NAME) return VMAX[i - 126u];
    return 126u;
}

static void fm6_sanitize_host(uint8_t *v)
{
    for (uint32_t i = 0; i < FP_SIZE; i++) {
        if (i >= FP_NAME)
            v[i] = v[i] < 32u || v[i] > 126u ? ' ' : v[i];
        else if (v[i] > fm6_max_host(i))
            v[i] = (uint8_t)fm6_max_host(i);
    }
    v[FP_SIZE] = 0;
}

static void fm6_unpack_host(const uint8_t *b, uint8_t *v)
{
    for (uint32_t k = 0; k < 6u; k++) {
        const uint8_t *o = b + k * 17u;
        uint8_t *d = v + k * FP_OP;
        for (uint32_t i = 0; i < 11u; i++) d[i] = o[i] & 0x7Fu;
        d[FP_LC] = o[11] & 3u;
        d[FP_RC] = (o[11] >> 2) & 3u;
        d[FP_RS] = o[12] & 7u;
        d[FP_DET] = (o[12] >> 3) & 15u;
        d[FP_AMS] = o[13] & 3u;
        d[FP_KVS] = (o[13] >> 2) & 7u;
        d[FP_OL] = o[14] & 0x7Fu;
        d[FP_MODE] = o[15] & 1u;
        d[FP_FC] = (o[15] >> 1) & 31u;
        d[FP_FF] = o[16] & 0x7Fu;
    }
    for (uint32_t i = 0; i < 9u; i++) v[FP_PR1 + i] = b[102 + i] & 0x7Fu;
    v[FP_ALG] &= 31u;
    v[FP_FB] = b[111] & 7u;
    v[FP_OKS] = (b[111] >> 3) & 1u;
    for (uint32_t i = 0; i < 4u; i++) v[FP_LFS + i] = b[112 + i] & 0x7Fu;
    v[FP_LKS] = b[116] & 1u;
    v[FP_LFW] = (b[116] >> 1) & 7u;
    v[FP_LPMS] = (b[116] >> 4) & 7u;
    v[FP_TRNSP] = b[117] & 0x7Fu;
    for (uint32_t i = 0; i < 10u; i++) v[FP_NAME + i] = b[118 + i] & 0x7Fu;
    fm6_sanitize_host(v);
}

static void fm6_pack_host(const uint8_t *v, uint8_t *b)
{
    for (uint32_t k = 0; k < 6u; k++) {
        const uint8_t *o = v + k * FP_OP;
        uint8_t *d = b + k * 17u;
        for (uint32_t i = 0; i < 11u; i++) d[i] = o[i] & 0x7Fu;
        d[11] = (uint8_t)((o[FP_LC] & 3u) | (o[FP_RC] & 3u) << 2);
        d[12] = (uint8_t)((o[FP_RS] & 7u) | (o[FP_DET] & 15u) << 3);
        d[13] = (uint8_t)((o[FP_AMS] & 3u) | (o[FP_KVS] & 7u) << 2);
        d[14] = o[FP_OL] & 0x7Fu;
        d[15] = (uint8_t)((o[FP_MODE] & 1u) | (o[FP_FC] & 31u) << 1);
        d[16] = o[FP_FF] & 0x7Fu;
    }
    for (uint32_t i = 0; i < 9u; i++) b[102 + i] = v[FP_PR1 + i] & 0x7Fu;
    b[110] &= 31u;
    b[111] = (uint8_t)((v[FP_FB] & 7u) | (v[FP_OKS] & 1u) << 3);
    for (uint32_t i = 0; i < 4u; i++) b[112 + i] = v[FP_LFS + i] & 0x7Fu;
    b[116] = (uint8_t)((v[FP_LKS] & 1u) | (v[FP_LFW] & 7u) << 1 | (v[FP_LPMS] & 7u) << 4);
    b[117] = v[FP_TRNSP] & 0x7Fu;
    for (uint32_t i = 0; i < 10u; i++) b[118 + i] = v[FP_NAME + i] & 0x7Fu;
}

void sloop_core_fm6_patch_pack(const uint8_t patch[SLOOP_FM6_PATCH_SIZE],
                               uint8_t packed[SLOOP_FM6_PACKED])
{
    if (packed == NULL) return;
    if (patch == NULL) {
        memset(packed, 0, FM6_PACKED_HOST);
        return;
    }
    fm6_pack_host(patch, packed);
}

bool sloop_core_fm6_patch_unpack(const uint8_t packed[SLOOP_FM6_PACKED],
                                 uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    if (packed == NULL || patch == NULL) return false;
    fm6_unpack_host(packed, patch);
    return true;
}
