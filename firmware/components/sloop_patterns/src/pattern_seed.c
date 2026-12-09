/*
 * pattern_seed.c — 内置种子曲表（5E-5 Task 22）
 *
 * 取 third_party/sloop-fm1-go/.../store/DefaultClips.kt 的代表子集：钢琴/鼓各 4 首，
 * 覆盖 16/32/64 步与常见节奏型。Tab5 不搬全部 50 首（flash/代码体积与页面首屏无关），
 * 语义与上游一致：只是普通文件，可改名/删除，删除后不重播。纯数据，无 IDF 依赖。
 */
#include "pattern_seed.h"

#include <stddef.h>

static const sloop_clip_note_t octave_pulse_notes[] = {
    {0, 1, 36, 100},  {1, 1, 48, 100},  {2, 1, 36, 100},  {3, 1, 48, 100},
    {4, 1, 36, 100},  {5, 1, 48, 100},  {6, 1, 36, 100},  {7, 1, 48, 100},
    {8, 1, 36, 100},  {9, 1, 48, 100},  {10, 1, 36, 100}, {11, 1, 48, 100},
    {12, 1, 36, 100}, {13, 1, 48, 100}, {14, 1, 36, 100}, {15, 1, 48, 100},
};
static const sloop_clip_t octave_pulse_clip = {0, 16, 16};

static const sloop_clip_note_t funk_bass_notes[] = {
    {0, 2, 36, 100},  {3, 1, 36, 100},  {5, 1, 39, 100},  {6, 1, 41, 100},
    {8, 2, 36, 100},  {11, 1, 43, 100}, {12, 1, 41, 100}, {14, 1, 39, 100},
};
static const sloop_clip_t funk_bass_clip = {0, 16, 8};

static const sloop_clip_note_t minor_groove_notes[] = {
    {0, 2, 36, 100},  {3, 1, 36, 100},  {6, 1, 39, 100},  {8, 2, 41, 100},
    {11, 1, 39, 100}, {14, 1, 36, 100}, {16, 2, 36, 100}, {19, 1, 36, 100},
    {22, 1, 39, 100}, {24, 2, 43, 100}, {27, 1, 41, 100}, {30, 1, 39, 100},
};
static const sloop_clip_t minor_groove_clip = {0, 32, 12};

static const sloop_clip_note_t pad_progression_notes[] = {
    {0, 16, 45, 100},  {0, 16, 57, 100},  {0, 16, 60, 100},  {0, 16, 64, 100},
    {16, 16, 41, 100}, {16, 16, 53, 100}, {16, 16, 57, 100}, {16, 16, 60, 100},
    {32, 16, 36, 100}, {32, 16, 48, 100}, {32, 16, 52, 100}, {32, 16, 55, 100},
    {48, 16, 43, 100}, {48, 16, 55, 100}, {48, 16, 59, 100}, {48, 16, 62, 100},
};
static const sloop_clip_t pad_progression_clip = {0, 64, 16};

static const sloop_pattern_seed_t piano_seeds[] = {
    {"Octave pulse", octave_pulse_clip, octave_pulse_notes},
    {"Funk bass", funk_bass_clip, funk_bass_notes},
    {"Minor groove", minor_groove_clip, minor_groove_notes},
    {"Pad progression", pad_progression_clip, pad_progression_notes},
};

static const sloop_clip_note_t four_on_the_floor_notes[] = {
    {0, 1, 0, 100},  {4, 1, 0, 100},  {8, 1, 0, 100},  {12, 1, 0, 100},
    {4, 1, 3, 100},  {12, 1, 3, 100}, {0, 1, 4, 100},  {2, 1, 4, 100},
    {4, 1, 4, 100},  {6, 1, 4, 100},  {8, 1, 4, 100},  {10, 1, 4, 100},
    {12, 1, 4, 100}, {14, 1, 4, 100}, {2, 1, 5, 100},  {6, 1, 5, 100},
    {10, 1, 5, 100}, {14, 1, 5, 100},
};
static const sloop_clip_t four_on_the_floor_clip = {1, 16, 18};

static const sloop_clip_note_t breakbeat_notes[] = {
    {0, 1, 0, 100},  {2, 1, 0, 100},  {10, 1, 0, 100}, {11, 1, 0, 100},
    {4, 1, 2, 100},  {7, 1, 2, 100},  {9, 1, 2, 100},  {12, 1, 2, 100},
    {0, 1, 4, 100},  {2, 1, 4, 100},  {4, 1, 4, 100},  {6, 1, 4, 100},
    {8, 1, 4, 100},  {10, 1, 4, 100}, {12, 1, 4, 100}, {14, 1, 4, 100},
    {6, 1, 5, 100},  {14, 1, 5, 100},
};
static const sloop_clip_t breakbeat_clip = {1, 16, 18};

static const sloop_clip_note_t trap_roll_notes[] = {
    {0, 1, 0, 100},  {7, 1, 0, 100},  {10, 1, 0, 100}, {16, 1, 0, 100},
    {19, 1, 0, 100}, {24, 1, 0, 100}, {26, 1, 0, 100}, {8, 1, 3, 100},
    {24, 1, 3, 100}, {0, 1, 4, 100},  {2, 1, 4, 100},  {4, 1, 4, 100},
    {6, 1, 4, 100},  {7, 1, 4, 100},  {8, 1, 4, 100},  {10, 1, 4, 100},
    {12, 1, 4, 100}, {13, 1, 4, 100}, {14, 1, 4, 100}, {15, 1, 4, 100},
    {16, 1, 4, 100}, {18, 1, 4, 100}, {20, 1, 4, 100}, {21, 1, 4, 100},
    {22, 1, 4, 100}, {24, 1, 4, 100}, {26, 1, 4, 100}, {27, 1, 4, 100},
    {28, 1, 4, 100}, {29, 1, 4, 100}, {30, 1, 4, 100}, {31, 1, 4, 100},
    {6, 1, 5, 100},  {30, 1, 5, 100},
};
static const sloop_clip_t trap_roll_clip = {1, 32, 34};

static const sloop_clip_note_t jungle_notes[] = {
    {0, 1, 0, 100},  {10, 1, 0, 100}, {16, 1, 0, 100}, {26, 1, 0, 100},
    {32, 1, 0, 100}, {34, 1, 0, 100}, {42, 1, 0, 100}, {48, 1, 0, 100},
    {53, 1, 0, 100}, {58, 1, 0, 100}, {4, 1, 2, 100},  {7, 1, 2, 100},
    {9, 1, 2, 100},  {12, 1, 2, 100}, {20, 1, 2, 100}, {23, 1, 2, 100},
    {25, 1, 2, 100}, {28, 1, 2, 100}, {36, 1, 2, 100}, {39, 1, 2, 100},
    {41, 1, 2, 100}, {44, 1, 2, 100}, {52, 1, 2, 100}, {55, 1, 2, 100},
    {57, 1, 2, 100}, {60, 1, 2, 100}, {0, 1, 4, 100},  {2, 1, 4, 100},
    {4, 1, 4, 100},  {6, 1, 4, 100},  {8, 1, 4, 100},  {10, 1, 4, 100},
    {12, 1, 4, 100}, {14, 1, 4, 100}, {16, 1, 4, 100}, {18, 1, 4, 100},
    {20, 1, 4, 100}, {22, 1, 4, 100}, {24, 1, 4, 100}, {26, 1, 4, 100},
    {28, 1, 4, 100}, {30, 1, 4, 100}, {32, 1, 4, 100}, {34, 1, 4, 100},
    {36, 1, 4, 100}, {38, 1, 4, 100}, {40, 1, 4, 100}, {42, 1, 4, 100},
    {44, 1, 4, 100}, {46, 1, 4, 100}, {48, 1, 4, 100}, {50, 1, 4, 100},
    {52, 1, 4, 100}, {54, 1, 4, 100}, {56, 1, 4, 100}, {58, 1, 4, 100},
    {60, 1, 4, 100}, {62, 1, 4, 100}, {2, 1, 12, 100}, {6, 1, 12, 100},
    {10, 1, 12, 100}, {14, 1, 12, 100}, {18, 1, 12, 100}, {22, 1, 12, 100},
    {26, 1, 12, 100}, {30, 1, 12, 100}, {34, 1, 12, 100}, {38, 1, 12, 100},
    {42, 1, 12, 100}, {46, 1, 12, 100}, {50, 1, 12, 100}, {54, 1, 12, 100},
    {58, 1, 12, 100}, {62, 1, 12, 100}, {0, 1, 11, 100},
};
static const sloop_clip_t jungle_clip = {1, 64, 75};

static const sloop_pattern_seed_t drum_seeds[] = {
    {"Four on the floor", four_on_the_floor_clip, four_on_the_floor_notes},
    {"Breakbeat", breakbeat_clip, breakbeat_notes},
    {"Trap roll", trap_roll_clip, trap_roll_notes},
    {"Jungle", jungle_clip, jungle_notes},
};

size_t sloop_pattern_seed_count(uint8_t kind)
{
    if (kind == SLOOP_CLIP_PIANO) {
        return sizeof(piano_seeds) / sizeof(piano_seeds[0]);
    }
    if (kind == SLOOP_CLIP_DRUM) {
        return sizeof(drum_seeds) / sizeof(drum_seeds[0]);
    }
    return 0;
}

const sloop_pattern_seed_t *sloop_pattern_seed_at(uint8_t kind, size_t index)
{
    const sloop_pattern_seed_t *table = NULL;
    size_t n = 0;
    if (kind == SLOOP_CLIP_PIANO) {
        table = piano_seeds;
        n = sizeof(piano_seeds) / sizeof(piano_seeds[0]);
    } else if (kind == SLOOP_CLIP_DRUM) {
        table = drum_seeds;
        n = sizeof(drum_seeds) / sizeof(drum_seeds[0]);
    }
    return (table != NULL && index < n) ? &table[index] : NULL;
}
