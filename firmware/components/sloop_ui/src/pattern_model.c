/*
 * pattern_model.c — clip ⇄ 轨道步（契约见 pattern_model.h；5E-5 Task 23）。
 *
 * 应用侧的钢琴平铺 / 规范化复用 seq_notes.c 的 encode（空白旧步 ⇒ vel 96、音高升序、
 * NOTE + TIE 尾），保证与卷帘手工编辑同一条编码规则；鼓侧逐 lane 位与力度档读改写，
 * 与上游 `DeviceController.applyClipNow` 一致（lvl 不变的 lane 保留 rat）。
 */
#include "pattern_model.h"

#include <string.h>

#include "seq_notes.h"

enum { KIND_PIANO = 0, KIND_DRUM = 1, TIME_REST = 2 };

/* 上游 `Smf.velLvl`：鼓 MIDI 力度 → 2 bit 力度档。对档值 45/70/127/100 与「最近档」等价。 */
static uint8_t vel_to_lvl(uint8_t vel)
{
    if (vel >= 118) return 3;
    if (vel >= 85) return 0;
    if (vel >= 55) return 2;
    return 1;
}

/* 上游 `Smf.lvlVel`：力度档 → 采集时写出的 MIDI 力度。 */
static uint8_t lvl_to_vel(uint8_t lvl)
{
    switch (lvl) {
    case 1: return 45;
    case 2: return 70;
    case 3: return 127;
    default: return 100;
    }
}

/* 鼓步的 2 bit 字段（lane k = 字节 k/4 的位 2*(k%4)..+1）。 */
static uint8_t lane2_get(const uint8_t b[4], unsigned lane)
{
    return (uint8_t)((b[lane / 4u] >> (2u * (lane % 4u))) & 3u);
}

static void lane2_set(uint8_t b[4], unsigned lane, uint8_t v)
{
    const unsigned shift = 2u * (lane % 4u);
    b[lane / 4u] = (uint8_t)((b[lane / 4u] & (uint8_t)~(3u << shift)) | (uint8_t)((v & 3u) << shift));
}

size_t seq_clip_to_track(const sloop_clip_t *c, const sloop_clip_note_t *notes, uint8_t track_len,
                         sloop_ui_pattern_step_t *out, uint8_t *len_out, uint16_t *dropped)
{
    if (c == NULL || out == NULL || c->length == 0u || c->length > SLOOP_SMF_MAX_STEPS) return 0;
    if (c->count > 0u && notes == NULL) return 0;

    if (track_len > SLOOP_SMF_MAX_STEPS) track_len = SLOOP_SMF_MAX_STEPS;
    uint8_t len = c->length > track_len ? c->length : track_len;
    uint16_t drop = 0;
    uint8_t i;

    if (c->kind == KIND_DRUM) {
        for (i = 0; i < len; i++) {
            const sloop_ui_step_t cur = out[i].step; /* 调用前预填的当前轨步（旧 rat 来源） */
            sloop_ui_step_t s;
            const uint8_t src = (uint8_t)(i % c->length);

            memset(&s, 0, sizeof s);
            for (uint16_t k = 0; k < c->count; k++) {
                const sloop_clip_note_t *n = &notes[k];
                if (n->start != src) continue;
                const unsigned lane = (unsigned)(n->pitch & 15u);
                const uint8_t lvl = vel_to_lvl(n->vel);
                const bool was_on = (cur.drum.on & (uint16_t)(1u << lane)) != 0u;
                s.drum.on |= (uint16_t)(1u << lane);
                lane2_set(s.drum.lvl, lane, lvl);
                if (was_on && lane2_get(cur.drum.lvl, lane) == lvl) {
                    lane2_set(s.drum.rat, lane, lane2_get(cur.drum.rat, lane));
                }
            }
            out[i].idx = i;
            out[i].step = s;
        }
    } else {
        seq_notes_t ns;
        uint8_t per_step[SLOOP_SMF_MAX_STEPS];
        sloop_ui_step_t steps[SLOOP_UI_NSTEP];
        uint64_t changed;

        memset(&ns, 0, sizeof ns);
        memset(per_step, 0, sizeof per_step);
        for (uint32_t base = 0; base < len; base += c->length) {
            for (uint16_t k = 0; k < c->count; k++) {
                const sloop_clip_note_t *n = &notes[k];
                if (n->start >= c->length) continue; /* 越界 note：上游 applyClip 同样忽略 */
                const uint32_t at = base + n->start;
                if (at >= len) continue;
                if (per_step[at] >= SLOOP_SMF_MAX_PIANO_PER_STEP) {
                    drop++;
                    continue;
                }
                uint32_t nlen = n->len;
                if (nlen > (uint32_t)(c->length - n->start)) nlen = (uint32_t)(c->length - n->start);
                if (nlen > len - at) nlen = len - at;
                if (nlen == 0u) nlen = 1u; /* 上游 minOf(...).coerceAtLeast(1) */
                if (ns.count >= SEQ_NOTE_MAX) {
                    drop++;
                    continue;
                }
                per_step[at]++;
                ns.n[ns.count++] = (seq_note_t){
                    .start = (uint8_t)at,
                    .len = (uint8_t)nlen,
                    .pitch = n->pitch > 127u ? 127u : n->pitch,
                };
            }
        }
        /* 整轨替换：旧步全休止，编码规则与卷帘一致（vel 96 / flags 0 / 音高升序）。 */
        memset(steps, 0, sizeof steps);
        for (i = 0; i < SLOOP_UI_NSTEP; i++) steps[i].synth.time = TIME_REST;
        (void)seq_notes_encode(steps, len, &ns, steps, &changed);
        for (i = 0; i < len; i++) {
            out[i].idx = i;
            out[i].step = steps[i];
        }
    }

    if (len_out != NULL) *len_out = len;
    if (dropped != NULL) *dropped = drop;
    return len;
}

size_t seq_track_to_clip(const sloop_ui_step_t *steps, uint8_t len, uint8_t kind, sloop_clip_t *c,
                         sloop_clip_note_t *notes, size_t cap)
{
    if (steps == NULL || c == NULL || len == 0u || len > SLOOP_SMF_MAX_STEPS) return 0;
    if (kind != KIND_PIANO && kind != KIND_DRUM) return 0;
    if (cap > 0u && notes == NULL) return 0;

    size_t count = 0;
    if (kind == KIND_DRUM) {
        for (uint8_t i = 0; i < len; i++) {
            const uint16_t on = steps[i].drum.on;
            for (unsigned lane = 0; lane < SLOOP_SMF_LANE_COUNT; lane++) {
                if ((on & (uint16_t)(1u << lane)) == 0u) continue;
                if (count < cap) {
                    notes[count] = (sloop_clip_note_t){
                        .start = i,
                        .len = 1,
                        .pitch = (uint8_t)lane,
                        .vel = lvl_to_vel(lane2_get(steps[i].drum.lvl, lane)),
                    };
                }
                count++;
            }
        }
    } else {
        seq_notes_t ns;
        seq_notes_decode(steps, len, &ns);
        for (uint16_t i = 0; i < ns.count; i++) {
            if (count < cap) {
                notes[count] = (sloop_clip_note_t){
                    .start = ns.n[i].start,
                    .len = ns.n[i].len,
                    .pitch = ns.n[i].pitch,
                    .vel = 100, /* 上游 captureClip 的钢琴力度恒 100 */
                };
            }
            count++;
        }
    }

    c->kind = kind;
    c->length = len;
    c->count = (uint16_t)(count < cap ? count : cap);
    return c->count;
}
