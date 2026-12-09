/*
 * sloop_rec 录音命名 host 单测（gcc；无 FreeRTOS/IDF 依赖）。
 * 覆盖：前缀白名单与长度（1..24 字符 [A-Za-z0-9_-]）、+date 时间戳、
 * 序号回退、零填充与缓冲区不足。
 */
#include <stdio.h>
#include <string.h>

#include "../src/name.h"

static int s_fail;

static void check(int cond, const char *what)
{
    if (!cond) {
        printf("FAIL %s\n", what);
        s_fail++;
    }
}

static void expect_name(const char *want, const char *prefix, int date, int year, int mon, int day,
                        int hour, int min, int sec, unsigned seq, const char *what)
{
    char out[REC_NAME_LEN];
    memset(out, '@', sizeof out);
    const size_t n = rec_name_format(out, sizeof out, prefix, date, year, mon, day, hour, min, sec, seq);
    check(n == strlen(want), what);
    check(strcmp(out, want) == 0, what);
}

int main(void)
{
    /* 1. 前缀白名单与长度 */
    check(rec_name_valid("FM1"), "FM1 valid");
    check(rec_name_valid("fm1-mix_2"), "lowercase/dash/underscore valid");
    check(rec_name_valid("A"), "single char valid");
    check(rec_name_valid("012345678901234567890123"), "24 chars valid");
    check(!rec_name_valid(""), "empty invalid");
    check(!rec_name_valid("0123456789012345678901234"), "25 chars invalid");
    check(!rec_name_valid("FM 1"), "space invalid");
    check(!rec_name_valid("FM1/2"), "slash invalid");
    check(!rec_name_valid("FM1.wav"), "dot invalid");
    check(!rec_name_valid(NULL), "NULL invalid");
    check(!rec_name_valid("FM1\t"), "tab invalid");

    /* 2. +date：prefix_YYYYMMDD-HHMMSS（月/日/时/分/秒补零） */
    expect_name("FM1_20261209-101500", "FM1", 1, 2026, 12, 9, 10, 15, 0, 1, "date format");
    expect_name("TAKE_20260102-030405", "TAKE", 1, 2026, 1, 2, 3, 4, 5, 42, "date zero padding");
    expect_name("A_20000101-000000", "A", 1, 2000, 1, 1, 0, 0, 0, 9999, "date lower bound");

    /* 3. 序号回退：prefix_NNNN（4 位，从 1 起；不受 seq 上限影响，由调用方钳 9999） */
    expect_name("FM1_0001", "FM1", 0, 2026, 12, 9, 10, 15, 0, 1, "seq 1");
    expect_name("TAKE0001_0100", "TAKE0001", 0, 0, 0, 0, 0, 0, 0, 100, "long prefix seq");
    expect_name("A_9999", "A", 0, 0, 0, 0, 0, 0, 0, 9999, "seq 9999");
    expect_name("A_0042", "A", 0, 0, 0, 0, 0, 0, 0, 42, "seq zero padding");

    /* 4. 非法前缀 / 缓冲区不足：返回 0，输出不变 */
    char small[16];
    memset(small, '@', sizeof small);
    check(rec_name_format(small, sizeof small, "FM1", 1, 2026, 12, 9, 10, 15, 0, 1) == 0,
          "small buffer returns 0");
    check(small[0] == '@' && small[sizeof small - 1] == '@', "small buffer untouched");
    check(rec_name_format(small, sizeof small, "", 0, 0, 0, 0, 0, 0, 0, 1) == 0, "empty prefix 0");
    check(rec_name_format(small, sizeof small, "FM 1", 0, 0, 0, 0, 0, 0, 0, 1) == 0, "invalid prefix 0");
    check(rec_name_format(NULL, 16, "FM1", 0, 0, 0, 0, 0, 0, 0, 1) == 0, "NULL out 0");

    /* 5. 缓冲恰好够（含 NUL）时成功，少 1 字节则失败 */
    char exact[REC_NAME_LEN];
    const size_t need = strlen("FM1_20261209-101500") + 1u;
    check(rec_name_format(exact, need, "FM1", 1, 2026, 12, 9, 10, 15, 0, 1) == need - 1u,
          "exact buffer ok");
    check(strcmp(exact, "FM1_20261209-101500") == 0, "exact buffer content");
    check(rec_name_format(exact, need - 1u, "FM1", 1, 2026, 12, 9, 10, 15, 0, 1) == 0,
          "one byte short fails");

    if (s_fail == 0) printf("PASS name format/validation\n");
    return s_fail == 0 ? 0 : 1;
}
