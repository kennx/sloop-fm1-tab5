/*
 * sloop_patterns 内部：内置种子曲表（5E-5 Task 22）
 *
 * 数据照 third_party/sloop-fm1-go/.../store/DefaultClips.kt 的代表子集
 * （每类 4 首，覆盖 16/32/64 步与鼓/钢琴），只含纯数据、无 IDF 依赖，
 * 由 `sloop_patterns_seed()` 与 host 用例共用。
 */
#ifndef SLOOP_PATTERN_SEED_H
#define SLOOP_PATTERN_SEED_H

#include <stddef.h>
#include <stdint.h>

#include "sloop_smf.h"

typedef struct {
    const char *name;
    const sloop_clip_t clip;
    const sloop_clip_note_t *notes;
} sloop_pattern_seed_t;

/* kind = 0 piano / 1 drum；越界 kind 返回 0 / NULL。 */
size_t sloop_pattern_seed_count(uint8_t kind);
const sloop_pattern_seed_t *sloop_pattern_seed_at(uint8_t kind, size_t index);

#endif /* SLOOP_PATTERN_SEED_H */
