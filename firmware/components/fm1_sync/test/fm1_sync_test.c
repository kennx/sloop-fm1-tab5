/* fm1_sync host 单测：EditCmd → 请求字段、容量边界与设备快照乐观更新；5D-0 起另有回执回灌（DI-80）：单条回执写什么、
 * 经真实 fm1_ctrl 队列的回执顺序（在飞 / 合并 / 重试耗尽 / 断连 / flush）、步类回执。 */
#include <stdio.h>
#include <string.h>

#include "fm1_ctrl.h"
#include "fm1_draft.h"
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
    c = cmd(CMD_TOGGLE_STEP, 0, 0, 0); /* 步命令要读当前步：不在这里翻译（fm1_sync_step_xlate）*/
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

/* ---- 回执回灌（5D-0 Task 4，DI-80） ----------------------------------------------------------------------------------------- */

static fm1_state_t g_snap;
static fm1_state_steps_t g_steps;
static sync_req_t g_slots[16];
static int16_t g_seen[16];
static int g_nseen, g_nfail, g_extras;

/* 与 main.c 的回执回调同构：失败只计数（乐观值留着）；成功 ⇒ 快照 + 步数据区；锁表变了 ⇒ 记一次 extras 请求 */
static void result_cb(const sync_req_t *req, const fm1_result_t *res, void *user)
{
    (void)user;
    if (!res->ok) {
        g_nfail++;
        return;
    }
    fm1_sync_result(&g_snap, req, res);
    if (fm1_sync_result_steps(&g_steps, req, res) == FM1_SYNC_RES_EXTRAS) g_extras++;
    if (req->kind == SYNC_REQ_TRACK_PARAM && req->scope == 2 && req->id == 7) g_seen[g_nseen++] = g_snap.tracks[2].params[7];
    if (req->kind == SYNC_REQ_SET && req->scope == 1 && req->id == 1) g_seen[g_nseen++] = g_snap.globals[1];
}

static sync_req_t rq(uint8_t kind, uint8_t scope, uint8_t id, int16_t value)
{
    sync_req_t r = {.kind = kind, .scope = scope, .id = id, .value = value, .flags = 0};
    return r;
}

/* 一条成功回执（只有 value；其余字段清零）：做实参用 OK(v)（取复合字面量的地址），要留变量用 ok_res(v) */
#define OK(v) (&(fm1_result_t){.ok = true, .value = (v)})
static fm1_result_t ok_res(int16_t value)
{
    fm1_result_t r = {.ok = true, .value = value};
    return r;
}

static void queue_reset(void)
{
    fm1_state_steps_data_t data = {.track = 2, .nstep = EDP_NSTEP_MAX};

    CHECK(fm1_ctrl_init(&(fm1_ctrl_cfg_t){.slots = g_slots, .capacity = 16, .retry_limit = 2}));
    fm1_ctrl_set_result_cb(result_cb, NULL);
    g_snap = snap();
    memset(&g_steps, 0, sizeof g_steps);
    CHECK(fm1_state_steps_commit(&g_steps, &data));
    g_nseen = g_nfail = g_extras = 0;
}

/* 把队列里在飞 / 待发的 n 条依次按 clamped[] 回执（模拟工作壳：peek → send → ack_result）*/
static void drain(const int16_t *clamped, int n)
{
    for (int i = 0; i < n; i++) {
        CHECK(fm1_ctrl_peek() != NULL);
        fm1_ctrl_ack_result(OK(clamped[i]));
    }
    CHECK(fm1_ctrl_queue_len() == 0);
}

static void case_result_params(void)
{
    fm1_state_t s = snap();
    uint32_t v0 = s.version;
    sync_req_t r = rq(SYNC_REQ_TRACK_PARAM, 2, 7, 999);
    fm1_result_t res = ok_res(127);                                   /* 设备钳位后的回显 */

    fm1_sync_result(&s, &r, &res);
    CHECK(s.tracks[2].params[7] == 127 && s.tracks[2].level == 62 && s.version == v0 + 2);   /* 钳位值取代乐观的 999 */
    r = rq(SYNC_REQ_TRACK_PARAM, 2, FM1_STATE_P_LEVEL, 200);
    fm1_sync_result(&s, &r, OK(127));
    CHECK(s.tracks[2].level == 127 && s.tracks[2].params[FM1_STATE_P_LEVEL] == 127);
    r = rq(SYNC_REQ_TRACK_PARAM, 2, FM1_STATE_P_MUTE, 1);
    fm1_sync_result(&s, &r, OK(1));
    CHECK(s.tracks[2].mute && s.live.mutes == 4 && s.tracks[2].params[FM1_STATE_P_MUTE] == 1);
    r = rq(SYNC_REQ_TRACK_PARAM, 3, FM1_STATE_P_LEVEL, 50);           /* 鼓轨的 p[P_LEVEL] 是死参数：电平视图不跟 */
    fm1_sync_result(&s, &r, OK(50));
    CHECK(s.tracks[3].params[FM1_STATE_P_LEVEL] == 50 && s.tracks[3].level == 99 && s.globals[FM1_STATE_G_DRLVL] == 99);
    r = rq(SYNC_REQ_SET, 1, 4, 88);                                   /* 全局 */
    fm1_sync_result(&s, &r, OK(80));
    CHECK(s.globals[4] == 80);
    r = rq(SYNC_REQ_SET, 1, FM1_STATE_G_DRLVL, 200);
    fm1_sync_result(&s, &r, OK(127));
    CHECK(s.globals[FM1_STATE_G_DRLVL] == 127 && s.tracks[3].level == 127);
    r = rq(SYNC_REQ_SET, 0, 9, 77);                                   /* scope 0 = 选中轨（这里是轨 0）*/
    fm1_sync_result(&s, &r, OK(70));
    CHECK(s.tracks[0].params[9] == 70 && s.tracks[1].params[9] == 9);
    /* 没有可写的 / 越界 / 失败回执：不动版本 */
    v0 = s.version;
    res.ok = false;
    fm1_sync_result(&s, &r, &res);
    res.ok = true;
    r = rq(SYNC_REQ_TRACK_PARAM, 2, FM1_STATE_P_COUNT, 1);
    fm1_sync_result(&s, &r, &res);
    r = rq(SYNC_REQ_SET, 1, FM1_STATE_G_COUNT, 1);
    fm1_sync_result(&s, &r, &res);
    r = rq(SYNC_REQ_SET, 2, 1, 1);
    fm1_sync_result(&s, &r, &res);
    r = rq(SYNC_REQ_TRACK_PARAM, FM1_STATE_NTRK, 1, 1);
    fm1_sync_result(&s, &r, &res);
    r = rq(SYNC_REQ_GET, 1, 1, 1);
    fm1_sync_result(&s, &r, &res);
    r = rq(SYNC_REQ_BK, SYNC_BK_LIST, 0, 0);
    fm1_sync_result(&s, &r, &res);
    s.live.sel = FM1_STATE_NTRK;                                      /* 选中轨越界：scope 0 无处落 */
    r = rq(SYNC_REQ_SET, 0, 1, 1);
    fm1_sync_result(&s, &r, &res);
    s.live.sel = 0;
    CHECK(s.version == v0);
    fm1_sync_result(&s, NULL, &res);
    fm1_sync_result(&s, &r, NULL);
    fm1_sync_result(NULL, &r, &res);
    CHECK(s.version == v0);
}

static void case_result_mix_track_preset_live(void)
{
    fm1_state_t s = snap();
    sync_req_t r = rq(SYNC_REQ_TRACK_MIX, 2, 1, 60);
    fm1_result_t res = {0};

    res.ok = true;
    res.u.mix = (edp_track_mix_t){.track = 2, .level = 64, .mute = 1};
    fm1_sync_result(&s, &r, &res);
    CHECK(s.tracks[2].level == 64 && s.tracks[2].mute && s.live.mutes == 4);
    res.u.mix = (edp_track_mix_t){.track = FM1_STATE_TRK_DRUM, .level = 70, .mute = 0};
    fm1_sync_result(&s, &r, &res);                                    /* 鼓轨电平 = G_DRLVL */
    CHECK(s.tracks[3].level == 70 && s.globals[FM1_STATE_G_DRLVL] == 70 && !s.tracks[3].mute && s.live.mutes == 4);
    res.u.mix.track = FM1_STATE_NTRK;
    {
        uint32_t v0 = s.version;
        fm1_sync_result(&s, &r, &res);
        CHECK(s.version == v0);
    }
    r = rq(SYNC_REQ_TRACK, 3, 0, 0);
    res.byte = 3;
    fm1_sync_result(&s, &r, &res);
    CHECK(s.live.sel == 3);
    res.byte = FM1_STATE_NTRK;
    fm1_sync_result(&s, &r, &res);
    CHECK(s.live.sel == 3);
    /* PRESET 的回显是设备实际应用的下标（可能回绕），落在当时的选中轨上；鼓轨不写 */
    s.live.sel = 2;
    r = rq(SYNC_REQ_PRESET, 4, 9, 0);
    res.byte = 3;
    fm1_sync_result(&s, &r, &res);
    CHECK(s.tracks[2].engine == 4 && s.tracks[2].preset == 3);
    s.live.sel = FM1_STATE_TRK_DRUM;
    {
        uint32_t v0 = s.version;
        fm1_sync_result(&s, &r, &res);                                /* 鼓轨没有预置：不写（即使回显值恰好相同）*/
        CHECK(s.tracks[3].preset == 3 && s.version == v0);
    }
    /* LIVE 回复的 op 不是 0：整份状态照写，静音视图跟随；live_polls 不加 */
    s.live.sel = 0;
    s.live.solos = 0;
    r = rq(SYNC_REQ_LIVE, 6, 7, 1);
    res.u.live = (edp_live_t){.op = 2, .flags = EDP_LIVE_F_PLAYING, .bpm = 130, .mutes = 0x09, .solos = 0x04, .sel = 1,
                              .step = {3, 0, 0, 0}};
    fm1_sync_result(&s, &r, &res);
    CHECK(s.live.solos == 4 && s.live.mutes == 9 && s.live.bpm == 130 && s.live.sel == 1 && s.live.step[0] == 3);
    CHECK(s.tracks[0].mute && !s.tracks[1].mute && s.tracks[3].mute && s.tracks[0].params[FM1_STATE_P_MUTE] == 1);
    CHECK(s.live_polls == 0);
    r.kind = SYNC_REQ_LIVE_OP;
    res.u.live.sel = FM1_STATE_NTRK;
    {
        uint32_t v0 = s.version;
        fm1_sync_result(&s, &r, &res);
        CHECK(s.version == v0);
    }
}

static void case_result_queue_in_order(void)
{
    static const int16_t want[5] = {127, 100, 110};
    sync_req_t r;

    queue_reset();
    /* 同一参数连改三次：TRACK_PARAM 保序不合并 ⇒ 三条请求、三份回执，顺序 == 入队顺序，终值 == 最后一条回执 */
    for (int i = 0; i < 3; i++) {
        r = rq(SYNC_REQ_TRACK_PARAM, 2, 7, (int16_t)(201 + i));
        edit_cmd_t c = cmd(CMD_SET_PARAM, 2, 7, (uint16_t)(201 + i));
        CHECK(fm1_ctrl_enqueue(&r));
        fm1_sync_optimistic(&g_snap, &c);                            /* 执行端：入队后立即乐观更新 */
    }
    CHECK(fm1_ctrl_queue_len() == 3 && g_snap.tracks[2].params[7] == 203);
    drain(want, 3);
    CHECK(g_nseen == 3 && g_nfail == 0);
    CHECK(g_seen[0] == 127 && g_seen[1] == 100 && g_seen[2] == 110);
    CHECK(g_snap.tracks[2].params[7] == 110);
}

static void case_result_queue_coalesced_set(void)
{
    sync_req_t r;
    fm1_ctrl_stats_t st;

    queue_reset();
    /* 在飞的那条不算「队尾待发」：v1 先 peek，v2 / v3 合并成一条排在其后 ⇒ 两份回执 */
    r = rq(SYNC_REQ_SET, 1, 1, 11);
    CHECK(fm1_ctrl_enqueue(&r));
    CHECK(fm1_ctrl_peek() != NULL);
    for (int v = 12; v <= 15; v++) {
        r = rq(SYNC_REQ_SET, 1, 1, (int16_t)v);
        edit_cmd_t c = cmd(CMD_SET_GLOBAL, 1, 0, (uint16_t)v);
        CHECK(fm1_ctrl_enqueue(&r));
        fm1_sync_optimistic(&g_snap, &c);
    }
    fm1_ctrl_stats(&st);
    CHECK(fm1_ctrl_queue_len() == 2 && st.coalesced == 3);           /* 12..15 合成一条 */
    CHECK(g_snap.globals[1] == 15);
    drain((int16_t[]){11, 15}, 2);
    CHECK(g_nseen == 2 && g_seen[0] == 11 && g_seen[1] == 15);       /* 被合并掉的 12/13/14 没有回执：不会把旧值写回 */
    CHECK(g_snap.globals[1] == 15 && g_nfail == 0);
    fm1_ctrl_stats(&st);
    CHECK(st.acked == 2 && st.enqueued - st.coalesced == st.acked);

    /* 队尾连续合并：5 条同 key SET ⇒ 1 条请求、1 份回执 */
    queue_reset();
    for (int v = 21; v <= 25; v++) {
        r = rq(SYNC_REQ_SET, 1, 1, (int16_t)v);
        edit_cmd_t c = cmd(CMD_SET_GLOBAL, 1, 0, (uint16_t)v);
        CHECK(fm1_ctrl_enqueue(&r));
        fm1_sync_optimistic(&g_snap, &c);
    }
    fm1_ctrl_stats(&st);
    CHECK(fm1_ctrl_queue_len() == 1 && st.coalesced == 4 && g_snap.globals[1] == 25);
    drain((int16_t[]){24}, 1);                                       /* 设备钳到 24 */
    CHECK(g_nseen == 1 && g_seen[0] == 24 && g_snap.globals[1] == 24 && g_nfail == 0);
}

static void case_result_queue_failures_keep_optimistic(void)
{
    sync_req_t r;
    uint32_t v0;

    queue_reset();
    /* 重试耗尽：首发 + 两次重发都超时 ⇒ 一份 ok=false 的回执；乐观值留着、版本不动 */
    r = rq(SYNC_REQ_TRACK_PARAM, 2, 7, 999);
    edit_cmd_t c = cmd(CMD_SET_PARAM, 2, 7, 999);
    CHECK(fm1_ctrl_enqueue(&r));
    fm1_sync_optimistic(&g_snap, &c);
    v0 = g_snap.version;
    for (int i = 0; i < 3; i++) {                                   /* 每次 nack 之后要重新 peek 才算重发 */
        CHECK(fm1_ctrl_peek() != NULL);
        fm1_ctrl_nack();
        CHECK(g_nfail == (i == 2 ? 1 : 0));                         /* 前两次是重发，还没放弃 */
    }
    CHECK(g_nseen == 0 && g_snap.tracks[2].params[7] == 999 && g_snap.version == v0);
    /* 断连：清空并回执失败 */
    r = rq(SYNC_REQ_SET, 1, 1, 33);
    c = cmd(CMD_SET_GLOBAL, 1, 0, 33);
    CHECK(fm1_ctrl_enqueue(&r));
    fm1_sync_optimistic(&g_snap, &c);
    v0 = g_snap.version;
    fm1_ctrl_disconnect();
    CHECK(g_nfail == 2 && g_snap.globals[1] == 33 && g_snap.version == v0);
    /* 之后迟到的 ack / nack 没有在飞项可对应：忽略，不产生回执 */
    fm1_ctrl_ack_result(OK(1));
    fm1_ctrl_nack();
    CHECK(g_nfail == 2);
    /* flush（SYNC FLUSH）：同样回执失败 */
    CHECK(fm1_ctrl_enqueue(&r));
    v0 = g_snap.version;
    CHECK(fm1_ctrl_flush() == 1);
    CHECK(g_nfail == 3 && g_snap.version == v0 && g_nfail + g_nseen == 3);
    /* NO_RETRY：一次 nack 即放弃 */
    r = rq(SYNC_REQ_TRACK_PARAM, 2, 7, 44);
    r.flags = SYNC_REQ_NO_RETRY;
    CHECK(fm1_ctrl_enqueue(&r));
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_nack();
    CHECK(g_nfail == 4 && fm1_ctrl_queue_len() == 0);
    /* 队满被拒：没进队列 ⇒ 没有回执 */
    queue_reset();
    r = rq(SYNC_REQ_TRACK_PARAM, 2, 7, 55);
    for (int i = 0; i < 17; i++) {
        r.value = (int16_t)(55 + i);
        if (!fm1_ctrl_enqueue(&r)) CHECK(i == 16);
    }
    fm1_ctrl_disconnect();
    CHECK(g_nfail == 16);
}

static void case_result_queue_track_then_preset(void)
{
    /* 非选中轨换预置 = TRACK + PRESET 一组：PRESET 的回执落在 TRACK 回执之后的选中轨上 */
    sync_req_t group[2] = {rq(SYNC_REQ_TRACK, 2, 0, 0), rq(SYNC_REQ_PRESET, 4, 9, 0)};
    edit_cmd_t c = cmd(CMD_SET_PRESET, 2, 0, 9);
    fm1_result_t res = ok_res(0);

    queue_reset();
    CHECK(fm1_ctrl_enqueue_group(group, 2));
    fm1_sync_optimistic(&g_snap, &c);                                /* 执行端：入队后乐观更新（预置 + need_reload）*/
    CHECK(g_snap.tracks[2].preset == 9 && g_snap.need_reload);
    g_snap.tracks[2].preset = 3;                                     /* 人为把乐观值拿掉，只看回执写了什么 */
    CHECK(fm1_ctrl_peek() != NULL);
    res.byte = 2;
    fm1_ctrl_ack_result(&res);
    CHECK(g_snap.live.sel == 2 && g_snap.tracks[2].preset == 3);
    res.byte = 3;                                                    /* 设备实际应用的下标 */
    CHECK(fm1_ctrl_peek() != NULL);
    fm1_ctrl_ack_result(&res);
    CHECK(g_snap.tracks[2].engine == 4 && g_snap.tracks[2].preset == 3 && g_nfail == 0);
}

static void case_result_steps(void)
{
    fm1_state_steps_t sp = {0};
    fm1_state_steps_data_t data = {.track = 2, .nstep = EDP_NSTEP_MAX};
    sync_req_t r;
    fm1_result_t res = {0};
    edp_step_t st;
    edp_drum_step_t d;
    int8_t nudge;
    uint8_t cond;

    CHECK(fm1_state_steps_commit(&sp, &data));
    res.ok = true;
    /* 合成步写：写后读回的步进第 5 步 */
    r = rq(SYNC_REQ_STEP, 2, 5, 0);
    r.flags = SYNC_REQ_WRITE;
    res.u.step = (edp_step_t){.idx = 5, .n = 2, .note = {60, 64}, .time = EDP_ST_NOTE, .vel = 110};
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    CHECK(fm1_state_steps_get_synth(&sp, 5, &st) && st.n == 2 && st.note[1] == 64 && st.vel == 110);
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    /* 别的轨的步写 / 鼓步写 / 越界：不碰选中轨的数据 */
    r.scope = 1;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
    r = rq(SYNC_REQ_DRUM_STEP, 0, 5, 0);
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
    r = rq(SYNC_REQ_STEP, 2, 64, 0);
    r.flags = SYNC_REQ_WRITE;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
    /* 别的轨的 extras 回执（整轨读 / 单步回显 / 锁写）：区里留的是本轨的数据，不被污染、不触发 extras 重读 */
    {
        fm1_state_steps_t before = sp;
        r = rq(SYNC_REQ_MICRO, 1, 0, 0);                            /* 轨 1 的 MICRO_GET */
        res.u.micro = (edp_micro_t){.cmd = EDP_CMD_MICRO_GET, .track = 1};
        memset(res.u.micro.all, 31, sizeof res.u.micro.all);
        CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
        r = rq(SYNC_REQ_FILL, 1, 0, 0);
        memset(res.u.fill.raw, 0xFF, sizeof res.u.fill.raw);
        CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
        r = rq(SYNC_REQ_LOCK, 1, 5, 123);                           /* 轨 1 的 LOCK_SET 成功：不是本轨的表 */
        r.flags = SYNC_REQ_WRITE;
        r.arg[0] = 7;
        r.arg[1] = 1;
        res.byte = 0;
        CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
        CHECK(memcmp(&sp, &before, sizeof sp) == 0);                /* 版本与数据都不动 */
    }
    /* micro / fill 单步写：钳位回显；整轨读：整份 */
    r = rq(SYNC_REQ_MICRO, 2, 7, 99);
    r.flags = SYNC_REQ_WRITE;
    res.value = 31;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    CHECK(fm1_state_steps_micro(&sp, 7, &nudge) && nudge == 31);
    CHECK(fm1_state_steps_micro(&sp, 8, &nudge) && nudge == 0);      /* 只动这一步 */
    r = rq(SYNC_REQ_FILL, 2, 9, 7);
    r.flags = SYNC_REQ_WRITE;
    res.value = 2;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    CHECK(fm1_state_steps_fill(&sp, 9, &cond) && cond == 2);
    CHECK(fm1_state_steps_fill(&sp, 8, &cond) && cond == 0);
    /* 整轨读：micro 64 字节 / fill 位图整份覆盖 */
    r = rq(SYNC_REQ_MICRO, 2, 0, 0);
    memset(res.u.micro.all, -3, sizeof res.u.micro.all);
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    CHECK(fm1_state_steps_micro(&sp, 7, &nudge) && nudge == -3 && fm1_state_steps_micro(&sp, 63, &nudge) && nudge == -3);
    r.kind = SYNC_REQ_FILL;
    memset(res.u.fill.raw, 0x02, sizeof res.u.fill.raw);
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    CHECK(fm1_state_steps_fill(&sp, 8, &cond) && cond == 2);
    CHECK(fm1_state_steps_fill(&sp, 9, &cond) && cond == 0);        /* 每字节 0x02：步 4k 的条件 2、其余 0 */
    /* 锁：rc 0 ⇒ 表变了、回复里没有表 ⇒ 请求重读 extras；rc 1/2/3 设备没改 ⇒ 无事 */
    r = rq(SYNC_REQ_LOCK, 2, 5, 123);
    r.flags = SYNC_REQ_WRITE;
    r.arg[0] = 7;
    r.arg[1] = 1;
    res.byte = 0;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_EXTRAS);
    res.byte = 3;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
    r.flags = 0;
    res.u.lock = (edp_lock_t){.cmd = EDP_CMD_LOCK_GET, .track = 2, .n = 1, .lock = {{5, 7, 123}}};
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    CHECK(sp.d.locks.n == 1 && sp.d.locks.lock[0].val == 123);
    /* 鼓轨的区：DRUM_STEP 写进；STEP 不进 */
    data.track = FM1_STATE_TRK_DRUM;
    CHECK(fm1_state_steps_commit(&sp, &data));
    r = rq(SYNC_REQ_DRUM_STEP, 0, 3, 0);
    r.flags = SYNC_REQ_WRITE;
    res.u.drum = (edp_drum_step_t){.idx = 3, .on = 0x0104, .lvl = 0x0C};
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_WRITTEN);
    CHECK(fm1_state_steps_get_drum(&sp, 3, &d) && d.on == 0x0104 && d.lvl == 0x0C);
    r.kind = SYNC_REQ_STEP;
    r.scope = FM1_STATE_TRK_DRUM;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
    /* 失败回执 / 没装载 / 空指针：NONE */
    r.kind = SYNC_REQ_DRUM_STEP;
    res.ok = false;
    CHECK(fm1_sync_result_steps(&sp, &r, &res) == FM1_SYNC_RES_NONE);
    res.ok = true;
    CHECK(fm1_sync_result_steps(&(fm1_state_steps_t){0}, &r, &res) == FM1_SYNC_RES_NONE);
    CHECK(fm1_sync_result_steps(NULL, &r, &res) == FM1_SYNC_RES_NONE);
    CHECK(fm1_sync_result_steps(&sp, NULL, &res) == FM1_SYNC_RES_NONE);
    CHECK(fm1_sync_result_steps(&sp, &r, NULL) == FM1_SYNC_RES_NONE);
}

static void case_result_queue_lock_requests_extras(void)
{
    sync_req_t r = rq(SYNC_REQ_LOCK, 2, 5, 123);

    queue_reset();
    r.flags = SYNC_REQ_WRITE;
    r.arg[0] = 7;
    r.arg[1] = 1;
    CHECK(fm1_ctrl_enqueue(&r));
    CHECK(g_extras == 0);                                            /* 入队不回灌：回执才回灌 */
    drain((int16_t[]){0}, 1);
    CHECK(g_extras == 1 && g_nfail == 0);                            /* 回执里 res.byte（rc）由工作壳填：ok_res 给不出 rc≠0 */
}

/* ---- 5D-1a Task 4：音序映射（ADR-014 附录 A.8）-------------------------------------------------------------------------------- */

/* 鼓轨 64 步：步 i 的 on = 1 << (i & 15)，lvl / rat 全 0 */
static fm1_state_steps_data_t drum_data(void)
{
    fm1_state_steps_data_t d = {.track = FM1_STATE_TRK_DRUM, .nstep = EDP_NSTEP_MAX};

    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) d.drum[i].on = (uint16_t)(1u << (i & 15u));
    return d;
}

/* 合成轨 2：全部休止步，只有步 10 有音（60、64，vel 100，音符 0 = GHOST）*/
static fm1_state_steps_data_t synth_data(void)
{
    fm1_state_steps_data_t d = {.track = 2, .nstep = EDP_NSTEP_MAX};

    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
        d.synth[i] = (edp_step_t){.idx = (uint8_t)i, .cmd = EDP_CMD_STEP_GET, .time = EDP_ST_REST};
    }
    d.synth[10] = (edp_step_t){.idx = 10, .n = 2, .note = {60, 64}, .time = EDP_ST_NOTE, .vel = 100, .lvl = EDP_LV_GHOST};
    return d;
}

static fm1_state_steps_t region(const fm1_state_steps_data_t *d)
{
    fm1_state_steps_t sp = {0};

    CHECK(fm1_state_steps_commit(&sp, d));
    return sp;
}

static void case_xlate_micro_fill(void)
{
    fm1_state_t s = snap();
    sync_req_t r = {0};
    edit_cmd_t c = cmd(CMD_SET_MICRO, 2, 7, (uint16_t)(int16_t)-5);

    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_MICRO && r.scope == 2 && r.id == 7 && r.value == -5);
    CHECK(r.flags == SYNC_REQ_WRITE && r.arg[0] == 0 && r.arg[1] == 0 && r.payload == NULL);
    c.v = 31;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1 && r.value == 31);
    c.v = 32;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0); /* 越界：设备会钳，但本地路径先拒 ⇒ 同样不翻译 */
    c.v = (uint16_t)(int16_t)-33;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c = cmd(CMD_SET_MICRO, 2, EDP_NSTEP_MAX, 1);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c = cmd(CMD_SET_MICRO, FM1_STATE_NTRK, 0, 1);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c = cmd(CMD_SET_MICRO, 0, 0, 1);
    CHECK(fm1_sync_xlate(&c, &s, &r, 0) == 0);

    c = cmd(CMD_SET_FILL, 2, 9, 3);
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_FILL && r.scope == 2 && r.id == 9 && r.value == 3 && r.flags == SYNC_REQ_WRITE);
    c.v = 4;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c = cmd(CMD_FILL_STEP, 1, 20, 2); /* 联动下 a/b 已是焦点轨 / 绝对步 */
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1 && r.kind == SYNC_REQ_FILL && r.scope == 1 && r.id == 20 && r.value == 2);
    c.a = 0xFF; /* 焦点不成立时 state_apply 置的 0xFF */
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
}

static void case_xlate_lock(void)
{
    fm1_state_t s = snap();
    sync_req_t r = {0};
    edit_cmd_t c = {.type = CMD_LOCK_SET, .a = 1, .b = 5, .n = 7, .v = 99};

    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_LOCK && r.scope == 1 && r.id == 5 && r.value == 99);
    CHECK(r.flags == SYNC_REQ_WRITE && r.arg[0] == 7 && r.arg[1] == 1 && r.payload == NULL);
    c.type = CMD_LOCK_DEL; /* DEL 忽略 value：删锁 */
    c.v = 123;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1 && r.value == 0 && r.arg[0] == 7 && r.arg[1] == 0);
    c.n = FM1_STATE_P_COUNT; /* 「清该步全部锁」设备不接受 */
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c.n = FM1_STATE_P_COUNT + 1;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c.n = 7;
    c.b = EDP_NSTEP_MAX;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c.b = 5;
    c.a = FM1_STATE_NTRK;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);

    /* LOCK_FOCUS（state_apply 已展开：a=轨 b=步 n=param v=1 加锁 / 0 解锁）：锁值 = 设备快照里该轨该参数的现值 */
    c = (edit_cmd_t){.type = CMD_LOCK_FOCUS, .a = 1, .b = 5, .n = 7, .v = 1};
    s.tracks[1].params[7] = 42;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_LOCK && r.scope == 1 && r.id == 5 && r.value == 42 && r.arg[0] == 7 && r.arg[1] == 1);
    c.v = 0;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 1 && r.value == 0 && r.arg[1] == 0);
    c.v = 2;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0);
    c.v = 1;
    c.a = 0xFF;
    CHECK(fm1_sync_xlate(&c, &s, &r, 1) == 0); /* 没有 NO STEP / NO PARAM 的上下文 */
}

static void case_xlate_transport_and_still_unmapped(void)
{
    fm1_state_t s = snap();
    sync_req_t r = {0};

    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_PLAY}, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_LIVE_OP && r.scope == 1 && r.id == 1 && r.arg[0] == 1 && r.value == 0);
    CHECK(r.flags == SYNC_REQ_NO_RETRY && r.payload == NULL);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_STOP}, &s, &r, 1) == 1 && r.arg[0] == 0 && r.flags == SYNC_REQ_NO_RETRY);
    r = (sync_req_t){0};
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_PLAY_BUTTON, .a = 1}, &s, &r, 1) == 1 && r.arg[0] == 2);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_PLAY_BUTTON, .a = 0}, &s, &r, 1) == 0); /* 松开沿：执行端直接接管 */

    /* 仍未映射（5D-1b Task 5 之后）：pattern CLEAR（执行端用步数据另建请求）、录音配置、CHAIN_*（本地态 /
     * 另走 fm1_sync_chain_xlate）、SECTION_ERASE（协议无等价动作）、发声、声音设计、本地存储、Now/Late 与 SEND 本身 */
    static const edit_cmd_type_t unmapped[] = {
        CMD_REC_CONFIG, CMD_SECTION_ERASE, CMD_CHAIN_BEGIN, CMD_CHAIN_COMMIT,
        CMD_CHAIN_CANCEL, CMD_SONG_SET, CMD_DSYN_SET, CMD_FM6_SET, CMD_PROJECT_LOAD, CMD_TOOLS,
        CMD_SEQ_STORE, CMD_SEQ_SEND,
    };
    for (size_t i = 0; i < sizeof unmapped / sizeof unmapped[0]; i++) {
        edit_cmd_t c = cmd(unmapped[i], 0, 0, 1);
        CHECK(fm1_sync_xlate(&c, &s, &r, 2) == 0);
    }
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_PATTERN, .a = 0, .b = SEQ_PATTERN_CLEAR}, &s, &r, 2) == 0);
    CHECK(!fm1_sync_is_step_cmd(CMD_SET_MICRO) && !fm1_sync_is_step_cmd(CMD_DRUM_HIT));
    CHECK(fm1_sync_is_step_cmd(CMD_TOGGLE_STEP) && fm1_sync_is_step_cmd(CMD_ERASE_NOTE) &&
          fm1_sync_is_step_cmd(CMD_STEP_EDIT) && fm1_sync_is_step_cmd(CMD_DRUM_STEP_WRITE));
}

/* ---- 5D-2 Task 2：原始 MIDI 演奏 + LIVE op 3/6/7/10/11/12（规格 §3.1）-------------------------------------- */

/* 通道取上游默认（GLO > MIDI 不读，DI）：合成轨 0..2 = 1/2/3、鼓轨 3 = 10 */
static void case_xlate_notes(void)
{
    fm1_state_t s = snap();
    sync_req_t r = {0};
    static const uint8_t ch[4] = {1, 2, 3, 10};

    for (uint32_t t = 0; t < 4; t++) {
        memset(&r, 0, sizeof r);
        CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_NOTE_ON, .a = t, .v = 60}, &s, &r, 1) == 1);
        CHECK(r.kind == SYNC_REQ_NOTE && r.scope == ch[t] && r.id == 60 &&
              r.value == APP_STATE_VEL_DEFAULT && r.arg[0] == 1 && r.flags == SYNC_REQ_NO_RETRY &&
              r.payload == NULL);
        memset(&r, 0, sizeof r);
        CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_NOTE_OFF, .a = t, .v = 64}, &s, &r, 1) == 1);
        CHECK(r.kind == SYNC_REQ_NOTE && r.scope == ch[t] && r.id == 64 && r.value == 0 &&
              r.arg[0] == 0 && r.flags == SYNC_REQ_NO_RETRY);
    }
    /* 音高 / 轨号越界、容量 0：不翻译 */
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_NOTE_ON, .a = 0, .v = 128}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_NOTE_OFF, .a = 4, .v = 60}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_NOTE_ON, .a = 0, .v = 60}, &s, &r, 0) == 0);

    /* 鼓 lane → GM canonical 音高（上游 drums.c）；松开（v = 0）= note-off */
    static const uint8_t gm[16] = {36, 35, 38, 39, 42, 46, 44, 37, 40, 43, 48, 49, 51, 70, 63, 56};
    for (uint32_t lane = 0; lane < 16; lane++) {
        memset(&r, 0, sizeof r);
        CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_HIT, .a = lane, .v = 100}, &s, &r, 1) == 1);
        CHECK(r.kind == SYNC_REQ_NOTE && r.scope == 10 && r.id == gm[lane] && r.value == 100 &&
              r.arg[0] == 1 && r.flags == SYNC_REQ_NO_RETRY);
        memset(&r, 0, sizeof r);
        CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_HIT, .a = lane, .v = 0}, &s, &r, 1) == 1);
        CHECK(r.kind == SYNC_REQ_NOTE && r.scope == 10 && r.id == gm[lane] && r.value == 0 && r.arg[0] == 0);
    }
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_HIT, .a = 16, .v = 100}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_HIT, .a = 0, .v = 128}, &s, &r, 1) == 0);
}

/* LIVE_OP 的形状：scope = op、id = 参数个数、arg[] = 参数、NO_RETRY、无载荷 */
static bool is_op(const sync_req_t *r, uint8_t op, uint8_t n, uint8_t a0, uint8_t a1)
{
    return r->kind == SYNC_REQ_LIVE_OP && r->scope == op && r->id == n && r->arg[0] == a0 &&
           (n < 2 || r->arg[1] == a1) && r->flags == SYNC_REQ_NO_RETRY && r->payload == NULL;
}

static void case_xlate_live_ops(void)
{
    fm1_state_t s = snap();
    sync_req_t r = {0};

    /* op 3 punch FX：effect 0..26, on；切换型 ⇒ NO_RETRY */
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_FX, .a = 0, .v = 1}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 3, 2, 0, 1));
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_FX, .a = 26, .v = 0}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 3, 2, 26, 0));
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_FX, .a = 27, .v = 1}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_FX, .a = 3, .v = 2}, &s, &r, 1) == 0);

    /* op 10 THROW：bits 1 reverb / 2 echo，0 松 */
    for (uint32_t bits = 0; bits < 4; bits++) {
        memset(&r, 0, sizeof r);
        CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_THROW, .a = bits}, &s, &r, 1) == 1);
        CHECK(is_op(&r, 10, 1, (uint8_t)bits, 0));
    }
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_THROW, .a = 4}, &s, &r, 1) == 0);

    /* op 11 master：0..126，127 = 交还 MASTER 旋钮 */
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_MASTER, .a = 0}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 11, 1, 0, 0));
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_MASTER, .a = 127}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 11, 1, 127, 0));
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_MASTER, .a = 128}, &s, &r, 1) == 0);

    /* op 6 ROLL：track, note（鼓 lane）, level 0..3, down——4 个参数放不进 arg[3] ⇒ 长参数表（id = 0、
     * value = 4、载荷 = 4 字节，与 chain 同一条路径）*/
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ROLL, .a = 1, .b = 60, .v = 2, .n = 1}, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_LIVE_OP && r.scope == 6 && r.id == 0 && r.value == 4 &&
          r.flags == SYNC_REQ_NO_RETRY && r.payload != NULL);
    CHECK(((const uint8_t *)r.payload)[0] == 1 && ((const uint8_t *)r.payload)[1] == 60 &&
          ((const uint8_t *)r.payload)[2] == 2 && ((const uint8_t *)r.payload)[3] == 1);
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ROLL, .a = 3, .b = 15, .v = 3, .n = 0}, &s, &r, 1) == 1);
    CHECK(r.kind == SYNC_REQ_LIVE_OP && r.scope == 6 && r.id == 0 && r.value == 4 && r.payload != NULL);
    CHECK(((const uint8_t *)r.payload)[0] == 3 && ((const uint8_t *)r.payload)[1] == 15 &&
          ((const uint8_t *)r.payload)[2] == 3 && ((const uint8_t *)r.payload)[3] == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ROLL, .a = 3, .b = 16, .v = 0, .n = 1}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ROLL, .a = 0, .b = 128, .v = 0, .n = 1}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ROLL, .a = 0, .b = 60, .v = 4, .n = 1}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ROLL, .a = 0, .b = 60, .v = 0, .n = 2}, &s, &r, 1) == 0);

    /* op 7 ERASE：track, note（鼓 lane）, down */
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ERASE, .a = 2, .b = 64, .n = 1}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 7, 3, 2, 64) && r.arg[2] == 1);
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ERASE, .a = 3, .b = 0, .n = 0}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 7, 3, 3, 0) && r.arg[2] == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ERASE, .a = 4, .b = 0, .n = 1}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_LIVE_ERASE, .a = 3, .b = 16, .n = 1}, &s, &r, 1) == 0);

    /* op 12 鼓 TUNE / DECAY：另一项取设备 live 状态的解码值（tune −8..7、decay −4..3） */
    s.live.drum_tune[3] = 5;
    s.live.drum_decay[3] = -2;
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_TUNE, .a = 3, .v = 13}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 12, 3, 3, 13) && r.arg[2] == 2);   /* decay −2 + 4 */
    memset(&r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_DECAY, .a = 3, .v = 1}, &s, &r, 1) == 1);
    CHECK(is_op(&r, 12, 3, 3, 13) && r.arg[2] == 1);   /* tune 5 + 8 */
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_TUNE, .a = 16, .v = 8}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_TUNE, .a = 0, .v = 16}, &s, &r, 1) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_DRUM_DECAY, .a = 0, .v = 8}, &s, &r, 1) == 0);
}

/* ---- 5D-1b Task 5：transport / section / chain / song / pattern 的联动映射（ADR-014 附录 A.9）---- */

/* 层键请求：LIVE（op 2）层号 / 白键 0..15 / 按下 1 松开 0、无载荷（flags 另判：翻转键 NO_RETRY、保持电平可重试）*/
static bool is_key(const sync_req_t *r, uint8_t layer, uint8_t key, uint8_t down)
{
    return r->kind == SYNC_REQ_LIVE && r->scope == layer && r->id == key && r->value == down && r->payload == NULL;
}

static void case_xlate_sections(void)
{
    fm1_state_t s = snap();
    sync_req_t r[8] = {0};
    /* 协议 v12 LIVE op 2：SAVE 层键 1..4 = A..D（播放中下一小节，停止立即装载）、5..8 = 存入（白键 = 键号 − 1）*/
    static const edit_cmd_type_t types[] = {CMD_SECTION_LOAD, CMD_SECTION_REQUEST, CMD_SECTION_STORE};

    for (uint32_t slot = 0; slot < 4u; slot++) {
        for (unsigned k = 0; k < 3; k++) {
            const uint8_t key = (uint8_t)((k == 2 ? 4u : 0u) + slot); /* 线上白键 0..3 / 4..7（协议键号 − 1）*/
            edit_cmd_t c = cmd(types[k], slot, 0, 0);

            memset(r, 0, sizeof r);
            CHECK(fm1_sync_xlate(&c, &s, r, 8) == 2);
            CHECK(is_key(&r[0], 7, key, 1) && r[0].flags == SYNC_REQ_NO_RETRY);
            CHECK(is_key(&r[1], 7, key, 0) && r[1].flags == SYNC_REQ_NO_RETRY);
        }
    }
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SECTION_LOAD, .a = 2}, &s, r, 1) == 0); /* 放不下按下 + 松开 */
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SECTION_LOAD, .a = 4}, &s, r, 8) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SECTION_STORE, .a = 9}, &s, r, 8) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SECTION_REQUEST, .a = 4}, &s, r, 8) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SECTION_ERASE, .a = 1}, &s, r, 8) == 0); /* 拒绝：协议无擦除 */
}

static void case_chain_commit_playback_gate(void)
{
    fm1_state_t s = snap();

    s.live.flags = 0;
    CHECK(!fm1_sync_chain_commit_allowed(&s));
    s.live.flags = EDP_LIVE_F_PLAYING;
    CHECK(fm1_sync_chain_commit_allowed(&s));
    s.live.flags |= EDP_LIVE_F_SONG_PLAYS;
    CHECK(!fm1_sync_chain_commit_allowed(&s));
    s.live.flags = EDP_LIVE_F_SONG_PLAYS;
    CHECK(!fm1_sync_chain_commit_allowed(&s));
    CHECK(!fm1_sync_chain_commit_allowed(NULL));
}

static void case_xlate_chain(void)
{
    fm1_state_t s = snap();
    sync_req_t r[8] = {0};
    uint8_t args[FM1_SYNC_CHAIN_ARGS_MAX] = {0};
    uint8_t list[8] = {0, 2, 1, 3, 3, 0, 1, 2};
    edit_cmd_t c = {.type = CMD_CHAIN_COMMIT, .p = list, .n = 8};
    size_t size = 0;

    /* 协议 v12 LIVE op 9：n，随后 n 个 section 0..3（n ≤ 8；0 = chain 停）。参数最多 9 个、放不进 arg[3] ⇒ 载荷 */
    CHECK(fm1_sync_chain_xlate(&c, r, args));
    CHECK(r[0].kind == SYNC_REQ_LIVE_OP && r[0].scope == 9 && r[0].id == 0 && r[0].value == 9);
    CHECK(r[0].flags == SYNC_REQ_NO_RETRY && r[0].payload == args);
    CHECK(args[0] == 8);
    for (unsigned i = 0; i < 8; i++) CHECK(args[1 + i] == list[i]);
    CHECK(fm1_ctrl_payload_size(r, &size) && size == 9);

    c.n = 2;
    CHECK(fm1_sync_chain_xlate(&c, r, args));
    CHECK(r[0].value == 3 && args[0] == 2 && args[1] == 0 && args[2] == 2 && r[0].payload == args);
    CHECK(fm1_ctrl_payload_size(r, &size) && size == 3);
    c.n = 1;
    CHECK(fm1_sync_chain_xlate(&c, r, args) && r[0].value == 2 && args[0] == 1 && args[1] == 0);

    c.n = 0; /* 取消 chain（保留已排队的 section）：无请求 */
    CHECK(!fm1_sync_chain_xlate(&c, r, args));
    c.n = 9; /* 上游 CHAIN_MAX = 8 */
    CHECK(!fm1_sync_chain_xlate(&c, r, args));
    c.n = 3;
    list[1] = 4;
    CHECK(!fm1_sync_chain_xlate(&c, r, args));
    list[1] = 2;
    c.p = NULL;
    CHECK(!fm1_sync_chain_xlate(&c, r, args));
    (void)s;
}

/* 受理但不发请求的命令：CHAIN_BEGIN 只动本地态；CHAIN_CANCEL / COMMIT n=0 在**设备没有链**时无请求（有链 ⇒ 发一条
 * op 9 n=0 停链，见 case_xlate_chain_stop）；SONG_MODE 与设备当前模式相同 ⇒ 键 13 是翻转键，不能发 */
static void case_xlate_silent(void)
{
    fm1_state_t s = snap();

    CHECK(fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_BEGIN, .a = 0}, &s));
    CHECK(fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_BEGIN, .a = 3}, &s));
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_BEGIN, .a = 4}, &s));
    CHECK(s.live.chain_n == 0); /* 设备没有链：取消 / n = 0 的提交都是本地态 */
    CHECK(fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_CANCEL}, &s));
    CHECK(fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_COMMIT, .n = 0}, &s));
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_COMMIT, .n = 1}, &s));
    s.live.chain_n = 2; /* 设备有链在播：取消 / n = 0 的提交要下发停链，不能静默 */
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_CANCEL}, &s));
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_COMMIT, .n = 0}, &s));
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_CHAIN_COMMIT, .n = 0, .p = &(uint8_t){0}}, &s));
    for (unsigned k = 0; k < 2; k++) { /* 请求的模式 = 设备现行模式（LIVE 状态位 2）⇒ 键 13 是翻转键，不能发 */
        s.live.flags = k != 0 ? EDP_LIVE_F_SONG_MODE : 0;
        CHECK(fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_SONG_MODE, .a = k}, &s));
        CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_SONG_MODE, .a = 1u - k}, &s));
    }
    /* 其余命令从不静默 */
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_PLAY}, &s));
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_SECTION_LOAD, .a = 0}, &s));
    CHECK(!fm1_sync_accepted_silent(&(edit_cmd_t){.type = CMD_SECTION_ERASE, .a = 0}, &s));
}

/* 链的停发（控制器裁决，覆盖「n = 0 ⇒ 无请求」）：设备有链（LIVE chain_n > 0）时 CHAIN_CANCEL 与 CHAIN_COMMIT n = 0
 * 各发**一条** LIVE op 9 `[9, 0]`（NO_RETRY）——上游 editor_live.c case 9 `if (a[1] == 0u) chain_n = 0;`，不动 live_req，
 * 排队的 section 保留，正是本地「清 chain、保留已排队 section」的语义；n ≥ 1 的 COMMIT 仍走 fm1_sync_chain_xlate */
static void case_xlate_chain_stop(void)
{
    fm1_state_t s = snap();
    sync_req_t r[4] = {0};

    s.live.chain_n = 3;
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_CHAIN_CANCEL}, &s, r, 4) == 1);
    CHECK(r[0].kind == SYNC_REQ_LIVE_OP && r[0].scope == 9 && r[0].id == 1 && r[0].arg[0] == 0);
    CHECK(r[0].flags == SYNC_REQ_NO_RETRY && r[0].payload == NULL && r[0].value == 0);
    memset(r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_CHAIN_COMMIT, .n = 0}, &s, r, 4) == 1);
    CHECK(r[0].kind == SYNC_REQ_LIVE_OP && r[0].scope == 9 && r[0].id == 1 && r[0].arg[0] == 0 &&
          r[0].flags == SYNC_REQ_NO_RETRY);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_CHAIN_CANCEL}, &s, r, 0) == 0); /* 容量 0 */
    /* 没有链：两条都不出请求（静默受理见 case_xlate_silent）；n ≥ 1 的 COMMIT 不在 xlate 里 */
    s.live.chain_n = 0;
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_CHAIN_CANCEL}, &s, r, 4) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_CHAIN_COMMIT, .n = 0}, &s, r, 4) == 0);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_CHAIN_COMMIT, .n = 2, .p = &(uint8_t){0}}, &s, r, 4) == 0);
    /* CHAIN_BEGIN 永远只在本地 */
    s.live.chain_n = 1;
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_CHAIN_BEGIN, .a = 1}, &s, r, 4) == 0);
}

/* CMD_SEQ_SEND 的 a → 执行端动作（纯判定）：SEND ALL = 0xFF 必须先于「0x80 | 轨」的 DISCARD 匹配（Task 5 评审 Critical：
 * 曾被当成 DISCARD 0x7F，SEND ALL 一条都没发） */
static void case_send_action(void)
{
    uint8_t track = 0xAA;

    CHECK(fm1_sync_send_action(APP_STATE_SEQ_SEND_ALL, &track) == FM1_SYNC_SEND_ALL && track == 0xAA);
    track = 0xAA;
    CHECK(fm1_sync_send_action(APP_STATE_SEQ_SEND_ALL, NULL) == FM1_SYNC_SEND_ALL);
    for (uint32_t t = 0; t < FM1_STATE_NTRK; t++) {
        CHECK(fm1_sync_send_action(t, &track) == FM1_SYNC_SEND_TRACK && track == t);
        CHECK(fm1_sync_send_action(APP_STATE_SEQ_DISCARD | t, &track) == FM1_SYNC_SEND_DISCARD && track == t);
    }
    /* 0x80 单独 = DISCARD 轨 0（标签位与轨号重合，是编码本身）；其余越界 ⇒ INVALID */
    static const uint32_t bad[] = {FM1_STATE_NTRK, 0x7F, APP_STATE_SEQ_DISCARD | FM1_STATE_NTRK, 0x84, 0xFE};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(fm1_sync_send_action(bad[i], &track) == FM1_SYNC_SEND_INVALID);
    }
    CHECK(fm1_sync_send_action(1, NULL) == FM1_SYNC_SEND_TRACK); /* track 可空 */
}

static void case_xlate_song_rec_fill(void)
{
    fm1_state_t s = snap();
    sync_req_t r[8] = {0};
    edit_cmd_t c = {.type = CMD_FILL_CONTROL};

    /* SONG / LOOP 模式 = SAVE 层键 13 = 白键 12（翻转键：只在请求的模式 ≠ 设备现行模式时发，见 case_xlate_silent）*/
    s.live.flags = 0;
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SONG_MODE, .a = 1}, &s, r, 8) == 2);
    CHECK(is_key(&r[0], 7, 12, 1) && is_key(&r[1], 7, 12, 0) && r[0].flags == SYNC_REQ_NO_RETRY);
    s.live.flags = EDP_LIVE_F_SONG_MODE;
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SONG_MODE, .a = 0}, &s, r, 8) == 2);
    CHECK(is_key(&r[0], 7, 12, 1) && is_key(&r[1], 7, 12, 0) && r[0].flags == SYNC_REQ_NO_RETRY);
    s.live.flags = EDP_LIVE_F_SONG_MODE;
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SONG_MODE, .a = 1}, &s, r, 8) == 0); /* 已在该模式：静默受理 */
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SONG_MODE, .a = 2}, &s, r, 8) == 0);
    /* SONG REC = SAVE 层键 14；REC = LIVE op 4（同面板 REC 键）*/
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_SONG_REC}, &s, r, 8) == 2);
    CHECK(is_key(&r[0], 7, 13, 1) && is_key(&r[1], 7, 13, 0) && r[0].flags == SYNC_REQ_NO_RETRY);
    memset(r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&(edit_cmd_t){.type = CMD_REC_TOGGLE}, &s, r, 8) == 1);
    /* 设备只处理 ≥2 字节的 LIVE：op 4 也要带一个哑参数（上游 Requests.live 的 `it + 0`） */
    CHECK(r[0].kind == SYNC_REQ_LIVE_OP && r[0].scope == 4 && r[0].id == 1 && r[0].arg[0] == 0);
    CHECK(r[0].flags == SYNC_REQ_NO_RETRY && r[0].payload == NULL);
    /* FILL：GLO 层键 9（白键 8）按住 = 保持电平（a：1 按下 / 0 松开，各一条）；键 10（白键 9）= 下一小节翻转（b=1 脉冲）*/
    /* 保持电平（键 9）按下 / 松开各一条、**可重试**：松开是幂等的，丢了会让设备的 fill_held 锁死（评审 Minor）*/
    c = (edit_cmd_t){.type = CMD_FILL_CONTROL, .a = 1, .b = 0};
    CHECK(fm1_sync_xlate(&c, &s, r, 8) == 1 && is_key(&r[0], 6, 8, 1));
    CHECK(r[0].flags == 0);
    c.a = 0;
    CHECK(fm1_sync_xlate(&c, &s, r, 8) == 1 && is_key(&r[0], 6, 8, 0) && r[0].flags == 0);
    /* 下一小节（键 10）是翻转：只发一次 */
    c = (edit_cmd_t){.type = CMD_FILL_CONTROL, .a = 0, .b = 1};
    CHECK(fm1_sync_xlate(&c, &s, r, 8) == 1 && is_key(&r[0], 6, 9, 1) && r[0].flags == SYNC_REQ_NO_RETRY);
    c.a = 1;
    CHECK(fm1_sync_xlate(&c, &s, r, 8) == 1 && is_key(&r[0], 6, 9, 1) && r[0].flags == SYNC_REQ_NO_RETRY);
    c = (edit_cmd_t){.type = CMD_FILL_CONTROL, .a = 2, .b = 0};
    CHECK(fm1_sync_xlate(&c, &s, r, 8) == 0);
    c = (edit_cmd_t){.type = CMD_FILL_CONTROL, .a = 0, .b = 2};
    CHECK(fm1_sync_xlate(&c, &s, r, 8) == 0);
}

static void case_xlate_pattern(void)
{
    fm1_state_t s = snap();
    sync_req_t r[APP_STATE_PARAM_BATCH_MAX];
    edit_cmd_t c = cmd(CMD_PATTERN, 1, SEQ_PATTERN_TRANSPOSE, (uint16_t)(int16_t)12);

    /* 协议 v12 LIVE op 8：track, tool（0 shift / 1 length / 2 transpose）, 1 up / 0 down——每个工具一步一条撤销；
     * TRANSPOSE ±n = |n| 条每半音一条（Sloop Go 同此），全部 NO_RETRY */
    memset(r, 0, sizeof r);
    CHECK(fm1_sync_xlate(&c, &s, r, 16) == 12);
    for (unsigned i = 0; i < 12; i++) {
        CHECK(r[i].kind == SYNC_REQ_LIVE_OP && r[i].scope == 8 && r[i].id == 3 && r[i].flags == SYNC_REQ_NO_RETRY);
        CHECK(r[i].arg[0] == 1 && r[i].arg[1] == 2 && r[i].arg[2] == 1 && r[i].payload == NULL);
    }
    c.v = (uint16_t)(int16_t)-12;
    CHECK(fm1_sync_xlate(&c, &s, r, 16) == 12 && r[11].arg[2] == 0);
    CHECK(fm1_sync_xlate(&c, &s, r, 11) == 0); /* 容量放不下整条命令：整条拒绝 */
    c.v = 0;
    CHECK(fm1_sync_xlate(&c, &s, r, 16) == 0);
    c = cmd(CMD_PATTERN, 3, SEQ_PATTERN_TRANSPOSE, 1); /* 鼓轨没有音高（本地同拒）*/
    CHECK(fm1_sync_xlate(&c, &s, r, 16) == 0);
    c = cmd(CMD_PATTERN, 4, SEQ_PATTERN_TRANSPOSE, 1);
    CHECK(fm1_sync_xlate(&c, &s, r, 16) == 0);

    /* ROTATE / LENGTH：一条（tool 0 / 1，方向 = arg 的符号；本地 ±1 一步）*/
    static const struct { uint32_t op; uint8_t tool; } tools[] = {{SEQ_PATTERN_ROTATE, 0}, {SEQ_PATTERN_LENGTH, 1}};
    for (unsigned k = 0; k < 2; k++) {
        for (int dir = -1; dir <= 1; dir += 2) {
            c = cmd(CMD_PATTERN, 2, tools[k].op, (uint16_t)(int16_t)dir);
            memset(r, 0, sizeof r);
            CHECK(fm1_sync_xlate(&c, &s, r, 16) == 1);
            CHECK(r[0].kind == SYNC_REQ_LIVE_OP && r[0].scope == 8 && r[0].id == 3 && r[0].flags == SYNC_REQ_NO_RETRY);
            CHECK(r[0].arg[0] == 2 && r[0].arg[1] == tools[k].tool && r[0].arg[2] == (dir > 0));
        }
        c = cmd(CMD_PATTERN, 2, tools[k].op, 0);
        CHECK(fm1_sync_xlate(&c, &s, r, 16) == 0);
    }
    /* UNDO / REDO = LIVE op 5：0 undo / 1 redo */
    c = cmd(CMD_PATTERN, 0, SEQ_PATTERN_UNDO, 0);
    CHECK(fm1_sync_xlate(&c, &s, r, 16) == 1);
    CHECK(r[0].kind == SYNC_REQ_LIVE_OP && r[0].scope == 5 && r[0].id == 1 && r[0].arg[0] == 0);
    CHECK(r[0].flags == SYNC_REQ_NO_RETRY && r[0].payload == NULL);
    c = cmd(CMD_PATTERN, 0, SEQ_PATTERN_REDO, 0);
    CHECK(fm1_sync_xlate(&c, &s, r, 16) == 1 && r[0].scope == 5 && r[0].arg[0] == 1);
}

static void case_step_xlate_drum(void)
{
    fm1_state_steps_data_t cur = drum_data(), synth = synth_data();
    const fm1_state_steps_data_t before = cur;
    fm1_sync_step_t pl;
    sync_req_t r = {0};
    sloop_dstep_t d = {0};
    edit_cmd_t c = {.type = CMD_DRUM_STEP_WRITE, .b = 5, .p = &d};

    d.on[0] = 0x05;
    d.on[1] = 0x80;
    d.lvl[0] = (uint8_t)(EDP_LV_HARD << 2);   /* lane 1 */
    d.lvl[3] = (uint8_t)(EDP_LV_SOFT << 6);   /* lane 15 */
    d.rat[1] = (uint8_t)(1u << 0);            /* lane 4：x2 */
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(r.kind == SYNC_REQ_DRUM_STEP && r.scope == 0 && r.id == 5 && r.value == 0);
    CHECK(r.flags == SYNC_REQ_WRITE && r.payload == &pl.drum);
    CHECK(pl.drum.idx == 5 && pl.drum.on == 0x8005);
    CHECK(pl.drum.lvl == (((uint32_t)EDP_LV_HARD << 2) | ((uint32_t)EDP_LV_SOFT << 30)));
    CHECK(pl.drum.rat == (1u << 8));
    CHECK(edp_drum_lvl(&pl.drum, 1) == EDP_LV_HARD && edp_drum_lvl(&pl.drum, 15) == EDP_LV_SOFT &&
          edp_drum_rat(&pl.drum, 4) == 1 && edp_drum_rat(&pl.drum, 0) == 0);
    /* 越界 / 载荷为空 / 该轨不是鼓轨：拒绝 */
    c.b = EDP_NSTEP_MAX;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    c.b = 5;
    c.p = NULL;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    c.p = &d;
    CHECK(!fm1_sync_step_xlate(&c, &synth, &pl, &r));
    CHECK(!fm1_sync_step_xlate(NULL, &cur, &pl, &r));
    CHECK(!fm1_sync_step_xlate(&c, NULL, &pl, &r));
    CHECK(!fm1_sync_step_xlate(&c, &cur, NULL, &r));
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, NULL));
    CHECK(memcmp(&cur, &before, sizeof cur) == 0); /* 「读」的对象不被改写：新步只在载荷里 */
}

static void case_step_xlate_synth(void)
{
    fm1_state_steps_data_t cur = synth_data(), drum = drum_data();
    const fm1_state_steps_data_t before = cur;
    fm1_sync_step_t pl;
    sync_req_t r = {0};
    const edp_step_t *st = &pl.step;
    edit_cmd_t c = cmd(CMD_TOGGLE_STEP, 2, 3, 64);

    /* 空步 → 开：一个音（v = last_note，0 ⇒ 60）、NOTE、vel 100、flags/lvl/rat 清 0 */
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(r.kind == SYNC_REQ_STEP && r.scope == 2 && r.id == 3 && r.flags == SYNC_REQ_WRITE && r.payload == &pl.step);
    CHECK(st->n == 1 && st->note[0] == 64 && st->note[1] == 0 && st->time == EDP_ST_NOTE && st->vel == 100);
    CHECK(st->flags == 0 && st->lvl == 0 && st->rat == 0 && st->cmd == 0 && st->idx == 3 && !st->has_track);
    c.v = 0;
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r) && pl.step.note[0] == APP_STATE_NOTE_DEFAULT);
    c.v = 128;
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r) && pl.step.note[0] == APP_STATE_NOTE_DEFAULT);

    /* 开着的步 → 关：休止步（该步其余字段清 0）*/
    c = cmd(CMD_TOGGLE_STEP, 2, 10, 0);
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(pl.step.n == 0 && pl.step.time == EDP_ST_REST && pl.step.vel == 0 && pl.step.flags == 0 &&
          pl.step.lvl == 0 && r.id == 10);

    /* ERASE_NOTE：按音高删，后面的音符与 lvl / rat 位前移；没有这个音 / 空步 ⇒ 拒绝（本地的 NOT_FOUND）*/
    c = cmd(CMD_ERASE_NOTE, 2, 10, 60);
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(pl.step.n == 1 && pl.step.note[0] == 64 && pl.step.note[1] == 0 && pl.step.vel == 100);
    CHECK(pl.step.lvl == 0 && pl.step.rat == 0); /* 被删的音符 0（GHOST）带走自己的位 */
    c.v = 64;
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(pl.step.n == 1 && pl.step.note[0] == 60 && pl.step.lvl == EDP_LV_GHOST);
    c.v = 61;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    c.v = 0;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    c.b = 11;
    c.v = 60;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r)); /* 休止步上没有音可删 */

    /* STEP_EDIT 的单步 op */
    sloop_step_edit_t e = {.track = 2, .step = 10, .op = SEQ_STEP_NOTE_DEL, .index = 1};
    c = (edit_cmd_t){.type = CMD_STEP_EDIT, .p = &e};
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(pl.step.n == 1 && pl.step.note[0] == 60 && pl.step.lvl == EDP_LV_GHOST && r.id == 10);
    e.index = 2;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    e = (sloop_step_edit_t){.track = 2, .step = 10, .op = SEQ_STEP_LVL, .index = 1, .value = EDP_LV_HARD};
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(pl.step.lvl == (uint8_t)(EDP_LV_GHOST | (EDP_LV_HARD << 2)) && pl.step.rat == 0);
    e.value = 4;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    e.value = -1;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    /* 删掉带力度位的那个音符：空出的槽清 0（载荷规范化），留下的音符保住自己的位 */
    {
        fm1_state_steps_data_t lv = synth_data(); /* 每次翻译都从未改动的源步出发：给它一个带力度位的音符 1 */
        lv.synth[10].lvl = (uint8_t)(EDP_LV_GHOST | (EDP_LV_HARD << 2));
        e = (sloop_step_edit_t){.track = 2, .step = 10, .op = SEQ_STEP_NOTE_DEL, .index = 1};
        CHECK(fm1_sync_step_xlate(&c, &lv, &pl, &r) && pl.step.n == 1 && pl.step.note[0] == 60 &&
              pl.step.lvl == EDP_LV_GHOST && pl.step.rat == 0);
    }
    e = (sloop_step_edit_t){.track = 2, .step = 10, .op = SEQ_STEP_RAT, .index = 0, .value = 2};
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r) && pl.step.rat == 2 && pl.step.lvl == EDP_LV_GHOST);
    e = (sloop_step_edit_t){.track = 2, .step = 10, .op = SEQ_STEP_SLIDE, .value = 1};
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r) && pl.step.flags == EDP_SF_SLIDE && pl.step.n == 2);
    e.value = 0;
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r) && pl.step.flags == 0);
    e.value = 2;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    /* LVL / RAT / SLIDE 在休止步上没有目标 */
    e = (sloop_step_edit_t){.track = 2, .step = 12, .op = SEQ_STEP_SLIDE, .value = 1};
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    e = (sloop_step_edit_t){.track = 2, .step = 10, .op = SEQ_STEP_CLEAR};
    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(pl.step.n == 0 && pl.step.time == EDP_ST_REST && pl.step.vel == 0 && pl.step.lvl == 0);
    /* 多步的 op（TIE 链）留 5D-1b；载荷空 / 轨步不符 ⇒ 拒绝 */
    static const sloop_step_op_t multi[] = {SEQ_STEP_SPAN, SEQ_STEP_NOTE_MOVE, SEQ_STEP_NOTE_COPY};
    for (size_t i = 0; i < 3; i++) {
        e = (sloop_step_edit_t){.track = 2, .step = 10, .op = multi[i], .value = 2};
        CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    }
    c.p = NULL;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    e = (sloop_step_edit_t){.track = 1, .step = 10, .op = SEQ_STEP_CLEAR}; /* 不是 cur 这条轨 */
    c.p = &e;
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    e = (sloop_step_edit_t){.track = 2, .step = EDP_NSTEP_MAX, .op = SEQ_STEP_CLEAR}; /* POD 的步号越界 */
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    e = (sloop_step_edit_t){.track = 2, .step = 10, .op = (sloop_step_op_t)(SEQ_STEP_CLEAR + 1)};
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    c = cmd(CMD_STEP_EDIT, 2, 10, 0); /* 载荷为空的 STEP_EDIT */
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    c = cmd(CMD_TOGGLE_STEP, 2, EDP_NSTEP_MAX, 0);
    CHECK(!fm1_sync_step_xlate(&c, &cur, &pl, &r));
    c = cmd(CMD_TOGGLE_STEP, 2, 3, 0);
    CHECK(!fm1_sync_step_xlate(&c, &drum, &pl, &r));
    CHECK(memcmp(&cur, &before, sizeof cur) == 0);
}

static void case_optimistic_steps(void)
{
    fm1_state_steps_t sp = region(&(fm1_state_steps_data_t){.track = FM1_STATE_TRK_DRUM, .nstep = 4});
    fm1_state_steps_data_t cur = drum_data();
    fm1_sync_step_t pl;
    sync_req_t r = {0};
    sloop_dstep_t d = {.on = {0x21, 0}};
    edit_cmd_t c = {.type = CMD_DRUM_STEP_WRITE, .b = 2, .p = &d};

    CHECK(fm1_sync_step_xlate(&c, &cur, &pl, &r));
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_WRITTEN);
    CHECK(sp.d.drum[2].on == 0x0021 && sp.refreshes == 1);
    r = rq(SYNC_REQ_MICRO, FM1_STATE_TRK_DRUM, 2, 7);
    r.flags = SYNC_REQ_WRITE;
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_WRITTEN && sp.d.micro.all[2] == 7);
    r = rq(SYNC_REQ_FILL, FM1_STATE_TRK_DRUM, 3, 2);
    r.flags = SYNC_REQ_WRITE;
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_WRITTEN);
    {
        uint8_t cond;
        CHECK(fm1_state_steps_fill(&sp, 3, &cond) && cond == 2);
    }
    /* 不乐观：锁（回执后重读 extras）、读请求、没载荷的步写、别的轨、没装载、空指针 */
    r = rq(SYNC_REQ_LOCK, FM1_STATE_TRK_DRUM, 2, 5);
    r.flags = SYNC_REQ_WRITE;
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_NONE);
    r = rq(SYNC_REQ_DRUM_STEP, 0, 1, 0);
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_NONE);
    r.flags = SYNC_REQ_WRITE;
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_NONE);
    r = rq(SYNC_REQ_MICRO, 2, 2, 7);
    r.flags = SYNC_REQ_WRITE;
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_NONE && sp.d.micro.all[2] == 7);
    CHECK(fm1_sync_optimistic_steps(NULL, &r) == FM1_SYNC_RES_NONE && fm1_sync_optimistic_steps(&sp, NULL) == FM1_SYNC_RES_NONE);
    /* 回执的读回值覆盖乐观值；失败回执不动 */
    c = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = 2, .p = &(sloop_dstep_t){.on = {0x7F, 0}}};
    (void)fm1_sync_step_xlate(&c, &cur, &pl, &r);
    CHECK(fm1_sync_optimistic_steps(&sp, &r) == FM1_SYNC_RES_WRITTEN && sp.d.drum[2].on == 0x007F);
    fm1_result_t res = {.ok = true};
    res.u.drum = (edp_drum_step_t){.idx = 2, .on = 0x0040, .lvl = 1};
    fm1_sync_result_steps(&sp, &r, &res);
    CHECK(sp.d.drum[2].on == 0x0040 && sp.d.drum[2].lvl == 1);
    res.ok = false;
    res.u.drum.on = 0x0001;
    fm1_sync_result_steps(&sp, &r, &res);
    CHECK(sp.d.drum[2].on == 0x0040); /* 失败：乐观值留着 */
}

/* SEND / CLEAR 经真实 fm1_ctrl 队列 + 载荷池。这批复用例用 **64 块**的池（一组 SEND 刚好占满）钉住「池被占 ⇒ 整组拒、
 * 不半组」的语义；固件的池是 FM1_CTRL_PAYLOAD_BLOCKS = 4 × 64（四轨草稿的 SEND ALL 一组装得下，见
 * case_send_all_pool_fits_every_track）。 */
#define BULK_POOL_BLOCKS 64u
static sync_req_t s_bulk_slots[80];
static uint32_t s_bulk_pool[BULK_POOL_BLOCKS][FM1_CTRL_PAYLOAD_BLOCK_SIZE / sizeof(uint32_t)];

static void bulk_reset(void)
{
    fm1_state_steps_data_t data = drum_data();

    CHECK(fm1_ctrl_init(&(fm1_ctrl_cfg_t){.slots = s_bulk_slots, .capacity = 80, .retry_limit = 2,
                                          .payload_free = fm1_ctrl_payload_free}));
    CHECK(fm1_ctrl_payload_init(&(fm1_ctrl_pool_cfg_t){.blocks = s_bulk_pool,
                                                        .block_size = FM1_CTRL_PAYLOAD_BLOCK_SIZE,
                                                        .count = BULK_POOL_BLOCKS}));
    fm1_ctrl_set_result_cb(result_cb, NULL);
    g_snap = snap();
    memset(&g_steps, 0, sizeof g_steps);
    CHECK(fm1_state_steps_commit(&g_steps, &data));
    g_nseen = g_nfail = g_extras = 0;
}

static void case_send_requests_64_in_order(void)
{
    fm1_state_steps_data_t draft = drum_data(), synth = synth_data();
    sync_req_t reqs[EDP_NSTEP_MAX];
    fm1_ctrl_stats_t st;

    /* 鼓轨草稿：每步都改（on = i + 1），64 条 DRUM_STEP 写按步号排列、载荷各指向草稿的那一步 */
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) draft.drum[i] = (edp_drum_step_t){.on = (uint16_t)(i + 1u)};
    CHECK(fm1_sync_send_requests(&draft, reqs, EDP_NSTEP_MAX - 1) == 0); /* 容量不足：整份拒绝 */
    CHECK(fm1_sync_send_requests(&draft, reqs, EDP_NSTEP_MAX) == EDP_NSTEP_MAX);
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
        CHECK(reqs[i].kind == SYNC_REQ_DRUM_STEP && reqs[i].scope == 0 && reqs[i].id == i);
        CHECK(reqs[i].flags == SYNC_REQ_WRITE && reqs[i].payload == &draft.drum[i]);
    }
    CHECK(fm1_sync_send_requests(NULL, reqs, EDP_NSTEP_MAX) == 0 && fm1_sync_send_requests(&draft, NULL, 8) == 0);
    draft.nstep = 0;
    CHECK(fm1_sync_send_requests(&draft, reqs, EDP_NSTEP_MAX) == 0);
    draft = drum_data();
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) draft.drum[i].on = (uint16_t)(i + 1u);

    bulk_reset();
    CHECK(fm1_ctrl_enqueue_group(reqs, EDP_NSTEP_MAX));
    fm1_ctrl_stats(&st);
    CHECK(fm1_ctrl_queue_len() == EDP_NSTEP_MAX && st.enqueued == EDP_NSTEP_MAX && st.coalesced == 0);
    CHECK(fm1_ctrl_payload_free_count() == 0); /* 64 块刚好占满：同一步连写也不合并、各占一块 */
    /* 池满了：再一条带载荷的请求整组被拒，什么都不入队 */
    {
        sync_req_t one = reqs[0];
        CHECK(!fm1_ctrl_enqueue_group(&one, 1));
        CHECK(fm1_ctrl_queue_len() == EDP_NSTEP_MAX && fm1_ctrl_payload_free_count() == 0);
    }
    /* 按序出队：队头依次是步 0..63，载荷 == 草稿；回执的读回步回灌步数据区 */
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
        const sync_req_t *head = fm1_ctrl_peek();
        CHECK(head != NULL && head->kind == SYNC_REQ_DRUM_STEP && head->id == i);
        CHECK(head->payload != NULL && ((const edp_drum_step_t *)head->payload)->on == i + 1u);
        fm1_result_t res = {.ok = true};
        res.u.drum = (edp_drum_step_t){.idx = (uint8_t)i, .on = (uint16_t)(i + 1u), .lvl = 1u << (2u * 3u)};
        fm1_ctrl_ack_result(&res);
        CHECK(g_steps.d.drum[i].on == i + 1u);
    }
    fm1_ctrl_stats(&st);
    CHECK(fm1_ctrl_queue_len() == 0 && st.acked == EDP_NSTEP_MAX && st.coalesced == 0 && st.dropped == 0);
    CHECK(g_nfail == 0 && fm1_ctrl_payload_free_count() == BULK_POOL_BLOCKS);
    CHECK(g_steps.d.drum[63].lvl == 1u << 6u);

    /* 合成轨草稿：64 条 TRACK_STEP 写（scope = 轨号）*/
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) synth.synth[i].vel = (uint8_t)i;
    CHECK(fm1_sync_send_requests(&synth, reqs, EDP_NSTEP_MAX) == EDP_NSTEP_MAX);
    CHECK(reqs[0].kind == SYNC_REQ_STEP && reqs[0].scope == 2 && reqs[0].id == 0 && reqs[0].payload == &synth.synth[0]);
    CHECK(reqs[63].kind == SYNC_REQ_STEP && reqs[63].scope == 2 && reqs[63].id == 63);
    bulk_reset();
    CHECK(fm1_ctrl_enqueue_group(reqs, EDP_NSTEP_MAX) && fm1_ctrl_queue_len() == EDP_NSTEP_MAX);
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
        const sync_req_t *head = fm1_ctrl_peek();
        CHECK(head != NULL && head->kind == SYNC_REQ_STEP && head->scope == 2 && head->id == i);
        CHECK(((const edp_step_t *)head->payload)->vel == i);
        fm1_result_t res = {.ok = true};
        res.u.step = *(const edp_step_t *)head->payload;
        fm1_ctrl_ack_result(&res);
    }
    CHECK(g_steps.d.drum[10].on == (1u << 10u)); /* 区里装的是鼓轨：合成轨的回执不污染（守卫）*/
    CHECK(fm1_ctrl_queue_len() == 0 && g_nfail == 0);
}

static void case_lock_rc_status(void)
{
    CHECK(fm1_sync_lock_rc_status(0) == SEQ_STATUS_OK);
    CHECK(fm1_sync_lock_rc_status(2) == SEQ_STATUS_INVALID);
    CHECK(fm1_sync_lock_rc_status(3) == SEQ_STATUS_FULL);
    CHECK(fm1_sync_lock_rc_status(1) == SEQ_STATUS_ERROR);
    CHECK(fm1_sync_lock_rc_status(0xFF) == SEQ_STATUS_ERROR);
}

static void case_clear_requests(void)
{
    fm1_state_steps_data_t cur = drum_data(), synth = synth_data(), empty = {.track = FM1_STATE_TRK_DRUM, .nstep = 8};
    sync_req_t reqs[EDP_NSTEP_MAX];

    /* 鼓轨：LEN 内非空的步各一条空步写（载荷 = 常量空步）*/
    memset(reqs, 0xAA, sizeof reqs);
    CHECK(fm1_sync_clear_requests(&cur, 16, reqs, EDP_NSTEP_MAX) == 16);
    for (unsigned i = 0; i < 16; i++) {
        const edp_drum_step_t *p = reqs[i].payload;
        CHECK(reqs[i].kind == SYNC_REQ_DRUM_STEP && reqs[i].id == i && reqs[i].flags == SYNC_REQ_WRITE);
        CHECK(p != NULL && p->on == 0 && p->lvl == 0 && p->rat == 0);
    }
    CHECK(fm1_sync_clear_requests(&cur, 200, reqs, EDP_NSTEP_MAX) == EDP_NSTEP_MAX); /* len 钳到 nstep */
    {   /* len 超过 nstep：只发 nstep 之内的（区里 nstep 之外的步即使非空也不算）*/
        fm1_state_steps_data_t shortd = drum_data();
        shortd.nstep = 4;
        CHECK(fm1_sync_clear_requests(&shortd, 200, reqs, EDP_NSTEP_MAX) == 4);
    }
    CHECK(fm1_sync_clear_requests(&cur, 16, reqs, 15) == 15);                         /* cap 用尽即停 */
    CHECK(fm1_sync_clear_requests(&cur, 0, reqs, EDP_NSTEP_MAX) == 0);
    CHECK(fm1_sync_clear_requests(&empty, 8, reqs, EDP_NSTEP_MAX) == 0);             /* 本来就空：不发 */
    /* 合成轨：只有非休止的步（步 10）*/
    CHECK(fm1_sync_clear_requests(&synth, 64, reqs, EDP_NSTEP_MAX) == 1);
    CHECK(reqs[0].kind == SYNC_REQ_STEP && reqs[0].scope == 2 && reqs[0].id == 10);
    {
        const edp_step_t *p = reqs[0].payload;
        CHECK(p->n == 0 && p->time == EDP_ST_REST && p->flags == 0 && p->vel == 0 && p->lvl == 0 && p->rat == 0);
    }
    CHECK(fm1_sync_clear_requests(&synth, 10, reqs, EDP_NSTEP_MAX) == 0); /* LEN 10 之内没有非空步 */
    CHECK(fm1_sync_clear_requests(NULL, 16, reqs, 8) == 0 && fm1_sync_clear_requests(&cur, 16, NULL, 8) == 0);
}

/* 执行端模型（main.c 的 companion_executor 同构）：Now 下步编辑入队 + 乐观；Late 下步编辑只进草稿、不入队，
 * micro / fill / lock 两种模式都立即入队；SEND = 草稿整份 64 条一组入队后丢弃草稿；池满 / 没草稿 ⇒ 整组拒绝、
 * 草稿保留；断线 ⇒ 队列清空、草稿全丢。 */
static bool model_step_edit(fm1_draft_t *dr, const fm1_state_steps_t *src, const edit_cmd_t *c, fm1_sync_step_t *pl,
                            sync_req_t *r)
{
    const fm1_state_steps_data_t *cur = NULL;

    if (!fm1_draft_current(dr, src, c->type == CMD_DRUM_STEP_WRITE ? FM1_STATE_TRK_DRUM : (uint8_t)c->a, &cur)) return false;
    if (!fm1_sync_step_xlate(c, cur, pl, r)) return false;
    if (dr->late) {
        return fm1_draft_put(dr, src, cur->track, r->id, r->kind == SYNC_REQ_STEP ? &pl->step : NULL,
                             r->kind == SYNC_REQ_DRUM_STEP ? &pl->drum : NULL);
    }
    if (!fm1_ctrl_enqueue_group(r, 1)) return false;
    (void)fm1_sync_optimistic_steps(&g_steps, r);
    return true;
}

static size_t model_send(fm1_draft_t *dr, uint8_t track)
{
    fm1_state_steps_data_t draft;
    sync_req_t reqs[EDP_NSTEP_MAX];
    size_t n;

    if (!fm1_draft_get(dr, track, &draft)) return 0;
    n = fm1_sync_send_requests(&draft, reqs, EDP_NSTEP_MAX);
    if (n == 0 || !fm1_ctrl_enqueue_group(reqs, n)) return 0;
    (void)fm1_draft_drop(dr, track);
    for (size_t i = 0; i < n; i++) {
        fm1_result_t res = {.ok = true};
        if (reqs[i].kind == SYNC_REQ_DRUM_STEP) res.u.drum = draft.drum[i];
        else res.u.step = draft.synth[i];
        (void)fm1_sync_result_steps(&g_steps, &reqs[i], &res); /* 乐观：载荷即预期读回 */
    }
    return n;
}

static void drain_ok_drum(void)
{
    while (fm1_ctrl_queue_len() != 0) {
        const sync_req_t *head = fm1_ctrl_peek();
        fm1_result_t res = {.ok = true};
        if (head->kind == SYNC_REQ_DRUM_STEP) res.u.drum = *(const edp_drum_step_t *)head->payload;
        fm1_ctrl_ack_result(&res);
    }
}

static void case_executor_model_late_then_send(void)
{
    fm1_draft_t dr;
    fm1_sync_step_t pl;
    sync_req_t r = {0};
    fm1_ctrl_stats_t st;

    bulk_reset();
    fm1_draft_init(&dr);
    fm1_state_steps_t *src = &g_steps;

    /* ---- Now：鼓格点一下 ⇒ 一条 DRUM_STEP 入队 + 乐观 ---- */
    edit_cmd_t c = {.type = CMD_DRUM_STEP_WRITE, .b = 5, .p = &(sloop_dstep_t){.on = {0x21, 0}}};
    CHECK(model_step_edit(&dr, src, &c, &pl, &r));
    CHECK(fm1_ctrl_queue_len() == 1 && fm1_ctrl_queue_len() == 1 && g_steps.d.drum[5].on == 0x0021);
    drain_ok_drum();
    CHECK(g_steps.d.drum[5].on == 0x0021 && fm1_draft_mask(&dr) == 0);

    /* ---- Late：步编辑只进草稿 ---- */
    fm1_draft_set_late(&dr, true);
    fm1_state_steps_data_t copy;
    c = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = 0, .p = &(sloop_dstep_t){.on = {0x00, 0}}};
    CHECK(model_step_edit(&dr, src, &c, &pl, &r));
    c = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = 1, .p = &(sloop_dstep_t){.on = {0x02, 0}}};
    CHECK(model_step_edit(&dr, src, &c, &pl, &r));
    c = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = 7, .p = &(sloop_dstep_t){.on = {0x81, 0}}};
    CHECK(model_step_edit(&dr, src, &c, &pl, &r));
    CHECK(fm1_ctrl_queue_len() == 0); /* 不入队 */
    fm1_ctrl_stats(&st);
    CHECK(st.enqueued == 1);          /* 只有 Now 下那一条 */
    CHECK(fm1_draft_mask(&dr) == 0x08);
    CHECK(g_steps.d.drum[0].on == 1 && g_steps.d.drum[1].on == 2 && g_steps.d.drum[7].on == 0x80); /* 源（= 设备）没变 */
    CHECK(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy));
    CHECK(copy.drum[0].on == 0 && copy.drum[1].on == 0x02 && copy.drum[7].on == 0x0081 && copy.drum[5].on == 0x0021);
    CHECK(fm1_draft_ignores_step_push(&dr, FM1_STATE_TRK_DRUM)); /* 该轨的 STEP_CHANGED 忽略 */
    /* 读-改-写以草稿为底：第二次改同一步是在草稿上改 */
    c = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = 7, .p = &(sloop_dstep_t){.on = {0x00, 0}}};
    CHECK(model_step_edit(&dr, src, &c, &pl, &r));
    CHECK(fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy) && copy.drum[7].on == 0 && copy.drum[1].on == 0x02);

    /* Late 下 micro / fill / lock 立即入队（不进草稿）*/
    c = cmd(CMD_SET_MICRO, FM1_STATE_TRK_DRUM, 3, 12);
    CHECK(fm1_sync_xlate(&c, &g_snap, &r, 1) == 1 && r.kind == SYNC_REQ_MICRO && fm1_ctrl_enqueue_group(&r, 1));
    c = cmd(CMD_SET_FILL, FM1_STATE_TRK_DRUM, 4, 1);
    CHECK(fm1_sync_xlate(&c, &g_snap, &r, 1) == 1 && fm1_ctrl_enqueue_group(&r, 1));
    c = (edit_cmd_t){.type = CMD_LOCK_SET, .a = FM1_STATE_TRK_DRUM, .b = 2, .n = 39, .v = 5};
    CHECK(fm1_sync_xlate(&c, &g_snap, &r, 1) == 1 && r.kind == SYNC_REQ_LOCK && fm1_ctrl_enqueue_group(&r, 1));
    CHECK(fm1_ctrl_queue_len() == 3);
    drain((int16_t[]){12, 1, 0}, 3);
    CHECK(g_nfail == 0 && g_extras == 1); /* micro / fill 的钳位回显 + 自源锁 ⇒ 重读 extras */
    CHECK(g_steps.d.micro.all[3] == 12);
    CHECK(fm1_draft_mask(&dr) == 0x08); /* 草稿不受 extras 影响 */

    /* ---- SEND：正好 64 条、按序、不合并；草稿丢弃；步数据区按载荷回灌 ---- */
    CHECK(model_send(&dr, FM1_STATE_TRK_DRUM) == EDP_NSTEP_MAX);
    CHECK(fm1_draft_mask(&dr) == 0 && !fm1_draft_get(&dr, FM1_STATE_TRK_DRUM, &copy));
    fm1_ctrl_stats(&st);
    CHECK(st.enqueued == 1 + 3 + EDP_NSTEP_MAX && st.coalesced == 0);
    for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
        const sync_req_t *head = fm1_ctrl_peek();
        CHECK(head != NULL && head->kind == SYNC_REQ_DRUM_STEP && head->id == i && (head->flags & SYNC_REQ_WRITE));
        fm1_result_t res = {.ok = true}; /* 设备读回 = 写进去的那一步 */
        res.u.drum = *(const edp_drum_step_t *)head->payload;
        fm1_ctrl_ack_result(&res);
    }
    CHECK(fm1_ctrl_queue_len() == 0);
    CHECK(g_steps.d.drum[0].on == 0 && g_steps.d.drum[1].on == 0x02 && g_steps.d.drum[7].on == 0); /* 设备 = 草稿 */
    CHECK(!fm1_draft_ignores_step_push(&dr, FM1_STATE_TRK_DRUM)); /* 草稿没了：STEP_CHANGED 恢复触发重读 */

    /* 没有草稿的轨：SEND 什么都不发 */
    CHECK(model_send(&dr, 2) == 0 && fm1_ctrl_queue_len() == 0);

    /* 池被别的步写占着一块：64 条的 SEND 整组被拒（容量 + 载荷池整组预检），草稿保留 */
    c = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = 9, .p = &(sloop_dstep_t){.on = {0x40, 0}}};
    CHECK(model_step_edit(&dr, src, &c, &pl, &r) && fm1_draft_mask(&dr) == 0x08);
    {
        sync_req_t held = r; /* 一条在飞 / 待发的步写占一块载荷 */
        held.id = 30;
        CHECK(fm1_ctrl_enqueue_group(&held, 1) && fm1_ctrl_payload_free_count() == BULK_POOL_BLOCKS - 1);
        CHECK(model_send(&dr, FM1_STATE_TRK_DRUM) == 0);
        CHECK(fm1_draft_mask(&dr) == 0x08 && fm1_ctrl_queue_len() == 1);
        fm1_ctrl_flush();
        CHECK(model_send(&dr, FM1_STATE_TRK_DRUM) == EDP_NSTEP_MAX && fm1_draft_mask(&dr) == 0);
    }
    fm1_ctrl_flush(); /* 清掉这 64 条（模型只验证入队）*/

    /* 断线：队列清空、草稿全丢（fm1_state_task_on_link 的纯部分）*/
    c = (edit_cmd_t){.type = CMD_DRUM_STEP_WRITE, .b = 12, .p = &(sloop_dstep_t){.on = {0x08, 0}}};
    CHECK(model_step_edit(&dr, src, &c, &pl, &r) && fm1_draft_mask(&dr) == 0x08);
    (void)fm1_ctrl_disconnect();
    fm1_draft_init(&dr);
    CHECK(!dr.late && fm1_draft_mask(&dr) == 0 && fm1_ctrl_queue_len() == 0);
    CHECK(!fm1_draft_put(&dr, src, FM1_STATE_TRK_DRUM, 0, NULL, &pl.drum)); /* 回到 Now：不再产生草稿 */
}

/* ---- 5D-1b Task 2：整步写（CMD_STEP_WRITE）——钢琴卷帘手势的整批结果，每条一条 TRACK_STEP 写请求，一组入队 ---- */

/* 被拒的调用不碰 out / payloads：整个缓冲仍是调用前的填充字节 */
static bool all_bytes(const void *buf, size_t n, uint8_t v)
{
    const uint8_t *p = buf;
    for (size_t i = 0; i < n; i++) {
        if (p[i] != v) return false;
    }
    return true;
}

static sloop_step_batch_t entry(uint8_t idx, uint8_t n, uint8_t n0, uint8_t n1, uint8_t time, uint8_t flags,
                                uint8_t vel, uint8_t lvl, uint8_t rat)
{
    return (sloop_step_batch_t){ .idx = idx, .step = { .n = n, .note = {n0, n1, 0, 0}, .time = time, .flags = flags,
                                                       .vel = vel, .lvl = lvl, .rat = rat } };
}

static void case_step_write_requests(void)
{
    sloop_step_batch_t b[4];
    edp_step_t pl[4];
    sync_req_t r[4];
    edit_cmd_t c = {.type = CMD_STEP_WRITE, .a = 1, .n = 3, .p = b};
    const sloop_step_batch_t gold[3] = {
        entry(9, 2, 60, 64, EDP_ST_NOTE, EDP_SF_ACCENT, 96, 0x09, 0x06),
        entry(2, 1, 67, 0, EDP_ST_TIE, 0, 100, 0, 0),
        entry(40, 0, 0, 0, EDP_ST_REST, EDP_SF_SLIDE, 0, 0, 0),
    };

    memcpy(b, gold, sizeof gold);
    b[0].step.flags = 0xFA | EDP_SF_ACCENT; /* 线上只有 ACCENT / SLIDE 两位：掩成 & 3 */
    b[0].step.micro = -9;                   /* micro / fill 是另一组命令：整步写不带 */
    b[0].step.fill = 3;
    memset(pl, 0xAA, sizeof pl);
    memset(r, 0xAA, sizeof r);
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 3);
    for (unsigned i = 0; i < 3; i++) {
        const edp_step_t *p = &pl[i];
        CHECK(r[i].kind == SYNC_REQ_STEP && r[i].flags == SYNC_REQ_WRITE);
        CHECK(r[i].scope == 1 && r[i].id == gold[i].idx && r[i].value == 0 && r[i].payload == &pl[i]);
        CHECK(p->cmd == 0 && p->idx == gold[i].idx && p->track == 0 && !p->has_track);
        CHECK(p->n == gold[i].step.n && p->note[0] == gold[i].step.note[0] && p->note[1] == gold[i].step.note[1]);
        CHECK(p->note[2] == 0 && p->note[3] == 0);
        CHECK(p->time == gold[i].step.time && p->vel == gold[i].step.vel);
        CHECK(p->lvl == gold[i].step.lvl && p->rat == gold[i].step.rat);
    }
    CHECK(pl[0].flags == 3u); /* (0xFA | ACCENT) & 3：只留线上的两位 */
    CHECK(memcmp(&gold[1], &b[1], sizeof gold[1]) == 0); /* 条目本身不被改写 */
    CHECK(fm1_sync_is_step_cmd(CMD_STEP_WRITE));

    /* 非法 ⇒ 0，且 out / payloads 一个字节都不写（整批预检，不部分翻译） */
    memset(pl, 0x55, sizeof pl);
    memset(r, 0x55, sizeof r);
    c.p = NULL;
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    c.p = b;
    c.n = 0;
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    c.n = 65u;
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    c.n = 1;
    c.a = FM1_STATE_TRK_DRUM; /* 鼓轨没有合成步 */
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    c.a = 1;
    b[0] = entry(EDP_NSTEP_MAX, 1, 60, 0, EDP_ST_NOTE, 0, 96, 0, 0);
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    b[0] = entry(5, 5, 60, 0, EDP_ST_NOTE, 0, 96, 0, 0);
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    b[0] = entry(5, 1, 60, 0, EDP_ST_REST + 1u, 0, 96, 0, 0);
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    b[0] = entry(5, 1, 128, 0, EDP_ST_NOTE, 0, 96, 0, 0);
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    b[0] = entry(5, 1, 60, 128, EDP_ST_NOTE, 0, 96, 0, 0); /* n 之外的槽也不带非法音高 */
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    b[0] = entry(5, 1, 60, 0, EDP_ST_NOTE, 0, 128, 0, 0); /* vel 越界：与 LOCAL 执行端同一份校验 */
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    b[0] = entry(5, 1, 60, 0, EDP_ST_NOTE, 0, 96, 0, 0);
    c.n = 3;
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 2) == 0); /* 容量 < n：整批拒 */
    CHECK(all_bytes(r, sizeof r, 0x55) && all_bytes(pl, sizeof pl, 0x55)); /* 以上每一次拒绝：out / payloads 一字节没写 */
    memset(pl, 0x55, sizeof pl);
    memset(r, 0x55, sizeof r);
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 3) == 3);
    memset(pl, 0x55, sizeof pl);
    memset(r, 0x55, sizeof r);
    c.n = 2;
    b[1] = b[0]; /* idx 重复 */
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    c.n = 3;
    c.type = CMD_SET_PARAM_BATCH; /* 不是整步写：不得把别的载荷当步批解读 */
    CHECK(fm1_sync_step_write_requests(&c, r, pl, 4) == 0);
    c.type = CMD_STEP_WRITE;
    CHECK(fm1_sync_step_write_requests(&c, NULL, pl, 4) == 0);
    CHECK(fm1_sync_step_write_requests(&c, r, NULL, 4) == 0);
    CHECK(fm1_sync_step_write_requests(NULL, r, pl, 4) == 0);
    CHECK(all_bytes(r, sizeof r, 0x55) && all_bytes(pl, sizeof pl, 0x55));
}

/* 整步写的执行端模型（main.c 的 exec_step_edit 同构）：不读设备步；Now ⇒ 整批**一组**入队 + 逐条乐观；Late ⇒ 逐条进草稿 */
static bool model_step_write(fm1_draft_t *dr, const fm1_state_steps_t *src, const edit_cmd_t *c, sync_req_t *reqs,
                             edp_step_t *pl)
{
    size_t n = fm1_sync_step_write_requests(c, reqs, pl, EDP_NSTEP_MAX);

    if (n == 0) return false;
    if (dr->late) {
        for (size_t i = 0; i < n; i++) {
            if (!fm1_draft_put(dr, src, (uint8_t)c->a, reqs[i].id, &pl[i], NULL)) return false;
        }
        return true;
    }
    if (!fm1_ctrl_enqueue_group(reqs, n)) return false;
    for (size_t i = 0; i < n; i++) (void)fm1_sync_optimistic_steps(&g_steps, &reqs[i]);
    return true;
}

static void case_executor_model_step_write(void)
{
    fm1_draft_t dr;
    fm1_state_steps_data_t synth = synth_data(), copy;
    sync_req_t reqs[4];
    edp_step_t pl[4];
    fm1_ctrl_stats_t st;
    sloop_step_batch_t b[4] = {
        entry(9, 2, 60, 64, EDP_ST_NOTE, 0, 96, EDP_LV_HARD, 1),
        entry(2, 1, 67, 0, EDP_ST_NOTE, 0, 100, 0, 0),
        entry(10, 0, 0, 0, EDP_ST_REST, 0, 0, 0, 0), /* 关掉原先有的步 10 */
        entry(9, 1, 60, 0, EDP_ST_NOTE, 0, 96, 0, 0), /* idx 重复：只在末尾的非法用例里进批 */
    };
    edit_cmd_t c = {.type = CMD_STEP_WRITE, .a = 2, .n = 3, .p = b};

    bulk_reset();
    fm1_state_steps_commit(&g_steps, &synth); /* 区里是合成轨 2（bulk_reset 提交的是鼓轨）*/
    fm1_draft_init(&dr);

    /* ---- Now：3 条整步写 = 一组 3 条，顺序与条数不变、不合并；步数据区按载荷乐观回灌 ---- */
    CHECK(g_steps.d.synth[10].n == 2); /* 前提：步 10 原有音 */
    CHECK(model_step_write(&dr, &g_steps, &c, reqs, pl));
    CHECK(fm1_ctrl_queue_len() == 3);
    fm1_ctrl_stats(&st);
    CHECK(st.enqueued == 3 && st.coalesced == 0);
    const uint8_t order[3] = {9, 2, 10};
    for (unsigned i = 0; i < 3; i++) {
        const sync_req_t *head = fm1_ctrl_peek();
        CHECK(head != NULL && head->kind == SYNC_REQ_STEP && head->scope == 2 && head->id == order[i]);
        CHECK(head->flags == SYNC_REQ_WRITE && ((const edp_step_t *)head->payload)->note[0] == pl[i].note[0]);
        fm1_result_t res = {.ok = true}; /* 设备读回 = 写进去的那一步 */
        res.u.step = pl[i];
        fm1_ctrl_ack_result(&res);
    }
    CHECK(fm1_ctrl_queue_len() == 0 && fm1_draft_mask(&dr) == 0 && g_nfail == 0);
    CHECK(g_steps.d.synth[9].n == 2 && g_steps.d.synth[9].note[1] == 64 && g_steps.d.synth[9].lvl == EDP_LV_HARD);
    CHECK(g_steps.d.synth[2].note[0] == 67 && g_steps.d.synth[10].n == 0 && g_steps.d.synth[10].time == EDP_ST_REST);

    /* ---- 整组被拒（载荷池只余 2 块、批有 3 条）：一条都不入队，步数据区不动 ---- */
    {
        static sync_req_t held[BULK_POOL_BLOCKS - 2];
        const fm1_state_steps_data_t before = g_steps.d;

        for (unsigned i = 0; i < BULK_POOL_BLOCKS - 2u; i++) {
            held[i] = (sync_req_t){.kind = SYNC_REQ_STEP, .scope = 2, .id = (uint8_t)i, .flags = SYNC_REQ_WRITE,
                                   .payload = &synth.synth[i]};
        }
        CHECK(fm1_ctrl_enqueue_group(held, BULK_POOL_BLOCKS - 2u) && fm1_ctrl_payload_free_count() == 2);
        CHECK(!model_step_write(&dr, &g_steps, &c, reqs, pl));
        CHECK(fm1_ctrl_queue_len() == BULK_POOL_BLOCKS - 2u && fm1_ctrl_payload_free_count() == 2);
        CHECK(memcmp(&g_steps.d, &before, sizeof before) == 0);
        fm1_ctrl_flush();
    }

    /* ---- Late：只进草稿——不入队、步数据区（= 设备）不动；草稿里 3 步已改、播种来的其余步原样 ---- */
    fm1_draft_set_late(&dr, true);
    CHECK(model_step_write(&dr, &g_steps, &c, reqs, pl));
    CHECK(fm1_ctrl_queue_len() == 0);
    fm1_ctrl_stats(&st);
    CHECK(st.enqueued == 3 + BULK_POOL_BLOCKS - 2u); /* 只有 Now 那一组与占池的 62 条 */
    CHECK(g_steps.d.synth[9].n == 2 && g_steps.d.synth[10].n == 0); /* 设备侧 = 上一次 Now 的结果 */
    CHECK(fm1_draft_mask(&dr) == 0x04 && fm1_draft_ignores_step_push(&dr, 2));
    CHECK(fm1_draft_get(&dr, 2, &copy));
    CHECK(copy.synth[9].n == 2 && copy.synth[9].lvl == EDP_LV_HARD && copy.synth[2].note[0] == 67);
    CHECK(copy.synth[10].n == 0 && copy.synth[10].time == EDP_ST_REST);
    CHECK(copy.synth[40].time == EDP_ST_REST); /* 播种 */
    /* 非法载荷：Late 下也不留草稿 */
    c.n = 4;
    CHECK(!model_step_write(&dr, &g_steps, &c, reqs, pl) && fm1_draft_mask(&dr) == 0x04);
}

/* 执行端模型（main.c 的 companion_executor 同序）：op 8 组入队成功 ⇒ 自源 RELOAD 标记立起（设备随后的 RELOAD push
 * 只重读步、不当成外部重载）；该轨有草稿 ⇒ 草稿基底已变（SEND 前要确认）；入队被拒 ⇒ 都不动 */
static void case_executor_model_pattern(void)
{
    fm1_state_t s = snap();
    fm1_draft_t dr;
    fm1_state_steps_data_t synth = synth_data();
    sync_req_t reqs[APP_STATE_PARAM_BATCH_MAX];
    bool armed = false;
    uint8_t extra = 0;
    uint32_t armed_ms = 0;
    edit_cmd_t c = cmd(CMD_PATTERN, 2, SEQ_PATTERN_TRANSPOSE, (uint16_t)(int16_t)2); /* 步数据区是合成轨 2 */

    bulk_reset();
    fm1_state_steps_commit(&g_steps, &synth);
    fm1_draft_init(&dr);
    fm1_draft_set_late(&dr, true);
    CHECK(fm1_draft_put(&dr, &g_steps, 2, 3, &synth.synth[3], NULL));
    CHECK(!fm1_draft_mark_stale(&dr, 7)); /* 没有草稿的轨：无草稿可标 */
    s.need_reload = false;

    fm1_ctrl_cfg_t cfg = {.slots = g_slots, .capacity = 16, .retry_limit = 2};
    CHECK(fm1_ctrl_init(&cfg));
    size_t n = fm1_sync_xlate(&c, &s, reqs, APP_STATE_PARAM_BATCH_MAX);
    CHECK(n == 2 && fm1_ctrl_enqueue_group(reqs, n));
    armed = true; /* fm1_state_task_mark_self_reload() × n：主标记 + (n − 1) 个信用 */
    armed_ms = 100;
    extra = 1;
    CHECK(fm1_draft_mark_stale(&dr, c.a));
    CHECK(fm1_draft_reload_mask(&dr) == (1u << 2));

    /* 设备的 RELOAD push：一条请求至多一条、上游 ed_sync 可能合并（两条 op 8 落在同一 5 ms tick 只推一条）⇒ 本组的
     * 第二条由短窗的 extra 信用接住（fm1_state_self_reload_take_ext，fm1_state_test 有逐项用例）*/
    CHECK(fm1_state_self_reload_take_ext(&armed, armed_ms, &extra, 100 + FM1_STATE_SELF_EXTRA_MS - 1));
    CHECK(armed && extra == 0); /* 信用用掉一个，主标记还立着（等本组最后一条）*/
    CHECK(fm1_state_self_reload_take_ext(&armed, armed_ms, &extra, 150));
    CHECK(!armed);
    /* 窗口内再来一条（真外部重载）：没有信用也没有标记 ⇒ 按外部处理 */
    CHECK(!fm1_state_self_reload_take_ext(&armed, armed_ms, &extra, 200));

    /* 被拒的组（队列放不下）不立标记：执行端在入队成功之后才标 */
    cfg.capacity = 1;
    CHECK(fm1_ctrl_init(&cfg));
    n = fm1_sync_xlate(&c, &s, reqs, APP_STATE_PARAM_BATCH_MAX);
    CHECK(!fm1_ctrl_enqueue_group(reqs, n));
}

/* SEND ALL 与载荷池（Task 5 评审 Critical 的后半）：固件的池 = 四轨 × NSTEP，四条轨各 64 条写请求一组同时入队都装得下
 * （原 64 块只够一组：第二组必被整组拒，SEND ALL 发了第一轨就停在 Store）；第五组（超出四轨）才被拒。 */
static void case_send_all_pool_fits_every_track(void)
{
    static sync_req_t slots[FM1_CTRL_CAPACITY_DEFAULT >= 512u ? 512u : FM1_CTRL_CAPACITY_DEFAULT];
    static uint32_t pool[FM1_CTRL_PAYLOAD_BLOCKS][FM1_CTRL_PAYLOAD_BLOCK_SIZE / sizeof(uint32_t)];
    static edp_step_t payload[FM1_CTRL_PAYLOAD_BLOCKS];
    sync_req_t reqs[EDP_NSTEP_MAX];
    fm1_state_steps_data_t synth = synth_data();

    CHECK(fm1_ctrl_init(&(fm1_ctrl_cfg_t){.slots = slots, .capacity = 512, .retry_limit = 2,
                                          .payload_free = fm1_ctrl_payload_free}));
    CHECK(fm1_ctrl_payload_init(&(fm1_ctrl_pool_cfg_t){.blocks = pool, .block_size = FM1_CTRL_PAYLOAD_BLOCK_SIZE,
                                                        .count = FM1_CTRL_PAYLOAD_BLOCKS}));
    CHECK(FM1_CTRL_PAYLOAD_BLOCKS == FM1_STATE_NTRK * EDP_NSTEP_MAX);
    for (unsigned g = 0; g < FM1_STATE_NTRK; g++) {
        for (unsigned i = 0; i < EDP_NSTEP_MAX; i++) {
            payload[g * EDP_NSTEP_MAX + i] = synth.synth[i];
            reqs[i] = (sync_req_t){.kind = SYNC_REQ_STEP, .scope = g, .id = i, .flags = SYNC_REQ_WRITE,
                                   .payload = &payload[g * EDP_NSTEP_MAX + i]};
        }
        CHECK(fm1_ctrl_enqueue_group(reqs, EDP_NSTEP_MAX)); /* 第 g + 1 轨的一组 */
        CHECK(fm1_ctrl_queue_len() == (g + 1u) * EDP_NSTEP_MAX);
        CHECK(fm1_ctrl_payload_free_count() == FM1_CTRL_PAYLOAD_BLOCKS - (g + 1u) * EDP_NSTEP_MAX);
    }
    CHECK(!fm1_ctrl_enqueue_group(reqs, EDP_NSTEP_MAX)); /* 第五组：池满，整组拒、不占块 */
    CHECK(fm1_ctrl_queue_len() == FM1_CTRL_PAYLOAD_BLOCKS && fm1_ctrl_payload_free_count() == 0);
    CHECK(fm1_ctrl_flush() == FM1_CTRL_PAYLOAD_BLOCKS && fm1_ctrl_payload_free_count() == FM1_CTRL_PAYLOAD_BLOCKS);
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
    run("回执：参数/全局钳位回显与电平静音视图", case_result_params);
    run("回执：TRACK_MIX / TRACK / PRESET / LIVE", case_result_mix_track_preset_live);
    run("回执顺序：真实队列在序回灌（TRACK_PARAM 保序）", case_result_queue_in_order);
    run("回执顺序：SET 合并只回执一条、在飞项不参与合并", case_result_queue_coalesced_set);
    run("回执失败：重试耗尽/断连/flush 留乐观值", case_result_queue_failures_keep_optimistic);
    run("回执顺序：TRACK + PRESET 一组", case_result_queue_track_then_preset);
    run("回执：步类（步/鼓步/micro/fill/锁）", case_result_steps);
    run("回执：自源 LOCK_SET 经队列 ⇒ 请求重读 extras", case_result_queue_lock_requests_extras);
    run("映射：micro / fill 的请求字段与越界", case_xlate_micro_fill);
    run("映射：lock（写 / 删 / LOCK_FOCUS 取设备现值；param ≥ P_COUNT 不翻译）", case_xlate_lock);
    run("映射：走带 LIVE op 1（NO_RETRY）与仍未映射的命令", case_xlate_transport_and_still_unmapped);
    run("映射：演奏原始 MIDI（合成 1/2/3、鼓 10、GM lane 表、松开 = note-off）", case_xlate_notes);
    run("映射：LIVE op 3/6/7/10/11/12 的参数顺序与 NO_RETRY", case_xlate_live_ops);
    run("步读-改-写：DRUM_STEP_WRITE 信任 cmd.p（整步替换）", case_step_xlate_drum);
    run("步读-改-写：合成步 TOGGLE / ERASE / STEP_EDIT 在设备步上改", case_step_xlate_synth);
    run("乐观步写：步 / micro / fill 回灌请求值、锁不乐观、回执覆盖", case_optimistic_steps);
    run("SEND：正好 64 条按序写请求、一条不合并、池满整组拒", case_send_requests_64_in_order);
    run("SEND ALL：四轨 × 64 条同时入队都装得下、第五组整组拒（载荷池 = 四轨 × NSTEP）", case_send_all_pool_fits_every_track);
    run("CLEAR：LEN 内非空步各一条空步写", case_clear_requests);
    run("锁写回执码 → seq_status（0 OK / 2 INVALID / 3 FULL / 其余 ERROR）", case_lock_rc_status);
    run("执行端模型：Now 入队 + 乐观 / Late 只进草稿 / extras 立即 / SEND 后草稿清 / 断线丢草稿",
        case_executor_model_late_then_send);
    run("整步写：每条一条 TRACK_STEP 写请求、载荷逐字段、flags & 3、非法整批拒", case_step_write_requests);
    run("执行端模型：整步写 Now 整组入队保序 + 乐观 / 整组被拒不写 / Late 只进草稿", case_executor_model_step_write);
    run("映射：section LOAD / REQUEST = SAVE 键 1..4、STORE = 键 5..8（按下 + 松开）、ERASE 拒绝", case_xlate_sections);
    run("chain commit 只在 loop 走带中受理（与 LOCAL 同条件）", case_chain_commit_playback_gate);
    run("映射：chain = LIVE op 9（n + n 个 section 载荷）、n = 0 不出请求", case_xlate_chain);
    run("映射：CHAIN_BEGIN 本地态、无链时 CANCEL / COMMIT n=0 静默、SONG_MODE 同模式静默受理", case_xlate_silent);
    run("映射：有链时 CHAIN_CANCEL / COMMIT n=0 = 一条 LIVE op 9 [9, 0]（停链，NO_RETRY）", case_xlate_chain_stop);
    run("SEND 的 a → 单轨 / SEND ALL / DISCARD（0xFF 不被 0x80 掩码吃掉）", case_send_action);
    run("映射：SONG 模式键 13 / SONG REC 键 14 / REC op 4 / FILL GLO 键 9·10", case_xlate_song_rec_fill);
    run("映射：pattern ROTATE / LENGTH / TRANSPOSE = LIVE op 8、UNDO / REDO = op 5（NO_RETRY）", case_xlate_pattern);
    run("执行端模型：op 8 入队后自源标记立起、有草稿的轨标基底已变", case_executor_model_pattern);
    printf("fm1_sync tests: %d total, %d failed\n", g_total, g_failed);
    return g_failed ? 1 : 0;
}
