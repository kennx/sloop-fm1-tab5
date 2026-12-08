/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * sloop-fm1-tab5 — COMPANION FM6 patch / 银行联动会话（5E-4 Task 18）
 *
 * 纯 C 状态机（host 可测，scripts/fm1-state-test.sh）：把 FM6 页的读写排成上游
 * editor_fm6.c 的请求 —— 68 GET / 69 PUT / 70 LIST / 71 ERASE。一次只有一个 outstanding
 * 请求；请求由工作壳（fm1_state_task.c）经 fm1_session 发到 FM-1，本文件不发帧。
 *
 * 边界（规格 §7.2 / ADR 5E §8 第 19 行）：线上是 128B **packed** 记录（全 7-bit，不 pack7），
 * 页面与 fm1_state 内部只见 155B live patch。两个方向的转换都走
 * `sloop_core_fm6_patch_{pack,unpack}`（唯一实现；本文件不复制布局）。
 *
 * 语义（对齐 Sloop Go 1.8.0 的 Fm6Editor）：
 *  - `send(track, patch, live=true)` = Live 模式：登记整份 patch，**最后一次编辑后** 150 ms
 *    下发一次；后续编辑重置窗口（拖动中合并，松手后一拍发出）。`live=false` = Store 模式
 *    的显式 Send：立即单发（不等防抖）。
 *  - 银行 PUT / ERASE 写 flash：带 NO_RETRY（超时后不重发同一条写，避免把一次超时当成
 *    两次写）；成功后自动登记一次 LIST（槽名/占用刷新）。track PUT 是 RAM 写，可重试。
 *  - 传输失败重试上限 2（共 3 次发送）；协议层 rc ≠ 0 不重试，rc 原样留给调用方
 *    （1 参数 / 2 flash 或备份还原占用 / 3 走带中）。空闲时保留上一次 rc（诊断读它）。
 *  - 断链：在飞的请求结束并置 0xFF，清空缓存与待发编辑；空闲时保留上一次 rc。
 *  - 忙碌拒绝：GET 已在飞/排队时不重复登记；银行 PUT / ERASE / LIST 已在飞或已排队时再
 *    请求回 false（track PUT 可覆盖待发的那一份——同一轨的编辑只保留最后一份）。
 *
 * 数据所有权：patch 在会话内拷贝（155B）；调用方可在返回后立刻释放原缓冲。
 */
#ifndef FM1_FM6_H
#define FM1_FM6_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "editor_proto.h"
#include "sloop_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_FM6_TRACKS EDP_FM6_TRACKS
#define FM1_FM6_BANKS EDP_FM6_BANK_SLOTS
#define FM1_FM6_PATCH_LEN SLOOP_FM6_PATCH_SIZE
#define FM1_FM6_DEBOUNCE_MS 150u /* Live：最后一次编辑后下发 */
#define FM1_FM6_RETRY_MAX 2u
#define FM1_FM6_RC_TRANSPORT 0xFFu /* 超时 / 链路错误 / 断链：没有设备侧 rc */

typedef enum {
    FM1_FM6_IDLE = 0,
    FM1_FM6_GET,
    FM1_FM6_PUT,
    FM1_FM6_LIST,
    FM1_FM6_ERASE,
} fm1_fm6_phase_t;

typedef enum {
    FM1_FM6_REQ_GET = 0,
    FM1_FM6_REQ_PUT,
    FM1_FM6_REQ_LIST,
    FM1_FM6_REQ_ERASE,
} fm1_fm6_req_kind_t;

#define FM1_FM6_REQ_NO_RETRY (1u << 0) /* 写 flash 的 PUT / ERASE：传输失败不重发 */

typedef struct {
    uint8_t kind;      /* fm1_fm6_req_kind_t */
    uint8_t target;    /* GET/PUT：0 轨 / 1 银行 / 2 工厂（只读） */
    uint8_t index;
    uint8_t flags;     /* FM1_FM6_REQ_* */
    const uint8_t *data; /* PUT：会话内 128B packed 副本（只在下一次 request 前有效） */
    size_t len;
} fm1_fm6_req_t;

typedef struct {
    fm1_fm6_phase_t phase;
    bool awaiting;                   /* 已交出请求、等 result */
    uint8_t retries;
    uint8_t rc;                      /* 最近一次会话的结果；0 = 成功/进行中 */
    uint8_t cur_kind, cur_target, cur_index, cur_flags;
    size_t cur_len;
    uint8_t cur_packed[EDP_FM6_PACKED];

    /* 缓存：每轨的 155B live patch、单槽银行 patch、槽列表 */
    bool track_valid[FM1_FM6_TRACKS];
    uint8_t track_patch[FM1_FM6_TRACKS][FM1_FM6_PATCH_LEN];
    bool bank_valid;
    uint8_t bank_index;
    uint8_t bank_patch[FM1_FM6_PATCH_LEN];
    bool list_valid;
    edp_fm6_list_t list;

    /* 工厂槽 F1..F8（5E-4 Task 19：Load into editor；68 GET target 2 的只读缓存）。 */
    bool factory_valid[EDP_FM6_FACTORY_SLOTS];
    uint8_t factory_patch[EDP_FM6_FACTORY_SLOTS][FM1_FM6_PATCH_LEN];

    /* 待发 */
    bool get_req;
    uint8_t get_target, get_index;
    bool track_put_req;
    uint8_t put_track;
    uint8_t put_patch[FM1_FM6_PATCH_LEN];
    bool bank_put_req;
    uint8_t bank_put_index;
    uint8_t bank_put_patch[FM1_FM6_PATCH_LEN];
    bool erase_req;
    uint8_t erase_index;
    bool list_req;
    bool due_set;
    uint32_t due_ms;
} fm1_fm6_t;

void fm1_fm6_init(fm1_fm6_t *d);

/* 缓存读口（不触发读取；触发 GET 由 fm1_state_task_fm6_copy 负责）。轨 / 银行越界或缓存无效 ⇒ false。 */
bool fm1_fm6_copy(const fm1_fm6_t *d, uint8_t track, uint8_t patch[FM1_FM6_PATCH_LEN]);
bool fm1_fm6_bank_copy(const fm1_fm6_t *d, uint8_t index, uint8_t patch[FM1_FM6_PATCH_LEN]);
bool fm1_fm6_factory_copy(const fm1_fm6_t *d, uint8_t index, uint8_t patch[FM1_FM6_PATCH_LEN]);
bool fm1_fm6_list_copy(const fm1_fm6_t *d, edp_fm6_list_t *out);

/* 登记一次 GET（target 0 轨 / 1 银行 / 2 工厂）。target/index 越界、已有 GET 在飞/排队 ⇒ false
 * （不同目标也不覆盖：避免每拍轮流读轨与银行时互相饿死）。 */
bool fm1_fm6_get(fm1_fm6_t *d, uint8_t target, uint8_t index);
/* Live / Store 发送（见文件头）。返回 false = 轨号越界 / patch 为空。 */
bool fm1_fm6_send(fm1_fm6_t *d, uint8_t track, const uint8_t patch[FM1_FM6_PATCH_LEN], bool live,
                  uint32_t now_ms);
/* 银行槽 PUT（128B 记录的来源是 patch 的 pack）。已在飞/已排队 ⇒ false。 */
bool fm1_fm6_bank_put(fm1_fm6_t *d, uint8_t index, const uint8_t patch[FM1_FM6_PATCH_LEN],
                      uint32_t now_ms);
/* 银行槽 ERASE。已在飞/已排队 ⇒ false。 */
bool fm1_fm6_bank_erase(fm1_fm6_t *d, uint8_t index);
/* 登记一次 LIST（刷新槽名/占用）。已在飞/已排队 ⇒ false。 */
bool fm1_fm6_list_request(fm1_fm6_t *d);

bool fm1_fm6_busy(const fm1_fm6_t *d);  /* 有请求在飞 / 等重发 */
uint8_t fm1_fm6_rc(const fm1_fm6_t *d);
/* 距下一次 Live 防抖到点的毫秒数；无待发 track PUT ⇒ UINT32_MAX，立即有活 ⇒ 0。 */
uint32_t fm1_fm6_due_in(const fm1_fm6_t *d, uint32_t now_ms);
/* 取下一条请求；phase != IDLE / 已有 outstanding / 防抖未到 ⇒ false。成功后 awaiting = true。 */
bool fm1_fm6_request(fm1_fm6_t *d, fm1_fm6_req_t *out, uint32_t now_ms);
/* 回执：ok = 传输成功；get / list 只在对应 kind 上使用（解析后的 68 / 70 回复）。req 与当前请求不符 ⇒ false。 */
bool fm1_fm6_result(fm1_fm6_t *d, const fm1_fm6_req_t *req, bool ok, const edp_fm6_get_t *get,
                    const edp_fm6_list_t *list, uint8_t rc);
/* 在飞请求发送失败（超时 / 链路错误）：同 ok = false 的重试纪律。 */
void fm1_fm6_request_failed(fm1_fm6_t *d);
/* 链路断开：清空会话与缓存；在飞 ⇒ rc = 0xFF，空闲 ⇒ 保留上一次 rc。 */
void fm1_fm6_link_down(fm1_fm6_t *d);

#ifdef __cplusplus
}
#endif

#endif /* FM1_FM6_H */
