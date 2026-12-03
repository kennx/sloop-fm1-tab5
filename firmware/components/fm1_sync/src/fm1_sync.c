/* sloop-fm1-tab5 — EditCmd → 编辑器协议请求（ADR-014 附录 A）。 */
#include "fm1_sync.h"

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
