/*
 * sloop-fm1-tab5 — sloop_fs：FATFS storage / SD 挂载与文件访问（5E-1 Task 2）
 *
 * 两个卷：
 *   FS_STORAGE = 内部 flash 的 FAT 分区 `storage`（挂 /storage；pattern 库与测试导入文件）
 *   FS_SD      = microSD（BSP bsp_sdcard_mount；挂 /sdcard；录音与 WAV 导入）
 *
 * SD **按需挂载**（5E-1 Task 2 复审）：开机、联动监听与 pattern 库都不需要 SD，而挂载会在
 * 第一次用到时才付出 FATFS/VFS 的堆分配，因此只有在 `sloop_fs_ensure(FS_SD)` 首次调用时
 * （`FS LS sd`、录音、采样导入、`FS SD MOUNT`）才真正挂载；`sloop_fs_stat` 不触发挂载。
 *
 * 这是**服务层**：页面不直接调本组件（经 sloop_patterns / sloop_sample / sloop_rec），
 * console 的 `FS` 命令是唯一的诊断入口。路径一律是**卷内相对路径**（如 `/in/a.wav`），
 * 由本组件拼上挂载点；长度 ≤ SLOOP_FS_PATH_MAX、拒绝含 `..` 的段与反斜杠，文件 ≤ 4 MB
 * （PSRAM 缓冲，调用方负责 free）。错误码沿用 ESP-IDF：
 *   ESP_ERR_INVALID_ARG   路径/参数非法（`FS ERR path`）
 *   ESP_ERR_INVALID_STATE 该卷未挂载（storage => `FS ERR mount`，SD => `FS ERR sd`）
 *   ESP_ERR_INVALID_SIZE  超长路径或文件（`FS ERR size`）
 *   ESP_ERR_NOT_FOUND     文件/目录不存在（`FS ERR path`）
 *   其它                  IO/挂载失败（`FS ERR io`）
 */
#ifndef SLOOP_FS_H
#define SLOOP_FS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SLOOP_FS_PATH_MAX 96u                             /* 卷内相对路径上限（不含挂载点） */
#define SLOOP_FS_FILE_MAX (4u * 1024u * 1024u)            /* 单个文件上限（PSRAM 一次读/写） */
#define SLOOP_FS_NAME_MAX (SLOOP_FS_PATH_MAX + 1u)        /* 目录项文件名缓冲（LFN ≤ 96） */

typedef enum {
    FS_STORAGE = 0,
    FS_SD = 1,
} sloop_fs_vol_t;

typedef struct {
    const char *mount;   /* 挂载点（"/storage" / "/sdcard"）；卷未就绪时也填写 */
    uint64_t total_bytes; /* 卷容量：storage = 分区大小；SD = FAT 卷总容量 */
    uint64_t free_bytes;  /* FAT 可用空间 */
} sloop_fs_stat_t;

typedef struct {
    char name[SLOOP_FS_NAME_MAX];
    uint32_t size;
    uint32_t mtime; /* 修改时间（epoch 秒；FAT 无时间戳时为 0） */
    bool is_dir;
} sloop_fs_entry_t;

/* 只挂 storage（首次失败即格式化）；SD 不在开机挂载（见上）。
 * 幂等。返回值表示 storage 是否就绪。 */
esp_err_t sloop_fs_init(void);

/* 幂等：保证该卷可用。FS_STORAGE 已在 init 挂载则直接返回（失败不在此重试）；
 * FS_SD 首次调用才真正挂载（互斥锁串行化），挂载失败后 3s 内不重复探测。
 * 返回 ESP_ERR_INVALID_STATE 表示该卷不可用（SD：无卡/挂载失败）。 */
esp_err_t sloop_fs_ensure(sloop_fs_vol_t vol);

/* 显式卸载 FS_SD（结束挂载并释放其内部缓冲，console `FS SD UNMOUNT` 用）。
 * FS_STORAGE 常驻挂载，不接受卸载（ESP_ERR_INVALID_ARG）。未挂载时回 ESP_ERR_INVALID_STATE。 */
esp_err_t sloop_fs_unmount(sloop_fs_vol_t vol);

/* 当前是否已挂载（FS_SD 未挂 = 还没按需挂载，不是错误）。 */
bool sloop_fs_ready(sloop_fs_vol_t vol);

/* 容量/剩余/挂载点。卷未就绪回 ESP_ERR_INVALID_STATE，但 out->mount 仍有效。
 * **不触发挂载**（一次 `FS STAT` 不应触发 SD 挂载/卡探测）。 */
esp_err_t sloop_fs_stat(sloop_fs_vol_t vol, sloop_fs_stat_t *out);

/* 列目录（dir 为卷内路径，"/" = 根），按文件名排序（strcasecmp，忽略大小写）。
 * ext != NULL 时只列**文件**且后缀匹配（如 "mid"，不带点；大小写不敏感）；ext = NULL 列全部。
 * *count = 匹配总数（可能 > cap，out 只填前 cap 条）。 */
esp_err_t sloop_fs_list(sloop_fs_vol_t vol, const char *dir, const char *ext,
                        sloop_fs_entry_t *out, size_t cap, size_t *count);

/* 读整个文件到 PSRAM（*out 由调用方 free()）。max > 0 时还要求文件 ≤ max。空文件回 *out = NULL。 */
esp_err_t sloop_fs_read_all(sloop_fs_vol_t vol, const char *path, uint8_t **out, size_t *len,
                            size_t max);

/* 同上，但允许超过通用的 SLOOP_FS_FILE_MAX（4 MB）——只给「已知尺寸的一次性诊断读」用
 * （5E-6 Task 30 的 `REC WAV` 要校验 60 s 的 take ≈10.6 MB）。max 仍是硬上限，
 * allow_oversize 只是解除 4 MB 的额外限制；调用方负责 PSRAM 预算。 */
esp_err_t sloop_fs_read_all_ext(sloop_fs_vol_t vol, const char *path, uint8_t **out, size_t *len,
                                size_t max, bool allow_oversize);

/* 覆盖写整个文件；自动创建缺失的父目录（只支持卷内固定浅目录）。 */
esp_err_t sloop_fs_write_file(sloop_fs_vol_t vol, const char *path, const uint8_t *data,
                              size_t len);

/* 删除文件（不删目录）。 */
esp_err_t sloop_fs_remove(sloop_fs_vol_t vol, const char *path);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_FS_H */
