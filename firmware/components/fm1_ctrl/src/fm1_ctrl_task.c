/*
 * sloop-fm1-tab5 — fm1_ctrl 工作壳（接口见 fm1_ctrl_task.h）
 *
 * 任务平时阻塞在任务通知上：入队、解除 HOLD 唤醒它，没有通知时最迟 200ms 醒一次读链路（请求在飞时最迟约 500ms + 100ms 后才读，链路断开的
 * 发现上限 ≈ 800ms）；队列里还有条目且未 HOLD 时不等待（nack 之后通常隔 100ms，除非被入队唤醒）。每轮：
 *  1. 读链路（usb_fm1_get_status 的只读拷贝，不发帧）。链路不在 ⇒ fm1_ctrl_disconnect()：清空并计
 *     dropped_on_disconnect；重连后不续发（初载是 5C-2 的事）。
 *  2. HOLD 置位或队列空 ⇒ 继续等。
 *  3. peek() 取队头：按 kind 经 fm1_session 的对应请求发出（5D-0：参数类之外还有步 / 锁 / 微调 / 填充 /
 *     LIVE op / BK），回复值写进回执后 ack_result()——回执经内核的 result_cb 交给上层（5D-0 Task 4 的 DI-80
 *     回灌；没登记回调就只是弹出）。单请求预算由 fm1_ctrl_request_timeout_ms() 给出：普通请求 500ms，BK LIST/commit
 *     5s、其余 BK 段 1.5s，不小于 fm1_session / 控制台的 400ms——request() 的
 *     timeout 是「等锁 + 发送 + 等回复」的总预算，排在一个 PING 或控制台请求后面时，等锁那一段
 *     不能把预算吃光。BK commit 由编排工作流显式带 NO_RETRY，5s 超时也绝不重发一次可能已经生效的提交。
 *     载荷在锁内拷进任务私有的 s_payload 再发：发送期间不持锁，fm1_ctrl_task_flush() 可以把在飞项
 *     弹出并归还那块。
 *  4. ESP_OK ⇒ ack_result()（带回执）；TIMEOUT / INVALID_RESPONSE 及其余失败 ⇒ nack()（内核按重试上限重发或丢弃，两次
 *     重发之间隔 100ms）；INVALID_STATE / NOT_ALLOWED（链路已断）⇒ disconnect()。
 * 单在飞由 fm1_session 的请求互斥量保证：本任务与 PING、控制台的 FM1 请求排同一条队，这里不加
 * 第二个发送者。内核本身不加锁：所有 fm1_ctrl_* 调用都在本文件的互斥量内（入队/统计/清空来自
 * 调用方任务，peek/ack/nack/disconnect 只来自本任务），发送期间不持锁（最长 500ms）。
 * 载荷块池（5D-0）：带载荷的请求（步写 / BK PUT 的数据）入队时由内核拷进本文件的 PSRAM 块池，条目离开队列
 * 时经 payload_free 钩子归还；池余量是 enqueue_group 整组预检的一部分。
 */
#include "fm1_ctrl_task.h"

#include <string.h>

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
#define BIT_WAKE (1u << 0)

static EXT_RAM_BSS_ATTR sync_req_t s_slots[FM1_CTRL_CAPACITY_DEFAULT];
static EXT_RAM_BSS_ATTR uint32_t s_pool[FM1_CTRL_PAYLOAD_BLOCKS][FM1_CTRL_PAYLOAD_BLOCK_SIZE / sizeof(uint32_t)];
static EXT_RAM_BSS_ATTR fm1_result_t s_result; /* 队头的回执：BK 数据块 256 字节，不放任务栈；只在本任务里用 */
static EXT_RAM_BSS_ATTR uint8_t s_payload[FM1_CTRL_PAYLOAD_BLOCK_SIZE]; /* 队头载荷的私有副本：见 worker_task */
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

/* BK 的偏移：arg[0..2]，7 位、LSB 先（≤ 2 MiB−1；上游 BK 对象最大是 80 KiB 的采样槽） */
static uint32_t bk_off(const sync_req_t *req)
{
    return (uint32_t)req->arg[0] | (uint32_t)req->arg[1] << 7 | (uint32_t)req->arg[2] << 14;
}

static TickType_t request_timeout(const sync_req_t *req)
{
    return pdMS_TO_TICKS(fm1_ctrl_request_timeout_ms(req));
}

/* 按 kind 发送队头；成功时回执写进 s_result。失败时上层不看 s_result，但会话函数失败时不出参不一定写过，
 * 所以出参先清零（否则 s_result.value 会被赋上未初始化的回显） */
static esp_err_t send(const sync_req_t *req)
{
    uint8_t replied_engine = 0, rc = 0; /* rc：LOCK_SET / BK 的协议层结果 */
    int8_t nudge = 0;
    uint8_t cond = 0;
    esp_err_t ret;
    const bool write = (req->flags & SYNC_REQ_WRITE) != 0;

    memset(&s_result, 0, sizeof s_result);
    s_result.ok = true;
    switch (req->kind) {
    case SYNC_REQ_GET:
        return fm1_session_get(req->scope, req->id, &s_result.value, request_timeout(req));
    case SYNC_REQ_SET:
        return fm1_session_set(req->scope, req->id, req->value, &s_result.value, request_timeout(req));
    case SYNC_REQ_TRACK_PARAM:
        return fm1_session_track_param(req->scope, req->id, req->value, &s_result.value, request_timeout(req));
    case SYNC_REQ_TRACK:
        return fm1_session_track(req->scope, &s_result.byte, request_timeout(req));
    case SYNC_REQ_TRACK_MIX:
        return fm1_session_track_mix_set(req->scope, req->value, req->id, &s_result.u.mix, request_timeout(req));
    case SYNC_REQ_PRESET:
        return fm1_session_preset(req->scope, req->id, &replied_engine, &s_result.byte, request_timeout(req));
    case SYNC_REQ_LIVE:
        return fm1_session_live_key(req->scope, req->id, (uint8_t)req->value, &s_result.u.live, request_timeout(req));
    case SYNC_REQ_STEP:
        return write ? fm1_session_track_step_set(req->scope, req->id, req->payload, &s_result.u.step, request_timeout(req))
                     : fm1_session_track_step_get(req->scope, req->id, &s_result.u.step, request_timeout(req));
    case SYNC_REQ_DRUM_STEP:
        return write ? fm1_session_drum_step_set(req->id, req->payload, &s_result.u.drum, request_timeout(req))
                     : fm1_session_drum_step_get(req->id, &s_result.u.drum, request_timeout(req));
    case SYNC_REQ_MICRO:
        if (!write) return fm1_session_micro_get(req->scope, &s_result.u.micro, request_timeout(req));
        ret = fm1_session_micro_set(req->scope, req->id, (int8_t)req->value, &nudge, request_timeout(req));
        s_result.value = nudge;
        return ret;
    case SYNC_REQ_FILL:
        if (!write) return fm1_session_fill_get(req->scope, &s_result.u.fill, request_timeout(req));
        ret = fm1_session_fill_set(req->scope, req->id, (uint8_t)req->value, &cond, request_timeout(req));
        s_result.value = cond;
        return ret;
    case SYNC_REQ_LOCK:
        if (!write) return fm1_session_lock_get(req->scope, &s_result.u.lock, request_timeout(req));
        ret = fm1_session_lock_set(req->scope, req->id, req->arg[0], req->arg[1] != 0, req->value, &rc,
                                   &s_result.u.lock, request_timeout(req));
        s_result.byte = rc;
        return ret;
    case SYNC_REQ_LIVE_OP:
        if (req->payload != NULL) /* 长参数表（chain）：载荷是全部参数，个数在 value */
            return fm1_session_live(req->scope, req->payload, (size_t)req->value, &s_result.u.live, request_timeout(req));
        return fm1_session_live(req->scope, req->arg, req->id, &s_result.u.live, request_timeout(req));
    case SYNC_REQ_NOTE:
        /* 5D-2：演奏音符走原始 USB-MIDI 包（不是 SysEx），设备不回回复——发完就是完成，由调用方
         * ack_result 立刻弹出。channel 1..16 在 scope、音高在 id、力度在 value、arg[0] = on/off */
        return usb_fm1_send_note(req->scope, req->id, (uint8_t)req->value, req->arg[0] != 0, request_timeout(req));
    case SYNC_REQ_BK:
        switch (req->scope) {
        case SYNC_BK_LIST: /* rc：LIST / GET 在 byte 与 u.bk 里各有一份；PUT 各段只在 byte（u.bk 不填） */
            ret = fm1_session_bk_list(&s_result.u.bk, request_timeout(req));
            s_result.byte = s_result.u.bk.list.rc;
            return ret;
        case SYNC_BK_GET:
            ret = fm1_session_bk_get(req->id, bk_off(req), (uint16_t)req->value, &s_result.u.bk, request_timeout(req));
            s_result.byte = s_result.u.bk.get.rc;
            return ret;
        case SYNC_BK_PUT_BEGIN: {
            const sync_bk_begin_t *begin = req->payload;
            return fm1_session_bk_put_begin(req->id, begin->len, begin->crc, &s_result.byte, request_timeout(req));
        }
        case SYNC_BK_PUT_DATA:
            return fm1_session_bk_put_data(req->id, bk_off(req), req->payload, (size_t)req->value, &s_result.byte,
                                           request_timeout(req));
        default: /* SYNC_BK_PUT_END */
            return fm1_session_bk_put_end(req->id, req->value == SYNC_BK_COMMIT, &s_result.byte, request_timeout(req));
        }
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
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

        xTaskNotifyWait(0, UINT32_MAX, &bits, wait);
        wait = pdMS_TO_TICKS(LINK_POLL_MS);
        xSemaphoreTake(s_mux, portMAX_DELAY);
        bool link = link_up();
        if (!link) {
            dropped = drop_all();
        } else if (!s_hold) {
            const sync_req_t *head = fm1_ctrl_peek();
            have = head != NULL;
            if (have) {
                size_t size;
                req = *head;
                /* 载荷块归队列所有：发送期间（不持锁）fm1_ctrl_task_flush() 可以把在飞项弹出并归还这块。
                 * 这里在锁内拷一份，之后只发副本 */
                if (head->payload != NULL && fm1_ctrl_payload_size(head, &size)) {
                    memcpy(s_payload, head->payload, size);
                    req.payload = s_payload;
                }
            }
        }
        xSemaphoreGive(s_mux);
        if (dropped != 0) {
            ESP_LOGW(TAG, "链路断开：丢弃 %u 条待发请求", (unsigned)dropped);
        }
        if (!have) continue;

        esp_err_t ret = send(&req);

        bool again = false; /* nack 之后：下一条（多半是重发）隔 RETRY_DELAY_MS 再 peek */
        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (ret == ESP_OK) {
            fm1_ctrl_ack_result(&s_result);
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
    const fm1_ctrl_cfg_t cfg = {.slots = s_slots,
                                .capacity = FM1_CTRL_CAPACITY_DEFAULT,
                                .retry_limit = FM1_CTRL_RETRY_DEFAULT,
                                .payload_free = fm1_ctrl_payload_free};
    const fm1_ctrl_pool_cfg_t pool = {.blocks = s_pool,
                                      .block_size = FM1_CTRL_PAYLOAD_BLOCK_SIZE,
                                      .count = FM1_CTRL_PAYLOAD_BLOCKS};
    const uint32_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    TaskHandle_t task = NULL;

    if (s_mux == NULL) s_mux = xSemaphoreCreateMutexStatic(&s_mux_mem);
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool already = s_task != NULL;
    xSemaphoreGive(s_mux);
    if (already) return ESP_ERR_INVALID_STATE;
    fm1_ctrl_init(&cfg);
    fm1_ctrl_payload_init(&pool);
    if (xTaskCreateWithCaps(worker_task, "fm1_ctrl", CTRL_TASK_STACK, NULL, CTRL_TASK_PRIO, &task,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "fm1_ctrl 任务创建失败");
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_task = task;
    xSemaphoreGive(s_mux);
    xTaskNotify(task, BIT_WAKE, eSetBits);
    ESP_LOGI(TAG, "fm1_ctrl 工作壳就绪（栈 %u 字节在 PSRAM，队列 %u 条 + 载荷池 %u×%u 字节在 PSRAM）: internal_free %u -> %u 字节",
             CTRL_TASK_STACK, (unsigned)FM1_CTRL_CAPACITY_DEFAULT, (unsigned)FM1_CTRL_PAYLOAD_BLOCKS,
             (unsigned)FM1_CTRL_PAYLOAD_BLOCK_SIZE, (unsigned)internal_before,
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
    /* 整组预检（持锁期间没有其它入队者；容量 / 字段 / 载荷池余量由内核一并查）：部分组会让「先 TRACK 再 SET」
     * 落成只换了轨；带载荷的组还会占着块却发不出去。 */
    if (!fm1_ctrl_enqueue_group(reqs, n)) goto out;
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
