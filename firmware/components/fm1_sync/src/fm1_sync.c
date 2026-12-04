/* sloop-fm1-tab5 — EditCmd → 编辑器协议请求（ADR-014 附录 A）。 */
#include "fm1_sync.h"

#include <stdbool.h>
#include <string.h>

#define FM1_SYNC_G_ENGSEL 20u
#define FM1_SYNC_BPM_MIN 40
#define FM1_SYNC_BPM_MAX 240

static bool track_ok(uint32_t track)
{
    return track < FM1_STATE_NTRK;
}

static size_t one(sync_req_t out[], size_t cap, uint8_t kind, uint8_t scope, uint8_t id, int16_t value)
{
    if (cap == 0) return 0;
    out[0] = (sync_req_t){.kind = kind, .scope = scope, .id = id, .value = value, .flags = 0};
    return 1;
}

size_t fm1_sync_xlate(const edit_cmd_t *cmd, const fm1_state_t *snap, sync_req_t out[], size_t cap)
{
    const fm1_state_track_t *tr;
    bool selected;
    int16_t bpm;

    if (cmd == NULL || snap == NULL || out == NULL || cap == 0) return 0;
    switch (cmd->type) {
    case CMD_SET_PARAM:
        if (!track_ok(cmd->a) || cmd->b >= FM1_STATE_P_COUNT) return 0;
        return one(out, cap, SYNC_REQ_TRACK_PARAM, (uint8_t)cmd->a, (uint8_t)cmd->b, (int16_t)cmd->v);
    case CMD_SET_PARAM_BATCH: {
        const sloop_param_pair_t *pairs = cmd->p;
        if (!track_ok(cmd->a) || pairs == NULL || cmd->n == 0 || cmd->n > cap ||
            cmd->n > APP_STATE_PARAM_BATCH_MAX) return 0;
        for (size_t i = 0; i < cmd->n; i++) {
            if (pairs[i].id >= FM1_STATE_P_COUNT) return 0;
        }
        for (size_t i = 0; i < cmd->n; i++) {
            out[i] = (sync_req_t){.kind = SYNC_REQ_TRACK_PARAM, .scope = (uint8_t)cmd->a,
                                  .id = pairs[i].id, .value = pairs[i].v, .flags = 0};
        }
        return cmd->n;
    }
    case CMD_SET_GLOBAL:
        if (cmd->a >= FM1_STATE_G_COUNT) return 0;
        return one(out, cap, SYNC_REQ_SET, 1, (uint8_t)cmd->a, (int16_t)cmd->v);
    case CMD_SET_BPM:
        bpm = (int16_t)cmd->v;
        if (bpm < FM1_SYNC_BPM_MIN) bpm = FM1_SYNC_BPM_MIN;
        if (bpm > FM1_SYNC_BPM_MAX) bpm = FM1_SYNC_BPM_MAX;
        return one(out, cap, SYNC_REQ_SET, 1, FM1_STATE_G_BPM, bpm);
    case CMD_SELECT_TRACK:
    case CMD_SET_TRACK:
        if (!track_ok(cmd->a)) return 0;
        return one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0);
    case CMD_MUTE:
        if (!track_ok(cmd->a)) return 0;
        tr = &snap->tracks[cmd->a];
        return one(out, cap, SYNC_REQ_TRACK_MIX, (uint8_t)cmd->a, !tr->mute, tr->level);
    case CMD_SOLO:
        if (!track_ok(cmd->a) || cap < 2) return 0;
        out[0] = (sync_req_t){.kind = SYNC_REQ_LIVE, .scope = 6, .id = (uint8_t)(4u + cmd->a),
                              .value = 1, .flags = SYNC_REQ_NO_RETRY};
        out[1] = out[0];
        out[1].value = 0;
        return 2;
    case CMD_SET_ENGINE:
        if (!track_ok(cmd->a) || cmd->a == FM1_STATE_TRK_DRUM || cmd->v >= snap->info.nengines) return 0;
        selected = cmd->a == snap->live.sel;
        if (!selected && cap < 2) return 0;
        out[selected ? 0 : 1] = (sync_req_t){.kind = SYNC_REQ_SET, .scope = 1,
                                               .id = FM1_SYNC_G_ENGSEL, .value = (int16_t)cmd->v,
                                               .flags = 0};
        if (!selected) (void)one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0);
        return selected ? 1 : 2;
    case CMD_SET_PRESET:
        if (!track_ok(cmd->a) || cmd->a == FM1_STATE_TRK_DRUM || cmd->v > 0x7F) return 0;
        selected = cmd->a == snap->live.sel;
        if (!selected && cap < 2) return 0;
        out[selected ? 0 : 1] = (sync_req_t){.kind = SYNC_REQ_PRESET,
                                             .scope = snap->tracks[cmd->a].engine,
                                             .id = (uint8_t)cmd->v, .value = 0, .flags = 0};
        if (!selected) (void)one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0);
        return selected ? 1 : 2;
    default:
        return 0;
    }
}

static void write_begin(fm1_state_t *snap)
{
    snap->version++;
}

static void write_end(fm1_state_t *snap)
{
    snap->version++;
}

static void set_mute(fm1_state_t *snap, uint8_t track, bool mute)
{
    snap->tracks[track].mute = mute;
    snap->tracks[track].params[FM1_STATE_P_MUTE] = mute ? 1 : 0;
    if (mute) snap->live.mutes |= (uint8_t)(1u << track);
    else snap->live.mutes &= (uint8_t)~(1u << track);
}

void fm1_sync_optimistic(fm1_state_t *snap, const edit_cmd_t *cmd)
{
    fm1_state_track_t *tr;
    int16_t bpm;

    if (snap == NULL || cmd == NULL) return;
    write_begin(snap);
    switch (cmd->type) {
    case CMD_SET_PARAM:
        if (!track_ok(cmd->a) || cmd->b >= FM1_STATE_P_COUNT) break;
        tr = &snap->tracks[cmd->a];
        tr->params[cmd->b] = (int16_t)cmd->v;
        if (cmd->b == FM1_STATE_P_LEVEL && cmd->a != FM1_STATE_TRK_DRUM) tr->level = (int16_t)cmd->v;
        if (cmd->b == FM1_STATE_P_MUTE) set_mute(snap, (uint8_t)cmd->a, cmd->v != 0);
        break;
    case CMD_SET_PARAM_BATCH: {
        const sloop_param_pair_t *pairs = cmd->p;
        if (!track_ok(cmd->a) || pairs == NULL) break;
        tr = &snap->tracks[cmd->a];
        for (size_t i = 0; i < cmd->n && i < APP_STATE_PARAM_BATCH_MAX; i++) {
            if (pairs[i].id >= FM1_STATE_P_COUNT) continue;
            tr->params[pairs[i].id] = pairs[i].v;
            if (pairs[i].id == FM1_STATE_P_LEVEL && cmd->a != FM1_STATE_TRK_DRUM) tr->level = pairs[i].v;
            if (pairs[i].id == FM1_STATE_P_MUTE) set_mute(snap, (uint8_t)cmd->a, pairs[i].v != 0);
        }
        break;
    }
    case CMD_SET_GLOBAL:
        if (cmd->a >= FM1_STATE_G_COUNT) break;
        snap->globals[cmd->a] = (int16_t)cmd->v;
        if (cmd->a == FM1_STATE_G_DRLVL) snap->tracks[FM1_STATE_TRK_DRUM].level = (int16_t)cmd->v;
        break;
    case CMD_SET_BPM:
        bpm = (int16_t)cmd->v;
        if (bpm < FM1_SYNC_BPM_MIN) bpm = FM1_SYNC_BPM_MIN;
        if (bpm > FM1_SYNC_BPM_MAX) bpm = FM1_SYNC_BPM_MAX;
        snap->globals[FM1_STATE_G_BPM] = bpm;
        snap->live.bpm = bpm;
        break;
    case CMD_SELECT_TRACK:
    case CMD_SET_TRACK:
        if (track_ok(cmd->a)) snap->live.sel = (uint8_t)cmd->a;
        break;
    case CMD_MUTE:
        if (track_ok(cmd->a)) set_mute(snap, (uint8_t)cmd->a, !snap->tracks[cmd->a].mute);
        break;
    case CMD_SOLO:
        if (track_ok(cmd->a)) snap->live.solos ^= (uint8_t)(1u << cmd->a);
        break;
    case CMD_SET_ENGINE:
        if (track_ok(cmd->a) && cmd->a != FM1_STATE_TRK_DRUM) {
            snap->tracks[cmd->a].engine = (uint8_t)cmd->v;
            snap->need_reload = true;
        }
        break;
    case CMD_SET_PRESET:
        if (track_ok(cmd->a) && cmd->a != FM1_STATE_TRK_DRUM) {
            snap->tracks[cmd->a].preset = (uint8_t)cmd->v;
            snap->need_reload = true;
        }
        break;
    default:
        break;
    }
    write_end(snap);
}

/* 回执回灌（接口注释见 fm1_sync.h）。只写设备回显的值；范围不符（合法请求不会出现）不动快照、不动版本 */
void fm1_sync_result(fm1_state_t *snap, const sync_req_t *req, const fm1_result_t *res)
{
    fm1_state_track_t *tr;
    uint8_t sel;

    if (snap == NULL || req == NULL || res == NULL || !res->ok) return;
    switch (req->kind) {
    case SYNC_REQ_SET:
        if (req->scope > 1 || req->id >= (req->scope == 1 ? FM1_STATE_G_COUNT : FM1_STATE_P_COUNT)) return;
        sel = snap->live.sel;
        if (req->scope == 0 && sel >= FM1_STATE_NTRK) return;
        write_begin(snap);
        if (req->scope == 1) {
            snap->globals[req->id] = res->value;
            if (req->id == FM1_STATE_G_DRLVL) snap->tracks[FM1_STATE_TRK_DRUM].level = res->value;
        } else {
            tr = &snap->tracks[sel];
            tr->params[req->id] = res->value;
            if (req->id == FM1_STATE_P_LEVEL && sel != FM1_STATE_TRK_DRUM) tr->level = res->value;
            if (req->id == FM1_STATE_P_MUTE) set_mute(snap, sel, res->value != 0);
        }
        write_end(snap);
        break;
    case SYNC_REQ_TRACK_PARAM:
        if (req->scope >= FM1_STATE_NTRK || req->id >= FM1_STATE_P_COUNT) return;
        tr = &snap->tracks[req->scope];
        write_begin(snap);
        tr->params[req->id] = res->value;
        if (req->id == FM1_STATE_P_LEVEL && req->scope != FM1_STATE_TRK_DRUM) tr->level = res->value;
        if (req->id == FM1_STATE_P_MUTE) set_mute(snap, req->scope, res->value != 0);
        write_end(snap);
        break;
    case SYNC_REQ_TRACK_MIX:
        if (res->u.mix.track >= FM1_STATE_NTRK) return;
        tr = &snap->tracks[res->u.mix.track];
        write_begin(snap);
        tr->level = res->u.mix.level;
        if (res->u.mix.track == FM1_STATE_TRK_DRUM) snap->globals[FM1_STATE_G_DRLVL] = res->u.mix.level;
        else tr->params[FM1_STATE_P_LEVEL] = res->u.mix.level;
        set_mute(snap, res->u.mix.track, res->u.mix.mute != 0);
        write_end(snap);
        break;
    case SYNC_REQ_TRACK:
        if (res->byte >= FM1_STATE_NTRK) return;
        write_begin(snap);
        snap->live.sel = res->byte;
        write_end(snap);
        break;
    case SYNC_REQ_PRESET:
        sel = snap->live.sel;
        if (sel >= FM1_STATE_TRK_DRUM) return; /* 鼓轨没有预置（xlate 不翻）*/
        write_begin(snap);
        snap->tracks[sel].engine = req->scope;
        snap->tracks[sel].preset = res->byte;
        write_end(snap);
        break;
    case SYNC_REQ_LIVE:
    case SYNC_REQ_LIVE_OP:
        if (res->u.live.sel >= FM1_STATE_NTRK) return;
        write_begin(snap);
        snap->live = res->u.live; /* 回复的 op 是请求的 op（不是 0），不能走 fm1_state_apply_live；状态字节同样是真的 */
        for (unsigned t = 0; t < FM1_STATE_NTRK; t++) set_mute(snap, (uint8_t)t, ((res->u.live.mutes >> t) & 1u) != 0);
        write_end(snap);
        break;
    default:
        break; /* GET / BK / 步类：快照里没有可写的 */
    }
}

fm1_sync_res_t fm1_sync_result_steps(fm1_state_steps_t *sp, const sync_req_t *req, const fm1_result_t *res)
{
    if (sp == NULL || req == NULL || res == NULL || !res->ok || !sp->valid) return FM1_SYNC_RES_NONE;
    const bool write = (req->flags & SYNC_REQ_WRITE) != 0;
    const bool drum_track = sp->d.track == FM1_STATE_TRK_DRUM;
    const fm1_sync_res_t written[] = {FM1_SYNC_RES_NONE, FM1_SYNC_RES_WRITTEN};

    switch (req->kind) {
    case SYNC_REQ_STEP: /* 轨号 / 轨别须与步数据区相符：别的轨的步写不碰选中轨的数据 */
        if (drum_track || req->scope != sp->d.track) return FM1_SYNC_RES_NONE;
        return written[fm1_state_steps_set_synth(sp, req->id, &res->u.step)];
    case SYNC_REQ_DRUM_STEP:
        if (!drum_track) return FM1_SYNC_RES_NONE;
        return written[fm1_state_steps_set_drum(sp, req->id, &res->u.drum)];
    case SYNC_REQ_MICRO:
    case SYNC_REQ_FILL:
    case SYNC_REQ_LOCK:
        /* 读写都只收本轨的：整轨读（micro 64 字节 / fill 位图 / 锁表）与单步回显一样带轨号，别的轨的回执落进来
         * 就让区里装着别的轨的数据却仍 valid；别轨的锁写成功也不该触发本轨的 extras 重读 */
        if (req->scope != sp->d.track) return FM1_SYNC_RES_NONE;
        if (req->kind == SYNC_REQ_MICRO) {
            if (!write) return written[fm1_state_steps_set_extras(sp, &res->u.micro, NULL, NULL)];
            return written[fm1_state_steps_set_micro(sp, req->id, (int8_t)res->value)];
        }
        if (req->kind == SYNC_REQ_FILL) {
            if (!write) return written[fm1_state_steps_set_extras(sp, NULL, &res->u.fill, NULL)];
            return written[fm1_state_steps_set_fill(sp, req->id, (uint8_t)res->value)];
        }
        if (!write) return written[fm1_state_steps_set_extras(sp, NULL, NULL, &res->u.lock)];
        return res->byte == 0 ? FM1_SYNC_RES_EXTRAS : FM1_SYNC_RES_NONE; /* rc 1 越界 / 2 不可锁 / 3 无空槽：设备没改 */
    default:
        return FM1_SYNC_RES_NONE;
    }
}
