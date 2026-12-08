/* sloop_sample 的导入 job：入队 → build（解码/组装）→ LOCAL 写 USR 槽。
 *
 * 异步两段（5E-2 Task 8 复审）：
 *   - `sample_job_import()` 只校验 + 拷路径 + 置 BUILD(queued) 就返回；**不在
 *     state_apply 的状态锁内做文件 I/O / 解码 / 写 flash**。
 *   - `sample_job_pump()` 在调用任务里推进：BUILD 段做 `sloop_fs_read_all` +
 *     解码 + `media_slot_build`（hdr/data 在 PSRAM），随后同一拍做 WRITE 段
 *     begin → hdr_append → write(256B 块) → end（提交点）。console 在
 *     `SMP IMPORT` 返回后循环 pump；UI 在 LVGL 30ms tick 调同一函数。
 *   - COMPANION（5E-2 Task 9a）：BUILD 段相同，WRITE 段改为把 hdr/data 交给
 *     `fm1_state_task_smp_upload`（SMP_BEGIN → 256B WRITE … → SMP_END 由 fm1_state
 *     工作壳推进），job 停在 UPLOAD 直到会话落下；**绝不调用 sloop_store_sample_***
 *     （spec §3.3 / §8 第 5 行）。数据在 s_upload 期间由本 job 持有。
 *
 * **必须从内部 RAM 栈的任务调用 pump**：FATFS 读（esp_flash_read）与
 * sloop_store_sample_* 的擦写都会关 cache，IDF 断言当前 SP 在 DRAM
 * （esp_task_stack_is_sane_cache_disabled）。console REPL / LVGL 任务都满足；
 * PSRAM 栈任务连**读**都会 abort。因此这里不建独立工作线程（新建内部栈任务
 * 会永久吃掉内部堆，而 8,856B 峰值来自 esp_flash_read 的 4KB 临时 DMA 冲击
 * 缓冲——见修复提交与 verification-gates 的 DI-112 注记）。
 *
 * LOCAL 顺序必须与 sound_tab5.c 的存储会话一致：
 *   begin → hdr_append(480) → write(off, 256B 块) → end（提交点）。
 * 走带中/冻结/未就绪在入队与写段各查一次；BEGIN 已擦头 ⇒ 中途失败时槽保持空。
 */
#include "sloop_sample.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "fm1_state_task.h"
#include "sloop_core.h"
#include "sloop_media.h"
#include "sloop_seq.h"
#include "sloop_state.h"
#include "sloop_store.h"

#define JOB_PATH_MAX 96u
#define JOB_WRITE_CHUNK 256u

static sloop_sample_job_stat_t s_stat;
static portMUX_TYPE s_stat_mux = portMUX_INITIALIZER_UNLOCKED;

/* 单实例 job 数据（同一时刻一个 job；pump 的互斥量把 build/write 串行化）。 */
static StaticSemaphore_t s_job_mux_buf;
static SemaphoreHandle_t s_job_mux;
static portMUX_TYPE s_job_mux_init = portMUX_INITIALIZER_UNLOCKED;

static char s_path[JOB_PATH_MAX];
static EXT_RAM_BSS_ATTR uint8_t s_hdr[MEDIA_SLOT_HDR_LEN]; /* PSRAM：写段只做 memcpy */
static uint8_t *s_data;                                     /* PSRAM：ADPCM 输出 */
static size_t s_len;
static uint8_t s_slot;
static uint8_t s_kind;
static bool s_have_path;
static bool s_pending_write;
static bool s_upload; /* COMPANION：数据归 fm1_state 的 SMP 会话借用，直到 busy 落下 */

static SemaphoreHandle_t job_mux(void)
{
    taskENTER_CRITICAL(&s_job_mux_init);
    if (s_job_mux == NULL) s_job_mux = xSemaphoreCreateMutexStatic(&s_job_mux_buf);
    SemaphoreHandle_t m = s_job_mux;
    taskEXIT_CRITICAL(&s_job_mux_init);
    return m;
}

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

static uint8_t job_state(void)
{
    taskENTER_CRITICAL(&s_stat_mux);
    uint8_t st = s_stat.state;
    taskEXIT_CRITICAL(&s_stat_mux);
    return st;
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
    uint8_t st = job_state();
    return st == SLOOP_SAMPLE_JOB_BUILD || st == SLOOP_SAMPLE_JOB_WRITE ||
           st == SLOOP_SAMPLE_JOB_UPLOAD;
}

static bool playing_now(void)
{
    sloop_core_snapshot_t snap;
    sloop_core_read(&snap);
    return snap.playing;
}

/* BUILD 段（调用方持 job 互斥量）：源已在 s_src；本段只做读/解码/组装，
 * 不碰 flash 写入口。成功 ⇒ s_data/s_hdr/s_len 就绪、s_pending_write=true。 */
static bool job_build_locked(void)
{
    job_stat(SLOOP_SAMPLE_JOB_BUILD, 2, "decode");
    if (s_have_path) {
        sample_src_clear();
        if (!sample_src_add_path(s_path, 60u, 0u, 127u, 0u)) {
            job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "decode");
            return false;
        }
    }

    uint8_t *data = heap_caps_malloc(MEDIA_SLOT_MAX_DATA, MALLOC_CAP_SPIRAM);
    if (data == NULL) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "no_mem");
        return false;
    }
    job_stat(SLOOP_SAMPLE_JOB_BUILD, 20, "build");
    size_t len = 0;
    if (!sample_src_build(s_kind, s_hdr, data, &len) || len == 0u) {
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

    s_data = data;
    s_len = len;
    s_pending_write = true;
    job_stat(SLOOP_SAMPLE_JOB_WRITE, 35, "pending");
    return true;
}

/* UPLOAD 段收尾（调用方持 job 互斥量）：会话落下后取 rc，释放数据。rc 0 = OK，否则 ERR
 * （0xFF = 链路/超时；其它 = 设备 SMP_* 的协议层 rc）。 */
static void job_upload_locked(void)
{
    if (!s_upload) return;
    if (fm1_state_task_smp_busy()) return;
    const uint8_t rc = fm1_state_task_smp_rc();
    free(s_data);
    s_data = NULL;
    s_upload = false;
    if (rc == 0u) {
        job_stat(SLOOP_SAMPLE_JOB_OK, 100, "ok");
    } else {
        char msg[sizeof s_stat.msg];
        snprintf(msg, sizeof msg, "fm1_rc=%u", (unsigned)rc);
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, msg);
    }
}

/* WRITE 段（调用方持 job 互斥量）：LOCAL = begin → hdr → 256B 块 → end；COMPANION = 交给
 * fm1_state 的 SMP 上传会话（**绝不**调 sloop_store_sample_*，spec §3.3 / §8 第 5 行）。 */
static bool job_write_locked(void)
{
    uint8_t *data = s_data;
    size_t len = s_len;
    s_data = NULL;
    s_pending_write = false;
    if (data == NULL) {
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

    if (state_mode() == APP_MODE_COMPANION) {
        /* 走带中拒绝（AGENTS §8 记录在案的 Tab5 安全差异）：FM-1 的 SMP_* 处理器**不查**播放状态
         * （上游 editor.c 的 ED_SMP_* 分支没有 ed_flash_busy()），擦写会让音频静音 ~50ms；本机按
         * Tab5 策略在开始上传前拒绝（PLAYING 与实际开播前的 PLAY_ASKED 都算走带）。快照不可用时不拦，
         * 交给会话报 link/超时。 */
        fm1_state_t snap;
        if (fm1_state_task_copy(&snap) && snap.valid && !snap.stale &&
            (snap.live.flags & (EDP_LIVE_F_PLAYING | EDP_LIVE_F_PLAY_ASKED)) != 0) {
            free(data);
            job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "playing");
            return false;
        }
        if (!fm1_state_task_smp_upload(s_slot, s_hdr, data, len)) {
            free(data);
            job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "link");
            return false;
        }
        s_data = data;
        s_upload = true;
        job_stat(SLOOP_SAMPLE_JOB_UPLOAD, 40, "upload");
        return true;
    }

    job_stat(SLOOP_SAMPLE_JOB_WRITE, 35, "begin");
    esp_err_t err = sloop_store_sample_begin(s_slot);
    if (err == ESP_OK) {
        err = sloop_store_sample_hdr_append(s_hdr, MEDIA_SLOT_HDR_LEN);
        if (err != ESP_OK) job_stat(SLOOP_SAMPLE_JOB_WRITE, 40, "header");
    }
    for (size_t sent = 0; err == ESP_OK && sent < len; sent += JOB_WRITE_CHUNK) {
        size_t chunk = len - sent;
        if (chunk > JOB_WRITE_CHUNK) chunk = JOB_WRITE_CHUNK;
        err = sloop_store_sample_write(s_slot, (uint32_t)(SLOOP_STORE_SAMPLE_DATA + sent),
                                       data + sent, (uint32_t)chunk);
        if (err == ESP_OK) {
            uint8_t pct = (uint8_t)(40u + (sent + chunk) * 55u / len);
            job_stat(SLOOP_SAMPLE_JOB_WRITE, pct, "write");
        } else {
            job_stat(SLOOP_SAMPLE_JOB_WRITE, 95, "write");
        }
    }
    if (err == ESP_OK) err = sloop_store_sample_end(s_slot);
    free(data);

    if (err != ESP_OK) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, err == ESP_ERR_INVALID_CRC ? "crc" : "end");
        return false;
    }
    job_stat(SLOOP_SAMPLE_JOB_OK, 100, "ok");
    return true;
}

void sample_job_pump(void)
{
    SemaphoreHandle_t m = job_mux();
    if (m == NULL || xSemaphoreTake(m, 0) != pdTRUE) return;

    if (job_state() == SLOOP_SAMPLE_JOB_BUILD) (void)job_build_locked();
    if (s_pending_write) (void)job_write_locked();
    job_upload_locked();

    xSemaphoreGive(m);
}

void sample_job_service_write(void)
{
    SemaphoreHandle_t m = job_mux();
    if (m == NULL || xSemaphoreTake(m, 0) != pdTRUE) return;
    if (s_pending_write) (void)job_write_locked();
    job_upload_locked();
    xSemaphoreGive(m);
}

bool sample_job_done(void)
{
    uint8_t st = job_state();
    return st == SLOOP_SAMPLE_JOB_OK || st == SLOOP_SAMPLE_JOB_ERR;
}

/* 入队：只做形状/门控校验与路径拷贝，不读文件、不写 flash。 */
static bool job_enqueue(uint8_t slot, uint8_t kind, bool has_path, const char *path)
{
    if (slot >= SLOOP_STORE_SAMPLES || kind > 1u) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "arg");
        return false;
    }
    if (has_path && (path == NULL || path[0] == '\0' || strlen(path) >= JOB_PATH_MAX)) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "arg");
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

    SemaphoreHandle_t m = job_mux();
    if (m == NULL || xSemaphoreTake(m, 0) != pdTRUE) {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "busy");
        return false;
    }
    bool ok = !job_busy();
    if (ok) {
        s_slot = slot;
        s_kind = kind;
        s_have_path = has_path;
        s_len = 0;
        s_pending_write = false;
        s_upload = false;
        s_data = NULL;
        if (has_path) {
            size_t n = strlen(path);
            memcpy(s_path, path, n + 1u);
        }
        job_slot_kind(slot, kind);
        job_stat(SLOOP_SAMPLE_JOB_BUILD, 0, has_path ? "decode" : "build");
    } else {
        job_stat(SLOOP_SAMPLE_JOB_ERR, 100, "busy");
    }
    xSemaphoreGive(m);
    return ok;
}

bool sample_job_build_slot(uint8_t slot, uint8_t slot_kind)
{
    return job_enqueue(slot, slot_kind, false, NULL);
}

bool sample_job_import(uint8_t slot, uint8_t slot_kind, const char *path)
{
    return job_enqueue(slot, slot_kind, true, path);
}
