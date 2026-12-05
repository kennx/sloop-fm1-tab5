/* sloop-fm1-tab5 — Late 草稿仓（接口注释见 fm1_draft.h）。 */
#include "fm1_draft.h"

#include <string.h>

static bool track_ok(uint8_t track)
{
    return track < FM1_STATE_NTRK;
}

void fm1_draft_init(fm1_draft_t *dr)
{
    if (dr == NULL) return;
    dr->late = false;
    memset(dr->t, 0, sizeof dr->t);
}

void fm1_draft_set_late(fm1_draft_t *dr, bool late)
{
    if (dr != NULL) dr->late = late;
}

uint8_t fm1_draft_mask(const fm1_draft_t *dr)
{
    uint8_t mask = 0;

    if (dr == NULL) return 0;
    for (uint8_t t = 0; t < FM1_STATE_NTRK; t++) {
        if (dr->t[t].used) mask |= (uint8_t)(1u << t);
    }
    return mask;
}

bool fm1_draft_ignores_step_push(const fm1_draft_t *dr, uint8_t track)
{
    return dr != NULL && dr->late && track_ok(track) && dr->t[track].used;
}

bool fm1_draft_get(const fm1_draft_t *dr, uint8_t track, fm1_state_steps_data_t *out)
{
    if (dr == NULL || out == NULL || !track_ok(track) || !dr->t[track].used) return false;
    *out = dr->t[track].d;
    return true;
}

bool fm1_draft_current(const fm1_draft_t *dr, const fm1_state_steps_t *src, uint8_t track,
                       const fm1_state_steps_data_t **out)
{
    if (dr == NULL || out == NULL || !track_ok(track)) return false;
    if (dr->t[track].used) {
        *out = &dr->t[track].d;
        return true;
    }
    if (src == NULL || !fm1_state_steps_current(src, track)) return false;
    *out = &src->d;
    return true;
}

/* 写草稿的前提：Late、轨号合法、下标在 nstep 内 */
static bool put_ok(const fm1_draft_t *dr, uint8_t track, uint8_t idx)
{
    return dr->late && track_ok(track) && idx < EDP_NSTEP_MAX;
}

static bool kind_ok(uint8_t track, const edp_step_t *step, const edp_drum_step_t *drum)
{
    return (track == FM1_STATE_TRK_DRUM) ? (drum != NULL && step == NULL)
                                         : (step != NULL && drum == NULL);
}

/* 该轨的草稿：已有 ⇒ 原样；没有 ⇒ 从步数据源播种。src 不是该轨的有效数据 ⇒ NULL */
static fm1_draft_track_t *seed(fm1_draft_t *dr, const fm1_state_steps_t *src, uint8_t track)
{
    fm1_draft_track_t *t = &dr->t[track];

    if (!t->used) {
        if (src == NULL || !fm1_state_steps_current(src, track)) return NULL;
        t->d = src->d;
        t->used = true;
    }
    return t;
}

bool fm1_draft_put(fm1_draft_t *dr, const fm1_state_steps_t *src, uint8_t track, uint8_t idx,
                   const edp_step_t *step, const edp_drum_step_t *drum)
{
    fm1_draft_track_t *t;

    if (dr == NULL || !put_ok(dr, track, idx) || !kind_ok(track, step, drum)) return false;
    t = seed(dr, src, track);
    if (t == NULL) return false;
    if (idx >= t->d.nstep) return false;
    if (drum != NULL) t->d.drum[idx] = *drum;
    else t->d.synth[idx] = *step;
    return true;
}

/* Late 下的 CLEAR：LEN 内非空的步置空；没有草稿时先播种，但一个非空步都没清掉（本来就空）⇒ 播种出来的
 * 草稿随即丢弃（幻影草稿：SEND 会把它当「有未发送的改动」、Store→Live 还会为它弹对话框）。 */
uint8_t fm1_draft_clear(fm1_draft_t *dr, const fm1_state_steps_t *src, uint8_t track, uint8_t len)
{
    fm1_draft_track_t *t;
    uint8_t cleared = 0;
    bool existed;

    if (dr == NULL || !dr->late || !track_ok(track) || len == 0) return 0;
    existed = dr->t[track].used;
    t = seed(dr, src, track);
    if (t == NULL) return 0;
    if (len > t->d.nstep) len = t->d.nstep;
    for (uint8_t i = 0; i < len; i++) {
        if (track == FM1_STATE_TRK_DRUM) {
            if (t->d.drum[i].on != 0) {
                t->d.drum[i] = (edp_drum_step_t){0};
                cleared++;
            }
        } else if (t->d.synth[i].n != 0 || t->d.synth[i].time != EDP_ST_REST) {
            t->d.synth[i] = (edp_step_t){.time = EDP_ST_REST};
            cleared++;
        }
    }
    if (!existed && cleared == 0) fm1_draft_drop(dr, track);
    return cleared;
}

bool fm1_draft_drop(fm1_draft_t *dr, uint8_t track)
{
    if (dr == NULL || !track_ok(track) || !dr->t[track].used) return false;
    memset(&dr->t[track], 0, sizeof dr->t[track]);
    return true;
}

/* ---- 5D-1b Task 5：基底已变（RELOAD 确认）---- */

/* 有草稿且基底已变的轨（位 t = 轨 t）；NULL ⇒ 0 */
uint8_t fm1_draft_reload_mask(const fm1_draft_t *dr)
{
    uint8_t mask = 0;

    if (dr == NULL) return 0;
    for (uint8_t t = 0; t < FM1_STATE_NTRK; t++) {
        if (dr->t[t].used && dr->t[t].base_changed) mask |= (uint8_t)(1u << t);
    }
    return mask;
}

void fm1_draft_reload(fm1_draft_t *dr, bool self)
{
    if (dr == NULL || self) return;
    for (uint8_t t = 0; t < FM1_STATE_NTRK; t++) {
        if (dr->t[t].used) dr->t[t].base_changed = true;
    }
}

bool fm1_draft_mark_stale(fm1_draft_t *dr, uint8_t track)
{
    if (dr == NULL || !track_ok(track) || !dr->t[track].used) return false;
    dr->t[track].base_changed = true;
    return true;
}
