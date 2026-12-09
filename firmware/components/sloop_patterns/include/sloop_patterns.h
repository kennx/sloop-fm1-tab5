/*
 * sloop-fm1-tab5 — sloop_patterns：MIDI pattern 库（5E-5 Task 22，ADR-016）
 *
 * 文件位置 `/storage/midi/{piano,drum}/<clean(name)>.mid`（FATFS storage；SMF 交换格式
 * 见 `sloop_smf.h`）。这是**服务层**：页面经本组件读写 pattern，不直接碰文件；console
 * 的 `FS` 是唯一诊断入口。
 *
 * 名字规则（`sloop_pattern_name_clean`，与上游 `PatternStore.clean` 对齐并按 Task 22
 * 收紧）：只保留 ASCII 白名单 `A-Z 0-9 space - _ . # + ( ) &`（小写先折成大写），
 * 去首尾空格、连续空格折成一个、截到 40 字符；含 `/`、`\`、`..`、控制字符或非 ASCII
 * **直接拒绝**（不做替换）。空名字拒绝。FAT 大小写不敏感，判重一律按大写比较
 * （`Foo.mid` 与 `foo.mid` 是同一个文件）。
 *
 * 坏文件策略（ADR-016 B1）：`smf_parse` 失败的文件只跳过并计数（页面显示
 * `n BAD FILES`），不阻塞其它文件、不改工作工程。列表按 mtime 降序（同刻按名字
 * 忽略大小写升序），名字取文件名去掉 `.mid`。
 *
 * 种子：首次挂载成功后写一次内置曲，`/storage/midi/.seeded` 为标记；已有同名文件
 * 一律不覆盖，用户删除/改名后不会重播。
 */
#ifndef SLOOP_PATTERNS_H
#define SLOOP_PATTERNS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sloop_smf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SLOOP_PATTERN_NAME_MAX 40u
#define SLOOP_PATTERN_FILE_MAX (64u * 1024u) /* 单个 pattern SMF 上限（正常 0.2–3 KB） */

#define SLOOP_PATTERN_KIND_PIANO SLOOP_CLIP_PIANO
#define SLOOP_PATTERN_KIND_DRUM SLOOP_CLIP_DRUM

typedef struct {
    char name[SLOOP_PATTERN_NAME_MAX + 1];
    uint8_t kind, steps;
    uint16_t notes;
} sloop_pattern_info_t;

/* 名字规范化：成功返回 true 并写 out（NUL 结尾）；非法/空返回 false。 */
bool sloop_pattern_name_clean(const char *in, char out[SLOOP_PATTERN_NAME_MAX + 1]);

/* 列表排序比较（供 qsort）：mtime 新的在前；同刻按名字忽略大小写升序
 * （完全相同时按字节序）。返回 <0 表示 a 排在 b 之前。 */
int sloop_pattern_mtime_cmp(uint32_t mtime_a, const char *name_a, uint32_t mtime_b,
                            const char *name_b);

/* 扫描 `/storage/midi/{piano,drum}`：按 mtime 降序填 out（最多 cap 条），返回有效
 * pattern 总数（可能 > cap）。坏文件跳过，数量经 `sloop_patterns_bad_count()` 读。
 * storage 未挂载或目录不存在返回 0。 */
int sloop_patterns_list(uint8_t kind, sloop_pattern_info_t *out, size_t cap);

/* 最近一次 list 跳过的坏文件数（单线程 UI/console 上下文使用）。 */
size_t sloop_patterns_bad_count(void);

/* 读一个 pattern（name = 列表里的名字，带不带 `.mid` 都接受）。 */
bool sloop_patterns_read(uint8_t kind, const char *name, sloop_clip_t *c,
                         sloop_clip_note_t *notes, size_t cap);

/* 保存：name 先经 clean；重名（忽略大小写）拒绝；走 `sloop_fs_write_file`。 */
bool sloop_patterns_save(uint8_t kind, const char *name, const sloop_clip_t *c,
                         const sloop_clip_note_t *notes);

/* 改名：to 先经 clean；目标已存在（忽略大小写）拒绝。只改大小写视为成功 no-op。 */
bool sloop_patterns_rename(uint8_t kind, const char *from, const char *to);

/* 删除（不存在的文件返回 false）。 */
bool sloop_patterns_delete(uint8_t kind, const char *name);

/* 首次挂载成功后写一次内置曲；失败只 WARN，下次开机重试（已有的不覆盖）。 */
void sloop_patterns_seed(void);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_PATTERNS_H */
