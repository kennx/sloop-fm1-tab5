/* fm1_sync host 单测：EditCmd → 请求字段、容量边界与设备快照乐观更新；5D-0 起另有回执回灌（DI-80）：单条回执写什么、
 * 经真实 fm1_ctrl 队列的回执顺序（在飞 / 合并 / 重试耗尽 / 断连 / flush）、步类回执。 */
#include <stdio.h>
#include <string.h>

#include "fm1_ctrl.h"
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
    printf("fm1_sync tests: %d total, %d failed\n", g_total, g_failed);
    return g_failed ? 1 : 0;
}
