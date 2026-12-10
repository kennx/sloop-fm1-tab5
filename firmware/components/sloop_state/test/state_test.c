/* sloop_state host 单测（scripts/state-test.sh）：stub 引擎 + 真实状态层源码。
 * 覆盖 brief Task 3 的五组断言 + 边界/同步保持。 */
#include <stdio.h>
#include <string.h>

#include "sloop_state.h"
#include "sloop_store.h" /* SLOOP_STORE_PROJECTS/PRESETS/BANK_SLOTS（槽号越界口径） */
#include "stub_engine.h"

static int g_failures;
static int g_passed;
static int g_case_failed;
static int g_case_index; /* run() 的 1 起序号：失败行带 k，便于对上用例 */

static void check_ll(const char *what, long long got, long long want)
{
    if (got != want) {
        printf("  FAIL k=%d %s: got %lld want %lld\n", g_case_index, what, got, want);
        g_case_failed = 1;
    }
}

#define CHECK(expr)                                                              \
    do {                                                                         \
        if (!(expr)) {                                                           \
            printf("  FAIL k=%d %s:%d: %s\n", g_case_index, __func__, __LINE__, \
                   #expr);                                                       \
            g_case_failed = 1;                                                   \
        }                                                                        \
    } while (0)

static void apply(edit_cmd_type_t type, uint32_t a, uint32_t b, uint16_t v)
{
    edit_cmd_t cmd = { .type = type, .a = a, .b = b, .v = v };
    state_apply(&cmd);
}

static void apply_param_batch(uint32_t track, const sloop_param_pair_t *pairs, uint32_t n)
{
    edit_cmd_t cmd = { .type = CMD_SET_PARAM_BATCH, .a = track, .p = pairs, .n = n };
    state_apply(&cmd);
}

static void run(const char *name, void (*fn)(void))
{
    g_case_failed = 0;
    g_case_index++;
    fn();
    if (g_case_failed) {
        printf("FAIL k=%d %s\n", g_case_index, name);
        g_failures++;
    } else {
        printf("PASS k=%d %s\n", g_case_index, name);
        g_passed++;
    }
}

/* ① SET_BPM：越界钳位 40..240（上游 GP[G_BPM]，params.c）并落引擎调用。 */
static void case_set_bpm(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_BPM, 0, 0, 500);
    check_ll("G_BPM id", g_stub.last_global.id, 0);
    check_ll("上限钳位落引擎", g_stub.last_global.value, 240);
    state_get_copy(&s);
    check_ll("copy.bpm 上限", s.core.bpm, 240);

    apply(CMD_SET_BPM, 0, 0, 10);
    check_ll("下限钳位落引擎", g_stub.last_global.value, 40);
    state_get_copy(&s);
    check_ll("copy.bpm 下限", s.core.bpm, 40);

    apply(CMD_SET_BPM, 0, 0, 120);
    check_ll("范围内原样落引擎", g_stub.last_global.value, 120);
    check_ll("set_global 调用次数", g_stub.set_global_calls, 3);
}

/* ② TOGGLE_STEP 空步→开（last_note，无则 60）→ 再切→REST。 */
static void case_toggle_step_empty(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_NOTE_ON, 0, 0, 64);
    check_ll("note on 落引擎", g_stub.last_note.note, 64);
    check_ll("note on on", g_stub.last_note.on, 1);
    state_get_copy(&s);
    check_ll("last_note", s.last_note, 64);

    /* note 0 照常发声但不记忆 last_note（0 是「还没弹过」哨兵） */
    apply(CMD_NOTE_ON, 0, 0, 0);
    state_get_copy(&s);
    check_ll("note 0 不覆盖 last_note", s.last_note, 64);

    uint32_t reads0 = g_stub.read_step_calls;
    uint32_t writes0 = g_stub.write_step_calls;
    apply(CMD_TOGGLE_STEP, 0, 0, 0);
    check_ll("RMW read_step ×1", g_stub.read_step_calls - reads0, 1);
    check_ll("RMW write_step ×1", g_stub.write_step_calls - writes0, 1);
    const sloop_step_t *st = &g_stub.step[0][0];
    check_ll("空→开 n", st->n, 1);
    check_ll("空→开 note0=last_note", st->note[0], 64);
    check_ll("空→开 note1", st->note[1], 0);
    check_ll("空→开 note2", st->note[2], 0);
    check_ll("空→开 note3", st->note[3], 0);
    check_ll("空→开 vel", st->vel, 100);
    check_ll("空→开 time=NOTE", st->time, 0);
    check_ll("空→开 flags", st->flags, 0);
    check_ll("write_step 次数", g_stub.write_step_calls, 1);
    state_get_copy(&s);
    check_ll("copy 步 n", s.core.step[0][0].n, 1);
    check_ll("copy 步 note0", s.core.step[0][0].note[0], 64);
    check_ll("copy 步 time", s.core.step[0][0].time, 0);

    apply(CMD_TOGGLE_STEP, 0, 0, 0);
    check_ll("开→关 n", st->n, 0);
    check_ll("开→关 time=REST", st->time, 2);
    state_get_copy(&s);
    check_ll("copy 关 n", s.core.step[0][0].n, 0);

    /* 从未弹奏时（last_note=0）默认写 60 */
    stub_engine_reset();
    state_init();
    apply(CMD_TOGGLE_STEP, 1, 1, 0);
    check_ll("无 last_note 默认 60", g_stub.step[1][1].note[0], 60);
}

/* ③ 开步 read-modify-write 保留 micro/fill；关步走完整 STEP_CLEAR，同时清
 * lock/micro/fill；开步清空残留步内字段（上游先 memset）；邻居步逐字节不变；
 * TIE（n>0 但 time≠NOTE）
 * 按上游 sp_on 口径算「空」。 */
static void case_toggle_step_preserves(void)
{
    stub_engine_reset();
    state_init();

    /* 旧步：n=0（关）但 note[]/lvl/rat 留着上次多音的音符——重新开步时必须清掉 */
    sloop_step_t preset = { .n = 0, .note = { 60, 64, 0, 0 }, .vel = 0, .time = 2,
                            .flags = 0, .lvl = 0x0A, .rat = 0x05, .micro = -3, .fill = 2 };
    sloop_step_t neighbor = { .n = 2, .note = { 60, 64, 0, 0 }, .vel = 88, .time = 1,
                              .flags = 0x09, .lvl = 0x1B, .rat = 0x0E, .micro = 7, .fill = 3 };
    sloop_step_t tie = { .n = 2, .note = { 60, 67, 0, 0 }, .vel = 90, .time = 1,
                         .flags = 0x08, .lvl = 0x05, .rat = 0x02, .micro = 1, .fill = 1 };
    g_stub.step[0][3] = preset;
    g_stub.step[0][4] = neighbor;
    g_stub.step[0][6] = tie;

    uint32_t reads0 = g_stub.read_step_calls;
    uint32_t writes0 = g_stub.write_step_calls;
    apply(CMD_TOGGLE_STEP, 0, 3, 0);
    check_ll("RMW read_step ×1", g_stub.read_step_calls - reads0, 1);
    check_ll("RMW write_step ×1", g_stub.write_step_calls - writes0, 1);
    const sloop_step_t *st = &g_stub.step[0][3];
    check_ll("开 n", st->n, 1);
    check_ll("开 time", st->time, 0);
    check_ll("开 note0=默认 60", st->note[0], 60);
    check_ll("开清掉旧 note1", st->note[1], 0);
    check_ll("开清掉旧 note2", st->note[2], 0);
    check_ll("开清掉旧 note3", st->note[3], 0);
    check_ll("开 vel", st->vel, 100);
    check_ll("开 flags", st->flags, 0);
    check_ll("开清掉旧 lvl（上游新步 memset）", st->lvl, 0);
    check_ll("开清掉旧 rat", st->rat, 0);
    check_ll("开 micro 保留", st->micro, -3);
    check_ll("开 fill 保留", st->fill, 2);
    CHECK(memcmp(&g_stub.step[0][4], &neighbor, sizeof(neighbor)) == 0);
    CHECK(memcmp(&g_stub.step[0][6], &tie, sizeof(tie)) == 0);

    /* 关：完整 STEP_CLEAR——vel/lvl/rat/flags 与 lock/micro/fill 一并归零 */
    g_stub.lock_present[0][3] = 1;
    apply(CMD_TOGGLE_STEP, 0, 3, 0);
    check_ll("关 n", st->n, 0);
    check_ll("关 time", st->time, 2);
    check_ll("关 vel 清零", st->vel, 0);
    check_ll("关 lvl 清零", st->lvl, 0);
    check_ll("关 rat 清零", st->rat, 0);
    check_ll("关 flags 清零", st->flags, 0);
    check_ll("关 note1..3 清零", st->note[1] | st->note[2] | st->note[3], 0);
    check_ll("关 micro 清零", st->micro, 0);
    check_ll("关 fill 清零", st->fill, 0);
    check_ll("关步清 lock", g_stub.lock_present[0][3], 0);
    check_ll("关步走 STEP_CLEAR", g_stub.last_step_edit.op, SEQ_STEP_CLEAR);
    CHECK(memcmp(&g_stub.step[0][4], &neighbor, sizeof(neighbor)) == 0);

    /* 再开一次：关步留下的 note[] 不得漏进新步 */
    apply(CMD_TOGGLE_STEP, 0, 3, 0);
    check_ll("再开 n", st->n, 1);
    check_ll("再开 note0", st->note[0], 60);
    check_ll("再开 note1", st->note[1], 0);
    check_ll("再开 note2", st->note[2], 0);
    check_ll("再开 note3", st->note[3], 0);

    /* TIE 步（n>0, time=TIE）按上游 sp_on 不算「有音」：切换 → 开 */
    apply(CMD_TOGGLE_STEP, 0, 6, 0);
    const sloop_step_t *ti = &g_stub.step[0][6];
    check_ll("TIE→开 n", ti->n, 1);
    check_ll("TIE→开 time", ti->time, 0);
    check_ll("TIE→开 note0", ti->note[0], 60);
    check_ll("TIE→开 note1", ti->note[1], 0);
    check_ll("TIE→开 lvl 清零", ti->lvl, 0);
    check_ll("TIE→开 rat 清零", ti->rat, 0);
    check_ll("TIE→开 micro 保留", ti->micro, 1);
    check_ll("TIE→开 fill 保留", ti->fill, 1);
}

/* ③b 关步经完整 STEP_CLEAR 折叠 TIE 连缀：起始步的 lock/micro/fill 清除；
 * 其后 n==0 的 TIE 折回 REST，TIE 自身的微调/填充保留；遇非 TIE 或带音符的 TIE 即停。 */
static void case_toggle_step_tie_collapse(void)
{
    stub_engine_reset();
    state_init();

    sloop_step_t head = { .n = 1, .note = { 60, 0, 0, 0 }, .vel = 100, .time = 0,
                          .flags = 0, .lvl = 0x02, .rat = 0x01, .micro = -1, .fill = 3 };
    sloop_step_t tie_a = { .n = 0, .note = { 0 }, .vel = 0, .time = 1,
                           .flags = 0, .lvl = 0, .rat = 0, .micro = 5, .fill = 2 };
    sloop_step_t tie_b = tie_a;
    tie_b.micro = -4;
    /* 带音符的 TIE（旧格式）：上游保留，折叠必须在此停下 */
    sloop_step_t tie_held = { .n = 1, .note = { 72, 0, 0, 0 }, .vel = 90, .time = 1,
                              .flags = 0, .lvl = 0x01, .rat = 0, .micro = 2, .fill = 0 };
    sloop_step_t rest_after = { .n = 0, .note = { 0 }, .vel = 0, .time = 2,
                                .flags = 0, .lvl = 0, .rat = 0, .micro = 0, .fill = 0 };
    g_stub.step[0][4] = head;
    g_stub.step[0][5] = tie_a;
    g_stub.step[0][6] = tie_b;
    g_stub.step[0][7] = tie_held;
    g_stub.step[0][8] = rest_after;

    g_stub.lock_present[0][4] = 1;
    apply(CMD_TOGGLE_STEP, 0, 4, 0);
    check_ll("关步 n", g_stub.step[0][4].n, 0);
    check_ll("关步 micro 清零", g_stub.step[0][4].micro, 0);
    check_ll("关步 fill 清零", g_stub.step[0][4].fill, 0);
    check_ll("关步 lock 清零", g_stub.lock_present[0][4], 0);
    check_ll("第一条 TIE 折回 REST", g_stub.step[0][5].time, 2);
    check_ll("第一条 TIE n=0", g_stub.step[0][5].n, 0);
    check_ll("第一条 TIE micro 保留", g_stub.step[0][5].micro, 5);
    check_ll("第一条 TIE fill 保留", g_stub.step[0][5].fill, 2);
    check_ll("第二条 TIE 折回 REST", g_stub.step[0][6].time, 2);
    check_ll("第二条 TIE micro 保留", g_stub.step[0][6].micro, -4);
    /* 带音符的 TIE 之后原样 */
    CHECK(memcmp(&g_stub.step[0][7], &tie_held, sizeof(tie_held)) == 0);
    CHECK(memcmp(&g_stub.step[0][8], &rest_after, sizeof(rest_after)) == 0);

    /* 折叠窗口 = 本轨 LEN（stub 默认 16）：列 1..15 的连续 TIE 全折回，列 16 不动 */
    sloop_step_t beyond = { .n = 0, .note = { 0 }, .vel = 0, .time = 1,
                            .flags = 0, .lvl = 0, .rat = 0, .micro = 0, .fill = 0 };
    g_stub.step[1][0] = head;
    for (uint32_t j = 1; j < 16u; j++) g_stub.step[1][j] = tie_a;
    g_stub.step[1][16] = beyond;
    apply(CMD_TOGGLE_STEP, 1, 0, 0);
    check_ll("LEN 内尾列 TIE 折回 REST", g_stub.step[1][15].time, 2);
    check_ll("LEN 内链首 TIE 折回 REST", g_stub.step[1][1].time, 2);
    check_ll("LEN 外 TIE 原样", g_stub.step[1][16].time, 1);
}

/* ④ MUTE/SOLO 走引擎写入口：翻转对应轨位并落引擎；sync 取引擎真值（无状态层例外）。 */
static void case_mute_solo(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    uint32_t mute0 = g_stub.set_mute_calls;
    apply(CMD_MUTE, 1, 0, 0);
    check_ll("MUTE 落引擎 ×1", g_stub.set_mute_calls - mute0, 1);
    check_ll("MUTE 引擎轨号", g_stub.last_mute.track, 1);
    check_ll("MUTE 引擎值", g_stub.last_mute.mute, 1);
    check_ll("MUTE 引擎快照", g_stub.snap.trk[1].mute, 1);
    state_get_copy(&s);
    check_ll("mute k=1", s.core.trk[1].mute, 1);
    check_ll("mute k=0 未变", s.core.trk[0].mute, 0);

    apply(CMD_MUTE, 1, 0, 0);
    check_ll("MUTE 再切引擎值", g_stub.last_mute.mute, 0);
    check_ll("MUTE 再切引擎快照", g_stub.snap.trk[1].mute, 0);
    state_get_copy(&s);
    check_ll("mute 再切", s.core.trk[1].mute, 0);

    apply(CMD_MUTE, 3, 0, 0);
    check_ll("MUTE 鼓轨落引擎", g_stub.snap.trk[3].mute, 1);

    uint32_t solo0 = g_stub.set_solo_calls;
    apply(CMD_SOLO, 2, 0, 0);
    check_ll("SOLO 落引擎 ×1", g_stub.set_solo_calls - solo0, 1);
    check_ll("SOLO 掩码", g_stub.last_solo_mask, 0x04);
    check_ll("SOLO 引擎快照", g_stub.snap.trk[2].solo, 1);
    state_get_copy(&s);
    check_ll("solo k=2", s.core.trk[2].solo, 1);

    /* 掩码是多轨真值：再独奏 k=0 时掩码 = 0x05，k=2 保持 */
    apply(CMD_SOLO, 0, 0, 0);
    check_ll("SOLO 掩码累积", g_stub.last_solo_mask, 0x05);
    state_get_copy(&s);
    check_ll("solo k=0", s.core.trk[0].solo, 1);
    check_ll("solo k=2 保持", s.core.trk[2].solo, 1);

    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 后 mute 来自引擎", s.core.trk[3].mute, 1);
    check_ll("sync 后 solo 来自引擎", s.core.trk[2].solo, 1);
    check_ll("sync 后 solo k=0", s.core.trk[0].solo, 1);

    /* 引擎侧外部改动（阶段 5 FM-1 push / 直接编辑）经 sync 反映到 AppState：
     * 若 sync 仍保留状态层例外，这里会看到旧值 0。 */
    g_stub.snap.trk[1].mute = 1;
    g_stub.snap.trk[1].solo = 1;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 采纳引擎 mute", s.core.trk[1].mute, 1);
    check_ll("sync 采纳引擎 solo", s.core.trk[1].solo, 1);
}

/* ⑤ state_get_copy 反映最近 cmd；sync 取引擎真值（含选轨/mute/solo）。 */
static void case_copy_and_sync(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_BPM, 0, 0, 150);
    state_get_copy(&s);
    check_ll("copy.bpm 立即反映", s.core.bpm, 150);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 后 bpm", s.core.bpm, 150);

    apply(CMD_NOTE_ON, 0, 0, 72);
    apply(CMD_NOTE_OFF, 0, 0, 72);
    check_ll("note off 落引擎", g_stub.last_note.on, 0);
    check_ll("note off note", g_stub.last_note.note, 72);
    state_get_copy(&s);
    check_ll("note off 不改 last_note", s.last_note, 72);

    apply(CMD_TOGGLE_STEP, 0, 5, 0);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 后步窗", s.core.step[0][5].n, 1);

    apply(CMD_SET_TRACK, 3, 0, 0);
    check_ll("SET_TRACK 落引擎", g_stub.last_select, 3);
    state_get_copy(&s);
    check_ll("SET_TRACK 选中", s.core.selected_track, 3);
    check_ll("SET_TRACK 焦点", s.focus_track, 3);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 后选中来自引擎", s.core.selected_track, 3);

    uint32_t sel0 = g_stub.select_calls;
    apply(CMD_SELECT_TRACK, 1, 0, 0);
    check_ll("SELECT_TRACK 落引擎 ×1", g_stub.select_calls - sel0, 1);
    check_ll("SELECT_TRACK 引擎轨号", g_stub.last_select, 1);
    check_ll("SELECT_TRACK 引擎快照", g_stub.snap.selected_track, 1);
    state_get_copy(&s);
    check_ll("SELECT_TRACK 选中", s.core.selected_track, 1);

    /* 引擎侧外部改动经 sync 反映（状态层不再持有选轨） */
    g_stub.snap.selected_track = 2;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 采纳引擎选轨", s.core.selected_track, 2);

    apply(CMD_PLAY, 0, 0, 0);
    check_ll("play 落引擎", g_stub.last_play, 1);
    state_get_copy(&s);
    check_ll("copy.playing", s.core.playing, 1);
    apply(CMD_STOP, 0, 0, 0);
    check_ll("stop 落引擎", g_stub.last_play, 0);
    state_get_copy(&s);
    check_ll("copy.playing stop", s.core.playing, 0);

    state_set_page(2);
    state_get_copy(&s);
    check_ll("page", s.page, 2);
    state_set_page(APP_STATE_PAGES);
    state_get_copy(&s);
    check_ll("page 越界忽略", s.page, 2);

    state_set_focus(2, 7);
    state_get_copy(&s);
    check_ll("focus_track", s.focus_track, 2);
    check_ll("focus_step", s.focus_step, 7);
    state_set_focus(4, 9);
    state_get_copy(&s);
    check_ll("focus 越界轨忽略", s.focus_track, 2);
    check_ll("focus 越界步仍生效", s.focus_step, 9);

    state_set_layer(0x03);
    state_get_copy(&s);
    check_ll("layer_held", s.layer_held, 3);
}

/* ⑥ ERASE_NOTE：把**显式步**（a=track b=step v=note）里的音高交给 seq adapter，
 * 由它在**同一把引擎锁**内找到 index 并做完整上游 NOTE_DEL（录音并发改步不会让
 * 预读的 index 失效）；不读 focus_step、状态层不再预读步。其余音符前移，每音符
 * 字段（lvl/rat 的 2bit、flags 的 CONT 位）随之前移；最后一个音符删除后整步清空
 * lock/micro/fill 并折叠 TIE 连缀；无匹配/越界不调用编辑 API。上游常量镜像：
 * SF_ACCENT=1、SF_CONT0=8。 */
static void case_erase_note(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* 和弦步：note 60/64；lvl k0=1/k1=2；rat k0=2/k1=1；flags ACcent + CONT(note0) */
    sloop_step_t chord = { .n = 2, .note = { 60, 64, 0, 0 }, .vel = 88, .time = 0,
                           .flags = 0x01u | 0x08u, .lvl = 0x09, .rat = 0x06,
                           .micro = -2, .fill = 1 };
    g_stub.step[0][5] = chord;
    g_stub.lock_present[0][5] = 1;
    /* 焦点故意放在别的步：ERASE_NOTE 必须用命令里的显式步号 */
    state_set_focus(0, 9);

    uint32_t reads0 = g_stub.read_step_calls;
    uint32_t dels0 = g_stub.note_del_calls;
    apply(CMD_ERASE_NOTE, 0, 5, 60);
    check_ll("音高解析不预读步（原子 adapter）", g_stub.read_step_calls - reads0, 0);
    check_ll("pitch adapter 调用 ×1", g_stub.note_del_calls - dels0, 1);
    check_ll("pitch adapter track", g_stub.note_del_last_track, 0);
    check_ll("pitch adapter step", g_stub.note_del_last_step, 5);
    check_ll("pitch adapter note", g_stub.note_del_last_note, 60);
    const sloop_step_t *st = &g_stub.step[0][5];
    check_ll("删首音后 n", st->n, 1);
    check_ll("删首音后 note0=原 note1", st->note[0], 64);
    check_ll("删首音后 note1 清零", st->note[1], 0);
    check_ll("lvl 随音符前移", st->lvl, 0x02);
    check_ll("rat 随音符前移", st->rat, 0x01);
    check_ll("CONT 位随移（无其余 CONT）", st->flags, 0x01);
    check_ll("time 保持 NOTE", st->time, 0);
    check_ll("vel 保留", st->vel, 88);
    check_ll("micro 保留", st->micro, -2);
    check_ll("fill 保留", st->fill, 1);
    state_get_copy(&s);
    check_ll("copy 步 n", s.core.step[0][5].n, 1);
    check_ll("copy 步 note0", s.core.step[0][5].note[0], 64);

    /* 无匹配音符：adapter 回 not_found，不改步 */
    dels0 = g_stub.note_del_calls;
    apply(CMD_ERASE_NOTE, 0, 5, 60);
    check_ll("无匹配走一次 adapter", g_stub.note_del_calls - dels0, 1);
    check_ll("无匹配不改步", g_stub.step[0][5].n, 1);
    state_get_copy(&s);
    check_ll("无匹配 → not_found", s.seq_status, SEQ_STATUS_NOT_FOUND);

    /* 删除最后一个音符：整步清空（vel/lvl/rat/flags=0、time=REST），TIE 连缀折叠 */
    sloop_step_t tie = { .n = 0, .note = { 0 }, .vel = 0, .time = 1,
                         .flags = 0, .lvl = 0, .rat = 0, .micro = 4, .fill = 2 };
    g_stub.step[0][6] = tie;
    apply(CMD_ERASE_NOTE, 0, 5, 64);
    check_ll("删末音后 n", st->n, 0);
    check_ll("删末音后 time=REST", st->time, 2);
    check_ll("删末音后 note0", st->note[0], 0);
    check_ll("删末音后 vel 清零", st->vel, 0);
    check_ll("删末音后 lvl 清零", st->lvl, 0);
    check_ll("删末音后 rat 清零", st->rat, 0);
    check_ll("删末音后 flags 清零", st->flags, 0);
    check_ll("删末音后 micro 清零", st->micro, 0);
    check_ll("删末音后 fill 清零", st->fill, 0);
    check_ll("删末音后 lock 清零", g_stub.lock_present[0][5], 0);
    check_ll("TIE 连缀折回 REST", g_stub.step[0][6].time, 2);
    check_ll("TIE micro 保留", g_stub.step[0][6].micro, 4);
    state_get_copy(&s);
    check_ll("copy 步关", s.core.step[0][5].n, 0);

    /* 三音和弦删中间音：note 60/64/67 → 60/67；每音符字段随移——
     * lvl k0=1/k1=2/k2=3、rat k0=3/k1=1/k2=2、CONT 位在 k1（被删）与 k2（保留）上、
     * accent 置位。断言非零邻居字段确实搬到了新位置（错位/漏拼则必失败）。 */
    sloop_step_t trio = { .n = 3, .note = { 60, 64, 67, 0 }, .vel = 90, .time = 0,
                          .flags = 0x01u | 0x10u | 0x20u, /* ACCENT + CONT(1) + CONT(2) */
                          .lvl = 0x39u /* k0=1 k1=2 k2=3 */,
                          .rat = 0x27u /* k0=3 k1=1 k2=2 */,
                          .micro = 0, .fill = 0 };
    g_stub.step[1][2] = trio;
    apply(CMD_ERASE_NOTE, 1, 2, 64);
    const sloop_step_t *trio_st = &g_stub.step[1][2];
    check_ll("中间音删后 n", trio_st->n, 2);
    check_ll("中间音删后 note0", trio_st->note[0], 60);
    check_ll("中间音删后 note1", trio_st->note[1], 67);
    check_ll("中间音删后 note2", trio_st->note[2], 0);
    check_ll("中间音删后 lvl（k0=1 k1=3）", trio_st->lvl, 0x0D);
    check_ll("中间音删后 rat（k0=3 k1=2）", trio_st->rat, 0x0B);
    check_ll("中间音删后 flags（ACCENT + 原 k2 的 CONT 移到 k1）", trio_st->flags, 0x11);

    /* 再删首音 60：67 前移为 k0，字段继续随移 */
    apply(CMD_ERASE_NOTE, 1, 2, 60);
    check_ll("删首音后 n", trio_st->n, 1);
    check_ll("删首音后 note0", trio_st->note[0], 67);
    check_ll("删首音后 lvl", trio_st->lvl, 0x03);
    check_ll("删首音后 rat", trio_st->rat, 0x02);
    check_ll("删首音后 flags（CONT 移到 k0）", trio_st->flags, 0x09);

    /* 删最后一个音：步转 REST 并整步清空 */
    apply(CMD_ERASE_NOTE, 1, 2, 67);
    check_ll("删末音后 n", trio_st->n, 0);
    check_ll("删末音后 time=REST", trio_st->time, 2);
    check_ll("删末音后 vel 清零", trio_st->vel, 0);

    /* CONT 跨后续 NOTE 的判别：状态层必须交上游 NOTE_DEL，不能自行做 MVP TIE 折叠。 */
    g_stub.step[2][10] = (sloop_step_t){
        .n = 1, .note = { 48, 0, 0, 0 }, .vel = 100, .time = 0, .flags = 0x08,
    };
    g_stub.step[2][11] = (sloop_step_t){
        .n = 1, .note = { 60, 0, 0, 0 }, .vel = 90, .time = 0, .flags = 0x08,
    };
    uint32_t edits0 = g_stub.seq_step_edit_calls;
    apply(CMD_ERASE_NOTE, 2, 10, 48);
    check_ll("CONT 删除走 pitch adapter", g_stub.note_del_last_note, 48);
    check_ll("CONT 删除不自行模拟 NOTE_DEL", g_stub.seq_step_edit_calls - edits0, 0);
    check_ll("CONT 后续 NOTE 不被状态层折叠", g_stub.step[2][11].n, 1);
    check_ll("CONT 后续 NOTE 音高不变", g_stub.step[2][11].note[0], 60);

    /* 越界：鼓轨/步号越界/note 0/note 128 不读、不调用 adapter */
    reads0 = g_stub.read_step_calls;
    dels0 = g_stub.note_del_calls;
    apply(CMD_ERASE_NOTE, 3, 0, 60);   /* 鼓轨 */
    apply(CMD_ERASE_NOTE, 0, 64, 60);  /* 步号越界 */
    apply(CMD_ERASE_NOTE, 0, 0, 0);    /* note 0 */
    apply(CMD_ERASE_NOTE, 0, 0, 200);  /* note 越界 */
    check_ll("越界不读", g_stub.read_step_calls - reads0, 0);
    check_ll("越界不调用 pitch adapter", g_stub.note_del_calls - dels0, 0);
}

/* ⑦ 步窗抽象 {bank, window_start, window_len}：默认 {0,0,16}；窗口列 c 映射到
 * 引擎绝对步 window_start + c（引擎步号恒为绝对索引，命令携带绝对值）；窗口投影
 * 在 STATE SNAP 与 STEP 页同源，窗口切换即重取。钳位：start 16 对齐、上限 48
 * （bank = start/16）、len 1..16、focus 夹到窗口内。 */
static void case_step_window(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    step_window_t w;

    step_window(&w);
    check_ll("默认 bank", w.bank, 0);
    check_ll("默认 start", w.window_start, 0);
    check_ll("默认 len", w.window_len, 16);
    check_ll("列 0 → 绝对步 0", step_window_abs(&w, 0), 0);
    check_ll("列 15 → 绝对步 15", step_window_abs(&w, 15), 15);

    /* 引擎侧 bank1 内容：步 16/17 + 鼓步 16/17 */
    g_stub.step[0][16] = (sloop_step_t){ .n = 1, .note = { 67, 0, 0, 0 }, .vel = 90, .time = 0 };
    g_stub.step[1][17] = (sloop_step_t){ .n = 2, .note = { 60, 64, 0, 0 }, .vel = 88, .time = 0 };
    g_stub.dstep[16].on = 1;
    g_stub.dstep[17].on = 1;

    apply(CMD_SET_WINDOW, 1, 16, 16); /* a=bank（冗余，由 start 派生） b=start v=len */
    step_window(&w);
    check_ll("窗口 bank", w.bank, 1);
    check_ll("窗口 start", w.window_start, 16);
    check_ll("窗口 len", w.window_len, 16);
    check_ll("bank1 列 0 → 绝对步 16", step_window_abs(&w, 0), 16);
    check_ll("bank1 列 15 → 绝对步 31", step_window_abs(&w, 15), 31);
    state_get_copy(&s);
    check_ll("copy window start", s.window.window_start, 16);
    check_ll("copy window len", s.window.window_len, 16);
    check_ll("窗口投影 列 0 n", s.core.step[0][0].n, 1);
    check_ll("窗口投影 列 0 note", s.core.step[0][0].note[0], 67);
    check_ll("窗口投影 列 1 空", s.core.step[0][1].n, 0);
    check_ll("窗口投影 列 1 n（轨 1 绝对步 17）", s.core.step[1][1].n, 2);
    check_ll("鼓轨窗口投影 列 0", s.core.dstep[0].on, 1);
    check_ll("鼓轨窗口投影 列 1", s.core.dstep[1].on, 1);
    check_ll("鼓轨窗口投影 列 2 空", s.core.dstep[2].on, 0);

    /* 写路径：列 c → 绝对步 window_start+c（命令携带绝对值），投影同步到窗口列 */
    uint32_t writes0 = g_stub.write_step_calls;
    apply(CMD_TOGGLE_STEP, 2, step_window_abs(&w, 5), 0); /* 列 5 → 绝对步 21 */
    check_ll("窗口列写引擎绝对步", g_stub.step[2][21].n, 1);
    check_ll("bank0 同列未被写", g_stub.step[2][5].n, 0);
    check_ll("写引擎 ×1", g_stub.write_step_calls - writes0, 1);
    state_get_copy(&s);
    check_ll("窗口投影 列 5", s.core.step[2][5].n, 1);

    /* 窗口外的绝对步可写（引擎绝对索引），但落在投影窗口外：投影不变 */
    apply(CMD_TOGGLE_STEP, 0, 3, 0);
    check_ll("窗口外绝对步写引擎", g_stub.step[0][3].n, 1);
    state_get_copy(&s);
    check_ll("窗口外写不进投影（列 3 = 绝对步 19）", s.core.step[0][3].n, 0);

    /* 同步：一次窗口快照把引擎窗口列（含鼓轨）拉进投影；窗口本身不被 sync 改 */
    uint32_t rw0 = g_stub.read_window_calls;
    state_sync_from_engine();
    check_ll("sync 用一次窗口快照", g_stub.read_window_calls - rw0, 1);
    state_get_copy(&s);
    check_ll("sync 窗口列 1 n", s.core.step[1][1].n, 2);
    check_ll("sync 窗口列 1 note1", s.core.step[1][1].note[1], 64);
    check_ll("sync 鼓轨列 1", s.core.dstep[1].on, 1);
    check_ll("sync 不改窗口 start", s.window.window_start, 16);
    check_ll("sync 不改窗口 len", s.window.window_len, 16);

    /* 钳位：start 向下 16 对齐、上限 48、bank = start/16、len 1..16 */
    apply(CMD_SET_WINDOW, 0, 17, 16);
    step_window(&w);
    check_ll("start 向下对齐", w.window_start, 16);
    check_ll("bank 由 start 派生（a 被忽略）", w.bank, 1);
    apply(CMD_SET_WINDOW, 0, 64, 16);
    step_window(&w);
    check_ll("start 上限 48", w.window_start, 48);
    check_ll("bank 上限 3", w.bank, 3);

    /* len 缩小：focus 夹到窗口内；之后 set_focus 也不得落在隐藏列 */
    state_set_focus(1, 9);
    apply(CMD_SET_WINDOW, 0, 16, 8);
    step_window(&w);
    check_ll("len 8", w.window_len, 8);
    state_get_copy(&s);
    check_ll("窗口缩小后 focus 夹到窗口内", s.focus_step, 7);
    state_set_focus(1, 9);
    state_get_copy(&s);
    check_ll("焦点落在窗口外列被忽略", s.focus_step, 7);
    check_ll("焦点轨仍生效", s.focus_track, 1);

    apply(CMD_SET_WINDOW, 0, 16, 0);
    step_window(&w);
    check_ll("len 下限 1", w.window_len, 1);
    apply(CMD_SET_WINDOW, 0, 16, 99);
    step_window(&w);
    check_ll("len 上限 16", w.window_len, 16);
}

/* ⑦b sync 与 CMD_SET_WINDOW 交错：引擎快照读完后窗口才变——sync 必须按新窗口
 * 重取一次，不能把旧基投影写回（EDIT 擦除读这份投影）。 */
static int s_hook_calls;

static void window_shift_hook(uint32_t start)
{
    (void)start;
    if (s_hook_calls++ != 0) return; /* 只插一次（嵌套的 SET_WINDOW 读不再触发） */
    apply(CMD_SET_WINDOW, 0, 16, 16); /* 模拟另一写路径在取快照期间落窗 */
}

static void case_window_sync_race(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* 引擎内容：绝对步 16（新基列 0）与绝对步 20（新基列 4） */
    g_stub.step[0][16] = (sloop_step_t){ .n = 1, .note = { 67, 0, 0, 0 }, .vel = 90, .time = 0 };
    g_stub.step[0][20] = (sloop_step_t){ .n = 1, .note = { 72, 0, 0, 0 }, .vel = 90, .time = 0 };
    apply(CMD_SET_WINDOW, 0, 0, 16); /* 先落在基 0 */

    uint32_t rw0 = g_stub.read_window_calls;
    s_hook_calls = 0;
    g_stub_on_read_window = window_shift_hook;
    state_sync_from_engine();
    g_stub_on_read_window = NULL;

    /* sync 读 1 次（基 0）→ 钩子内 SET_WINDOW 自己读 1 次（基 16）→ sync 复核后
     * 按新基重取 1 次，共 3 次；写回的一定是新基投影。 */
    check_ll("交错：窗口快照读取次数", g_stub.read_window_calls - rw0, 3);
    step_window_t w;
    step_window(&w);
    check_ll("交错：窗口已切 bank1", w.window_start, 16);
    check_ll("交错：窗口 len", w.window_len, 16);
    state_get_copy(&s);
    check_ll("交错：投影基 = 新窗口（列 0 = 绝对步 16）", s.core.step[0][0].note[0], 67);
    check_ll("交错：投影基 = 新窗口（列 4 = 绝对步 20）", s.core.step[0][4].note[0], 72);
    check_ll("交错：旧基内容未混入（列 5 空）", s.core.step[0][5].n, 0);
}

/* ⑧ 参数命令：单 SET 以批量入口（N=1）原样下发、钳位由引擎做；BATCH N 对只一次
 * 引擎调用且入参保序；越界 id 逐条忽略、不中止整批；track/p/n 越界整条丢弃。
 * stub 的范围表是简化模拟（0..127；P_E0=63 的 kit 槽 0..3），真实描述符范围由
 * 设备 PARAM/ENG DESC 门禁覆盖。 */
static void case_set_param(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* p[] 是**选中轨**投影：先选轨 1，后续写轨 1 */
    apply(CMD_SET_TRACK, 1, 0, 0);

    apply(CMD_SET_PARAM, 1, 1, 50);
    check_ll("单 SET 一次引擎调用", g_stub.set_params_calls, 1);
    check_ll("单 SET 轨号", g_stub.last_params_track, 1);
    check_ll("单 SET 对数", g_stub.last_params_n, 1);
    check_ll("单 SET 原样下发 id", g_stub.last_param_ids[0], 1);
    check_ll("单 SET 原样下发值", g_stub.last_param_values[0], 50);
    check_ll("单 SET 落引擎", g_stub.param[1][1], 50);
    state_get_copy(&s);
    check_ll("投影 p[1]", s.p[1], 50);

    /* 状态层不钳位：值原样进引擎，投影回读引擎钳位后的真值 */
    apply(CMD_SET_PARAM, 1, 1, 500);
    check_ll("钳位值仍原样下发", g_stub.last_param_values[0], 500);
    state_get_copy(&s);
    check_ll("投影采纳引擎钳位", s.p[1], 127);

    /* v 是 uint16：双极值以 16 位补码下发，引擎按 int16 解读 */
    apply(CMD_SET_PARAM, 1, 5, (uint16_t)(int16_t)-1);
    check_ll("补码原样下发", g_stub.last_param_values[0], -1);

    /* 不可描述的 id：引擎逐条忽略，投影不动 */
    uint32_t invalid0 = g_stub.invalid_param_ids;
    apply(CMD_SET_PARAM, 1, 200, 7);
    check_ll("越界 id 引擎忽略", g_stub.invalid_param_ids - invalid0, 1);
    state_get_copy(&s);
    check_ll("越界 id 不改投影", s.p[1], 127);

    /* 批量入口的 id 是 uint8：>255 的 id 无法表达，不调引擎 */
    uint32_t calls0 = g_stub.set_params_calls;
    apply(CMD_SET_PARAM, 1, 999, 7);
    check_ll("id>255 不调引擎", g_stub.set_params_calls - calls0, 0);

    /* 越界轨丢弃 */
    apply(CMD_SET_PARAM, 4, 0, 10);
    check_ll("越界轨不调引擎", g_stub.set_params_calls - calls0, 0);

    /* 鼓轨 P_E0 = kit：状态层不区分轨别，钳位由引擎（这里 stub 模拟 0..3） */
    apply(CMD_SET_PARAM, 3, STUB_ENGINE_P_E0, 99);
    check_ll("鼓轨 P_E0 落引擎（stub kit 0..45）", g_stub.param[3][STUB_ENGINE_P_E0], 45);
}

/* ⑨ 批量参数：真批量（一次引擎调用）+ 截断/空载荷/非选中轨语义。 */
static void case_set_param_batch(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_TRACK, 1, 0, 0); /* p[] 是选中轨投影：选轨 1 */

    const sloop_param_pair_t pairs[] = {
        { .id = 2, .v = 100 }, { .id = 1, .v = 20 }, { .id = 200, .v = 5 }, { .id = 29, .v = 33 },
    };
    uint32_t calls0 = g_stub.set_params_calls;
    apply_param_batch(1, pairs, 4);
    check_ll("批量只一次引擎调用", g_stub.set_params_calls - calls0, 1);
    check_ll("批量轨号", g_stub.last_params_track, 1);
    check_ll("批量对数", g_stub.last_params_n, 4);
    check_ll("批量 id 保序 0（非零，丢首项必失败）", g_stub.last_param_ids[0], 2);
    check_ll("批量 id 保序 1", g_stub.last_param_ids[1], 1);
    check_ll("批量 id 保序 2", g_stub.last_param_ids[2], 200);
    check_ll("批量 id 保序 3", g_stub.last_param_ids[3], 29);
    check_ll("批量值保序 0", g_stub.last_param_values[0], 100);
    check_ll("批量值保序 3", g_stub.last_param_values[3], 33);
    check_ll("批量越界 id 逐条忽略", g_stub.invalid_param_ids, 1);
    check_ll("批量有效项落地 2", g_stub.param[1][2], 100);
    check_ll("批量有效项落地 29", g_stub.param[1][29], 33);
    state_get_copy(&s);
    check_ll("批量投影 p[2]", s.p[2], 100);
    check_ll("批量投影 p[29]", s.p[29], 33);

    /* 写非选中轨：引擎落地，但 p[]（选中轨投影）不动 */
    const sloop_param_pair_t other[] = { { .id = 0, .v = 7 } };
    apply_param_batch(2, other, 1);
    check_ll("非选中轨值落引擎", g_stub.param[2][0], 7);
    state_get_copy(&s);
    check_ll("非选中轨写入不动投影", s.p[2], 100);

    /* 超上限：只应用前 APP_STATE_PARAM_BATCH_MAX 条（其余忽略 + 设备侧告警） */
    static sloop_param_pair_t big[APP_STATE_PARAM_BATCH_MAX + 1u];
    for (uint32_t i = 0; i < APP_STATE_PARAM_BATCH_MAX + 1u; i++) {
        big[i].id = 1;
        big[i].v = (int16_t)i;
    }
    calls0 = g_stub.set_params_calls;
    apply_param_batch(0, big, APP_STATE_PARAM_BATCH_MAX + 1u);
    check_ll("超上限仍一次调用", g_stub.set_params_calls - calls0, 1);
    check_ll("超上限截断到 MAX", g_stub.last_params_n, APP_STATE_PARAM_BATCH_MAX);

    /* 空载荷 / n=0 / 越界轨：整条丢弃 */
    calls0 = g_stub.set_params_calls;
    apply_param_batch(0, NULL, 4);
    apply_param_batch(0, pairs, 0);
    apply_param_batch(4, pairs, 1);
    check_ll("空/越界载荷不调引擎", g_stub.set_params_calls - calls0, 0);
}

/* ⑩ 参数投影：sync 一次 read_params 采纳引擎真值（外部改动）；p 跟随选中轨。 */
static void case_param_projection_sync(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_get_copy(&s);
    check_ll("init 投影 g_bpm", s.g[0], 90);

    stub_engine_set_param(0, 0, 42);
    stub_engine_set_param(0, 29, 12);
    stub_engine_set_global(1, 33);
    uint32_t rp0 = g_stub.read_params_calls;
    state_sync_from_engine();
    check_ll("sync 一次 read_params", g_stub.read_params_calls - rp0, 1);
    state_get_copy(&s);
    check_ll("sync 采纳引擎 p[0]", s.p[0], 42);
    check_ll("sync 采纳引擎 p[29]", s.p[29], 12);
    check_ll("sync 采纳引擎 g[1]", s.g[1], 33);

    /* 引擎侧外部改选轨 + 轨 2 参数：sync 后投影 p 换成轨 2 的值 */
    g_stub.snap.selected_track = 2;
    stub_engine_set_param(2, 1, 77);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 后选中轨 2", s.core.selected_track, 2);
    check_ll("投影跟随选中轨", s.p[1], 77);
}

/* ⑪ 选轨即刷参数投影：p[] 必须与选中轨同拍切换（不等下一拍 sync）——否则参数页/
 * STATE SNAP 可能落在「标题=新轨、参数=旧轨」的一帧里。 */
static void case_select_track_refresh(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* 各轨参数各不同（P_LEVEL=0 / P_ATK=1）：p[] 换轨必须换值 */
    stub_engine_set_param(0, 0, 11);
    stub_engine_set_param(1, 0, 22);
    stub_engine_set_param(2, 0, 33);
    stub_engine_set_param(2, 1, 44);
    state_sync_from_engine(); /* 选轨 0：p 取轨 0 */
    state_get_copy(&s);
    check_ll("基线 p[0]=轨 0", s.p[0], 11);

    /* 选轨 2：**不调 sync**，投影立即换成轨 2 的值 */
    apply(CMD_SET_TRACK, 2, 0, 0);
    state_get_copy(&s);
    check_ll("选轨即换投影 p[0]", s.p[0], 33);
    check_ll("选轨即换投影 p[1]", s.p[1], 44);
    check_ll("选中轨字段", s.core.selected_track, 2);

    /* CMD_SELECT_TRACK 走同一路径（MIXER 卡点选） */
    apply(CMD_SELECT_TRACK, 1, 0, 0);
    state_get_copy(&s);
    check_ll("SELECT_TRACK 即换投影 p[0]", s.p[0], 22);

    /* 选回轨 0：投影回到轨 0 的值 */
    apply(CMD_SET_TRACK, 0, 0, 0);
    state_get_copy(&s);
    check_ll("选回轨 0 立即投影", s.p[0], 11);
}

/* ⑩ 全局参数：CMD_SET_GLOBAL 经引擎写入口落地并回读 g[]；G_BPM 同拍更新 core.bpm。 */
static void case_set_global(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* G_TUNE（id 3，F_INT -50..50）：值按 16 位补码下发，投影采纳引擎回读 */
    apply(CMD_SET_GLOBAL, 3, 0, (uint16_t)(int16_t)-20);
    check_ll("G_TUNE 一次 set_global", g_stub.set_global_calls, 1);
    check_ll("G_TUNE 原样下发 id", g_stub.last_global.id, 3);
    check_ll("G_TUNE 补码原样下发", g_stub.last_global.value, -20);
    state_get_copy(&s);
    check_ll("投影 g[3]", s.g[3], -20);
    check_ll("g[0] 不受影响", s.g[0], 90);

    /* G_BPM：core.bpm 与 g[0] 同拍跟随（不等下一拍 sync） */
    apply(CMD_SET_GLOBAL, 0, 0, 137);
    state_get_copy(&s);
    check_ll("G_BPM 落引擎", g_stub.last_global.value, 137);
    check_ll("core.bpm 同拍跟随", s.core.bpm, 137);
    check_ll("投影 g[0] 跟随", s.g[0], 137);

    /* 越界 id：不调引擎、不改投影 */
    uint32_t calls0 = g_stub.set_global_calls;
    apply(CMD_SET_GLOBAL, SLOOP_CORE_G_COUNT + 5u, 0, 1);
    check_ll("越界 id 不调引擎", g_stub.set_global_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("越界 id 不改投影", s.g[0], 137);
}

/* 越界/未知命令一律忽略，不调引擎、不改状态。 */
static void case_bounds(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_TOGGLE_STEP, 3, 0, 0); /* 鼓轨只读 */
    check_ll("鼓轨不写", g_stub.write_step_calls, 0);
    apply(CMD_TOGGLE_STEP, 0, 64, 0);
    check_ll("步越界不写", g_stub.write_step_calls, 0);
    apply(CMD_TOGGLE_STEP, 5, 0, 0);
    check_ll("轨越界不写", g_stub.write_step_calls, 0);
    check_ll("越界 toggle 连读都不做", g_stub.read_step_calls, 0);

    apply(CMD_NOTE_ON, 4, 0, 60);
    apply(CMD_NOTE_ON, 0, 0, 200);
    check_ll("note 越界不调引擎", g_stub.note_calls, 0);

    uint32_t mix0 = g_stub.set_mute_calls + g_stub.set_solo_calls + g_stub.select_calls;
    apply(CMD_MUTE, 9, 0, 0);
    apply(CMD_SOLO, 9, 0, 0);
    apply(CMD_SET_TRACK, 7, 0, 0);
    check_ll("越界混音命令不调引擎",
             (long long)(g_stub.set_mute_calls + g_stub.set_solo_calls + g_stub.select_calls - mix0), 0);
    state_get_copy(&s);
    for (uint32_t k = 0; k < 4; k++) {
        check_ll("越界 mute 不改", s.core.trk[k].mute, 0);
        check_ll("越界 solo 不改", s.core.trk[k].solo, 0);
    }
    check_ll("越界 SET_TRACK", s.core.selected_track, 0);

    edit_cmd_t unknown = { .type = (edit_cmd_type_t)99 };
    state_apply(&unknown);
    state_apply(NULL);
}

/* ⑫ 工程存储命令（P4-B Task 10）：返回码 → store_status 映射；槽号越界不调 API、
 * 不改 status；成功即整份刷新投影（一次窗口快照 + 一次参数回读 = 一次 sync 口径）。 */
static void case_store_project(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    g_stub.store_ret = ESP_OK;
    apply(CMD_PROJECT_SAVE, 0, 0, 0);
    check_ll("PROJ SAVE 调 API ×1", g_stub.store_calls, 1);
    check_ll("PROJ SAVE 槽号", g_stub.store_last_slot, 0);
    check_ll("PROJ SAVE 走 save 入口", g_stub.store_last_op, 0);
    state_get_copy(&s);
    check_ll("成功 → ok", s.store_status, APP_STORE_STATUS_OK);

    g_stub.store_ret = ESP_ERR_NOT_FOUND;
    apply(CMD_PROJECT_LOAD, 2, 0, 0);
    check_ll("PROJ LOAD 槽号", g_stub.store_last_slot, 2);
    check_ll("PROJ LOAD 走 load 入口", g_stub.store_last_op, 1);
    state_get_copy(&s);
    check_ll("空槽 → empty", s.store_status, APP_STORE_STATUS_EMPTY);

    g_stub.store_ret = ESP_ERR_INVALID_STATE;
    apply(CMD_PROJECT_ERASE, 3, 0, 0);
    check_ll("PROJ ERASE 槽号", g_stub.store_last_slot, 3);
    check_ll("PROJ ERASE 走 erase 入口", g_stub.store_last_op, 2);
    state_get_copy(&s);
    check_ll("走带中 → playing", s.store_status, APP_STORE_STATUS_PLAYING);

    /* 无效格式（对象存在但 any-known-format 都不匹配）与擦写失败都归 error */
    g_stub.store_ret = ESP_ERR_INVALID_ARG;
    apply(CMD_PROJECT_LOAD, 3, 0, 0);
    state_get_copy(&s);
    check_ll("无效格式 → error", s.store_status, APP_STORE_STATUS_ERROR);

    g_stub.store_ret = ESP_ERR_NOT_FINISHED;
    apply(CMD_PROJECT_SAVE, 1, 0, 0);
    state_get_copy(&s);
    check_ll("擦写失败 → error", s.store_status, APP_STORE_STATUS_ERROR);

    /* 槽号越界：不调 API、不改 status（先置一个可识别的 ok） */
    g_stub.store_ret = ESP_OK;
    apply(CMD_PROJECT_SAVE, 0, 0, 0);
    uint32_t calls0 = g_stub.store_calls;
    apply(CMD_PROJECT_SAVE, SLOOP_STORE_PROJECTS, 0, 0);
    apply(CMD_PROJECT_LOAD, SLOOP_STORE_PROJECTS + 7u, 0, 0);
    apply(CMD_PROJECT_ERASE, 99, 0, 0);
    check_ll("越界槽不调 API", g_stub.store_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("越界槽不改 status", s.store_status, APP_STORE_STATUS_OK);

    /* 失败不刷新投影、引擎真值下一拍由 sync 采纳 */
    g_stub.snap.bpm = 111;
    uint32_t rw0 = g_stub.read_window_calls;
    g_stub.store_ret = ESP_ERR_NOT_FOUND;
    apply(CMD_PROJECT_LOAD, 1, 0, 0);
    check_ll("失败不刷新投影", g_stub.read_window_calls - rw0, 0);
    state_get_copy(&s);
    check_ll("失败不采纳引擎值", s.core.bpm, 90);

    /* 成功 LOAD：整份刷新（窗口快照 ×1 + 参数 ×1），投影取引擎真值 */
    stub_engine_set_param(0, 0, 77);
    g_stub.store_ret = ESP_OK;
    rw0 = g_stub.read_window_calls;
    uint32_t rp0 = g_stub.read_params_calls;
    apply(CMD_PROJECT_LOAD, 0, 0, 0);
    check_ll("LOAD 成功刷新一次（窗口快照）", g_stub.read_window_calls - rw0, 1);
    check_ll("LOAD 成功刷新一次（参数）", g_stub.read_params_calls - rp0, 1);
    state_get_copy(&s);
    check_ll("LOAD 后投影 bpm=引擎", s.core.bpm, 111);
    check_ll("LOAD 后投影 p[0]=引擎", s.p[0], 77);
}

/* ⑬ 用户预置命令：槽号/轨号透传；鼓轨（INVALID_ARG 且轨为鼓轨）→ drum，其余
 * INVALID_ARG → error；越界槽/轨不调 API、不改 status；LOAD 成功一次整份刷新。 */
static void case_store_preset(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* STORE 目标 = 选中轨：鼓轨时 API 回 INVALID_ARG ⇒ drum */
    apply(CMD_SET_TRACK, 3, 0, 0);
    g_stub.store_ret = ESP_ERR_INVALID_ARG;
    apply(CMD_PRESET_STORE, 0, 0, 0);
    check_ll("PRESET STORE 槽号", g_stub.store_last_slot, 0);
    check_ll("PRESET STORE 走 store 入口", g_stub.store_last_op, 0);
    state_get_copy(&s);
    check_ll("鼓轨 STORE → drum", s.store_status, APP_STORE_STATUS_DRUM);

    /* 非鼓轨的同码 ⇒ error（drum 只看轨别，不看返回码本身） */
    apply(CMD_SET_TRACK, 0, 0, 0);
    apply(CMD_PRESET_STORE, 1, 0, 0);
    state_get_copy(&s);
    check_ll("一般无效参数 → error", s.store_status, APP_STORE_STATUS_ERROR);

    /* LOAD 的轨号来自 b：b=3（鼓轨）⇒ drum；b 原样透传 */
    g_stub.store_ret = ESP_ERR_INVALID_ARG;
    apply(CMD_PRESET_LOAD, 2, 3, 0);
    check_ll("PRESET LOAD 槽号", g_stub.store_last_slot, 2);
    check_ll("PRESET LOAD 轨号透传", g_stub.store_last_track, 3);
    check_ll("PRESET LOAD 走 load 入口", g_stub.store_last_op, 1);
    state_get_copy(&s);
    check_ll("LOAD 鼓轨 → drum", s.store_status, APP_STORE_STATUS_DRUM);

    g_stub.store_ret = ESP_OK;
    apply(CMD_PRESET_ERASE, 5, 0, 0);
    check_ll("PRESET ERASE 槽号", g_stub.store_last_slot, 5);
    check_ll("PRESET ERASE 走 erase 入口", g_stub.store_last_op, 2);
    state_get_copy(&s);
    check_ll("ERASE 成功 → ok", s.store_status, APP_STORE_STATUS_OK);

    /* 越界：槽号 ≥ 32、LOAD 轨号 ≥ 4 → 不调 API、不改 status */
    uint32_t calls0 = g_stub.store_calls;
    apply(CMD_PRESET_STORE, SLOOP_STORE_PRESETS, 0, 0);
    apply(CMD_PRESET_LOAD, 0, APP_STATE_TRACKS, 0);
    apply(CMD_PRESET_ERASE, 99, 0, 0);
    check_ll("越界槽/轨不调 API", g_stub.store_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("越界不改 status", s.store_status, APP_STORE_STATUS_OK);

    /* 成功 LOAD：一次整份刷新（窗口快照 ×1 + 参数 ×1） */
    g_stub.snap.bpm = 123;
    uint32_t rw0 = g_stub.read_window_calls;
    uint32_t rp0 = g_stub.read_params_calls;
    apply(CMD_PRESET_LOAD, 3, 1, 0);
    check_ll("PRESET LOAD 刷新一次（窗口快照）", g_stub.read_window_calls - rw0, 1);
    check_ll("PRESET LOAD 刷新一次（参数）", g_stub.read_params_calls - rp0, 1);
    state_get_copy(&s);
    check_ll("PRESET LOAD 后投影取引擎真值", s.core.bpm, 123);
}

/* ⑭ FM6 银行命令：PUT 取**选中轨**的 live patch（bank_current）后整槽写；
 * 选中鼓轨没有 patch ⇒ drum 且不调存储 API；越界槽不调 API、不改 status。 */
static void case_store_bank(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_TRACK, 1, 0, 0);
    g_stub.store_ret = ESP_OK;
    apply(CMD_BANK_PUT, 4, 0, 0);
    check_ll("BANK PUT 调 current ×1", g_stub.bank_current_calls, 1);
    check_ll("BANK PUT 调 put ×1", g_stub.bank_put_calls, 1);
    check_ll("BANK PUT 槽号", g_stub.store_last_slot, 4);
    check_ll("BANK PUT 走 put 入口", g_stub.store_last_op, 0);
    check_ll("BANK PUT 用选中轨的 patch", g_stub.last_bank_put[0], 0xA1);
    state_get_copy(&s);
    check_ll("BANK PUT 成功 → ok", s.store_status, APP_STORE_STATUS_OK);

    apply(CMD_BANK_ERASE, 26, 0, 0);
    check_ll("BANK ERASE 槽号", g_stub.store_last_slot, 26);
    check_ll("BANK ERASE 走 erase 入口", g_stub.store_last_op, 2);
    state_get_copy(&s);
    check_ll("BANK ERASE 成功 → ok", s.store_status, APP_STORE_STATUS_OK);

    /* 选中鼓轨：fm6_patch 不存在 ⇒ drum（不调 current/put） */
    apply(CMD_SET_TRACK, 3, 0, 0);
    uint32_t cur0 = g_stub.bank_current_calls;
    uint32_t put0 = g_stub.bank_put_calls;
    uint32_t calls0 = g_stub.store_calls;
    apply(CMD_BANK_PUT, 0, 0, 0);
    check_ll("鼓轨 PUT 不调 current", g_stub.bank_current_calls - cur0, 0);
    check_ll("鼓轨 PUT 不调存储 API", g_stub.store_calls - calls0, 0);
    check_ll("鼓轨 PUT 不调 put", g_stub.bank_put_calls - put0, 0);
    state_get_copy(&s);
    check_ll("鼓轨 PUT → drum", s.store_status, APP_STORE_STATUS_DRUM);

    /* 越界槽（≥27）：不调 API、不改 status */
    apply(CMD_SET_TRACK, 0, 0, 0);
    calls0 = g_stub.store_calls;
    apply(CMD_BANK_PUT, SLOOP_STORE_BANK_SLOTS, 0, 0);
    apply(CMD_BANK_ERASE, SLOOP_STORE_BANK_SLOTS + 5u, 0, 0);
    check_ll("越界槽不调 API", g_stub.store_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("越界不改 status", s.store_status, APP_STORE_STATUS_DRUM);
}

/* ⑮ 页 id 扩容：FILE/SONG/SYNTH 之后，P4-E Task 6 再追加 SYSTEM（14）；P4-F Task 4
 * 把 EDIT 组的 chip 页 MOD/SCALE/VOICE 追加在末尾（15..17），TOOLS（18），5B-3 的 DEVICE
 * （19），5D-1a 的 SEQUENCER（20），5D-2 的 LIVE（21），容量 22——新 id 都排在最后，既有页 id 不变；参数页 id 段
 * （GLOBAL..SAMPLE）仍连续（越界写被拒的口径不变）。5D-2 Task 6 退役 PLAY（0）与 TRANSPORT（3）：
 * 枚举值保留为空位 id（不注册任何页面），页数字节仍是 22。 */
static void case_page_ids(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    check_ll("APP_STATE_PAGES", APP_STATE_PAGES, 24);
    check_ll("PROJECTS id", APP_PAGE_PROJECTS, 9);
    check_ll("PRESETS id", APP_PAGE_PRESETS, 10);
    check_ll("SONG id", APP_PAGE_SONG, 11);
    check_ll("DSYN id", APP_PAGE_DSYN, 12);
    check_ll("FM6P id", APP_PAGE_FM6P, 13);
    check_ll("SYSTEM id", APP_PAGE_SYSTEM, 14);
    check_ll("MOD id", APP_PAGE_MOD, 15);
    check_ll("SCALE id", APP_PAGE_SCALE, 16);
    check_ll("VOICE id", APP_PAGE_VOICE, 17);
    check_ll("TOOLS id", APP_PAGE_TOOLS, 18);
    check_ll("DEVICE id", APP_PAGE_DEVICE, 19);
    check_ll("SEQUENCER id（5D-1a，追加在末尾）", APP_PAGE_SEQUENCER, 20);
    check_ll("LIVE id（5D-2，追加在末尾）", APP_PAGE_LIVE, 21);
    check_ll("PATTERNS id（5E-5 Task 24，追加在末尾）", APP_PAGE_PATTERNS, 22);
    check_ll("RECORDER id（占位常量，Task 31 才注册）", APP_PAGE_RECORDER, 23);
    check_ll("末页 id + 1 = 页数", APP_PAGE_RECORDER + 1, APP_STATE_PAGES);
    check_ll("PLAY 页 id 保留为空位（5D-2 Task 6 退役，后续页 id 不移位）", APP_PAGE_PLAY, 0);
    check_ll("TRANSPORT 页 id 保留为空位（5D-2 Task 6 退役，后续页 id 不移位）", APP_PAGE_TRANSPORT, 3);
    check_ll("STEP 页 id 保留为空位（5D-1b 退役）", APP_PAGE_STEP, 2);
    check_ll("SOUND 页沿用 ANALOG 的 id", APP_PAGE_ANALOG, 6);
    check_ll("FM6 页 id 保留为空位（不注册；既有 id 不移位）", APP_PAGE_FM6, 7);
    check_ll("APP_PAGE_FM6 不是任何已注册页（≠ SOUND）", APP_PAGE_FM6 != APP_PAGE_ANALOG, 1);
    state_set_page(APP_PAGE_SONG);
    state_get_copy(&s);
    check_ll("新页可设", s.page, APP_PAGE_SONG);
    state_set_page(APP_PAGE_FM6P);
    state_get_copy(&s);
    check_ll("SYNTH 页可设", s.page, APP_PAGE_FM6P);
    state_set_page(APP_PAGE_SYSTEM);
    state_get_copy(&s);
    check_ll("SYSTEM 页可设", s.page, APP_PAGE_SYSTEM);
    state_set_page(APP_PAGE_MOD);
    state_get_copy(&s);
    check_ll("MOD 页可设", s.page, APP_PAGE_MOD);
    state_set_page(APP_PAGE_VOICE);
    state_get_copy(&s);
    check_ll("VOICE 页可设", s.page, APP_PAGE_VOICE);
    state_set_page(APP_PAGE_DEVICE);
    state_get_copy(&s);
    check_ll("DEVICE 页可设", s.page, APP_PAGE_DEVICE);
    state_set_page(APP_PAGE_SEQUENCER);
    state_get_copy(&s);
    check_ll("SEQUENCER 页可设", s.page, APP_PAGE_SEQUENCER);
    state_set_page(APP_PAGE_LIVE);
    state_get_copy(&s);
    check_ll("LIVE 页可设（最后一个合法 id）", s.page, APP_PAGE_LIVE);
    state_set_page(APP_STATE_PAGES);
    state_get_copy(&s);
    check_ll("越界页仍被拒", s.page, APP_PAGE_LIVE);
}

static void apply_step_edit(const sloop_step_edit_t *edit)
{
    edit_cmd_t cmd = { .type = CMD_STEP_EDIT, .p = edit };
    state_apply(&cmd);
}

static void apply_lock(edit_cmd_type_t type, uint32_t track, uint32_t step,
                       uint32_t param, int16_t value)
{
    edit_cmd_t cmd = { .type = type, .a = track, .b = step, .n = param,
                       .v = (uint16_t)value };
    state_apply(&cmd);
}

/* STEP_EDIT 必须透传包含 op 的整个 POD；成功后同一 state_apply 内重取详细窗口。 */
static void case_seq_step_edit_projection(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_WINDOW, 1, 16, 16);
    g_stub.step[1][17] = (sloop_step_t){
        .n = 2, .note = { 61, 65, 0, 0 }, .vel = 93, .time = 0,
        .flags = 0x29, .lvl = 0x1b, .rat = 0x0e, .micro = -17, .fill = 2,
    };
    const sloop_step_edit_t edit = {
        .track = 1, .step = 17, .index = 2, .target = 29,
        .value = -123, .op = SEQ_STEP_NOTE_MOVE,
    };
    uint32_t calls0 = g_stub.seq_step_edit_calls;
    uint32_t reads0 = g_stub.read_window_calls;
    apply_step_edit(&edit);
    check_ll("STEP_EDIT 调用 ×1", g_stub.seq_step_edit_calls - calls0, 1);
    CHECK(memcmp(&g_stub.last_step_edit, &edit, sizeof(edit)) == 0);
    check_ll("成功同拍重取窗口", g_stub.read_window_calls - reads0, 1);
    state_get_copy(&s);
    check_ll("STEP_EDIT 成功状态", s.seq_status, SEQ_STATUS_OK);
    CHECK(memcmp(&s.core.step[1][1], &g_stub.step[1][17], sizeof(g_stub.step[1][17])) == 0);
    check_ll("详细投影 lvl", s.core.step[1][1].lvl, 0x1b);
    check_ll("详细投影 rat", s.core.step[1][1].rat, 0x0e);
    check_ll("详细投影 micro", s.core.step[1][1].micro, -17);
    check_ll("详细投影 fill", s.core.step[1][1].fill, 2);

    calls0 = g_stub.seq_step_edit_calls;
    const sloop_step_edit_t bad_track = { .track = 4, .step = 0, .op = SEQ_STEP_CLEAR };
    const sloop_step_edit_t bad_step = { .track = 0, .step = 64, .op = SEQ_STEP_CLEAR };
    const sloop_step_edit_t bad_op = { .track = 0, .step = 0, .op = (sloop_step_op_t)99 };
    apply_step_edit(&bad_track);
    apply_step_edit(&bad_step);
    apply_step_edit(&bad_op);
    apply_step_edit(NULL);
    check_ll("非法 STEP_EDIT 不调引擎", g_stub.seq_step_edit_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("非法 STEP_EDIT → invalid", s.seq_status, SEQ_STATUS_INVALID);
}

/* PATTERN 与 micro/fill 的标量字段原样下发，负 arg/value 按有符号值还原。 */
static void case_seq_pattern_micro_fill(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_PATTERN, 2, SEQ_PATTERN_TRANSPOSE, (uint16_t)(int16_t)-7);
    check_ll("PATTERN 调用", g_stub.seq_pattern_calls, 1);
    check_ll("PATTERN track", g_stub.last_pattern_track, 2);
    check_ll("PATTERN op", g_stub.last_pattern_op, SEQ_PATTERN_TRANSPOSE);
    check_ll("PATTERN 负 arg", g_stub.last_pattern_arg, -7);

    apply(CMD_SET_MICRO, 1, 5, (uint16_t)(int16_t)-32);
    check_ll("MICRO 调用", g_stub.seq_micro_calls, 1);
    check_ll("MICRO track", g_stub.last_seq_track, 1);
    check_ll("MICRO step", g_stub.last_seq_step, 5);
    check_ll("MICRO value", g_stub.last_seq_value, -32);
    apply(CMD_SET_FILL, 1, 5, 2);
    check_ll("FILL 调用", g_stub.seq_fill_calls, 1);
    check_ll("FILL value", g_stub.last_seq_value, 2);
    state_get_copy(&s);
    check_ll("micro 同拍投影", s.core.step[1][5].micro, -32);
    check_ll("fill 同拍投影", s.core.step[1][5].fill, 2);
    check_ll("标量命令成功状态", s.seq_status, SEQ_STATUS_OK);

    uint32_t calls0 = g_stub.seq_pattern_calls + g_stub.seq_micro_calls + g_stub.seq_fill_calls;
    apply(CMD_PATTERN, 4, SEQ_PATTERN_CLEAR, 0);
    apply(CMD_PATTERN, 0, 99, 0);
    apply(CMD_SET_MICRO, 0, 64, 0);
    apply(CMD_SET_FILL, 4, 0, 0);
    check_ll("非法 pattern/micro/fill 不调引擎",
             g_stub.seq_pattern_calls + g_stub.seq_micro_calls + g_stub.seq_fill_calls - calls0, 0);
}

/* LOCK SET/DEL 使用 n=param、v=value；所有公开返回码在 seq_status 中可区分。 */
static void case_seq_lock_and_status(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply_lock(CMD_LOCK_SET, 2, 9, 29, -300);
    check_ll("LOCK SET 调用", g_stub.seq_lock_set_calls, 1);
    check_ll("LOCK SET track", g_stub.last_seq_track, 2);
    check_ll("LOCK SET step", g_stub.last_seq_step, 9);
    check_ll("LOCK SET param", g_stub.last_seq_param, 29);
    check_ll("LOCK SET value", g_stub.last_seq_value, -300);
    check_ll("LOCK SET 落后端", g_stub.lock_present[2][9], 1);
    apply_lock(CMD_LOCK_DEL, 2, 9, SLOOP_CORE_P_COUNT, 0);
    check_ll("LOCK DEL 调用", g_stub.seq_lock_del_calls, 1);
    check_ll("LOCK DEL clear-step param", g_stub.last_seq_param, SLOOP_CORE_P_COUNT);
    check_ll("LOCK DEL 清后端", g_stub.lock_present[2][9], 0);

    const struct { esp_err_t ret; uint8_t status; } results[] = {
        { ESP_ERR_NOT_FOUND, SEQ_STATUS_NOT_FOUND },
        { ESP_ERR_INVALID_ARG, SEQ_STATUS_INVALID },
        { ESP_ERR_NO_MEM, SEQ_STATUS_FULL },
        { ESP_ERR_NOT_ALLOWED, SEQ_STATUS_BLOCKED },
        { ESP_ERR_INVALID_STATE, SEQ_STATUS_FROZEN },
        { ESP_FAIL, SEQ_STATUS_ERROR },
    };
    for (uint32_t i = 0; i < sizeof(results) / sizeof(results[0]); i++) {
        g_stub.seq_ret = results[i].ret;
        uint32_t reads0 = g_stub.read_window_calls;
        apply_lock(CMD_LOCK_SET, 0, 0, 1, 10);
        state_get_copy(&s);
        check_ll("LOCK 错误状态逐项映射", s.seq_status, results[i].status);
        check_ll("失败不刷新投影", g_stub.read_window_calls - reads0, 0);
    }
    g_stub.seq_ret = ESP_OK;

    uint32_t calls0 = g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls;
    apply_lock(CMD_LOCK_SET, 4, 0, 0, 0);
    apply_lock(CMD_LOCK_SET, 0, 64, 0, 0);
    apply_lock(CMD_LOCK_SET, 0, 0, SLOOP_CORE_P_COUNT, 0);
    apply_lock(CMD_LOCK_DEL, 0, 0, SLOOP_CORE_P_COUNT + 1u, 0);
    check_ll("非法 lock 不调引擎", g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("非法 lock → invalid", s.seq_status, SEQ_STATUS_INVALID);
}

/* 原始鼓步按同步 POD 写入，只改鼓后端与同拍聚合投影，不触碰任何合成步。 */
static void case_seq_drum_write(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    g_stub.step[0][7] = (sloop_step_t){
        .n = 1, .note = { 60, 0, 0, 0 }, .vel = 100, .time = 0,
        .flags = 0x08, .lvl = 1, .rat = 2, .micro = -4, .fill = 1,
    };
    const sloop_step_t before = g_stub.step[0][7];
    const sloop_dstep_t drum = {
        .on = { 0x29, 0x02 }, .lvl = { 0xe4, 0, 0, 0 }, .rat = { 0x1b, 0, 0, 0 },
    };
    edit_cmd_t cmd = { .type = CMD_DRUM_STEP_WRITE, .b = 7, .p = &drum };
    uint32_t reads0 = g_stub.read_window_calls;
    state_apply(&cmd);
    check_ll("DRUM_STEP_WRITE 调用", g_stub.seq_dstep_write_calls, 1);
    CHECK(memcmp(&g_stub.last_dstep, &drum, sizeof(drum)) == 0);
    check_ll("DRUM_STEP_WRITE step", g_stub.last_seq_step, 7);
    check_ll("鼓写同拍刷新窗口", g_stub.read_window_calls - reads0, 1);
    CHECK(memcmp(&g_stub.step[0][7], &before, sizeof(before)) == 0);
    state_get_copy(&s);
    check_ll("鼓聚合 on", s.core.dstep[7].on, 1);
    check_ll("鼓聚合 lvl", s.core.dstep[7].lvl, 3);
    check_ll("鼓聚合 rat", s.core.dstep[7].rat, 3);
    check_ll("鼓写成功状态", s.seq_status, SEQ_STATUS_OK);

    uint32_t calls0 = g_stub.seq_dstep_write_calls;
    cmd.p = NULL;
    state_apply(&cmd);
    cmd.p = &drum;
    cmd.b = 64;
    state_apply(&cmd);
    check_ll("非法鼓写不调引擎", g_stub.seq_dstep_write_calls - calls0, 0);
}

/* 录音 / fill / 鼓演奏 / 物理 PLAY 命令：透传 seq adapter；越界不调引擎。
 * DRUM_HIT 绝不回落合成轨 0（不调 note 入口）；物理 PLAY 不冒充 API play。 */
static void case_rec_and_drum_commands(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_REC_TOGGLE, 0, 0, 0);
    check_ll("REC TOGGLE 调 adapter", g_stub.rec_toggle_calls, 1);
    state_get_copy(&s);
    check_ll("REC TOGGLE 成功 → ok", s.seq_status, SEQ_STATUS_OK);

    g_stub.rec.state = SEQ_REC_ARMED;
    g_stub.rec.track = 2;
    apply(CMD_REC_TOGGLE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("REC 命令后同拍投影状态", s.rec.state, SEQ_REC_ARMED);
    check_ll("REC 命令后同拍投影轨", s.rec.track, 2);

    apply(CMD_REC_CONFIG, 1, 0, 1);
    check_ll("REC CONFIG 调 adapter", g_stub.rec_config_calls, 1);
    check_ll("REC CONFIG quant", g_stub.rec_last_quant, 1);
    check_ll("REC CONFIG tempo", g_stub.rec_last_tempo, 0);
    check_ll("REC CONFIG count", g_stub.rec_last_count, 1);
    uint32_t calls0 = g_stub.rec_config_calls;
    apply(CMD_REC_CONFIG, 2, 0, 0);
    apply(CMD_REC_CONFIG, 0, 2, 0);
    apply(CMD_REC_CONFIG, 0, 0, 2);
    check_ll("REC CONFIG 超宽不调 adapter", g_stub.rec_config_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("REC CONFIG 超宽 → invalid", s.seq_status, SEQ_STATUS_INVALID);

    apply(CMD_FILL_CONTROL, 1, 1, 0);
    check_ll("FILL held 透传", g_stub.fill_last_held, 1);
    check_ll("FILL next 透传", g_stub.fill_last_next, 1);
    calls0 = g_stub.fill_control_calls;
    apply(CMD_FILL_CONTROL, 2, 0, 0);
    apply(CMD_FILL_CONTROL, 0, 2, 0);
    check_ll("FILL 超宽不调 adapter", g_stub.fill_control_calls - calls0, 0);

    uint32_t notes0 = g_stub.note_calls;
    apply(CMD_DRUM_HIT, 15, 0, 127);
    check_ll("DRUM HIT lane", g_stub.drum_last_lane, 15);
    check_ll("DRUM HIT velocity", g_stub.drum_last_vel, 127);
    check_ll("DRUM HIT 不回落合成轨", g_stub.note_calls - notes0, 0);
    calls0 = g_stub.drum_hit_calls;
    apply(CMD_DRUM_HIT, 16, 0, 100);
    apply(CMD_DRUM_HIT, 0, 0, 128);
    check_ll("DRUM HIT 越界不调 adapter", g_stub.drum_hit_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("DRUM HIT 越界 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    apply(CMD_DRUM_HIT, 3, 0, 0);
    check_ll("DRUM HIT velocity 0 = 松开透传", g_stub.drum_last_vel, 0);

    apply(CMD_PLAY_BUTTON, 1, 0, 0);
    check_ll("PLAY BUTTON down 透传", g_stub.play_button_last_down, 1);
    apply(CMD_PLAY_BUTTON, 0, 0, 0);
    check_ll("PLAY BUTTON up 透传", g_stub.play_button_last_down, 0);
    check_ll("PLAY BUTTON 不冒充 API play", g_stub.play_calls, 0);
    state_get_copy(&s);
    check_ll("PLAY BUTTON 不直接改写 playing 投影（下一拍 sync 取引擎真值）", s.core.playing, 0);
}

/* sync 把录音快照整份拷进 AppState（一次性 take 结果由快照消费，见 sloop_seq.h）。 */
static void case_rec_sync_projection(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    g_stub.rec.state = SEQ_REC_FREE_TAKE;
    g_stub.rec.track = 3;
    g_stub.rec.quant_off = 1;
    g_stub.rec.tempo_mode = 1;
    g_stub.rec.count_mode = 1;
    g_stub.rec.take_bars = 0xFF;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 拷贝 rec.state", s.rec.state, SEQ_REC_FREE_TAKE);
    check_ll("sync 拷贝 rec.track", s.rec.track, 3);
    check_ll("sync 拷贝 rec.quant", s.rec.quant_off, 1);
    check_ll("sync 拷贝 rec.tempo", s.rec.tempo_mode, 1);
    check_ll("sync 拷贝 rec.count", s.rec.count_mode, 1);
    check_ll("sync 拷贝 rec.take_bars", s.rec.take_bars, 0xFF);
}

/* init、外部 sync 与 LOAD 的选轨变化都对齐焦点；单纯移动焦点不被下一拍覆盖。 */
static void case_external_selection_focus(void)
{
    stub_engine_reset();
    g_stub.snap.selected_track = 2;
    state_init();
    app_state_t s;
    state_get_copy(&s);
    check_ll("init 焦点跟随外部选中轨", s.focus_track, 2);

    state_set_focus(1, 4);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("选中轨不变时保留独立焦点", s.focus_track, 1);

    g_stub.snap.selected_track = 3;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("外部选中轨变化同步焦点", s.focus_track, 3);
    check_ll("外部选中轨投影", s.core.selected_track, 3);

    g_stub.store_ret = ESP_ERR_NOT_FOUND;
    g_stub.snap.selected_track = 0;
    apply(CMD_PROJECT_LOAD, 0, 0, 0);
    state_get_copy(&s);
    check_ll("失败 LOAD 不改焦点", s.focus_track, 3);

    g_stub.store_ret = ESP_OK;
    g_stub.snap.selected_track = 1;
    apply(CMD_PROJECT_LOAD, 0, 0, 0);
    state_get_copy(&s);
    check_ll("成功 LOAD 对齐焦点", s.focus_track, 1);
    check_ll("成功 LOAD 对齐选中轨", s.core.selected_track, 1);

    g_stub.snap.selected_track = 2;
    apply(CMD_SET_WINDOW, 1, 16, 16);
    state_get_copy(&s);
    check_ll("SET_WINDOW 消费外部选轨时也同步焦点", s.focus_track, 2);
    check_ll("SET_WINDOW 采纳外部选中轨", s.core.selected_track, 2);
}

static void case_seq_frozen_and_range(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    g_stub.seq_frozen = true;
    apply(CMD_TOGGLE_STEP, 0, 0, 0);
    state_get_copy(&s);
    check_ll("冻结 toggle-ON → frozen", s.seq_status, SEQ_STATUS_FROZEN);
    check_ll("冻结 toggle-ON 不读步", g_stub.read_step_calls, 0);
    check_ll("冻结 toggle-ON 不写步", g_stub.write_step_calls, 0);

    apply(CMD_ERASE_NOTE, 0, 0, 60);
    state_get_copy(&s);
    check_ll("冻结 erase → frozen", s.seq_status, SEQ_STATUS_FROZEN);
    check_ll("冻结 erase 不调引擎", g_stub.seq_step_edit_calls, 0);

    apply(CMD_REC_TOGGLE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("冻结 REC toggle → frozen", s.seq_status, SEQ_STATUS_FROZEN);
    apply(CMD_DRUM_HIT, 0, 0, 100);
    state_get_copy(&s);
    check_ll("冻结鼓 hit → frozen", s.seq_status, SEQ_STATUS_FROZEN);

    g_stub.seq_frozen = false;
    apply(CMD_SET_MICRO, 0, 0, (uint16_t)(int16_t)250);
    state_get_copy(&s);
    check_ll("MICRO 超宽 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    check_ll("MICRO 超宽不调引擎", g_stub.seq_micro_calls, 0);
    apply(CMD_SET_FILL, 0, 0, 258);
    state_get_copy(&s);
    check_ll("FILL 超宽 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    check_ll("FILL 超宽不调引擎", g_stub.seq_fill_calls, 0);
}

/* P4-C Task 8：sections / quick chain / SONG 命令与投影。状态层只校验公共边界、
 * 透传 POD 并按返回码写 seq_status；UI 不读上游全局（song 快照由 sync/命令刷新）。 */
static void case_song_section_chain(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    check_ll("init 读歌曲快照", g_stub.song_read_calls, 1);
    g_stub.song_snap.enabled = 1;
    g_stub.song_snap.running = 1;
    g_stub.song_snap.index = 1;
    g_stub.song_snap.bar = 2;
    g_stub.song_snap.ready = 0x7;
    g_stub.song_snap.live = 3;
    g_stub.song_snap.dirty = 1;
    g_stub.song_snap.chain_count = 2;
    g_stub.song_snap.srec = 1;
    g_stub.song_snap.config.count = 3;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 拷贝 song.enabled", s.song.enabled, 1);
    check_ll("sync 拷贝 song.running", s.song.running, 1);
    check_ll("sync 拷贝 song.index", s.song.index, 1);
    check_ll("sync 拷贝 song.bar", s.song.bar, 2);
    check_ll("sync 拷贝 song.ready", s.song.ready, 0x7);
    check_ll("sync 拷贝 song.live", s.song.live, 3);
    check_ll("sync 拷贝 song.dirty", s.song.dirty, 1);
    check_ll("sync 拷贝 song.chain_count", s.song.chain_count, 2);
    check_ll("sync 拷贝 song.srec", s.song.srec, 1);
    check_ll("sync 拷贝 song.config.count", s.song.config.count, 3);
    g_stub.song_snap.enabled = 0;
    g_stub.song_snap.running = 0;

    /* section store/load/erase/request：成功同拍刷新 song 快照 */
    uint32_t reads = g_stub.song_read_calls;
    apply(CMD_SECTION_STORE, 2, 0, 0);
    check_ll("SECTION STORE 透传 slot", g_stub.section_last_slot, 2);
    check_ll("SECTION STORE 透传 op", g_stub.section_last_op, 0);
    check_ll("SECTION STORE 成功刷新快照", g_stub.song_read_calls, reads + 1);
    state_get_copy(&s);
    check_ll("SECTION STORE → ok", s.seq_status, SEQ_STATUS_OK);
    reads = g_stub.song_read_calls;
    apply(CMD_SECTION_LOAD, 1, 0, 0);
    check_ll("SECTION LOAD op", g_stub.section_last_op, 1);
    check_ll("SECTION LOAD 成功刷新快照", g_stub.song_read_calls, reads + 1);
    apply(CMD_SECTION_ERASE, 3, 0, 0);
    check_ll("SECTION ERASE op", g_stub.section_last_op, 2);
    apply(CMD_SECTION_REQUEST, 0, 0, 0);
    check_ll("SECTION REQUEST op", g_stub.section_last_op, 3);
    uint32_t calls0 = g_stub.section_calls;
    apply(CMD_SECTION_STORE, 4, 0, 0);
    apply(CMD_SECTION_REQUEST, 4, 0, 0);
    check_ll("SECTION 槽号越界不调 adapter", g_stub.section_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("SECTION 槽号越界 → invalid", s.seq_status, SEQ_STATUS_INVALID);

    /* 返回码映射：playing/blocked 与 frozen 分开；未就绪 → error */
    g_stub.section_ret = ESP_ERR_NOT_ALLOWED;
    apply(CMD_SECTION_LOAD, 0, 0, 0);
    state_get_copy(&s);
    check_ll("SECTION 播放中 → blocked", s.seq_status, SEQ_STATUS_BLOCKED);
    g_stub.section_ret = ESP_ERR_NOT_FOUND;
    apply(CMD_SECTION_LOAD, 1, 0, 0);
    state_get_copy(&s);
    check_ll("SECTION 空槽 → not_found", s.seq_status, SEQ_STATUS_NOT_FOUND);
    g_stub.seq_frozen = true;
    g_stub.section_ret = ESP_ERR_INVALID_STATE;
    apply(CMD_SECTION_LOAD, 0, 0, 0);
    state_get_copy(&s);
    check_ll("SECTION 冻结 → frozen", s.seq_status, SEQ_STATUS_FROZEN);
    g_stub.seq_frozen = false;
    apply(CMD_SECTION_LOAD, 0, 0, 0);
    state_get_copy(&s);
    check_ll("SECTION 存储未就绪 → error", s.seq_status, SEQ_STATUS_ERROR);
    g_stub.section_ret = ESP_OK;

    /* quick chain：begin 单值、commit POD 数组、cancel = count 0 */
    apply(CMD_CHAIN_BEGIN, 2, 0, 0);
    check_ll("CHAIN BEGIN 透传首项", g_stub.chain_last_first, 2);
    const uint8_t scenes[] = {2, 0, 1};
    edit_cmd_t c = {.type = CMD_CHAIN_COMMIT, .p = scenes, .n = 3};
    state_apply(&c);
    check_ll("CHAIN COMMIT 透传项数", g_stub.chain_last_count, 3);
    check_ll("CHAIN COMMIT 首项", g_stub.chain_last_scenes[0], 2);
    check_ll("CHAIN COMMIT 次项", g_stub.chain_last_scenes[1], 0);
    check_ll("CHAIN COMMIT 末项", g_stub.chain_last_scenes[2], 1);
    state_get_copy(&s);
    check_ll("CHAIN COMMIT → ok", s.seq_status, SEQ_STATUS_OK);
    apply(CMD_CHAIN_CANCEL, 0, 0, 0);
    check_ll("CHAIN CANCEL = commit count 0", g_stub.chain_last_count, 0);
    calls0 = g_stub.chain_begin_calls;
    apply(CMD_CHAIN_BEGIN, 4, 0, 0);
    check_ll("CHAIN BEGIN 槽号越界不调 adapter", g_stub.chain_begin_calls - calls0, 0);
    c.p = NULL;
    c.n = 2;
    calls0 = g_stub.chain_commit_calls;
    state_apply(&c);
    check_ll("CHAIN COMMIT 空数组不调 adapter", g_stub.chain_commit_calls - calls0, 0);
    g_stub.chain_ret = ESP_ERR_NOT_ALLOWED;
    apply(CMD_CHAIN_BEGIN, 0, 0, 0);
    state_get_copy(&s);
    check_ll("CHAIN 播放中（SONG）→ blocked", s.seq_status, SEQ_STATUS_BLOCKED);
    g_stub.chain_ret = ESP_OK;

    /* SONG MODE / REC / SET */
    apply(CMD_SONG_MODE, 1, 0, 0);
    check_ll("SONG MODE 透传", g_stub.song_mode_last, 1);
    apply(CMD_SONG_MODE, 0, 0, 0);
    check_ll("SONG MODE 关", g_stub.song_mode_last, 0);
    calls0 = g_stub.song_mode_calls;
    apply(CMD_SONG_MODE, 2, 0, 0);
    check_ll("SONG MODE 越界不调 adapter", g_stub.song_mode_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("SONG MODE 越界 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    apply(CMD_SONG_REC, 0, 0, 0);
    check_ll("SONG REC 调 adapter", g_stub.song_rec_calls, 1);
    g_stub.song_ret = ESP_ERR_NOT_ALLOWED;
    apply(CMD_SONG_REC, 0, 0, 0);
    state_get_copy(&s);
    check_ll("SONG REC 走带中 → blocked", s.seq_status, SEQ_STATUS_BLOCKED);
    g_stub.song_ret = ESP_OK;

    sloop_song_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.count = 2;
    cfg.loop = 1;
    cfg.entry[0].scene = 0;
    cfg.entry[0].bars = 2;
    cfg.entry[1].scene = 1;
    cfg.entry[1].bars = 3;
    edit_cmd_t set = {.type = CMD_SONG_SET, .p = &cfg};
    reads = g_stub.song_read_calls;
    state_apply(&set);
    check_ll("SONG SET 调存储入口", g_stub.song_set_calls, 1);
    check_ll("SONG SET 透传 count", g_stub.song_set_last.count, 2);
    check_ll("SONG SET 透传 loop", g_stub.song_set_last.loop, 1);
    check_ll("SONG SET 透传 entry", g_stub.song_set_last.entry[1].bars, 3);
    check_ll("SONG SET 成功刷新快照", g_stub.song_read_calls, reads + 1);
    state_get_copy(&s);
    check_ll("SONG SET → ok", s.seq_status, SEQ_STATUS_OK);
    calls0 = g_stub.song_set_calls;
    edit_cmd_t null_set = {.type = CMD_SONG_SET, .p = NULL};
    state_apply(&null_set);
    check_ll("SONG SET 空载荷不调存储", g_stub.song_set_calls - calls0, 0);
    state_get_copy(&s);
    check_ll("SONG SET 空载荷 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    g_stub.store_ret = ESP_ERR_INVALID_ARG;
    state_apply(&set);
    state_get_copy(&s);
    check_ll("SONG SET 非法歌曲 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    g_stub.store_ret = ESP_OK;

    /* Task 6 deferral：fill_held/fill_arm 进录音投影 */
    g_stub.rec.fill_held = 1;
    g_stub.rec.fill_arm = 1;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 拷贝 rec.fill_held", s.rec.fill_held, 1);
    check_ll("sync 拷贝 rec.fill_arm", s.rec.fill_arm, 1);
}

/* ---- P4-D Task 6：DSYN / FM6 patch / 采样命令与投影 ------------------------------- */

/* 双字段命令（field 走 n），与 apply() 的四参表单分开。 */
static void apply4(edit_cmd_type_t type, uint32_t a, uint32_t b, uint32_t n, uint16_t v)
{
    edit_cmd_t cmd = { .type = type, .a = a, .b = b, .n = n, .v = v };
    state_apply(&cmd);
}

static void case_dsyn_commands(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* 选择是 UI 局部态：越界钳位、同一把锁内重取投影 */
    state_set_dsyn_select(5, 20);
    state_get_copy(&s);
    check_ll("选择 kit 钳到 3", s.dsyn.kit, 3);
    check_ll("选择 lane 钳到 15", s.dsyn.lane, 15);
    check_ll("选择后重取投影（init + select）", g_stub.dsyn_read_calls, 2);

    state_set_dsyn_select(1, 2);
    state_get_copy(&s);
    check_ll("选择落地 kit", s.dsyn.kit, 1);
    check_ll("选择落地 lane", s.dsyn.lane, 2);

    uint32_t calls = g_stub.dsyn_set_calls;
    apply4(CMD_DSYN_SET, SLOOP_DSYN_KITS, 0, SLOOP_DSYN_WAVE, 1);
    state_get_copy(&s);
    check_ll("kit 越界不调引擎", g_stub.dsyn_set_calls, calls);
    check_ll("kit 越界 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);

    apply4(CMD_DSYN_SET, 1, SLOOP_DSYN_LANES, SLOOP_DSYN_WAVE, 1);
    apply4(CMD_DSYN_SET, 1, 2, SLOOP_DSYN_FIELDS, 1);
    state_get_copy(&s);
    check_ll("lane/field 越界不调引擎", g_stub.dsyn_set_calls, calls);
    check_ll("lane/field 越界 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);

    apply4(CMD_DSYN_SET, 1, 2, SLOOP_DSYN_WAVE, 3);
    check_ll("合法写透传 kit", g_stub.last_dsyn_kit, 1);
    check_ll("合法写透传 lane", g_stub.last_dsyn_lane, 2);
    check_ll("合法写透传 field", g_stub.last_dsyn_field, SLOOP_DSYN_WAVE);
    check_ll("合法写透传 value", g_stub.last_dsyn_value, 3);
    state_get_copy(&s);
    check_ll("写后 → ok", s.synth_status, APP_SYNTH_STATUS_OK);
    check_ll("写后同拍回读 dsyn.sound", s.dsyn.sound[SLOOP_DSYN_WAVE], 3);
    check_ll("写后 dirty 随存储记账", s.dsyn.dirty, 1);

    /* 冻结：adapter 回哨兵 → frozen（越界已在状态层拒绝、不调 core） */
    g_stub.seq_frozen = true;
    apply4(CMD_DSYN_SET, 1, 2, SLOOP_DSYN_WAVE, 4);
    state_get_copy(&s);
    check_ll("冻结写 → frozen", s.synth_status, APP_SYNTH_STATUS_FROZEN);
    g_stub.seq_frozen = false;

    /* 工厂 kit：套用后置 dirty 并同拍回读；kit 越界不调 core、src 越界由 core 拒 */
    apply(CMD_DSYN_LOAD_KIT, 1, 0, 0);
    check_ll("工厂 kit 透传 kit", g_stub.last_dsyn_kit, 1);
    check_ll("工厂 kit 透传 src", g_stub.last_dsyn_src, 0);
    state_get_copy(&s);
    check_ll("工厂 kit → ok", s.synth_status, APP_SYNTH_STATUS_OK);
    check_ll("工厂 kit 置 dirty", s.dsyn.dirty, 1);
    check_ll("工厂 kit 声音同拍回读", s.dsyn.sound[0], 0xA0);
    calls = g_stub.dsyn_load_calls;
    apply(CMD_DSYN_LOAD_KIT, SLOOP_DSYN_KITS, 0, 0);
    state_get_copy(&s);
    check_ll("kit 越界不调 core", g_stub.dsyn_load_calls, calls);
    check_ll("kit 越界 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);
    apply(CMD_DSYN_LOAD_KIT, 1, g_stub.dsyn_factory_count, 0);
    state_get_copy(&s);
    check_ll("src 越界 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);

    /* STORE：走带/冻结/未就绪三因分开；成功清 dirty */
    g_stub.dsu_store_ret = ESP_ERR_INVALID_STATE;
    apply(CMD_DSYN_STORE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("STORE 走带 → blocked", s.synth_status, APP_SYNTH_STATUS_BLOCKED);
    check_ll("STORE 调存储入口", g_stub.dsu_store_calls, 1);
    g_stub.seq_frozen = true;
    apply(CMD_DSYN_STORE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("STORE 冻结 → frozen", s.synth_status, APP_SYNTH_STATUS_FROZEN);
    g_stub.seq_frozen = false;
    g_stub.store_ready = false;
    apply(CMD_DSYN_STORE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("STORE 未就绪 → error", s.synth_status, APP_SYNTH_STATUS_ERROR);
    g_stub.store_ready = true;
    g_stub.dsu_store_ret = ESP_OK;
    apply(CMD_DSYN_STORE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("STORE 成功 → ok", s.synth_status, APP_SYNTH_STATUS_OK);
    check_ll("STORE 成功清 dirty", s.dsyn.dirty, 0);

    /* 试听：不改数据、不调写入口；velocity 0/>127 与越界 kit 是命令错误 */
    uint8_t before[22];
    memcpy(before, s.dsyn.sound, sizeof(before));
    calls = g_stub.dsyn_set_calls;
    apply(CMD_DSYN_AUDITION, 1, 2, 100);
    check_ll("试听透传 kit", g_stub.last_dsyn_kit, 1);
    check_ll("试听透传 lane", g_stub.last_dsyn_lane, 2);
    check_ll("试听透传 velocity", g_stub.last_dsyn_vel, 100);
    state_get_copy(&s);
    check_ll("试听 → ok", s.synth_status, APP_SYNTH_STATUS_OK);
    CHECK(memcmp(before, s.dsyn.sound, sizeof(before)) == 0);
    check_ll("试听不调写入口", g_stub.dsyn_set_calls, calls);
    calls = g_stub.dsyn_audition_calls;
    apply(CMD_DSYN_AUDITION, 1, 2, 0);
    apply(CMD_DSYN_AUDITION, 1, 2, 128);
    apply(CMD_DSYN_AUDITION, SLOOP_DSYN_KITS, 2, 100);
    state_get_copy(&s);
    check_ll("非法试听不调 core", g_stub.dsyn_audition_calls, calls);
    check_ll("非法试听 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);

    /* kit 级 CRUSH（P4-D Task 9 fix）：越界 kit / v>255 不调 core；合法写透传、
     * 同拍回读 crush/dirty；冻结由 core 哨兵映射 FROZEN。 */
    calls = g_stub.dsyn_crush_calls;
    apply(CMD_DSYN_CRUSH, SLOOP_DSYN_KITS, 0, 0);
    apply(CMD_DSYN_CRUSH, 1, 0, 256);
    state_get_copy(&s);
    check_ll("CRUSH 越界不调 core", g_stub.dsyn_crush_calls, calls);
    check_ll("CRUSH 越界 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);
    apply(CMD_DSYN_CRUSH, 1, 0, 200);
    check_ll("CRUSH 透传 kit", g_stub.last_dsyn_kit, 1);
    check_ll("CRUSH 透传 value", g_stub.last_dsyn_crush, 200);
    state_get_copy(&s);
    check_ll("CRUSH → ok", s.synth_status, APP_SYNTH_STATUS_OK);
    check_ll("CRUSH 同拍回读", s.dsyn.crush, 200);
    check_ll("CRUSH 置 dirty", s.dsyn.dirty, 1);
    g_stub.seq_frozen = true;
    apply(CMD_DSYN_CRUSH, 1, 0, 100);
    state_get_copy(&s);
    check_ll("CRUSH 冻结 → frozen", s.synth_status, APP_SYNTH_STATUS_FROZEN);
    g_stub.seq_frozen = false;
}

static void case_fm6_and_sample(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    /* 选中轨引擎不是 FM6 ⇒ 哨兵 + 快照 engine_ok=0 → LOCKED */
    apply4(CMD_FM6_SET, 0, 0, 0, 5);
    state_get_copy(&s);
    check_ll("非 FM6 轨 → locked", s.synth_status, APP_SYNTH_STATUS_LOCKED);
    check_ll("非 FM6 轨 engine_ok=0", s.fm6p.engine_ok, 0);

    g_stub.fm6_ok = true;
    apply4(CMD_FM6_SET, 0, 0, 1, 33);
    check_ll("FM6 写透传 track", g_stub.last_fm6_track, 0);
    check_ll("FM6 写透传 op", g_stub.last_fm6_op, 0);
    check_ll("FM6 写透传 field", g_stub.last_fm6_field, 1);
    check_ll("FM6 写透传 value", g_stub.last_fm6_value, 33);
    state_get_copy(&s);
    check_ll("FM6 写后 → ok", s.synth_status, APP_SYNTH_STATUS_OK);
    check_ll("FM6 写后同拍回读 patch", s.fm6p.patch[1], 33);
    check_ll("FM6 写后 engine_ok", s.fm6p.engine_ok, 1);

    /* 全局块：op 6 field 8（ALG）落在绝对偏移 126+8；适配层同锁清 P_E0（ALG 宏），
     * 状态层必须在成功后同拍重取 p[]（UI 的 `ALG MACRO n` 提示不能多留一拍）。 */
    g_stub.param[0][SLOOP_CORE_P_COUNT - 8u] = 5;
    uint32_t reads_before = g_stub.read_params_calls;
    apply4(CMD_FM6_SET, 0, SLOOP_FM6_GLOBAL_OP, SLOOP_FM6_ALG_FIELD, 20);
    state_get_copy(&s);
    check_ll("FM6 全局字段回读", s.fm6p.patch[126 + SLOOP_FM6_ALG_FIELD], 20);
    check_ll("ALG 写后 P_E0 同拍清零", s.p[SLOOP_CORE_P_COUNT - 8u], 0);
    check_ll("ALG 写后重读参数一次", (int32_t)(g_stub.read_params_calls - reads_before), 1);
    /* 非 ALG 字段：不动宏、不重读参数（省一次引擎快照）——后端故意写成 5，
     * 状态层本轮不重读 ⇒ 投影保持上一拍的值，后端也不被改写。 */
    g_stub.param[0][SLOOP_CORE_P_COUNT - 8u] = 5;
    reads_before = g_stub.read_params_calls;
    apply4(CMD_FM6_SET, 0, SLOOP_FM6_GLOBAL_OP, SLOOP_FM6_ALG_FIELD + 1u, 20);
    state_get_copy(&s);
    check_ll("非 ALG 字段不重读参数", (int32_t)(g_stub.read_params_calls - reads_before), 0);
    check_ll("非 ALG 字段保留 P_E0 投影（不重读）", s.p[SLOOP_CORE_P_COUNT - 8u], 0);
    check_ll("非 ALG 字段不动后端宏", g_stub.param[0][SLOOP_CORE_P_COUNT - 8u], 5);

    /* 越界 op：patch 可读、set 回哨兵 → invalid；鼓轨 → locked */
    apply4(CMD_FM6_SET, 0, SLOOP_FM6_GLOBAL_OP + 1, 0, 1);
    state_get_copy(&s);
    check_ll("FM6 越界 op → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);
    apply4(CMD_FM6_SET, 3, 0, 0, 1);
    state_get_copy(&s);
    check_ll("FM6 鼓轨 → locked", s.synth_status, APP_SYNTH_STATUS_LOCKED);

    g_stub.seq_frozen = true;
    apply4(CMD_FM6_SET, 0, 0, 0, 1);
    state_get_copy(&s);
    check_ll("FM6 冻结 → frozen", s.synth_status, APP_SYNTH_STATUS_FROZEN);
    g_stub.seq_frozen = false;

    /* 采样擦除：槽号越界不调存储；走带/冻结/未就绪分开 */
    apply(CMD_SAMPLE_ERASE, 2, 0, 0);
    check_ll("采样擦除透传槽号", g_stub.last_sample_slot, 2);
    state_get_copy(&s);
    check_ll("采样擦除 → ok", s.synth_status, APP_SYNTH_STATUS_OK);
    uint32_t calls = g_stub.sample_erase_calls;
    apply(CMD_SAMPLE_ERASE, SLOOP_STORE_SAMPLES, 0, 0);
    state_get_copy(&s);
    check_ll("槽号越界不调存储", g_stub.sample_erase_calls, calls);
    check_ll("槽号越界 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);
    g_stub.sample_erase_ret = ESP_ERR_INVALID_STATE;
    apply(CMD_SAMPLE_ERASE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("采样擦除走带 → blocked", s.synth_status, APP_SYNTH_STATUS_BLOCKED);
    g_stub.seq_frozen = true;
    apply(CMD_SAMPLE_ERASE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("采样擦除冻结 → frozen", s.synth_status, APP_SYNTH_STATUS_FROZEN);
    g_stub.seq_frozen = false;
    g_stub.store_ready = false;
    apply(CMD_SAMPLE_ERASE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("采样擦除未就绪 → error", s.synth_status, APP_SYNTH_STATUS_ERROR);
    g_stub.store_ready = true;
    g_stub.sample_erase_ret = ESP_ERR_NOT_FINISHED;
    apply(CMD_SAMPLE_ERASE, 0, 0, 0);
    state_get_copy(&s);
    check_ll("采样擦除擦写失败 → error", s.synth_status, APP_SYNTH_STATUS_ERROR);

    /* 每拍 sync 取 dsyn（按当前选择）与 fm6p（选中轨）；鼓轨 engine_ok=0 且 patch 清零 */
    g_stub.dsyn[0][0].sound[5] = 0x5A;
    state_set_dsyn_select(0, 0);
    g_stub.fm6_patch[0][2] = 0x21;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 拷贝 dsyn.sound", s.dsyn.sound[5], 0x5A);
    check_ll("sync 拷贝 fm6p.patch", s.fm6p.patch[2], 0x21);
    apply(CMD_SET_TRACK, 3, 0, 0);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("鼓轨 sync fm6p.engine_ok=0", s.fm6p.engine_ok, 0);
    check_ll("鼓轨 sync 清空 patch", s.fm6p.patch[2], 0);
}

/* ---------------- P4-E Task 4：设置 / 平台命令 / REC 持久化 ----------------------- */

/* ① CMD_SETTINGS_SET：六字段各一次 (a=field, v=值)，stub 记到 (field, v) 且只动该字段；
 * 投影 settings.* 同拍回读（每次成功读一次生效副本），dirty 随生效副本。 */
static void case_settings_set_routes_each_field(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    /* 顺序 = sloop_set_field_t：palette / lowcut / zoom / lights / reso / theme_on */
    static const uint32_t vals[SLOOP_SET_FIELD_COUNT] = {2, 1, 1, 3, 7, 1};

    for (uint32_t f = 0; f < SLOOP_SET_FIELD_COUNT; f++) {
        uint32_t reads = g_stub.settings_read_calls;
        apply(CMD_SETTINGS_SET, f, 0, (uint16_t)vals[f]);
        check_ll("SET 透传 field", g_stub.settings_last_field, f);
        check_ll("SET 透传 value", g_stub.settings_last_value, vals[f]);
        check_ll("SET 调用次数（每字段一次）", g_stub.settings_set_calls, f + 1);
        state_get_copy(&s);
        check_ll("SET → ok", s.settings_status, APP_SETTINGS_OK);
        check_ll("成功 SET 同拍读一次生效副本", g_stub.settings_read_calls - reads, 1);
        uint8_t got[SLOOP_SET_FIELD_COUNT] = {
            s.settings.palette, s.settings.lowcut, s.settings.zoom,
            s.settings.lights, s.settings.reso, s.settings.theme_on,
        };
        for (uint32_t k = 0; k <= f; k++)
            check_ll("已写字段保持（字段路由不越权）", got[k], vals[k]);
    }
    check_ll("投影 palette", s.settings.palette, 2);
    check_ll("投影 lowcut", s.settings.lowcut, 1);
    check_ll("投影 zoom", s.settings.zoom, 1);
    check_ll("投影 lights", s.settings.lights, 3);
    check_ll("投影 reso", s.settings.reso, 7);
    check_ll("投影 theme_on", s.settings.theme_on, 1);
    check_ll("投影 dirty 随生效副本", s.settings.dirty, 1);
}

/* ② 钳位在状态层（下发前）：palette ≥7 ⇒ 6、reso >10 ⇒ 10、lights >3 ⇒ 3、布尔 >1 ⇒ 1；
 * 字段越界 ⇒ INVALID 且不调 store。 */
static void case_settings_set_clamps_and_invalid(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, 9);
    check_ll("palette 9 ⇒ stub 收到 6", g_stub.settings_last_value, 6);
    apply(CMD_SETTINGS_SET, SLOOP_SET_RESO, 0, 99);
    check_ll("reso 99 ⇒ stub 收到 10", g_stub.settings_last_value, 10);
    apply(CMD_SETTINGS_SET, SLOOP_SET_LIGHTS, 0, 7);
    check_ll("lights 7 ⇒ stub 收到 3", g_stub.settings_last_value, 3);
    apply(CMD_SETTINGS_SET, SLOOP_SET_THEME_ON, 0, 2);
    check_ll("theme_on 2 ⇒ stub 收到 1", g_stub.settings_last_value, 1);
    apply(CMD_SETTINGS_SET, SLOOP_SET_LOWCUT, 0, 5);
    check_ll("lowcut 5 ⇒ stub 收到 1", g_stub.settings_last_value, 1);
    apply(CMD_SETTINGS_SET, SLOOP_SET_ZOOM, 0, 0xFFFFu);
    check_ll("zoom 65535 ⇒ stub 收到 1", g_stub.settings_last_value, 1);
    apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, SLOOP_SETTINGS_PALETTES - 1u);
    check_ll("palette 上界 6 原样", g_stub.settings_last_value, 6);
    check_ll("合法钳位写共 7 次", g_stub.settings_set_calls, 7);
    state_get_copy(&s);
    check_ll("钳位写 → ok", s.settings_status, APP_SETTINGS_OK);
    check_ll("钳位后投影 palette", s.settings.palette, 6);
    check_ll("钳位后投影 reso", s.settings.reso, 10);

    uint32_t calls = g_stub.settings_set_calls;
    apply(CMD_SETTINGS_SET, SLOOP_SET_FIELD_COUNT, 0, 1);
    apply(CMD_SETTINGS_SET, 0xFFFFFFFFu, 0, 1);
    check_ll("字段越界不调 store", g_stub.settings_set_calls - calls, 0);
    state_get_copy(&s);
    check_ll("字段越界 → invalid", s.settings_status, APP_SETTINGS_INVALID);
    check_ll("字段越界投影不变", s.settings.palette, 6);
}

/* ②b 5F-2：palette 扩到 0..6（5/6 = SLOOP GO 深/浅），7+ 钳到 6；旧对象 0..4 原样接受
 * （不迁移）、无对象默认 5（SLOOP GO 深色）；对象格式不变（PER3 的 palette word）。 */
static void case_settings_palette_sloop_go(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_get_copy(&s);
    check_ll("无对象默认 palette=5", s.settings.palette, 5);
    check_ll("stub 后端默认 palette=5", g_stub.settings.f.palette, 5);

    for (uint32_t p = 0; p <= 6u; p++) {
        apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, (uint16_t)p);
        check_ll("palette 0..6 原样下发", g_stub.settings_last_value, p);
        state_get_copy(&s);
        check_ll("palette 0..6 投影", s.settings.palette, p);
    }
    apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, 7);
    check_ll("palette 7 ⇒ 6", g_stub.settings_last_value, 6);
    apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, 99);
    check_ll("palette 99 ⇒ 6", g_stub.settings_last_value, 6);
    state_get_copy(&s);
    check_ll("钳位后投影 6", s.settings.palette, 6);
}

/* ③ store 拒绝的映射：INVALID_STATE（诊断冻结/存储未就绪）⇒ BLOCKED、INVALID_ARG ⇒
 * INVALID、其它 ⇒ ERROR；失败不改投影、不重取、不动后端。 */
static void case_settings_set_blocked_frozen(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    g_stub.settings_ret = ESP_ERR_INVALID_STATE;
    uint32_t reads = g_stub.settings_read_calls;
    apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, 1);
    state_get_copy(&s);
    check_ll("INVALID_STATE → blocked", s.settings_status, APP_SETTINGS_BLOCKED);
    check_ll("blocked 投影不变（默认 SLOOP GO 深色）", s.settings.palette, SLOOP_SETTINGS_PALETTE_DEFAULT);
    check_ll("blocked 后端不变", g_stub.settings.f.palette, SLOOP_SETTINGS_PALETTE_DEFAULT);

    g_stub.settings_ret = ESP_ERR_INVALID_ARG;
    apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, 1);
    state_get_copy(&s);
    check_ll("INVALID_ARG → invalid", s.settings_status, APP_SETTINGS_INVALID);

    g_stub.settings_ret = ESP_FAIL;
    apply(CMD_SETTINGS_SET, SLOOP_SET_PALETTE, 0, 1);
    state_get_copy(&s);
    check_ll("其它失败 → error", s.settings_status, APP_SETTINGS_ERROR);
    check_ll("三次拒绝都到达 store（返回码由 store 说话）", g_stub.settings_set_calls, 3);
    check_ll("失败不重取投影", g_stub.settings_read_calls - reads, 0);
    check_ll("失败不置 dirty", g_stub.settings.dirty, 0);
}

/* ④ CMD_SYS_*：bright 10..100 / vol 0..100 / out 0|1 钳位在状态层；out > 1 不入 HAL；
 * HAL 失败 ⇒ ERROR 且投影不变；headphone（HAL NOT_SUPPORTED）⇒ INVALID 且 sys.out 不变
 * （R19）；nvs_dirty 取 HAL；init / sync / 整份刷新各读一次 HAL 三值与生效副本。 */
static void case_sys_bright_volume_output(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    check_ll("init 读 HAL 一次（三值 + dirty）", g_stub.hal_get_calls, 4);
    state_get_copy(&s);
    check_ll("init 投影 bright", s.sys.bright, 100);
    check_ll("init 投影 vol", s.sys.vol, 70);
    check_ll("init 投影 out", s.sys.out, 0);
    check_ll("init 投影 nvs_dirty", s.sys.nvs_dirty, 0);
    check_ll("init 后 settings_status 仍 idle", s.settings_status, APP_SETTINGS_IDLE);

    apply(CMD_SYS_BRIGHT, 0, 0, 0);
    check_ll("bright 0 ⇒ HAL 收到 10", g_stub.hal_last_value, 10);
    apply(CMD_SYS_BRIGHT, 0, 0, 200);
    check_ll("bright 200 ⇒ HAL 收到 100", g_stub.hal_last_value, 100);
    apply(CMD_SYS_BRIGHT, 0, 0, 77);
    check_ll("bright 77 原样", g_stub.hal_last_value, 77);
    check_ll("bright 调用 3 次", g_stub.hal_bright_calls, 3);
    state_get_copy(&s);
    check_ll("bright → ok", s.settings_status, APP_SETTINGS_OK);
    check_ll("投影 bright 同拍", s.sys.bright, 77);
    check_ll("投影 nvs_dirty 取 HAL", s.sys.nvs_dirty, 1);

    apply(CMD_SYS_VOLUME, 0, 0, 0);
    check_ll("vol 0 ⇒ HAL 收到 0", g_stub.hal_last_value, 0);
    apply(CMD_SYS_VOLUME, 0, 0, 100);
    check_ll("vol 100 ⇒ HAL 收到 100", g_stub.hal_last_value, 100);
    apply(CMD_SYS_VOLUME, 0, 0, 300);
    check_ll("vol 300 ⇒ HAL 收到 100", g_stub.hal_last_value, 100);
    check_ll("vol 调用 3 次", g_stub.hal_vol_calls, 3);
    state_get_copy(&s);
    check_ll("投影 vol 同拍", s.sys.vol, 100);

    uint32_t out_calls = g_stub.hal_out_calls;
    apply(CMD_SYS_OUTPUT, 0, 0, 2);
    check_ll("out 2 不入 HAL", g_stub.hal_out_calls - out_calls, 0);
    state_get_copy(&s);
    check_ll("out 2 → invalid", s.settings_status, APP_SETTINGS_INVALID);

    apply(CMD_SYS_OUTPUT, 0, 0, 1);
    check_ll("out 1（headphone）入 HAL", g_stub.hal_out_calls - out_calls, 1);
    state_get_copy(&s);
    check_ll("headphone（NOT_SUPPORTED）→ invalid（R19）", s.settings_status, APP_SETTINGS_INVALID);
    check_ll("headphone 后 sys.out 不变", s.sys.out, 0);

    g_stub.hal_ret = ESP_FAIL;
    apply(CMD_SYS_BRIGHT, 0, 0, 50);
    state_get_copy(&s);
    check_ll("HAL 失败 → error", s.settings_status, APP_SETTINGS_ERROR);
    check_ll("HAL 失败投影不变", s.sys.bright, 77);
    g_stub.hal_ret = ESP_OK;

    apply(CMD_SYS_OUTPUT, 0, 0, 0);
    state_get_copy(&s);
    check_ll("speaker → ok", s.settings_status, APP_SETTINGS_OK);

    /* sync 与整份刷新各读一次：HAL / 生效副本侧的外部变化（开机默认、console 直调）被采纳 */
    g_stub.hal_bright = 55;
    g_stub.hal_dirty = false;
    g_stub.settings.theme_valid = true;
    uint32_t gets = g_stub.hal_get_calls, reads = g_stub.settings_read_calls;
    state_sync_from_engine();
    check_ll("sync 读 HAL 一次", g_stub.hal_get_calls - gets, 4);
    check_ll("sync 读生效副本一次", g_stub.settings_read_calls - reads, 1);
    state_get_copy(&s);
    check_ll("sync 采纳 HAL bright", s.sys.bright, 55);
    check_ll("sync 采纳 HAL nvs_dirty", s.sys.nvs_dirty, 0);
    check_ll("sync 采纳 theme_valid", s.settings.theme_valid, 1);

    g_stub.hal_vol = 33;
    g_stub.store_ret = ESP_OK;
    gets = g_stub.hal_get_calls;
    reads = g_stub.settings_read_calls;
    apply(CMD_PROJECT_SAVE, 0, 0, 0);
    check_ll("整份刷新读 HAL 一次", g_stub.hal_get_calls - gets, 4);
    check_ll("整份刷新读生效副本一次", g_stub.settings_read_calls - reads, 1);
    state_get_copy(&s);
    check_ll("整份刷新采纳 HAL vol", s.sys.vol, 33);
}

/* ⑤ CMD_REC_CONFIG 成功 ⇒ settings dirty_mark +1（REC 三项随 settings 落盘，spec §7）；
 * 越界 / adapter 失败 / 冻结不变，且 REC 命令不碰 settings_status。 */
static void case_rec_config_marks_settings_dirty(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_REC_CONFIG, 1, 0, 1);
    check_ll("REC CONFIG 成功 → dirty_mark +1", g_stub.settings_dirty_mark_calls, 1);
    state_get_copy(&s);
    check_ll("REC CONFIG 仍写 seq_status（ok）", s.seq_status, SEQ_STATUS_OK);
    check_ll("REC CONFIG 不碰 settings_status", s.settings_status, APP_SETTINGS_IDLE);

    apply(CMD_REC_CONFIG, 2, 0, 0);
    state_get_copy(&s);
    check_ll("REC CONFIG 越界 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    g_stub.seq_ret = ESP_FAIL;
    apply(CMD_REC_CONFIG, 0, 1, 0);
    state_get_copy(&s);
    check_ll("REC CONFIG adapter 失败 → error", s.seq_status, SEQ_STATUS_ERROR);
    g_stub.seq_ret = ESP_OK;
    g_stub.seq_frozen = true;
    apply(CMD_REC_CONFIG, 0, 0, 0);
    state_get_copy(&s);
    check_ll("REC CONFIG 冻结 → frozen", s.seq_status, SEQ_STATUS_FROZEN);
    check_ll("越界/失败/冻结不置 dirty_mark", g_stub.settings_dirty_mark_calls, 1);

    g_stub.seq_frozen = false;
    apply(CMD_REC_CONFIG, 0, 0, 0);
    check_ll("再次成功 → dirty_mark +1", g_stub.settings_dirty_mark_calls, 2);
}

static void case_selftest_run_sets_request(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_get_copy(&s);
    check_ll("初始无自检请求", s.selftest_req, 0);
    check_ll("初始无自检结果", s.selftest_done, 0);
    check_ll("初始 ran=0", s.selftest_ran, 0);
    check_ll("初始 failed=0", s.selftest_failed, 0);

    apply(CMD_SELFTEST_RUN, 0, 0, 0);
    state_get_copy(&s);
    check_ll("CMD_SELFTEST_RUN 置请求", s.selftest_req, 1);
    check_ll("请求后清上次结果", s.selftest_done, 0);
    check_ll("请求是状态层动作", s.settings_status, APP_SETTINGS_OK);
    check_ll("take 取走请求", state_take_selftest_request(), 1);
    check_ll("请求深度 1：取走后为空", state_take_selftest_request(), 0);
    state_get_copy(&s);
    check_ll("take 清投影请求", s.selftest_req, 0);

    state_set_selftest_result(182, 0);
    state_get_copy(&s);
    check_ll("结果 done", s.selftest_done, 1);
    check_ll("结果 ran", s.selftest_ran, 182);
    check_ll("结果 failed", s.selftest_failed, 0);
    check_ll("结果状态 OK", s.settings_status, APP_SETTINGS_OK);

    state_set_selftest_result(181, 1);
    state_get_copy(&s);
    check_ll("失败结果 ran", s.selftest_ran, 181);
    check_ll("失败结果 failed", s.selftest_failed, 1);
    check_ll("失败结果仍 done", s.selftest_done, 1);
}

static void case_selftest_worker_unavailable_fails_fast(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_set_selftest_available(false);
    apply(CMD_SELFTEST_RUN, 0, 0, 0);
    state_get_copy(&s);
    check_ll("worker 不可用时请求不入队", s.selftest_req, 0);
    check_ll("worker 不可用立即 done", s.selftest_done, 1);
    check_ll("worker 不可用 ran=0", s.selftest_ran, 0);
    check_ll("worker 不可用 failed>0", s.selftest_failed, 1);
    check_ll("worker 不可用 settings_status=ERROR", s.settings_status, APP_SETTINGS_ERROR);

    state_set_selftest_available(true);
    apply(CMD_SELFTEST_RUN, 0, 0, 0);
    state_get_copy(&s);
    check_ll("worker 恢复后可重新入队", s.selftest_req, 1);
    check_ll("恢复后清不可用失败结果", s.selftest_done, 0);
}

/* ---------------- P4-F Task 5：SOUND 页眉（ENGINE / PRESET）与 sound 投影 ---------------- */

/* ① CMD_SET_ENGINE：合法 → 引擎入口一次 (a=轨, v=引擎)、预置回 0、sound 投影与 p[] 同拍
 * 刷新（各一次回读）；越界引擎 / 鼓轨 / 越界轨 → INVALID，冻结 → FROZEN，都不调引擎、
 * 投影不动。对**非选中轨**下发时投影仍是选中轨的声音（投影恒为选中轨）。 */
static void case_set_engine(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_ENGINE, 0, 0, 5);
    check_ll("换引擎调用一次", g_stub.set_engine_calls, 1);
    check_ll("换引擎透传轨", g_stub.last_set_engine_track, 0);
    check_ll("换引擎透传引擎", g_stub.last_set_engine, 5);
    state_get_copy(&s);
    check_ll("换引擎 → ok", s.sound_status, APP_SOUND_STATUS_OK);
    check_ll("投影 engine", s.sound.engine, 5);
    check_ll("投影 engine_name", strcmp(s.sound.engine_name, "ENG5") == 0, 1);
    check_ll("投影 nengines", s.sound.nengines, SLOOP_CORE_NENGINES);
    check_ll("换引擎预置回 0", s.sound.preset, 0);
    check_ll("投影 npresets", s.sound.npresets, 3);
    check_ll("p[] 同拍刷新（引擎槽）", s.p[SLOOP_CORE_P_COUNT - 8u], 6);

    /* 成功 = 一次整份刷新：参数与 sound 各回读一次（每命令一次，不重复） */
    uint32_t reads = g_stub.read_params_calls, sreads = g_stub.sound_read_calls;
    apply(CMD_SET_ENGINE, 2, 0, 3);
    check_ll("非选中轨换引擎", g_stub.set_engine_calls, 2);
    check_ll("成功后参数回读一次", g_stub.read_params_calls - reads, 1);
    check_ll("成功后 sound 回读一次", g_stub.sound_read_calls - sreads, 1);
    state_get_copy(&s);
    check_ll("投影恒为选中轨（engine 不变）", s.sound.engine, 5);

    uint32_t calls = g_stub.set_engine_calls;
    apply(CMD_SET_ENGINE, 0, 0, SLOOP_CORE_NENGINES);
    state_get_copy(&s);
    check_ll("引擎越界不调引擎", g_stub.set_engine_calls, calls);
    check_ll("引擎越界 → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    apply(CMD_SET_ENGINE, 0, 0, 0xFFFFu);
    state_get_copy(&s);
    check_ll("引擎 0xFFFF → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    apply(CMD_SET_ENGINE, 3, 0, 1);
    state_get_copy(&s);
    check_ll("鼓轨换引擎 → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    apply(CMD_SET_ENGINE, 4, 0, 1);
    state_get_copy(&s);
    check_ll("轨号越界 → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    check_ll("四条拒绝都不调引擎", g_stub.set_engine_calls, calls);
    check_ll("拒绝后投影不动", s.sound.engine, 5);

    g_stub.seq_frozen = true;
    apply(CMD_SET_ENGINE, 0, 0, 1);
    state_get_copy(&s);
    check_ll("冻结 → frozen", s.sound_status, APP_SOUND_STATUS_FROZEN);
    check_ll("冻结不调引擎", g_stub.set_engine_calls, calls);
    g_stub.seq_frozen = false;
    apply(CMD_SET_ENGINE, 0, 0, 1);
    state_get_copy(&s);
    check_ll("解冻后同一命令成功", s.sound_status, APP_SOUND_STATUS_OK);
}

/* ② CMD_SET_PRESET：合法 → apply_preset 一次；preset ≥ **该轨引擎**的 npresets → INVALID
 * 不调引擎（越界判定按 a 轨自己的引擎，不是选中轨的）；鼓轨/越界轨 → INVALID；
 * 冻结 → FROZEN；npresets == 0 的引擎任何预置都越界。 */
static void case_set_preset(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_ENGINE, 0, 0, 1); /* 引擎 1：2 个预置 */
    apply(CMD_SET_PRESET, 0, 0, 1);
    check_ll("换预置调用一次", g_stub.apply_preset_calls, 1);
    check_ll("换预置透传轨", g_stub.last_preset_track, 0);
    check_ll("换预置透传预置", g_stub.last_preset, 1);
    state_get_copy(&s);
    check_ll("换预置 → ok", s.sound_status, APP_SOUND_STATUS_OK);
    check_ll("投影 preset", s.sound.preset, 1);
    check_ll("投影 preset_name", strcmp(s.sound.preset_name, "PRE1.1") == 0, 1);
    check_ll("p[] 同拍刷新（预置写值）", s.p[SLOOP_CORE_P_COUNT - 7u], 2);

    uint32_t calls = g_stub.apply_preset_calls;
    apply(CMD_SET_PRESET, 0, 0, 2);
    state_get_copy(&s);
    check_ll("preset == npresets 不调引擎", g_stub.apply_preset_calls, calls);
    check_ll("preset == npresets → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    apply(CMD_SET_PRESET, 0, 0, 0xFFFFu);
    state_get_copy(&s);
    check_ll("preset 0xFFFF → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    check_ll("拒绝后投影不动", s.sound.preset, 1);

    /* 越界判定按 a 轨自己的引擎：轨 1 = 引擎 0（4 个预置，选中轨是引擎 1 的 2 个） */
    apply(CMD_SET_PRESET, 1, 0, 3);
    state_get_copy(&s);
    check_ll("别的轨：preset 3 < 该轨 npresets 4 → ok", s.sound_status, APP_SOUND_STATUS_OK);
    check_ll("别的轨换预置调用", g_stub.apply_preset_calls, calls + 1);
    apply(CMD_SET_PRESET, 1, 0, 4);
    state_get_copy(&s);
    check_ll("别的轨：preset 4 ≥ npresets 4 → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    check_ll("投影恒为选中轨（preset 不变）", s.sound.preset, 1);

    calls = g_stub.apply_preset_calls;
    apply(CMD_SET_PRESET, 3, 0, 0);
    state_get_copy(&s);
    check_ll("鼓轨换预置 → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    apply(CMD_SET_PRESET, 4, 0, 0);
    state_get_copy(&s);
    check_ll("轨号越界 → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    check_ll("两条拒绝都不调引擎", g_stub.apply_preset_calls, calls);

    /* npresets == 0 的引擎：预置 0 也越界 */
    apply(CMD_SET_ENGINE, 2, 0, 2);
    apply(CMD_SET_PRESET, 2, 0, 0);
    state_get_copy(&s);
    check_ll("无预置引擎：preset 0 → invalid", s.sound_status, APP_SOUND_STATUS_INVALID);
    check_ll("无预置引擎不调引擎", g_stub.apply_preset_calls, calls);

    g_stub.seq_frozen = true;
    apply(CMD_SET_PRESET, 0, 0, 0);
    state_get_copy(&s);
    check_ll("冻结 → frozen", s.sound_status, APP_SOUND_STATUS_FROZEN);
    check_ll("冻结不调引擎", g_stub.apply_preset_calls, calls);
    g_stub.seq_frozen = false;
}

/* ③ sound 投影：init / sync / 选轨 / 整份刷新各读一次；随选中轨切换（鼓轨 → drum=1 +
 * kit 名、无引擎/预置）。 */
static void case_sound_projection(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    check_ll("init 读 sound 一次", g_stub.sound_read_calls, 1);

    /* 引擎侧外部改动（console `ENG TRACK`、工程载入）：下一拍 sync 采纳 */
    g_stub.sound_engine[1] = 7;
    g_stub.sound_preset[1] = 2;
    uint32_t reads = g_stub.sound_read_calls;
    state_sync_from_engine();
    check_ll("sync 读 sound 一次", g_stub.sound_read_calls - reads, 1);
    state_get_copy(&s);
    check_ll("sync 后仍是选中轨（轨 0）的引擎", s.sound.engine, 0);

    reads = g_stub.sound_read_calls;
    apply(CMD_SET_TRACK, 1, 0, 0);
    check_ll("选轨读 sound 一次（不等下一拍 sync）", g_stub.sound_read_calls - reads, 1);
    state_get_copy(&s);
    check_ll("选轨后 engine", s.sound.engine, 7);
    check_ll("选轨后 preset", s.sound.preset, 2);
    check_ll("选轨后 preset_name", strcmp(s.sound.preset_name, "PRE7.2") == 0, 1);
    check_ll("选轨后非鼓轨", s.sound.drum, 0);

    g_stub.param[3][SLOOP_CORE_P_COUNT - 8u] = 12;
    apply(CMD_SET_TRACK, 3, 0, 0);
    state_get_copy(&s);
    check_ll("鼓轨 drum=1", s.sound.drum, 1);
    check_ll("鼓轨 kit 名", strcmp(s.sound.kit_name, "KIT12") == 0, 1);
    check_ll("鼓轨 engine_name 空", s.sound.engine_name[0], 0);
    check_ll("鼓轨 preset_name 空", s.sound.preset_name[0], 0);

    /* 批量写命中 (选中轨, P_E0) 同理（评审 R10 minor：与单写同一规则） */
    reads = g_stub.sound_read_calls;
    {
        const sloop_param_pair_t no_e0[2] = {{5, 7}, {6, 8}};
        const sloop_param_pair_t with_e0[2] = {{5, 7}, {SLOOP_CORE_P_COUNT - 8u, 4}};
        apply_param_batch(3, no_e0, 2);
        check_ll("批量不含 P_E0 不读 sound", g_stub.sound_read_calls - reads, 0);
        apply_param_batch(3, with_e0, 2);
        check_ll("批量含 P_E0 读 sound 一次", g_stub.sound_read_calls - reads, 1);
        state_get_copy(&s);
        check_ll("批量写 P_E0 后 kit 名同拍更新", strcmp(s.sound.kit_name, "KIT4") == 0, 1);
        reads = g_stub.sound_read_calls;
        apply_param_batch(1, with_e0, 2);
        check_ll("非选中轨的批量 P_E0 不读 sound", g_stub.sound_read_calls - reads, 0);
    }

    /* 存储命令成功后的整份刷新同样带 sound（工程载入会换引擎/预置） */
    g_stub.sound_preset[3] = 0;
    g_stub.sound_engine[3] = 0;
    reads = g_stub.sound_read_calls;
    apply(CMD_PROJECT_SAVE, 0, 0, 0);
    check_ll("整份刷新读 sound 一次", g_stub.sound_read_calls - reads, 1);

    /* 鼓轨的 P_E0 就是 kit：CMD_SET_PARAM 写**选中轨**的 P_E0 时 sound 块同拍重取
     * （SOUND 页眉 KIT 名与 TAP 回显不落后一拍）；其它 id / 非选中轨不额外读。 */
    reads = g_stub.sound_read_calls;
    apply(CMD_SET_PARAM, 3, SLOOP_CORE_P_COUNT - 8u, 7);
    check_ll("写选中鼓轨 P_E0 读 sound 一次", g_stub.sound_read_calls - reads, 1);
    state_get_copy(&s);
    check_ll("kit 名同拍更新", strcmp(s.sound.kit_name, "KIT7") == 0, 1);
    reads = g_stub.sound_read_calls;
    apply(CMD_SET_PARAM, 3, 5, 7);
    check_ll("其它 id 不读 sound", g_stub.sound_read_calls - reads, 0);
    apply(CMD_SET_PARAM, 1, SLOOP_CORE_P_COUNT - 8u, 9);
    check_ll("非选中轨的 P_E0 不读 sound", g_stub.sound_read_calls - reads, 0);
}

/* ④ 窄读访问器（Task 5 评审 R10）：UI 的点击/键盘路径在 LVGL 任务里跑，不为读一两个投影字段
 * 在栈上放整份 app_state_t（≈1.7KB）。取值必须与 state_get_copy 的副本同源；越界回 0。 */
static void case_narrow_accessors(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    sloop_sound_snapshot_t snd;

    state_get_copy(&s);
    check_ll("selected_track", state_selected_track(), s.core.selected_track);
    check_ll("selected_engine（轨 0）", state_selected_engine(), s.core.trk[0].engine);
    check_ll("read_p(5)", state_read_p(5), s.p[5]);
    check_ll("read_g(0)", state_read_g(0), s.g[0]);

    /* 外部改动经 sync 采纳：访问器读的是同一份投影 */
    g_stub.snap.trk[0].engine = 9;
    g_stub.param[0][5] = 42;
    state_sync_from_engine();
    check_ll("sync 后 selected_engine", state_selected_engine(), 9);
    check_ll("sync 后 read_p(5)", state_read_p(5), 42);
    state_get_copy(&s);
    check_ll("与副本同源", state_read_p(5) == s.p[5] && state_selected_engine() == s.core.trk[0].engine, 1);

    /* 越界 id 回 0；鼓轨没有引擎（回 0），p[] 仍是该轨的投影 */
    check_ll("read_p 越界", state_read_p(SLOOP_CORE_P_COUNT), 0);
    check_ll("read_p 0xFF", state_read_p(0xFFu), 0);
    check_ll("read_g 越界", state_read_g(SLOOP_CORE_G_COUNT), 0);
    g_stub.param[3][SLOOP_CORE_P_COUNT - 8u] = 7;
    g_stub.snap.trk[3].engine = 9; /* 快照对鼓轨保留上游原值（不置零）：访问器必须自己判鼓轨 */
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("前提：投影里鼓轨的 engine 原值 = 9", s.core.trk[3].engine, 9);
    apply(CMD_SET_TRACK, 3, 0, 0);
    check_ll("鼓轨 selected_engine = 0", state_selected_engine(), 0);
    check_ll("鼓轨 read_p(P_E0)", state_read_p(SLOOP_CORE_P_COUNT - 8u), 7);

    /* sound 块：读回与 sound_status */
    g_stub.sound_engine[2] = 5;
    g_stub.sound_preset[2] = 2; /* 引擎 5 在替身表里有 3 个预置 */
    apply(CMD_SET_TRACK, 2, 0, 0);
    memset(&snd, 0, sizeof(snd));
    state_read_sound(&snd);
    state_get_copy(&s);
    check_ll("read_sound engine", snd.engine, 5);
    check_ll("read_sound engine_name", strcmp(snd.engine_name, "ENG5") == 0, 1);
    check_ll("read_sound preset", snd.preset, 2);
    check_ll("read_sound preset_name", strcmp(snd.preset_name, "PRE5.2") == 0, 1);
    check_ll("read_sound 与副本同源", snd.engine == s.sound.engine && snd.preset == s.sound.preset, 1);
    check_ll("sound_status 初值 idle", state_sound_status(), APP_SOUND_STATUS_IDLE);
    apply(CMD_SET_ENGINE, 2, 0, 6);
    check_ll("sound_status ok", state_sound_status(), APP_SOUND_STATUS_OK);
    apply(CMD_SET_ENGINE, 2, 0, 99);
    check_ll("sound_status invalid", state_sound_status(), APP_SOUND_STATUS_INVALID);
}

/* P4-F Task 6：TOOLS 三动作的返回码映射（action 越界不调引擎；成功整份刷新）。 */
/* ③ 用户预置（终审 A1）：上游 up_load_to 之后 t->preset = 0、t->user = slot+1——投影必须
 * 带上 user 且 preset_name 是 "USER nn"，而不是预设下标 0 的工厂预置名。载入不经状态层
 * 命令（PRESETS 页 TAP / console `STORE PRESET LOAD` 直调 sloop_store_preset_load），所以
 * 投影由下一拍 sync 采纳；PRESET ± / 换引擎之后 user 清 0、名字回到工厂预置。 */
static void case_sound_user_preset(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    g_stub.sound_engine[0] = 0; /* 引擎 0：预置 0..3 */
    g_stub.sound_preset[0] = 0;
    g_stub.sound_user[0] = 3; /* 用户预置槽 2 = 页面的 U03 */
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("用户预置投影 user", s.sound.user, 3);
    check_ll("用户预置投影 preset_name", strcmp(s.sound.preset_name, "USER 03") == 0, 1);
    check_ll("用户预置投影 preset 下标（上游置 0）", s.sound.preset, 0);
    check_ll("用户预置 engine 名仍是引擎名", strcmp(s.sound.engine_name, "ENG0") == 0, 1);

    sloop_sound_snapshot_t snd;
    state_read_sound(&snd);
    check_ll("state_read_sound 同一投影", snd.user == 3u && strcmp(snd.preset_name, "USER 03") == 0, 1);

    /* 换工厂预置（SOUND 页 PRESET ± 的路径）：user 清 0、名字回到工厂预置 */
    apply(CMD_SET_PRESET, 0, 0, 1);
    state_get_copy(&s);
    check_ll("换工厂预置 → ok", s.sound_status, APP_SOUND_STATUS_OK);
    check_ll("换工厂预置清 user", s.sound.user, 0);
    check_ll("换工厂预置后 preset_name", strcmp(s.sound.preset_name, "PRE0.1") == 0, 1);

    /* 换引擎同样清 user */
    g_stub.sound_user[0] = 32; /* 末槽 U32：两位数 */
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("末槽用户预置", s.sound.user == 32u && strcmp(s.sound.preset_name, "USER 32") == 0, 1);
    apply(CMD_SET_ENGINE, 0, 0, 1);
    state_get_copy(&s);
    check_ll("换引擎清 user", s.sound.user, 0);

    /* 投影恒为选中轨：非选中轨上的用户预置不改选中轨的页眉 */
    g_stub.sound_user[2] = 5;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("非选中轨的用户预置不进页眉", s.sound.user, 0);

    /* 冻结期间的 CMD_SET_PRESET 不调引擎 ⇒ user 与名字保持 */
    g_stub.sound_user[0] = 7;
    state_sync_from_engine();
    g_stub.seq_frozen = true;
    apply(CMD_SET_PRESET, 0, 0, 0); /* 引擎 1 只有预置 0/1：越界判定先于冻结，取合法值 */
    state_get_copy(&s);
    check_ll("冻结换预置 → frozen", s.sound_status, APP_SOUND_STATUS_FROZEN);
    check_ll("冻结换预置投影保持 user", s.sound.user, 7);
    check_ll("冻结换预置投影保持名字", strcmp(s.sound.preset_name, "USER 07") == 0, 1);
    g_stub.seq_frozen = false;
    g_stub.sound_user[0] = 0;
    g_stub.sound_user[2] = 0;
}

static void case_tools_cmd(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_get_copy(&s);
    check_ll("tools_status 初值 idle", s.tools_status, APP_TOOLS_STATUS_IDLE);
    apply(CMD_TOOLS, 3, 0, 0);
    check_ll("action 越界不调引擎", g_stub.tools_calls, 0);
    state_get_copy(&s);
    check_ll("action 越界 → invalid", s.tools_status, APP_TOOLS_STATUS_INVALID);

    const struct { esp_err_t ret; uint8_t status; } results[] = {
        { ESP_ERR_INVALID_ARG, APP_TOOLS_STATUS_INVALID },
        { ESP_ERR_NOT_ALLOWED, APP_TOOLS_STATUS_BLOCKED },
        { ESP_ERR_INVALID_STATE, APP_TOOLS_STATUS_FROZEN },
        { ESP_FAIL, APP_TOOLS_STATUS_ERROR },
    };
    for (uint32_t i = 0; i < sizeof(results) / sizeof(results[0]); i++) {
        g_stub.tools_ret = results[i].ret;
        uint32_t reads0 = g_stub.read_window_calls;
        apply(CMD_TOOLS, i % 3u, 0, 0);
        state_get_copy(&s);
        check_ll("TOOLS 错误码逐项映射", s.tools_status, results[i].status);
        check_ll("TOOLS 失败不刷新投影", g_stub.read_window_calls - reads0, 0);
    }
    g_stub.tools_ret = ESP_OK;
    for (uint32_t a = 0; a < 3u; a++) {
        uint32_t reads0 = g_stub.read_window_calls;
        apply(CMD_TOOLS, a, 0, 0);
        check_ll("TOOLS action 透传", g_stub.last_tools_action, a);
        state_get_copy(&s);
        check_ll("TOOLS 成功 → ok", s.tools_status, APP_TOOLS_STATUS_OK);
        check_ll("TOOLS 成功整份刷新（窗口快照一次）", g_stub.read_window_calls - reads0, 1);
    }
    check_ll("TOOLS 调用次数 = 4 次错误映射 + 3 次成功", g_stub.tools_calls, 7);
    check_ll("TOOLS 不改 seq_status", s.seq_status, SEQ_STATUS_IDLE);
}

/* 焦点步 = 焦点轨 × 窗口列 → 引擎绝对步；锁的参数 = 状态层在**焦点轨**上记录的最近
 * 一次参数写（单写与批量），值 = 该轨当前参数。 */
static void case_lock_focus_and_fill_step(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    const uint32_t P29 = 29, P30 = 30, P31 = 31;

    apply(CMD_SET_TRACK, 0, 0, 0); /* 选中轨 0（≠ 焦点轨）：p[] 投影是轨 0 的 */
    state_set_focus(2, 3);
    apply(CMD_SET_WINDOW, 0, 16, 16); /* 焦点列 3 → 绝对步 19 */
    g_stub.snap.trk[2].len = 32;      /* R12：聚焦步须在本轨 LEN 内（bank1 的步要 LEN>16） */
    g_stub.snap.trk[3].len = 32;
    g_stub.step[2][19] = (sloop_step_t){ .n = 1, .note = { 60, 0, 0, 0 }, .time = 0, .fill = 0 };
    state_sync_from_engine();

    state_get_copy(&s);
    check_ll("last_param 初值 = 无", s.last_param.id, 0xFF);
    apply(CMD_SET_PARAM, 0, P30, 0);
    state_get_copy(&s);
    check_ll("非焦点轨的参数写不记录", s.last_param.id, 0xFF);
    apply(CMD_SET_PARAM, 2, P29, 11);
    state_get_copy(&s);
    check_ll("焦点轨单写记录 (track,id)", (s.last_param.track << 8) | s.last_param.id, (2 << 8) | 29);
    apply(CMD_SET_PARAM, 0, P30, 0);
    state_get_copy(&s);
    check_ll("随后的非焦点轨写不改记录", (s.last_param.track << 8) | s.last_param.id, (2 << 8) | 29);

    /* LOCK：track 2 / 绝对步 19 / last_param / 值 = 轨 2 当前参数 */
    uint32_t locks0 = g_stub.seq_lock_set_calls;
    apply(CMD_LOCK_FOCUS, 1, 0, 0);
    check_ll("LOCK_FOCUS 调 lock_set", g_stub.seq_lock_set_calls - locks0, 1);
    check_ll("LOCK_FOCUS track = 焦点轨", g_stub.last_seq_track, 2);
    check_ll("LOCK_FOCUS step = 窗口绝对步", g_stub.last_seq_step, 19);
    check_ll("LOCK_FOCUS param = last_param", g_stub.last_seq_param, 29);
    check_ll("LOCK_FOCUS value = 该轨当前参数（不是选中轨的 p[]）", g_stub.last_seq_value, 11);
    state_get_copy(&s);
    check_ll("LOCK_FOCUS → seq ok", s.seq_status, SEQ_STATUS_OK);
    check_ll("LOCK_FOCUS 不改 tools_status", s.tools_status, APP_TOOLS_STATUS_IDLE);

    /* UNLOCK：有锁 → lock_del 同键；批量写的最后一对成为 last_param */
    const sloop_param_pair_t batch[] = { { 5, 1 }, { 31, 2 } };
    apply_param_batch(2, batch, 2);
    state_get_copy(&s);
    check_ll("批量写记录最后一对（单写之前）", (s.last_param.track << 8) | s.last_param.id, (2 << 8) | 31);
    apply(CMD_SET_PARAM, 2, P31, 0); /* 批量后同 id 再写：值取引擎 */
    g_stub.param[2][P31] = 9;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("批量后 last_param 保持", (s.last_param.track << 8) | s.last_param.id, (2 << 8) | 31);
    const sloop_param_pair_t other[] = { { 6, 1 }, { 7, 2 } };
    apply_param_batch(0, other, 2);
    state_get_copy(&s);
    check_ll("非焦点轨的批量写不记录", (s.last_param.track << 8) | s.last_param.id, (2 << 8) | 31);
    apply(CMD_LOCK_FOCUS, 1, 0, 0);
    check_ll("LOCK_FOCUS 批量后的 param", g_stub.last_seq_param, 31);
    check_ll("LOCK_FOCUS 值取引擎回读", g_stub.last_seq_value, 9);
    uint32_t dels0 = g_stub.seq_lock_del_calls;
    apply(CMD_LOCK_FOCUS, 0, 0, 0);
    check_ll("UNLOCK 调 lock_del", g_stub.seq_lock_del_calls - dels0, 1);
    check_ll("UNLOCK 同键", (g_stub.last_seq_track << 16) | (g_stub.last_seq_step << 8) | g_stub.last_seq_param,
             (2 << 16) | (19 << 8) | 31);
    state_get_copy(&s);
    check_ll("UNLOCK → seq ok", s.seq_status, SEQ_STATUS_OK);

    /* UNLOCK 没有对应的锁：not_found、不调 lock_del */
    dels0 = g_stub.seq_lock_del_calls;
    apply(CMD_LOCK_FOCUS, 0, 0, 0);
    check_ll("无锁 UNLOCK 不调 lock_del", g_stub.seq_lock_del_calls - dels0, 0);
    state_get_copy(&s);
    check_ll("无锁 UNLOCK → not_found", s.seq_status, SEQ_STATUS_NOT_FOUND);

    /* a 越界：invalid、不调引擎 */
    locks0 = g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls + g_stub.lock_list_calls;
    apply(CMD_LOCK_FOCUS, 2, 0, 0);
    check_ll("LOCK_FOCUS a 越界不调引擎", g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls + g_stub.lock_list_calls - locks0, 0);
    state_get_copy(&s);
    check_ll("LOCK_FOCUS a 越界 → invalid", s.seq_status, SEQ_STATUS_INVALID);

    /* R12：锁/fill 的范围 = 聚焦步 < 本轨 LEN（上游 ui_layers.c 的 held-step 循环），不要求有音 */
    g_stub.step[2][19] = (sloop_step_t){ .n = 0, .time = 2 };
    state_sync_from_engine();
    apply(CMD_LOCK_FOCUS, 1, 0, 0);
    state_get_copy(&s);
    check_ll("LEN 内的空步可以加锁（R12）", s.seq_status, SEQ_STATUS_OK);
    g_stub.step[2][19] = (sloop_step_t){ .n = 1, .note = { 62, 0, 0, 0 }, .time = 1 }; /* TIE */
    state_sync_from_engine();
    uint32_t fills0 = g_stub.seq_fill_calls;
    apply(CMD_FILL_STEP, 0, 0, 2);
    check_ll("TIE 步的 FILL 透传（R12）", g_stub.seq_fill_calls - fills0, 1);
    /* 超出本轨 LEN 的步：not_found、不调引擎 */
    g_stub.step[2][19] = (sloop_step_t){ .n = 1, .note = { 62, 0, 0, 0 }, .time = 0 };
    g_stub.snap.trk[2].len = 10; /* 聚焦步 = 16 + 3 = 19 ≥ LEN */
    state_sync_from_engine();
    locks0 = g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls + g_stub.lock_list_calls;
    fills0 = g_stub.seq_fill_calls;
    apply(CMD_LOCK_FOCUS, 1, 0, 0);
    apply(CMD_FILL_STEP, 0, 0, 1);
    check_ll("LEN 之外的步：LOCK/FILL 不调引擎",
             g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls + g_stub.lock_list_calls - locks0 +
                 g_stub.seq_fill_calls - fills0, 0);
    state_get_copy(&s);
    check_ll("LEN 之外的步 → not_found（页面 NO STEP）", s.seq_status, SEQ_STATUS_NOT_FOUND);
    g_stub.snap.trk[2].len = 32;
    state_sync_from_engine();

    /* FILL：v 透传到焦点轨的绝对步；越界 invalid；鼓轨按 lane 位图判定有音 */
    g_stub.step[2][19] = (sloop_step_t){ .n = 1, .note = { 62, 0, 0, 0 }, .time = 0 };
    state_sync_from_engine();
    for (uint32_t v = 0; v < 4u; v++) {
        apply(CMD_FILL_STEP, 0, 0, (uint16_t)v);
        check_ll("FILL_STEP v 透传", g_stub.last_seq_value, (int32_t)v);
        check_ll("FILL_STEP track/step", (g_stub.last_seq_track << 8) | g_stub.last_seq_step, (2 << 8) | 19);
    }
    fills0 = g_stub.seq_fill_calls;
    apply(CMD_FILL_STEP, 0, 0, 4);
    apply(CMD_FILL_STEP, 0, 0, 0xFFFF);
    check_ll("FILL_STEP v 越界不调引擎", g_stub.seq_fill_calls - fills0, 0);
    state_get_copy(&s);
    check_ll("FILL_STEP v 越界 → invalid", s.seq_status, SEQ_STATUS_INVALID);
    state_set_focus(3, 3);
    g_stub.raw_dstep[19].on[0] = 0x10;
    state_sync_from_engine();
    fills0 = g_stub.seq_fill_calls;
    apply(CMD_FILL_STEP, 0, 0, 2);
    check_ll("鼓轨 FILL 透传", g_stub.seq_fill_calls - fills0, 1);
    check_ll("鼓轨 FILL track = 3", g_stub.last_seq_track, 3);
    g_stub.snap.trk[3].len = 10;
    state_sync_from_engine();
    fills0 = g_stub.seq_fill_calls;
    apply(CMD_FILL_STEP, 0, 0, 2);
    check_ll("鼓轨 LEN 之外的步：FILL 不调引擎", g_stub.seq_fill_calls - fills0, 0);
    g_stub.snap.trk[3].len = 32;
    state_sync_from_engine();

    /* 没有可锁的参数：焦点轨从未写过参数 → not_found、不调引擎 */
    stub_engine_reset();
    state_init();
    g_stub.step[1][4] = (sloop_step_t){ .n = 1, .note = { 60, 0, 0, 0 }, .time = 0 };
    state_set_focus(1, 4);
    state_sync_from_engine();
    apply(CMD_SET_PARAM, 0, P29, 0); /* 只写过轨 0 */
    locks0 = g_stub.seq_lock_set_calls + g_stub.lock_list_calls;
    apply(CMD_LOCK_FOCUS, 1, 0, 0);
    apply(CMD_LOCK_FOCUS, 0, 0, 0);
    check_ll("焦点轨没有已记录参数：不调引擎", g_stub.seq_lock_set_calls + g_stub.lock_list_calls - locks0, 0);
    state_get_copy(&s);
    check_ll("没有已记录参数 → not_found", s.seq_status, SEQ_STATUS_NOT_FOUND);

    /* 引擎拒绝逐项映射：不可锁（INVALID_ARG）/ 锁表满（NO_MEM）/ 冻结 */
    apply(CMD_SET_PARAM, 1, P29, 0);
    const struct { esp_err_t ret; uint8_t status; } results[] = {
        { ESP_ERR_INVALID_ARG, SEQ_STATUS_INVALID },
        { ESP_ERR_NO_MEM, SEQ_STATUS_FULL },
        { ESP_ERR_INVALID_STATE, SEQ_STATUS_FROZEN },
    };
    for (uint32_t i = 0; i < sizeof(results) / sizeof(results[0]); i++) {
        g_stub.seq_ret = results[i].ret;
        apply(CMD_LOCK_FOCUS, 1, 0, 0);
        state_get_copy(&s);
        check_ll("LOCK_FOCUS 错误码映射", s.seq_status, results[i].status);
    }
    g_stub.seq_ret = ESP_OK;
    /* 诊断冻结：加锁与解锁都回 FROZEN，且不查锁表（冻结时 lock_list 回 0，会误报 NO LOCK）、不调引擎 */
    g_stub.seq_frozen = true;
    uint32_t lists0 = g_stub.lock_list_calls;
    locks0 = g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls;
    apply(CMD_LOCK_FOCUS, 0, 0, 0);
    apply(CMD_LOCK_FOCUS, 1, 0, 0);
    state_get_copy(&s);
    check_ll("冻结：UNLOCK → frozen", s.seq_status, SEQ_STATUS_FROZEN);
    check_ll("冻结：LOCK/UNLOCK 不查锁表、不调引擎",
             g_stub.lock_list_calls - lists0 + g_stub.seq_lock_set_calls + g_stub.seq_lock_del_calls - locks0, 0);
    g_stub.seq_frozen = false;

    /* 记录属于轨 1；焦点移到从未写过参数的轨 2（有音的步）⇒ 不拿轨 1 的参数去锁轨 2 */
    g_stub.step[2][5] = (sloop_step_t){ .n = 1, .note = { 64, 0, 0, 0 }, .time = 0 };
    state_set_focus(2, 5);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("前提：last_param 仍属于轨 1", (s.last_param.track << 8) | s.last_param.id, (1 << 8) | 29);
    locks0 = g_stub.seq_lock_set_calls + g_stub.lock_list_calls;
    apply(CMD_LOCK_FOCUS, 1, 0, 0);
    check_ll("焦点换轨后不调引擎", g_stub.seq_lock_set_calls + g_stub.lock_list_calls - locks0, 0);
    state_get_copy(&s);
    check_ll("焦点换轨 → not_found", s.seq_status, SEQ_STATUS_NOT_FOUND);
    state_set_focus(1, 4);
    state_sync_from_engine();

}

/* last_param 不被 sync 覆盖
/* last_param 不被 sync 覆盖（UI 局部态同类），选轨/整份刷新也不清。 */
static void case_last_param_survives_sync(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    state_set_focus(1, 0);
    apply(CMD_SET_PARAM, 1, 29, 0);
    state_sync_from_engine();
    apply(CMD_SET_TRACK, 3, 0, 0);
    state_get_copy(&s);
    check_ll("sync/选轨后 last_param 保持", (s.last_param.track << 8) | s.last_param.id, (1 << 8) | 29);
    state_init();
    state_get_copy(&s);
    check_ll("state_init 清 last_param", s.last_param.id, 0xFF);
}

/* last_param 只记**能生效**的写：诊断冻结、或该 id 在这条轨上没有描述符（引擎会丢弃）时不记录。 */
static void case_last_param_only_effective_writes(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    state_set_focus(1, 0);
    apply(CMD_SET_PARAM, 1, 29, 0);
    state_get_copy(&s);
    check_ll("前提：生效的写被记录", s.last_param.id, 29);

    g_stub.seq_frozen = true;
    apply(CMD_SET_PARAM, 1, 30, 0);
    state_get_copy(&s);
    check_ll("冻结期间的参数写不记录", s.last_param.id, 29);
    g_stub.seq_frozen = false;

    g_stub.no_desc_id = 30;
    apply(CMD_SET_PARAM, 1, 30, 0);
    state_get_copy(&s);
    check_ll("该轨无描述符的 id 不记录", s.last_param.id, 29);
    g_stub.no_desc_id = 0xFFFFFFFFu;

    const sloop_param_pair_t batch[] = { { 30, 1 }, { 31, 2 } };
    g_stub.no_desc_id = 31;
    apply_param_batch(1, batch, 2);
    state_get_copy(&s);
    check_ll("批量：最后一对无描述符 ⇒ 记前一对生效的", s.last_param.id, 30);
    g_stub.no_desc_id = 0xFFFFFFFFu;
    apply(CMD_SET_PARAM, 1, 31, 0);
    state_get_copy(&s);
    check_ll("有描述符的 id 恢复记录", s.last_param.id, 31);
}

/* ---------------- 5B-3 Task 1：FM-1 链路投影（provider 回调） ---------------- */

static int g_link_provider_calls;
static state_link_t g_link_src;

/* 模拟 main.c 的 provider：整结构体写入（先清零再填），不碰 valid（由状态层置位）。 */
static void link_provider_stub(state_link_t *out)
{
    g_link_provider_calls++;
    state_link_t v = g_link_src;
    v.valid = false;
    *out = v;
}

static void fill_link_pattern(state_link_t *l, bool link)
{
    memset(l, 0, sizeof *l);
    l->host_ok = true;
    l->link = link;
    l->vid = 0x1209;
    l->pid = link ? 0x0001 : 0x0000;
    snprintf(l->product, sizeof l->product, "%s", link ? "Felucca" : "");
    l->midi_interface = 2;
    l->ep_in = 0x81;
    l->ep_out = 0x01;
    l->rx_frames = 1234;
    l->tx_frames = 567;
    l->rx_drops = 8;
    l->open_fail = 2;
    l->info_valid = link;
    snprintf(l->version, sizeof l->version, "%s", link ? "FELUCCA SLOOP 2.8.5" : "");
    l->nengines = 16;
    l->p_count = 109;
    l->g_count = 50;
    l->nstep = 64;
    l->pe0 = 42;
    l->ntrk = 3;
    l->proto = 12;
    l->pings = 99;
    l->timeouts = 3;
    l->stray = 1;
    l->events_total = 77;
    l->watch_on = true;
}

/* ① 未注册 provider：init 后与 sync 后 link 都全零、valid=false。 */
static void case_link_unregistered_zero(void)
{
    state_set_link_provider(NULL);
    stub_engine_reset();
    state_init();
    app_state_t s;
    const state_link_t zero = { 0 };

    state_get_copy(&s);
    check_ll("init：link 全零", memcmp(&s.link, &zero, sizeof zero), 0);
    check_ll("init：valid=0", s.link.valid, 0);

    g_link_provider_calls = 0;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("sync 后 link 仍全零", memcmp(&s.link, &zero, sizeof zero), 0);
    check_ll("sync 后 valid=0", s.link.valid, 0);
    check_ll("未注册不调用任何 provider", g_link_provider_calls, 0);
}

/* ② 注册 provider：每拍 sync 调一次、整份拷贝每个字段、valid 置位、state_get_copy 可见；
 * 投影跟随 provider 输出变化（不留旧值）；sync 的其它投影照常。 */
static void case_link_provider_copies_fields(void)
{
    state_set_link_provider(NULL);
    stub_engine_reset();
    state_init();
    app_state_t s;
    const state_link_t zero = { 0 };

    fill_link_pattern(&g_link_src, true);
    g_link_provider_calls = 0;
    state_set_link_provider(link_provider_stub);
    state_get_copy(&s);
    check_ll("注册本身不填投影（等 sync）", memcmp(&s.link, &zero, sizeof zero), 0);
    check_ll("注册本身不调 provider", g_link_provider_calls, 0);

    state_sync_from_engine();
    check_ll("sync 调 provider 一次", g_link_provider_calls, 1);
    state_get_copy(&s);
    check_ll("sync 后 valid=1（状态层置位）", s.link.valid, 1);
    check_ll("host_ok", s.link.host_ok, 1);
    check_ll("link", s.link.link, 1);
    check_ll("vid", s.link.vid, 0x1209);
    check_ll("pid", s.link.pid, 0x0001);
    CHECK(strcmp(s.link.product, "Felucca") == 0);
    check_ll("midi_interface", s.link.midi_interface, 2);
    check_ll("ep_in", s.link.ep_in, 0x81);
    check_ll("ep_out", s.link.ep_out, 0x01);
    check_ll("rx_frames", s.link.rx_frames, 1234);
    check_ll("tx_frames", s.link.tx_frames, 567);
    check_ll("rx_drops", s.link.rx_drops, 8);
    check_ll("open_fail", s.link.open_fail, 2);
    check_ll("info_valid", s.link.info_valid, 1);
    CHECK(strcmp(s.link.version, "FELUCCA SLOOP 2.8.5") == 0);
    check_ll("nengines", s.link.nengines, 16);
    check_ll("p_count", s.link.p_count, 109);
    check_ll("g_count", s.link.g_count, 50);
    check_ll("nstep", s.link.nstep, 64);
    check_ll("pe0", s.link.pe0, 42);
    check_ll("ntrk", s.link.ntrk, 3);
    check_ll("proto", s.link.proto, 12);
    check_ll("pings", s.link.pings, 99);
    check_ll("timeouts", s.link.timeouts, 3);
    check_ll("stray", s.link.stray, 1);
    check_ll("events_total", s.link.events_total, 77);
    check_ll("watch_on", s.link.watch_on, 1);
    state_link_t want = g_link_src;
    want.valid = true;
    check_ll("整结构体逐字节等于 provider 输出 + valid", memcmp(&s.link, &want, sizeof want), 0);

    stub_engine_set_global(1, 33);
    fill_link_pattern(&g_link_src, false);
    g_link_src.rx_frames = 4321;
    g_link_src.pings = 100;
    state_sync_from_engine();
    check_ll("第二拍 sync 再调一次", g_link_provider_calls, 2);
    state_get_copy(&s);
    check_ll("sync 的其它投影照常（g[1]）", s.g[1], 33);
    check_ll("链路断开后 link=0", s.link.link, 0);
    check_ll("断开后 info_valid=0", s.link.info_valid, 0);
    check_ll("断开后 version 清空", s.link.version[0], 0);
    check_ll("断开后 product 清空", s.link.product[0], 0);
    check_ll("计数跟随 provider（rx）", s.link.rx_frames, 4321);
    check_ll("计数跟随 provider（pings）", s.link.pings, 100);
    check_ll("断开后 valid 仍为 1（已填充过）", s.link.valid, 1);
    want = g_link_src;
    want.valid = true;
    check_ll("第二拍整结构体逐字节一致", memcmp(&s.link, &want, sizeof want), 0);
}

/* ③ 注销（fn=NULL）：投影立即清零、valid=false；之后的 sync 不调用 provider、保持全零。 */
static void case_link_provider_unregister_clears(void)
{
    state_set_link_provider(NULL);
    stub_engine_reset();
    state_init();
    app_state_t s;
    const state_link_t zero = { 0 };

    fill_link_pattern(&g_link_src, true);
    state_set_link_provider(link_provider_stub);
    g_link_provider_calls = 0;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("前提：已填充 valid=1", s.link.valid, 1);
    check_ll("前提：rx_frames 非零", s.link.rx_frames, 1234);

    state_set_link_provider(NULL);
    state_get_copy(&s);
    check_ll("注销即清零", memcmp(&s.link, &zero, sizeof zero), 0);
    check_ll("注销后 valid=0", s.link.valid, 0);

    g_link_provider_calls = 0;
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("注销后 sync 不调 provider", g_link_provider_calls, 0);
    check_ll("注销后 sync 仍全零", memcmp(&s.link, &zero, sizeof zero), 0);
}

/* ④ 回执交付缝（5D-1a 评审 I1）：provider 放进 seq_status_rc 的值只在 sync 的写回里生效（注册本身不交付），
 * 交付后投影 = provider 输出 + valid − rc；注销 provider 后已交付的值留着。 */
static void case_link_provider_receipt_delivery(void)
{
    state_set_link_provider(NULL);
    stub_engine_reset();
    state_init();
    app_state_t s;

    fill_link_pattern(&g_link_src, true);
    g_link_src.seq_status_rc = SEQ_STATUS_INVALID;
    state_set_link_provider(link_provider_stub);
    check_ll("注册本身不交付（等 sync）", state_read_seq_status(), SEQ_STATUS_IDLE);
    state_sync_from_engine();
    check_ll("sync 交付 ⇒ seq_status = INVALID", state_read_seq_status(), SEQ_STATUS_INVALID);
    state_get_copy(&s);
    state_link_t want = g_link_src;
    want.valid = true;
    want.seq_status_rc = 0;
    check_ll("投影 = provider 输出 + valid − 已交付的 rc", memcmp(&s.link, &want, sizeof want), 0);
    state_set_link_provider(NULL);
    check_ll("注销后已交付的值留着", state_read_seq_status(), SEQ_STATUS_INVALID);
}

/* ---------------- 5C-3 Task 1：执行端分派与双模式切换（ADR-014） ----------------
 * 假执行端记录收到的命令；exec_mapped 模拟 Task 2 的映射表（只接管 ADR1 的 8 类编辑），
 * 其余命令回 false。本地引擎是否被动过用 eng_view（= `ENG SNAP` 的读法：sloop_core_read +
 * read_params）与替身的写计数判定——host 上没有 sloop_store_live_hash，替身后端就是它哈希的内容。 */

static struct {
    edit_cmd_t last;
    uint32_t calls;
    bool accept;
    void *user_seen;
} g_exec;

static bool exec_stub(const edit_cmd_t *cmd, void *user)
{
    g_exec.calls++;
    g_exec.last = *cmd;
    g_exec.user_seen = user;
    return g_exec.accept;
}

static bool exec_mapped(const edit_cmd_t *cmd, void *user)
{
    (void)exec_stub(cmd, user);
    switch (cmd->type) {
    case CMD_SET_PARAM:
    case CMD_SET_PARAM_BATCH:
    case CMD_SET_GLOBAL:
    case CMD_SET_BPM:
    case CMD_SELECT_TRACK:
    case CMD_SET_TRACK:
    case CMD_MUTE:
    case CMD_SOLO:
    case CMD_SET_ENGINE:
    case CMD_SET_PRESET: return true;
    default: return false;
    }
}

typedef struct {
    sloop_core_snapshot_t core;
    int16_t p[SLOOP_CORE_P_COUNT], g[SLOOP_CORE_G_COUNT];
} eng_view_t;

static void eng_view(eng_view_t *v)
{
    sloop_core_read(&v->core);
    sloop_core_read_params(v->core.selected_track, v->p, v->g);
}

static bool eng_view_equal(const eng_view_t *a, const eng_view_t *b)
{
    return memcmp(&a->core, &b->core, sizeof a->core) == 0 &&
           memcmp(a->p, b->p, sizeof a->p) == 0 && memcmp(a->g, b->g, sizeof a->g) == 0;
}

/* ① 默认 LOCAL：执行端已注册也永不被调用；命令照常写本地引擎；state_apply 回 true。 */
static void case_mode_local_never_calls_executor(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_set_executor(exec_stub, (void *)&g_exec);
    g_exec.accept = true;
    g_exec.calls = 0;
    check_ll("默认 LOCAL", state_mode(), APP_MODE_LOCAL);

    apply(CMD_SET_PARAM, 0, 10, 50);
    apply(CMD_SET_GLOBAL, 3, 0, 60);
    apply(CMD_MUTE, 1, 0, 0);
    apply(CMD_TOGGLE_STEP, 0, 0, 0);
    check_ll("LOCAL 不调执行端", g_exec.calls, 0);
    check_ll("本地参数写落引擎", g_stub.set_params_calls, 1);
    check_ll("本地步写落引擎", g_stub.write_step_calls, 1);
    check_ll("本地 mute 落引擎", g_stub.set_mute_calls, 1);

    edit_cmd_t cmd = { .type = CMD_SET_GLOBAL, .a = 1, .v = 70 };
    CHECK(state_apply(&cmd));
    CHECK(!state_apply(NULL));
    state_get_copy(&s);
    check_ll("mode 投影", s.mode, APP_MODE_LOCAL);
    check_ll("LOCAL 下 edit_rejected=0", s.edit_rejected, 0);
    check_ll("NULL 命令不置拒绝", s.edit_rejected, 0);
}

/* ② COMPANION：参数/批量/全局/BPM/选轨×2/mute/solo/引擎/预置原样交给执行端（含 user 指针），
 * 本地引擎的写入口一个都不被调，ENG SNAP 视图与切换前逐字节相同；回 true、不置拒绝。 */
static void case_companion_routes_edits_to_executor(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_PARAM, 0, 10, 50);
    apply(CMD_MUTE, 1, 0, 0);
    apply(CMD_SELECT_TRACK, 2, 0, 0);
    state_sync_from_engine();
    eng_view_t base;
    eng_view(&base);

    state_set_executor(exec_mapped, (void *)&g_exec);
    g_exec.calls = 0;
    state_set_mode(APP_MODE_COMPANION);
    check_ll("前提：mode = COMPANION", state_mode(), APP_MODE_COMPANION);

    static const sloop_param_pair_t pairs[] = { { 10, 1 }, { 11, 2 } };
    const edit_cmd_t cmds[] = {
        { .type = CMD_SET_PARAM, .a = 0, .b = 11, .v = 77 },
        { .type = CMD_SET_PARAM_BATCH, .a = 0, .p = pairs, .n = 2 },
        { .type = CMD_SET_GLOBAL, .a = 4, .v = 88 },
        { .type = CMD_SET_BPM, .v = 150 },
        { .type = CMD_SELECT_TRACK, .a = 1 },
        { .type = CMD_SET_TRACK, .a = 3 },
        { .type = CMD_MUTE, .a = 0 },
        { .type = CMD_SOLO, .a = 3 },
        { .type = CMD_SET_ENGINE, .a = 0, .v = 5 },
        { .type = CMD_SET_PRESET, .a = 0, .v = 2 },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        CHECK(state_apply(&cmds[i]));
        check_ll("执行端看到的 type", g_exec.last.type, cmds[i].type);
        check_ll("执行端看到的 a", g_exec.last.a, cmds[i].a);
        check_ll("执行端看到的 b", g_exec.last.b, cmds[i].b);
        check_ll("执行端看到的 v", g_exec.last.v, cmds[i].v);
        check_ll("执行端看到的 n", g_exec.last.n, cmds[i].n);
        CHECK(g_exec.last.p == cmds[i].p);
    }
    check_ll("执行端调用次数", g_exec.calls, 10);
    CHECK(g_exec.user_seen == (void *)&g_exec);
    check_ll("参数批量被接管", g_stub.set_params_calls, 1); /* 只有切换前那一次 */
    check_ll("全局不落本地", g_stub.set_global_calls, 0);
    check_ll("mute 不落本地", g_stub.set_mute_calls, 1);     /* 只有切换前那一次 */
    check_ll("solo 不落本地", g_stub.set_solo_calls, 0);
    check_ll("选轨不落本地", g_stub.select_calls, 1);         /* 只有切换前那一次 */
    check_ll("换引擎不落本地", g_stub.set_engine_calls, 0);
    check_ll("换预置不落本地", g_stub.apply_preset_calls, 0);
    state_sync_from_engine();
    eng_view_t now;
    eng_view(&now);
    CHECK(eng_view_equal(&now, &base));
    state_get_copy(&s);
    check_ll("mode 投影", s.mode, APP_MODE_COMPANION);
    check_ll("p[] 仍是本地会话（选中轨 2 的投影）", s.p[10], base.p[10]);
    check_ll("g[] 仍是本地会话", s.g[4], base.g[4]);
    check_ll("选中轨仍是本地会话", s.core.selected_track, 2);
    check_ll("edit_rejected=0", s.edit_rejected, 0);
    check_ll("被接管的换音命令回 OK（Sound picker 读此状态）", s.sound_status, APP_SOUND_STATUS_OK);
}

/* ③ COMPANION：音序/走带/发声/声音设计/本地存储命令——执行端看过并回 false ⇒ state_apply
 * 回 false、不写本地引擎（ENG SNAP 视图不变）、edit_rejected=1 并记命令类型；之后一条被接管的
 * 命令把拒绝标志清掉。 */
static void case_companion_rejects_unmapped(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_PARAM, 0, 10, 50);
    state_sync_from_engine();
    eng_view_t base;
    eng_view(&base);
    state_set_executor(exec_mapped, NULL);
    g_exec.calls = 0;
    state_set_mode(APP_MODE_COMPANION);

    static const sloop_step_edit_t edit = { .track = 0, .step = 0, .op = SEQ_STEP_CLEAR };
    static const sloop_dstep_t dstep = { 0 };
    const edit_cmd_t cmds[] = {
        { .type = CMD_NOTE_ON, .a = 0, .v = 60 },
        { .type = CMD_PLAY },
        { .type = CMD_PLAY_BUTTON, .a = 1 },
        { .type = CMD_DRUM_HIT, .a = 2, .v = 100 },
        { .type = CMD_TOGGLE_STEP, .a = 0, .b = 3 },
        { .type = CMD_ERASE_NOTE, .a = 0, .b = 3, .v = 60 },
        { .type = CMD_STEP_EDIT, .p = &edit },
        { .type = CMD_PATTERN, .a = 0, .b = 0 },
        { .type = CMD_SET_MICRO, .a = 0, .b = 0, .v = 5 },
        { .type = CMD_LOCK_SET, .a = 0, .b = 0, .n = 1, .v = 10 },
        { .type = CMD_DRUM_STEP_WRITE, .b = 0, .p = &dstep },
        { .type = CMD_REC_TOGGLE },
        { .type = CMD_SECTION_LOAD, .a = 1 },
        { .type = CMD_CHAIN_BEGIN, .a = 0 },
        { .type = CMD_SONG_MODE, .a = 1 },
        { .type = CMD_DSYN_SET, .a = 0, .b = 0, .n = 0, .v = 1 },
        { .type = CMD_FM6_SET, .a = 0, .b = 0, .n = 0, .v = 1 },
        { .type = CMD_PROJECT_LOAD, .a = 1 },
        { .type = CMD_TOOLS, .a = 0 },
        { .type = CMD_LIVE_FX, .a = 0, .v = 1 },
        { .type = CMD_LIVE_THROW, .a = 1 },
        { .type = CMD_MASTER, .a = 64 },
        { .type = CMD_LIVE_ROLL, .a = 0, .b = 60, .n = 1 },
        { .type = CMD_LIVE_ERASE, .a = 0, .b = 60, .n = 1 },
        { .type = CMD_DRUM_TUNE, .a = 0, .v = 8 },
        { .type = CMD_DRUM_DECAY, .a = 0, .v = 4 },
    };
    const size_t n = sizeof cmds / sizeof cmds[0];
    for (size_t i = 0; i < n; i++) {
        CHECK(!state_apply(&cmds[i]));
        check_ll("执行端看到的 type", g_exec.last.type, cmds[i].type);
    }
    check_ll("执行端对每条都被咨询", g_exec.calls, n);
    check_ll("音符不发本地", g_stub.note_calls, 0);
    check_ll("走带不落本地", g_stub.play_calls, 1); /* 只有 state_set_mode 的 stop */
    check_ll("物理 PLAY 不落本地", g_stub.play_button_calls, 0);
    check_ll("鼓 hit 不落本地", g_stub.drum_hit_calls, 0);
    check_ll("步写不落本地", g_stub.write_step_calls, 0);
    check_ll("STEP_EDIT 不落本地", g_stub.seq_step_edit_calls, 0);
    check_ll("PATTERN 不落本地", g_stub.seq_pattern_calls, 0);
    check_ll("micro 不落本地", g_stub.seq_micro_calls, 0);
    check_ll("lock 不落本地", g_stub.seq_lock_set_calls, 0);
    check_ll("dstep 不落本地", g_stub.seq_dstep_write_calls, 0);
    check_ll("REC 不落本地", g_stub.rec_toggle_calls, 0);
    check_ll("section 不落本地", g_stub.section_calls, 0);
    check_ll("chain 不落本地", g_stub.chain_begin_calls, 0);
    check_ll("SONG 模式不落本地", g_stub.song_mode_calls, 0);
    check_ll("DSYN 不落本地", g_stub.dsyn_set_calls, 0);
    check_ll("FM6 不落本地", g_stub.fm6_set_calls, 0);
    check_ll("存储不落本地", g_stub.store_calls, 0);
    check_ll("settings 不落本地", g_stub.settings_set_calls, 0);
    check_ll("TOOLS 不落本地", g_stub.tools_calls, 0);
    state_sync_from_engine();
    eng_view_t now;
    eng_view(&now);
    CHECK(eng_view_equal(&now, &base));
    state_get_copy(&s);
    check_ll("edit_rejected=1", s.edit_rejected, 1);
    check_ll("拒绝类型 = 最后一条", s.edit_rejected_type, CMD_DRUM_DECAY);

    edit_cmd_t ok = { .type = CMD_SET_PARAM, .a = 0, .b = 10, .v = 99 };
    CHECK(state_apply(&ok));
    state_get_copy(&s);
    check_ll("被接管的命令清拒绝标志", s.edit_rejected, 0);
    check_ll("被接管后本地参数不变", s.p[10], 50);
}

/* ④b M1 回归：本地类命令不得清掉此前被拒命令留下的 edit_rejected 标记。 */
static void case_companion_local_only_keeps_rejection(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_set_executor(exec_mapped, NULL);
    state_set_mode(APP_MODE_COMPANION);
    edit_cmd_t tstep = { .type = CMD_TOGGLE_STEP, .a = 0, .b = 0 };
    CHECK(!state_apply(&tstep));
    state_get_copy(&s);
    check_ll("拒后 edit_rejected=1", s.edit_rejected, 1);
    edit_cmd_t win = { .type = CMD_SET_WINDOW, .b = 32, .v = 8 };
    CHECK(state_apply(&win));
    state_get_copy(&s);
    check_ll("步窗照常生效", s.window.window_start, 32);
    check_ll("本地类命令不清拒绝标记", s.edit_rejected, 1);
    edit_cmd_t bright = { .type = CMD_SYS_BRIGHT, .v = 55 };
    CHECK(state_apply(&bright));
    state_get_copy(&s);
    check_ll("SYS 类命令不清拒绝标记", s.edit_rejected, 1);
}

/* ④ COMPANION 下不经执行端的命令（步窗/Tab5 设置/SELFTEST 请求）照常本地处理，执行端不被咨询。 */
static void case_companion_local_only_pass_through(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_set_executor(exec_mapped, NULL);
    g_exec.calls = 0;
    state_set_mode(APP_MODE_COMPANION);

    edit_cmd_t win = { .type = CMD_SET_WINDOW, .b = 32, .v = 8 };
    CHECK(state_apply(&win));
    edit_cmd_t bright = { .type = CMD_SYS_BRIGHT, .v = 55 };
    CHECK(state_apply(&bright));
    edit_cmd_t vol = { .type = CMD_SYS_VOLUME, .v = 30 };
    CHECK(state_apply(&vol));
    edit_cmd_t out = { .type = CMD_SYS_OUTPUT, .v = 0 };
    CHECK(state_apply(&out));
    edit_cmd_t st = { .type = CMD_SELFTEST_RUN };
    CHECK(state_apply(&st));
    edit_cmd_t settings = { .type = CMD_SETTINGS_SET, .a = SLOOP_SET_LOWCUT, .v = 1 };
    CHECK(state_apply(&settings));

    state_get_copy(&s);
    check_ll("步窗照常", (s.window.window_start << 8) | s.window.window_len, (32 << 8) | 8);
    check_ll("亮度照常", g_stub.hal_bright, 55);
    check_ll("音量照常", g_stub.hal_vol, 30);
    check_ll("输出路由照常", g_stub.hal_out_calls, 1);
    check_ll("SELFTEST 请求照常", s.selftest_req, 1);
    check_ll("Tab5 settings 照常本地生效", g_stub.settings_set_calls, 1);
    check_ll("执行端不被咨询", g_exec.calls, 0);
    check_ll("edit_rejected=0", s.edit_rejected, 0);
}

/* ⑤ COMPANION 且没有执行端（未注册 / 已注销）：每条编辑都被拒绝，绝不落本地。 */
static void case_companion_without_executor_rejects_all(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    apply(CMD_SET_PARAM, 0, 10, 50);
    state_sync_from_engine();
    eng_view_t base;
    eng_view(&base);

    state_set_mode(APP_MODE_COMPANION);
    const edit_cmd_t cmds[] = {
        { .type = CMD_SET_PARAM, .a = 0, .b = 10, .v = 1 },
        { .type = CMD_SET_GLOBAL, .a = 0, .v = 1 },
        { .type = CMD_MUTE, .a = 0 },
        { .type = CMD_SELECT_TRACK, .a = 1 },
        { .type = CMD_TOGGLE_STEP, .a = 0, .b = 0 },
        { .type = CMD_PLAY },
        { .type = CMD_NOTE_ON, .a = 0, .v = 60 },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) CHECK(!state_apply(&cmds[i]));
    state_get_copy(&s);
    check_ll("未注册：edit_rejected=1", s.edit_rejected, 1);
    check_ll("未注册：拒绝类型", s.edit_rejected_type, CMD_NOTE_ON);

    state_set_executor(exec_stub, NULL);
    state_set_executor(NULL, NULL);
    edit_cmd_t again = { .type = CMD_SET_PARAM, .a = 0, .b = 10, .v = 2 };
    CHECK(!state_apply(&again));

    state_sync_from_engine();
    eng_view_t now;
    eng_view(&now);
    CHECK(eng_view_equal(&now, &base));
    check_ll("参数写计数不变", g_stub.set_params_calls, 1);
    check_ll("play 只有模式切换的 stop", g_stub.play_calls, 1);
}

/* ⑥ 模式往返：播放中切到 COMPANION ⇒ 停走带 + 输出静音 + 记录会话；联动期间引擎内容不变；
 * 切回 LOCAL ⇒ mute/solo/选中轨按记录写回、解除静音、走带保持停止；ENG SNAP 视图与切换前相等。 */
static void case_mode_round_trip_restores_session(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_MUTE, 1, 0, 0);
    apply(CMD_SOLO, 2, 0, 0);
    apply(CMD_SELECT_TRACK, 2, 0, 0);
    apply(CMD_SET_PARAM, 2, 10, 50); /* 写在选中轨上：p[] 投影可见 */
    state_sync_from_engine();
    eng_view_t before;
    eng_view(&before);
    check_ll("前提：轨 1 mute", before.core.trk[1].mute, 1);
    check_ll("前提：轨 2 solo", before.core.trk[2].solo, 1);
    check_ll("前提：选中轨 2", before.core.selected_track, 2);
    check_ll("前提：输出未静音", g_stub.output_muted, 0);

    apply(CMD_PLAY, 0, 0, 0);
    check_ll("前提：走带中", g_stub.snap.playing, 1);
    state_set_mode(APP_MODE_COMPANION);
    check_ll("切出：输出静音", g_stub.output_muted, 1);
    check_ll("切出：静音调用一次", g_stub.output_mute_calls, 1);
    check_ll("切出：发 stop", g_stub.last_play, 0);
    check_ll("切出：play 调用 = on + off", g_stub.play_calls, 2);
    state_get_copy(&s);
    check_ll("mode", s.mode, APP_MODE_COMPANION);
    check_ll("playing 投影立即为 0", s.core.playing, 0);
    check_ll("记录 was_playing", s.local.was_playing, 1);
    check_ll("记录 selected_track", s.local.selected_track, 2);
    check_ll("记录 mute[1]", s.local.mute[1], 1);
    check_ll("记录 solo[2]", s.local.solo[2], 1);
    check_ll("记录 solo[0]", s.local.solo[0], 0);

    state_sync_from_engine();
    eng_view_t during;
    eng_view(&during);
    CHECK(eng_view_equal(&during, &before));
    state_set_mode(APP_MODE_COMPANION); /* 同模式重复：空操作 */
    state_set_mode((app_mode_t)7);      /* 越界：空操作 */
    check_ll("重复切换不再碰引擎", g_stub.output_mute_calls, 1);
    check_ll("越界值不改模式", state_mode(), APP_MODE_COMPANION);

    const uint32_t mute0 = g_stub.set_mute_calls, solo0 = g_stub.set_solo_calls;
    const uint32_t sel0 = g_stub.select_calls, play0 = g_stub.play_calls;
    state_set_mode(APP_MODE_LOCAL);
    check_ll("切回：解除静音", g_stub.output_muted, 0);
    check_ll("切回：mute 写回四轨", g_stub.set_mute_calls - mute0, 4);
    check_ll("切回：solo 掩码写回", g_stub.last_solo_mask, 4);
    check_ll("切回：solo 写一次", g_stub.set_solo_calls - solo0, 1);
    check_ll("切回：选中轨写回", g_stub.last_select, 2);
    check_ll("切回：select 写一次", g_stub.select_calls - sel0, 1);
    check_ll("切回：走带保持停止（不再发 play）", g_stub.play_calls, play0);
    check_ll("切回：engine 仍停止", g_stub.snap.playing, 0);
    state_sync_from_engine();
    eng_view_t after;
    eng_view(&after);
    CHECK(eng_view_equal(&after, &before));
    state_get_copy(&s);
    check_ll("mode", s.mode, APP_MODE_LOCAL);
    check_ll("轨 1 mute 恢复", s.core.trk[1].mute, 1);
    check_ll("轨 2 solo 恢复", s.core.trk[2].solo, 1);
    check_ll("轨 3 solo 仍 0", s.core.trk[3].solo, 0);
    check_ll("选中轨恢复", s.core.selected_track, 2);
    check_ll("焦点轨跟随", s.focus_track, 2);
    check_ll("playing = 0", s.core.playing, 0);
    check_ll("参数不变", s.p[10], 50);
}

/* ⑦ 停止态切换：was_playing = 0；仍发一次 stop（取消可能待消费的启动请求）；切回不自动播放。 */
static void case_mode_switch_while_stopped(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_set_mode(APP_MODE_COMPANION);
    state_get_copy(&s);
    check_ll("was_playing = 0", s.local.was_playing, 0);
    check_ll("停止态也发 stop", g_stub.play_calls, 1);
    check_ll("stop 入参 false", g_stub.last_play, 0);
    check_ll("输出静音", g_stub.output_muted, 1);
    state_set_mode(APP_MODE_LOCAL);
    check_ll("切回不自动播放", g_stub.play_calls, 1);
    check_ll("解除静音", g_stub.output_muted, 0);
    check_ll("mode", state_mode(), APP_MODE_LOCAL);
}

/* ⑦b 模式切换音频钩子顺序：进 COMPANION = 静音之后调钩子；回 LOCAL = 钩子（关监听）之后
 * 才解除静音。钩子为空时行为与旧路径一致（不崩、不额外调引擎）。 */
static app_mode_t s_audio_hook_mode;
static uint32_t s_audio_hook_calls;
static uint32_t s_audio_hook_muted_at_call;

static void mode_audio_stub(app_mode_t to, void *user)
{
    (void)user;
    s_audio_hook_mode = to;
    s_audio_hook_calls++;
    s_audio_hook_muted_at_call = g_stub.output_muted ? 1u : 0u;
}

static void case_mode_audio_hook_order(void)
{
    stub_engine_reset();
    state_init();
    s_audio_hook_calls = 0;
    s_audio_hook_muted_at_call = 0;

    state_set_mode_audio(mode_audio_stub, NULL); /* 未切换前注册：不立即调用 */
    check_ll("注册不触发钩子", s_audio_hook_calls, 0);
    state_set_mode(APP_MODE_COMPANION);
    check_ll("进联动：钩子一次", s_audio_hook_calls, 1);
    check_ll("进联动：钩子收到 COMPANION", s_audio_hook_mode, APP_MODE_COMPANION);
    check_ll("进联动：钩子在静音之后", s_audio_hook_muted_at_call, 1);
    check_ll("进联动：输出已静音", g_stub.output_muted, 1);

    state_set_mode(APP_MODE_LOCAL);
    check_ll("回本地：钩子二次", s_audio_hook_calls, 2);
    check_ll("回本地：钩子收到 LOCAL", s_audio_hook_mode, APP_MODE_LOCAL);
    check_ll("回本地：钩子在解除静音之前", s_audio_hook_muted_at_call, 1);
    check_ll("回本地：最终解除静音", g_stub.output_muted, 0);

    state_set_mode(APP_MODE_LOCAL); /* 同模式重复：不调钩子 */
    check_ll("同模式不调钩子", s_audio_hook_calls, 2);

    const uint32_t mute0 = g_stub.output_mute_calls;
    state_set_mode_audio(NULL, NULL);
    state_set_mode(APP_MODE_COMPANION);
    check_ll("注销后钩子为空：仍静音", g_stub.output_muted, 1);
    check_ll("注销后钩子为空：静音调用照旧", g_stub.output_mute_calls - mute0, 1);
    state_set_mode(APP_MODE_LOCAL);
    check_ll("注销后钩子为空：仍解除静音", g_stub.output_muted, 0);
}

/* ⑧ 5D-1a：联动下交给执行端的是**带页内上下文的命令副本**——TOGGLE_STEP 的 v = last_note、FILL_STEP 的 a/b =
 * 焦点轨/绝对步、LOCK_FOCUS 的 a/b/n/v = 焦点轨/绝对步/last_param/加锁或解锁；调用方的命令不被改写；
 * last_param 不在焦点轨上（本地路径的 NO PARAM）⇒ 轨号 0xFF（执行端按越界拒绝）。 */
static void case_companion_expands_step_context(void)
{
    stub_engine_reset();
    state_init();

    apply(CMD_SELECT_TRACK, 2, 0, 0);
    apply(CMD_NOTE_ON, 2, 0, 64); /* last_note = 64（note 0 不记忆，所以用 64）*/
    apply(CMD_SET_PARAM, 2, 7, 33); /* last_param = 轨 2 的参数 7（写在焦点轨上）*/
    edit_cmd_t win = { .type = CMD_SET_WINDOW, .b = 32, .v = 16 };
    CHECK(state_apply(&win));
    state_set_focus(2, 3); /* 聚焦步 = 绝对步 32 + 3 = 35 */
    state_set_executor(exec_stub, NULL);
    g_exec.accept = true;
    state_set_mode(APP_MODE_COMPANION);

    edit_cmd_t toggle = { .type = CMD_TOGGLE_STEP, .a = 2, .b = 35 };
    CHECK(state_apply(&toggle));
    check_ll("TOGGLE_STEP：type 原样", g_exec.last.type, CMD_TOGGLE_STEP);
    check_ll("TOGGLE_STEP：a/b 原样", (g_exec.last.a << 8) | g_exec.last.b, (2 << 8) | 35);
    check_ll("TOGGLE_STEP：v = last_note", g_exec.last.v, 64);
    check_ll("调用方的命令不被改写", toggle.v, 0);

    edit_cmd_t fill = { .type = CMD_FILL_STEP, .v = 2 };
    CHECK(state_apply(&fill));
    check_ll("FILL_STEP：a = 焦点轨", g_exec.last.a, 2);
    check_ll("FILL_STEP：b = 绝对步", g_exec.last.b, 35);
    check_ll("FILL_STEP：v 原样", g_exec.last.v, 2);

    edit_cmd_t lock = { .type = CMD_LOCK_FOCUS, .a = 1 };
    CHECK(state_apply(&lock));
    check_ll("LOCK_FOCUS：a = 焦点轨", g_exec.last.a, 2);
    check_ll("LOCK_FOCUS：b = 绝对步", g_exec.last.b, 35);
    check_ll("LOCK_FOCUS：n = last_param.id", g_exec.last.n, 7);
    check_ll("LOCK_FOCUS：v = 1 加锁", g_exec.last.v, 1);
    check_ll("调用方的命令不被改写", (lock.a << 8) | lock.n, 1u << 8);
    lock.a = 0;
    CHECK(state_apply(&lock));
    check_ll("LOCK_FOCUS：v = 0 解锁", g_exec.last.v, 0);
    check_ll("LOCK_FOCUS：解锁仍带轨/步/参数", (g_exec.last.a << 16) | (g_exec.last.b << 8) | g_exec.last.n,
             (2u << 16) | (35u << 8) | 7u);

    state_set_focus(1, 0); /* 焦点轨 1：last_param 在轨 2 ⇒ 本地路径回 NO PARAM */
    CHECK(state_apply(&lock));
    check_ll("last_param 不在焦点轨 ⇒ 轨号 0xFF", g_exec.last.a, 0xFF);

    /* 普通命令不带上下文：SET_PARAM 的字段原样 */
    edit_cmd_t param = { .type = CMD_SET_PARAM, .a = 0, .b = 9, .v = 11 };
    CHECK(state_apply(&param));
    check_ll("SET_PARAM：字段原样", (g_exec.last.a << 16) | (g_exec.last.b << 8) | g_exec.last.v,
             (0u << 16) | (9u << 8) | 11u);
}

/* 5D-2 Task 3：LIVE 七条命令在 LOCAL 下有本地动作（sloop_seq_live_*，同 TU 调上游
 * punch/thr_ed/ed_master/roll/erase/drum_tune）⇒ state_apply 回 true、按命令字段原样调适配器、
 * 不置 edit_rejected。值域越界（命令无效）与诊断冻结 ⇒ 回 false + edit_rejected（页面标 N/A
 * 的唯一来源）；不是音序命令 ⇒ seq_status 不动。演奏 / 既有命令不受影响。 */
static void case_live_cmd_local_applied(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    state_get_copy(&s);
    const uint8_t seq_before = s.seq_status;

    apply(CMD_SET_PARAM, 0, 10, 50);
    state_sync_from_engine();
    eng_view_t base, now;
    eng_view(&base);

    edit_cmd_t fx = { .type = CMD_LIVE_FX, .a = 7, .v = 1 };
    CHECK(state_apply(&fx));
    check_ll("FX：效果号原样", g_stub.live_last_fx, 7);
    check_ll("FX：on", g_stub.live_last_fx_on ? 1 : 0, 1);
    fx.v = 0;
    CHECK(state_apply(&fx));
    check_ll("FX：off", g_stub.live_last_fx_on ? 1 : 0, 0);

    edit_cmd_t thr = { .type = CMD_LIVE_THROW, .a = 3 };
    CHECK(state_apply(&thr));
    check_ll("THROW：bits 原样", g_stub.live_last_throw, 3);

    edit_cmd_t mst = { .type = CMD_MASTER, .a = 127 };
    CHECK(state_apply(&mst));
    check_ll("MASTER：127（交还旋钮）原样", g_stub.live_last_master, 127);

    edit_cmd_t roll = { .type = CMD_LIVE_ROLL, .a = 2, .b = 60, .v = 3, .n = 1 };
    CHECK(state_apply(&roll));
    check_ll("ROLL：轨", g_stub.live_last_roll_track, 2);
    check_ll("ROLL：音高", g_stub.live_last_roll_note, 60);
    check_ll("ROLL：level", g_stub.live_last_roll_level, 3);
    check_ll("ROLL：down", g_stub.live_last_roll_down, 1);

    edit_cmd_t ers = { .type = CMD_LIVE_ERASE, .a = 3, .b = 16, .n = 0 };
    CHECK(state_apply(&ers));
    check_ll("ERASE：鼓轨 lane 原样", (g_stub.live_last_erase_track << 8) | g_stub.live_last_erase_note,
             (3u << 8) | 16u);
    check_ll("ERASE：up", g_stub.live_last_erase_down, 0);

    edit_cmd_t tune = { .type = CMD_DRUM_TUNE, .a = 5, .v = 9 };
    CHECK(state_apply(&tune));
    check_ll("DRUM_TUNE：lane", g_stub.live_last_tune_lane, 5);
    check_ll("DRUM_TUNE：TUNE+8", g_stub.live_last_tune_value, 9);
    edit_cmd_t decay = { .type = CMD_DRUM_DECAY, .a = 5, .v = 6 };
    CHECK(state_apply(&decay));
    check_ll("DRUM_DECAY：DECAY+4", g_stub.live_last_decay_value, 6);

    check_ll("七条各自调一次适配器", (g_stub.live_fx_calls << 16) | (g_stub.live_throw_calls << 12) |
                                          (g_stub.master_calls << 8) | (g_stub.live_roll_calls << 4) |
                                          g_stub.live_erase_calls,
             (2u << 16) | (1u << 12) | (1u << 8) | (1u << 4) | 1u);
    check_ll("鼓 TUNE/DECAY 各一次", (g_stub.drum_tune_calls << 8) | g_stub.drum_decay_calls, (1u << 8) | 1u);
    state_get_copy(&s);
    check_ll("受理的命令无拒绝标志", s.edit_rejected, 0);
    check_ll("seq_status 不动", s.seq_status, seq_before);
    /* 本地能力都在引擎里，不在步表/参数里：ENG SNAP 视图不变 */
    state_sync_from_engine();
    eng_view(&now);
    CHECK(eng_view_equal(&now, &base));

    /* 值域越界 = 命令无效：不调适配器、回 false、置 edit_rejected（页面按返回值为唯一判据） */
    const uint32_t calls = g_stub.live_fx_calls + g_stub.live_throw_calls + g_stub.master_calls +
                           g_stub.live_roll_calls + g_stub.live_erase_calls + g_stub.drum_tune_calls +
                           g_stub.drum_decay_calls;
    const edit_cmd_t bad[] = {
        { .type = CMD_LIVE_FX, .a = SLOOP_LIVE_NFX, .v = 1 },   /* fx 27 越界 */
        { .type = CMD_LIVE_FX, .a = 0, .v = 2 },                /* on 只有 0/1 */
        { .type = CMD_LIVE_THROW, .a = 4 },                     /* bits 只有两位 */
        { .type = CMD_MASTER, .a = 128 },
        { .type = CMD_LIVE_ROLL, .a = 4, .b = 60, .n = 1 },     /* 轨越界 */
        { .type = CMD_LIVE_ROLL, .a = 0, .b = 60, .v = 4, .n = 1 }, /* level 0..3 */
        { .type = CMD_LIVE_ROLL, .a = 0, .b = 128, .n = 1 },    /* 音高 > 127 */
        { .type = CMD_LIVE_ROLL, .a = 0, .b = 60, .n = 2 },     /* down 只有 0/1 */
        { .type = CMD_LIVE_ERASE, .a = 4, .b = 60, .n = 1 },
        { .type = CMD_LIVE_ERASE, .a = 0, .b = 128, .n = 1 },
        { .type = CMD_DRUM_TUNE, .a = 16, .v = 8 },             /* lane 16 越界 */
        { .type = CMD_DRUM_TUNE, .a = 0, .v = 16 },
        { .type = CMD_DRUM_DECAY, .a = 0, .v = 8 },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!state_apply(&bad[i]));
        state_get_copy(&s);
        check_ll("越界：edit_rejected=1", s.edit_rejected, 1);
        check_ll("越界：拒绝类型 = 本条", s.edit_rejected_type, bad[i].type);
    }
    check_ll("越界不调适配器", g_stub.live_fx_calls + g_stub.live_throw_calls + g_stub.master_calls +
                                  g_stub.live_roll_calls + g_stub.live_erase_calls + g_stub.drum_tune_calls +
                                  g_stub.drum_decay_calls,
             calls);

    /* 诊断冻结：上游回 ESP_ERR_INVALID_STATE ⇒ 回 false（edit_rejected），状态层不假装已应用 */
    g_stub.live_ret = ESP_ERR_INVALID_STATE;
    CHECK(!state_apply(&fx));
    state_get_copy(&s);
    check_ll("冻结：edit_rejected=1", s.edit_rejected, 1);
    check_ll("冻结：拒绝类型", s.edit_rejected_type, CMD_LIVE_FX);
    g_stub.live_ret = ESP_OK;

    /* LOCAL 演奏不变（音符仍落本地引擎），并清掉拒绝标志 */
    apply(CMD_NOTE_ON, 0, 0, 64);
    check_ll("LOCAL note-on 仍落引擎", g_stub.last_note.note, 64);
    state_get_copy(&s);
    check_ll("应用的命令清拒绝标志", s.edit_rejected, 0);
}

/* 5D-2 Task 3：Live 读口投影在 sync 里从适配器取一次（LOCAL），窄读取的是同一份。 */
static void case_live_read_projection(void)
{
    stub_engine_reset();
    state_init();
    g_stub.live_snap.punch = 4;      /* 解码字段的效果号 4 = 第 5 个垫（线上 +1 = 5；页接口 5） */
    g_stub.live_snap.throws = SLOOP_LIVE_THR_REVERB | SLOOP_LIVE_THR_ECHO;
    g_stub.live_snap.master = 65;
    g_stub.live_snap.recs = 0x5;
    g_stub.live_snap.meter[0] = 48;
    g_stub.live_snap.meter[3] = 128;
    const uint32_t before = g_stub.live_read_calls;
    state_sync_from_engine();
    check_ll("sync 每拍读一次 live", g_stub.live_read_calls, before + 1);
    sloop_live_t live = {0};
    state_read_live(&live);
    check_ll("punch 原样", live.punch, 4);
    check_ll("throws 原样", live.throws, 3);
    check_ll("master 原样", live.master, 65);
    check_ll("recs 原样", live.recs, 0x5);
    check_ll("meter 0", live.meter[0], 48);
    check_ll("meter 3", live.meter[3], 128);
    state_read_live(NULL); /* 空指针安全 */
}

/* 5D-2 Task 2：COMPANION 下新命令与演奏都交给执行端（回 true = 已接管），本地引擎不写；不是音序命令
 * ⇒ seq_status 不动，也不是参数类 ⇒ 无 status 副作用。 */
static void case_live_cmd_companion_taken_over(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    apply(CMD_SET_PARAM, 0, 10, 50);
    state_sync_from_engine();
    eng_view_t base, now;
    eng_view(&base);
    state_set_executor(exec_stub, NULL);
    g_exec.accept = true;
    g_exec.calls = 0;
    state_set_mode(APP_MODE_COMPANION);
    state_get_copy(&s);
    const uint8_t seq_before = s.seq_status;

    const edit_cmd_t cmds[] = {
        { .type = CMD_NOTE_ON, .a = 1, .v = 60 },
        { .type = CMD_NOTE_OFF, .a = 1, .v = 60 },
        { .type = CMD_DRUM_HIT, .a = 3, .v = 100 },
        { .type = CMD_DRUM_HIT, .a = 3, .v = 0 },
        { .type = CMD_LIVE_FX, .a = 7, .v = 1 },
        { .type = CMD_LIVE_THROW, .a = 2 },
        { .type = CMD_MASTER, .a = 127 },
        { .type = CMD_LIVE_ROLL, .a = 2, .b = 64, .v = 1, .n = 1 },
        { .type = CMD_LIVE_ERASE, .a = 2, .b = 64, .n = 1 },
        { .type = CMD_DRUM_TUNE, .a = 5, .v = 9 },
        { .type = CMD_DRUM_DECAY, .a = 5, .v = 6 },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        CHECK(state_apply(&cmds[i]));
        check_ll("执行端看到的 type", g_exec.last.type, cmds[i].type);
    }
    check_ll("执行端被咨询的次数", g_exec.calls, sizeof cmds / sizeof cmds[0]);
    check_ll("演奏不落本地", g_stub.note_calls, 0);
    check_ll("鼓 hit 不落本地", g_stub.drum_hit_calls, 0);
    state_sync_from_engine();
    eng_view(&now);
    CHECK(eng_view_equal(&now, &base));
    state_get_copy(&s);
    check_ll("受理后无拒绝标志", s.edit_rejected, 0);
    check_ll("seq_status 不动", s.seq_status, seq_before);
}

/* ⑨ 5D-1a：被接管的音序命令把 seq_status 写成 OK（= 已受理下发）；参数类被接管不动它；
 * 锁的设备侧结果（rc 3 ⇒ FULL）由 fm1_ctrl 的回执回调经 link provider 的交付缝（state_link_t.seq_status_rc）
 * 在下一拍 sync 写进 seq_status——回调持 fm1_ctrl 的互斥量，不得取状态锁。本地引擎始终不被写。 */
static void case_companion_taken_over_sets_seq_status(void)
{
    app_state_t s;

    state_set_link_provider(NULL);
    stub_engine_reset();
    state_init();

    state_set_executor(exec_stub, NULL);
    g_exec.accept = true;
    state_set_mode(APP_MODE_COMPANION);
    /* 先经交付缝放进一个非 OK 的值（上一条锁写的设备侧结果） */
    memset(&g_link_src, 0, sizeof g_link_src);
    state_set_link_provider(link_provider_stub);
    g_link_src.seq_status_rc = SEQ_STATUS_FROZEN;
    state_sync_from_engine();
    g_link_src.seq_status_rc = 0;
    check_ll("前提：FROZEN 已经交付", state_read_seq_status(), SEQ_STATUS_FROZEN);

    edit_cmd_t param = { .type = CMD_SET_PARAM, .a = 0, .b = 9, .v = 11 };
    CHECK(state_apply(&param));
    check_ll("参数被接管不动 seq_status", state_read_seq_status(), SEQ_STATUS_FROZEN);

    static const sloop_dstep_t dstep = { 0 };
    edit_cmd_t drum = { .type = CMD_DRUM_STEP_WRITE, .b = 4, .p = &dstep };
    CHECK(state_apply(&drum));
    check_ll("DRUM_STEP_WRITE 被接管 ⇒ seq_status = OK", state_read_seq_status(), SEQ_STATUS_OK);
    edit_cmd_t micro = { .type = CMD_SET_MICRO, .a = 1, .b = 4, .v = 5 };
    CHECK(state_apply(&micro));
    check_ll("SET_MICRO 被接管 ⇒ OK", state_read_seq_status(), SEQ_STATUS_OK);
    edit_cmd_t lock = { .type = CMD_LOCK_SET, .a = 1, .b = 4, .n = 7, .v = 9 };
    CHECK(state_apply(&lock));
    check_ll("LOCK_SET 被接管 ⇒ OK", state_read_seq_status(), SEQ_STATUS_OK);
    g_link_src.seq_status_rc = SEQ_STATUS_FROZEN;
    state_sync_from_engine();
    g_link_src.seq_status_rc = 0;
    check_ll("SONG_SET 前提：非 OK", state_read_seq_status(), SEQ_STATUS_FROZEN);
    static const sloop_song_config_t song = {.count = 1, .entry = {{0, 4}}};
    edit_cmd_t song_set = {.type = CMD_SONG_SET, .p = &song};
    CHECK(state_apply(&song_set));
    check_ll("SONG_SET 被接管 ⇒ OK", state_read_seq_status(), SEQ_STATUS_OK);
    check_ll("SONG_SET 不落本地", g_stub.song_set_calls, 0);

    /* 回执的设备侧结果经 provider 交付：没有回执的拍不动 seq_status；有 ⇒ 写进去、投影里清零 */
    state_sync_from_engine();
    check_ll("没有回执的拍不动 seq_status", state_read_seq_status(), SEQ_STATUS_OK);
    g_link_src.seq_status_rc = SEQ_STATUS_FULL;
    state_sync_from_engine();
    check_ll("回执状态经 provider 交付 ⇒ seq_status = FULL", state_read_seq_status(), SEQ_STATUS_FULL);
    state_get_copy(&s);
    check_ll("交付后投影里清零", s.link.seq_status_rc, 0);
    g_link_src.seq_status_rc = 0;
    state_sync_from_engine();
    check_ll("没有新回执 ⇒ 保持上一次交付的值", state_read_seq_status(), SEQ_STATUS_FULL);
    state_set_link_provider(NULL);

    /* 执行端回 false：拒绝，seq_status 不动（仍是上一次的值） */
    g_exec.accept = false;
    edit_cmd_t fill = { .type = CMD_SET_FILL, .a = 1, .b = 4, .v = 1 };
    CHECK(!state_apply(&fill));
    check_ll("被拒的音序命令不改 seq_status", state_read_seq_status(), SEQ_STATUS_FULL);

    check_ll("鼓步不落本地", g_stub.seq_dstep_write_calls, 0);
    check_ll("micro 不落本地", g_stub.seq_micro_calls, 0);
    check_ll("lock 不落本地", g_stub.seq_lock_set_calls, 0);
    check_ll("fill 不落本地", g_stub.seq_fill_calls, 0);
}

/* ⑩ 5D-1a：state_apply_local_based（旧 STEP/TRANSPORT 页以本地快照为底的读-改-写）——联动下恒拒绝：
 * 执行端不被咨询、本地不写、edit_rejected=1 并记类型；音序命令另写 seq_status = BLOCKED（上一次编辑的 OK
 * 不留给这次回显），非音序命令不动它；LOCAL 下与 state_apply 相同。 */
static void case_companion_local_based_rejected(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    state_set_executor(exec_stub, NULL);
    g_exec.accept = true; /* 执行端什么都接管：local_based 也不给它看 */
    g_exec.calls = 0;
    state_set_mode(APP_MODE_COMPANION);

    /* 先有一次成功的 SEQ 编辑（seq_status = OK），再从 local_based 入口发同类的命令 */
    static const sloop_dstep_t dstep = { 0 };
    edit_cmd_t ok_drum = { .type = CMD_DRUM_STEP_WRITE, .b = 3, .p = &dstep };
    CHECK(state_apply(&ok_drum));
    check_ll("前提：上一次 SEQ 编辑 seq_status = OK", state_read_seq_status(), SEQ_STATUS_OK);

    const edit_cmd_t param = { .type = CMD_SET_PARAM, .a = 0, .b = 9, .v = 11 };
    CHECK(!state_apply_local_based(&param));
    check_ll("非音序的 local_based 拒绝不动 seq_status", state_read_seq_status(), SEQ_STATUS_OK);
    const edit_cmd_t cmds[] = {
        { .type = CMD_TOGGLE_STEP, .a = 0, .b = 3 },
        { .type = CMD_DRUM_STEP_WRITE, .b = 3, .p = &dstep },
        { .type = CMD_SET_MICRO, .a = 0, .b = 3, .v = 5 },
    };
    for (size_t i = 0; i < 3; i++) CHECK(!state_apply_local_based(&cmds[i]));
    check_ll("执行端不被咨询", g_exec.calls, 1);
    state_get_copy(&s);
    check_ll("edit_rejected=1", s.edit_rejected, 1);
    check_ll("拒绝类型 = 最后一条", s.edit_rejected_type, CMD_SET_MICRO);
    check_ll("步写不落本地", g_stub.write_step_calls, 0);
    check_ll("鼓步不落本地", g_stub.seq_dstep_write_calls, 0);
    check_ll("micro 不落本地", g_stub.seq_micro_calls, 0);
    check_ll("local_based 拒绝 ⇒ seq_status = BLOCKED（不是上一次的 OK）", s.seq_status, SEQ_STATUS_BLOCKED);

    /* 同一条命令经普通 state_apply 照常交给执行端（Sequencer 页的路径）⇒ seq_status 回 OK */
    CHECK(state_apply(&cmds[2]));
    check_ll("普通入口交给执行端", g_exec.calls, 2);
    state_get_copy(&s);
    check_ll("被接管后 edit_rejected=0", s.edit_rejected, 0);
    check_ll("被接管后 seq_status 回 OK", s.seq_status, SEQ_STATUS_OK);

    /* LOCAL：local_based 就是 state_apply */
    state_set_mode(APP_MODE_LOCAL);
    g_exec.calls = 0;
    CHECK(state_apply_local_based(&cmds[0]));
    CHECK(state_apply_local_based(&cmds[2]));
    check_ll("LOCAL 不调执行端", g_exec.calls, 0);
    check_ll("LOCAL 步写落引擎", g_stub.write_step_calls, 1);
    check_ll("LOCAL micro 落引擎", g_stub.seq_micro_calls, 1);
}

/* ⑪ 5D-1a：LOCAL 下音序命令（含新增的 SEQ_STORE / SEQ_SEND、走带）永不调执行端；SEQ_STORE / SEQ_SEND
 * 是联动专用，LOCAL 下无动作（不碰引擎、回 true）。 */
static void case_local_seq_commands_never_call_executor(void)
{
    stub_engine_reset();
    state_init();

    state_set_executor(exec_stub, NULL);
    g_exec.accept = true;
    g_exec.calls = 0;
    state_sync_from_engine();
    eng_view_t base;
    eng_view(&base);

    edit_cmd_t store = { .type = CMD_SEQ_STORE, .a = 1 };
    edit_cmd_t send = { .type = CMD_SEQ_SEND, .a = 0xFF };
    CHECK(state_apply(&store));
    CHECK(state_apply(&send));
    state_sync_from_engine();
    eng_view_t now;
    eng_view(&now);
    CHECK(eng_view_equal(&now, &base)); /* 联动专用：LOCAL 下不碰引擎 */

    sloop_step_batch_t step_w = { .idx = 4, .step = { .n = 1, .note = {60}, .time = 0, .vel = 96 } };
    const edit_cmd_t cmds[] = {
        { .type = CMD_PLAY },
        { .type = CMD_STOP },
        { .type = CMD_PLAY_BUTTON, .a = 1 },
        { .type = CMD_SET_FILL, .a = 2, .b = 3, .v = 1 },
        { .type = CMD_LOCK_FOCUS, .a = 1 },
        { .type = CMD_STEP_WRITE, .a = 2, .n = 1, .p = &step_w },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) CHECK(state_apply(&cmds[i]));
    check_ll("LOCAL 不调执行端", g_exec.calls, 0);
    check_ll("PLAY/STOP/PLAY_BUTTON 落本地", g_stub.play_calls + g_stub.play_button_calls, 3);
    check_ll("fill 落本地", g_stub.seq_fill_calls, 1);
    check_ll("整步写落本地", g_stub.write_step_calls, 1);
}

/* ⑫ 5D-1b Task 2：CMD_STEP_WRITE 整步写（钢琴卷帘手势的结果按**整批**提交）：a=合成轨、n=条数、p=sloop_step_batch_t[n]。
 * 每条读当前步、**保留其 micro / fill**（条目自带的 micro / fill 忽略）、其余字段整份覆盖；每条一次 read_step + 一次
 * write_step；成功同拍重取窗口投影。 */
static void case_step_write_batch(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;

    g_stub.step[1][5].micro = -7;
    g_stub.step[1][5].fill = 3;
    g_stub.step[1][20].micro = 12;
    g_stub.step[1][20].fill = 1;
    /* 邻居步逐字节不变 */
    sloop_step_t neighbor = { .n = 1, .note = {72, 0, 0, 0}, .vel = 90, .time = 0 };
    g_stub.step[1][6] = neighbor;
    g_stub.step[2][5] = neighbor;

    sloop_step_batch_t batch[2] = {
        { .idx = 20, .step = { .n = 1, .note = {67, 9, 9, 9}, .vel = 110, .time = 0u, .flags = 0xFF,
                               .lvl = 0x05, .rat = 0x0A, .micro = 99, .fill = 2 } },
        { .idx = 5, .step = { .n = 2, .note = {60, 64, 0, 0}, .vel = 96, .time = 0u, .flags = 1,
                              .lvl = 0x09, .rat = 0x06, .micro = -99, .fill = 1 } },
    };
    edit_cmd_t w = { .type = CMD_STEP_WRITE, .a = 1, .n = 2, .p = batch };
    uint32_t reads0 = g_stub.read_step_calls, writes0 = g_stub.write_step_calls;
    CHECK(state_apply(&w));
    check_ll("整批 read_step ×n", g_stub.read_step_calls - reads0, 2);
    check_ll("整批 write_step ×n", g_stub.write_step_calls - writes0, 2);
    const sloop_step_t *a = &g_stub.step[1][5], *b = &g_stub.step[1][20];
    check_ll("步 5 n", a->n, 2);
    check_ll("步 5 note0", a->note[0], 60);
    check_ll("步 5 note1", a->note[1], 64);
    check_ll("步 5 vel", a->vel, 96);
    check_ll("步 5 time=NOTE", a->time, 0);
    check_ll("步 5 flags", a->flags, 1);
    check_ll("步 5 lvl", a->lvl, 0x09);
    check_ll("步 5 rat", a->rat, 0x06);
    check_ll("步 5 micro 保留", a->micro, -7);
    check_ll("步 5 fill 保留", a->fill, 3);
    check_ll("步 20 n", b->n, 1);
    check_ll("步 20 note0", b->note[0], 67);
    check_ll("步 20 note1", b->note[1], 9);
    check_ll("步 20 vel", b->vel, 110);
    check_ll("步 20 flags &= 3", b->flags, 3);
    check_ll("步 20 micro 保留", b->micro, 12);
    check_ll("步 20 fill 保留", b->fill, 1);
    CHECK(memcmp(&g_stub.step[1][6], &neighbor, sizeof(neighbor)) == 0);
    CHECK(memcmp(&g_stub.step[2][5], &neighbor, sizeof(neighbor)) == 0);
    state_get_copy(&s);
    check_ll("seq_status = OK", s.seq_status, SEQ_STATUS_OK);
    check_ll("同拍投影（窗口列 5）", s.core.step[1][5].n, 2);
    check_ll("同拍投影 note", s.core.step[1][5].note[1], 64);
    check_ll("LOCAL 下 edit_rejected=0", s.edit_rejected, 0);
}

/* ⑬ STEP_WRITE 的守卫与 TOGGLE_STEP 同序：轨 / 载荷 / 条数 / 步号越界 ⇒ INVALID；整批字段校验（n ≤ 4、time ≤ 2、idx 不重复）
 * 任一条不过 ⇒ **整批不写**（合法的那几条也不写、连读都不读）；冻结 ⇒ FROZEN（不读不写）。 */
static void case_step_write_rejects_whole_batch(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    sloop_step_batch_t batch[3];
    const sloop_step_t empty = g_stub.step[1][5], next = g_stub.step[1][6];

    /* 前两条合法、第三条 n=5 ⇒ 整批拒绝，步 5 / 步 6 不变 */
    batch[0] = (sloop_step_batch_t){ .idx = 5, .step = { .n = 1, .note = {60}, .time = 0, .vel = 96 } };
    batch[1] = (sloop_step_batch_t){ .idx = 6, .step = { .n = 1, .note = {64}, .time = 0, .vel = 96 } };
    batch[2] = (sloop_step_batch_t){ .idx = 7, .step = { .n = 5, .note = {60, 61, 62, 63}, .time = 0, .vel = 96 } };
    edit_cmd_t w = { .type = CMD_STEP_WRITE, .a = 1, .n = 3, .p = batch };
    CHECK(state_apply(&w));
    state_get_copy(&s);
    check_ll("n=5 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    check_ll("整批不写", g_stub.write_step_calls, 0);
    check_ll("整批不读", g_stub.read_step_calls, 0);
    CHECK(memcmp(&g_stub.step[1][5], &empty, sizeof(empty)) == 0);
    CHECK(memcmp(&g_stub.step[1][6], &next, sizeof(next)) == 0);

    /* time 越界 / idx 越界 / idx 重复：各一种，同样整批不写 */
    batch[2] = (sloop_step_batch_t){ .idx = 7, .step = { .n = 1, .note = {60}, .time = 3, .vel = 96 } };
    state_apply(&w);
    state_get_copy(&s);
    check_ll("time=3 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    batch[2] = (sloop_step_batch_t){ .idx = 64, .step = { .n = 1, .note = {60}, .time = 0, .vel = 96 } };
    state_apply(&w);
    state_get_copy(&s);
    check_ll("idx=64 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    batch[2] = (sloop_step_batch_t){ .idx = 5, .step = { .n = 1, .note = {60}, .time = 2, .vel = 96 } };
    state_apply(&w);
    state_get_copy(&s);
    check_ll("idx 重复 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    /* 音高 / 力度越界（与 fm1_sync 映射同一份 sloop_step_batch_valid） */
    batch[2] = (sloop_step_batch_t){ .idx = 7, .step = { .n = 1, .note = {128}, .time = 0, .vel = 96 } };
    state_apply(&w);
    state_get_copy(&s);
    check_ll("note=128 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    batch[2] = (sloop_step_batch_t){ .idx = 7, .step = { .n = 1, .note = {60}, .time = 0, .vel = 128 } };
    state_apply(&w);
    state_get_copy(&s);
    check_ll("vel=128 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    /* 鼓轨 / 空载荷 / 条数 0 或超 64 */
    w.a = 3;
    state_apply(&w);
    state_get_copy(&s);
    check_ll("鼓轨 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    w.a = 1;
    w.p = NULL;
    state_apply(&w);
    state_get_copy(&s);
    check_ll("p=NULL ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    w.p = batch;
    w.n = 0;
    state_apply(&w);
    state_get_copy(&s);
    check_ll("n=0 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    w.n = 65;
    state_apply(&w);
    state_get_copy(&s);
    check_ll("n=65 ⇒ INVALID", s.seq_status, SEQ_STATUS_INVALID);
    check_ll("非法载荷不读不写", g_stub.read_step_calls + g_stub.write_step_calls, 0);

    /* 范围合法 + 冻结 ⇒ FROZEN（不读不写） */
    w.n = 1;
    batch[0] = (sloop_step_batch_t){ .idx = 5, .step = { .n = 1, .note = {60}, .time = 0, .vel = 96 } };
    g_stub.seq_frozen = true;
    state_apply(&w);
    state_get_copy(&s);
    check_ll("冻结 ⇒ FROZEN", s.seq_status, SEQ_STATUS_FROZEN);
    check_ll("冻结不读", g_stub.read_step_calls, 0);
    check_ll("冻结不写", g_stub.write_step_calls, 0);
    CHECK(memcmp(&g_stub.step[1][5], &empty, sizeof(empty)) == 0);

    /* 冻结范围非法的条目先报 INVALID（与 TOGGLE_STEP 同序：越界先于冻结） */
    batch[0].step.n = 5;
    state_apply(&w);
    state_get_copy(&s);
    check_ll("越界先于冻结", s.seq_status, SEQ_STATUS_INVALID);
}

/* ⑭ COMPANION 下 STEP_WRITE 被执行端接管：载荷指针 / 轨号 / 条数原样交给执行端（整批，不拆条），seq_status = OK，
 * 本地引擎不写；执行端回 false ⇒ 拒绝（回 false、edit_rejected、本地不写）。 */
static void case_companion_step_write_taken_over(void)
{
    static sloop_step_batch_t batch[2];
    app_state_t s;

    stub_engine_reset();
    state_init();
    state_set_executor(exec_stub, NULL);
    g_exec.accept = true;
    g_exec.calls = 0;
    state_set_mode(APP_MODE_COMPANION);

    batch[0] = (sloop_step_batch_t){ .idx = 5, .step = { .n = 1, .note = {60}, .time = 0, .vel = 96 } };
    batch[1] = (sloop_step_batch_t){ .idx = 9, .step = { .n = 2, .note = {62, 65}, .time = 1 } };
    edit_cmd_t w = { .type = CMD_STEP_WRITE, .a = 2, .n = 2, .p = batch };
    CHECK(state_apply(&w));
    check_ll("执行端调用 ×1（整批不拆）", g_exec.calls, 1);
    check_ll("type 原样", g_exec.last.type, CMD_STEP_WRITE);
    check_ll("a = 轨", g_exec.last.a, 2);
    check_ll("n = 条数", g_exec.last.n, 2);
    CHECK(g_exec.last.p == batch);
    state_get_copy(&s);
    check_ll("被接管 ⇒ seq_status = OK", s.seq_status, SEQ_STATUS_OK);
    check_ll("edit_rejected=0", s.edit_rejected, 0);
    check_ll("本地步不写", g_stub.write_step_calls, 0);
    check_ll("本地步不读", g_stub.read_step_calls, 0);

    g_exec.accept = false;
    CHECK(!state_apply(&w));
    state_get_copy(&s);
    check_ll("拒绝：edit_rejected=1", s.edit_rejected, 1);
    check_ll("拒绝类型", s.edit_rejected_type, CMD_STEP_WRITE);
    check_ll("拒绝后本地仍不写", g_stub.write_step_calls, 0);
    state_set_mode(APP_MODE_LOCAL);
}

/* 5E-2 Task 8：CMD_SAMPLE_IMPORT 的校验、路径拷贝与 media 投影 provider。 */
static uint32_t g_imp_calls;
static uint8_t g_imp_slot, g_imp_kind;
static char g_imp_path[96];
static bool g_imp_ret;

static bool imp_stub(uint8_t slot, uint8_t kind, const char *path, void *user)
{
    (void)user;
    g_imp_calls++;
    g_imp_slot = slot;
    g_imp_kind = kind;
    snprintf(g_imp_path, sizeof g_imp_path, "%s", path ? path : "");
    return g_imp_ret;
}

static app_media_t g_media;
static uint32_t g_media_calls;

static void media_stub(app_media_t *out, void *arg)
{
    (void)arg;
    g_media_calls++;
    *out = g_media;
}

static void case_sample_import_cmd(void)
{
    app_state_t s;
    char path[] = "/in/tone.wav";

    stub_engine_reset();
    state_init();
    g_imp_calls = 0;
    g_imp_slot = 0xFF;
    g_imp_kind = 0xFF;
    g_imp_path[0] = '\0';
    g_imp_ret = true;
    state_set_sample_import(imp_stub, NULL);

    edit_cmd_t cmd = { .type = CMD_SAMPLE_IMPORT, .a = 0, .b = 0, .p = path,
                       .n = (uint32_t)strlen(path) };
    CHECK(state_apply(&cmd));
    check_ll("导入回调 ×1", g_imp_calls, 1);
    check_ll("槽号透传", g_imp_slot, 0);
    check_ll("kind 透传", g_imp_kind, 0);
    CHECK(strcmp(g_imp_path, path) == 0);
    state_get_copy(&s);
    check_ll("导入受理 → synth ok", s.synth_status, APP_SYNTH_STATUS_OK);

    cmd.a = SLOOP_STORE_SAMPLES;
    (void)state_apply(&cmd);
    state_get_copy(&s);
    check_ll("槽号越界不调回调", g_imp_calls, 1);
    check_ll("槽号越界 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);

    cmd.a = 0;
    cmd.p = NULL;
    cmd.n = 0;
    (void)state_apply(&cmd);
    cmd.p = path;
    (void)state_apply(&cmd);
    state_get_copy(&s);
    check_ll("空路径不调回调", g_imp_calls, 1);
    check_ll("空路径 → invalid", s.synth_status, APP_SYNTH_STATUS_INVALID);

    cmd.n = (uint32_t)strlen(path);
    apply(CMD_PLAY, 0, 0, 0);
    (void)state_apply(&cmd);
    state_get_copy(&s);
    check_ll("走带中不调回调", g_imp_calls, 1);
    check_ll("走带中 → blocked", s.synth_status, APP_SYNTH_STATUS_BLOCKED);
    apply(CMD_STOP, 0, 0, 0);

    g_stub.seq_frozen = true;
    (void)state_apply(&cmd);
    state_get_copy(&s);
    check_ll("冻结不调回调", g_imp_calls, 1);
    check_ll("冻结 → frozen", s.synth_status, APP_SYNTH_STATUS_FROZEN);
    g_stub.seq_frozen = false;

    g_imp_ret = false;
    (void)state_apply(&cmd);
    state_get_copy(&s);
    check_ll("回调失败 → error", s.synth_status, APP_SYNTH_STATUS_ERROR);

    /* provider：每拍 sync 整份覆盖 sample_job 投影；注销即清零。 */
    memset(&g_media, 0, sizeof g_media);
    g_media.sample_job.state = 2;
    g_media.sample_job.slot = 3;
    g_media.sample_job.kind = 1;
    g_media.sample_job.pct = 77;
    snprintf(g_media.sample_job.msg, sizeof g_media.sample_job.msg, "writing");
    g_media_calls = 0;
    state_set_media_provider(media_stub, NULL);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("media provider 每拍调用", g_media_calls, 1);
    check_ll("sample_job state", s.sample_job.state, 2);
    check_ll("sample_job slot", s.sample_job.slot, 3);
    check_ll("sample_job kind", s.sample_job.kind, 1);
    check_ll("sample_job pct", s.sample_job.pct, 77);
    CHECK(strcmp(s.sample_job.msg, "writing") == 0);

    state_set_media_provider(NULL, NULL);
    state_sync_from_engine();
    state_get_copy(&s);
    check_ll("注销后投影清零", s.sample_job.state, 0);
    check_ll("注销后 msg 为空", s.sample_job.msg[0], 0);
}

/* 5E-2 Task 9b：采样导入是「两模式都本地处理」的命令——COMPANION 下也必须走本地
 * media-import 回调（job 内部按 state_mode() 决定上传 FM-1），不能交给 FM-1 执行端。 */
static void case_companion_sample_import_local(void)
{
    stub_engine_reset();
    state_init();
    app_state_t s;
    char path[] = "/in/tone.wav";

    state_set_executor(exec_mapped, NULL);
    g_exec.calls = 0;
    g_imp_calls = 0;
    g_imp_slot = 0xFF;
    g_imp_path[0] = '\0';
    g_imp_ret = true;
    state_set_sample_import(imp_stub, NULL);
    state_set_mode(APP_MODE_COMPANION);

    edit_cmd_t cmd = { .type = CMD_SAMPLE_IMPORT, .a = 2, .b = 0, .p = path,
                       .n = (uint32_t)strlen(path) };
    CHECK(state_apply(&cmd));
    check_ll("COMPANION 下导入回调 ×1", g_imp_calls, 1);
    check_ll("槽号透传", g_imp_slot, 2);
    CHECK(strcmp(g_imp_path, path) == 0);
    check_ll("执行端不被咨询", g_exec.calls, 0);
    state_get_copy(&s);
    check_ll("导入受理 → synth ok", s.synth_status, APP_SYNTH_STATUS_OK);
    check_ll("不是拒绝", s.edit_rejected, 0);
    state_set_mode(APP_MODE_LOCAL);
}

int main(void)
{
    run("SET_BPM 钳位 40..240 并落引擎", case_set_bpm);
    run("TOGGLE_STEP 空步↔关（last_note/默认 60）", case_toggle_step_empty);
    run("TOGGLE_STEP 开步保留字段/关步完整 CLEAR", case_toggle_step_preserves);
    run("TOGGLE_STEP 关步折叠 TIE 连缀", case_toggle_step_tie_collapse);
    run("MUTE/SOLO 引擎写入口与 sync 真值", case_mute_solo);
    run("ERASE_NOTE 委托 NOTE_DEL（字段随移/CONT）", case_erase_note);
    run("步窗抽象：默认/映射/投影/钳位", case_step_window);
    run("步窗 sync 与 SET_WINDOW 交错按新基重取", case_window_sync_race);
    run("参数命令：单 SET 钳位/越界忽略", case_set_param);
    run("参数批量：一次引擎调用/截断/空载荷", case_set_param_batch);
    run("参数投影：sync 采纳引擎真值/跟随选轨", case_param_projection_sync);
    run("选轨即刷参数投影（不等 sync）", case_select_track_refresh);
    run("state_get_copy 反映 cmd 与 sync", case_copy_and_sync);
    run("全局参数 CMD_SET_GLOBAL 与投影", case_set_global);
    run("越界参数忽略", case_bounds);
    run("工程存储命令：返回码映射/刷新/越界", case_store_project);
    run("用户预置命令：鼓轨区分/轨号透传/越界", case_store_preset);
    run("FM6 银行命令：选中轨 patch/鼓轨/越界", case_store_bank);
    run("页 id 扩容（20 页）", case_page_ids);
    run("STEP_EDIT 完整 POD 与详细窗口同拍投影", case_seq_step_edit_projection);
    run("PATTERN/micro/fill 标量透传与投影", case_seq_pattern_micro_fill);
    run("LOCK 命令与 seq_status 全返回码", case_seq_lock_and_status);
    run("DRUM_STEP_WRITE 原始 POD 与合成步隔离", case_seq_drum_write);
    run("REC/fill/鼓演奏/物理 PLAY 命令透传", case_rec_and_drum_commands);
    run("sync 拷贝录音快照投影", case_rec_sync_projection);
    run("外部选轨同步 focus_track", case_external_selection_focus);
    run("冻结 toggle/erase 与 micro/fill 超宽拒绝", case_seq_frozen_and_range);
    run("sections/chain/SONG 命令与歌曲投影", case_song_section_chain);
    run("DSYN 命令：越界不调引擎/写后回读/STORE/试听/CRUSH", case_dsyn_commands);
    run("FM6 patch 与采样擦除命令：锁定/回读/错误映射", case_fm6_and_sample);
    run("SAMPLE_IMPORT：槽/路径/走带/冻结校验与 media 投影", case_sample_import_cmd);
    run("SETTINGS_SET 六字段路由与同拍投影", case_settings_set_routes_each_field);
    run("SETTINGS_SET 状态层钳位与字段越界", case_settings_set_clamps_and_invalid);
    run("SETTINGS palette 0..6（SLOOP GO 深/浅）", case_settings_palette_sloop_go);
    run("SETTINGS_SET 拒绝映射：blocked/invalid/error", case_settings_set_blocked_frozen);
    run("SYS 亮度/音量/输出：钳位/HAL 失败/headphone/投影", case_sys_bright_volume_output);
    run("REC CONFIG 成功置 settings dirty", case_rec_config_marks_settings_dirty);
    run("SELFTEST_RUN 请求深度 1 与结果投影", case_selftest_run_sets_request);
    run("SELFTEST worker 不可用立即 FAIL", case_selftest_worker_unavailable_fails_fast);
    run("SET_ENGINE：换引擎调用/同拍投影/越界·鼓轨·冻结不调引擎", case_set_engine);
    run("SET_PRESET：换预置调用/npresets 按轨引擎/越界·鼓轨·冻结不调引擎", case_set_preset);
    run("sound 投影：init/sync/选轨/整份刷新各一次、鼓轨 kit 名", case_sound_projection);
    run("窄读访问器：选中轨/引擎/p/g/sound 与副本同源、越界回 0", case_narrow_accessors);
    run("SOUND：用户预置投影 user / USER nn / 换预置·换引擎清 user", case_sound_user_preset);
    run("TOOLS：action 越界不调引擎/返回码映射/成功整份刷新", case_tools_cmd);
    run("LOCK_FOCUS/FILL_STEP：焦点步×焦点轨×last_param、R12 范围（LEN 内含 TIE/空步）、UNLOCK 无锁、冻结、错误码映射",
        case_lock_focus_and_fill_step);
    run("last_param 跨 sync/选轨保持", case_last_param_survives_sync);
    run("last_param 只记生效写（冻结/无描述符不记）", case_last_param_only_effective_writes);
    run("LINK 投影：未注册 provider 全零且 valid=0", case_link_unregistered_zero);
    run("LINK 投影：注册后每拍 sync 整份拷贝/valid 置位/副本可见/跟随变化", case_link_provider_copies_fields);
    run("LINK 投影：注销即清零且之后 sync 不调 provider", case_link_provider_unregister_clears);
    run("LINK 投影：回执状态经 seq_status_rc 只在 sync 交付、交付后清零", case_link_provider_receipt_delivery);
    run("MODE：默认 LOCAL，执行端已注册也永不被调用", case_mode_local_never_calls_executor);
    run("MODE：COMPANION 把参数/全局/选轨/mute/solo/引擎/预置交给执行端且 ENG SNAP 不变",
        case_companion_routes_edits_to_executor);
    run("MODE：COMPANION 拒绝音序/走带/发声/声音设计/存储/设置命令（不落本地、置 edit_rejected）",
        case_companion_rejects_unmapped);
    run("MODE：COMPANION 下步窗/平台设置/SELFTEST 请求照常本地处理", case_companion_local_only_pass_through);
    run("MODE：COMPANION 下采样导入照常本地处理（上传由 job 按模式分流）", case_companion_sample_import_local);
    run("MODE：COMPANION 本地类命令不清掉拒绝标记（M1）", case_companion_local_only_keeps_rejection);
    run("MODE：COMPANION 无执行端 ⇒ 每条编辑都拒绝、不落本地", case_companion_without_executor_rejects_all);
    run("MODE：往返恢复本地会话（mute/solo/选中轨）、停走带 + 输出静音、LIVEHASH 内容不变",
        case_mode_round_trip_restores_session);
    run("MODE：停止态切换（仍发 stop、不自动续播）", case_mode_switch_while_stopped);
    run("MODE：音频钩子顺序（进=静音→钩子；回=钩子→解除静音）", case_mode_audio_hook_order);
    run("5D-1a：COMPANION 把页内上下文展开进交给执行端的命令副本（调用方命令不改）",
        case_companion_expands_step_context);
    run("5D-1a：被接管的音序命令 seq_status=OK、参数类不动；回执状态经 link provider 交付",
        case_companion_taken_over_sets_seq_status);
    run("5D-1a：state_apply_local_based 联动下恒拒绝（执行端不咨询、本地不写）、LOCAL 同 state_apply",
        case_companion_local_based_rejected);
    run("5D-1a：LOCAL 下 SEQ_STORE/SEQ_SEND 无动作且音序命令永不调执行端", case_local_seq_commands_never_call_executor);
    run("STEP_WRITE 整步写：整批落引擎、保留 micro/fill、同拍投影", case_step_write_batch);
    run("STEP_WRITE：任一条非法整批不写、冻结 FROZEN、越界先于冻结", case_step_write_rejects_whole_batch);
    run("5D-1b：COMPANION 下 STEP_WRITE 整批交给执行端 ⇒ seq_status=OK、本地不写；回 false 即拒绝",
        case_companion_step_write_taken_over);
    run("5D-2：LIVE 七条命令在 LOCAL 下写信道适配器、越界/冻结才拒绝", case_live_cmd_local_applied);
    run("5D-2：LOCAL 的 Live 读口投影（sync 每拍一次、窄读同源）", case_live_read_projection);
    run("5D-2：COMPANION 下演奏与 LIVE 新命令交给执行端、本地不写", case_live_cmd_companion_taken_over);

    printf("\n%d passed, %d failed\n", g_passed, g_failures);
    return g_failures == 0 ? 0 : 1;
}
