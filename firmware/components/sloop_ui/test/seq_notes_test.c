/* 钢琴卷帘音符模型纯函数 host 单测（scripts/seq-notes-test.sh）：seq_notes.c + view.h 的 sloop_ui_step_t。
 *
 * 覆盖（5D-1b Task 1）：
 *  - 解码：NOTE 步的每个音、其后连续 TIE 延长、REST / 下一个 NOTE 截断、只数到 len、和弦、
 *    同一步内重复音高只出一个音；
 *  - 编码：未变步逐字节复制（往返）、加音 = NOTE + TIE 尾、删音清掉 TIE、更晚起音截断旧音（哪怕只有
 *    1 步）、同起点加音并入和弦并保留 vel / flags、任一步 > 4 音拒绝且 out/changed 不动、留下来的音占前槽
 *    （lvl/rat 跟槽）、新起音后的孤 TIE 清成休止、发音集合相同但起音不同 ⇒ 写 NOTE；
 *  - 编辑：toggle 钳到 plen、place 群移钳位 / 复制 / 表满拒绝 / 失配 key 跳过、delete 选择删除、
 *    resize_group 右缘钳位、quantize 取最近格、transpose 越界与同高重叠跳过、set_length 和弦同改。
 *
 * 步 time（0 NOTE / 1 TIE / 2 REST）按 view.h 的约定在测试里独立复刻（tNOTE / tTIE / tREST）；
 * 期望值手算，不从被测函数反推。
 *
 * 5E-5 Task 23 追加 clip ⇄ 轨道步（pattern_model.c）：16 步 clip 平铺到 64、clip 长于 LEN 时撑长、
 * 每步 >4 音取前 4 并计 dropped、鼓力度档与「lvl 不变保留 rat」、空 clip 清轨、钢琴 / 鼓往返。 */
#include <stdio.h>
#include <string.h>

#include "pattern_model.h"
#include "seq_notes.h"

enum { tNOTE = 0, tTIE = 1, tREST = 2 };

static int g_failures;
static int g_passed;
static int g_case_failed;

#define ASSERT(expr)                                                       \
    do {                                                                   \
        if (!(expr)) {                                                     \
            printf("  FAIL %s:%d: %s\n", __func__, __LINE__, #expr);       \
            g_case_failed = 1;                                             \
        }                                                                  \
    } while (0)

static void run(const char *name, void (*fn)(void))
{
    g_case_failed = 0;
    fn();
    if (g_case_failed) {
        printf("FAIL %s\n", name);
        g_failures++;
    } else {
        printf("PASS %s\n", name);
        g_passed++;
    }
}

static sloop_ui_step_t note_step(const uint8_t *pitches, unsigned n, uint8_t flags, uint8_t vel,
                                 uint8_t lvl, uint8_t rat)
{
    sloop_ui_step_t s;
    memset(&s, 0, sizeof s);
    s.synth.n = (uint8_t)n;
    for (unsigned k = 0; k < n; k++) s.synth.note[k] = pitches[k];
    s.synth.time = tNOTE;
    s.synth.flags = flags;
    s.synth.vel = vel;
    s.synth.lvl = lvl;
    s.synth.rat = rat;
    return s;
}

static sloop_ui_step_t blank_step(uint8_t time)
{
    sloop_ui_step_t s;
    memset(&s, 0, sizeof s);
    s.synth.time = time;
    return s;
}

/* out[0..n) 与 old[0..n) 逐字节相同。 */
static int same_steps(const sloop_ui_step_t *out, const sloop_ui_step_t *old, unsigned n)
{
    return memcmp(out, old, n * sizeof *out) == 0;
}

static int step_is(const sloop_ui_step_t *actual, sloop_ui_step_t want)
{
    return memcmp(actual, &want, sizeof want) == 0;
}

static int note_is(const seq_notes_t *ns, unsigned i, unsigned start, unsigned len, unsigned pitch)
{
    return ns->n[i].start == start && ns->n[i].len == len && ns->n[i].pitch == pitch;
}

/* 鼓步：on 位图 + 16 lane 的力度档 / 连击档（测试侧独立打包 2 bit 字段）。 */
static sloop_ui_step_t drum_step(uint16_t on, const uint8_t lvl[16], const uint8_t rat[16])
{
    sloop_ui_step_t s;

    memset(&s, 0, sizeof s);
    s.drum.on = on;
    for (unsigned lane = 0; lane < 16; lane++) {
        if ((on & (1u << lane)) == 0u) continue; /* off 的 lane 不带宽高 / 连击（引擎真值同） */
        s.drum.lvl[lane / 4u] |= (uint8_t)((lvl[lane] & 3u) << (2u * (lane % 4u)));
        s.drum.rat[lane / 4u] |= (uint8_t)((rat[lane] & 3u) << (2u * (lane % 4u)));
    }
    return s;
}

static unsigned drum_lvl(const sloop_ui_step_t *s, unsigned lane)
{
    return (s->drum.lvl[lane / 4u] >> (2u * (lane % 4u))) & 3u;
}

static unsigned drum_rat(const sloop_ui_step_t *s, unsigned lane)
{
    return (s->drum.rat[lane / 4u] >> (2u * (lane % 4u))) & 3u;
}

/* 基本夹具：步 0 NOTE{60}（accent，vel 100）、1 TIE、2 REST、3 NOTE{64,67}（vel 90；67 = GHOST、连击 x3）、
 * 4 NOTE{60}（slide）；其余休止空步。解码 ⇒ (0,2,60) (3,1,64) (3,1,67) (4,1,60)。 */
static void fixture_basic(sloop_ui_step_t steps[SLOOP_UI_NSTEP])
{
    static const uint8_t p0[] = {60};
    static const uint8_t p3[] = {64, 67};
    static const uint8_t p4[] = {60};
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[0] = note_step(p0, 1, 1, 100, 0, 0);
    steps[1] = blank_step(tTIE);
    steps[3] = note_step(p3, 2, 0, 90, 1u << 2, 2u << 2);
    steps[4] = note_step(p4, 1, 2, 80, 0, 0);
}

/* 持续音夹具：步 0 NOTE{60}（accent，vel 100）、1..3 TIE ⇒ 一个 (0,4,60)；其余休止空步。 */
static void fixture_hold(sloop_ui_step_t steps[SLOOP_UI_NSTEP])
{
    static const uint8_t p0[] = {60};
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[0] = note_step(p0, 1, 1, 100, 0, 0);
    for (unsigned i = 1; i < 4; i++) steps[i] = blank_step(tTIE);
}

/* 长夹具（音全在步 16 之后）：步 20 NOTE{60}、40 NOTE{62} + 41 TIE、50 NOTE{64,67}；其余休止空步。 */
static void fixture_long(sloop_ui_step_t steps[SLOOP_UI_NSTEP])
{
    static const uint8_t p20[] = {60};
    static const uint8_t p40[] = {62};
    static const uint8_t p50[] = {64, 67};
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[20] = note_step(p20, 1, 0, 96, 0, 0);
    steps[40] = note_step(p40, 1, 1, 90, 0, 0);
    steps[41] = blank_step(tTIE);
    steps[50] = note_step(p50, 2, 2, 80, 0, 0);
}

/* 四音和弦夹具：步 0 NOTE{60,62,64,67}、1 TIE；其余休止空步。 */
static void fixture_four(sloop_ui_step_t steps[SLOOP_UI_NSTEP])
{
    static const uint8_t p0[] = {60, 62, 64, 67};
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[0] = note_step(p0, 4, 0, 96, 0, 0);
    steps[1] = blank_step(tTIE);
}

/* out / changed 仍是调用前的哨兵（0xAA）。 */
static void assert_sentinel(const sloop_ui_step_t out[SLOOP_UI_NSTEP], uint64_t changed)
{
    const uint8_t *p = (const uint8_t *)out;
    int ok = 1;
    for (unsigned i = 0; i < sizeof(sloop_ui_step_t) * SLOOP_UI_NSTEP; i++) ok &= (p[i] == 0xAA);
    ASSERT(ok);
    ASSERT(changed == 0xAAAAAAAAAAAAAAAAull);
}

static void decode_ties_and_chords(void)
{
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    seq_notes_t ns;

    fixture_basic(steps);
    seq_notes_decode(steps, 16, &ns);
    ASSERT(ns.count == 4);
    ASSERT(note_is(&ns, 0, 0, 2, 60));
    ASSERT(note_is(&ns, 1, 3, 1, 64));
    ASSERT(note_is(&ns, 2, 3, 1, 67));
    ASSERT(note_is(&ns, 3, 4, 1, 60));

    /* TIE 只数到 len：len=1 ⇒ 步 0 的音长 1 */
    seq_notes_decode(steps, 1, &ns);
    ASSERT(ns.count == 1);
    ASSERT(note_is(&ns, 0, 0, 1, 60));

    fixture_hold(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(ns.count == 1);
    ASSERT(note_is(&ns, 0, 0, 4, 60));

    /* 下标 / 查找 */
    ASSERT(seq_notes_find(&ns, 3, 60) == 0);
    ASSERT(seq_notes_find(&ns, 4, 60) == -1);
    ASSERT(seq_notes_find(&ns, 0, 61) == -1);

    /* 同一 NOTE 步内重复音高只出一个音（NoteModel.kt:252-255），toggle 能命中删掉 */
    {
        static const uint8_t pd[] = {60, 60, 62};
        steps[0] = note_step(pd, 3, 0, 96, 0, 0);
        steps[1] = blank_step(tREST);
        seq_notes_decode(steps, 16, &ns);
        ASSERT(ns.count == 2);
        ASSERT(note_is(&ns, 0, 0, 1, 60));
        ASSERT(note_is(&ns, 1, 0, 1, 62));
        ASSERT(seq_notes_toggle(&ns, 0, 60, 1, 16));
        ASSERT(ns.count == 1);
        ASSERT(note_is(&ns, 0, 0, 1, 62));
    }
}

static void roundtrip(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len)
{
    seq_notes_t ns;
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    uint64_t changed = 0xAAAAAAAAAAAAAAAAull;
    seq_notes_decode(steps, len, &ns);
    ASSERT(ns.count > 0);
    ASSERT(seq_notes_encode(steps, len, &ns, out, &changed) == 0);
    ASSERT(changed == 0);
    ASSERT(same_steps(out, steps, SLOOP_UI_NSTEP));
}

static void encode_roundtrip_untouched(void)
{
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    static const uint8_t pa[] = {60, 60, 62};
    static const uint8_t pb[] = {64, 67};

    fixture_basic(steps);
    roundtrip(steps, 16);
    roundtrip(steps, 64);
    fixture_hold(steps);
    roundtrip(steps, 16);
    fixture_long(steps);
    roundtrip(steps, 64);
    fixture_four(steps);
    roundtrip(steps, 64);

    /* 不该被改写的原始步：重复音高的和弦、带 CONT 位 / 动态的 NOTE、带动态的 TIE、REST 后的孤 TIE */
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[0] = note_step(pa, 3, 0x0A, 100, 0x09, 0x07);
    steps[1] = note_step(pb, 2, 0x18, 70, 0x1B, 0x0C);
    steps[2] = blank_step(tTIE);
    steps[3] = note_step(pb, 2, 0, 96, 0, 0);
    steps[4] = note_step(pb, 2, 0, 96, 0x02, 0x08);
    steps[5] = blank_step(tREST);
    steps[6] = blank_step(tTIE);
    steps[63] = note_step(pb, 1, 1, 64, 0, 0);
    roundtrip(steps, 64);
}

static void toggle_add_writes_note_plus_ties(void)
{
    static const uint8_t p72[] = {72};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    fixture_basic(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 10, 72, 3, 64));
    ASSERT(ns.count == 5);
    ASSERT(note_is(&ns, 4, 10, 3, 72));
    ASSERT(seq_notes_encode(steps, 64, &ns, out, &changed) == 3);
    ASSERT(changed == (7ull << 10));
    ASSERT(same_steps(out, steps, 10));
    ASSERT(step_is(&out[10], note_step(p72, 1, 0, 96, 0, 0)));
    ASSERT(step_is(&out[11], blank_step(tTIE)));
    ASSERT(step_is(&out[12], blank_step(tTIE)));
    ASSERT(same_steps(&out[13], &steps[13], SLOOP_UI_NSTEP - 13));
}

static void toggle_remove_clears_ties(void)
{
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    fixture_basic(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 0, 60, 1, 64));
    ASSERT(ns.count == 3);
    ASSERT(note_is(&ns, 0, 3, 1, 64));
    ASSERT(note_is(&ns, 1, 3, 1, 67));
    ASSERT(note_is(&ns, 2, 4, 1, 60));
    ASSERT(seq_notes_encode(steps, 64, &ns, out, &changed) == 2);
    ASSERT(changed == 3);
    ASSERT(step_is(&out[0], blank_step(tREST)));
    ASSERT(step_is(&out[1], blank_step(tREST)));
    ASSERT(same_steps(&out[2], &steps[2], SLOOP_UI_NSTEP - 2));
}

/* 严格截断（Sloop Go normalizeNotes）：起点更晚的新起音——哪怕只有 1 步——把本音截到该起点。 */
static void add_inside_tie_cuts_held_note(void)
{
    static const uint8_t p67[] = {67};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    fixture_hold(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 2, 67, 1, 64));
    ASSERT(seq_notes_encode(steps, 64, &ns, out, &changed) == 2);
    ASSERT(changed == 0x0C);
    ASSERT(same_steps(out, steps, 2));
    ASSERT(step_is(&out[2], note_step(p67, 1, 0, 96, 0, 0)));
    ASSERT(step_is(&out[3], blank_step(tREST)));
    ASSERT(same_steps(&out[4], &steps[4], SLOOP_UI_NSTEP - 4));
    /* 写回后再解码 = (0,2,60) (2,1,67) */
    seq_notes_decode(out, 64, &ns);
    ASSERT(ns.count == 2);
    ASSERT(note_is(&ns, 0, 0, 2, 60));
    ASSERT(note_is(&ns, 1, 2, 1, 67));
}

/* 同一起点的和弦成员互不截断：新音并入和弦、共用其音长；旧 NOTE 步的 vel / flags 保留。 */
static void add_to_chord_step_keeps_vel_flags(void)
{
    static const uint8_t p[] = {60, 67};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    fixture_hold(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 0, 67, 1, 64));
    ASSERT(seq_notes_encode(steps, 64, &ns, out, &changed) == 1);
    ASSERT(changed == 1);
    ASSERT(step_is(&out[0], note_step(p, 2, 1, 100, 0, 0)));
    ASSERT(same_steps(&out[1], &steps[1], SLOOP_UI_NSTEP - 1));
}

/* NoteModel.kt:308-310 的第一优先分支：新起音之后紧邻的孤 TIE（解码不出音、新旧集合都为空）必须写成
 * 休止，否则设备上会把新音悄悄延长。 */
static void orphan_tie_cleared_after_new_note(void)
{
    static const uint8_t p60[] = {60};
    static const uint8_t p64[] = {64};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    /* 旧：0 NOTE{60}、1 TIE、2 REST、3 TIE（孤）；在步 2 加 64 ⇒ 位 2 NOTE、位 3 休止 */
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[0] = note_step(p60, 1, 0, 96, 0, 0);
    steps[1] = blank_step(tTIE);
    steps[3] = blank_step(tTIE);
    seq_notes_decode(steps, 16, &ns);
    ASSERT(seq_notes_toggle(&ns, 2, 64, 1, 16));
    ASSERT(seq_notes_encode(steps, 16, &ns, out, &changed) == 2);
    ASSERT(changed == 0x0C);
    ASSERT(same_steps(out, steps, 2));
    ASSERT(step_is(&out[2], note_step(p64, 1, 0, 96, 0, 0)));
    ASSERT(step_is(&out[3], blank_step(tREST)));
    ASSERT(same_steps(&out[4], &steps[4], SLOOP_UI_NSTEP - 4));
    /* 写回后再解码：新音仍长 1 */
    seq_notes_decode(out, 16, &ns);
    ASSERT(ns.count == 2);
    ASSERT(note_is(&ns, 1, 2, 1, 64));

    /* 孤 TIE 连成一串（位 3、4）：刚写成休止的步之后的孤 TIE 同样清成休止 */
    memset(out, 0, sizeof out);
    changed = 0;
    steps[4] = blank_step(tTIE);
    seq_notes_decode(steps, 16, &ns);
    ASSERT(seq_notes_toggle(&ns, 2, 64, 1, 16));
    ASSERT(seq_notes_encode(steps, 16, &ns, out, &changed) == 3);
    ASSERT(changed == 0x1C);
    ASSERT(step_is(&out[3], blank_step(tREST)) && step_is(&out[4], blank_step(tREST)));
}

/* 发音集合与旧步相同、但「新起音」不同 ⇒ 不能复制旧步。 */
static void same_pitches_new_attack_writes_note(void)
{
    static const uint8_t p60[] = {60};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    /* 旧 (0,4,60)：删掉后在步 2 重新加 (2,2,60) ⇒ 步 0–1 休止；步 2 集合同旧但现在是新起音 ⇒
     * NOTE{60}（旧步是 TIE ⇒ vel 96）；步 3 仍是 TIE */
    fixture_hold(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 0, 60, 1, 64));
    ASSERT(seq_notes_toggle(&ns, 2, 60, 2, 64));
    ASSERT(seq_notes_encode(steps, 64, &ns, out, &changed) == 3);
    ASSERT(changed == 7);
    ASSERT(step_is(&out[0], blank_step(tREST)) && step_is(&out[1], blank_step(tREST)));
    ASSERT(step_is(&out[2], note_step(p60, 1, 0, 96, 0, 0)));
    ASSERT(same_steps(&out[3], &steps[3], SLOOP_UI_NSTEP - 3));
    /* 写回后再解码 = (2,2,60) */
    seq_notes_decode(out, 64, &ns);
    ASSERT(ns.count == 1);
    ASSERT(note_is(&ns, 0, 2, 2, 60));

    /* 反向：旧是两次起音 (0,1,60) (2,1,60)，模型并成一个 (0,4,60) ⇒ 步 2 由 NOTE 变 TIE */
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[0] = note_step(p60, 1, 0, 100, 0, 0);
    steps[2] = note_step(p60, 1, 0, 90, 0, 0);
    ns = (seq_notes_t){.n = {{0, 4, 60}}, .count = 1};
    changed = 0;
    ASSERT(seq_notes_encode(steps, 16, &ns, out, &changed) == 3);
    ASSERT(changed == 0x0E);
    ASSERT(same_steps(&out[0], &steps[0], 1));
    ASSERT(step_is(&out[1], blank_step(tTIE)));
    ASSERT(step_is(&out[2], blank_step(tTIE)));
    ASSERT(step_is(&out[3], blank_step(tTIE)));
}

static void next_attack_cuts(void)
{
    static const uint8_t p64[] = {64};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    fixture_hold(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 2, 64, 4, 16));
    /* 位 3 本就是空 TIE、集合同上一步 ⇒ 原样保留；位 4 / 5 由休止变 TIE */
    ASSERT(seq_notes_encode(steps, 16, &ns, out, &changed) == 3);
    ASSERT(changed == 0x34);
    ASSERT(same_steps(out, steps, 2));
    ASSERT(step_is(&out[2], note_step(p64, 1, 0, 96, 0, 0)));
    ASSERT(same_steps(&out[3], &steps[3], 1));
    ASSERT(out[3].synth.time == tTIE);
    ASSERT(step_is(&out[4], blank_step(tTIE)) && step_is(&out[5], blank_step(tTIE)));
    ASSERT(same_steps(&out[6], &steps[6], SLOOP_UI_NSTEP - 6));
}

static void fifth_note_rejected(void)
{
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed;

    fixture_four(steps);
    memset(out, 0xAA, sizeof out);
    changed = 0xAAAAAAAAAAAAAAAAull;
    seq_notes_decode(steps, 16, &ns);
    ASSERT(ns.count == 4);
    ASSERT(seq_notes_toggle(&ns, 0, 72, 1, 16));
    ASSERT(ns.count == 5);
    ASSERT(seq_notes_encode(steps, 16, &ns, out, &changed) == SEQ_NOTES_ERR_MAX4);
    assert_sentinel(out, changed);
    /* 严格截断下，一步上的发音只可能来自最近一次起音 ⇒ 5 音只可能出现在起音步，没有「TIE 尾上叠成 5 音」 */
}

static void len_clamp(void)
{
    static const uint8_t p72[] = {72};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    fixture_long(steps);
    seq_notes_decode(steps, 16, &ns);
    ASSERT(ns.count == 0);
    ASSERT(seq_notes_toggle(&ns, 15, 72, 3, 16));
    ASSERT(note_is(&ns, 0, 15, 1, 72));
    ASSERT(seq_notes_encode(steps, 16, &ns, out, &changed) == 1);
    ASSERT(changed == (1ull << 15));
    ASSERT(same_steps(out, steps, 15));
    ASSERT(step_is(&out[15], note_step(p72, 1, 0, 96, 0, 0)));
    ASSERT(same_steps(&out[16], &steps[16], SLOOP_UI_NSTEP - 16));

    /* len 超过 64 按 64 处理 */
    seq_notes_decode(steps, 64, &ns);
    ASSERT(ns.count == 4);
    ASSERT(seq_notes_toggle(&ns, 60, 74, 1, 64));
    ASSERT(seq_notes_encode(steps, 200, &ns, out, &changed) == 1);
    ASSERT(changed == (1ull << 60));
}

static void place_clamps_group(void)
{
    seq_notes_t ns = {.n = {{0, 2, 60}, {4, 1, 64}}, .count = 2};
    const uint16_t keys[] = {SEQ_NOTE_KEY(60, 0), SEQ_NOTE_KEY(64, 4)};

    /* dstep 钳到 16 − 5 = 11，dpitch 钳到 127 − 64 = 63 */
    ASSERT(seq_notes_place(&ns, keys, 2, 14, 70, false, 16));
    ASSERT(ns.count == 2);
    ASSERT(note_is(&ns, 0, 11, 2, 123));
    ASSERT(note_is(&ns, 1, 15, 1, 127));

    /* 反向：dstep 钳到 −0 = 0，dpitch 钳到 −60 */
    ns = (seq_notes_t){.n = {{0, 2, 60}, {4, 1, 64}}, .count = 2};
    ASSERT(seq_notes_place(&ns, keys, 2, -5, -70, false, 16));
    ASSERT(note_is(&ns, 0, 0, 2, 0));
    ASSERT(note_is(&ns, 1, 4, 1, 4));

    /* copy：原音不动，副本追加 */
    ns = (seq_notes_t){.n = {{0, 2, 60}, {4, 1, 64}}, .count = 2};
    ASSERT(seq_notes_place(&ns, keys, 2, 14, 70, true, 16));
    ASSERT(ns.count == 4);
    ASSERT(note_is(&ns, 0, 0, 2, 60));
    ASSERT(note_is(&ns, 1, 4, 1, 64));
    ASSERT(note_is(&ns, 2, 11, 2, 123));
    ASSERT(note_is(&ns, 3, 15, 1, 127));

    /* copy 放不下 ⇒ false 且不动 */
    memset(&ns, 0, sizeof ns);
    ns.n[0] = (seq_note_t){0, 2, 60};
    ns.n[1] = (seq_note_t){4, 1, 64};
    ns.n[2] = (seq_note_t){9, 1, 62};
    ns.count = SEQ_NOTE_MAX - 1;
    ASSERT(!seq_notes_place(&ns, keys, 2, 14, 70, true, 16));
    ASSERT(ns.count == SEQ_NOTE_MAX - 1);
    ASSERT(note_is(&ns, 0, 0, 2, 60));
    ASSERT(note_is(&ns, 1, 4, 1, 64));
    ASSERT(note_is(&ns, 2, 9, 1, 62));
}

static void place_skips_stale_keys(void)
{
    seq_notes_t ns = {.n = {{0, 2, 60}, {4, 1, 64}}, .count = 2};
    const uint16_t keys[] = {SEQ_NOTE_KEY(60, 0), SEQ_NOTE_KEY(99, 10)};

    ASSERT(seq_notes_place(&ns, keys, 2, 3, 2, false, 16));
    ASSERT(ns.count == 2);
    ASSERT(note_is(&ns, 0, 3, 2, 62));
    ASSERT(note_is(&ns, 1, 4, 1, 64));
}

static void quantize_nearest(void)
{
    seq_notes_t ns = {.n = {{3, 1, 60}, {6, 1, 62}, {9, 1, 64}, {14, 1, 66}}, .count = 4};
    const uint16_t keys[] = {SEQ_NOTE_KEY(62, 6)};

    /* (3+2)/4*4 = 4、(6+2)/4*4 = 8、(9+2)/4*4 = 8；(14+2)/4*4 = 16 钳回 16 − 1 = 15 */
    ASSERT(seq_notes_quantize(&ns, NULL, 0, 4, 16));
    ASSERT(note_is(&ns, 0, 4, 1, 60));
    ASSERT(note_is(&ns, 1, 8, 1, 62));
    ASSERT(note_is(&ns, 2, 8, 1, 64));
    ASSERT(note_is(&ns, 3, 15, 1, 66));

    /* grid = 0 ⇒ 不动 */
    ASSERT(seq_notes_quantize(&ns, NULL, 0, 0, 16));
    ASSERT(note_is(&ns, 0, 4, 1, 60));
    ASSERT(note_is(&ns, 1, 8, 1, 62));

    /* 只动选中的 */
    ns = (seq_notes_t){.n = {{3, 1, 60}, {6, 1, 62}, {9, 1, 64}}, .count = 3};
    ASSERT(seq_notes_quantize(&ns, keys, 1, 4, 16));
    ASSERT(note_is(&ns, 0, 3, 1, 60));
    ASSERT(note_is(&ns, 1, 8, 1, 62));
    ASSERT(note_is(&ns, 2, 9, 1, 64));

    /* 越界音（start + len > plen，违反调用约定）只影响自己：起点钳进 [0, plen − 1]，不回绕 */
    ns = (seq_notes_t){.n = {{3, 1, 60}, {20, 20, 62}}, .count = 2};
    ASSERT(seq_notes_quantize(&ns, NULL, 0, 4, 16));
    ASSERT(note_is(&ns, 0, 4, 1, 60));
    ASSERT(note_is(&ns, 1, 0, 20, 62));
}

static void transpose_clamps_and_skips_overlap(void)
{
    seq_notes_t ns = {.n = {{0, 4, 120}, {0, 3, 48}, {2, 1, 60}}, .count = 3};
    const uint16_t k120[] = {SEQ_NOTE_KEY(120, 0)};
    const uint16_t k48[] = {SEQ_NOTE_KEY(48, 0)};

    /* 120 + 12 出 0..127 ⇒ 跳过 */
    ASSERT(seq_notes_transpose(&ns, k120, 1, 12, 16));
    ASSERT(note_is(&ns, 0, 0, 4, 120));

    /* 48 + 12 = 60 与不动的 (2,1,60) 同高重叠 ⇒ 跳过 */
    ASSERT(seq_notes_transpose(&ns, k48, 1, 12, 16));
    ASSERT(note_is(&ns, 1, 0, 3, 48));
    ASSERT(note_is(&ns, 2, 2, 1, 60));

    /* 不重叠 ⇒ 移 */
    ASSERT(seq_notes_transpose(&ns, k48, 1, 7, 16));
    ASSERT(note_is(&ns, 1, 0, 3, 55));
    ASSERT(note_is(&ns, 0, 0, 4, 120));
}

static void set_length_chord(void)
{
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    seq_notes_t ns;

    fixture_basic(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_set_length(&ns, 3, 4, 16));
    ASSERT(note_is(&ns, 1, 3, 4, 64));
    ASSERT(note_is(&ns, 2, 3, 4, 67));
    ASSERT(note_is(&ns, 0, 0, 2, 60));
    ASSERT(note_is(&ns, 3, 4, 1, 60));
    /* 钳到 16 − 3 = 13 */
    ASSERT(seq_notes_set_length(&ns, 3, 20, 16));
    ASSERT(note_is(&ns, 1, 3, 13, 64));
    ASSERT(note_is(&ns, 2, 3, 13, 67));

    /* 在 TIE 步上：起点不变 */
    fixture_hold(steps);
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_set_length(&ns, 2, 6, 16));
    ASSERT(note_is(&ns, 0, 0, 6, 60));
}

static void encode_slots_keep_dynamics(void)
{
    static const uint8_t p3[] = {60, 64, 62};
    static const uint8_t p60_64[] = {60, 64};
    static const uint8_t p64[] = {64};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t out[SLOOP_UI_NSTEP];
    seq_notes_t ns;
    uint64_t changed = 0;

    /* 步 0 NOTE{60,64}：slot0 GHOST / x4，slot1 SOFT / x2；1..2 TIE */
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i] = blank_step(tREST);
    steps[0] = note_step(p60_64, 2, 0x1A, 110, 0x09, 0x07);
    steps[1] = blank_step(tTIE);
    steps[2] = blank_step(tTIE);

    /* 加 62：留下的 60、64 占前两槽（动态随槽），新音按音高追加在末槽、lvl/rat = 0 */
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 0, 62, 3, 64));
    ASSERT(seq_notes_encode(steps, 64, &ns, out, &changed) == 1);
    ASSERT(changed == 1);
    ASSERT(step_is(&out[0], note_step(p3, 3, 0x02, 110, 0x09, 0x07)));
    ASSERT(same_steps(&out[1], &steps[1], SLOOP_UI_NSTEP - 1));

    /* 删 60：留下的 64 从 slot1 挪到 slot0，带上自己的 lvl/rat（新槽位 0）；vel、flags(bit0..1) 保留 */
    memset(out, 0, sizeof out);
    changed = 0;
    seq_notes_decode(steps, 64, &ns);
    ASSERT(seq_notes_toggle(&ns, 1, 60, 1, 64));
    ASSERT(seq_notes_encode(steps, 64, &ns, out, &changed) == 1);
    ASSERT(changed == 1);
    ASSERT(step_is(&out[0], note_step(p64, 1, 0x02, 110, 0x02, 0x01)));
    ASSERT(same_steps(&out[1], &steps[1], SLOOP_UI_NSTEP - 1));
}

static void delete_selected(void)
{
    seq_notes_t ns = {.n = {{0, 2, 60}, {3, 1, 64}, {4, 1, 67}}, .count = 3};
    const uint16_t keys[] = {SEQ_NOTE_KEY(64, 3), SEQ_NOTE_KEY(99, 9)};

    /* 失配 key 跳过；其余保序 */
    ASSERT(seq_notes_delete(&ns, keys, 2));
    ASSERT(ns.count == 2);
    ASSERT(note_is(&ns, 0, 0, 2, 60));
    ASSERT(note_is(&ns, 1, 4, 1, 67));

    /* nkeys = 0 ⇒ 全部 */
    ASSERT(seq_notes_delete(&ns, NULL, 0));
    ASSERT(ns.count == 0);
}

static void resize_group_right_edge(void)
{
    seq_notes_t ns = {.n = {{0, 2, 60}, {4, 4, 64}}, .count = 2};
    const uint16_t keys[] = {SEQ_NOTE_KEY(60, 0), SEQ_NOTE_KEY(64, 4)};
    const uint16_t k64[] = {SEQ_NOTE_KEY(64, 4)};

    /* +5：最短 2 ⇒ 下限 −1，最右端 8 ⇒ 上限 16 − 8 = 8 */
    ASSERT(seq_notes_resize_group(&ns, keys, 2, 5, 16));
    ASSERT(note_is(&ns, 0, 0, 7, 60));
    ASSERT(note_is(&ns, 1, 4, 9, 64));

    /* +20 钳到 16 − 8 = 8 */
    ns = (seq_notes_t){.n = {{0, 2, 60}, {4, 4, 64}}, .count = 2};
    ASSERT(seq_notes_resize_group(&ns, keys, 2, 20, 16));
    ASSERT(note_is(&ns, 0, 0, 10, 60));
    ASSERT(note_is(&ns, 1, 4, 12, 64));

    /* −3 钳到 1 − 2 = −1（最短的音不短于 1） */
    ns = (seq_notes_t){.n = {{0, 2, 60}, {4, 4, 64}}, .count = 2};
    ASSERT(seq_notes_resize_group(&ns, keys, 2, -3, 16));
    ASSERT(note_is(&ns, 0, 0, 1, 60));
    ASSERT(note_is(&ns, 1, 4, 3, 64));

    /* 只选 64 */
    ns = (seq_notes_t){.n = {{0, 2, 60}, {4, 4, 64}}, .count = 2};
    ASSERT(seq_notes_resize_group(&ns, k64, 1, -3, 16));
    ASSERT(note_is(&ns, 0, 0, 2, 60));
    ASSERT(note_is(&ns, 1, 4, 1, 64));
}

/* ---- clip ⇄ 轨道步（5E-5 Task 23）-------------------------------------------------------------- */

/* 16 步 clip 平铺到 64：base += 16，整轨替换（旧内容被清成休止）。 */
static void clip_tiles_to_len(void)
{
    static const sloop_clip_note_t notes[] = {
        {.start = 0, .len = 1, .pitch = 60, .vel = 100},
        {.start = 4, .len = 2, .pitch = 64, .vel = 100},
        {.start = 8, .len = 1, .pitch = 67, .vel = 100},
        {.start = 12, .len = 1, .pitch = 72, .vel = 100},
    };
    static const uint8_t p60[] = {60};
    static const uint8_t p64[] = {64};
    static const uint8_t p67[] = {67};
    static const uint8_t p72[] = {72};
    const sloop_clip_t c = {.kind = SLOOP_CLIP_PIANO, .length = 16, .count = 4};
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    uint8_t len = 0;
    uint16_t dropped = 1;

    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) {
        out[i].idx = 0xEE;
        out[i].step = note_step(p60, 1, 1, 33, 0x0F, 0x0F); /* 垃圾内容：证明整轨先清 */
    }
    ASSERT(seq_clip_to_track(&c, notes, 64, out, &len, &dropped) == 64);
    ASSERT(len == 64);
    ASSERT(dropped == 0);
    for (unsigned base = 0; base < 64; base += 16) {
        ASSERT(out[base + 0].idx == base + 0);
        ASSERT(step_is(&out[base + 0].step, note_step(p60, 1, 0, 96, 0, 0)));
        ASSERT(step_is(&out[base + 1].step, blank_step(tREST)));
        ASSERT(step_is(&out[base + 4].step, note_step(p64, 1, 0, 96, 0, 0)));
        ASSERT(out[base + 5].step.synth.time == tTIE);
        ASSERT(step_is(&out[base + 8].step, note_step(p67, 1, 0, 96, 0, 0)));
        ASSERT(step_is(&out[base + 12].step, note_step(p72, 1, 0, 96, 0, 0)));
        ASSERT(step_is(&out[base + 13].step, blank_step(tREST)));
    }
}

/* clip 长于轨 LEN：LEN 撑到 clip.length（不缩），两个 base 的那一半也要写出来。 */
static void clip_grows_len(void)
{
    static const sloop_clip_note_t notes[] = {
        {.start = 0, .len = 1, .pitch = 60, .vel = 100},
        {.start = 24, .len = 1, .pitch = 72, .vel = 100},
    };
    static const uint8_t p60[] = {60};
    static const uint8_t p72[] = {72};
    const sloop_clip_t c = {.kind = SLOOP_CLIP_PIANO, .length = 32, .count = 2};
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    uint8_t len = 0;
    uint16_t dropped = 9;

    ASSERT(seq_clip_to_track(&c, notes, 16, out, &len, &dropped) == 32);
    ASSERT(len == 32);
    ASSERT(dropped == 0);
    ASSERT(step_is(&out[0].step, note_step(p60, 1, 0, 96, 0, 0)));
    ASSERT(step_is(&out[16].step, blank_step(tREST)));
    ASSERT(step_is(&out[24].step, note_step(p72, 1, 0, 96, 0, 0)));
    ASSERT(step_is(&out[31].step, blank_step(tREST)));

    /* track_len = 0 ⇒ 视作 clip.length */
    ASSERT(seq_clip_to_track(&c, notes, 0, out, &len, &dropped) == 32);
    ASSERT(len == 32);
}

/* 每步 > 4 音：取前 4（按 clip note 顺序），多出的计入 dropped；编回时音高升序。 */
static void clip_per_step_limit(void)
{
    static const sloop_clip_note_t notes[] = {
        {.start = 0, .len = 1, .pitch = 67, .vel = 100},
        {.start = 0, .len = 1, .pitch = 64, .vel = 100},
        {.start = 0, .len = 1, .pitch = 60, .vel = 100},
        {.start = 0, .len = 1, .pitch = 62, .vel = 100},
        {.start = 0, .len = 1, .pitch = 65, .vel = 100}, /* 第 5 个：丢 */
    };
    static const uint8_t kept[] = {60, 62, 64, 67};
    const sloop_clip_t c = {.kind = SLOOP_CLIP_PIANO, .length = 1, .count = 5};
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    uint8_t len = 0;
    uint16_t dropped = 0;

    ASSERT(seq_clip_to_track(&c, notes, 1, out, &len, &dropped) == 1);
    ASSERT(len == 1);
    ASSERT(dropped == 1);
    ASSERT(step_is(&out[0].step, note_step(kept, 4, 0, 96, 0, 0)));
}

/* 鼓 clip：lane / 力度档；lvl 不变的 lane 保留旧 rat，lvl 变了或新开 lane 归零；off 的 lane 清掉。 */
static void drum_clip_keeps_rat_when_lvl_same(void)
{
    static const sloop_clip_note_t notes[] = {
        {.start = 0, .len = 1, .pitch = 0, .vel = 70},  /* lvl 2 = 旧值 ⇒ 保留 rat */
        {.start = 0, .len = 1, .pitch = 1, .vel = 45},  /* lvl 1 ≠ 旧 3 ⇒ rat 0 */
        {.start = 0, .len = 1, .pitch = 2, .vel = 127}, /* lvl 3，新开 ⇒ rat 0 */
    };
    const sloop_clip_t c = {.kind = SLOOP_CLIP_DRUM, .length = 1, .count = 3};
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    uint8_t lvl[16] = {0}, rat[16] = {0};
    uint8_t len = 0;
    uint16_t dropped = 7;

    memset(out, 0, sizeof out);
    lvl[0] = 2;
    rat[0] = 3;
    lvl[1] = 3;
    rat[1] = 1;
    lvl[5] = 2; /* clip 不含 lane 5 ⇒ 整步替换后应关掉 */
    rat[5] = 2;
    out[0].step = drum_step(0x0023u /* lane 0,1,5 */, lvl, rat);

    ASSERT(seq_clip_to_track(&c, notes, 2, out, &len, &dropped) == 2);
    ASSERT(len == 2);
    ASSERT(dropped == 0);
    ASSERT(out[0].idx == 0 && out[1].idx == 1);
    ASSERT(out[0].step.drum.on == 0x0007u);
    ASSERT(drum_lvl(&out[0].step, 0) == 2 && drum_rat(&out[0].step, 0) == 3);
    ASSERT(drum_lvl(&out[0].step, 1) == 1 && drum_rat(&out[0].step, 1) == 0);
    ASSERT(drum_lvl(&out[0].step, 2) == 3 && drum_rat(&out[0].step, 2) == 0);
    ASSERT(drum_lvl(&out[0].step, 5) == 0 && drum_rat(&out[0].step, 5) == 0);
    /* 平铺出的第二拍旧步全零 ⇒ 同 lvl 也不保留 rat */
    ASSERT(out[1].step.drum.on == 0x0007u);
    ASSERT(drum_lvl(&out[1].step, 0) == 2 && drum_rat(&out[1].step, 0) == 0);
}

/* 空 clip（有长度、无音）：整轨清成休止，LEN 仍撑到 max(轨 LEN, clip.length)。 */
static void empty_clip_clears_track(void)
{
    static const uint8_t p60[] = {60};
    const sloop_clip_t c = {.kind = SLOOP_CLIP_PIANO, .length = 16, .count = 0};
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    uint8_t len = 0;
    uint16_t dropped = 9;

    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) out[i].step = note_step(p60, 1, 1, 33, 0x0F, 0x0F);
    ASSERT(seq_clip_to_track(&c, NULL, 8, out, &len, &dropped) == 16);
    ASSERT(len == 16);
    ASSERT(dropped == 0);
    for (unsigned i = 0; i < 16; i++) ASSERT(step_is(&out[i].step, blank_step(tREST)));

    ASSERT(seq_clip_to_track(&c, NULL, 64, out, &len, &dropped) == 64);
    ASSERT(len == 64);
}

/* 钢琴往返：encode 出的轨 ⇒ 采集 clip ⇒ 平铺回轨，逐字节相同（默认 vel 96 / 无动态）。 */
static void roundtrip_piano(void)
{
    const seq_notes_t src = {.n = {{0, 6, 60}, {6, 1, 64}, {8, 2, 67}, {12, 4, 72}}, .count = 4};
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t back[SLOOP_UI_NSTEP];
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    sloop_clip_t c;
    sloop_clip_note_t notes[64];
    uint64_t changed = 0;
    uint8_t len = 0;
    uint16_t dropped = 9;

    memset(steps, 0, sizeof steps);
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) steps[i].synth.time = tREST;
    ASSERT(seq_notes_encode(steps, 16, &src, steps, &changed) == 13);
    ASSERT(seq_track_to_clip(steps, 16, SLOOP_CLIP_PIANO, &c, notes, 64) == 4);
    ASSERT(c.kind == SLOOP_CLIP_PIANO && c.length == 16 && c.count == 4);
    ASSERT(notes[0].start == 0 && notes[0].len == 6 && notes[0].pitch == 60 && notes[0].vel == 100);
    ASSERT(notes[1].start == 6 && notes[1].len == 1 && notes[1].pitch == 64);
    ASSERT(notes[3].start == 12 && notes[3].len == 4 && notes[3].pitch == 72);

    ASSERT(seq_clip_to_track(&c, notes, 16, out, &len, &dropped) == 16);
    ASSERT(len == 16 && dropped == 0);
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) back[i] = out[i].step;
    ASSERT(same_steps(back, steps, 16));
    ASSERT(seq_track_to_clip(steps, 16, SLOOP_CLIP_PIANO, &c, notes, 2) == 2);
    ASSERT(c.count == 2);
}

/* 鼓往返：采集丢掉 rat，但平铺回原轨时 lvl 全不变 ⇒ rat 原样保留，逐字节相同。 */
static void roundtrip_drum(void)
{
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    sloop_ui_step_t back[SLOOP_UI_NSTEP];
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    sloop_clip_t c;
    sloop_clip_note_t notes[64];
    uint8_t lvl[16] = {0}, rat[16] = {0};
    uint8_t len = 0;
    uint16_t dropped = 9;

    memset(steps, 0, sizeof steps);
    lvl[0] = 1;
    rat[0] = 2;
    lvl[3] = 3;
    lvl[7] = 2;
    rat[7] = 1;
    lvl[12] = 0;
    rat[12] = 3;
    steps[0] = drum_step(0x0009u /* lane 0,3 */, lvl, rat);
    steps[1] = drum_step(0x0080u /* lane 7 */, lvl, rat);
    steps[2] = drum_step(0x1000u /* lane 12 */, lvl, rat);

    ASSERT(seq_track_to_clip(steps, 16, SLOOP_CLIP_DRUM, &c, notes, 64) == 4);
    ASSERT(c.kind == SLOOP_CLIP_DRUM && c.length == 16 && c.count == 4);
    ASSERT(notes[0].start == 0 && notes[0].pitch == 0 && notes[0].vel == 45);  /* lvl 1 */
    ASSERT(notes[1].start == 0 && notes[1].pitch == 3 && notes[1].vel == 127); /* lvl 3 */
    ASSERT(notes[2].start == 1 && notes[2].pitch == 7 && notes[2].vel == 70);  /* lvl 2 */
    ASSERT(notes[3].start == 2 && notes[3].pitch == 12 && notes[3].vel == 100); /* lvl 0 */

    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) out[i].step = steps[i];
    ASSERT(seq_clip_to_track(&c, notes, 16, out, &len, &dropped) == 16);
    ASSERT(len == 16 && dropped == 0);
    for (unsigned i = 0; i < SLOOP_UI_NSTEP; i++) back[i] = out[i].step;
    ASSERT(same_steps(back, steps, SLOOP_UI_NSTEP));
}

/* 非法参数：返回 0 且不改 len_out / dropped / out。 */
static void api_guards(void)
{
    sloop_clip_note_t note = {.start = 0, .len = 1, .pitch = 60, .vel = 100};
    sloop_clip_t c = {.kind = SLOOP_CLIP_PIANO, .length = 0, .count = 1};
    sloop_ui_pattern_step_t out[SLOOP_UI_NSTEP];
    sloop_ui_step_t steps[SLOOP_UI_NSTEP];
    uint8_t len = 77;
    uint16_t dropped = 77;

    memset(out, 0xAA, sizeof out);
    memset(steps, 0, sizeof steps);
    ASSERT(seq_clip_to_track(&c, &note, 16, out, &len, &dropped) == 0);
    ASSERT(len == 77 && dropped == 77);
    ASSERT(((const uint8_t *)out)[0] == 0xAA);

    c.length = 65;
    ASSERT(seq_clip_to_track(&c, &note, 16, out, &len, &dropped) == 0);
    ASSERT(len == 77 && dropped == 77);

    c.length = 16;
    ASSERT(seq_clip_to_track(&c, NULL, 16, out, &len, &dropped) == 0);
    ASSERT(len == 77 && dropped == 77);

    ASSERT(seq_track_to_clip(NULL, 16, SLOOP_CLIP_PIANO, &c, &note, 1) == 0);
    ASSERT(seq_track_to_clip(steps, 0, SLOOP_CLIP_PIANO, &c, &note, 1) == 0);
    ASSERT(seq_track_to_clip(steps, 16, 2, &c, &note, 1) == 0);
    ASSERT(seq_track_to_clip(steps, 16, SLOOP_CLIP_PIANO, &c, NULL, 1) == 0);
}

int main(void)
{
    run("decode_ties_and_chords", decode_ties_and_chords);
    run("encode_roundtrip_untouched", encode_roundtrip_untouched);
    run("toggle_add_writes_note_plus_ties", toggle_add_writes_note_plus_ties);
    run("toggle_remove_clears_ties", toggle_remove_clears_ties);
    run("add_inside_tie_cuts_held_note", add_inside_tie_cuts_held_note);
    run("add_to_chord_step_keeps_vel_flags", add_to_chord_step_keeps_vel_flags);
    run("next_attack_cuts", next_attack_cuts);
    run("orphan_tie_cleared_after_new_note", orphan_tie_cleared_after_new_note);
    run("same_pitches_new_attack_writes_note", same_pitches_new_attack_writes_note);
    run("fifth_note_rejected", fifth_note_rejected);
    run("len_clamp", len_clamp);
    run("place_clamps_group", place_clamps_group);
    run("place_skips_stale_keys", place_skips_stale_keys);
    run("quantize_nearest", quantize_nearest);
    run("transpose_clamps_and_skips_overlap", transpose_clamps_and_skips_overlap);
    run("set_length_chord", set_length_chord);
    run("encode_slots_keep_dynamics", encode_slots_keep_dynamics);
    run("delete_selected", delete_selected);
    run("resize_group_right_edge", resize_group_right_edge);
    run("clip_tiles_to_len", clip_tiles_to_len);
    run("clip_grows_len", clip_grows_len);
    run("clip_per_step_limit", clip_per_step_limit);
    run("drum_clip_keeps_rat_when_lvl_same", drum_clip_keeps_rat_when_lvl_same);
    run("empty_clip_clears_track", empty_clip_clears_track);
    run("roundtrip_piano", roundtrip_piano);
    run("roundtrip_drum", roundtrip_drum);
    run("api_guards", api_guards);
    printf("%d passed, %d failed\n", g_passed, g_failures);
    return g_failures ? 1 : 0;
}
