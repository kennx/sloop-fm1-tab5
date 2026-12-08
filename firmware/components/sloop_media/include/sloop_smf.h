/*
 * sloop-fm1-tab5 — sloop_media SMF：MIDI pattern 交换格式（5E-5 Task 22）
 *
 * 逐行对齐 third_party/sloop-fm1-go/.../store/PatternStore.kt 的 `object Smf`：
 *   - 标准 MIDI 文件 format 0（读接受 format 0/1），480 PPQ，16 分 = 120 tick；
 *   - 鼓走通道 10（0-based 9），lane → GM 音高表 `36,35,38,39,42,46,44,37,40,43,48,
 *     49,51,70,63,56`（写）与「最近的表项」（读）；
 *   - 写出的音轨依次是 name meta（0x03，标题 ASCII）、tempo 500000（0x51）、
 *     time signature 4/4（0x58）、各音符 on/off、End of Track（0x2F）；
 *     同一 tick 上 off 先于 on（`thenByDescending { off }`）；
 *   - 鼓音符长度固定半个 16 分（60 tick），钢琴按 `len * 120`；
 *   - pattern 末 = `length * 120` tick。
 *
 * 应用内对象是 `sloop_clip_t` + `sloop_clip_note_t`（与规格 §3.2 相同）。不变量：
 *   - length 1..64（解析时超 64 截断、0 视为坏文件）；
 *   - 钢琴每步最多 4 个音（第 5 个起丢弃——合成轨每步只有 4 个音符槽）；
 *   - 鼓每步最多 16 个 lane 命中；pitch 是 lane 0..15；
 *   - vel 1..127、pitch ≤ 127、start < length、len ≤ length-start。
 *
 * 纯函数：无 I/O / FreeRTOS / LVGL / ESP-IDF 头，host 可直接编译测试。
 */
#ifndef SLOOP_SMF_H
#define SLOOP_SMF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SLOOP_SMF_PPQ 480u
#define SLOOP_SMF_STEP_TICKS (SLOOP_SMF_PPQ / 4u) /* 16 分 = 120 tick */
#define SLOOP_SMF_MAX_STEPS 64u
#define SLOOP_SMF_MAX_NOTES 1024u /* 64 步 × 16 lane */
#define SLOOP_SMF_MAX_PIANO_PER_STEP 4u
#define SLOOP_SMF_LANE_COUNT 16u

#define SLOOP_CLIP_PIANO 0u
#define SLOOP_CLIP_DRUM 1u

typedef struct {
    uint8_t start, len, pitch, vel;
} sloop_clip_note_t;

typedef struct {
    uint8_t kind;    /* 0 piano / 1 drum */
    uint8_t length;  /* 1..64 steps */
    uint16_t count;  /* notes[] 的有效项数 */
} sloop_clip_t;

/* lane → GM 音高（写鼓 pattern 用；读时取最近的表项）。 */
extern const uint8_t sloop_smf_lane_note[SLOOP_SMF_LANE_COUNT];

/* 解析 SMF（format 0/1，任意合法 PPQ；step = max(1, ppq/4)）。`kind` 决定语义。
 * 解析结果超出模型容量时按规格截断（>64 步、钢琴每步 >4 音）；C 侧坏文件
 * （头/块/事件截断、PPQ=0、SMPTE division、非 MThd/MTrk、notes cap 不足）
 * 返回 false 且不改写 *c。成功时 *c->count ≤ cap。 */
bool smf_parse(const uint8_t *d, size_t n, uint8_t kind, sloop_clip_t *c,
               sloop_clip_note_t *notes, size_t cap);

/* 写出 format 0 SMF，返回字节数；参数非法/容量不足返回 0。
 * `title` 可为 NULL（不写 name meta）；写出的字节再由 smf_parse 读回、再
 * smf_write 应逐字节相同（同参数）。 */
size_t smf_write(const sloop_clip_t *c, const sloop_clip_note_t *notes, const char *title,
                 uint8_t *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* SLOOP_SMF_H */
