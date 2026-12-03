/*
 * sloop-fm1-tab5 — SLOOP 编辑器协议（v12）帧编解码（纯 C，无 IDF 依赖）
 *
 * Tab5 作 USB-MIDI host 与 FM-1 上的 SLOOP 固件对话：请求与回复都是 SysEx 帧
 * `F0 7D 46 4C <cmd> <args…> F7`。编码规则同上游 firmware/src/editor.c 的 ed_begin/ed_b/
 * ed_v/ed_str/ed_pack7/ed_unpack7/ed_bk_u32；权威为上游 web/EDITOR_PROTOCOL.md。
 * 收发、事务与超时不在这里（Task 3 的 midi_stream 与 Task 5 的事务层）。
 */
#ifndef EDITOR_PROTO_H
#define EDITOR_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EDP_ARGS_MAX 384
enum { EDP_CMD_INFO = 1, EDP_CMD_GET = 2, EDP_CMD_SET = 3, EDP_CMD_DUMP = 4, EDP_CMD_DESC = 5,
       EDP_CMD_PRESET = 8, EDP_CMD_WATCH = 22, EDP_CMD_CHANGED = 23, EDP_CMD_RELOAD = 24,
       EDP_CMD_PING = 25, EDP_CMD_STEP_CHANGED = 26, EDP_CMD_TRACK = 27, EDP_CMD_TRACK_MIX = 28,
       EDP_CMD_TRACK_DUMP = 29, EDP_CMD_TRACK_PARAM = 31, EDP_CMD_TRACK_CHANGED = 32, EDP_CMD_LIVE = 77 };
#define EDP_NENGINES_MAX 16
#define EDP_NTRK 4                 /* 轨数（上游 NTRK；LIVE 每轨 3 字节按它排） */
#define EDP_P_COUNT_MAX 127        /* P_COUNT / G_COUNT 取自 INFO 的 7 位字节 */
#define EDP_G_COUNT_MAX 127
#define EDP_STR_MAX 8              /* 上游 ed_str(s, 8)：DESC 的 label / unit / 枚举名最多 8 字符（超长设备侧截断） */
#define EDP_ENUM_NAMES_MAX 64      /* DESC 枚举名上限 min(max − min + 1, 64) */
#define EDP_FMT_ENUM 8             /* DESC fmt：枚举（上游 core.h F_ENUM），只有它带枚举名 */
#define EDP_LIVE_ARGC 50           /* LIVE 回复：op + 49 字节状态（上游文档写「op 后 50 字节」是含 op 计数） */
typedef struct { uint8_t cmd; uint16_t argc; uint8_t args[EDP_ARGS_MAX]; } edp_frame_t;
typedef struct {
    char version[25];
    uint8_t nengines, p_count, g_count, nstep, pe0, ntrk, proto;
    char engines[EDP_NENGINES_MAX][9];
} edp_info_t;
typedef struct {                 /* DUMP：engine, preset, p_count × v14（选中轨）, g_count × v14 */
    uint8_t engine, preset, p_count, g_count;    /* 鼓轨选中时 engine = NENGINES */
    int16_t p[EDP_P_COUNT_MAX], g[EDP_G_COUNT_MAX];
} edp_dump_t;
typedef struct {                 /* TRACK_DUMP：track, engine, preset, p_count × v14 */
    uint8_t track, engine, preset, p_count;
    int16_t p[EDP_P_COUNT_MAX];
} edp_track_dump_t;
typedef struct { uint8_t track, mute; int16_t level; } edp_track_mix_t;   /* TRACK_MIX：track, level v14, mute 0/1（无 pan/solo） */
typedef struct {                 /* DESC：scope, id, fmt, min, max, def, label, unit[, 枚举名]；unit 不保证为空（通用字符串） */
    uint8_t scope, id, fmt;
    int16_t min, max, def;
    /* 2.8.5 的静态表 TP/GP 与多数引擎描述符 unit 为空，但 NOISE 的 CLK = "st"、INSERT 的 CRUSH RATE = "Hz"（eng_noise.c / params.c） */
    char label[EDP_STR_MAX + 1], unit[EDP_STR_MAX + 1];
    uint8_t n_names;            /* 仅 fmt 8（ENUM）：min(max − min + 1, 64)；其余 0 */
    char names[EDP_ENUM_NAMES_MAX][EDP_STR_MAX + 1];
} edp_desc_t;
#define EDP_LIVE_F_PLAYING   (1u << 0)
#define EDP_LIVE_F_PLAY_ASKED (1u << 1)
#define EDP_LIVE_F_SONG_MODE (1u << 2)
#define EDP_LIVE_F_SONG_PLAYS (1u << 3)
#define EDP_LIVE_F_FILL_NOW  (1u << 4)
#define EDP_LIVE_F_FILL_NEXT (1u << 5)
#define EDP_LIVE_F_SONG_REC  (1u << 6)
#define EDP_LIVE_F2_REC_WAIT (1u << 0)
#define EDP_LIVE_F2_UNDO     (1u << 1)
#define EDP_LIVE_F2_REDO     (1u << 2)
#define EDP_LIVE_F2_FREE_TAKE (1u << 3)
#define EDP_LIVE_THR_REVERB  (1u << 0)
#define EDP_LIVE_THR_ECHO    (1u << 1)
typedef struct {                 /* LIVE：op + 49 字节状态（editor_live.c），按线上顺序 */
    uint8_t op;
    uint8_t flags, flags2;      /* EDP_LIVE_F_* / EDP_LIVE_F2_* */
    int16_t bpm;
    int8_t section, asked, punch;   /* 线上 +1（0 = 无）：这里 −1 = 无 */
    uint8_t chain_n, chain_i, mutes, solos, recs, sel, cpu;
    uint8_t song_entry, song_entries, song_bar, song_bars, stored;
    uint8_t step[EDP_NTRK], len[EDP_NTRK], meter[EDP_NTRK];   /* meter：8 log2|peak|，0 = 静音 */
    uint8_t master;             /* 0 = 旋钮，否则页面电平 + 1 */
    uint8_t throws;             /* EDP_LIVE_THR_* */
    int8_t drum_tune[16], drum_decay[16];   /* 线上 (tune+8) | (decay+4)<<4：tune −8..7，decay −4..3 */
} edp_live_t;
typedef struct {                 /* push：CHANGED/TRACK_CHANGED/RELOAD/STEP_CHANGED 的参数 */
    uint8_t cmd;
    uint8_t a0, a1;             /* CHANGED scope,id · TRACK_CHANGED track,id · RELOAD engine,preset · STEP_CHANGED index,0 */
    int16_t value;              /* CHANGED/TRACK_CHANGED 的 v14；其余 0 */
    uint8_t track;              /* RELOAD / STEP_CHANGED 的（v3+）选中轨字节 */
    bool has_track;
} edp_push_t;

void    edp_v14_enc(int16_t v, uint8_t out[2]);          /* 钳位到 −8192..8191 */
int16_t edp_v14_dec(uint8_t lo, uint8_t hi);
size_t  edp_frame_build(uint8_t cmd, const uint8_t *args, size_t nargs,
                        uint8_t *out, size_t cap);        /* 返回帧长；cmd 或参数 >0x7F、容量不足返回 0 */
bool    edp_frame_parse(const uint8_t *raw, size_t len, edp_frame_t *out);  /* raw/out 为空、首尾之外出现 ≥0x80 的字节即坏帧 */
bool    edp_cmd_is_push(uint8_t cmd);
bool    edp_info_parse(const edp_frame_t *reply, edp_info_t *out);  /* reply->cmd 必须是 INFO */
/* 回复解析器：cmd 不符、argc 不足、出参为空 ⇒ false 且 *out 不动；多余尾字节容忍（上游只在尾部追加字节）。
 * 值一律按线上原值换算，不按参数范围钳位 */
bool    edp_dump_parse(const edp_frame_t *reply, uint8_t p_count, uint8_t g_count, edp_dump_t *out);   /* 维数来自 INFO */
bool    edp_track_dump_parse(const edp_frame_t *reply, uint8_t p_count, edp_track_dump_t *out);
bool    edp_track_mix_parse(const edp_frame_t *reply, edp_track_mix_t *out);
bool    edp_desc_parse(const edp_frame_t *reply, edp_desc_t *out);   /* 枚举名须齐全且各自以 0 结尾 */
bool    edp_live_parse(const edp_frame_t *reply, edp_live_t *out);   /* 需完整 argc 50（早期 32 字节测试版 ⇒ false） */
bool    edp_push_parse(const edp_frame_t *push, edp_push_t *out);    /* RELOAD / STEP_CHANGED 的选中轨字节可缺（has_track） */
size_t  edp_pack7_pack(const uint8_t *in, size_t n, uint8_t *out, size_t cap);    /* 0 = 容量不足 */
size_t  edp_pack7_unpack(const uint8_t *in, size_t n, uint8_t *out, size_t cap);  /* 返回解包字节数；容量不足返回 0，不截断 */
void    edp_u35_enc(uint32_t v, uint8_t out[5]);
uint32_t edp_u35_dec(const uint8_t in[5]);

#ifdef __cplusplus
}
#endif

#endif /* EDITOR_PROTO_H */
