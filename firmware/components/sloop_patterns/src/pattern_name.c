/*
 * pattern_name.c — pattern 名规范化与列表排序（5E-5 Task 22）
 *
 * 纯函数、无 IDF 依赖（host 用例与设备共用）。规则见 `sloop_patterns.h`：
 * 只保留 ASCII 白名单并折成大写、去首尾空格、连续空格折一、≤40 字符；
 * `/`、`\`、`..`、控制字符、非 ASCII 直接拒绝（不做替换）。
 */
#include "sloop_patterns.h"

#include <string.h>

static bool allowed_char(char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ' || ch == '-' ||
           ch == '_' || ch == '.' || ch == '#' || ch == '+' || ch == '(' || ch == ')' ||
           ch == '&';
}

bool sloop_pattern_name_clean(const char *in, char out[SLOOP_PATTERN_NAME_MAX + 1])
{
    if (in == NULL || out == NULL) return false;

    for (const unsigned char *p = (const unsigned char *)in; *p != '\0'; p++) {
        if (*p < 0x20u || *p >= 0x7Fu) return false;
        if (*p == '/' || *p == '\\') return false;
    }
    if (strstr(in, "..") != NULL) return false;

    size_t n = 0;
    for (const char *p = in; *p != '\0' && n < SLOOP_PATTERN_NAME_MAX; p++) {
        char ch = *p;
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if (!allowed_char(ch)) continue;
        if (ch == ' ' && (n == 0 || out[n - 1] == ' ')) continue; /* 去首空格 / 折连续空格 */
        out[n++] = ch;
    }
    while (n > 0 && out[n - 1] == ' ') n--; /* 去尾空格 */
    out[n] = '\0';
    return n > 0;
}

static int name_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca >= 'a' && ca <= 'z') ca = (unsigned char)(ca - 'a' + 'A');
        if (cb >= 'a' && cb <= 'z') cb = (unsigned char)(cb - 'a' + 'A');
        if (ca != cb) return (ca < cb) ? -1 : 1;
        if (ca == '\0') return 0;
    }
}

int sloop_pattern_mtime_cmp(uint32_t mtime_a, const char *name_a, uint32_t mtime_b,
                            const char *name_b)
{
    if (mtime_a != mtime_b) return (mtime_a > mtime_b) ? -1 : 1; /* 新的在前 */
    const int c = name_cmp(name_a != NULL ? name_a : "", name_b != NULL ? name_b : "");
    if (c != 0) return c;
    return strcmp(name_a != NULL ? name_a : "", name_b != NULL ? name_b : "");
}
