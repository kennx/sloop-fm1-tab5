/* fm1_state host 单测（scripts/fm1-state-test.sh）：FM-1 设备快照纯函数——初载序列装配（DUMP / TRACK_DUMP /
 * TRACK_MIX / LIVE）、push 应用（CHANGED / TRACK_CHANGED / RELOAD / STEP_CHANGED）、RELOAD 标记、版本号单调、
 * 取副本一致性、失败的初载。
 *
 * 帧按上游布局手工构造（editor.c / editor_live.c，见 Task 0 事实表），经 edp_frame_build → edp_frame_parse →
 * edp_*_parse 走与固件相同的解析路径。参数 id 与上游 core.h 的枚举逐项 _Static_assert（防止复刻表抄错）。 */
#include <pthread.h>
#include <stdio.h>
#include <string.h>

/* 上游参数 id（只取枚举；core.h 自带的 static 辅助函数在这里用不到，压掉它们的 unused 提示） */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "core.h"
#pragma GCC diagnostic pop
#include "editor_proto.h"
#include "fm1_state.h"

_Static_assert(FM1_STATE_P_COUNT == P_COUNT, "P_COUNT must mirror upstream core.h");
_Static_assert(FM1_STATE_G_COUNT == G_COUNT, "G_COUNT must mirror upstream core.h");
_Static_assert(FM1_STATE_NTRK == NTRK, "NTRK must mirror upstream core.h");
_Static_assert(FM1_STATE_TRK_DRUM == TRK_DRUM, "drum track must mirror upstream core.h");
_Static_assert(FM1_STATE_P_LEVEL == P_LEVEL && FM1_STATE_P_PAN == P_PAN && FM1_STATE_P_MUTE == P_MUTE,
               "track param ids must mirror upstream core.h");
_Static_assert(FM1_STATE_G_DRLVL == G_DRLVL && FM1_STATE_G_BPM == G_BPM,
               "global param ids must mirror upstream core.h");

static int g_total, g_failed, g_case_failed;

#define ASSERT(expr)                                     \
    do {                                                 \
        if (!(expr)) {                                   \
            g_case_failed = 1;                           \
            printf("  %s:%d: %s\n", __func__, __LINE__, #expr); \
        }                                                \
    } while (0)

static void run(const char *name, void (*fn)(void))
{
    g_case_failed = 0;
    fn();
    g_total++;
    if (g_case_failed) {
        g_failed++;
        printf("FAIL %s\n", name);
    } else {
        printf("PASS %s\n", name);
    }
}

/* ---- 夹具 ----------------------------------------------------------------------------------------------------- */

static fm1_state_t s_st;
static uint8_t s_raw[EDP_ARGS_MAX + 6];
static edp_frame_t s_f;

static edp_frame_t *mk_frame(uint8_t cmd, const uint8_t *args, size_t n)
{
    size_t len = edp_frame_build(cmd, args, n, s_raw, sizeof s_raw);
    ASSERT(len != 0 && edp_frame_parse(s_raw, len, &s_f));
    return &s_f;
}

/* 一份 DUMP：选中轨参数 p[i] = base + i，全局 g[i] = 100 + base + i */
static edp_dump_t mk_dump(uint8_t engine, uint8_t preset, int16_t base)
{
    static uint8_t a[2 + 2 * EDP_P_COUNT_MAX + 2 * EDP_G_COUNT_MAX];
    edp_dump_t d;
    size_t n = 0, i;
    a[n++] = engine;
    a[n++] = preset;
    for (i = 0; i < FM1_STATE_P_COUNT; i++) { edp_v14_enc((int16_t)(base + (int)i), a + n); n += 2; }
    for (i = 0; i < FM1_STATE_G_COUNT; i++) { edp_v14_enc((int16_t)(100 + base + (int)i), a + n); n += 2; }
    ASSERT(edp_dump_parse(mk_frame(EDP_CMD_DUMP, a, n), FM1_STATE_P_COUNT, FM1_STATE_G_COUNT, &d));
    return d;
}

static edp_track_dump_t mk_track_dump(uint8_t track, uint8_t engine, uint8_t preset, int16_t base)
{
    static uint8_t a[3 + 2 * EDP_P_COUNT_MAX];
    edp_track_dump_t d;
    size_t n = 0, i;
    a[n++] = track;
    a[n++] = engine;
    a[n++] = preset;
    for (i = 0; i < FM1_STATE_P_COUNT; i++) { edp_v14_enc((int16_t)(base + (int)i), a + n); n += 2; }
    ASSERT(edp_track_dump_parse(mk_frame(EDP_CMD_TRACK_DUMP, a, n), FM1_STATE_P_COUNT, &d));
    return d;
}

static edp_track_mix_t mk_mix(uint8_t track, int16_t level, uint8_t mute)
{
    uint8_t a[4];
    edp_track_mix_t m;
    a[0] = track;
    edp_v14_enc(level, a + 1);
    a[3] = mute;
    ASSERT(edp_track_mix_parse(mk_frame(EDP_CMD_TRACK_MIX, a, 4), &m));
    return m;
}

static edp_push_t mk_push(uint8_t cmd, uint8_t a0, uint8_t a1, int16_t v, int extra /* <0 = 不带选中轨字节 */)
{
    uint8_t a[4];
    edp_push_t p;
    size_t n = 0;
    a[n++] = a0;
    if (cmd == EDP_CMD_STEP_CHANGED) {
        if (extra >= 0) a[n++] = (uint8_t)extra;
    } else {
        a[n++] = a1;
        if (cmd == EDP_CMD_RELOAD) {
            if (extra >= 0) a[n++] = (uint8_t)extra;
        } else {
            edp_v14_enc(v, a + n);
            n += 2;
        }
    }
    ASSERT(edp_push_parse(mk_frame(cmd, a, n), &p));
    return p;
}

/* 一份 LIVE：选中轨 sel，播放态 playing，mutes 位图 */
static edp_live_t mk_live(uint8_t sel, bool playing, uint8_t mutes)
{
    uint8_t a[EDP_LIVE_ARGC] = {0};
    edp_live_t l;
    a[0] = 0;
    a[1] = playing ? EDP_LIVE_F_PLAYING : 0;
    a[2] = 0x02;                       /* undo */
    edp_v14_enc(124, a + 3);
    a[5] = 2;                          /* 播放段 1 */
    a[6] = 0;                          /* 无请求段 */
    a[7] = 3; a[8] = 1;                /* 链 3 项，第 1 项 */
    a[9] = mutes;
    a[10] = 0x08;                      /* solo 轨 3 */
    a[12] = sel;
    a[13] = 0;                         /* 无 punch */
    a[14] = 41;                        /* cpu */
    a[20] = 17; a[22] = 96;            /* 轨 0 step 17 meter 96 */
    a[32] = 0;                         /* master = 旋钮 */
    a[33] = EDP_LIVE_THR_ECHO;
    a[34] = 0x7F;                      /* 鼓 0：tune +7 decay +3 */
    ASSERT(edp_live_parse(mk_frame(EDP_CMD_LIVE, a, sizeof a), &l));
    return l;
}

/* 与固件初载同序：DUMP（落在选中轨）→ 四轨 TRACK_DUMP → TRACK_MIX ×4 → LIVE；TRACK_DUMP 请求都在 DUMP 之后，写入时后者覆盖前者 */
static void load_ok(uint8_t sel)
{
    fm1_state_begin_load(&s_st);
    edp_dump_t d = mk_dump(9, 31, 200);
    ASSERT(fm1_state_apply_dump(&s_st, &d, sel));
    ASSERT(s_st.tracks[sel].engine == 9 && s_st.tracks[sel].preset == 31);   /* DUMP 先落在选中轨 */
    for (uint8_t t = 0; t < FM1_STATE_NTRK; t++) {
        edp_track_dump_t td = mk_track_dump(t, t == 3 ? 12 : t, 10 + t, 300 + 10 * t);
        ASSERT(fm1_state_apply_track_dump(&s_st, &td));
    }
    for (uint8_t t = 0; t < FM1_STATE_NTRK; t++) {
        edp_track_mix_t m = mk_mix(t, (int16_t)(90 - 10 * t), t == 1);
        ASSERT(fm1_state_apply_track_mix(&s_st, &m));
    }
    edp_live_t l = mk_live(sel, false, 0x02);                /* 与 TRACK_MIX 的静音位一致 */
    ASSERT(fm1_state_apply_live(&s_st, &l));
    fm1_state_end_load(&s_st, true, FM1_STATE_STEP_NONE);
}

static void setup(void)
{
    memset(&s_st, 0, sizeof s_st);
    load_ok(1);
}

/* ---- 用例 ----------------------------------------------------------------------------------------------------- */

static void test_load_sequence(void)
{
    memset(&s_st, 0, sizeof s_st);
    ASSERT(!s_st.valid && !s_st.stale);
    load_ok(1);
    ASSERT(s_st.valid && !s_st.stale && !s_st.need_reload);
    ASSERT(s_st.failed_step == FM1_STATE_STEP_NONE && s_st.loads_ok == 1 && s_st.loads_failed == 0);
    ASSERT(s_st.version > 0 && (s_st.version & 1u) == 0);           /* 写入结束：偶数 */
    /* 全局只来自 DUMP；选中轨 1 的内容先落 DUMP、再被它自己的 TRACK_DUMP 覆盖（固件同序） */
    ASSERT(s_st.globals[0] == 300 && s_st.globals[49] == 349);
    ASSERT(s_st.tracks[1].engine == 1 && s_st.tracks[1].preset == 11);
    ASSERT(s_st.tracks[1].params[1] == 311 && s_st.tracks[1].params[70] == 380);
    /* 四轨都来自各自的 TRACK_DUMP——轨 0 不因任何选择提示被跳过（DI-77） */
    ASSERT(s_st.tracks[0].engine == 0 && s_st.tracks[0].preset == 10 && s_st.tracks[0].params[63] == 363);
    ASSERT(s_st.tracks[2].engine == 2 && s_st.tracks[2].preset == 12 && s_st.tracks[2].params[1] == 321);
    ASSERT(s_st.tracks[3].engine == 12 && s_st.tracks[3].preset == 13 && s_st.tracks[3].params[5] == 335);
    /* TRACK_MIX：合成轨 level = P_LEVEL 同步进参数 */
    ASSERT(s_st.tracks[0].level == 90 && s_st.tracks[0].params[P_LEVEL] == 90 && !s_st.tracks[0].mute);
    ASSERT(s_st.tracks[1].level == 80 && s_st.tracks[1].mute);
    ASSERT(s_st.tracks[2].level == 70 && s_st.tracks[2].params[P_LEVEL] == 70);
    /* 鼓轨：level = G_DRLVL（全局 25 来自 TRACK_MIX，不再来自 DUMP 的 g[25]） */
    ASSERT(s_st.tracks[3].level == 60 && s_st.globals[G_DRLVL] == 60);
    ASSERT(s_st.tracks[3].params[P_LEVEL] == 330);                 /* 鼓轨 p[0] 保留 TRACK_DUMP 原值 */
    /* LIVE */
    ASSERT(s_st.live.sel == 1 && s_st.live.bpm == 124 && s_st.live.section == 1 && s_st.live.asked == -1);
    ASSERT(!(s_st.live.flags & EDP_LIVE_F_PLAYING) && s_st.live.step[0] == 17 && s_st.live.meter[0] == 96);
    ASSERT(s_st.live.master == 0 && s_st.live.throws == EDP_LIVE_THR_ECHO);
    ASSERT(s_st.live.drum_tune[0] == 7 && s_st.live.drum_decay[0] == 3 && s_st.live.drum_decay[15] == -4);
    ASSERT(s_st.live_polls == 1);
}

static void test_dump_selected_track_only(void)
{
    setup();
    fm1_state_t before = s_st;
    edp_dump_t d = mk_dump(4, 3, -7);
    ASSERT(fm1_state_apply_dump(&s_st, &d, 2));
    ASSERT(s_st.tracks[2].engine == 4 && s_st.tracks[2].preset == 3 && s_st.tracks[2].params[0] == -7);
    for (int t = 0; t < 3; t++) {
        if (t == 2) continue;
        ASSERT(memcmp(&s_st.tracks[t], &before.tracks[t], sizeof s_st.tracks[t]) == 0);
    }
    ASSERT(s_st.globals[0] == 93 && s_st.globals[49] == 142);
    ASSERT(s_st.tracks[2].level == before.tracks[2].level);         /* DUMP 不碰 TRACK_MIX 的 level */
    /* 越界：选中轨号 / 维数超限 ⇒ false 且状态不动 */
    before = s_st;
    ASSERT(!fm1_state_apply_dump(&s_st, &d, 4) && !fm1_state_apply_dump(&s_st, &d, 255));
    d.p_count = 128;
    ASSERT(!fm1_state_apply_dump(&s_st, &d, 0));
    ASSERT(memcmp(&s_st, &before, sizeof s_st) == 0);
    ASSERT(!fm1_state_apply_dump(&s_st, NULL, 0) && !fm1_state_apply_dump(NULL, &d, 0));
}

static void test_track_dump_out_of_range(void)
{
    setup();
    fm1_state_t before = s_st;
    edp_track_dump_t td = mk_track_dump(3, 12, 1, 500);
    td.track = 4;
    ASSERT(!fm1_state_apply_track_dump(&s_st, &td));
    td.track = 0;
    td.p_count = 128;
    ASSERT(!fm1_state_apply_track_dump(&s_st, &td));
    ASSERT(!fm1_state_apply_track_dump(&s_st, NULL));
    ASSERT(memcmp(&s_st, &before, sizeof s_st) == 0);
}

static void test_track_mix_drum_uses_drlvl(void)
{
    setup();
    ASSERT(s_st.globals[G_DRLVL] == 60);
    edp_track_mix_t m = mk_mix(3, 111, 2);                           /* mute ≠ 0 ⇒ 1 */
    ASSERT(fm1_state_apply_track_mix(&s_st, &m));
    ASSERT(s_st.globals[G_DRLVL] == 111 && s_st.tracks[3].level == 111 && s_st.tracks[3].mute);
    ASSERT(s_st.tracks[3].params[P_LEVEL] == 330);                 /* 鼓轨的 p[0] 不是电平 */
    m = mk_mix(3, 0, 0);
    ASSERT(fm1_state_apply_track_mix(&s_st, &m));
    ASSERT(s_st.globals[G_DRLVL] == 0 && s_st.tracks[3].level == 0 && !s_st.tracks[3].mute);
    m = mk_mix(1, -5, 0);                                            /* 合成轨：电平进 p[P_LEVEL] */
    ASSERT(fm1_state_apply_track_mix(&s_st, &m));
    ASSERT(s_st.tracks[1].level == -5 && s_st.tracks[1].params[P_LEVEL] == -5 && s_st.globals[G_DRLVL] == 0);
    fm1_state_t before = s_st;
    m = mk_mix(4, 1, 0);
    ASSERT(!fm1_state_apply_track_mix(&s_st, &m) && !fm1_state_apply_track_mix(&s_st, NULL));
    ASSERT(memcmp(&s_st, &before, sizeof s_st) == 0);
}

static void test_push_changed_selected_track(void)
{
    setup();                                                          /* live.sel = 1 */
    uint32_t v0 = s_st.version;
    edp_push_t p = mk_push(EDP_CMD_CHANGED, 0, 5, 777, -1);
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.tracks[1].params[5] == 777 && s_st.tracks[0].params[5] != 777 && s_st.tracks[2].params[5] != 777);
    ASSERT(s_st.push.changed == 1 && s_st.push.has_last && s_st.push.last.cmd == EDP_CMD_CHANGED);
    ASSERT(s_st.push.last.a0 == 0 && s_st.push.last.a1 == 5 && s_st.push.last.value == 777);
    ASSERT(s_st.version == v0 + 2);
    p = mk_push(EDP_CMD_CHANGED, 0, P_LEVEL, 55, -1);                 /* 选中轨电平：level 跟随 */
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.tracks[1].params[P_LEVEL] == 55 && s_st.tracks[1].level == 55);
    p = mk_push(EDP_CMD_CHANGED, 1, G_BPM, 140, -1);                 /* 全局 */
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.globals[G_BPM] == 140);
    p = mk_push(EDP_CMD_CHANGED, 1, G_DRLVL, 99, -1);                 /* 鼓电平：鼓轨 level 跟随 */
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.globals[G_DRLVL] == 99 && s_st.tracks[3].level == 99);
    ASSERT(s_st.push.changed == 4 && s_st.push.reload == 0 && s_st.push.track_changed == 0);
    /* 坏 push：scope 2 / id 越界 ⇒ false，不计数、不动版本 */
    fm1_state_t before = s_st;
    ASSERT(!fm1_state_apply_push(&s_st, &(edp_push_t){.cmd = EDP_CMD_CHANGED, .a0 = 2, .a1 = 0, .value = 1}));
    ASSERT(!fm1_state_apply_push(&s_st, &(edp_push_t){.cmd = EDP_CMD_CHANGED, .a0 = 0, .a1 = 71, .value = 1}));
    ASSERT(!fm1_state_apply_push(&s_st, &(edp_push_t){.cmd = EDP_CMD_CHANGED, .a0 = 1, .a1 = 50, .value = 1}));
    ASSERT(!fm1_state_apply_push(&s_st, &(edp_push_t){.cmd = EDP_CMD_PING, .a0 = 0, .a1 = 0, .value = 1}));
    ASSERT(!fm1_state_apply_push(&s_st, NULL) && !fm1_state_apply_push(NULL, &p));
    ASSERT(memcmp(&s_st, &before, sizeof s_st) == 0);
    s_st.live.sel = 3;                                                /* 选中鼓轨：P_LEVEL push 同 TRACK_CHANGED，不碰 level / G_DRLVL */
    p = mk_push(EDP_CMD_CHANGED, 0, P_LEVEL, 44, -1);
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.tracks[3].params[P_LEVEL] == 44 && s_st.tracks[3].level == 99 && s_st.globals[G_DRLVL] == 99); /* 电平仍是上一条 G_DRLVL push 的 99 */
    ASSERT(s_st.push.changed == 5);
    /* 选中轨越界（LIVE 还没来过）⇒ CHANGED scope 0 无处落 */
    s_st.live.sel = 4;
    before = s_st;
    p = mk_push(EDP_CMD_CHANGED, 0, 1, 1, -1);
    ASSERT(!fm1_state_apply_push(&s_st, &p) && memcmp(&s_st, &before, sizeof s_st) == 0);
    p = mk_push(EDP_CMD_CHANGED, 1, 1, 1, -1);                        /* 全局不受选中轨影响 */
    ASSERT(fm1_state_apply_push(&s_st, &p) && s_st.globals[1] == 1);
}

static void test_push_track_changed(void)
{
    setup();
    edp_push_t p = mk_push(EDP_CMD_TRACK_CHANGED, 3, P_MUTE, 1, -1);
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.tracks[3].mute && s_st.tracks[3].params[P_MUTE] == 1);
    p = mk_push(EDP_CMD_TRACK_CHANGED, 3, P_LEVEL, 42, -1);           /* 鼓轨（非选中轨）的 p[P_LEVEL]：上游 ed_sync 发的是死参数 */
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.tracks[3].params[P_LEVEL] == 42);
    ASSERT(s_st.globals[G_DRLVL] == 60 && s_st.tracks[3].level == 60); /* 鼓轨电平 = G_DRLVL：不被死参数冲掉 */
    p = mk_push(EDP_CMD_TRACK_CHANGED, 2, P_LEVEL, 43, -1);           /* 合成轨（非选中轨）电平进 p[P_LEVEL] 与 level */
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.tracks[2].params[P_LEVEL] == 43 && s_st.tracks[2].level == 43);
    p = mk_push(EDP_CMD_TRACK_CHANGED, 2, P_PAN, -12, -1);
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.tracks[2].params[P_PAN] == -12 && s_st.tracks[2].level == 43);
    ASSERT(s_st.push.track_changed == 4 && s_st.push.changed == 0 && s_st.push.last.cmd == EDP_CMD_TRACK_CHANGED);
    fm1_state_t before = s_st;
    ASSERT(!fm1_state_apply_push(&s_st, &(edp_push_t){.cmd = EDP_CMD_TRACK_CHANGED, .a0 = 4, .a1 = 0, .value = 1}));
    ASSERT(!fm1_state_apply_push(&s_st, &(edp_push_t){.cmd = EDP_CMD_TRACK_CHANGED, .a0 = 0, .a1 = 71, .value = 1}));
    ASSERT(memcmp(&s_st, &before, sizeof s_st) == 0);
}

static void test_push_reload_and_step(void)
{
    setup();
    edp_push_t p = mk_push(EDP_CMD_RELOAD, 9, 7, 0, 3);               /* v3+：带选中轨 3 */
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.need_reload && s_st.push.reload == 1 && s_st.live.sel == 3);
    ASSERT(s_st.valid && !s_st.stale);                               /* 重载由壳触发：标记本身不使快照失效 */
    p = mk_push(EDP_CMD_RELOAD, 9, 8, 0, -1);                        /* v2：不带选中轨 */
    ASSERT(fm1_state_apply_push(&s_st, &p));
    ASSERT(s_st.push.reload == 2 && s_st.live.sel == 3);
    fm1_state_clear_reload(&s_st);
    ASSERT(!s_st.need_reload && s_st.push.reload == 2);              /* 清标记不清计数 */
    fm1_state_t before = s_st;
    p = mk_push(EDP_CMD_STEP_CHANGED, 17, 0, 0, 3);
    ASSERT(fm1_state_apply_push(&s_st, &p));                          /* 步数据 5D 再管：只计数 */
    ASSERT(s_st.push.step_changed == 1 && s_st.push.last.cmd == EDP_CMD_STEP_CHANGED && s_st.push.last.a0 == 17);
    ASSERT(!memcmp(&s_st.tracks, before.tracks, sizeof s_st.tracks) && !memcmp(&s_st.globals, before.globals, sizeof s_st.globals));
    ASSERT(!memcmp(&s_st.live, &before.live, sizeof s_st.live));
    p = mk_push(EDP_CMD_STEP_CHANGED, 3, 0, 0, -1);
    ASSERT(fm1_state_apply_push(&s_st, &p) && s_st.push.step_changed == 2);
}

static void test_failed_load(void)
{
    setup();
    ASSERT(s_st.loads_ok == 1 && s_st.loads_failed == 0);
    fm1_state_begin_load(&s_st);
    ASSERT(!s_st.stale && s_st.valid);                               /* 开始重载：旧快照仍可读，直到结果出来 */
    fm1_state_end_load(&s_st, false, FM1_STATE_STEP_TRACK_MIX);
    ASSERT(!s_st.valid && s_st.stale && s_st.failed_step == FM1_STATE_STEP_TRACK_MIX);
    ASSERT(s_st.loads_ok == 1 && s_st.loads_failed == 1);
    /* 标 stale 后重载成功 */
    load_ok(0);
    ASSERT(s_st.valid && !s_st.stale && s_st.failed_step == FM1_STATE_STEP_NONE);
    ASSERT(s_st.loads_ok == 2 && s_st.loads_failed == 1 && s_st.live.sel == 0);
    /* 各步都可记为失败点 */
    for (int step = FM1_STATE_STEP_DUMP; step <= FM1_STATE_STEP_LIVE; step++) {
        fm1_state_end_load(&s_st, false, (fm1_state_load_step_t)step);
        ASSERT(!s_st.valid && s_st.stale && s_st.failed_step == (fm1_state_load_step_t)step);
    }
    ASSERT(s_st.loads_failed == 1 + (FM1_STATE_STEP_LIVE - FM1_STATE_STEP_DUMP + 1));
}

static void test_mark_stale_and_info(void)
{
    setup();
    uint32_t v0 = s_st.version;
    fm1_state_mark_stale(&s_st);
    ASSERT(s_st.stale && !s_st.valid && s_st.failed_step == FM1_STATE_STEP_NONE && s_st.version == v0 + 2);
    fm1_state_info_t info = {.valid = true, .version = "FELUCCA SLOOP 2.8.5", .nengines = 12, .p_count = 71,
                             .g_count = 50, .ntrk = 4, .proto = 12};
    fm1_state_set_info(&s_st, &info);
    ASSERT(s_st.info.valid && s_st.info.p_count == 71 && strcmp(s_st.info.version, "FELUCCA SLOOP 2.8.5") == 0);
    ASSERT(s_st.version == v0 + 4);
}

static void test_version_monotonic(void)
{
    memset(&s_st, 0, sizeof s_st);
    /* 每次成功写入版本 +2（进入写入 +1，写完 +1），失败不写 */
    uint32_t last = s_st.version;
    last = s_st.version;
    fm1_state_begin_load(&s_st);
    ASSERT(s_st.version == last + 2);
    last = s_st.version;
    edp_dump_t d = mk_dump(0, 0, 0);
    ASSERT(fm1_state_apply_dump(&s_st, &d, 0) && s_st.version == last + 2);
    last = s_st.version;
    edp_track_dump_t td = mk_track_dump(1, 0, 0, 0);
    ASSERT(fm1_state_apply_track_dump(&s_st, &td) && s_st.version == last + 2);
    last = s_st.version;
    edp_track_mix_t m = mk_mix(2, 0, 0);
    ASSERT(fm1_state_apply_track_mix(&s_st, &m) && s_st.version == last + 2);
    last = s_st.version;
    edp_live_t l = mk_live(0, false, 0);
    ASSERT(fm1_state_apply_live(&s_st, &l) && s_st.version == last + 2);
    last = s_st.version;
    edp_push_t p = mk_push(EDP_CMD_CHANGED, 1, 0, 1, -1);
    ASSERT(fm1_state_apply_push(&s_st, &p) && s_st.version == last + 2);
    last = s_st.version;
    fm1_state_clear_reload(&s_st);
    ASSERT(s_st.version == last + 2);
    last = s_st.version;
    fm1_state_end_load(&s_st, true, FM1_STATE_STEP_NONE);
    ASSERT(s_st.version == last + 2 && s_st.valid);
}

static void test_copy_consistency(void)
{
    setup();
    fm1_state_t copy;
    memset(&copy, 0xAA, sizeof copy);
    ASSERT(fm1_state_copy(&s_st, &copy));
    ASSERT(memcmp(&copy, &s_st, sizeof copy) == 0 && copy.version == s_st.version && copy.valid);
    /* 写入进行中（奇数版本）：取不到，且不写出参 */
    fm1_state_t keep = copy;
    s_st.version++;
    ASSERT(!fm1_state_copy(&s_st, &copy) && memcmp(&copy, &keep, sizeof copy) == 0);
    s_st.version++;
    ASSERT(fm1_state_copy(&s_st, &copy) && copy.version == s_st.version);
    ASSERT(!fm1_state_copy(&s_st, NULL) && !fm1_state_copy(NULL, &copy));
}

static volatile int s_writer_run;
static fm1_state_t s_shared;

static void *writer_thread(void *arg)
{
    (void)arg;
    int flip = 0;
    while (s_writer_run) {
        edp_dump_t d;
        memset(&d, 0, sizeof d);
        d.p_count = FM1_STATE_P_COUNT;
        d.g_count = FM1_STATE_G_COUNT;
        for (unsigned i = 0; i < FM1_STATE_P_COUNT; i++) d.p[i] = (int16_t)(flip ? 2 : 1);
        for (unsigned i = 0; i < FM1_STATE_G_COUNT; i++) d.g[i] = (int16_t)(flip ? 20 : 10);
        fm1_state_apply_dump(&s_shared, &d, 0);
        flip = !flip;
    }
    return NULL;
}

static void test_copy_under_concurrent_writer(void)
{
    /* 写线程不停整份覆盖（全 1 ↔ 全 2）；读线程取副本，凡取到的必须是一份完整的写入结果 */
    memset(&s_shared, 0, sizeof s_shared);
    pthread_t th;
    s_writer_run = 1;
    ASSERT(pthread_create(&th, NULL, writer_thread, NULL) == 0);
    int ok = 0, busy = 0, torn = 0;
    static fm1_state_t copy;
    for (int i = 0; i < 20000; i++) {
        if (!fm1_state_copy(&s_shared, &copy)) {
            busy++;
            continue;
        }
        ok++;
        if ((copy.version & 1u) != 0) torn++;
        for (unsigned k = 0; k < FM1_STATE_P_COUNT; k++) {
            if (copy.tracks[0].params[k] != copy.tracks[0].params[0]) torn++;
        }
        for (unsigned k = 0; k < FM1_STATE_G_COUNT; k++) {
            if (copy.globals[k] != copy.globals[0]) torn++;
        }
        if ((copy.tracks[0].params[0] == 1) != (copy.globals[0] == 10)) torn++;   /* 两份写入不能混 */
    }
    s_writer_run = 0;
    pthread_join(th, NULL);
    printf("  copies ok=%d busy=%d torn=%d\n", ok, busy, torn);
    ASSERT(ok > 0);
    ASSERT(torn == 0);
}

static void test_param_accessor(void)
{
    setup();
    int16_t v = 0;
    ASSERT(fm1_state_param(&s_st, 0, P_LEVEL, &v) && v == 80);
    ASSERT(fm1_state_param(&s_st, 0, 70, &v) && v == 380);              /* 选中轨 1 的 TRACK_DUMP 原值 */
    ASSERT(fm1_state_param(&s_st, 1, G_BPM, &v) && v == 300);
    ASSERT(!fm1_state_param(&s_st, 0, 71, &v) && !fm1_state_param(&s_st, 1, 50, &v));
    ASSERT(!fm1_state_param(&s_st, 2, 0, &v) && !fm1_state_param(&s_st, 0, 0, NULL) && !fm1_state_param(NULL, 0, 0, &v));
}

static void test_live_mute_sync(void)
{
    setup();                                                         /* setup 的 LIVE mutes=0x02：轨 1 静音 */
    ASSERT(s_st.tracks[1].params[P_MUTE] == 1 && s_st.tracks[0].params[P_MUTE] == 0);
    edp_live_t l = mk_live(1, true, 0x05);                           /* 轨 0/2 静音位 */
    ASSERT(fm1_state_apply_live(&s_st, &l));
    ASSERT(s_st.tracks[0].mute && !s_st.tracks[1].mute && s_st.tracks[2].mute && !s_st.tracks[3].mute);
    ASSERT(s_st.live.flags & EDP_LIVE_F_PLAYING && s_st.live_polls == 2);
    ASSERT(s_st.tracks[0].params[P_MUTE] == 1 && s_st.tracks[1].params[P_MUTE] == 0 &&
           s_st.tracks[2].params[P_MUTE] == 1 && s_st.tracks[3].params[P_MUTE] == 0);   /* mute 视图与 p[P_MUTE] 同步（0/1） */
    l.op = 3;                                                        /* 只接受 op 0 的状态回复 */
    fm1_state_t before = s_st;
    ASSERT(!fm1_state_apply_live(&s_st, &l) && memcmp(&s_st, &before, sizeof s_st) == 0);
}

static void test_push_during_load(void)
{ /* 壳的用法：初载前后各取一次 push_seq，不等 ⇒ request_reload（见 fm1_state_task.c 文件头） */
    setup();
    ASSERT(!s_st.need_reload && s_st.valid);
    uint32_t seq = fm1_state_push_seq(&s_st), v1;
    ASSERT(seq == 0);
    edp_push_t p = mk_push(EDP_CMD_CHANGED, 0, 5, 777, -1);           /* 初载期间：选中轨参数 push */
    ASSERT(fm1_state_apply_push(&s_st, &p) && fm1_state_push_seq(&s_st) == 1);
    p = mk_push(EDP_CMD_TRACK_CHANGED, 2, P_PAN, -12, -1);            /* 非选中轨参数 push */
    ASSERT(fm1_state_apply_push(&s_st, &p) && fm1_state_push_seq(&s_st) == 2);
    p = mk_push(EDP_CMD_STEP_CHANGED, 5, 0, 0, -1);                   /* 步 push：快照没有步数据，不计 */
    ASSERT(fm1_state_apply_push(&s_st, &p) && fm1_state_push_seq(&s_st) == 2);
    load_ok(1);                                                       /* 本次初载整份写入，盖掉上面两条 */
    ASSERT(fm1_state_push_seq(&s_st) != seq);
    v1 = s_st.version;
    fm1_state_request_reload(&s_st);
    ASSERT(s_st.need_reload && s_st.valid && !s_st.stale);            /* 只置标记：快照在重载前仍有效 */
    ASSERT(s_st.push.reload == 0 && s_st.version == v1 + 2);          /* 不计入 push 计数 */
    fm1_state_request_reload(&s_st);
    ASSERT(s_st.version == v1 + 4);                                   /* 重复置位也只是再写一次 */
    fm1_state_clear_reload(&s_st);
    ASSERT(!s_st.need_reload && s_st.valid);
    ASSERT(fm1_state_push_seq(NULL) == 0);
    fm1_state_request_reload(NULL);                                   /* 空指针不崩 */
}

int main(void)
{
    run("load_sequence", test_load_sequence);
    run("dump_selected_track_only", test_dump_selected_track_only);
    run("track_dump_out_of_range", test_track_dump_out_of_range);
    run("track_mix_drum_uses_drlvl", test_track_mix_drum_uses_drlvl);
    run("push_changed_selected_track", test_push_changed_selected_track);
    run("push_track_changed", test_push_track_changed);
    run("push_reload_and_step", test_push_reload_and_step);
    run("failed_load", test_failed_load);
    run("mark_stale_and_info", test_mark_stale_and_info);
    run("version_monotonic", test_version_monotonic);
    run("copy_consistency", test_copy_consistency);
    run("copy_under_concurrent_writer", test_copy_under_concurrent_writer);
    run("param_accessor", test_param_accessor);
    run("live_mute_sync", test_live_mute_sync);
    run("push_during_load", test_push_during_load);
    printf("%s: %d passed, %d failed\n", g_failed ? "FM1 STATE TEST FAILED" : "fm1_state test",
           g_total - g_failed, g_failed);
    return g_failed ? 1 : 0;
}
