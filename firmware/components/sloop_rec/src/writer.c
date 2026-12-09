/*
 * sloop-fm1-tab5 — sloop_rec 的 WAV 写盘环与写盘任务（5E-6 Task 30）
 *
 * 采集任务只把原始字节（设备格式，立体声 16-bit）写进 1 MB PSRAM 写环，不做文件 I/O；
 * 独立的写盘任务（PSRAM 栈 4 096B，优先级 3 —— 低于音频 5 / 采集 4）每次取 ≥32 KB，
 * 先过 sloop_dyn（默认配置全关 = 直通），再 fwrite 到 SD，并累计 PCM 的 CRC32。
 *
 * 停止时先排空写环、回填 44B 头里的 RIFF/data 长度，再 flush/close；SD 写失败只停写、
 * 保留已写部分并回错误码（头仍回填），不 abort。
 */
#include "writer.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "rec_internal.h"
#include "ring.h"
#include "sloop_dyn.h"
#include "sloop_media.h"

static const char *TAG = "sloop_rec_writer";

#define WRITER_RING_BYTES (1024u * 1024u) /* 1 MB 写环（@48k 立体声 ≈ 5.5 s） */
#define WRITER_CHUNK_BYTES 32768u         /* 一次落盘至少 32 KB */
#define WRITER_STACK 4096
#define WRITER_PRIO 3
#define WRITER_END_TIMEOUT_MS 10000

static rec_ring_t s_ring;
static uint8_t *s_ring_mem;
static uint8_t *s_chunk;
static float *s_dyn_mem;
static sloop_dyn_t *s_dyn;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;

static FILE *s_f;
static uint32_t s_rate;
static uint8_t s_ch;
static uint32_t s_frame_bytes;
static uint32_t s_bytes; /* 已落盘 PCM 字节 */
static uint32_t s_frames;
static uint32_t s_crc;
static int8_t s_gr;
static uint8_t s_clip;
static volatile bool s_active;
static volatile bool s_accepting;
static volatile bool s_stop;
static volatile bool s_sd_lost;
static bool s_inited;

/* 本次 take 的压限配置（Task 31）：begin 前由 rec_writer_set_dyn 拷贝，默认全关。 */
static sloop_dyn_cfg_t s_dyn_cfg = {
    .comp_on = false,
    .thr_db = -18,
    .ratio10 = 30,
    .atk_ms = 10,
    .rel10 = 15,
    .knee_db = 6,
    .makeup_db = 0,
    .lim_on = false,
    .ceil10 = -10,
    .lim_rel10 = 10,
};

static void finalize_locked(void)
{
    if (s_f == NULL) return;
    if (s_frames > 0u) {
        uint8_t hdr[44];
        if (media_wav_write_header(s_rate, s_ch, 16, s_frames, hdr)) {
            if (fseek(s_f, 0, SEEK_SET) != 0 || fwrite(hdr, 1, sizeof hdr, s_f) != sizeof hdr) {
                s_sd_lost = true;
            }
        }
    }
    if (fflush(s_f) != 0) s_sd_lost = true;
    if (fclose(s_f) != 0) s_sd_lost = true;
    s_f = NULL;
}

/* 排空写环：final=true 时连不足一块的尾巴也写。返回 false 表示写盘失败（已停写）。 */
static bool drain(bool final)
{
    const uint32_t chunk_frames = WRITER_CHUNK_BYTES / s_frame_bytes;
    uint32_t since_yield = 0;
    for (;;) {
        if (s_sd_lost) return false;
        /* 自检/连续写盘时环里一直有货，任务会在自己的优先级上连轴转，把同核的 IDLE
         * 饿到 task_wdt（5 s）。每 8 块（256 KB）让出 1 tick。 */
        if (++since_yield >= 8u) {
            since_yield = 0;
            vTaskDelay(1);
        }
        const uint32_t level = rec_ring_level_frames(&s_ring);
        if (level == 0u) return true;
        if (!final && level < chunk_frames) return true;
        uint32_t n = level < chunk_frames ? level : chunk_frames;
        const uint32_t got = rec_ring_read(&s_ring, s_chunk, n);
        if (got == 0u) return true;
        if (s_dyn != NULL) {
            sloop_dyn_process(s_dyn, (int16_t *)s_chunk, got, &s_dyn_cfg, &s_gr, &s_clip);
        }
        const size_t bytes = (size_t)got * s_frame_bytes;
        /* 按 512B 小块写：SDMMC 的 DMA 检查对 PSRAM 缓冲要求 cache 行对齐，整块
         * （32KB、文件偏移 44 起）写会触发驱动分配 8KB 内部 bounce 缓冲；小块经
         * FatFS 的扇区缓存转交，内部低水位不受影响。 */
        bool short_write = false;
        for (size_t off = 0; off < bytes; off += 512u) {
            size_t n = bytes - off;
            if (n > 512u) n = 512u;
            if (fwrite(s_chunk + off, 1, n, s_f) != n) {
                short_write = true;
                break;
            }
        }
        if (short_write) {            ESP_LOGW(TAG, "SD 写失败（作废剩余数据，保留已写部分）");
            s_sd_lost = true;
            rec_ring_reset(&s_ring);
            return false;
        }
        s_crc = esp_rom_crc32_le(s_crc, s_chunk, (uint32_t)bytes);
        s_bytes += (uint32_t)bytes;
        s_frames += got;
    }
}

static void writer_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!s_active) continue;
        if (s_stop) {
            (void)drain(true);
            finalize_locked();
            s_active = false;
            s_accepting = false;
            xSemaphoreGive(s_done);
        } else {
            (void)drain(false);
        }
    }
}

esp_err_t rec_writer_init(void)
{
    if (s_inited) return ESP_OK;
    if (s_ring_mem == NULL) {
        s_ring_mem = heap_caps_malloc(WRITER_RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_chunk == NULL) {
        s_chunk = heap_caps_malloc(WRITER_CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_dyn_mem == NULL) {
        /* 48 kHz 的看前窗是 384 float；按 48 kHz 上限一次分配（≈1.6 KB）。 */
        const size_t n = sloop_dyn_size(48000u);
        s_dyn_mem = heap_caps_malloc(n * sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_ring_mem == NULL || s_chunk == NULL || s_dyn_mem == NULL) {
        ESP_LOGE(TAG, "写环/落盘缓冲/压限器状态分配失败（PSRAM）");
        return ESP_ERR_NO_MEM;
    }
    rec_ring_init(&s_ring, s_ring_mem, WRITER_RING_BYTES, REC_FRAME_BYTES);
    if (s_done == NULL) s_done = xSemaphoreCreateBinary();
    if (s_done == NULL) return ESP_ERR_NO_MEM;
    if (s_task == NULL) {
        if (xTaskCreateWithCaps(writer_task, "sloop_rec_wr", WRITER_STACK, NULL, WRITER_PRIO, &s_task,
                                MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "写盘任务创建失败（PSRAM）");
            return ESP_ERR_NO_MEM;
        }
    }
    s_inited = true;
    ESP_LOGI(TAG, "写盘任务就绪：写环 %u B + 落盘块 %u B（PSRAM，优先级 %d）",
             (unsigned)WRITER_RING_BYTES, (unsigned)WRITER_CHUNK_BYTES, WRITER_PRIO);
    return ESP_OK;
}

bool rec_writer_active(void)
{
    return s_active;
}

void rec_writer_set_dyn(const sloop_dyn_cfg_t *cfg)
{
    if (cfg == NULL) {
        s_dyn_cfg = (sloop_dyn_cfg_t){
            .comp_on = false, .thr_db = -18, .ratio10 = 30, .atk_ms = 10, .rel10 = 15,
            .knee_db = 6, .makeup_db = 0, .lim_on = false, .ceil10 = -10, .lim_rel10 = 10,
        };
        return;
    }
    s_dyn_cfg = *cfg;
}

esp_err_t rec_writer_begin(const char *path, uint32_t rate, uint8_t channels)
{
    if (path == NULL || path[0] == '\0' || rate == 0u || (channels != 1u && channels != 2u)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited) {
        const esp_err_t err = rec_writer_init();
        if (err != ESP_OK) return err;
    }
    if (s_active) return ESP_ERR_INVALID_STATE;
    s_dyn = sloop_dyn_create(rate, channels, s_dyn_mem, sloop_dyn_size(rate));
    if (s_dyn == NULL) return ESP_ERR_INVALID_ARG;
    sloop_dyn_reset(s_dyn);

    s_f = fopen(path, "wb");
    if (s_f == NULL) {
        ESP_LOGW(TAG, "打开文件失败: %s", path);
        return ESP_FAIL;
    }
    uint8_t hdr[44];
    if (!media_wav_write_header(rate, channels, 16, 0, hdr) ||
        fwrite(hdr, 1, sizeof hdr, s_f) != sizeof hdr) {
        (void)fclose(s_f);
        s_f = NULL;
        return ESP_FAIL;
    }

    rec_ring_reset(&s_ring);
    s_rate = rate;
    s_ch = channels;
    s_frame_bytes = (uint32_t)channels * 2u;
    s_bytes = 0;
    s_frames = 0;
    s_crc = 0;
    s_gr = 0;
    s_clip = 0;
    s_sd_lost = false;
    s_stop = false;
    s_accepting = true;
    s_active = true;
    return ESP_OK;
}

uint32_t rec_writer_feed(const uint8_t *data, uint32_t bytes)
{
    if (!s_accepting || data == NULL || bytes == 0u) return 0;
    const uint32_t written = rec_ring_write(&s_ring, data, bytes);
    if (rec_ring_level_frames(&s_ring) * s_frame_bytes >= WRITER_CHUNK_BYTES) {
        xTaskNotifyGive(s_task);
    }
    return written;
}

esp_err_t rec_writer_end(uint32_t *bytes, uint32_t *frames, uint32_t *crc)
{
    if (!s_active || s_task == NULL) return ESP_ERR_INVALID_STATE;
    /* 先停止接纳（采集回调里已读到的 s_accepting 只影响写环，不影响文件），再唤醒排空。 */
    s_accepting = false;
    s_stop = true;
    /* 上一次 end 超时后任务仍可能给过一次 s_done：清掉陈旧令牌，避免本次立即返回。 */
    while (xSemaphoreTake(s_done, 0) == pdTRUE) {
    }
    xTaskNotifyGive(s_task);
    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(WRITER_END_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "写盘任务 %u ms 内未排空（SD 阻塞）", (unsigned)WRITER_END_TIMEOUT_MS);
        return ESP_ERR_TIMEOUT;
    }
    if (bytes != NULL) *bytes = s_bytes;
    if (frames != NULL) *frames = s_frames;
    if (crc != NULL) *crc = s_crc;
    return s_sd_lost ? ESP_FAIL : ESP_OK;
}

void rec_writer_dyn(int8_t *gr_db, uint8_t *clip)
{
    if (gr_db != NULL) *gr_db = s_gr;
    if (clip != NULL) *clip = s_clip;
}

uint32_t rec_writer_drops(void)
{
    return rec_ring_over_frames(&s_ring);
}

uint32_t rec_writer_free(void)
{
    const uint32_t level_bytes = rec_ring_level_frames(&s_ring) * s_frame_bytes;
    return level_bytes >= WRITER_RING_BYTES ? 0u : WRITER_RING_BYTES - level_bytes;
}
