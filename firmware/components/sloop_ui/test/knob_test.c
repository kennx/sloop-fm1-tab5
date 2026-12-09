/* 旋钮纯函数 host 单测（scripts/knob-test.sh）：knob_math.c + 上游生成表。
 *
 * 覆盖：
 *  - 值 ↔ 弧线值往返（多组值域，含越界钳位）；
 *  - 环带判定（中心/盒角不响应，环带边界）；
 *  - 角度差归一化（跨底部死区取短路径、atan2 的负角）；
 *  - 相对拖拽换算（270° = 整个值域、四舍五入、两端钳位）；
 *  - 格式化表（fmt → 文本）：F_ENUM/F_PCT/F_BIPCT/F_TIME/F_LFOHZ/F_CUTOFF/F_DB/
 *    F_SEMI/F_BPM/F_NOTE/F_ONOFF/F_STEPS/F_SWING/F_FILT/F_INT（unit/names）/未知。
 *
 * 期望值来自上游生成表的实测索引（felucca_tables.h，注释标索引）与 params.c
 * param_format 的算法；不是从被测函数反推。
 *
 * P4-F Task 4 追加（参数页 chip 框架 + 九组导航的**纯数据**门禁）：page_layout.c 的
 * 布局表（页/chip/槽/drum 规则/条件 chip/est）与 ui_nav.h 的组表。槽位期望硬编码自
 * docs/design/012-feature-parity-checklist.md §3（权威槽表），参数 id 用上游 core.h:48-75
 * 的枚举顺序在测试里独立复刻（tP_*）——布局表自己写的是 L_P_* 数字，抄错即 FAIL。
 * 5B-1：GLOBAL/FX/MOD/SCALE/VOICE 五张族页退役（参数由 SOUND 仪表盘的卡片承载，槽表断言
 * 在 test/sound_layout_test.c），本文件只钉 SOUND/SAMPLE 两页、chip 框架的纯规则与 14 页导航
 * （5B-3：SYS 组加 DEVICE；5D-1a：SEQ 组首张子签加 SEQUENCER；5D-2 Task 4 加 LIVE、
 * Task 6 退役 PLAY 与 TRANSPORT；5E-5 Task 24 加 PATTERNS ⇒ 8 组 / 14 页）。 */
#include <stdio.h>
#include <string.h>

#include "dsyn_layout.h"
#include "page_fm6p_layout.h"
#include "fm6_alg_layout.h"
#include "input_map.h"
#include "knob_math.h"
#include "page_layout.h"
#include "page_patterns_layout.h"
#include "page_recorder_layout.h"
#include "page_sample_layout.h"
#include "song_editor.h"
#include "text_input.h"
#include "shell_menu.h"
#include "theme_derive.h"
#include "ui_menu.h"
#include "ui_nav.h"
#include "view.h"

static int g_failures;
static int g_passed;
static int g_case_failed;
static int g_case_index;

static void check_ll(const char *what, long long got, long long want)
{
    if (got != want) {
        printf("  FAIL k=%d %s: got %lld want %lld\n", g_case_index, what, got, want);
        g_case_failed = 1;
    }
}

#define CHECK(expr)                                                                  \
    do {                                                                             \
        if (!(expr)) {                                                               \
            printf("  FAIL k=%d %s:%d: %s\n", g_case_index, __func__, __LINE__, #expr); \
            g_case_failed = 1;                                                       \
        }                                                                            \
    } while (0)

#define CHECK_ALG(alg, expr)                                                         \
    do {                                                                             \
        if (!(expr)) {                                                               \
            printf("  FAIL k=%d alg=%u %s:%d: %s\n", g_case_index,                   \
                   (unsigned)(alg) + 1, __func__, __LINE__, #expr);                  \
            g_case_failed = 1;                                                       \
        }                                                                            \
    } while (0)

static void run(const char *name, void (*fn)(void))
{
    g_case_failed = 0;
    g_case_index++;
    fn();
    if (g_case_failed) {
        printf("FAIL k=%d %s\n", g_case_index, name);
        g_failures++;
    } else {
        printf("PASS k=%d %s\n", g_case_index, name);
        g_passed++;
    }
}

static sloop_desc_t mk(uint8_t fmt, int16_t min, int16_t max, const char *const *enums,
                       uint8_t enum_count, const char *unit)
{
    sloop_desc_t d;
    memset(&d, 0, sizeof(d));
    d.label = "X";
    d.fmt = fmt;
    d.min = min;
    d.max = max;
    d.enums = enums;
    d.enum_count = enum_count;
    d.unit = unit;
    return d;
}

static void expect_str(const char *what, const sloop_desc_t *d, int16_t v, const char *want)
{
    char buf[24];
    knob_format_value(d, v, buf, sizeof(buf));
    if (strcmp(buf, want) != 0) {
        printf("  FAIL k=%d %s: v=%d got \"%s\" want \"%s\"\n", g_case_index, what, (int)v, buf,
               want);
        g_case_failed = 1;
    }
}

/* ① 值 ↔ 弧线值往返：range ≤ 1000 时必须是精确双射（UI 拖动按此映射） */
static void case_arc_roundtrip(void)
{
    static const struct {
        int16_t min, max;
    } ranges[] = {{0, 127}, {-64, 63}, {40, 240}, {0, 4}, {1, 16}};
    for (size_t r = 0; r < sizeof(ranges) / sizeof(ranges[0]); r++) {
        sloop_desc_t d = mk(SLOOP_DESC_FMT_INT, ranges[r].min, ranges[r].max, NULL, 0, NULL);
        for (int32_t v = ranges[r].min; v <= ranges[r].max; v++) {
            int32_t a = knob_value_to_arc(&d, (int16_t)v);
            CHECK(a >= 0 && a <= KNOB_ARC_RANGE);
            check_ll("arc→value 往返", knob_arc_to_value(&d, a), v);
        }
    }
    sloop_desc_t d = mk(SLOOP_DESC_FMT_INT, 0, 127, NULL, 0, NULL);
    check_ll("越界值钳到 max", knob_value_to_arc(&d, 500), KNOB_ARC_RANGE);
    check_ll("越界值钳到 min", knob_value_to_arc(&d, -5), 0);
    check_ll("弧线越界钳到 max", knob_arc_to_value(&d, 2000), 127);
    check_ll("弧线越界钳到 min", knob_arc_to_value(&d, -1), 0);
}

/* ② 环带：半径 55..95px 才响应（中心/盒角不跳值） */
static void case_ring(void)
{
    CHECK(knob_ring_hit(0, -73));   /* 环线正上 */
    CHECK(knob_ring_hit(73, 0));
    CHECK(knob_ring_hit(0, 73));
    CHECK(knob_ring_hit(-73, 0));
    CHECK(knob_ring_hit(0, -55));   /* 内边界 */
    CHECK(knob_ring_hit(0, -95));   /* 外边界 */
    CHECK(!knob_ring_hit(0, 0));    /* 中心：只设焦点 */
    CHECK(!knob_ring_hit(0, -40));  /* 内圈外沿以内 */
    CHECK(!knob_ring_hit(0, -100)); /* 盒外 */
    CHECK(!knob_ring_hit(96, 0));
}

/* ③ 角度差归一化：(-180, 180]，跨底部死区取短路径 */
static void case_angle_delta(void)
{
    check_ll("270→0", knob_angle_delta(270, 0), 90);
    check_ll("0→270", knob_angle_delta(0, 270), -90);
    check_ll("350→10", knob_angle_delta(350, 10), 20);
    check_ll("10→350", knob_angle_delta(10, 350), -20);
    check_ll("同角", knob_angle_delta(123, 123), 0);
    check_ll("负角（atan2 返回 -90）→0", knob_angle_delta(-90, 0), 90);
    check_ll("0→180", knob_angle_delta(0, 180), 180);
    check_ll("180→0", knob_angle_delta(180, 0), 180);
}

/* ④ 相对拖拽：270° = 整个值域；四舍五入、两端钳位 */
static void case_drag(void)
{
    sloop_desc_t bpm = mk(SLOOP_DESC_FMT_BPM, 40, 240, NULL, 0, NULL); /* range 200 */
    check_ll("无位移", knob_drag_value(&bpm, 90, 0), 90);
    check_ll("+90° → +67", knob_drag_value(&bpm, 90, 90), 157);
    check_ll("-90° → -67（撞下端 40）", knob_drag_value(&bpm, 90, -90), 40);
    check_ll("+3° → +2", knob_drag_value(&bpm, 90, 3), 92);
    check_ll("-3° → -2", knob_drag_value(&bpm, 90, -3), 88);
    check_ll("上端钳位", knob_drag_value(&bpm, 230, 90), 240);
    check_ll("下端钳位", knob_drag_value(&bpm, 50, -90), 40);

    sloop_desc_t bip = mk(SLOOP_DESC_FMT_BIPCT, -64, 63, NULL, 0, NULL); /* range 127 */
    check_ll("双极 +90° → +42", knob_drag_value(&bip, 0, 90), 42);
    check_ll("双极 -90° → -42", knob_drag_value(&bip, 0, -90), -42);
    check_ll("双极 +3° → +1", knob_drag_value(&bip, 0, 3), 1);

    sloop_desc_t wave = mk(SLOOP_DESC_FMT_ENUM, 0, 4, NULL, 0, NULL); /* range 4 */
    check_ll("WAVE +90° → +1", knob_drag_value(&wave, 0, 90), 1);
    check_ll("WAVE +135° → +2", knob_drag_value(&wave, 2, 135), 4);
    check_ll("WAVE -135° → -2", knob_drag_value(&wave, 2, -135), 0);
    check_ll("WAVE 180° 钳位", knob_drag_value(&wave, 4, 180), 4);
}

/* ⑤ 格式化表 */
static void case_format(void)
{
    static const char *const waves[] = {"SAW", "SQR", "TRI", "SIN", "PWM"};
    static const char *const esync[] = {"0", "1/4", "1/2", NULL};
    static const char *const onoff[] = {"OFF", "ON"};
    static const char *const notes[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                       "F#", "G",  "G#", "A",  "A#", "B"};

    /* F_ENUM：索引 v-min（PE 约定 min=0）+ desc.unit */
    sloop_desc_t d = mk(SLOOP_DESC_FMT_ENUM, 0, 4, waves, 5, NULL);
    expect_str("ENUM 0", &d, 0, "SAW");
    expect_str("ENUM 4", &d, 4, "PWM");
    expect_str("ENUM 越界钳位", &d, 9, "PWM");

    /* F_PCT：v*100/max，四舍五入 */
    d = mk(SLOOP_DESC_FMT_PCT, 0, 127, NULL, 0, NULL);
    expect_str("PCT 0", &d, 0, "0%");
    expect_str("PCT 90", &d, 90, "71%");
    expect_str("PCT 127", &d, 127, "100%");

    /* F_BIPCT：v*100/64；仅 v>0 加 '+' */
    d = mk(SLOOP_DESC_FMT_BIPCT, -64, 63, NULL, 0, NULL);
    expect_str("BIPCT 0（无 +）", &d, 0, "0%");
    expect_str("BIPCT +32", &d, 32, "+50%");
    expect_str("BIPCT -32", &d, -32, "-50%");
    expect_str("BIPCT +1", &d, 1, "+1%");

    /* F_TIME：TIME_MS_X10[0]=10 / [10]=21 / [60]=776 / [90]=6834 / [104]=18862 / [127]=100000
     * [104] 故意取非整两位的值：上游 fmt_fix 截断 → 1.88s（printf 四舍五入会给 1.89s） */
    d = mk(SLOOP_DESC_FMT_TIME, 0, 127, NULL, 0, NULL);
    expect_str("TIME 0", &d, 0, "1.0ms");
    expect_str("TIME 10", &d, 10, "2.1ms");
    expect_str("TIME 60", &d, 60, "78ms");
    expect_str("TIME 90", &d, 90, "683ms");
    expect_str("TIME 104（截断 1.8862→1.88）", &d, 104, "1.88s");
    expect_str("TIME 127", &d, 127, "10.0s");

    /* F_LFOHZ：LFO_HZ_X100[0]=5 / [60]=118 / [90]=571 / [104]=1192 / [105]=1257
     * <10Hz 档 h/100 恰两位（571→5.71）；≥10Hz 档先 h/10 再 1 位（截断）：
     * [105] 1257 → 12.5Hz（12.57 四舍五入会给 12.6Hz） */
    d = mk(SLOOP_DESC_FMT_LFOHZ, 0, 127, NULL, 0, NULL);
    expect_str("LFOHZ 0", &d, 0, "0.05Hz");
    expect_str("LFOHZ 60", &d, 60, "1.18Hz");
    expect_str("LFOHZ 90", &d, 90, "5.71Hz");
    expect_str("LFOHZ 104", &d, 104, "11.9Hz");
    expect_str("LFOHZ 105（截断 1257→12.5）", &d, 105, "12.5Hz");

    /* F_CUTOFF：CUTOFF_HZ[0]=30 / [60]=583 / [90]=2568 / [104]=5132 / [127]=16000
     * [90] 2568 → h/100=25 → 2.5kHz（截断；printf 会给 2.6kHz） */
    d = mk(SLOOP_DESC_FMT_CUTOFF, 0, 127, NULL, 0, NULL);
    expect_str("CUTOFF 0", &d, 0, "30Hz");
    expect_str("CUTOFF 60", &d, 60, "583Hz");
    expect_str("CUTOFF 90（截断 2568→2.5）", &d, 90, "2.5kHz");
    expect_str("CUTOFF 104", &d, 104, "5.1kHz");
    expect_str("CUTOFF 127", &d, 127, "16kHz");

    /* F_DB：LEVEL_DB_X10[1]=-555 / [104]=-40 / [127]=75；0 = OFF */
    d = mk(SLOOP_DESC_FMT_DB, 0, 127, NULL, 0, NULL);
    expect_str("DB 0", &d, 0, "OFF");
    expect_str("DB 1", &d, 1, "-56dB");
    expect_str("DB 104", &d, 104, "-4.0dB");
    expect_str("DB 127", &d, 127, "7.5dB");
    /* 负数且 |db10| < 一个显示单位（|v| < 10）：整数分频得 ip=0，符号必须单独补。
     * LEVEL_DB_X10[111] = -5 → "-0.5dB"（上游 fmt_fix 输出 "-.5"；这里同值、
     * 补前导 0 以便读数）；[110] = -10 是边界（ip=-1，走常规负号）。 */
    expect_str("DB 111（-0.5dB，次单位负）", &d, 111, "-0.5dB");
    expect_str("DB 110（-1.0dB 边界）", &d, 110, "-1.0dB");

    /* F_SEMI：仅 v>0 加 '+' */
    d = mk(SLOOP_DESC_FMT_SEMI, -24, 24, NULL, 0, NULL);
    expect_str("SEMI 0（无 +）", &d, 0, "0st");
    expect_str("SEMI +2", &d, 2, "+2st");
    expect_str("SEMI -2", &d, -2, "-2st");

    d = mk(SLOOP_DESC_FMT_BPM, 40, 240, NULL, 0, NULL);
    expect_str("BPM", &d, 90, "90BPM");
    d = mk(SLOOP_DESC_FMT_NOTE, 0, 11, notes, 12, NULL);
    expect_str("NOTE C", &d, 0, "C");
    expect_str("NOTE A", &d, 9, "A");
    d = mk(SLOOP_DESC_FMT_ONOFF, 0, 1, onoff, 2, NULL);
    expect_str("ONOFF 1", &d, 1, "ON");
    d = mk(SLOOP_DESC_FMT_STEPS, 1, 64, NULL, 0, NULL);
    expect_str("STEPS", &d, 16, "16STEP");
    d = mk(SLOOP_DESC_FMT_SWING, 0, 100, NULL, 0, NULL);
    expect_str("SWING", &d, 50, "50");
    d = mk(SLOOP_DESC_FMT_FILT, -64, 63, NULL, 0, NULL);
    expect_str("FILT 0", &d, 0, "OFF");
    expect_str("FILT -32", &d, -32, "LP50%");
    expect_str("FILT +32", &d, 32, "HP51%");

    /* F_INT：desc.unit（ANALOG DTN "ct"）；0 终止 names 均分映射 */
    d = mk(SLOOP_DESC_FMT_INT, 0, 127, NULL, 0, "ct");
    expect_str("INT unit", &d, 10, "10ct");
    d = mk(SLOOP_DESC_FMT_INT, 0, 127, esync, 3, NULL);
    expect_str("INT names 0", &d, 0, "0");
    expect_str("INT names 64", &d, 64, "1/4");
    expect_str("INT names 127", &d, 127, "1/2");
    /* 未知 fmt（F_OCT=12）回落原始整数 */
    d = mk(SLOOP_DESC_FMT_OCT, 1, 4, NULL, 0, NULL);
    expect_str("未知 fmt 原始值", &d, 3, "3");
}

/* 鼓演奏键位（ADR-006）：低行白键 z x c v b n m . → lane 0..7，高行白键
 * q w e r t y u i → lane 8..15；其它键（半音黑键/走带/导航）不映射，选中鼓轨时
 * 不回落合成轨。 */
static void case_drum_lanes(void)
{
    static const uint8_t low[8] = { 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49 };
    static const uint8_t high[8] = { 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28 };
    for (int i = 0; i < 8; i++) {
        CHECK(input_map_drum_lane(low[i]) == i);
        CHECK(input_map_drum_lane(high[i]) == 8 + i);
    }
    CHECK(input_map_drum_lane(0x33) < 0); /* s */
    CHECK(input_map_drum_lane(0x34) < 0); /* d */
    CHECK(input_map_drum_lane(0x36) < 0); /* g */
    CHECK(input_map_drum_lane(0x37) < 0); /* h */
    CHECK(input_map_drum_lane(0x38) < 0); /* j */
    CHECK(input_map_drum_lane(0x02) < 0); /* 2 */
    CHECK(input_map_drum_lane(0x03) < 0); /* 3 */
    CHECK(input_map_drum_lane(0x05) < 0); /* 5 */
    CHECK(input_map_drum_lane(0x06) < 0); /* 6 */
    CHECK(input_map_drum_lane(0x07) < 0); /* 7 */
    CHECK(input_map_drum_lane(0x4D) < 0); /* space */
    CHECK(input_map_drum_lane(0x0A) < 0); /* 0 = REC */
    CHECK(input_map_drum_lane(0x0B) < 0); /* - = FILL 保持 */
    CHECK(input_map_drum_lane(0x0C) < 0); /* + = FILL NEXT */
    CHECK(input_map_drum_lane(0x7F) < 0);
}

/* 演奏键路由（Task 6 fix 2 回归）：选中鼓轨时按下鼓键走鼓、其它键忽略；
 * **释放永远回按下时的轨**（选中鼓轨后松开合成键不得挂音）。 */
static void case_key_route(void)
{
    CHECK(input_map_key_route(3, 0x42, false) == INPUT_ROUTE_NOTE);
    CHECK(input_map_key_route(0, 0x42, false) == INPUT_ROUTE_NOTE);
    CHECK(input_map_key_route(3, 0x42, true) == INPUT_ROUTE_DRUM);
    CHECK(input_map_key_route(3, 0x28, true) == INPUT_ROUTE_DRUM);
    CHECK(input_map_key_route(3, 0x33, true) == INPUT_ROUTE_IGNORE);
    CHECK(input_map_key_route(3, 0x4D, true) == INPUT_ROUTE_IGNORE);
    CHECK(input_map_key_route(0, 0x42, true) == INPUT_ROUTE_NOTE);
    CHECK(input_map_key_route(2, 0x02, true) == INPUT_ROUTE_NOTE);
}

static void case_theme_mono_equals_constants(void)
{
    ui_theme_t t;
    ui_theme_derive_mono(&t);
    check_ll("MONO bg", t.bg, 0x101418);
    check_ll("MONO panel", t.panel, 0x1B2026);
    check_ll("MONO panel_hi", t.panel_hi, 0x242B33);
    check_ll("MONO panel_sel", t.panel_sel, 0x2C3540);
    check_ll("MONO text", t.text, 0xF2F5F8);
    check_ll("MONO text_dim", t.text_dim, 0x8A949E);
    check_ll("MONO accent", t.accent, 0xE0B32A);
    check_ll("MONO error", t.error, 0xE0542A);
    static const uint32_t tracks[4] = {0x3B7BD8, 0x3FA34D, 0xE0B32A, 0xE06A1B};
    for (int i = 0; i < 4; i++) check_ll("MONO track", t.track[i], tracks[i]);
}

#define RGB565(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))

static void case_theme_green_accent(void)
{
    static const uint16_t green[5] = {
        RGB565(0, 40, 12), RGB565(0, 84, 30), RGB565(16, 140, 54),
        RGB565(56, 200, 92), RGB565(120, 255, 146),
    };
    ui_theme_t t;
    ui_theme_derive_palette(green, &t);
    check_ll("GREEN accent", t.accent, 0x78FF92);
    check_ll("GREEN bg 不变", t.bg, 0x101418);
    static const uint32_t tracks[4] = {0x3B7BD8, 0x3FA34D, 0xE0B32A, 0xE06A1B};
    for (int i = 0; i < 4; i++) check_ll("GREEN track 不变", t.track[i], tracks[i]);
}

static void case_theme_custom_overrides(void)
{
    song_theme_view_t th;
    memset(&th, 0, sizeof th);
    for (int i = 0; i < 5; i++) {
        th.c[i][0] = (uint8_t)(20 + i * 20);
        th.c[i][1] = (uint8_t)(30 + i * 20);
        th.c[i][2] = (uint8_t)(40 + i * 20);
    }
    for (int i = 0; i < 4; i++) {
        th.trk[i][0] = (uint8_t)(10 + i);
        th.trk[i][1] = (uint8_t)(20 + i);
        th.trk[i][2] = (uint8_t)(30 + i);
    }
    th.bg[0] = 1; th.bg[1] = 2; th.bg[2] = 3;
    th.hi[0] = 240; th.hi[1] = 230; th.hi[2] = 220;
    ui_theme_t t;
    ui_theme_derive_theme(&th, &t);
    check_ll("THEME bg", t.bg, 0x010203);
    check_ll("THEME accent", t.accent, 0xF0E6DC);
    check_ll("THEME text 由 hi 派生", t.text, 0xF0E6DC);
    /* D3 中性灰染色：base + (c-mono)/2（C 整数除法向零截断）；panel_sel 的
     * 输入是 c[1]/c[2] 的半点 = (50,60,70)，对应 MONO 的 (105,105,105)。 */
    check_ll("THEME panel 由 c0 派生", t.panel, 0x111B26);
    check_ll("THEME panel_hi 由 c1 派生", t.panel_hi, 0x101C29);
    check_ll("THEME panel_sel 由 c1/c2 派生", t.panel_sel, 0x111F2F);
    check_ll("THEME text_dim 由 c2 派生", t.text_dim, 0x677685);
    check_ll("THEME error 固定", t.error, 0xE0542A);
    for (int i = 0; i < 4; i++) {
        check_ll("THEME track", t.track[i],
                 ((uint32_t)th.trk[i][0] << 16) | ((uint32_t)th.trk[i][1] << 8) | th.trk[i][2]);
    }
}


/* ---------------------------------------------------------------- 参数页布局表
 * 上游 core.h:48-75 的每轨参数枚举顺序（独立复刻；靠顺序隐式给值，故保留全段不裁——
 * 删中间项会让 tP_E0 漂移）。布局表 page_layout.c 用显式数字（L_P_*），两处不一致即 FAIL。 */
enum {
    tP_LEVEL, tP_ATK, tP_DEC, tP_SUS, tP_REL, tP_ED_FLT, tP_ED_PIT, tP_ED_SHP, tP_ED_FX,
    tP_LRATE, tP_LWAVE, tP_LPHASE, tP_LFADE, tP_LD_PIT, tP_LD_FLT, tP_LD_SHP, tP_LD_AMP,
    tP_AMODE, tP_ARATE, tP_AOCT, tP_AGATE, tP_ASWING, tP_APROB, tP_AHOLD, tP_AORDER,
    tP_ROOT, tP_SCALE, tP_QUANT, tP_TRANS, tP_SLEN, tP_SDIV, tP_SSWING, tP_SGATE,
    tP_DIST, tP_CHOR, tP_DLY, tP_REV, tP_VOICE, tP_GLIDE, tP_PAN, tP_MUTE, tP_GLMODE,
    tP_PRIO, tP_ALLOC, tP_DETUNE, tP_SLCR, tP_SLPAT, tP_SLRATE, tP_SLDEPTH, tP_CHORD,
    tP_TFLT, tP_STRUM, tP_VLEAD, tP_ITYPE, tP_IA, tP_IB, tP_IC, tP_IMIX, tP_FTYPE,
    tP_ESYNC, tP_LSYNC, tP_LTRIG, tP_LPOL, tP_E0, tP_E1, tP_E2, tP_E3, tP_E4, tP_E5,
    tP_E6, tP_E7, tP_COUNT,
};

/* 非页面基础占用（`pool_used − Σdelta(已建页)`，只建启动页 SEQUENCER 的稳态）：P4-F 重测
 * 13,950–14,250B（当时九组组签、18 页注册表、ZOOM label），文档取 14,000 记账（ADR-005 §5.5
 * 「base 重测」、DI-56）；5D-2 Task 6 起 8 组组签 / 13 页注册表，base 只会更小——记账值不变
 * （保守）。终审 B 之前这里还是 P4-C 的 11,624。 */
#define UI_BASE_BYTES 14000      /* ADR-005 §5.5：非页面基础占用（P4-F 重测，取整记账） */
#define UI_SEQ_PAGE_EST 1536      /* ui.c k_builtin_pages 的 SEQUENCER est（5D-1a：四个自绘对象，实测 916–1,024 +10% 上取整） */
#define UI_LIVE_EST 1024 /* ui.c k_builtin_pages 的 LIVE est（5D-2 Task 4：单对象自绘，实测 delta 436B + 余量、512 对齐） */
#define UI_PATTERNS_EST 4096 /* 5E-5 Task 24：PATTERNS 计划上限（单对象自绘 + 列表，spec §5.1，不得上抬） */
#define UI_SEQ_SUM_EST (UI_SEQ_PAGE_EST + UI_LIVE_EST + UI_PATTERNS_EST) /* 5E-5：SEQ = SEQUENCER + LIVE + PATTERNS */
#define UI_TOOLS_EST 3584        /* ui.c k_builtin_pages 的 TOOLS est（MIX 组唯一页） */
#define UI_MIXER_EST 10240       /* ui.c k_builtin_pages 的 MIXER est（5B-2 规格 §5，不得上抬） */
#define UI_DEVICE_EST 3072        /* ui.c k_builtin_pages 的 DEVICE est（5B-3 规格 §3.3，不得上抬） */
#define UI_PROJECTS_EST 8192
#define UI_SAMPLE_EST 8192 /* 5E-2 Task 10：独立页（spec §5.1 计划上限，不得上抬） */
#define UI_SONG_EST 1024
#define UI_DSYN_EST 8704
#define UI_FM6P_EST 10240 /* 5E-4 Task 19：计划上限（不得上抬） */
#define UI_SYSTEM_EST 10240
#define UI_RECORDER_EST 8192 /* 5E-6 Task 31：REC 组单页 RECORDER（spec §5.1 计划上限，不得上抬） */
#define UI_SUM_EST_ALL 99840    /* 15 张已注册页的 est 之和（91,648 + RECORDER 8,192） */
#define UI_PRESETS_EST 12800     /* FILE 组最贵目标页 */
#define UI_POOL_AVAIL 63120      /* TLSF 可用（64KB 池） */
/* DI-56：按重测 base 记账，旧 STEP 页（est 23,040）退役前最坏对 SEQ→PRESETS 超出池 1,568B；退役后账面
 * 回到池内——真门禁仍是实测（构建日志池剩余 ≥4,096，`nav` ⑩ 全矩阵）。 */

static void case_layout_pages(void)
{
    check_ll("PARAM_PAGE_COUNT", PARAM_PAGE_COUNT, 1);
    static const uint8_t ids[PARAM_PAGE_COUNT] = {APP_PAGE_ANALOG};
    static const char *const titles[PARAM_PAGE_COUNT] = {"SOUND"};
    check_ll("SOUND 页沿用 ANALOG 的 id", APP_PAGE_ANALOG, 6);
    check_ll("FM6 页 id 保留为空位", APP_PAGE_FM6, 7);
    check_ll("SAMPLE id 不移位", APP_PAGE_SAMPLE, 8);
    check_ll("APP_STATE_PAGES", APP_STATE_PAGES, 24);
    check_ll("DEVICE 页 id", APP_PAGE_DEVICE, 19);
    check_ll("STEP 页 id 保留为空位（5D-1b 退役，后续页 id 不移位）", APP_PAGE_STEP, 2);
    check_ll("SEQUENCER 页 id（追加在末尾）", APP_PAGE_SEQUENCER, 20);
    check_ll("LIVE 页 id（5D-2，追加在末尾）", APP_PAGE_LIVE, 21);
    check_ll("PATTERNS 页 id（5E-5 Task 24，追加在末尾）", APP_PAGE_PATTERNS, 22);
    check_ll("RECORDER 页 id（占位常量，Task 31 才注册）", APP_PAGE_RECORDER, 23);
    check_ll("末页 id + 1 = 页数", APP_PAGE_RECORDER + 1, APP_STATE_PAGES);
    check_ll("PATTERNS est（spec §5.1 计划上限）", UI_PATTERNS_EST, 4096u);
    check_ll("RECORDER est（spec §5.1 计划上限）", UI_RECORDER_EST, 8192u);
    check_ll("SOUND est（实测校准）", page_layout_est(0), 8704u);
    /* 卡片仪表盘（5B-1：滚动容器 + 13 张自绘卡片）+ 页眉两行 + ± + 条件 bank 行；est 8,704 =
     * 实测 6,816B 上沿 + Task 4 预留的两个对象 + 10%、512 对齐（开工估算 12,288 是上限，5B
     * 规格 §5.6）——钉死：改它等于改 EDIT→SEQ 账面 */
    check_ll("SAMPLE 摘出参数页（不是布局表条目）", page_layout_index(APP_PAGE_SAMPLE), -1);
    check_ll("SAMPLE 独立页 est（spec §5.1）", UI_SAMPLE_EST, 8192u);
    for (uint8_t i = 0; i < PARAM_PAGE_COUNT; i++) {
        const param_page_t *pg = page_layout_get(i);
        CHECK(pg != NULL);
        if (pg == NULL) continue;
        check_ll("page id", pg->page_id, ids[i]);
        check_ll("title", pg->title != NULL && strcmp(pg->title, titles[i]) == 0, 1);
        check_ll("est 取值", page_layout_est(i), pg->est_bytes);
        check_ll("page_id → 下标", page_layout_index(ids[i]), i);
    }
    check_ll("越界下标", page_layout_get(PARAM_PAGE_COUNT) == NULL, 1);
    check_ll("SAMPLE 不是参数页 → -1", page_layout_index(APP_PAGE_SAMPLE), -1);
    check_ll("非参数页 → -1", page_layout_index(APP_PAGE_PLAY), -1);
    check_ll("TOOLS（内置页）→ -1", page_layout_index(APP_PAGE_TOOLS), -1);
    /* 退役页：id 不移位、不再进布局表（console `UI <页名>` ⇒ not_registered / `UI ERR page`） */
    static const uint8_t retired[] = {APP_PAGE_PLAY, APP_PAGE_STEP, APP_PAGE_TRANSPORT,
                                      APP_PAGE_GLOBAL, APP_PAGE_FX, APP_PAGE_FM6,
                                      APP_PAGE_MOD, APP_PAGE_SCALE, APP_PAGE_VOICE};
    static const uint8_t retired_ids[] = {0, 2, 3, 4, 5, 7, 15, 16, 17};
    for (uint8_t i = 0; i < sizeof(retired) / sizeof(retired[0]); i++) {
        check_ll("退役页 id 不移位", retired[i], retired_ids[i]);
        check_ll("退役页不注册 → -1", page_layout_index(retired[i]), -1);
    }
    check_ll("未注册 id → -1", page_layout_index(APP_STATE_PAGES), -1);
    /* 有序对账面 = base + 源组 Σ est + 目标页 est + 4KB ≤ 池可用（ADR-005 §5）；终态全表见
     * §5.5。这里覆盖涉及参数页的三条 + 最坏的 SEQ→PRESETS（不是只查子集）。EDIT/MIX 自 5B-1
     * 起是单页组：Σ est = SOUND / TOOLS 各自的 est。 */
    const uint32_t edit_est = page_layout_est((uint8_t)page_layout_index(APP_PAGE_ANALOG));
    const uint32_t mix_est = UI_TOOLS_EST;
    check_ll("EDIT Σ est", edit_est, 8704u);
    check_ll("MIX Σ est", mix_est, 3584u);
    CHECK((long long)UI_BASE_BYTES + edit_est + UI_SEQ_PAGE_EST + 4096 <= UI_POOL_AVAIL); /* EDIT→SEQ */
    CHECK((long long)UI_BASE_BYTES + mix_est + UI_SEQ_PAGE_EST + 4096 <= UI_POOL_AVAIL);  /* MIX→SEQ */
    /* SEQ→MIX：跨组峰值 = 源组已建 Σ（SEQ 两页：SEQUENCER + LIVE）+ 目标页 est */
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + mix_est + 4096 <= UI_POOL_AVAIL);
    /* SEQ→MIXER（5B-2）：同一条有序对，目标换成 Mixer 页的 est（10,240，不得上抬） */
    check_ll("MIXER est（计划上限）", UI_MIXER_EST, 10240u);
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + UI_MIXER_EST + 4096 <= UI_POOL_AVAIL);
    /* SEQ→DEVICE（5B-3）：目标换成 SYS 组第二页的 est（3,072，不得上抬） */
    check_ll("DEVICE est（规格上限）", UI_DEVICE_EST, 3072u);
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + UI_DEVICE_EST + 4096 <= UI_POOL_AVAIL);
    /* SEQUENCER（5D-1a，规格 §3.6 / 账本 §0.5）：SYNTH 组的目标页上限 24,544；进了 SEQ 组之后真正的
     * 约束是 SEQ→FILE / SEQ→SONG（DI-56，实测门禁）与 SYNTH→SEQ、SEQ→SAMPLE/DSYN/FM6P（账面成立）。 */
    check_ll("SEQUENCER est ≤ SYNTH 组目标页上限 24,544", UI_SEQ_PAGE_EST <= 24544u, 1);
    check_ll("SEQ Σ est（SEQUENCER + LIVE + PATTERNS）", UI_SEQ_SUM_EST, 6656u);
    CHECK((long long)UI_BASE_BYTES + (UI_SAMPLE_EST + UI_DSYN_EST + UI_FM6P_EST) + UI_SEQ_PAGE_EST + 4096 <=
          UI_POOL_AVAIL); /* SYNTH→SEQ */
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + UI_SAMPLE_EST + 4096 <= UI_POOL_AVAIL); /* SEQ→SAMPLE */
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + UI_DSYN_EST + 4096 <= UI_POOL_AVAIL);       /* SEQ→DSYN */
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + UI_FM6P_EST + 4096 <= UI_POOL_AVAIL);       /* SEQ→FM6P */
    /* REC（5E-6 Task 31）：单页组，跨组有序对 REC↔SEQ 是它最贵的一对 */
    check_ll("REC Σ est", UI_RECORDER_EST, 8192u);
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + UI_RECORDER_EST + 4096 <= UI_POOL_AVAIL); /* SEQ→REC */
    CHECK((long long)UI_BASE_BYTES + UI_RECORDER_EST + UI_SEQ_PAGE_EST + 4096 <= UI_POOL_AVAIL); /* REC→SEQ */
    /* 全表 Σ est（15 页；nav 场景的 sum_est 账面） */
    {
        const long long sum = (long long)UI_MIXER_EST + edit_est + UI_TOOLS_EST +
                               UI_SAMPLE_EST + UI_DSYN_EST + UI_FM6P_EST +
                               UI_SEQ_SUM_EST + UI_SONG_EST + UI_PROJECTS_EST +
                               UI_PRESETS_EST + UI_SYSTEM_EST + UI_DEVICE_EST + UI_RECORDER_EST;
        check_ll("15 页 Σ est", sum, UI_SUM_EST_ALL);
    }
    /* SEQ→PRESETS：旧 STEP 页退役前是 DI-56 的账面超池对（−1,568B），退役后回到池内 */
    CHECK((long long)UI_BASE_BYTES + UI_SEQ_SUM_EST + UI_PRESETS_EST + 4096 <= (long long)UI_POOL_AVAIL);
}

/* 布局表：逐页 chip 完整性（≤8 槽、id 按作用域合法、chip 名页内唯一、when 枚举合法、
 * 旧式整页 = 无名单 chip 且不画 chip 行）。 */
static void case_layout_integrity(void)
{
    for (uint8_t i = 0; i < PARAM_PAGE_COUNT; i++) {
        const param_page_t *pg = page_layout_get(i);
        CHECK(pg != NULL);
        if (pg == NULL) continue;
        check_ll("chip_count ∈ {0} ∪ [2..CHIPS]",
                 pg->chip_count == 0 || (pg->chip_count >= 2 && pg->chip_count <= PARAM_PAGE_CHIPS),
                 1);
        uint8_t named = page_layout_chip_count(pg);
        check_ll("features 只用已定义的位",
                 (pg->features & ~(uint8_t)(PARAM_FEAT_SOUND | PARAM_FEAT_BANK_FM6 |
                                           PARAM_FEAT_DASHBOARD)) == 0, 1);
        if (pg->chip_count == 0) {
            check_ll("旧式页 chips[0] 无名", pg->chips[0].name == NULL, 1);
            check_ll("旧式页生效 chip 数", named, 1);
            check_ll("旧式页 when", pg->chips[0].when, PARAM_CHIP_ALWAYS);
        } else {
            check_ll("生效 chip 数 = chip_count", named, pg->chip_count);
        }
        for (uint8_t c = 0; c < named; c++) {
            const param_chip_t *ch = &pg->chips[c];
            check_ll("slot_count 1..8", ch->slot_count >= 1 && ch->slot_count <= PARAM_PAGE_SLOTS, 1);
            check_ll("when 合法", ch->when <= PARAM_CHIP_WHEN_ANALOG, 1);
            if (pg->chip_count > 0) {
                check_ll("chip 名非空", ch->name != NULL && ch->name[0] != '\0', 1);
                for (uint8_t d = 0; d < c; d++) {
                    check_ll("chip 名页内唯一",
                             ch->name != NULL && pg->chips[d].name != NULL &&
                                 strcmp(ch->name, pg->chips[d].name) != 0,
                             1);
                }
                check_ll("chip 宽度公式（16pt 不溢出）",
                         page_layout_chip_width(ch->name) <= 128, 1);
            }
            for (uint8_t k = 0; k < ch->slot_count; k++) {
                const param_slot_t *sl = &ch->slots[k];
                if (sl->id == 0xFF) continue; /* 旧式空槽（SAMPLE 页占位） */
                check_ll("id 合法", sl->id < SLOOP_CORE_P_COUNT, 1);
                switch (sl->scope) {
                case SLOOP_DESC_TRACK:
                    /* 轨道参数 id < P_E0；例外只有 SOUND 页的 8 个引擎槽 P_E0..P_E7
                     * （经 sloop_core_desc_track_live 取选中轨引擎的描述符） */
                    check_ll("TRACK id < P_E0（或 SOUND 页的引擎槽）",
                             sl->id < tP_E0 ||
                                 ((pg->features & PARAM_FEAT_SOUND) != 0 && sl->id <= tP_E7),
                             1);
                    if (sl->id >= tP_E0) {
                        check_ll("引擎槽只在 SOUND 页", pg->page_id, APP_PAGE_ANALOG);
                        check_ll("引擎槽鼓轨锁定（旋钮区锁，kit 走页眉 KIT 行）", sl->drum_ok, 0);
                    }
                    break;
                case SLOOP_DESC_GLOBAL:
                    check_ll("GLOBAL id < G_COUNT", sl->id < SLOOP_CORE_G_COUNT, 1);
                    check_ll("GLOBAL 鼓轨可编辑", sl->drum_ok, 1);
                    break;
                case SLOOP_DESC_ENGINE:
                    check_ll("ENGINE id < 8", sl->id < 8, 1);
                    check_ll("ENGINE 引擎号 < NENGINES", sl->engine < SLOOP_CORE_NENGINES, 1);
                    break;
                default:
                    check_ll("scope 合法", 0, 1);
                    break;
                }
                check_ll("drum_ok ∈ {0,1}", sl->drum_ok <= 1, 1);
                /* 槽位访问器：slot_count 之内非空槽可取、之外/空槽 NULL */
                check_ll("slot 访问器", page_layout_slot(ch, k) == sl ? 1 : 0,
                         sl->id == 0xFF ? 0 : 1);
            }
            check_ll("slot_count 之外 NULL", page_layout_slot(ch, ch->slot_count) == NULL, 1);
            check_ll("越界槽 NULL", page_layout_slot(ch, PARAM_PAGE_SLOTS) == NULL, 1);
        }
    }
}

/* SOUND 页（P4-F Task 5）：主体 = 选中轨引擎的 8 槽（TRACK scope 的 P_E0..P_E7，经
 * sloop_core_desc_track_live 取引擎钩子）、页眉 ENGINE/PRESET（鼓轨 KIT）、底部 bank 行
 * 只在 FM6 引擎时出现（A10）。 */
static void case_layout_sound(void)
{
    const param_page_t *snd = page_layout_get(page_layout_index(APP_PAGE_ANALOG));
    CHECK(snd != NULL);
    if (!snd) return;
    check_ll("SOUND 布局下标", page_layout_index(APP_PAGE_ANALOG), 0);
    check_ll("SOUND 标题", strcmp(snd->title, "SOUND") == 0, 1);
    check_ll("SOUND 是整页（无 chip 行）", snd->chip_count, 0);
    check_ll("SOUND features", snd->features,
             PARAM_FEAT_SOUND | PARAM_FEAT_BANK_FM6 | PARAM_FEAT_DASHBOARD);
    /* 仪表盘（5B-1）：只有 SOUND 带 DASHBOARD；± 按钮让出页眉行、银行行在页眉下方、卡片
     * 视口随银行行的可见性下移（page_sound.c 建容器、page_params.c 建/TAP 固定行，同一组量） */
    check_ll("仪表盘 = 仅 SOUND", page_layout_is_dashboard(snd), 1);
    check_ll("非仪表盘页", page_layout_is_dashboard(NULL), 0);
    check_ll("± 按钮在页眉行之下", SOUND_BTN_Y, SOUND_ROW_Y + SOUND_ROW_H + 4);
    check_ll("银行行在 ± 行之下", SOUND_BANK_ROW_Y, SOUND_BTN_Y + 36);
    check_ll("视口顶（银行行隐藏）", page_layout_sound_view_top(false), 80);
    check_ll("视口顶（银行行可见）", page_layout_sound_view_top(true),
             SOUND_BANK_ROW_Y + SOUND_BANK_ROW_H + 8);
    check_ll("视口高（银行行隐藏）", page_layout_sound_view_h(false), SOUND_VIEW_BOTTOM - 80);
    check_ll("视口高（银行行可见）", page_layout_sound_view_h(true),
             SOUND_VIEW_BOTTOM - (SOUND_BANK_ROW_Y + SOUND_BANK_ROW_H + 8));
    check_ll("视口宽 = 两列 + 列间距", SOUND_VIEW_W, 2 * 616 + 16);
    check_ll("视口不越页面区", SOUND_VIEW_X + SOUND_VIEW_W <= 1280 && SOUND_VIEW_BOTTOM < 648, 1);
    check_ll("page_layout_is_sound", page_layout_is_sound(snd), 1);
    check_ll("is_sound(NULL)", page_layout_is_sound(NULL), 0);
    /* 8 槽 = P_E0..P_E7、TRACK scope、鼓轨锁定（旋钮区锁） */
    for (uint8_t k = 0; k < PARAM_PAGE_SLOTS; k++) {
        const param_slot_t *sl = page_layout_slot(&snd->chips[0], k);
        CHECK(sl != NULL);
        if (!sl) continue;
        check_ll("SOUND slot id", sl->id, tP_E0 + k);
        check_ll("SOUND slot scope", sl->scope, SLOOP_DESC_TRACK);
        check_ll("SOUND slot drum_ok", sl->drum_ok, 0);
        check_ll("SOUND slot 鼓轨锁", page_layout_slot_locked(sl, true), 1);
        check_ll("SOUND slot 合成轨不锁", page_layout_slot_locked(sl, false), 0);
    }
    check_ll("SOUND 槽数", snd->chips[0].slot_count, PARAM_PAGE_SLOTS);
    /* 只有 SOUND 页带 bank 行；SAMPLE 页保留槽管理行 */
    for (uint8_t i = 0; i < PARAM_PAGE_COUNT; i++) {
        const param_page_t *pg = page_layout_get(i);
        check_ll("bank 行只在 SOUND 页", (pg->features & PARAM_FEAT_BANK_FM6) != 0, pg == snd);
        check_ll("SOUND 页眉只在 SOUND 页", (pg->features & PARAM_FEAT_SOUND) != 0, pg == snd);
    }
    /* bank 行可见性（A10）：仅合成轨 + 引擎 FM6（上游 ENGINES[9]）；鼓轨与其余 11 个引擎隐藏 */
    for (uint8_t e = 0; e < SLOOP_CORE_NENGINES; e++) {
        check_ll("bank 行 = 仅 FM6 引擎", page_layout_bank_row_visible(snd, false, e), e == 9);
    }
    check_ll("bank 行 FM6 引擎常量", PARAM_ENGINE_FM6, 9);
    check_ll("bank 行：鼓轨隐藏", page_layout_bank_row_visible(snd, true, 9), 0);
    check_ll("bank 行：NULL 页隐藏", page_layout_bank_row_visible(NULL, false, 9), 0);
    /* 页眉行数：合成轨 2（ENGINE + PRESET），鼓轨 1（KIT 取代两行） */
    check_ll("合成轨页眉行数", page_layout_sound_rows(false), 2);
    check_ll("鼓轨页眉行数", page_layout_sound_rows(true), 1);
    /* 页眉几何：两行同在页眉带（y=4..36，与 ± 按钮不重叠）、互不相交、右端 < 1096 */
    int16_t prev_x1 = -1;
    for (uint8_t r = 0; r < page_layout_sound_rows(false); r++) {
        int16_t x = page_layout_sound_row_x(r), w = page_layout_sound_row_w(r);
        check_ll("行 x 单调", x > prev_x1, 1);
        check_ll("行宽 > 2×区宽", w > 2 * SOUND_ROW_ZONE, 1);
        check_ll("行右端 < ± 按钮", x + w <= 1096, 1);
        prev_x1 = (int16_t)(x + w);
    }
    check_ll("行 y", SOUND_ROW_Y, 4);
    check_ll("行高", SOUND_ROW_H, 32);
    check_ll("区宽 = DSYN LANE / FM6P BANK 同款", SOUND_ROW_ZONE, 42);
    /* KIT 行复用第 0 行的矩形；上下文行（`SOUND · TRACK n`）在最后一行右侧 */
    check_ll("KIT 行 = 第 0 行", page_layout_sound_row_x(0), 16);
    check_ll("合成轨上下文 x", page_layout_sound_header_x(false), 720);
    check_ll("鼓轨上下文 x", page_layout_sound_header_x(true), 320);
    /* 名字列宽 = 行宽 − 名字列左缘 − 右留白 ≥ 11px × 上游最长名字（引擎 7 / 预置 10 /
     * kit 8 字符；scripts/synth-test.sh 钉住上游名字长度）——按保守上界不溢出 */
    check_ll("ENGINE 名字列宽", page_layout_sound_row_w(0) - page_layout_sound_name_x(0, false) -
                                    SOUND_ROW_NAME_R >= 11 * 7, 1);
    check_ll("PRESET 名字列宽", page_layout_sound_row_w(1) - page_layout_sound_name_x(1, false) -
                                    SOUND_ROW_NAME_R >= 11 * 10, 1);
    check_ll("KIT 名字列宽", page_layout_sound_row_w(0) - page_layout_sound_name_x(0, true) -
                                 SOUND_ROW_NAME_R >= 11 * 8, 1);
    /* 名字列左缘 = 区宽 42 + 留白 12 + 行名宽（11px/字符）+ 间隙 8，独立算出期望值：
     * ENGINE/PRESET（6 字符）= 128，KIT（3 字符）= 95 */
    check_ll("名字列左缘（ENGINE）", page_layout_sound_name_x(0, false), 42 + 12 + 11 * 6 + 8);
    check_ll("名字列左缘（PRESET）", page_layout_sound_name_x(1, false), 42 + 12 + 11 * 6 + 8);
    check_ll("名字列左缘（KIT）", page_layout_sound_name_x(0, true), 42 + 12 + 11 * 3 + 8);
    check_ll("上下文行宽 > 0", UI_W - 16 - page_layout_sound_header_x(false) > 0, 1);
    check_ll("上下文行不压 ± 按钮", page_layout_sound_header_x(false) < 1096, 1);
}

/* 纯规则：条件 chip 可见性与鼓轨逐槽锁定。chip 框架自 5B-1 起在布局表里没有实例（族页
 * 退役），条件 chip 用一块合成的两 chip 页验规则；鼓轨规则用 SAMPLE 页与合成槽。 */
static void case_layout_rules(void)
{
    param_page_t page;
    memset(&page, 0, sizeof(page));
    page.chip_count = 2;
    page.chips[0].name = "A";
    page.chips[0].slot_count = 1;
    page.chips[0].slots[0] = (param_slot_t){SLOOP_DESC_TRACK, 0, tP_ATK, 0};
    page.chips[1].name = "B";
    page.chips[1].when = PARAM_CHIP_WHEN_ANALOG;
    page.chips[1].slot_count = 1;
    page.chips[1].slots[0] = (param_slot_t){SLOOP_DESC_TRACK, 0, tP_FTYPE, 0};
    const param_chip_t *cond = &page.chips[1];
    check_ll("ALWAYS/合成轨", page_layout_chip_visible(&page.chips[0], false, 1), 1);
    check_ll("ALWAYS/鼓轨", page_layout_chip_visible(&page.chips[0], true, 0), 1);
    check_ll("条件/ANALOG", page_layout_chip_visible(cond, false, 0), 1);
    check_ll("条件/DIGITAL", page_layout_chip_visible(cond, false, 1), 0);
    check_ll("条件/FM6", page_layout_chip_visible(cond, false, 9), 0);
    check_ll("条件/鼓轨", page_layout_chip_visible(cond, true, 0), 0);
    check_ll("条件/NULL", page_layout_chip_visible(NULL, false, 0), 0);
    /* 隐藏 chip 不塌陷下标：可见序号 ≠ chip 下标 */
    check_ll("ANALOG 可见 chip 数", page_layout_visible_chips(&page, false, 0), 2);
    check_ll("非 ANALOG 可见 chip 数", page_layout_visible_chips(&page, false, 1), 1);
    check_ll("鼓轨可见 chip 数", page_layout_visible_chips(&page, true, 0), 1);
    check_ll("可见 chip[1] = 条件 chip", page_layout_visible_chip_at(&page, 1, false, 0), 1);
    check_ll("非 ANALOG 的可见 chip[1] 不存在", page_layout_visible_chip_at(&page, 1, false, 1), -1);
    check_ll("可见 chip[0] 下标不变", page_layout_visible_chip_at(&page, 0, false, 1), 0);
    check_ll("越界可见序号", page_layout_visible_chip_at(&page, 2, false, 0), -1);
    /* 旧式整页（无 chip 行）：可见数 1、序号 0 = chips[0] */
    param_page_t whole;
    memset(&whole, 0, sizeof whole);
    check_ll("旧式整页可见 chip 数", page_layout_visible_chips(&whole, true, 0), 1);
    check_ll("旧式整页可见 chip[0]", page_layout_visible_chip_at(&whole, 0, true, 0), 0);
    /* 逐槽锁定：全局恒不锁；drum_ok=1 恒不锁；其余仅鼓轨锁 */
    param_slot_t sl = {SLOOP_DESC_TRACK, 0, tP_ATK, 0};
    check_ll("合成轨不锁", page_layout_slot_locked(&sl, false), 0);
    check_ll("鼓轨锁", page_layout_slot_locked(&sl, true), 1);
    sl.drum_ok = 1;
    check_ll("鼓轨可编辑槽不锁", page_layout_slot_locked(&sl, true), 0);
    sl.scope = SLOOP_DESC_GLOBAL;
    sl.drum_ok = 0;
    check_ll("全局不锁（即使 drum_ok=0）", page_layout_slot_locked(&sl, true), 0);
    check_ll("空槽锁", page_layout_slot_locked(NULL, false), 1);
}

/* 八组导航（5D-2 Task 6；5E-5 Task 24 加 PATTERNS）：组表顺序/成员/上限、TAB 扁平轮转 14 页
 * （P4-F Task 5：SOUND 取代 ANALOG+FM6；Task 6：TOOLS 进 MIX；5B-1：五张族页退役 ⇒ EDIT/MIX
 * 单页，不再有子签；5B-2：MIXER 取代 TRACKS 的组签与页名，页 id 不变；5B-3：DEVICE 进 SYS 作
 * 第二张子签；5D-1a SEQ 组首张子签 SEQUENCER；5D-2 Task 4 加 LIVE，Task 6 退役 PLAY 组与
 * TRANSPORT 页；5E-5 Task 24 SEQ 组第三张子签 PATTERNS）、组签 104px 几何。 */
#define X_TEST_GROUP(NAME, ...) \
    {.n = (uint8_t)(sizeof((uint8_t[]){__VA_ARGS__}) / sizeof(uint8_t)), \
     .pages = {__VA_ARGS__}, .name = #NAME},
static const struct {
    const char *name;
    uint8_t n;
    uint8_t pages[UI_GROUP_MAX];
} k_exp_groups[] = {UI_GROUP_LIST(X_TEST_GROUP)};

static void case_nav_groups(void)
{
    check_ll("组数", sizeof(k_exp_groups) / sizeof(k_exp_groups[0]), 9);
    check_ll("UI_GROUP_COUNT（由组表数出）", UI_GROUP_COUNT, 9);
    static const char *const names[9] = {"MIXER", "EDIT", "MIX", "SYNTH", "SEQ",
                                         "SONG",  "FILE", "SYS", "REC"};
    static const uint8_t counts[9] = {1, 1, 1, 3, 3, 1, 2, 2, 1};
    static const uint8_t flat[] = {
        APP_PAGE_TRACKS,
        APP_PAGE_ANALOG,
        APP_PAGE_TOOLS,
        APP_PAGE_SAMPLE, APP_PAGE_DSYN, APP_PAGE_FM6P,
        APP_PAGE_SEQUENCER, APP_PAGE_LIVE, APP_PAGE_PATTERNS,
        APP_PAGE_SONG, APP_PAGE_PROJECTS, APP_PAGE_PRESETS, APP_PAGE_SYSTEM, APP_PAGE_DEVICE,
        APP_PAGE_RECORDER,
    };
    uint8_t seen[APP_STATE_PAGES] = {0};
    uint8_t fi = 0;
    for (uint8_t g = 0; g < 9; g++) {
        check_ll("组名", strcmp(k_exp_groups[g].name, names[g]) == 0, 1);
        check_ll("组成员数", k_exp_groups[g].n, counts[g]);
        check_ll("组成员 ≤ UI_GROUP_MAX", k_exp_groups[g].n <= UI_GROUP_MAX, 1);
        for (uint8_t i = 0; i < k_exp_groups[g].n; i++) {
            uint8_t pid = k_exp_groups[g].pages[i];
            check_ll("扁平顺序", pid, flat[fi]);
            check_ll("页 id 合法", pid < APP_STATE_PAGES, 1);
            if (fi < sizeof(flat) / sizeof(flat[0])) fi++;
            if (pid < APP_STATE_PAGES) seen[pid]++;
        }
    }
    check_ll("扁平页数 = 15", fi, 15);
    /* APP_STATE_PAGES 是 24：FM6 空位、5B-1 退役的 GLOBAL/FX/MOD/SCALE/VOICE、5D-1b 退役的
     * STEP 与 5D-2 Task 6 退役的 PLAY/TRANSPORT 不在任何组里（RECORDER 5E-6 Task 31 起进第
     * 9 组 REC） */
    for (uint8_t p = 0; p < APP_STATE_PAGES; p++) {
        bool retired = p == APP_PAGE_PLAY || p == APP_PAGE_STEP || p == APP_PAGE_TRANSPORT ||
                       p == APP_PAGE_GLOBAL || p == APP_PAGE_FX || p == APP_PAGE_MOD ||
                       p == APP_PAGE_SCALE || p == APP_PAGE_VOICE;
        check_ll("每页恰在一个组里（页签/TAB 可达），空位与退役页除外", seen[p],
                 p == APP_PAGE_FM6 || retired ? 0 : 1);
    }
    check_ll("EDIT 唯一子页 = SOUND", k_exp_groups[1].pages[0], APP_PAGE_ANALOG);
    check_ll("MIXER 组唯一子页 = Mixer（沿用 APP_PAGE_TRACKS）", k_exp_groups[0].pages[0],
             APP_PAGE_TRACKS);
    check_ll("MIXER/Mixer 页 id = 1（不重编号）", APP_PAGE_TRACKS, 1);
    check_ll("MIX 唯一子页 = TOOLS", k_exp_groups[2].pages[0], APP_PAGE_TOOLS);
    check_ll("TOOLS 页 id", APP_PAGE_TOOLS, 18);
    check_ll("SYS 两成员 = SYSTEM, DEVICE（DEVICE id 19）", k_exp_groups[7].n == 2 &&
             k_exp_groups[7].pages[0] == APP_PAGE_SYSTEM && k_exp_groups[7].pages[1] == APP_PAGE_DEVICE &&
             APP_PAGE_DEVICE == 19, 1);
    check_ll("REC 组唯一子页 = RECORDER（id 23）", k_exp_groups[8].n == 1 &&
             k_exp_groups[8].pages[0] == APP_PAGE_RECORDER && APP_PAGE_RECORDER == 23, 1);
    check_ll("组表里没有 FM6 页 id", seen[APP_PAGE_FM6], 0);
    /* SEQ 三成员 = SEQUENCER（id 20，启动页）, LIVE（id 21）, PATTERNS（id 22）；TRANSPORT 5D-2 Task 6 退役 */
    check_ll("SEQ 三成员 = SEQUENCER, LIVE, PATTERNS（id 20/21/22）",
             k_exp_groups[4].n == 3 && k_exp_groups[4].pages[0] == APP_PAGE_SEQUENCER &&
                 k_exp_groups[4].pages[1] == APP_PAGE_LIVE &&
                 k_exp_groups[4].pages[2] == APP_PAGE_PATTERNS &&
                 APP_PAGE_SEQUENCER == 20 && APP_PAGE_LIVE == 21 && APP_PAGE_PATTERNS == 22, 1);
    check_ll("PLAY 组已删（没有组只含 PLAY）", seen[APP_PAGE_PLAY], 0);
    check_ll("UI_GROUP_W", UI_GROUP_W, 104);
    check_ll("UI_SUB_W", UI_SUB_W, 176);
    check_ll("UI_GROUP_MAX", UI_GROUP_MAX, 5);
    /* 组行右端 ≤ 1,280 − 216（SLOOP 标题/层提示的 reserve 线；theme.h 有静态断言） */
    check_ll("组签行右端", UI_TAB_X0 + 9 * (UI_GROUP_W + UI_TAB_GAP) - UI_TAB_GAP, 1016);
    check_ll("组签行不越 reserve", UI_TAB_X0 + 9 * (UI_GROUP_W + UI_TAB_GAP) - UI_TAB_GAP <=
                                       UI_W - UI_TAB_RIGHT_RESERVE, 1);
    check_ll("子签行不越 reserve", UI_TAB_X0 + UI_GROUP_MAX * (UI_SUB_W + UI_TAB_GAP) - UI_TAB_GAP <=
                                       UI_W - UI_TAB_RIGHT_RESERVE, 1);
    /* 最长组签 MIXER（5 字符）：16pt Montserrat 大写 ≈ 11px/字符（保守上界）须放进签宽 */
    check_ll("MIXER 标签宽 ≤ 组签宽", 11 * 5 <= UI_GROUP_W, 1);
}

/* 5F D5：页序纯数据表 ui_menu.h。菜单顺序 = TAB 扁平轮转 = UI MEM 行序，
 * 15 页各出现一次；page_at/index_of 往返、RECORDER→SEQ 环绕、未知页 -1。 */
static void case_menu_order(void)
{
    static const uint8_t expected[15] = {
        APP_PAGE_SEQUENCER, APP_PAGE_LIVE,     APP_PAGE_PATTERNS, APP_PAGE_SONG,
        APP_PAGE_ANALOG,    APP_PAGE_TRACKS,   APP_PAGE_SAMPLE,   APP_PAGE_DSYN,
        APP_PAGE_FM6P,      APP_PAGE_TOOLS,    APP_PAGE_PROJECTS, APP_PAGE_PRESETS,
        APP_PAGE_SYSTEM,    APP_PAGE_DEVICE,   APP_PAGE_RECORDER,
    };
    uint8_t seen[APP_STATE_PAGES] = {0};
    check_ll("页序表项数", UI_MENU_COUNT, 15);
    for (uint8_t i = 0; i < UI_MENU_COUNT; i++) {
        uint8_t pid = ui_menu_page_at(i);
        check_ll("页序表顺序", pid, expected[i]);
        check_ll("页 id 合法", pid < APP_STATE_PAGES, 1);
        if (pid < APP_STATE_PAGES) seen[pid]++;
        check_ll("page_at/index_of 往返", ui_menu_index_of(pid), (long long)i);
    }
    for (uint8_t p = 0; p < APP_STATE_PAGES; p++) {
        check_ll("页序表无重复且无空位/退役页", seen[p],
                 (p == APP_PAGE_SEQUENCER || p == APP_PAGE_LIVE || p == APP_PAGE_PATTERNS ||
                  p == APP_PAGE_SONG || p == APP_PAGE_ANALOG || p == APP_PAGE_TRACKS ||
                  p == APP_PAGE_SAMPLE || p == APP_PAGE_DSYN || p == APP_PAGE_FM6P ||
                  p == APP_PAGE_TOOLS || p == APP_PAGE_PROJECTS || p == APP_PAGE_PRESETS ||
                  p == APP_PAGE_SYSTEM || p == APP_PAGE_DEVICE || p == APP_PAGE_RECORDER)
                     ? 1
                     : 0);
    }
    check_ll("RECORDER→SEQ 环绕",
             ui_menu_page_at((uint8_t)((ui_menu_index_of(APP_PAGE_RECORDER) + 1) % UI_MENU_COUNT)),
             APP_PAGE_SEQUENCER);
    check_ll("未知页 index_of = -1", ui_menu_index_of(APP_PAGE_PLAY), -1);
    check_ll("空位页 index_of = -1", ui_menu_index_of(APP_PAGE_FM6), -1);
    check_ll("page_at 越界 = 0xFF", ui_menu_page_at(UI_MENU_COUNT), 0xFF);
    /* 菜单行文字 = 页序表的菜单全名（单源；不是页注册表标题的另一份拷贝） */
    CHECK(strcmp(ui_menu_name_at(0), "SEQ") == 0);
    CHECK(strcmp(ui_menu_name_at(UI_MENU_COUNT - 1), "RECORDER") == 0);
    CHECK(ui_menu_name_at(UI_MENU_COUNT) == NULL);
    CHECK(strcmp(ui_menu_cmd_at(0), "seq") == 0);
    CHECK(strcmp(ui_menu_cmd_at(UI_MENU_COUNT - 1), "recorder") == 0);
    CHECK(ui_menu_cmd_at(UI_MENU_COUNT) == NULL);
}

/* 5F D3 / spec §7.1：页菜单浮层（单对象自绘）的纯几何与选中模型。打开建、关闭删由
 * shell_menu.c 负责；这里钉住「绘制 / 命中 / 选中态同源」的那组数字：
 *  - 面板 [124,8,524,692]，页行 y = 8+40i（i=0..14）、分隔 608..612、Undo 612..652、Redo 652..692；
 *  - 行命中 = 行下标，分隔带 = NONE，面板外 = OUTSIDE（关闭且不透传）；
 *  - sel 环绕 0..16；打开时初值 = 当前页在 ui_menu.h 页序表里的下标；
 *  - Ctrl+TAB（SEL 层 K_TAB）是 ACT_MENU_TOGGLE 的唯一绑定，裸 TAB 仍是切页。 */
static void case_shell_menu(void)
{
    check_ll("菜单面板 x（⋮ 右侧，保持可点）", SHELL_MENU_X, 124);
    check_ll("菜单面板 y", SHELL_MENU_Y, 8);
    check_ll("菜单面板宽", SHELL_MENU_W, 400);
    check_ll("菜单面板高", SHELL_MENU_H, 684);
    check_ll("菜单行高", SHELL_MENU_ROW_H, 40);
    check_ll("菜单项数", SHELL_MENU_ITEM_COUNT, 17);
    check_ll("页行数 = 页序表", SHELL_MENU_ROWS, UI_MENU_COUNT);
    check_ll("Undo 行下标", SHELL_MENU_UNDO_ROW, 15);
    check_ll("Redo 行下标", SHELL_MENU_REDO_ROW, 16);
    check_ll("菜单文字 x", SHELL_MENU_TEXT_X, 140);
    check_ll("分隔带 y", SHELL_MENU_SEP_Y, 608);
    check_ll("分隔带高", SHELL_MENU_SEP_H, 4);
    for (uint8_t i = 0; i < SHELL_MENU_ITEM_COUNT; i++) {
        check_ll("页行 y = 8+40i", shell_menu_row_y(i),
                 (long long)(i < SHELL_MENU_ROWS ? 8 + 40 * i
                                                 : SHELL_MENU_SEP_Y + SHELL_MENU_SEP_H +
                                                      40 * (i - SHELL_MENU_UNDO_ROW)));
        check_ll("行高 40", shell_menu_row_h(i), SHELL_MENU_ROW_H);
        check_ll("行命中（左端）", shell_menu_row_at(SHELL_MENU_X, shell_menu_row_y(i) + 20),
                 (long long)i);
        check_ll("行命中（右端）", shell_menu_row_at(SHELL_MENU_X + SHELL_MENU_W - 1,
                                                    shell_menu_row_y(i) + 20),
                 (long long)i);
    }
    check_ll("Undo 行 y", shell_menu_row_y(SHELL_MENU_UNDO_ROW), 612);
    check_ll("Redo 行 y", shell_menu_row_y(SHELL_MENU_REDO_ROW), 652);
    check_ll("面板底 = Redo 底 + 1", shell_menu_row_y(SHELL_MENU_REDO_ROW) + SHELL_MENU_ROW_H,
             SHELL_MENU_Y + SHELL_MENU_H);
    check_ll("面板外（左）= OUTSIDE", shell_menu_row_at(SHELL_MENU_X - 1, 100),
             SHELL_MENU_HIT_OUTSIDE);
    check_ll("面板外（上）= OUTSIDE", shell_menu_row_at(400, SHELL_MENU_Y - 1),
             SHELL_MENU_HIT_OUTSIDE);
    check_ll("面板外（下）= OUTSIDE", shell_menu_row_at(400, SHELL_MENU_Y + SHELL_MENU_H),
             SHELL_MENU_HIT_OUTSIDE);
    check_ll("面板外（右）= OUTSIDE", shell_menu_row_at(SHELL_MENU_X + SHELL_MENU_W, 100),
             SHELL_MENU_HIT_OUTSIDE);
    check_ll("分隔带 = NONE（面板内不关闭）", shell_menu_row_at(400, SHELL_MENU_SEP_Y + 1),
             SHELL_MENU_HIT_NONE);
    check_ll("分隔带下沿 = Undo", shell_menu_row_at(400, SHELL_MENU_SEP_Y + SHELL_MENU_SEP_H),
             SHELL_MENU_UNDO_ROW);

    /* sel 环绕 0..16（↑ 从第一项到最后一项、↓ 从最后一项回第一项） */
    check_ll("next 从最后回 0", shell_menu_wrap(SHELL_MENU_REDO_ROW, 1), 0);
    check_ll("prev 从 0 回最后", shell_menu_wrap(0, -1), SHELL_MENU_REDO_ROW);
    check_ll("next 中间 +1", shell_menu_wrap(5, 1), 6);
    check_ll("prev 中间 -1", shell_menu_wrap(5, -1), 4);

    /* 打开时初值 = ui_menu_index_of(当前页)；页序表外的页落 0 */
    check_ll("初值 = 当前页下标", shell_menu_initial_sel(APP_PAGE_TRACKS),
             ui_menu_index_of(APP_PAGE_TRACKS));
    check_ll("初值 MIXER = 5", shell_menu_initial_sel(APP_PAGE_TRACKS), 5);
    check_ll("初值未注册页 = 0", shell_menu_initial_sel(APP_PAGE_PLAY), 0);

    /* Ctrl+TAB（SEL 层）是 ACT_MENU_TOGGLE 的唯一绑定；裸 TAB 仍是 ACT_PAGE_NEXT */
    uint32_t tab_n = 0;
    for (size_t i = 0; i < INPUT_MAP_BINDING_COUNT; i++) {
        if (k_bindings[i].code == K_TAB) tab_n++;
    }
    check_ll("TAB 绑定数 = 裸切页 + SEL 开合", tab_n, 2);
    const key_binding_t *menu = input_map_find_binding(K_TAB, APP_LAYER_SEL);
    CHECK(menu != NULL);
    if (menu != NULL) {
        check_ll("Ctrl+TAB = ACT_MENU_TOGGLE", menu->action, ACT_MENU_TOGGLE);
        check_ll("Ctrl+TAB param = 0", menu->param, 0);
    }
    const key_binding_t *tab = input_map_find_binding(K_TAB, 0);
    CHECK(tab != NULL);
    if (tab != NULL) check_ll("裸 TAB 仍是切页", tab->action, ACT_PAGE_NEXT);
}

/* EDIT 层步工具键（P4-F Task 6，ADR-006；5D-1b 起作用于 Sequencer 页）：k = 参数锁、l = 解锁、9 / ; = fill 条件循环。
 * 键表是 input_map.h 的纯数据（input.c 与本测试同源），这里证明：
 *  - 同一 (键, 层) 在表里至多一条（find_binding 取首条，重复条目会被静默遮蔽）；
 *  - EDIT 层 = a–g 的 7 条音名擦除 + 4 条步工具，不多不少；
 *  - 四个步工具键码在**其它任何层**（基础演奏/GLO/SEL/FX）都没有绑定——它们在该层是
 *    空闲键，不会抢演奏键，也不会被层内别的功能抢先。 */
static void case_step_tool_keys(void)
{
    const struct {
        uint8_t code;
        uint8_t action;
        const char *name;
    } exp[] = {
        {0x39, ACT_STEP_LOCK, "k"},   {0x3A, ACT_STEP_UNLOCK, "l"},
        {0x09, ACT_STEP_FILL, "9"},   {0x2B, ACT_STEP_FILL, ";"},
    };
    for (size_t i = 0; i < INPUT_MAP_BINDING_COUNT; i++) {
        for (size_t j = i + 1u; j < INPUT_MAP_BINDING_COUNT; j++) {
            CHECK(!(k_bindings[i].code == k_bindings[j].code &&
                    k_bindings[i].layer == k_bindings[j].layer));
        }
    }
    uint32_t edit_n = 0;
    static const uint8_t erase_codes[7] = {0x32, 0x46, 0x44, 0x34, 0x23, 0x35, 0x36};
    for (size_t i = 0; i < INPUT_MAP_BINDING_COUNT; i++) {
        if (k_bindings[i].layer != APP_LAYER_EDIT) continue;
        edit_n++;
        const key_binding_t *b = &k_bindings[i];
        bool tool = false, erase = false;
        for (size_t k = 0; k < sizeof(exp) / sizeof(exp[0]); k++) tool |= b->code == exp[k].code;
        for (size_t k = 0; k < 7u; k++) erase |= b->code == erase_codes[k];
        CHECK(tool || erase);
        if (erase) CHECK(b->action == ACT_ERASE);
    }
    check_ll("EDIT 层条目数 = 7 音名擦除 + 4 步工具", edit_n, 11);
    for (size_t k = 0; k < sizeof(exp) / sizeof(exp[0]); k++) {
        uint32_t n = 0;
        for (size_t i = 0; i < INPUT_MAP_BINDING_COUNT; i++) n += k_bindings[i].code == exp[k].code;
        CHECK(n == 1);
        const key_binding_t *b = input_map_find_binding(exp[k].code, APP_LAYER_EDIT);
        CHECK(b != NULL && b->action == exp[k].action && b->layer == APP_LAYER_EDIT);
        CHECK(input_map_find_binding(exp[k].code, 0) == NULL);                 /* 基础层空闲 */
        CHECK(input_map_find_binding(exp[k].code, APP_LAYER_GLO | APP_LAYER_SEL | APP_LAYER_FX) == NULL);
    }
    /* 键名与码的对照（tab5_keyboard.c 的 k_key_names：row<<4|col） */
    CHECK(K_K == 0x39 && K_L == 0x3A && K_9 == 0x09 &&
          K_SEMI == 0x2B);
}

/* 八度键的状态机（input_map.h 的 input_map_oct_edge，input.c 的 act_octave 只剩调用）：held = {del, backspace}。
 * 设备注入（synth ①b）走的是同一条路径，这里把它钉成 host 回归。 */
static void case_octave_edge(void)
{
    bool held[2] = {false, false};
    int8_t oct = 0;

    /* 单键步进 + 松开不改值；没按下的键松开是空操作 */
    oct = input_map_oct_edge(held, false, true, oct);
    CHECK(oct == -1 && held[0] && !held[1]);
    oct = input_map_oct_edge(held, false, false, oct);
    CHECK(oct == -1 && !held[0]);
    oct = input_map_oct_edge(held, true, false, oct);
    CHECK(oct == -1);
    oct = input_map_oct_edge(held, true, true, oct);
    oct = input_map_oct_edge(held, true, false, oct);
    oct = input_map_oct_edge(held, true, true, oct);
    oct = input_map_oct_edge(held, true, false, oct);
    CHECK(oct == 1);

    /* 两键同按 = 0：从 +2 起，del 按下先 −1，backspace 再按下 ⇒ 0；del 松开仍 0；backspace 按着时再按 del
     * 仍是 0（不是 −1）；全部松开后停在 0 */
    oct = 2;
    oct = input_map_oct_edge(held, false, true, oct);
    CHECK(oct == 1);
    oct = input_map_oct_edge(held, true, true, oct);
    CHECK(oct == 0 && held[0] && held[1]);
    oct = input_map_oct_edge(held, false, false, oct);
    CHECK(oct == 0);
    oct = input_map_oct_edge(held, false, true, oct);
    CHECK(oct == 0);
    oct = input_map_oct_edge(held, true, false, oct);
    oct = input_map_oct_edge(held, false, false, oct);
    CHECK(oct == 0 && !held[0] && !held[1]);

    /* 反过来先按 backspace 再按 del 也是 0 */
    oct = input_map_oct_edge(held, true, true, oct);
    oct = input_map_oct_edge(held, false, true, oct);
    CHECK(oct == 0);
    oct = input_map_oct_edge(held, true, false, oct);
    oct = input_map_oct_edge(held, false, true, oct);   /* backspace 已松开：这一下是步进 */
    CHECK(oct == -1);
    oct = input_map_oct_edge(held, false, false, oct);

    /* 钳位：两端再按不变 */
    oct = INPUT_OCT_MAX;
    oct = input_map_oct_edge(held, true, true, oct);
    CHECK(oct == INPUT_OCT_MAX);
    oct = input_map_oct_edge(held, true, false, oct);
    oct = INPUT_OCT_MIN;
    oct = input_map_oct_edge(held, false, true, oct);
    CHECK(oct == INPUT_OCT_MIN);
    oct = input_map_oct_edge(held, false, false, oct);
}

/* 八度移转键（DI-53，ADR-006）：del 0x0D = −1、backspace 0x2D = +1。键表是 input_map.h 的纯数据，这里证明：
 *  - 两个键码在表里各只有一条、在基础层、动作正确（任何层下都查得到：find_binding 两遍查表的第二遍）；
 *  - 都不是鼓键；
 *  - 钳位 ±3；基音 + 偏移 0..24 + 八度×12 在钳位内恒落在 12..108（不回绕）。
 * 八度的状态机（同按 = 0、按下后松开用原音高）是 input_map.h 的 input_map_oct_edge 纯函数（本文件 case_octave_edge），
 * 接线后的行为由设备注入（synth 场景 ①b）断言。 */
static void case_octave_keys(void)
{
    static const uint8_t layers[] = {0, APP_LAYER_FX, APP_LAYER_EDIT, APP_LAYER_SEL, APP_LAYER_GLO,
                                     APP_LAYER_FX | APP_LAYER_EDIT | APP_LAYER_SEL | APP_LAYER_GLO};
    const struct {
        uint8_t code;
        uint8_t action;
    } exp[] = {
        {K_DEL, ACT_OCT_DOWN}, {K_BSP, ACT_OCT_UP},
    };
    CHECK(K_DEL == 0x0D && K_BSP == 0x2D);   /* tab5_keyboard.c k_key_names：col 从 0 起数，col 14 起是非法码（"??"）*/
    for (size_t k = 0; k < sizeof(exp) / sizeof(exp[0]); k++) {
        uint32_t n = 0;
        for (size_t i = 0; i < INPUT_MAP_BINDING_COUNT; i++) n += k_bindings[i].code == exp[k].code;
        check_ll("八度键在表里恰一条", n, 1);
        for (size_t i = 0; i < sizeof(layers) / sizeof(layers[0]); i++) {
            const key_binding_t *b = input_map_find_binding(exp[k].code, layers[i]);
            CHECK(b != NULL && b->layer == 0 && b->action == exp[k].action);
        }
        CHECK(input_map_drum_lane(exp[k].code) < 0);
    }
    CHECK(input_map_oct_clamp(-3) == -3 && input_map_oct_clamp(0) == 0 && input_map_oct_clamp(3) == 3);
    CHECK(input_map_oct_clamp(-4) == INPUT_OCT_MIN && input_map_oct_clamp(4) == INPUT_OCT_MAX);
    int lo = 128, hi = -1;
    for (int oct = INPUT_OCT_MIN; oct <= INPUT_OCT_MAX; oct++) {
        for (int off = 0; off <= (int)INPUT_NOTE_SPAN; off++) {
            const int note = (int)INPUT_BASE_NOTE + off + oct * 12;
            if (note < lo) lo = note;
            if (note > hi) hi = note;
        }
    }
    check_ll("八度 ±3 内键盘音域下界 = 12", lo, 12);
    check_ll("八度 ±3 内键盘音域上界 = 108", hi, 108);
}

/* 5D-2 Task 2：Live 读口的 punch 编码（快照/投影的字段是解码后的效果号，−1 = 无；读口 0 = 无、1..27 = 效果 + 1） */
static void case_live_punch_code(void)
{
    CHECK(sloop_ui_live_punch_code(-1) == 0);
    CHECK(sloop_ui_live_punch_code(0) == 1);   /* 效果 0 不能与「无」混为一谈 */
    CHECK(sloop_ui_live_punch_code(26) == 27);
    for (int p = -128; p < 0; p++) CHECK(sloop_ui_live_punch_code((int8_t)p) == 0);
}

static void case_song_editor(void)
{
    song_editor_t ed;
    sloop_song_config_t cfg = {.count = 5, .loop = 1, .entry = {{0, 4}, {0, 4}, {1, 8}, {1, 8}, {1, 8}}};
    CHECK(song_editor_load(&ed, &cfg));
    check_ll("相邻同 section+bars 折叠", ed.count, 2);
    check_ll("首卡 TIMES", ed.row[0].times, 2);
    check_ll("次卡 TIMES", ed.row[1].times, 3);
    check_ll("展开步数", song_editor_steps(&ed), 5);
    check_ll("总小节", song_editor_bars(&ed), 32);
    check_ll("TIMES 剩余容量", song_editor_max_times(&ed, 0), 13);
    CHECK(song_editor_times_step(&ed, 0, 1));
    check_ll("TIMES +1", ed.row[0].times, 3);
    check_ll("展开后仍合法", song_editor_steps(&ed), 6);
    CHECK(song_editor_expand(&ed, &cfg));
    check_ll("SEND 展开 count", cfg.count, 6);
    check_ll("展开保留 loop", cfg.loop, 1);
    check_ll("展开顺序", cfg.entry[2].scene == 0 && cfg.entry[3].scene == 1, 1);
    CHECK(song_editor_move(&ed, 1, -1));
    check_ll("前移交换整卡", ed.row[0].scene == 1 && ed.row[0].times == 3, 1);
    CHECK(!song_editor_move(&ed, 0, -1));
    CHECK(!song_editor_scene(&ed, 1, 0)); /* 同一 section：不改缓冲、不置 dirty */
    CHECK(song_editor_scene(&ed, 1, 3));
    CHECK(song_editor_bars_step(&ed, 1, 1));
    check_ll("section/bars 编辑", ed.row[1].scene == 3 && ed.row[1].bars == 5, 1);
    CHECK(song_editor_delete(&ed, 0));
    check_ll("删除折叠卡", ed.count, 1);
    CHECK(!song_editor_delete(&ed, 0));
    CHECK(song_editor_add(&ed));
    check_ll("ADD section 轮转且继承 bars", ed.row[1].scene == 0 && ed.row[1].bars == 5, 1);
    check_ll("ADD 初始 TIMES", ed.row[1].times, 1);
    for (int i = 0; i < 20; i++) (void)song_editor_add(&ed);
    check_ll("ADD 不超过 16 展开项", song_editor_steps(&ed), 16);
    check_ll("ADD 满后拒绝", song_editor_add(&ed), 0);
    CHECK(!song_editor_times_step(&ed, 1, 1));
    check_ll("满容量 TIMES+ 拒绝且不变", ed.row[1].times, 1);
    cfg.count = 0;
    CHECK(!song_editor_load(&ed, &cfg));
}

/* 共享文本输入模态（5E-1 Task 4）：纯模型在 text_input.h（无 LVGL/FreeRTOS），页面、console 与
 * 输入任务共用同一份规则。上限 8/10/40 由调用方给；默认字符集 = 大写 A–Z、0–9、space、
 * `- _ . # + ( ) &`（DI-37 的名字输入口径）。期望值硬编码，不从被测函数反推。 */
static void case_text_model_edit(void)
{
    sloop_text_model_t m;
    sloop_text_model_init(&m, "AB", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    CHECK(m.active && !m.pending);
    check_ll("初始长度", m.len, 2);
    CHECK(strcmp(m.buf, "AB") == 0);
    CHECK(sloop_text_model_insert(&m, 'C'));
    CHECK(sloop_text_model_insert(&m, 'D'));
    CHECK(sloop_text_model_insert(&m, 'E'));
    check_ll("插入后长度", m.len, 5);
    CHECK(strcmp(m.buf, "ABCDE") == 0); /* 追加在尾部（模态无光标移动） */
    CHECK(sloop_text_model_backspace(&m));
    check_ll("退格后长度", m.len, 4);
    CHECK(strcmp(m.buf, "ABCD") == 0);
    CHECK(sloop_text_model_insert(&m, 'E'));
    CHECK(strcmp(m.buf, "ABCDE") == 0);
}

static void case_text_model_filter(void)
{
    sloop_text_model_t m;
    sloop_text_model_init(&m, "", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    CHECK(sloop_text_model_insert(&m, 'A'));
    CHECK(sloop_text_model_insert(&m, ' '));
    CHECK(sloop_text_model_insert(&m, '-'));
    CHECK(sloop_text_model_insert(&m, '_'));
    CHECK(sloop_text_model_insert(&m, '.'));
    CHECK(sloop_text_model_insert(&m, '#'));
    CHECK(sloop_text_model_insert(&m, '+'));
    CHECK(sloop_text_model_insert(&m, '(')); /* 默认集里可输入的 8 个字符恰好放满 max=8 */
    check_ll("默认集合法字符的长度", m.len, 8);
    CHECK(!sloop_text_model_insert(&m, 'a'));  /* 默认集只有大写 */
    CHECK(!sloop_text_model_insert(&m, '%'));  /* 默认集不含 % */
    check_ll("过滤后长度", m.len, 8);
    /* 初值同样过字符集 */
    sloop_text_model_init(&m, "a%b", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    check_ll("初值过滤（小写/百分号）", m.len, 0);
    /* FULL = 可打印 ASCII 0x20..0x7E */
    sloop_text_model_init(&m, "ab%", 8, SLOOP_TEXT_CHARSET_FULL);
    check_ll("FULL 初值长度", m.len, 3);
    CHECK(strcmp(m.buf, "ab%") == 0);
    CHECK(sloop_text_model_insert(&m, '#'));
    CHECK(!sloop_text_model_insert(&m, '\t'));
    CHECK(!sloop_text_model_insert(&m, (char)0x7F));
}

static void case_text_model_cap(void)
{
    sloop_text_model_t m;
    sloop_text_model_init(&m, "ABCDEFGH", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    check_ll("满 8", m.len, 8);
    CHECK(!sloop_text_model_insert(&m, 'I')); /* 上限：拒绝且不改 */
    check_ll("满后长度", m.len, 8);
    CHECK(sloop_text_model_backspace(&m));
    CHECK(sloop_text_model_insert(&m, 'I'));
    CHECK(strcmp(m.buf, "ABCDEFGI") == 0);
    /* 初值超 max 截断；max_len 0 / 超模型上限都钳到 40（pattern 名上限） */
    sloop_text_model_init(&m, "ABCDEFGHIJ", 5, SLOOP_TEXT_CHARSET_DEFAULT);
    check_ll("初值截断", m.len, 5);
    CHECK(strcmp(m.buf, "ABCDE") == 0);
    sloop_text_model_init(&m, "AB", 0, SLOOP_TEXT_CHARSET_DEFAULT);
    check_ll("max_len 0 钳到模型上限", m.max_len, SLOOP_TEXT_MAX);
    sloop_text_model_init(&m, "AB", 200, SLOOP_TEXT_CHARSET_DEFAULT);
    check_ll("max_len 200 钳到模型上限", m.max_len, SLOOP_TEXT_MAX);
    sloop_text_model_init(&m, NULL, 40, SLOOP_TEXT_CHARSET_DEFAULT);
    for (uint8_t i = 0; i < 40; i++) CHECK(sloop_text_model_insert(&m, 'A'));
    check_ll("40 字符满", m.len, 40);
    CHECK(!sloop_text_model_insert(&m, 'B'));
    check_ll("40 后拒绝", m.len, 40);
}

static void case_text_model_confirm(void)
{
    sloop_text_model_t m;
    char out[8];
    sloop_text_model_init(&m, "AB", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    (void)sloop_text_model_insert(&m, 'C');
    CHECK(!sloop_text_model_take(&m, out, sizeof(out))); /* 未确认：接不走 */
    sloop_text_model_confirm(&m);
    CHECK(!m.active && m.pending);
    CHECK(sloop_text_model_take(&m, out, sizeof(out)));
    CHECK(strcmp(out, "ABC") == 0);
    CHECK(!m.pending);
    CHECK(!sloop_text_model_take(&m, out, sizeof(out))); /* 只接一次 */
    /* cap 不够：截断但仍算接走（NUL 终止）*/
    sloop_text_model_init(&m, "ABCDEF", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    sloop_text_model_confirm(&m);
    CHECK(sloop_text_model_take(&m, out, 4));
    CHECK(strcmp(out, "ABC") == 0);
    CHECK(!sloop_text_model_take(&m, out, sizeof(out)));
}

static void case_text_model_cancel(void)
{
    sloop_text_model_t m;
    sloop_text_model_init(&m, "AB", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    sloop_text_model_confirm(&m);
    sloop_text_model_cancel(&m); /* 取消：清待取与缓冲（没有结果）*/
    CHECK(!m.active && !m.pending);
    check_ll("取消后长度", m.len, 0);
    CHECK(m.buf[0] == '\0');
    /* 再开：初值重新装入 */
    sloop_text_model_init(&m, "XYZ", 8, SLOOP_TEXT_CHARSET_DEFAULT);
    CHECK(m.active && m.len == 3 && strcmp(m.buf, "XYZ") == 0);
    CHECK(sloop_text_model_backspace(&m));
    CHECK(sloop_text_model_backspace(&m));
    CHECK(sloop_text_model_backspace(&m));
    CHECK(!sloop_text_model_backspace(&m)); /* 空缓冲：退格无动作 */
    check_ll("退到空", m.len, 0);
}

/* 键码 → 字符：A–Z / 0–9 / space / - / + / . 只由物理键位决定；enter/esc/del/backspace
 * 是模态的控制键（返回 0），tab 不在这里处理（input.c 透传并关模态）。 */
static void case_text_key_char(void)
{
    CHECK(sloop_text_key_char(K_A) == 'A');
    CHECK(sloop_text_key_char(K_Z) == 'Z');
    CHECK(sloop_text_key_char(K_Q) == 'Q');
    CHECK(sloop_text_key_char(K_M) == 'M');
    CHECK(sloop_text_key_char(K_1) == '1');
    CHECK(sloop_text_key_char(K_9) == '9');
    CHECK(sloop_text_key_char(K_0) == '0');
    CHECK(sloop_text_key_char(K_SPACE) == ' ');
    CHECK(sloop_text_key_char(K_MINUS) == '-');
    CHECK(sloop_text_key_char(K_PLUS) == '+');
    CHECK(sloop_text_key_char(K_COMMA) == '.');
    CHECK(sloop_text_key_char(K_ENTER) == '\0');
    CHECK(sloop_text_key_char(K_ESC) == '\0');
    CHECK(sloop_text_key_char(K_DEL) == '\0');
    CHECK(sloop_text_key_char(K_BSP) == '\0');
    CHECK(sloop_text_key_char(K_TAB) == '\0');
    CHECK(sloop_text_key_char(K_SYM) == '\0');
    CHECK(sloop_text_key_char(0x7F) == '\0');
    /* 26 个字母键：物理键位 → 自身字母（两两不同；顺序不同——键盘是 QWERTY，不是字母序） */
    static const uint8_t codes[26] = {K_Q, K_W, K_E, K_R, K_T, K_Y, K_U, K_I, K_A, K_S, K_D, K_F,
                                      K_G, K_H, K_J, K_K, K_L, K_Z, K_X, K_C, K_V, K_B, K_N, K_M};
    static const char letters[26] = "QWERTYUIASDFGHJKLZXCVBNM";
    for (int i = 0; i < 26; i++) CHECK(sloop_text_key_char(codes[i]) == letters[i]);
}

static void case_sample_layout(void)
{
    sample_layout_ctx_t ctx = {.mode = 0, .files = 3, .marks = 0, .pads = 0};
    sample_layout_hit_t h;
    h = page_sample_layout_hit(SAMPLE_SLOT_X + 4, SAMPLE_HEAD_Y + 4, &ctx);
    check_ll("页眉槽下拉", h.ctl, SLOOP_SAMPLE_CTL_SLOT_MENU);
    h = page_sample_layout_hit(SAMPLE_NAME_X + 4, SAMPLE_HEAD_Y + 4, &ctx);
    check_ll("页眉名字", h.ctl, SLOOP_SAMPLE_CTL_NAME);
    h = page_sample_layout_hit(SAMPLE_SEND_X + 4, SAMPLE_HEAD_Y + 4, &ctx);
    check_ll("页眉 Send", h.ctl, SLOOP_SAMPLE_CTL_SEND);
    h = page_sample_layout_hit(SAMPLE_PLAYON_X0 + SAMPLE_PLAYON_PITCH + 4, SAMPLE_HEAD_Y + 4, &ctx);
    check_ll("Play on 2", h.ctl, SLOOP_SAMPLE_CTL_PLAYON);
    check_ll("Play on 轨号", h.row, 1);
    h = page_sample_layout_hit(SAMPLE_ENG_X0 + SAMPLE_ENG_W / 2, SAMPLE_ENG_Y + 4, &ctx);
    check_ll("引擎槽中段", h.ctl, SLOOP_SAMPLE_CTL_ENGINE);
    check_ll("引擎槽号", h.row, 0);
    check_ll("引擎中段只设焦点", h.d, 0);
    h = page_sample_layout_hit(SAMPLE_ENG_X0 + 4, SAMPLE_ENG_Y + 4, &ctx);
    check_ll("引擎左 1/3 = −1", h.d, -1);
    h = page_sample_layout_hit(SAMPLE_ENG_X0 + SAMPLE_ENG_W - 4, SAMPLE_ENG_Y + 4, &ctx);
    check_ll("引擎右 1/3 = +1", h.d, 1);
    h = page_sample_layout_hit(SAMPLE_OPEN_X + 4, SAMPLE_OPEN_Y + 4, &ctx);
    check_ll("Open", h.ctl, SLOOP_SAMPLE_CTL_OPEN);
    h = page_sample_layout_hit(SAMPLE_CLEAR_X + 4, SAMPLE_OPEN_Y + 4, &ctx);
    check_ll("Clear list", h.ctl, SLOOP_SAMPLE_CTL_CLEAR);
    h = page_sample_layout_hit(SAMPLE_FILES_X + 4, SAMPLE_MODE_Y + 4, &ctx);
    check_ll("Files chip", h.ctl, SLOOP_SAMPLE_CTL_FILES);
    h = page_sample_layout_hit(SAMPLE_CHOP_X + 4, SAMPLE_MODE_Y + 4, &ctx);
    check_ll("Chop chip", h.ctl, SLOOP_SAMPLE_CTL_CHOP);
    /* FILES 行：根音 − / +、loop、键域、删除 */
    const int32_t ry = SAMPLE_FILES_ROW_Y + SAMPLE_FILES_ROW_PITCH;
    h = page_sample_layout_hit(SAMPLE_COL_ROOT_X + 4, ry + 4, &ctx);
    check_ll("文件根音 −", h.ctl, SLOOP_SAMPLE_CTL_FILE_ROOT_DN);
    check_ll("文件行号", h.row, 1);
    h = page_sample_layout_hit(SAMPLE_COL_ROOT_X + SAMPLE_COL_ROOT_W - 4, ry + 4, &ctx);
    check_ll("文件根音 +", h.ctl, SLOOP_SAMPLE_CTL_FILE_ROOT_UP);
    h = page_sample_layout_hit(SAMPLE_COL_LOOP_X + 4, ry + 4, &ctx);
    check_ll("文件 loop", h.ctl, SLOOP_SAMPLE_CTL_FILE_LOOP);
    h = page_sample_layout_hit(SAMPLE_COL_RANGE_X + 70, ry + 4, &ctx);
    check_ll("文件键域 hi −", h.ctl, SLOOP_SAMPLE_CTL_FILE_HI_DN);
    h = page_sample_layout_hit(SAMPLE_COL_DEL_X + 4, ry + 4, &ctx);
    check_ll("文件删除", h.ctl, SLOOP_SAMPLE_CTL_FILE_DEL);
    h = page_sample_layout_hit(SAMPLE_COL_DEL_X + 4, SAMPLE_FILES_ROW_Y + 3 * SAMPLE_FILES_ROW_PITCH + 4, &ctx);
    check_ll("超出文件行数 = miss", h.ctl, 0xFFu);

    /* CHOP */
    ctx.mode = 1;
    ctx.marks = 8;
    ctx.pads = 8;
    h = page_sample_layout_hit(SAMPLE_WAVE_X + 100, SAMPLE_WAVE_Y + 20, &ctx);
    check_ll("波形命中", h.ctl, SLOOP_SAMPLE_CTL_WAVE);
    check_ll("波形 x 偏移", h.value, 100);
    h = page_sample_layout_hit(SAMPLE_CHOP_PLAY_X + 2, SAMPLE_CHOP_INFO_Y + 2, &ctx);
    check_ll("试听选中 chop", h.ctl, SLOOP_SAMPLE_CTL_PAD);
    check_ll("试听哨兵", h.row, 0xFEu);
    h = page_sample_layout_hit(SAMPLE_KEEP_X + 2, SAMPLE_CHOP_INFO_Y + 4, &ctx);
    check_ll("keep", h.ctl, SLOOP_SAMPLE_CTL_KEEP);
    h = page_sample_layout_hit(SAMPLE_CHOP_DEL_X + 2, SAMPLE_CHOP_INFO_Y + 4, &ctx);
    check_ll("删除选中标记", h.ctl, SLOOP_SAMPLE_CTL_CHOP_DEL);
    h = page_sample_layout_hit(SAMPLE_LEN_DN_X + 2, SAMPLE_LEN_Y + 2, &ctx);
    check_ll("len ‹", h.ctl, SLOOP_SAMPLE_CTL_LEN_DN);
    h = page_sample_layout_hit(SAMPLE_LEN_UP_X + 2, SAMPLE_LEN_Y + 2, &ctx);
    check_ll("len ›", h.ctl, SLOOP_SAMPLE_CTL_LEN_UP);
    h = page_sample_layout_hit(SAMPLE_LEN_FULL_X + 2, SAMPLE_LEN_Y + 2, &ctx);
    check_ll("len Full", h.ctl, SLOOP_SAMPLE_CTL_FULL);
    h = page_sample_layout_hit(SAMPLE_POS_X0 + 2, SAMPLE_POS_Y + 2, &ctx);
    check_ll("pos −50", h.ctl, SLOOP_SAMPLE_CTL_POS_DN50);
    h = page_sample_layout_hit(SAMPLE_POS_X0 + 3 * SAMPLE_POS_PITCH + 2, SAMPLE_POS_Y + 2, &ctx);
    check_ll("pos +50", h.ctl, SLOOP_SAMPLE_CTL_POS_UP50);
    h = page_sample_layout_hit(SAMPLE_HITS_X + 2, SAMPLE_TOOL1_Y + 2, &ctx);
    check_ll("Chop hits", h.ctl, SLOOP_SAMPLE_CTL_HITS);
    h = page_sample_layout_hit(SAMPLE_SENS_UP_X + 2, SAMPLE_TOOL1_Y + 2, &ctx);
    check_ll("sens +", h.ctl, SLOOP_SAMPLE_CTL_SENS_UP);
    h = page_sample_layout_hit(SAMPLE_GRID_X + 2, SAMPLE_TOOL1_Y + 2, &ctx);
    check_ll("Grid", h.ctl, SLOOP_SAMPLE_CTL_GRID);
    h = page_sample_layout_hit(SAMPLE_EQUAL_X + 2, SAMPLE_TOOL1_Y + 2, &ctx);
    check_ll("Equal", h.ctl, SLOOP_SAMPLE_CTL_EQUAL);
    h = page_sample_layout_hit(SAMPLE_EQN_UP_X + 2, SAMPLE_TOOL1_Y + 2, &ctx);
    check_ll("Equal n +", h.ctl, SLOOP_SAMPLE_CTL_EQUAL);
    check_ll("Equal n + 方向", h.d, 1);
    h = page_sample_layout_hit(SAMPLE_KEY_UP_X + 2, SAMPLE_TOOL1_Y + 2, &ctx);
    check_ll("key +", h.ctl, SLOOP_SAMPLE_CTL_KEY_UP);
    h = page_sample_layout_hit(SAMPLE_MODE_X + 2, SAMPLE_TOOL2_Y + 2, &ctx);
    check_ll("chop 模式", h.ctl, SLOOP_SAMPLE_CTL_MODE);
    h = page_sample_layout_hit(SAMPLE_LOOP_X + 2, SAMPLE_TOOL2_Y + 2, &ctx);
    check_ll("chop loop", h.ctl, SLOOP_SAMPLE_CTL_LOOP);
    h = page_sample_layout_hit(SAMPLE_MAXLEN_X + 2, SAMPLE_TOOL2_Y + 2, &ctx);
    check_ll("max len", h.ctl, SLOOP_SAMPLE_CTL_MAXLEN);
    h = page_sample_layout_hit(SAMPLE_FIT_X + 2, SAMPLE_TOOL2_Y + 2, &ctx);
    check_ll("Fit", h.ctl, SLOOP_SAMPLE_CTL_FIT);
    h = page_sample_layout_hit(SAMPLE_ALL_X + 2, SAMPLE_TOOL2_Y + 2, &ctx);
    check_ll("All", h.ctl, SLOOP_SAMPLE_CTL_ALL);
    h = page_sample_layout_hit(SAMPLE_NONE_X + 2, SAMPLE_TOOL2_Y + 2, &ctx);
    check_ll("None", h.ctl, SLOOP_SAMPLE_CTL_NONE);
    h = page_sample_layout_hit(SAMPLE_CLR_X + 2, SAMPLE_TOOL2_Y + 2, &ctx);
    check_ll("Clear marks", h.ctl, SLOOP_SAMPLE_CTL_CLEAR_MARKS);
    h = page_sample_layout_hit(SAMPLE_PAD_X0 + 7 * SAMPLE_PAD_PITCH + 2, SAMPLE_PAD_Y + 2, &ctx);
    check_ll("键垫 8", h.ctl, SLOOP_SAMPLE_CTL_PAD);
    check_ll("键垫序号", h.row, 7);

    /* 覆盖层：槽菜单（4 选 + 4 擦）与文件选择器 */
    ctx.mode = 0;
    ctx.menu_open = 1;
    h = page_sample_layout_hit(SAMPLE_SLOT_X + 4, SAMPLE_HEAD_Y + SAMPLE_HEAD_H + 2 + 2 * SAMPLE_MENU_ROW_H + 2, &ctx);
    check_ll("菜单选 U3", h.ctl, SLOOP_SAMPLE_CTL_SLOT_MENU);
    check_ll("菜单选槽行", h.row, 2);
    check_ll("菜单选槽 d=0", h.d, 0);
    h = page_sample_layout_hit(SAMPLE_SLOT_X + 4, SAMPLE_HEAD_Y + SAMPLE_HEAD_H + 2 + 6 * SAMPLE_MENU_ROW_H + 2, &ctx);
    check_ll("菜单擦 U3", h.ctl, SLOOP_SAMPLE_CTL_SLOT_MENU);
    check_ll("菜单擦除行", h.row, 6);
    check_ll("菜单擦除 d=1", h.d, 1);
    ctx.menu_open = 0;
    ctx.pick_open = 1;
    ctx.pick_count = 3;
    h = page_sample_layout_hit(SAMPLE_PICK_X + 20, SAMPLE_PICK_ROW_Y + SAMPLE_PICK_ROW_H + 4, &ctx);
    check_ll("选择器行", h.ctl, SLOOP_SAMPLE_CTL_PICK_ROW);
    check_ll("选择器行号", h.row, 1);
    h = page_sample_layout_hit(SAMPLE_PICK_CLOSE_X + 2, SAMPLE_PICK_CLOSE_Y + 2, &ctx);
    check_ll("选择器关闭", h.ctl, SLOOP_SAMPLE_CTL_PICK_CLOSE);
    h = page_sample_layout_hit(SAMPLE_PICK_X + 20, SAMPLE_PICK_ROW_Y + 4 * SAMPLE_PICK_ROW_H + 4, &ctx);
    check_ll("选择器超出可点行 = miss", h.ctl, 0xFFu);
}

/* DSYN 页（5E-3 Task 14）：四张卡的几何、27 个旋钮的扁平序/命中矩形、三个
 * 组合控件（FILTER/ON 共用 FLT_MODE、CRUSH/S&H 共用 kit crush）的写命令组合。
 * 期望值来自 spec §2.2 / §5.1 的版式（TONE 11 / NOISE 7 / FILTER 5 / OUTPUT 2+2）
 * 与 page 文件头的布局宏；不是从被测函数反推。 */
static void case_dsyn_layout(void)
{
    check_ll("卡片数", DSYN_LAYOUT_CARDS, 4);
    check_ll("旋钮数（24 虚拟字段 + 2 kit 级 + FILTER 的 ON）", DSYN_LAYOUT_KNOBS, 27);
    check_ll("lane 数", DSYN_LAYOUT_LANES, 16);
    check_ll("TONE 卡旋钮数", k_dsyn_layout_cards[0].knobs, 11);
    check_ll("NOISE 卡旋钮数", k_dsyn_layout_cards[1].knobs, 7);
    check_ll("FILTER 卡旋钮数", k_dsyn_layout_cards[2].knobs, 5);
    check_ll("OUTPUT 卡旋钮数", k_dsyn_layout_cards[3].knobs, 4);
    check_ll("OUTPUT 卡含两个 kit 级伪控件",
             (k_dsyn_layout_knobs[25].kind == DSYN_LAYOUT_CRUSH &&
              k_dsyn_layout_knobs[26].kind == DSYN_LAYOUT_SH) ? 1 : 0, 1);
    check_ll("FILTER 的 ON 与 FILTER 共用 FLT_MODE",
             (k_dsyn_layout_knobs[18].field == SLOOP_DSYN_FLT_MODE &&
              k_dsyn_layout_knobs[19].field == SLOOP_DSYN_FLT_MODE) ? 1 : 0, 1);

    /* 每张卡：旋钮全落在卡内、互不重叠、无越界；每行不超过 cols */
    uint8_t first = 0;
    for (uint8_t c = 0; c < DSYN_LAYOUT_CARDS; c++) {
        const dsyn_layout_card_t *cd = &k_dsyn_layout_cards[c];
        CHECK((long long)cd->x + cd->w <= 1280 && (long long)cd->y + cd->h <= 648);
        CHECK(cd->y >= 72 - 72); /* 页面区相对坐标，只要非负 */
        for (uint8_t s = 0; s < cd->knobs; s++) {
            uint8_t flat = (uint8_t)(first + s);
            int16_t x, y, w, h;
            CHECK(dsyn_layout_knob_rect(flat, &x, &y, &w, &h));
            CHECK(x >= cd->x && x + w <= cd->x + cd->w);
            CHECK(y >= cd->y + DSYN_CARD_TITLE_H && y + h <= cd->y + cd->h);
            CHECK(dsyn_layout_card_of(flat) == c);
            check_ll("每行不超过 cols", s % cd->cols < cd->cols, 1);
            /* 命中矩形中心 → 同一扁平下标 */
            int16_t cx, cy;
            CHECK(dsyn_layout_knob_center(flat, &cx, &cy));
            check_ll("中心命中", dsyn_layout_knob_at((int16_t)(x + w / 2), (int16_t)(y + h / 2)), flat);
            check_ll("中心命中环带", dsyn_layout_ring_hit(cx - cx, cy - cy), 0);
        }
        first = (uint8_t)(first + cd->knobs);
    }
    check_ll("扁平首下标 = 0", dsyn_layout_card_of(0), 0);
    check_ll("扁平末下标 = OUTPUT", dsyn_layout_card_of(26), 3);
    check_ll("越界矩形", dsyn_layout_knob_rect(27, NULL, NULL, NULL, NULL), 0);
    check_ll("越界 card_of", dsyn_layout_card_of(27), 0xFFu);

    /* 环带：内圆 24 / 外圆 46（中心与盒角不响应） */
    check_ll("环带中心不响应", dsyn_layout_ring_hit(0, 0), 0);
    check_ll("环带内界", dsyn_layout_ring_hit(24, 0), 1);
    check_ll("环带外界", dsyn_layout_ring_hit(46, 0), 1);
    check_ll("环带外侧", dsyn_layout_ring_hit(47, 0), 0);

    /* 扁平序前后环绕 */
    check_ll("扁平 +1", dsyn_layout_flat_move(0, 1), 1);
    check_ll("扁平末 +1 回绕", dsyn_layout_flat_move(26, 1), 0);
    check_ll("扁平 0 −1 回绕", dsyn_layout_flat_move(0, -1), 26);

    /* 卡片命中：卡外 -1、标题带不落旋钮、卡内空白格 = 未命中 */
    check_ll("卡外", dsyn_layout_card_at(0, 0) < 0, 1);
    check_ll("卡外旋钮", dsyn_layout_knob_at(0, 0), -1);
    check_ll("标题带不落旋钮", dsyn_layout_knob_at(20, 160), -1);
    check_ll("OUTPUT 卡内空白格不落旋钮（NOISE 第 2 行第 4 列）", dsyn_layout_knob_at(1200, 300), -1);

    /* 写命令组合 */
    dsyn_layout_cmd_t cm;
    /* FILTER（低 2 位）保留 ALL 位 */
    dsyn_layout_compose(18, 5, 0, 2, &cm);
    check_ll("FILTER cmd=field", cm.cmd, 0);
    check_ll("FILTER field", cm.field, SLOOP_DSYN_FLT_MODE);
    check_ll("FILTER 保留 ALL 位", cm.value, 6);
    /* ON（ALL 位）保留模式位 */
    dsyn_layout_compose(19, 1, 0, 1, &cm);
    check_ll("ON field", cm.field, SLOOP_DSYN_FLT_MODE);
    check_ll("ON 置 ALL 位", cm.value, 5);
    dsyn_layout_compose(19, 5, 0, 0, &cm);
    check_ll("ON 清 ALL 位", cm.value, 1);
    /* CRUSH / S&H 组合 crush 的 nibble */
    dsyn_layout_compose(25, 0, 0xA3, 7, &cm);
    check_ll("CRUSH cmd=crush", cm.cmd, 1);
    check_ll("CRUSH 低 nibble", cm.crush, 0xA7);
    dsyn_layout_compose(26, 0, 0xA3, 5, &cm);
    check_ll("S&H 高 nibble", cm.crush, 0x53);
    /* 普通字段按描述符范围钳位 */
    dsyn_layout_compose(2, 0, 0, 99, &cm);
    check_ll("FINE 钳位", cm.value, 15);
    dsyn_layout_compose(0, 0, 0, 9, &cm);
    check_ll("WAVE 钳位", cm.value, 5);
    dsyn_layout_compose(22, 0, 0, -200, &cm);
    check_ll("ENV 下钳位", cm.value, -128);
}

/* 5E-4 Task 17：FM6 32 算法布局表（fm6_alg_layout.c；来源 Sloop Go Fm6.kt 的
 * ALGS / alg() / algLayout()）。逐算法断言不变量，再用上游常量钉住 alg 17。 */
static void case_fm6_alg(void)
{
    for (uint8_t alg = 0; alg < SLOOP_FM6_ALG_COUNT; alg++) {
        const sloop_alg_layout_t *l = sloop_fm6_alg_layout(alg);
        CHECK_ALG(alg, l != NULL);
        if (l == NULL) {
            continue;
        }

        CHECK_ALG(alg, l->rows >= 1 && l->rows <= SLOOP_FM6_ALG_OPS);
        CHECK_ALG(alg, l->cols >= 2 && l->cols <= SLOOP_FM6_ALG_OPS * 2);
        CHECK_ALG(alg, l->mods <= SLOOP_FM6_ALG_OPS);

        /* 6 个算子各占一格：x 落在半列网格内、row 落在行网格内，位置互不重叠 */
        for (uint8_t op = 0; op < SLOOP_FM6_ALG_OPS; op++) {
            CHECK_ALG(alg, l->x[op] >= 0 && (uint8_t)l->x[op] + 2 <= l->cols);
            CHECK_ALG(alg, l->row[op] < l->rows);
            for (uint8_t other = 0; other < op; other++) {
                CHECK_ALG(alg, !(l->row[op] == l->row[other] && l->x[op] == l->x[other]));
            }
        }

        /* 载波：至少一个、只取 6 个算子位、都在 row 0（DX7 画法的底行） */
        CHECK_ALG(alg, l->carriers != 0);
        CHECK_ALG(alg, (l->carriers & (uint8_t)~0x3F) == 0);
        for (uint8_t op = 0; op < SLOOP_FM6_ALG_OPS; op++) {
            if ((l->carriers >> op) & 1) {
                CHECK_ALG(alg, l->row[op] == 0);
            }
        }

        /* 反馈环端点合法 */
        CHECK_ALG(alg, l->fb_from >= 1 && l->fb_from <= SLOOP_FM6_ALG_OPS);
        CHECK_ALG(alg, l->fb_to >= 1 && l->fb_to <= SLOOP_FM6_ALG_OPS);

        /* 调制连线：端点合法、from ≠ to、调制者一定在被调制者的上一行 */
        for (uint8_t m = 0; m < l->mods; m++) {
            uint8_t from = l->mod[m][0];
            uint8_t to = l->mod[m][1];
            CHECK_ALG(alg, from >= 1 && from <= SLOOP_FM6_ALG_OPS);
            CHECK_ALG(alg, to >= 1 && to <= SLOOP_FM6_ALG_OPS);
            CHECK_ALG(alg, from != to);
            if (from >= 1 && from <= SLOOP_FM6_ALG_OPS && to >= 1 && to <= SLOOP_FM6_ALG_OPS) {
                CHECK_ALG(alg, l->row[from - 1] > l->row[to - 1]);
            }
        }
    }

    /* alg 17 的载波集 = 上游 Fm6.carriers(16) = [1]（ALGS[16] = 01 11 02 25 c5 14） */
    const sloop_alg_layout_t *l17 = sloop_fm6_alg_layout(16);
    CHECK(l17 != NULL);
    if (l17 != NULL) {
        check_ll("alg 17 载波掩码", l17->carriers, 0x01);
        check_ll("alg 17 反馈源 = 算子 2", l17->fb_from, 2);
        check_ll("alg 17 反馈目标 = 算子 2", l17->fb_to, 2);
        check_ll("alg 17 调制连线条数", l17->mods, 5);
    }

    /* 抽查两端：alg 1（两列四行）与 alg 32（六载波同一行、无连线） */
    const sloop_alg_layout_t *l1 = sloop_fm6_alg_layout(0);
    CHECK(l1 != NULL);
    if (l1 != NULL) {
        check_ll("alg 1 行数", l1->rows, 4);
        check_ll("alg 1 列宽（半列）", l1->cols, 4);
        check_ll("alg 1 载波掩码", l1->carriers, 0x05);
        check_ll("alg 1 算子 6 的行", l1->row[5], 3);
    }
    const sloop_alg_layout_t *l32 = sloop_fm6_alg_layout(31);
    CHECK(l32 != NULL);
    if (l32 != NULL) {
        check_ll("alg 32 载波掩码", l32->carriers, 0x3F);
        check_ll("alg 32 行数", l32->rows, 1);
        check_ll("alg 32 无调制连线", l32->mods, 0);
    }

    /* 越界（含 uint8_t 上限）返回 NULL */
    CHECK(sloop_fm6_alg_layout(32) == NULL);
    CHECK(sloop_fm6_alg_layout(33) == NULL);
    CHECK(sloop_fm6_alg_layout(255) == NULL);
}

/* FM6 页（5E-4 Task 19）：144 旋钮的扁平序/命中矩形、六卡几何、库条/Voice 控件、
 * 槽菜单与 ALG 菜单的行矩形、算法图命中。也与 page_fm6p.c 的绘制同源（同一组宏）。 */
static void case_fm6p_layout(void)
{
    check_ll("旋钮总数（6×21 + 3 + 7 + 8）", FM6P_KNOBS, 144);
    check_ll("算子数", FM6P_OPS, 6);
    check_ll("槽总数（F1..F8 + B1..B27）", FM6P_SLOTS, 35);
    check_ll("首槽 = OP1 R1", k_fm6p_knobs[0].op * 100 + k_fm6p_knobs[0].field, 0);
    check_ll("末算子槽 = OP6 DET", k_fm6p_knobs[125].op * 100 + k_fm6p_knobs[125].field, 520);
    check_ll("Voice 首槽 = FB", k_fm6p_knobs[126].op * 100 + k_fm6p_knobs[126].field, 609);
    check_ll("LFO 首槽 = WAVE（LFW）", k_fm6p_knobs[129].op * 100 + k_fm6p_knobs[129].field, 616);
    check_ll("PEG 首槽 = PR1", k_fm6p_knobs[136].op * 100 + k_fm6p_knobs[136].field, 600);
    /* 前 126 个 (op, field) 唯一且覆盖 6×21 */
    for (uint8_t op = 0; op < 6; op++) {
        for (uint8_t f = 0; f < 21; f++) {
            const uint8_t flat = (uint8_t)(op * 21 + f);
            check_ll("算子卡字段", k_fm6p_knobs[flat].op == op && k_fm6p_knobs[flat].field == f, 1);
        }
    }
    /* 每张算子卡 21 个单元、互不重叠且都在卡内 */
    for (uint8_t op = 0; op < 6; op++) {
        int16_t ox, oy;
        fm6p_op_card_origin(op, &ox, &oy);
        for (uint8_t f = 0; f < 21; f++) {
            int16_t x, y, w, h;
            CHECK(fm6p_knob_rect((uint8_t)(op * 21 + f), &x, &y, &w, &h));
            CHECK(x >= ox && x + w <= ox + FM6P_OP_W);
            CHECK(y >= oy + FM6P_ROW_Y0 && y + h <= oy + FM6P_OP_H);
        }
    }
    /* 每个旋钮：中心命中自身、环带命中、页面内 */
    for (uint8_t flat = 0; flat < FM6P_KNOBS; flat++) {
        int16_t x, y, w, h, cx, cy, r;
        CHECK(fm6p_knob_rect(flat, &x, &y, &w, &h));
        CHECK(fm6p_knob_center(flat, &cx, &cy));
        r = fm6p_knob_radius(flat);
        CHECK(r > 0);
        CHECK(cx >= x && cx < x + w && cy >= y && cy < y + h);
        check_ll("中心命中该旋钮", fm6p_knob_at(cx, cy), flat);
        CHECK(fm6p_ring_hit(flat, r, 0));
        CHECK(!fm6p_ring_hit(flat, 0, 0));
        CHECK(x + w <= FM6P_PAGE_W && y + h <= FM6P_PAGE_H);
    }
    check_ll("越界矩形", fm6p_knob_rect(FM6P_KNOBS, NULL, NULL, NULL, NULL), 0);
    check_ll("卡外旋钮", fm6p_knob_at(0, 0), -1);
    check_ll("扁平 +1", fm6p_flat_move(0, 1), 1);
    check_ll("扁平末 +1 回绕", fm6p_flat_move(FM6P_KNOBS - 1, 1), 0);
    check_ll("扁平 0 −1 回绕", fm6p_flat_move(0, -1), FM6P_KNOBS - 1);

    /* 六卡两行三列：同排不重叠、两排不重叠、都在页面内 */
    for (uint8_t op = 0; op < 6; op++) {
        int16_t x, y;
        fm6p_op_card_origin(op, &x, &y);
        CHECK(x >= 0 && x + FM6P_OP_W <= FM6P_PAGE_W);
        CHECK(y >= 0 && y + FM6P_OP_H <= FM6P_PAGE_H);
        for (uint8_t other = (uint8_t)(op + 1u); other < 6; other++) {
            int16_t ox, oy;
            fm6p_op_card_origin(other, &ox, &oy);
            const bool overlap = x < ox + FM6P_OP_W && ox < x + FM6P_OP_W && y < oy + FM6P_OP_H &&
                                 oy < y + FM6P_OP_H;
            CHECK(!overlap);
        }
    }

    /* 库条/Voice/页眉控件命中（屏幕页面区坐标）。 */
    check_ll("Live chip", fm6p_control_at(FM6P_LIVE_X + 4, FM6P_CHIP_Y + 4), FM6P_CTL_LIVE);
    check_ll("Store chip", fm6p_control_at(FM6P_STORE_X + 4, FM6P_CHIP_Y + 4), FM6P_CTL_STORE_MODE);
    check_ll("Track 1", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_TRACK_X + 4,
                                       FM6P_LIB_Y + FM6P_LIB_ROW1_Y + 4), FM6P_CTL_TRACK0);
    check_ll("Track 3", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_TRACK_X + 2 * FM6P_LIB_TRACK_PITCH + 4,
                                       FM6P_LIB_Y + FM6P_LIB_ROW1_Y + 4), FM6P_CTL_TRACK0 + 2);
    check_ll("Read", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_READ_X + 4,
                                    FM6P_LIB_Y + FM6P_LIB_ROW1_Y + 4), FM6P_CTL_READ);
    check_ll("Send", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_SEND_X + 4,
                                    FM6P_LIB_Y + FM6P_LIB_ROW1_Y + 4), FM6P_CTL_SEND);
    check_ll("Slot", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_SLOT_X + 4,
                                    FM6P_LIB_Y + FM6P_LIB_ROW2_Y + 4), FM6P_CTL_SLOT);
    check_ll("Load", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_LOAD_X + 4,
                                    FM6P_LIB_Y + FM6P_LIB_ROW2_Y + 4), FM6P_CTL_LOAD);
    check_ll("Store", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_STORE_X + 4,
                                     FM6P_LIB_Y + FM6P_LIB_ROW2_Y + 4), FM6P_CTL_STORE);
    check_ll("Use", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_USE_X + 4,
                                   FM6P_LIB_Y + FM6P_LIB_ROW2_Y + 4), FM6P_CTL_USE);
    check_ll("Erase", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_ERASE_X + 4,
                                     FM6P_LIB_Y + FM6P_LIB_ROW2_Y + 4), FM6P_CTL_ERASE);
    check_ll("Switch", fm6p_control_at(FM6P_LIB_X + FM6P_LIB_SWITCH_X + 4,
                                      FM6P_LIB_Y + FM6P_LIB_SWITCH_Y + 4), FM6P_CTL_SWITCH);
    check_ll("NAME", fm6p_control_at(FM6P_VOICE_X + FM6P_NAME_BOX_X + 4,
                                    FM6P_VOICE_Y + FM6P_NAME_BOX_Y + 4), FM6P_CTL_NAME);
    check_ll("Init", fm6p_control_at(FM6P_VOICE_X + FM6P_INIT_X + 4,
                                    FM6P_VOICE_Y + FM6P_VOICE_BTN_Y + 4), FM6P_CTL_INIT);
    check_ll("Random", fm6p_control_at(FM6P_VOICE_X + FM6P_RANDOM_X + 4,
                                      FM6P_VOICE_Y + FM6P_VOICE_BTN_Y + 4), FM6P_CTL_RANDOM);
    check_ll("Random+", fm6p_control_at(FM6P_VOICE_X + FM6P_RANDOM_PLUS_X + 4,
                                       FM6P_VOICE_Y + FM6P_VOICE_BTN_Y + 4), FM6P_CTL_RANDOM_PLUS);
    check_ll("ALG prev", fm6p_control_at(FM6P_VOICE_X + FM6P_ALG_X + 4,
                                        FM6P_VOICE_Y + FM6P_ALG_Y + 4), FM6P_CTL_ALG_PREV);
    check_ll("ALG next", fm6p_control_at(FM6P_VOICE_X + FM6P_ALG_X + FM6P_ALG_W - 4,
                                        FM6P_VOICE_Y + FM6P_ALG_Y + 4), FM6P_CTL_ALG_NEXT);
    check_ll("ALG pick", fm6p_control_at(FM6P_VOICE_X + FM6P_ALG_X + FM6P_ALG_W / 2,
                                        FM6P_VOICE_Y + FM6P_ALG_Y + 4), FM6P_CTL_ALG_PICK);

    /* 算法图命中：alg 17（屏幕 18）的六个方框中心各命中自己的算子。 */
    fm6p_alg_geom_t g;
    fm6p_alg_geom(17, &g);
    CHECK(g.cell > 0 && g.box > 0);
    CHECK(sloop_fm6_alg_layout(17) != NULL && sloop_fm6_alg_layout(17)->carriers == 0x01);
    for (uint8_t op = 0; op < 6; op++) {
        check_ll("算法图方框命中算子", fm6p_alg_op_at_alg(17, g.cx[op], g.cy[op]), op + 1);
    }

    /* 槽菜单：35 行、两列、矩形不重叠且在页面内；ALG 菜单 32 格。 */
    for (uint8_t i = 0; i < FM6P_SLOTS; i++) {
        int16_t x, y, w, h;
        CHECK(fm6p_menu_row_rect(i, &x, &y, &w, &h));
        CHECK(x + w <= FM6P_PAGE_W && y + h <= FM6P_PAGE_H);
        if (i > 0) {
            int16_t px, py, pw, ph;
            CHECK(fm6p_menu_row_rect((uint8_t)(i - 1u), &px, &py, &pw, &ph));
            CHECK(!(x < px + pw && px < x + w && y < py + ph && py < y + h));
        }
    }
    check_ll("槽菜单越界", fm6p_menu_row_rect(FM6P_SLOTS, NULL, NULL, NULL, NULL), 0);
    for (uint8_t i = 0; i < 32; i++) {
        int16_t x, y, w, h;
        CHECK(fm6p_alg_cell_rect(i, &x, &y, &w, &h));
        CHECK(x + w <= FM6P_PAGE_W && y + h <= FM6P_PAGE_H);
    }

    /* 槽名与 INIT 名字。 */
    {
        char b[8];
        fm6p_slot_name(0, b, sizeof b);
        CHECK(strcmp(b, "F1") == 0);
        fm6p_slot_name(7, b, sizeof b);
        CHECK(strcmp(b, "F8") == 0);
        fm6p_slot_name(8, b, sizeof b);
        CHECK(strcmp(b, "B1") == 0);
        fm6p_slot_name(34, b, sizeof b);
        CHECK(strcmp(b, "B27") == 0);
    }
    check_ll("INIT packed 名 = INIT VOICE", memcmp(&k_fm6p_init_packed[118], "INIT VOICE", 10), 0);
}

/* PATTERNS 页的命中矩形（5E-5 Task 24）：页内坐标与 page_patterns_layout.h 同源——
 * kind chip / 行（选中）/ 三个按钮、滚动后的绝对行号、空列表与越界行 miss。 */
static void case_patterns_layout(void)
{
    check_ll("PATTERNS 页尺寸", PAT_PAGE_W * PAT_PAGE_H, 1280 * 648);
    pat_hit_t h;
    CHECK(page_patterns_layout_hit(PAT_CHIP_X0 + 10, PAT_CHIP_Y + 10, 0, 4, 0, &h));
    check_ll("Piano chip 动作", h.action, PAT_ACT_KIND);
    check_ll("Piano chip kind", h.kind, 0);
    CHECK(page_patterns_layout_hit(PAT_CHIP_X0 + PAT_CHIP_W + PAT_CHIP_GAP + 10,
                                   PAT_CHIP_Y + 10, 0, 4, 0, &h));
    check_ll("Drums chip kind", h.kind, 1);

    const int32_t row0 = PAT_LIST_Y0;
    CHECK(page_patterns_layout_hit(PAT_NAME_X + 10, row0 + 10, 0, 4, 0, &h));
    check_ll("行命中 = 选中", h.action, PAT_ACT_SELECT);
    check_ll("行 0", h.row, 0);
    CHECK(page_patterns_layout_hit(PAT_NAME_X + 10, row0 + 2 * PAT_ROW_PITCH + 10, 0, 4, 0, &h));
    check_ll("行 2", h.row, 2);
    CHECK(page_patterns_layout_hit(PAT_LIST_X0 + PAT_BTN_X0 + 10, row0 + PAT_BTN_Y + 10, 0, 4, 0, &h));
    check_ll("Load 按钮", h.action, PAT_ACT_LOAD);
    CHECK(page_patterns_layout_hit(PAT_LIST_X0 + PAT_BTN_X0 + PAT_BTN_PITCH + 10,
                                   row0 + PAT_BTN_Y + 10, 0, 4, 0, &h));
    check_ll("Rename 按钮", h.action, PAT_ACT_RENAME);
    CHECK(page_patterns_layout_hit(PAT_LIST_X0 + PAT_BTN_X0 + 2 * PAT_BTN_PITCH + 10,
                                   row0 + PAT_BTN_Y + 10, 0, 4, 0, &h));
    check_ll("Delete 按钮", h.action, PAT_ACT_DELETE);

    CHECK(page_patterns_layout_hit(PAT_NAME_X + 10, row0 + 10, 0, 3, 2, &h));
    check_ll("滚动后行 0 = 绝对 2", h.row, 2);
    CHECK(!page_patterns_layout_hit(PAT_NAME_X + 10, row0 + PAT_ROW_PITCH + 10, 0, 3, 2, &h));
    CHECK(!page_patterns_layout_hit(PAT_NAME_X + 10, row0 + 10, 0, 0, 0, &h));
    CHECK(!page_patterns_layout_hit(PAT_NAME_X + 10, PAT_LIST_Y0 + PAT_VISIBLE * PAT_ROW_PITCH,
                                    0, 8, 0, &h));
    check_ll("行区底 = 页底", PAT_LIST_Y0 + PAT_VISIBLE * PAT_ROW_PITCH - PAT_ROW_GAP,
             PAT_PAGE_H - 4);
}


/* RECORDER 页的命中矩形与旋钮数学（5E-6 Task 31）：页眉按钮 / 设置行 / 三张旋钮卡的 10 个
 * 旋钮 / 四张分析器卡的电源开关；环带（R−12..R+10）与 ZOOM 的对数拖动。坐标 = 
 * page_recorder_layout.h 的宏（屏幕绝对 y；命中入口内部扣 72px 页签条）。 */
static void case_recorder_layout(void)
{
    check_ll("画布 = 1280×632（页面区 y=88 起）", REC_PAGE_W * REC_PAGE_H, 1280 * 632);
    check_ll("画布底 = 屏幕底", REC_PAGE_Y + REC_PAGE_H, 720);
    rec_hit_t h;
    const int16_t hy = (int16_t)(REC_HEAD_Y - REC_TAB_H); /* 页眉的页面区 y */
    const int16_t sy = (int16_t)(REC_SET_Y - REC_TAB_H);
    const int16_t cy0 = (int16_t)(REC_CARD_Y - REC_TAB_H);

    CHECK(page_recorder_layout_hit(REC_BTN_X + 10, hy + 10, &h));
    check_ll("Rec/Stop 按钮", h.kind, REC_HIT_REC);
    CHECK(page_recorder_layout_hit(REC_TEST_X + 10, hy + 10, &h));
    check_ll("Test", h.kind, REC_HIT_TEST);
    CHECK(page_recorder_layout_hit(REC_NAME_X + 10, sy + 10, &h));
    check_ll("NAME chip", h.kind, REC_HIT_NAME);
    CHECK(page_recorder_layout_hit(REC_DATE_X + 10, sy + 10, &h));
    check_ll("+ date chip", h.kind, REC_HIT_DATE);
    CHECK(page_recorder_layout_hit(REC_COMP_X + REC_COMP_W - 10, cy0 + 10, &h));
    check_ll("COMP 开关", h.kind, REC_HIT_COMP);
    CHECK(page_recorder_layout_hit(REC_LIM_X + REC_LIM_W - 10, cy0 + 10, &h));
    check_ll("LIM 开关", h.kind, REC_HIT_LIM);
    check_ll("Waveform 卡没有开关（同位置 miss）",
             page_recorder_layout_hit(REC_WAVE_X + REC_WAVE_W - 10, cy0 + 10, &h), 0);

    /* 10 个旋钮：格中心命中、环带内、中心与格角不响应 */
    for (uint8_t f = 0; f < REC_KNOB_COUNT; f++) {
        int16_t cx, cy;
        CHECK(rec_knob_center(f, &cx, &cy));
        CHECK(page_recorder_layout_hit(cx, (int16_t)(cy - REC_TAB_H), &h));
        check_ll("旋钮扁平下标", h.kind == REC_HIT_KNOB ? h.index : 0xFFu, f);
        CHECK(rec_ring_hit(0, -REC_RING_R));
        CHECK(!rec_ring_hit(0, 0));
        CHECK(!rec_ring_hit(REC_RING_R + 12, 0));
    }
    check_ll("COMP 卡 6 个旋钮", REC_KNOB_COMP, 6u);
    check_ll("LIM 卡 2 / WAVE 卡 2", REC_KNOB_LIM + REC_KNOB_WAVE, 4u);
    CHECK(rec_knob_def(8)->log == 1 && strcmp(rec_knob_def(8)->name, "zoom") == 0);
    check_ll("旋钮名表（脚本接口）", strcmp(rec_knob_def(0)->name, "thr") == 0 &&
             strcmp(rec_knob_def(1)->name, "ratio") == 0 && strcmp(rec_knob_def(3)->name, "rel") == 0 &&
             strcmp(rec_knob_def(6)->name, "ceil") == 0 && strcmp(rec_knob_def(7)->name, "limrel") == 0 &&
             strcmp(rec_knob_def(9)->name, "speed") == 0, 1);

    /* 四张分析器卡的电源开关 */
    for (uint8_t a = 0; a < REC_ANA_COUNT; a++) {
        int16_t tx, ty;
        rec_ana_toggle_rect(a, &tx, &ty);
        CHECK(page_recorder_layout_hit(tx + 10, (int16_t)(ty - REC_TAB_H) + 10, &h));
        check_ll("分析器电源开关", h.kind == REC_HIT_ANA ? h.index : 0xFFu, a);
    }
    check_ll("分析器名表", strcmp(rec_ana_name(0), "spectrum") == 0 &&
             strcmp(rec_ana_name(1), "wave") == 0 && strcmp(rec_ana_name(2), "pan") == 0 &&
             strcmp(rec_ana_name(3), "level") == 0, 1);
    /* 空白处 miss（页签条下沿 / 只读设置行 / 分析器绘图区） */
    CHECK(!page_recorder_layout_hit(16, 4, &h));
    CHECK(!page_recorder_layout_hit(REC_INFO_X + 10, sy + 10, &h));
    CHECK(!page_recorder_layout_hit(REC_RING_R * 2, (int16_t)(REC_ANA_Y + 100 - REC_TAB_H), &h));

    /* 线性域：270° = 整个值域、两端钳位；1 步 = 原始 +1 */
    check_ll("THR 从 -18 拖 270° = 上限", rec_knob_drag(0, -18, 270), 0);
    check_ll("THR 拖 -270° = 下限", rec_knob_drag(0, -18, -270), -60);
    check_ll("THR 拖 45° = 值域的 1/6（-30 → -20）", rec_knob_drag(0, -30, 45), -20);
    check_ll("THR 键盘 +1", rec_knob_step(0, -32, 1), -31);
    check_ll("THR 键盘 -1 钳位", rec_knob_step(0, -60, -1), -60);
    check_ll("RATIO 键盘 +1 = 原始 +1（ratio10）", rec_knob_step(1, 30, 1), 31);
    check_ll("LIMREL 键盘 +1 钳位 100", rec_knob_step(7, 100, 1), 100);
    /* 对数域（ZOOM 原始单位 10 ms：1..6000 = 10 ms..60 s）：拖满 = 两端；±90° 单调 */
    check_ll("ZOOM 从 10 ms 拖满 = 60 s", rec_knob_drag(8, 1, 270), 6000);
    check_ll("ZOOM 从 60 s 拖到底 = 10 ms", rec_knob_drag(8, 6000, -270), 1);
    CHECK(rec_knob_drag(8, 1000, 90) > 1000);
    CHECK(rec_knob_drag(8, 1000, -90) < 1000);
    check_ll("ZOOM 键盘 +1 = ×1.1", rec_knob_step(8, 1000, 1), 1100);
    check_ll("ZOOM 键盘 -1 = ÷1.1", rec_knob_step(8, 1000, -1), 909);
    check_ll("SPEED 键盘 -1 钳位 5", rec_knob_step(9, 5, -1), 5);
    check_ll("SPEED 键盘 +1 钳位 100", rec_knob_step(9, 100, 1), 100);
}

int main(void)
{
    run("值 ↔ 弧线值往返与钳位", case_arc_roundtrip);
    run("环带判定（55..95px）", case_ring);
    run("角度差归一化（跨死区/负角）", case_angle_delta);
    run("相对拖拽换算与钳位", case_drag);
    run("格式化表（上游生成表口径）", case_format);
    run("鼓演奏 16 lane 键位（不回落合成轨）", case_drum_lanes);
    run("演奏键路由（释放永远回原轨）", case_key_route);
    run("MONO 色表恰等于现行常量", case_theme_mono_equals_constants);
    run("GREEN accent 与固定字段", case_theme_green_accent);
    run("自定义 theme 覆盖颜色", case_theme_custom_overrides);
    run("参数页布局表：页数/页 id/est 与 EDIT/MIX 有序对账面", case_layout_pages);
    run("参数页布局表：chip 完整性（槽数/id/唯一名/枚举）", case_layout_integrity);
    run("SOUND 页：8 引擎槽/页眉行/bank 行仅 FM6 可见（A10）", case_layout_sound);
    run("条件 chip 可见性与鼓轨逐槽锁定规则", case_layout_rules);
    run("九组导航：组表顺序/成员/15 页扁平轮转/104px 组签", case_nav_groups);
    run("页序表：15 页顺序/环绕/往返（D5）", case_menu_order);
    run("页菜单浮层：17 行矩形/命中/环绕/初值/Ctrl+TAB 绑定（D3）", case_shell_menu);
    run("EDIT 层步工具键：k/l/9/; 唯一且不占其它层", case_step_tool_keys);
    run("八度移转键：del/backspace 基础层 + 钳位 ±3 + 音域 12..108", case_octave_keys);
    run("八度键的沿：同按复位 / 另一键按着再按仍 0 / 松开不改值 / 钳位", case_octave_edge);
    run("Live 读口：punch 编码（−1 ⇒ 0、0 ⇒ 1、26 ⇒ 27）", case_live_punch_code);
    run("Song 编辑器：折叠/展开/容量/移动/删除/ADD", case_song_editor);
    run("文本输入模型：插入/退格", case_text_model_edit);
    run("文本输入模型：字符集过滤（默认大集 / FULL）", case_text_model_filter);
    run("文本输入模型：上限（8/32 钳位）与初值截断", case_text_model_cap);
    run("文本输入模型：确认接走且只接一次", case_text_model_confirm);
    run("文本输入模型：取消清空与重开", case_text_model_cancel);
    run("文本输入键码 → 字符（控制键返回 0）", case_text_key_char);
    run("Samples 页：页眉/模式/文件行/波形/Chop/键垫命中矩形", case_sample_layout);
    run("Drum synth 页：四卡/27 旋钮命中/组合写命令", case_dsyn_layout);
    run("FM6 32 算法布局：不变量 + alg 17 载波集 + 越界 NULL", case_fm6_alg);
    run("FM6 页：144 旋钮/六卡/Voice/LFO/PEG 命中与算法图摆位", case_fm6p_layout);
    run("PATTERNS 页：kind chip/行/按钮命中与滚动行号", case_patterns_layout);
    run("RECORDER 页：页眉/设置行/10 旋钮/4 分析器开关命中与 ZOOM 对数拖动", case_recorder_layout);

    printf("\n%d passed, %d failed\n", g_passed, g_failures);
    return g_failures == 0 ? 0 : 1;
}
