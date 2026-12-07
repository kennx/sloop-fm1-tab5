/*
 * sloop-fm1-tab5 — FM-1 UAC1 采集首验（5E-1 Task 5）
 *
 * 与 usb_fm1 共存：USB Host Library 已由 usb_fm1_start() 安装，本模块只安装 UAC 类驱动
 * （第二个 host client，claim 接口 2 = Audio Streaming），**不碰 MIDI 接口**。
 * 事件任务栈放 PSRAM（create_background_task=false，自己循环 uac_host_handle_events），
 * 音频环 8 KB 也由驱动开在 PSRAM（buffer_heap_caps）。
 *
 * 失败路径：设备不在 → NO_DEV；打开失败 → OPEN；alt 无可用参数 → ALT；起流 → START；
 * 读窗口无数据/读错 → READ。全部只回错误码，不 abort。
 */
#include "uac_probe.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "usb/uac_host.h"

static const char *TAG = "uac_probe";

#define FM1_VID 0x1209
#define FM1_PID 0x0001
#define FM1_AS_IFACE 2 /* 0 = Audio Control，1 = MIDI Streaming（usb_fm1 已 claim），2 = Audio Streaming */

#define PROBE_TASK_STACK 4096
#define PROBE_TASK_PRIO 5
#define PROBE_RX_BUF_SIZE 8192
#define PROBE_RX_THRESHOLD 1024
#define PROBE_READ_BUF 4096
#define PROBE_READ_TIMEOUT_MS 20

static bool s_installed;
static TaskHandle_t s_task;
static volatile bool s_evt_rx;      /* 驱动报过 RX_CONNECTED */
static volatile uint8_t s_evt_iface; /* 驱动报的 RX 接口号 */
static volatile uint32_t s_xfer_err; /* 本次读窗口里 UAC 设备的传输错误事件数 */

static void probe_task(void *arg)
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
    s_task = NULL;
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
        ESP_LOGI(TAG, "UAC TX 流就绪 addr=%u iface=%u（首验只用 RX）", (unsigned)addr, (unsigned)iface_num);
    }
}

static void device_event_cb(uac_host_device_handle_t handle, const uac_host_device_event_t event, void *arg)
{
    (void)handle;
    (void)arg;
    if (event == UAC_HOST_DEVICE_EVENT_TRANSFER_ERROR) {
        s_xfer_err++;
    }
}

esp_err_t app_uac_probe_init(void)
{
    if (s_installed) return ESP_OK;

    const uint32_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const uac_host_driver_config_t cfg = {
        .create_background_task = false, /* 事件任务自己建，栈放 PSRAM */
        .callback = driver_event_cb,
        .callback_arg = NULL,
    };
    esp_err_t ret = uac_host_install(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UAC 驱动安装失败: %s", esp_err_to_name(ret));
        return ret;
    }
    if (xTaskCreateWithCaps(probe_task, "uac_probe", PROBE_TASK_STACK, NULL, PROBE_TASK_PRIO, &s_task,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "UAC 事件任务创建失败（PSRAM）");
        (void)uac_host_uninstall();
        return ESP_ERR_NO_MEM;
    }
    s_installed = true;
    ESP_LOGI(TAG, "UAC host 驱动就绪（事件任务栈在 PSRAM）: internal_free %u -> %u 字节",
             (unsigned)internal_before, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}

/* 打开 FM-1 的 Audio Streaming 接口。接口号优先用驱动事件给的值，否则用文档化的 2
 * （硬件调研 §2.1：0 = AC、1 = MIDI、2 = AS）。打开后必须有 RX 流与 alt 参数，否则关掉。 */
static app_uac_probe_err_t open_rx(uac_host_device_handle_t *out, uac_host_dev_info_t *info)
{
    if (!s_installed) return APP_UAC_PROBE_ERR_NO_DEV;

    const uint8_t iface = (s_evt_rx && s_evt_iface) ? s_evt_iface : FM1_AS_IFACE;
    const uac_host_device_config_t cfg = {
        .iface_num = iface,
        .buffer_size = PROBE_RX_BUF_SIZE,
        .buffer_threshold = PROBE_RX_THRESHOLD,
        .callback = device_event_cb,
        .callback_arg = NULL,
        .buffer_heap_caps = MALLOC_CAP_SPIRAM,
    };
    uac_host_device_handle_t handle = NULL;
    esp_err_t ret = uac_host_device_open_with_vid_pid(FM1_VID, FM1_PID, &cfg, &handle);
    if (ret == ESP_ERR_NOT_FOUND) return APP_UAC_PROBE_ERR_NO_DEV;
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "UAC 打开失败 iface=%u: %s", (unsigned)iface, esp_err_to_name(ret));
        return APP_UAC_PROBE_ERR_OPEN;
    }
    memset(info, 0, sizeof(*info));
    ret = uac_host_get_device_info(handle, info);
    if (ret != ESP_OK || info->type != UAC_STREAM_RX || info->iface_alt_num == 0) {
        ESP_LOGW(TAG, "iface=%u 不是可读的 RX 流（type=%d alts=%u）: %s", (unsigned)iface, (int)info->type,
                 (unsigned)info->iface_alt_num, esp_err_to_name(ret));
        (void)uac_host_device_close(handle);
        return APP_UAC_PROBE_ERR_NO_DEV;
    }
    *out = handle;
    return APP_UAC_PROBE_OK;
}

/* 一个 alt 的首选率：44 100 → 48 000 → 设备给出的第一个值。channels/bit/subframe 为 0 视为不可用。 */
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

static void print_alt(const uac_host_dev_alt_param_t *p, uint8_t alt, uint32_t rate)
{
    printf("FM1 UAC alt=%u rate=%" PRIu32 " ch=%u bits=%u subframe=%u format=%u ", (unsigned)alt, rate,
           (unsigned)p->channels, (unsigned)p->bit_resolution, (unsigned)p->subframe_size, (unsigned)p->format);
    if (p->sample_freq_type != 0) {
        printf("freqs=");
        for (int i = 0; i < p->sample_freq_type; i++) {
            printf("%s%" PRIu32, i ? "," : "", p->sample_freq[i]);
        }
    } else {
        printf("freq=%" PRIu32 "..%" PRIu32, p->sample_freq_lower, p->sample_freq_upper);
    }
    printf("\n");
}

/* 枚举 alt 并选出首选（44 100 优先，其次 48 000）。 */
static app_uac_probe_err_t pick_alt(uac_host_device_handle_t handle, const uac_host_dev_info_t *info,
                                    uint8_t *alt_out, uint32_t *rate_out, uac_host_dev_alt_param_t *param_out,
                                    bool verbose)
{
    uint8_t best_alt = 0;
    uint32_t best_rate = 0;
    int best_rank = -1;
    uac_host_dev_alt_param_t best = {0};

    for (uint8_t alt = 1; alt <= info->iface_alt_num; alt++) {
        uac_host_dev_alt_param_t p;
        if (uac_host_get_device_alt_param(handle, alt, &p) != ESP_OK) continue;
        uint32_t rate = 0;
        if (!alt_pick_rate(&p, &rate)) continue;
        if (verbose) print_alt(&p, alt, rate);
        const int rank = (rate == 44100) ? 2 : (rate == 48000) ? 1 : 0;
        if (rank > best_rank) {
            best_rank = rank;
            best_alt = alt;
            best_rate = rate;
            best = p;
        }
    }
    if (best_alt == 0) return APP_UAC_PROBE_ERR_ALT;
    *alt_out = best_alt;
    *rate_out = best_rate;
    *param_out = best;
    return APP_UAC_PROBE_OK;
}

app_uac_probe_err_t app_uac_probe_info(uint8_t *alt_count)
{
    uac_host_device_handle_t handle = NULL;
    uac_host_dev_info_t info;
    app_uac_probe_err_t err = open_rx(&handle, &info);
    if (err != APP_UAC_PROBE_OK) return err;
    if (alt_count) *alt_count = info.iface_alt_num;

    uint8_t alt = 0;
    uint32_t rate = 0;
    uac_host_dev_alt_param_t p;
    err = pick_alt(handle, &info, &alt, &rate, &p, true);
    if (err == APP_UAC_PROBE_OK) {
        printf("FM1 UAC iface=%u alts=%u pick_alt=%u rate=%" PRIu32 " ch=%u bits=%u\n", (unsigned)info.iface_num,
               (unsigned)info.iface_alt_num, (unsigned)alt, rate, (unsigned)p.channels,
               (unsigned)p.bit_resolution);
    }
    (void)uac_host_device_close(handle);
    return err;
}

app_uac_probe_err_t app_uac_probe_read(uint32_t ms, app_uac_probe_read_t *out)
{
    if (out == NULL) return APP_UAC_PROBE_ERR_READ;
    memset(out, 0, sizeof(*out));
    out->ms = ms;

    uac_host_device_handle_t handle = NULL;
    uac_host_dev_info_t info;
    app_uac_probe_err_t err = open_rx(&handle, &info);
    if (err != APP_UAC_PROBE_OK) return err;

    uint8_t alt = 0;
    uint32_t rate = 0;
    uac_host_dev_alt_param_t p;
    err = pick_alt(handle, &info, &alt, &rate, &p, false);
    if (err != APP_UAC_PROBE_OK) {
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
        return APP_UAC_PROBE_ERR_START;
    }

    uint8_t *buf = heap_caps_malloc(PROBE_READ_BUF, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        (void)uac_host_device_stop(handle);
        (void)uac_host_device_close(handle);
        return APP_UAC_PROBE_ERR_READ;
    }

    const uint32_t frame_bytes = (uint32_t)p.channels * p.subframe_size;
    const bool pcm16 = (p.bit_resolution == 16 && p.subframe_size == 2);
    s_xfer_err = 0;
    uint32_t bytes = 0, peak = 0, under = 0;
    bool read_err = false;
    const int64_t deadline = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < deadline) {
        uint32_t got = 0;
        ret = uac_host_device_read(handle, buf, PROBE_READ_BUF, &got, pdMS_TO_TICKS(PROBE_READ_TIMEOUT_MS));
        if (ret == ESP_ERR_TIMEOUT || (ret == ESP_OK && got == 0)) {
            under++;
            continue;
        }
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "UAC 读失败: %s", esp_err_to_name(ret));
            read_err = true;
            break;
        }
        if (pcm16) {
            for (uint32_t i = 0; i + 1 < got; i += 2) {
                const int16_t v = (int16_t)(uint16_t)((uint16_t)buf[i] | ((uint16_t)buf[i + 1] << 8));
                const uint32_t a = (v < 0) ? (uint32_t)(-(int32_t)v) : (uint32_t)v;
                if (a > peak) peak = a;
            }
        }
        bytes += got;
    }

    (void)uac_host_device_stop(handle);
    (void)uac_host_device_close(handle);
    heap_caps_free(buf);

    out->frames = frame_bytes ? bytes / frame_bytes : 0;
    out->bytes = bytes;
    out->peak = peak;
    out->under = under;
    out->over = s_xfer_err;
    if (read_err || bytes == 0) return APP_UAC_PROBE_ERR_READ;
    return APP_UAC_PROBE_OK;
}
