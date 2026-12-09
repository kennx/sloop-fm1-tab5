/*
 * sloop_rec 采集环 host 单测（gcc；无 FreeRTOS/IDF 依赖）。
 * 覆盖：基本写读、跨回绕、溢出丢最旧、欠载事件、帧对齐与电平。
 */
#include <stdio.h>
#include <string.h>

#include "../src/ring.h"

#define FRAME_BYTES 4u
#define CAP_FRAMES 8u

static int s_fail;

static void check(int cond, const char *what)
{
    if (!cond) {
        printf("FAIL %s\n", what);
        s_fail++;
    }
}

static void put_frames(rec_ring_t *r, uint32_t first, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint16_t frame[2] = { (uint16_t)(first + i), (uint16_t)((first + i) ^ 0x8000u) };
        check(rec_ring_write(r, frame, sizeof frame) == sizeof frame, "write one frame");
    }
}

static void expect_frames(rec_ring_t *r, uint32_t first, uint32_t n, const char *what)
{
    uint16_t got[CAP_FRAMES * 2];
    const uint32_t got_frames = rec_ring_read(r, got, CAP_FRAMES);
    check(got_frames == n, what);
    for (uint32_t i = 0; i < n && i < got_frames; i++) {
        check(got[i * 2] == (uint16_t)(first + i), what);
        check(got[i * 2 + 1] == (uint16_t)((first + i) ^ 0x8000u), what);
    }
}

int main(void)
{
    static uint8_t mem[CAP_FRAMES * FRAME_BYTES];
    rec_ring_t ring;

    /* 1. 基本写读与电平 */
    rec_ring_init(&ring, mem, sizeof mem, FRAME_BYTES);
    check(rec_ring_level_frames(&ring) == 0, "empty level");
    put_frames(&ring, 0, 4);
    check(rec_ring_level_frames(&ring) == 4, "level after 4 writes");
    expect_frames(&ring, 0, 4, "basic read");
    check(rec_ring_level_frames(&ring) == 0, "level after drain");
    check(rec_ring_over_frames(&ring) == 0 && rec_ring_under_events(&ring) == 1,
          "a short read counts one underrun");

    /* 2. 跨回绕（先读掉一半再追加，写指针回绕） */
    rec_ring_reset(&ring);
    put_frames(&ring, 10, 6);
    expect_frames(&ring, 10, 6, "pre-wrap read");
    put_frames(&ring, 20, 6);
    check(rec_ring_level_frames(&ring) == 6, "wrap level");
    expect_frames(&ring, 20, 6, "post-wrap read");

    /* 3. 溢出丢最旧：容量 8，写 10 */
    rec_ring_reset(&ring);
    put_frames(&ring, 100, 10);
    check(rec_ring_level_frames(&ring) == CAP_FRAMES, "overflow level = cap");
    check(rec_ring_over_frames(&ring) == 2, "overflow drops two oldest frames");
    expect_frames(&ring, 102, CAP_FRAMES, "overflow keeps newest frames");

    /* 3b. 部分填充后继续写：level > 0 的丢最旧路径（1 帧/次） */
    rec_ring_reset(&ring);
    put_frames(&ring, 0, 6);
    put_frames(&ring, 6, 4);
    check(rec_ring_level_frames(&ring) == CAP_FRAMES, "partial overflow level = cap");
    check(rec_ring_over_frames(&ring) == 2, "partial overflow drops two oldest frames");
    expect_frames(&ring, 2, CAP_FRAMES, "partial overflow keeps newest frames");

    /* 4. 欠载事件：空环读、部分读 */
    rec_ring_reset(&ring);
    uint16_t dst[CAP_FRAMES * 2];
    check(rec_ring_read(&ring, dst, 3) == 0, "empty read");
    check(rec_ring_under_events(&ring) == 1, "empty read counts one underrun");
    put_frames(&ring, 7, 2);
    check(rec_ring_read(&ring, dst, 5) == 2, "partial read returns what exists");
    check(dst[0] == 7 && dst[2] == 8, "partial read data");
    check(rec_ring_under_events(&ring) == 2, "partial read counts one underrun");
    check(rec_ring_over_frames(&ring) == 0, "no overflow on underrun");

    /* 5. 帧对齐：非整帧尾巴忽略 */
    rec_ring_reset(&ring);
    const uint8_t odd[7] = { 1, 2, 3, 4, 5, 6, 7 };
    check(rec_ring_write(&ring, odd, sizeof odd) == FRAME_BYTES, "partial frame tail ignored");
    check(rec_ring_level_frames(&ring) == 1, "one frame written");

    /* 6. 比容量大的单次写：只留最后 cap 帧 */
    rec_ring_reset(&ring);
    uint16_t big[12 * 2];
    for (uint32_t i = 0; i < 12; i++) {
        big[i * 2] = (uint16_t)(200 + i);
        big[i * 2 + 1] = (uint16_t)(200 + i);
    }
    check(rec_ring_write(&ring, big, sizeof big) == 12 * FRAME_BYTES, "big write accepted");
    check(rec_ring_level_frames(&ring) == CAP_FRAMES, "big write clamped to cap");
    check(rec_ring_over_frames(&ring) == 4, "big write drops four oldest frames");
    uint16_t newest[CAP_FRAMES * 2];
    check(rec_ring_read(&ring, newest, CAP_FRAMES) == CAP_FRAMES, "big write read back");
    for (uint32_t i = 0; i < CAP_FRAMES; i++) {
        check(newest[i * 2] == (uint16_t)(204 + i), "big write keeps newest frames");
        check(newest[i * 2 + 1] == (uint16_t)(204 + i), "big write keeps newest frames");
    }

    if (s_fail == 0) printf("RING TEST PASSED\n");
    return s_fail == 0 ? 0 : 1;
}
