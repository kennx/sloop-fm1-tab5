/*
 * sloop-fm1-tab5 — FM-1 同步请求队列内核（接口与语义见 fm1_ctrl.h）
 */
#include "fm1_ctrl.h"

static sync_req_t *s_slots;
static size_t s_cap;
static uint8_t s_retry_limit;
static size_t s_head; /* 环里第一条的下标 */
static size_t s_len;  /* 环内条数（含在飞的那条） */
static bool s_inflight;      /* peek 之后、ack/nack 之前 */
static uint8_t s_retries;    /* 队头已重试次数（弹出的同时清零） */
static fm1_ctrl_stats_t s_stats;

static sync_req_t *slot(size_t i)
{
    size_t at = s_head + i;
    return &s_slots[at >= s_cap ? at - s_cap : at];
}

/* 队头已被交出过（在飞或超时待重发）⇒ 不再是「待发项」 */
static bool head_handed(void)
{
    return s_inflight || s_retries != 0;
}

static void pop(void)
{
    s_head = s_head + 1 == s_cap ? 0 : s_head + 1;
    s_len--;
    s_inflight = false;
    s_retries = 0;
}

bool fm1_ctrl_init(const fm1_ctrl_cfg_t *cfg)
{
    if (cfg == NULL || cfg->slots == NULL) return false;
    s_slots = cfg->slots;
    s_cap = cfg->capacity != 0 ? cfg->capacity : FM1_CTRL_CAPACITY_DEFAULT;
    s_retry_limit = cfg->retry_limit;
    s_head = 0;
    s_len = 0;
    s_inflight = false;
    s_retries = 0;
    s_stats = (fm1_ctrl_stats_t){0};
    return true;
}

bool fm1_ctrl_enqueue(const sync_req_t *req)
{
    sync_req_t *tail;

    if (s_slots == NULL || req == NULL) return false;
    tail = s_len != 0 ? slot(s_len - 1) : NULL;
    if (req->kind == SYNC_REQ_SET && tail != NULL && (s_len > 1 || !head_handed()) &&
        tail->kind == SYNC_REQ_SET && tail->scope == req->scope && tail->id == req->id) {
        tail->value = req->value;
        tail->flags |= req->flags;
        s_stats.coalesced++;
        s_stats.enqueued++;
        return true;
    }
    /* 队满丢新项：丢最旧会让已排队的编辑出现空洞，最新一次操作失配更可预期 */
    if (s_len == s_cap) {
        s_stats.dropped++;
        return false;
    }
    *slot(s_len) = *req;
    s_len++;
    s_stats.enqueued++;
    if (s_len > s_stats.queue_len_max) s_stats.queue_len_max = (uint32_t)s_len;
    return true;
}

const sync_req_t *fm1_ctrl_peek(void)
{
    bool first;

    if (s_len == 0) return NULL;
    first = !head_handed();
    s_inflight = true;
    if (first) s_stats.sent++;
    return slot(0);
}

void fm1_ctrl_ack(void)
{
    if (!s_inflight) return;
    s_stats.acked++;
    pop();
}

void fm1_ctrl_nack(void)
{
    const sync_req_t *head;

    if (!s_inflight) return;
    s_stats.timed_out++;
    head = slot(0);
    if (s_retries < s_retry_limit && (head->flags & SYNC_REQ_NO_RETRY) == 0) {
        s_retries++;
        s_stats.retried++;
        s_inflight = false;
        return;
    }
    s_stats.dropped++;
    pop();
}

void fm1_ctrl_disconnect(void)
{
    s_stats.dropped_on_disconnect += (uint32_t)s_len;
    s_head = 0;
    s_len = 0;
    s_inflight = false;
    s_retries = 0;
}

size_t fm1_ctrl_flush(void)
{
    const size_t n = s_len;

    s_stats.dropped += (uint32_t)n;
    s_head = 0;
    s_len = 0;
    s_inflight = false;
    s_retries = 0;
    return n;
}

size_t fm1_ctrl_queue_len(void)
{
    return s_len;
}

void fm1_ctrl_stats(fm1_ctrl_stats_t *out)
{
    *out = s_stats;
}
