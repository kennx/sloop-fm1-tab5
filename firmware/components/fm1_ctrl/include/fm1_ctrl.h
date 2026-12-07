/*
 * sloop-fm1-tab5 — FM-1 同步请求队列内核（5C-1 Task 1，ADR-014；5D-0 Task 3 扩载荷、回执与整组入队）
 *
 * 纯 C，不包含任何 RTOS/USB/IDF 头文件（host 可测，scripts/fm1-ctrl-test.sh；只依赖同样纯 C 的 editor_proto
 * 的类型）。把 Tab5 侧的编辑排成一条 FIFO 交给工作壳逐条发送；协议单在飞由 fm1_session 保证，本模块只管
 * 顺序、合并、重试、丢弃、载荷块的归属与回执。
 *
 * 语义（spec docs/superpowers/specs/2026-12-03-phase5c-sync-dual-mode-design.md §3.2）：
 *  - FIFO 保序。工作壳 peek() 取队头 → 发送 → ack()/nack()。ack 弹出队头；nack（超时/回复不符）
 *    计一次超时：若该项未到重试上限且不带 NO_RETRY，留在队头等下一次 peek 重发；否则丢弃并继续。
 *    BK PUT begin/data 镜像 Sloop Go，只重试一次；其余请求用 cfg.retry_limit。
 *  - 瞬时 SET 合并：入队的 SET 与**队尾待发项**同为 SET 且 scope+id 相同 ⇒ 只覆盖值（flags 取或），
 *    不占新槽。队尾已经发过（在飞或超时待重发）时不算待发项——新值必须排在其后。非 SET 或不同 key
 *    都不合并，所以队列里任意两项之间不存在「被合并掉的保序项」。
 *  - 队列满 ⇒ 丢弃**新**项并计数（丢最旧会让已排队的编辑出现空洞，不如让最新一次操作失配——
 *    Sloop Go 同此策略，并提示 Queue full）；合并不占槽，队满时仍可合并。
 *  - disconnect()：清空全部条目（含在飞项）并按条数计 dropped_on_disconnect，重试计数清零；之后到达
 *    的 ack/nack 没有在飞项可对应，一律忽略（无幽灵重试、不误伤重连后入队的新项）。重连不续发。
 *  - flush()：诊断清空（SYNC FLUSH）——丢掉全部条目（含在飞项）并按条数计 dropped；与 disconnect()
 *    的区别只在计到哪个计数器（操作员主动放弃 ≠ 链路断开）。
 *  - 保序类（5D-0：STEP / DRUM_STEP / MICRO / FILL / LOCK / LIVE_OP / BK；5D-2：NOTE）一律不合并——同一步
 *    连写两次也各占一条；
 *    合并仍然只发生在 SET 与队尾待发的同 key SET 之间。
 *  - 回执（5D-0）：工作壳对发送成功的队头调 ack_result(res)，内核在弹出前回调 result_cb(req, res)；重试耗尽 /
 *    断连 / flush 丢掉的条目各回调一次 ok = false 的回执。于是**进过队列的每条请求恰好一次回执**，被合并掉的
 *    SET 例外（它们从没进过队列：旧值若也回执，DI-80 回灌会把被覆盖的值写回快照）；队满被拒的请求没进过队列、
 *    由 enqueue 的返回值当场告知，不回执。回调在调用 ack/nack/disconnect/flush 的任务上下文里同步执行
 *    （固件 = 工作壳任务，且持任务互斥量）：不得阻塞、不得再调本模块的入队 / ack / nack；req 与 res 只在回调
 *    期间有效，**回调不得保留 req->payload**（回调一返回块就归还池、可被下一条入队复用；要留数据就拷走）。
 *  - 载荷（5D-0）：步写 / BK 的数据经 payload 指针挂在一个块上。内核不解释载荷，只在条目离开队列时
 *    （ack / 重试耗尽 / 断连 / flush）把它交给 init 时的 payload_free 钩子；ack_result 的回执先于归还，回调里
 *    还读得到 req->payload（只读、不保留）。队满被拒的那条没进队列，载荷仍归调用方。块池与整组入队见文末。
 *    peek() 返回的指针与它的 payload 同理：只在下一次 ack/nack/disconnect/flush 之前有效——发送要跨越这段
 *    时间的调用方（固件的工作壳）须在取队头的同一把锁内把载荷拷走。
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

#include "editor_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_CTRL_CAPACITY_DEFAULT 16384u
#define FM1_CTRL_RETRY_DEFAULT 2u
#define FM1_CTRL_PAYLOAD_BLOCK_SIZE EDP_BK_CHUNK_MAX /* 载荷块大小：BK data 一块的上限，也放得下 edp_step_t / edp_lock_t */
#define FM1_CTRL_PAYLOAD_BLOCKS 256u                 /* 载荷块数 = 四轨 × NSTEP（固件：PSRAM 64 KB）——SEND ALL 把每条轨的 64 步
                                                        * 各成一组同时入队，池须装得下全部轨（原 64 块只够一组：SEND ALL 的第二组必被整组拒） */

typedef enum {
    SYNC_REQ_SET = 0,
    SYNC_REQ_GET = 1,
    SYNC_REQ_TRACK_PARAM = 2,
    SYNC_REQ_TRACK = 3,
    SYNC_REQ_TRACK_MIX = 4,
    SYNC_REQ_PRESET = 5,
    SYNC_REQ_LIVE = 6,
    /* 5D-0 保序类：字段见下表 */
    SYNC_REQ_STEP = 7,
    SYNC_REQ_DRUM_STEP = 8,
    SYNC_REQ_MICRO = 9,
    SYNC_REQ_FILL = 10,
    SYNC_REQ_LOCK = 11,
    SYNC_REQ_LIVE_OP = 12,
    SYNC_REQ_BK = 13,
    /* 5D-2：原始 USB-MIDI 音符（演奏 / 录音录入）。无回复、工作壳发完即完成 */
    SYNC_REQ_NOTE = 14,
} sync_req_kind_t;

enum {
    SYNC_REQ_NO_RETRY = 1u << 0, /* 超时直接丢弃、不重发（切换型请求） */
    SYNC_REQ_WRITE = 1u << 1,    /* STEP/DRUM_STEP/MICRO/FILL/LOCK：写（缺省读） */
};

/* BK 的阶段（scope）与 PUT_END 的动作（value；同上游 BK_PUT 的 op 字节） */
enum { SYNC_BK_LIST = 0, SYNC_BK_GET, SYNC_BK_PUT_BEGIN, SYNC_BK_PUT_DATA, SYNC_BK_PUT_END };
enum { SYNC_BK_COMMIT = 2, SYNC_BK_ABORT = 3 };

typedef struct { uint32_t len, crc; } sync_bk_begin_t; /* SYNC_BK_PUT_BEGIN 的 payload */

/*
 * 字段表（「—」= 忽略）：
 *   kind       scope          id            value                                   arg                     payload
 *   SET/GET    0 参数/1 全局   参数 id        SET：写值                                 —                      —
 *   TRACK_PARAM 轨号           参数 id        写值                                     —                      —
 *   TRACK      轨号            —             —                                        —                      —
 *   TRACK_MIX  轨号            mute          level                                    —                      —
 *   PRESET     引擎            预置           —                                        —                      —
 *   LIVE       层号            白键           按下 1 / 松开 0                           —                      —
 *   STEP       轨号            步号 idx       —                                        —                      写：edp_step_t（idx 字段不用）
 *   DRUM_STEP  —               步号 idx       —                                        —                      写：edp_drum_step_t（idx 字段不用）
 *   MICRO      轨号            步号           写：nudge                                —                      —
 *   FILL       轨号            步号           写：cond                                  —                      —
 *   LOCK       轨号            写：步号        写：v14                                  [0] 写：param           —
 *                                                                        [1] 写：has_value（0 = 删锁）
 *   LIVE_OP    op              参数个数 0..3   —                                        [0..n-1] 参数           —
 *              （长参数表：id = 0、value = 参数个数 1..15、载荷 = 全部参数——LIVE op 9 的 chain，5D-1b Task 5）
 *   BK         阶段 SYNC_BK_*  对象号          GET：字节数 1..256                        [0..2] 偏移（7 位、LSB 先）  PUT_BEGIN：sync_bk_begin_t
 *                                            PUT_DATA：数据字节数 1..256                                      PUT_DATA：数据
 *                                            PUT_END：SYNC_BK_COMMIT / SYNC_BK_ABORT
 *   NOTE       通道 1..16      音高 0..127     力度 0..127                              [0] 1 note-on / 0 note-off  —
 *              （5D-2：合成 1/2/3、鼓 10；NO_RETRY、无回复——工作壳发原始 USB-MIDI 包后立即完成；
 *              队满丢新并计 note_dropped，断链清空）
 */
typedef struct {
    uint8_t kind;        /* sync_req_kind_t */
    uint8_t scope;
    uint8_t id;
    int16_t value;
    uint8_t flags;       /* SYNC_REQ_NO_RETRY | SYNC_REQ_WRITE */
    uint8_t arg[3];
    const void *payload; /* 载荷块；内核不解释，只负责归还。调用方入队时指向自己的数据，入队后指向块池 */
} sync_req_t;

/* 回执失败的原因 */
enum { FM1_RES_ERR_TIMEOUT = 1, FM1_RES_ERR_DISCONNECT = 2, FM1_RES_ERR_FLUSHED = 3 };
typedef struct {
    bool ok;
    uint8_t err;       /* ok = false：fm1_res_err_t；ok = true 时 0 */
    int16_t value;     /* SET/GET/TRACK_PARAM：设备钳位后的回显；TRACK_MIX：level；MICRO/FILL：单步钳位回显 */
    uint8_t byte;      /* TRACK：选中轨；PRESET：设备应用的预置（引擎 = scope）；LOCK_SET 与 BK 各段：协议层 rc */
    union {            /* 按 kind 取用；ok = false 或该 kind 没有对应成员时无定义 */
        edp_step_t step;        /* STEP：读到的 / 写后读回的步 */
        edp_drum_step_t drum;   /* DRUM_STEP */
        edp_micro_t micro;      /* MICRO_GET：整轨 64 字节 */
        edp_fill_t fill;        /* FILL_GET：16 字节位图 */
        edp_lock_t lock;        /* LOCK_GET：整张锁表；LOCK_SET：rc / has / val */
        edp_live_t live;        /* LIVE / LIVE_OP：回复里的整份状态 */
        edp_track_mix_t mix;    /* TRACK_MIX */
        edp_bk_t bk;            /* BK：LIST / GET 的数据块 / PUT 的 op, id, rc */
    } u;
} fm1_result_t;

typedef void (*fm1_result_cb_t)(const sync_req_t *req, const fm1_result_t *res, void *user);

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
    uint32_t note_dropped;   /* 5D-2：SYNC_REQ_NOTE 因队满被丢的条数（演奏事件，可丢；也计入 dropped） */
} fm1_ctrl_stats_t;

typedef struct {
    sync_req_t *slots;   /* capacity 条，init 后归本模块使用 */
    size_t capacity;     /* 0 ⇒ FM1_CTRL_CAPACITY_DEFAULT */
    uint8_t retry_limit; /* 每条请求的重试上限（默认 FM1_CTRL_RETRY_DEFAULT；0 = 不重试） */
    void (*payload_free)(void *payload); /* 可空：条目离开队列时归还载荷块 */
} fm1_ctrl_cfg_t;

/* 绑定队列存储并把统计清零。cfg 为空或 slots 为空 ⇒ 返回 false 且**不改动**既有状态。 */
bool fm1_ctrl_init(const fm1_ctrl_cfg_t *cfg);
/* 入队（或合并进队尾）。返回 false = 未 init、队列满（计 dropped）或载荷与 kind 不配（fm1_ctrl_payload_size 为 false，
 * 不计 dropped）：那条没进队列，它的载荷仍归调用方、没有回执。本函数**不**把载荷拷进块池——payload 指向什么就存什么
 * （内核只在条目离队时把它交给 payload_free）；带载荷的请求走 fm1_ctrl_enqueue_group。 */
bool fm1_ctrl_enqueue(const sync_req_t *req);
/* 取队头交给工作壳：空队列回 NULL；队头在飞中重复调用返回同一指针。返回的指针在下一次 ack/nack/
 * disconnect / flush / 重新 init 之前有效。 */
const sync_req_t *fm1_ctrl_peek(void);
/* 队头发送成功：弹出。没有在飞项时忽略。不产生回执。**固件里没有调用方**（工作壳只用 ack_result；经它弹出的条目
 * 上层永远收不到回执——DI-80 的快照会停在乐观值），保留只因为 host 单测拿它当「不带回执的弹出」用
 * （合并 / 重试 / 断连 / 模型对照各例，以及「被 ack() 弹出的条目不回调」这条本身）。 */
void fm1_ctrl_ack(void);
/* 队头发送成功并带回执：先回调 result_cb（req 仍指向队头、载荷未归还），再归还载荷、弹出。res 为空或没有
 * 在飞项时忽略。 */
void fm1_ctrl_ack_result(const fm1_result_t *res);
/* 登记回执回调（NULL 取消）。须在工作壳开始发送之前登记：内核不加锁，指针的读写不由任何互斥量排序。 */
void fm1_ctrl_set_result_cb(fm1_result_cb_t cb, void *user);
/* 队头超时/回复不符：按重试上限与 NO_RETRY 决定重发或丢弃。没有在飞项时忽略。 */
void fm1_ctrl_nack(void);
/* 链路断开：清空并计数；之后的 ack/nack 忽略。 */
void fm1_ctrl_disconnect(void);
/* 诊断清空：丢掉全部条目（含在飞项）并计 dropped；返回丢掉的条数。之后的 ack/nack 忽略。 */
size_t fm1_ctrl_flush(void);
/* 当前环内条数（含在飞的那条）；未 init 为 0。 */
size_t fm1_ctrl_queue_len(void);
void fm1_ctrl_stats(fm1_ctrl_stats_t *out);
/* 工作壳的单请求预算（毫秒）。BK 镜像 Sloop Go：LIST/commit 5 s，GET/begin/data/abort 1.5 s。 */
uint32_t fm1_ctrl_request_timeout_ms(const sync_req_t *req);

/* ---- 载荷块池（fm1_ctrl_payload.c）与整组入队 ------------------------------------------------------------------------------ */
typedef struct {
    void *blocks;      /* count 个、每个 block_size 字节、至少 4 字节对齐的存储（固件：PSRAM） */
    size_t block_size;
    size_t count;      /* 块数，≤ FM1_CTRL_PAYLOAD_BLOCKS */
} fm1_ctrl_pool_cfg_t;
/* 绑定池存储并清空占用位图。cfg 非法 ⇒ false 且既有池不动。 */
bool fm1_ctrl_payload_init(const fm1_ctrl_pool_cfg_t *cfg);
/* 该请求的载荷字节数（按 kind / flags / 阶段），0 = 无载荷。请求字段不合法（写缺载荷、读带载荷、BK 长度或
 * 阶段越界、LIVE_OP 参数超过 3 个）⇒ false 且 *size 不动。 */
bool fm1_ctrl_payload_size(const sync_req_t *req, size_t *size);
void *fm1_ctrl_payload_alloc(size_t size);   /* 池满或放不下 ⇒ NULL */
void fm1_ctrl_payload_free(void *block);     /* 不是池里的块 ⇒ 无操作 */
size_t fm1_ctrl_payload_free_count(void);
/* 整组入队：预检容量（按不合并的最坏情况：queue_len + n ≤ 容量）、每条的字段与池余量，任一不足 ⇒ false、
 * 什么都不入队、不占块、不计 dropped；全部通过 ⇒ 为带载荷的请求各领一块、拷入数据，再逐条入队（SET 照常
 * 合并）。调用方的 reqs[] 不被改写。未 init ⇒ false。 */
bool fm1_ctrl_enqueue_group(const sync_req_t *reqs, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* FM1_CTRL_H */
