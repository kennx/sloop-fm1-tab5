/* SPDX-License-Identifier: GPL-3.0-only */
#include "fm1_fm6.h"

#include <string.h>

/* ---- 待发 / 在飞的小工具 ---- */

static bool has_pending_track_put(const fm1_fm6_t *d)
{
    return d->track_put_req;
}

static bool any_pending(const fm1_fm6_t *d)
{
    return d->get_req || has_pending_track_put(d) || d->bank_put_req || d->erase_req || d->list_req;
}

void fm1_fm6_init(fm1_fm6_t *d)
{
    if (d != NULL) memset(d, 0, sizeof *d);
}

/* ---- 缓存读口 ---- */

bool fm1_fm6_copy(const fm1_fm6_t *d, uint8_t track, uint8_t patch[FM1_FM6_PATCH_LEN])
{
    if (d == NULL || patch == NULL || track >= FM1_FM6_TRACKS || !d->track_valid[track]) return false;
    memcpy(patch, d->track_patch[track], FM1_FM6_PATCH_LEN);
    return true;
}

bool fm1_fm6_bank_copy(const fm1_fm6_t *d, uint8_t index, uint8_t patch[FM1_FM6_PATCH_LEN])
{
    if (d == NULL || patch == NULL || index >= FM1_FM6_BANKS || !d->bank_valid || d->bank_index != index) {
        return false;
    }
    memcpy(patch, d->bank_patch, FM1_FM6_PATCH_LEN);
    return true;
}

bool fm1_fm6_factory_copy(const fm1_fm6_t *d, uint8_t index, uint8_t patch[FM1_FM6_PATCH_LEN])
{
    if (d == NULL || patch == NULL || index >= EDP_FM6_FACTORY_SLOTS || !d->factory_valid[index]) {
        return false;
    }
    memcpy(patch, d->factory_patch[index], FM1_FM6_PATCH_LEN);
    return true;
}

bool fm1_fm6_list_copy(const fm1_fm6_t *d, edp_fm6_list_t *out)
{
    if (d == NULL || out == NULL || !d->list_valid) return false;
    *out = d->list;
    return true;
}

/* ---- 登记（都不发帧；只写状态机） ---- */

bool fm1_fm6_get(fm1_fm6_t *d, uint8_t target, uint8_t index)
{
    if (d == NULL || !edp_fm6_target_valid(target, index)) return false;
    /* 一次一个 outstanding：已有待发 GET 时**不覆盖**（不同目标也不覆盖）——页面每拍轮流
     * 读轨与银行时，覆盖会让后一个请求把前一个饿死。 */
    if (d->get_req) return false;
    if (d->phase == FM1_FM6_GET) return false;
    d->get_req = true;
    d->get_target = target;
    d->get_index = index;
    d->rc = 0;
    return true;
}

bool fm1_fm6_send(fm1_fm6_t *d, uint8_t track, const uint8_t patch[FM1_FM6_PATCH_LEN], bool live,
                  uint32_t now_ms)
{
    if (d == NULL || patch == NULL || track >= FM1_FM6_TRACKS) return false;
    memcpy(d->put_patch, patch, FM1_FM6_PATCH_LEN);
    d->put_track = track;
    d->track_put_req = true;
    d->rc = 0;
    /* Live：最后一次编辑后 150 ms（后续编辑重置窗口）；Store：立即单发 */
    d->due_set = true;
    d->due_ms = live ? now_ms + FM1_FM6_DEBOUNCE_MS : 0u;
    return true;
}

bool fm1_fm6_bank_put(fm1_fm6_t *d, uint8_t index, const uint8_t patch[FM1_FM6_PATCH_LEN],
                      uint32_t now_ms)
{
    (void)now_ms;
    if (d == NULL || patch == NULL || index >= FM1_FM6_BANKS) return false;
    if (d->bank_put_req || (d->phase == FM1_FM6_PUT && d->cur_target == EDP_FM6_TARGET_BANK)) return false;
    memcpy(d->bank_put_patch, patch, FM1_FM6_PATCH_LEN);
    d->bank_put_index = index;
    d->bank_put_req = true;
    d->rc = 0;
    return true;
}

bool fm1_fm6_bank_erase(fm1_fm6_t *d, uint8_t index)
{
    if (d == NULL || index >= FM1_FM6_BANKS || d->erase_req || d->phase == FM1_FM6_ERASE) return false;
    d->erase_index = index;
    d->erase_req = true;
    d->rc = 0;
    return true;
}

bool fm1_fm6_list_request(fm1_fm6_t *d)
{
    if (d == NULL || d->list_req || d->phase == FM1_FM6_LIST) return false;
    d->list_req = true;
    d->rc = 0;
    return true;
}

/* ---- 状态 ---- */

bool fm1_fm6_busy(const fm1_fm6_t *d)
{
    return d != NULL && d->phase != FM1_FM6_IDLE;
}

uint8_t fm1_fm6_rc(const fm1_fm6_t *d)
{
    return d != NULL ? d->rc : 0u;
}

uint32_t fm1_fm6_due_in(const fm1_fm6_t *d, uint32_t now_ms)
{
    if (d == NULL || !has_pending_track_put(d)) return UINT32_MAX;
    if (!d->due_set) return 0u;
    {
        const int32_t left = (int32_t)(d->due_ms - now_ms);
        return left > 0 ? (uint32_t)left : 0u;
    }
}

/* ---- 请求生成 ---- */

static void fill_req(const fm1_fm6_t *d, fm1_fm6_req_t *out)
{
    memset(out, 0, sizeof *out);
    out->kind = d->cur_kind;
    out->target = d->cur_target;
    out->index = d->cur_index;
    out->flags = d->cur_flags;
    out->data = d->cur_len != 0u ? d->cur_packed : NULL;
    out->len = d->cur_len;
}

static void start_req(fm1_fm6_t *d, uint8_t kind, uint8_t target, uint8_t index, uint8_t flags)
{
    d->cur_kind = kind;
    d->cur_target = target;
    d->cur_index = index;
    d->cur_flags = flags;
    d->cur_len = 0;
    d->retries = 0;
    switch (kind) {
    case FM1_FM6_REQ_GET: d->phase = FM1_FM6_GET; break;
    case FM1_FM6_REQ_PUT: d->phase = FM1_FM6_PUT; break;
    case FM1_FM6_REQ_LIST: d->phase = FM1_FM6_LIST; break;
    default: d->phase = FM1_FM6_ERASE; break;
    }
}

bool fm1_fm6_request(fm1_fm6_t *d, fm1_fm6_req_t *out, uint32_t now_ms)
{
    if (d == NULL || out == NULL) return false;
    if (d->phase != FM1_FM6_IDLE) {
        if (d->awaiting) return false;
        fill_req(d, out); /* 重发（request_failed / result(ok=false) 之后） */
        d->awaiting = true;
        return true;
    }
    if (!any_pending(d)) return false;
    if (d->get_req) {
        start_req(d, FM1_FM6_REQ_GET, d->get_target, d->get_index, 0);
        d->get_req = false;
    } else if (d->erase_req) {
        start_req(d, FM1_FM6_REQ_ERASE, EDP_FM6_TARGET_BANK, d->erase_index, FM1_FM6_REQ_NO_RETRY);
        d->erase_req = false;
    } else if (has_pending_track_put(d) && (!d->due_set || (int32_t)(now_ms - d->due_ms) >= 0)) {
        start_req(d, FM1_FM6_REQ_PUT, EDP_FM6_TARGET_TRACK, d->put_track, 0);
        sloop_core_fm6_patch_pack(d->put_patch, d->cur_packed);
        d->cur_len = EDP_FM6_PACKED;
        d->track_put_req = false;
    } else if (d->bank_put_req) {
        start_req(d, FM1_FM6_REQ_PUT, EDP_FM6_TARGET_BANK, d->bank_put_index, FM1_FM6_REQ_NO_RETRY);
        sloop_core_fm6_patch_pack(d->bank_put_patch, d->cur_packed);
        d->cur_len = EDP_FM6_PACKED;
        d->bank_put_req = false;
    } else if (d->list_req) {
        start_req(d, FM1_FM6_REQ_LIST, 0, 0, 0);
        d->list_req = false;
    } else {
        return false; /* 只有未到点的 Live 防抖在等 */
    }
    if (d->cur_kind != FM1_FM6_REQ_LIST && d->cur_kind != FM1_FM6_REQ_GET) d->due_set = false;
    fill_req(d, out);
    d->awaiting = true;
    return true;
}

/* ---- 回执 ---- */

static bool req_matches(const fm1_fm6_t *d, const fm1_fm6_req_t *req)
{
    if (d == NULL || req == NULL || !d->awaiting) return false;
    return req->kind == d->cur_kind && req->target == d->cur_target && req->index == d->cur_index &&
           req->len == d->cur_len;
}

static void drop_current(fm1_fm6_t *d)
{
    d->phase = FM1_FM6_IDLE;
    d->awaiting = false;
    d->retries = 0;
    d->cur_len = 0;
    d->cur_flags = 0;
}

static bool cache_patch(fm1_fm6_t *d, uint8_t target, uint8_t index, const edp_fm6_get_t *get)
{
    uint8_t patch[FM1_FM6_PATCH_LEN];

    if (get == NULL || !get->has_patch || !sloop_core_fm6_patch_unpack(get->patch, patch)) return false;
    if (target == EDP_FM6_TARGET_TRACK) {
        if (index >= FM1_FM6_TRACKS) return false;
        memcpy(d->track_patch[index], patch, sizeof patch);
        d->track_valid[index] = true;
    } else if (target == EDP_FM6_TARGET_BANK) {
        if (index >= FM1_FM6_BANKS) return false;
        memcpy(d->bank_patch, patch, sizeof patch);
        d->bank_index = index;
        d->bank_valid = true;
    } else {
        if (index >= EDP_FM6_FACTORY_SLOTS) return false;
        memcpy(d->factory_patch[index], patch, sizeof patch);
        d->factory_valid[index] = true;
    }
    return true;
}

bool fm1_fm6_result(fm1_fm6_t *d, const fm1_fm6_req_t *req, bool ok, const edp_fm6_get_t *get,
                    const edp_fm6_list_t *list, uint8_t rc)
{
    if (!req_matches(d, req)) return false;
    d->awaiting = false;
    if (!ok) {
        if ((req->flags & FM1_FM6_REQ_NO_RETRY) == 0u && d->retries < FM1_FM6_RETRY_MAX) {
            d->retries++;
            return true; /* 保留当前工作，下一次 request 重发 */
        }
        d->rc = FM1_FM6_RC_TRANSPORT;
        drop_current(d);
        return true;
    }
    if (rc != 0u) {
        d->rc = rc;
        drop_current(d);
        return true;
    }
    switch (d->phase) {
    case FM1_FM6_GET:
        if (get == NULL || get->target != d->cur_target || get->index != d->cur_index ||
            !cache_patch(d, d->cur_target, d->cur_index, get)) {
            d->rc = FM1_FM6_RC_TRANSPORT;
            drop_current(d);
            return true;
        }
        break;
    case FM1_FM6_PUT:
        if (d->cur_target == EDP_FM6_TARGET_BANK) {
            memcpy(d->bank_patch, d->put_patch, sizeof d->bank_patch);
            d->bank_index = d->cur_index;
            d->bank_valid = true;
            d->list_req = true; /* 槽名/占用变了：登记一次 LIST（低优先级，背景刷新） */
        } else {
            memcpy(d->track_patch[d->cur_index], d->put_patch, sizeof d->track_patch[0]);
            d->track_valid[d->cur_index] = true;
        }
        break;
    case FM1_FM6_ERASE:
        if (d->bank_valid && d->bank_index == d->cur_index) d->bank_valid = false;
        d->list_req = true;
        break;
    case FM1_FM6_LIST:
        if (list == NULL) {
            d->rc = FM1_FM6_RC_TRANSPORT;
            drop_current(d);
            return true;
        }
        d->list = *list;
        d->list_valid = true;
        break;
    default:
        break;
    }
    drop_current(d);
    d->rc = 0;
    return true;
}

void fm1_fm6_request_failed(fm1_fm6_t *d)
{
    fm1_fm6_req_t req;

    if (d == NULL || !d->awaiting) return;
    fill_req(d, &req);
    (void)fm1_fm6_result(d, &req, false, NULL, NULL, 0);
}

void fm1_fm6_link_down(fm1_fm6_t *d)
{
    if (d == NULL) return;
    if (d->phase != FM1_FM6_IDLE) d->rc = FM1_FM6_RC_TRANSPORT; /* 空闲：保留上一次 rc */
    memset(d->track_valid, 0, sizeof d->track_valid);
    memset(d->track_patch, 0, sizeof d->track_patch);
    memset(&d->bank_patch, 0, sizeof d->bank_patch);
    d->bank_valid = false;
    d->bank_index = 0;
    memset(&d->list, 0, sizeof d->list);
    d->list_valid = false;
    d->get_req = false;
    d->track_put_req = false;
    d->bank_put_req = false;
    d->erase_req = false;
    d->list_req = false;
    d->due_set = false;
    d->cur_len = 0;
    d->phase = FM1_FM6_IDLE;
    d->awaiting = false;
    d->retries = 0;
}
