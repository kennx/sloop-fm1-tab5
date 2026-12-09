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
 * 线程：source 的公开入口内部有互斥；job 同一时刻只跑一个。`sample_job_import()` /
 * `sample_job_build_slot()` 只**入队**（拷路径 + 置 BUILD(queued)），真正的读/解码/
 * 组装/写槽由 `sample_job_pump()` 在调用任务里推进——console 在 `SMP IMPORT` 返回后
 * 循环 pump，UI 在 LVGL 30ms tick 调同一函数。pump **必须从内部 RAM 栈的任务调用**：
 * FATFS 读与 `sloop_store_sample_*` 擦写都会关 cache，IDF 断言当前 SP 在 DRAM
 * （PSRAM 栈任务连读都会 abort）。`sample_job_status()` 可在任意任务调用（内部临界区）。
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

/* 槽头的 8B 名字（页面名字框；空串 = 用第一行文件名的前 8 个字符）。 */
void sample_src_set_name(const char *name);

/* CHOP 的公共长度上限（0 = 不截断；单元格见 media_chop_list 的 maxlen）。 */
void sample_src_chop_maxlen(uint32_t maxlen);

/* CHOP 的键位/模式：mode 0 = 一 chop 一键（key0 + j），1 = 选中 chop 覆盖全键盘；
 * sel = 选中的 chop（keep 后序号）；key0 0 = 用第一行的 root。 */
void sample_src_chop_style(uint8_t mode, uint8_t sel, uint8_t key0);

/* 只读波形与 Chop 分析口（5E-2 Task 10；页面不拿 PCM 指针，分析在源互斥内完成）：
 *  - rev：源列表 / 参数 / 标记任一变化即变（页面据此决定是否重算波形缓存）。
 *  - peaks：第 src 行按 buckets 均分，out 写 min,max 交错（int16，每桶 2 个）；
 *    返回实际桶数（0 = 无源/参数非法）。
 *  - chop_*：对**第一行**跑 media_chop_*（hits/snap/grid/equal/fit）。 */
uint32_t sample_src_rev(void);
size_t sample_src_peaks(uint8_t src, int16_t *out, size_t buckets);
size_t sample_src_chop_hits(uint8_t sens, uint32_t *pos, size_t cap);
uint32_t sample_src_chop_snap(uint32_t pos, float win_s);
size_t sample_src_chop_grid(float bpm, float beats, uint32_t *pos, size_t cap);
size_t sample_src_chop_equal(uint8_t parts, uint32_t *pos, size_t cap);
uint32_t sample_src_chop_fit(uint32_t room);

/* 用当前源组装槽字节：slot_kind 0 = FILES（每源一 zone）/ 1 = CHOP（每标记一 zone）。
 * data 容量须 ≥ MEDIA_SLOT_MAX_DATA；*len 回 ADPCM 字节数。失败不改输出。 */
bool sample_src_build(uint8_t slot_kind, uint8_t hdr[480], uint8_t *data, size_t *len);

/* job 状态（数值与 sloop_state 的 app_sample_job_t.state 一致）。 */
typedef enum {
    SLOOP_SAMPLE_JOB_IDLE = 0,
    SLOOP_SAMPLE_JOB_BUILD = 1,
    SLOOP_SAMPLE_JOB_WRITE = 2,
    SLOOP_SAMPLE_JOB_UPLOAD = 3, /* COMPANION：交 fm1_state 的 SMP 上传会话（5E-2 Task 9a） */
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

/* 入队：build → LOCAL 写槽（begin/hdr_append/write/end）。同一时刻一个；
 * 走带中/冻结/未就绪/忙 ⇒ 返回 false 并置 ERR；成功入队 ⇒ true（未写槽，等 pump）。
 * 路径只用调用期间（内部拷到 job 的 96B 缓冲）。 */
bool sample_job_build_slot(uint8_t slot, uint8_t slot_kind);

/* 单文件导入糖：清空源列表（pump 的 BUILD 段）→ add_path（root 60 / lo 0 / hi 127 /
 * loop 0）→ build → 写槽。 */
bool sample_job_import(uint8_t slot, uint8_t slot_kind, const char *path);

/* 推进当前 job：BUILD 段读/解码/组装，WRITE 段 begin/hdr/write/end（同一拍完成）。
 * 非阻塞（另一个任务正在 pump 就立即返回）；READY/OK/ERR 时是 no-op。
 * **只能从内部 RAM 栈任务调用**（见上）。 */
void sample_job_pump(void);

/* 只推进 WRITE 段（pending_write 时 begin/hdr/write/end）。UI tick 用这个：
 * LVGL 任务栈比 console 紧，不在这里跑 FATFS 读/解码；build 由 console 或后续的
 * 内部栈 build 任务推进。同样只能从内部 RAM 栈任务调用。 */
void sample_job_service_write(void);

/* job 已到终态（OK/ERR）。 */
bool sample_job_done(void);

void sample_job_status(sloop_sample_job_stat_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_SAMPLE_H */
