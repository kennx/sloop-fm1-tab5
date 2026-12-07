/*
 * sloop-fm1-tab5 — FM-1 同步请求队列内核（接口与语义见 fm1_ctrl.h）
 */
#include <string.h>

#include "fm1_ctrl.h"

static sync_req_t *s_slots;
static size_t s_cap;
static uint8_t s_retry_limit;
static size_t s_head; /* 环里第一条的下标 */
static size_t s_len;  /* 环内条数（含在飞的那条） */
static bool s_inflight;      /* peek 之后、ack/nack 之前 */
static uint8_t s_retries;    /* 队头已重试次数（弹出的同时清零） */
static fm1_ctrl_stats_t s_stats;
static void (*s_payload_free)(void *payload);
static fm1_result_cb_t s_result_cb;
static void *s_result_user;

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

static void release(sync_req_t *req)
{
    if (req->payload != NULL && s_payload_free != NULL) s_payload_free((void *)req->payload);
    req->payload = NULL;
}

/* 条目离队的唯一出口（ack / 重试耗尽 / 断连 / flush）：回执 → 归还载荷 → 弹出。err = 0 且回执非空 = 成功回执；
 * 回执为空 = 不回调（旧接口 ack）；err ≠ 0 = 回调一条 ok = false 的回执 */
static void pop(const fm1_result_t *res, uint8_t err)
{
    sync_req_t *head = slot(0);

    if (s_result_cb != NULL) {
        if (err != 0) {
            const fm1_result_t failed = {.ok = false, .err = err};
            s_result_cb(head, &failed, s_result_user);
        } else if (res != NULL) {
            s_result_cb(head, res, s_result_user);
        }
    }
    release(head);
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
    s_payload_free = cfg->payload_free;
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
    size_t size;

    if (s_slots == NULL || req == NULL) return false;
    /* 载荷与 kind 不配（写缺载荷 / 读带载荷 / 字段越界）的请求不收：它的指针会被原样存进队列，没人能归还 */
    if (!fm1_ctrl_payload_size(req, &size)) return false;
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
        if (req->kind == SYNC_REQ_NOTE) s_stats.note_dropped++;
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
    pop(NULL, 0);
}

void fm1_ctrl_ack_result(const fm1_result_t *res)
{
    if (!s_inflight || res == NULL) return;
    s_stats.acked++;
    pop(res, 0);
}

void fm1_ctrl_set_result_cb(fm1_result_cb_t cb, void *user)
{
    s_result_cb = cb;
    s_result_user = user;
}

void fm1_ctrl_nack(void)
{
    const sync_req_t *head;
    uint8_t retry_limit = s_retry_limit;

    if (!s_inflight) return;
    s_stats.timed_out++;
    head = slot(0);
    if (head->kind == SYNC_REQ_BK &&
        (head->scope == SYNC_BK_PUT_BEGIN || head->scope == SYNC_BK_PUT_DATA) && retry_limit > 1u) {
        retry_limit = 1u;
    }
    if (s_retries < retry_limit && (head->flags & SYNC_REQ_NO_RETRY) == 0) {
        s_retries++;
        s_stats.retried++;
        s_inflight = false;
        return;
    }
    s_stats.dropped++;
    pop(NULL, FM1_RES_ERR_TIMEOUT); /* 没拿到可用回复：设备可能已应用、也可能没有，回执只说「没确认」 */
}

/* 清空环里的全部条目（含在飞的那条）：每条一次失败回执 + 归还载荷 */
static void clear(uint8_t err)
{
    while (s_len != 0) pop(NULL, err);
}

void fm1_ctrl_disconnect(void)
{
    s_stats.dropped_on_disconnect += (uint32_t)s_len;
    clear(FM1_RES_ERR_DISCONNECT);
}

size_t fm1_ctrl_flush(void)
{
    const size_t n = s_len;

    s_stats.dropped += (uint32_t)n;
    clear(FM1_RES_ERR_FLUSHED);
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

uint32_t fm1_ctrl_request_timeout_ms(const sync_req_t *req)
{
    if (req != NULL && req->kind == SYNC_REQ_BK) {
        if (req->scope == SYNC_BK_LIST) return 5000;
        if (req->scope == SYNC_BK_PUT_END && req->value == SYNC_BK_COMMIT) return 5000;
        return 1500;
    }
    return 500;
}

bool fm1_ctrl_enqueue_group(const sync_req_t *reqs, size_t n)
{
    size_t size, npay = 0;

    if (s_slots == NULL || reqs == NULL || n == 0) return false;
    if (s_len + n > s_cap) {
        /* 按不合并的最坏情况：合并只会让实际占用更少。单条 NOTE 的队满在这里被拒（没进 fm1_ctrl_enqueue），
         * 计数口径与 enqueue 的队满路径一致 */
        if (n == 1 && reqs[0].kind == SYNC_REQ_NOTE) {
            s_stats.dropped++;
            s_stats.note_dropped++;
        }
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!fm1_ctrl_payload_size(&reqs[i], &size)) return false;
        if (size != 0) npay++;
    }
    if (npay > fm1_ctrl_payload_free_count()) return false;
    for (size_t i = 0; i < n; i++) {
        sync_req_t req = reqs[i];

        (void)fm1_ctrl_payload_size(&reqs[i], &size); /* 上面逐条查过：恒 true */
        if (size != 0) {
            void *block = fm1_ctrl_payload_alloc(size); /* 余量预检过：必成 */
            memcpy(block, reqs[i].payload, size);
            req.payload = block;
        }
        (void)fm1_ctrl_enqueue(&req); /* 容量预检过：必成（同 key 的 SET 合并也不占槽） */
    }
    return true;
}
