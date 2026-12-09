/*
 * sloop_rec — UAC1 客户端（安装 / 事件任务 / 打开 / 选率 / 起流 / 读）
 *
 * 语义来自 5E-1 Task 5 的首验代码（临时诊断，已在本任务删除）：同一个 usb_host_install()
 * 由 usb_fm1 安装，本文件只安装 UAC 类驱动（第二个 client）。与首验的差别只有一处：
 * 采集任务常驻，链路在就开流并持续读，读到的数据交给 rec_capture_feed()。
 */
#include "rec_internal.h"

#include <inttypes.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/uac_host.h"
#include "usb_fm1.h"

static const char *TAG = "sloop_rec_uac";

#define FM1_VID 0x1209
#define FM1_PID 0x0001
#define FM1_AS_IFACE 2 /* 0 = AC，1 = MIDI（usb_fm1 已 claim），2 = AS */

#define REC_EVT_STACK 4096
#define REC_UAC_STACK 4096
#define REC_EVT_PRIO 5
#define REC_UAC_PRIO 4
#define REC_RX_BUF_SIZE 8192
#define REC_RX_THRESHOLD 1024
#define REC_READ_BUF 4096
#define REC_READ_TIMEOUT_MS 20

static bool s_installed;
static SemaphoreHandle_t s_mutex; /* 串行 open/close/enumerate 与 read */
static uac_host_device_handle_t s_handle;
static bool s_started;
static uint8_t s_iface = FM1_AS_IFACE;
static uint8_t s_subframe = 2;
static uint32_t s_start_ms;
static volatile uint8_t s_uac; /* 0/1/2 */
static volatile uint32_t s_rate;
static volatile uint8_t s_channels, s_bits;
static volatile uint32_t s_xrun;

/* 诊断窗口/累计计数（采集任务写，console 读；单字读写足够） */
static volatile uint32_t s_prod_bytes, s_prod_peak;
static volatile uint32_t s_win_peak;
static volatile bool s_win_active;
static volatile uint32_t s_read_under, s_xfer_err;

static volatile bool s_evt_rx;
static volatile uint8_t s_evt_iface;
static volatile bool s_gone; /* 驱动报 DISCONNECTED：采集任务下一轮收尾 */

/* 打开/起流失败退避：100 ms → 200 → 400 → … → 5 s。ADR-015 §决策 7 记录
 * uac_host_device_start/stop 每轮约 44 B 内部堆不回收；持续故障时不能每 100 ms 重开。 */
static uint32_t s_fail_streak;
static uint32_t s_next_open_ms;
/* 读错误连续 3 次才停流重开（等时端点偶发错误不应触发 start/stop 循环）。 */
static uint32_t s_read_err_streak;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void event_task(void *arg)
{
    (void)arg;
    while (1) {
        esp_err_t ret = uac_host_handle_events(pdMS_TO_TICKS(10));
        if (ret == ESP_FAIL) {
            ESP_LOGW(TAG, "UAC 事件处理结束（驱动卸载）");
            break;
        }
        if (ret != ESP_OK && ret != ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "uac_host_handle_events: %s", esp_err_to_name(ret));
        }
    }
    vTaskDeleteWithCaps(NULL);
}

static void driver_event_cb(uint8_t addr, uint8_t iface_num, const uac_host_driver_event_t event, void *arg)
{
    (void)arg;
    if (event == UAC_HOST_DRIVER_EVENT_RX_CONNECTED) {
        s_evt_iface = iface_num;
        s_evt_rx = true;
        ESP_LOGI(TAG, "UAC RX 流就绪 addr=%u iface=%u", (unsigned)addr, (unsigned)iface_num);
    } else if (event == UAC_HOST_DRIVER_EVENT_TX_CONNECTED) {
        ESP_LOGI(TAG, "UAC TX 流就绪 addr=%u iface=%u（只用 RX）", (unsigned)addr, (unsigned)iface_num);
    }
}

static void device_event_cb(uac_host_device_handle_t handle, const uac_host_device_event_t event, void *arg)
{
    (void)handle;
    (void)arg;
    if (event == UAC_HOST_DEVICE_EVENT_TRANSFER_ERROR) {
        s_xfer_err++;
    } else if (event == UAC_HOST_DRIVER_EVENT_DISCONNECTED) {
        /* 驱动把断开投递到接口回调（枚举名带 DRIVER_ 前缀但不是 driver-event）。
         * 回调里不关闭句柄：由采集任务收尾（close/停流）。 */
        s_evt_rx = false;
        s_gone = true;
    }
}

/* 一个 alt 的首选率：44 100 → 48 000 → 设备给出的第一个值。 */
static bool alt_pick_rate(const uac_host_dev_alt_param_t *p, uint32_t *rate)
{
    if (p->channels == 0 || p->bit_resolution == 0 || p->subframe_size == 0) return false;
    if (p->sample_freq_type != 0) {
        for (int i = 0; i < p->sample_freq_type; i++) {
            if (p->sample_freq[i] == 44100) {
                *rate = 44100;
                return true;
            }
        }
        for (int i = 0; i < p->sample_freq_type; i++) {
            if (p->sample_freq[i] == 48000) {
                *rate = 48000;
                return true;
            }
        }
        *rate = p->sample_freq[0];
        return true;
    }
    if (p->sample_freq_lower <= 44100 && p->sample_freq_upper >= 44100) {
        *rate = 44100;
        return true;
    }
    if (p->sample_freq_lower <= 48000 && p->sample_freq_upper >= 48000) {
        *rate = 48000;
        return true;
    }
    *rate = p->sample_freq_lower;
    return true;
}

/* 枚举 alt 并选出首选（44 100 优先，其次 48 000）。调用方持 s_mutex。 */
static sloop_rec_uac_err_t pick_alt(uac_host_device_handle_t handle, const uac_host_dev_info_t *info,
                              uint8_t *alt_out, uint32_t *rate_out, uac_host_dev_alt_param_t *param_out,
                              sloop_rec_uac_info_t *collect)
{
    uint8_t best_alt = 0;
    uint32_t best_rate = 0;
    int best_rank = -1;
    uac_host_dev_alt_param_t best = { 0 };

    for (uint8_t alt = 1; alt <= info->iface_alt_num; alt++) {
        uac_host_dev_alt_param_t p;
        if (uac_host_get_device_alt_param(handle, alt, &p) != ESP_OK) continue;
        uint32_t rate = 0;
        if (!alt_pick_rate(&p, &rate)) continue;
        if (collect != NULL && collect->n_alt < SLOOP_REC_UAC_ALT_MAX) {
            sloop_rec_uac_alt_t *a = &collect->alt[collect->n_alt++];
            a->alt = alt;
            a->rate = rate;
            a->channels = p.channels;
            a->bits = p.bit_resolution;
            a->subframe = p.subframe_size;
            a->format = p.format;
            a->freq_type = p.sample_freq_type;
            if (p.sample_freq_type != 0) {
                const uint8_t n = p.sample_freq_type < SLOOP_REC_UAC_ALT_MAX ? p.sample_freq_type : SLOOP_REC_UAC_ALT_MAX;
                for (uint8_t i = 0; i < n; i++) a->freq[i] = p.sample_freq[i];
            } else {
                a->freq_lo = p.sample_freq_lower;
                a->freq_hi = p.sample_freq_upper;
            }
        }
        const int rank = (rate == 44100) ? 2 : (rate == 48000) ? 1 : 0;
        if (rank > best_rank) {
            best_rank = rank;
            best_alt = alt;
            best_rate = rate;
            best = p;
        }
    }
    if (best_alt == 0) return SLOOP_REC_UAC_ERR_ALT;
    *alt_out = best_alt;
    *rate_out = best_rate;
    *param_out = best;
    return SLOOP_REC_UAC_OK;
}

/* 打开 FM-1 的 AS 接口并校验是 RX 流。调用方持 s_mutex。 */
static sloop_rec_uac_err_t open_rx(uac_host_device_handle_t *out, uac_host_dev_info_t *info)
{
    const uint8_t iface = (s_evt_rx && s_evt_iface) ? s_evt_iface : FM1_AS_IFACE;
    const uac_host_device_config_t cfg = {
        .iface_num = iface,
        .buffer_size = REC_RX_BUF_SIZE,
        .buffer_threshold = REC_RX_THRESHOLD,
        .callback = device_event_cb,
        .callback_arg = NULL,
        .buffer_heap_caps = MALLOC_CAP_SPIRAM,
    };
    uac_host_device_handle_t handle = NULL;
    esp_err_t ret = uac_host_device_open_with_vid_pid(FM1_VID, FM1_PID, &cfg, &handle);
    if (ret == ESP_ERR_NOT_FOUND) return SLOOP_REC_UAC_ERR_NO_DEV;
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "UAC 打开失败 iface=%u: %s", (unsigned)iface, esp_err_to_name(ret));
        return SLOOP_REC_UAC_ERR_OPEN;
    }
    memset(info, 0, sizeof(*info));
    ret = uac_host_get_device_info(handle, info);
    if (ret != ESP_OK || info->type != UAC_STREAM_RX || info->iface_alt_num == 0) {
        ESP_LOGW(TAG, "iface=%u 不是可读的 RX 流（type=%d alts=%u）: %s", (unsigned)iface, (int)info->type,
                 (unsigned)info->iface_alt_num, esp_err_to_name(ret));
        (void)uac_host_device_close(handle);
        return SLOOP_REC_UAC_ERR_NO_DEV;
    }
    *out = handle;
    return SLOOP_REC_UAC_OK;
}

/* 打开 + 选率 + 起流。调用方持 s_mutex。 */
static sloop_rec_uac_err_t open_start_locked(void)
{
    uac_host_device_handle_t handle = NULL;
    uac_host_dev_info_t info;
    sloop_rec_uac_err_t err = open_rx(&handle, &info);
    if (err != SLOOP_REC_UAC_OK) return err;

    uint8_t alt = 0;
    uint32_t rate = 0;
    uac_host_dev_alt_param_t p;
    err = pick_alt(handle, &info, &alt, &rate, &p, NULL);
    if (err != SLOOP_REC_UAC_OK) {
        (void)uac_host_device_close(handle);
        return err;
    }

    const uac_host_stream_config_t stream = {
        .channels = p.channels,
        .bit_resolution = p.bit_resolution,
        .sample_freq = rate,
        .flags = 0,
    };
    esp_err_t ret = uac_host_device_start(handle, &stream);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "UAC 起流失败 alt=%u rate=%" PRIu32 " ch=%u bits=%u: %s", (unsigned)alt, rate,
                 (unsigned)p.channels, (unsigned)p.bit_resolution, esp_err_to_name(ret));
        (void)uac_host_device_close(handle);
        return SLOOP_REC_UAC_ERR_START;
    }

    s_handle = handle;
    s_started = true;
    s_iface = info.iface_num;
    s_subframe = p.subframe_size;
    s_rate = rate;
    s_channels = p.channels;
    s_bits = p.bit_resolution;
    s_start_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s_prod_bytes = 0;
    s_prod_peak = 0;
    s_win_peak = 0;
    s_read_under = 0;
    s_xfer_err = 0;
    s_uac = 1;
    ESP_LOGI(TAG, "UAC 采集流就绪 iface=%u alt=%u rate=%" PRIu32 " ch=%u bits=%u subframe=%u",
             (unsigned)s_iface, (unsigned)alt, rate, (unsigned)p.channels, (unsigned)p.bit_resolution,
             (unsigned)p.subframe_size);
    return SLOOP_REC_UAC_OK;
}

/* 停流 + 关闭。调用方持 s_mutex。 */
static void close_stream_locked(void)
{
    if (s_handle == NULL) return;
    if (s_started) (void)uac_host_device_stop(s_handle);
    (void)uac_host_device_close(s_handle);
    s_handle = NULL;
    s_started = false;
    s_uac = 0;
    s_rate = 0;
    s_channels = 0;
    s_bits = 0;
}

static uint32_t buffer_peak(const uint8_t *buf, uint32_t bytes)
{
    if (s_bits != 16 || s_subframe != 2) return 0;
    uint32_t peak = 0;
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        const int16_t v = (int16_t)(uint16_t)((uint16_t)buf[i] | ((uint16_t)buf[i + 1] << 8));
        const uint32_t a = (v < 0) ? (uint32_t)(-(int32_t)v) : (uint32_t)v;
        if (a > peak) peak = a;
    }
    return peak;
}

static void capture_task(void *arg)
{
    (void)arg;
    uint8_t *buf = heap_caps_malloc(REC_READ_BUF, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        ESP_LOGE(TAG, "采集缓冲分配失败（PSRAM）");
        s_xrun++;
        s_uac = 2;
        vTaskDeleteWithCaps(NULL);
    }

    while (1) {
        /* 驱动报 DISCONNECTED 的收尾（usb_fm1 的 link 可能滞后一拍）。 */
        if (s_gone) {
            s_gone = false;
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            const bool had = s_handle != NULL;
            if (had) close_stream_locked();
            xSemaphoreGive(s_mutex);
            rec_capture_link_down();
            if (had) ESP_LOGW(TAG, "UAC 设备断开：停流、清环并关闭");
            s_fail_streak = 0;
            s_next_open_ms = now_ms() + 200;
            s_read_err_streak = 0;
        }

        usb_fm1_status_t st;
        usb_fm1_get_status(&st);
        const bool present = st.host_ok && st.link && st.vid == FM1_VID && st.pid == FM1_PID;

        bool link_lost = false;
        uint32_t got = 0;
        esp_err_t ret = ESP_ERR_INVALID_STATE;
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        if (present && s_handle == NULL) {
            if ((int32_t)(now_ms() - s_next_open_ms) >= 0) {
                if (open_start_locked() == SLOOP_REC_UAC_OK) {
                    s_fail_streak = 0;
                    s_next_open_ms = 0;
                    s_read_err_streak = 0;
                } else {
                    s_xrun++;
                    s_uac = 2;
                    s_read_err_streak = 0;
                    if (s_fail_streak < 6) s_fail_streak++;
                    uint32_t backoff = 100u << (s_fail_streak - 1u); /* 100..3200 ms */
                    if (backoff > 5000) backoff = 5000;
                    s_next_open_ms = now_ms() + backoff;
                }
            }
        } else if (!present) {
            /* 链路不在：清退避，重新插上立即尝试；已在流上则收尾一次。 */
            s_fail_streak = 0;
            s_next_open_ms = 0;
            s_read_err_streak = 0;
            if (s_handle != NULL) {
                ESP_LOGW(TAG, "FM-1 链路消失：停流、清环并关闭 UAC");
                close_stream_locked();
                link_lost = true;
            }
        }
        const bool open = s_handle != NULL;
        if (open) {
            ret = uac_host_device_read(s_handle, buf, REC_READ_BUF, &got, pdMS_TO_TICKS(REC_READ_TIMEOUT_MS));
        }
        xSemaphoreGive(s_mutex);

        if (link_lost) rec_capture_link_down();
        if (!open) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (ret == ESP_OK && got > 0) {
            s_read_err_streak = 0;
            if (s_win_active) {
                const uint32_t peak = buffer_peak(buf, got);
                if (peak > s_win_peak) s_win_peak = peak;
            }
            s_prod_bytes += got;
            rec_capture_feed(buf, got);
        } else if (ret == ESP_ERR_TIMEOUT || (ret == ESP_OK && got == 0)) {
            s_read_under++;
        } else {
            /* 等时端点偶发错误不当成断链：连续 3 次才停流重开（避免 start/stop 循环
             * 的 44 B/轮内部堆泄漏，ADR-015 §决策 7）。 */
            s_read_err_streak++;
            if (s_read_err_streak < 3) {
                vTaskDelay(1);
                continue;
            }
            ESP_LOGW(TAG, "UAC 读失败 x3（%s）：停流重开", esp_err_to_name(ret));
            s_xrun++;
            s_read_err_streak = 0;
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            close_stream_locked();
            s_uac = 2;
            xSemaphoreGive(s_mutex);
            rec_capture_link_down();
            s_fail_streak = 1;
            s_next_open_ms = now_ms() + 100;
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

esp_err_t rec_uac_init(void)
{
    if (s_installed) return ESP_OK;
    if (s_mutex == NULL) s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL) return ESP_ERR_NO_MEM;

    const uint32_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const uac_host_driver_config_t cfg = {
        .create_background_task = false, /* 事件任务自建，栈放 PSRAM */
        .callback = driver_event_cb,
        .callback_arg = NULL,
    };
    esp_err_t ret = uac_host_install(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UAC 驱动安装失败: %s", esp_err_to_name(ret));
        s_uac = 2;
        return ret;
    }
    const uint32_t after_install = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "UAC 类驱动安装: internal_free %u -> %u", (unsigned)internal_before,
             (unsigned)after_install);
    TaskHandle_t evt = NULL, cap = NULL;
    if (xTaskCreateWithCaps(event_task, "sloop_rec_evt", REC_EVT_STACK, NULL, REC_EVT_PRIO, &evt,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "UAC 事件任务创建失败（PSRAM）");
        (void)uac_host_uninstall();
        s_uac = 2;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreateWithCaps(capture_task, "sloop_rec_uac", REC_UAC_STACK, NULL, REC_UAC_PRIO, &cap,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "UAC 采集任务创建失败（PSRAM）");
        /* 事件任务随驱动卸载退出（handle_events 回 ESP_FAIL）。 */
        (void)uac_host_uninstall();
        s_uac = 2;
        return ESP_ERR_NO_MEM;
    }
    s_installed = true;
    ESP_LOGI(TAG, "UAC host 驱动就绪（事件/采集任务栈在 PSRAM）: internal_free %u -> %u 字节",
             (unsigned)after_install, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}

void rec_uac_stream(rec_uac_stream_t *out)
{
    if (out == NULL) return;
    out->uac = s_uac;
    out->rate = s_rate;
    out->channels = s_channels;
    out->bits = s_bits;
    out->xrun = s_xrun;
}

sloop_rec_uac_err_t sloop_rec_uac_info(sloop_rec_uac_info_t *out)
{
    if (out == NULL) return SLOOP_REC_UAC_ERR_READ;
    memset(out, 0, sizeof *out);
    if (!s_installed) return SLOOP_REC_UAC_ERR_NO_DEV;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool temporary = false;
    uac_host_device_handle_t handle = s_handle;
    uac_host_dev_info_t info;
    sloop_rec_uac_err_t err = SLOOP_REC_UAC_OK;
    if (handle == NULL) {
        err = open_rx(&handle, &info);
        if (err != SLOOP_REC_UAC_OK) {
            xSemaphoreGive(s_mutex);
            return err;
        }
        temporary = true;
    } else if (uac_host_get_device_info(handle, &info) != ESP_OK) {
        xSemaphoreGive(s_mutex);
        return SLOOP_REC_UAC_ERR_NO_DEV;
    }
    out->iface = info.iface_num;
    out->alts = info.iface_alt_num;
    uint8_t alt = 0;
    uint32_t rate = 0;
    uac_host_dev_alt_param_t p;
    err = pick_alt(handle, &info, &alt, &rate, &p, out);
    if (err == SLOOP_REC_UAC_OK) {
        out->pick_alt = alt;
        out->rate = rate;
        out->channels = p.channels;
        out->bits = p.bit_resolution;
    }
    if (temporary) (void)uac_host_device_close(handle);
    xSemaphoreGive(s_mutex);
    return err;
}

sloop_rec_uac_err_t sloop_rec_uac_read(uint32_t ms, sloop_rec_uac_diag_t *out)
{
    if (out == NULL || ms == 0) return SLOOP_REC_UAC_ERR_READ;
    memset(out, 0, sizeof *out);
    out->ms = ms;
    if (s_handle == NULL) return SLOOP_REC_UAC_ERR_NO_DEV;

    const uint32_t bytes0 = s_prod_bytes;
    const uint32_t under0 = s_read_under;
    const uint32_t over0 = s_xfer_err;
    s_win_peak = 0;
    s_win_active = true;

    const int64_t deadline = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < deadline) vTaskDelay(pdMS_TO_TICKS(10));

    s_win_active = false;
    const uint32_t bytes = s_prod_bytes - bytes0;
    const uint32_t frame_bytes = (uint32_t)s_channels * s_subframe;
    out->bytes = bytes;
    out->frames = frame_bytes ? bytes / frame_bytes : 0;
    out->peak = s_win_peak;
    out->under = s_read_under - under0;
    out->over = s_xfer_err - over0;
    return bytes ? SLOOP_REC_UAC_OK : SLOOP_REC_UAC_ERR_READ;
}
