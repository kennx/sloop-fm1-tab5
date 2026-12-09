/* SPDX-License-Identifier: GPL-3.0-only */
#include "fm1_smp.h"

#include <string.h>

static bool phase_kind(fm1_smp_phase_t phase, uint8_t kind)
{
    switch (phase) {
    case FM1_SMP_BEGIN: return kind == FM1_SMP_REQ_BEGIN;
    case FM1_SMP_WRITE: return kind == FM1_SMP_REQ_WRITE;
    case FM1_SMP_END: return kind == FM1_SMP_REQ_END;
    default: return false;
    }
}

static void finish(fm1_smp_t *smp)
{
    smp->phase = FM1_SMP_IDLE;
    smp->awaiting = false;
    smp->slot = 0;
    smp->off = 0;
    smp->len = 0;
    smp->data = NULL;
}

void fm1_smp_init(fm1_smp_t *smp)
{
    if (smp != NULL) memset(smp, 0, sizeof *smp);
}

bool fm1_smp_start_upload(fm1_smp_t *smp, uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN],
                          const uint8_t *data, size_t len)
{
    if (smp == NULL || smp->phase != FM1_SMP_IDLE || slot >= FM1_SMP_SLOTS || hdr == NULL || data == NULL ||
        len == 0u || len > EDP_SMP_DATA_MAX) {
        return false;
    }
    smp->slot = slot;
    smp->rc = 0;
    smp->off = EDP_SMP_DATA_OFF;
    smp->len = len;
    smp->data = data;
    memcpy(smp->hdr, hdr, sizeof smp->hdr);
    smp->awaiting = false;
    smp->phase = FM1_SMP_BEGIN;
    return true;
}

bool fm1_smp_busy(const fm1_smp_t *smp)
{
    return smp != NULL && smp->phase != FM1_SMP_IDLE;
}

uint8_t fm1_smp_rc(const fm1_smp_t *smp)
{
    return smp != NULL ? smp->rc : 0u;
}

bool fm1_smp_request(fm1_smp_t *smp, fm1_smp_req_t *out)
{
    if (smp == NULL || out == NULL || smp->phase == FM1_SMP_IDLE || smp->awaiting) return false;
    memset(out, 0, sizeof *out);
    out->slot = smp->slot;
    switch (smp->phase) {
    case FM1_SMP_BEGIN:
        out->kind = FM1_SMP_REQ_BEGIN;
        break;
    case FM1_SMP_WRITE: {
        const size_t done = (size_t)(smp->off - EDP_SMP_DATA_OFF);
        size_t n = smp->len - done;

        if (n > EDP_SMP_CHUNK_MAX) n = EDP_SMP_CHUNK_MAX;
        memcpy(smp->chunk, smp->data + done, n); /* 会话自有副本：调用方可在链路事件后立即释放原缓冲 */
        out->kind = FM1_SMP_REQ_WRITE;
        out->off = smp->off;
        out->len = n;
        out->data = smp->chunk;
        break;
    }
    case FM1_SMP_END:
        out->kind = FM1_SMP_REQ_END;
        out->len = EDP_SMP_HDR_LEN;
        out->data = smp->hdr;
        break;
    default:
        return false;
    }
    smp->awaiting = true;
    return true;
}

bool fm1_smp_result(fm1_smp_t *smp, const fm1_smp_req_t *req, bool ok, uint8_t rc)
{
    if (smp == NULL || req == NULL || !smp->awaiting || !phase_kind(smp->phase, req->kind)) return false;
    smp->awaiting = false;
    if (!ok) {
        smp->rc = FM1_SMP_RC_TRANSPORT;
        finish(smp);
        return true;
    }
    if (rc != 0u) {
        smp->rc = rc;
        finish(smp);
        return true;
    }
    switch (smp->phase) {
    case FM1_SMP_BEGIN:
        smp->off = EDP_SMP_DATA_OFF;
        smp->phase = FM1_SMP_WRITE;
        break;
    case FM1_SMP_WRITE:
        smp->off += (uint32_t)req->len;
        if ((size_t)(smp->off - EDP_SMP_DATA_OFF) >= smp->len) smp->phase = FM1_SMP_END;
        break;
    default: /* FM1_SMP_END：header 已提交 */
        smp->rc = 0;
        finish(smp);
        break;
    }
    return true;
}

void fm1_smp_request_failed(fm1_smp_t *smp)
{
    if (smp == NULL || !smp->awaiting) return;
    smp->rc = FM1_SMP_RC_TRANSPORT;
    finish(smp);
}

void fm1_smp_link_down(fm1_smp_t *smp)
{
    if (smp == NULL || smp->phase == FM1_SMP_IDLE) return; /* 空闲：保留上一次 rc，见 fm1_smp.h */
    smp->rc = FM1_SMP_RC_TRANSPORT;
    finish(smp);
}

bool fm1_smp_info_fill(const edp_smp_info_t *info, uint8_t slot, sloop_store_sample_info_t *out)
{
    const edp_smp_slot_t *s;

    if (info == NULL || out == NULL || slot >= info->slots) return false;
    s = &info->slot[slot];
    if (s->zones > EDP_SMP_ZONES_MAX) return false;
    memset(out, 0, sizeof *out);
    if (s->zones == 0u) return true;
    out->used = 1;
    out->zones = s->zones;
    memcpy(out->name, s->name, EDP_SMP_NAME_MAX);
    out->name[EDP_SMP_NAME_MAX] = '\0';
    out->data_kb = s->data_kib;
    return true;
}
