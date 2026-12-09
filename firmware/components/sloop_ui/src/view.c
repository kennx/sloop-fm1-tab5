/*
 * sloop_ui — 页面读值的执行端视图（契约见 view.h；5C-3 Task 3，ADR-014 §1/§6）。
 */
#include "view.h"

#include <string.h>

#include "esp_attr.h"
#ifndef HOST_TEST
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#endif
#include "editor_proto.h"
#include "fm1_state_task.h"
#include "param_ids.h"
#include "sloop_seq.h"

/* 快照与本地投影的维数必须一致（fm1_state 的初载已按 INFO 维数拒绝不一致的设备） */
_Static_assert(SLOOP_CORE_P_COUNT == FM1_STATE_P_COUNT && SLOOP_CORE_G_COUNT == FM1_STATE_G_COUNT &&
                   APP_STATE_TRACKS == FM1_STATE_NTRK,
               "fm1_state 快照维数与状态层投影不同步");

#define VIEW_P_E0 (SLOOP_CORE_P_COUNT - 8u) /* 引擎槽起点（上游 P_E0） */
#define VIEW_LEVEL_MAX 127
#define VIEW_DRUM (APP_STATE_TRACKS - 1u)

/* 步数据读口的维数与两个数据源一致（本地上游 NSTEP / 设备 INFO nstep；上游 NLOCK） */
_Static_assert(SLOOP_UI_NSTEP == EDP_NSTEP_MAX && SLOOP_UI_NLOCK == EDP_NLOCK_MAX &&
                   SLOOP_UI_FILL_BYTES == EDP_FILL_BYTES,
               "步读口维数与本地 / 设备步数据不同步");

static EXT_RAM_BSS_ATTR fm1_state_t s_snap; /* 设备快照副本（互斥保护；见文件头） */
static EXT_RAM_BSS_ATTR sloop_core_snapshot_t s_local_win; /* LOCAL 的 16 列窗口快照（鼓轨 micro/fill、LEN） */
static EXT_RAM_BSS_ATTR fm1_state_steps_t s_steps_copy;    /* COMPANION 的步区整份副本（fill 位图） */
static EXT_RAM_BSS_ATTR fm1_state_steps_data_t s_draft_copy; /* COMPANION 的 Late 草稿副本（有草稿的轨优先） */
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps_bulk[SLOOP_UI_NSTEP]; /* sloop_ui_steps 的解码暂存（持 view 互斥） */
#ifndef HOST_TEST
static SemaphoreHandle_t s_mux;
#endif
static volatile bool s_stale; /* 最近一次视图：联动模式下设备快照不可用 */

#ifndef HOST_TEST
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
#else
/* host 单测单线程：互斥为空实现（与 sloop_state 的 HOST_TEST 同口径）。 */
void sloop_ui_view_init(void) {}

static bool lock(void)
{
    return true;
}

static void unlock(void) {}
#endif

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
    st->song.enabled = (s->live.flags & EDP_LIVE_F_SONG_MODE) != 0u;
    st->song.running = (s->live.flags & EDP_LIVE_F_SONG_PLAYS) != 0u;
    st->song.index = s->live.song_entry;
    st->song.bar = s->live.song_bar;
    st->song.ready = s->live.stored;
    st->song.live = s->live.section >= 0 && s->live.section < 4 ? (uint8_t)s->live.section : 0xFFu;
    st->song.chain_count = s->live.chain_n;
    st->song.chain_index = s->live.chain_i;
    st->song.srec = (s->live.flags & EDP_LIVE_F_SONG_REC) == 0u ? 0u
                    : (s->live.flags2 & EDP_LIVE_F2_REC_WAIT) != 0u ? 1u : 2u;
    st->song.srec_done = 0u; /* LIVE 没有最近一次录音结果：Song 页显示 N/A，不回放本地旧值。 */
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

bool sloop_ui_transport_active(void)
{
    app_state_t st;
    sloop_ui_view_copy(&st);
    return st.core.playing;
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

bool sloop_ui_song_config(sloop_song_config_t *out)
{
    if (out == NULL) return false;
    if (!sloop_ui_companion()) return sloop_store_song_get(out) == ESP_OK;
    return fm1_state_task_song_copy(out);
}

bool sloop_ui_song_valid(void)
{
    sloop_song_config_t cfg;
    return sloop_ui_song_config(&cfg);
}

bool sloop_ui_song_busy(void)
{
    return sloop_ui_companion() && fm1_state_task_song_busy();
}

uint8_t sloop_ui_song_rc(void)
{
    return sloop_ui_companion() ? fm1_state_task_song_rc() : 0u;
}

void sloop_ui_song_refresh(void)
{
    if (sloop_ui_companion()) fm1_state_task_song_refresh();
}

/* ---- DSYN kit（5E-3 Task 13）：LOCAL 读 core 的 4 kit，COMPANION 读 fm1_state 的 kit 缓存。 ---- */

bool sloop_ui_dsyn_copy(uint8_t kit, sloop_dsyn_kit_t *out)
{
    sloop_dsyn_sound_t snd;
    char name[SLOOP_DSYN_NAME + 1];
    uint8_t crush = 0, src = 0;

    if (out == NULL || kit >= SLOOP_DSYN_KITS) return false;
    if (sloop_ui_companion()) return fm1_state_task_dsyn_copy(kit, out);
    memset(out, 0, sizeof *out);
    for (uint8_t lane = 0; lane < SLOOP_DSYN_LANES; lane++) {
        if (sloop_core_dsyn_read(kit, lane, &snd, lane == 0u ? name : NULL,
                                 lane == 0u ? &crush : NULL, lane == 0u ? &src : NULL) != ESP_OK) {
            memset(out, 0, sizeof *out);
            return false;
        }
        memcpy(out->sound[lane], snd.sound, sizeof out->sound[lane]);
    }
    out->valid = 1;
    memcpy(out->name, name, SLOOP_DSYN_NAME);
    out->name[SLOOP_DSYN_NAME] = '\0';
    out->crush = crush;
    out->src = src;
    return true;
}

bool sloop_ui_dsyn_busy(void)
{
    return sloop_ui_companion() && fm1_state_task_dsyn_busy();
}

uint8_t sloop_ui_dsyn_rc(void)
{
    return sloop_ui_companion() ? fm1_state_task_dsyn_rc() : 0u;
}

bool sloop_ui_dsyn_dirty(void)
{
    return sloop_ui_companion() ? fm1_state_task_dsyn_unsaved() : sloop_store_dsu_dirty();
}

void sloop_ui_dsyn_flush(void)
{
    if (sloop_ui_companion()) fm1_state_task_dsyn_flush();
}

/* ---- FM6 155B patch / 银行（5E-4 Task 18；契约见 view.h） ---- */
#define VIEW_FM6_NAME_OFF 145u /* 上游 FP_NAME：155B 里的 10 字节名字 */
#define VIEW_FM6_NAME_LEN 10u

static void view_fm6_name(const uint8_t patch[SLOOP_FM6_PATCH_SIZE], char out[11])
{
    size_t n = VIEW_FM6_NAME_LEN;

    for (size_t i = 0; i < VIEW_FM6_NAME_LEN; i++) {
        const uint8_t c = patch[VIEW_FM6_NAME_OFF + i];
        out[i] = (char)(c >= 32u && c <= 126u ? c : ' ');
    }
    while (n > 0u && out[n - 1u] == ' ') n--;
    out[n] = '\0';
}

bool sloop_ui_fm6_copy(uint8_t track, uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    if (patch == NULL) return false;
    if (sloop_ui_companion()) return fm1_state_task_fm6_copy(track, patch);
    sloop_fm6_patch_snapshot_t snap;
    const esp_err_t ret = sloop_core_fm6_patch(track, &snap);
    if (ret != ESP_OK && ret != ESP_ERR_NOT_ALLOWED) return false;
    memcpy(patch, snap.patch, SLOOP_FM6_PATCH_SIZE);
    return true;
}

void sloop_ui_fm6_send(uint8_t track, const uint8_t patch[SLOOP_FM6_PATCH_SIZE], bool live)
{
    if (!sloop_ui_companion() || patch == NULL) return;
    (void)fm1_state_task_fm6_send(track, patch, live);
}

void sloop_ui_fm6_refresh(uint8_t track)
{
    if (sloop_ui_companion()) (void)fm1_state_task_fm6_refresh(track);
}

bool sloop_ui_fm6_bank_put(uint8_t index, const uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    if (!sloop_ui_companion() || patch == NULL) return false;
    return fm1_state_task_fm6_bank_put(index, patch);
}

bool sloop_ui_fm6_bank_erase(uint8_t index)
{
    return sloop_ui_companion() && fm1_state_task_fm6_bank_erase(index);
}

bool sloop_ui_fm6_factory_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    if (patch == NULL || index >= EDP_FM6_FACTORY_SLOTS) return false;
    return sloop_ui_companion() && fm1_state_task_fm6_factory_get(index, patch);
}

bool sloop_ui_fm6_bank_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    if (patch == NULL) return false;
    if (sloop_ui_companion()) return fm1_state_task_fm6_bank_get(index, patch);
    uint8_t packed[SLOOP_STORE_BANK_PACKED];
    if (index >= SLOOP_STORE_BANK_SLOTS || !sloop_store_bank_get(index, packed)) return false;
    return sloop_core_fm6_patch_unpack(packed, patch);
}

/* COMPANION 的槽目录：list 缓存里工厂槽在前、银行槽在后 */
static bool view_fm6_slot(uint8_t index, edp_fm6_list_t *list)
{
    if (!fm1_state_task_fm6_list(list)) {
        fm1_state_task_fm6_bank_refresh();
        return false;
    }
    const uint8_t at = (uint8_t)(EDP_FM6_FACTORY_SLOTS + index);
    return index < EDP_FM6_BANK_SLOTS && at < (uint8_t)(list->factory + list->bank);
}

bool sloop_ui_fm6_bank_used(uint8_t index)
{
    if (index >= SLOOP_STORE_BANK_SLOTS) return false;
    if (!sloop_ui_companion()) return sloop_store_bank_used(index);
    edp_fm6_list_t list;
    return view_fm6_slot(index, &list) && list.slot[EDP_FM6_FACTORY_SLOTS + index].used != 0u;
}

bool sloop_ui_fm6_bank_name(uint8_t index, char out[11])
{
    uint8_t patch[SLOOP_FM6_PATCH_SIZE];

    if (out == NULL) return false;
    out[0] = '\0';
    if (index >= SLOOP_STORE_BANK_SLOTS) return false;
    if (!sloop_ui_companion()) {
        uint8_t packed[SLOOP_STORE_BANK_PACKED];
        if (!sloop_store_bank_get(index, packed) || !sloop_core_fm6_patch_unpack(packed, patch)) return false;
        view_fm6_name(patch, out);
        return true;
    }
    edp_fm6_list_t list;
    if (!view_fm6_slot(index, &list)) return false;
    if (!list.slot[EDP_FM6_FACTORY_SLOTS + index].used) return false;
    memcpy(out, list.slot[EDP_FM6_FACTORY_SLOTS + index].name, sizeof list.slot[0].name);
    out[EDP_FM6_NAME_MAX] = '\0';
    return true;
}

void sloop_ui_fm6_bank_refresh(void)
{
    if (sloop_ui_companion()) fm1_state_task_fm6_bank_refresh();
}

bool sloop_ui_fm6_slot_info(uint8_t slot, bool *known, bool *used, char name[11])
{
    if (known != NULL) *known = false;
    if (used != NULL) *used = false;
    if (name != NULL) name[0] = '\0';
    if (slot >= EDP_FM6_FACTORY_SLOTS + EDP_FM6_BANK_SLOTS) return false;

    if (sloop_ui_companion()) {
        edp_fm6_list_t list;
        if (!fm1_state_task_fm6_list(&list)) {
            fm1_state_task_fm6_bank_refresh();
            return false;
        }
        if (known != NULL) *known = true;
        if (used != NULL) *used = list.slot[slot].used != 0u;
        if (name != NULL && list.slot[slot].used) {
            memcpy(name, list.slot[slot].name, sizeof list.slot[0].name);
            name[EDP_FM6_NAME_MAX] = '\0';
        }
        return true;
    }

    if (known != NULL) *known = true;
    if (slot < EDP_FM6_FACTORY_SLOTS) {
        /* 工厂槽在 LOCAL 没有可读的 voice 源（F1..F8 在 FM-1 固件里）；仍视为占用，
         * Load 会得到 `FACTORY SLOT: COMPANION ONLY`。 */
        if (used != NULL) *used = true;
        return true;
    }
    const uint8_t bank = (uint8_t)(slot - EDP_FM6_FACTORY_SLOTS);
    if (used != NULL) *used = sloop_store_bank_used(bank);
    if (name != NULL && *used) (void)sloop_ui_fm6_bank_name(bank, name);
    return true;
}

bool sloop_ui_fm6_busy(void)
{
    return sloop_ui_companion() && fm1_state_task_fm6_busy();
}

uint8_t sloop_ui_fm6_rc(void)
{
    return sloop_ui_companion() ? fm1_state_task_fm6_rc() : 0u;
}

/* ---- Live 页读口（契约见 view.h）：COMPANION 取设备快照，LOCAL 取状态层的 live 投影
 * （sloop_seq_live_read 每拍一次；Task 3）。CPU 在 LOCAL 下没有本地计量 ⇒ 恒 0（N/A）。 ---- */
uint8_t sloop_ui_live_cpu(void)
{
    uint8_t v = 0;
    if (!sloop_ui_companion()) return 0;
    if (lock()) {
        if (snap_usable()) v = s_snap.live.cpu;
        unlock();
    }
    return v;
}

uint8_t sloop_ui_live_master(void)
{
    uint8_t v = 0;
    if (!sloop_ui_companion()) {
        sloop_live_t live;
        state_read_live(&live);
        return live.master;
    }
    if (lock()) {
        if (snap_usable()) v = s_snap.live.master;
        unlock();
    }
    return v;
}

uint8_t sloop_ui_live_throws(void)
{
    uint8_t v = 0;
    if (!sloop_ui_companion()) {
        sloop_live_t live;
        state_read_live(&live);
        return live.throws;
    }
    if (lock()) {
        if (snap_usable()) v = s_snap.live.throws;
        unlock();
    }
    return v;
}

uint8_t sloop_ui_live_recs(void)
{
    uint8_t v = 0;
    if (!sloop_ui_companion()) {
        sloop_live_t live;
        state_read_live(&live);
        return live.recs;
    }
    if (lock()) {
        if (snap_usable()) v = s_snap.live.recs;
        unlock();
    }
    return v;
}

uint8_t sloop_ui_live_punch(void)
{
    uint8_t v = 0;
    if (!sloop_ui_companion()) {
        sloop_live_t live;
        state_read_live(&live);
        return sloop_ui_live_punch_code(live.punch);
    }
    if (lock()) {
        if (snap_usable()) v = sloop_ui_live_punch_code(s_snap.live.punch);
        unlock();
    }
    return v;
}

uint8_t sloop_ui_live_meter(uint8_t track)
{
    uint8_t v = 0;
    if (track >= APP_STATE_TRACKS) return 0;
    if (!sloop_ui_companion()) {
        sloop_live_t live;
        state_read_live(&live);
        return live.meter[track];
    }
    if (lock()) {
        if (snap_usable()) v = s_snap.live.meter[track];
        unlock();
    }
    return v;
}

int16_t sloop_ui_track_param(uint8_t track, uint8_t id)
{
    if (track >= APP_STATE_TRACKS || id >= SLOOP_CORE_P_COUNT) return 0;
    if (!sloop_ui_companion()) {
        /* 状态层只投影选中轨的 p[]；任意轨要读引擎（一次引擎锁 + 该轨整份参数副本）。*/
        int16_t p[SLOOP_CORE_P_COUNT];
        sloop_core_read_params(track, p, NULL);
        return p[id];
    }
    int16_t v = 0;
    if (lock()) {
        if (snap_usable()) v = s_snap.tracks[track].params[id];
        unlock();
    }
    return v;
}

uint8_t sloop_ui_live_fill(void)
{
    uint8_t v = 0;
    if (!sloop_ui_companion()) {
        /* 读状态层每拍缓存（state_read_rec）：**不**在这里再调 sloop_seq_rec_read——那会消费
         * 一次性 ft_bars / rec_go（每 30ms 页刷新一次 = 把 take 结果吃掉）。 */
        sloop_rec_snapshot_t rec;
        state_read_rec(&rec);
        if (rec.fill_held != 0u) v |= SLOOP_UI_LIVE_FILL_NOW;
        if (rec.fill_arm != 0u) v |= SLOOP_UI_LIVE_FILL_NEXT;
        return v;
    }
    if (lock()) {
        if (snap_usable()) {
            if ((s_snap.live.flags & EDP_LIVE_F_FILL_NOW) != 0u) v |= SLOOP_UI_LIVE_FILL_NOW;
            if ((s_snap.live.flags & EDP_LIVE_F_FILL_NEXT) != 0u) v |= SLOOP_UI_LIVE_FILL_NEXT;
        }
        unlock();
    }
    return v;
}

bool sloop_ui_live_cpu_available(void)
{
    /* CPU 是协议 v12 的 LIVE 字段：LOCAL（无本地计量，DI-110）与 proto < 12 的设备都 N/A。 */
    if (!sloop_ui_companion()) return false;
    bool ok = false;
    if (lock()) {
        if (snap_usable()) ok = s_snap.info.proto >= 12u;
        unlock();
    }
    return ok;
}

void sloop_ui_live_undo_avail(uint8_t *undo, uint8_t *redo)
{
    uint8_t u = 1, r = 1;
    if (sloop_ui_companion() && lock()) {
        if (snap_usable()) {
            u = (s_snap.live.flags2 & EDP_LIVE_F2_UNDO) != 0u ? 1u : 0u;
            r = (s_snap.live.flags2 & EDP_LIVE_F2_REDO) != 0u ? 1u : 0u;
        }
        unlock();
    }
    if (undo != NULL) *undo = u;
    if (redo != NULL) *redo = r;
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

void sloop_ui_sample_job(app_sample_job_t *out)
{
    if (out == NULL) return;
    state_read_sample_job(out);
}

bool sloop_ui_sample_info(uint8_t slot, sloop_store_sample_info_t *out)
{
    if (out == NULL || slot >= SLOOP_STORE_SAMPLES) return false;
    memset(out, 0, sizeof *out);
    if (!sloop_ui_companion()) return sloop_store_sample_info(slot, out) == ESP_OK;
    /* COMPANION：fm1_state_task_smp_info() 是同步 SMP_INFO 请求（单次超时 1.5s），
     * 页面 update 每 500ms × 4 槽会在 LVGL 锁内阻塞数秒并占满编辑器通道。页面读口
     * 只做投影：设备槽信息显示为不可读（EMPTY），SMP 上传/擦除仍走命令路径。 */
    return false;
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

/* ---- 步数据读口（契约见 view.h）-------------------------------------------------------------------------------------- */

/* LOCAL：取 view 互斥并把一次 16 列窗口快照读进 PSRAM 静态区 s_local_win。鼓轨的 micro/fill 与各轨
 * LEN 没有单步读口（sloop_core_read_step 对鼓轨恒零），只能从窗口快照取；调用方读完须
 * local_window_done()（别的调用方会覆写这块静态区）。 */
static bool local_window(uint32_t start16)
{
    if (!lock()) return false;
    sloop_core_read_window(start16, &s_local_win);
    return true;
}

static void local_window_done(void)
{
    unlock();
}

/* 2 bit 打包字段（lane k 在字节 k/4 的位 2(k%4)..+1） */
static void set2(uint8_t *packed, uint8_t k, uint8_t v)
{
    packed[k / 4u] = (uint8_t)(packed[k / 4u] | (uint8_t)((v & 3u) << (2u * (k % 4u))));
}

/* 持锁调用：track 是否就是步数据区所属的设备选中轨（COMPANION 下其余轨没有步数据）。 */
static bool steps_track(uint8_t track)
{
    return snap_usable() && track == snap_sel(&s_snap);
}

/* 两个数据源的步 → 统一形状（单步读口与整轨读口共用；COMPANION 的鼓步 lvl/rat 是每 lane 2 bit 的 u32） */
static void fill_synth(sloop_ui_step_t *s, uint8_t n, const uint8_t note[4], uint8_t vel, uint8_t time,
                       uint8_t flags, uint8_t lvl, uint8_t rat)
{
    s->synth.n = n;
    memcpy(s->synth.note, note, sizeof s->synth.note);
    s->synth.vel = vel;
    s->synth.time = time;
    s->synth.flags = flags;
    s->synth.lvl = lvl;
    s->synth.rat = rat;
}

static void fill_dstep(sloop_ui_step_t *s, const sloop_dstep_t *d)
{
    s->drum.on = (uint16_t)(d->on[0] | ((uint16_t)d->on[1] << 8));
    memcpy(s->drum.lvl, d->lvl, sizeof s->drum.lvl);
    memcpy(s->drum.rat, d->rat, sizeof s->drum.rat);
}

static void fill_edrum(sloop_ui_step_t *s, const edp_drum_step_t *d)
{
    s->drum.on = d->on;
    for (uint8_t lane = 0; lane < SLOOP_UI_LANES; lane++) {
        set2(s->drum.lvl, lane, (uint8_t)((d->lvl >> (2u * lane)) & 3u));
        set2(s->drum.rat, lane, (uint8_t)((d->rat >> (2u * lane)) & 3u));
    }
}

/* 设备形状的一步（步数据区 / 草稿共用）→ 统一形状 */
static void fill_dev(sloop_ui_step_t *s, uint8_t track, const fm1_state_steps_data_t *d, uint8_t idx)
{
    if (track == VIEW_DRUM) fill_edrum(s, &d->drum[idx]);
    else fill_synth(s, d->synth[idx].n, d->synth[idx].note, d->synth[idx].vel, d->synth[idx].time,
                    d->synth[idx].flags, d->synth[idx].lvl, d->synth[idx].rat);
}

bool sloop_ui_steps(uint8_t track, sloop_ui_step_t out[SLOOP_UI_NSTEP])
{
    sloop_ui_step_t *buf = s_steps_bulk;
    bool keep = false;

    if (out == NULL || track >= APP_STATE_TRACKS) return false;
    memset(buf, 0, SLOOP_UI_NSTEP * sizeof *buf);
    if (!sloop_ui_companion()) {
        /* 一次 view 互斥里取 4 个 16 列窗口（引擎互斥 4 次，而不是每步一次）；诊断冻结期间读到全零 */
        if (!lock()) return false;
        keep = true;
        for (uint32_t bank = 0; bank < SLOOP_UI_NSTEP / APP_STATE_STEPS; bank++) {
            sloop_core_read_window(bank * APP_STATE_STEPS, &s_local_win);
            for (uint32_t c = 0; c < APP_STATE_STEPS; c++) {
                sloop_ui_step_t *s = &buf[bank * APP_STATE_STEPS + c];
                if (track == VIEW_DRUM) {
                    fill_dstep(s, &s_local_win.dstep_raw[c]);
                } else {
                    const sloop_core_snapshot_t *w = &s_local_win;
                    fill_synth(s, w->step[track][c].n, w->step[track][c].note, w->step[track][c].vel,
                               w->step[track][c].time, w->step[track][c].flags, w->step[track][c].lvl,
                               w->step[track][c].rat);
                }
            }
        }
        unlock();
    } else if (lock()) {
        /* Late 且这一轨有草稿 ⇒ 草稿优先（屏幕是「晚点才发」的内容，5D-1a Task 4）*/
        if (fm1_state_task_draft_copy(track, &s_draft_copy)) {
            for (uint32_t i = 0; i < s_draft_copy.nstep && i < SLOOP_UI_NSTEP; i++) {
                fill_dev(&buf[i], track, &s_draft_copy, (uint8_t)i);
            }
            keep = true;
        } else if (steps_track(track) && fm1_state_task_steps_copy(&s_steps_copy) &&
                   fm1_state_steps_current(&s_steps_copy, track)) {
            /* 一次步区整份副本（不是每步一份设备快照）；数据只属于设备选中轨 */
            for (uint32_t i = 0; i < SLOOP_UI_NSTEP; i++) fill_dev(&buf[i], track, &s_steps_copy.d, (uint8_t)i);
            keep = true;
        }
        unlock();
    }
    if (keep) memcpy(out, buf, SLOOP_UI_NSTEP * sizeof *out);
    return keep;
}

bool sloop_ui_step(uint8_t track, uint8_t idx, sloop_ui_step_t *out)
{
    sloop_ui_step_t s;
    bool ok = false;

    if (out == NULL || track >= APP_STATE_TRACKS || idx >= SLOOP_UI_NSTEP) return false;
    memset(&s, 0, sizeof s);
    if (!sloop_ui_companion()) {
        if (track == VIEW_DRUM) {
            sloop_dstep_t d;
            sloop_seq_read_dstep(idx, &d);
            fill_dstep(&s, &d);
        } else {
            sloop_step_t t;
            sloop_core_read_step(track, idx, &t);
            fill_synth(&s, t.n, t.note, t.vel, t.time, t.flags, t.lvl, t.rat);
        }
        *out = s;
        return true;
    }
    if (lock()) {
        if (idx < SLOOP_UI_NSTEP && fm1_state_task_draft_copy(track, &s_draft_copy) && idx < s_draft_copy.nstep) {
            fill_dev(&s, track, &s_draft_copy, idx); /* Late 草稿优先（与 sloop_ui_steps 同源）*/
            ok = true;
        } else if (steps_track(track)) {
            if (track == VIEW_DRUM) {
                edp_drum_step_t d;
                if (fm1_state_task_drum_step(idx, &d)) {
                    fill_edrum(&s, &d);
                    ok = true;
                }
            } else {
                edp_step_t t;
                if (fm1_state_task_step(idx, &t)) {
                    fill_synth(&s, t.n, t.note, t.vel, t.time, t.flags, t.lvl, t.rat);
                    ok = true;
                }
            }
        }
        unlock();
    }
    if (ok) *out = s;
    return ok;
}

/* ---- Now / Late 与草稿（5D-1a Task 4）---- */

bool sloop_ui_seq_late(void)
{
    return sloop_ui_companion() && fm1_state_task_late();
}

uint8_t sloop_ui_seq_drafts(void)
{
    return sloop_ui_companion() ? fm1_state_task_draft_mask() : 0u;
}

uint8_t sloop_ui_seq_draft_reload(void)
{
    return sloop_ui_companion() ? fm1_state_task_draft_reload_mask() : 0u;
}

bool sloop_ui_micro(uint8_t track, uint8_t idx, int8_t *nudge)
{
    int8_t v = 0;
    bool ok = false;

    if (nudge == NULL || track >= APP_STATE_TRACKS || idx >= SLOOP_UI_NSTEP) return false;
    if (!sloop_ui_companion()) {
        if (track == VIEW_DRUM) {
            if (!local_window(idx & ~(APP_STATE_STEPS - 1u))) return false;
            v = (int8_t)s_local_win.dstep[idx % APP_STATE_STEPS].micro;
            local_window_done();
        } else {
            sloop_step_t t;
            sloop_core_read_step(track, idx, &t);
            v = t.micro;
        }
        *nudge = v;
        return true;
    }
    if (lock()) {
        if (steps_track(track)) ok = fm1_state_task_micro(idx, &v);
        unlock();
    }
    if (ok) *nudge = v;
    return ok;
}

bool sloop_ui_fill(uint8_t track, uint8_t bitmap[SLOOP_UI_FILL_BYTES])
{
    uint8_t bits[SLOOP_UI_FILL_BYTES];
    bool ok = false;

    if (bitmap == NULL || track >= APP_STATE_TRACKS) return false;
    memset(bits, 0, sizeof bits);
    if (!sloop_ui_companion()) {
        if (!lock()) return false;
        for (uint32_t bank = 0; bank < SLOOP_UI_NSTEP / APP_STATE_STEPS; bank++) {
            sloop_core_read_window(bank * APP_STATE_STEPS, &s_local_win);
            for (uint32_t c = 0; c < APP_STATE_STEPS; c++) {
                const uint32_t idx = bank * APP_STATE_STEPS + c;
                const uint8_t cond = track == VIEW_DRUM ? s_local_win.dstep[c].fill
                                                        : s_local_win.step[track][c].fill;
                set2(bits, (uint8_t)idx, cond);
            }
        }
        unlock();
        memcpy(bitmap, bits, sizeof bits);
        return true;
    }
    if (lock()) {
        /* 整区副本一次取锁（64 次 fm1_state_task_fill 要 64 次取锁）；raw 的位布局与本地一致 */
        if (steps_track(track) && fm1_state_task_steps_copy(&s_steps_copy) &&
            fm1_state_steps_current(&s_steps_copy, track)) {
            memcpy(bits, s_steps_copy.d.fill.raw, sizeof bits);
            ok = true;
        }
        unlock();
    }
    if (ok) memcpy(bitmap, bits, sizeof bits);
    return ok;
}

uint8_t sloop_ui_locks(uint8_t track, sloop_lock_t *table)
{
    uint8_t n = 0;

    if (table == NULL || track >= APP_STATE_TRACKS) return 0;
    if (!sloop_ui_companion()) return (uint8_t)sloop_seq_lock_list(track, table, SLOOP_UI_NLOCK);
    if (lock()) {
        edp_lock_t locks;
        if (steps_track(track) && fm1_state_task_locks(&locks)) {
            for (uint8_t i = 0; i < locks.n && i < SLOOP_UI_NLOCK; i++) {
                if (locks.lock[i].step >= SLOOP_UI_NSTEP) continue;
                table[n].step = locks.lock[i].step;
                table[n].param = locks.lock[i].param;
                table[n].value = locks.lock[i].val;
                n++;
            }
        }
        unlock();
    }
    return n;
}

bool sloop_ui_steps_valid(uint8_t track)
{
    bool ok = false;

    if (track >= APP_STATE_TRACKS) return false;
    if (!sloop_ui_companion()) return true;
    if (lock()) {
        ok = steps_track(track) && fm1_state_task_steps_valid();
        unlock();
    }
    return ok;
}

uint8_t sloop_ui_seq_len(uint8_t track)
{
    uint8_t len = 0;

    if (track >= APP_STATE_TRACKS) return 0;
    if (!sloop_ui_companion()) {
        if (!local_window(0)) return 0;
        len = s_local_win.trk[track].len;
        local_window_done();
        return len;
    }
    if (lock()) {
        if (snap_usable()) len = s_snap.live.len[track];
        unlock();
    }
    return len;
}
