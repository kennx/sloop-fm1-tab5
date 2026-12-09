/*
 * sloop-fm1-tab5 — FM-1 事务层（接口与协议规则见 fm1_session.h）
 *
 * 三个执行上下文共用下面的状态，由 s_mux 临界区保护：
 *  - fm1_cli 任务：on_frame / on_link，只做解析、计数、入槽、唤醒 fm1_session 任务，不阻塞、不打日志
 *    （push 解析成功后再回调订阅者 fm1_session_set_push_cb，同样不得阻塞）；
 *  - fm1_session 任务：链路建立后先 INFO 再 WATCH 3，此后每 1000ms PING 保活；INFO/WATCH 失败则按
 *    1000ms 起逐次翻倍、上限 30000ms 的间隔重试（被 claim 的非 SLOOP MIDI 设备不会每秒刷一条 WARN）；
 *  - 请求方（console、fm1_ctrl 工作壳、fm1_state 轮询）：fm1_session_info/get/set/watch/ping、快照类
 *    dump/track_dump/track_mix_get/live_status，以及编辑 / 步 / 锁 / 微调 / 填充 / LIVE / 备份各请求。
 * 单在飞由 s_req_mux 保证：持锁期间发帧并等回复。超时后迟到的回复落在没有请求在等的时段，
 * 计 stray。
 */
#include "fm1_session.h"

#include <string.h>

#include "editor_proto.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb_fm1.h"

static const char *TAG = "fm1_session";

#define SESSION_TASK_STACK 4096
#define SESSION_TASK_PRIO 4
#define PING_PERIOD_MS 1000
#define NEGOTIATE_RETRY_MS 1000     /* 协商失败后的首次重试间隔；之后逐次翻倍 */
#define NEGOTIATE_RETRY_MAX_MS 30000
#define REQUEST_TIMEOUT pdMS_TO_TICKS(400)
#define WATCH_AUTO 3u
#define SUPPORTED_VERSION_PREFIX "FELUCCA SLOOP 2.8"
#define SUPPORTED_PROTO 12
#define BIT_LINK_UP (1u << 0)
#define BIT_LINK_DOWN (1u << 1)

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
/* s_mux 保护开始 */
static bool s_ready;         /* fm1_session_start 成功 */
static bool s_link;
static TaskHandle_t s_task;  /* 任务建好之前链路可能已经起来：此时只置 s_link，由任务启动时自查 */
static bool s_pending;       /* 有请求在等回复 */
static bool s_reply_valid;
static bool s_watch_on;
static bool s_auto_watch = true; /* 本段链路是否自动开 WATCH；fm1_session_watch(0) 成功后关到下一次链路建立 */
static bool s_upgrade_warned;    /* 本段链路已打过「请升级 FM-1 固件」：每次链路建立最多一条 */
static uint8_t s_watch_val;
static fm1_session_stats_t s_stats;
static fm1_session_push_cb_t s_push_cb; /* push 订阅者（fm1_state 工作壳）；NULL = 无 */
static void *s_push_user;
/* s_mux 保护结束 */
static EXT_RAM_BSS_ATTR edp_frame_t s_reply;
static EXT_RAM_BSS_ATTR fm1_info_t s_info;
static SemaphoreHandle_t s_req_mux, s_reply_sem;
static StaticSemaphore_t s_req_mux_mem, s_reply_sem_mem;

/* 发送帧缓冲：BK_PUT data 的参数可达 300 字节（7 + pack7(256)），放 PSRAM，s_req_mux 保护（持锁期间构造并发送；
 * usb_fm1_send_frame 返回前已把帧编码进自己的 DMA 缓冲） */
static EXT_RAM_BSS_ATTR uint8_t s_tx[EDP_ARGS_MAX + 6];

/* 回复槽 → 请求方的副本：只拷实际用到的 argc 字节 */
static void take_reply(edp_frame_t *out)
{
    out->cmd = s_reply.cmd;
    out->argc = s_reply.argc;
    memcpy(out->args, s_reply.args, s_reply.argc);
}

void fm1_session_on_frame(const uint8_t *frame, size_t len, void *user)
{
    static EXT_RAM_BSS_ATTR edp_frame_t f; /* 只有 fm1_cli 任务走到这里 */
    uint32_t *count = NULL;
    edp_push_t p;
    bool ok;

    if (!edp_frame_parse(frame, len, &f)) {
        portENTER_CRITICAL(&s_mux);
        s_stats.stray++;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    if (edp_cmd_is_push(f.cmd)) {
        switch (f.cmd) {
        case EDP_CMD_CHANGED:
            count = &s_stats.changed;
            break;
        case EDP_CMD_TRACK_CHANGED:
            count = &s_stats.track_changed;
            break;
        case EDP_CMD_RELOAD:
            count = &s_stats.reload;
            break;
        case EDP_CMD_STEP_CHANGED:
            count = &s_stats.step_changed;
            break;
        default: /* edp_cmd_is_push 只认上面四条；表与它不同步时按杂帧计，不更新 last_* */
            break;
        }
        /* CHANGED/TRACK_CHANGED: scope|track,id,v14；RELOAD: engine,preset[,sel]；STEP_CHANGED: index[,sel]
         * （v2 兼容：后两条的 sel 可缺，同 Sloop Go `if (r.remaining)`） */
        ok = count != NULL && edp_push_parse(&f, &p);
        portENTER_CRITICAL(&s_mux);
        if (ok) {
            (*count)++;
            s_stats.total++;
            s_stats.has_last = true;
            s_stats.last_cmd = f.cmd;
            s_stats.last_a0 = p.a0;
            s_stats.last_a1 = p.a1;
            s_stats.last_v = p.value;
        } else {
            s_stats.stray++;
        }
        portEXIT_CRITICAL(&s_mux);
        if (ok) {
            fm1_session_push_cb_t cb;
            void *user;
            portENTER_CRITICAL(&s_mux);
            cb = s_push_cb;
            user = s_push_user;
            portEXIT_CRITICAL(&s_mux);
            if (cb != NULL) cb(&p, user);
        }
        return;
    }
    portENTER_CRITICAL(&s_mux);
    ok = s_pending;
    if (ok) {
        s_reply.cmd = f.cmd;
        s_reply.argc = f.argc;
        memcpy(s_reply.args, f.args, f.argc);
        s_reply_valid = true;
    } else {
        s_stats.stray++; /* 没有请求在等的回复：超时后迟到的那一条 */
    }
    portEXIT_CRITICAL(&s_mux);
    if (ok) xSemaphoreGive(s_reply_sem);
}

void fm1_session_on_link(bool present, void *user)
{
    TaskHandle_t task;

    portENTER_CRITICAL(&s_mux);
    s_link = present;
    if (present) {
        s_auto_watch = true;
        s_upgrade_warned = false;
    } else {
        s_watch_on = false;
        s_watch_val = 0;
        s_info.valid = false;
    }
    task = s_task;
    portEXIT_CRITICAL(&s_mux);
    if (task != NULL) xTaskNotify(task, present ? BIT_LINK_UP : BIT_LINK_DOWN, eSetBits);
}

/* 请求超时的统一出口（等锁、截止时刻已到两处；等回复处的超时在 request 末尾计） */
static esp_err_t timed_out(void)
{
    portENTER_CRITICAL(&s_mux);
    s_stats.timeouts++;
    portEXIT_CRITICAL(&s_mux);
    return ESP_ERR_TIMEOUT;
}

/* 一次请求/回复：一个截止时刻覆盖等锁、发送与等回复（timeout ≥ 2^31 tick 视为一直等）；等锁
 * 耗尽截止时刻就不发帧。cmd 不符或参数不足的回复计 stray 后继续等到超时 */
static esp_err_t request(uint8_t cmd, const uint8_t *args, size_t nargs, size_t reply_argc,
                         TickType_t timeout, edp_frame_t *reply)
{
    const bool forever = (int32_t)timeout < 0;
    const TickType_t deadline = forever ? 0 : xTaskGetTickCount() + timeout;
    uint8_t *frame = s_tx;
    TickType_t left = forever ? portMAX_DELAY : timeout;
    size_t len;
    esp_err_t ret;
    bool ready;

    portENTER_CRITICAL(&s_mux);
    ready = s_ready;
    portEXIT_CRITICAL(&s_mux);
    if (!ready) return ESP_ERR_NOT_ALLOWED;
    if (xSemaphoreTake(s_req_mux, left) != pdTRUE) return timed_out();

    left = forever ? portMAX_DELAY : deadline - xTaskGetTickCount();
    if (!forever && (int32_t)left <= 0) {
        xSemaphoreGive(s_req_mux);
        return timed_out();
    }

    portENTER_CRITICAL(&s_mux);
    s_pending = true;
    s_reply_valid = false;
    portEXIT_CRITICAL(&s_mux);
    xSemaphoreTake(s_reply_sem, 0);

    len = edp_frame_build(cmd, args, nargs, frame, sizeof s_tx);
    ret = len == 0 ? ESP_ERR_INVALID_ARG : usb_fm1_send_frame(frame, len, left);
    while (ret == ESP_OK) {
        left = forever ? portMAX_DELAY : deadline - xTaskGetTickCount();
        if (!forever && (int32_t)left <= 0) left = 0;
        if (xSemaphoreTake(s_reply_sem, left) != pdTRUE) {
            ret = ESP_ERR_TIMEOUT;
            break;
        }
        portENTER_CRITICAL(&s_mux);
        bool got = s_reply_valid && s_reply.cmd == cmd && s_reply.argc >= reply_argc;
        s_reply_valid = false;
        if (got && reply != NULL) take_reply(reply);
        if (!got) s_stats.stray++;
        portEXIT_CRITICAL(&s_mux);
        if (got) break;
    }

    portENTER_CRITICAL(&s_mux);
    s_pending = false;
    /* NOT_FINISHED：上一帧超时后仍在途，这一帧发不出去，同属超时 */
    if (ret == ESP_ERR_TIMEOUT || ret == ESP_ERR_NOT_FINISHED) s_stats.timeouts++;
    portEXIT_CRITICAL(&s_mux);
    xSemaphoreGive(s_req_mux);
    return ret;
}

void fm1_session_info_cached(fm1_info_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_info;
    portEXIT_CRITICAL(&s_mux);
}

esp_err_t fm1_session_info(fm1_info_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    edp_info_t parsed = {0}; /* edp_info_parse 成功才整结构有效；失败路径上不读未初始化字段 */
    fm1_info_t info;
    esp_err_t ret = request(EDP_CMD_INFO, NULL, 0, 0, timeout, &reply);

    if (ret != ESP_OK) return ret;
    if (!edp_info_parse(&reply, &parsed)) return ESP_ERR_INVALID_RESPONSE;
    info.valid = true;
    memcpy(info.version, parsed.version, sizeof info.version);
    info.nengines = parsed.nengines;
    info.p_count = parsed.p_count;
    info.g_count = parsed.g_count;
    info.nstep = parsed.nstep;
    info.pe0 = parsed.pe0;
    info.ntrk = parsed.ntrk;
    info.proto = parsed.proto;
    memcpy(info.engines, parsed.engines, sizeof info.engines);
    portENTER_CRITICAL(&s_mux);
    if (s_link) s_info = info; /* 回复到手后链路已断：这一段的 INFO 不留作缓存 */
    portEXIT_CRITICAL(&s_mux);
    if (out != NULL) *out = info;
    return ESP_OK;
}

static esp_err_t get_set(uint8_t cmd, uint8_t scope, uint8_t id, int16_t value, int16_t *out,
                         TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[4] = {scope, id};
    size_t nargs = 2;
    esp_err_t ret;

    if (cmd == EDP_CMD_SET) {
        edp_v14_enc(value, args + 2);
        nargs = 4;
    }
    ret = request(cmd, args, nargs, 4, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != scope || reply.args[1] != id) return ESP_ERR_INVALID_RESPONSE;
    *out = edp_v14_dec(reply.args[2], reply.args[3]);
    return ESP_OK;
}

esp_err_t fm1_session_get(uint8_t scope, uint8_t id, int16_t *value, TickType_t timeout)
{
    return get_set(EDP_CMD_GET, scope, id, 0, value, timeout);
}

esp_err_t fm1_session_set(uint8_t scope, uint8_t id, int16_t value, int16_t *clamped, TickType_t timeout)
{
    return get_set(EDP_CMD_SET, scope, id, value, clamped, timeout);
}

/* 快照类请求（5C-2）：与 get/set 同一把请求互斥、同一套超时；回复里带轨号/op 的照 get_set 核对回显。
 * 维数取 INFO 缓存（DUMP/TRACK_DUMP 的回复长度由它决定）：INFO 无效回 ESP_ERR_INVALID_STATE。 */
esp_err_t fm1_session_dump(edp_dump_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t p_count, g_count;
    esp_err_t ret;

    if (out == NULL) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_mux);
    p_count = s_info.valid ? s_info.p_count : 0;
    g_count = s_info.valid ? s_info.g_count : 0;
    portEXIT_CRITICAL(&s_mux);
    if (p_count == 0 || g_count == 0) return ESP_ERR_INVALID_STATE;
    ret = request(EDP_CMD_DUMP, NULL, 0, 2u + 2u * (p_count + g_count), timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_dump_parse(&reply, p_count, g_count, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_track_dump(uint8_t track, edp_track_dump_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t p_count;
    esp_err_t ret;

    if (out == NULL || track >= EDP_NTRK) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_mux);
    p_count = s_info.valid ? s_info.p_count : 0;
    portEXIT_CRITICAL(&s_mux);
    if (p_count == 0) return ESP_ERR_INVALID_STATE;
    ret = request(EDP_CMD_TRACK_DUMP, &track, 1, 3u + 2u * p_count, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != track) return ESP_ERR_INVALID_RESPONSE; /* 回显不符：先于解析判，*out 不动 */
    if (!edp_track_dump_parse(&reply, p_count, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_track_mix_get(uint8_t track, edp_track_mix_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (out == NULL || track >= EDP_NTRK) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_TRACK_MIX, &track, 1, 4, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != track) return ESP_ERR_INVALID_RESPONSE; /* 回显不符：先于解析判，*out 不动 */
    if (!edp_track_mix_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

/* 通用 LIVE op：请求 = op + n 个参数；回复恒是整份状态。只发 op 0（n = 0）时上游 `if (na >= 2u) switch` 才执行
 * op，[0] 根本不进 switch（Sloop Go 补齐为 [0,0]，case 0 无分支）⇒ 只读 */
esp_err_t fm1_session_live(uint8_t op, const uint8_t *args, size_t n, edp_live_t *reply_status, TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t buf[16];
    esp_err_t ret;

    if (reply_status == NULL || n > sizeof buf - 1u || (n != 0 && args == NULL)) return ESP_ERR_INVALID_ARG;
    buf[0] = op;
    if (n != 0) memcpy(buf + 1, args, n);
    ret = request(EDP_CMD_LIVE, buf, n + 1u, EDP_LIVE_ARGC, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != op) return ESP_ERR_INVALID_RESPONSE; /* op 回显不符：先于解析判，出参不动 */
    if (!edp_live_parse(&reply, reply_status)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_live_status(edp_live_t *out, TickType_t timeout)
{
    return fm1_session_live(0u, NULL, 0, out, timeout);
}

esp_err_t fm1_session_track_param(uint8_t track, uint8_t id, int16_t value, int16_t *clamped,
                                   TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[4] = {track, id};
    esp_err_t ret;

    if (track >= EDP_NTRK || clamped == NULL) return ESP_ERR_INVALID_ARG;
    edp_v14_enc(value, args + 2);
    ret = request(EDP_CMD_TRACK_PARAM, args, 4, 4, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != track || reply.args[1] != id) return ESP_ERR_INVALID_RESPONSE;
    *clamped = edp_v14_dec(reply.args[2], reply.args[3]);
    return ESP_OK;
}

esp_err_t fm1_session_track(uint8_t track, uint8_t *selected, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (track >= EDP_NTRK || selected == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_TRACK, &track, 1, 3u + 5u * EDP_NTRK, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != track || reply.args[1] != EDP_NTRK) return ESP_ERR_INVALID_RESPONSE;
    *selected = reply.args[0];
    return ESP_OK;
}

esp_err_t fm1_session_track_mix_set(uint8_t track, int16_t level, uint8_t mute, edp_track_mix_t *out,
                                    TickType_t timeout)
{
    edp_frame_t reply;
    edp_track_mix_t mix;
    uint8_t args[4];
    esp_err_t ret;

    if (track >= EDP_NTRK || out == NULL) return ESP_ERR_INVALID_ARG;
    args[0] = track;
    edp_v14_enc(level, args + 1);
    args[3] = mute ? 1u : 0u;
    ret = request(EDP_CMD_TRACK_MIX, args, 4, 4, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != track || reply.args[3] != args[3] || !edp_track_mix_parse(&reply, &mix)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *out = mix;
    return ESP_OK;
}

esp_err_t fm1_session_preset(uint8_t engine, uint8_t preset, uint8_t *replied_engine,
                             uint8_t *replied_preset, TickType_t timeout)
{
    edp_frame_t reply;
    const uint8_t args[2] = {engine, preset};
    esp_err_t ret;

    if (replied_engine == NULL || replied_preset == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_PRESET, args, 2, 2, timeout, &reply);
    if (ret != ESP_OK) return ret;
    /* 回复是设备**实际应用**的预置：apply_preset 先取 pi %= npresets（ui.c:644），host 不知道设备的
     * npresets ⇒ 只要求不大于请求值（回绕只会变小）与引擎回显相符。 */
    if (reply.args[0] != engine || reply.args[1] > preset) return ESP_ERR_INVALID_RESPONSE;
    *replied_engine = reply.args[0];
    *replied_preset = reply.args[1];
    return ESP_OK;
}

esp_err_t fm1_session_live_key(uint8_t layer, uint8_t key, uint8_t down, edp_live_t *out,
                               TickType_t timeout)
{
    const uint8_t args[3] = {layer, key, down ? 1u : 0u};

    if (layer > 0x7F || key > 0x7F || down > 1 || out == NULL) return ESP_ERR_INVALID_ARG;
    return fm1_session_live(2u, args, 3, out, timeout);
}

/* ---- 5D-0：步 / 锁 / 微调 / 填充 / 备份（接口纪律见 fm1_session.h） ---- */

/* 回显核对：回复 args 的前 n 字节须逐字节等于发出去的那几个。调用方给的 reply_argc ≥ n，request() 已保证 argc 够 */
static bool echo_is(const edp_frame_t *reply, const uint8_t *want, size_t n)
{
    return memcmp(reply->args, want, n) == 0;
}

esp_err_t fm1_session_track_step_get(uint8_t track, uint8_t idx, edp_step_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    const uint8_t args[2] = {track, idx};
    esp_err_t ret;

    if (track >= EDP_NTRK || out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_TRACK_STEP, args, sizeof args, 13u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!echo_is(&reply, args, sizeof args) || !edp_step_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_track_step_set(uint8_t track, uint8_t idx, const edp_step_t *step, edp_step_t *out,
                                     TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[14]; /* track + edp_step_args 的 12 字节出参；线上取前 13 个（TRACK_STEP 的 track + idx,n,note×4,time,flags,vel,lvl,hi,rat） */
    esp_err_t ret;

    if (track >= EDP_NTRK || step == NULL || out == NULL) return ESP_ERR_INVALID_ARG;
    args[0] = track;
    edp_step_args(step, true, args + 1); /* 恒带 v5 三字节：不带的话设备把该步的 lvl/rat 清 0 */
    args[1] = idx;
    ret = request(EDP_CMD_TRACK_STEP, args, 13u, 13u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!echo_is(&reply, args, 2u) || !edp_step_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_drum_step_get(uint8_t idx, edp_drum_step_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_DRUM_STEP, &idx, 1, 14u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!echo_is(&reply, &idx, 1u) || !edp_drum_step_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_drum_step_set(uint8_t idx, const edp_drum_step_t *step, edp_drum_step_t *out,
                                    TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[14];
    esp_err_t ret;

    if (step == NULL || out == NULL) return ESP_ERR_INVALID_ARG;
    edp_drum_step_args(step, args);
    args[0] = idx;
    ret = request(EDP_CMD_DRUM_STEP, args, sizeof args, 14u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!echo_is(&reply, &idx, 1u) || !edp_drum_step_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_lock_get(uint8_t track, edp_lock_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (track >= EDP_NTRK || out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_LOCK_GET, &track, 1, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!echo_is(&reply, &track, 1u) || !edp_lock_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_lock_set(uint8_t track, uint8_t step, uint8_t param, bool has_value, int16_t value,
                               uint8_t *rc, edp_lock_t *echoed, TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[5];
    edp_lock_t lock;
    size_t n;
    esp_err_t ret;

    if (track >= EDP_NTRK || rc == NULL) return ESP_ERR_INVALID_ARG;
    n = edp_lock_args(track, step, param, has_value, value, args);
    ret = request(EDP_CMD_LOCK_SET, args, n, 7u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    /* rc 1（越界）时设备照旧回显收到的 step / param，回显核对对四种 rc 都成立 */
    if (!echo_is(&reply, args, 3u) || !edp_lock_parse(&reply, &lock)) return ESP_ERR_INVALID_RESPONSE;
    *rc = lock.rc;
    if (echoed != NULL) *echoed = lock;
    return ESP_OK;
}

esp_err_t fm1_session_micro_get(uint8_t track, edp_micro_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (track >= EDP_NTRK || out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_MICRO_GET, &track, 1, 1u + EDP_NSTEP_MAX, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!echo_is(&reply, &track, 1u) || !edp_micro_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_micro_set(uint8_t track, uint8_t step, int8_t nudge, int8_t *clamped, TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[3];
    edp_micro_t micro;
    esp_err_t ret;

    if (track >= EDP_NTRK || clamped == NULL) return ESP_ERR_INVALID_ARG;
    edp_micro_args(track, step, nudge, args);
    ret = request(EDP_CMD_MICRO_SET, args, sizeof args, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    /* 第 3 字节是设备钳位后的值，是结果而不是回显：只核对前两个 */
    if (!echo_is(&reply, args, 2u) || !edp_micro_parse(&reply, &micro)) return ESP_ERR_INVALID_RESPONSE;
    *clamped = micro.nudge;
    return ESP_OK;
}

esp_err_t fm1_session_fill_get(uint8_t track, edp_fill_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (track >= EDP_NTRK || out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_FILL_GET, &track, 1, 1u + EDP_FILL_BYTES + (EDP_FILL_BYTES + 6u) / 7u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!echo_is(&reply, &track, 1u) || !edp_fill_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_fill_set(uint8_t track, uint8_t step, uint8_t cond, uint8_t *as_stored, TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[3];
    edp_fill_t fill;
    esp_err_t ret;

    if (track >= EDP_NTRK || as_stored == NULL) return ESP_ERR_INVALID_ARG;
    edp_fill_args(track, step, cond, args);
    ret = request(EDP_CMD_FILL_SET, args, sizeof args, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    /* 第 3 字节是设备存下的条件（3 → 0），是结果而不是回显：只核对前两个 */
    if (!echo_is(&reply, args, 2u) || !edp_fill_parse(&reply, &fill)) return ESP_ERR_INVALID_RESPONSE;
    *as_stored = fill.cond;
    return ESP_OK;
}

esp_err_t fm1_session_bk_list(edp_bk_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_BK_LIST, NULL, 0, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_bk_parse(&reply, out)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_bk_get(uint8_t obj, uint32_t off, uint16_t count, edp_bk_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    uint8_t args[8];
    esp_err_t ret;

    if (out == NULL || count == 0u || count > EDP_BK_CHUNK_MAX) return ESP_ERR_INVALID_ARG;
    edp_bk_get_args(obj, off, count, args);
    ret = request(EDP_CMD_BK_GET, args, sizeof args, 9u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    /* 对象号与偏移都是回显（rc ≠ 0 时同样回显）；先核对再解析，*out 不动 */
    if (!echo_is(&reply, &obj, 1u) || edp_u35_dec(reply.args + 2) != off || !edp_bk_parse(&reply, out)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

/* BK_PUT 三段的回复都是 op, id, rc：前两个是回显，rc 是协议层结果 */
static esp_err_t bk_put(const uint8_t *args, size_t nargs, uint8_t *rc, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (rc == NULL) return ESP_ERR_INVALID_ARG; /* 先于发帧：没有地方放 rc 就不写 */
    ret = request(EDP_CMD_BK_PUT, args, nargs, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (reply.args[0] != args[0] || reply.args[1] != args[1]) return ESP_ERR_INVALID_RESPONSE;
    *rc = reply.args[2];
    return ESP_OK;
}

esp_err_t fm1_session_bk_put_begin(uint8_t obj, uint32_t len, uint32_t crc, uint8_t *rc, TickType_t timeout)
{
    uint8_t args[12];

    edp_bk_put_begin_args(obj, len, crc, args);
    return bk_put(args, sizeof args, rc, timeout);
}

esp_err_t fm1_session_bk_put_data(uint8_t obj, uint32_t off, const uint8_t *data, size_t n, uint8_t *rc,
                                  TickType_t timeout)
{
    uint8_t args[7u + EDP_BK_CHUNK_MAX + (EDP_BK_CHUNK_MAX + 6u) / 7u];
    size_t wire;

    if (rc == NULL) return ESP_ERR_INVALID_ARG;
    wire = edp_bk_put_data_args(obj, off, data, n, args, sizeof args);
    if (wire == 0u) return ESP_ERR_INVALID_ARG;
    return bk_put(args, wire, rc, timeout);
}

esp_err_t fm1_session_bk_put_end(uint8_t obj, bool commit, uint8_t *rc, TickType_t timeout)
{
    uint8_t args[2];

    edp_bk_put_end_args(commit ? 2u : 3u, obj, args);
    return bk_put(args, sizeof args, rc, timeout);
}

/* SMP_BEGIN / SMP_ERASE：slot -> slot, rc。回显的槽号不符即视为回复内容不符。 */
static esp_err_t smp_slot_op(uint8_t cmd, uint8_t slot, uint8_t *rc, TickType_t timeout)
{
    edp_frame_t reply;
    edp_smp_reply_t parsed;
    uint8_t args[1];
    esp_err_t ret;

    if (rc == NULL || slot >= EDP_SMP_SLOTS) return ESP_ERR_INVALID_ARG;
    edp_smp_slot_args(slot, args);
    ret = request(cmd, args, sizeof args, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_smp_reply_parse(&reply, &parsed) || parsed.slot != slot) return ESP_ERR_INVALID_RESPONSE;
    *rc = parsed.rc;
    return ESP_OK;
}

esp_err_t fm1_session_smp_begin(uint8_t slot, uint8_t *rc, TickType_t timeout)
{
    return smp_slot_op(EDP_CMD_SMP_BEGIN, slot, rc, timeout);
}

esp_err_t fm1_session_smp_erase(uint8_t slot, uint8_t *rc, TickType_t timeout)
{
    return smp_slot_op(EDP_CMD_SMP_ERASE, slot, rc, timeout);
}

esp_err_t fm1_session_smp_write(uint8_t slot, uint32_t off, const uint8_t *data, size_t n, uint8_t *rc,
                                TickType_t timeout)
{
    edp_frame_t reply;
    edp_smp_reply_t parsed;
    uint8_t args[4u + EDP_SMP_CHUNK_MAX + (EDP_SMP_CHUNK_MAX + 6u) / 7u];
    size_t wire;
    esp_err_t ret;

    if (rc == NULL) return ESP_ERR_INVALID_ARG;
    wire = edp_smp_write_args(slot, off, data, n, args, sizeof args);
    if (wire == 0u) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_SMP_WRITE, args, wire, 5u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_smp_reply_parse(&reply, &parsed) || parsed.slot != slot || !parsed.has_offset ||
        parsed.off != off) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *rc = parsed.rc;
    return ESP_OK;
}

esp_err_t fm1_session_smp_end(uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN], uint8_t *rc, TickType_t timeout)
{
    edp_frame_t reply;
    edp_smp_reply_t parsed;
    uint8_t args[1u + EDP_SMP_HDR_LEN + (EDP_SMP_HDR_LEN + 6u) / 7u];
    size_t wire;
    esp_err_t ret;

    if (rc == NULL) return ESP_ERR_INVALID_ARG;
    wire = edp_smp_end_args(slot, hdr, args, sizeof args);
    if (wire == 0u) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_SMP_END, args, wire, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_smp_reply_parse(&reply, &parsed) || parsed.slot != slot) return ESP_ERR_INVALID_RESPONSE;
    *rc = parsed.rc;
    return ESP_OK;
}

esp_err_t fm1_session_smp_info(edp_smp_info_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    edp_smp_info_t info;
    esp_err_t ret;

    if (out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_SMP_INFO, NULL, 0, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_smp_info_parse(&reply, &info)) return ESP_ERR_INVALID_RESPONSE;
    *out = info;
    return ESP_OK;
}

/* FM6 155B voice（5E-4 Task 18）：68 GET / 69 PUT / 70 LIST / 71 ERASE。 */
esp_err_t fm1_session_fm6_get(uint8_t target, uint8_t index, edp_fm6_get_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    edp_fm6_get_t get;
    uint8_t args[2];
    esp_err_t ret;

    if (out == NULL || !edp_fm6_target_valid(target, index)) return ESP_ERR_INVALID_ARG;
    edp_fm6_target_args(target, index, args);
    ret = request(EDP_CMD_FM6_GET, args, sizeof args, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_fm6_get_parse(&reply, &get) || get.target != target || get.index != index) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *out = get;
    return ESP_OK;
}

esp_err_t fm1_session_fm6_put(uint8_t target, uint8_t index, const uint8_t packed[EDP_FM6_PACKED], uint8_t *rc,
                              TickType_t timeout)
{
    edp_frame_t reply;
    edp_fm6_put_reply_t parsed;
    uint8_t args[2u + EDP_FM6_PACKED];
    size_t wire;
    esp_err_t ret;

    if (rc == NULL) return ESP_ERR_INVALID_ARG;
    wire = edp_fm6_put_args(target, index, packed, args, sizeof args);
    if (wire == 0u) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_FM6_PUT, args, wire, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_fm6_put_reply_parse(&reply, &parsed) || parsed.target != target || parsed.index != index) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *rc = parsed.rc;
    return ESP_OK;
}

esp_err_t fm1_session_fm6_list(edp_fm6_list_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    edp_fm6_list_t list;
    esp_err_t ret;

    if (out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_FM6_LIST, NULL, 0, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_fm6_list_parse(&reply, &list)) return ESP_ERR_INVALID_RESPONSE;
    *out = list;
    return ESP_OK;
}

esp_err_t fm1_session_fm6_erase(uint8_t index, uint8_t *rc, TickType_t timeout)
{
    edp_frame_t reply;
    edp_fm6_erase_reply_t parsed;
    uint8_t args[1];
    esp_err_t ret;

    if (rc == NULL || index >= EDP_FM6_BANK_SLOTS) return ESP_ERR_INVALID_ARG;
    edp_fm6_erase_args(index, args);
    ret = request(EDP_CMD_FM6_ERASE, args, sizeof args, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_fm6_erase_reply_parse(&reply, &parsed) || parsed.index != index) return ESP_ERR_INVALID_RESPONSE;
    *rc = parsed.rc;
    return ESP_OK;
}

/* DSYN 鼓合成（5E-3 Task 13）：72 LIST / 73 GET / 74 PUT / 75 STORE / 76 PLAY。 */
esp_err_t fm1_session_dsyn_list(edp_dsyn_list_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    edp_dsyn_list_t list;
    esp_err_t ret;

    if (out == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_DSYN_LIST, NULL, 0, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_dsyn_list_parse(&reply, &list)) return ESP_ERR_INVALID_RESPONSE;
    *out = list;
    return ESP_OK;
}

esp_err_t fm1_session_dsyn_get(uint8_t which, edp_dsyn_get_t *out, TickType_t timeout)
{
    edp_frame_t reply;
    edp_dsyn_get_t get;
    uint8_t args[1];
    esp_err_t ret;

    if (out == NULL) return ESP_ERR_INVALID_ARG;
    edp_dsyn_which_args(which, args);
    ret = request(EDP_CMD_DSYN_GET, args, sizeof args, 2u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_dsyn_get_parse(&reply, &get) || get.which != which) return ESP_ERR_INVALID_RESPONSE;
    *out = get;
    return ESP_OK;
}

esp_err_t fm1_session_dsyn_put(uint8_t kit, uint8_t part, const uint8_t *data, size_t n, uint8_t *rc,
                               TickType_t timeout)
{
    edp_frame_t reply;
    edp_dsyn_put_reply_t parsed;
    uint8_t args[2u + EDP_DSYN_SOUND_LEN + (EDP_DSYN_SOUND_LEN + 6u) / 7u];
    size_t wire;
    esp_err_t ret;

    if (rc == NULL) return ESP_ERR_INVALID_ARG;
    wire = edp_dsyn_put_args(kit, part, data, n, args, sizeof args);
    if (wire == 0u) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_DSYN_PUT, args, wire, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_dsyn_put_reply_parse(&reply, &parsed) || parsed.kit != kit || parsed.part != part) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *rc = parsed.rc;
    return ESP_OK;
}

esp_err_t fm1_session_dsyn_store(uint8_t *rc, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret;

    if (rc == NULL) return ESP_ERR_INVALID_ARG;
    ret = request(EDP_CMD_DSYN_STORE, NULL, 0, 1u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_dsyn_store_parse(&reply, rc)) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t fm1_session_dsyn_play(uint8_t kit, uint8_t lane, uint8_t velocity, uint8_t *rc, TickType_t timeout)
{
    edp_frame_t reply;
    edp_dsyn_play_reply_t parsed;
    uint8_t args[3];
    esp_err_t ret;

    if (rc == NULL || kit >= EDP_DSYN_KITS || lane >= EDP_DSYN_LANES || velocity == 0u || velocity > 127u) {
        return ESP_ERR_INVALID_ARG;
    }
    edp_dsyn_play_args(kit, lane, velocity, args);
    ret = request(EDP_CMD_DSYN_PLAY, args, sizeof args, 3u, timeout, &reply);
    if (ret != ESP_OK) return ret;
    if (!edp_dsyn_play_reply_parse(&reply, &parsed) || parsed.kit != kit || parsed.lane != lane) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *rc = parsed.rc;
    return ESP_OK;
}

void fm1_session_set_push_cb(fm1_session_push_cb_t cb, void *user)
{
    portENTER_CRITICAL(&s_mux);
    s_push_cb = cb;
    s_push_user = user;
    portEXIT_CRITICAL(&s_mux);
}

esp_err_t fm1_session_watch(uint8_t on, uint8_t *replied, TickType_t timeout)
{
    edp_frame_t reply;
    esp_err_t ret = request(EDP_CMD_WATCH, &on, 1, 1, timeout, &reply);

    if (ret != ESP_OK) return ret;
    portENTER_CRITICAL(&s_mux);
    if (s_link) {
        s_watch_on = reply.args[0] != 0;
        s_watch_val = reply.args[0];
        if (reply.args[0] == 0) s_auto_watch = false;
    }
    portEXIT_CRITICAL(&s_mux);
    *replied = reply.args[0];
    return ESP_OK;
}

esp_err_t fm1_session_ping(uint32_t *roundtrip_us, TickType_t timeout)
{
    const int64_t t0 = esp_timer_get_time();
    esp_err_t ret = request(EDP_CMD_PING, NULL, 0, 0, timeout, NULL);

    if (ret != ESP_OK) return ret;
    *roundtrip_us = (uint32_t)(esp_timer_get_time() - t0);
    portENTER_CRITICAL(&s_mux);
    s_stats.pings++;
    portEXIT_CRITICAL(&s_mux);
    return ESP_OK;
}

void fm1_session_stats(fm1_session_stats_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_stats;
    out->watch_on = s_watch_on;
    out->watch_val = s_watch_val;
    portEXIT_CRITICAL(&s_mux);
}

void fm1_session_stats_reset(void)
{
    portENTER_CRITICAL(&s_mux);
    memset(&s_stats, 0, sizeof s_stats);
    portEXIT_CRITICAL(&s_mux);
}

/* 版本政策（spec §6 5A）：只支持与本项目基线同版的 SLOOP——版本串以 "FELUCCA SLOOP 2.8" 开头且协议号 12。
 * 其余（更旧的 SLOOP，或协议号对不上的设备）一律判为需要升级，本项目不做旧版参数 id 映射。
 * INFO 无效时由调用方不置位（没有版本可判）。 */
bool fm1_session_need_upgrade(const char *version, uint8_t proto)
{
    return proto != SUPPORTED_PROTO ||
           strncmp(version, SUPPORTED_VERSION_PREFIX, sizeof SUPPORTED_VERSION_PREFIX - 1) != 0;
}

/* 协商读到版本后调用：需要升级则每段链路最多打一条 WARNING */
static void warn_if_need_upgrade(const fm1_info_t *info)
{
    bool warn;

    if (!fm1_session_need_upgrade(info->version, info->proto)) return;
    portENTER_CRITICAL(&s_mux);
    warn = !s_upgrade_warned;
    s_upgrade_warned = true;
    portEXIT_CRITICAL(&s_mux);
    if (warn) {
        ESP_LOGW(TAG, "FM-1 固件需升级: version=\"%s\" proto=%u（只支持 SLOOP 2.8.x / 协议 %u），请升级 FM-1 固件到 SLOOP 2.8.x",
                 info->version, (unsigned)info->proto, SUPPORTED_PROTO);
    }
}

/* 链路建立后的协商：INFO 写缓存，再按 s_auto_watch 开 WATCH 3 */
static bool negotiate(void)
{
    fm1_info_t info;
    uint8_t replied = 0;
    esp_err_t ret = fm1_session_info(&info, REQUEST_TIMEOUT);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "INFO 失败: %s", esp_err_to_name(ret));
        return false;
    }
    ESP_LOGI(TAG, "INFO 完成: version=\"%s\" nengines=%u p_count=%u g_count=%u nstep=%u pe0=%u ntrk=%u proto=%u",
             info.version, (unsigned)info.nengines, (unsigned)info.p_count, (unsigned)info.g_count,
             (unsigned)info.nstep, (unsigned)info.pe0, (unsigned)info.ntrk, (unsigned)info.proto);
    warn_if_need_upgrade(&info);

    portENTER_CRITICAL(&s_mux);
    bool auto_watch = s_auto_watch;
    portEXIT_CRITICAL(&s_mux);
    if (!auto_watch) return true;
    ret = fm1_session_watch(WATCH_AUTO, &replied, REQUEST_TIMEOUT);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "WATCH 失败: %s", esp_err_to_name(ret));
        return false;
    }
    ESP_LOGI(TAG, "WATCH 完成: on=%u", (unsigned)replied);
    return true;
}

static void session_task(void *arg)
{
    const TickType_t retry_first = pdMS_TO_TICKS(NEGOTIATE_RETRY_MS);
    bool negotiated = false; /* 本段链路已完成 INFO + WATCH */
    uint32_t bits = 0;
    TickType_t retry = retry_first; /* 协商失败的重试间隔：逐次翻倍到上限；协商成功或链路变化即复位 */
    TickType_t wait = 0; /* 启动时先自查一次：链路可能在任务建好之前就已建立 */

    for (;;) {
        /* 超时醒来时 bits 恒为 0（xTaskNotifyWait 返回前清位），bits 非空 ⇔ 这一段里链路变过 */
        xTaskNotifyWait(0, UINT32_MAX, &bits, wait);
        portENTER_CRITICAL(&s_mux);
        bool link = s_link;
        portEXIT_CRITICAL(&s_mux);
        if (bits & (BIT_LINK_UP | BIT_LINK_DOWN)) retry = retry_first;
        wait = pdMS_TO_TICKS(PING_PERIOD_MS);
        if (!link) {
            negotiated = false;
        } else if (!negotiated || (bits & BIT_LINK_UP)) {
            negotiated = negotiate();
            if (negotiated) {
                retry = retry_first;
            } else {
                const TickType_t cap = pdMS_TO_TICKS(NEGOTIATE_RETRY_MAX_MS);

                wait = retry;
                retry = retry > cap / 2 ? cap : retry * 2;
            }
        } else {
            uint32_t us = 0;
            esp_err_t ret = fm1_session_ping(&us, REQUEST_TIMEOUT);
            if (ret != ESP_OK) ESP_LOGW(TAG, "PING 失败: %s", esp_err_to_name(ret));
        }
    }
}

esp_err_t fm1_session_start(void)
{
    const uint32_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    TaskHandle_t task = NULL;
    bool already;

    portENTER_CRITICAL(&s_mux);
    already = s_ready;
    portEXIT_CRITICAL(&s_mux);
    if (already) return ESP_ERR_INVALID_STATE;
    s_req_mux = xSemaphoreCreateMutexStatic(&s_req_mux_mem);
    s_reply_sem = xSemaphoreCreateBinaryStatic(&s_reply_sem_mem);
    /* 请求要用的互斥量/信号量建好之后才放行请求：此前到达的请求回 ESP_ERR_NOT_ALLOWED */
    portENTER_CRITICAL(&s_mux);
    s_ready = true; /* 任务一启动就可能协商：先置 s_ready，再建任务 */
    portEXIT_CRITICAL(&s_mux);
    if (xTaskCreateWithCaps(session_task, "fm1_session", SESSION_TASK_STACK, NULL, SESSION_TASK_PRIO,
                            &task, MALLOC_CAP_SPIRAM) != pdPASS) {
        portENTER_CRITICAL(&s_mux);
        s_ready = false;
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGE(TAG, "fm1_session 任务创建失败");
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&s_mux);
    s_task = task;
    portEXIT_CRITICAL(&s_mux);
    /* 建任务到登记句柄之间若有链路事件，on_link 还通知不到任务：补一次唤醒自查 */
    xTaskNotify(task, 0, eNoAction);
    ESP_LOGI(TAG, "fm1_session 就绪（栈 %u 字节在 PSRAM）: internal_free %u -> %u 字节", SESSION_TASK_STACK,
             (unsigned)internal_before, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}
