/*
 * sloop-fm1-tab5 — sloop_sample：采样源模型 + 导入 job（5E-2 Task 8）
 *
 * 分层：本组件只经 sloop_fs 读文件、sloop_media 解码/组装、sloop_core 的
 * `sloop_store_sample_*` 写本地 USR 槽；页面/console 不直接做文件 I/O。
 * 源 PCM 全是 22 050 Hz 单声道 int16、峰值归一 30 000，缓冲在 PSRAM。
 *
 * 上限（与 spec §3.2 / media_slot_build 同口径）：≤16 源、总 PCM 帧数
 * ≤ MEDIA_SLOT_MAX_DATA × 2 = 162 816 帧（81 408B ADPCM）。
 *
 * 线程：source 的公开入口内部有互斥；job 同一时刻只跑一个，且**在调用任务里同步
 * 执行**（见 sample_job.c 的 flash/cache 约束）。`sample_job_status()` 可在任意任务
 * 调用（内部临界区）。
 */
#ifndef SLOOP_SAMPLE_H
#define SLOOP_SAMPLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAMPLE_SRC_MAX 16u
#define SAMPLE_SRC_MAX_FRAMES (81408u * 2u) /* MEDIA_SLOT_MAX_DATA × 2 */
#define SAMPLE_SRC_RATE 22050u

typedef struct {
    char name[41];                  /* 显示名：来源文件名（含扩展名）或 add_pcm 的名字 */
    uint8_t root, lo, hi, loop;     /* 根音 24..95 / 键域 / loop 模式 0 单发 1 循环 2 按住循环松开放尾 */
    uint32_t frames;                /* 已解码 PCM 帧数（22 050 Hz 单声道） */
} sample_src_info_t;

/* 解码/重采样到 22 050 Hz 单声道 + 峰值归一 30 000；成功即成为列表末尾的一行。
 * 先试 FS_STORAGE，再试 FS_SD（路径是卷内相对路径）。失败返回 false 且不改列表。 */
bool sample_src_add_path(const char *path, uint8_t root, uint8_t lo, uint8_t hi, uint8_t loop);

/* Record 桥（Task 30）：把 22 050 Hz 单声道 PCM 直接加为一行（不再解码/重采样）。 */
bool sample_src_add_pcm(const int16_t *pcm, size_t frames, const char name[8], uint8_t root);

bool sample_src_set(size_t i, uint8_t root, uint8_t lo, uint8_t hi, uint8_t loop);
void sample_src_remove(size_t i);
void sample_src_clear(void);
size_t sample_src_count(void);
bool sample_src_info(size_t i, sample_src_info_t *out);

/* CHOP 模式：源 = 列表第一行；本调用只登记标记（须已按 start 排序）。 */
void sample_src_chop_set(const uint32_t *marks, size_t n, uint8_t loop);

/* 用当前源组装槽字节：slot_kind 0 = FILES（每源一 zone）/ 1 = CHOP（每标记一 zone）。
 * data 容量须 ≥ MEDIA_SLOT_MAX_DATA；*len 回 ADPCM 字节数。失败不改输出。 */
bool sample_src_build(uint8_t slot_kind, uint8_t hdr[480], uint8_t *data, size_t *len);

/* job 状态（数值与 sloop_state 的 app_sample_job_t.state 一致）。 */
typedef enum {
    SLOOP_SAMPLE_JOB_IDLE = 0,
    SLOOP_SAMPLE_JOB_BUILD = 1,
    SLOOP_SAMPLE_JOB_WRITE = 2,
    SLOOP_SAMPLE_JOB_UPLOAD = 3, /* 预留：COMPANION 上传（Task 9） */
    SLOOP_SAMPLE_JOB_OK = 4,
    SLOOP_SAMPLE_JOB_ERR = 5,
} sloop_sample_job_state_t;

typedef struct {
    uint8_t state;
    uint8_t slot;
    uint8_t kind; /* 0 FILES / 1 CHOP */
    uint8_t pct;  /* 0..100 */
    char msg[32];
} sloop_sample_job_stat_t;

/* 导入：build → LOCAL 写槽（begin/hdr_append/write/end）。同一时刻一个；
 * 走带中/冻结/未就绪/忙 ⇒ 返回 false 并置 ERR；成功写完槽 ⇒ true（调用期间同步完成）。 */
bool sample_job_build_slot(uint8_t slot, uint8_t slot_kind);

/* 单文件导入糖：清空源列表 → add_path（root 60 / lo 0 / hi 127 / loop 0）→ build。
 * 路径只用调用期间；调用返回前完成读取。 */
bool sample_job_import(uint8_t slot, uint8_t slot_kind, const char *path);

void sample_job_status(sloop_sample_job_stat_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_SAMPLE_H */
