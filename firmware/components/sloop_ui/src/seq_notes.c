/*
 * sloop_ui — 钢琴卷帘的音符模型（契约见 seq_notes.h；5D-1b Task 1）。
 */
#include "seq_notes.h"

#include <string.h>

enum { TIME_NOTE = 0, TIME_TIE = 1, TIME_REST = 2 };

#define NOTE_SLOTS 4
#define FLAGS_MASK 3u
#define DEFAULT_VEL 96
#define PITCHES 128

typedef struct {
    bool sounding[PITCHES];
    bool starting[PITCHES];
    bool has_start;
    int count;
} step_set_t;

static bool is_note(const sloop_ui_step_t *s)
{
    return s->synth.time == TIME_NOTE && s->synth.n > 0;
}

static bool note_valid(const seq_note_t *n, uint8_t len)
{
    return n->start < len && n->len > 0 && n->pitch < PITCHES;
}

static sloop_ui_step_t blank_step(uint8_t time)
{
    sloop_ui_step_t s;
    memset(&s, 0, sizeof s);
    s.synth.time = time;
    return s;
}

/* 每个起点的规范音长：同一起点的和弦共用最长音长、互不截断；其后第一个有起音的步 j 处截断（j − 起点）。 */
static void note_durations(const seq_notes_t *ns, uint8_t len, uint8_t dur[SLOOP_UI_NSTEP])
{
    uint8_t chord_max[SLOOP_UI_NSTEP];

    memset(chord_max, 0, sizeof chord_max);
    for (unsigned i = 0; i < ns->count; i++) {
        const seq_note_t *n = &ns->n[i];
        if (note_valid(n, len) && n->len > chord_max[n->start]) chord_max[n->start] = n->len;
    }
    memset(dur, 0, SLOOP_UI_NSTEP);
    for (uint8_t s = 0; s < len; s++) {
        if (chord_max[s] == 0) continue;
        dur[s] = chord_max[s];
        for (uint8_t j = (uint8_t)(s + 1); j < len; j++) {
            if (chord_max[j] > 0) {
                if (j - s < dur[s]) dur[s] = (uint8_t)(j - s);
                break;
            }
        }
    }
}

/* 步 step 上发声音 / 新起音的音高集合。 */
static void step_set(const seq_notes_t *ns, uint8_t len, uint8_t step, const uint8_t dur[SLOOP_UI_NSTEP],
                     step_set_t *out)
{
    memset(out, 0, sizeof *out);
    for (unsigned i = 0; i < ns->count; i++) {
        const seq_note_t *n = &ns->n[i];
        if (!note_valid(n, len) || step < n->start || step >= n->start + dur[n->start]) continue;
        if (!out->sounding[n->pitch]) out->count++;
        out->sounding[n->pitch] = true;
        if (n->start == step) {
            out->starting[n->pitch] = true;
            out->has_start = true;
        }
    }
}

static bool same_sounding(const step_set_t *a, const step_set_t *b)
{
    return memcmp(a->sounding, b->sounding, PITCHES) == 0;
}

static bool same_starting(const step_set_t *a, const step_set_t *b)
{
    return memcmp(a->starting, b->starting, PITCHES) == 0;
}

static bool has_pitch(const uint8_t *notes, unsigned n, uint8_t pitch)
{
    for (unsigned k = 0; k < n; k++) {
        if (notes[k] == pitch) return true;
    }
    return false;
}

static sloop_ui_step_t make_note_step(const sloop_ui_step_t *cur, const step_set_t *set)
{
    sloop_ui_step_t s;
    uint8_t list[NOTE_SLOTS];
    unsigned used = 0;

    memset(&s, 0, sizeof s);
    s.synth.time = TIME_NOTE;
    if (is_note(cur)) {
        unsigned n = cur->synth.n < NOTE_SLOTS ? cur->synth.n : NOTE_SLOTS;
        for (unsigned k = 0; k < n; k++) {
            uint8_t p = cur->synth.note[k];
            if (used >= NOTE_SLOTS || p >= PITCHES || !set->sounding[p] || has_pitch(list, used, p)) continue;
            list[used] = p;
            s.synth.lvl |= (uint8_t)(((cur->synth.lvl >> (2u * k)) & 3u) << (2u * used));
            s.synth.rat |= (uint8_t)(((cur->synth.rat >> (2u * k)) & 3u) << (2u * used));
            used++;
        }
        s.synth.flags = cur->synth.flags & FLAGS_MASK;
        s.synth.vel = cur->synth.vel;
    } else {
        s.synth.vel = DEFAULT_VEL;
    }
    for (unsigned p = 0; p < PITCHES && used < NOTE_SLOTS; p++) {
        if (set->sounding[p] && !has_pitch(list, used, (uint8_t)p)) list[used++] = (uint8_t)p;
    }
    s.synth.n = (uint8_t)used;
    for (unsigned k = 0; k < used; k++) s.synth.note[k] = list[k];
    return s;
}

/* 形状相同（时间相同；NOTE 步音集合相同，其余 n == 0）⇒ 保留旧步原字节。 */
static bool same_shape(const sloop_ui_step_t *cur, const sloop_ui_step_t *want)
{
    if (cur->synth.time != want->synth.time || cur->synth.n != want->synth.n) return false;
    unsigned n = want->synth.n < NOTE_SLOTS ? want->synth.n : NOTE_SLOTS;
    if (want->synth.time == TIME_NOTE) {
        for (unsigned k = 0; k < n; k++) {
            if (!has_pitch(want->synth.note, n, cur->synth.note[k])) return false;
            if (!has_pitch(cur->synth.note, n, want->synth.note[k])) return false;
        }
    }
    return true;
}

void seq_notes_decode(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len, seq_notes_t *out)
{
    if (len > SLOOP_UI_NSTEP) len = SLOOP_UI_NSTEP;
    out->count = 0;
    for (uint8_t i = 0; i < len; i++) {
        const sloop_ui_step_t *s = &steps[i];
        if (!is_note(s)) continue;
        uint8_t dur = 1;
        while (i + dur < len && steps[i + dur].synth.time == TIME_TIE) dur++;
        unsigned n = s->synth.n < NOTE_SLOTS ? s->synth.n : NOTE_SLOTS;
        for (unsigned k = 0; k < n && out->count < SEQ_NOTE_MAX; k++) {
            if (has_pitch(s->synth.note, k, s->synth.note[k])) continue;
            out->n[out->count++] = (seq_note_t){i, dur, s->synth.note[k]};
        }
    }
}

int seq_notes_encode(const sloop_ui_step_t old[SLOOP_UI_NSTEP], uint8_t len, const seq_notes_t *ns,
                     sloop_ui_step_t out[SLOOP_UI_NSTEP], uint64_t *changed)
{
    seq_notes_t decoded;
    uint8_t new_dur[SLOOP_UI_NSTEP], old_dur[SLOOP_UI_NSTEP];
    step_set_t cur, prev, old_set;
    bool prev_rest = false; /* 上一步刚被写成与旧步不同的休止空步 */
    int nchanged = 0;

    if (len > SLOOP_UI_NSTEP) len = SLOOP_UI_NSTEP;
    seq_notes_decode(old, len, &decoded);
    note_durations(ns, len, new_dur);
    note_durations(&decoded, len, old_dur);

    for (uint8_t i = 0; i < len; i++) {
        step_set(ns, len, i, new_dur, &cur);
        if (cur.count > NOTE_SLOTS) return SEQ_NOTES_ERR_MAX4;
    }

    memset(&prev, 0, sizeof prev);
    *changed = 0;
    for (uint8_t i = 0; i < len; i++) {
        sloop_ui_step_t want = old[i];
        step_set(ns, len, i, new_dur, &cur);
        step_set(&decoded, len, i, old_dur, &old_set);
        /* 新起音之后的孤 TIE（解码不出音、新旧集合都为空）在设备上会延长新音 ⇒ 优先于「复制旧步」写成休止 */
        bool orphan_tie = old[i].synth.time == TIME_TIE && cur.count == 0 && i > 0 && (prev.count > 0 || prev_rest);
        if (orphan_tie || !same_sounding(&cur, &old_set) || !same_starting(&cur, &old_set)) {
            if (cur.count == 0) {
                want = blank_step(TIME_REST);
            } else if (!cur.has_start && i > 0 && same_sounding(&cur, &prev)) {
                want = blank_step(TIME_TIE);
            } else {
                want = make_note_step(&old[i], &cur);
            }
        }
        if (same_shape(&old[i], &want)) {
            out[i] = old[i];
            prev_rest = false;
        } else {
            out[i] = want;
            *changed |= 1ull << i;
            nchanged++;
            prev_rest = want.synth.time == TIME_REST;
        }
        prev = cur;
    }
    if (len < SLOOP_UI_NSTEP) memcpy(&out[len], &old[len], (SLOOP_UI_NSTEP - len) * sizeof *out);
    return nchanged;
}

int seq_notes_find(const seq_notes_t *ns, uint8_t step, uint8_t pitch)
{
    for (unsigned i = 0; i < ns->count; i++) {
        const seq_note_t *n = &ns->n[i];
        if (n->pitch == pitch && step >= n->start && step < n->start + n->len) return (int)i;
    }
    return -1;
}

bool seq_notes_toggle(seq_notes_t *ns, uint8_t start, uint8_t pitch, uint8_t len, uint8_t plen)
{
    int hit = seq_notes_find(ns, start, pitch);
    if (hit >= 0) {
        memmove(&ns->n[hit], &ns->n[hit + 1], (ns->count - (unsigned)hit - 1u) * sizeof ns->n[0]);
        ns->count--;
        return true;
    }
    if (start >= plen || len == 0 || ns->count >= SEQ_NOTE_MAX) return false;
    ns->n[ns->count++] = (seq_note_t){start, len < plen - start ? len : (uint8_t)(plen - start), pitch};
    return true;
}

bool seq_notes_set_length(seq_notes_t *ns, uint8_t step, uint8_t len, uint8_t plen)
{
    if (len == 0) len = 1;
    for (unsigned i = 0; i < ns->count; i++) {
        seq_note_t *n = &ns->n[i];
        if (step < n->start || step >= n->start + n->len) continue;
        n->len = len < plen - n->start ? len : (uint8_t)(plen - n->start);
    }
    return true;
}

static bool selected(const seq_notes_t *ns, unsigned i, const uint16_t *keys, uint16_t nkeys)
{
    if (nkeys == 0) return true;
    uint16_t key = SEQ_NOTE_KEY(ns->n[i].pitch, ns->n[i].start);
    for (uint16_t k = 0; k < nkeys; k++) {
        if (keys[k] == key) return true;
    }
    return false;
}

bool seq_notes_place(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t dstep, int8_t dpitch, bool copy,
                     uint8_t plen)
{
    int min_s = 256, max_e = 0, min_p = 256, max_p = -1, ds = dstep, dp = dpitch;
    unsigned count = ns->count, nsel = 0;

    for (unsigned i = 0; i < count; i++) {
        const seq_note_t *n = &ns->n[i];
        if (!selected(ns, i, keys, nkeys)) continue;
        if (n->start < min_s) min_s = n->start;
        if (n->start + n->len > max_e) max_e = n->start + n->len;
        if (n->pitch < min_p) min_p = n->pitch;
        if (n->pitch > max_p) max_p = n->pitch;
        nsel++;
    }
    if (nsel == 0) return true;
    if (ds < -min_s) ds = -min_s;
    if (ds > plen - max_e) ds = plen - max_e;
    if (dp < -min_p) dp = -min_p;
    if (dp > 127 - max_p) dp = 127 - max_p;
    if (copy && count + nsel > SEQ_NOTE_MAX) return false;

    for (unsigned i = 0; i < count; i++) {
        seq_note_t moved = ns->n[i];
        if (!selected(ns, i, keys, nkeys)) continue;
        moved.start = (uint8_t)(moved.start + ds);
        moved.pitch = (uint8_t)(moved.pitch + dp);
        if (copy) {
            ns->n[ns->count++] = moved;
        } else {
            ns->n[i] = moved;
        }
    }
    return true;
}

bool seq_notes_delete(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys)
{
    unsigned kept = 0;
    for (unsigned i = 0; i < ns->count; i++) {
        if (!selected(ns, i, keys, nkeys)) ns->n[kept++] = ns->n[i];
    }
    ns->count = (uint16_t)kept;
    return true;
}

bool seq_notes_resize_group(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t delta, uint8_t plen)
{
    int min_len = 256, max_e = 0, d = delta;

    for (unsigned i = 0; i < ns->count; i++) {
        const seq_note_t *n = &ns->n[i];
        if (!selected(ns, i, keys, nkeys)) continue;
        if (n->len < min_len) min_len = n->len;
        if (n->start + n->len > max_e) max_e = n->start + n->len;
    }
    if (d < 1 - min_len) d = 1 - min_len;
    if (d > plen - max_e) d = plen - max_e;
    for (unsigned i = 0; i < ns->count; i++) {
        if (selected(ns, i, keys, nkeys)) ns->n[i].len = (uint8_t)(ns->n[i].len + d);
    }
    return true;
}

bool seq_notes_quantize(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, uint8_t grid, uint8_t plen)
{
    if (grid == 0) return true;
    for (unsigned i = 0; i < ns->count; i++) {
        seq_note_t *n = &ns->n[i];
        if (!selected(ns, i, keys, nkeys)) continue;
        int s = (n->start + grid / 2) / grid * grid;
        if (s > plen - 1) s = plen - 1;
        if (s > plen - n->len) s = plen - n->len;
        if (s < 0) s = 0;
        n->start = (uint8_t)s;
    }
    return true;
}

bool seq_notes_transpose(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t semis, uint8_t plen)
{
    (void)plen;
    for (unsigned i = 0; i < ns->count; i++) {
        seq_note_t *n = &ns->n[i];
        if (!selected(ns, i, keys, nkeys)) continue;
        int p = n->pitch + semis;
        if (p < 0 || p > 127) continue;
        bool blocked = false;
        for (unsigned j = 0; j < ns->count && !blocked; j++) {
            const seq_note_t *o = &ns->n[j];
            if (j == i || selected(ns, j, keys, nkeys) || o->pitch != p) continue;
            blocked = n->start < o->start + o->len && o->start < n->start + n->len;
        }
        if (!blocked) n->pitch = (uint8_t)p;
    }
    return true;
}
