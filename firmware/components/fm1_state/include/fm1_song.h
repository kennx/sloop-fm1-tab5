/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef FM1_SONG_H
#define FM1_SONG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fm1_ctrl.h"
#include "sloop_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_SONG_SETTINGS_ID 1u
#define FM1_SONG_SETTINGS_LEN 88u
#define FM1_SONG_SETTINGS_LEN_V22 84u
#define FM1_SONG_RC_TRANSPORT 0xFFu
#define FM1_SONG_RC_CANCELLED 0xFEu /* 模式切换丢弃了尚未提交的写 */

typedef enum {
    FM1_SONG_IDLE = 0,
    FM1_SONG_LIST,
    FM1_SONG_GET,
    FM1_SONG_PUT_BEGIN,
    FM1_SONG_PUT_DATA,
    FM1_SONG_PUT_COMMIT,
    FM1_SONG_PUT_ABORT,
} fm1_song_phase_t;

typedef struct {
    fm1_song_phase_t phase;
    bool writing;
    bool awaiting;
    bool reread;
    bool begun;
    bool valid;
    uint8_t rc;
    uint32_t len;
    uint32_t off;
    uint32_t crc; /* BK_LIST 给出的对象 CRC；GET 读完先核对再解码/读-改-写 */
    sloop_song_config_t config;
    sloop_song_config_t pending;
    uint8_t object[FM1_SONG_SETTINGS_LEN];
    sync_bk_begin_t begin;
} fm1_song_t;

/* 回执匹配不变量：fm1_song_result 只按 phase+scope（PUT_END 再按 COMMIT/ABORT）认领回复，
 * 不核对请求序号。今天安全的前提是**只有本文件的工作流会把 SYNC_REQ_BK 放进 fm1_ctrl 队列**；
 * console 的 `FM1 BKGET` 走自己的 LIST/GET、不入队。若将来把 BKGET 或别的 BK 读取路由到
 * fm1_ctrl，回复会按 scope 被这里误认领（偏移/长度不符 ⇒ 假 fail(2) 或错误 abort）——必须先
 * 改成带回执身份/序号，或让另一路使用独立队列。
 *
 * busy = 会话未回 IDLE（读刷新与写都算），因为 start_write 在刷新期间也会拒绝；页面据此在
 * 刷新窗口里也显示 SONG BUSY，而不是把 SEND 变成一次泛化的 edit_rejected。
 * fm1_song_cancel 只丢弃尚未提交的写（reread/commit 已在飞时让它完成：已发出的 commit 无法撤回）。 */
uint32_t fm1_song_crc32(const uint8_t *data, size_t len);
bool fm1_song_config_valid(const sloop_song_config_t *cfg);
bool fm1_song_decode(const uint8_t *data, size_t len, sloop_song_config_t *out);
bool fm1_song_encode(uint8_t *data, size_t len, const sloop_song_config_t *cfg);

void fm1_song_init(fm1_song_t *song);
bool fm1_song_start_refresh(fm1_song_t *song);
bool fm1_song_start_write(fm1_song_t *song, const sloop_song_config_t *cfg);
bool fm1_song_busy(const fm1_song_t *song);
void fm1_song_cancel(fm1_song_t *song);
void fm1_song_link_down(fm1_song_t *song);
bool fm1_song_request(fm1_song_t *song, sync_req_t *out);
void fm1_song_request_failed(fm1_song_t *song);
bool fm1_song_result(fm1_song_t *song, const sync_req_t *req, const fm1_result_t *res);

#ifdef __cplusplus
}
#endif

#endif
