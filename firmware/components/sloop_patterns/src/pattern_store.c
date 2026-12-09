/*
 * pattern_store.c — FATFS pattern 库（5E-5 Task 22，ADR-016）
 *
 * `/storage/midi/{piano,drum}/<name>.mid`：列表（mtime 降序、坏文件计数）、读、
 * 存、改名、删除与一次性种子。文件访问全部经 `sloop_fs`（卷内相对路径）；本组件
 * 只在 UI/console 的单线程上下文调用，`s_bad` 是最近一次 list 的计数。
 */
#include "sloop_patterns.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sloop_fs.h"

#include "pattern_seed.h"

static const char *TAG = "sloop_patterns";

#define PATTERN_SMF_MAX (16u * 1024u) /* 1024 音 → 约 10 KB 事件 + 元数据 */
#define PATTERN_SEEDED_MARKER "midi/.seeded"

static size_t s_bad;

static bool kind_ok(uint8_t kind)
{
    return kind == SLOOP_PATTERN_KIND_PIANO || kind == SLOOP_PATTERN_KIND_DRUM;
}

static const char *kind_dir(uint8_t kind)
{
    return kind == SLOOP_PATTERN_KIND_PIANO ? "midi/piano" : "midi/drum";
}

static void *psram_malloc(size_t len)
{
    return heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* 已存名字（列表里的文件主名）：只做安全校验，不折大小写/不替换字符。 */
static bool stored_stem(const char *name, char out[SLOOP_PATTERN_NAME_MAX + 1])
{
    if (name == NULL) return false;
    size_t n = strlen(name);
    if (n > 4 && name[n - 4] == '.' && strcasecmp(name + n - 4, ".mid") == 0) n -= 4;
    if (n == 0 || n > SLOOP_PATTERN_NAME_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        const unsigned char ch = (unsigned char)name[i];
        if (ch < 0x20u || ch >= 0x7Fu || ch == '/' || ch == '\\') return false;
    }
    memcpy(out, name, n);
    out[n] = '\0';
    return strstr(out, "..") == NULL;
}

static bool pattern_path(uint8_t kind, const char *stem, char out[SLOOP_FS_PATH_MAX + 1])
{
    if (!kind_ok(kind) || stem == NULL || stem[0] == '\0') return false;
    const int n = snprintf(out, SLOOP_FS_PATH_MAX + 1, "%s/%s.mid", kind_dir(kind), stem);
    return n > 0 && (size_t)n < SLOOP_FS_PATH_MAX + 1;
}

static bool path_exists(const char *path)
{
    uint8_t *buf = NULL;
    size_t len = 0;
    const bool ok = sloop_fs_read_all(FS_STORAGE, path, &buf, &len, 0) == ESP_OK;
    free(buf);
    return ok;
}

static bool pattern_exists(uint8_t kind, const char *stem)
{
    char path[SLOOP_FS_PATH_MAX + 1];
    return pattern_path(kind, stem, path) && path_exists(path);
}

int sloop_patterns_list(uint8_t kind, sloop_pattern_info_t *out, size_t cap)
{
    s_bad = 0;
    if (!kind_ok(kind) || !sloop_fs_ready(FS_STORAGE)) return 0;

    const char *dir = kind_dir(kind);
    size_t count = 0;
    if (sloop_fs_list(FS_STORAGE, dir, "mid", NULL, 0, &count) != ESP_OK || count == 0) {
        return 0;
    }

    sloop_fs_entry_t *entries = psram_malloc(count * sizeof(*entries));
    sloop_clip_note_t *notes = psram_malloc(SLOOP_SMF_MAX_NOTES * sizeof(*notes));
    typedef struct {
        sloop_pattern_info_t info;
        uint32_t mtime;
    } item_t;
    item_t *items = psram_malloc(count * sizeof(*items));
    if (entries == NULL || notes == NULL || items == NULL) {
        free(entries);
        free(notes);
        free(items);
        ESP_LOGW(TAG, "列表缓冲不足（%u 项）", (unsigned)count);
        return 0;
    }

    size_t got = 0;
    if (sloop_fs_list(FS_STORAGE, dir, "mid", entries, count, &got) != ESP_OK) got = 0;

    size_t valid = 0;
    for (size_t i = 0; i < got; i++) {
        char stem[SLOOP_PATTERN_NAME_MAX + 1];
        char path[SLOOP_FS_PATH_MAX + 1];
        const size_t name_len = strlen(entries[i].name);
        if (name_len <= 4 || !stored_stem(entries[i].name, stem) ||
            !pattern_path(kind, stem, path)) {
            s_bad++;
            continue;
        }

        uint8_t *file = NULL;
        size_t file_len = 0;
        sloop_clip_t clip;
        memset(&clip, 0, sizeof(clip));
        const esp_err_t err =
            sloop_fs_read_all(FS_STORAGE, path, &file, &file_len, SLOOP_PATTERN_FILE_MAX);
        const bool ok = err == ESP_OK &&
                        smf_parse(file, file_len, kind, &clip, notes, SLOOP_SMF_MAX_NOTES);
        free(file);
        if (!ok) {
            s_bad++;
            continue;
        }

        item_t *it = &items[valid++];
        memset(it, 0, sizeof(*it));
        memcpy(it->info.name, stem, strlen(stem) + 1);
        it->info.kind = kind;
        it->info.steps = clip.length;
        it->info.notes = clip.count;
        it->mtime = entries[i].mtime;
    }

    /* 与 sloop_pattern_name.c 的 mtime/名字比较同一口径（新的在前）。 */
    for (size_t i = 1; i < valid; i++) {
        item_t key = items[i];
        size_t j = i;
        while (j > 0 && sloop_pattern_mtime_cmp(key.mtime, key.info.name, items[j - 1].mtime,
                                                items[j - 1].info.name) < 0) {
            items[j] = items[j - 1];
            j--;
        }
        items[j] = key;
    }

    const size_t copy = valid < cap ? valid : cap;
    for (size_t i = 0; i < copy; i++) {
        if (out != NULL) out[i] = items[i].info;
    }

    free(items);
    free(notes);
    free(entries);
    return (int)valid;
}

size_t sloop_patterns_bad_count(void)
{
    return s_bad;
}

bool sloop_patterns_read(uint8_t kind, const char *name, sloop_clip_t *c,
                         sloop_clip_note_t *notes, size_t cap)
{
    char stem[SLOOP_PATTERN_NAME_MAX + 1];
    char path[SLOOP_FS_PATH_MAX + 1];
    if (c == NULL || !stored_stem(name, stem) || !pattern_path(kind, stem, path)) return false;

    uint8_t *file = NULL;
    size_t len = 0;
    if (sloop_fs_read_all(FS_STORAGE, path, &file, &len, SLOOP_PATTERN_FILE_MAX) != ESP_OK) {
        return false;
    }
    const bool ok = smf_parse(file, len, kind, c, notes, cap);
    free(file);
    return ok;
}

bool sloop_patterns_save(uint8_t kind, const char *name, const sloop_clip_t *c,
                         const sloop_clip_note_t *notes)
{
    char stem[SLOOP_PATTERN_NAME_MAX + 1];
    char path[SLOOP_FS_PATH_MAX + 1];
    if (!kind_ok(kind) || c == NULL || !sloop_pattern_name_clean(name, stem) ||
        !pattern_path(kind, stem, path)) {
        return false;
    }
    if (pattern_exists(kind, stem)) return false; /* 重名拒绝（FAT 大小写不敏感） */

    uint8_t *buf = psram_malloc(PATTERN_SMF_MAX);
    if (buf == NULL) return false;
    const size_t len = smf_write(c, notes, stem, buf, PATTERN_SMF_MAX);
    const bool ok = len > 0 && sloop_fs_write_file(FS_STORAGE, path, buf, len) == ESP_OK;
    free(buf);
    return ok;
}

bool sloop_patterns_rename(uint8_t kind, const char *from, const char *to)
{
    char old_stem[SLOOP_PATTERN_NAME_MAX + 1];
    char new_stem[SLOOP_PATTERN_NAME_MAX + 1];
    char old_path[SLOOP_FS_PATH_MAX + 1];
    char new_path[SLOOP_FS_PATH_MAX + 1];
    if (!kind_ok(kind) || !stored_stem(from, old_stem) ||
        !sloop_pattern_name_clean(to, new_stem) || !pattern_path(kind, old_stem, old_path) ||
        !pattern_path(kind, new_stem, new_path)) {
        return false;
    }
    if (strcmp(old_stem, new_stem) == 0) return true;
    /* FAT 大小写不敏感：只改大小写没有可观察效果，按成功 no-op 处理（避免写-删删掉同一文件）。 */
    if (strcasecmp(old_stem, new_stem) == 0) return true;

    uint8_t *file = NULL;
    size_t len = 0;
    if (sloop_fs_read_all(FS_STORAGE, old_path, &file, &len, SLOOP_PATTERN_FILE_MAX) != ESP_OK) {
        return false;
    }
    if (pattern_exists(kind, new_stem) ||
        sloop_fs_write_file(FS_STORAGE, new_path, file, len) != ESP_OK) {
        free(file);
        return false;
    }
    free(file);

    if (sloop_fs_remove(FS_STORAGE, old_path) != ESP_OK) {
        (void)sloop_fs_remove(FS_STORAGE, new_path); /* 不留半套改名 */
        return false;
    }
    return true;
}

bool sloop_patterns_delete(uint8_t kind, const char *name)
{
    char stem[SLOOP_PATTERN_NAME_MAX + 1];
    char path[SLOOP_FS_PATH_MAX + 1];
    if (!stored_stem(name, stem) || !pattern_path(kind, stem, path)) return false;
    return sloop_fs_remove(FS_STORAGE, path) == ESP_OK;
}

void sloop_patterns_seed(void)
{
    if (!sloop_fs_ready(FS_STORAGE)) {
        ESP_LOGW(TAG, "种子跳过：storage 未就绪");
        return;
    }
    if (path_exists(PATTERN_SEEDED_MARKER)) return;

    uint8_t *buf = psram_malloc(PATTERN_SMF_MAX);
    if (buf == NULL) {
        ESP_LOGW(TAG, "种子跳过：缓冲不足");
        return;
    }

    bool ok = true;
    size_t wrote = 0;
    size_t skipped = 0;
    for (uint8_t kind = 0; kind < 2; kind++) {
        const size_t n = sloop_pattern_seed_count(kind);
        for (size_t i = 0; i < n; i++) {
            const sloop_pattern_seed_t *seed = sloop_pattern_seed_at(kind, i);
            char stem[SLOOP_PATTERN_NAME_MAX + 1];
            char path[SLOOP_FS_PATH_MAX + 1];
            if (seed == NULL || !sloop_pattern_name_clean(seed->name, stem) ||
                !pattern_path(kind, stem, path)) {
                ok = false;
                continue;
            }
            if (pattern_exists(kind, stem)) {
                skipped++;
                continue;
            }
            const size_t len = smf_write(&seed->clip, seed->notes, stem, buf, PATTERN_SMF_MAX);
            if (len == 0 || sloop_fs_write_file(FS_STORAGE, path, buf, len) != ESP_OK) {
                ESP_LOGW(TAG, "种子写入失败: %s", stem);
                ok = false;
                continue;
            }
            wrote++;
        }
    }
    free(buf);

    if (!ok) {
        /* 不写标记：下次开机只补缺失的文件，已有内容不覆盖。 */
        ESP_LOGW(TAG, "种子未完成（已写 %u，已存在 %u），下次开机重试", (unsigned)wrote,
                 (unsigned)skipped);
        return;
    }

    const esp_err_t err = sloop_fs_write_file(FS_STORAGE, PATTERN_SEEDED_MARKER,
                                              (const uint8_t *)"1", 1);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "种子标记写入失败: %s（下次开机只补缺失）", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "种子就绪：写入 %u 首，已存在 %u 首", (unsigned)wrote, (unsigned)skipped);
}
