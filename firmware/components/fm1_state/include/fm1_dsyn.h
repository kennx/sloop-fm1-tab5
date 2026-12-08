/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * sloop-fm1-tab5 — COMPANION DSYN kit 缓存与 lane 脏集会话（5E-3 Task 13）
 *
 * 纯 C 状态机（host 可测，scripts/fm1-state-test.sh）：把 DSYN 页的编辑排成上游
 * editor_dsyn.c 的请求 —— 73 GET（载入 kit 缓存）/ 74 PUT（part 0..15 lane、16 head、
 * 17 整套工厂 kit）/ 75 STORE / 76 PLAY。一次只有一个 outstanding 请求；请求由工作壳
 * （fm1_state_task.c）经 fm1_session 发到 FM-1，本文件不发帧。
 *
 * 语义（规格 §7.2，对齐 Sloop Go）：
 *  - 拖动中 80 ms 防抖、按 lane 合并（同一 lane 的多次改动只发最后一份）；松手可
 *    fm1_dsyn_flush() 立即下发。多个 lane 按升序逐条发；head / factory 排在 lane 之后，
 *    STORE 排在所有待发编辑之后（先落最后一份编辑再存盘）。
 *  - 传输失败重试上限 2（共 3 次发送）；协议层 rc ≠ 0 不重试，rc 留给调用方（3 = 播放中
 *    的 STORE，页面据此显示 Stop the song first）。STORE 请求带 NO_RETRY：传输失败直接
 *    结束并置 0xFF。
 *  - 断链：在飞的请求结束并置 0xFF，清空全部待发编辑与缓存（设备副本不再可信）；空闲时
 *    保留上一次 rc（页面/诊断读它，重置会让一次失败被当成成功）。
 *  - 忙碌拒绝：STORE 在飞或已排队时，set/head/factory/store/play 一律 false；GET 在飞时
 *    不覆盖目标 kit。
 *
 * 数据所有权：lane 数据在会话内拷贝（22B）；调用方可在返回后立刻释放原缓冲。
 */
#ifndef FM1_DSYN_H
#define FM1_DSYN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "editor_proto.h"
#include "sloop_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_DSYN_KITS EDP_DSYN_KITS
#define FM1_DSYN_LANES EDP_DSYN_LANES
#define FM1_DSYN_SOUND_LEN EDP_DSYN_SOUND_LEN
#define FM1_DSYN_DEBOUNCE_MS 80u
#define FM1_DSYN_RETRY_MAX 2u
#define FM1_DSYN_RC_TRANSPORT 0xFFu /* 超时 / 链路错误 / 断链：没有设备侧 rc */

typedef enum {
    FM1_DSYN_IDLE = 0,
    FM1_DSYN_GET,
    FM1_DSYN_PUT,
    FM1_DSYN_STORE,
    FM1_DSYN_PLAY,
} fm1_dsyn_phase_t;

typedef enum {
    FM1_DSYN_REQ_GET = 0,
    FM1_DSYN_REQ_PUT,
    FM1_DSYN_REQ_STORE,
    FM1_DSYN_REQ_PLAY,
} fm1_dsyn_req_kind_t;

#define FM1_DSYN_REQ_NO_RETRY (1u << 0) /* STORE：传输失败不重发 */

typedef struct {
    uint8_t kind;      /* fm1_dsyn_req_kind_t */
    uint8_t kit;
    uint8_t part;      /* PUT：0..15 lane / 16 head / 17 factory */
    uint8_t lane;      /* PLAY */
    uint8_t velocity;  /* PLAY */
    uint8_t flags;     /* FM1_DSYN_REQ_* */
    const uint8_t *data; /* PUT：会话内副本（22 / 10 / 1 字节；只在下一次 request 前有效） */
    size_t len;
} fm1_dsyn_req_t;

typedef struct {
    fm1_dsyn_phase_t phase;
    bool awaiting;                   /* 已交出请求、等 result */
    bool unsaved;                    /* 最近一次成功 STORE 之后又有编辑（页面横幅） */
    uint8_t retries;
    uint8_t rc;                      /* 最近一次会话的结果；0 = 成功/进行中 */
    uint8_t cur_kind, cur_kit, cur_part;
    uint8_t cur_lane, cur_velocity;
    size_t cur_len;
    uint8_t cur_data[EDP_DSYN_SOUND_LEN]; /* PUT 的会话副本（最大 22B） */
    sloop_dsyn_kit_t cache[FM1_DSYN_KITS];
    bool get_req;
    uint8_t get_kit;
    uint16_t dirty[FM1_DSYN_KITS];   /* bit lane */
    uint8_t pending[FM1_DSYN_KITS][FM1_DSYN_LANES][EDP_DSYN_SOUND_LEN];
    bool head_req[FM1_DSYN_KITS];
    char head_name[FM1_DSYN_KITS][EDP_DSYN_NAME_MAX];
    uint8_t head_crush[FM1_DSYN_KITS], head_src[FM1_DSYN_KITS];
    bool factory_req[FM1_DSYN_KITS];
    uint8_t factory_src[FM1_DSYN_KITS];
    bool store_req;
    bool play_req;
    uint8_t play_kit, play_lane, play_velocity;
    bool due_set;
    uint32_t due_ms;
} fm1_dsyn_t;

void fm1_dsyn_init(fm1_dsyn_t *d);
/* 缓存读口：缓存有效才回 true（不触发读取；触发 GET 是 fm1_state_task_dsyn_copy 的事）。 */
bool fm1_dsyn_copy(const fm1_dsyn_t *d, uint8_t kit, sloop_dsyn_kit_t *out);
/* 登记一次 73 GET（未读 / 显式刷新）。kit 越界或 GET 已在飞 ⇒ false。 */
bool fm1_dsyn_get(fm1_dsyn_t *d, uint8_t kit);
/* 74 PUT part 0..15：按 lane 合并；返回 false = 越界 / STORE 在飞或已排队。 */
bool fm1_dsyn_set(fm1_dsyn_t *d, uint8_t kit, uint8_t lane, const uint8_t sound[22], uint32_t now_ms);
/* 74 PUT part 16：name 8 + crush + src。 */
bool fm1_dsyn_head(fm1_dsyn_t *d, uint8_t kit, const char name[8], uint8_t crush, uint8_t src, uint32_t now_ms);
/* 74 PUT part 17：整套来自一个工厂 kit（src 0..31）。 */
bool fm1_dsyn_factory(fm1_dsyn_t *d, uint8_t kit, uint8_t src, uint32_t now_ms);
/* 75 STORE：先下发全部待发编辑；返回 false = STORE 已在飞/已排队。 */
bool fm1_dsyn_store(fm1_dsyn_t *d, uint32_t now_ms);
/* 76 PLAY：试听（velocity 1..127）。STORE 在飞/已排队 ⇒ false。 */
bool fm1_dsyn_play(fm1_dsyn_t *d, uint8_t kit, uint8_t lane, uint8_t velocity);
/* 松手：待发编辑立刻到点（不等 80 ms 窗）。 */
void fm1_dsyn_flush(fm1_dsyn_t *d);
bool fm1_dsyn_busy(const fm1_dsyn_t *d);  /* 有请求在飞 / 等重发 */
uint8_t fm1_dsyn_rc(const fm1_dsyn_t *d);
/* 「上次成功 STORE 之后又有编辑」（页面横幅；失败/播放中被拒的 STORE 不清它）。 */
bool fm1_dsyn_unsaved(const fm1_dsyn_t *d);
/* 距下一次防抖到点的毫秒数；无待发编辑 ⇒ UINT32_MAX，立即有活 ⇒ 0（工作壳用它设唤醒）。 */
uint32_t fm1_dsyn_due_in(const fm1_dsyn_t *d, uint32_t now_ms);
/* 取下一条请求；IDLE 且无活 / 已有 outstanding / 防抖未到 ⇒ false。成功后 awaiting = true。 */
bool fm1_dsyn_request(fm1_dsyn_t *d, fm1_dsyn_req_t *out, uint32_t now_ms);
/* 回执：ok = 传输成功；reply 仅 GET 用（解析后的 73 回复）。req 与当前请求不符 ⇒ false。 */
bool fm1_dsyn_result(fm1_dsyn_t *d, const fm1_dsyn_req_t *req, bool ok, const edp_dsyn_get_t *reply,
                     uint8_t rc);
/* 在飞请求发送失败（超时 / 链路错误）：同 ok = false 的重试纪律。 */
void fm1_dsyn_request_failed(fm1_dsyn_t *d);
/* 链路断开：清空会话与缓存；在飞 ⇒ rc = 0xFF，空闲 ⇒ 保留上一次 rc。 */
void fm1_dsyn_link_down(fm1_dsyn_t *d);

#ifdef __cplusplus
}
#endif

#endif /* FM1_DSYN_H */
