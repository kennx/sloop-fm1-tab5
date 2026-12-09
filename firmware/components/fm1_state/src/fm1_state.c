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

/* ---- 步数据区（5D-0 Task 4；接口注释见 fm1_state.h）---- */



void fm1_state_steps_fail(fm1_state_steps_t *sp)
{
    if (!sp) return;
    sp->version++;
    sp->valid = false;
    sp->loads_failed++;
    sp->version++;
}

bool fm1_state_steps_commit(fm1_state_steps_t *sp, const fm1_state_steps_data_t *data)
{
    if (!sp || !data || data->track >= FM1_STATE_NTRK || data->nstep == 0 || data->nstep > EDP_NSTEP_MAX) return false;
    sp->version++;
    sp->d = *data;
    sp->valid = true;
    sp->loads_ok++;
    sp->version++;
    return true;
}

static bool step_idx_ok(const fm1_state_steps_t *sp, uint8_t idx, bool drum)
{
    return idx < sp->d.nstep && (sp->d.track == FM1_STATE_TRK_DRUM) == drum;
}

bool fm1_state_steps_set_synth(fm1_state_steps_t *sp, uint8_t idx, const edp_step_t *step)
{
    if (!sp || !step || !step_idx_ok(sp, idx, false)) return false;
    sp->version++;
    sp->d.synth[idx] = *step;
    sp->refreshes++;
    sp->version++;
    return true;
}

bool fm1_state_steps_set_drum(fm1_state_steps_t *sp, uint8_t idx, const edp_drum_step_t *step)
{
    if (!sp || !step || !step_idx_ok(sp, idx, true)) return false;
    sp->version++;
    sp->d.drum[idx] = *step;
    sp->refreshes++;
    sp->version++;
    return true;
}

bool fm1_state_steps_set_extras(fm1_state_steps_t *sp, const edp_micro_t *micro, const edp_fill_t *fill,
                                const edp_lock_t *lock)
{
    if (!sp || (!micro && !fill && !lock)) return false;
    sp->version++;
    if (micro) sp->d.micro = *micro;
    if (fill) sp->d.fill = *fill;
    if (lock) sp->d.locks = *lock;
    sp->version++;
    return true;
}

bool fm1_state_steps_set_micro(fm1_state_steps_t *sp, uint8_t idx, int8_t nudge)
{
    if (!sp || idx >= sp->d.nstep) return false;
    sp->version++;
    sp->d.micro.all[idx] = nudge;
    sp->version++;
    return true;
}

bool fm1_state_steps_set_fill(fm1_state_steps_t *sp, uint8_t idx, uint8_t cond)
{
    const uint8_t shift = (uint8_t)(2u * (idx & 3u));

    if (!sp || idx >= sp->d.nstep) return false;
    sp->version++;
    sp->d.fill.raw[idx >> 2] = (uint8_t)((sp->d.fill.raw[idx >> 2] & ~(3u << shift)) | ((cond & 3u) << shift));
    sp->version++;
    return true;
}

bool fm1_state_steps_copy(const fm1_state_steps_t *sp, fm1_state_steps_t *out)
{
    if (!sp || !out) return false;
    for (int attempt = 0; attempt < 2; attempt++) {
        const uint32_t v1 = sp->version;
        if (v1 & 1u) continue;
        memcpy(out, sp, sizeof *out);
        if (sp->version == v1) return true;
    }
    return false;
}

bool fm1_state_steps_current(const fm1_state_steps_t *sp, uint8_t sel)
{
    return sp != NULL && sp->valid && sp->d.track == sel;
}

bool fm1_state_steps_get_synth(const fm1_state_steps_t *sp, uint8_t idx, edp_step_t *out)
{
    if (!sp || !out || !sp->valid || !step_idx_ok(sp, idx, false)) return false;
    *out = sp->d.synth[idx];
    return true;
}

bool fm1_state_steps_get_drum(const fm1_state_steps_t *sp, uint8_t idx, edp_drum_step_t *out)
{
    if (!sp || !out || !sp->valid || !step_idx_ok(sp, idx, true)) return false;
    *out = sp->d.drum[idx];
    return true;
}

bool fm1_state_steps_micro(const fm1_state_steps_t *sp, uint8_t idx, int8_t *nudge)
{
    if (!sp || !nudge || !sp->valid || idx >= sp->d.nstep) return false;
    *nudge = sp->d.micro.all[idx];
    return true;
}

bool fm1_state_steps_fill(const fm1_state_steps_t *sp, uint8_t idx, uint8_t *cond)
{
    if (!sp || !cond || !sp->valid || idx >= sp->d.nstep) return false;
    *cond = edp_fill_cond(&sp->d.fill, idx);
    return true;
}

void fm1_state_steps_trig_step(fm1_state_step_trig_t *t, const fm1_state_steps_t *sp, const edp_push_t *push,
                               uint32_t now_ms)
{
    if (!t) return;
    if (!sp || !push || push->a0 >= sp->d.nstep ||
        (push->has_track && push->track < FM1_STATE_NTRK && push->track != sp->d.track)) {
        t->full = true; /* 越界 / 他轨的步 push（多半正跨在选轨变化上）/ 步数据还没装载：整轨重读 */
        t->full_seq++;
    } else {
        t->pending |= 1ull << push->a0;
    }
    t->quiet = true;
    t->last_ms = now_ms;
}

void fm1_state_steps_trig_reload(fm1_state_step_trig_t *t)
{
    if (!t) return;
    t->full = true;
    t->full_seq++;
}

bool fm1_state_self_reload_take(bool *armed, uint32_t armed_ms, uint32_t now_ms)
{
    if (!armed || !*armed) return false;
    *armed = false; /* 取走或作废：标记只对下一条 RELOAD 有效 */
    return (uint32_t)(now_ms - armed_ms) < FM1_STATE_SELF_RELOAD_MS;
}

bool fm1_state_self_reload_take_ext(bool *armed, uint32_t armed_ms, uint8_t *extra, uint32_t now_ms)
{
    if (!armed || !*armed || extra == NULL) return false;
    if ((uint32_t)(now_ms - armed_ms) >= FM1_STATE_SELF_RELOAD_MS) {
        *armed = false; /* 主窗口已过：标记与残留信用一并作废 */
        *extra = 0;
        return false;
    }
    if (*extra != 0u && (uint32_t)(now_ms - armed_ms) < FM1_STATE_SELF_EXTRA_MS) {
        (*extra)--;
        return true;
    }
    *armed = false;
    *extra = 0;
    return true;
}

bool fm1_state_steps_trig_quiet(const fm1_state_step_trig_t *t, uint32_t now_ms)
{
    return t != NULL && t->quiet && (uint32_t)(now_ms - t->last_ms) >= FM1_STATE_STEP_QUIET_MS;
}

void fm1_state_steps_trig_done(fm1_state_step_trig_t *t, bool full, uint32_t full_seq, uint64_t started,
                               uint64_t done_steps)
{
    if (!t) return;
    if (full) {
        if (t->full_seq == full_seq) t->full = false; /* 装载期间又来一条整轨请求：留着，下一轮再读（DI-96）*/
        t->pending &= ~started;
        if (t->pending == 0) t->quiet = false;
    } else {
        t->pending &= ~done_steps;
    }
}
