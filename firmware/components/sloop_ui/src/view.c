/*
 * sloop_ui — 页面读值的执行端视图（契约见 view.h；5C-3 Task 3，ADR-014 §1/§6）。
 */
#include "view.h"

#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "fm1_state_task.h"
#include "param_ids.h"

/* 快照与本地投影的维数必须一致（fm1_state 的初载已按 INFO 维数拒绝不一致的设备） */
_Static_assert(SLOOP_CORE_P_COUNT == FM1_STATE_P_COUNT && SLOOP_CORE_G_COUNT == FM1_STATE_G_COUNT &&
                   APP_STATE_TRACKS == FM1_STATE_NTRK,
               "fm1_state 快照维数与状态层投影不同步");

#define VIEW_P_E0 (SLOOP_CORE_P_COUNT - 8u) /* 引擎槽起点（上游 P_E0） */
#define VIEW_LEVEL_MAX 127

static EXT_RAM_BSS_ATTR fm1_state_t s_snap; /* 设备快照副本（互斥保护；见文件头） */
static SemaphoreHandle_t s_mux;
static volatile bool s_stale; /* 最近一次视图：联动模式下设备快照不可用 */

void sloop_ui_view_init(void)
{
    if (s_mux == NULL) s_mux = xSemaphoreCreateMutex();
}

static bool lock(void)
{
    return s_mux != NULL && xSemaphoreTake(s_mux, portMAX_DELAY) == pdTRUE;
}

static void unlock(void)
{
    xSemaphoreGive(s_mux);
}

/* 持锁调用：设备快照可用 = 副本取到、初载完成且链路未断 */
static bool snap_usable(void)
{
    return fm1_state_task_copy(&s_snap) && s_snap.valid && !s_snap.stale;
}

static uint8_t snap_sel(const fm1_state_t *s)
{
    return s->live.sel < APP_STATE_TRACKS ? s->live.sel : 0u;
}

static uint8_t clamp_level(int16_t v)
{
    return (uint8_t)(v < 0 ? 0 : (v > VIEW_LEVEL_MAX ? VIEW_LEVEL_MAX : v));
}

/* 设备选中轨的 sound 块：下标取快照，名字与预置数取本地上游静态表（sloop_core_sound_read 的镜像） */
static void sound_of(const fm1_state_t *s, uint8_t sel, sloop_sound_snapshot_t *out)
{
    const fm1_state_track_t *t = &s->tracks[sel];
    memset(out, 0, sizeof *out);
    out->nengines = s->info.nengines != 0u ? s->info.nengines : sloop_core_nengines();
    if (sel == APP_STATE_TRACKS - 1u) {
        int32_t kit = t->params[VIEW_P_E0];
        const int32_t kits = sloop_core_nkits();
        out->drum = 1u;
        if (kit < 0) kit = 0;
        if (kits > 0 && kit >= kits) kit = kits - 1;
        if (kits > 0) (void)sloop_core_kit_name((uint32_t)kit, out->kit_name, sizeof out->kit_name);
        return;
    }
    out->engine = (uint8_t)(t->engine % out->nengines);
    (void)sloop_core_engine_name(out->engine, out->engine_name, sizeof out->engine_name);
    out->npresets = sloop_core_npresets(out->engine);
    if (out->npresets != 0u) {
        out->preset = (uint8_t)(t->preset % out->npresets);
        (void)sloop_core_preset_name(out->engine, out->preset, out->preset_name, sizeof out->preset_name);
    }
}

/* 调用方持 s_mux；s 已是可用快照 */
static void overlay(app_state_t *st, const fm1_state_t *s)
{
    const uint8_t sel = snap_sel(s);
    for (uint8_t k = 0; k < APP_STATE_TRACKS; k++) {
        const fm1_state_track_t *t = &s->tracks[k];
        st->core.trk[k].engine = t->engine; /* 鼓轨 = 上游 NENGINES 哨兵，显示层按轨别决定是否使用 */
        st->core.trk[k].preset = t->preset;
        st->core.trk[k].level = clamp_level(t->level); /* 鼓轨 level 即 G_DRLVL */
        st->core.trk[k].mute = t->mute ? 1u : 0u;
        st->core.trk[k].solo = (uint8_t)((s->live.solos >> k) & 1u);
    }
    st->core.selected_track = sel;
    st->core.bpm = (uint16_t)s->live.bpm;
    /* 走带与播放头只读：设备的 playing / 已请求播放（bit0/bit1），以及每轨实时步号（LIVE 快照）。
     * STEP_CHANGED 不带步内容，但 LIVE 的 step[] 就是播放头；页面不据此写任何状态。 */
    st->core.playing = (s->live.flags & (EDP_LIVE_F_PLAYING | EDP_LIVE_F_PLAY_ASKED)) != 0;
    for (uint8_t k = 0; k < APP_STATE_TRACKS; k++) st->core.step_pos[k] = s->live.step[k];
    for (uint8_t id = 0; id < SLOOP_CORE_P_COUNT; id++) st->p[id] = s->tracks[sel].params[id];
    for (uint8_t id = 0; id < SLOOP_CORE_G_COUNT; id++) st->g[id] = s->globals[id];
    sound_of(s, sel, &st->sound);
}

bool sloop_ui_view_apply(app_state_t *st)
{
    bool applied = false;
    if (st == NULL || st->mode != APP_MODE_COMPANION) return false;
    s_stale = true;
    if (lock()) {
        if (snap_usable()) {
            overlay(st, &s_snap);
            s_stale = false;
            applied = true;
        }
        unlock();
    }
    return applied;
}

void sloop_ui_view_copy(app_state_t *st)
{
    state_get_copy(st);
    (void)sloop_ui_view_apply(st);
}

bool sloop_ui_companion(void)
{
    return state_mode() == APP_MODE_COMPANION;
}

bool sloop_ui_view_stale(void)
{
    return sloop_ui_companion() && s_stale;
}

int16_t sloop_ui_param_value(uint8_t track, uint8_t id)
{
    int16_t v = 0;
    if (id >= SLOOP_CORE_P_COUNT) return 0;
    if (!sloop_ui_companion()) return state_read_p(id);
    if (lock()) {
        if (snap_usable()) {
            const uint8_t k = track < APP_STATE_TRACKS ? track : snap_sel(&s_snap);
            v = s_snap.tracks[k].params[id];
        }
        unlock();
    }
    return v;
}

int16_t sloop_ui_global_value(uint8_t id)
{
    int16_t v = 0;
    if (id >= SLOOP_CORE_G_COUNT) return 0;
    if (!sloop_ui_companion()) return state_read_g(id);
    if (lock()) {
        if (snap_usable()) v = s_snap.globals[id];
        unlock();
    }
    return v;
}

uint8_t sloop_ui_selected_track(void)
{
    uint8_t sel = state_selected_track();
    if (!sloop_ui_companion()) return sel;
    if (lock()) {
        if (snap_usable()) sel = snap_sel(&s_snap);
        unlock();
    }
    return sel;
}

uint8_t sloop_ui_selected_engine(void)
{
    if (!sloop_ui_companion()) return state_selected_engine();
    const uint8_t sel = sloop_ui_selected_track();
    uint8_t engine = 0;
    if (sel >= APP_STATE_TRACKS - 1u) return 0;
    if (lock()) {
        if (snap_usable() && s_snap.tracks[sel].engine < SLOOP_CORE_NENGINES) engine = s_snap.tracks[sel].engine;
        unlock();
    }
    return engine;
}

uint8_t sloop_ui_track_level(uint8_t track)
{
    if (track >= APP_STATE_TRACKS) return 0;
    if (!sloop_ui_companion()) {
        /* 状态层只有选中轨的 P_LEVEL 投影：track 0..2 被忽略（见 view.h 的契约），
         * 调用方须先选中该轨。 */
        const int16_t v = track == APP_STATE_TRACKS - 1u ? state_read_g(L_G_DRLVL) : state_read_p(L_P_LEVEL);
        return clamp_level(v);
    }
    uint8_t level = 0;
    if (lock()) {
        if (snap_usable()) level = clamp_level(s_snap.tracks[track].level);
        unlock();
    }
    return level;
}

void sloop_ui_read_sound(sloop_sound_snapshot_t *out)
{
    if (out == NULL) return;
    if (!sloop_ui_companion()) {
        state_read_sound(out);
        return;
    }
    memset(out, 0, sizeof *out);
    out->nengines = sloop_core_nengines();
    if (lock()) {
        if (snap_usable()) sound_of(&s_snap, snap_sel(&s_snap), out);
        unlock();
    }
}

bool sloop_ui_desc_track(uint8_t track, uint32_t id, sloop_desc_t *out)
{
    /* 鼓轨哨兵（上游 NENGINES）：P_E0 = kit、P_E1..P_E7 无描述符 */
    uint32_t engine = track == APP_STATE_TRACKS - 1u ? SLOOP_CORE_NENGINES : 0u;
    if (track >= APP_STATE_TRACKS) return false;
    /* 非 ENGINE 槽（TP[] / INSERT / ENV SYNC）与 LOCAL：本地轨道上下文 */
    if (!sloop_ui_companion() || id < VIEW_P_E0 || id >= SLOOP_CORE_P_COUNT) {
        return sloop_core_desc_track_live(track, id, out);
    }
    if (track != APP_STATE_TRACKS - 1u && lock()) {
        if (snap_usable()) engine = s_snap.tracks[track].engine;
        unlock();
    }
    return sloop_core_desc(SLOOP_DESC_ENGINE, engine, id - VIEW_P_E0, out);
}
