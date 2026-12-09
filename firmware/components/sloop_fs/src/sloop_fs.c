/*
 * sloop_fs.c — FATFS storage / SD 挂载与文件访问（5E-1 Task 2，ADR-016）
 *
 * 挂载：storage 用 esp_vfs_fat_spiflash_mount_rw_wl（首次 format_if_mount_failed=true）；
 * SD 用 BSP 的 bsp_sdcard_mount()，但只在 sloop_fs_ensure(FS_SD) 首次调用时按需挂载
 * （开机不探测/不挂卡；SD 缺失是正常产品态，只 WARN）。
 * 文件 API 都是同步 POSIX 调用（固定在 console/工作壳上下文），不做并发保护；
 * FATFS 自身按 max_files 串行化多个打开文件。读缓冲一律 PSRAM，调用方 free()。
 */
#include "sloop_fs.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "bsp/m5stack_tab5.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"

static const char *TAG = "sloop_fs";

#define FS_STORAGE_LABEL "storage"
#define FS_FULL_MAX (SLOOP_FS_PATH_MAX + 128u) /* 挂载点 + 卷内路径 + 目录项名 */
#define FS_SD_PROBE_BACKOFF_US (3 * 1000 * 1000) /* 无卡时 3s 内不再探测 */

static const char *const FS_MOUNTS[] = {
    [FS_STORAGE] = "/storage",
    [FS_SD] = BSP_SD_MOUNT_POINT,
};

static bool s_ready[2];
static int64_t s_sd_next_try_us; /* esp_timer 时间戳：下次允许探测 SD 的时刻 */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER; /* 按需挂载/卸载互斥 */

static bool vol_valid(sloop_fs_vol_t vol)
{
    return vol == FS_STORAGE || vol == FS_SD;
}

static bool rel_path_ok(const char *path)
{
    if (path == NULL) return false;
    const size_t n = strlen(path);
    if (n == 0 || n > SLOOP_FS_PATH_MAX) return false;

    /* FATFS 只认 '/'；控制字符/反斜杠/冒号（盘符前缀）一律拒绝 */
    for (size_t i = 0; i < n; i++) {
        const unsigned char ch = (unsigned char)path[i];
        if (ch < 0x20u || ch == '\\' || ch == ':') return false;
    }

    /* 逐段拒绝 ".."：拼接挂载点后仍不得向上逃逸 */
    const char *p = path;
    while (*p != '\0') {
        while (*p == '/') p++;
        const char *start = p;
        while (*p != '\0' && *p != '/') p++;
        const size_t seg = (size_t)(p - start);
        if (seg == 0) break;
        if (seg == 2 && start[0] == '.' && start[1] == '.') return false;
    }
    return true;
}

/* 卷内路径 -> VFS 完整路径（/storage/... 或 /sdcard/...） */
static esp_err_t build_path(sloop_fs_vol_t vol, const char *rel, char *out, size_t cap)
{
    if (!vol_valid(vol) || !rel_path_ok(rel)) return ESP_ERR_INVALID_ARG;
    const char *p = rel;
    while (*p == '/') p++;
    const int n = (*p == '\0') ? snprintf(out, cap, "%s", FS_MOUNTS[vol])
                               : snprintf(out, cap, "%s/%s", FS_MOUNTS[vol], p);
    if (n < 0 || (size_t)n >= cap) return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

/* 首次访问卷时 FatFs/VFS 会做一次性的内部缓冲分配（FATFS 扇区窗口等，约 4KB）。
 * 在挂载完成的同一处先触发一次，避免之后 `FS STAT` 的首次访问才拉低 `ENG MEM` 的
 * internal_min；失败不影响挂载状态。 */
static void warm_volume(sloop_fs_vol_t vol)
{
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    (void)esp_vfs_fat_info(FS_MOUNTS[vol], &total, &free_bytes);
}

static esp_err_t errno_to_esp(int err)
{
    switch (err) {
    case ENOENT:
    case ENOTDIR:
        return ESP_ERR_NOT_FOUND;
    case EACCES:
    case EPERM:
        return ESP_ERR_NOT_ALLOWED;
    case ENOMEM:
    case ENOSPC:
        return ESP_ERR_NO_MEM;
    case EINVAL:
        return ESP_ERR_INVALID_ARG;
    case ENAMETOOLONG:
        return ESP_ERR_INVALID_SIZE;
    default:
        return ESP_FAIL;
    }
}

static void *psram_malloc(size_t len)
{
    void *p = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) p = heap_caps_malloc(len, MALLOC_CAP_8BIT);
    return p;
}

esp_err_t sloop_fs_init(void)
{
    esp_err_t storage_err = ESP_OK;

    if (!s_ready[FS_STORAGE]) {
        const esp_vfs_fat_mount_config_t cfg = {
            .format_if_mount_failed = true,
            .max_files = 8,
            .allocation_unit_size = 0,
        };
        wl_handle_t wl = WL_INVALID_HANDLE;
        storage_err = esp_vfs_fat_spiflash_mount_rw_wl(FS_MOUNTS[FS_STORAGE], FS_STORAGE_LABEL,
                                                       &cfg, &wl);
        if (storage_err == ESP_OK) {
            s_ready[FS_STORAGE] = true;
            warm_volume(FS_STORAGE);
            ESP_LOGI(TAG, "storage 已挂载: %s", FS_MOUNTS[FS_STORAGE]);
        } else {
            ESP_LOGE(TAG, "storage 挂载失败（pattern/导入不可用）: %s", esp_err_to_name(storage_err));
        }
    }

    /* SD 不在此挂载：开机、联动监听与 pattern 库都不需要它，挂载的 FAT/VFS 缓冲留到第一次
     * 真正用到（录音/采样导入/`FS LS sd`/`FS SD MOUNT`）时经 sloop_fs_ensure(FS_SD) 付出。 */
    return s_ready[FS_STORAGE] ? ESP_OK : storage_err;
}

/* 调用方须持锁。 */
static esp_err_t ensure_locked(sloop_fs_vol_t vol)
{
    if (s_ready[vol]) return ESP_OK;
    if (vol == FS_STORAGE) return ESP_ERR_INVALID_STATE; /* 只在 init 挂，运行期不重试 */

    const int64_t now = esp_timer_get_time();
    if (s_sd_next_try_us != 0 && now < s_sd_next_try_us) return ESP_ERR_INVALID_STATE;

    const esp_err_t err = bsp_sdcard_mount();
    if (err != ESP_OK) {
        /* 无卡 = 正常产品态：录音/采样导入不可用；3s 内不再探测，避免每次命令都震一次 SDMMC */
        s_sd_next_try_us = now + FS_SD_PROBE_BACKOFF_US;
        ESP_LOGW(TAG, "SD 未挂载（录音/采样导入不可用）: %s", esp_err_to_name(err));
        return ESP_ERR_INVALID_STATE;
    }

    s_sd_next_try_us = 0;
    s_ready[FS_SD] = true;
    warm_volume(FS_SD);
    ESP_LOGI(TAG, "SD 已挂载: %s", FS_MOUNTS[FS_SD]);
    return ESP_OK;
}

esp_err_t sloop_fs_ensure(sloop_fs_vol_t vol)
{
    if (!vol_valid(vol)) return ESP_ERR_INVALID_ARG;

    pthread_mutex_lock(&s_lock);
    const esp_err_t err = ensure_locked(vol);
    pthread_mutex_unlock(&s_lock);
    return err;
}

esp_err_t sloop_fs_unmount(sloop_fs_vol_t vol)
{
    if (!vol_valid(vol) || vol == FS_STORAGE) return ESP_ERR_INVALID_ARG;

    pthread_mutex_lock(&s_lock);
    if (!s_ready[FS_SD]) {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = bsp_sdcard_unmount();
    s_ready[FS_SD] = false;
    s_sd_next_try_us = 0; /* 手动卸载后允许立即重挂 */
    pthread_mutex_unlock(&s_lock);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD 卸载不完整: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "SD 已卸载: %s", FS_MOUNTS[FS_SD]);
    return ESP_OK;
}

bool sloop_fs_ready(sloop_fs_vol_t vol)
{
    return vol_valid(vol) && s_ready[vol];
}

esp_err_t sloop_fs_stat(sloop_fs_vol_t vol, sloop_fs_stat_t *out)
{
    if (!vol_valid(vol) || out == NULL) return ESP_ERR_INVALID_ARG;

    out->mount = FS_MOUNTS[vol];
    out->total_bytes = 0;
    out->free_bytes = 0;
    if (!s_ready[vol]) return ESP_ERR_INVALID_STATE;

    uint64_t total = 0;
    uint64_t free_bytes = 0;
    esp_err_t err = esp_vfs_fat_info(FS_MOUNTS[vol], &total, &free_bytes);
    if (err != ESP_OK) return err;

    /* storage 的「容量」按分区大小上报（FAT 元数据占用的扇区不计入 f_getfree 的簇总数）；
     * SD 没有固定分区表，用 FAT 卷自身的 total。 */
    if (vol == FS_STORAGE) {
        const esp_partition_t *part = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, FS_STORAGE_LABEL);
        if (part != NULL) total = part->size;
    }

    out->total_bytes = total;
    out->free_bytes = free_bytes;
    return ESP_OK;
}

static uint32_t dir_entry_size(const char *full, bool *is_dir, uint32_t *mtime)
{
    struct stat st;
    *is_dir = false;
    *mtime = 0;
    if (stat(full, &st) != 0) return 0;
    if (S_ISDIR(st.st_mode)) {
        *is_dir = true;
        return 0;
    }
    *mtime = st.st_mtime > 0 ? (uint32_t)st.st_mtime : 0;
    return st.st_size > 0 ? (uint32_t)st.st_size : 0;
}

static bool ext_matches(const char *name, const char *ext, bool is_dir)
{
    if (ext == NULL || ext[0] == '\0') return true;
    if (is_dir) return false;
    if (ext[0] == '.') ext++;
    const size_t name_len = strlen(name);
    const size_t ext_len = strlen(ext);
    if (name_len <= ext_len || name[name_len - ext_len - 1u] != '.') return false;
    return strcasecmp(name + name_len - ext_len, ext) == 0;
}

static int entry_cmp(const void *a, const void *b)
{
    const sloop_fs_entry_t *ea = a;
    const sloop_fs_entry_t *eb = b;
    const int r = strcasecmp(ea->name, eb->name);
    return r != 0 ? r : strcmp(ea->name, eb->name);
}

/* 统计目录中匹配 ext 的条目数；full_dir 原样。 */
static esp_err_t count_dir(const char *full_dir, const char *ext, size_t *count)
{
    char child[FS_FULL_MAX];
    DIR *dir = opendir(full_dir);
    if (dir == NULL) return errno_to_esp(errno);

    size_t n = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        const int w = snprintf(child, sizeof child, "%s/%s", full_dir, de->d_name);
        if (w < 0 || (size_t)w >= sizeof child) continue;
        bool is_dir = false;
        uint32_t mtime = 0;
        (void)dir_entry_size(child, &is_dir, &mtime);
        if (ext_matches(de->d_name, ext, is_dir)) n++;
    }
    closedir(dir);
    *count = n;
    return ESP_OK;
}

esp_err_t sloop_fs_list(sloop_fs_vol_t vol, const char *dir_path, const char *ext,
                        sloop_fs_entry_t *out, size_t cap, size_t *count)
{
    if (!vol_valid(vol) || count == NULL || (cap > 0 && out == NULL)) return ESP_ERR_INVALID_ARG;
    if (!rel_path_ok(dir_path)) return ESP_ERR_INVALID_ARG;
    *count = 0;

    esp_err_t err = sloop_fs_ensure(vol);
    if (err != ESP_OK) return err;

    char full[FS_FULL_MAX];
    err = build_path(vol, dir_path, full, sizeof full);
    if (err != ESP_OK) return err;

    size_t total = 0;
    err = count_dir(full, ext, &total);
    if (err != ESP_OK) return err;
    *count = total;
    if (total == 0 || cap == 0) return ESP_OK;

    sloop_fs_entry_t *all = psram_malloc(total * sizeof *all);
    if (all == NULL) return ESP_ERR_NO_MEM;

    /* 第二遍按同样的顺序收集。目录在两遍之间被改动不属于本层的并发契约（单用户诊断/页面）。 */
    DIR *d = opendir(full);
    if (d == NULL) {
        free(all);
        return errno_to_esp(errno);
    }

    size_t n = 0;
    char child[FS_FULL_MAX];
    struct dirent *de;
    while (n < total && (de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        const int w = snprintf(child, sizeof child, "%s/%s", full, de->d_name);
        if (w < 0 || (size_t)w >= sizeof child) continue;
        bool is_dir = false;
        uint32_t mtime = 0;
        const uint32_t size = dir_entry_size(child, &is_dir, &mtime);
        if (!ext_matches(de->d_name, ext, is_dir)) continue;

        sloop_fs_entry_t *e = &all[n++];
        memset(e, 0, sizeof *e);
        /* LFN 上限 128 > 本组件路径上限 96：超长只截断显示（这样的名字本组件也无法直接打开）。 */
        size_t name_len = strlen(de->d_name);
        if (name_len >= sizeof e->name) name_len = sizeof e->name - 1u;
        memcpy(e->name, de->d_name, name_len);
        e->name[name_len] = '\0';
        e->size = size;
        e->mtime = mtime;
        e->is_dir = is_dir;
    }
    closedir(d);

    qsort(all, n, sizeof *all, entry_cmp);
    const size_t copy = n < cap ? n : cap;
    memcpy(out, all, copy * sizeof *out);
    free(all);
    return ESP_OK;
}

esp_err_t sloop_fs_read_all(sloop_fs_vol_t vol, const char *path, uint8_t **out, size_t *len,
                            size_t max)
{
    return sloop_fs_read_all_ext(vol, path, out, len, max, false);
}

esp_err_t sloop_fs_read_all_ext(sloop_fs_vol_t vol, const char *path, uint8_t **out, size_t *len,
                                size_t max, bool allow_oversize)
{
    if (!vol_valid(vol) || out == NULL || len == NULL) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    *len = 0;

    esp_err_t err = sloop_fs_ensure(vol);
    if (err != ESP_OK) return err;

    char full[FS_FULL_MAX];
    err = build_path(vol, path, full, sizeof full);
    if (err != ESP_OK) return err;

    struct stat st;
    if (stat(full, &st) != 0) return errno_to_esp(errno);
    if (S_ISDIR(st.st_mode)) return ESP_ERR_INVALID_ARG;
    if (st.st_size < 0) return ESP_FAIL;
    const size_t size = (size_t)st.st_size;
    if (size > SLOOP_FS_FILE_MAX && !allow_oversize) return ESP_ERR_INVALID_SIZE;
    if (max > 0 && size > max) return ESP_ERR_INVALID_SIZE;
    if (size == 0) return ESP_OK;

    uint8_t *buf = psram_malloc(size);
    if (buf == NULL) return ESP_ERR_NO_MEM;

    FILE *f = fopen(full, "rb");
    if (f == NULL) {
        const esp_err_t e = errno_to_esp(errno);
        free(buf);
        return e;
    }
    const size_t got = fread(buf, 1, size, f);
    fclose(f);
    if (got != size) {
        free(buf);
        return ESP_FAIL;
    }

    *out = buf;
    *len = size;
    return ESP_OK;
}

/* 覆盖写前的父目录创建：/storage/in/a.bin 会依次 mkdir /storage、/storage/in（已存在忽略）。 */
static void ensure_parent_dirs(char *full)
{
    for (char *p = full + 1; *p != '\0'; p++) {
        if (*p != '/') continue;
        const char saved = *p;
        *p = '\0';
        (void)mkdir(full, 0777);
        *p = saved;
    }
}

esp_err_t sloop_fs_write_file(sloop_fs_vol_t vol, const char *path, const uint8_t *data,
                              size_t len)
{
    if (!vol_valid(vol) || (data == NULL && len > 0)) return ESP_ERR_INVALID_ARG;
    if (len > SLOOP_FS_FILE_MAX) return ESP_ERR_INVALID_SIZE;

    esp_err_t err = sloop_fs_ensure(vol);
    if (err != ESP_OK) return err;

    char full[FS_FULL_MAX];
    err = build_path(vol, path, full, sizeof full);
    if (err != ESP_OK) return err;

    ensure_parent_dirs(full);
    FILE *f = fopen(full, "wb");
    if (f == NULL) return errno_to_esp(errno);

    const size_t wrote = (len > 0) ? fwrite(data, 1, len, f) : 0;
    const int close_rc = fclose(f);
    if (close_rc != 0 || wrote != len) {
        (void)remove(full); /* 不留下半写文件（pattern 库按目录重扫，半截会被当坏文件跳过） */
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t sloop_fs_remove(sloop_fs_vol_t vol, const char *path)
{
    if (!vol_valid(vol) || path == NULL) return ESP_ERR_INVALID_ARG;

    esp_err_t err = sloop_fs_ensure(vol);
    if (err != ESP_OK) return err;

    char full[FS_FULL_MAX];
    err = build_path(vol, path, full, sizeof full);
    if (err != ESP_OK) return err;

    if (remove(full) != 0) return errno_to_esp(errno);
    return ESP_OK;
}
