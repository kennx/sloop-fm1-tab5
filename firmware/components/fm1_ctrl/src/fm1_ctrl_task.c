/*
 * sloop-fm1-tab5 — fm1_ctrl 工作壳（接口见 fm1_ctrl_task.h）
 *
 * 任务平时阻塞在任务通知上：入队、解除 HOLD 唤醒它，没有通知时最迟 200ms 醒一次读链路（请求在飞时最迟约 500ms + 100ms 后才读，链路断开的
 * 发现上限 ≈ 800ms）；队列里还有条目且未 HOLD 时不等待（nack 之后通常隔 100ms，除非被入队唤醒）。每轮：
 *  1. 读链路（usb_fm1_get_status 的只读拷贝，不发帧）。链路不在 ⇒ fm1_ctrl_disconnect()：清空并计
 *     dropped_on_disconnect；重连后不续发（初载是 5C-2 的事）。
 *  2. HOLD 置位或队列空 ⇒ 继续等。
 *  3. peek() 取队头：SET 经 fm1_session_set、GET 经 fm1_session_get 发出，回复值只用于 ack（快照
 *     消费是 5C-2 的事）。单请求预算 500ms，不小于 fm1_session / 控制台的 400ms——request() 的
 *     timeout 是「等锁 + 发送 + 等回复」的总预算，排在一个 PING 或控制台请求后面时，等锁那一段
 *     不能把预算吃光。
 *  4. ESP_OK ⇒ ack()；TIMEOUT / INVALID_RESPONSE 及其余失败 ⇒ nack()（内核按重试上限重发或丢弃，两次
 *     重发之间隔 100ms）；INVALID_STATE / NOT_ALLOWED（链路已断）⇒ disconnect()。
 * 单在飞由 fm1_session 的请求互斥量保证：本任务与 PING、控制台的 FM1 请求排同一条队，这里不加
 * 第二个发送者。内核本身不加锁：所有 fm1_ctrl_* 调用都在本文件的互斥量内（入队/统计/清空来自
 * 调用方任务，peek/ack/nack/disconnect 只来自本任务），发送期间不持锁（最长 500ms）。
 */
#include "fm1_ctrl_task.h"

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fm1_session.h"
#include "usb_fm1.h"

static const char *TAG = "fm1_ctrl";

#define CTRL_TASK_STACK 4096
#define CTRL_TASK_PRIO 3 /* 低于音频（5）与 fm1_session / 输入任务（4），高于 autosave（1） */
#define LINK_POLL_MS 200       /* 没有通知时的最长等待：链路断开最迟这么久被发现 */
#define RETRY_DELAY_MS 100     /* nack 之后到下一次 peek 的间隔（期间有入队会提前唤醒） */
#define REQUEST_TIMEOUT pdMS_TO_TICKS(500)
#define BIT_WAKE (1u << 0)

static EXT_RAM_BSS_ATTR sync_req_t s_slots[FM1_CTRL_CAPACITY_DEFAULT];
static StaticSemaphore_t s_mux_mem;
static SemaphoreHandle_t s_mux; /* start() 里建；其它接口看到空 = 还没启动过 */
static TaskHandle_t s_task;     /* s_mux 保护；非空 = 已启动 */
static bool s_hold;             /* s_mux 保护 */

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

/* 调用方持 s_mux；返回丢掉的条数 */
static size_t drop_all(void)
{
    const size_t n = fm1_ctrl_queue_len();

    fm1_ctrl_disconnect();
    return n;
}

static void worker_task(void *arg)
{
    TickType_t wait = 0; /* 启动先自查一次：链路与队列可能在本任务建好之前就绪 */

    for (;;) {
        uint32_t bits;
        sync_req_t req;
        bool have = false;
        size_t dropped = 0;
        esp_err_t ret;

        xTaskNotifyWait(0, UINT32_MAX, &bits, wait);
        wait = pdMS_TO_TICKS(LINK_POLL_MS);
        xSemaphoreTake(s_mux, portMAX_DELAY);
        bool link = link_up();
        if (!link) {
            dropped = drop_all();
        } else if (!s_hold) {
            const sync_req_t *head = fm1_ctrl_peek();
            have = head != NULL;
            if (have) req = *head;
        }
        xSemaphoreGive(s_mux);
        if (dropped != 0) {
            ESP_LOGW(TAG, "链路断开：丢弃 %u 条待发请求", (unsigned)dropped);
        }
        if (!have) continue;

        int16_t value;
        uint8_t selected, replied_engine, replied_preset;
        edp_track_mix_t mix;
        edp_live_t live;
        switch (req.kind) {
        case SYNC_REQ_GET:
            ret = fm1_session_get(req.scope, req.id, &value, REQUEST_TIMEOUT);
            break;
        case SYNC_REQ_SET:
            ret = fm1_session_set(req.scope, req.id, req.value, &value, REQUEST_TIMEOUT);
            break;
        case SYNC_REQ_TRACK_PARAM:
            ret = fm1_session_track_param(req.scope, req.id, req.value, &value, REQUEST_TIMEOUT);
            break;
        case SYNC_REQ_TRACK:
            ret = fm1_session_track(req.scope, &selected, REQUEST_TIMEOUT);
            break;
        case SYNC_REQ_TRACK_MIX:
            ret = fm1_session_track_mix_set(req.scope, req.value, req.id, &mix, REQUEST_TIMEOUT);
            break;
        case SYNC_REQ_PRESET:
            ret = fm1_session_preset(req.scope, req.id, &replied_engine, &replied_preset, REQUEST_TIMEOUT);
            break;
        case SYNC_REQ_LIVE:
            ret = fm1_session_live_key(req.scope, req.id, (uint8_t)req.value, &live, REQUEST_TIMEOUT);
            break;
        default:
            ret = ESP_ERR_NOT_SUPPORTED;
            break;
        }

        bool again = false; /* nack 之后：下一条（多半是重发）隔 RETRY_DELAY_MS 再 peek */
        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (ret == ESP_OK) {
            fm1_ctrl_ack();
        } else if (ret == ESP_ERR_INVALID_STATE || ret == ESP_ERR_NOT_ALLOWED) {
            dropped = drop_all();
        } else {
            fm1_ctrl_nack();
            again = true;
        }
        /* 入队通知是一个累积位：一批入队只唤醒一次，后面排着的条目要靠自己接着发 */
        if (fm1_ctrl_queue_len() != 0 && !s_hold) wait = pdMS_TO_TICKS(again ? RETRY_DELAY_MS : 0);
        xSemaphoreGive(s_mux);
        if (dropped != 0) {
            ESP_LOGW(TAG, "发送失败（%s）：丢弃 %u 条待发请求", esp_err_to_name(ret), (unsigned)dropped);
        }
    }
}

esp_err_t fm1_ctrl_task_start(void)
{
    const fm1_ctrl_cfg_t cfg = {
        .slots = s_slots, .capacity = FM1_CTRL_CAPACITY_DEFAULT, .retry_limit = FM1_CTRL_RETRY_DEFAULT};
    const uint32_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    TaskHandle_t task = NULL;

    if (s_mux == NULL) s_mux = xSemaphoreCreateMutexStatic(&s_mux_mem);
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool already = s_task != NULL;
    xSemaphoreGive(s_mux);
    if (already) return ESP_ERR_INVALID_STATE;
    fm1_ctrl_init(&cfg);
    if (xTaskCreateWithCaps(worker_task, "fm1_ctrl", CTRL_TASK_STACK, NULL, CTRL_TASK_PRIO, &task,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "fm1_ctrl 任务创建失败");
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_task = task;
    xSemaphoreGive(s_mux);
    xTaskNotify(task, BIT_WAKE, eSetBits);
    ESP_LOGI(TAG, "fm1_ctrl 工作壳就绪（栈 %u 字节在 PSRAM，队列 %u 条在 PSRAM）: internal_free %u -> %u 字节",
             CTRL_TASK_STACK, (unsigned)FM1_CTRL_CAPACITY_DEFAULT, (unsigned)internal_before,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}

bool fm1_ctrl_task_enqueue(const sync_req_t *req)
{
    return fm1_ctrl_task_enqueue_group(req, 1);
}

bool fm1_ctrl_task_enqueue_group(const sync_req_t *reqs, size_t n)
{
    bool ok = false;

    if (reqs == NULL || n == 0) return false;
    if (!lock_started()) return false;
    if (!link_up()) goto out;
    /* 整组预检（持锁期间没有其它入队者）：部分组会让「先 TRACK 再 SET」落成只换了轨。 */
    if (fm1_ctrl_queue_len() + n > FM1_CTRL_CAPACITY_DEFAULT) goto out;
    for (size_t i = 0; i < n; i++) {
        if (!fm1_ctrl_enqueue(&reqs[i])) goto out;
    }
    ok = true;
    xTaskNotify(s_task, BIT_WAKE, eSetBits);
out:
    xSemaphoreGive(s_mux);
    return ok;
}

esp_err_t fm1_ctrl_task_stats(fm1_ctrl_stats_t *out, size_t *queue_len)
{
    if (!lock_started()) return ESP_ERR_INVALID_STATE;
    fm1_ctrl_stats(out);
    *queue_len = fm1_ctrl_queue_len();
    xSemaphoreGive(s_mux);
    return ESP_OK;
}

size_t fm1_ctrl_task_flush(void)
{
    if (!lock_started()) return 0;
    size_t n = fm1_ctrl_flush();
    xSemaphoreGive(s_mux);
    return n;
}

void fm1_ctrl_task_set_hold(bool on)
{
    TaskHandle_t task = NULL;

    if (!lock_started()) return;
    s_hold = on;
    if (!on) task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}
