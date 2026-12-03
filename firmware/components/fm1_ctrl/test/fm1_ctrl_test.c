/* fm1_ctrl host 单测（scripts/fm1-ctrl-test.sh）：同步请求队列内核——FIFO 保序、瞬时 SET 合并、
 * 超时重试上限、NO_RETRY、断连清空与迟到 nack、容量上限与满队列丢新、当前队列长度与诊断清空、统计自洽。
 *
 * 期望值按计划 Task 1 的语义手算（docs/superpowers/plans/2026-12-03-5c1-controller.md），不是从被测
 * 实现反推；stats_consistency 用测试内独立的简化模型逐步对照。
 * 约定：queue_len_max 统计的是环里的条数（含在飞的那条）；ack/nack 只对 peek() 交出的那条生效。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fm1_ctrl.h"

_Static_assert(FM1_CTRL_CAPACITY_DEFAULT == 16384, "default capacity must be 16384");
_Static_assert(FM1_CTRL_RETRY_DEFAULT == 2, "default retry limit must be 2");

static int g_failures;
static int g_passed;
static int g_case_failed;
static int g_case_index;

#define CHECK(expr)                                                                  \
    do {                                                                             \
        if (!(expr)) {                                                               \
            printf("  FAIL k=%d %s:%d: %s\n", g_case_index, __func__, __LINE__, #expr); \
            g_case_failed = 1;                                                       \
        }                                                                            \
    } while (0)

static void run(const char *name, void (*fn)(void))
{
    g_case_failed = 0;
    g_case_index++;
    fn();
    if (g_case_failed) {
        printf("FAIL k=%d %s\n", g_case_index, name);
        g_failures++;
    } else {
        printf("PASS k=%d %s\n", g_case_index, name);
        g_passed++;
    }
}

/* ---- 测试夹具 ------------------------------------------------------------------------------------------------ */

#define CAP 8u
static sync_req_t s_slots[CAP];

static void setup(unsigned cap, unsigned retry)
{
    fm1_ctrl_cfg_t cfg = {.slots = s_slots, .capacity = cap, .retry_limit = (uint8_t)retry};
    memset(s_slots, 0xAA, sizeof s_slots);
    CHECK(fm1_ctrl_init(&cfg));
}

static sync_req_t mk(unsigned kind, unsigned scope, unsigned id, int value, unsigned flags)
{
    sync_req_t r = {.kind = (uint8_t)kind, .scope = (uint8_t)scope, .id = (uint8_t)id,
                    .value = (int16_t)value, .flags = (uint8_t)flags};
    return r;
}
#define SET(scope, id, v) mk(SYNC_REQ_SET, scope, id, v, 0)
#define GET(scope, id) mk(SYNC_REQ_GET, scope, id, 0, 0)

static bool enq(sync_req_t r) { return fm1_ctrl_enqueue(&r); }

/* 取出队头并断言其字段（不 ack） */
static const sync_req_t *head_is(unsigned kind, unsigned scope, unsigned id, int value)
{
    const sync_req_t *r = fm1_ctrl_peek();
    CHECK(r != NULL);
    if (r == NULL) return NULL;
    CHECK(r->kind == kind && r->scope == scope && r->id == id && r->value == value);
    return r;
}

static void expect_stats(unsigned enq_, unsigned coal, unsigned sent, unsigned acked, unsigned to,
                         unsigned retried, unsigned dropped, unsigned disc, unsigned len_max)
{
    fm1_ctrl_stats_t s;
    fm1_ctrl_stats(&s);
    if (s.enqueued != enq_ || s.coalesced != coal || s.sent != sent || s.acked != acked ||
        s.timed_out != to || s.retried != retried || s.dropped != dropped ||
        s.dropped_on_disconnect != disc || s.queue_len_max != len_max) {
        printf("  FAIL stats: got enq=%u coal=%u sent=%u ack=%u to=%u retry=%u drop=%u disc=%u max=%u\n"
               "            want enq=%u coal=%u sent=%u ack=%u to=%u retry=%u drop=%u disc=%u max=%u\n",
               s.enqueued, s.coalesced, s.sent, s.acked, s.timed_out, s.retried, s.dropped,
               s.dropped_on_disconnect, s.queue_len_max,
               enq_, coal, sent, acked, to, retried, dropped, disc, len_max);
        g_case_failed = 1;
    }
}

/* 把队列排空（全部 ack），返回排空的条数 */
static unsigned drain(void)
{
    unsigned n = 0;
    while (fm1_ctrl_peek() != NULL) {
        fm1_ctrl_ack();
        n++;
    }
    return n;
}

/* ---- 用例（uninitialized 必须第一个跑：只此一次「从未 init」的状态） ---------------------------------------- */

static void test_uninitialized(void)
{
    sync_req_t r = SET(0, 1, 1);
    CHECK(!fm1_ctrl_enqueue(&r));
    CHECK(fm1_ctrl_peek() == NULL);
    fm1_ctrl_ack();
    fm1_ctrl_nack();
    fm1_ctrl_disconnect();
    CHECK(fm1_ctrl_queue_len() == 0 && fm1_ctrl_flush() == 0);   /* 未 init：长度 0、清空无操作 */
    expect_stats(0, 0, 0, 0, 0, 0, 0, 0, 0);
}

static void test_ordering(void)
{
    setup(CAP, 2);
    CHECK(enq(SET(0, 1, 10)));
    CHECK(enq(GET(0, 5)));
    CHECK(enq(SET(1, 7, -3)));
    CHECK(enq(mk(SYNC_REQ_SET, 0, 1, 11, SYNC_REQ_NO_RETRY))); /* 与队首同 key 但中间夹了 GET：不合并 */
    CHECK(fm1_ctrl_peek()->kind == SYNC_REQ_SET && fm1_ctrl_peek()->value == 10); /* 连续 peek 幂等 */
    CHECK(fm1_ctrl_peek()->value == 10);
    fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_GET, 0, 5, 0) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 1, 7, -3) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 11) != NULL); fm1_ctrl_ack();
    CHECK(fm1_ctrl_peek() == NULL);
    fm1_ctrl_ack(); /* 空队列上的 ack/nack：无操作 */
    fm1_ctrl_nack();
    expect_stats(4, 0, 4, 4, 0, 0, 0, 0, 4);
}

static void test_coalesce_same_key(void)
{
    setup(CAP, 2);
    CHECK(enq(SET(0, 3, 1)));
    CHECK(enq(SET(0, 3, 2)));
    CHECK(enq(SET(0, 3, 3)));
    CHECK(enq(SET(0, 3, 4)));
    CHECK(head_is(SYNC_REQ_SET, 0, 3, 4) != NULL);
    fm1_ctrl_ack();
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(4, 3, 1, 1, 0, 0, 0, 0, 1);
}

static void test_no_coalesce_different_key(void)
{
    static const sync_req_t in[] = {
        {SYNC_REQ_SET, 0, 1, 1, 0}, {SYNC_REQ_SET, 0, 2, 2, 0},   /* 同 scope 不同 id */
        {SYNC_REQ_SET, 1, 1, 3, 0},                                 /* 同 id 不同 scope */
        {SYNC_REQ_SET, 0, 1, 4, 0},                                 /* 与队首同 key，但队尾是 (1,1) */
        {SYNC_REQ_GET, 0, 1, 0, 0},                                 /* GET 永不合并 */
        {SYNC_REQ_SET, 0, 1, 5, 0},                                 /* 队尾是 GET */
    };
    setup(CAP, 2);
    for (size_t i = 0; i < sizeof in / sizeof in[0]; i++) CHECK(enq(in[i]));
    for (size_t i = 0; i < sizeof in / sizeof in[0]; i++) {
        CHECK(head_is(in[i].kind, in[i].scope, in[i].id, in[i].value) != NULL);
        fm1_ctrl_ack();
    }
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(6, 0, 6, 6, 0, 0, 0, 0, 6);
}

static void test_no_coalesce_with_ordered_item_between(void)
{
    setup(CAP, 2);
    CHECK(enq(SET(0, 1, 1)));
    CHECK(enq(SET(0, 1, 2)));   /* 与队尾同 key：合并 */
    CHECK(enq(GET(0, 9)));      /* 保序项 */
    CHECK(enq(SET(0, 1, 3)));   /* 队尾是 GET：不合并（合并后 GET 读到的会是 3 而不是 2） */
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 2) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_GET, 0, 9, 0) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 3) != NULL); fm1_ctrl_ack();
    expect_stats(4, 1, 3, 3, 0, 0, 0, 0, 3);
    /* 在飞项不再合并：队里只有它时，新值必须排在其后 */
    CHECK(enq(SET(0, 1, 20)));
    CHECK(fm1_ctrl_peek() != NULL);
    CHECK(enq(SET(0, 1, 21)));
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 20) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 21) != NULL); fm1_ctrl_ack();
    expect_stats(6, 1, 5, 5, 0, 0, 0, 0, 3); /* len_max 是高水位，不回落 */
    /* 超时待重发的队头已经发过：同样不并入 */
    CHECK(enq(SET(0, 1, 30)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(enq(SET(0, 1, 31)));
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 30) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 31) != NULL); fm1_ctrl_ack();
    expect_stats(8, 1, 7, 7, 1, 1, 0, 0, 3);
}

static void test_retry_to_limit_then_drop_continue(void)
{
    setup(CAP, 2);
    CHECK(enq(SET(0, 1, 7)));
    CHECK(enq(SET(0, 2, 8)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                                   /* 第 1 次超时 → 重试 */
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 7) != NULL);     /* 队头不变 */
    fm1_ctrl_nack();                                   /* 第 2 次超时 → 第 2 次重试 */
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 7) != NULL);
    fm1_ctrl_nack();                                   /* 第 3 次：上限已到 → 丢弃并继续 */
    CHECK(head_is(SYNC_REQ_SET, 0, 2, 8) != NULL);
    fm1_ctrl_ack();
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(2, 0, 2, 1, 3, 2, 1, 0, 2);
    /* 重试后成功 */
    CHECK(enq(SET(0, 3, 9)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_ack();
    expect_stats(3, 0, 3, 2, 4, 3, 1, 0, 2);
    /* 自定义上限 0：永不重试 */
    setup(CAP, 0);
    CHECK(enq(SET(0, 1, 1)));
    fm1_ctrl_nack();                                   /* 没 peek 过：忽略，不计数 */
    expect_stats(1, 0, 0, 0, 0, 0, 0, 0, 1);
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(1, 0, 1, 0, 1, 0, 1, 0, 1);
}

static void test_no_retry_flag(void)
{
    setup(CAP, 2);
    CHECK(enq(mk(SYNC_REQ_SET, 0, 1, 5, SYNC_REQ_NO_RETRY)));
    CHECK(enq(SET(0, 2, 6)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                                   /* 切换型：直接丢弃，不重发 */
    CHECK(head_is(SYNC_REQ_SET, 0, 2, 6) != NULL);
    fm1_ctrl_ack();
    expect_stats(2, 0, 2, 1, 1, 0, 1, 0, 2);
    /* NO_RETRY 经合并落到待发项上：flags 取或（NO_RETRY 只会粘住） */
    CHECK(enq(SET(0, 3, 1)));
    CHECK(enq(mk(SYNC_REQ_SET, 0, 3, 2, SYNC_REQ_NO_RETRY)));
    CHECK(head_is(SYNC_REQ_SET, 0, 3, 2) != NULL);
    CHECK((fm1_ctrl_peek()->flags & SYNC_REQ_NO_RETRY) != 0);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(4, 1, 3, 1, 2, 0, 2, 0, 2);
    /* GET 带 NO_RETRY 同理 */
    CHECK(enq(mk(SYNC_REQ_GET, 0, 4, 0, SYNC_REQ_NO_RETRY)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(5, 1, 4, 1, 3, 0, 3, 0, 2);
    /* 反向顺序：NO_RETRY 在前、普通 SET 在后 ⇒ 合并后 NO_RETRY 仍粘住（取或，不以最新为准） */
    CHECK(enq(mk(SYNC_REQ_SET, 0, 5, 1, SYNC_REQ_NO_RETRY)));
    CHECK(enq(SET(0, 5, 2)));
    CHECK(head_is(SYNC_REQ_SET, 0, 5, 2) != NULL);
    CHECK((fm1_ctrl_peek()->flags & SYNC_REQ_NO_RETRY) != 0);
    fm1_ctrl_nack();                                   /* 仍按切换型直接丢弃 */
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(7, 2, 5, 1, 4, 0, 4, 0, 2);
}

static void test_disconnect_clears_counts_ignores_late_nack(void)
{
    setup(CAP, 2);
    CHECK(enq(SET(0, 1, 1)));
    CHECK(enq(SET(0, 1, 2)));   /* 合并进 (0,1,1) */
    CHECK(enq(GET(0, 3)));
    CHECK(enq(SET(1, 4, 5)));
    CHECK(fm1_ctrl_peek() != NULL);   /* 队头在飞 */
    fm1_ctrl_disconnect();
    CHECK(fm1_ctrl_peek() == NULL);
    fm1_ctrl_nack();                  /* 断连之后才到的超时：忽略 */
    fm1_ctrl_ack();                   /* 断连之后才到的成功：同样忽略 */
    expect_stats(4, 1, 1, 0, 0, 0, 0, 3, 3);
    /* 断连后队列可用；重连后入队的新项不被迟到的 nack/ack 误伤 */
    CHECK(enq(SET(0, 9, 9)));
    fm1_ctrl_nack();
    fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 9, 9) != NULL);
    fm1_ctrl_ack();
    expect_stats(5, 1, 2, 1, 0, 0, 0, 3, 3);
    /* 空队列上断连：计 0 */
    fm1_ctrl_disconnect();
    expect_stats(5, 1, 2, 1, 0, 0, 0, 3, 3);
    /* 重试计数随断连清零：下一条从零开始（没清的话第 2 次 nack 就该丢了） */
    CHECK(enq(SET(0, 1, 1)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    fm1_ctrl_disconnect();
    CHECK(enq(SET(0, 1, 2)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 2) != NULL);
    fm1_ctrl_ack();
    expect_stats(7, 1, 4, 2, 3, 3, 0, 4, 3);
}

static void test_queue_len_and_flush(void)
{
    setup(CAP, 2);
    CHECK(fm1_ctrl_queue_len() == 0);
    CHECK(enq(SET(0, 1, 1)));
    CHECK(enq(SET(0, 1, 2)));   /* 合并：不占槽 */
    CHECK(enq(SET(0, 2, 3)));
    CHECK(enq(GET(0, 4)));
    CHECK(fm1_ctrl_queue_len() == 3);
    CHECK(fm1_ctrl_peek() != NULL);
    CHECK(fm1_ctrl_queue_len() == 3);           /* 含在飞的那条 */
    CHECK(fm1_ctrl_flush() == 3);               /* 含在飞项一起丢，计 dropped */
    CHECK(fm1_ctrl_queue_len() == 0 && fm1_ctrl_peek() == NULL);
    fm1_ctrl_ack();                             /* 清空之后才到的 ack/nack：忽略 */
    fm1_ctrl_nack();
    expect_stats(4, 1, 1, 0, 0, 0, 3, 0, 3);
    CHECK(fm1_ctrl_flush() == 0);               /* 空队列：计 0 */
    expect_stats(4, 1, 1, 0, 0, 0, 3, 0, 3);
    /* 超时待重发的队头被清掉后重试计数归零：下一条仍从零开始 */
    CHECK(enq(SET(0, 1, 7)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                            /* 两次重试已用完 */
    CHECK(fm1_ctrl_flush() == 1);
    CHECK(enq(SET(0, 1, 8)));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                            /* 两次重试都还在：没被上一条的重试计数带走 */
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 8) != NULL);
    fm1_ctrl_ack();
    expect_stats(6, 1, 3, 1, 4, 4, 4, 0, 3);
}

static void test_capacity_limit_full_policy(void)
{
    setup(4, 2);
    for (int i = 0; i < 4; i++) CHECK(enq(SET(0, (unsigned)i, i)));
    CHECK(!enq(SET(0, 9, 9)));        /* 满：丢新项并计数 */
    CHECK(!enq(GET(0, 0)));
    fm1_ctrl_stats_t s;
    fm1_ctrl_stats(&s);
    CHECK(s.enqueued == 4 && s.dropped == 2 && s.queue_len_max == 4);
    /* 队满时同 key 仍可合并（不占新槽） */
    CHECK(enq(SET(0, 3, 33)));
    CHECK(head_is(SYNC_REQ_SET, 0, 0, 0) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 1) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 2, 2) != NULL); fm1_ctrl_ack();
    CHECK(head_is(SYNC_REQ_SET, 0, 3, 33) != NULL); fm1_ctrl_ack();
    expect_stats(5, 1, 4, 4, 0, 0, 2, 0, 4);
    /* 再填满、丢一条、腾出一个槽后恢复可入队 */
    for (int i = 0; i < 4; i++) CHECK(enq(SET(1, (unsigned)i + 10, i)));
    CHECK(!enq(GET(0, 8)));
    CHECK(head_is(SYNC_REQ_SET, 1, 10, 0) != NULL); fm1_ctrl_ack();
    CHECK(enq(GET(0, 8)));
    CHECK(drain() == 4);
    expect_stats(10, 1, 9, 9, 0, 0, 3, 0, 4);
    /* 容量 1：合并不占槽，所以连续同 key 不会满 */
    setup(1, 2);
    CHECK(enq(SET(0, 1, 1)));
    CHECK(enq(SET(0, 1, 2)));
    CHECK(!enq(SET(0, 2, 3)));
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 2) != NULL);
    expect_stats(2, 1, 1, 0, 0, 0, 1, 0, 1);
}

static void test_default_capacity_16384(void)
{
    static sync_req_t big[FM1_CTRL_CAPACITY_DEFAULT];
    fm1_ctrl_cfg_t cfg = {.slots = big, .capacity = 0, .retry_limit = FM1_CTRL_RETRY_DEFAULT};
    CHECK(fm1_ctrl_init(&cfg));       /* capacity 0 ⇒ 默认 16384 */
    for (unsigned i = 0; i < FM1_CTRL_CAPACITY_DEFAULT; i++) {
        sync_req_t r = mk(SYNC_REQ_SET, 0, (unsigned)(i % 7), (int)(i % 300), 0); /* 相邻 key 不同：不合并 */
        if (!fm1_ctrl_enqueue(&r)) {
            CHECK(!"enqueue failed before capacity");
            break;
        }
    }
    fm1_ctrl_stats_t s;
    fm1_ctrl_stats(&s);
    CHECK(s.enqueued == FM1_CTRL_CAPACITY_DEFAULT && s.coalesced == 0 && s.dropped == 0);
    CHECK(s.queue_len_max == FM1_CTRL_CAPACITY_DEFAULT);
    sync_req_t r = SET(0, 99, 1);
    CHECK(!fm1_ctrl_enqueue(&r));
    fm1_ctrl_stats(&s);
    CHECK(s.dropped == 1);
}

static void test_init_invalid_keeps_state(void)
{
    fm1_ctrl_cfg_t bad = {.slots = NULL, .capacity = CAP, .retry_limit = 2};
    CHECK(!fm1_ctrl_init(NULL));
    CHECK(!fm1_ctrl_init(&bad));
    CHECK(fm1_ctrl_peek() != NULL);   /* 上一例的 16384 条队列原样仍在 */
    fm1_ctrl_stats_t s;
    fm1_ctrl_stats(&s);
    CHECK(s.enqueued == FM1_CTRL_CAPACITY_DEFAULT && s.dropped == 1);
    /* 失败的 init 不破坏上一次成功的状态 */
    setup(CAP, 2);
    CHECK(enq(SET(0, 1, 1)));
    CHECK(!fm1_ctrl_init(&bad));
    CHECK(head_is(SYNC_REQ_SET, 0, 1, 1) != NULL);
    fm1_ctrl_ack();
    expect_stats(1, 0, 1, 1, 0, 0, 0, 0, 1);
    /* 重新 init = 空队列、统计清零 */
    CHECK(enq(SET(0, 2, 2)));
    setup(CAP, 2);
    CHECK(fm1_ctrl_peek() == NULL);
    expect_stats(0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* ---- 统计自洽：独立模型逐步对照 ------------------------------------------------------------------------------ */

typedef struct {
    sync_req_t q[CAP];
    size_t n;                 /* 环里条数（含在飞） */
    int inflight;             /* 工作壳正持有队头（peek 之后、ack/nack 之前） */
    int handed;               /* 队头已被交出过至少一次（首次或重试中） */
    int retries;
    unsigned full_drops;      /* 队满丢弃：计入 dropped，但不计入 enqueued */
    fm1_ctrl_stats_t st;
} model_t;
static model_t m;

static bool same(const sync_req_t *a, const sync_req_t *b)
{
    return a->kind == b->kind && a->scope == b->scope && a->id == b->id && a->value == b->value &&
           a->flags == b->flags;
}

static bool m_enq(const sync_req_t *r)
{
    sync_req_t *t = m.n ? &m.q[m.n - 1] : NULL;
    bool tail_pending = m.n > 1 || (m.n == 1 && !(m.inflight || m.retries));
    if (r->kind == SYNC_REQ_SET && tail_pending && t->kind == SYNC_REQ_SET && t->scope == r->scope &&
        t->id == r->id) {
        t->value = r->value;
        t->flags |= r->flags;
        m.st.coalesced++;
    } else {
        if (m.n == CAP) { m.st.dropped++; m.full_drops++; return false; }
        m.q[m.n++] = *r;
    }
    m.st.enqueued++;
    if (m.n > m.st.queue_len_max) m.st.queue_len_max = m.n;
    return true;
}
static void m_take(void) { memmove(&m.q[0], &m.q[1], --m.n * sizeof m.q[0]); m.handed = 0; }
static void m_peek(void)
{
    if (m.n == 0) return;
    m.inflight = 1;
    if (!m.handed) { m.handed = 1; m.st.sent++; }
}
static void m_ack(void)
{
    if (!m.inflight) return;
    m.st.acked++;
    m.inflight = 0; m.retries = 0;
    m_take();
}
static void m_nack(void)
{
    if (!m.inflight) return;
    m.st.timed_out++;
    if (m.retries < 2 && !(m.q[0].flags & SYNC_REQ_NO_RETRY)) {
        m.retries++; m.st.retried++; m.inflight = 0;
    } else {
        m.st.dropped++; m.inflight = 0; m.retries = 0;
        m_take();
    }
}

static void test_stats_consistency(void)
{
    /* 操作序列：0 入队 SET（3 个 key、1/8 带 NO_RETRY）/ 1 入队 GET / 2 peek / 3 ack / 4 nack / 5 disconnect */
    static const unsigned char seq[] = {
        0, 0, 0, 1, 2, 3, 0, 0, 4, 0, 1, 2, 4, 0, 2, 3, 0, 0, 0, 5, 2, 4, 0, 1, 0, 0, 2, 4, 3, 0,
        0, 0, 0, 0, 0, 0, 2, 4, 2, 4, 2, 4, 1, 0, 3, 0, 2, 2, 3, 3, 0, 1, 4, 0, 2, 3, 5, 0, 0, 2,
        4, 4, 4, 3, 0, 1, 0, 0, 0, 2, 3, 2, 4, 2, 4, 2, 4, 2, 3, 0, 0, 1, 2, 2, 4, 0, 0, 0, 3, 0,
        2, 4, 2, 4, 2, 4, 2, 4, 0, 0, 2, 3, 0, 0, 2, 3, 5, 1, 2, 3, 1, 2, 3, 1, 2, 4, 4, 4, 2, 3
    };
    static const unsigned char keys[] = {1, 2, 7};
    unsigned rng = 12345;
    setup(CAP, 2);
    memset(&m, 0, sizeof m);
    for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++) {
        sync_req_t r;
        rng = rng * 1103515245u + 12345u;
        switch (seq[i]) {
        case 0:
            r = mk(SYNC_REQ_SET, 0, keys[(rng >> 16) % 3], (int)((rng >> 8) % 1000 - 500),
                   ((rng >> 24) % 8 == 0) ? SYNC_REQ_NO_RETRY : 0);
            CHECK(m_enq(&r) == fm1_ctrl_enqueue(&r));
            break;
        case 1:
            r = GET(0, (rng >> 16) % 4);
            CHECK(m_enq(&r) == fm1_ctrl_enqueue(&r));
            break;
        case 2: {
            const sync_req_t *got = fm1_ctrl_peek();
            m_peek();
            if (m.n == 0) CHECK(got == NULL);
            else CHECK(got != NULL && same(got, &m.q[0]));
            break;
        }
        case 3:
            fm1_ctrl_ack(); m_ack();
            break;
        case 4:
            fm1_ctrl_nack(); m_nack();
            break;
        default:
            fm1_ctrl_disconnect();
            m.st.dropped_on_disconnect += m.n;
            m.n = 0; m.inflight = 0; m.handed = 0; m.retries = 0;
            break;
        }
        CHECK(fm1_ctrl_queue_len() == m.n);
        fm1_ctrl_stats_t s;
        fm1_ctrl_stats(&s);
        if (memcmp(&s, &m.st, sizeof s) != 0)
            printf("  step %zu op %u: got enq=%u coal=%u sent=%u ack=%u to=%u retry=%u drop=%u disc=%u max=%u\n"
                   "               model     enq=%u coal=%u sent=%u ack=%u to=%u retry=%u drop=%u disc=%u max=%u\n",
                   i, seq[i], s.enqueued, s.coalesced, s.sent, s.acked, s.timed_out, s.retried, s.dropped,
                   s.dropped_on_disconnect, s.queue_len_max,
                   m.st.enqueued, m.st.coalesced, m.st.sent, m.st.acked, m.st.timed_out, m.st.retried,
                   m.st.dropped, m.st.dropped_on_disconnect, m.st.queue_len_max);
        CHECK(memcmp(&s, &m.st, sizeof s) == 0);
    }
    /* 收尾恒等式（排空后）：进过队列的条目 = 成功 + 重试耗尽丢弃 + 断连丢弃（队满丢弃没进过队列） */
    while (fm1_ctrl_peek() != NULL) { fm1_ctrl_ack(); m_ack(); }
    fm1_ctrl_stats_t s;
    fm1_ctrl_stats(&s);
    CHECK(s.enqueued - s.coalesced == s.acked + s.dropped + s.dropped_on_disconnect - m.full_drops);
    CHECK(s.timed_out >= s.retried);
    CHECK(m.full_drops > 0 && s.coalesced > 0 && s.retried > 0 && s.dropped_on_disconnect > 0);
    CHECK(memcmp(&s, &m.st, sizeof s) == 0);
    printf("  model totals: enq=%u coal=%u sent=%u ack=%u to=%u retry=%u drop=%u disc=%u max=%u\n",
           s.enqueued, s.coalesced, s.sent, s.acked, s.timed_out, s.retried, s.dropped,
           s.dropped_on_disconnect, s.queue_len_max);
}

int main(void)
{
    run("uninitialized", test_uninitialized);
    run("ordering", test_ordering);
    run("coalesce_same_key", test_coalesce_same_key);
    run("no_coalesce_different_key", test_no_coalesce_different_key);
    run("no_coalesce_with_ordered_item_between", test_no_coalesce_with_ordered_item_between);
    run("retry_to_limit_then_drop_continue", test_retry_to_limit_then_drop_continue);
    run("no_retry_flag", test_no_retry_flag);
    run("disconnect_clears_counts_ignores_late_nack", test_disconnect_clears_counts_ignores_late_nack);
    run("queue_len_and_flush", test_queue_len_and_flush);
    run("capacity_limit_full_policy", test_capacity_limit_full_policy);
    run("default_capacity_16384", test_default_capacity_16384);
    run("init_invalid_keeps_state", test_init_invalid_keeps_state);
    run("stats_consistency", test_stats_consistency);
    printf("%s: %d passed, %d failed\n", g_failures ? "FM1 CTRL TEST FAILED" : "fm1_ctrl test", g_passed, g_failures);
    return g_failures ? 1 : 0;
}
