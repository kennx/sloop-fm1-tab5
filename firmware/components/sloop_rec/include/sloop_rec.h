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
    uint32_t frames; uint32_t bytes; /* 本次 take（REC START / REC MONITOR on 起） */
    uint16_t peak[2]; int16_t gr_db; uint8_t clip;
    uint32_t xrun, under, over;      /* 环：欠载 / 溢出 / 起流失败累计 */
    const char *file;                /* 最近一次 take 的路径（Task 30 前恒为 ""） */
    uint32_t lock;                   /* 监听填充度越界 [0.25 s, 1.4 s] 的次数（边沿计数） */
} sloop_rec_state_t;

/* 装 UAC 驱动 + 事件/采集任务；重复调用幂等。须在 usb_fm1_start 成功后调用。
 * 任何 PSRAM 分配失败返回错误码（状态里 uac=2），不 abort。 */
esp_err_t sloop_rec_init(void);

/* 线程安全快照；out 为空忽略。 */
void sloop_rec_state(sloop_rec_state_t *out);

/* 非阻塞：只开采集端并交预填给音频任务（调用方可能在 console/状态锁上下文）。
 * 未开流/非立体声 16-bit/未知率 ⇒ 错误码；44.1k 直通、48k SRC 可用。 */
esp_err_t sloop_rec_monitor(bool on);

/* Task 28：只做采集计数，不写文件；无设备 ⇒ ESP_ERR_INVALID_STATE。 */
esp_err_t sloop_rec_record(bool on);

/* 由 main 的音频 render 包装调用：把环里的帧（44.1k 直通或 48k SRC）加进已混好的引擎块
 * （int32 交错立体声，44.1kHz）。监听关闭/未预填时零成本返回；环空 ⇒ under++（直通分支
 * 不写、保持引擎块原样；SRC 分支补零）；填充度掉出 [0.25 s, 1.4 s] 记 lock（边沿），
 * 过高分块丢到 ~0.5 s。 */
void sloop_rec_mix(int32_t *block, uint32_t frames);

/* 诊断用（console / Task 30）：环内完整帧数。 */
uint32_t sloop_rec_ring_level(void);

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
