/*
 * sloop-fm1-tab5 — Late（Store）草稿仓与 Now/Late 开关（5D-1a Task 4；规格 §3.5，ADR-014 附录 A.8）
 *
 * 纯 C、无 RTOS/USB/IDF 依赖（host 可测，scripts/fm1-state-test.sh）。固件里由 fm1_state_task 持有并串行化。
 *
 * Now（控制条 LIVE）：步编辑立即入队下发。Late（控制条 STORE）：步编辑只写这里——每条轨一份 64 步的 RAM 草稿，
 * 不下发；SEND 把草稿整份按序入队后丢弃草稿。micro / fill / lock 两种模式下都立即发送，不进草稿。
 * 草稿只在 Late 下产生；第一次写某轨时从步数据源（设备选中轨的有效步数据区）播种，所以草稿里的 micro / fill /
 * locks 只是播种当时的副本，不维护、不应读。断线 ⇒ 全部丢弃。
 */
#ifndef FM1_DRAFT_H
#define FM1_DRAFT_H

#include <stdbool.h>
#include <stdint.h>

#include "fm1_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool used;
    /* 基底已变（5D-1b Task 5）：草稿播种之后设备重载过（非自源 RELOAD push，或自源的 op 8 恰好改了这条轨）——
     * 设备上的图案已不是草稿的底，SEND 会把它盖掉 ⇒ 页面先问（Sequencer 页 SEQ_DLG_RELOAD_SEND）。
     * 置位：fm1_draft_reload（非自源）/ fm1_draft_mark_stale；清除：drop / init（整条草稿清零）。 */
    bool base_changed;
    fm1_state_steps_data_t d; /* 只有 track / nstep / 步有意义（见文件头）*/
} fm1_draft_track_t;

typedef struct {
    bool late; /* Now/Late 开关 */
    fm1_draft_track_t t[FM1_STATE_NTRK];
} fm1_draft_t;

/* 清空：Now、无草稿（启动 / 断线 / 丢弃）。NULL 无操作。 */
void fm1_draft_init(fm1_draft_t *dr);
void fm1_draft_set_late(fm1_draft_t *dr, bool late);
/* 有草稿的轨（位 t = 轨 t）；NULL ⇒ 0 */
uint8_t fm1_draft_mask(const fm1_draft_t *dr);
/* Late 且轨 track 有草稿：该轨的 STEP_CHANGED 不触发重读（屏幕显示的是草稿） */
bool fm1_draft_ignores_step_push(const fm1_draft_t *dr, uint8_t track);
/* 草稿副本（view 的读口用）；无草稿 ⇒ false、*out 不动 */
bool fm1_draft_get(const fm1_draft_t *dr, uint8_t track, fm1_state_steps_data_t *out);
/* 该轨「当前步数据」的只读指针：有草稿 ⇒ 草稿；否则 ⇒ 步数据源 *src（须有效且就是这条轨的）。两者都没有 ⇒ false */
bool fm1_draft_current(const fm1_draft_t *dr, const fm1_state_steps_t *src, uint8_t track,
                       const fm1_state_steps_data_t **out);
/* Late 下写草稿的第 idx 步（step / drum 恰给一个，轨别须相符）：该轨还没有草稿时先从 *src 播种。
 * 不是 Late、src 不是该轨的有效数据、下标越界 ⇒ false 且不写。 */
bool fm1_draft_put(fm1_draft_t *dr, const fm1_state_steps_t *src, uint8_t track, uint8_t idx,
                   const edp_step_t *step, const edp_drum_step_t *drum);
/* Late 下的 CLEAR：该轨 LEN（len）之内的步全部置空（合成：休止步；鼓：无 lane），LEN 之外不动。
 * 播种同 fm1_draft_put；播种后一个非空步都没清掉（本来就空）⇒ 不留草稿。
 * 返回被清掉的非空步数（0 = 本来就空或失败）。 */
uint8_t fm1_draft_clear(fm1_draft_t *dr, const fm1_state_steps_t *src, uint8_t track, uint8_t len);
bool fm1_draft_drop(fm1_draft_t *dr, uint8_t track); /* 丢弃一条轨的草稿；无草稿 ⇒ false */

/* ---- 基底已变（5D-1b Task 5；ADR-014 附录 A.9）---- */
/* 有草稿且基底已变的轨（位 t）；NULL ⇒ 0 */
uint8_t fm1_draft_reload_mask(const fm1_draft_t *dr);
/* RELOAD push 落下时调用：self = 自源（op 8 / 换预置之后 5 s 窗口内，fm1_state_self_reload_take_ext 取走标记）⇒ 不动；
 * 非自源 ⇒ 每条有草稿的轨置位——RELOAD 是设备整份状态重载（载入 section / 面板上换了预置），改的是全部轨的
 * 图案，不只是 push 里带着的那个选中轨。 */
void fm1_draft_reload(fm1_draft_t *dr, bool self);
/* 自源的 op 8 作用在 track 上：该轨有草稿 ⇒ 置位并回 true；没草稿 / 越界 / NULL ⇒ false、不写。 */
bool fm1_draft_mark_stale(fm1_draft_t *dr, uint8_t track);

#ifdef __cplusplus
}
#endif

#endif /* FM1_DRAFT_H */
