/*
 * sloop-fm1-tab5 — FM-1 设备快照纯函数（接口与写入协议见 fm1_state.h）
 */
#include "fm1_state.h"

#include <string.h>

static void write_begin(fm1_state_t *st)
{
    st->version++;
}

static void write_end(fm1_state_t *st)
{
    st->version++;
}

void fm1_state_begin_load(fm1_state_t *st)
{
    if (!st) return;
    write_begin(st);
    st->stale = false;
    st->failed_step = FM1_STATE_STEP_NONE;
    write_end(st);
}

void fm1_state_end_load(fm1_state_t *st, bool ok, fm1_state_load_step_t failed)
{
    if (!st) return;
    write_begin(st);
    st->valid = ok;
    st->stale = !ok;
    st->failed_step = ok ? FM1_STATE_STEP_NONE : failed;
    if (ok) {
        st->loads_ok++;
    } else {
        st->loads_failed++;
    }
    write_end(st);
}

void fm1_state_mark_stale(fm1_state_t *st)
{
    if (!st) return;
    write_begin(st);
    st->valid = false;
    st->stale = true;
    write_end(st);
}

void fm1_state_set_info(fm1_state_t *st, const fm1_state_info_t *info)
{
    if (!st || !info) return;
    write_begin(st);
    st->info = *info;
    write_end(st);
}

void fm1_state_clear_reload(fm1_state_t *st)
{
    if (!st) return;
    write_begin(st);
    st->need_reload = false;
    write_end(st);
}

void fm1_state_request_reload(fm1_state_t *st)
{
    if (!st) return;
    write_begin(st);
    st->need_reload = true;
    write_end(st);
}

uint32_t fm1_state_push_seq(const fm1_state_t *st)
{
    return st ? st->push.changed + st->push.track_changed : 0;
}

bool fm1_state_apply_dump(fm1_state_t *st, const edp_dump_t *dump, uint8_t sel)
{
    if (!st || !dump || sel >= FM1_STATE_NTRK || dump->p_count > FM1_STATE_P_COUNT ||
        dump->g_count > FM1_STATE_G_COUNT) {
        return false;
    }
    write_begin(st);
    st->tracks[sel].engine = dump->engine;
    st->tracks[sel].preset = dump->preset;
    memcpy(st->tracks[sel].params, dump->p, dump->p_count * sizeof dump->p[0]);
    memcpy(st->globals, dump->g, dump->g_count * sizeof dump->g[0]);
    write_end(st);
    return true;
}

bool fm1_state_apply_track_dump(fm1_state_t *st, const edp_track_dump_t *td)
{
    if (!st || !td || td->track >= FM1_STATE_NTRK || td->p_count > FM1_STATE_P_COUNT) {
        return false;
    }
    write_begin(st);
    st->tracks[td->track].engine = td->engine;
    st->tracks[td->track].preset = td->preset;
    memcpy(st->tracks[td->track].params, td->p, td->p_count * sizeof td->p[0]);
    write_end(st);
    return true;
}

bool fm1_state_apply_track_mix(fm1_state_t *st, const edp_track_mix_t *mix)
{
    fm1_state_track_t *tr;

    if (!st || !mix || mix->track >= FM1_STATE_NTRK) return false;
    tr = &st->tracks[mix->track];
    write_begin(st);
    tr->level = mix->level;
    tr->mute = mix->mute != 0;
    if (mix->track == FM1_STATE_TRK_DRUM) {
        st->globals[FM1_STATE_G_DRLVL] = mix->level;
    } else {
        tr->params[FM1_STATE_P_LEVEL] = mix->level;
    }
    write_end(st);
    return true;
}

bool fm1_state_apply_live(fm1_state_t *st, const edp_live_t *live)
{
    if (!st || !live || live->op != 0) return false;
    write_begin(st);
    st->live = *live;
    for (unsigned t = 0; t < FM1_STATE_NTRK; t++) {
        const bool muted = ((live->mutes >> t) & 1u) != 0;
        st->tracks[t].mute = muted;
        st->tracks[t].params[FM1_STATE_P_MUTE] = muted ? 1 : 0;   /* 上游 TRACK_MIX 回显的 p[P_MUTE] 就是 0/1 */
    }
    st->live_polls++;
    write_end(st);
    return true;
}

bool fm1_state_apply_push(fm1_state_t *st, const edp_push_t *push)
{
    fm1_state_track_t *tr;
    uint8_t id;

    if (!st || !push) return false;
    id = push->a1;
    switch (push->cmd) {
    case EDP_CMD_CHANGED:
        if (push->a0 > 1) return false;
        if (push->a0 == 0) {
            if (st->live.sel >= FM1_STATE_NTRK || id >= FM1_STATE_P_COUNT) return false;
        } else if (id >= FM1_STATE_G_COUNT) {
            return false;
        }
        break;
    case EDP_CMD_TRACK_CHANGED:
        if (push->a0 >= FM1_STATE_NTRK || id >= FM1_STATE_P_COUNT) return false;
        break;
    case EDP_CMD_RELOAD:
    case EDP_CMD_STEP_CHANGED:
        break;
    default:
        return false;
    }

    write_begin(st);
    switch (push->cmd) {
    case EDP_CMD_CHANGED:
        if (push->a0 == 0) {
            tr = &st->tracks[st->live.sel];
            tr->params[id] = push->value;
            if (id == FM1_STATE_P_LEVEL && st->live.sel != FM1_STATE_TRK_DRUM) tr->level = push->value; /* 鼓轨同 TRACK_CHANGED：电平视图 = G_DRLVL */
        } else {
            st->globals[id] = push->value;
            if (id == FM1_STATE_G_DRLVL) st->tracks[FM1_STATE_TRK_DRUM].level = push->value;
        }
        st->push.changed++;
        break;
    case EDP_CMD_TRACK_CHANGED:
        tr = &st->tracks[push->a0];
        tr->params[id] = push->value;
        if (id == FM1_STATE_P_LEVEL && push->a0 != FM1_STATE_TRK_DRUM) {
            tr->level = push->value;   /* 鼓轨的 p[P_LEVEL] 是死参数：其电平视图 = G_DRLVL，只由 TRACK_MIX / CHANGED scope 1 更新 */
        } else if (id == FM1_STATE_P_MUTE) {
            tr->mute = push->value != 0;
        }
        st->push.track_changed++;
        break;
    case EDP_CMD_RELOAD:
        st->need_reload = true;
        if (push->has_track && push->track < FM1_STATE_NTRK) st->live.sel = push->track;
        st->push.reload++;
        break;
    default: /* EDP_CMD_STEP_CHANGED：步数据 5D 再管，只计数 */
        st->push.step_changed++;
        break;
    }
    st->push.has_last = true;
    st->push.last = *push;
    write_end(st);
    return true;
}

bool fm1_state_copy(const fm1_state_t *st, fm1_state_t *out)
{
    if (!st || !out) return false;
    for (int attempt = 0; attempt < 2; attempt++) {
        const uint32_t v1 = st->version;
        if (v1 & 1u) continue;
        memcpy(out, st, sizeof *out);
        if (st->version == v1) return true;
    }
    return false;
}

bool fm1_state_param(const fm1_state_t *st, uint8_t scope, uint8_t id, int16_t *out)
{
    if (!st || !out) return false;
    if (scope == 0) {
        if (st->live.sel >= FM1_STATE_NTRK || id >= FM1_STATE_P_COUNT) return false;
        *out = st->tracks[st->live.sel].params[id];
        return true;
    }
    if (scope == 1) {
        if (id >= FM1_STATE_G_COUNT) return false;
        *out = st->globals[id];
        return true;
    }
    return false;
}
