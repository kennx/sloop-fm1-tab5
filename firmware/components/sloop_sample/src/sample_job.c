/* sloop_sample 的导入 job：build（解码/组装）→ LOCAL 写 USR 槽。
 *
 * LOCAL 顺序必须与 sound_tab5.c 的存储会话一致：
 *   begin → hdr_append(480) → write(off, 256B 块) → end（提交点）。
 * 走带中/冻结/未就绪在启动前拒绝；BEGIN 已擦头 ⇒ 中途失败时槽保持空。
 *
 * 执行上下文：在调用 state_apply 的任务里同步执行（console / 输入任务，内部 RAM 栈）。
 * **不能**把这段放进 PSRAM 栈任务：sloop_store_sample_* 擦写 flash 时 IDF 关闭 cache，
 * 会断言任务栈可访问（esp_task_stack_is_sane_cache_disabled，2026-12-08 设备实测
 * abort）；而新增内部栈任务会让内部堆低水位跌破 61 440 门线（基线仅 63 388）。
 * build 的临时/输出缓冲仍在 PSRAM，状态机与 `sample_job_status` 投影不变。
 */
#include "sloop_sample.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"

#include "sloop_core.h"
#include "sloop_media.h"
#include "sloop_seq.h"
#include "sloop_store.h"

#define JOB_PATH_MAX 96u
#define JOB_WRITE_CHUNK 256u

static sloop_sample_job_stat_t s_stat;
static portMUX_TYPE s_stat_mux = portMUX_INITIALIZER_UNLOCKED;

static void job_stat(uint8_t state, uint8_t pct, const char *msg)
{
    char buf[sizeof s_stat.msg];
    snprintf(buf, sizeof buf, "%s", msg ? msg : "");
    taskENTER_CRITICAL(&s_stat_mux);
    s_stat.state = state;
    s_stat.pct = pct;
    snprintf(s_stat.msg, sizeof s_stat.msg, "%s", buf);
    taskEXIT_CRITICAL(&s_stat_mux);
}

static void job_slot_kind(uint8_t slot, uint8_t kind)
{
    taskENTER_CRITICAL(&s_stat_mux);
    s_stat.slot = slot;
    s_stat.kind = kind;
    taskEXIT_CRITICAL(&s_stat_mux);
}

void sample_job_status(sloop_sample_job_stat_t *out)
{
    if (out == NULL) return;
    taskENTER_CRITICAL(&s_stat_mux);
    *out = s_stat;
    taskEXIT_CRITICAL(&s_stat_mux);
}

static bool job_busy(void)
{
    taskENTER_CRITICAL(&s_stat_mux);
    uint8_t st = s_stat.state;
    taskEXIT_CRITICAL(&s_stat_mux);
    return st == SLOOP_SAMPLE_JOB_BUILD || st == SLOOP_SAMPLE_JOB_WRITE ||
           st == SLOOP_SAMPLE_JOB_UPLOAD;
}

static bool playing_now(void)
{
    sloop_core_snapshot_t snap;
    sloop_core_read(&snap);
    return snap.playing;
}

/* 组装 + 本地写槽；返回 true = 全部成功。msg 由 job_stat 给出。 */
static bool job_run(uint8_t slot, uint8_t kind)
{
    uint8_t hdr[MEDIA_SLOT_HDR_LEN];
    uint8_t *data = heap_caps_malloc(MEDIA_SLOT_MAX_DATA, MALLOC_CAP_SPIRAM);
    size_t len = 0;
    if (data == NULL) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "no_mem");
        return false;
    }

    job_stat(SLOOP_SAMPLE_JOB_BUILD, 5, "build");
    if (!sample_src_build(kind, hdr, data, &len) || len == 0u) {
        free(data);
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "build");
        return false;
    }

    if (playing_now()) {
        free(data);
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "playing");
        return false;
    }
    if (sloop_seq_frozen()) {
        free(data);
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "frozen");
        return false;
    }

    job_stat(SLOOP_SAMPLE_JOB_WRITE, 35, "begin");
    esp_err_t err = sloop_store_sample_begin(slot);
    if (err == ESP_OK) {
        err = sloop_store_sample_hdr_append(hdr, MEDIA_SLOT_HDR_LEN);
        if (err != ESP_OK) job_stat(SLOOP_SAMPLE_JOB_WRITE, 40, "header");
    }
    for (size_t sent = 0; err == ESP_OK && sent < len; sent += JOB_WRITE_CHUNK) {
        size_t chunk = len - sent;
        if (chunk > JOB_WRITE_CHUNK) chunk = JOB_WRITE_CHUNK;
        err = sloop_store_sample_write(slot, (uint32_t)(SLOOP_STORE_SAMPLE_DATA + sent),
                                       data + sent, (uint32_t)chunk);
        if (err == ESP_OK) {
            uint8_t pct = (uint8_t)(40u + (sent + chunk) * 55u / len);
            job_stat(SLOOP_SAMPLE_JOB_WRITE, pct, "write");
        } else {
            job_stat(SLOOP_SAMPLE_JOB_WRITE, 95, "write");
        }
    }
    if (err == ESP_OK) err = sloop_store_sample_end(slot);
    free(data);

    if (err != ESP_OK) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, err == ESP_ERR_INVALID_CRC ? "crc" : "end");
        return false;
    }
    job_stat(SLOOP_SAMPLE_JOB_OK, 100, "ok");
    return true;
}

static bool job_start(uint8_t slot, uint8_t kind, bool has_path, const char *path, uint8_t root,
                      uint8_t lo, uint8_t hi, uint8_t loop)
{
    job_slot_kind(slot, kind);
    if (slot >= SLOOP_STORE_SAMPLES || kind > 1u) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "arg");
        return false;
    }
    if (job_busy()) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "busy");
        return false;
    }
    if (!sloop_store_ready()) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "no_storage");
        return false;
    }
    if (playing_now()) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "playing");
        return false;
    }
    if (sloop_seq_frozen()) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "frozen");
        return false;
    }
    if (has_path) {
        if (path == NULL || path[0] == '\0' || strlen(path) >= JOB_PATH_MAX) {
            job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "arg");
            return false;
        }
        job_stat(SLOOP_SAMPLE_JOB_BUILD, 2, "decode");
        sample_src_clear();
        if (!sample_src_add_path(path, root, lo, hi, loop)) {
            job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "decode");
            return false;
        }
    } else {
        job_stat(SLOOP_SAMPLE_JOB_BUILD, 0, "build");
    }
    return job_run(slot, kind);
}

bool sample_job_build_slot(uint8_t slot, uint8_t slot_kind)
{
    return job_start(slot, slot_kind, false, NULL, 0, 0, 0, 0);
}

bool sample_job_import(uint8_t slot, uint8_t slot_kind, const char *path)
{
    return job_start(slot, slot_kind, true, path, 60u, 0u, 127u, 0u);
}
