/*
 * sloop-fm1-tab5 — FM-1 同步请求队列内核（5C-1 Task 1，ADR-014）
 *
 * 纯 C，不包含任何 RTOS/USB/IDF 头文件（host 可测，scripts/fm1-ctrl-test.sh）。把 Tab5 侧的编辑排成一
 * 条 FIFO 交给工作壳逐条发送；协议单在飞由 fm1_session 保证，本模块只管顺序、合并、重试与丢弃。
 *
 * 语义（spec docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md §3.2）：
 *  - FIFO 保序。工作壳 peek() 取队头 → 发送 → ack()/nack()。ack 弹出队头；nack（超时/回复不符）
 *    计一次超时：若该项未到重试上限且不带 NO_RETRY，留在队头等下一次 peek 重发；否则丢弃并继续。
 *  - 瞬时 SET 合并：入队的 SET 与**队尾待发项**同为 SET 且 scope+id 相同 ⇒ 只覆盖值（flags 取或），
 *    不占新槽。队尾已经发过（在飞或超时待重发）时不算待发项——新值必须排在其后。非 SET 或不同 key
 *    都不合并，所以队列里任意两项之间不存在「被合并掉的保序项」。
 *  - 队列满 ⇒ 丢弃**新**项并计数（丢最旧会让已排队的编辑出现空洞，不如让最新一次操作失配——
 *    Sloop Go 同此策略，并提示 Queue full）；合并不占槽，队满时仍可合并。
 *  - disconnect()：清空全部条目（含在飞项）并按条数计 dropped_on_disconnect，重试计数清零；之后到达
 *    的 ack/nack 没有在飞项可对应，一律忽略（无幽灵重试、不误伤重连后入队的新项）。重连不续发。
 *  - flush()：诊断清空（SYNC FLUSH）——丢掉全部条目（含在飞项）并按条数计 dropped；与 disconnect()
 *    的区别只在计到哪个计数器（操作员主动放弃 ≠ 链路断开）。
 *  - 计数口径：enqueued = 被接受的请求（含被合并的）；sent = 第一次交给工作壳的条数（重试不计）；
 *    retried = 重发次数；timed_out = nack 次数；dropped = 队满丢弃 + 重试耗尽丢弃 + flush 丢弃；
 *    queue_len_max = 环内条数（含在飞）的高水位。恒等式：enqueued - coalesced == acked +
 *    （dropped − 队满丢弃）+ dropped_on_disconnect + 环内条数。
 *
 * 并发：本模块**不加锁**。所有函数由调用方串行化（固件侧由任务壳的互斥量负责），不得在 ISR 中调用。
 * 队列存储由调用方提供（固件侧为 PSRAM 的静态数组，host 为任意内存）。
 */
#ifndef FM1_CTRL_H
#define FM1_CTRL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_CTRL_CAPACITY_DEFAULT 16384u
#define FM1_CTRL_RETRY_DEFAULT 2u

typedef enum {
    SYNC_REQ_SET = 0,
    SYNC_REQ_GET = 1,
    SYNC_REQ_TRACK_PARAM = 2,
    SYNC_REQ_TRACK = 3,
    SYNC_REQ_TRACK_MIX = 4,
    SYNC_REQ_PRESET = 5,
    SYNC_REQ_LIVE = 6,
} sync_req_kind_t;

enum {
    SYNC_REQ_NO_RETRY = 1u << 0, /* 超时直接丢弃、不重发（切换型请求） */
};

typedef struct {
    uint8_t kind;    /* sync_req_kind_t */
    uint8_t scope;   /* SET/GET：0 参数/1 全局；TRACK_*：轨号；LIVE：层号 */
    uint8_t id;      /* SET/GET/TRACK_PARAM：参数 id；TRACK_MIX：mute；LIVE：白键 */
    int16_t value;   /* SET/TRACK_PARAM：写值；TRACK_MIX：level；LIVE：按下 1/松开 0；GET 忽略 */
    uint8_t flags;   /* SYNC_REQ_NO_RETRY */
} sync_req_t;

typedef struct {
    uint32_t enqueued;
    uint32_t coalesced;
    uint32_t sent;
    uint32_t acked;
    uint32_t timed_out;
    uint32_t retried;
    uint32_t dropped;
    uint32_t dropped_on_disconnect;
    uint32_t queue_len_max;
} fm1_ctrl_stats_t;

typedef struct {
    sync_req_t *slots;   /* capacity 条，init 后归本模块使用 */
    size_t capacity;     /* 0 ⇒ FM1_CTRL_CAPACITY_DEFAULT */
    uint8_t retry_limit; /* 每条请求的重试上限（默认 FM1_CTRL_RETRY_DEFAULT；0 = 不重试） */
} fm1_ctrl_cfg_t;

/* 绑定队列存储并把统计清零。cfg 为空或 slots 为空 ⇒ 返回 false 且**不改动**既有状态。 */
bool fm1_ctrl_init(const fm1_ctrl_cfg_t *cfg);
/* 入队（或合并进队尾）。返回 false = 被丢弃（队列满或未 init）。 */
bool fm1_ctrl_enqueue(const sync_req_t *req);
/* 取队头交给工作壳：空队列回 NULL；队头在飞中重复调用返回同一指针。返回的指针在下一次 ack/nack/
 * disconnect / flush / 重新 init 之前有效。 */
const sync_req_t *fm1_ctrl_peek(void);
/* 队头发送成功：弹出。没有在飞项时忽略。 */
void fm1_ctrl_ack(void);
/* 队头超时/回复不符：按重试上限与 NO_RETRY 决定重发或丢弃。没有在飞项时忽略。 */
void fm1_ctrl_nack(void);
/* 链路断开：清空并计数；之后的 ack/nack 忽略。 */
void fm1_ctrl_disconnect(void);
/* 诊断清空：丢掉全部条目（含在飞项）并计 dropped；返回丢掉的条数。之后的 ack/nack 忽略。 */
size_t fm1_ctrl_flush(void);
/* 当前环内条数（含在飞的那条）；未 init 为 0。 */
size_t fm1_ctrl_queue_len(void);
void fm1_ctrl_stats(fm1_ctrl_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif /* FM1_CTRL_H */
