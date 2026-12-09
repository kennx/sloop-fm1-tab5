/*
 * sloop-fm1-tab5 — sloop_rec 录音文件命名（5E-6 Task 30）
 *
 * 纯 C（无 I/O / IDF / FreeRTOS 依赖）：host 单测直接编译本文件。
 * 命名规则（spec §6.2 / Task 30）：
 *   - 前缀 1..24 字符，只允许 [A-Za-z0-9_-]；
 *   - 时钟有效且 +date 开 ⇒ `<prefix>_YYYYMMDD-HHMMSS`（本地时间，补零）；
 *   - 否则回退递增序号 `<prefix>_NNNN`（4 位，从 0001 起）。
 * 只产出「名字」（不含 .wav 与目录）；存在性探测与序号搜索在 writer.c。
 */
#ifndef SLOOP_REC_NAME_H
#define SLOOP_REC_NAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REC_NAME_PREFIX_MAX 24u /* 前缀上限 */
#define REC_NAME_LEN 48u        /* 输出缓冲：24 + 1 + 15 + NUL 足够 */

/* 1..24 字符 [A-Za-z0-9_-]；NULL 返回 false。 */
bool rec_name_valid(const char *prefix);

/* 写 `<prefix>_YYYYMMDD-HHMMSS`（date=true）或 `<prefix>_NNNN`（date=false），
 * 返回写出的字符数；参数非法（前缀不合法）或缓冲不足（< 所需 + 1）返回 0 且
 * 不写 out。年月日时分秒是 0-based 语义的整数值（mon 1..12），由调用方校验；
 * 年份按原值 4 位输出。 */
size_t rec_name_format(char *out, size_t cap, const char *prefix, bool date, int year, int mon,
                       int day, int hour, int min, int sec, uint32_t seq);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_REC_NAME_H */
