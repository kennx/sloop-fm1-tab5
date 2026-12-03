/*
 * sloop-fm1-tab5 — FM-1 事务层：一问一答、保活与自动协商
 *
 * 协议规则（上游 firmware/src/editor.c）：同一时刻只有一个请求在飞，回复的 cmd 与请求相同；
 * 23/24/26/32 是设备主动推送、永远不是回复；设备在上一个请求 3s 后停止推送，所以链路在时
 * 每 1000ms 发一次 PING。帧编解码在 editor_proto，USB-MIDI 收发在 usb_fm1。
 * 协商（INFO → WATCH）失败时的重试间隔从 1000ms 起逐次翻倍、上限 30000ms，协商成功或链路变化即复位。
 */
#ifndef FM1_SESSION_H
#define FM1_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "editor_proto.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;                /* 最近一次 INFO 成功 */
    char version[25];
    uint8_t nengines, p_count, g_count, nstep, pe0, ntrk, proto;
    char engines[16][9];
} fm1_info_t;
typedef struct {
    bool watch_on; uint8_t watch_val;
    uint32_t pings, timeouts, stray;
    uint32_t total, changed, reload, step_changed, track_changed;
    bool has_last; uint8_t last_cmd, last_a0, last_a1; int16_t last_v;
} fm1_session_stats_t;

esp_err_t fm1_session_start(void);        /* 建 fm1_session 任务（栈 4096，PSRAM，优先级 4）*/
esp_err_t fm1_session_info(fm1_info_t *out, TickType_t timeout);              /* 发 INFO 并更新缓存 */
esp_err_t fm1_session_get(uint8_t scope, uint8_t id, int16_t *value, TickType_t timeout);
esp_err_t fm1_session_set(uint8_t scope, uint8_t id, int16_t value, int16_t *clamped, TickType_t timeout);
esp_err_t fm1_session_watch(uint8_t on, uint8_t *replied, TickType_t timeout);
esp_err_t fm1_session_ping(uint32_t *roundtrip_us, TickType_t timeout);
void fm1_session_stats(fm1_session_stats_t *out);
void fm1_session_stats_reset(void);
/* 无链路 ESP_ERR_INVALID_STATE；超时 ESP_ERR_TIMEOUT；回复 cmd 不符按 stray 计后继续等到超时。 */

/* 快照类请求（5C-2 设备快照）：同一把请求互斥、同一套超时（timeout 覆盖等锁 + 发送 + 等回复）。
 * - dump：DUMP（选中轨 engine/preset + P_COUNT 参数 + G_COUNT 全局），维数取 INFO 缓存；INFO 无效回
 *   ESP_ERR_INVALID_STATE。
 * - track_dump：TRACK_DUMP；track_mix_get：TRACK_MIX 读（只发 track，不发 level/mute——不写 FM-1）。
 * - live_status：LIVE op 0，只读状态。
 * 失败：ESP_ERR_INVALID_ARG（空出参 / track ≥ NTRK）、无链路 INVALID_STATE、超时 TIMEOUT、回复内容不符
 * （解析失败、回显的 track / op 不对）ESP_ERR_INVALID_RESPONSE；成功前 *out 不动。 */
esp_err_t fm1_session_dump(edp_dump_t *out, TickType_t timeout);
esp_err_t fm1_session_track_dump(uint8_t track, edp_track_dump_t *out, TickType_t timeout);
esp_err_t fm1_session_track_mix_get(uint8_t track, edp_track_mix_t *out, TickType_t timeout);
esp_err_t fm1_session_live_status(edp_live_t *out, TickType_t timeout);

/* 编辑请求（5C-3）：与 GET/SET 共用请求互斥、总超时和回复 cmd 检查；回复里的 track/id/engine/
 * preset/op 再逐项核对，不符回 ESP_ERR_INVALID_RESPONSE。PRESET 的回复是设备实际应用的下标（请求 ≥ 该引擎
 * 预置数时回绕，ui.c:644），故只核对引擎回显与 preset 不大于请求值。TRACK_MIX/PRESET/LIVE 的回复值经解析后
 * 放到 *out（只用于发送侧核对，不直接写快照）；成功前 *out 不动。 */
esp_err_t fm1_session_track_param(uint8_t track, uint8_t id, int16_t value, int16_t *clamped, TickType_t timeout);
esp_err_t fm1_session_track(uint8_t track, uint8_t *selected, TickType_t timeout);
esp_err_t fm1_session_track_mix_set(uint8_t track, int16_t level, uint8_t mute, edp_track_mix_t *out,
                                    TickType_t timeout);
esp_err_t fm1_session_preset(uint8_t engine, uint8_t preset, uint8_t *replied_engine,
                             uint8_t *replied_preset, TickType_t timeout);
esp_err_t fm1_session_live_key(uint8_t layer, uint8_t key, uint8_t down, edp_live_t *out, TickType_t timeout);
/* push 订阅者：每条解析成功的 push（计入 s_stats 的那些）在 fm1_cli 任务上下文回调一次，带解码后的
 * 参数；回调里不得阻塞、不得发请求。NULL 取消。 */
typedef void (*fm1_session_push_cb_t)(const edp_push_t *push, void *user);
void fm1_session_set_push_cb(fm1_session_push_cb_t cb, void *user);

/* 以下三条是 brief 接口块之外的接线面：main.c 把两个回调交给 usb_fm1_start()，console 的
 * FM1 STATUS 只读缓存、不发帧。回复内容不符（INFO 解析失败、GET/SET 回显的 scope/id 不对）
 * 回 ESP_ERR_INVALID_RESPONSE；会话任务没建起来回 ESP_ERR_NOT_ALLOWED。 */
void fm1_session_info_cached(fm1_info_t *out);
void fm1_session_on_frame(const uint8_t *frame, size_t len, void *user);   /* fm1_cli 任务上下文，不阻塞 */
void fm1_session_on_link(bool present, void *user);                        /* 同上 */
/* 版本政策（spec §6 5A）：版本串不以 "FELUCCA SLOOP 2.8" 开头或 proto != 12 ⇒ true（需升级 FM-1 固件）。
 * 纯函数；INFO 无效时调用方不置位。协商读到需要升级的版本时每段链路打一条 WARNING。 */
bool fm1_session_need_upgrade(const char *version, uint8_t proto);

#ifdef __cplusplus
}
#endif

#endif /* FM1_SESSION_H */
