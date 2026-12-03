/* fm1_sync host 单测：EditCmd → 请求字段、容量边界与设备快照乐观更新。 */
#include <stdio.h>
#include <string.h>

#include "fm1_sync.h"

static int g_total, g_failed, g_case_failed;

#define CHECK(expr) \
    do { \
        if (!(expr)) { \
            g_case_failed = 1; \
            printf("  %s:%d: %s\n", __func__, __LINE__, #expr); \
        } \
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

static fm1_state_t snap(void)
{
    fm1_state_t s = {0};
    s.valid = true;
    s.info.nengines = 12;
    s.live.sel = 0;
    for (unsigned t = 0; t < FM1_STATE_NTRK; t++) {
        s.tracks[t].engine = 2;
        s.tracks[t].preset = 3;
        s.tracks[t].level = (int16_t)(60 + t);
        s.tracks[t].params[FM1_STATE_P_LEVEL] = (int16_t)(60 + t);
        for (unsigned i = 0; i < FM1_STATE_P_COUNT; i++) s.tracks[t].params[i] = (int16_t)i;
        s.tracks[t].params[FM1_STATE_P_LEVEL] = (int16_t)(60 + t);
    }
    s.globals[FM1_STATE_G_DRLVL] = 99;
    s.tracks[3].level = 99;
    return s;
}

static edit_cmd_t cmd(edit_cmd_type_t type, uint32_t a, uint32_t b, uint16_t v)
{
    edit_cmd_t c = {.type = type, .a = a, .b = b, .v = v};
    return c;
}

static void case_param_global_bpm(void)
{
    fm1_state_t s = snap();
    sync_req_t r[2] = {0};
    edit_cmd_t c = cmd(CMD_SET_PARAM, 2, 7, 123);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 1);
    CHECK(r[0].kind == SYNC_REQ_TRACK_PARAM && r[0].scope == 2 && r[0].id == 7 && r[0].value == 123);
    CHECK(r[0].flags == 0);

    memset(r, 0, sizeof r);
    c = cmd(CMD_SET_GLOBAL, 4, 0, 88);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 1);
    CHECK(r[0].kind == SYNC_REQ_SET && r[0].scope == 1 && r[0].id == 4 && r[0].value == 88);
    CHECK(r[0].flags == 0);

    memset(r, 0, sizeof r);
    c = cmd(CMD_SET_BPM, 0, 0, 132);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 1);
    CHECK(r[0].kind == SYNC_REQ_SET && r[0].scope == 1 && r[0].id == FM1_STATE_G_BPM && r[0].value == 132);
}

static void case_select_track(void)
{
    fm1_state_t s = snap();
    sync_req_t r = {0};
    edit_cmd_t c = cmd(CMD_SELECT_TRACK, 3, 0, 0);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_TRACK && r.scope == 3 && r.id == 0 && r.value == 0 && r.flags == 0);
    memset(&r, 0, sizeof r);
    c = cmd(CMD_SET_TRACK, 1, 0, 0);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_TRACK && r.scope == 1);
}

static void case_mute_synth_and_drum(void)
{
    fm1_state_t s = snap();
    sync_req_t r = {0};
    edit_cmd_t c = cmd(CMD_MUTE, 2, 0, 0);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_TRACK_MIX && r.scope == 2 && r.value == 62 && r.id == 1 && r.flags == 0);

    s.tracks[2].mute = true;
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.value == 62 && r.id == 0);

    s = snap();
    c = cmd(CMD_MUTE, 3, 0, 0);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.scope == 3 && r.value == 99 && r.id == 1); /* 鼓轨电平必须取 G_DRLVL，不是 params[P_LEVEL] */
}

static void case_solo_pair(void)
{
    fm1_state_t s = snap();
    sync_req_t r[2] = {0};
    edit_cmd_t c = cmd(CMD_SOLO, 3, 0, 0);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 2);
    CHECK(r[0].kind == SYNC_REQ_LIVE && r[0].scope == 6 && r[0].id == 7 && r[0].value == 1);
    CHECK(r[0].flags == SYNC_REQ_NO_RETRY);
    CHECK(r[1].kind == SYNC_REQ_LIVE && r[1].scope == 6 && r[1].id == 7 && r[1].value == 0);
    CHECK(r[1].flags == SYNC_REQ_NO_RETRY);
}

static void case_engine_selected(void)
{
    fm1_state_t s = snap();
    sync_req_t r[2] = {0};
    edit_cmd_t c = cmd(CMD_SET_ENGINE, 0, 0, 5);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 1);
    CHECK(r[0].kind == SYNC_REQ_SET && r[0].scope == 1 && r[0].id == 20 && r[0].value == 5);
    CHECK(!s.need_reload);
}

static void case_engine_prepends_track(void)
{
    fm1_state_t s = snap();
    sync_req_t r[2] = {0};
    edit_cmd_t c = cmd(CMD_SET_ENGINE, 2, 0, 5);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 2);
    CHECK(r[0].kind == SYNC_REQ_TRACK && r[0].scope == 2);
    CHECK(r[1].kind == SYNC_REQ_SET && r[1].scope == 1 && r[1].id == 20 && r[1].value == 5);
}

static void case_preset(void)
{
    fm1_state_t s = snap();
    sync_req_t r[2] = {0};
    edit_cmd_t c = cmd(CMD_SET_PRESET, 0, 0, 7);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 1);
    CHECK(r[0].kind == SYNC_REQ_PRESET && r[0].scope == 2 && r[0].id == 7 && r[0].value == 0);

    memset(r, 0, sizeof r);
    s.tracks[2].engine = 4;
    c = cmd(CMD_SET_PRESET, 2, 0, 9);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 2);
    CHECK(r[0].kind == SYNC_REQ_TRACK && r[0].scope == 2);
    CHECK(r[1].kind == SYNC_REQ_PRESET && r[1].scope == 4 && r[1].id == 9);
}

static void case_batch(void)
{
    fm1_state_t s = snap();
    const sloop_param_pair_t pairs[] = {{1, 10}, {2, 20}, {3, 30}};
    edit_cmd_t c = {.type = CMD_SET_PARAM_BATCH, .a = 1, .p = pairs, .n = 3};
    sync_req_t r[3] = {0};
    CHECK(fm1_sync_xlate(&c, &s, r, 3) == 3);
    for (size_t i = 0; i < 3; i++) {
        CHECK(r[i].kind == SYNC_REQ_TRACK_PARAM && r[i].scope == 1 && r[i].id == i + 1 && r[i].value == (int16_t)((i + 1) * 10));
    }
    memset(r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0); /* 整批拒绝，不能只发前两对 */
    CHECK(r[0].kind == 0 && r[1].kind == 0);
    const sloop_param_pair_t bad[] = {{1, 10}, {FM1_STATE_P_COUNT, 20}};
    c.p = bad;
    c.n = 2;
    memset(r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    CHECK(r[0].kind == 0 && r[1].kind == 0); /* 后项非法也不留下部分结果 */
}

static void case_invalid_and_unmapped(void)
{
    fm1_state_t s = snap();
    sync_req_t r[2] = {{0}};
    edit_cmd_t c = cmd(CMD_SET_PARAM, 4, 0, 1);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_SET_PARAM, 0, FM1_STATE_P_COUNT, 1);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_SET_GLOBAL, FM1_STATE_G_COUNT, 0, 1);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_SET_ENGINE, 3, 0, 1);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_SET_ENGINE, 0, 0, 12);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_SET_PRESET, 3, 0, 1);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_SET_PARAM_BATCH, 0, 0, 0);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_TOGGLE_STEP, 0, 0, 0);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0);
    c = cmd(CMD_SETTINGS_SET, 0, 0, 1);
    CHECK(fm1_sync_xlate(&c, &s, r, 2) == 0); /* 不属于远端；state_apply 另行走本地设置路径 */
    CHECK(fm1_sync_xlate(NULL, &s, r, 2) == 0);
    CHECK(fm1_sync_xlate(&c, NULL, r, 2) == 0);
    CHECK(fm1_sync_xlate(&c, &s, NULL, 2) == 0);
}

static void case_optimistic_params(void)
{
    fm1_state_t s = snap();
    edit_cmd_t c = cmd(CMD_SET_PARAM, 2, 7, 123);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.tracks[2].params[7] == 123 && s.tracks[2].params[FM1_STATE_P_LEVEL] == 62);
    c = cmd(CMD_SET_PARAM, 2, FM1_STATE_P_LEVEL, 70);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.tracks[2].level == 70 && s.tracks[2].params[FM1_STATE_P_LEVEL] == 70);
    c = cmd(CMD_SET_GLOBAL, 4, 0, 88);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.globals[4] == 88);
    c = cmd(CMD_SET_BPM, 0, 0, 132);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.globals[FM1_STATE_G_BPM] == 132 && s.live.bpm == 132);
}

static void case_optimistic_select_mute(void)
{
    fm1_state_t s = snap();
    edit_cmd_t c = cmd(CMD_SELECT_TRACK, 3, 0, 0);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.live.sel == 3);
    c = cmd(CMD_MUTE, 3, 0, 0);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.tracks[3].mute && (s.live.mutes & 8) && s.tracks[3].params[FM1_STATE_P_MUTE] == 1);
    CHECK(s.tracks[3].level == 99 && s.globals[FM1_STATE_G_DRLVL] == 99);
}

static void case_optimistic_solo_toggle(void)
{
    fm1_state_t s = snap();
    edit_cmd_t c = cmd(CMD_SOLO, 2, 0, 0);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.live.solos == 4);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.live.solos == 0);
}

static void case_optimistic_engine_preset(void)
{
    fm1_state_t s = snap();
    edit_cmd_t c = cmd(CMD_SET_ENGINE, 2, 0, 5);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.tracks[2].engine == 5 && s.need_reload);
    s.need_reload = false;
    c = cmd(CMD_SET_PRESET, 2, 0, 8);
    fm1_sync_optimistic(&s, &c);
    CHECK(s.tracks[2].preset == 8 && s.need_reload);
}

int main(void)
{
    run("参数/全局/BPM 请求字段", case_param_global_bpm);
    run("选轨/SET_TRACK 请求", case_select_track);
    run("mute 绝对值与鼓轨 G_DRLVL", case_mute_synth_and_drum);
    run("solo 两条 LIVE 均 NO_RETRY", case_solo_pair);
    run("选中轨换引擎一条 SET", case_engine_selected);
    run("非选中轨换引擎先 TRACK", case_engine_prepends_track);
    run("预置请求与目标轨引擎", case_preset);
    run("参数批量保序、容量不足整批拒绝", case_batch);
    run("非法/未映射/设置不翻译", case_invalid_and_unmapped);
    run("乐观参数/全局/BPM", case_optimistic_params);
    run("乐观选轨/mute", case_optimistic_select_mute);
    run("乐观 solo 翻转往返", case_optimistic_solo_toggle);
    run("乐观引擎/预置置 reload", case_optimistic_engine_preset);
    printf("fm1_sync tests: %d total, %d failed\n", g_total, g_failed);
    return g_failed ? 1 : 0;
}
