/*
 * sloop-fm1-tab5 — fm1_ctrl 的载荷块池与载荷长度（5D-0 Task 3；请求字段按下表见 fm1_ctrl.h）
 *
 * 步写 / 鼓步写 / BK PUT 的数据放不进 sync_req_t 的几个字节，由任务壳在入队时拷进固定大小的块，条目离开队列时
 * 经 fm1_ctrl_init 的 payload_free 钩子归还。池本身纯 C、不加锁（调用方串行化，同 fm1_ctrl.c）；存储由调用方
 * 提供（固件：fm1_ctrl_task 的 PSRAM 静态数组）。
 */
#include <string.h>

#include "fm1_ctrl.h"

#define POOL_BLOCKS_MAX FM1_CTRL_PAYLOAD_BLOCKS

static uint8_t *s_blocks;
static size_t s_block_size;
static size_t s_nblocks;
static uint32_t s_used[(POOL_BLOCKS_MAX + 31u) / 32u]; /* 占用位图 */

static bool bit(size_t i) { return (s_used[i >> 5] >> (i & 31u)) & 1u; }

bool fm1_ctrl_payload_init(const fm1_ctrl_pool_cfg_t *cfg)
{
    if (cfg == NULL || cfg->blocks == NULL || cfg->block_size == 0 || cfg->count == 0 ||
        cfg->count > POOL_BLOCKS_MAX) {
        return false;
    }
    s_blocks = cfg->blocks;
    s_block_size = cfg->block_size;
    s_nblocks = cfg->count;
    memset(s_used, 0, sizeof s_used);
    return true;
}

/* p 是哪个块的首地址；不是池里的块 ⇒ SIZE_MAX */
static size_t block_index(const void *p)
{
    size_t at = (size_t)((const uint8_t *)p - s_blocks);

    if (p < (const void *)s_blocks || at % s_block_size != 0 || at / s_block_size >= s_nblocks) return (size_t)-1;
    return at / s_block_size;
}

void *fm1_ctrl_payload_alloc(size_t size)
{
    if (size == 0 || size > s_block_size) return NULL;
    for (size_t i = 0; i < s_nblocks; i++) {
        if (!bit(i)) {
            s_used[i >> 5] |= 1u << (i & 31u);
            return s_blocks + i * s_block_size;
        }
    }
    return NULL;
}

void fm1_ctrl_payload_free(void *block)
{
    size_t i = block_index(block);

    if (i != (size_t)-1) s_used[i >> 5] &= ~(1u << (i & 31u));
}

size_t fm1_ctrl_payload_free_count(void)
{
    size_t n = 0;

    for (size_t i = 0; i < s_nblocks; i++) {
        if (!bit(i)) n++;
    }
    return n;
}

bool fm1_ctrl_payload_size(const sync_req_t *req, size_t *size)
{
    size_t n = 0;
    bool ok = true;

    if (req == NULL || size == NULL) return false;
    switch (req->kind) {
    case SYNC_REQ_STEP:
        if (req->flags & SYNC_REQ_WRITE) n = sizeof(edp_step_t);
        break;
    case SYNC_REQ_DRUM_STEP:
        if (req->flags & SYNC_REQ_WRITE) n = sizeof(edp_drum_step_t);
        break;
    case SYNC_REQ_BK:
        if (req->scope == SYNC_BK_PUT_BEGIN) {
            n = sizeof(sync_bk_begin_t);
        } else if (req->scope == SYNC_BK_PUT_DATA) {
            ok = req->value >= 1 && req->value <= EDP_BK_CHUNK_MAX;
            if (ok) n = (size_t)req->value;
        } else {
            ok = req->scope <= SYNC_BK_PUT_END;
        }
        break;
    case SYNC_REQ_LIVE_OP:
        if (req->payload != NULL) { /* 长参数表（LIVE op 9 的 chain：n + n × section，最多 9 个）：载荷 = 全部参数 */
            ok = req->id == 0 && req->value >= 1 && req->value <= 15;
            if (ok) n = (size_t)req->value;
        } else {
            ok = req->id <= 3; /* 多出的参数放不进 arg[3] */
        }
        break;
    default:
        break;
    }
    /* 要载荷的必须带、不要载荷的不能带：指针由内核原样存进队列，乱指的载荷没人归还 */
    if (n != 0 && req->payload == NULL) ok = false;
    if (n == 0 && req->payload != NULL) ok = false;
    if (ok) *size = n;
    return ok;
}
