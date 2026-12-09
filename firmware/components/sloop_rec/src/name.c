/*
 * sloop_rec 录音文件命名（纯函数，见 name.h）。
 */
#include "name.h"

#include <stdio.h>
#include <string.h>

bool rec_name_valid(const char *prefix)
{
    if (prefix == NULL) return false;
    size_t n = 0;
    while (n <= REC_NAME_PREFIX_MAX && prefix[n] != '\0') n++;
    if (n == 0u || n > REC_NAME_PREFIX_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        const char c = prefix[i];
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

size_t rec_name_format(char *out, size_t cap, const char *prefix, bool date, int year, int mon,
                       int day, int hour, int min, int sec, uint32_t seq)
{
    if (out == NULL || cap == 0u || !rec_name_valid(prefix)) return 0;
    char tmp[REC_NAME_LEN];
    int n;
    if (date) {
        n = snprintf(tmp, sizeof tmp, "%s_%04d%02d%02d-%02d%02d%02d", prefix, year, mon, day, hour,
                     min, sec);
    } else {
        n = snprintf(tmp, sizeof tmp, "%s_%04u", prefix, (unsigned)seq);
    }
    if (n <= 0 || (size_t)n >= sizeof tmp || (size_t)n >= cap) return 0;
    memcpy(out, tmp, (size_t)n + 1u);
    return (size_t)n;
}
