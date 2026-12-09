/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * sloop-fm1-tab5 — COMPANION 采样上传会话（5E-2 Task 9a）
 *
 * 纯 C 状态机（host 可测，scripts/fm1-state-test.sh）：把一份 480B header + ADPCM 数据按
 * 上游 SMP_* 的顺序排成请求 —— SMP_BEGIN(slot) → SMP_WRITE(slot, off, 256B) … → SMP_END(slot, hdr)。
 * 一次只有一个会话与一个 outstanding 请求；数据从 offset 512 起、每块 256 字节（末块可短），
 * 偏移永远 256 对齐。请求由工作壳（fm1_state_task.c）经 fm1_session 发到 FM-1；本文件不发帧。
 *
 * 失败纪律：协议层 rc ≠ 0 或传输失败 ⇒ **立即停止**并把 rc 留给调用方（0xFF = 传输/超时），
 * 绝不重发已经落到 flash 的写。断链同样清会话并置 0xFF；空闲时的断链**保留**上一次 rc——
 * sample_job 在 busy 落下的同一拍读 rc，重置会让一次失败的导入被当成成功。
 *
 * 数据所有权：调用方（sample_job）保留 hdr/data 直到 fm1_smp_busy() 为 false。每次 WRITE 请求在
 * 状态机内拷 256B 到自己的 chunk（会话只读调用方缓冲，不写），因此链路事件提前结束会话时
 * 调用方可以立刻释放缓冲。
 */
#ifndef FM1_SMP_H
#define FM1_SMP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "editor_proto.h"
#include "sloop_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_SMP_SLOTS EDP_SMP_SLOTS

typedef enum {
    FM1_SMP_IDLE = 0,
    FM1_SMP_BEGIN,
    FM1_SMP_WRITE,
    FM1_SMP_END,
} fm1_smp_phase_t;

typedef enum {
    FM1_SMP_REQ_BEGIN = 0,
    FM1_SMP_REQ_WRITE,
    FM1_SMP_REQ_END,
} fm1_smp_req_kind_t;

#define FM1_SMP_RC_TRANSPORT 0xFFu /* 超时 / 链路错误 / 断链：没有设备侧 rc */

typedef struct {
    uint8_t kind;        /* fm1_smp_req_kind_t */
    uint8_t slot;
    uint32_t off;        /* WRITE：槽内绝对偏移（≥ 512、256 对齐） */
    size_t len;          /* WRITE：本块字节数；END：EDP_SMP_HDR_LEN */
    const uint8_t *data; /* WRITE：会话内 chunk 副本；END：header 副本（只在下一次 request 前有效） */
} fm1_smp_req_t;

typedef struct {
    fm1_smp_phase_t phase;
    bool awaiting;             /* 已交出请求、等 result */
    uint8_t slot;
    uint8_t rc;                /* 最近一次会话的结果；0 = 成功/进行中 */
    uint32_t off;              /* 下一块 WRITE 的槽内偏移 */
    size_t len;                /* 数据总字节数 */
    const uint8_t *data;       /* 调用方数据（只读） */
    uint8_t hdr[EDP_SMP_HDR_LEN];   /* header 副本 */
    uint8_t chunk[EDP_SMP_CHUNK_MAX]; /* 本块 WRITE 的副本（见数据所有权） */
} fm1_smp_t;

void fm1_smp_init(fm1_smp_t *smp);
/* 开始上传：slot 0..3、hdr/data 非空、len 1..EDP_SMP_DATA_MAX；忙碌 / 非法 ⇒ false 且不改会话。 */
bool fm1_smp_start_upload(fm1_smp_t *smp, uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN],
                          const uint8_t *data, size_t len);
bool fm1_smp_busy(const fm1_smp_t *smp);
uint8_t fm1_smp_rc(const fm1_smp_t *smp);
/* 取下一条请求；IDLE / 已有 outstanding ⇒ false。成功后 awaiting = true，须用同一请求调 result。 */
bool fm1_smp_request(fm1_smp_t *smp, fm1_smp_req_t *out);
/* 回执：ok = 传输成功；失败 ⇒ rc = 0xFF。req 的 kind 须与当前阶段相符，否则 false（不认领）。 */
bool fm1_smp_result(fm1_smp_t *smp, const fm1_smp_req_t *req, bool ok, uint8_t rc);
/* 在飞请求失败（超时 / 链路错误）：rc = 0xFF，会话结束。无 outstanding 时无操作。 */
void fm1_smp_request_failed(fm1_smp_t *smp);
/* 链路断开：进行中的会话结束并置 0xFF；空闲时保留上一次的 rc（见文件头）。 */
void fm1_smp_link_down(fm1_smp_t *smp);

/* SMP_INFO 的一槽 → sloop_store_sample_info_t（纯函数，供 fm1_state_task_smp_info 使用）。
 * slot ≥ info->slots / 空指针 ⇒ false；空槽 ⇒ used = 0 且其余字段清零。 */
bool fm1_smp_info_fill(const edp_smp_info_t *info, uint8_t slot, sloop_store_sample_info_t *out);

#ifdef __cplusplus
}
#endif

#endif /* FM1_SMP_H */
