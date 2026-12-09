#include "stub_engine.h"

#include <stdio.h>
#include <string.h>

#include "sloop_store.h" /* sloop_store_note_activity：host 单测的空实现（见文件末尾） */

stub_engine_t g_stub;
void (*g_stub_on_read_window)(uint32_t start);

void stub_engine_reset(void)
{
    memset(&g_stub, 0, sizeof(g_stub));
    g_stub_on_read_window = NULL;
    g_stub.snap.bpm = 90; /* 上游 GP[G_BPM].def */
    g_stub.param_g[0] = 90; /* G_BPM：参数投影与快照 bpm 同源 */
    g_stub.no_desc_id = 0xFFFFFFFFu;
    for (uint32_t k = 0; k < 4; k++) {
        g_stub.snap.trk[k].len = 16;
        g_stub.snap.trk[k].div = 2;
    }
    for (uint32_t k = 0; k < STUB_ENGINE_TRACKS; k++) {
        for (uint32_t i = 0; i < STUB_ENGINE_STEPS; i++)
            g_stub.step[k][i].time = 2; /* ST_REST：上游空合成步 */
    }
    g_stub.store_ready = true;      /* 存储就绪（INVALID_STATE 的 ERROR/BLOCKED 分流依据） */
    g_stub.dsyn_factory_count = 4;  /* DS_NKITS 的替身口径 */
    g_stub.settings.f.palette = SLOOP_SETTINGS_PALETTES - 1u; /* 默认 MONO（上游 settings_init 同法） */
    g_stub.hal_bright = 100;        /* 平台设置开机默认：bright 100 / vol 70 / speaker */
    g_stub.hal_vol = 70;
}

void stub_engine_set_param(uint32_t track, uint32_t id, int16_t value)
{
    if (track >= 4u || id >= SLOOP_CORE_P_COUNT) return;
    g_stub.param[track][id] = value;
}

void stub_engine_set_global(uint32_t id, int16_t value)
{
    if (id >= SLOOP_CORE_G_COUNT) return;
    g_stub.param_g[id] = value;
}

/* 快照/窗口快照共用的窗口列填充：列 i ← 引擎绝对步 start+i。 */
static void stub_fill_window(sloop_core_snapshot_t *out, uint32_t start)
{
    for (uint32_t k = 0; k < STUB_ENGINE_TRACKS; k++) {
        for (uint32_t i = 0; i < 16; i++) {
            const sloop_step_t *s = &g_stub.step[k][start + i];
            out->step[k][i].n = s->n;
            memcpy(out->step[k][i].note, s->note, sizeof(out->step[k][i].note));
            out->step[k][i].vel = s->vel;
            out->step[k][i].time = s->time;
            out->step[k][i].flags = s->flags;
            out->step[k][i].lvl = s->lvl;
            out->step[k][i].rat = s->rat;
            out->step[k][i].micro = s->micro;
            out->step[k][i].fill = s->fill;
        }
    }
    for (uint32_t i = 0; i < 16; i++) {
        out->dstep[i].on = g_stub.dstep[start + i].on;
        out->dstep[i].lvl = g_stub.dstep[start + i].lvl;
        out->dstep[i].rat = g_stub.dstep[start + i].rat;
        /* 与真引擎同一契约：dstep_raw[] 是窗口列的原始 16 lane 位图（P4-F Task 6 的
         * CMD_LOCK_FOCUS/CMD_FILL_STEP 据此判定鼓步有音）。 */
        out->dstep_raw[i] = g_stub.raw_dstep[start + i];
    }
}

void sloop_core_read(sloop_core_snapshot_t *out)
{
    g_stub.read_calls++;
    *out = g_stub.snap;
    stub_fill_window(out, 0);
}

void sloop_core_read_window(uint32_t start, sloop_core_snapshot_t *out)
{
    g_stub.read_window_calls++;
    if (g_stub_on_read_window != NULL) g_stub_on_read_window(start);
    start &= ~15u;
    if (start > STUB_ENGINE_STEPS - 16u) start = STUB_ENGINE_STEPS - 16u;
    *out = g_stub.snap;
    stub_fill_window(out, start);
}

void sloop_core_read_step(uint32_t track, uint32_t idx, sloop_step_t *out)
{
    g_stub.read_step_calls++;
    memset(out, 0, sizeof(*out));
    if (track >= STUB_ENGINE_TRACKS || idx >= STUB_ENGINE_STEPS) return;
    *out = g_stub.step[track][idx];
}

void sloop_core_write_step(uint32_t track, uint32_t idx, const sloop_step_t *in)
{
    g_stub.write_step_calls++;
    if (track >= STUB_ENGINE_TRACKS || idx >= STUB_ENGINE_STEPS) return;
    g_stub.step[track][idx] = *in;
}

void sloop_core_set_global(uint32_t id, int16_t value)
{
    g_stub.set_global_calls++;
    g_stub.last_global.id = id;
    g_stub.last_global.value = value;
    if (id >= SLOOP_CORE_G_COUNT) return; /* 越界与真引擎同口径：不写 */
    g_stub.param_g[id] = value;           /* 参数投影后端（GP 钳位不在 stub 内模拟） */
    if (id == 0) g_stub.snap.bpm = (uint16_t)value; /* G_BPM：快照 bpm 与 g[0] 同源 */
}

void sloop_core_play(bool on)
{
    g_stub.play_calls++;
    g_stub.last_play = on;
    g_stub.snap.playing = on;
}

/* 与真引擎同义：只记标志，不碰任何参数/快照字段（P_MUTE 不动 ⇒ 「LIVEHASH」不变）。 */
void sloop_core_output_mute(bool on)
{
    g_stub.output_mute_calls++;
    g_stub.output_muted = on;
}

bool sloop_core_output_muted(void)
{
    return g_stub.output_muted;
}

void sloop_core_note(uint32_t track, uint32_t note, bool on)
{
    g_stub.note_calls++;
    g_stub.last_note.track = track;
    g_stub.last_note.note = note;
    g_stub.last_note.on = on;
}

/* 三个混音写入口：与真引擎同语义——写进快照后端，随后 state_sync_from_engine
 * 经 sloop_core_read 读到的就是这些值（sync 不再有状态层例外可依赖）。 */
void sloop_core_set_mute(uint32_t k, bool mute)
{
    g_stub.set_mute_calls++;
    g_stub.last_mute.track = k;
    g_stub.last_mute.mute = mute;
    if (k >= 4u) return;
    g_stub.snap.trk[k].mute = mute ? 1u : 0u;
}

void sloop_core_set_solo(uint8_t mask)
{
    g_stub.set_solo_calls++;
    g_stub.last_solo_mask = mask;
    mask &= 0x0Fu;
    for (uint32_t k = 0; k < 4u; k++) g_stub.snap.trk[k].solo = (mask >> k) & 1u;
}

void sloop_core_select(uint32_t k)
{
    g_stub.select_calls++;
    g_stub.last_select = k;
    if (k >= 4u) return;
    g_stub.snap.selected_track = (uint8_t)k;
}

/* 简化的描述符钳位（模拟真引擎；真实范围由设备 PARAM/ENG DESC 门禁覆盖）：
 * id < P_E0 → 0..127（TP 多数为 0..127 类），id == P_E0（鼓 kit 槽）→ 0..45
 * （与上游 DRUM_KIT_DESC 一致），P_E0+1..P_E7 → 0..127。越界 id 逐条忽略、
 * 不中止整批（与真引擎同语义）。 */
static void stub_clamp_param(uint32_t id, int16_t *v)
{
    int16_t lo = 0, hi = 127;
    if (id == STUB_ENGINE_P_E0) hi = 45; /* DRUM_KIT_DESC：kit 0..45 */
    if (*v < lo) *v = lo;
    if (*v > hi) *v = hi;
}

void sloop_core_set_params(uint32_t track, const uint8_t *ids, const int16_t *values, uint32_t n)
{
    g_stub.set_params_calls++;
    g_stub.last_params_track = track;
    g_stub.last_params_n = n;
    if (track >= 4u || ids == NULL || values == NULL) return;
    for (uint32_t i = 0; i < n && i < STUB_ENGINE_PARAM_BATCH_MAX; i++) {
        g_stub.last_param_ids[i] = ids[i];
        g_stub.last_param_values[i] = values[i];
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t id = ids[i];
        if (id >= SLOOP_CORE_P_COUNT) {
            g_stub.invalid_param_ids++;
            continue;
        }
        int16_t v = values[i];
        stub_clamp_param(id, &v);
        g_stub.param[track][id] = v;
    }
}

void sloop_core_read_params(uint32_t track, int16_t *p, int16_t *g)
{
    g_stub.read_params_calls++;
    if (p != NULL) {
        if (track < 4u) memcpy(p, g_stub.param[track], sizeof(g_stub.param[track]));
        else memset(p, 0, sizeof(g_stub.param[track]));
    }
    if (g != NULL) memcpy(g, g_stub.param_g, sizeof(g_stub.param_g));
}

static void stub_clear_step(uint32_t track, uint32_t step)
{
    if (track < STUB_ENGINE_TRACKS) {
        memset(&g_stub.step[track][step], 0, sizeof(g_stub.step[track][step]));
        g_stub.step[track][step].time = 2;
        g_stub.lock_present[track][step] = 0;
        for (uint32_t i = step + 1u; i < 16u; i++) {
            sloop_step_t *next = &g_stub.step[track][i];
            if (next->time != 1u || next->n != 0u) break;
            int8_t micro = next->micro;
            uint8_t fill = next->fill;
            memset(next, 0, sizeof(*next));
            next->time = 2;
            next->micro = micro;
            next->fill = fill;
        }
    } else if (track == 3u) {
        memset(&g_stub.raw_dstep[step], 0, sizeof(g_stub.raw_dstep[step]));
        memset(&g_stub.dstep[step], 0, sizeof(g_stub.dstep[step]));
        g_stub.lock_present[track][step] = 0;
    }
}

static uint8_t stub_drop2(uint8_t value, uint32_t index)
{
    return (uint8_t)((value & ((1u << (2u * index)) - 1u)) |
                     ((value >> (2u * index + 2u)) << (2u * index)));
}

static uint8_t stub_drop_cont(uint8_t flags, uint32_t index)
{
    uint32_t cont = (flags & 0x78u) >> 3u;
    cont = (cont & ((1u << index) - 1u)) | ((cont >> (index + 1u)) << index);
    return (uint8_t)((flags & ~0x78u) | (cont << 3u));
}

bool sloop_seq_frozen(void)
{
    return g_stub.seq_frozen;
}

esp_err_t sloop_seq_step_edit(const sloop_step_edit_t *cmd)
{
    g_stub.seq_step_edit_calls++;
    if (cmd != NULL) g_stub.last_step_edit = *cmd;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    if (g_stub.seq_ret != ESP_OK) return g_stub.seq_ret;
    if (cmd == NULL || cmd->track >= 4u || cmd->step >= STUB_ENGINE_STEPS)
        return ESP_ERR_INVALID_ARG;
    if (cmd->op == SEQ_STEP_CLEAR) {
        stub_clear_step(cmd->track, cmd->step);
        return ESP_OK;
    }
    if (cmd->op != SEQ_STEP_NOTE_DEL || cmd->track >= STUB_ENGINE_TRACKS) return ESP_OK;
    sloop_step_t *st = &g_stub.step[cmd->track][cmd->step];
    if (cmd->index >= st->n) return ESP_ERR_INVALID_ARG;
    uint32_t n = st->n;
    for (uint32_t i = cmd->index; i + 1u < n; i++) st->note[i] = st->note[i + 1u];
    st->note[n - 1u] = 0;
    st->lvl = stub_drop2(st->lvl, cmd->index);
    st->rat = stub_drop2(st->rat, cmd->index);
    st->flags = stub_drop_cont(st->flags, cmd->index);
    st->n = (uint8_t)(n - 1u);
    if (st->n == 0u) stub_clear_step(cmd->track, cmd->step);
    return ESP_OK;
}

/* 按音高找 index 并删除（真引擎在同一把引擎锁内完成查找+删除；替身只模拟可观察
 * 结果，锁纪律由 seq-host-test 对真实上游断言）。 */
esp_err_t sloop_seq_note_del(uint32_t track, uint32_t step, uint32_t note)
{
    g_stub.note_del_calls++;
    g_stub.note_del_last_track = track;
    g_stub.note_del_last_step = step;
    g_stub.note_del_last_note = note;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    if (g_stub.note_del_ret != ESP_OK) return g_stub.note_del_ret;
    if (track >= STUB_ENGINE_TRACKS || step >= STUB_ENGINE_STEPS || note == 0u || note > 127u)
        return ESP_ERR_INVALID_ARG;
    sloop_step_t *st = &g_stub.step[track][step];
    uint32_t index = 0, n = st->n > 4u ? 4u : st->n;
    while (index < n && st->note[index] != note) index++;
    if (index == n) return ESP_ERR_NOT_FOUND;
    for (uint32_t i = index; i + 1u < n; i++) st->note[i] = st->note[i + 1u];
    st->note[n - 1u] = 0;
    st->lvl = stub_drop2(st->lvl, index);
    st->rat = stub_drop2(st->rat, index);
    st->flags = stub_drop_cont(st->flags, index);
    st->n = (uint8_t)(n - 1u);
    if (st->n == 0u) stub_clear_step(track, step);
    return ESP_OK;
}

esp_err_t sloop_seq_pattern(uint32_t track, sloop_pattern_op_t op, int32_t arg)
{
    g_stub.seq_pattern_calls++;
    g_stub.last_pattern_track = track;
    g_stub.last_pattern_op = op;
    g_stub.last_pattern_arg = arg;
    if (g_stub.seq_ret != ESP_OK) return g_stub.seq_ret;
    if (track >= 4u) return ESP_ERR_INVALID_ARG;
    if (op == SEQ_PATTERN_CLEAR) {
        for (uint32_t i = 0; i < STUB_ENGINE_STEPS; i++) stub_clear_step(track, i);
    }
    return ESP_OK;
}

esp_err_t sloop_seq_set_micro(uint32_t track, uint32_t step, int8_t value)
{
    g_stub.seq_micro_calls++;
    g_stub.last_seq_track = track;
    g_stub.last_seq_step = step;
    g_stub.last_seq_value = value;
    if (g_stub.seq_ret != ESP_OK) return g_stub.seq_ret;
    if (track >= 4u || step >= STUB_ENGINE_STEPS) return ESP_ERR_INVALID_ARG;
    if (track < STUB_ENGINE_TRACKS) g_stub.step[track][step].micro = value;
    return ESP_OK;
}

esp_err_t sloop_seq_set_fill(uint32_t track, uint32_t step, uint8_t value)
{
    g_stub.seq_fill_calls++;
    g_stub.last_seq_track = track;
    g_stub.last_seq_step = step;
    g_stub.last_seq_value = value;
    if (g_stub.seq_ret != ESP_OK) return g_stub.seq_ret;
    if (track >= 4u || step >= STUB_ENGINE_STEPS) return ESP_ERR_INVALID_ARG;
    if (track < STUB_ENGINE_TRACKS) g_stub.step[track][step].fill = value;
    return ESP_OK;
}

esp_err_t sloop_seq_lock_set(uint32_t track, uint32_t step, uint32_t param, int16_t value)
{
    g_stub.seq_lock_set_calls++;
    g_stub.last_seq_track = track;
    g_stub.last_seq_step = step;
    g_stub.last_seq_param = param;
    g_stub.last_seq_value = value;
    if (g_stub.seq_ret != ESP_OK) return g_stub.seq_ret;
    if (track >= 4u || step >= STUB_ENGINE_STEPS || param >= SLOOP_CORE_P_COUNT)
        return ESP_ERR_INVALID_ARG;
    g_stub.lock_present[track][step] = 1;
    g_stub.lock_param[track][step] = (uint8_t)param;
    return ESP_OK;
}

/* 与真实适配层同一口径：按槽序列出该轨的锁（这里每步至多一把，见 lock_param）。 */
uint32_t sloop_seq_lock_list(uint32_t track, sloop_lock_t *out, uint32_t cap)
{
    g_stub.lock_list_calls++;
    if (track >= 4u || out == NULL || cap == 0u || g_stub.seq_frozen) return 0;
    uint32_t n = 0;
    for (uint32_t step = 0; step < STUB_ENGINE_STEPS && n < cap; step++) {
        if (!g_stub.lock_present[track][step]) continue;
        out[n].step = (uint8_t)step;
        out[n].param = g_stub.lock_param[track][step];
        out[n].value = 0;
        n++;
    }
    return n;
}

/* 描述符有无（状态层据此决定一次参数写是否能生效）：越界/被标记的 id 回 false。 */
bool sloop_core_desc_track_live(uint8_t track, uint32_t id, sloop_desc_t *out)
{
    if (track >= 4u || id >= SLOOP_CORE_P_COUNT || id == g_stub.no_desc_id) return false;
    if (out != NULL) memset(out, 0, sizeof *out);
    return true;
}

esp_err_t sloop_core_tools(uint32_t action)
{
    g_stub.tools_calls++;
    g_stub.last_tools_action = action;
    return g_stub.tools_ret;
}

esp_err_t sloop_seq_lock_del(uint32_t track, uint32_t step, uint32_t param)
{
    g_stub.seq_lock_del_calls++;
    g_stub.last_seq_track = track;
    g_stub.last_seq_step = step;
    g_stub.last_seq_param = param;
    if (g_stub.seq_ret != ESP_OK) return g_stub.seq_ret;
    if (track >= 4u || step >= STUB_ENGINE_STEPS || param > SLOOP_CORE_P_COUNT)
        return ESP_ERR_INVALID_ARG;
    if (param == SLOOP_CORE_P_COUNT || param == g_stub.lock_param[track][step])
        g_stub.lock_present[track][step] = 0;
    return ESP_OK;
}

void sloop_seq_read_dstep(uint32_t step, sloop_dstep_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    if (step < STUB_ENGINE_STEPS) *out = g_stub.raw_dstep[step];
}

esp_err_t sloop_seq_write_dstep(uint32_t step, const sloop_dstep_t *in)
{
    g_stub.seq_dstep_write_calls++;
    if (in != NULL) g_stub.last_dstep = *in;
    if (g_stub.seq_ret != ESP_OK) return g_stub.seq_ret;
    if (step >= STUB_ENGINE_STEPS || in == NULL) return ESP_ERR_INVALID_ARG;
    g_stub.raw_dstep[step] = *in;
    g_stub.last_seq_step = step;
    uint16_t on = (uint16_t)(in->on[0] | (uint16_t)in->on[1] << 8u);
    g_stub.dstep[step].on = on != 0u;
    g_stub.dstep[step].lvl = 0;
    g_stub.dstep[step].rat = 0;
    for (uint32_t lane = 0; lane < 16u; lane++) {
        if (((on >> lane) & 1u) == 0u) continue;
        uint8_t lvl = (in->lvl[lane / 4u] >> (2u * (lane % 4u))) & 3u;
        uint8_t rat = (in->rat[lane / 4u] >> (2u * (lane % 4u))) & 3u;
        if (lvl > g_stub.dstep[step].lvl) g_stub.dstep[step].lvl = lvl;
        if (rat > g_stub.dstep[step].rat) g_stub.dstep[step].rat = rat;
    }
    return ESP_OK;
}

/* ---- P4-C Task 6：录音 / 走带按钮 / 鼓演奏替身 ------------------------------- */
void sloop_seq_rec_read(sloop_rec_snapshot_t *out)
{
    g_stub.rec_read_calls++;
    if (out == NULL) return;
    *out = g_stub.rec;
}

esp_err_t sloop_seq_rec_toggle(void)
{
    g_stub.rec_toggle_calls++;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    return g_stub.seq_ret;
}

esp_err_t sloop_seq_rec_config(uint8_t quant_off, uint8_t tempo_mode, uint8_t count_mode)
{
    g_stub.rec_config_calls++;
    g_stub.rec_last_quant = quant_off;
    g_stub.rec_last_tempo = tempo_mode;
    g_stub.rec_last_count = count_mode;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    return g_stub.seq_ret;
}

esp_err_t sloop_seq_fill_control(bool held, bool next_bar)
{
    g_stub.fill_control_calls++;
    g_stub.fill_last_held = held ? 1u : 0u;
    g_stub.fill_last_next = next_bar ? 1u : 0u;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    return g_stub.seq_ret;
}

esp_err_t sloop_seq_drum_hit(uint32_t lane, uint32_t velocity)
{
    g_stub.drum_hit_calls++;
    g_stub.drum_last_lane = lane;
    g_stub.drum_last_vel = velocity;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    return g_stub.seq_ret;
}

esp_err_t sloop_seq_play_button(bool down)
{
    g_stub.play_button_calls++;
    g_stub.play_button_last_down = down ? 1u : 0u;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    return g_stub.seq_ret;
}

/* ---- P4-C Task 8：sections / chain / SONG 替身 ---------------------------------- */
void sloop_seq_song_read(sloop_song_snapshot_t *out)
{
    g_stub.song_read_calls++;
    if (out != NULL) *out = g_stub.song_snap;
}

esp_err_t sloop_seq_section(uint32_t slot, bool store, bool erase)
{
    g_stub.section_calls++;
    g_stub.section_last_slot = slot;
    g_stub.section_last_op = store ? 0u : erase ? 2u : 1u;
    return g_stub.section_ret;
}

esp_err_t sloop_seq_section_request(uint32_t slot)
{
    g_stub.section_calls++;
    g_stub.section_last_slot = slot;
    g_stub.section_last_op = 3u;
    return g_stub.section_ret;
}

esp_err_t sloop_seq_chain_begin(uint32_t first)
{
    g_stub.chain_begin_calls++;
    g_stub.chain_last_first = first;
    return g_stub.chain_ret;
}

esp_err_t sloop_seq_chain_commit(const uint8_t *scenes, uint32_t count)
{
    g_stub.chain_commit_calls++;
    g_stub.chain_last_count = count;
    if (scenes != NULL)
        for (uint32_t i = 0; i < count && i < sizeof g_stub.chain_last_scenes; i++)
            g_stub.chain_last_scenes[i] = scenes[i];
    return g_stub.chain_ret;
}

esp_err_t sloop_seq_song_mode(bool enabled)
{
    g_stub.song_mode_calls++;
    g_stub.song_mode_last = enabled ? 1u : 0u;
    return g_stub.song_ret;
}

esp_err_t sloop_seq_song_rec(void)
{
    g_stub.song_rec_calls++;
    return g_stub.song_ret;
}

/* ---- 5D-2 Task 3：Live 页七条命令的本地动作替身 -------------------------------
 * 返回 g_stub.live_ret（默认 ESP_OK；INVALID_STATE 模拟诊断冻结）并记录入参。状态层
 * 自己判值域（越界不调这些函数），所以这里不重复判。 */
esp_err_t sloop_seq_live_fx(uint32_t fx, bool on)
{
    g_stub.live_fx_calls++;
    g_stub.live_last_fx = fx;
    g_stub.live_last_fx_on = on;
    return g_stub.live_ret;
}

esp_err_t sloop_seq_live_throw(uint8_t bits)
{
    g_stub.live_throw_calls++;
    g_stub.live_last_throw = bits;
    return g_stub.live_ret;
}

esp_err_t sloop_seq_master(uint8_t value)
{
    g_stub.master_calls++;
    g_stub.live_last_master = value;
    return g_stub.live_ret;
}

esp_err_t sloop_seq_live_roll(uint32_t track, uint32_t note, uint32_t level, bool down)
{
    g_stub.live_roll_calls++;
    g_stub.live_last_roll_track = track;
    g_stub.live_last_roll_note = note;
    g_stub.live_last_roll_level = level;
    g_stub.live_last_roll_down = down ? 1u : 0u;
    return g_stub.live_ret;
}

esp_err_t sloop_seq_live_erase(uint32_t track, uint32_t note, bool down)
{
    g_stub.live_erase_calls++;
    g_stub.live_last_erase_track = track;
    g_stub.live_last_erase_note = note;
    g_stub.live_last_erase_down = down ? 1u : 0u;
    return g_stub.live_ret;
}

esp_err_t sloop_seq_drum_tune(uint32_t lane, uint16_t tune_plus8)
{
    g_stub.drum_tune_calls++;
    g_stub.live_last_tune_lane = lane;
    g_stub.live_last_tune_value = tune_plus8;
    return g_stub.live_ret;
}

esp_err_t sloop_seq_drum_decay(uint32_t lane, uint16_t decay_plus4)
{
    g_stub.drum_decay_calls++;
    g_stub.live_last_decay_lane = lane;
    g_stub.live_last_decay_value = decay_plus4;
    return g_stub.live_ret;
}

void sloop_seq_live_read(sloop_live_t *out)
{
    g_stub.live_read_calls++;
    if (out == NULL) return;
    *out = g_stub.live_snap;
}

/* 歌曲顺序落盘入口（CMD_SONG_SET）：状态层只做透传与结果映射。 */
esp_err_t sloop_store_song_set(const sloop_song_config_t *cfg)
{
    g_stub.song_set_calls++;
    if (cfg != NULL) g_stub.song_set_last = *cfg;
    return g_stub.store_ret;
}

bool sloop_store_song_dirty(void) { return g_stub.song_dirty; }
bool sloop_store_sections_dirty(void) { return g_stub.sections_dirty; }
void sloop_store_song_dirty_mark(void) { g_stub.song_dirty = 1; }
void sloop_store_section_dirty_mark_locked(uint32_t slot)
{
    (void)slot;
    g_stub.sections_dirty = 1;
}

/* 自动存档的活动计时（state_apply 的每个命令）：host 单测不编自动存档，空实现 */
void sloop_store_note_activity(uint32_t now_ms)
{
    (void)now_ms;
}

/* ---- 存储 API 替身（状态层存储命令，P4-B Task 10） --------------------------------
 * 统一返回 g_stub.store_ret 并记录调用；不碰引擎后端。bank_current 用
 * 0xA0 | 选中轨 填充首字节——PUT 的入参缓冲即「用哪条轨的 live patch」的证据。 */
static esp_err_t stub_store_hit(uint32_t kind, uint32_t op, uint32_t slot, uint32_t track)
{
    g_stub.store_calls++;
    if (kind == 0) g_stub.store_proj_calls++;
    else if (kind == 1) g_stub.store_preset_calls++;
    else g_stub.store_bank_calls++;
    g_stub.store_last_op = op;
    g_stub.store_last_slot = slot;
    g_stub.store_last_track = track;
    return g_stub.store_ret;
}

esp_err_t sloop_store_project_save(uint32_t slot) { return stub_store_hit(0, 0, slot, 0xFFu); }
esp_err_t sloop_store_project_load(uint32_t slot) { return stub_store_hit(0, 1, slot, 0xFFu); }
esp_err_t sloop_store_project_erase(uint32_t slot) { return stub_store_hit(0, 2, slot, 0xFFu); }

esp_err_t sloop_store_preset_store(uint32_t slot) { return stub_store_hit(1, 0, slot, 0xFFu); }
esp_err_t sloop_store_preset_load(uint32_t slot, uint32_t track)
{
    return stub_store_hit(1, 1, slot, track);
}
esp_err_t sloop_store_preset_erase(uint32_t slot) { return stub_store_hit(1, 2, slot, 0xFFu); }

esp_err_t sloop_store_bank_put(uint32_t slot, const uint8_t *packed)
{
    g_stub.bank_put_calls++;
    if (packed != NULL) memcpy(g_stub.last_bank_put, packed, sizeof(g_stub.last_bank_put));
    return stub_store_hit(2, 0, slot, 0xFFu); /* op 0 = save/PUT */
}
esp_err_t sloop_store_bank_erase(uint32_t slot) { return stub_store_hit(2, 2, slot, 0xFFu); }

void sloop_store_bank_current(uint8_t *packed)
{
    g_stub.bank_current_calls++;
    if (packed == NULL) return;
    memset(packed, 0, SLOOP_STORE_BANK_PACKED);
    packed[0] = (uint8_t)(0xA0u | g_stub.snap.selected_track);
}

/* ---- P4-D Task 6：DSYN / FM6 patch / 采样替身 -------------------------------------
 * 后端就是 g_stub.dsyn / dsyn_name / fm6_patch：读回与命令后投影走真实的 sloop_core_*
 * 读取路径。诊断冻结用与 seq 替身同一个 g_stub.seq_frozen（设备上是同一个冻结标志）。
 * 返回码口径照 sloop_core.h：DSYN 哨兵 = SLOOP_DSYN_INVALID（只剩冻结一因），FM6 哨兵 =
 * SLOOP_FM6_INVALID（越界/非 FM6/冻结都回它，状态层靠 patch 复核区分）。 */

esp_err_t sloop_core_dsyn_read(uint32_t kit, uint32_t lane, sloop_dsyn_sound_t *out,
                               char name[9], uint8_t *crush, uint8_t *src)
{
    g_stub.dsyn_read_calls++;
    if (kit >= SLOOP_DSYN_KITS || lane >= SLOOP_DSYN_LANES) return ESP_ERR_INVALID_ARG;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    if (out != NULL) {
        out->used = 1;
        memcpy(out->sound, g_stub.dsyn[kit][lane].sound, sizeof out->sound);
    }
    if (name != NULL) memcpy(name, g_stub.dsyn_name[kit], 9);
    if (crush != NULL) *crush = g_stub.dsyn_crush[kit];
    if (src != NULL) *src = g_stub.dsyn_src[kit];
    return ESP_OK;
}

int16_t sloop_core_dsyn_set(uint32_t kit, uint32_t lane, uint32_t field, int16_t v)
{
    g_stub.dsyn_set_calls++;
    g_stub.last_dsyn_kit = kit;
    g_stub.last_dsyn_lane = lane;
    g_stub.last_dsyn_field = field;
    g_stub.last_dsyn_value = v;
    if (kit >= SLOOP_DSYN_KITS || lane >= SLOOP_DSYN_LANES || field >= SLOOP_DSYN_FIELDS ||
        g_stub.seq_frozen)
        return SLOOP_DSYN_INVALID;
    /* 字段 → 字节的映射只影响替身内部一致性；写后回读走 dsyn_read（与真设备同路径）。 */
    g_stub.dsyn[kit][lane].sound[field < 22u ? field : 21u] = (uint8_t)v;
    g_stub.dsu_dirty = true; /* 上游 dsyn 编辑置 dsu_dirty */
    return v;
}

int16_t sloop_core_dsyn_set_crush(uint32_t kit, int16_t v)
{
    g_stub.dsyn_crush_calls++;
    g_stub.last_dsyn_kit = kit;
    g_stub.last_dsyn_crush = v;
    if (kit >= SLOOP_DSYN_KITS || g_stub.seq_frozen) return SLOOP_DSYN_INVALID;
    int16_t applied = v < 0 ? 0 : (v > 255 ? 255 : v); /* core 的钳位方向 */
    g_stub.dsyn_crush[kit] = (uint8_t)applied;
    g_stub.dsu_dirty = true;
    return applied;
}

esp_err_t sloop_core_dsyn_load_factory(uint32_t kit, uint32_t src)
{
    g_stub.dsyn_load_calls++;
    g_stub.last_dsyn_kit = kit;
    g_stub.last_dsyn_src = src;
    if (kit >= SLOOP_DSYN_KITS || src >= g_stub.dsyn_factory_count) return ESP_ERR_INVALID_ARG;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    for (uint32_t lane = 0; lane < SLOOP_DSYN_LANES; lane++)
        memset(g_stub.dsyn[kit][lane].sound, (int)(0xA0u + src), sizeof g_stub.dsyn[kit][lane].sound);
    memcpy(g_stub.dsyn_name[kit], "FACT0000", 9);
    g_stub.dsyn_name[kit][4] = (char)('0' + (src % 10u));
    g_stub.dsu_dirty = true;
    return ESP_OK;
}

esp_err_t sloop_core_dsyn_head(uint32_t kit, const char name[8], uint8_t crush, uint8_t src)
{
    if (kit >= SLOOP_DSYN_KITS || name == NULL || src >= g_stub.dsyn_factory_count) return ESP_ERR_INVALID_ARG;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    memset(g_stub.dsyn_name[kit], 0, 9);
    size_t n = 0;
    while (n < 8u && name[n] != '\0') n++;
    memcpy(g_stub.dsyn_name[kit], name, n);
    g_stub.dsyn_crush[kit] = crush;
    g_stub.dsyn_src[kit] = src;
    g_stub.dsu_dirty = true;
    return ESP_OK;
}

esp_err_t sloop_core_dsyn_reset_lane(uint32_t kit, uint32_t lane, uint32_t src)
{
    if (kit >= SLOOP_DSYN_KITS || lane >= SLOOP_DSYN_LANES || src >= g_stub.dsyn_factory_count)
        return ESP_ERR_INVALID_ARG;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    memset(g_stub.dsyn[kit][lane].sound, (int)(0xA0u + src), sizeof g_stub.dsyn[kit][lane].sound);
    g_stub.dsu_dirty = true;
    return ESP_OK;
}

void sloop_core_dsyn_audition(uint32_t kit, uint32_t lane, uint32_t velocity)
{
    g_stub.dsyn_audition_calls++;
    g_stub.last_dsyn_kit = kit;
    g_stub.last_dsyn_lane = lane;
    g_stub.last_dsyn_vel = velocity;
}

/* FM6 字段 → 绝对偏移（替身口径与 sloop_core.h 的冻结编号一致）：op<6 → op*21+field，
 * op 6 → 126+field。越界返回 -1。 */
static int32_t stub_fm6_offset(uint32_t op, uint32_t field)
{
    if (op < SLOOP_FM6_GLOBAL_OP) return field < SLOOP_FM6_OP_FIELDS ? (int32_t)(op * SLOOP_FM6_OP_FIELDS + field) : -1;
    if (op == SLOOP_FM6_GLOBAL_OP)
        return field < SLOOP_FM6_GLOBAL_FIELDS ? (int32_t)(126u + field) : -1;
    return -1;
}

esp_err_t sloop_core_fm6_patch(uint32_t track, sloop_fm6_patch_snapshot_t *out)
{
    g_stub.fm6_patch_calls++;
    if (out == NULL || track >= STUB_ENGINE_TRACKS) return ESP_ERR_INVALID_ARG;
    if (g_stub.seq_frozen) return ESP_ERR_INVALID_STATE;
    memcpy(out->patch, g_stub.fm6_patch[track], sizeof out->patch);
    out->slot = g_stub.fm6_slot[track];
    out->engine_ok = g_stub.fm6_ok ? 1u : 0u;
    return g_stub.fm6_ok ? ESP_OK : ESP_ERR_NOT_ALLOWED;
}

int16_t sloop_core_fm6_set(uint32_t track, uint32_t op, uint32_t field, int16_t v)
{
    g_stub.fm6_set_calls++;
    g_stub.last_fm6_track = track;
    g_stub.last_fm6_op = op;
    g_stub.last_fm6_field = field;
    g_stub.last_fm6_value = v;
    int32_t off = stub_fm6_offset(op, field);
    if (track >= STUB_ENGINE_TRACKS || off < 0 || g_stub.seq_frozen || !g_stub.fm6_ok)
        return SLOOP_FM6_INVALID;
    int16_t clamped = v < 0 ? 0 : (v > 127 ? 127 : v);
    g_stub.fm6_patch[track][off] = (uint8_t)clamped;
    /* 与 Task 3 的适配层同语义：写 ALG（op 6 field 8）在同一次引擎锁内清 ALG 宏
     * （p[P_E0] → PAT），其余字段不动它。状态层据此在成功后同拍重取 p[]。 */
    if (op == SLOOP_FM6_GLOBAL_OP && field == SLOOP_FM6_ALG_FIELD) {
        g_stub.param[track][SLOOP_CORE_P_COUNT - 8u] = 0;
    }
    return clamped;
}

/* DSU 落盘 / 采样槽：状态层只做返回码映射与投影刷新。 */
esp_err_t sloop_store_dsu_store(void)
{
    g_stub.dsu_store_calls++;
    if (g_stub.dsu_store_ret == ESP_OK) g_stub.dsu_dirty = false;
    return g_stub.dsu_store_ret;
}

bool sloop_store_dsu_dirty(void)
{
    return g_stub.dsu_dirty;
}

bool sloop_store_ready(void)
{
    return g_stub.store_ready;
}

esp_err_t sloop_store_sample_erase(uint32_t slot)
{
    g_stub.sample_erase_calls++;
    g_stub.last_sample_slot = slot;
    return g_stub.sample_erase_ret;
}

/* ---- P4-E Task 4：settings 生效副本 / 平台设置替身 --------------------------------
 * set 只动请求的那个字段（「不越权改别的字段」的可观察证据）并置 dirty；返回码由测试经
 * settings_ret / hal_ret 注入。真实头 sloop_hal.h 经 test/stub/esp_codec_dev.h 在 host 上
 * 可包含，故替身签名与真声明由编译器核对。 */
static uint32_t *stub_settings_field(uint32_t field)
{
    switch (field) {
    case SLOOP_SET_PALETTE: return &g_stub.settings.f.palette;
    case SLOOP_SET_LOWCUT: return &g_stub.settings.f.lowcut;
    case SLOOP_SET_ZOOM: return &g_stub.settings.f.zoom;
    case SLOOP_SET_LIGHTS: return &g_stub.settings.f.lights_lvl;
    case SLOOP_SET_RESO: return &g_stub.settings.f.flt_reso;
    default: return &g_stub.settings.f.theme_on;
    }
}

const sloop_settings_t *sloop_store_settings(void)
{
    g_stub.settings_read_calls++;
    return &g_stub.settings;
}

esp_err_t sloop_store_settings_set(sloop_set_field_t field, uint32_t v)
{
    g_stub.settings_set_calls++;
    g_stub.settings_last_field = field;
    g_stub.settings_last_value = v;
    if (g_stub.settings_ret != ESP_OK) return g_stub.settings_ret;
    *stub_settings_field(field) = v;
    g_stub.settings.dirty = true;
    return ESP_OK;
}

void sloop_store_settings_dirty_mark(void)
{
    g_stub.settings_dirty_mark_calls++;
    g_stub.settings.dirty = true;
}

uint8_t sloop_hal_settings_bright(void)
{
    g_stub.hal_get_calls++;
    return g_stub.hal_bright;
}

uint8_t sloop_hal_settings_volume(void)
{
    g_stub.hal_get_calls++;
    return g_stub.hal_vol;
}

uint8_t sloop_hal_settings_output(void)
{
    g_stub.hal_get_calls++;
    return g_stub.hal_out;
}

bool sloop_hal_settings_nvs_dirty(void)
{
    g_stub.hal_get_calls++;
    return g_stub.hal_dirty;
}

esp_err_t sloop_hal_settings_set_bright(uint8_t v)
{
    g_stub.hal_bright_calls++;
    g_stub.hal_last_value = v;
    if (g_stub.hal_ret != ESP_OK) return g_stub.hal_ret;
    g_stub.hal_bright = v;
    g_stub.hal_dirty = true;
    return ESP_OK;
}

esp_err_t sloop_hal_settings_set_volume(uint8_t v)
{
    g_stub.hal_vol_calls++;
    g_stub.hal_last_value = v;
    if (g_stub.hal_ret != ESP_OK) return g_stub.hal_ret;
    g_stub.hal_vol = v;
    g_stub.hal_dirty = true;
    return ESP_OK;
}

/* ---- P4-F Task 5：SOUND 页投影与换音命令替身 ----------------------------------------
 * 假引擎表：引擎 0/1/2 各 4/2/0 个预置（0 = 「没有预置」的边界），其余 3 个；名字
     * `ENG<e>` / `PRE<e>.<k>`，鼓轨 kit 名 `KIT<n>`（P_E0 钳到 0..45，上游 DRUM_KIT_DESC）。 */
static const uint8_t k_stub_npresets[SLOOP_CORE_NENGINES] = {4, 2, 0, 3, 3, 3, 3, 3, 3, 3, 3, 3};

bool sloop_core_sound_read(uint8_t track, sloop_sound_snapshot_t *out)
{
    g_stub.sound_read_calls++;
    if (out == NULL) return false;
    memset(out, 0, sizeof(*out));
    out->nengines = (uint8_t)SLOOP_CORE_NENGINES;
    if (track >= 4u) return false;
    if (track == 3u) {
        int32_t kit = g_stub.param[3][STUB_ENGINE_P_E0];
        out->drum = 1u;
        snprintf(out->kit_name, sizeof(out->kit_name), "KIT%d", kit < 0 ? 0 : kit > 45 ? 45 : kit);
        return true;
    }
    out->engine = (uint8_t)(g_stub.sound_engine[track] % SLOOP_CORE_NENGINES);
    out->npresets = k_stub_npresets[out->engine];
    snprintf(out->engine_name, sizeof(out->engine_name), "ENG%u", (unsigned)out->engine);
    if (out->npresets != 0u) {
        out->preset = (uint8_t)(g_stub.sound_preset[track] % out->npresets);
        snprintf(out->preset_name, sizeof(out->preset_name), "PRE%u.%u", (unsigned)out->engine,
                 (unsigned)out->preset);
    }
    /* 用户预置（终审 A1）：镜像上游 up_load_to 留下的字段——preset = 0、user = slot+1——
     * 与 sloop_core_sound_read 的投影：preset_name = "USER nn"。 */
    out->user = g_stub.sound_user[track];
    if (out->user != 0u)
        snprintf(out->preset_name, sizeof(out->preset_name), "USER %02u", (unsigned)out->user);
    return true;
}

void sloop_core_set_engine(uint32_t track, uint32_t engine)
{
    g_stub.set_engine_calls++;
    g_stub.last_set_engine_track = track;
    g_stub.last_set_engine = engine;
    if (track >= STUB_ENGINE_TRACKS || engine >= SLOOP_CORE_NENGINES || g_stub.seq_frozen) return;
    g_stub.sound_engine[track] = (uint8_t)engine;
    g_stub.sound_preset[track] = 0;
    g_stub.sound_user[track] = 0; /* 换引擎/换工厂预置清 user（上游 apply_preset_to / set_engine_of） */
    g_stub.param[track][STUB_ENGINE_P_E0] = (int16_t)(engine + 1u);
    g_stub.snap.trk[track].engine = (uint8_t)engine;
    g_stub.snap.trk[track].preset = 0;
}

void sloop_core_apply_preset(uint32_t track, uint32_t preset)
{
    g_stub.apply_preset_calls++;
    g_stub.last_preset_track = track;
    g_stub.last_preset = preset;
    if (track >= STUB_ENGINE_TRACKS || g_stub.seq_frozen) return;
    g_stub.sound_preset[track] = (uint8_t)preset;
    g_stub.sound_user[track] = 0;
    g_stub.param[track][STUB_ENGINE_P_E0 + 1u] = (int16_t)(preset + 1u);
    g_stub.snap.trk[track].preset = (uint8_t)preset;
}

/* speaker-only（R16）：非 speaker 回 NOT_SUPPORTED 且状态不变；speaker 是开机态，
 * 成功也不置 nvs_dirty（与 HAL 同）。 */
esp_err_t sloop_hal_settings_set_output(uint8_t v)
{
    g_stub.hal_out_calls++;
    g_stub.hal_last_value = v;
    if (v != 0u) return ESP_ERR_NOT_SUPPORTED;
    return g_stub.hal_ret;
}
