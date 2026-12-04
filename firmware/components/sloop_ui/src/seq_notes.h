/*
 * sloop_ui — 钢琴卷帘的音符模型（sloop_ui 内部头文件；5D-1b Task 1）。
 *
 * 一条合成轨的 64 步（view.h 的 sloop_ui_step_t：NOTE 步 + TIE 尾）与「音符表」互相转换的纯函数：
 * 无 LVGL / FreeRTOS / 堆，host 单测（scripts/seq-notes-test.sh）与固件同源编译。
 *
 * 模型是平面的（Sloop Go NoteModel.kt 的 flat 变体，不走 CONT）：一个音 = (起点, 长度, 音高)，占
 * [start, start+len)；TIE 延长上一步的全部发音；每步最多 4 个发声音。
 *  - seq_notes_decode：time == NOTE 且 n > 0 的步，每个 note[k] 一个音，长度 = 1 + 其后连续 TIE 步数
 *    （只数到 len）；按步序、槽序追加；同一步内重复的音高只出一个音。len > 64 按 64。
 *  - seq_notes_encode：逐步比较旧 / 新的发声音集合与「新起音」——都相同 ⇒ 逐字节复制旧步；新集合为空 ⇒
 *    休止空步；与上一步同集且无新起音 ⇒ 空 TIE 步；否则 NOTE 步（旧 NOTE 步留下的音在前、lvl / rat 跟槽，
 *    新音按音高升序追加且 lvl / rat = 0；flags = 旧 NOTE 步的 bit0..1，vel = 旧 NOTE 步的 vel，否则 96）。
 *    规范化（Sloop Go normalizeNotes 的 flat 规则）：同一起点的和弦共用最长音长、互不截断；任何起点更晚的
 *    新起音（哪怕只有 1 步）都把更早起点的音截到该起点。新起音之后紧邻的孤 TIE（解码不出音的 TIE，含
 *    其后的连串）优先于「复制旧步」写成休止空步。起点 ≥ len、长度 0 或音高 > 127 的音忽略。
 *    idx ≥ len 的步原样复制、不进 changed；len > 64 按 64。
 *  - 编辑函数（纯表操作）：keys = SEQ_NOTE_KEY(音高, 起点) 数组，nkeys = 0 ⇒ 全部音；失配的 key 跳过。
 *    返回 false 仅表示请求被拒绝（表满 / 越界），空操作返回 true。plen = 当前 LEN。
 *    不变量：seq_notes_decode 的 len 须等于后续编辑传入的 plen（表内每个音 start + len ≤ plen）——否则
 *    place / resize_group / quantize 的钳位会退化（整体位移被钳成 0，或越界音被钳到起点 0）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "view.h"

#define SEQ_NOTE_MAX 256 /* 64 步 × 4 音 */
#define SEQ_NOTE_KEY(pitch, start) ((uint16_t)((pitch) << 6 | (start)))
typedef struct { uint8_t start, len, pitch; } seq_note_t;
typedef struct { seq_note_t n[SEQ_NOTE_MAX]; uint16_t count; } seq_notes_t;
#define SEQ_NOTES_ERR_MAX4 (-1)

/* 步数组 ⇒ 音符表（按步序、槽序追加；无音 ⇒ count = 0）。 */
void seq_notes_decode(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len, seq_notes_t *out);
/* 音符表 ⇒ 完整新步数组（未变步逐字节复制）；*changed = 变化步位图（仅 idx < len）。
 * 返回变化步数；任一步发声音 > 4 ⇒ SEQ_NOTES_ERR_MAX4、out / changed 不动。 */
int seq_notes_encode(const sloop_ui_step_t old[SLOOP_UI_NSTEP], uint8_t len, const seq_notes_t *ns,
                     sloop_ui_step_t out[SLOOP_UI_NSTEP], uint64_t *changed);
/* 在 (step, pitch) 上响的音下标，无 ⇒ -1。 */
int seq_notes_find(const seq_notes_t *ns, uint8_t step, uint8_t pitch);
/* 命中 ⇒ 删整音；否则加 (start, min(len, plen − start), pitch)。start ≥ plen、len = 0 或表满 ⇒ false。 */
bool seq_notes_toggle(seq_notes_t *ns, uint8_t start, uint8_t pitch, uint8_t len, uint8_t plen);
/* 在 step 上响的每个音改为 len（起点不变；钳到 1..plen − 起点）。 */
bool seq_notes_set_length(seq_notes_t *ns, uint8_t step, uint8_t len, uint8_t plen);
/* 选中音整体移 (dstep, dpitch)：取公共钳位，使每个选中音仍在 [0, plen) × [0, 127] 内。
 * copy = true ⇒ 原音不动、副本追加（放不下 ⇒ false 且不动）。 */
bool seq_notes_place(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t dstep, int8_t dpitch, bool copy, uint8_t plen);
/* 删选中音（保序）。 */
bool seq_notes_delete(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys);
/* 选中音右端 ±delta（长度同增减；公共钳位 1 ≤ len 且 start + len ≤ plen）。 */
bool seq_notes_resize_group(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t delta, uint8_t plen);
/* 选中音起点取最近格：((start + grid/2) / grid) * grid，钳进 [0, plen − 1] 且 start + len ≤ plen；长度不变。
 * grid = 0 ⇒ 不动。 */
bool seq_notes_quantize(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, uint8_t grid, uint8_t plen);
/* 选中音移调 semis：出 0..127、或移后与不动音同高且时间重叠的音跳过。 */
bool seq_notes_transpose(seq_notes_t *ns, const uint16_t *keys, uint16_t nkeys, int8_t semis, uint8_t plen);
