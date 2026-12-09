/*
 * sloop-fm1-tab5 — sloop_rec：FM-1 UAC1 采集、监听混音与录音（5E-6）
 *
 * 联动模式下 FM-1 的 USB 音频是唯一声源：常驻采集任务把 UAC1 RX 流读进 PSRAM 环，
 * 音频任务在引擎渲染之后把环里的帧加进同一块（引擎此时已被 sloop_core_output_mute
 * 静音）。录音（Task 30）与监听共用这一条采集流与同一个环。
 *
 * 全仓库只有本组件调用 uac_host_install/device_open/device_start（唯一 UAC 打开路径）。
 * 依赖 USB Host Library 已由 usb_fm1 安装；本组件**不调用 usb_host_install()**。
 */
#ifndef SLOOP_REC_H
#define SLOOP_REC_H

#include "esp_err.h"
#include "sloop_dyn.h"
#include "sloop_spec.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 混音输出速率 = sloop_hal/sloop_core 的 44 100。44.1k 设备直通；48k 设备走
 * 分数步长 SRC（src.c，step = 160/147）。 */
#define SLOOP_REC_OUT_RATE 44100u

typedef struct {
    uint8_t uac;            /* 0 无 / 1 已开流 / 2 错误 */
    uint32_t rate; uint8_t channels, bits;
    uint8_t monitoring, recording;   /* 0/1 */
    uint32_t frames; uint32_t bytes; /* 本次 take（REC START / REC MONITOR on 起）；停止后 = 已在文件里的量 */
    uint16_t peak[2]; int16_t gr_db; uint8_t clip;
    uint32_t xrun, under, over;      /* 环：欠载 / 溢出 / 起流失败累计 */
    const char *file;                /* 最近一次 take 的路径（无则 ""） */
    uint32_t lock;                   /* 监听填充度越界 [0.25 s, 1.4 s] 的次数（边沿计数） */
    /* 5E-6 Task 30 */
    const char *name;                /* 当前文件名前缀（默认 "FM1"） */
    uint32_t crc;                    /* 最近一次 take 的 PCM CRC32 */
    uint32_t wdrop;                  /* 本次 take 写环因落盘慢丢掉的帧数 */
    uint8_t date;                    /* +date 生效（开关开且时钟有效） */
    /* 最近一次 take 的文件量（写盘任务的真值；与 frames/bytes 的「采集量」区分）。
     * REC STOP 与页面用这两个字段报告文件大小。 */
    uint32_t take_frames, take_bytes;
} sloop_rec_state_t;

/* 装 UAC 驱动 + 事件/采集任务；重复调用幂等。须在 usb_fm1_start 成功后调用。
 * 任何 PSRAM 分配失败返回错误码（状态里 uac=2），不 abort。 */
esp_err_t sloop_rec_init(void);

/* 线程安全快照；out 为空忽略。 */
void sloop_rec_state(sloop_rec_state_t *out);

/* 非阻塞：只开采集端并交预填给音频任务（调用方可能在 console/状态锁上下文）。
 * 未开流/非立体声 16-bit/未知率 ⇒ 错误码；44.1k 直通、48k SRC 可用。 */
esp_err_t sloop_rec_monitor(bool on);

/* ---- 5E-6 Task 30：WAV 写 SD + 命名 + 自检 + 采样桥 -------------------------- */

/* 时间源（main 注册 app_rtc_now）：成功填 0-based tm 字段。未注册/RTC 无效 ⇒ 命名回退序号。 */
typedef bool (*sloop_rec_clock_fn)(int *year, int *mon, int *day, int *hour, int *min, int *sec);
void sloop_rec_set_clock(sloop_rec_clock_fn fn);

esp_err_t sloop_rec_set_date(bool on);            /* +date，默认 on；无有效时钟时只影响是否尝试 */
bool sloop_rec_date(void);                        /* 当前 +date 开关（不是「有效」；看 state.date） */
esp_err_t sloop_rec_set_name(const char *prefix); /* 1..24 字符 [A-Za-z0-9_-]，默认 "FM1" */

/* 开始/结束一次 take（覆盖 Task 28 的计数语义）：
 * on：需要 uac=1、立体声 16-bit、SD 已挂载（内部 sloop_fs_ensure）；成功回 ESP_OK。
 *     overwrite=false 且目标文件已存在 ⇒ ESP_ERR_INVALID_STATE（console 回 REC ERR exists）。
 *     无 SD ⇒ ESP_ERR_INVALID_STATE（console 回 REC ERR sd）。
 * off：关闭文件、回填头、flush；本次 take 的 path/bytes/frames/crc 留在 state/file。 */
esp_err_t sloop_rec_record(bool on);

/* 同 sloop_rec_record，但可允许覆盖已存在的目标文件（console 的 `REC START OVERWRITE`）。 */
esp_err_t sloop_rec_record_ex(bool on, bool overwrite);

/* 最近一次 take 的前 ≤10 s PCM（设备率、立体声交错 int16，PSRAM 缓冲，调用方 heap_caps_free）。
 * 无 take/无数据 ⇒ false。 */
bool sloop_rec_take_to_pcm(int16_t **out, size_t *frames, uint32_t *rate, uint8_t *ch);

/* 合成 440 Hz 正弦（设备率/立体声 16-bit）走 dyn + 写盘；sec 1..600。 */
esp_err_t sloop_rec_selftest(uint32_t sec, char *path, size_t cap, uint32_t *bytes,
                             uint32_t *frames, uint32_t *crc);

/* 最近一次 record/selftest 失败的原因（console 映射成 `REC ERR <token>`）。 */
typedef enum {
    SLOOP_REC_ERR_NONE = 0,
    SLOOP_REC_ERR_INVALID,
    SLOOP_REC_ERR_NO_UAC,
    SLOOP_REC_ERR_UNSUPPORTED,
    SLOOP_REC_ERR_SD,
    SLOOP_REC_ERR_EXISTS,
    SLOOP_REC_ERR_FULL,
    SLOOP_REC_ERR_BUSY,
    SLOOP_REC_ERR_IO,
    SLOOP_REC_ERR_SD_LOST,
    SLOOP_REC_ERR_LINK,
} sloop_rec_err_t;

sloop_rec_err_t sloop_rec_last_error(void);
const char *sloop_rec_err_name(sloop_rec_err_t err);

/* 由 main 的音频 render 包装调用：把环里的帧（44.1k 直通或 48k SRC）加进已混好的引擎块
 * （int32 交错立体声，44.1kHz）。监听关闭/未预填时零成本返回；环空 ⇒ under++（直通分支
 * 不写、保持引擎块原样；SRC 分支补零）；填充度掉出 [0.25 s, 1.4 s] 记 lock（边沿），
 * 过高分块丢到 ~0.5 s。 */
void sloop_rec_mix(int32_t *block, uint32_t frames);

/* 诊断用（console / Task 30）：环内完整帧数。 */
uint32_t sloop_rec_ring_level(void);

/* ---- 5E-6 Task 31：录音页压限配置与分析器快照（页面 30 ms 拍只读） --------- */

/* Recorder 页分析器快照：服务侧在采集任务里约每 66 ms（15 Hz）更新一次，页面只读。
 *
 * spectrum：sloop_spec 的 192 点 dBFS（20 Hz..20 kHz 对数轴、Hann 4096 点 FFT、
 *           3 dB/oct 倾斜、钳 -120）；监听关闭时保留最后一帧但 valid=0。
 * wave_lo/wave_hi：波形显示列的单声道混合 (L+R)/2 的最小 / 最大值。语义定稿：
 *           **一列 = 一个分析周期（约 66 ms）内全部单声道样本的 min/max**，
 *           `wave_lo[255]`/`wave_hi[255]` 是最新一列，向左依次变旧；256 列环形
 *           覆盖最近 256 个分析周期（约 17 s）。不采用左右声道各一组列。
 * pan：-100（左）..100（右），一个分析周期内左右声道的 RMS 能量差；0 = 居中/静音。
 * level：左右声道在一个分析周期内的峰值，带 0.92/周期的衰减保持，钳 0..32767。
 * clip：本周期内任一声道有 |s| ≥ 32767。 */
typedef struct {
    float spectrum[SLOOP_SPEC_POINTS]; /* dBFS，20 Hz..20 kHz 对数轴（sloop_spec） */
    int16_t wave_lo[256];              /* 单声道混合的每列最小值（[255] 最新） */
    int16_t wave_hi[256];              /* 单声道混合的每列最大值（[255] 最新） */
    int8_t pan;                        /* -100..100（L/R 能量差，0 = 居中） */
    uint16_t level[2];                 /* 0..32767 峰值，带 0.92 衰减保持 */
    uint8_t clip;                      /* 本轮有过 |s| ≥ 32767 */
    uint8_t valid;                     /* 1 = 监听中有数据；0 = 无 */
} sloop_rec_an_t;

/* 线程安全快照（portMUX 临界区只拷本结构）；失败/无数据/未监听 ⇒ valid=0。 */
void sloop_rec_analyze(sloop_rec_an_t *out);

/* 分析器开关（Recorder 页在 build/update 里打开、forget 里关闭）：关掉时 FFT 不跑、
 * REC AN 的 valid=0。离开页面后后台零负载（10 分钟监听的 xrun 只来自页面可见时）。 */
void sloop_rec_an_enable(bool on);

/* 录音页压限参数：NULL = 全关（两开关关、其余字段取上游 Dynamics 默认值）；
 * 非 NULL 时逐字段范围校验（越界 ESP_ERR_INVALID_ARG，配置不变），拷贝后应用。
 * 写盘任务在每次开始 take（REC START / REC SELFTEST）时取一次快照。 */
esp_err_t sloop_rec_set_dyn(const sloop_dyn_cfg_t *cfg);
bool sloop_rec_dyn(sloop_dyn_cfg_t *out);

/* ---- FM1 UAC 诊断（console 的 FM1 UAC INFO|READ；Task 30 复用） ------------- */
#define SLOOP_REC_UAC_ALT_MAX 8u

typedef struct {
    uint8_t alt;
    uint32_t rate;
    uint8_t channels, bits, subframe, format;
    uint8_t freq_type; /* 0 = 连续区间，>0 = 离散值个数 */
    uint32_t freq[SLOOP_REC_UAC_ALT_MAX];
    uint32_t freq_lo, freq_hi;
} sloop_rec_uac_alt_t;

typedef struct {
    uint8_t iface, alts, pick_alt;
    uint32_t rate;
    uint8_t channels, bits;
    uint8_t n_alt;
    sloop_rec_uac_alt_t alt[SLOOP_REC_UAC_ALT_MAX];
} sloop_rec_uac_info_t;

typedef struct {
    uint32_t ms, frames, bytes, peak, under, over;
} sloop_rec_uac_diag_t;

typedef enum {
    SLOOP_REC_UAC_OK = 0,
    SLOOP_REC_UAC_ERR_NO_DEV, /* 驱动未装 / 设备不在 / 没有 RX 流 */
    SLOOP_REC_UAC_ERR_OPEN,   /* uac_host_device_open_with_vid_pid 失败 */
    SLOOP_REC_UAC_ERR_ALT,    /* alt 枚举失败或没有可用参数 */
    SLOOP_REC_UAC_ERR_START,  /* uac_host_device_start 失败 */
    SLOOP_REC_UAC_ERR_READ,   /* 读失败 / 参数非法 */
} sloop_rec_uac_err_t;

/* 枚举 alt（已开流用常驻句柄，否则临时 open/枚举/close —— 同一条打开路径）。 */
sloop_rec_uac_err_t sloop_rec_uac_info(sloop_rec_uac_info_t *out);
/* 对常驻采集流取 ms 窗口的累计差；未开流 ⇒ NO_DEV。 */
sloop_rec_uac_err_t sloop_rec_uac_read(uint32_t ms, sloop_rec_uac_diag_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_REC_H */
