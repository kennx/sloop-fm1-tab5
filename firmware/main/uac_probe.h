/*
 * sloop-fm1-tab5 — FM-1 UAC1 采集首验（5E-1 Task 5，临时诊断；Task 28 并入 sloop_rec）
 *
 * 只读诊断：按 VID/PID 0x1209:0x0001 打开 FM-1 的 Audio Streaming 接口、枚举 alt 参数、
 * 起流读 N ms 后停流关闭。不接页面、不持久化、不影响同一设备上的 USB-MIDI 会话。
 * 事件处理任务（uac_host_handle_events）栈在 PSRAM；USB Host Library 已由 usb_fm1 安装，
 * 本模块**不再调用 usb_host_install()**。
 */
#ifndef APP_UAC_PROBE_H
#define APP_UAC_PROBE_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* console 错误令牌的对应物（FM1 UAC ERR <no_dev|open|alt|start|read>） */
typedef enum {
    APP_UAC_PROBE_OK = 0,
    APP_UAC_PROBE_ERR_NO_DEV, /* 驱动未装 / 设备不在 / 没有 RX 流 */
    APP_UAC_PROBE_ERR_OPEN,   /* uac_host_device_open_with_vid_pid 失败 */
    APP_UAC_PROBE_ERR_ALT,    /* alt 枚举失败或没有可用参数 */
    APP_UAC_PROBE_ERR_START,  /* uac_host_device_start 失败 */
    APP_UAC_PROBE_ERR_READ,   /* 读出错或整个窗口没有拿到任何数据 */
} app_uac_probe_err_t;

typedef struct {
    uint32_t ms;     /* 实际计时窗口（请求值） */
    uint32_t frames; /* bytes / (channels * subframe_size) */
    uint32_t bytes;  /* 累计读到的字节数 */
    uint32_t peak;   /* 16-bit 采样绝对峰值（0..32767）；位深不是 16 时为 0 */
    uint32_t under;  /* 读请求超时/零字节的次数 */
    uint32_t over;   /* 传输错误事件次数（环溢出在驱动内部，探针层不可观测） */
} app_uac_probe_read_t;

/* 安装 UAC 驱动（create_background_task=false）+ 建 PSRAM 事件任务。须在 usb_fm1_start 成功后调用；
 * 幂等。失败返回错误码，不崩。 */
esp_err_t app_uac_probe_init(void);

/* 打开设备并枚举 alt（不 start）。逐 alt 打印参数，再打印首选行；返回 OK 或错误。
 * alt_count（可 NULL）返回设备列出的 alt 总数。 */
app_uac_probe_err_t app_uac_probe_info(uint8_t *alt_count);

/* 打开设备 → 选率（优先 44 100，其次 48 000）→ start → 读 ms → stop → close。
 * 成功时填 out 并返回 OK；读失败仍填 out（部分读数）并返回 READ。 */
app_uac_probe_err_t app_uac_probe_read(uint32_t ms, app_uac_probe_read_t *out);

#ifdef __cplusplus
}
#endif

#endif /* APP_UAC_PROBE_H */
