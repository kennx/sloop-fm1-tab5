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

/* 帧参数上限（edp_frame_t.args[] 的大小）。5E 起 384 → 600（DI-59）：
 *  - 549 = 480B SMP_END 头（采样槽头）经 pack7 后的上界（480 = 68 组 × 7 + 4，pack7 每组多 1 字节）；
 *  - 600 = 上游 firmware/src/editor.c:39 的发送缓冲 ed_out[600]（设备侧整帧容量的权威值）；
 *  - 416 = DSYN_GET 回复的参数个数字节数（name + crush + src + 16×22B + 头字段）。
 * 解析侧（edp_frame_parse）与发送侧的 EDP_ARGS_MAX + 6 缓冲都跟随本宏，无独立的 384 假定。 */
#define EDP_ARGS_MAX 600
enum { EDP_CMD_INFO = 1, EDP_CMD_GET, EDP_CMD_SET, EDP_CMD_DUMP, EDP_CMD_DESC, EDP_CMD_STEP_GET, EDP_CMD_STEP_SET,
       EDP_CMD_PRESET = 8,
       /* 5E-2 Task 9：采样槽（上游 editor.c 的 ED_SMP_*；权威 web/EDITOR_PROTOCOL.md 11..15） */
       EDP_CMD_SMP_BEGIN = 11, EDP_CMD_SMP_WRITE, EDP_CMD_SMP_END, EDP_CMD_SMP_ERASE, EDP_CMD_SMP_INFO,
       EDP_CMD_WATCH = 22, EDP_CMD_CHANGED = 23, EDP_CMD_RELOAD = 24,
       EDP_CMD_PING = 25, EDP_CMD_STEP_CHANGED = 26, EDP_CMD_TRACK = 27, EDP_CMD_TRACK_MIX = 28,
       EDP_CMD_TRACK_DUMP = 29, EDP_CMD_TRACK_STEP = 30, EDP_CMD_TRACK_PARAM = 31, EDP_CMD_TRACK_CHANGED = 32,
       EDP_CMD_DRUM_STEP = 33, EDP_CMD_BK_LIST = 34, EDP_CMD_BK_GET, EDP_CMD_BK_PUT, EDP_CMD_LOCK_GET, EDP_CMD_LOCK_SET,
       EDP_CMD_MICRO_GET, EDP_CMD_MICRO_SET, EDP_CMD_FILL_GET, EDP_CMD_FILL_SET, EDP_CMD_LIVE = 77,
       /* 5E-4 Task 18：FM6 155B voice（上游 editor_fm6.c；权威 web/EDITOR_PROTOCOL.md 68..71） */
       EDP_CMD_FM6_GET = 68, EDP_CMD_FM6_PUT, EDP_CMD_FM6_LIST, EDP_CMD_FM6_ERASE,
       /* 5E-3 Task 13：DSYN 鼓合成（上游 editor_dsyn.c；权威 web/EDITOR_PROTOCOL.md v10 72..76） */
       EDP_CMD_DSYN_LIST = 72, EDP_CMD_DSYN_GET, EDP_CMD_DSYN_PUT, EDP_CMD_DSYN_STORE, EDP_CMD_DSYN_PLAY };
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

/* ---- 5D-0：步 / 锁 / 微调 / 填充 / 备份（上游 editor.c ED_STEP_GET..ED_FILL_SET 与 ed_backup，core.h 的 step 编码） ---- */
enum { EDP_ST_NOTE, EDP_ST_TIE, EDP_ST_REST };            /* 步的 time */
#define EDP_SF_ACCENT 1u
#define EDP_SF_SLIDE  2u
enum { EDP_LV_NORM, EDP_LV_GHOST, EDP_LV_SOFT, EDP_LV_HARD };   /* 音符 / 鼓 hit 的力度（2 bit） */
enum { EDP_FC_NORM, EDP_FC_FILL, EDP_FC_NOFILL };          /* 步的 fill 条件（2 bit；3 上游按 NORM 播） */
#define EDP_NSTEP_MAX 64        /* 上游 NSTEP（INFO 的 nstep 报告它） */
#define EDP_NLOCK_MAX 24        /* 上游 NLOCK：每轨参数锁槽 */
#define EDP_FILL_BYTES (EDP_NSTEP_MAX / 4)   /* FILL_GET 解包后的字节数（每步 2 bit） */
#define EDP_MICRO_MIN (-32)     /* nudge 的合法域，1/64 步 */
#define EDP_MICRO_MAX 31
typedef struct {               /* STEP_GET / STEP_SET / TRACK_STEP 回复：[track,] idx, n, note0..3, time, flags, vel, lvl, hi, rat */
    uint8_t cmd;
    uint8_t idx;
    uint8_t track;             /* 仅 TRACK_STEP 回显；STEP_GET / STEP_SET 作用于选中轨，恒 0 */
    bool has_track;
    uint8_t n;                 /* 0..4 */
    uint8_t note[4];
    uint8_t time;              /* EDP_ST_* */
    uint8_t flags;             /* EDP_SF_ACCENT | EDP_SF_SLIDE（线上原值） */
    uint8_t vel;               /* 0..127；0 = 该步默认 96，accent 时恒 127（上游 seq.c） */
    uint8_t lvl, rat;          /* 每音符 2 bit（音符 k 在位 2k..2k+1）：lvl = EDP_LV_*，rat = 连击 x1..x4 − 1；已由 lvl/hi/rat 重组 */
} edp_step_t;
typedef struct {               /* DRUM_STEP 回复：idx, on（3）, lvl（5）, rat（5）；鼓轨，与选中轨无关 */
    uint8_t idx;
    uint16_t on;               /* bit l = lane l */
    uint32_t lvl, rat;         /* lane l 在位 2l..2l+1：lvl = EDP_LV_*，rat = 连击 x1..x4 − 1（关着的 lane 读回 0） */
} edp_drum_step_t;
typedef struct { uint8_t step, param; int16_t val; } edp_plock_t;   /* 一步一参的锁（上游 plock_t） */
typedef struct {               /* LOCK_GET：track, n, n × 锁；LOCK_SET：track, step, param, rc, has, v14 */
    uint8_t cmd, track;
    uint8_t n;                 /* LOCK_GET */
    edp_plock_t lock[EDP_NLOCK_MAX];
    uint8_t step, param, rc;   /* LOCK_SET：rc 0 ok / 1 step ≥ NSTEP 或 param ≥ P_COUNT / 2 参数不可锁 / 3 无空槽 */
    bool has;                  /* LOCK_SET：该 (step, param) 此刻是否有锁 */
    int16_t val;               /* LOCK_SET：锁的钳位后值；无锁 0 */
} edp_lock_t;
typedef struct {               /* MICRO_GET：track + NSTEP × (nudge + 64)；MICRO_SET：track, step, nudge + 64（钳位后） */
    uint8_t cmd, track;
    uint8_t step;              /* MICRO_SET */
    int8_t nudge;              /* MICRO_SET */
    int8_t all[EDP_NSTEP_MAX]; /* MICRO_GET：nudge 原值（合法域 −32..31） */
} edp_micro_t;
typedef struct {               /* FILL_GET：track + pack7(16 字节)；FILL_SET：track, step, cond */
    uint8_t cmd, track;
    uint8_t raw[EDP_FILL_BYTES];   /* FILL_GET：as stored */
    uint8_t step, cond;            /* FILL_SET：cond as stored */
} edp_fill_t;
#define EDP_ARR_STEPS 16        /* 上游 ARR_STEPS：歌曲顺序的项数 */
#define EDP_BK_OBJ_MAX 16       /* BK_LIST 的对象数上限（上游 ED_BK_IDS 16 项） */
#define EDP_BK_CHUNK_MAX 256    /* BK_GET / BK_PUT data 每块的数据字节数上限 */
#define EDP_BK_SONG_OFF 48      /* 设置对象（id 1）里歌曲顺序 arr_config_t 的偏移，长 EDP_BK_SONG_SIZE */
#define EDP_BK_SONG_SIZE 36
typedef struct { uint8_t id; uint32_t len, crc; } edp_bk_obj_t;
typedef struct { uint8_t scene, bars; } edp_arr_entry_t;     /* scene 0..3 = A..D；bars 1..64 */
typedef struct { uint8_t count, loop; edp_arr_entry_t entry[EDP_ARR_STEPS]; } edp_bk_song_t;
typedef struct {
    uint8_t cmd;
    union {
        struct { uint8_t rc, count; edp_bk_obj_t obj[EDP_BK_OBJ_MAX]; } list;   /* 34：rc, count, count × (id, len u35, crc u35) */
        struct {                                                        /* 35：id, rc, off u35, count 2×7, pack7 data */
            uint8_t id, rc;
            uint32_t off;
            uint16_t count;
            size_t data_len;                                            /* 解包后的字节数；rc ≠ 0 时 0 */
            uint8_t data[EDP_BK_CHUNK_MAX];
        } get;
        struct { uint8_t op, id, rc; } put;                              /* 36 */
    };
} edp_bk_t;

/* ---- 5E-2 Task 9：SMP 采样槽（11..15；上游 editor.c ED_SMP_* / eng_sample.c）----
 * 槽对象 = 480B header（前 512 字节里，数据从 512 起）+ IMA ADPCM 数据；设备 4 槽、每槽 0x14000B。
 * SMP_BEGIN 清 header 扇区（槽从此为空）→ SMP_WRITE 从 offset 512 起按 256 递增 → SMP_END 提交 header；
 * SMP_ERASE 擦整槽（~1s）；SMP_INFO 只读。offset 必须 ≥ 512 且 256 对齐，WRITE 每块 ≤ 256 字节。 */
#define EDP_SMP_SLOTS 4u                  /* 上游 eng_sample.c:43 SMP_USER_SLOTS（USR1..4；协议原文 0..2 是 USR4 之前的陈旧值） */
#define EDP_SMP_SLOTS_MAX 16u             /* INFO 解析上限：当前固件恒 4，留出扩展余量 */
#define EDP_SMP_HDR_LEN 480u              /* header（smp_user_hdr_t）字节数；SMP_END 的参数 = pack7(480) = 549 */
#define EDP_SMP_CHUNK_MAX 256u            /* SMP_WRITE 每块数据上限 */
#define EDP_SMP_DATA_OFF 512u             /* 数据区起点（header 480B + 32B padding） */
#define EDP_SMP_SLOT_SIZE 0x14000u        /* 每槽 80 KiB，也用于 off + len 的上界检查 */
#define EDP_SMP_DATA_MAX (EDP_SMP_SLOT_SIZE - EDP_SMP_DATA_OFF)
#define EDP_SMP_NAME_MAX 8u               /* INFO 的名字：设备发 ed_str(nm, 8) */
#define EDP_SMP_ZONES_MAX 16u             /* header 的 nz 上限（smp_user_hdr_t：1..16） */
typedef struct {                          /* SMP_INFO 的每槽项 */
    uint8_t zones;                        /* 0 = 空槽；1..16 */
    char name[EDP_SMP_NAME_MAX + 1];      /* 设备给的 8 字符名（0 结尾） */
    uint16_t data_kib;                    /* data_len / 1024 */
} edp_smp_slot_t;
typedef struct {
    uint8_t slots, slot_kib;              /* slots = 4、slot KiB = 80（当前固件） */
    edp_smp_slot_t slot[EDP_SMP_SLOTS_MAX];
} edp_smp_info_t;
typedef struct {                          /* BEGIN/END/ERASE：slot, rc；WRITE：slot, off 3×7, rc */
    uint8_t cmd, slot, rc;
    uint32_t off;                         /* 仅 WRITE */
    bool has_offset;
} edp_smp_reply_t;

/* ---- 5E-4 Task 18：FM6 155B voice（68..71；上游 editor_fm6.c）----
 * patch 以 128B packed 记录（DX7 32-voice bank 的记录布局，每个字节 7-bit ⇒ 不 pack7）在线上传。
 * target：0 = 轨的 live patch（index 0..2；鼓轨没有 patch）、1 = 银行槽（0..26，写 flash：走带中 rc 3）、
 * 2 = 工厂 patch（0..7，只读）。GET 回复：target, index, rc, [128B]（rc ≠ 0 只有前三项）；
 * PUT 回复：target, index, rc；ERASE 回复：index, rc；LIST 无参，回复 factory 数、bank 数，
 * 之后每槽 used +（used 时 ASCIZ ≤10 字符的名字）。 */
#define EDP_FM6_PACKED 128u               /* 上游 FM6_PACKED */
#define EDP_FM6_TRACKS 3u                 /* 上游 NPART（鼓轨在 NPART 之外，没有 live patch） */
#define EDP_FM6_BANK_SLOTS 27u            /* 上游 FM6_BANK_N（B1..B27） */
#define EDP_FM6_FACTORY_SLOTS 8u          /* 上游 FM6_NFACTORY（F1..F8） */
#define EDP_FM6_NAME_MAX 10u              /* 上游 ed_fm6_name 的 ed_str(s, 10) */
enum { EDP_FM6_TARGET_TRACK = 0, EDP_FM6_TARGET_BANK = 1, EDP_FM6_TARGET_FACTORY = 2 };
typedef struct {                          /* 68 回复 */
    uint8_t target, index, rc;
    bool has_patch;                       /* rc == 0 且负载齐全 */
    uint8_t patch[EDP_FM6_PACKED];        /* as sent (7-bit packed record) */
} edp_fm6_get_t;
typedef struct { uint8_t target, index, rc; } edp_fm6_put_reply_t;   /* 69 */
typedef struct { uint8_t index, rc; } edp_fm6_erase_reply_t;         /* 71 */
typedef struct { uint8_t used; char name[EDP_FM6_NAME_MAX + 1]; } edp_fm6_slot_t;
typedef struct {                          /* 70 回复：工厂槽在前，银行槽在后（共 35 项） */
    uint8_t factory, bank;                /* 8 / 27 */
    edp_fm6_slot_t slot[EDP_FM6_FACTORY_SLOTS + EDP_FM6_BANK_SLOTS];
} edp_fm6_list_t;

/* ---- 5E-3 Task 13：DSYN 鼓合成（72..76；上游 editor_dsyn.c / drum_synth.c dsnd_t）----
 * 一个 lane 的声音 = 22 字节（与 dsnd_t 逐字节一致）；kit = name 8 + crush + src + 16 × 22B。
 * GET 的 which：工厂 kit 0..31 或 64 + k（SYN k+1）。GET 回复：which, rc, name（ASCIZ ≤8）,
 * pack7(crush, src, 16 × 22B) —— 完整回复 416 参数。rc 1 = 没有这个 kit（只有 which, rc）。 */
#define EDP_DSYN_USER 64u                 /* 用户 kit 的 which 基址 */
#define EDP_DSYN_KITS 4u                  /* SYN1..4 */
#define EDP_DSYN_LANES 16u
#define EDP_DSYN_SOUND_LEN 22u
#define EDP_DSYN_NAME_MAX 8u
#define EDP_DSYN_FACTORY_KITS 32u         /* 工厂 kit 数（DS_NKITS） */
#define EDP_DSYN_PACK_LEN (2u + EDP_DSYN_LANES * EDP_DSYN_SOUND_LEN) /* crush + src + sounds = 354 */
#define EDP_DSYN_HEAD_LEN 10u             /* PUT part 16：name 8 + crush + src */
#define EDP_DSYN_PART_HEAD EDP_DSYN_LANES /* 16 */
#define EDP_DSYN_PART_FACTORY (EDP_DSYN_LANES + 1u) /* 17：整 kit 来自一个工厂 kit（1 字节） */
typedef struct {                          /* 73 DSYN_GET 回复 */
    uint8_t which, rc;
    char name[EDP_DSYN_NAME_MAX + 1];
    uint8_t crush, src;
    uint8_t sound[EDP_DSYN_LANES][EDP_DSYN_SOUND_LEN];
} edp_dsyn_get_t;
typedef struct {                          /* 72 DSYN_LIST 回复 */
    uint8_t factory, user, stored;        /* stored：0 = 有未落盘的编辑 */
    char factory_name[EDP_DSYN_FACTORY_KITS][EDP_DSYN_NAME_MAX + 1];
    char user_name[EDP_DSYN_KITS][EDP_DSYN_NAME_MAX + 1];
    uint8_t user_src[EDP_DSYN_KITS];      /* 该用户 kit 起始的工厂 kit */
} edp_dsyn_list_t;
typedef struct { uint8_t kit, part, rc; } edp_dsyn_put_reply_t;   /* 74 */
typedef struct { uint8_t kit, lane, rc; } edp_dsyn_play_reply_t;  /* 76 */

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

/* 5D-0 回复解析器：纪律同上。GET / SET 两条命令的回复形状不同，按 reply->cmd 分派并回填各结构的 cmd；
 * 下标 / 轨号 / rc / cond 一律照线上原值（设备侧已钳位），不在此钳位 */
bool edp_step_parse(const edp_frame_t *reply, edp_step_t *out);            /* 6 / 7 / 30：回复恒带 v5 的 lvl, hi, rat（v4 及更早固件无这些命令） */
bool edp_drum_step_parse(const edp_frame_t *reply, edp_drum_step_t *out);  /* 33 */
uint8_t edp_drum_lvl(const edp_drum_step_t *step, uint8_t lane);           /* 0..3 */
uint8_t edp_drum_rat(const edp_drum_step_t *step, uint8_t lane);
bool edp_lock_parse(const edp_frame_t *reply, edp_lock_t *out);            /* 37：整张锁表（不是单步）/ 38 */
bool edp_micro_parse(const edp_frame_t *reply, edp_micro_t *out);          /* 39：64 字节 / 40：单步钳位回显 */
bool edp_fill_parse(const edp_frame_t *reply, edp_fill_t *out);            /* 41：pack7 19 字节 → 16 / 42 */
uint8_t edp_fill_cond(const edp_fill_t *fill, uint8_t step);               /* FILL_GET 结果 → 第 step 步的条件（0..3 原值） */
bool edp_bk_parse(const edp_frame_t *reply, edp_bk_t *out);                /* 34 / 35 / 36 */
bool edp_bk_song_decode(const uint8_t *data, size_t len, edp_bk_song_t *out);   /* 设置对象的 48..83 → 歌曲顺序；len < 84 ⇒ false */
void edp_bk_song_encode(uint8_t out[EDP_BK_SONG_SIZE], const edp_bk_song_t *song);   /* 写 36 字节（2 个保留字节写 0） */

/* 5D-0 请求参数（交给 edp_frame_build）：设备会钳位 / 掩码的量按上游 ed_step_in / lock_set / MICRO_SET / FILL_SET 的
 * 写法先掩好；回显值以回复为准。读请求的参数只有 idx / track，调用方直接给 edp_frame_build */
size_t edp_step_args(const edp_step_t *step, bool with_ext, uint8_t out[12]);
        /* STEP_SET：idx, n, note0..3, time, flags, vel[, lvl, hi, rat]（TRACK_STEP 的 track 由调用方写在前面）；
         * with_ext = false 不带 v5 三字节 ⇒ 设备把该步 lvl/rat 清 0。返回字节数 */
void edp_drum_step_args(const edp_drum_step_t *step, uint8_t out[14]);    /* 33 写：idx, on 3, lvl 5, rat 5（整步替换） */
size_t edp_lock_args(uint8_t track, uint8_t step, uint8_t param, bool has_value, int16_t value, uint8_t out[5]);
        /* 38：has_value = false 即删锁（3 字节），否则 v14（5 字节） */
void edp_micro_args(uint8_t track, uint8_t step, int8_t nudge, uint8_t out[3]);   /* 40：nudge 钳到 −32..31 后 + 64 */
void edp_fill_args(uint8_t track, uint8_t step, uint8_t cond, uint8_t out[3]);     /* 42：cond % 3（3 = NORM） */
void edp_bk_get_args(uint8_t id, uint32_t off, uint16_t count, uint8_t out[8]);    /* 35：id, off u35, count 2×7 */
void edp_bk_put_begin_args(uint8_t id, uint32_t len, uint32_t crc, uint8_t out[12]);   /* 36 op 0：id, len u35, crc u35 */
size_t edp_bk_put_data_args(uint8_t id, uint32_t off, const uint8_t *data, size_t n, uint8_t *out, size_t cap);
        /* 36 op 1：id, off u35, pack7(data)；n > 256、data/out 为空或容量不足 ⇒ 0 */
void edp_bk_put_end_args(uint8_t op, uint8_t id, uint8_t out[2]);           /* 36 op 2 commit / 3 abort */

/* 5E-2 Task 9 请求参数（交给 edp_frame_build）与回复解析 */
void edp_smp_slot_args(uint8_t slot, uint8_t out[1]);                       /* 11 / 14：slot（仅低 7 位；调用方先验 0..3） */
size_t edp_smp_write_args(uint8_t slot, uint32_t off, const uint8_t *data, size_t n, uint8_t *out, size_t cap);
        /* 12：slot, off 3×7 LSB first, pack7(data)；slot ≥ 4、off < 512 或非 256 对齐、n 0 或 > 256、
         * off + n > 0x14000、空指针、容量不足 ⇒ 0 */
size_t edp_smp_end_args(uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN], uint8_t *out, size_t cap);
        /* 13：slot, pack7(hdr)；容量须 ≥ 550（1 + 549）；slot ≥ 4 / 空指针 / 容量不足 ⇒ 0 */
bool edp_smp_reply_parse(const edp_frame_t *reply, edp_smp_reply_t *out);  /* 11..14；cmd 不符 / argc 不足 ⇒ false */
bool edp_smp_info_parse(const edp_frame_t *reply, edp_smp_info_t *out);    /* 15；逐槽 zones / name(ASCIZ) / data KiB */

/* 5E-4 Task 18 请求参数与回复解析（交给 edp_frame_build / 会话层） */
void edp_fm6_target_args(uint8_t target, uint8_t index, uint8_t out[2]);    /* 68：target, index */
size_t edp_fm6_put_args(uint8_t target, uint8_t index, const uint8_t packed[EDP_FM6_PACKED],
                        uint8_t *out, size_t cap);
        /* 69：target, index, 128B packed（原样、不 pack7）。target/index 越界、任一字节 >0x7F、
         * 空指针或容量不足 ⇒ 0 */
void edp_fm6_erase_args(uint8_t index, uint8_t out[1]);                     /* 71 */
bool edp_fm6_get_parse(const edp_frame_t *reply, edp_fm6_get_t *out);       /* 68；rc ≠ 0 时 has_patch = false */
bool edp_fm6_put_reply_parse(const edp_frame_t *reply, edp_fm6_put_reply_t *out);   /* 69 */
bool edp_fm6_erase_reply_parse(const edp_frame_t *reply, edp_fm6_erase_reply_t *out); /* 71 */
bool edp_fm6_list_parse(const edp_frame_t *reply, edp_fm6_list_t *out);     /* 70；名称逐项 ASCIZ（≤10） */
/* target/index 的合法组合（0：轨 0..2 / 1：银行 0..26 / 2：工厂 0..7） */
bool edp_fm6_target_valid(uint8_t target, uint8_t index);

/* 5E-3 Task 13 请求参数与回复解析（交给 edp_frame_build / 会话层） */void edp_dsyn_which_args(uint8_t which, uint8_t out[1]);                  /* 73：which（调用方先验范围） */
size_t edp_dsyn_put_args(uint8_t kit, uint8_t part, const uint8_t *data, size_t n, uint8_t *out, size_t cap);
        /* 74：k, part, pack7(data)。part 0..15 ⇒ n == 22；16 ⇒ n == 10；17 ⇒ n == 1；
         * kit ≥ 4、part > 17、长度不符、空指针或容量不足 ⇒ 0 */
void edp_dsyn_play_args(uint8_t kit, uint8_t lane, uint8_t velocity, uint8_t out[3]);  /* 76 */
bool edp_dsyn_get_parse(const edp_frame_t *reply, edp_dsyn_get_t *out);   /* 73；rc 1 = 无此 kit（无后续负载） */
bool edp_dsyn_list_parse(const edp_frame_t *reply, edp_dsyn_list_t *out); /* 72；名称逐项 ASCIZ（≤8） */
bool edp_dsyn_put_reply_parse(const edp_frame_t *reply, edp_dsyn_put_reply_t *out);   /* 74：k, part, rc */
bool edp_dsyn_store_parse(const edp_frame_t *reply, uint8_t *rc);         /* 75：rc（0 ok / 3 播放中 / 4 flash） */
bool edp_dsyn_play_reply_parse(const edp_frame_t *reply, edp_dsyn_play_reply_t *out); /* 76：k, lane, rc */

#ifdef __cplusplus
}
#endif

#endif /* EDITOR_PROTO_H */
