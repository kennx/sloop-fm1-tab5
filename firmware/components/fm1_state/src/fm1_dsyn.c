/* SPDX-License-Identifier: GPL-3.0-only */
#include "fm1_dsyn.h"

#include <string.h>

static bool has_edits(const fm1_dsyn_t *d)
{
    for (uint8_t k = 0; k < FM1_DSYN_KITS; k++) {
        if (d->dirty[k] != 0u || d->head_req[k] || d->factory_req[k]) return true;
    }
    return false;
}

static bool store_pending(const fm1_dsyn_t *d)
{
    return d->store_req || d->phase == FM1_DSYN_STORE;
}

void fm1_dsyn_init(fm1_dsyn_t *d)
{
    if (d != NULL) memset(d, 0, sizeof *d);
}

bool fm1_dsyn_copy(const fm1_dsyn_t *d, uint8_t kit, sloop_dsyn_kit_t *out)
{
    if (d == NULL || out == NULL || kit >= FM1_DSYN_KITS || !d->cache[kit].valid) return false;
    *out = d->cache[kit];
    return true;
}

bool fm1_dsyn_get(fm1_dsyn_t *d, uint8_t kit)
{
    if (d == NULL || kit >= FM1_DSYN_KITS || d->phase == FM1_DSYN_GET) return false;
    d->get_req = true;
    d->get_kit = kit;
    d->rc = 0;
    return true;
}

/* 新编辑：若此前没有待发编辑，开一个 80 ms 窗；后续编辑不延长（拖动中每 80 ms 发一批）。 */
static void arm_due(fm1_dsyn_t *d, bool had_edits, uint32_t now_ms)
{
    if (!had_edits) {
        d->due_set = true;
        d->due_ms = now_ms + FM1_DSYN_DEBOUNCE_MS;
    }
}

bool fm1_dsyn_set(fm1_dsyn_t *d, uint8_t kit, uint8_t lane, const uint8_t sound[22], uint32_t now_ms)
{
    bool had;

    if (d == NULL || sound == NULL || kit >= FM1_DSYN_KITS || lane >= FM1_DSYN_LANES || store_pending(d)) {
        return false;
    }
    had = has_edits(d);
    memcpy(d->pending[kit][lane], sound, EDP_DSYN_SOUND_LEN);
    d->dirty[kit] |= (uint16_t)(1u << lane);
    d->unsaved = true;
    d->rc = 0;
    arm_due(d, had, now_ms);
    return true;
}

bool fm1_dsyn_head(fm1_dsyn_t *d, uint8_t kit, const char name[8], uint8_t crush, uint8_t src, uint32_t now_ms)
{
    bool had;

    if (d == NULL || name == NULL || kit >= FM1_DSYN_KITS || store_pending(d)) return false;
    had = has_edits(d);
    memcpy(d->head_name[kit], name, EDP_DSYN_NAME_MAX);
    d->head_crush[kit] = crush;
    d->head_src[kit] = src;
    d->head_req[kit] = true;
    d->unsaved = true;
    d->rc = 0;
    arm_due(d, had, now_ms);
    return true;
}

bool fm1_dsyn_factory(fm1_dsyn_t *d, uint8_t kit, uint8_t src, uint32_t now_ms)
{
    bool had;

    if (d == NULL || kit >= FM1_DSYN_KITS || src >= EDP_DSYN_FACTORY_KITS || store_pending(d)) return false;
    had = has_edits(d);
    d->factory_req[kit] = true;
    d->factory_src[kit] = src;
    d->unsaved = true;
    d->rc = 0;
    arm_due(d, had, now_ms);
    return true;
}

bool fm1_dsyn_store(fm1_dsyn_t *d, uint32_t now_ms)
{
    if (d == NULL || store_pending(d)) return false;
    d->store_req = true;
    d->rc = 0;
    if (has_edits(d)) { /* 先发编辑再存盘 */
        d->due_set = true;
        d->due_ms = now_ms;
    }
    return true;
}

bool fm1_dsyn_play(fm1_dsyn_t *d, uint8_t kit, uint8_t lane, uint8_t velocity)
{
    if (d == NULL || kit >= FM1_DSYN_KITS || lane >= FM1_DSYN_LANES || velocity == 0u || velocity > 127u ||
        store_pending(d)) {
        return false;
    }
    d->play_req = true;
    d->play_kit = kit;
    d->play_lane = lane;
    d->play_velocity = velocity;
    d->rc = 0;
    return true;
}

void fm1_dsyn_flush(fm1_dsyn_t *d)
{
    if (d == NULL) return;
    if (has_edits(d)) {
        d->due_set = true;
        d->due_ms = 0; /* 「现在」：request 的 (now - due) >= 0 判定立刻通过 */
    }
}

bool fm1_dsyn_busy(const fm1_dsyn_t *d)
{
    return d != NULL && d->phase != FM1_DSYN_IDLE;
}

uint8_t fm1_dsyn_rc(const fm1_dsyn_t *d)
{
    return d != NULL ? d->rc : 0u;
}

bool fm1_dsyn_unsaved(const fm1_dsyn_t *d)
{
    return d != NULL && d->unsaved;
}

uint32_t fm1_dsyn_due_in(const fm1_dsyn_t *d, uint32_t now_ms)
{
    if (d == NULL || !has_edits(d)) return UINT32_MAX;
    if (!d->due_set) return 0;
    {
        const int32_t left = (int32_t)(d->due_ms - now_ms);
        return left > 0 ? (uint32_t)left : 0u;
    }
}

static void fill_req(const fm1_dsyn_t *d, fm1_dsyn_req_t *out)
{
    memset(out, 0, sizeof *out);
    out->kind = d->cur_kind;
    out->kit = d->cur_kit;
    out->part = d->cur_part;
    out->lane = d->cur_lane;
    out->velocity = d->cur_velocity;
    out->flags = d->cur_kind == FM1_DSYN_REQ_STORE ? FM1_DSYN_REQ_NO_RETRY : 0u;
    out->data = d->cur_len != 0u ? d->cur_data : NULL;
    out->len = d->cur_len;
}

static bool pick_edit(fm1_dsyn_t *d)
{
    for (uint8_t k = 0; k < FM1_DSYN_KITS; k++) {
        if (d->dirty[k] == 0u) continue;
        for (uint8_t lane = 0; lane < FM1_DSYN_LANES; lane++) {
            if ((d->dirty[k] & (uint16_t)(1u << lane)) == 0u) continue;
            d->cur_kind = FM1_DSYN_REQ_PUT;
            d->cur_kit = k;
            d->cur_part = lane;
            d->cur_len = EDP_DSYN_SOUND_LEN;
            memcpy(d->cur_data, d->pending[k][lane], EDP_DSYN_SOUND_LEN);
            d->phase = FM1_DSYN_PUT;
            return true;
        }
    }
    for (uint8_t k = 0; k < FM1_DSYN_KITS; k++) {
        if (!d->head_req[k]) continue;
        d->cur_kind = FM1_DSYN_REQ_PUT;
        d->cur_kit = k;
        d->cur_part = EDP_DSYN_PART_HEAD;
        d->cur_len = EDP_DSYN_HEAD_LEN;
        memcpy(d->cur_data, d->head_name[k], EDP_DSYN_NAME_MAX);
        d->cur_data[8] = d->head_crush[k];
        d->cur_data[9] = d->head_src[k];
        d->phase = FM1_DSYN_PUT;
        return true;
    }
    for (uint8_t k = 0; k < FM1_DSYN_KITS; k++) {
        if (!d->factory_req[k]) continue;
        d->cur_kind = FM1_DSYN_REQ_PUT;
        d->cur_kit = k;
        d->cur_part = EDP_DSYN_PART_FACTORY;
        d->cur_len = 1u;
        d->cur_data[0] = d->factory_src[k];
        d->phase = FM1_DSYN_PUT;
        return true;
    }
    return false;
}

bool fm1_dsyn_request(fm1_dsyn_t *d, fm1_dsyn_req_t *out, uint32_t now_ms)
{
    if (d == NULL || out == NULL) return false;
    if (d->phase != FM1_DSYN_IDLE) {
        if (d->awaiting) return false;
        fill_req(d, out); /* 重发（request_failed / result(ok=false) 之后） */
        d->awaiting = true;
        return true;
    }
    if (d->get_req) {
        d->cur_kind = FM1_DSYN_REQ_GET;
        d->cur_kit = d->get_kit;
        d->cur_part = 0;
        d->cur_len = 0;
        d->phase = FM1_DSYN_GET;
    } else if (d->play_req) {
        d->cur_kind = FM1_DSYN_REQ_PLAY;
        d->cur_kit = d->play_kit;
        d->cur_lane = d->play_lane;
        d->cur_velocity = d->play_velocity;
        d->cur_len = 0;
        d->phase = FM1_DSYN_PLAY;
    } else if (has_edits(d) && (!d->due_set || (int32_t)(now_ms - d->due_ms) >= 0)) {
        if (!pick_edit(d)) return false;
    } else if (d->store_req) {
        d->cur_kind = FM1_DSYN_REQ_STORE;
        d->cur_len = 0;
        d->phase = FM1_DSYN_STORE;
    } else {
        return false;
    }
    d->retries = 0;
    fill_req(d, out);
    d->awaiting = true;
    return true;
}

static void drop_current(fm1_dsyn_t *d)
{
    switch (d->phase) {
    case FM1_DSYN_GET:
        d->get_req = false;
        break;
    case FM1_DSYN_PUT:
        if (d->cur_part < FM1_DSYN_LANES) {
            d->dirty[d->cur_kit] &= (uint16_t)~(1u << d->cur_part);
        } else if (d->cur_part == EDP_DSYN_PART_HEAD) {
            d->head_req[d->cur_kit] = false;
        } else {
            d->factory_req[d->cur_kit] = false;
        }
        break;
    case FM1_DSYN_STORE:
        d->store_req = false;
        break;
    case FM1_DSYN_PLAY:
        d->play_req = false;
        break;
    default:
        break;
    }
    d->phase = FM1_DSYN_IDLE;
    d->awaiting = false;
    d->retries = 0;
    d->cur_len = 0;
}

static bool req_matches(const fm1_dsyn_t *d, const fm1_dsyn_req_t *req)
{
    if (d == NULL || req == NULL || !d->awaiting) return false;
    if (req->kind != d->cur_kind || req->kit != d->cur_kit || req->part != d->cur_part ||
        req->len != d->cur_len) {
        return false;
    }
    if (req->kind == FM1_DSYN_REQ_PLAY && (req->lane != d->cur_lane || req->velocity != d->cur_velocity)) {
        return false;
    }
    return true;
}

static void cache_fill(sloop_dsyn_kit_t *cache, uint8_t kit, const edp_dsyn_get_t *reply)
{
    sloop_dsyn_kit_t *c = &cache[kit];

    memset(c, 0, sizeof *c);
    c->valid = 1;
    memcpy(c->name, reply->name, EDP_DSYN_NAME_MAX);
    c->name[EDP_DSYN_NAME_MAX] = '\0';
    c->crush = reply->crush;
    c->src = reply->src;
    memcpy(c->sound, reply->sound, sizeof c->sound);
}

bool fm1_dsyn_result(fm1_dsyn_t *d, const fm1_dsyn_req_t *req, bool ok, const edp_dsyn_get_t *reply,
                     uint8_t rc)
{
    if (!req_matches(d, req)) return false;
    d->awaiting = false;
    if (!ok) {
        if ((req->flags & FM1_DSYN_REQ_NO_RETRY) == 0u && d->retries < FM1_DSYN_RETRY_MAX) {
            d->retries++;
            return true; /* 保留当前工作，下一次 request 重发 */
        }
        d->rc = FM1_DSYN_RC_TRANSPORT;
        drop_current(d);
        return true;
    }
    if (rc != 0u) {
        d->rc = rc;
        drop_current(d);
        return true;
    }
    switch (d->phase) {
    case FM1_DSYN_GET:
        if (reply == NULL || reply->which != (uint8_t)(EDP_DSYN_USER + d->cur_kit)) {
            d->rc = FM1_DSYN_RC_TRANSPORT;
            drop_current(d);
            return true;
        }
        cache_fill(d->cache, d->cur_kit, reply);
        d->get_req = false;
        break;
    case FM1_DSYN_PUT:
        if (d->cur_part < FM1_DSYN_LANES) {
            d->dirty[d->cur_kit] &= (uint16_t)~(1u << d->cur_part);
            /* 设备已受理：缓存跟到刚下发的 22B（页面/诊断读口在 ack 后看到新值）。 */
            if (d->cache[d->cur_kit].valid) {
                memcpy(d->cache[d->cur_kit].sound[d->cur_part], d->cur_data, EDP_DSYN_SOUND_LEN);
            }
        } else if (d->cur_part == EDP_DSYN_PART_HEAD) {
            d->head_req[d->cur_kit] = false;
            if (d->cache[d->cur_kit].valid) {
                memcpy(d->cache[d->cur_kit].name, d->head_name[d->cur_kit], EDP_DSYN_NAME_MAX);
                d->cache[d->cur_kit].name[EDP_DSYN_NAME_MAX] = '\0';
                d->cache[d->cur_kit].crush = d->head_crush[d->cur_kit];
                d->cache[d->cur_kit].src = d->head_src[d->cur_kit];
            }
        } else {
            d->factory_req[d->cur_kit] = false;
            /* 工厂 kit 的 16 lane 不在缓存里：作废，下一次 copy 触发 DSYN_GET。 */
            memset(&d->cache[d->cur_kit], 0, sizeof d->cache[d->cur_kit]);
        }
        break;
    case FM1_DSYN_STORE:
        d->store_req = false;
        d->unsaved = false; /* 只有成功 STORE（rc 0）清「未落盘」 */
        break;
    case FM1_DSYN_PLAY:
        d->play_req = false;
        break;
    default:
        break;
    }
    d->phase = FM1_DSYN_IDLE;
    d->retries = 0;
    d->cur_len = 0;
    d->rc = 0;
    return true;
}

void fm1_dsyn_request_failed(fm1_dsyn_t *d)
{
    fm1_dsyn_req_t req;

    if (d == NULL || !d->awaiting) return;
    fill_req(d, &req);
    (void)fm1_dsyn_result(d, &req, false, NULL, 0);
}

void fm1_dsyn_link_down(fm1_dsyn_t *d)
{
    if (d == NULL) return;
    if (d->phase != FM1_DSYN_IDLE) d->rc = FM1_DSYN_RC_TRANSPORT; /* 空闲：保留上一次 rc */
    memset(d->cache, 0, sizeof d->cache);
    memset(d->dirty, 0, sizeof d->dirty);
    memset(d->head_req, 0, sizeof d->head_req);
    memset(d->factory_req, 0, sizeof d->factory_req);
    d->get_req = false;
    d->store_req = false;
    d->play_req = false;
    d->due_set = false;
    d->phase = FM1_DSYN_IDLE;
    d->awaiting = false;
    d->retries = 0;
    d->cur_len = 0;
}
