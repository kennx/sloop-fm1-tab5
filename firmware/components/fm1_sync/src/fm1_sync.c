/* sloop-fm1-tab5 — EditCmd → 编辑器协议请求（ADR-014 附录 A）。
 *
 * 5D-1a Task 4 的音序映射（ADR-014 附录 A.8；字段约定见 fm1_sync.h）：
 *  - 步写一律「读-改-写」，读的是**步数据源**（设备选中轨的步数据区，或 Late 草稿），不是本地引擎的步；
 *  - 合成步的编辑在 edp_step_t 上按 Sloop Go 的线上语义改：关一个开着的步 / CLEAR = 写一个休止步（n=0、REST、
 *    flags/vel/lvl/rat 清 0），该步的锁 / 微调 / 填充不动（协议没有「连锁一起清」的命令：LOCK_SET 的 param ≥ P_COUNT
 *    设备回 rc 1）——与 LOCAL 的 SEQ_STEP_CLEAR（连清 lock/micro/fill）不同，卷帘（5D-1b）定稿；
 *  - CMD_STEP_EDIT 只接单步的 op（NOTE_DEL 按下标 / LVL / RAT / SLIDE / CLEAR）；SPAN 与 NOTE_MOVE / COPY 要改一串
 *    TIE 步（载荷池 64 块放不下、也没有 UI 入口）⇒ 仍拒绝，留 5D-1b；
 *  - CMD_LOCK_FOCUS：联动下 state_apply 把焦点轨 / 聚焦步 / last_param 展开进命令（a=轨 b=绝对步 n=param，
 *    v=1 加锁 / 0 解锁，见 sloop_state.h）；加锁的值取设备快照里**该轨**该参数的现值（上游 LOCK 旋钮从现值起），
 *    解锁不看锁表直接发删锁（设备对不存在的锁回 rc 0 / has 0）⇒ 联动下没有「NO LOCK」这个结果。
 */
#include "fm1_sync.h"

#include <stdbool.h>
#include <string.h>

#define FM1_SYNC_G_ENGSEL 20u
#define FM1_SYNC_BPM_MIN 40
#define FM1_SYNC_BPM_MAX 240
#define FM1_SYNC_LIVE_PLAY 1u /* LIVE op 1：0 stop / 1 play / 2 同面板 PLAY 键 */

static bool track_ok(uint32_t track)
{
    return track < FM1_STATE_NTRK;
}

static bool step_ok(uint32_t step)
{
    return step < EDP_NSTEP_MAX;
}

static size_t one(sync_req_t out[], size_t cap, uint8_t kind, uint8_t scope, uint8_t id, int16_t value,
                  uint8_t flags)
{
    if (cap == 0) return 0;
    out[0] = (sync_req_t){.kind = kind, .scope = scope, .id = id, .value = value, .flags = flags};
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
        return one(out, cap, SYNC_REQ_TRACK_PARAM, (uint8_t)cmd->a, (uint8_t)cmd->b, (int16_t)cmd->v, 0);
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
        return one(out, cap, SYNC_REQ_SET, 1, (uint8_t)cmd->a, (int16_t)cmd->v, 0);
    case CMD_SET_BPM:
        bpm = (int16_t)cmd->v;
        if (bpm < FM1_SYNC_BPM_MIN) bpm = FM1_SYNC_BPM_MIN;
        if (bpm > FM1_SYNC_BPM_MAX) bpm = FM1_SYNC_BPM_MAX;
        return one(out, cap, SYNC_REQ_SET, 1, FM1_STATE_G_BPM, bpm, 0);
    case CMD_SELECT_TRACK:
    case CMD_SET_TRACK:
        if (!track_ok(cmd->a)) return 0;
        return one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0, 0);
    case CMD_MUTE:
        if (!track_ok(cmd->a)) return 0;
        tr = &snap->tracks[cmd->a];
        return one(out, cap, SYNC_REQ_TRACK_MIX, (uint8_t)cmd->a, !tr->mute, tr->level, 0);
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
        if (!selected) (void)one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0, 0);
        return selected ? 1 : 2;
    case CMD_SET_PRESET:
        if (!track_ok(cmd->a) || cmd->a == FM1_STATE_TRK_DRUM || cmd->v > 0x7F) return 0;
        selected = cmd->a == snap->live.sel;
        if (!selected && cap < 2) return 0;
        out[selected ? 0 : 1] = (sync_req_t){.kind = SYNC_REQ_PRESET,
                                             .scope = snap->tracks[cmd->a].engine,
                                             .id = (uint8_t)cmd->v, .value = 0, .flags = 0};
        if (!selected) (void)one(out, cap, SYNC_REQ_TRACK, (uint8_t)cmd->a, 0, 0, 0);
        return selected ? 1 : 2;
    case CMD_SET_MICRO:
        if (!track_ok(cmd->a) || !step_ok(cmd->b) || (int16_t)cmd->v < EDP_MICRO_MIN ||
            (int16_t)cmd->v > EDP_MICRO_MAX) return 0;
        return one(out, cap, SYNC_REQ_MICRO, (uint8_t)cmd->a, (uint8_t)cmd->b, (int16_t)cmd->v, SYNC_REQ_WRITE);
    case CMD_SET_FILL:
    case CMD_FILL_STEP: /* 联动下 a=轨 b=绝对步（state_apply 已把焦点展开进来）*/
        if (!track_ok(cmd->a) || !step_ok(cmd->b) || cmd->v > 3u) return 0;
        return one(out, cap, SYNC_REQ_FILL, (uint8_t)cmd->a, (uint8_t)cmd->b, (int16_t)cmd->v, SYNC_REQ_WRITE);
    case CMD_LOCK_SET:
    case CMD_LOCK_DEL:
    case CMD_LOCK_FOCUS: {
        /* LOCK：scope=轨 id=步 arg[0]=param arg[1]=带值（1 写 / 0 删）value=v14。DEL 与解锁的 param == P_COUNT
         * （本地 = 清该步全部锁）设备不接受 ⇒ 不翻译。LOCK_FOCUS 的字段展开见文件头。 */
        const bool focus = cmd->type == CMD_LOCK_FOCUS;
        const bool del = cmd->type == CMD_LOCK_DEL || (focus && cmd->v == 0u);
        const uint8_t track = (uint8_t)cmd->a, step = (uint8_t)cmd->b, param = (uint8_t)cmd->n;
        int16_t value;

        if (!track_ok(track) || !step_ok(step) || cmd->n >= FM1_STATE_P_COUNT || (focus && cmd->v > 1u)) return 0;
        value = focus ? snap->tracks[track].params[param] : (int16_t)cmd->v;
        if (one(out, cap, SYNC_REQ_LOCK, track, step, del ? 0 : value, SYNC_REQ_WRITE) == 0) return 0;
        out[0].arg[0] = param;
        out[0].arg[1] = del ? 0u : 1u;
        return 1;
    }
    case CMD_PLAY:
    case CMD_STOP:
    case CMD_PLAY_BUTTON: /* 按下沿 = 同面板 PLAY 键（play / stop）；松开沿由执行端直接接管，这里不翻译 */
        if (cmd->type == CMD_PLAY_BUTTON && cmd->a == 0u) return 0;
        if (one(out, cap, SYNC_REQ_LIVE_OP, FM1_SYNC_LIVE_PLAY, 1, 0, SYNC_REQ_NO_RETRY) == 0) return 0;
        out[0].arg[0] = cmd->type == CMD_PLAY ? 1u : cmd->type == CMD_STOP ? 0u : 2u;
        return 1;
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

uint8_t fm1_sync_lock_rc_status(uint8_t rc)
{
    switch (rc) {
    case 0: return SEQ_STATUS_OK;
    case 2: return SEQ_STATUS_INVALID;
    case 3: return SEQ_STATUS_FULL;
    default: return SEQ_STATUS_ERROR;
    }
}

/* ---- 5D-1a Task 4：步编辑的读-改-写、乐观步写、SEND / CLEAR 整组（接口注释见 fm1_sync.h）---- */

bool fm1_sync_is_step_cmd(edit_cmd_type_t type)
{
    return type == CMD_TOGGLE_STEP || type == CMD_ERASE_NOTE || type == CMD_STEP_EDIT ||
           type == CMD_DRUM_STEP_WRITE || type == CMD_STEP_WRITE;
}

/* 「有音」判定（同 state_step_is_on / 上游 sp_on）：n>0 且 time==NOTE */
static bool step_on(const edp_step_t *s)
{
    return s->n > 0 && s->n <= 4u && s->time == EDP_ST_NOTE;
}

/* 2 bit 打包字段 → u32 的 lane l 位段（lane l 在位 2l..2l+1） */
static uint32_t pack2(const uint8_t packed[4], uint8_t lane)
{
    return (uint32_t)((packed[lane / 4u] >> (2u * (lane % 4u))) & 3u) << (2u * lane);
}

static void bits_set(uint8_t *packed, uint8_t k, uint8_t v)
{
    *packed = (uint8_t)((*packed & ~(3u << (2u * k))) | ((v & 3u) << (2u * k)));
}

/* 删掉第 k 个音符（k < n）：其后的音符与它们的 lvl / rat 位依次前移；删完最后一个 = 休止步（同上游 erase_step） */
static void note_remove(edp_step_t *s, uint8_t k)
{
    for (uint8_t i = (uint8_t)(k + 1u); i < s->n; i++) {
        s->note[i - 1u] = s->note[i];
        bits_set(&s->lvl, (uint8_t)(i - 1u), (uint8_t)((s->lvl >> (2u * i)) & 3u));
        bits_set(&s->rat, (uint8_t)(i - 1u), (uint8_t)((s->rat >> (2u * i)) & 3u));
    }
    s->n--;
    s->note[s->n] = 0; /* 空出的槽清 0：载荷规范化（读回值与载荷逐字节可比） */
    bits_set(&s->lvl, s->n, 0);
    bits_set(&s->rat, s->n, 0);
    if (s->n == 0) {
        s->time = EDP_ST_REST;
        s->flags = 0;
        s->vel = 0;
    }
}

static bool note_del(edp_step_t *s, uint8_t note)
{
    if (!step_on(s)) return false;
    for (uint8_t k = 0; k < s->n; k++) {
        if (s->note[k] == note) {
            note_remove(s, k);
            return true;
        }
    }
    return false;
}

/* 合成步的编辑（语义见文件头）。改不了（没这个音 / op 多步 / 值越界）⇒ false */
static bool synth_edit(const edit_cmd_t *cmd, edp_step_t *s)
{
    const sloop_step_edit_t *e = cmd->p;

    switch (cmd->type) {
    case CMD_TOGGLE_STEP:
        if (!step_on(s)) {
            *s = (edp_step_t){.n = 1, .time = EDP_ST_NOTE, .vel = APP_STATE_VEL_DEFAULT};
            s->note[0] = cmd->v != 0u && cmd->v <= 127u ? (uint8_t)cmd->v : APP_STATE_NOTE_DEFAULT;
        } else {
            *s = (edp_step_t){.time = EDP_ST_REST};
        }
        return true;
    case CMD_ERASE_NOTE:
        return cmd->v != 0u && cmd->v <= 127u && note_del(s, (uint8_t)cmd->v);
    case CMD_STEP_EDIT: /* 轨 / 步 / op 的范围已由 fm1_sync_step_xlate 校验 */
        if (e == NULL) return false;
        switch (e->op) {
        case SEQ_STEP_NOTE_DEL:
            if (!step_on(s) || e->index >= s->n) return false;
            note_remove(s, e->index);
            return true;
        case SEQ_STEP_LVL:
        case SEQ_STEP_RAT:
            if (e->value < 0 || e->value > 3 || !step_on(s) || e->index >= s->n) return false;
            bits_set(e->op == SEQ_STEP_LVL ? &s->lvl : &s->rat, e->index, (uint8_t)e->value);
            return true;
        case SEQ_STEP_SLIDE:
            if (e->value < 0 || e->value > 1 || !step_on(s)) return false;
            s->flags = e->value ? (uint8_t)(s->flags | EDP_SF_SLIDE) : (uint8_t)(s->flags & ~EDP_SF_SLIDE);
            return true;
        case SEQ_STEP_CLEAR:
            *s = (edp_step_t){.time = EDP_ST_REST};
            return true;
        default: /* SPAN / NOTE_MOVE / NOTE_COPY：改一串 TIE 步，5D-1b */
            return false;
        }
    default:
        return false;
    }
}

bool fm1_sync_step_xlate(const edit_cmd_t *cmd, const fm1_state_steps_data_t *cur, fm1_sync_step_t *payload,
                         sync_req_t *out)
{
    const sloop_step_edit_t *e = cmd != NULL && cmd->type == CMD_STEP_EDIT ? cmd->p : NULL;
    uint32_t at;

    if (cmd == NULL || cur == NULL || payload == NULL || out == NULL || cur->track >= FM1_STATE_NTRK) return false;
    /* 目标步：STEP_EDIT 在它的 POD 里（track / step），其余命令在 a / b */
    if (e != NULL && (e->op < 0 || e->op > SEQ_STEP_CLEAR || e->track >= FM1_STATE_NTRK)) return false;
    at = e != NULL ? e->step : cmd->b;
    if (at >= cur->nstep) return false;
    const uint8_t idx = (uint8_t)at;

    if (cmd->type == CMD_DRUM_STEP_WRITE) {
        const sloop_dstep_t *d = cmd->p;

        if (d == NULL || cur->track != FM1_STATE_TRK_DRUM) return false;
        payload->drum = (edp_drum_step_t){.idx = idx, .on = (uint16_t)(d->on[0] | ((uint16_t)d->on[1] << 8))};
        for (uint8_t lane = 0; lane < 16u; lane++) { /* 16 lane：on 的 bit l、lvl / rat 的位段 2l */
            payload->drum.lvl |= pack2(d->lvl, lane);
            payload->drum.rat |= pack2(d->rat, lane);
        }
        *out = (sync_req_t){.kind = SYNC_REQ_DRUM_STEP, .id = idx, .flags = SYNC_REQ_WRITE, .payload = &payload->drum};
        return true;
    }
    if (cur->track == FM1_STATE_TRK_DRUM) return false;
    if ((e != NULL ? e->track : cmd->a) != cur->track) return false;
    payload->step = cur->synth[idx];
    if (!synth_edit(cmd, &payload->step)) return false;
    payload->step.cmd = 0;
    payload->step.idx = idx;
    payload->step.track = 0;
    payload->step.has_track = false;
    *out = (sync_req_t){.kind = SYNC_REQ_STEP, .scope = cur->track, .id = idx, .flags = SYNC_REQ_WRITE,
                        .payload = &payload->step};
    return true;
}

fm1_sync_res_t fm1_sync_optimistic_steps(fm1_state_steps_t *steps, const sync_req_t *req)
{
    fm1_result_t res = {.ok = true};

    if (steps == NULL || req == NULL || (req->flags & SYNC_REQ_WRITE) == 0) return FM1_SYNC_RES_NONE;
    res.value = req->value;
    switch (req->kind) {
    case SYNC_REQ_STEP:
    case SYNC_REQ_DRUM_STEP:
        if (req->payload == NULL) return FM1_SYNC_RES_NONE;
        if (req->kind == SYNC_REQ_STEP) res.u.step = *(const edp_step_t *)req->payload;
        else res.u.drum = *(const edp_drum_step_t *)req->payload;
        break;
    case SYNC_REQ_MICRO:
    case SYNC_REQ_FILL:
        break; /* 没有载荷：请求值即乐观值 */
    default:
        return FM1_SYNC_RES_NONE;
    }
    return fm1_sync_result_steps(steps, req, &res);
}

size_t fm1_sync_send_requests(const fm1_state_steps_data_t *draft, sync_req_t out[], size_t cap)
{
    if (draft == NULL || out == NULL || draft->track >= FM1_STATE_NTRK || draft->nstep == 0 ||
        draft->nstep > cap) return 0;
    const bool drum = draft->track == FM1_STATE_TRK_DRUM;

    for (uint8_t i = 0; i < draft->nstep; i++) {
        out[i] = (sync_req_t){
            .kind = drum ? SYNC_REQ_DRUM_STEP : SYNC_REQ_STEP,
            .scope = drum ? 0u : draft->track,
            .id = i,
            .flags = SYNC_REQ_WRITE,
            .payload = drum ? (const void *)&draft->drum[i] : (const void *)&draft->synth[i],
        };
    }
    return draft->nstep;
}

size_t fm1_sync_clear_requests(const fm1_state_steps_data_t *cur, uint8_t len, sync_req_t out[], size_t cap)
{
    static const edp_step_t k_rest = {.time = EDP_ST_REST};
    static const edp_drum_step_t k_empty;
    size_t n = 0;

    if (cur == NULL || out == NULL || cur->track >= FM1_STATE_NTRK) return 0;
    const bool drum = cur->track == FM1_STATE_TRK_DRUM;

    if (len > cur->nstep) len = cur->nstep;
    for (uint8_t i = 0; i < len && n < cap; i++) {
        const bool active = drum ? cur->drum[i].on != 0 : (cur->synth[i].n != 0 || cur->synth[i].time != EDP_ST_REST);
        if (!active) continue;
        out[n++] = (sync_req_t){
            .kind = drum ? SYNC_REQ_DRUM_STEP : SYNC_REQ_STEP,
            .scope = drum ? 0u : cur->track,
            .id = i,
            .flags = SYNC_REQ_WRITE,
            .payload = drum ? (const void *)&k_empty : (const void *)&k_rest,
        };
    }
    return n;
}

size_t fm1_sync_step_write_requests(const edit_cmd_t *cmd, sync_req_t *out, edp_step_t *payloads, size_t max)
{
    if (cmd == NULL || cmd->type != CMD_STEP_WRITE || out == NULL || payloads == NULL) return 0;
    const sloop_step_batch_t *batch = cmd->p;
    if (batch == NULL || !track_ok(cmd->a) || cmd->a == FM1_STATE_TRK_DRUM || cmd->n == 0 ||
        cmd->n > EDP_NSTEP_MAX || cmd->n > max) return 0;
    /* 整批先校验、后写载荷：任一条非法就一条请求都不生成（执行端据此整组拒绝，不留半批） */
    uint64_t seen = 0;
    for (uint32_t i = 0; i < cmd->n; i++) {
        const sloop_step_t *st = &batch[i].step;
        if (batch[i].idx >= EDP_NSTEP_MAX || st->n > 4u || st->time > EDP_ST_REST ||
            (seen & (1ull << batch[i].idx)) != 0u) return 0;
        for (uint8_t k = 0; k < 4u; k++) {
            if (st->note[k] > 127u) return 0;
        }
        seen |= 1ull << batch[i].idx;
    }
    for (uint32_t i = 0; i < cmd->n; i++) {
        const sloop_step_t *st = &batch[i].step;
        payloads[i] = (edp_step_t){
            .idx = batch[i].idx,
            .n = st->n,
            .note = {st->note[0], st->note[1], st->note[2], st->note[3]},
            .time = st->time,
            .flags = (uint8_t)(st->flags & (EDP_SF_ACCENT | EDP_SF_SLIDE)),
            .vel = st->vel,
            .lvl = st->lvl,
            .rat = st->rat,
        };
        out[i] = (sync_req_t){.kind = SYNC_REQ_STEP, .scope = (uint8_t)cmd->a, .id = batch[i].idx,
                              .flags = SYNC_REQ_WRITE, .payload = &payloads[i]};
    }
    return cmd->n;
}
