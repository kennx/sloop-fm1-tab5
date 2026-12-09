/*
 * sloop_rec — 生命周期、状态快照与监听混音
 *
 * 采集任务（uac.c）把 UAC 读到的字节交给 rec_capture_feed()；音频任务在
 * sloop_core_render() 之后调 sloop_rec_mix() 把环里的帧加进同一块。
 * 单生产（采集任务）/ 单消费（音频任务），环本身无锁（ring.c）；下面的计数块
 * 用 portMUX 保护（临界区只有几次加减，音频路径不取锁）。
 */
#include "rec_internal.h"
#include "name.h"
#include "src.h"
#include "writer.h"

#include <math.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "portmacro.h"
#include "sloop_fs.h"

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

/* 5E-6 Task 30：take 缓冲 ≤10 s（设备率立体声 16-bit），命名路径与 CRC。 */
#define REC_TAKE_SECONDS 10u
#define REC_DIR "/sdcard/REC"
#define REC_PATH_MAX 96u

/* 5E-6 Task 31：分析器（采集任务里约 15 Hz 一次，不在音频任务里做）
 * - 4096 帧单声道环 = 频谱的 FFT 输入（PSRAM）
 * - 波形 256 列：一列 = 一个分析周期（约 66 ms）的单声道 min/max，环形 256 列 */
#define REC_AN_MONO 4096u
#define REC_AN_WAVE 256u
#define REC_AN_PERIOD_MS 66u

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

/* ---- 5E-6 Task 31：压限配置与分析器快照 ------------------------------------ */
/* 页面配置：默认两开关关、其余字段取上游 Dynamics.kt 的默认值。s_lock 保护（拷贝只有
 * 几十字节）；写盘任务在 take 开始时取一次快照。 */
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

/* 分析器：缓冲全部 PSRAM；FFT 只碰 s_an_fft / s_spec / s_spec_out，页面读的是
 * s_an 快照（s_an_lock 只拷约 1.9 KB）。快照本身也放 PSRAM——内部堆要留给
 * DI-112 的 4 KB 冲击缓冲（5E-6 门线 61,440）。采集任务单写，console/页面多读。 */
static portMUX_TYPE s_an_lock = portMUX_INITIALIZER_UNLOCKED;
static sloop_rec_an_t *s_an;
static int16_t *s_an_mono; /* 4096 帧单声道环 */
static int16_t *s_an_fft;  /* 线性化后的 4096 帧（sloop_spec 输入） */
static float *s_spec_mem;  /* sloop_spec 的表与临时区 */
static float *s_spec_out;  /* 192 点临时谱 */
static sloop_spec_t *s_spec; /* 按监听流率创建；NULL = 分析不可用 */
static uint32_t s_an_pos;    /* s_an_mono 的下一写位置 */
static uint32_t s_an_last_ms;
static uint32_t s_lock_settle_until; /* 预填后的锁判定静默窗（起流瞬态不算失锁） */
static TaskHandle_t s_an_task;       /* 分析器任务（FFT 不占采集任务） */
static double s_drift;               /* 同频直通的填充度积分（帧，±0.5% 修正） */
static volatile bool s_an_on;        /* Recorder 页可见时才跑 FFT */
static void an_run(uint32_t now);    /* 前向声明：分析器任务定义在它之前 */
static uint16_t s_an_lvl_hold[2]; /* 0.92/周期衰减保持 */
static uint64_t s_cyc_l2, s_cyc_r2;    /* 本周期左右声道平方和（RMS 能量差） */
static uint32_t s_cyc_peak[2];         /* 本周期左右声道峰值 */
static int16_t s_cyc_lo, s_cyc_hi;     /* 本周期单声道 min/max */
static bool s_cyc_any, s_cyc_clip;

/* ---- 5E-6 Task 30：录音落盘 ------------------------------------------------- */
static sloop_rec_clock_fn s_clock;       /* main 注册 app_rtc_now */
static bool s_date_on = true;            /* +date 开关（默认开） */
static char s_name[REC_NAME_PREFIX_MAX + 1u] = "FM1";
static char s_file[REC_PATH_MAX];        /* 最近一次 take 的完整路径 */
static int16_t *s_take_mem;              /* 本次 take 的前 10 s（PSRAM） */
static uint32_t s_take_capacity;         /* s_take_mem 的字节数 */
static volatile uint32_t s_take_frames;  /* 已拷贝的帧数（≤ 10 s） */
static uint32_t s_take_rate;
static uint32_t s_last_crc;
static uint32_t s_take_out_frames; /* 最近一次 take 的写盘帧数/字节（writer 真值） */
static uint32_t s_take_out_bytes;
static sloop_rec_err_t s_last_err;

/* 时钟结果缓存：状态投影每 30ms 调一次，不能每拍打 7 笔 I2C；1 s 刷新一次足够命名。 */
typedef struct {
    bool valid;
    int year, mon, day, hour, min, sec;
} rec_clock_t;

static rec_clock_t s_clock_cache;
static uint32_t s_clock_ms;

static uint32_t rec_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool clock_get(rec_clock_t *out)
{
    const uint32_t now = rec_now_ms();
    if (s_clock_ms == 0u || (uint32_t)(now - s_clock_ms) >= 1000u) {
        rec_clock_t c = {0};
        c.valid = (s_clock != NULL) && s_clock(&c.year, &c.mon, &c.day, &c.hour, &c.min, &c.sec);
        s_clock_cache = c;
        s_clock_ms = now != 0u ? now : 1u;
    }
    if (out != NULL) *out = s_clock_cache;
    return s_clock_cache.valid;
}

/* 只读上次结果：状态投影每 30ms 一拍，不能在状态锁里打 I2C。 */
static bool clock_peek(void)
{
    return s_clock_cache.valid;
}

static bool path_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

/* 目标路径：date && 时钟有效 ⇒ `<prefix>_YYYYMMDD-HHMMSS.wav`；否则第一个空的
 * `<prefix>_NNNN.wav`（1..9999）。已存在且不允许覆盖 ⇒ ESP_ERR_INVALID_STATE；
 * 序号用尽 ⇒ ESP_ERR_NOT_FOUND。 */
static esp_err_t build_path(char out[REC_PATH_MAX], bool overwrite)
{
    rec_clock_t clk;
    if (s_date_on && clock_get(&clk)) {
        char name[REC_NAME_LEN];
        if (rec_name_format(name, sizeof name, s_name, true, clk.year, clk.mon, clk.day, clk.hour,
                            clk.min, clk.sec, 0) == 0) {
            return ESP_ERR_INVALID_ARG;
        }
        if (snprintf(out, REC_PATH_MAX, "%s/%s.wav", REC_DIR, name) >= (int)REC_PATH_MAX) {
            return ESP_ERR_INVALID_SIZE;
        }
        if (!overwrite && path_exists(out)) return ESP_ERR_INVALID_STATE;
        return ESP_OK;
    }
    for (uint32_t seq = 1; seq <= 9999u; seq++) {
        char name[REC_NAME_LEN];
        if (rec_name_format(name, sizeof name, s_name, false, 0, 0, 0, 0, 0, 0, seq) == 0) {
            return ESP_ERR_INVALID_ARG;
        }
        if (snprintf(out, REC_PATH_MAX, "%s/%s.wav", REC_DIR, name) >= (int)REC_PATH_MAX) {
            return ESP_ERR_INVALID_SIZE;
        }
        if (!path_exists(out)) return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

static void set_err(sloop_rec_err_t err)
{
    s_last_err = err;
}

sloop_rec_err_t sloop_rec_last_error(void)
{
    return s_last_err;
}

const char *sloop_rec_err_name(sloop_rec_err_t err)
{
    switch (err) {
    case SLOOP_REC_ERR_NONE: return "none";
    case SLOOP_REC_ERR_INVALID: return "invalid";
    case SLOOP_REC_ERR_NO_UAC: return "no_uac";
    case SLOOP_REC_ERR_UNSUPPORTED: return "unsupported";
    case SLOOP_REC_ERR_SD: return "sd";
    case SLOOP_REC_ERR_EXISTS: return "exists";
    case SLOOP_REC_ERR_FULL: return "full";
    case SLOOP_REC_ERR_BUSY: return "busy";
    case SLOOP_REC_ERR_IO: return "io";
    case SLOOP_REC_ERR_SD_LOST: return "sd_lost";
    case SLOOP_REC_ERR_LINK: return "link";
    }
    return "invalid";
}

void sloop_rec_set_clock(sloop_rec_clock_fn fn)
{
    s_clock = fn;
    s_clock_ms = 0; /* 下次访问立即重读 */
    /* 注册时（main，UI 启动前）读一次：状态投影只读缓存，不在状态锁里打 I2C。 */
    (void)clock_get(NULL);
}

esp_err_t sloop_rec_set_date(bool on)
{
    s_date_on = on;
    return ESP_OK;
}

bool sloop_rec_date(void)
{
    return s_date_on;
}

esp_err_t sloop_rec_set_name(const char *prefix)
{
    if (!rec_name_valid(prefix)) {
        set_err(SLOOP_REC_ERR_INVALID);
        return ESP_ERR_INVALID_ARG;
    }
    size_t n = 0;
    while (prefix[n] != '\0') n++;
    memcpy(s_name, prefix, n);
    s_name[n] = '\0';
    return ESP_OK;
}

/* 页面旋钮的范围（与 console `REC DYN SET` 同一套）：越界拒绝、配置不变。 */
static bool dyn_cfg_valid(const sloop_dyn_cfg_t *c)
{
    return c->thr_db >= -60 && c->thr_db <= 0 && c->ratio10 >= 10u && c->ratio10 <= 200u &&
           c->atk_ms <= 100u && c->rel10 >= 1u && c->rel10 <= 100u && c->knee_db <= 24u &&
           c->makeup_db >= 0 && c->makeup_db <= 24 && c->ceil10 >= -60 && c->ceil10 <= 0 &&
           c->lim_rel10 >= 1u && c->lim_rel10 <= 100u;
}

esp_err_t sloop_rec_set_dyn(const sloop_dyn_cfg_t *cfg)
{
    static const sloop_dyn_cfg_t k_off = {
        .comp_on = false, .thr_db = -18, .ratio10 = 30, .atk_ms = 10, .rel10 = 15,
        .knee_db = 6, .makeup_db = 0, .lim_on = false, .ceil10 = -10, .lim_rel10 = 10,
    };
    if (cfg == NULL) cfg = &k_off;
    if (!dyn_cfg_valid(cfg)) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_lock);
    s_dyn_cfg = *cfg;
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

bool sloop_rec_dyn(sloop_dyn_cfg_t *out)
{
    if (out == NULL) return false;
    portENTER_CRITICAL(&s_lock);
    *out = s_dyn_cfg;
    portEXIT_CRITICAL(&s_lock);
    return true;
}

static void take_reset_locked(void)
{
    s_frames = 0;
    s_bytes = 0;
    s_peak[0] = 0;
    s_peak[1] = 0;
    /* lock / lock_out / ppm_blocks 不在这里清：它们是监听诊断，REC START 不清；
     * monitor(on) 在 s_monitoring 仍为 false 时单独清零（无并发写）。 */
}

static void an_cycle_reset(void)
{
    s_cyc_l2 = 0;
    s_cyc_r2 = 0;
    s_cyc_peak[0] = 0;
    s_cyc_peak[1] = 0;
    s_cyc_lo = 32767;
    s_cyc_hi = -32768;
    s_cyc_any = false;
    s_cyc_clip = false;
}

/* 监听关闭/断链：保留最后一帧频谱（任务要求），level/pan/clip 归零并置 valid=0。 */
static void an_stop(void)
{
    if (s_an == NULL) return;
    portENTER_CRITICAL(&s_an_lock);
    s_an->valid = 0;
    s_an->pan = 0;
    s_an->level[0] = 0;
    s_an->level[1] = 0;
    s_an->clip = 0;
    portEXIT_CRITICAL(&s_an_lock);
}

/* 分析器任务：FFT 与 4096 帧拷贝不占采集任务（UAC 读一旦被拖慢，驱动环溢出会
 * 悄悄丢样：Task 31 起在采集任务里跑分析，10 分钟监听丢了 ~0.27% 的帧、under 268）。
 * 优先级 2（低于写盘 3/采集 4/音频 5），20 ms 醒一次、66 ms 一次 FFT。 */
static void an_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (!s_monitoring || !s_an_on || s_spec == NULL || s_an == NULL) continue;
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        if ((uint32_t)(now - s_an_last_ms) >= REC_AN_PERIOD_MS) an_run(now);
    }
}

/* 一个分析周期（约 66 ms）：4096 点 FFT + pan/level/clip/波形列，发布快照。
 * 只在分析器任务（an_task）里调用；FFT 缓冲与页面读的快照不是同一块。 */
static void an_run(uint32_t now)
{
    if (s_spec == NULL || s_an == NULL || s_an_mono == NULL || s_an_fft == NULL ||
        s_spec_out == NULL) return;

    /* 环形 → 时间序（最旧 → 最新）；不足 4096 帧时前端是监视开始前清零的 0。 */
    for (uint32_t i = 0; i < REC_AN_MONO; i++) {
        s_an_fft[i] = s_an_mono[(s_an_pos + i) & (REC_AN_MONO - 1u)];
    }
    sloop_spec_analyze(s_spec, s_an_fft, REC_AN_MONO, s_spec_out);

    /* 声像：一个分析周期内左右声道的 RMS 能量差；静音/居中 = 0。 */
    int8_t pan = 0;
    if (s_cyc_l2 != 0u || s_cyc_r2 != 0u) {
        const double l = sqrt((double)s_cyc_l2);
        const double r = sqrt((double)s_cyc_r2);
        if (l + r > 0.0) {
            double p = 100.0 * (r - l) / (l + r);
            if (p > 100.0) p = 100.0;
            else if (p < -100.0) p = -100.0;
            pan = (int8_t)lrint(p);
        }
    }

    /* 电平：本周期峰值与上一保持值 ×0.92 取大，钳 0..32767。 */
    uint16_t level[2];
    for (int c = 0; c < 2; c++) {
        uint32_t peak = s_cyc_peak[c] > 32767u ? 32767u : s_cyc_peak[c];
        const uint32_t held = ((uint32_t)s_an_lvl_hold[c] * 92u) / 100u;
        if (peak < held) peak = held;
        if (peak > 32767u) peak = 32767u;
        s_an_lvl_hold[c] = (uint16_t)peak;
        level[c] = (uint16_t)peak;
    }

    /* 波形：本周期单声道 min/max 作为最新一列；旧列左移，[255] 恒为最新。 */
    const int16_t lo = s_cyc_any ? s_cyc_lo : 0;
    const int16_t hi = s_cyc_any ? s_cyc_hi : 0;
    portENTER_CRITICAL(&s_an_lock);
    memcpy(s_an->spectrum, s_spec_out, sizeof s_an->spectrum);
    memmove(&s_an->wave_lo[0], &s_an->wave_lo[1], (REC_AN_WAVE - 1u) * sizeof s_an->wave_lo[0]);
    memmove(&s_an->wave_hi[0], &s_an->wave_hi[1], (REC_AN_WAVE - 1u) * sizeof s_an->wave_hi[0]);
    s_an->wave_lo[REC_AN_WAVE - 1u] = lo;
    s_an->wave_hi[REC_AN_WAVE - 1u] = hi;
    s_an->pan = pan;
    s_an->level[0] = level[0];
    s_an->level[1] = level[1];
    s_an->clip = s_cyc_clip ? 1u : 0u;
    s_an->valid = 1u;
    portEXIT_CRITICAL(&s_an_lock);

    an_cycle_reset();
    s_an_last_ms = now != 0u ? now : 1u;
}

void sloop_rec_an_enable(bool on)
{
    s_an_on = on;
    if (!on && s_an != NULL) {
        portENTER_CRITICAL(&s_an_lock);
        s_an->valid = 0;
        portEXIT_CRITICAL(&s_an_lock);
    }
}

void sloop_rec_analyze(sloop_rec_an_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    if (s_an == NULL) return;
    portENTER_CRITICAL(&s_an_lock);
    *out = *s_an;
    portEXIT_CRITICAL(&s_an_lock);
}

esp_err_t sloop_rec_init(void)
{
    if (s_inited) return ESP_OK;
    if (s_ring_mem == NULL) {
        s_ring_mem = heap_caps_malloc(REC_RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_mix_buf == NULL) {
        s_mix_buf = heap_caps_malloc((REC_MIX_CHUNK + 2u) * REC_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_mix_in == NULL) {
        s_mix_in = heap_caps_malloc(REC_MIX_IN_FRAMES * REC_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    /* Task 31 分析器缓冲：失败只关分析（REC AN 恒 valid=0），不影响监听/录音。 */
    if (s_an_mono == NULL) {
        s_an_mono = heap_caps_malloc(REC_AN_MONO * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_an_fft == NULL) {
        s_an_fft = heap_caps_malloc(REC_AN_MONO * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_spec_mem == NULL) {
        s_spec_mem = heap_caps_malloc(sloop_spec_bytes(48000u), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_spec_out == NULL) {
        s_spec_out = heap_caps_malloc(SLOOP_SPEC_POINTS * sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_an == NULL) {
        s_an = heap_caps_malloc(sizeof *s_an, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_an_mono == NULL || s_an_fft == NULL || s_spec_mem == NULL || s_spec_out == NULL ||
        s_an == NULL) {
        ESP_LOGW(TAG, "分析器缓冲分配失败（mono=%p fft=%p spec=%p out=%p）：REC AN 恒 valid=0",
                 (void *)s_an_mono, (void *)s_an_fft, (void *)s_spec_mem, (void *)s_spec_out);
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
    if (s_an_task == NULL) {
        if (xTaskCreateWithCaps(an_task, "sloop_rec_an", 4096, NULL, 2, &s_an_task,
                                MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGW(TAG, "分析器任务创建失败（REC AN 恒 valid=0）");
            s_an_task = NULL;
        }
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
    out->file = s_file;
    /* Task 30：压限器最近一块、命名、CRC、写环丢弃与 +date 生效位。 */
    int8_t gr = 0;
    uint8_t clip = 0;
    rec_writer_dyn(&gr, &clip);
    out->gr_db = gr;
    out->clip = clip;
    out->name = s_name;
    out->crc = s_last_crc;
    out->take_frames = s_take_out_frames;
    out->take_bytes = s_take_out_bytes;
    out->wdrop = rec_writer_drops();
    out->date = (s_date_on && clock_peek()) ? 1u : 0u;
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
        an_stop();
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
    s_drift = 0.0;
    portENTER_CRITICAL(&s_lock);
    take_reset_locked();
    portEXIT_CRITICAL(&s_lock);

    /* Task 31：新会话从清空的单声道环开始；频谱表按本次流率创建（失败只关分析）。
     * 此刻 s_ring_on/s_monitoring 仍 false，采集任务不会进分析路径。 */
    an_cycle_reset();
    s_an_pos = 0;
    s_an_lvl_hold[0] = 0;
    s_an_lvl_hold[1] = 0;
    if (s_an_mono != NULL) memset(s_an_mono, 0, REC_AN_MONO * sizeof(int16_t));
    s_spec = (s_an_mono != NULL && s_an_fft != NULL && s_spec_mem != NULL && s_spec_out != NULL)
                 ? sloop_spec_create(st.rate, s_spec_mem, sloop_spec_bytes(st.rate))
                 : NULL;
    if (s_spec == NULL) {
        ESP_LOGW(TAG, "分析器不可用（PSRAM/频谱表创建失败），REC AN 恒 valid=0");
    }
    s_an_last_ms = rec_now_ms();
    portENTER_CRITICAL(&s_an_lock);
    if (s_an != NULL) {
    s_an->valid = 0; /* 频谱保留上一帧；首个分析周期完成后置 1 */
    s_an->pan = 0;
    s_an->level[0] = 0;
    s_an->level[1] = 0;
    s_an->clip = 0;
    memset(s_an->wave_lo, 0, sizeof s_an->wave_lo);
    memset(s_an->wave_hi, 0, sizeof s_an->wave_hi);
    }
    portEXIT_CRITICAL(&s_an_lock);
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
    return sloop_rec_record_ex(on, false);
}

esp_err_t sloop_rec_record_ex(bool on, bool overwrite)
{
    if (!on) {
        if (!s_recording) {
            set_err(SLOOP_REC_ERR_INVALID);
            return ESP_ERR_INVALID_STATE;
        }
        /* 先停采集端再排空：capture 任务再读到 s_recording 时已在收尾。 */
        s_recording = false;
        uint32_t bytes = 0, frames = 0, crc = 0;
        const esp_err_t err = rec_writer_end(&bytes, &frames, &crc);
        if (err == ESP_OK || err == ESP_FAIL) {
            /* frames/bytes 是采集量（监听期间也涨）；文件量单独记 take_*，
             * REC STOP / 页面读 take_*，不受此后监听帧的干扰。 */
            s_take_out_frames = frames;
            s_take_out_bytes = bytes;
            s_last_crc = crc;
        }
        if (err == ESP_FAIL) {
            set_err(SLOOP_REC_ERR_SD_LOST);
            return ESP_FAIL;
        }
        if (err != ESP_OK) {
            set_err(SLOOP_REC_ERR_IO);
            return err;
        }
        set_err(SLOOP_REC_ERR_NONE);
        return ESP_OK;
    }

    set_err(SLOOP_REC_ERR_NONE);
    if (s_recording) {
        set_err(SLOOP_REC_ERR_INVALID);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_ring_mem == NULL) {
        set_err(SLOOP_REC_ERR_INVALID);
        return ESP_ERR_INVALID_STATE;
    }
    rec_uac_stream_t st;
    rec_uac_stream(&st);
    if (st.uac != 1) {
        set_err(SLOOP_REC_ERR_NO_UAC);
        return ESP_ERR_INVALID_STATE;
    }
    if (st.channels != 2 || st.bits != 16 ||
        (st.rate != SLOOP_REC_OUT_RATE && st.rate != 48000u)) {
        set_err(SLOOP_REC_ERR_UNSUPPORTED);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (sloop_fs_ensure(FS_SD) != ESP_OK) {
        set_err(SLOOP_REC_ERR_SD);
        return ESP_ERR_INVALID_STATE;
    }
    (void)mkdir(REC_DIR, 0777); /* 已存在 = 正常；只在本目录下写 */

    char path[REC_PATH_MAX];
    esp_err_t err = build_path(path, overwrite);
    if (err == ESP_ERR_INVALID_STATE) {
        set_err(SLOOP_REC_ERR_EXISTS);
        return err;
    }
    if (err == ESP_ERR_NOT_FOUND) {
        set_err(SLOOP_REC_ERR_FULL);
        return ESP_ERR_INVALID_STATE;
    }
    if (err != ESP_OK) {
        set_err(SLOOP_REC_ERR_IO);
        return err;
    }

    err = rec_writer_init();
    if (err != ESP_OK) {
        set_err(SLOOP_REC_ERR_IO);
        return err;
    }
    /* Task 31：本次 take 的压限配置在此取一次快照（take 中改页面不影响本次文件）。 */
    {
        sloop_dyn_cfg_t dyn;
        (void)sloop_rec_dyn(&dyn);
        rec_writer_set_dyn(&dyn);
    }
    const uint32_t need = REC_TAKE_SECONDS * st.rate * REC_FRAME_BYTES;
    if (s_take_mem == NULL || s_take_capacity < need) {
        if (s_take_mem != NULL) heap_caps_free(s_take_mem);
        s_take_mem = heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_take_capacity = s_take_mem != NULL ? need : 0u;
    }
    if (s_take_mem == NULL) {
        set_err(SLOOP_REC_ERR_IO);
        return ESP_ERR_NO_MEM;
    }
    memset(s_take_mem, 0, s_take_capacity);

    err = rec_writer_begin(path, st.rate, 2);
    if (err != ESP_OK) {
        set_err(SLOOP_REC_ERR_IO);
        return err;
    }

    snprintf(s_file, sizeof s_file, "%s", path);
    s_take_out_frames = 0;
    s_take_out_bytes = 0;
    s_take_frames = 0;
    s_take_rate = st.rate;
    s_last_crc = 0;
    portENTER_CRITICAL(&s_lock);
    take_reset_locked();
    portEXIT_CRITICAL(&s_lock);
    s_recording = true;
    ESP_LOGI(TAG, "录音开始: %s（%u Hz 立体声 16-bit）", path, (unsigned)st.rate);
    return ESP_OK;
}

bool sloop_rec_take_to_pcm(int16_t **out, size_t *frames, uint32_t *rate, uint8_t *ch)
{
    if (out == NULL || frames == NULL || rate == NULL || ch == NULL) return false;
    const uint32_t have = s_take_frames; /* 快照：采集端只追加、不回头改已拷贝的帧 */
    if (s_take_mem == NULL || have == 0u || s_take_rate == 0u) return false;
    const size_t bytes = (size_t)have * REC_FRAME_BYTES;
    int16_t *pcm = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (pcm == NULL) return false;
    memcpy(pcm, s_take_mem, bytes);
    *out = pcm;
    *frames = have;
    *rate = s_take_rate;
    *ch = 2;
    return true;
}

esp_err_t sloop_rec_selftest(uint32_t sec, char *path, size_t cap, uint32_t *bytes,
                             uint32_t *frames, uint32_t *crc)
{
    set_err(SLOOP_REC_ERR_NONE);
    if (sec < 1u || sec > 600u || path == NULL || cap == 0u || bytes == NULL || frames == NULL ||
        crc == NULL) {
        set_err(SLOOP_REC_ERR_INVALID);
        return ESP_ERR_INVALID_ARG;
    }
    if (s_recording || rec_writer_active()) {
        set_err(SLOOP_REC_ERR_BUSY);
        return ESP_ERR_INVALID_STATE;
    }
    if (sloop_fs_ensure(FS_SD) != ESP_OK) {
        set_err(SLOOP_REC_ERR_SD);
        return ESP_ERR_INVALID_STATE;
    }
    (void)mkdir(REC_DIR, 0777);

    char tmp[REC_PATH_MAX];
    esp_err_t err = build_path(tmp, true); /* 重复自检覆盖同一秒的文件 */
    if (err == ESP_ERR_NOT_FOUND) {
        set_err(SLOOP_REC_ERR_FULL);
        return ESP_ERR_INVALID_STATE;
    }
    if (err != ESP_OK) {
        set_err(SLOOP_REC_ERR_IO);
        return err;
    }

    rec_uac_stream_t st;
    rec_uac_stream(&st);
    const uint32_t rate =
        (st.rate == SLOOP_REC_OUT_RATE || st.rate == 48000u) ? st.rate : SLOOP_REC_OUT_RATE;
    err = rec_writer_init();
    if (err != ESP_OK) {
        set_err(SLOOP_REC_ERR_IO);
        return err;
    }
    /* Task 31：自检与正式录音走同一份压限配置。 */
    {
        sloop_dyn_cfg_t dyn;
        (void)sloop_rec_dyn(&dyn);
        rec_writer_set_dyn(&dyn);
    }
    err = rec_writer_begin(tmp, rate, 2);
    if (err != ESP_OK) {
        set_err(SLOOP_REC_ERR_IO);
        return err;
    }

    /* 440 Hz 正弦（幅度 1/4 满刻度 = −12 dBFS，左右同相），按 4 096 帧一块生成；
     * 写环剩余空间不足时让出 CPU 等写盘任务排空（环满会丢最旧，自检不能丢）。 */
    const uint32_t block_frames = 4096u;
    int16_t *blk = heap_caps_malloc(block_frames * REC_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    if (blk == NULL) {
        (void)rec_writer_end(NULL, NULL, NULL);
        set_err(SLOOP_REC_ERR_IO);
        return ESP_ERR_NO_MEM;
    }
    const uint64_t total = (uint64_t)sec * rate;
    const double pi2 = 6.28318530717958647692;
    const double step = pi2 * 440.0 / (double)rate;
    double phase = 0.0;
    uint64_t done = 0;
    uint32_t blocks = 0;
    while (done < total) {
        /* 生成是纯 CPU 循环（console 任务上下文）：每 8 块让出 1 tick，否则同核 IDLE
         * 被饿到 task_wdt（自检 20 s 实测触发过）。 */
        if (++blocks >= 8u) {
            blocks = 0;
            vTaskDelay(1);
        }
        uint64_t left = total - done;
        const uint32_t n = (uint32_t)(left < block_frames ? left : block_frames);
        for (uint32_t i = 0; i < n; i++) {
            const int16_t v = (int16_t)(sin(phase) * 8192.0);
            blk[i * 2u] = v;
            blk[i * 2u + 1u] = v;
            phase += step;
            if (phase >= pi2) phase -= pi2;
        }
        const uint32_t nbytes = n * REC_FRAME_BYTES;
        uint32_t off = 0;
        int64_t stall_deadline = esp_timer_get_time() + 10000000; /* 10 s 无空间 = SD 卡死 */
        while (off < nbytes) {
            if (rec_writer_free() < nbytes - off) {
                if (esp_timer_get_time() > stall_deadline) {
                    heap_caps_free(blk);
                    (void)rec_writer_end(NULL, NULL, NULL);
                    set_err(SLOOP_REC_ERR_IO);
                    ESP_LOGW(TAG, "REC SELFTEST 写盘 10 s 无进展（SD 阻塞）");
                    return ESP_ERR_TIMEOUT;
                }
                vTaskDelay(1);
                continue;
            }
            stall_deadline = esp_timer_get_time() + 10000000;
            off += rec_writer_feed((const uint8_t *)blk + off, nbytes - off);
        }
        done += n;
    }
    heap_caps_free(blk);

    err = rec_writer_end(bytes, frames, crc);
    if (err == ESP_OK || err == ESP_FAIL) {
        s_take_out_frames = *frames;
        s_take_out_bytes = *bytes;
    }
    if (err == ESP_FAIL) {
        set_err(SLOOP_REC_ERR_SD_LOST);
        return ESP_FAIL;
    }
    if (err != ESP_OK) {
        set_err(SLOOP_REC_ERR_IO);
        return err;
    }
    snprintf(path, cap, "%s", tmp);
    ESP_LOGI(TAG, "REC SELFTEST 完成: %s bytes=%" PRIu32 " frames=%" PRIu32 " crc=0x%08" PRIx32,
             path, *bytes, *frames, *crc);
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

    const bool an = mon && st.channels == 2 && st.bits == 16 &&
                    (st.rate == SLOOP_REC_OUT_RATE || st.rate == 48000u) && s_spec != NULL &&
                    s_an_mono != NULL && s_an_fft != NULL && s_spec_out != NULL;
    if (st.channels == 2 && st.bits == 16) {
        uint16_t pl = 0, pr = 0;
        for (uint32_t i = 0; i + 3 < bytes; i += 4) {
            const int16_t l = (int16_t)(uint16_t)((uint16_t)data[i] | ((uint16_t)data[i + 1] << 8));
            const int16_t r = (int16_t)(uint16_t)((uint16_t)data[i + 2] | ((uint16_t)data[i + 3] << 8));
            const uint16_t al = (uint16_t)(l < 0 ? -l : l);
            const uint16_t ar = (uint16_t)(r < 0 ? -r : r);
            if (al > pl) pl = al;
            if (ar > pr) pr = ar;
            if (an) {
                /* Task 31：单声道 (L+R)/2 进 4096 帧环（频谱），同时累计本分析周期的
                 * 波形 min/max、pan 能量、峰值与 clip。全在采集任务里，音频任务不做。 */
                const int16_t m = (int16_t)(((int32_t)l + (int32_t)r) / 2);
                s_an_mono[s_an_pos] = m;
                s_an_pos = (s_an_pos + 1u) & (REC_AN_MONO - 1u);
                if (m < s_cyc_lo) s_cyc_lo = m;
                if (m > s_cyc_hi) s_cyc_hi = m;
                s_cyc_l2 += (uint64_t)((int32_t)l * (int32_t)l);
                s_cyc_r2 += (uint64_t)((int32_t)r * (int32_t)r);
                if (al > s_cyc_peak[0]) s_cyc_peak[0] = al;
                if (ar > s_cyc_peak[1]) s_cyc_peak[1] = ar;
                if (al >= 32767u || ar >= 32767u) s_cyc_clip = true;
                s_cyc_any = true;
            }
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

    if (rec && frame_bytes == REC_FRAME_BYTES) {
        /* 前 ≤10 s 留给采样页的 Record（take_to_pcm）；写盘走独立写环，两者互不等待。 */
        if (s_take_mem != NULL) {
            const uint32_t cap = REC_TAKE_SECONDS * s_take_rate;
            const uint32_t have = s_take_frames;
            if (have < cap) {
                uint32_t n = frames;
                if (n > cap - have) n = cap - have;
                memcpy(s_take_mem + (size_t)have * REC_FRAME_BYTES, data,
                       (size_t)n * REC_FRAME_BYTES);
                s_take_frames = have + n;
            }
        }
        rec_writer_feed(data, bytes);
    }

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
        /* 起流瞬态（UAC 分段交付 + 首批消费）会短暂落到下界以下；1 s 内不判失锁。 */
        s_lock_settle_until = (uint32_t)(esp_timer_get_time() / 1000) + 1000u;
    }

    rec_uac_stream_t st;
    rec_uac_stream(&st);
    const uint32_t rate = st.rate ? st.rate : SLOOP_REC_OUT_RATE;
    /* 会话中途设备率变成未知值（链路正在重开）：本块不动，等 monitor 重新初始化
     * s_src；否则会拿旧 s_src 的 step/pos 去套新率。 */
    if (rate != SLOOP_REC_OUT_RATE && rate != 48000u) return;

    if (rate == SLOOP_REC_OUT_RATE) {
        /* 同频直通 + 填充度闭环：FM-1 的 44.1k 与 I2S 的 44.1k 不是同一个时钟（实测差
         * ~0.3%：10 分钟监听 ring 从 0.5s 排空，under/lock 频发）。目标 500ms、比例修正
         * ±0.5%，以整帧「补/丢」落地——一个样点级的 slip，听不出来。 */
        const uint32_t lvl = rec_ring_level_frames(&s_ring);
        const uint32_t lvl_ms = rate ? (uint32_t)(((uint64_t)lvl * 1000u) / rate) : 0u;
        s_drift += ((double)lvl_ms - 500.0) * 0.005 * (double)frames / 500.0;
        int32_t slip = 0;
        if (s_drift >= 1.0) {
            slip = 1;
            s_drift -= 1.0;
        } else if (s_drift <= -1.0) {
            slip = -1;
            s_drift += 1.0;
        }
        uint32_t done = 0;
        while (done < frames) {
            uint32_t n = frames - done;
            if (n > REC_MIX_CHUNK) n = REC_MIX_CHUNK;
            uint32_t ask = n;
            if (slip > 0) ask = n + 1u;
            else if (slip < 0 && n > 1u) ask = n - 1u;
            const uint32_t got = rec_ring_read(&s_ring, s_mix_buf, ask);
            uint32_t use = got;
            if (slip > 0 && got > n) use = n; /* 多读的一帧丢掉 */
            if (slip < 0 && got > 0u && got < n) {
                /* 少读一帧：复制最后一帧凑满输出（under 已由 rec_ring_read 计） */
                s_mix_buf[got * 2u] = s_mix_buf[(got - 1u) * 2u];
                s_mix_buf[got * 2u + 1u] = s_mix_buf[(got - 1u) * 2u + 1u];
                use = got + 1u;
            }
            const uint32_t room = frames - done;
            if (use > room) use = room;
            for (uint32_t i = 0; i < use; i++) {
                block[(done + i) * 2u] += s_mix_buf[i * 2u];
                block[(done + i) * 2u + 1u] += s_mix_buf[i * 2u + 1u];
            }
            done += use;
            if (got < ask) break; /* 环空：欠载已由 ring 计数，不写（保持引擎块原样） */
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
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (now_ms < s_lock_settle_until) {
        s_lock_out = false;
    } else if (level_ms < REC_LOCK_MIN_MS || level_ms > REC_LOCK_MAX_MS) {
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
    an_stop();
    /* Task 30：链路消失时收掉在录的 take（回填头、flush、保留已写部分），
     * 不把文件留在打开态等下一次链路。 */
    if (s_recording) {
        uint32_t bytes = 0, frames = 0, crc = 0;
        s_recording = false;
        const esp_err_t err = rec_writer_end(&bytes, &frames, &crc);
        if (err == ESP_OK || err == ESP_FAIL) {
            portENTER_CRITICAL(&s_lock);
            s_bytes = bytes;
            s_frames = frames;
            portEXIT_CRITICAL(&s_lock);
            s_last_crc = crc;
        }
        set_err(err == ESP_FAIL ? SLOOP_REC_ERR_SD_LOST : SLOOP_REC_ERR_LINK);
        ESP_LOGW(TAG, "链路消失：录音收尾 frames=%" PRIu32 " bytes=%" PRIu32, frames, bytes);
    }
}
