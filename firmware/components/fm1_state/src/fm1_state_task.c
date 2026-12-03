/*
 * sloop-fm1-tab5 — fm1_state 工作壳（接口见 fm1_state_task.h）
 *
 * 任务阻塞在任务通知上（SYNC LOAD 之外没有人通知它；push 到达会唤醒它），最迟一个 LIVE 轮询周期醒一次
 * （live.playing ⇒ 125ms = 8Hz，否则 1000ms = 1Hz）。每轮：
 *  1. 读链路（usb_fm1_get_status 的只读拷贝）与 INFO 缓存。链路不在 ⇒ fm1_state_mark_stale（valid=0、
 *     stale=1，已是这样就不重复写）；链路在且 INFO 有效 ⇒ 看 2。
 *  2. 需要初载（快照无效、need_reload、push 的 RELOAD）⇒ load_all()。初载失败 ⇒ 下一轮（≥1000ms 后）再试。
 *  3. 快照有效 ⇒ 到了轮询时刻就发一次 LIVE(op 0)，预算 400ms（与会话 PING 的 400ms 相同：本任务优先级
 *     低于 fm1_session，释放请求互斥时 PING 先拿到，不会被一串请求挤掉）。
 * 初载顺序（spec §3.4）：DUMP → 其余三轨 TRACK_DUMP → TRACK_MIX ×4 → LIVE(op 0)，共 9 次请求。DUMP 不带
 * 轨号：选中轨取上一份快照的 live.sel（冷启动为 0），LIVE 到手后不符就补一次该轨的 TRACK_DUMP；全部请求
 * 成功后才在锁内一次性写入快照——读到的要么是旧快照要么是整份新快照。
 * 快照的写入（apply_* / begin_load / end_load / push）都在 s_mux 内，请求期间不持锁（最长 400ms）；push 回调
 * 跑在 fm1_cli 任务上下文，只取锁、应用一条 push、唤醒本任务。读取（fm1_state_task_copy）无锁协议见
 * fm1_state.h。本壳对 FM-1 只读：不发 SET、不发 LIVE op≠0。
 */
#include "fm1_state_task.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fm1_session.h"
#include "usb_fm1.h"

static const char *TAG = "fm1_state";

#define STATE_TASK_STACK 6144
#define STATE_TASK_PRIO 3 /* 同 fm1_ctrl：低于音频（5）与 fm1_session / 输入任务（4） */
#define LIVE_PERIOD_PLAYING_MS 125 /* 8 Hz */
#define LIVE_PERIOD_IDLE_MS 1000   /* 1 Hz */
#define LOAD_RETRY_MS 1000         /* 初载失败后到下一次尝试的最短间隔 */
#define REQUEST_TIMEOUT pdMS_TO_TICKS(400)
#define BIT_WAKE (1u << 0)

static EXT_RAM_BSS_ATTR fm1_state_t s_state;
static StaticSemaphore_t s_mux_mem, s_load_mux_mem;
static SemaphoreHandle_t s_mux;      /* 快照写入互斥；start() 里建，其它接口看到空 = 还没启动过 */
static SemaphoreHandle_t s_load_mux; /* 初载互斥：工作壳与 SYNC LOAD 同一时刻只跑一份 */
static TaskHandle_t s_task;          /* s_mux 保护；非空 = 已启动 */

/* 持锁并确认已启动。返回 false（且不持锁）= 工作壳还没建：控制台比 main 里的启动点早起 */
static bool lock_started(void)
{
    if (s_mux == NULL) return false;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (s_task != NULL) return true;
    xSemaphoreGive(s_mux);
    return false;
}

static bool link_up(void)
{
    usb_fm1_status_t st;

    usb_fm1_get_status(&st);
    return st.link;
}

static const char *step_name(fm1_state_load_step_t step)
{
    switch (step) {
    case FM1_STATE_STEP_NONE: return "none";
    case FM1_STATE_STEP_DUMP: return "dump";
    case FM1_STATE_STEP_TRACK_DUMP: return "track_dump";
    case FM1_STATE_STEP_TRACK_MIX: return "track_mix";
    case FM1_STATE_STEP_LIVE: return "live";
    default: return "?";
    }
}

static bool playing_now(void)
{
    bool playing;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    playing = (s_state.live.flags & EDP_LIVE_F_PLAYING) != 0;
    xSemaphoreGive(s_mux);
    return playing;
}

static TickType_t live_period(void)
{
    return pdMS_TO_TICKS(playing_now() ? LIVE_PERIOD_PLAYING_MS : LIVE_PERIOD_IDLE_MS);
}

/* 一次完整初载（见文件头）。*step = 失败步（成功 = NONE）；返回第一个失败请求的错误码 */
static esp_err_t load_all(fm1_state_load_step_t *step)
{
    fm1_info_t info;
    fm1_state_info_t sinfo;
    edp_dump_t dump;
    edp_track_dump_t td[FM1_STATE_NTRK];
    edp_track_mix_t mix[FM1_STATE_NTRK];
    edp_live_t live;
    bool td_have[FM1_STATE_NTRK] = {false};
    uint8_t sel_hint, t;
    esp_err_t ret;

    *step = FM1_STATE_STEP_NONE;
    fm1_session_info_cached(&info);
    if (!info.valid) return ESP_ERR_INVALID_STATE;
    if (info.p_count > FM1_STATE_P_COUNT || info.g_count > FM1_STATE_G_COUNT || info.ntrk != FM1_STATE_NTRK) {
        /* 版本不一致：不做旧版映射（5C-3 的版本门；fm1_session 已按 need_upgrade 告警） */
        ESP_LOGW(TAG, "INFO 维数与本地不符：p_count=%u g_count=%u ntrk=%u（支持 %u/%u/%u）",
                 (unsigned)info.p_count, (unsigned)info.g_count, (unsigned)info.ntrk,
                 (unsigned)FM1_STATE_P_COUNT, (unsigned)FM1_STATE_G_COUNT, (unsigned)FM1_STATE_NTRK);
        *step = FM1_STATE_STEP_DUMP;
        xSemaphoreTake(s_mux, portMAX_DELAY);
        fm1_state_begin_load(&s_state);
        fm1_state_end_load(&s_state, false, *step);
        xSemaphoreGive(s_mux);
        return ESP_ERR_NOT_SUPPORTED;
    }

    xSemaphoreTake(s_load_mux, portMAX_DELAY);
    xSemaphoreTake(s_mux, portMAX_DELAY);
    sel_hint = s_state.live.sel < FM1_STATE_NTRK ? s_state.live.sel : 0;
    fm1_state_begin_load(&s_state);
    sinfo.valid = true;
    memcpy(sinfo.version, info.version, sizeof sinfo.version);
    sinfo.nengines = info.nengines;
    sinfo.p_count = info.p_count;
    sinfo.g_count = info.g_count;
    sinfo.ntrk = info.ntrk;
    sinfo.proto = info.proto;
    fm1_state_set_info(&s_state, &sinfo);
    xSemaphoreGive(s_mux);

    ret = fm1_session_dump(&dump, REQUEST_TIMEOUT);
    if (ret != ESP_OK) *step = FM1_STATE_STEP_DUMP;
    for (t = 0; t < FM1_STATE_NTRK && ret == ESP_OK; t++) {
        if (t == sel_hint) continue; /* 选中轨已在 DUMP 里 */
        ret = fm1_session_track_dump(t, &td[t], REQUEST_TIMEOUT);
        if (ret == ESP_OK) td_have[t] = true; else *step = FM1_STATE_STEP_TRACK_DUMP;
    }
    for (t = 0; t < FM1_STATE_NTRK && ret == ESP_OK; t++) {
        ret = fm1_session_track_mix_get(t, &mix[t], REQUEST_TIMEOUT);
        if (ret != ESP_OK) *step = FM1_STATE_STEP_TRACK_MIX;
    }
    if (ret == ESP_OK) {
        ret = fm1_session_live_status(&live, REQUEST_TIMEOUT);
        if (ret != ESP_OK) *step = FM1_STATE_STEP_LIVE;
    }
    if (ret == ESP_OK && live.sel >= FM1_STATE_NTRK) { /* 回显选中轨越界：回复内容不符 */
        ret = ESP_ERR_INVALID_RESPONSE;
        *step = FM1_STATE_STEP_LIVE;
    }
    if (ret == ESP_OK && live.sel != sel_hint) { /* 选中轨在两次读之间变了：补该轨的 TRACK_DUMP */
        ret = fm1_session_track_dump(live.sel, &td[live.sel], REQUEST_TIMEOUT);
        if (ret == ESP_OK) td_have[live.sel] = true; else *step = FM1_STATE_STEP_TRACK_DUMP;
    }

    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (ret == ESP_OK) {
        bool ok = fm1_state_apply_dump(&s_state, &dump, live.sel);
        for (t = 0; t < FM1_STATE_NTRK; t++) {
            if (td_have[t]) ok = fm1_state_apply_track_dump(&s_state, &td[t]) && ok;
        }
        for (t = 0; t < FM1_STATE_NTRK; t++) {
            ok = fm1_state_apply_track_mix(&s_state, &mix[t]) && ok;
        }
        ok = fm1_state_apply_live(&s_state, &live) && ok;
        fm1_state_end_load(&s_state, ok, FM1_STATE_STEP_LIVE); /* 维数已在上面拦：这里的 ok 恒为真 */
    } else {
        fm1_state_end_load(&s_state, false, *step);
    }
    xSemaphoreGive(s_mux);
    xSemaphoreGive(s_load_mux);
    return ret;
}

static void worker_task(void *arg)
{
    TickType_t last_live = 0; /* 上一次 LIVE（含初载末尾那次）的时刻 */
    TickType_t wait = 0;      /* 启动先自查一次：链路可能在本任务建好之前就已建立 */

    for (;;) {
        uint32_t bits;
        fm1_info_t info;
        bool link, info_ok, valid = false, need = false, failed = false;

        xTaskNotifyWait(0, UINT32_MAX, &bits, wait);
        link = link_up();
        fm1_session_info_cached(&info);
        info_ok = info.valid;

        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (!link) {
            if (s_state.valid || !s_state.stale) fm1_state_mark_stale(&s_state);
        } else if (info_ok) {
            bool reload = s_state.need_reload;
            if (reload) fm1_state_clear_reload(&s_state); /* 初载期间再来的 RELOAD 会重新置位 */
            need = !s_state.valid || reload;
        }
        valid = s_state.valid;
        xSemaphoreGive(s_mux);

        if (need) {
            fm1_state_load_step_t step;
            esp_err_t ret = load_all(&step);
            if (ret == ESP_OK) {
                ESP_LOGI(TAG, "初载完成: sel=%u engine=%u preset=%u bpm=%d playing=%d",
                         (unsigned)s_state.live.sel, (unsigned)s_state.tracks[s_state.live.sel].engine,
                         (unsigned)s_state.tracks[s_state.live.sel].preset, s_state.live.bpm,
                         (s_state.live.flags & EDP_LIVE_F_PLAYING) != 0);
            } else {
                ESP_LOGW(TAG, "初载失败: %s step=%s", esp_err_to_name(ret), step_name(step));
                failed = true;
            }
            valid = ret == ESP_OK;
            last_live = xTaskGetTickCount();
        }

        /* 轮询时刻与等待时长：链路在、INFO 有效、快照有效才轮询；初载失败 ⇒ 至少 LOAD_RETRY_MS 后再试；
         * 没有链路 / INFO / 有效快照 ⇒ 1s 后再看（链路断开的发现上限 ≈ 1s + USB 枚举时间） */
        TickType_t now = xTaskGetTickCount();
        wait = pdMS_TO_TICKS(LIVE_PERIOD_IDLE_MS);
        if (link && info_ok && valid) {
            if ((TickType_t)(now - last_live) >= live_period()) {
                edp_live_t live;
                if (fm1_session_live_status(&live, REQUEST_TIMEOUT) == ESP_OK) {
                    xSemaphoreTake(s_mux, portMAX_DELAY);
                    fm1_state_apply_live(&s_state, &live);
                    xSemaphoreGive(s_mux);
                }
                last_live = xTaskGetTickCount();
                now = last_live;
            }
            const TickType_t left = live_period() - (TickType_t)(now - last_live);
            wait = failed ? pdMS_TO_TICKS(LOAD_RETRY_MS) : (left > 0 ? left : 1);
        }
    }
}

/* fm1_cli 任务上下文（fm1_session_on_frame）：只应用一条 push 并唤醒工作壳，不阻塞、不打日志 */
static void on_push(const edp_push_t *push, void *user)
{
    TaskHandle_t task = NULL;

    (void)user;
    if (s_mux == NULL) return;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    fm1_state_apply_push(&s_state, push);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

esp_err_t fm1_state_task_start(void)
{
    const uint32_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    TaskHandle_t task = NULL;

    if (s_mux == NULL) {
        s_mux = xSemaphoreCreateMutexStatic(&s_mux_mem);
        s_load_mux = xSemaphoreCreateMutexStatic(&s_load_mux_mem);
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool already = s_task != NULL;
    xSemaphoreGive(s_mux);
    if (already) return ESP_ERR_INVALID_STATE;
    if (xTaskCreateWithCaps(worker_task, "fm1_state", STATE_TASK_STACK, NULL, STATE_TASK_PRIO, &task,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "fm1_state 任务创建失败");
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_task = task;
    xSemaphoreGive(s_mux);
    fm1_session_set_push_cb(on_push, NULL);
    xTaskNotify(task, BIT_WAKE, eSetBits);
    ESP_LOGI(TAG, "fm1_state 工作壳就绪（栈 %u 字节、快照 %u 字节在 PSRAM）: internal_free %u -> %u 字节",
             STATE_TASK_STACK, (unsigned)sizeof s_state, (unsigned)internal_before,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}

bool fm1_state_task_copy(fm1_state_t *out)
{
    bool ok;

    if (!lock_started()) return false;
    ok = fm1_state_copy(&s_state, out);
    xSemaphoreGive(s_mux);
    return ok;
}

esp_err_t fm1_state_task_load(fm1_state_load_step_t *step)
{
    esp_err_t ret;

    if (step == NULL || !lock_started()) return ESP_ERR_INVALID_STATE;
    xSemaphoreGive(s_mux); /* load_all 自己取 s_mux（非递归）：不能带着它进去 */
    ret = load_all(step);
    return ret;
}

void fm1_state_task_clear_reload(void)
{
    if (!lock_started()) return;
    fm1_state_clear_reload(&s_state);
    xSemaphoreGive(s_mux);
}
