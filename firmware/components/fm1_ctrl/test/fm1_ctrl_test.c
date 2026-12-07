/* fm1_ctrl host 单测（scripts/fm1-ctrl-test.sh）：同步请求队列内核——FIFO 保序、瞬时 SET 合并、
 * 超时重试上限、NO_RETRY、断连清空与迟到 nack、容量上限与满队列丢新、当前队列长度与诊断清空、统计自洽；
 * 5D-0：载荷请求保序、载荷块池在 ack / 重试耗尽 / 队满 / 断连 / flush 各路径的归还、池耗尽整组拒收、
 * 合并仍只作用于 SET、回执顺序 == 实际发出顺序、被合并的中间值没有回执、载荷长度表的字段校验。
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
_Static_assert(FM1_CTRL_PAYLOAD_BLOCK_SIZE >= sizeof(edp_step_t) && FM1_CTRL_PAYLOAD_BLOCK_SIZE >= sizeof(edp_drum_step_t),
               "a payload block must hold a step");
#define POOL_BLOCKS_MAX_FOR_TEST 256u /* = fm1_ctrl_payload.c 的 POOL_BLOCKS_MAX：count 超过它 init 失败 */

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

/* ---- 5D-0 夹具：载荷块池（真池模块 + 测试内的对齐存储）与回执日志 -------------------------------------------------- */

static uint32_t t_pool[FM1_CTRL_PAYLOAD_BLOCKS][FM1_CTRL_PAYLOAD_BLOCK_SIZE / 4];
static edp_step_t t_step_in[4]; /* 载荷的来源：入队后被改写也不该影响队列里的副本 */

static void setup_pool(unsigned cap, unsigned retry, unsigned blocks)
{
    fm1_ctrl_cfg_t cfg = {.slots = s_slots, .capacity = cap, .retry_limit = (uint8_t)retry,
                          .payload_free = fm1_ctrl_payload_free};
    fm1_ctrl_pool_cfg_t pool = {.blocks = t_pool, .block_size = FM1_CTRL_PAYLOAD_BLOCK_SIZE, .count = blocks};
    memset(s_slots, 0xAA, sizeof s_slots);
    memset(t_pool, 0, sizeof t_pool);
    CHECK(fm1_ctrl_init(&cfg));
    CHECK(fm1_ctrl_payload_init(&pool));
    fm1_ctrl_set_result_cb(NULL, NULL);
}

static sync_req_t step_w(unsigned track, unsigned idx, const edp_step_t *payload)
{
    sync_req_t r = {.kind = SYNC_REQ_STEP, .scope = (uint8_t)track, .id = (uint8_t)idx, .flags = SYNC_REQ_WRITE,
                    .payload = payload};
    return r;
}
static sync_req_t bk_data_w(unsigned obj, unsigned off, unsigned n)
{
    uint8_t buf[EDP_BK_CHUNK_MAX] = {0};
    sync_req_t r = {.kind = SYNC_REQ_BK, .scope = SYNC_BK_PUT_DATA, .id = (uint8_t)obj, .value = (int16_t)n,
                    .payload = buf}; /* 只为凑一个非空指针：内容这里不断言 */
    r.arg[0] = (uint8_t)(off & 0x7F);
    r.arg[1] = (uint8_t)((off >> 7) & 0x7F);
    r.arg[2] = (uint8_t)((off >> 14) & 0x7F);
    return r;
}
#define FREE_BLOCKS() fm1_ctrl_payload_free_count()
/* 带载荷的请求一律经整组入队（单条也是一组）：直接 fm1_ctrl_enqueue 不拷池 */
static bool enq_p(sync_req_t r) { return fm1_ctrl_enqueue_group(&r, 1); }
#define PAYLOAD_OF(req) ((const edp_step_t *)((req)->payload))

/* ---- 用例（uninitialized 必须第一个跑：只此一次「从未 init」的状态） ---------------------------------------- */

static void test_uninitialized(void)
{
    sync_req_t r = SET(0, 1, 1);
    CHECK(!fm1_ctrl_enqueue(&r));
    CHECK(!fm1_ctrl_enqueue_group(&r, 1));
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
        {SYNC_REQ_SET, 0, 1, 1, 0, {0}, NULL}, {SYNC_REQ_SET, 0, 2, 2, 0, {0}, NULL},   /* 同 scope 不同 id */
        {SYNC_REQ_SET, 1, 1, 3, 0, {0}, NULL},                                 /* 同 id 不同 scope */
        {SYNC_REQ_SET, 0, 1, 4, 0, {0}, NULL},                                 /* 与队首同 key，但队尾是 (1,1) */
        {SYNC_REQ_GET, 0, 1, 0, 0, {0}, NULL},                                 /* GET 永不合并 */
        {SYNC_REQ_SET, 0, 1, 5, 0, {0}, NULL},                                 /* 队尾是 GET */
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

/* ---- 5D-0 用例 ------------------------------------------------------------------------------------------------ */

/* 保序类一律不合并：同 key 连发、读写交错、与 SET 相邻都不合并 */
static void test_payload_ordering_never_coalesces(void)
{
    static const struct { unsigned kind; const char *name; } kinds[] = {
        {SYNC_REQ_STEP, "step"},     {SYNC_REQ_DRUM_STEP, "drum"}, {SYNC_REQ_MICRO, "micro"},
        {SYNC_REQ_FILL, "fill"},     {SYNC_REQ_LOCK, "lock"},       {SYNC_REQ_LIVE_OP, "live_op"},
    };
    setup_pool(CAP, 2, 8);
    memset(t_step_in, 0, sizeof t_step_in);
    for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        const sync_req_t *r;
        sync_req_t a = {0}, b = {0};
        a.kind = b.kind = (uint8_t)kinds[k].kind;
        a.scope = b.scope = 1;
        a.id = b.id = 5;
        a.value = 1;
        b.value = 2;
        a.flags = b.flags = SYNC_REQ_WRITE;
        if (a.kind == SYNC_REQ_STEP) {
            a.payload = &t_step_in[0];
            b.payload = &t_step_in[1];
        } else if (a.kind == SYNC_REQ_DRUM_STEP) {
            a.payload = &t_step_in[2];
            b.payload = &t_step_in[3];
        }
        if (a.kind == SYNC_REQ_LIVE_OP) a.id = b.id = 0; /* LIVE_OP 的 id 是参数个数 */
        CHECK(enq_p(a) && enq_p(b));
        CHECK(fm1_ctrl_queue_len() == 2); /* 两条都占槽：没有并成一条 */
        CHECK(FREE_BLOCKS() == (k < 2u ? 6u : 8u)); /* 只有 STEP / DRUM_STEP 带载荷 */
        /* 顺序与值逐条对应 */
        r = fm1_ctrl_peek();
        CHECK(r != NULL && r->kind == kinds[k].kind && r->value == 1);
        fm1_ctrl_ack();
        r = fm1_ctrl_peek();
        CHECK(r != NULL && r->kind == kinds[k].kind && r->value == 2);
        fm1_ctrl_ack();
    }
    fm1_ctrl_stats_t s;
    fm1_ctrl_stats(&s);
    CHECK(s.coalesced == 0 && s.enqueued == 12 && s.acked == 12);
    CHECK(FREE_BLOCKS() == 8 && fm1_ctrl_queue_len() == 0);
    /* 队尾是步写时，同 key 的 SET 不并进去；队尾是 SET 时，步写也不并进去；步读夹在中间照样阻断 SET 合并 */
    setup_pool(CAP, 2, 8);
    CHECK(enq(SET(1, 5, 10)));
    {
        sync_req_t w1 = step_w(1, 5, &t_step_in[0]), w2 = step_w(1, 5, &t_step_in[1]);
        CHECK(enq_p(w1));
        CHECK(enq(SET(1, 5, 11))); /* 与队首同 key，但队尾是步写 */
        CHECK(enq_p(w2));
        CHECK(enq(SET(1, 5, 12))); /* 队尾又是步写 */
    }
    CHECK(fm1_ctrl_queue_len() == 5);
    head_is(SYNC_REQ_SET, 1, 5, 10); fm1_ctrl_ack();
    head_is(SYNC_REQ_STEP, 1, 5, 0); fm1_ctrl_ack();
    head_is(SYNC_REQ_SET, 1, 5, 11); fm1_ctrl_ack();
    head_is(SYNC_REQ_STEP, 1, 5, 0); fm1_ctrl_ack();
    head_is(SYNC_REQ_SET, 1, 5, 12); fm1_ctrl_ack();
    fm1_ctrl_stats(&s);
    CHECK(s.coalesced == 0);
}

/* 载荷块在每一条离队路径上恰好归还一次，别的路径不碰它 */
static void test_payload_release_paths(void)
{
    fm1_ctrl_stats_t s;

    /* ack_result：回执先于归还（回调里还读得到载荷），归还后池满 */
    setup_pool(CAP, 2, 4);
    CHECK(FREE_BLOCKS() == 4);
    CHECK(enq_p(step_w(0, 1, &t_step_in[0])));
    CHECK(FREE_BLOCKS() == 3);
    {
        const sync_req_t *head = fm1_ctrl_peek();
        const fm1_result_t res = {.ok = true};
        CHECK(head != NULL && head->payload != NULL && head->payload != &t_step_in[0]); /* 是池里的副本 */
        fm1_ctrl_ack_result(&res);
    }
    CHECK(FREE_BLOCKS() == 4 && fm1_ctrl_queue_len() == 0);
    /* 旧接口 ack() 同样归还 */
    CHECK(enq_p(step_w(0, 1, &t_step_in[0])));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_ack();
    CHECK(FREE_BLOCKS() == 4);
    /* ack_result(NULL) / 没有在飞项：忽略，块不丢 */
    CHECK(enq_p(step_w(0, 1, &t_step_in[0])));
    fm1_ctrl_ack_result(NULL);
    CHECK(FREE_BLOCKS() == 3 && fm1_ctrl_queue_len() == 1);
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_ack();
    fm1_ctrl_ack_result(NULL);
    CHECK(FREE_BLOCKS() == 4);
    fm1_ctrl_ack_result(&(fm1_result_t){.ok = true}); /* 没有在飞项：忽略，不得弹出空气 */
    CHECK(FREE_BLOCKS() == 4 && fm1_ctrl_queue_len() == 0 && fm1_ctrl_peek() == NULL);

    /* 重试耗尽：重试期间块一直被占着，丢弃时归还一次 */
    setup_pool(CAP, 2, 4);
    CHECK(enq_p(step_w(0, 1, &t_step_in[0])));
    CHECK(enq_p(step_w(0, 2, &t_step_in[1])));
    CHECK(FREE_BLOCKS() == 2);
    for (int attempt = 0; attempt < 2; attempt++) {           /* 两次重试：工作壳每次重新 peek 再发 */
        CHECK(fm1_ctrl_peek() != NULL);
        fm1_ctrl_nack();
        CHECK(FREE_BLOCKS() == 2 && fm1_ctrl_queue_len() == 2); /* 还在重试：没丢 */
    }
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                                          /* 第 3 次超时：丢弃 */
    CHECK(FREE_BLOCKS() == 3 && fm1_ctrl_queue_len() == 1);
    fm1_ctrl_nack();                                          /* 没在飞：忽略，不许再把块算丢一次 */
    CHECK(FREE_BLOCKS() == 3);
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_ack();
    CHECK(FREE_BLOCKS() == 4);
    fm1_ctrl_stats(&s);
    CHECK(s.dropped == 1 && s.acked == 1 && s.retried == 2);

    /* NO_RETRY 的载荷请求：一次 nack 就丢，块归还 */
    setup_pool(CAP, 2, 4);
    {
        sync_req_t r = step_w(0, 3, &t_step_in[0]);
        r.flags |= SYNC_REQ_NO_RETRY;
        CHECK(enq_p(r));
    }
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(FREE_BLOCKS() == 4 && fm1_ctrl_queue_len() == 0);
    /* 载荷与 kind 不配的请求：直接 enqueue 与整组都拒收，不入队、不计 dropped、不碰池 */
    {
        sync_req_t bad = step_w(0, 1, NULL);
        fm1_ctrl_stats_t before;
        fm1_ctrl_stats(&before);
        CHECK(!fm1_ctrl_enqueue(&bad) && !enq_p(bad));
        CHECK(fm1_ctrl_queue_len() == 0 && FREE_BLOCKS() == 4);
        fm1_ctrl_stats(&s);
        CHECK(s.dropped == before.dropped && s.enqueued == before.enqueued);
    }

    /* 队满：整组拒收——不占块、不入队、不计 dropped；直接 enqueue 一条带池块的请求被拒时块仍归调用方 */
    setup_pool(2, 2, 4);
    CHECK(fm1_ctrl_enqueue_group((sync_req_t[]){step_w(0, 1, &t_step_in[0]), step_w(0, 2, &t_step_in[1])}, 2));
    CHECK(FREE_BLOCKS() == 2 && fm1_ctrl_queue_len() == 2);
    CHECK(!fm1_ctrl_enqueue_group((sync_req_t[]){step_w(0, 3, &t_step_in[2])}, 1));
    CHECK(FREE_BLOCKS() == 2 && fm1_ctrl_queue_len() == 2);
    fm1_ctrl_stats(&s);
    CHECK(s.dropped == 0 && s.enqueued == 2);
    {
        sync_req_t r = step_w(0, 4, &t_step_in[2]);
        r.payload = fm1_ctrl_payload_alloc(sizeof(edp_step_t)); /* 调用方自己领的块 */
        CHECK(r.payload != NULL && FREE_BLOCKS() == 1);
        CHECK(!fm1_ctrl_enqueue(&r));                          /* 队满：没进队列 */
        CHECK(FREE_BLOCKS() == 1);                             /* 内核不动它：仍是调用方的 */
        fm1_ctrl_payload_free((void *)r.payload);
        CHECK(FREE_BLOCKS() == 2);
    }
    CHECK(fm1_ctrl_flush() == 2);
    CHECK(FREE_BLOCKS() == 4);

    /* 断连：环里每条（含在飞的那条）归还一次；之后的迟到 ack/nack 不再归还 */
    setup_pool(CAP, 2, 4);
    CHECK(enq_p(step_w(0, 1, &t_step_in[0])));
    CHECK(enq(SET(0, 1, 1)));                                  /* 无载荷的夹在中间 */
    CHECK(enq_p(step_w(0, 2, &t_step_in[1])));
    CHECK(enq_p(step_w(0, 3, &t_step_in[2])));
    CHECK(FREE_BLOCKS() == 1 && fm1_ctrl_queue_len() == 4);
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_disconnect();
    fm1_ctrl_ack();
    fm1_ctrl_nack();
    CHECK(FREE_BLOCKS() == 4 && fm1_ctrl_queue_len() == 0);
    fm1_ctrl_stats(&s);
    CHECK(s.dropped_on_disconnect == 4 && s.dropped == 0);

    /* flush：同上，计 dropped */
    setup_pool(CAP, 2, 4);
    CHECK(enq_p(step_w(0, 1, &t_step_in[0])));
    CHECK(enq_p(step_w(0, 2, &t_step_in[1])));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                                          /* 在飞项进入重试：flush 连它一起丢 */
    CHECK(fm1_ctrl_flush() == 2);
    fm1_ctrl_ack();
    CHECK(FREE_BLOCKS() == 4);
    fm1_ctrl_stats(&s);
    CHECK(s.dropped == 2 && s.dropped_on_disconnect == 0);

    /* 归还的是副本：入队后改写来源不影响队列里的载荷；池外的指针 free 是无操作 */
    setup_pool(CAP, 2, 4);
    t_step_in[0].vel = 11;
    CHECK(enq_p(step_w(0, 1, &t_step_in[0])));
    t_step_in[0].vel = 99;
    CHECK(PAYLOAD_OF(fm1_ctrl_peek())->vel == 11);
    fm1_ctrl_payload_free(&t_step_in[0]);
    fm1_ctrl_payload_free(NULL);
    CHECK(FREE_BLOCKS() == 3);
    fm1_ctrl_ack();
    CHECK(FREE_BLOCKS() == 4);
    /* 放不下一块的长度：alloc 回 NULL */
    CHECK(fm1_ctrl_payload_alloc(FM1_CTRL_PAYLOAD_BLOCK_SIZE + 1u) == NULL && FREE_BLOCKS() == 4);
    CHECK(fm1_ctrl_payload_alloc(0) == NULL);
}

static void test_pool_exhaustion_rejects_whole_group(void)
{
    fm1_ctrl_stats_t s;
    sync_req_t g[4];

    setup_pool(CAP, 2, 2);
    CHECK(!fm1_ctrl_enqueue_group(g, 0) && !fm1_ctrl_enqueue_group(NULL, 1));
    /* 3 条带载荷，池只有 2 块：整组拒收，一块不占、一条不入 */
    g[0] = step_w(0, 1, &t_step_in[0]);
    g[1] = SET(0, 7, 3);
    g[2] = step_w(0, 2, &t_step_in[1]);
    g[3] = step_w(0, 3, &t_step_in[2]);
    CHECK(!fm1_ctrl_enqueue_group(g, 4));
    CHECK(FREE_BLOCKS() == 2 && fm1_ctrl_queue_len() == 0);
    fm1_ctrl_stats(&s);
    CHECK(s.enqueued == 0 && s.dropped == 0 && s.coalesced == 0);
    CHECK(g[0].payload == &t_step_in[0]); /* 调用方的数组没被改写 */
    /* 去掉一条：通过；池用满后再来一条带载荷的 ⇒ 拒收，不带载荷的照常 */
    CHECK(fm1_ctrl_enqueue_group(g, 3));
    CHECK(FREE_BLOCKS() == 0 && fm1_ctrl_queue_len() == 3);
    CHECK(!fm1_ctrl_enqueue_group(&g[3], 1));
    fm1_ctrl_stats(&s);
    CHECK(s.enqueued == 3);
    fm1_ctrl_flush();
    CHECK(FREE_BLOCKS() == 2);
    /* 字段非法的组（写缺载荷）：同样整组拒收 */
    setup_pool(CAP, 2, 2);
    g[1] = step_w(0, 1, NULL);
    CHECK(!fm1_ctrl_enqueue_group(g, 3));
    CHECK(FREE_BLOCKS() == 2 && fm1_ctrl_queue_len() == 0);
    /* 池非法的 init：既有池不动 */
    {
        fm1_ctrl_pool_cfg_t bad = {.blocks = t_pool, .block_size = 8, .count = 0};
        CHECK(!fm1_ctrl_payload_init(&bad) && !fm1_ctrl_payload_init(NULL));
        bad.count = FM1_CTRL_PAYLOAD_BLOCKS + 1;
        CHECK(!fm1_ctrl_payload_init(&bad));
        CHECK(FREE_BLOCKS() == 2);
        CHECK(fm1_ctrl_payload_alloc(4) != NULL && FREE_BLOCKS() == 1); /* 还是原来那 2 块的池 */
    }
}

static void test_set_still_coalesces_with_payload_kinds_around(void)
{
    fm1_ctrl_stats_t s;

    setup_pool(CAP, 2, 4);
    CHECK(enq(SET(0, 3, 1)));
    CHECK(enq(SET(0, 3, 2)));
    CHECK(enq(mk(SYNC_REQ_SET, 0, 3, 3, SYNC_REQ_NO_RETRY)));
    CHECK(fm1_ctrl_queue_len() == 1 && FREE_BLOCKS() == 4);
    CHECK(head_is(SYNC_REQ_SET, 0, 3, 3) != NULL);
    CHECK((fm1_ctrl_peek()->flags & SYNC_REQ_NO_RETRY) != 0);
    fm1_ctrl_ack();
    /* 整组入队：组内同 key 的 SET 照常合并，SET 不带载荷 */
    CHECK(fm1_ctrl_enqueue_group((sync_req_t[]){SET(1, 1, 5), SET(1, 1, 6), step_w(0, 1, &t_step_in[0])}, 3));
    CHECK(fm1_ctrl_queue_len() == 2 && FREE_BLOCKS() == 3);
    head_is(SYNC_REQ_SET, 1, 1, 6); fm1_ctrl_ack();
    head_is(SYNC_REQ_STEP, 0, 1, 0); fm1_ctrl_ack();
    fm1_ctrl_stats(&s);
    CHECK(s.enqueued == 6 && s.coalesced == 3 && s.acked == 3);
    /* 队满时 SET 仍可合并（不占槽、不占块） */
    setup_pool(1, 2, 1);
    CHECK(enq(SET(0, 1, 1)));
    CHECK(enq(SET(0, 1, 2)));
    CHECK(!enq_p(step_w(0, 1, &t_step_in[0])));
    fm1_ctrl_stats(&s);
    CHECK(s.coalesced == 1 && s.dropped == 0 && FREE_BLOCKS() == 1); /* 整组拒收不计 dropped */
}

/* ---- 回执：顺序 == 实际发出顺序；合并掉的中间值没有回执；丢弃路径各一条失败回执 ---------------------------------- */

#define LOG_MAX 64
static struct { uint8_t kind, scope, id, err, vel; int16_t value; bool ok; const void *payload; } g_log[LOG_MAX];
static unsigned g_log_n;
static const void *g_peeked_payload;

static void logging_cb(const sync_req_t *req, const fm1_result_t *res, void *user)
{
    CHECK(user == (void *)&g_log);
    if (res->ok) CHECK(req->payload == g_peeked_payload); /* 成功回执：回调时队头的载荷还没归还 */
    if (g_log_n < LOG_MAX) {
        g_log[g_log_n].kind = req->kind;
        g_log[g_log_n].scope = req->scope;
        g_log[g_log_n].id = req->id;
        g_log[g_log_n].ok = res->ok;
        g_log[g_log_n].err = res->err;
        g_log[g_log_n].value = res->ok ? res->value : -1;
        g_log[g_log_n].vel = req->payload != NULL ? ((const edp_step_t *)req->payload)->vel : 0;
    }
    g_log_n++;
}

/* 取队头、带上回执 ack：回执值取请求的 value，模拟工作壳「发一条、回一条」 */
static void send_head(void)
{
    const sync_req_t *req = fm1_ctrl_peek();
    fm1_result_t res = {.ok = true, .value = req->value};

    g_peeked_payload = req->payload;
    CHECK(req != NULL);
    fm1_ctrl_ack_result(&res);
}

static void test_result_order_matches_send_order(void)
{
    fm1_ctrl_stats_t s;
    sync_req_t g[6];
    unsigned results = 0;

    setup_pool(CAP, 2, 4);
    memset(t_step_in, 0, sizeof t_step_in);
    t_step_in[0].vel = 21;
    t_step_in[1].vel = 22;
    /* 一次入队 6 条：前两条同 key 的 SET 会被合并 */
    g[0] = SET(0, 1, 1);
    g[1] = SET(0, 1, 2);
    g[2] = step_w(1, 5, &t_step_in[0]);
    g[3] = GET(0, 4);
    g[4] = step_w(1, 5, &t_step_in[1]);
    g[5] = mk(SYNC_REQ_LIVE_OP, 8, 3, 0, SYNC_REQ_NO_RETRY);
    CHECK(fm1_ctrl_enqueue_group(g, 6));
    CHECK(fm1_ctrl_queue_len() == 5);
    memset(g_log, 0, sizeof g_log);
    g_log_n = 0;
    fm1_ctrl_set_result_cb(logging_cb, &g_log);
    send_head();                            /* SET 2（值 1 被合并：不该有回执） */
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                        /* 第一条步写超时一次：重发，不产生回执 */
    CHECK(g_log_n == 1);
    send_head();                            /* STEP 写 21 */
    send_head();                            /* GET */
    send_head();                            /* STEP 写 22 */
    send_head();                            /* LIVE_OP */
    CHECK(g_log_n == 5);
    results += g_log_n;
    CHECK(g_log[0].kind == SYNC_REQ_SET && g_log[0].scope == 0 && g_log[0].id == 1 && g_log[0].value == 2);
    CHECK(g_log[1].kind == SYNC_REQ_STEP && g_log[1].vel == 21 && g_log[1].id == 5);
    CHECK(g_log[2].kind == SYNC_REQ_GET && g_log[2].id == 4 && g_log[2].vel == 0);
    CHECK(g_log[3].kind == SYNC_REQ_STEP && g_log[3].vel == 22);
    CHECK(g_log[4].kind == SYNC_REQ_LIVE_OP && g_log[4].scope == 8 && g_log[4].id == 3);
    for (unsigned i = 0; i < g_log_n; i++) CHECK(g_log[i].ok && g_log[i].err == 0);
    fm1_ctrl_stats(&s);
    CHECK(s.coalesced == 1 && s.acked == 5 && s.retried == 1 && FREE_BLOCKS() == 4);

    /* 失败回执：重试耗尽、NO_RETRY 直接丢 */
    {
        sync_req_t w = step_w(0, 1, &t_step_in[0]), nr = mk(SYNC_REQ_GET, 0, 9, 0, SYNC_REQ_NO_RETRY);
        CHECK(enq(SET(0, 7, 1)) && enq_p(w) && enq(nr));
    }
    g_log_n = 0;
    send_head();                            /* SET：正常 */
    for (int attempt = 0; attempt < 2; attempt++) {
        CHECK(fm1_ctrl_peek() != NULL);
        fm1_ctrl_nack();
    }
    CHECK(g_log_n == 1);                    /* 重试不产生回执 */
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                        /* 步写第 3 次超时：重试耗尽 */
    CHECK(g_log_n == 2 && g_log[0].ok && !g_log[1].ok && g_log[1].err == FM1_RES_ERR_TIMEOUT && g_log[1].id == 1);
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();                        /* NO_RETRY：直接丢 */
    CHECK(g_log_n == 3 && !g_log[2].ok && g_log[2].err == FM1_RES_ERR_TIMEOUT && g_log[2].id == 9);
    results += g_log_n;
    CHECK(FREE_BLOCKS() == 4);

    /* 断连：环里每条一次（含在飞的那条），按队列顺序 */
    {
        sync_req_t w1 = step_w(0, 1, &t_step_in[0]), w2 = step_w(0, 3, &t_step_in[1]);
        CHECK(enq_p(w1) && enq(SET(0, 2, 1)) && enq_p(w2));
    }
    g_log_n = 0;
    CHECK(fm1_ctrl_peek() != NULL);         /* 队头在飞 */
    fm1_ctrl_disconnect();
    CHECK(g_log_n == 3);
    CHECK(!g_log[0].ok && g_log[0].err == FM1_RES_ERR_DISCONNECT && g_log[0].kind == SYNC_REQ_STEP && g_log[0].id == 1);
    CHECK(!g_log[1].ok && g_log[1].kind == SYNC_REQ_SET && g_log[1].id == 2);
    CHECK(!g_log[2].ok && g_log[2].kind == SYNC_REQ_STEP && g_log[2].id == 3);
    results += g_log_n;
    CHECK(FREE_BLOCKS() == 4);

    /* flush：同样每条一次 */
    {
        sync_req_t w = step_w(0, 1, &t_step_in[0]);
        CHECK(enq_p(w));
    }
    g_log_n = 0;
    CHECK(fm1_ctrl_flush() == 1);
    CHECK(g_log_n == 1 && !g_log[0].ok && g_log[0].err == FM1_RES_ERR_FLUSHED);
    results += g_log_n;
    CHECK(FREE_BLOCKS() == 4);

    /* 旧接口 ack() 不产生回执；回调注销后丢弃路径也不回调 */
    CHECK(enq(SET(0, 5, 1)));
    g_log_n = 0;
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_ack();
    CHECK(g_log_n == 0);
    {
        sync_req_t w = step_w(0, 1, &t_step_in[0]);
        CHECK(enq_p(w));
    }
    fm1_ctrl_set_result_cb(NULL, NULL);
    CHECK(fm1_ctrl_flush() == 1);
    CHECK(g_log_n == 0 && FREE_BLOCKS() == 4);

    /* 台账：回执数 == 带回执的 ack + 重试耗尽 / NO_RETRY 丢弃 + 断连 + flush；全局恒等式照旧成立 */
    fm1_ctrl_stats(&s);
    CHECK(s.acked == 7 && s.dropped == 4 && s.dropped_on_disconnect == 3 && s.enqueued - s.coalesced == 14);
    CHECK(results == 5 + 3 + 3 + 1);
    fm1_ctrl_set_result_cb(NULL, NULL);
}

static void test_payload_size_table(void)
{
    sync_req_t r = {0};
    size_t size = 0x55;

    setup_pool(CAP, 2, 4);
    CHECK(!fm1_ctrl_payload_size(NULL, &size) && !fm1_ctrl_payload_size(&r, NULL) && size == 0x55);
    /* 读形态：无载荷 */
    r.kind = SYNC_REQ_STEP;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    r.kind = SYNC_REQ_DRUM_STEP;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    /* 写形态：固定长度 */
    r.kind = SYNC_REQ_STEP;
    r.flags = SYNC_REQ_WRITE;
    r.payload = &t_step_in[0];
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == sizeof(edp_step_t));
    r.kind = SYNC_REQ_DRUM_STEP;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == sizeof(edp_drum_step_t));
    r.payload = NULL;
    CHECK(!fm1_ctrl_payload_size(&r, &size)); /* 写缺载荷 */
    r.flags = 0;
    r.payload = &t_step_in[0];
    CHECK(!fm1_ctrl_payload_size(&r, &size)); /* 读带载荷 */
    /* 微调 / 填充 / 锁：字段内联，永远不该有载荷 */
    r.payload = NULL;
    r.kind = SYNC_REQ_MICRO;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    r.kind = SYNC_REQ_FILL;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    r.kind = SYNC_REQ_LOCK;
    r.flags = SYNC_REQ_WRITE;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    r.payload = &t_step_in[0];
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    /* LIVE_OP：参数 0..3 个 */
    r.kind = SYNC_REQ_LIVE_OP;
    r.payload = NULL;
    for (unsigned n = 0; n <= 3; n++) {
        r.id = (uint8_t)n;
        CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    }
    r.id = 4;
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    /* BK 各阶段 */
    r.kind = SYNC_REQ_BK;
    r.scope = SYNC_BK_LIST;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    r.scope = SYNC_BK_GET;
    r.value = 256;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    r.payload = &t_step_in[0];
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    r.payload = NULL;
    r.scope = SYNC_BK_PUT_BEGIN;
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    r.payload = &t_step_in[0];
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == sizeof(sync_bk_begin_t));
    r.scope = SYNC_BK_PUT_DATA;
    r.value = 1;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 1);
    r.value = 256;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 256);
    r.value = 0;
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    r.value = 257;
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    r.value = 36;
    r.payload = NULL;
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    r.payload = &t_step_in[0];
    r.scope = SYNC_BK_PUT_END;
    CHECK(!fm1_ctrl_payload_size(&r, &size)); /* PUT_END 不带数据 */
    r.payload = NULL;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    r.scope = SYNC_BK_PUT_END + 1;
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    /* 旧 kind 一律无载荷 */
    r.kind = SYNC_REQ_SET;
    r.payload = &t_step_in[0];
    CHECK(!fm1_ctrl_payload_size(&r, &size));
    r.payload = NULL;
    CHECK(fm1_ctrl_payload_size(&r, &size) && size == 0);
    /* 257 字节的 BK data 进不了组；256 的可以 */
    CHECK(!enq(bk_data_w(1, 0, 257)));   /* 257 字节进不了队列：直接 enqueue 与整组都拒 */
    CHECK(!enq_p(bk_data_w(1, 0, 257)));
    CHECK(enq_p(bk_data_w(1, 0, 256)));
    CHECK(FREE_BLOCKS() == 3);
    fm1_ctrl_flush();
    CHECK(FREE_BLOCKS() == 4);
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

/* LIVE op 9（chain，5D-1b Task 5）的长参数表：载荷 = 全部参数、value = 个数（1..15）、id = 0。入队拷进块池
 * （源随后被改写不影响队列里的副本）、离队归还；id ≠ 0 或个数越界 ⇒ 字段不合法、整组不入队 */
static void test_live_op_long_args_payload(void)
{
    static uint8_t args[9] = {3, 0, 2, 1};
    const sync_req_t *r;
    sync_req_t q = {.kind = SYNC_REQ_LIVE_OP, .scope = 9, .id = 0, .value = 4, .flags = SYNC_REQ_NO_RETRY,
                    .payload = args};
    size_t size = 0;

    setup_pool(CAP, 2, 2);
    CHECK(fm1_ctrl_payload_size(&q, &size) && size == 4);
    CHECK(enq_p(q));
    CHECK(FREE_BLOCKS() == 1);
    args[1] = 3;
    r = fm1_ctrl_peek();
    CHECK(r != NULL && r->payload != NULL && r->payload != args);
    CHECK(r != NULL && memcmp(r->payload, "\x03\x00\x02\x01", 4) == 0);
    fm1_ctrl_ack();
    CHECK(FREE_BLOCKS() == 2);

    q.id = 1;
    CHECK(!fm1_ctrl_payload_size(&q, &size));
    CHECK(!enq_p(q));
    q.id = 0;
    q.value = 0;
    CHECK(!fm1_ctrl_payload_size(&q, &size));
    q.value = 16;
    CHECK(!fm1_ctrl_payload_size(&q, &size));
    CHECK(!enq_p(q));
    q.value = 15;
    CHECK(fm1_ctrl_payload_size(&q, &size) && size == 15);
    CHECK(FREE_BLOCKS() == 2 && fm1_ctrl_queue_len() == 0);
}

/* ---- 5D-2 Task 2：SYNC_REQ_NOTE（原始 MIDI，fire-and-forget）-------------------------------------------------- */

static void test_note_fire_and_forget(void)
{
    fm1_ctrl_stats_t st;
    sync_req_t n = {.kind = SYNC_REQ_NOTE, .scope = 3, .id = 64, .value = 100, .flags = SYNC_REQ_NO_RETRY};

    n.arg[0] = 1;
    setup(CAP, 2);
    CHECK(enq(n));
    /* 无回复：工作线程取队头、发原始包、立刻 ack_result（成功回执不来自设备）*/
    const sync_req_t *h = fm1_ctrl_peek();
    CHECK(h != NULL && h->kind == SYNC_REQ_NOTE && h->scope == 3 && h->id == 64 && h->value == 100 &&
          h->arg[0] == 1 && h->flags == SYNC_REQ_NO_RETRY);
    fm1_ctrl_ack_result(&(fm1_result_t){.ok = true});
    CHECK(fm1_ctrl_queue_len() == 0 && fm1_ctrl_peek() == NULL);
    fm1_ctrl_stats(&st);
    CHECK(st.enqueued == 1 && st.sent == 1 && st.acked == 1 && st.retried == 0 && st.timed_out == 0);
    CHECK(st.note_dropped == 0);

    /* 队满丢新：计数 note_dropped（另计 dropped，与内核既有口径一致），队列不动 */
    setup(CAP, 2);
    for (unsigned i = 0; i < CAP; i++) CHECK(enq(SET(0, (unsigned)i, (int)i)));
    n.arg[0] = 0;
    n.value = 0;
    CHECK(!enq(n));
    fm1_ctrl_stats(&st);
    CHECK(st.dropped == 1 && st.note_dropped == 1 && fm1_ctrl_queue_len() == CAP);

    /* 断链清空：排队的音符随队列一起丢，计 dropped_on_disconnect（不是 note_dropped） */
    setup(CAP, 2);
    CHECK(enq(n));
    CHECK(fm1_ctrl_queue_len() == 1);
    fm1_ctrl_disconnect();
    CHECK(fm1_ctrl_peek() == NULL && fm1_ctrl_queue_len() == 0);
    fm1_ctrl_stats(&st);
    CHECK(st.dropped_on_disconnect == 1 && st.note_dropped == 0);

    /* 与 SET 不合并（保序类） */
    setup(CAP, 2);
    CHECK(enq(SET(0, 5, 10)));
    CHECK(enq(n));
    CHECK(fm1_ctrl_queue_len() == 2);
}

static void test_bk_request_timeouts(void)
{
    sync_req_t r = SET(0, 1, 2);
    CHECK(fm1_ctrl_request_timeout_ms(&r) == 500);
    r.kind = SYNC_REQ_BK;
    r.scope = SYNC_BK_LIST;
    CHECK(fm1_ctrl_request_timeout_ms(&r) == 5000);
    r.scope = SYNC_BK_GET;
    CHECK(fm1_ctrl_request_timeout_ms(&r) == 1500);
    r.scope = SYNC_BK_PUT_BEGIN;
    CHECK(fm1_ctrl_request_timeout_ms(&r) == 1500);
    r.scope = SYNC_BK_PUT_DATA;
    CHECK(fm1_ctrl_request_timeout_ms(&r) == 1500);
    r.scope = SYNC_BK_PUT_END;
    r.value = SYNC_BK_COMMIT;
    CHECK(fm1_ctrl_request_timeout_ms(&r) == 5000);
    r.value = SYNC_BK_ABORT;
    CHECK(fm1_ctrl_request_timeout_ms(&r) == 1500);

    /* Sloop Go：begin/data 只重试一次（GET 沿用默认两次，commit 由 NO_RETRY 保证零次）。 */
    setup_pool(CAP, 2, 4);
    sync_bk_begin_t begin = {.len = 88, .crc = 0x12345678};
    sync_req_t b = {.kind = SYNC_REQ_BK, .scope = SYNC_BK_PUT_BEGIN, .id = 1, .payload = &begin};
    CHECK(enq_p(b));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_queue_len() == 1);
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(fm1_ctrl_queue_len() == 0);
    fm1_ctrl_stats_t st;
    fm1_ctrl_stats(&st);
    CHECK(st.retried == 1 && st.dropped == 1 && st.timed_out == 2);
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
    run("payload_ordering_never_coalesces", test_payload_ordering_never_coalesces);
    run("payload_release_paths", test_payload_release_paths);
    run("pool_exhaustion_rejects_whole_group", test_pool_exhaustion_rejects_whole_group);
    run("set_still_coalesces_with_payload_kinds_around", test_set_still_coalesces_with_payload_kinds_around);
    run("result_order_matches_send_order", test_result_order_matches_send_order);
    run("payload_size_table", test_payload_size_table);
    run("live_op_long_args_payload", test_live_op_long_args_payload);
    run("note_fire_and_forget", test_note_fire_and_forget);
    run("bk_request_timeouts", test_bk_request_timeouts);
    printf("%s: %d passed, %d failed\n", g_failures ? "FM1 CTRL TEST FAILED" : "fm1_ctrl test", g_passed, g_failures);
    return g_failures ? 1 : 0;
}
