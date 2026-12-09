/*
 * sloop_rec — 生命周期、状态快照与监听混音
 *
 * 采集任务（uac.c）把 UAC 读到的字节交给 rec_capture_feed()；音频任务在
 * sloop_core_render() 之后调 sloop_rec_mix() 把环里的帧加进同一块。
 * 单生产（采集任务）/ 单消费（音频任务），环本身无锁（ring.c）；下面的计数块
 * 用 portMUX 保护（临界区只有几次加减，音频路径不取锁）。
 */
#include "rec_internal.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "portmacro.h"

static const char *TAG = "sloop_rec";

#define REC_MIX_CHUNK 256u /* = sloop_hal 的渲染块；混音缓冲一帧 4B */
/* 监听起流前的环预填：46 ms @44.1k。消费端不追空环，避免与 UAC 分段读的抖动
 * 撞出周期性欠载（Task 29 的 SRC 填充度微调仍负责长期双时钟漂移）。 */
#define REC_PRIME_FRAMES 2048u
#define REC_PRIME_TIMEOUT_MS 300

static rec_ring_t s_ring;
static uint8_t *s_ring_mem;
static int16_t *s_mix_buf;
static bool s_inited;
static bool s_alloc_failed;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_monitoring; /* 消费端（音频任务）在读环 */
static volatile bool s_ring_on;    /* 采集端在写环（监听请求已打开，含预填阶段） */
static volatile bool s_recording;
static uint32_t s_frames; /* 本次 take 的累计（监控1/录音1期间的采集帧） */
static uint32_t s_bytes;
static uint16_t s_peak[2];

static void take_reset_locked(void)
{
    s_frames = 0;
    s_bytes = 0;
    s_peak[0] = 0;
    s_peak[1] = 0;
}

esp_err_t sloop_rec_init(void)
{
    if (s_inited) return ESP_OK;
    if (s_ring_mem == NULL) {
        s_ring_mem = heap_caps_malloc(REC_RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_mix_buf == NULL) {
        s_mix_buf = heap_caps_malloc(REC_MIX_CHUNK * REC_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_ring_mem == NULL || s_mix_buf == NULL) {
        ESP_LOGE(TAG, "PSRAM 采集环/混音缓冲分配失败（ring=%p mix=%p）", (void *)s_ring_mem, (void *)s_mix_buf);
        s_alloc_failed = true;
        return ESP_ERR_NO_MEM;
    }
    rec_ring_init(&s_ring, s_ring_mem, REC_RING_BYTES, REC_FRAME_BYTES);
    s_alloc_failed = false;

    esp_err_t ret = rec_uac_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UAC 客户端初始化失败: %s", esp_err_to_name(ret));
        return ret;
    }
    s_inited = true;
    ESP_LOGI(TAG, "采集环 %u B（%.2f s @44.1k 立体声 16-bit）", (unsigned)REC_RING_BYTES,
             (double)REC_RING_BYTES / (SLOOP_REC_OUT_RATE * REC_FRAME_BYTES));
    return ESP_OK;
}

void sloop_rec_state(sloop_rec_state_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    rec_uac_stream_t st;
    rec_uac_stream(&st);
    out->rate = st.rate;
    out->channels = st.channels;
    out->bits = st.bits;
    out->uac = (s_alloc_failed || s_ring_mem == NULL) ? 2u : st.uac;
    out->monitoring = s_monitoring ? 1u : 0u;
    out->recording = s_recording ? 1u : 0u;
    portENTER_CRITICAL(&s_lock);
    out->frames = s_frames;
    out->bytes = s_bytes;
    out->peak[0] = s_peak[0];
    out->peak[1] = s_peak[1];
    portEXIT_CRITICAL(&s_lock);
    out->gr_db = 0;
    out->clip = 0;
    out->xrun = st.xrun;
    out->under = rec_ring_under_events(&s_ring);
    out->over = rec_ring_over_frames(&s_ring);
    out->file = "";
}

esp_err_t sloop_rec_monitor(bool on)
{
    if (!on) {
        s_monitoring = false;
        s_ring_on = false;
        return ESP_OK;
    }
    if (s_monitoring) return ESP_OK; /* 幂等：已在监听就不再复位/预填 */
    if (s_ring_mem == NULL) return ESP_ERR_INVALID_STATE;
    rec_uac_stream_t st;
    rec_uac_stream(&st);
    if (st.uac != 1) return ESP_ERR_INVALID_STATE;
    /* Task 28 的混音只做 44.1k / 立体声 / 16-bit 直通；其它形态要 SRC 或格式转换
     * （Task 29 起），先拒绝而不是把错帧送进音频块。 */
    if (st.rate != SLOOP_REC_OUT_RATE || st.channels != 2 || st.bits != 16) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    /* 先停两侧再复位：环的 head/tail 只有各自的写者能安全推进，复位期间不能让
     * 采集任务还在写、音频任务还在读。1 tick（10ms）> 一个渲染块（5.8ms）。 */
    s_monitoring = false;
    s_ring_on = false;
    vTaskDelay(1);
    rec_ring_reset(&s_ring);
    portENTER_CRITICAL(&s_lock);
    take_reset_locked();
    portEXIT_CRITICAL(&s_lock);
    /* 预填：先让采集端写、消费端不读；攒到 REC_PRIME_FRAMES 再开消费。环空时
     * 消费端每块都欠载（实测起流 10 s 内 4–5 次），预填后 steady-state 为 0。 */
    s_ring_on = true;
    /* tick = 10 ms（CONFIG_FREERTOS_HZ=100）：pdMS_TO_TICKS(2) == 0 会变成忙等。 */
    for (uint32_t ticks = 0; ticks < REC_PRIME_TIMEOUT_MS / 10u; ticks++) {
        if (rec_ring_level_frames(&s_ring) >= REC_PRIME_FRAMES) break;
        vTaskDelay(1);
    }
    rec_ring_clear_counters(&s_ring);
    portENTER_CRITICAL(&s_lock);
    take_reset_locked();
    portEXIT_CRITICAL(&s_lock);
    s_monitoring = true;
    return ESP_OK;
}

esp_err_t sloop_rec_record(bool on)
{
    if (!on) {
        s_recording = false;
        return ESP_OK;
    }
    if (s_ring_mem == NULL) return ESP_ERR_INVALID_STATE;
    rec_uac_stream_t st;
    rec_uac_stream(&st);
    if (st.uac != 1) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&s_lock);
    take_reset_locked();
    portEXIT_CRITICAL(&s_lock);
    s_recording = true;
    return ESP_OK;
}

void rec_capture_feed(const uint8_t *data, uint32_t bytes)
{
    if (data == NULL || bytes == 0) return;
    const bool mon = s_ring_on;
    const bool rec = s_recording;
    if (!mon && !rec) return;

    rec_uac_stream_t st;
    rec_uac_stream(&st);
    const uint32_t frame_bytes = (uint32_t)st.channels * ((st.bits + 7u) / 8u);
    if (frame_bytes == 0) return;
    const uint32_t frames = bytes / frame_bytes;
    if (frames == 0) return;

    if (st.channels == 2 && st.bits == 16) {
        uint16_t pl = 0, pr = 0;
        for (uint32_t i = 0; i + 3 < bytes; i += 4) {
            const int16_t l = (int16_t)(uint16_t)((uint16_t)data[i] | ((uint16_t)data[i + 1] << 8));
            const int16_t r = (int16_t)(uint16_t)((uint16_t)data[i + 2] | ((uint16_t)data[i + 3] << 8));
            const uint16_t al = (uint16_t)(l < 0 ? -l : l);
            const uint16_t ar = (uint16_t)(r < 0 ? -r : r);
            if (al > pl) pl = al;
            if (ar > pr) pr = ar;
        }
        portENTER_CRITICAL(&s_lock);
        if (pl > s_peak[0]) s_peak[0] = pl;
        if (pr > s_peak[1]) s_peak[1] = pr;
        portEXIT_CRITICAL(&s_lock);
    }

    portENTER_CRITICAL(&s_lock);
    s_frames += frames;
    s_bytes += frames * frame_bytes;
    portEXIT_CRITICAL(&s_lock);

    if (mon && st.rate == SLOOP_REC_OUT_RATE) rec_ring_write(&s_ring, data, bytes);
}

void sloop_rec_mix(int32_t *block, uint32_t frames)
{
    if (!s_monitoring || block == NULL || frames == 0 || s_mix_buf == NULL) return;
    uint32_t done = 0;
    while (done < frames) {
        uint32_t n = frames - done;
        if (n > REC_MIX_CHUNK) n = REC_MIX_CHUNK;
        const uint32_t got = rec_ring_read(&s_ring, s_mix_buf, n);
        for (uint32_t i = 0; i < got; i++) {
            block[(done + i) * 2u] += s_mix_buf[i * 2u];
            block[(done + i) * 2u + 1u] += s_mix_buf[i * 2u + 1u];
        }
        done += got;
        if (got < n) break; /* 环空：欠载已由 ring 计数，不写（保持引擎块原样） */
    }
}

uint32_t sloop_rec_ring_level(void)
{
    return rec_ring_level_frames(&s_ring);
}

void rec_capture_link_down(void)
{
    if (s_ring_mem == NULL) return;
    /* 链路消失时关掉监听：环不会再被填充，继续消费只会每块记一次欠载，
     * 把 under 刷成噪声（重新插上后由页面/console 重新打开监听）。
     * 关两侧后等一个 tick 再复位：音频任务可能在飞一个块，复位不能与它赛跑。 */
    s_monitoring = false;
    s_ring_on = false;
    vTaskDelay(1);
    rec_ring_reset(&s_ring);
}
