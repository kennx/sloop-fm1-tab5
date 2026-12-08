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
 * 失败（以下各请求类同）：ESP_ERR_INVALID_ARG（空出参 / track ≥ NTRK）、无链路 INVALID_STATE、超时 TIMEOUT、回复内容不符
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

/* 步 / 锁 / 微调 / 填充 / 通用 LIVE / 备份（5D-0 Task 2）：与上面的编辑请求同一把请求互斥、同一套超时，回复的
 * cmd 由事务层核对，回复里回显的 track / idx / step / op / 对象号 / 偏移再逐项核对，不符回 ESP_ERR_INVALID_RESPONSE；
 * 成功前各出参不动。track ≥ NTRK、下标 > 127、空出参 ⇒ ESP_ERR_INVALID_ARG；越界的 step / idx 设备不回复 ⇒ TIMEOUT
 * （下标上限 NSTEP 由调用方按 INFO 掌握）。写请求的值一律带读回（回复就是设备写后的读回值），读回以设备为准。
 *  - track_step：TRACK_STEP 30（任意轨，回复回显 track）；写恒带 v5 的 lvl/hi/rat 三字节，step->idx 不用、以 idx 为准。
 *  - drum_step：DRUM_STEP 33（鼓轨，与选中无关）；写是整步替换。
 *  - lock_get：LOCK_GET 37 整张锁表；lock_set：LOCK_SET 38——rc 是协议层结果（0 ok / 1 越界 / 2 不可锁 / 3 无空槽），
 *    回复到手即 ESP_OK，rc ≠ 0 不是传输失败；has_value = false 即删锁。echoed 可为 NULL（只要 rc）。
 *  - micro / fill：读是整轨（64 字节 / pack7 位图），写是单步；clamped / as_stored 是设备钳位后的回显。
 *  - live：通用 LIVE op（请求 = op + n 个参数，n ≤ 15；回复恒是整份状态并核对 op 回显）。live_status / live_key 是它的
 *    包装。**op ≠ 0 会改 FM-1 的状态或触发自源 RELOAD，调用方自负**。
 *  - bk：BK_LIST 34（拍快照；之后的 BK_GET 才有数据，rc 5 = 快照没了要重新 LIST）、BK_GET 35（count 1..256）、BK_PUT 36
 *    三段式 begin → data* → end（commit）。PUT 各段回复 3 字节，rc 同样是协议层结果：0 ok / 1 参数 / 2 无效对象 / 3 先停歌
 *    （项目·预置银行；设置对象在播且顺序变了）/ 4 flash / 5 无 begin 或超过 15 s。commit 成功后设备会推 RELOAD。 */
esp_err_t fm1_session_track_step_get(uint8_t track, uint8_t idx, edp_step_t *out, TickType_t timeout);
esp_err_t fm1_session_track_step_set(uint8_t track, uint8_t idx, const edp_step_t *step, edp_step_t *out,
                                     TickType_t timeout);
esp_err_t fm1_session_drum_step_get(uint8_t idx, edp_drum_step_t *out, TickType_t timeout);
esp_err_t fm1_session_drum_step_set(uint8_t idx, const edp_drum_step_t *step, edp_drum_step_t *out,
                                    TickType_t timeout);
esp_err_t fm1_session_lock_get(uint8_t track, edp_lock_t *out, TickType_t timeout);
esp_err_t fm1_session_lock_set(uint8_t track, uint8_t step, uint8_t param, bool has_value, int16_t value,
                               uint8_t *rc, edp_lock_t *echoed, TickType_t timeout);
esp_err_t fm1_session_micro_get(uint8_t track, edp_micro_t *out, TickType_t timeout);
esp_err_t fm1_session_micro_set(uint8_t track, uint8_t step, int8_t nudge, int8_t *clamped, TickType_t timeout);
esp_err_t fm1_session_fill_get(uint8_t track, edp_fill_t *out, TickType_t timeout);
esp_err_t fm1_session_fill_set(uint8_t track, uint8_t step, uint8_t cond, uint8_t *as_stored, TickType_t timeout);
esp_err_t fm1_session_live(uint8_t op, const uint8_t *args, size_t n, edp_live_t *reply_status, TickType_t timeout);
esp_err_t fm1_session_bk_list(edp_bk_t *out, TickType_t timeout);
esp_err_t fm1_session_bk_get(uint8_t obj, uint32_t off, uint16_t count, edp_bk_t *out, TickType_t timeout);
esp_err_t fm1_session_bk_put_begin(uint8_t obj, uint32_t len, uint32_t crc, uint8_t *rc, TickType_t timeout);
esp_err_t fm1_session_bk_put_data(uint8_t obj, uint32_t off, const uint8_t *data, size_t n, uint8_t *rc,
                                  TickType_t timeout);
esp_err_t fm1_session_bk_put_end(uint8_t obj, bool commit, uint8_t *rc, TickType_t timeout);
/* SMP 采样槽（5E-2 Task 9，协议 11..15）：与上面的请求共用同一把请求互斥与超时，回复的 slot / offset
 * 回显逐项核对，不符 ESP_ERR_INVALID_RESPONSE；slot ≥ 4、空 rc / 出参、非法 offset / 长度
 * ESP_ERR_INVALID_ARG。rc 是设备协议层结果（BEGIN/ERASE：0 ok / 1 flash；WRITE：0 ok / 1 参数 /
 * 2 erase / 3 write / 4 slot in use；END：0 ok / 1 size / 2 header / 3 CRC / 4 flash / 5 zones）。
 * 写请求不重试由调用方负责（工作壳的会话一次一块、失败即停）。此时刻只有 SMP_INFO 在设备侧是只读的。 */
esp_err_t fm1_session_smp_begin(uint8_t slot, uint8_t *rc, TickType_t timeout);
esp_err_t fm1_session_smp_write(uint8_t slot, uint32_t off, const uint8_t *data, size_t n, uint8_t *rc,
                                TickType_t timeout);
esp_err_t fm1_session_smp_end(uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN], uint8_t *rc, TickType_t timeout);
esp_err_t fm1_session_smp_erase(uint8_t slot, uint8_t *rc, TickType_t timeout);
esp_err_t fm1_session_smp_info(edp_smp_info_t *out, TickType_t timeout);
/* FM6 155B voice（5E-4 Task 18，协议 68..71；上游 editor_fm6.c）：与上面的请求共用同一把请求互斥与超时。
 * GET/PUT 的 target 0 轨 / 1 银行 / 2 工厂；索引越界由 editor_proto 的参数构造函数拒绝（ESP_ERR_INVALID_ARG）。
 * 回复的 target/index 回显逐项核对，不符 ESP_ERR_INVALID_RESPONSE；rc 是设备协议层结果
 * （GET：0 ok / 1 参数 / 2 空槽或 flash；PUT：0 ok / 1 参数 / 2 flash / 3 走带中；
 * ERASE：0 ok / 1 参数 / 2 flash / 3 走带中）。写 flash 的不重试由工作壳的会话负责（fm1_fm6.h）。 */
esp_err_t fm1_session_fm6_get(uint8_t target, uint8_t index, edp_fm6_get_t *out, TickType_t timeout);
esp_err_t fm1_session_fm6_put(uint8_t target, uint8_t index, const uint8_t packed[EDP_FM6_PACKED], uint8_t *rc,
                              TickType_t timeout);
esp_err_t fm1_session_fm6_list(edp_fm6_list_t *out, TickType_t timeout);
esp_err_t fm1_session_fm6_erase(uint8_t index, uint8_t *rc, TickType_t timeout);
/* DSYN 鼓合成（5E-3 Task 13，协议 72..76；上游 editor_dsyn.c）：与上面的请求共用同一把请求互斥与超时， * 回复里的 which / k+part / k+lane 回显逐项核对，不符 ESP_ERR_INVALID_RESPONSE；kit ≥ 4、part > 17、
 * 空出参 / 空 rc / 长度不符 ESP_ERR_INVALID_ARG。rc 是设备协议层结果（PUT：0 ok / 1 参数；
 * STORE：0 ok / 3 先停歌 / 4 flash；PLAY：0 ok / 1 参数）。GET 的 rc 1 = 没有这个 kit（仍是 ESP_OK，
 * 由调用方读 rc）；STORE/PUT 的写不重试由工作壳的会话负责（fm1_dsyn.h）。 */
esp_err_t fm1_session_dsyn_list(edp_dsyn_list_t *out, TickType_t timeout);
esp_err_t fm1_session_dsyn_get(uint8_t which, edp_dsyn_get_t *out, TickType_t timeout);
esp_err_t fm1_session_dsyn_put(uint8_t kit, uint8_t part, const uint8_t *data, size_t n, uint8_t *rc,
                               TickType_t timeout);
esp_err_t fm1_session_dsyn_store(uint8_t *rc, TickType_t timeout);
esp_err_t fm1_session_dsyn_play(uint8_t kit, uint8_t lane, uint8_t velocity, uint8_t *rc, TickType_t timeout);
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
