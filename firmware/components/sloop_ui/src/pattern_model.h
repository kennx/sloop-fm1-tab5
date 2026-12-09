/*
 * sloop_ui — clip 与轨道步的互换模型（5E-5 Task 23；纯函数，host 可测）。
 *
 * 把 `sloop_media` 的 SMF clip（`sloop_clip_t` + `sloop_clip_note_t`）应用成一条轨的整轨步，
 * 以及反向从轨道步采集 clip（Sloop Go `DeviceController.applyClip` / `captureClip` 的 C 移植）：
 *  - 应用 = **整轨替换**：LEN 撑到 max(轨 LEN, clip.length)，钢琴按 `base += clip.length`
 *    平铺到新 LEN，鼓逐 lane 位与力度档读改写；clip 短于 LEN 时循环填满。
 *  - 采集 = 钢琴走 `seq_notes_decode`（TIE 还原音长）、鼓每 lane 命中一个音（音高 = lane、
 *    力度 = `lvlVel` 档）。
 *
 * 批元素不直接用 `sloop_state.h` 的 `sloop_step_batch_t`：它的 `sloop_step_t` 只能表达合成轨
 * （每步 4 音），鼓轨的 16 lane 在 `sloop_ui_step_t` 的联合体里。页面读口（`sloop_ui_steps`）与
 * 写命令（`CMD_STEP_WRITE` / `CMD_DRUM_STEP_WRITE`）的边界转换都在页面侧完成。
 *
 * 无 LVGL / FreeRTOS / 堆，host 单测（scripts/seq-notes-test.sh）与固件同源编译。
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "sloop_smf.h" /* sloop_clip_t / sloop_clip_note_t */
#include "view.h"      /* sloop_ui_step_t（合成 / 鼓联合体） */

/* 应用结果的批元素：idx + 一整步（idx 恒等于数组下标，便于直接构造写命令）。 */
typedef struct {
    uint8_t idx;
    sloop_ui_step_t step;
} sloop_ui_pattern_step_t;

/*
 * 把 clip 应用成整轨步（整轨替换）。`out` 容量须 ≥ SLOOP_UI_NSTEP（64）：
 *  - `out[0..63].step` 须在调用前用**当前轨步**预填（通常 = sloop_ui_steps() 的结果）。
 *    只有鼓 clip 读它：某 lane 新旧力度档相同（`lvl` 不变）时保留该 lane 的旧 `rat`；
 *    钢琴路径完全忽略旧内容。
 *  - 轨 LEN 撑到 max(track_len, clip.length)（`track_len` = 0 视作 clip.length，>64 按 64），
 *    写入 `*len_out`（1..64）与采样档数 `*dropped`。
 *  - 钢琴：每个 base（base += clip.length）把 note 平铺到 base + start，音长钳到
 *    min(note.len, clip.length − start, 新 LEN − at)；先清 0..LEN−1 再写，每步最多 4 音，
 *    超出的音（含表满）计入 `*dropped`；音高钳到 0..127。写出的步 = 空白旧步经
 *    seq_notes_encode 的规范结果（vel 96、flags / lvl / rat 0、音高升序）。
 *  - 鼓：`lane = pitch & 15`、`vel → lvl` 档（`>=118 → 3`、`>=85 → 0`、`>=55 → 2`、否则 1，
 *    与 `Smf.velLvl` 同源；对 45/70/127/100 档值等价于「最近档」）；clip 的每步（i % length）
 *    替换该步的全部 lane 位，上一档相同的保留 rat、其余 rat 归零。`dropped` 不计鼓。
 *  - 返回写入条数 = `*len_out`（out[0..n-1].idx == 下标）。非法参数（NULL、length 0 / >64、
 *    count > 0 但 notes 为 NULL）返回 0，且不改 `*len_out` / `*dropped` / `out`。
 */
size_t seq_clip_to_track(const sloop_clip_t *c, const sloop_clip_note_t *notes, uint8_t track_len,
                         sloop_ui_pattern_step_t *out, uint8_t *len_out, uint16_t *dropped);

/*
 * 从轨道步采集 clip（captureClip）：clip.length = len（1..64；越界返回 0，`*c` 不动），
 * 最多写 `cap` 个 note（超出截断，`*c->count` = 实际写入数；返回同值）。
 *  - 钢琴：seq_notes_decode 的音符表原样搬（start / len / pitch），vel 恒 100；
 *  - 鼓：每步每个 on 的 lane 一个音（start = 步、len = 1、pitch = lane、vel = lvlVel(lvl)）。
 * `kind` 不是 0 / 1 时按钢琴处理前先拒绝（返回 0）。
 */
size_t seq_track_to_clip(const sloop_ui_step_t *steps, uint8_t len, uint8_t kind, sloop_clip_t *c,
                         sloop_clip_note_t *notes, size_t cap);
