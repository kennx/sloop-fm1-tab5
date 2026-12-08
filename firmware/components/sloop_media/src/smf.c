/*
 * smf.c — Standard MIDI File 读写（5E-5 Task 22）
 *
 * 语义与常量照 third_party/sloop-fm1-go/.../store/PatternStore.kt 的 `object Smf`：
 * format 0 写、format 0/1 读，480 PPQ / 16 分 = 120 tick，鼓走通道 10 与固定 GM
 * 音高表。纯 C，无 I/O / 无动态分配（写侧按步扫描音符，天然得到上游
 * 「tick 升序、同 tick off 先于 on、再按作者顺序」的次序）。
 *
 * 读侧的防御：所有 chunk/事件/VLQ 都先核对剩余长度；坏文件返回 false，绝不越界。
 * 超模型容量按规格截断：>64 步丢弃、钢琴每步前 4 音、鼓每步同一 lane 只留首个命中。
 */
#include "sloop_smf.h"

#include <string.h>

const uint8_t sloop_smf_lane_note[SLOOP_SMF_LANE_COUNT] = {
    36, 35, 38, 39, 42, 46, 44, 37, 40, 43, 48, 49, 51, 70, 63, 56,
};

typedef struct {
    const uint8_t *d;
    size_t n;
    size_t p;
    size_t end; /* 当前 track 的结束位置（不含） */
} rd_t;

static bool rd_u8(rd_t *r, uint8_t *v)
{
    if (r->p >= r->end) return false;
    *v = r->d[r->p++];
    return true;
}

static bool rd_u16(rd_t *r, uint16_t *v)
{
    uint8_t a, b;
    if (!rd_u8(r, &a) || !rd_u8(r, &b)) return false;
    *v = (uint16_t)(((uint16_t)a << 8) | b);
    return true;
}

static bool rd_u32(rd_t *r, uint32_t *v)
{
    uint8_t b[4];
    for (size_t i = 0; i < 4; i++) {
        if (!rd_u8(r, &b[i])) return false;
    }
    *v = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
    return true;
}

static bool rd_vlq(rd_t *r, uint32_t *v)
{
    uint32_t x = 0;
    uint8_t b = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (!rd_u8(r, &b)) return false;
        x = (x << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0) {
            *v = x;
            return true;
        }
    }
    return false; /* 超过 4 字节不是合法 VLQ */
}

static uint8_t lane_for_note(uint8_t note)
{
    uint8_t best = 0;
    int best_diff = 0x7FFF;
    for (uint8_t i = 0; i < SLOOP_SMF_LANE_COUNT; i++) {
        const int diff = (int)sloop_smf_lane_note[i] - (int)note;
        const int abs_diff = diff < 0 ? -diff : diff;
        if (abs_diff < best_diff) {
            best_diff = abs_diff;
            best = i;
        }
    }
    return best;
}

typedef struct {
    sloop_clip_note_t *notes;
    size_t cap;
    size_t count;
    uint8_t kind;
    uint8_t steps; /* 已知上界（≤64）内累计的 per-step 统计 */
    uint8_t per_step[SLOOP_SMF_MAX_STEPS];
    uint32_t drum_seen[SLOOP_SMF_MAX_STEPS]; /* 16 lane 位图 */
    bool overflow;
} clip_builder_t;

/* start/len 是「步」的候选值；超 64 步/模型容量按规格丢弃。 */
static void clip_add(clip_builder_t *b, uint32_t start, uint32_t len, uint8_t pitch, uint8_t vel)
{
    if (start >= SLOOP_SMF_MAX_STEPS) return; /* 超 64 步：截断（上游 kept 过滤） */
    if (b->kind == SLOOP_CLIP_PIANO) {
        if (b->per_step[start] >= SLOOP_SMF_MAX_PIANO_PER_STEP) return;
        b->per_step[start]++;
    } else {
        if ((b->drum_seen[start] & (1u << (pitch & 15u))) != 0) return;
        b->drum_seen[start] |= 1u << (pitch & 15u);
    }
    if (b->count >= b->cap) {
        b->overflow = true;
        return;
    }
    if (len == 0) len = 1;
    if (len > 0xFFu) len = 0xFFu;
    if (start + len > SLOOP_SMF_MAX_STEPS) len = SLOOP_SMF_MAX_STEPS - start;
    if (len == 0) len = 1;

    sloop_clip_note_t *n = &b->notes[b->count++];
    n->start = (uint8_t)start;
    n->len = (uint8_t)len;
    n->pitch = pitch;
    n->vel = vel;
}

/* 解析单个 MTrk（r->p/track end 已设置）。 */
static bool parse_track(rd_t *r, clip_builder_t *b, uint32_t step, uint32_t *end_tick)
{
    bool open_set[128] = {false};
    uint32_t open_tick[128] = {0};
    uint8_t open_vel[128] = {0};
    uint8_t status = 0;
    uint32_t tick = 0;

    while (r->p < r->end) {
        uint32_t delta = 0;
        if (!rd_vlq(r, &delta)) return false;
        if (tick > UINT32_MAX - delta) return false;
        tick += delta;

        uint8_t s = 0;
        if (!rd_u8(r, &s)) return false;
        if (s < 0x80u) {
            /* running status：把字节退回，改用上一个 channel status */
            if (status == 0) return false;
            r->p--;
            s = status;
        } else if (s < 0xF0u) {
            status = s;
        }

        if (s == 0xFFu) {
            uint8_t type = 0;
            uint32_t len = 0;
            if (!rd_u8(r, &type) || !rd_vlq(r, &len)) return false;
            if (r->end - r->p < len) return false;
            if (type == 0x2Fu && tick > *end_tick) *end_tick = tick;
            r->p += len;
            continue;
        }
        if (s == 0xF0u || s == 0xF7u) {
            uint32_t len = 0;
            if (!rd_vlq(r, &len)) return false;
            if (r->end - r->p < len) return false;
            r->p += len;
            continue;
        }

        uint8_t d1 = 0, d2 = 0;
        if (!rd_u8(r, &d1)) return false;
        const uint8_t hi = (uint8_t)(s & 0xF0u);
        if (hi != 0xC0u && hi != 0xD0u) {
            if (!rd_u8(r, &d2)) return false;
        }

        if (hi == 0x90u && d2 > 0) {
            const uint64_t start = ((uint64_t)tick + step / 2u) / step;
            if (b->kind == SLOOP_CLIP_DRUM) {
                clip_add(b, (uint32_t)start, 1, lane_for_note(d1), d2);
            } else if (!open_set[d1]) {
                open_set[d1] = true;
                open_tick[d1] = tick;
                open_vel[d1] = d2;
            }
        } else if (hi == 0x80u || hi == 0x90u) {
            if (b->kind == SLOOP_CLIP_PIANO && open_set[d1]) {
                const uint64_t start = ((uint64_t)open_tick[d1] + step / 2u) / step;
                const uint64_t len = ((uint64_t)tick - open_tick[d1] + step / 2u) / step;
                clip_add(b, (uint32_t)start, (uint32_t)len, d1, open_vel[d1]);
                open_set[d1] = false;
            }
        }
    }

    /* 没等到 note-off 的音：与上游一样记 1 步。 */
    if (b->kind == SLOOP_CLIP_PIANO) {
        for (unsigned note = 0; note < 128; note++) {
            if (!open_set[note]) continue;
            const uint64_t start = ((uint64_t)open_tick[note] + step / 2u) / step;
            clip_add(b, (uint32_t)start, 1, (uint8_t)note, open_vel[note]);
        }
    }
    return true;
}

bool smf_parse(const uint8_t *d, size_t n, uint8_t kind, sloop_clip_t *c,
               sloop_clip_note_t *notes, size_t cap)
{
    if (d == NULL || c == NULL || n < 14) return false;
    if (kind != SLOOP_CLIP_PIANO && kind != SLOOP_CLIP_DRUM) return false;
    if (cap > 0 && notes == NULL) return false;

    rd_t r = {.d = d, .n = n, .p = 0, .end = n};
    uint8_t magic[4];
    for (size_t i = 0; i < 4; i++) {
        if (!rd_u8(&r, &magic[i])) return false;
    }
    if (memcmp(magic, "MThd", 4) != 0) return false;

    uint32_t hlen = 0;
    if (!rd_u32(&r, &hlen)) return false;
    if (hlen < 6 || hlen > n - 8u) return false;

    uint16_t format = 0, ntrk = 0, div = 0;
    if (!rd_u16(&r, &format) || !rd_u16(&r, &ntrk) || !rd_u16(&r, &div)) return false;
    (void)format;
    if ((div & 0x8000u) != 0 || div == 0) return false;

    const uint32_t step = div / 4u > 0 ? div / 4u : 1u;
    r.p = 8u + hlen;
    r.end = n;

    clip_builder_t b;
    memset(&b, 0, sizeof(b));
    b.notes = notes;
    b.cap = cap;
    b.kind = kind;

    uint32_t end_tick = 0;
    for (uint16_t track = 0; track < ntrk; track++) {
        uint32_t len = 0;
        uint8_t id[4];
        for (size_t i = 0; i < 4; i++) {
            if (!rd_u8(&r, &id[i])) return false;
        }
        if (!rd_u32(&r, &len)) return false;
        if (len > n - r.p) return false;
        const size_t track_end = r.p + len;
        if (memcmp(id, "MTrk", 4) == 0) {
            r.end = track_end;
            if (!parse_track(&r, &b, step, &end_tick)) return false;
        }
        r.p = track_end;
        r.end = n;
    }

    if (b.overflow) return false;

    uint32_t steps = (uint32_t)((uint64_t)end_tick + step / 2u) / step;
    for (size_t i = 0; i < b.count; i++) {
        const uint32_t end = (uint32_t)b.notes[i].start + b.notes[i].len;
        if (end > steps) steps = end;
    }
    if (steps < 1) steps = 1;
    if (steps > SLOOP_SMF_MAX_STEPS) steps = SLOOP_SMF_MAX_STEPS;

    /* 理论上 add 已按 64 步过滤；这里再按最终 steps 收紧（EOT 更短时不会发生，
     * 但保持与上游 filter + min(len, steps-start) 同口径）。 */
    size_t kept = 0;
    for (size_t i = 0; i < b.count; i++) {
        sloop_clip_note_t note = b.notes[i];
        if (note.start >= steps) continue;
        if ((uint32_t)note.start + note.len > steps) note.len = (uint8_t)(steps - note.start);
        b.notes[kept++] = note;
    }

    c->kind = kind;
    c->length = (uint8_t)steps;
    c->count = (uint16_t)kept;
    return true;
}

/* ---- 写侧 ---- */

typedef struct {
    uint8_t *out;
    size_t cap;
    size_t n;
    bool ok;
} wr_t;

static void wr_u8(wr_t *w, uint8_t v)
{
    if (!w->ok) return;
    if (w->n >= w->cap) {
        w->ok = false;
        return;
    }
    w->out[w->n++] = v;
}

static void wr_bytes(wr_t *w, const uint8_t *p, size_t n)
{
    if (!w->ok) return;
    if (w->n + n > w->cap) {
        w->ok = false;
        return;
    }
    memcpy(w->out + w->n, p, n);
    w->n += n;
}

static void wr_u16be(wr_t *w, uint16_t v)
{
    wr_u8(w, (uint8_t)(v >> 8));
    wr_u8(w, (uint8_t)v);
}

static void wr_u32be(wr_t *w, uint32_t v)
{
    wr_u8(w, (uint8_t)(v >> 24));
    wr_u8(w, (uint8_t)(v >> 16));
    wr_u8(w, (uint8_t)(v >> 8));
    wr_u8(w, (uint8_t)v);
}

static void wr_vlq(wr_t *w, uint32_t v)
{
    uint8_t tmp[5];
    size_t k = 0;
    tmp[k++] = (uint8_t)(v & 0x7Fu);
    v >>= 7;
    while (v > 0) {
        tmp[k++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    while (k > 0) wr_u8(w, tmp[--k]);
}

static void wr_event(wr_t *w, uint32_t tick, uint32_t *last, uint8_t status, uint8_t d1,
                     uint8_t d2)
{
    wr_vlq(w, tick - *last);
    *last = tick;
    wr_u8(w, status);
    wr_u8(w, d1);
    wr_u8(w, d2);
}

size_t smf_write(const sloop_clip_t *c, const sloop_clip_note_t *notes, const char *title,
                 uint8_t *out, size_t cap)
{
    if (c == NULL || out == NULL) return 0;
    if (c->kind != SLOOP_CLIP_PIANO && c->kind != SLOOP_CLIP_DRUM) return 0;
    if (c->length < 1 || c->length > SLOOP_SMF_MAX_STEPS) return 0;
    if (c->count > SLOOP_SMF_MAX_NOTES) return 0;
    if (c->count > 0 && notes == NULL) return 0;

    for (size_t i = 0; i < c->count; i++) {
        const sloop_clip_note_t *n = &notes[i];
        if (n->len == 0 || n->vel == 0) return 0;
        if (n->start >= c->length) return 0;
        if ((uint32_t)n->start + n->len > c->length) return 0;
        if (c->kind == SLOOP_CLIP_PIANO && n->pitch > 127) return 0;
    }

    wr_t w = {.out = out, .cap = cap, .n = 0, .ok = true};

    /* MThd: format 0, 1 track, 480 PPQ */
    wr_bytes(&w, (const uint8_t *)"MThd", 4);
    wr_u32be(&w, 6);
    wr_u16be(&w, 0);
    wr_u16be(&w, 1);
    wr_u16be(&w, SLOOP_SMF_PPQ);

    wr_bytes(&w, (const uint8_t *)"MTrk", 4);
    const size_t length_pos = w.n;
    wr_u32be(&w, 0); /* 回填 */
    const size_t track_start = w.n;

    /* name meta（标题按 US-ASCII；非 ASCII 写成 '?'，与上游 Charsets.US_ASCII 一致） */
    wr_u8(&w, 0);
    wr_u8(&w, 0xFF);
    wr_u8(&w, 0x03);
    size_t title_len = (title != NULL) ? strlen(title) : 0;
    if (title_len > 127) title_len = 127;
    wr_vlq(&w, (uint32_t)title_len);
    for (size_t i = 0; i < title_len; i++) {
        const uint8_t ch = (uint8_t)title[i];
        wr_u8(&w, ch < 0x80u ? ch : (uint8_t)'?');
    }
    /* tempo 500000 / 4/4 */
    wr_u8(&w, 0);
    wr_u8(&w, 0xFF);
    wr_u8(&w, 0x51);
    wr_u8(&w, 3);
    wr_u8(&w, 0x07);
    wr_u8(&w, 0xA1);
    wr_u8(&w, 0x20);
    wr_u8(&w, 0);
    wr_u8(&w, 0xFF);
    wr_u8(&w, 0x58);
    wr_u8(&w, 4);
    wr_u8(&w, 4);
    wr_u8(&w, 2);
    wr_u8(&w, 24);
    wr_u8(&w, 8);

    const uint8_t ch = (c->kind == SLOOP_CLIP_DRUM) ? 9u : 0u;
    uint32_t last = 0;

    /* 逐 tick 产出：同 tick 先 off（钢琴）→ 再 on（作者顺序）。鼓的 off 落在半拍，
     * 所以每步先 on、再半拍 off；这与上游事件排序（tick, off 降序, 稳定）等价。 */
    for (uint8_t s = 0; s < c->length; s++) {
        const uint32_t on_tick = (uint32_t)s * SLOOP_SMF_STEP_TICKS;
        if (c->kind == SLOOP_CLIP_PIANO) {
            for (size_t i = 0; i < c->count; i++) {
                const sloop_clip_note_t *n = &notes[i];
                if ((uint32_t)n->start + n->len != s) continue;
                wr_event(&w, on_tick, &last, (uint8_t)(0x80u | ch), n->pitch, 0);
            }
            for (size_t i = 0; i < c->count; i++) {
                const sloop_clip_note_t *n = &notes[i];
                if (n->start != s) continue;
                wr_event(&w, on_tick, &last, (uint8_t)(0x90u | ch), n->pitch, n->vel);
            }
        } else {
            for (size_t i = 0; i < c->count; i++) {
                const sloop_clip_note_t *n = &notes[i];
                if (n->start != s) continue;
                const uint8_t pitch = n->pitch < SLOOP_SMF_LANE_COUNT
                                          ? sloop_smf_lane_note[n->pitch]
                                          : sloop_smf_lane_note[0];
                wr_event(&w, on_tick, &last, (uint8_t)(0x90u | ch), pitch, n->vel);
            }
            const uint32_t off_tick = on_tick + SLOOP_SMF_STEP_TICKS / 2u;
            for (size_t i = 0; i < c->count; i++) {
                const sloop_clip_note_t *n = &notes[i];
                if (n->start != s) continue;
                const uint8_t pitch = n->pitch < SLOOP_SMF_LANE_COUNT
                                          ? sloop_smf_lane_note[n->pitch]
                                          : sloop_smf_lane_note[0];
                wr_event(&w, off_tick, &last, (uint8_t)(0x80u | ch), pitch, 0);
            }
        }
    }

    /* End of Track：pattern 末 = length * 120 tick */
    const uint32_t end_tick = (uint32_t)c->length * SLOOP_SMF_STEP_TICKS;
    /* 收在 pattern 末的钢琴音：off 落在 end_tick（上游事件表里同样存在，EOT 的
     * delta 因此为 0）。鼓音的 off 恒在半拍，已在循环内写出。 */
    if (c->kind == SLOOP_CLIP_PIANO) {
        for (size_t i = 0; i < c->count; i++) {
            const sloop_clip_note_t *n = &notes[i];
            if ((uint32_t)n->start + n->len != c->length) continue;
            wr_event(&w, end_tick, &last, (uint8_t)(0x80u | ch), n->pitch, 0);
        }
    }
    wr_vlq(&w, end_tick - last);
    wr_u8(&w, 0xFF);
    wr_u8(&w, 0x2F);
    wr_u8(&w, 0x00);

    if (!w.ok) return 0;
    const uint32_t track_len = (uint32_t)(w.n - track_start);
    out[length_pos] = (uint8_t)(track_len >> 24);
    out[length_pos + 1] = (uint8_t)(track_len >> 16);
    out[length_pos + 2] = (uint8_t)(track_len >> 8);
    out[length_pos + 3] = (uint8_t)track_len;
    return w.n;
}
