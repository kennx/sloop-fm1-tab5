/* fm1_state host 单测（scripts/fm1-state-test.sh）：FM-1 设备快照纯函数——初载序列装配（DUMP / TRACK_DUMP /
 * TRACK_MIX / LIVE）、push 应用（CHANGED / TRACK_CHANGED / RELOAD / STEP_CHANGED）、RELOAD 标记、版本号单调、
 * 取副本一致性、失败的初载；5D-0 起另有步数据区（整轨装载 / 单步刷新 / 选轨变化 / 对账触发 / 自源 RELOAD /
 * 取副本一致性）。壳发的请求序列（fm1_state_task.c）不在 host 单测里，这里的装载序列按壳的顺序镜像。
 *
 * 帧按上游布局手工构造（editor.c / editor_live.c，见 Task 0 事实表），经 edp_frame_build → edp_frame_parse →
 * edp_*_parse 走与固件相同的解析路径。参数 id 与上游 core.h 的枚举逐项 _Static_assert（防止复刻表抄错）。 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>

/* 上游参数 id（只取枚举；core.h 自带的 static 辅助函数在这里用不到，压掉它们的 unused 提示） */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "core.h"
#pragma GCC diagnostic pop
#include "editor_proto.h"
#include "fm1_draft.h"
#include "fm1_dsyn.h"
#include "fm1_fm6.h"
#include "fm1_smp.h"
#include "fm1_song.h"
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

/* ---- 步数据区（5D-0 Task 4） ------------------------------------------------------------------------------------------------ */

static fm1_state_steps_t s_sp;
static fm1_state_steps_data_t s_stage;

/* TRACK_STEP 30 回复：track, idx, n, note0..3, time, flags, vel, lvl, hi, rat（13 字节；hi 位 0 = lvl 位 7、位 1 = rat 位 7）*/
static edp_step_t mk_step(uint8_t track, uint8_t idx, uint8_t n, uint8_t note0, uint8_t time, uint8_t flags, uint8_t vel,
                          uint8_t lvl, uint8_t hi, uint8_t rat)
{
    uint8_t a[13];
    edp_step_t st = {0};

    a[0] = track; a[1] = idx; a[2] = n;
    for (unsigned i = 0; i < 4; i++) a[3 + i] = (uint8_t)(note0 + 4 * i);
    a[7] = time; a[8] = flags; a[9] = vel; a[10] = lvl; a[11] = hi; a[12] = rat;
    ASSERT(edp_step_parse(mk_frame(EDP_CMD_TRACK_STEP, a, sizeof a), &st));
    return st;
}

/* DRUM_STEP 33 回复：idx, on（3 × 7 位）, lvl（5）, rat（5） */
static edp_drum_step_t mk_drum(uint8_t idx, uint16_t on, uint32_t lvl, uint32_t rat)
{
    uint8_t a[14];
    edp_drum_step_t d = {0};

    a[0] = idx;
    a[1] = (uint8_t)on & 0x7Fu; a[2] = (uint8_t)(on >> 7) & 0x7Fu; a[3] = (uint8_t)(on >> 14) & 3u;
    for (unsigned i = 0; i < 5; i++) { /* 每组 7 位；第 5 组只留 4 位（32 位）*/
        a[4 + i] = (uint8_t)(lvl >> (7 * i)) & (i == 4 ? 0x0Fu : 0x7Fu);
        a[9 + i] = (uint8_t)(rat >> (7 * i)) & (i == 4 ? 0x0Fu : 0x7Fu);
    }
    ASSERT(edp_drum_step_parse(mk_frame(EDP_CMD_DRUM_STEP, a, sizeof a), &d));
    return d;
}

static edp_micro_t mk_micro(uint8_t track, int8_t nudge0)
{
    uint8_t a[1 + EDP_NSTEP_MAX];
    edp_micro_t m = {0};

    a[0] = track;
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) a[1 + i] = (uint8_t)(nudge0 + 64 + (int)i % 3);
    ASSERT(edp_micro_parse(mk_frame(EDP_CMD_MICRO_GET, a, sizeof a), &m));
    return m;
}

static edp_fill_t mk_fill(uint8_t track, const uint8_t raw[EDP_FILL_BYTES])
{
    uint8_t body[1 + EDP_FILL_BYTES + 8];
    edp_fill_t f = {0};
    size_t n;

    body[0] = track;
    n = edp_pack7_pack(raw, EDP_FILL_BYTES, body + 1, sizeof body - 1);
    ASSERT(n != 0);
    ASSERT(edp_fill_parse(mk_frame(EDP_CMD_FILL_GET, body, 1 + n), &f));
    return f;
}

static edp_lock_t mk_lock(uint8_t track, uint8_t n, const edp_plock_t *locks)
{
    uint8_t a[2 + 4 * EDP_NLOCK_MAX];
    edp_lock_t l = {0};
    size_t k = 0;

    a[k++] = track;
    a[k++] = n;
    for (unsigned i = 0; i < n; i++) {
        a[k++] = locks[i].step;
        a[k++] = locks[i].param;
        edp_v14_enc(locks[i].val, a + k);
        k += 2;
    }
    ASSERT(edp_lock_parse(mk_frame(EDP_CMD_LOCK_GET, a, k), &l));
    return l;
}

/* 与壳的 load_steps 同序：暂存区清零 → 64 步逐个读入 → micro / fill / 锁表 → 整份提交。每步 note0 = 基音 + 4k，
 * 第 5 步单音 TIE + accent，第 63 步四音 HARD x4（线上 lvl = rat = 0x7F、hi = 3 ⇒ 解析后 lvl = rat = 0xFF） */
static void steps_load(uint8_t track, uint8_t note0)
{
    memset(&s_stage, 0, sizeof s_stage);
    s_stage.track = track;
    s_stage.nstep = EDP_NSTEP_MAX;
    if (track == FM1_STATE_TRK_DRUM) {
        for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
            s_stage.drum[i] = mk_drum((uint8_t)i, (uint16_t)(i == 5 ? 0x0021u : 0x0001u << (i & 15u)), 0, 0);
        }
    } else {
        for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
            s_stage.synth[i] = i == 5 ? mk_step(track, 5, 1, note0, EDP_ST_TIE, EDP_SF_ACCENT, 127, 0, 0, 0)
                            : i == 63 ? mk_step(track, 63, 4, note0, EDP_ST_NOTE, 0, 100, 0x7F, 3, 0x7F)
                                      : mk_step(track, (uint8_t)i, 4, note0, EDP_ST_NOTE, 0, 96, 0, 0, 0);
        }
    }
    s_stage.micro = mk_micro(track, -5);
    s_stage.fill = mk_fill(track, (const uint8_t[EDP_FILL_BYTES]){0});
    s_stage.locks = mk_lock(track, 0, NULL);
    ASSERT(fm1_state_steps_commit(&s_sp, &s_stage));
}

static void test_steps_load_sequence_synth(void)
{
    edp_step_t st;
    edp_drum_step_t d;
    int8_t nudge;
    uint8_t cond;

    memset(&s_sp, 0, sizeof s_sp);
    ASSERT(!s_sp.valid && !fm1_state_steps_current(&s_sp, 1) && !fm1_state_steps_get_synth(&s_sp, 0, &st));
    steps_load(1, 53);
    ASSERT(s_sp.valid && s_sp.d.track == 1 && s_sp.d.nstep == EDP_NSTEP_MAX);
    ASSERT(s_sp.loads_ok == 1 && s_sp.loads_failed == 0 && s_sp.version == 2 && (s_sp.version & 1u) == 0);
    ASSERT(fm1_state_steps_current(&s_sp, 1) && !fm1_state_steps_current(&s_sp, 2));
    ASSERT(fm1_state_steps_get_synth(&s_sp, 0, &st));
    ASSERT(st.cmd == EDP_CMD_TRACK_STEP && st.has_track && st.track == 1 && st.idx == 0 && st.n == 4);
    ASSERT(st.note[0] == 53 && st.note[1] == 57 && st.note[2] == 61 && st.note[3] == 65);
    ASSERT(st.time == EDP_ST_NOTE && st.flags == 0 && st.vel == 96);
    ASSERT(fm1_state_steps_get_synth(&s_sp, 5, &st));
    ASSERT(st.n == 1 && st.note[0] == 53 && st.time == EDP_ST_TIE);   /* note[1..3] 是线上原字节，只有 n 算数 */
    ASSERT(st.flags == EDP_SF_ACCENT && st.vel == 127);
    ASSERT(fm1_state_steps_get_synth(&s_sp, 63, &st));
    ASSERT(st.n == 4 && st.vel == 100 && st.lvl == 0xFF && st.rat == 0xFF);
    for (unsigned k = 0; k < 4; k++) ASSERT(((st.lvl >> (2 * k)) & 3u) == EDP_LV_HARD);   /* 每音符 2 bit 已重组 */
    /* extras */
    ASSERT(fm1_state_steps_micro(&s_sp, 0, &nudge) && nudge == -5);
    ASSERT(fm1_state_steps_micro(&s_sp, 63, &nudge) && nudge == -5 + 63 % 3);
    ASSERT(fm1_state_steps_fill(&s_sp, 7, &cond) && cond == 0);
    ASSERT(s_sp.d.locks.n == 0 && s_sp.d.locks.cmd == EDP_CMD_LOCK_GET && s_sp.d.locks.track == 1);
    /* 轨别 / 越界 / 空指针 */
    ASSERT(!fm1_state_steps_get_synth(&s_sp, 64, &st) && !fm1_state_steps_get_drum(&s_sp, 0, &d));
    ASSERT(!fm1_state_steps_get_synth(&s_sp, 0, NULL) && !fm1_state_steps_get_synth(NULL, 0, &st));
    ASSERT(!fm1_state_steps_micro(&s_sp, 64, &nudge) && !fm1_state_steps_fill(&s_sp, 64, &cond));
    ASSERT(!fm1_state_steps_micro(&s_sp, 0, NULL) && !fm1_state_steps_fill(NULL, 0, &cond));
}

static void test_steps_load_sequence_drum(void)
{
    edp_drum_step_t d;

    memset(&s_sp, 0, sizeof s_sp);
    steps_load(FM1_STATE_TRK_DRUM, 0);
    ASSERT(s_sp.valid && s_sp.d.track == FM1_STATE_TRK_DRUM && fm1_state_steps_current(&s_sp, FM1_STATE_TRK_DRUM));
    ASSERT(!fm1_state_steps_current(&s_sp, 0));
    ASSERT(fm1_state_steps_get_drum(&s_sp, 0, &d) && d.idx == 0 && d.on == 1);
    ASSERT(fm1_state_steps_get_drum(&s_sp, 5, &d) && d.on == 0x21);
    ASSERT(fm1_state_steps_get_drum(&s_sp, 15, &d) && d.on == 0x8000);
    ASSERT(fm1_state_steps_get_drum(&s_sp, 63, &d) && d.on == 0x8000);       /* idx 63 & 15 = 15 */
    ASSERT(!fm1_state_steps_get_drum(&s_sp, 64, &d) && !fm1_state_steps_get_drum(&s_sp, 0, NULL));
    ASSERT(!fm1_state_steps_get_synth(&s_sp, 0, &(edp_step_t){0}));          /* 鼓轨没有合成步形状 */
    ASSERT(s_sp.d.micro.track == FM1_STATE_TRK_DRUM && s_sp.d.fill.track == FM1_STATE_TRK_DRUM);
}

static void test_steps_single_refresh(void)
{
    static const edp_plock_t locks[] = {{5, 7, 123}, {63, 39, -12}};
    uint8_t raw[EDP_FILL_BYTES] = {0};
    edp_step_t st, rest = {.cmd = EDP_CMD_TRACK_STEP, .track = 2, .idx = 5, .n = 0, .time = EDP_ST_REST};
    edp_drum_step_t d, hit;
    edp_micro_t micro;
    edp_fill_t fill;
    edp_lock_t lock;
    int8_t nudge;
    uint8_t cond;
    uint32_t v0;

    memset(&s_sp, 0, sizeof s_sp);
    steps_load(2, 48);
    v0 = s_sp.version;
    /* 单步：第 5 步变成休止；其余步不动 */
    ASSERT(fm1_state_steps_set_synth(&s_sp, 5, &rest));
    ASSERT(s_sp.version == v0 + 2 && s_sp.refreshes == 1);
    ASSERT(fm1_state_steps_get_synth(&s_sp, 5, &st) && st.n == 0 && st.time == EDP_ST_REST);
    ASSERT(fm1_state_steps_get_synth(&s_sp, 4, &st) && st.n == 4);
    /* extras：锁表 2 项 + fill 条件 + nudge */
    raw[1] = 0x39;    /* 步 4..7：1, 2, 3, 0（步 i 在字节 i/4 的位 2(i%4)）*/
    micro = mk_micro(2, 31);
    fill = mk_fill(2, raw);
    lock = mk_lock(2, 2, locks);
    ASSERT(fm1_state_steps_set_extras(&s_sp, &micro, &fill, &lock));
    ASSERT(s_sp.version == v0 + 4);
    ASSERT(s_sp.d.locks.n == 2 && s_sp.d.locks.lock[1].step == 63 && s_sp.d.locks.lock[1].param == 39 &&
           s_sp.d.locks.lock[1].val == -12);
    ASSERT(fm1_state_steps_micro(&s_sp, 9, &nudge) && nudge == 31);
    ASSERT(fm1_state_steps_fill(&s_sp, 4, &cond) && cond == 1);
    ASSERT(fm1_state_steps_fill(&s_sp, 6, &cond) && cond == 3);             /* 原值，不折成 NORM */
    ASSERT(fm1_state_steps_fill(&s_sp, 7, &cond) && cond == 0);
    ASSERT(fm1_state_steps_fill(&s_sp, 8, &cond) && cond == 0);
    /* 只换锁表：micro / fill 不动 */
    lock = mk_lock(2, 0, NULL);
    ASSERT(fm1_state_steps_set_extras(&s_sp, NULL, NULL, &lock));
    ASSERT(s_sp.d.locks.n == 0 && fm1_state_steps_micro(&s_sp, 9, &nudge) && nudge == 31 &&
           fm1_state_steps_fill(&s_sp, 6, &cond) && cond == 3);
    /* 失败不写、不动版本：越界 / 轨别不符 / 空指针 */
    v0 = s_sp.version;
    ASSERT(!fm1_state_steps_set_synth(&s_sp, 64, &st) && !fm1_state_steps_set_synth(&s_sp, 5, NULL));
    ASSERT(!fm1_state_steps_set_synth(NULL, 5, &st) && !fm1_state_steps_set_extras(&s_sp, NULL, NULL, NULL));
    ASSERT(!fm1_state_steps_set_extras(NULL, NULL, &fill, NULL));
    ASSERT(s_sp.version == v0 && s_sp.refreshes == 1);
    steps_load(FM1_STATE_TRK_DRUM, 0);
    v0 = s_sp.version;
    ASSERT(!fm1_state_steps_set_synth(&s_sp, 5, &st) && !fm1_state_steps_set_drum(&s_sp, 5, NULL));
    hit = mk_drum(5, 0x0041u, 0x55555555u, 0xAAAAAAAAu);
    ASSERT(fm1_state_steps_set_drum(&s_sp, 5, &hit));
    ASSERT(s_sp.refreshes == 2 && s_sp.version == v0 + 2);
    ASSERT(fm1_state_steps_get_drum(&s_sp, 5, &d) && d.on == 0x41 && d.lvl == 0x55555555u);
}

static void test_steps_fail_and_bad_commit(void)
{
    fm1_state_steps_t before;
    edp_step_t st;
    int8_t nudge;
    uint8_t cond;

    memset(&s_sp, 0, sizeof s_sp);
    steps_load(0, 60);
    before = s_sp;
    ASSERT(!fm1_state_steps_commit(&s_sp, &(fm1_state_steps_data_t){.track = FM1_STATE_NTRK, .nstep = 64}));
    ASSERT(!fm1_state_steps_commit(&s_sp, &(fm1_state_steps_data_t){.track = 0, .nstep = 0}));
    ASSERT(!fm1_state_steps_commit(&s_sp, &(fm1_state_steps_data_t){.track = 0, .nstep = EDP_NSTEP_MAX + 1}));
    ASSERT(!fm1_state_steps_commit(&s_sp, NULL) && !fm1_state_steps_commit(NULL, &s_stage));
    ASSERT(memcmp(&s_sp, &before, sizeof s_sp) == 0);
    fm1_state_steps_fail(&s_sp);
    ASSERT(!s_sp.valid && s_sp.loads_failed == 1 && s_sp.loads_ok == 1);
    ASSERT(before.version + 2 == s_sp.version);
    ASSERT(!fm1_state_steps_current(&s_sp, 0) && !fm1_state_steps_get_synth(&s_sp, 0, &st));
    ASSERT(!fm1_state_steps_micro(&s_sp, 0, &nudge) && !fm1_state_steps_fill(&s_sp, 0, &cond));
    fm1_state_steps_fail(NULL);   /* 不崩 */
}

static void test_steps_track_change_and_reconcile(void)
{
    fm1_state_step_trig_t trig = {0};
    edp_step_t st;
    uint32_t seq;

    /* 选轨变化：壳每轮比 fm1_state_steps_current(sp, dev_sel)；不 curr ⇒ 整轨重读新轨 */
    memset(&s_sp, 0, sizeof s_sp);
    steps_load(1, 53);
    ASSERT(!fm1_state_steps_current(&s_sp, 2));
    steps_load(2, 41);
    ASSERT(s_sp.valid && s_sp.d.track == 2 && s_sp.loads_ok == 2);
    ASSERT(fm1_state_steps_current(&s_sp, 2) && !fm1_state_steps_current(&s_sp, 1));
    ASSERT(fm1_state_steps_get_synth(&s_sp, 0, &st) && st.note[0] == 41 && st.track == 2);
    ASSERT(!fm1_state_steps_current(NULL, 2));

    /* STEP_CHANGED(5)：单步重读（pending 位 5）+ extras；静默计时从这条 push 起算 */
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 5}, 1000);   /* v2：不带轨号 */
    ASSERT(trig.pending == 1ull << 5 && trig.quiet && !trig.full);
    ASSERT(!fm1_state_steps_trig_quiet(&trig, 1000 + FM1_STATE_STEP_QUIET_MS - 1));
    ASSERT(fm1_state_steps_trig_quiet(&trig, 1000 + FM1_STATE_STEP_QUIET_MS));
    /* 单步刷新完成只清已重读的那一位，对账仍挂着 */
    fm1_state_steps_trig_done(&trig, false, 0, 0, 1ull << 5);
    ASSERT(trig.pending == 0 && trig.quiet && trig.last_ms == 1000);
    /* 连续 push：计时后移（对账在最后一条 push 之后 1.2 s）*/
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 6}, 3000);
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 9}, 3100);
    ASSERT(trig.pending == ((1ull << 6) | (1ull << 9)) && !fm1_state_steps_trig_quiet(&trig, 4299));
    ASSERT(fm1_state_steps_trig_quiet(&trig, 4300));
    /* 整轨读完成（开始时 pending = 这两位，期间没有新 push）：全清 */
    fm1_state_steps_trig_done(&trig, true, trig.full_seq, (1ull << 6) | (1ull << 9), 0);
    ASSERT(trig.pending == 0 && !trig.quiet && !trig.full && !fm1_state_steps_trig_quiet(&trig, 99999));
    /* 整轨读完成，但装载期间又到了一条步 push（位 40）：那一位留着、对账仍挂着 */
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 6}, 5000);
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 40}, 5100);
    fm1_state_steps_trig_done(&trig, true, trig.full_seq, 1ull << 6, 0);
    ASSERT(trig.pending == (1ull << 40) && trig.quiet && trig.last_ms == 5100 && !trig.full);
    /* 单步刷新只重读位 40：其间到的位 41 不在 done 里，留着 */
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 41}, 6000);
    fm1_state_steps_trig_done(&trig, false, 0, 0, 1ull << 40);
    ASSERT(trig.pending == (1ull << 41) && trig.quiet);
    fm1_state_steps_trig_done(&trig, false, 0, 0, 1ull << 41);
    ASSERT(trig.pending == 0 && trig.quiet);      /* 单步刷新不清对账标记 */
    /* RELOAD push ⇒ 整轨（参数重载由 apply_push 的 need_reload 决定）；整轨读完成时一并清对账标记 */
    fm1_state_steps_trig_reload(&trig);
    ASSERT(trig.full && trig.quiet);
    fm1_state_steps_trig_done(&trig, true, trig.full_seq, 0, 0);
    ASSERT(!trig.full && !trig.quiet);
    /* 整轨装在飞时又来一条 RELOAD：这条请求不能被本次装载的完成吞掉（DI-96：±12 的最后一条 RELOAD 曾这样丢，
     * 步数据区卡在中途快照）；下一轮读完成才清 */
    fm1_state_steps_trig_reload(&trig);
    seq = trig.full_seq;
    fm1_state_steps_trig_reload(&trig);
    fm1_state_steps_trig_done(&trig, true, seq, 0, 0);
    ASSERT(trig.full);
    fm1_state_steps_trig_done(&trig, true, trig.full_seq, 0, 0);
    ASSERT(!trig.full);
    /* 同一竞态的他轨步 push 形态（装载期间跨轨 ⇒ full 重新置位）*/
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 3, .track = 0, .has_track = true}, 7000);
    seq = trig.full_seq;
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 4, .track = 0, .has_track = true}, 7100);
    fm1_state_steps_trig_done(&trig, true, seq, 0, 0);
    ASSERT(trig.full);
    fm1_state_steps_trig_done(&trig, true, trig.full_seq, 0, 0);
    ASSERT(!trig.full);
    fm1_state_steps_trig_reload(NULL);
    fm1_state_steps_trig_done(NULL, true, 0, 0, 0);
    ASSERT(!fm1_state_steps_trig_quiet(NULL, 0));
}

static void test_steps_trig_push_classification(void)
{
    fm1_state_step_trig_t trig = {0};
    edp_push_t p;

    memset(&s_sp, 0, sizeof s_sp);
    steps_load(2, 41);
    /* 不带轨号（v2）⇒ 本轨 */
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 63, .track = 2, .has_track = true}, 10);
    ASSERT(trig.pending == 1ull << 63 && !trig.full);
    /* 回显轨号越界（不可信）⇒ 当作不带轨号 */
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 0, .track = 200, .has_track = true}, 20);
    ASSERT(trig.pending == ((1ull << 63) | 1u) && !trig.full);
    /* 他轨的步 push（跨在选轨变化上）⇒ 整轨 */
    trig = (fm1_state_step_trig_t){0};
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 3, .track = 0, .has_track = true}, 30);
    ASSERT(trig.full && trig.pending == 0 && trig.quiet && trig.last_ms == 30);
    /* 下标越界 ⇒ 整轨 */
    trig = (fm1_state_step_trig_t){0};
    fm1_state_steps_trig_step(&trig, &s_sp, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 64, .track = 2, .has_track = true}, 40);
    ASSERT(trig.full && trig.pending == 0 && trig.last_ms == 40);
    /* 步数据区还没装载（nstep 0）⇒ 整轨；空指针不崩 */
    trig = (fm1_state_step_trig_t){0};
    fm1_state_steps_trig_step(&trig, &(fm1_state_steps_t){0}, &(edp_push_t){.cmd = EDP_CMD_STEP_CHANGED, .a0 = 1, .track = 2, .has_track = true}, 50);
    ASSERT(trig.full);
    trig = (fm1_state_step_trig_t){0};
    fm1_state_steps_trig_step(&trig, &s_sp, NULL, 60);
    ASSERT(trig.full && trig.last_ms == 60);
    fm1_state_steps_trig_step(&trig, NULL, &p, 70);
    fm1_state_steps_trig_step(NULL, &s_sp, &p, 80);
    ASSERT(trig.full);
}

static void test_self_reload_window(void)
{
    bool armed = false;

    /* 没标记 ⇒ 外源 */
    ASSERT(!fm1_state_self_reload_take(&armed, 1000, 1500) && !armed);
    ASSERT(!fm1_state_self_reload_take(NULL, 1000, 1500));
    /* 窗内的第一条 RELOAD 取走标记；紧接着的第二条按外源 */
    armed = true;
    ASSERT(fm1_state_self_reload_take(&armed, 1000, 1000 + FM1_STATE_SELF_RELOAD_MS - 1) && !armed);
    ASSERT(!fm1_state_self_reload_take(&armed, 1000, 1500));
    /* 超窗 ⇒ 外源，且标记作废（不会被更晚的 RELOAD 取走）*/
    armed = true;
    ASSERT(!fm1_state_self_reload_take(&armed, 1000, 1000 + FM1_STATE_SELF_RELOAD_MS) && !armed);
    armed = true;
    ASSERT(fm1_state_self_reload_take(&armed, 0xFFFFF000u, 100) && !armed);     /* 毫秒回绕：差值按无符号算 */
    armed = true;
    ASSERT(fm1_state_self_reload_take(&armed, 0xFFFFFF00u, 300) && !armed);
}

static void test_steps_copy_consistency(void)
{
    static fm1_state_steps_t copy;
    fm1_state_steps_t keep;

    memset(&s_sp, 0, sizeof s_sp);
    steps_load(1, 53);
    memset(&copy, 0xAA, sizeof copy);
    ASSERT(fm1_state_steps_copy(&s_sp, &copy));
    ASSERT(memcmp(&copy, &s_sp, sizeof copy) == 0 && copy.valid && copy.version == s_sp.version);
    keep = copy;
    s_sp.version++;
    ASSERT(!fm1_state_steps_copy(&s_sp, &copy) && memcmp(&copy, &keep, sizeof keep) == 0);   /* 写入中不写出参 */
    s_sp.version++;
    ASSERT(fm1_state_steps_copy(&s_sp, &copy));
    ASSERT(!fm1_state_steps_copy(&s_sp, NULL) && !fm1_state_steps_copy(NULL, &copy));
}

static fm1_state_steps_t s_shared_steps;
static fm1_state_steps_data_t s_shared_data[2];

static void *steps_writer_thread(void *arg)
{
    (void)arg;
    int flip = 0;
    while (s_writer_run) {
        fm1_state_steps_commit(&s_shared_steps, &s_shared_data[flip]);
        flip = !flip;
        sched_yield(); /* 让读线程落进两次提交之间的偶数窗口（否则整份 1.1KB 的提交背靠背，读方几乎总撞上写入中）*/
    }
    return NULL;
}

static void test_steps_copy_under_concurrent_writer(void)
{
    /* 写线程在两份整轨数据之间来回提交（基音 53 ↔ 61、micro −5 ↔ 31）；读到的副本必须是一整份 */
    pthread_t th;
    static fm1_state_steps_t copy;
    int ok = 0, busy = 0, torn = 0;

    for (int k = 0; k < 2; k++) {
        memset(&s_shared_data[k], 0, sizeof s_shared_data[k]);
        s_shared_data[k].track = 1;
        s_shared_data[k].nstep = EDP_NSTEP_MAX;
        for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
            s_shared_data[k].synth[i] = mk_step(1, (uint8_t)i, 4, k ? 61 : 53, EDP_ST_NOTE, 0, 96, 0, 0, 0);
        }
        s_shared_data[k].micro = mk_micro(1, k ? 31 : -5);
        s_shared_data[k].locks = mk_lock(1, 0, NULL);
    }
    memset(&s_shared_steps, 0, sizeof s_shared_steps);
    s_writer_run = 1;
    ASSERT(pthread_create(&th, NULL, steps_writer_thread, NULL) == 0);
    for (int i = 0; i < 20000; i++) {
        if (!fm1_state_steps_copy(&s_shared_steps, &copy)) {
            busy++;
            continue;
        }
        if (copy.loads_ok == 0) continue;   /* 写线程起来之前的空区 */
        ok++;
        if ((copy.version & 1u) != 0) torn++;
        const uint8_t n0 = copy.d.synth[0].note[0];   /* 基音：数据集 A = 53、B = 61；每步 = 基音, +4, +8, +12 */
        const int8_t m0 = copy.d.micro.all[0];        /* 数据集 A = −5、B = 31；第 k 步 = m0 + k % 3 */
        for (unsigned k = 0; k < EDP_NSTEP_MAX; k++) {
            if (copy.d.synth[k].note[0] != n0 || copy.d.synth[k].note[3] != (uint8_t)(n0 + 12) || copy.d.synth[k].idx != k) torn++;
            if (copy.d.micro.all[k] != (int8_t)(m0 + (int8_t)(k % 3))) torn++;
        }
        /* 步与 micro 必须出自同一份：基音 53 ↔ −5、61 ↔ 31 */
        if ((n0 != 53 && n0 != 61) || (n0 == 53) != (m0 == -5)) torn++;
    }
    s_writer_run = 0;
    pthread_join(th, NULL);
    printf("  step copies ok=%d busy=%d torn=%d\n", ok, busy, torn);
    ASSERT(ok > 0);
    ASSERT(torn == 0);
}

/* 5D-1a Task 4：Late 草稿仓（fm1_draft.c）——Now/Late 开关、按轨草稿、从步数据源播种、读口优先草稿、CLEAR、丢弃。 */
static void test_draft_store(void)
{
    fm1_draft_t dr;
    fm1_state_steps_t src;
    fm1_state_steps_data_t copy;
    const fm1_state_steps_data_t *cur = NULL;
    edp_step_t st;
    edp_drum_step_t ds;

    fm1_draft_init(&dr);
    ASSERT(!dr.late && fm1_draft_mask(&dr) == 0 && fm1_draft_mask(NULL) == 0);
    ASSERT(!fm1_draft_get(&dr, 3, &copy) && !fm1_draft_ignores_step_push(&dr, 3));
    ASSERT(!fm1_draft_put(&dr, NULL, 3, 0, NULL, &ds)); /* Now：不产生草稿 */

    /* 步数据源 = 鼓轨；Late 下第一次写从它播种：步 5 原本有 KICK+SNARE，写后只剩给的位图 */
    memset(&src, 0, sizeof src);
    steps_load(FM1_STATE_TRK_DRUM, 0);
    src = s_sp;
    fm1_draft_set_late(&dr, true);
    ASSERT(dr.late);
    ds = (edp_drum_step_t){.on = 0x0004, .lvl = 1u << 4};
    ASSERT(fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, 5, NULL, &ds));
    ASSERT(fm1_draft_mask(&dr) == 0x08);
    ASSERT(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy) && copy.track == FM1_STATE_TRK_DRUM &&
           copy.nstep == EDP_NSTEP_MAX);
    ASSERT(copy.drum[5].on == 0x0004 && copy.drum[5].lvl == 1u << 4);
    ASSERT(copy.drum[0].on == s_stage.drum[0].on); /* 其余步 = 播种时的源 */
    ASSERT(fm1_state_steps_get_drum(&src, 5, &ds) && ds.on == 0x0021); /* 源不动 */
    ASSERT(fm1_draft_ignores_step_push(&dr, FM1_STATE_TRK_DRUM));
    fm1_draft_set_late(&dr, false);
    ASSERT(!fm1_draft_ignores_step_push(&dr, FM1_STATE_TRK_DRUM)); /* 有草稿但已回 Now：不忽略 */
    fm1_draft_set_late(&dr, true);
    ASSERT(!fm1_draft_ignores_step_push(&dr, 2) && !fm1_draft_ignores_step_push(&dr, FM1_STATE_NTRK));

    /* 「当前步数据」：有草稿 ⇒ 草稿；否则 ⇒ 源（须是该轨的有效数据） */
    ASSERT(fm1_draft_current(&dr, &src, FM1_STATE_TRK_DRUM, &cur) && cur == &dr.t[3].d);
    /* 有草稿 ⇒ 不需要源；没草稿的轨 2 取不到（源里装的是鼓轨）*/
    ASSERT(fm1_draft_current(&dr, NULL, FM1_STATE_TRK_DRUM, &cur) && cur == &dr.t[3].d);
    ASSERT(!fm1_draft_current(&dr, &src, 2, &cur) && !fm1_draft_current(&dr, NULL, 2, &cur));

    /* 第二次写不改已写的步；轨别不符 / 越界 / 两个载荷都给 ⇒ 不写 */
    ds = (edp_drum_step_t){.on = 0x0100};
    ASSERT(fm1_draft_put(&dr, NULL, FM1_STATE_TRK_DRUM, 8, NULL, &ds)); /* 已有草稿：不再需要源 */
    ASSERT(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy) && copy.drum[8].on == 0x0100 && copy.drum[5].on == 0x0004);
    ASSERT(!fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, EDP_NSTEP_MAX, NULL, &ds));
    ASSERT(!fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, 9, &st, NULL));
    ASSERT(!fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, 9, &st, &ds));
    ASSERT(!fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, 9, NULL, NULL));
    ASSERT(!fm1_draft_put(&dr, &src, FM1_STATE_NTRK, 9, NULL, &ds));
    /* 夹具里每一步都有击打（on = 1 << (i & 15)）：步 9 仍是播种时的值 = 上面几条非法写一条都没落地 */
    ASSERT(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy) && copy.drum[9].on == s_stage.drum[9].on);

    /* 合成轨：源换成轨 2 才能播种；草稿按轨各存一份 */
    steps_load(2, 41);
    src = s_sp;
    ASSERT(fm1_draft_current(&dr, &src, 2, &cur) && cur == &src.d); /* 还没有草稿 ⇒ 源（轨 2）*/
    ASSERT(!fm1_draft_current(&dr, &src, 1, &cur) && !fm1_draft_current(&dr, NULL, 2, &cur));
    st = (edp_step_t){.n = 1, .note = {60}, .time = EDP_ST_NOTE, .vel = 100};
    ASSERT(!fm1_draft_put(&dr, &src, 1, 0, &st, NULL)); /* 源是轨 2 */
    ASSERT(fm1_draft_put(&dr, &src, 2, 10, &st, NULL));
    ASSERT(fm1_draft_mask(&dr) == 0x0C);
    ASSERT(fm1_draft_get(&dr, 2, &copy) && copy.synth[10].n == 1 && copy.synth[0].note[0] == 41);
    ASSERT(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy) && copy.drum[5].on == 0x0004);

    /* CLEAR：LEN 内非空的步置空、LEN 之外不动、返回清掉的步数；没有草稿时先播种 */
    ASSERT(fm1_draft_clear(&dr, &src, 2, 16) == 16); /* 轨 2 的 16 步全是四音 NOTE */
    ASSERT(fm1_draft_get(&dr, 2, &copy) && copy.synth[10].n == 0 && copy.synth[10].time == EDP_ST_REST &&
           copy.synth[15].n == 0);
    ASSERT(copy.synth[16].n == 4 && copy.synth[63].n == 4);
    ASSERT(fm1_draft_clear(&dr, &src, 2, 16) == 0);
    ASSERT(fm1_draft_clear(&dr, &src, 2, 200) == 48); /* len 钳到 nstep：17..63 */
    ASSERT(fm1_draft_get(&dr, 2, &copy) && copy.synth[63].n == 0);
    ASSERT(fm1_draft_clear(&dr, &src, FM1_STATE_TRK_DRUM, 8) == 8);
    ASSERT(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy) && copy.drum[5].on == 0 && copy.drum[8].on == 0x0100);
    ASSERT(fm1_draft_clear(&dr, NULL, 2, 16) == 0 && fm1_draft_clear(NULL, &src, 2, 16) == 0);
    fm1_draft_set_late(&dr, false);
    ASSERT(fm1_draft_clear(&dr, &src, 2, 16) == 0 && !fm1_draft_put(&dr, &src, 2, 0, &st, NULL));
    fm1_draft_set_late(&dr, true);

    /* 丢弃：一条轨 / 全部（init）；无草稿的轨回 false */
    ASSERT(fm1_draft_drop(&dr, 2) && fm1_draft_mask(&dr) == 0x08);
    ASSERT(!fm1_draft_drop(&dr, 2) && !fm1_draft_drop(&dr, FM1_STATE_NTRK) && !fm1_draft_drop(NULL, 0));
    ASSERT(!fm1_draft_get(&dr, 2, &copy));
    fm1_draft_init(&dr);
    ASSERT(!dr.late && fm1_draft_mask(&dr) == 0);
    ASSERT(!fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy));
    fm1_draft_init(NULL);
    fm1_draft_set_late(NULL, true);
}

/* Late 下对**本来就空**的图案 CLEAR：没有草稿的轨播种后一步都没清 ⇒ 不留幻影草稿（5D-1a 评审 M2：
 * 幻影会让 SEND / Store→Live 对话框把它当成未发送的改动）；清掉了步 ⇒ 草稿照常留下；已有草稿的轨
 * （用户之前编辑出来的）再 CLEAR 到全空也留着。 */
static void test_draft_clear_empty_no_phantom(void)
{
    fm1_draft_t dr;
    fm1_state_steps_t empty = {0}, rest = {0};
    fm1_state_steps_data_t d = {.track = FM1_STATE_TRK_DRUM, .nstep = EDP_NSTEP_MAX}, copy;
    const edp_drum_step_t hit = {.on = 0x0008};

    /* 鼓轨：全空图案 ⇒ 0 步、无草稿（播种出来的随即丢弃）*/
    ASSERT(fm1_state_steps_commit(&empty, &d));
    fm1_draft_init(&dr);
    fm1_draft_set_late(&dr, true);
    ASSERT(fm1_draft_clear(&dr, &empty, FM1_STATE_TRK_DRUM, 16) == 0);
    ASSERT(fm1_draft_clear(&dr, &empty, FM1_STATE_TRK_DRUM, 200) == 0);
    ASSERT(fm1_draft_mask(&dr) == 0 && !fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy));
    ASSERT(!fm1_draft_ignores_step_push(&dr, FM1_STATE_TRK_DRUM)); /* 没有草稿 ⇒ 设备的步 push 照常重读 */

    /* 合成轨：空步 = 休止步（n=0、time=REST；synth / drum 是 union，另起一份源）⇒ 同样不留草稿 */
    d.track = 2;
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) d.synth[i] = (edp_step_t){.time = EDP_ST_REST};
    ASSERT(fm1_state_steps_commit(&rest, &d));
    ASSERT(fm1_draft_clear(&dr, &rest, 2, EDP_NSTEP_MAX) == 0);
    ASSERT(fm1_draft_mask(&dr) == 0);

    /* LEN 之内有一个非空步 ⇒ 清掉它、草稿留下（与设备不同了）*/
    empty.d.drum[3] = hit;
    ASSERT(fm1_draft_clear(&dr, &empty, FM1_STATE_TRK_DRUM, 8) == 1);
    ASSERT(fm1_draft_mask(&dr) == 0x08);
    ASSERT(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy) && copy.drum[3].on == 0);
    /* 已有草稿再 CLEAR：本来就空 ⇒ 0 步，草稿留着 */
    ASSERT(fm1_draft_clear(&dr, NULL, FM1_STATE_TRK_DRUM, 8) == 0);
    ASSERT(fm1_draft_mask(&dr) == 0x08);

    /* 非空步在 LEN 之外：播种后没清掉 ⇒ 不留草稿 */
    fm1_draft_init(&dr);
    fm1_draft_set_late(&dr, true);
    empty.d.drum[3] = (edp_drum_step_t){0};
    empty.d.drum[20] = hit;
    ASSERT(fm1_draft_clear(&dr, &empty, FM1_STATE_TRK_DRUM, 16) == 0);
    ASSERT(fm1_draft_mask(&dr) == 0);
}

/* 5D-1b Task 5：草稿的「基底已变」标记（base_changed）——非自源 RELOAD push 落下时给**每条有草稿的轨**置位
 * （RELOAD = 设备整份状态重载过：载入 section / 换预置都改全部轨的图案，不只是 push 里那个选中轨）；
 * 自源 RELOAD（op 8 之后）不置位。清除三条路：SEND 成功后的 drop、fm1_drafts_discard（= init）、重新播种；
 * op 8 作用在有草稿的轨上 ⇒ 该轨草稿同样标基底已变（设备图案已改、草稿还是旧的）。 */
static void test_draft_base_changed(void)
{
    fm1_draft_t dr;
    fm1_state_steps_t src;
    fm1_state_steps_data_t copy;
    const edp_drum_step_t hit4 = {.on = 0x0004}, hit8 = {.on = 0x0008};
    const edp_step_t note = {.n = 1, .time = EDP_ST_NOTE, .note = {60, 0, 0, 0}};

    fm1_draft_init(&dr);
    ASSERT(fm1_draft_reload_mask(&dr) == 0 && fm1_draft_reload_mask(NULL) == 0);
    ASSERT(!fm1_draft_mark_stale(NULL, 0));
    fm1_draft_reload(NULL, false); /* NULL 无操作 */

    /* 轨 3（鼓）与轨 0（合成）各一条草稿 */
    memset(&src, 0, sizeof src);
    steps_load(FM1_STATE_TRK_DRUM, 0);
    src = s_sp;
    fm1_draft_set_late(&dr, true);
    ASSERT(fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, 5, NULL, &hit4));
    steps_load(0, 0);
    src = s_sp;
    ASSERT(fm1_draft_put(&dr, &src, 0, 5, &note, NULL));
    ASSERT(fm1_draft_mask(&dr) == 0x09);
    ASSERT(fm1_draft_reload_mask(&dr) == 0);

    /* 自源 RELOAD（op 8 之后）：不置位；非自源：有草稿的轨**全部**置位，没草稿的轨 1 / 2 不置 */
    fm1_draft_reload(&dr, true);
    ASSERT(fm1_draft_reload_mask(&dr) == 0);
    fm1_draft_reload(&dr, false);
    ASSERT(fm1_draft_reload_mask(&dr) == 0x09);
    ASSERT(dr.t[0].base_changed && dr.t[3].base_changed && !dr.t[1].base_changed && !dr.t[2].base_changed);
    /* 草稿内容与读口不受标记影响 */
    ASSERT(fm1_draft_get(&dr, 3, &copy) && copy.drum[5].on == 0x0004);
    ASSERT(fm1_draft_get(&dr, 0, &copy) && copy.synth[5].note[0] == 60);
    /* 置位幂等；没草稿的轨无可标 */
    ASSERT(fm1_draft_reload_mask(&dr) == 0x09);
    ASSERT(!fm1_draft_mark_stale(&dr, 1) && !fm1_draft_mark_stale(&dr, 9));

    /* op 8 作用在有草稿的轨上：只给这一轨置位（设备图案已改、草稿还是旧的）*/
    fm1_draft_init(&dr);
    fm1_draft_set_late(&dr, true);
    steps_load(FM1_STATE_TRK_DRUM, 0);
    src = s_sp;
    ASSERT(fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, 5, NULL, &hit4));
    ASSERT(fm1_draft_mark_stale(&dr, FM1_STATE_TRK_DRUM));
    ASSERT(fm1_draft_mark_stale(&dr, FM1_STATE_TRK_DRUM));
    ASSERT(fm1_draft_reload_mask(&dr) == 0x08);

    /* 清除 1：SEND 成功后的 drop ⇒ 草稿连同标记一起没；重新播种出来的草稿标记是清的 */
    ASSERT(fm1_draft_drop(&dr, 3));
    ASSERT(fm1_draft_reload_mask(&dr) == 0);
    ASSERT(fm1_draft_put(&dr, &src, FM1_STATE_TRK_DRUM, 5, NULL, &hit8));
    ASSERT(fm1_draft_reload_mask(&dr) == 0);
    fm1_draft_reload(&dr, false);
    ASSERT(fm1_draft_reload_mask(&dr) == 0x08);

    /* 清除 2：fm1_drafts_discard（= fm1_draft_init）⇒ 回 Now、无草稿、无标记 */
    fm1_draft_init(&dr);
    ASSERT(fm1_draft_reload_mask(&dr) == 0 && !dr.t[3].base_changed && !dr.late && fm1_draft_mask(&dr) == 0);
}

/* 自源 RELOAD 的 extra 信用窗（Task 5 评审 Important 2）：同一组 op 8 的后续 RELOAD 由计数接住，但信用只在
 * FM1_STATE_SELF_EXTRA_MS（请求毫秒级完成）内有效——超时的短窗 + 残留计数不得吞掉 5 s 内真实的外部 RELOAD；
 * 主标记本身仍是单发、5 s 窗（fm1_state_self_reload_take 的既有语义）。 */
static void test_self_reload_extra_window(void)
{
    bool armed;
    uint8_t extra;

    ASSERT(!fm1_state_self_reload_take_ext(NULL, 0, &extra, 10));
    ASSERT(!fm1_state_self_reload_take_ext(&armed, 0, NULL, 10));

    /* 组里 3 条 op 8 ⇒ 标 3 次 = 主标记 + 2 个信用：三条 push 都自源，第四条外源 */
    armed = true, extra = 2;
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1010) && armed && extra == 1);
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1020) && armed && extra == 0);
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1030) && !armed && extra == 0);
    ASSERT(!fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1040));

    /* 信用过期（合并的 push / 超时丢弃的 op 8 留下的）：下一条 push 只拿到主标记那一次，再下一条就是外源——
     * 外部重载照样置 need_reload / base_changed（调用方按返回 false 处理）*/
    armed = true, extra = 1;
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1000 + FM1_STATE_SELF_EXTRA_MS) && !armed && extra == 0);
    ASSERT(!fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1400));
    armed = true, extra = 3;
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1100) && armed && extra == 2); /* 短窗内 */
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1100 + FM1_STATE_SELF_EXTRA_MS) && !armed && extra == 0);
    ASSERT(!fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1500));
    /* 残留信用不跨组：下一次 mark 把它清零（窗口内再次 mark 的路径在 fm1_state_task，这里只验判定的输入形态）*/
    armed = true, extra = 5;
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1010) && armed && extra == 4);

    /* 主窗口过期：信用再多也一律作废 */
    armed = true, extra = 2;
    ASSERT(!fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1000 + FM1_STATE_SELF_RELOAD_MS) && !armed && extra == 0);
    /* 毫秒回绕 */
    armed = true, extra = 1;
    ASSERT(fm1_state_self_reload_take_ext(&armed, UINT32_MAX - 100u, &extra, 50) && armed && extra == 0);
    ASSERT(fm1_state_self_reload_take_ext(&armed, UINT32_MAX - 100u, &extra, 60) && !armed);
    /* 没有信用 = 既有单发语义 */
    armed = true, extra = 0;
    ASSERT(fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1001) && !armed);
    ASSERT(!fm1_state_self_reload_take_ext(&armed, 1000, &extra, 1002));
}

static sloop_song_config_t song_fixture(void)
{
    sloop_song_config_t cfg = {.count = 3, .loop = 1};
    for (uint8_t i = 0; i < SLOOP_SONG_ENTRIES; i++) {
        cfg.entry[i].scene = (uint8_t)(i % 4u);
        cfg.entry[i].bars = (uint8_t)(i + 1u);
    }
    return cfg;
}

static void song_object(uint8_t *object, size_t len, const sloop_song_config_t *cfg)
{
    memset(object, 0, len);
    for (size_t i = 0; i < len; i++) object[i] = (uint8_t)(0x80u + i * 3u);
    object[0] = 0x33; object[1] = 0x52; object[2] = 0x45; object[3] = 0x50;
    ASSERT(fm1_song_encode(object, len, cfg));
}

static fm1_result_t song_list_result(const uint8_t *object, uint32_t len)
{
    fm1_result_t res = {.ok = true};
    res.u.bk.cmd = EDP_CMD_BK_LIST;
    res.u.bk.list.count = 1;
    res.u.bk.list.obj[0] = (edp_bk_obj_t){.id = FM1_SONG_SETTINGS_ID, .len = len,
                                         .crc = object != NULL ? fm1_song_crc32(object, len) : 0u};
    return res;
}

static fm1_result_t song_get_result(const sync_req_t *req, const uint8_t *object, uint32_t len)
{
    fm1_result_t res = {.ok = true};
    uint32_t off = (uint32_t)req->arg[0] | (uint32_t)req->arg[1] << 7 | (uint32_t)req->arg[2] << 14;
    res.u.bk.cmd = EDP_CMD_BK_GET;
    res.u.bk.get.id = FM1_SONG_SETTINGS_ID;
    res.u.bk.get.off = off;
    res.u.bk.get.count = (uint16_t)req->value;
    res.u.bk.get.data_len = (size_t)req->value;
    ASSERT(off + (uint32_t)req->value <= len);
    memcpy(res.u.bk.get.data, object + off, (size_t)req->value);
    return res;
}

static void song_reply(fm1_song_t *song, sync_req_t *req, fm1_result_t *res)
{
    ASSERT(fm1_song_result(song, req, res));
}

static void test_song_crc32(void)
{
    ASSERT(fm1_song_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);
    ASSERT(fm1_song_crc32((const uint8_t *)"", 0) == 0u);
    ASSERT(fm1_song_crc32(NULL, 0) == 0u);
    ASSERT(fm1_song_crc32(NULL, 1) == 0u);
}

static void test_song_codec(void)
{
    uint8_t object[FM1_SONG_SETTINGS_LEN], before[FM1_SONG_SETTINGS_LEN];
    sloop_song_config_t cfg = song_fixture(), back, expected = cfg;
    for (uint8_t i = cfg.count; i < SLOOP_SONG_ENTRIES; i++) {
        expected.entry[i].scene = (uint8_t)(i % 4u);
        expected.entry[i].bars = 4;
    }
    for (uint8_t i = 0; i < SLOOP_SONG_ENTRIES; i++) {
        object[i] = 0; /* deterministic unused storage before the fixture fills it */
    }
    song_object(object, sizeof object, &cfg);
    ASSERT(fm1_song_decode(object, sizeof object, &back) && memcmp(&expected, &back, sizeof cfg) == 0);
    ASSERT(fm1_song_decode(object, FM1_SONG_SETTINGS_LEN_V22, &back));
    back = cfg;
    back.count = 0;
    ASSERT(!fm1_song_config_valid(&back) && !fm1_song_decode(object, 83, &back));
    back = cfg;
    back.count = 17;
    ASSERT(!fm1_song_config_valid(&back));
    back = cfg;
    back.loop = 2;
    ASSERT(!fm1_song_config_valid(&back));
    back = cfg;
    back.entry[0].scene = 4;
    ASSERT(!fm1_song_config_valid(&back));
    back = cfg;
    back.entry[0].bars = 0;
    ASSERT(!fm1_song_config_valid(&back));
    back = cfg;
    back.entry[0].bars = 65;
    ASSERT(!fm1_song_config_valid(&back));
    memcpy(before, object, sizeof object);
    back = cfg;
    back.loop = 0;
    back.count = 2;
    ASSERT(fm1_song_encode(object, sizeof object, &back));
    ASSERT(object[48] == 2 && object[49] == 0 && object[50] == 0 && object[51] == 0);
    for (uint8_t i = 2; i < SLOOP_SONG_ENTRIES; i++) {
        ASSERT(object[52 + 2 * i] == i % 4 && object[53 + 2 * i] == 4);
    }
    ASSERT(memcmp(object, before, 48) == 0 && memcmp(object + 84, before + 84, 4) == 0);
    object[0] ^= 1;
    ASSERT(!fm1_song_decode(object, sizeof object, &back));
    object[0] ^= 1;
    object[48] = 0;
    ASSERT(!fm1_song_decode(object, sizeof object, &back));
    ASSERT(!fm1_song_encode(object, 85, &cfg) && !fm1_song_encode(object, sizeof object, NULL));
}

static void test_song_refresh_requests(void)
{
    fm1_song_t song;
    sync_req_t req;
    fm1_result_t res;
    uint8_t object[FM1_SONG_SETTINGS_LEN];
    sloop_song_config_t cfg = song_fixture();

    song_object(object, sizeof object, &cfg);
    for (uint8_t i = cfg.count; i < SLOOP_SONG_ENTRIES; i++) {
        cfg.entry[i].scene = (uint8_t)(i % 4u);
        cfg.entry[i].bars = 4;
    }
    fm1_song_init(&song);
    ASSERT(song.phase == FM1_SONG_IDLE && !song.valid && !fm1_song_request(&song, &req));
    ASSERT(fm1_song_start_refresh(&song) && !fm1_song_start_refresh(&song));
    ASSERT(fm1_song_busy(&song)); /* 刷新也算忙：写入口同一条件拒绝 */
    ASSERT(!fm1_song_start_write(&song, &cfg));
    ASSERT(fm1_song_request(&song, &req) && song.awaiting);
    ASSERT(req.kind == SYNC_REQ_BK && req.scope == SYNC_BK_LIST && req.flags == SYNC_REQ_NO_RETRY);
    ASSERT(!fm1_song_request(&song, &req)); /* one outstanding request */
    res = song_list_result(object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_GET && req.id == 1 && req.value == 88);
    ASSERT(req.arg[0] == 0 && req.arg[1] == 0 && req.arg[2] == 0 && req.payload == NULL);
    res = song_get_result(&req, object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(song.phase == FM1_SONG_IDLE && song.valid && song.rc == 0 && memcmp(&song.config, &cfg, sizeof cfg) == 0);

    /* bad object: no write and no abort, previous effective copy stays readable */
    cfg.count = 0; /* const-cast free local check below uses a separate invalid request */
    ASSERT(fm1_song_start_refresh(&song));
    ASSERT(fm1_song_request(&song, &req));
    res = song_list_result(NULL, 85);
    song_reply(&song, &req, &res);
    ASSERT(song.phase == FM1_SONG_IDLE && song.rc == 2 && song.valid);

    /* CRC 与 BK_LIST 不符：解码前 fail closed（不当作有效对象发布） */
    ASSERT(fm1_song_start_refresh(&song));
    ASSERT(fm1_song_request(&song, &req));
    cfg.count = 3;
    song_object(object, sizeof object, &cfg);
    res = song_list_result(object, sizeof object);
    res.u.bk.list.obj[0].crc ^= 1u;
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_GET);
    res = song_get_result(&req, object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(song.phase == FM1_SONG_IDLE && song.rc == 2);
}

static void test_song_write_sequence(void)
{
    fm1_song_t song;
    sync_req_t req;
    fm1_result_t res;
    uint8_t object[FM1_SONG_SETTINGS_LEN], original[FM1_SONG_SETTINGS_LEN];
    sloop_song_config_t old = song_fixture(), next = old;

    next.count = 2;
    next.loop = 0;
    next.entry[0].scene = 3;
    next.entry[0].bars = 64;
    next.entry[1].scene = 2;
    next.entry[1].bars = 1;
    song_object(object, sizeof object, &old);
    memcpy(original, object, sizeof object);
    fm1_song_init(&song);
    ASSERT(fm1_song_start_write(&song, &next));
    ASSERT(fm1_song_busy(&song));
    ASSERT(!fm1_song_start_write(&song, &next) && !fm1_song_start_refresh(&song));

    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_LIST);
    res = song_list_result(original, sizeof original);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_GET);
    res = song_get_result(&req, original, sizeof original);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_BEGIN);
    ASSERT(req.payload == &song.begin && song.begin.len == sizeof object);
    ASSERT(song.begin.crc == fm1_song_crc32(song.object, sizeof object));
    res = (fm1_result_t){.ok = true};
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_DATA && req.value == 88);
    ASSERT(req.payload == song.object && req.flags == 0);
    ASSERT(memcmp(song.object, original, 48) == 0 && memcmp(song.object + 84, original + 84, 4) == 0);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_END);
    ASSERT(req.value == SYNC_BK_COMMIT && req.flags == SYNC_REQ_NO_RETRY);
    song_reply(&song, &req, &res);
    ASSERT(song.reread && fm1_song_request(&song, &req) && req.scope == SYNC_BK_LIST);
    res = song_list_result(song.object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_GET);
    res = song_get_result(&req, song.object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(song.phase == FM1_SONG_IDLE && song.valid && !fm1_song_busy(&song) && song.rc == 0);
    ASSERT(fm1_song_config_valid(&song.config) && song.config.count == 2 && song.config.entry[0].scene == 3 &&
           song.config.entry[0].bars == 64);
}

static void test_song_abort_and_reject(void)
{
    fm1_song_t song;
    sync_req_t req;
    fm1_result_t res;
    uint8_t object[FM1_SONG_SETTINGS_LEN];
    const sloop_song_config_t cfg = song_fixture();
    sloop_song_config_t bad = cfg;

    bad.count = 0;
    fm1_song_init(&song);
    ASSERT(!fm1_song_start_write(&song, &bad) && !fm1_song_start_write(&song, NULL));
    song_object(object, sizeof object, &cfg);
    ASSERT(fm1_song_start_write(&song, &cfg));
    ASSERT(fm1_song_request(&song, &req));
    res = song_list_result(object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req));
    res = song_get_result(&req, object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_BEGIN);
    res = (fm1_result_t){.ok = true};
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_DATA);
    res = (fm1_result_t){.ok = true, .byte = 4};
    song_reply(&song, &req, &res);
    ASSERT(song.rc == 4 && fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_END &&
           req.value == SYNC_BK_ABORT && (req.flags & SYNC_REQ_NO_RETRY));
    res = (fm1_result_t){.ok = true};
    song_reply(&song, &req, &res);
    ASSERT(song.phase == FM1_SONG_IDLE && song.rc == 4 && !song.valid && !fm1_song_busy(&song));

    /* Transport failure also aborts after begin; rc=0xFF distinguishes it from a device BK rc. */
    ASSERT(fm1_song_start_write(&song, &cfg));
    ASSERT(fm1_song_request(&song, &req));
    res = song_list_result(object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req));
    res = song_get_result(&req, object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_BEGIN);
    res = (fm1_result_t){.ok = true};
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req));
    res = (fm1_result_t){.ok = false, .err = FM1_RES_ERR_TIMEOUT};
    song_reply(&song, &req, &res);
    ASSERT(song.rc == FM1_SONG_RC_TRANSPORT && fm1_song_request(&song, &req) && req.value == SYNC_BK_ABORT);
    fm1_song_request_failed(&song);
    ASSERT(song.phase == FM1_SONG_IDLE && song.rc == FM1_SONG_RC_TRANSPORT);
}

static void test_song_cancel_and_link_down(void)
{
    fm1_song_t song;
    sync_req_t req;
    fm1_result_t res;
    uint8_t object[FM1_SONG_SETTINGS_LEN];
    const sloop_song_config_t cfg = song_fixture();

    song_object(object, sizeof object, &cfg);
    fm1_song_init(&song);
    /* 未提交（LIST）：丢弃即回 IDLE，已入队的回执不再被认领 */
    ASSERT(fm1_song_start_write(&song, &cfg));
    ASSERT(fm1_song_busy(&song));
    fm1_song_cancel(&song);
    ASSERT(song.phase == FM1_SONG_IDLE && !fm1_song_busy(&song) && song.rc == FM1_SONG_RC_CANCELLED);

    /* 已 begin：改为 ABORT，abort 回执后回 IDLE */
    ASSERT(fm1_song_start_write(&song, &cfg));
    ASSERT(fm1_song_request(&song, &req));
    res = song_list_result(object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req));
    res = song_get_result(&req, object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_BEGIN);
    fm1_song_cancel(&song);
    ASSERT(song.phase == FM1_SONG_PUT_ABORT && song.rc == FM1_SONG_RC_CANCELLED);
    fm1_song_cancel(&song); /* 重复取消：abort 已登记，不再清 awaiting */
    ASSERT(song.phase == FM1_SONG_PUT_ABORT);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_END &&
           req.value == SYNC_BK_ABORT && (req.flags & SYNC_REQ_NO_RETRY));
    res = (fm1_result_t){.ok = true};
    song_reply(&song, &req, &res);
    ASSERT(song.phase == FM1_SONG_IDLE && song.rc == FM1_SONG_RC_CANCELLED);

    /* commit 已在飞：不能撤回，取消不动状态 */
    ASSERT(fm1_song_start_write(&song, &cfg));
    ASSERT(fm1_song_request(&song, &req));
    res = song_list_result(object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req));
    res = song_get_result(&req, object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_BEGIN);
    res = (fm1_result_t){.ok = true};
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_DATA);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_PUT_END && req.value == SYNC_BK_COMMIT);
    fm1_song_cancel(&song);
    ASSERT(song.phase == FM1_SONG_PUT_COMMIT && song.awaiting);
    res = (fm1_result_t){.ok = true};
    song_reply(&song, &req, &res);
    ASSERT(song.reread && song.phase == FM1_SONG_LIST);
    fm1_song_cancel(&song); /* 已提交、正在重读：同样不撤回 */
    ASSERT(song.phase == FM1_SONG_LIST);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_LIST);
    res = song_list_result(song.object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(fm1_song_request(&song, &req) && req.scope == SYNC_BK_GET);
    res = song_get_result(&req, song.object, sizeof object);
    song_reply(&song, &req, &res);
    ASSERT(song.phase == FM1_SONG_IDLE && song.valid && song.rc == 0);

    /* 断链：空闲时清上一次会话的 rc，不让它跨链路回显 */
    song.rc = 4;
    fm1_song_link_down(&song);
    ASSERT(song.rc == 0);
}

/* ---- 5E-2 Task 9：SMP 上传会话（纯状态机；工作壳的传输不在 host 单测里）------------------------------------------- */

static uint8_t s_smp_hdr[EDP_SMP_HDR_LEN];
static uint8_t s_smp_data[EDP_SMP_DATA_MAX];

static void smp_fixture(void)
{
    for (size_t i = 0; i < sizeof s_smp_hdr; i++) s_smp_hdr[i] = (uint8_t)(i * 7u + 0x80u);
    for (size_t i = 0; i < 600u; i++) s_smp_data[i] = (uint8_t)(i * 3u + 0x81u);
}

static void test_smp_upload_sequence(void)
{
    fm1_smp_t s;
    fm1_smp_req_t req, wrong;

    smp_fixture();
    fm1_smp_init(&s);
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == 0);
    ASSERT(!fm1_smp_request(&s, &req));
    ASSERT(fm1_smp_start_upload(&s, 1, s_smp_hdr, s_smp_data, 600));
    ASSERT(fm1_smp_busy(&s) && fm1_smp_rc(&s) == 0);
    ASSERT(!fm1_smp_start_upload(&s, 2, s_smp_hdr, s_smp_data, 1)); /* 一次一个会话 */
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_BEGIN && req.slot == 1 && req.len == 0);
    ASSERT(!fm1_smp_request(&s, &req)); /* 一次一个 outstanding */
    wrong = req;
    wrong.kind = FM1_SMP_REQ_WRITE;
    ASSERT(!fm1_smp_result(&s, &wrong, true, 0)); /* 阶段不符的回复不认领 */
    ASSERT(fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_WRITE && req.slot == 1);
    ASSERT(req.off == EDP_SMP_DATA_OFF && req.len == 256);
    ASSERT(memcmp(req.data, s_smp_data, 256) == 0);
    ASSERT(fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && req.off == EDP_SMP_DATA_OFF + 256 && req.len == 256);
    ASSERT(memcmp(req.data, s_smp_data + 256, 256) == 0);
    ASSERT(fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && req.off == EDP_SMP_DATA_OFF + 512 && req.len == 88);
    ASSERT(memcmp(req.data, s_smp_data + 512, 88) == 0);
    ASSERT(fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_END && req.slot == 1 && req.len == EDP_SMP_HDR_LEN);
    ASSERT(memcmp(req.data, s_smp_hdr, EDP_SMP_HDR_LEN) == 0);
    ASSERT(fm1_smp_result(&s, &req, true, 0));
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == 0 && !fm1_smp_request(&s, &req));

    /* 正好 512 字节 = 两个 256B 块，没有余块 */
    ASSERT(fm1_smp_start_upload(&s, 3, s_smp_hdr, s_smp_data, 512));
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_BEGIN);
    ASSERT(fm1_smp_result(&s, &req, true, 0));
    for (uint32_t k = 0; k < 2u; k++) {
        ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_WRITE && req.off == EDP_SMP_DATA_OFF + 256u * k &&
               req.len == 256);
        ASSERT(fm1_smp_result(&s, &req, true, 0));
    }
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_END);
    ASSERT(fm1_smp_result(&s, &req, true, 0) && !fm1_smp_busy(&s));
}

static void test_smp_rejects(void)
{
    fm1_smp_t s;

    smp_fixture();
    fm1_smp_init(&s);
    ASSERT(!fm1_smp_start_upload(&s, FM1_SMP_SLOTS, s_smp_hdr, s_smp_data, 1));
    ASSERT(!fm1_smp_start_upload(&s, 0, NULL, s_smp_data, 1));
    ASSERT(!fm1_smp_start_upload(&s, 0, s_smp_hdr, NULL, 1));
    ASSERT(!fm1_smp_start_upload(&s, 0, s_smp_hdr, s_smp_data, 0));
    ASSERT(!fm1_smp_start_upload(&s, 0, s_smp_hdr, s_smp_data, EDP_SMP_DATA_MAX + 1u));
    ASSERT(fm1_smp_start_upload(&s, 0, s_smp_hdr, s_smp_data, EDP_SMP_DATA_MAX));
    ASSERT(fm1_smp_busy(&s));
    fm1_smp_link_down(&s);
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == FM1_SMP_RC_TRANSPORT);
    ASSERT(!fm1_smp_request(&s, &(fm1_smp_req_t){0}));
}

static void test_smp_failure_stops(void)
{
    fm1_smp_t s;
    fm1_smp_req_t req;

    smp_fixture();
    fm1_smp_init(&s);
    /* BEGIN 协议层 rc 1：立即停止，不发 WRITE */
    ASSERT(fm1_smp_start_upload(&s, 2, s_smp_hdr, s_smp_data, 512));
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_BEGIN);
    ASSERT(fm1_smp_result(&s, &req, true, 1));
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == 1 && !fm1_smp_request(&s, &req));
    /* 第二个块 rc 3：停下来，不写 END */
    ASSERT(fm1_smp_start_upload(&s, 2, s_smp_hdr, s_smp_data, 600));
    ASSERT(fm1_smp_request(&s, &req) && fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_WRITE);
    ASSERT(fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && req.off == EDP_SMP_DATA_OFF + 256);
    ASSERT(fm1_smp_result(&s, &req, true, 3));
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == 3 && !fm1_smp_request(&s, &req));
    /* 传输失败（超时 / 链路错误）⇒ 0xFF，不重试 */
    ASSERT(fm1_smp_start_upload(&s, 2, s_smp_hdr, s_smp_data, 512));
    ASSERT(fm1_smp_request(&s, &req) && fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && fm1_smp_result(&s, &req, false, 0));
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == FM1_SMP_RC_TRANSPORT);
    /* END 失败保存 rc；下一次开始清零 */
    ASSERT(fm1_smp_start_upload(&s, 2, s_smp_hdr, s_smp_data, 512));
    ASSERT(fm1_smp_request(&s, &req) && fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && fm1_smp_result(&s, &req, true, 0));
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_END);
    ASSERT(fm1_smp_result(&s, &req, true, 5));
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == 5);
    ASSERT(fm1_smp_start_upload(&s, 0, s_smp_hdr, s_smp_data, 1) && fm1_smp_rc(&s) == 0);
}

static void test_smp_link_down(void)
{
    fm1_smp_t s;
    fm1_smp_req_t req;

    smp_fixture();
    fm1_smp_init(&s);
    ASSERT(fm1_smp_start_upload(&s, 1, s_smp_hdr, s_smp_data, 512));
    ASSERT(fm1_smp_request(&s, &req) && req.kind == FM1_SMP_REQ_BEGIN);
    fm1_smp_link_down(&s);
    ASSERT(!fm1_smp_busy(&s) && fm1_smp_rc(&s) == FM1_SMP_RC_TRANSPORT);
    ASSERT(!fm1_smp_result(&s, &req, true, 0)); /* 断链后在飞的回复不再被认领 */
    /* 空闲时断链保留上一次会话的 rc（sample_job 轮询要在 busy 落下的同一拍读到它） */
    s.rc = 4;
    fm1_smp_link_down(&s);
    ASSERT(s.rc == 4);
    /* 未开始就断链：rc 仍为 0 */
    fm1_smp_init(&s);
    fm1_smp_link_down(&s);
    ASSERT(s.rc == 0 && !fm1_smp_busy(&s));
}

static void test_smp_info_fill(void)
{
    edp_smp_info_t info;
    sloop_store_sample_info_t out;

    memset(&info, 0, sizeof info);
    info.slots = 4;
    info.slot_kib = 80;
    info.slot[0].zones = 3;
    memcpy(info.slot[0].name, "KICK", 4);
    info.slot[0].data_kib = 12;
    info.slot[2].zones = 16;
    memcpy(info.slot[2].name, "ABCDEFGH", 8);
    info.slot[2].data_kib = 79;
    memset(&out, 0xAA, sizeof out);
    ASSERT(fm1_smp_info_fill(&info, 0, &out));
    ASSERT(out.used == 1 && out.zones == 3 && strcmp(out.name, "KICK") == 0 && out.data_kb == 12);
    ASSERT(fm1_smp_info_fill(&info, 1, &out));
    ASSERT(out.used == 0 && out.zones == 0 && out.name[0] == '\0' && out.data_kb == 0);
    ASSERT(fm1_smp_info_fill(&info, 2, &out));
    ASSERT(out.used == 1 && out.zones == 16 && strcmp(out.name, "ABCDEFGH") == 0 && out.data_kb == 79);
    ASSERT(!fm1_smp_info_fill(&info, 4, &out));
    ASSERT(!fm1_smp_info_fill(&info, 0, NULL) && !fm1_smp_info_fill(NULL, 0, &out));
    info.slots = 1;
    ASSERT(!fm1_smp_info_fill(&info, 1, &out));
}

/* ---- 5E-3 Task 13：DSYN kit 缓存 + lane 脏集 / 防抖 / 会话 ---- */

static fm1_dsyn_t s_dsyn;
static fm1_dsyn_req_t s_dreq;
static fm1_fm6_t s_fm6;
static fm1_fm6_req_t s_freq;

static void dsyn_sound(uint8_t sound[22], uint8_t seed)
{
    for (int i = 0; i < 22; i++) sound[i] = (uint8_t)(seed * 31 + i * 3);
}

static void dsyn_get_fixture(edp_dsyn_get_t *g, uint8_t which, uint8_t seed)
{
    memset(g, 0, sizeof *g);
    g->which = which;
    g->rc = 0;
    memcpy(g->name, "SYN1    ", 8);
    g->name[8] = '\0';
    g->crush = 0x12;
    g->src = 3;
    for (int lane = 0; lane < 16; lane++) dsyn_sound(g->sound[lane], (uint8_t)(seed + lane));
}

static void test_dsyn_cache_get(void)
{
    sloop_dsyn_kit_t kit;
    edp_dsyn_get_t g;

    fm1_dsyn_init(&s_dsyn);
    ASSERT(!fm1_dsyn_copy(&s_dsyn, 0, &kit));      /* 未读：copy 只回 false，GET 由执行端登记 */
    ASSERT(!fm1_dsyn_copy(&s_dsyn, 4, &kit) && !fm1_dsyn_copy(&s_dsyn, 0, NULL));
    ASSERT(fm1_dsyn_get(&s_dsyn, 0) && !fm1_dsyn_get(&s_dsyn, 4));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 0) && s_dreq.kind == FM1_DSYN_REQ_GET && s_dreq.kit == 0);
    ASSERT(!fm1_dsyn_request(&s_dsyn, &s_dreq, 0));   /* 一次一个 outstanding */

    dsyn_get_fixture(&g, EDP_DSYN_USER, 0x10);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, &g, 0));
    ASSERT(!fm1_dsyn_busy(&s_dsyn) && fm1_dsyn_rc(&s_dsyn) == 0);
    ASSERT(fm1_dsyn_copy(&s_dsyn, 0, &kit) && kit.valid);
    ASSERT(strcmp(kit.name, "SYN1    ") == 0 && kit.crush == 0x12 && kit.src == 3);
    ASSERT(memcmp(kit.sound[0], g.sound[0], 22) == 0 && memcmp(kit.sound[15], g.sound[15], 22) == 0);
    {   /* ack 后缓存跟到刚下发的 22B（页面/诊断在设备受理后看到新值） */
        uint8_t a[22];
        dsyn_sound(a, 0x77);
        ASSERT(fm1_dsyn_set(&s_dsyn, 0, 2, a, 0));
        fm1_dsyn_flush(&s_dsyn);
        ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 0) && s_dreq.part == 2);
        ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));
        ASSERT(fm1_dsyn_copy(&s_dsyn, 0, &kit) && memcmp(kit.sound[2], a, 22) == 0);
    }
    ASSERT(!fm1_dsyn_request(&s_dsyn, &s_dreq, 0));

    /* GET 回显的 which 不符 / rc 1：缓存保持无效，rc 保留 */
    ASSERT(fm1_dsyn_get(&s_dsyn, 1));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 0) && s_dreq.kind == FM1_DSYN_REQ_GET && s_dreq.kit == 1);
    dsyn_get_fixture(&g, EDP_DSYN_USER + 2, 0x20);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, &g, 0));
    ASSERT(!fm1_dsyn_busy(&s_dsyn) && fm1_dsyn_rc(&s_dsyn) == FM1_DSYN_RC_TRANSPORT);
    ASSERT(!fm1_dsyn_copy(&s_dsyn, 1, &kit));
    ASSERT(fm1_dsyn_get(&s_dsyn, 1));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 0) && fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 1));
    ASSERT(fm1_dsyn_rc(&s_dsyn) == 1 && !fm1_dsyn_copy(&s_dsyn, 1, &kit));
}

static void test_dsyn_lane_merge_debounce(void)
{
    uint8_t a[22], b[22], c[22];

    dsyn_sound(a, 1); dsyn_sound(b, 2); dsyn_sound(c, 3);
    fm1_dsyn_init(&s_dsyn);
    ASSERT(fm1_dsyn_set(&s_dsyn, 0, 1, a, 1000));
    ASSERT(fm1_dsyn_set(&s_dsyn, 0, 1, b, 1010)); /* 同 lane 后一份覆盖前一份 */
    ASSERT(fm1_dsyn_set(&s_dsyn, 0, 3, c, 1020));
    ASSERT(!fm1_dsyn_set(&s_dsyn, 4, 0, a, 1020) && !fm1_dsyn_set(&s_dsyn, 0, 16, a, 1020) &&
           !fm1_dsyn_set(&s_dsyn, 0, 0, NULL, 1020));
    ASSERT(fm1_dsyn_due_in(&s_dsyn, 1020) == 60);
    ASSERT(!fm1_dsyn_request(&s_dsyn, &s_dreq, 1050)); /* 80 ms 窗未到 */
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 1080) && s_dreq.kind == FM1_DSYN_REQ_PUT);
    ASSERT(s_dreq.part == 1 && s_dreq.len == 22 && memcmp(s_dreq.data, b, 22) == 0);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 1081) && s_dreq.part == 3 && memcmp(s_dreq.data, c, 22) == 0);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));
    ASSERT(!fm1_dsyn_busy(&s_dsyn) && !fm1_dsyn_request(&s_dsyn, &s_dreq, 1200));
    {   /* ack 后缓存跟到刚下发的 22B（页面/诊断在设备受理后看到新值） */
        sloop_dsyn_kit_t kit;
        ASSERT(fm1_dsyn_copy(&s_dsyn, 0, &kit) == false); /* 未 GET：缓存无效，不更新 */
    }

    /* flush：松手立刻下发（不等 80 ms） */
    fm1_dsyn_init(&s_dsyn);
    ASSERT(fm1_dsyn_set(&s_dsyn, 2, 7, a, 0));
    ASSERT(!fm1_dsyn_request(&s_dsyn, &s_dreq, 10));
    fm1_dsyn_flush(&s_dsyn);
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 10) && s_dreq.kit == 2 && s_dreq.part == 7);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));
}

static void test_dsyn_head_factory_store(void)
{
    uint8_t a[22];
    static const char nm[8] = {'N', 'E', 'W', 'K', 'I', 'T', ' ', ' '};

    dsyn_sound(a, 4);
    fm1_dsyn_init(&s_dsyn);
    ASSERT(!fm1_dsyn_unsaved(&s_dsyn)); /* 开机 = flash 与 RAM 一致 */
    ASSERT(fm1_dsyn_set(&s_dsyn, 1, 2, a, 0));
    ASSERT(fm1_dsyn_unsaved(&s_dsyn)); /* 任意编辑 ⇒ 未落盘 */
    ASSERT(fm1_dsyn_head(&s_dsyn, 1, nm, 0x5A, 9, 10)); /* src 由设备按 DS_NKITS 取模 */
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 100) && s_dreq.part == 2); /* lane 先于 head */
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 101) && s_dreq.part == EDP_DSYN_PART_HEAD && s_dreq.len == 10);
    ASSERT(memcmp(s_dreq.data, nm, 8) == 0 && s_dreq.data[8] == 0x5A && s_dreq.data[9] == 9);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));

    /* part 17：整套工厂 kit */
    ASSERT(fm1_dsyn_factory(&s_dsyn, 3, 5, 200));
    fm1_dsyn_flush(&s_dsyn);
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 200) && s_dreq.part == EDP_DSYN_PART_FACTORY && s_dreq.len == 1);
    ASSERT(s_dreq.data[0] == 5);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));

    /* STORE：NO_RETRY；rc 3（播放中）保留，不重发 */
    ASSERT(fm1_dsyn_store(&s_dsyn, 300));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 300) && s_dreq.kind == FM1_DSYN_REQ_STORE);
    ASSERT((s_dreq.flags & FM1_DSYN_REQ_NO_RETRY) != 0);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 3));
    ASSERT(!fm1_dsyn_busy(&s_dsyn) && fm1_dsyn_rc(&s_dsyn) == 3);
    ASSERT(fm1_dsyn_unsaved(&s_dsyn)); /* 失败 / 播放中被拒：仍未落盘 */
    ASSERT(!fm1_dsyn_request(&s_dsyn, &s_dreq, 400));
    ASSERT(fm1_dsyn_store(&s_dsyn, 401) && fm1_dsyn_rc(&s_dsyn) == 0);
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 401) && s_dreq.kind == FM1_DSYN_REQ_STORE);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));
    ASSERT(!fm1_dsyn_unsaved(&s_dsyn)); /* 成功 STORE（rc 0）才清「未落盘」 */
}

static void test_dsyn_busy_reject_and_retry(void)
{
    uint8_t a[22];
    static const char nm[8] = {'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'};

    dsyn_sound(a, 5);
    fm1_dsyn_init(&s_dsyn);
    ASSERT(fm1_dsyn_store(&s_dsyn, 0));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 0) && s_dreq.kind == FM1_DSYN_REQ_STORE);
    ASSERT(!fm1_dsyn_set(&s_dsyn, 0, 0, a, 10));   /* store 在飞：编辑 / 头 / 再 store / play 都拒绝 */
    ASSERT(!fm1_dsyn_head(&s_dsyn, 0, nm, 0, 0, 10));
    ASSERT(!fm1_dsyn_factory(&s_dsyn, 0, 0, 10));
    ASSERT(!fm1_dsyn_store(&s_dsyn, 10));
    ASSERT(!fm1_dsyn_play(&s_dsyn, 0, 0, 100));
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0));

    /* 传输失败：重试上限 2（共 3 次发送），之后 rc = 0xFF 并结束 */
    ASSERT(fm1_dsyn_set(&s_dsyn, 0, 0, a, 1000));
    fm1_dsyn_flush(&s_dsyn);
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 1000));
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, false, NULL, 0));
    ASSERT(fm1_dsyn_busy(&s_dsyn));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 1001) && s_dreq.part == 0);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, false, NULL, 0));
    ASSERT(fm1_dsyn_busy(&s_dsyn));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 1002));
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, false, NULL, 0));
    ASSERT(!fm1_dsyn_busy(&s_dsyn) && fm1_dsyn_rc(&s_dsyn) == FM1_DSYN_RC_TRANSPORT);
    ASSERT(!fm1_dsyn_request(&s_dsyn, &s_dreq, 2000));
}

static void test_dsyn_link_down(void)
{
    uint8_t a[22];
    edp_dsyn_get_t g;
    sloop_dsyn_kit_t kit;

    dsyn_sound(a, 6);
    fm1_dsyn_init(&s_dsyn);
    ASSERT(fm1_dsyn_get(&s_dsyn, 2));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 0));
    dsyn_get_fixture(&g, EDP_DSYN_USER + 2, 0x30);
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, &g, 0));
    ASSERT(fm1_dsyn_copy(&s_dsyn, 2, &kit));

    /* 在飞 + 待发编辑：断链清空、rc = 0xFF、缓存失效 */
    ASSERT(fm1_dsyn_set(&s_dsyn, 2, 4, a, 100));
    fm1_dsyn_flush(&s_dsyn);
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 100));
    fm1_dsyn_link_down(&s_dsyn);
    ASSERT(!fm1_dsyn_busy(&s_dsyn) && fm1_dsyn_rc(&s_dsyn) == FM1_DSYN_RC_TRANSPORT);
    ASSERT(!fm1_dsyn_copy(&s_dsyn, 2, &kit));
    ASSERT(!fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 0)); /* 断链后在飞的回复不被认领 */
    ASSERT(!fm1_dsyn_request(&s_dsyn, &s_dreq, 1000));

    /* 空闲断链：保留上一次 rc */
    fm1_dsyn_init(&s_dsyn);
    ASSERT(fm1_dsyn_store(&s_dsyn, 0));
    ASSERT(fm1_dsyn_request(&s_dsyn, &s_dreq, 0));
    ASSERT(fm1_dsyn_result(&s_dsyn, &s_dreq, true, NULL, 3));
    fm1_dsyn_link_down(&s_dsyn);
    ASSERT(fm1_dsyn_rc(&s_dsyn) == 3 && !fm1_dsyn_busy(&s_dsyn));
}

/* ---- 5E-4 Task 18：COMPANION FM6 patch / 银行会话（fm1_fm6.{h,c}；68..71） ------------------------------ */

static void fm6_fixture_patch(uint8_t patch[155], uint8_t seed)
{
    for (int i = 0; i < 155; i++) patch[i] = (uint8_t)((seed + i * 7) & 0x7F);
}

static void fm6_fixture_get(edp_fm6_get_t *g, uint8_t target, uint8_t index, uint8_t seed)
{
    memset(g, 0, sizeof *g);
    g->target = target;
    g->index = index;
    g->rc = 0;
    g->has_patch = true;
    for (int i = 0; i < EDP_FM6_PACKED; i++) g->patch[i] = (uint8_t)((seed + i * 3) & 0x7F);
}

static void test_fm6_cache_get(void)
{
    edp_fm6_get_t g;
    uint8_t patch[155], want[155];

    fm1_fm6_init(&s_fm6);
    ASSERT(!fm1_fm6_copy(&s_fm6, 0, patch) && !fm1_fm6_copy(&s_fm6, 3, patch) &&
           !fm1_fm6_copy(&s_fm6, 0, NULL));
    ASSERT(!fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_TRACK, 3) && !fm1_fm6_get(&s_fm6, 3, 0) &&
           !fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_BANK, 27) && !fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_FACTORY, 8));

    /* 轨 GET：一次一个 outstanding；回执后缓存 = unpack(128B) */
    ASSERT(fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_TRACK, 0));
    ASSERT(!fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_TRACK, 0)); /* 同一条去重 */
    ASSERT(!fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_BANK, 3));  /* 不同目标也不覆盖（防饿死） */
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0) && s_freq.kind == FM1_FM6_REQ_GET && s_freq.target == 0 &&
           s_freq.index == 0 && s_freq.len == 0 && s_freq.data == NULL);
    ASSERT(!fm1_fm6_request(&s_fm6, &s_freq, 0));
    fm6_fixture_get(&g, 0, 0, 0x10);
    ASSERT(sloop_core_fm6_patch_unpack(g.patch, want));
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, &g, NULL, 0));
    ASSERT(!fm1_fm6_busy(&s_fm6) && fm1_fm6_rc(&s_fm6) == 0);
    ASSERT(fm1_fm6_copy(&s_fm6, 0, patch) && memcmp(patch, want, 155) == 0 && !fm1_fm6_copy(&s_fm6, 1, patch));

    /* 银行 GET：缓存单槽（另一槽读不到） */
    ASSERT(fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_BANK, 3));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0) && s_freq.target == 1 && s_freq.index == 3);
    fm6_fixture_get(&g, 1, 3, 0x20);
    ASSERT(sloop_core_fm6_patch_unpack(g.patch, want));
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, &g, NULL, 0));
    ASSERT(fm1_fm6_bank_copy(&s_fm6, 3, patch) && memcmp(patch, want, 155) == 0);
    ASSERT(!fm1_fm6_bank_copy(&s_fm6, 4, patch) && !fm1_fm6_bank_copy(&s_fm6, 3, NULL));

    /* 工厂 GET：只读、不缓存；rc 0 即成功 */
    ASSERT(fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_FACTORY, 2));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0) && s_freq.target == 2 && s_freq.index == 2);
    fm6_fixture_get(&g, 2, 2, 0x30);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, &g, NULL, 0) && !fm1_fm6_busy(&s_fm6));
    ASSERT(!fm1_fm6_copy(&s_fm6, 2, patch)); /* 工厂不进轨缓存 */

    /* rc 2 = 空银行槽：缓存保持无效、rc 保留 */
    ASSERT(fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_BANK, 9));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0));
    g.rc = 2;
    g.has_patch = false;
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, &g, NULL, 2));
    ASSERT(fm1_fm6_rc(&s_fm6) == 2 && !fm1_fm6_busy(&s_fm6) && !fm1_fm6_bank_copy(&s_fm6, 9, patch));

    /* 回显不符（target/index 不对）：按传输失败处理 */
    ASSERT(fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_TRACK, 1));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0));
    fm6_fixture_get(&g, 0, 2, 0x40);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, &g, NULL, 0));
    ASSERT(fm1_fm6_rc(&s_fm6) == FM1_FM6_RC_TRANSPORT && !fm1_fm6_copy(&s_fm6, 1, patch));
    ASSERT(!fm1_fm6_result(&s_fm6, &s_freq, true, &g, NULL, 0)); /* 不在飞：不认领 */
}

static void test_fm6_live_debounce(void)
{
    uint8_t patch[155], packed[128];

    fm1_fm6_init(&s_fm6);
    fm6_fixture_patch(patch, 5);
    ASSERT(fm1_fm6_send(&s_fm6, 0, patch, true, 1000));
    ASSERT(fm1_fm6_due_in(&s_fm6, 1000) == FM1_FM6_DEBOUNCE_MS);
    ASSERT(!fm1_fm6_request(&s_fm6, &s_freq, 1100)); /* 150 ms 窗未到 */
    ASSERT(fm1_fm6_due_in(&s_fm6, 1100) == 50);
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 1150) && s_freq.kind == FM1_FM6_REQ_PUT && s_freq.target == 0 &&
           s_freq.index == 0 && s_freq.len == EDP_FM6_PACKED);
    sloop_core_fm6_patch_pack(patch, packed);
    ASSERT(memcmp(s_freq.data, packed, EDP_FM6_PACKED) == 0); /* 边界处 155 → 128 */
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 0));
    ASSERT(!fm1_fm6_busy(&s_fm6) && fm1_fm6_due_in(&s_fm6, 1200) == UINT32_MAX);

    /* 最后一次编辑重置 150 ms 窗口 */
    ASSERT(fm1_fm6_send(&s_fm6, 0, patch, true, 2000));
    ASSERT(fm1_fm6_send(&s_fm6, 0, patch, true, 2100));
    ASSERT(!fm1_fm6_request(&s_fm6, &s_freq, 2200));
    ASSERT(fm1_fm6_due_in(&s_fm6, 2200) == 50);
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 2250) && s_freq.kind == FM1_FM6_REQ_PUT);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 0));
    /* ack 后缓存跟到刚下发的 patch */
    {
        uint8_t got[155];
        ASSERT(fm1_fm6_copy(&s_fm6, 0, got));
        sloop_core_fm6_patch_pack(got, packed);
        ASSERT(memcmp(packed, s_freq.data, EDP_FM6_PACKED) == 0);
    }

    /* Store 模式：显式 Send，立即单发（不等防抖） */
    ASSERT(fm1_fm6_send(&s_fm6, 1, patch, false, 3000));
    ASSERT(fm1_fm6_due_in(&s_fm6, 3000) == 0);
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 3000) && s_freq.index == 1);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 0));

    ASSERT(!fm1_fm6_send(&s_fm6, 3, patch, true, 0) && !fm1_fm6_send(&s_fm6, 0, NULL, true, 0));
}

static void test_fm6_bank_lifecycle(void)
{
    uint8_t patch[155], packed[128];
    edp_fm6_list_t list, got;

    fm1_fm6_init(&s_fm6);
    fm6_fixture_patch(patch, 7);
    sloop_core_fm6_patch_pack(patch, packed);

    /* 银行 PUT：NO_RETRY；已排队 / 已在飞时拒绝第二条 */
    ASSERT(fm1_fm6_bank_put(&s_fm6, 5, patch, 0));
    ASSERT(!fm1_fm6_bank_put(&s_fm6, 6, patch, 0) && !fm1_fm6_bank_put(&s_fm6, 27, patch, 0) &&
           !fm1_fm6_bank_put(&s_fm6, 5, NULL, 0));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0) && s_freq.kind == FM1_FM6_REQ_PUT && s_freq.target == 1 &&
           s_freq.index == 5 && (s_freq.flags & FM1_FM6_REQ_NO_RETRY) != 0 &&
           memcmp(s_freq.data, packed, EDP_FM6_PACKED) == 0);
    /* 播放中 rc 3：保留、不重发、不自动 LIST */
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 3));
    ASSERT(fm1_fm6_rc(&s_fm6) == 3 && !fm1_fm6_busy(&s_fm6) && !fm1_fm6_request(&s_fm6, &s_freq, 1));

    /* 成功 PUT → 自动登记 LIST */
    ASSERT(fm1_fm6_bank_put(&s_fm6, 5, patch, 10));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 10) && s_freq.kind == FM1_FM6_REQ_PUT);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 0));
    ASSERT(fm1_fm6_bank_copy(&s_fm6, 5, patch));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 20) && s_freq.kind == FM1_FM6_REQ_LIST && s_freq.len == 0);
    memset(&list, 0, sizeof list);
    list.factory = EDP_FM6_FACTORY_SLOTS;
    list.bank = EDP_FM6_BANK_SLOTS;
    list.slot[0].used = 1;
    memcpy(list.slot[0].name, "F1", 3);
    list.slot[EDP_FM6_FACTORY_SLOTS + 5u].used = 1;
    memcpy(list.slot[EDP_FM6_FACTORY_SLOTS + 5u].name, "MYPATCH", 8);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, &list, 0));
    ASSERT(fm1_fm6_list_copy(&s_fm6, &got) && got.factory == 8 && got.bank == 27 && got.slot[0].used &&
           strcmp(got.slot[0].name, "F1") == 0 &&
           strcmp(got.slot[EDP_FM6_FACTORY_SLOTS + 5u].name, "MYPATCH") == 0);
    ASSERT(fm1_fm6_list_request(&s_fm6) && !fm1_fm6_list_request(&s_fm6)); /* 忙碌拒绝 */
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 30) && s_freq.kind == FM1_FM6_REQ_LIST);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, &list, 0));

    /* ERASE：NO_RETRY，成功后清银行缓存并自动 LIST */
    ASSERT(fm1_fm6_bank_erase(&s_fm6, 5));
    ASSERT(!fm1_fm6_bank_erase(&s_fm6, 6));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 40) && s_freq.kind == FM1_FM6_REQ_ERASE && s_freq.index == 5 &&
           (s_freq.flags & FM1_FM6_REQ_NO_RETRY) != 0);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 0));
    ASSERT(!fm1_fm6_bank_copy(&s_fm6, 5, patch));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 50) && s_freq.kind == FM1_FM6_REQ_LIST);
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, &list, 0));
    ASSERT(!fm1_fm6_bank_erase(&s_fm6, 27) && !fm1_fm6_request(&s_fm6, &s_freq, 60));
}

static void test_fm6_retry_and_link_down(void)
{
    uint8_t patch[155], got[155];

    /* track PUT 是 RAM 写：传输失败重试 2 次（共 3 次发送），之后 rc = 0xFF */
    fm1_fm6_init(&s_fm6);
    fm6_fixture_patch(patch, 9);
    ASSERT(fm1_fm6_send(&s_fm6, 0, patch, false, 0));
    for (int attempt = 0; attempt < 3; attempt++) {
        ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0));
        ASSERT(fm1_fm6_result(&s_fm6, &s_freq, false, NULL, NULL, 0));
    }
    ASSERT(!fm1_fm6_busy(&s_fm6) && fm1_fm6_rc(&s_fm6) == FM1_FM6_RC_TRANSPORT);
    ASSERT(!fm1_fm6_request(&s_fm6, &s_freq, 100) && !fm1_fm6_copy(&s_fm6, 0, got));

    /* 银行写不重试（NO_RETRY）：一次传输失败就结束并置 0xFF */
    ASSERT(fm1_fm6_bank_put(&s_fm6, 1, patch, 0));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0));
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, false, NULL, NULL, 0));
    ASSERT(!fm1_fm6_busy(&s_fm6) && fm1_fm6_rc(&s_fm6) == FM1_FM6_RC_TRANSPORT);

    /* 断链：在飞 → 0xFF，缓存与待发全部清空 */
    fm1_fm6_init(&s_fm6);
    ASSERT(fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_TRACK, 0));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0));
    {
        edp_fm6_get_t g;
        fm6_fixture_get(&g, 0, 0, 0x50);
        ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, &g, NULL, 0) && fm1_fm6_copy(&s_fm6, 0, got));
    }
    ASSERT(fm1_fm6_send(&s_fm6, 0, patch, true, 0));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 200));
    fm1_fm6_link_down(&s_fm6);
    ASSERT(!fm1_fm6_busy(&s_fm6) && fm1_fm6_rc(&s_fm6) == FM1_FM6_RC_TRANSPORT);
    ASSERT(!fm1_fm6_copy(&s_fm6, 0, got) && fm1_fm6_due_in(&s_fm6, 300) == UINT32_MAX);
    ASSERT(!fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 0)); /* 断链后在飞的回复不被认领 */
    ASSERT(!fm1_fm6_request(&s_fm6, &s_freq, 300) && !fm1_fm6_list_copy(&s_fm6, &(edp_fm6_list_t){0}));

    /* 空闲断链：保留上一次 rc */
    fm1_fm6_init(&s_fm6);
    ASSERT(fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_BANK, 4));
    ASSERT(fm1_fm6_request(&s_fm6, &s_freq, 0));
    ASSERT(fm1_fm6_result(&s_fm6, &s_freq, true, NULL, NULL, 2));
    fm1_fm6_link_down(&s_fm6);
    ASSERT(fm1_fm6_rc(&s_fm6) == 2 && !fm1_fm6_busy(&s_fm6));
}

int main(void)
{
    run("song_crc32", test_song_crc32);
    run("song_codec", test_song_codec);
    run("song_refresh_requests", test_song_refresh_requests);
    run("song_write_sequence", test_song_write_sequence);
    run("song_abort_and_reject", test_song_abort_and_reject);
    run("song_cancel_and_link_down", test_song_cancel_and_link_down);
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
    run("steps_load_sequence_synth", test_steps_load_sequence_synth);
    run("steps_load_sequence_drum", test_steps_load_sequence_drum);
    run("steps_single_refresh", test_steps_single_refresh);
    run("steps_fail_and_bad_commit", test_steps_fail_and_bad_commit);
    run("steps_track_change_and_reconcile", test_steps_track_change_and_reconcile);
    run("steps_trig_push_classification", test_steps_trig_push_classification);
    run("self_reload_window", test_self_reload_window);
    run("self_reload_extra_window", test_self_reload_extra_window);
    run("steps_copy_consistency", test_steps_copy_consistency);
    run("steps_copy_under_concurrent_writer", test_steps_copy_under_concurrent_writer);
    run("draft_store_late_seed_clear_drop", test_draft_store);
    run("draft_clear_empty_leaves_no_phantom", test_draft_clear_empty_no_phantom);
    run("draft_base_changed_set_on_foreign_reload_and_cleared", test_draft_base_changed);
    run("smp_upload_sequence", test_smp_upload_sequence);
    run("smp_rejects", test_smp_rejects);
    run("smp_failure_stops", test_smp_failure_stops);
    run("smp_link_down", test_smp_link_down);
    run("smp_info_fill", test_smp_info_fill);
    run("dsyn_cache_get", test_dsyn_cache_get);
    run("dsyn_lane_merge_debounce", test_dsyn_lane_merge_debounce);
    run("dsyn_head_factory_store", test_dsyn_head_factory_store);
    run("dsyn_busy_reject_and_retry", test_dsyn_busy_reject_and_retry);
    run("dsyn_link_down", test_dsyn_link_down);
    run("fm6_cache_get", test_fm6_cache_get);
    run("fm6_live_debounce", test_fm6_live_debounce);
    run("fm6_bank_lifecycle", test_fm6_bank_lifecycle);
    run("fm6_retry_and_link_down", test_fm6_retry_and_link_down);
    printf("%s: %d passed, %d failed\n", g_failed ? "FM1 STATE TEST FAILED" : "fm1_state test",
           g_total - g_failed, g_failed);
    return g_failed ? 1 : 0;
}
