/*
 * sloop_rec — 生命周期、状态快照与监听混音
 *
 * 采集任务（uac.c）把 UAC 读到的字节交给 rec_capture_feed()；音频任务在
 * sloop_core_render() 之后调 sloop_rec_mix() 把环里的帧加进同一块。
 * 单生产（采集任务）/ 单消费（音频任务），环本身无锁（ring.c）；下面的计数块
 * 用 portMUX 保护（临界区只有几次加减，音频路径不取锁）。
 */
#include "rec_internal.h"
#include "src.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "portmacro.h"

static const char *TAG = "sloop_rec";

#define REC_MIX_CHUNK 256u /* = sloop_hal 的渲染块；混音缓冲一帧 4B */
/* 48k→44.1k：输入帧数由 rec_src_need_in 给出（256 输出帧需 278/279 帧）；取 288 帧（1 152B）。 */
#define REC_MIX_IN_FRAMES 288u
/* 监听起流前的环预填 = 0.5 s @44.1k（Task 29 定稿）。必须落在失锁区间 [0.25 s, 1.4 s]
 * 内：既给 UAC 分段读的抖动留余量，又让 ppm 微调有工作点（目标 500 ms）；2 048 帧 = 46ms
 * 会永远低于下界，锁计数恒为 1、微调永不启用。预填由音频任务在 sloop_rec_mix 里判断
 * （不再阻塞 console/状态锁；首次出声比 Task 28 晚 ~0.45 s）。 */
#define REC_PRIME_FRAMES (SLOOP_REC_OUT_RATE / 2u)
#define REC_LOCK_MIN_MS 250u
#define REC_LOCK_MAX_MS 1400u
#define REC_LOCK_PPM_BLOCKS 64u

static rec_ring_t s_ring;
static uint8_t *s_ring_mem;
static int16_t *s_mix_buf;
static int16_t *s_mix_in; /* 48k 路径的输入暂存（PSRAM） */
static rec_src_t s_src;
static bool s_inited;
static bool s_alloc_failed;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_monitoring; /* 消费端（音频任务）在读环 */
static volatile bool s_ring_on;    /* 采集端在写环（监听请求已打开，含预填阶段） */
static volatile bool s_primed;     /* 环已攒够预填，sloop_rec_mix 开始消费 */
static volatile bool s_reset_pending; /* 关监听/断链后，等音频任务排空旧帧 */
static volatile bool s_recording;
static volatile uint32_t s_lock_lost; /* 填充度掉出 [250ms, 1400ms] 的边沿次数 */
static bool s_lock_out;               /* 当前是否在越界区（只由音频任务读写） */
static uint32_t s_ppm_blocks;         /* 区间内的 64 块微调节拍（只由音频任务读写） */
static uint32_t s_frames; /* 本次 take 的累计（监控1/录音1期间的采集帧） */
static uint32_t s_bytes;
static uint16_t s_peak[2];

static void take_reset_locked(void)
{
    s_frames = 0;
    s_bytes = 0;
    s_peak[0] = 0;
    s_peak[1] = 0;
    /* lock / lock_out / ppm_blocks 不在这里清：它们是监听诊断，REC START 不清；
     * monitor(on) 在 s_monitoring 仍为 false 时单独清零（无并发写）。 */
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
    if (s_mix_in == NULL) {
        s_mix_in = heap_caps_malloc(REC_MIX_IN_FRAMES * REC_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_ring_mem == NULL || s_mix_buf == NULL || s_mix_in == NULL) {
        ESP_LOGE(TAG, "PSRAM 采集环/混音缓冲分配失败（ring=%p mix=%p in=%p）", (void *)s_ring_mem,
                 (void *)s_mix_buf, (void *)s_mix_in);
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
    out->lock = s_lock_lost;
    out->under = rec_ring_under_events(&s_ring);
    out->over = rec_ring_over_frames(&s_ring);
    out->file = "";
}

esp_err_t sloop_rec_monitor(bool on)
{
    if (!on) {
        s_monitoring = false;
        s_ring_on = false;
        s_primed = false;
        /* 不在调用方复位环：这里可能是状态锁/console 任务，与在飞的采集端丢最旧
         * 竞争 rec_ring_reset 的 tail CAS 会把 tail 推过 head（level 回绕成满）。
         * 交给唯一的读者（音频任务）在下一块开头排空。 */
        s_reset_pending = true;
        return ESP_OK;
    }
    if (s_monitoring || s_ring_on) return ESP_OK; /* 幂等：已在监听/预填 */
    if (s_ring_mem == NULL || s_mix_in == NULL) return ESP_ERR_INVALID_STATE;
    rec_uac_stream_t st;
    rec_uac_stream(&st);
    if (st.uac != 1) return ESP_ERR_INVALID_STATE;
    /* 立体声 16-bit、设备率 44.1k（直通）或 48k（分数步长 SRC）可用；其余形态
     * 需要格式转换/未知率，先拒绝而不是把错帧送进音频块。 */
    if (st.channels != 2 || st.bits != 16) return ESP_ERR_NOT_SUPPORTED;
    if (st.rate != SLOOP_REC_OUT_RATE && st.rate != 48000u) return ESP_ERR_NOT_SUPPORTED;

    /* 不再阻塞：只开采集端、清计数、把预填交给音频任务。调用方可能是 console
     * 任务，也可能是 UI/状态锁上下文里的模式切换钩子，这里不得 vTaskDelay。 */
    rec_src_init(&s_src, st.rate, SLOOP_REC_OUT_RATE);
    rec_ring_clear_counters(&s_ring);
    portENTER_CRITICAL(&s_lock);
    take_reset_locked();
    portEXIT_CRITICAL(&s_lock);
    /* 此刻 s_monitoring 仍 false，音频任务不会写这三个诊断量。 */
    s_lock_lost = 0;
    s_lock_out = false;
    s_ppm_blocks = 0;
    s_primed = false;
    s_ring_on = true;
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

    if (mon && st.channels == 2 && st.bits == 16 &&
        (st.rate == SLOOP_REC_OUT_RATE || st.rate == 48000u)) {
        rec_ring_write(&s_ring, data, bytes);
    }
}

void sloop_rec_mix(int32_t *block, uint32_t frames)
{
    /* 关监听/断链后的排空只由音频任务做（它是环的唯一读者）：只推进 tail、
     * 不做 rec_ring_reset 的 CAS 复位，避免与在飞生产端的丢最旧互相覆盖。
     * 排空期间不清 under/over，停止后仍可读上一轮的计数。 */
    if (s_reset_pending && s_mix_buf != NULL) {
        uint32_t drop = rec_ring_level_frames(&s_ring);
        while (drop > 0u) {
            const uint32_t n = drop > REC_MIX_CHUNK ? REC_MIX_CHUNK : drop;
            const uint32_t got = rec_ring_read(&s_ring, s_mix_buf, n);
            if (got == 0u) break;
            drop -= got;
        }
        s_reset_pending = false;
    }
    if (!s_monitoring || block == NULL || frames == 0 || s_mix_buf == NULL || s_mix_in == NULL) return;
    /* 预填在音频任务里判断：攒够 REC_PRIME_FRAMES 才开始消费（不再阻塞 console/
     * 状态锁）。预填期间的 short read 不算欠载。 */
    if (!s_primed) {
        if (rec_ring_level_frames(&s_ring) < REC_PRIME_FRAMES) return;
        s_primed = true;
        rec_ring_clear_counters(&s_ring);
    }

    rec_uac_stream_t st;
    rec_uac_stream(&st);
    const uint32_t rate = st.rate ? st.rate : SLOOP_REC_OUT_RATE;
    /* 会话中途设备率变成未知值（链路正在重开）：本块不动，等 monitor 重新初始化
     * s_src；否则会拿旧 s_src 的 step/pos 去套新率。 */
    if (rate != SLOOP_REC_OUT_RATE && rate != 48000u) return;

    if (rate == SLOOP_REC_OUT_RATE) {
        /* 同频直通：现有逻辑。 */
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
    } else {
        /* 48k→44.1k：分数步长 SRC（step = 160/147，跨块保持相位）。输入帧数必须由
         * rec_src_need_in 给出（256 帧块 = 278/279 帧，随相位切换）；固定多喂会把
         * pos 推过 -1，后续块变成重复/错位帧（C1）。 */
        uint32_t done = 0;
        while (done < frames) {
            uint32_t n = frames - done;
            if (n > REC_MIX_CHUNK) n = REC_MIX_CHUNK;
            uint32_t need_in = (uint32_t)rec_src_need_in(&s_src, n);
            if (need_in > REC_MIX_IN_FRAMES) need_in = REC_MIX_IN_FRAMES;
            const uint32_t got = rec_ring_read(&s_ring, s_mix_in, need_in);
            if (got < need_in) {
                /* 欠载：缺的补零（静音），仍然输出 n 帧；under 已由 rec_ring_read 记一次。 */
                memset(s_mix_in + got * 2u, 0, (size_t)(need_in - got) * REC_FRAME_BYTES);
            }
            const size_t wrote = rec_src_process(&s_src, s_mix_in, need_in, s_mix_buf, n);
            for (size_t i = 0; i < wrote; i++) {
                block[(done + i) * 2u] += s_mix_buf[i * 2u];
                block[(done + i) * 2u + 1u] += s_mix_buf[i * 2u + 1u];
            }
            done += n;
        }
    }

    /* 失锁纪律（每音频块 O(1)）：填充度掉出 [250ms, 1.4s] 只记一次边沿；
     * 超过 1.4 s 丢到 ~0.5 s；区间内每 64 块做一次 ±0.02% 步长微调，不逐块抖动。 */
    const uint32_t level_frames = rec_ring_level_frames(&s_ring);
    const uint32_t level_ms = rate ? (uint32_t)(((uint64_t)level_frames * 1000u) / rate) : 0u;
    if (level_ms < REC_LOCK_MIN_MS || level_ms > REC_LOCK_MAX_MS) {
        if (!s_lock_out) {
            s_lock_out = true;
            s_lock_lost++;
        }
    } else {
        s_lock_out = false;
    }
    if (level_ms > REC_LOCK_MAX_MS) {
        uint32_t drop = level_frames > rate / 2u ? level_frames - rate / 2u : 0u;
        /* 每块最多丢 0.25 s：2.23 s 的环一次丢到 0.5 s 要在音频回调里搬 ~300 KB
         * PSRAM，可能正好撞出 xrun；分几块做完，s_lock_out 保持置位不重复计数。 */
        const uint32_t max_drop = rate / 4u;
        if (drop > max_drop) drop = max_drop;
        while (drop > 0u) {
            const uint32_t n = drop > REC_MIX_CHUNK ? REC_MIX_CHUNK : drop;
            const uint32_t got = rec_ring_read(&s_ring, s_mix_buf, n);
            if (got == 0u) break;
            drop -= got;
        }
    } else if (rate != SLOOP_REC_OUT_RATE) {
        if (++s_ppm_blocks >= REC_LOCK_PPM_BLOCKS) {
            s_ppm_blocks = 0;
            int32_t ppm = 0;
            if (level_ms > 600u) ppm = 200;      /* 环偏高：消费快一点（step 增） */
            else if (level_ms < 400u) ppm = -200; /* 环偏低：消费慢一点 */
            rec_src_set_ppm(&s_src, rate, SLOOP_REC_OUT_RATE, ppm);
        }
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
    s_primed = false;
    /* 同 monitor(off)：复位交给音频任务排空，避免与在飞采集端的 tail 推进竞争。 */
    s_reset_pending = true;
}
