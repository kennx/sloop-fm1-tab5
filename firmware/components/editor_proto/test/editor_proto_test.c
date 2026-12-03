/* editor_proto host 单测（scripts/editor-proto-test.sh）：SLOOP 编辑器协议帧编解码。
 * 黄金向量取自上游 firmware/src/editor.c：ed_begin/ed_b/ed_v（帧与 v14）、ED_INFO/ED_WATCH/ED_PING
 * 分支（INFO 回复布局、帧样例）、ed_pack7/ed_unpack7/ed_bk_u32（pack7 与 u35）。 */
#include <stdio.h>
#include <string.h>

#include "editor_proto.h"

static int g_total, g_failed, g_case_failed;

#define ASSERT(expr)                                     \
    do {                                                 \
        if (!(expr)) {                                   \
            g_case_failed = 1;                           \
            printf("  %s:%d: %s\n", __func__, __LINE__, #expr); \
        }                                                \
    } while (0)

static void run(const char *name, void (*fn)(void))
{
    g_case_failed = 0;
    fn();
    g_total++;
    if (g_case_failed) {
        g_failed++;
        printf("FAIL %s\n", name);
    } else {
        printf("PASS %s\n", name);
    }
}

static void test_v14(void)
{ /* edp_v14_enc / edp_v14_dec */
    uint8_t b[2];
    edp_v14_enc(0, b);      ASSERT(b[0] == 0x00 && b[1] == 0x40);
    edp_v14_enc(100, b);    ASSERT(b[0] == 0x64 && b[1] == 0x40);
    edp_v14_enc(-8192, b);  ASSERT(b[0] == 0x00 && b[1] == 0x00);
    edp_v14_enc(8191, b);   ASSERT(b[0] == 0x7F && b[1] == 0x7F);
    edp_v14_enc(9000, b);   ASSERT(edp_v14_dec(b[0], b[1]) == 8191);
    edp_v14_enc(-9000, b);  ASSERT(edp_v14_dec(b[0], b[1]) == -8192);
}

static void test_frame_build(void)
{ /* 黄金帧，取自 editor.c ed_begin/ed_b/ed_v */
    uint8_t out[16];
    size_t n = edp_frame_build(EDP_CMD_PING, NULL, 0, out, sizeof out);
    static const uint8_t ping[] = {0xF0,0x7D,0x46,0x4C,0x19,0xF7};
    ASSERT(n == 6 && memcmp(out, ping, 6) == 0);
    uint8_t w = 3; n = edp_frame_build(EDP_CMD_WATCH, &w, 1, out, sizeof out);
    ASSERT(n == 7 && out[4] == 0x16 && out[5] == 0x03 && out[6] == 0xF7);
    uint8_t set_args[4] = {0, 1, 0x64, 0x40};   /* SET scope0 id1 value=100 → v14 = 64 40 */
    n = edp_frame_build(EDP_CMD_SET, set_args, 4, out, sizeof out);
    static const uint8_t set[] = {0xF0,0x7D,0x46,0x4C,0x03,0x00,0x01,0x64,0x40,0xF7};
    ASSERT(n == 10 && memcmp(out, set, 10) == 0);
    ASSERT(edp_frame_build(0x80, NULL, 0, out, sizeof out) == 0);       /* cmd > 0x7F 同样放不进帧 */
    uint8_t bad = 0x80; ASSERT(edp_frame_build(2, &bad, 1, out, sizeof out) == 0);
    ASSERT(edp_frame_build(EDP_CMD_PING, NULL, 0, out, 5) == 0);      /* 容量不足 */
}

static void test_frame_parse(void)
{
    edp_frame_t f; static const uint8_t ping[] = {0xF0,0x7D,0x46,0x4C,0x19,0xF7};
    ASSERT(edp_frame_parse(ping, 6, &f) && f.cmd == 25 && f.argc == 0);
    ASSERT(!edp_frame_parse(ping, 5, &f));                          /* 太短 */
    uint8_t m[6] = {0xF0,0x7D,0x46,0x4D,0x19,0xF7}; ASSERT(!edp_frame_parse(m, 6, &f));  /* 头错 */
    m[3] = 0x4C; m[5] = 0x00;     ASSERT(!edp_frame_parse(m, 6, &f));  /* 无 EOX */
    static const uint8_t bad8[] = {0xF0,0x7D,0x46,0x4C,0x02,0x00,0x81,0x40,0xF7};
    ASSERT(edp_frame_parse(bad8, sizeof bad8, &f) == false);           /* 内部字节 ≥ 0x80 */
    static const uint8_t get[] = {0xF0,0x7D,0x46,0x4C,0x02,0x00,0x01,0x64,0x40,0xF7};
    ASSERT(edp_frame_parse(get, sizeof get, &f) && f.cmd == 2 && f.argc == 4 && f.args[3] == 0x40);
    static uint8_t huge[6 + EDP_ARGS_MAX + 1] = {0xF0,0x7D,0x46,0x4C,0x02};   /* 参数数超限 */
    huge[sizeof huge - 1] = 0xF7;
    ASSERT(edp_frame_parse(huge, sizeof huge, &f) == false);
    ASSERT(edp_frame_parse(get, sizeof get, NULL) == false);                   /* 出参为空 */
    ASSERT(edp_frame_parse(NULL, sizeof get, &f) == false);                    /* 入参为空 */
}

static void test_push(void)
{
    ASSERT(edp_cmd_is_push(23) && edp_cmd_is_push(24) && edp_cmd_is_push(26) && edp_cmd_is_push(32));
    ASSERT(!edp_cmd_is_push(1) && !edp_cmd_is_push(25) && !edp_cmd_is_push(77));
}

static void test_info(void)
{ /* 回复布局 = editor.c case ED_INFO */
    uint8_t r[300]; size_t n = 0;
    r[n++] = 0xF0; r[n++] = 0x7D; r[n++] = 0x46; r[n++] = 0x4C; r[n++] = 1;
    const char *ver = "FELUCCA SLOOP 2.8.5";
    memcpy(r + n, ver, 20); n += 20;                       /* 含结尾 0 */
    r[n++] = 12; r[n++] = 71; r[n++] = 50; r[n++] = 64; r[n++] = 63;  /* NENGINES P_COUNT G_COUNT NSTEP P_E0 */
    for (int i = 0; i < 12; i++) { memcpy(r + n, "ANALOG", 7); n += 7; }
    r[n++] = 4; r[n++] = 12; r[n++] = 0xF7;                /* NTRK, 协议版本 */
    edp_frame_t f; edp_info_t info;
    ASSERT(edp_frame_parse(r, n, &f) && edp_info_parse(&f, &info));
    ASSERT(strcmp(info.version, ver) == 0 && info.nengines == 12 && info.p_count == 71 &&
           info.g_count == 50 && info.nstep == 64 && info.pe0 == 63 && info.ntrk == 4 && info.proto == 12);
    ASSERT(strcmp(info.engines[0], "ANALOG") == 0 && strcmp(info.engines[11], "ANALOG") == 0);
    f.argc = 8; ASSERT(!edp_info_parse(&f, &info));        /* 截断的回复 ⇒ false */
    edp_frame_parse(r, n, &f); f.cmd = EDP_CMD_PING;       /* 完整回复、argc 复原：只因命令号拒绝 */
    ASSERT(!edp_info_parse(&f, &info));
    edp_frame_parse(r, n, &f); f.argc = 19; ASSERT(!edp_info_parse(&f, &info));   /* 版本串缺结尾 0 ⇒ false */
    uint8_t r17[160]; size_t m = 0;                 /* 17 个引擎的完整回复 */
    r17[m++] = 0xF0; r17[m++] = 0x7D; r17[m++] = 0x46; r17[m++] = 0x4C; r17[m++] = 1;
    memcpy(r17 + m, ver, 20); m += 20;
    r17[m++] = 17; r17[m++] = 71; r17[m++] = 50; r17[m++] = 64; r17[m++] = 63;
    for (int i = 0; i < 17; i++) { memcpy(r17 + m, "ANALOG", 7); m += 7; }
    r17[m++] = 4; r17[m++] = 12; r17[m++] = 0xF7;
    ASSERT(edp_frame_parse(r17, m, &f) && !edp_info_parse(&f, &info));   /* 引擎数 17 > EDP_NENGINES_MAX ⇒ false */
}

static void test_pack7_u35(void)
{ /* 语义 = editor.c ed_pack7 / ed_unpack7 / ed_bk_u32 */
    uint8_t in[9] = {0x00,0x7F,0x80,0xFF,0x01,0x81,0x02,0x03,0x04}, out[16], back[16];
    static const uint8_t want[] = {0x2C,0x00,0x7F,0x00,0x7F,0x01,0x01,0x02, 0x00,0x03,0x04};
    size_t n = edp_pack7_pack(in, 9, out, sizeof out);
    ASSERT(n == 11 && memcmp(out, want, 11) == 0);        /* 首组高位字节 = bit2|bit3|bit5 = 0x2C */
    ASSERT(edp_pack7_unpack(out, n, back, sizeof back) == 9 && memcmp(back, in, 9) == 0);
    ASSERT(edp_pack7_unpack(out, n, back, 8) == 0);   /* 容量不足：不截断，返回 0 */
    ASSERT(edp_pack7_pack(in, 9, out, 10) == 0);          /* 需要 11 字节 */
    uint8_t u[5]; edp_u35_enc(0, u);        ASSERT(u[0]==0 && u[1]==0 && u[4]==0);
    edp_u35_enc(0xFFFFFFFFu, u);            ASSERT(u[0]==0x7F && u[4]==0x0F);
    edp_u35_enc(256, u);                    ASSERT(u[0]==0 && u[1]==2 && u[2]==0 && edp_u35_dec(u) == 256);
    edp_u35_enc(0xFFFFFFFFu, u);            ASSERT(edp_u35_dec(u) == 0xFFFFFFFFu);
}

/* ---- 5C-2 Task 1：DUMP / TRACK_DUMP / TRACK_MIX / DESC / LIVE / push 解析。帧按上游布局手工构造
 * （editor.c:728-752、984-1014，editor_live.c:150-189，params.c 的真实描述符行），经 edp_frame_build →
 * edp_frame_parse；仓库证据里没有这几条命令的原始抓包。 */

static uint8_t g_raw[6 + EDP_ARGS_MAX];
static edp_frame_t g_f;

static edp_frame_t *mk_frame(uint8_t cmd, const uint8_t *args, size_t n)
{
    size_t len = edp_frame_build(cmd, args, n, g_raw, sizeof g_raw);
    ASSERT(len != 0 && edp_frame_parse(g_raw, len, &g_f));
    return &g_f;
}

static void test_dump(void)
{ /* engine, preset, P_COUNT×v14（选中轨）, G_COUNT×v14；维数 = 真机 INFO 读数 71/50 */
    uint8_t a[2 + 2 * 71 + 2 * 50 + 2] = {0};      /* 末尾 2 字节多余：上游只在尾部追加字节 */
    size_t n = 0, i;
    edp_dump_t d, keep;
    a[n++] = 12; a[n++] = 7;                       /* 鼓轨选中：engine = NENGINES */
    edp_v14_enc(-8192, a + n); n += 2;             /* p[0] 下边界 */
    for (i = 1; i < 70; i++) { edp_v14_enc((int16_t)(i * 7 - 100), a + n); n += 2; }
    edp_v14_enc(8191, a + n); n += 2;              /* p[70] 上边界 */
    for (i = 0; i < 50; i++) { edp_v14_enc((int16_t)(i * 3 - 50), a + n); n += 2; }
    edp_frame_t *f = mk_frame(EDP_CMD_DUMP, a, sizeof a);   /* argc 246 = 244 + 2 字节多余 */
    ASSERT(edp_dump_parse(f, 71, 50, &d));
    ASSERT(d.engine == 12 && d.preset == 7 && d.p_count == 71 && d.g_count == 50);
    ASSERT(d.p[0] == -8192 && d.p[1] == -93 && d.p[70] == 8191 && d.g[0] == -50 && d.g[49] == 97);
    f->argc = 244; ASSERT(edp_dump_parse(f, 71, 50, &d));                     /* 恰好：无多余字节 */
    f->argc = 243; ASSERT(!edp_dump_parse(f, 71, 50, &d));                    /* 截断 */
    f->argc = 244; f->cmd = EDP_CMD_TRACK_DUMP; ASSERT(!edp_dump_parse(f, 71, 50, &d));  /* 错 cmd */
    f->cmd = EDP_CMD_DUMP; ASSERT(!edp_dump_parse(f, 128, 50, &d));           /* P_COUNT 放不进 INFO 的 7 位字节 */
    ASSERT(!edp_dump_parse(f, 71, 128, &d));
    keep = d; f->argc = 100;
    ASSERT(!edp_dump_parse(f, 71, 50, &d) && memcmp(&d, &keep, sizeof d) == 0);   /* 失败：输出不动 */
    ASSERT(!edp_dump_parse(NULL, 71, 50, &d) && !edp_dump_parse(f, 71, 50, NULL));
}

static void test_track_dump(void)
{ /* track, engine, preset, P_COUNT×v14（无全局） */
    uint8_t a[3 + 2 * 71 + 1] = {0};
    size_t n = 0, i;
    edp_track_dump_t td;
    a[n++] = 2; a[n++] = 9; a[n++] = 31;          /* 轨 2，FM6，预置 31 */
    for (i = 0; i < 71; i++) { edp_v14_enc(i == 63 ? 5 : (int16_t)((int)i - 35), a + n); n += 2; }   /* p[63] = P_E0 */
    edp_frame_t *f = mk_frame(EDP_CMD_TRACK_DUMP, a, sizeof a);   /* argc 146 = 145 + 1 字节多余 */
    ASSERT(edp_track_dump_parse(f, 71, &td));
    ASSERT(td.track == 2 && td.engine == 9 && td.preset == 31 && td.p_count == 71);
    ASSERT(td.p[0] == -35 && td.p[63] == 5 && td.p[70] == 35);
    f->argc = 145; ASSERT(edp_track_dump_parse(f, 71, &td));
    f->argc = 144; ASSERT(!edp_track_dump_parse(f, 71, &td));
    f->argc = 145; f->cmd = EDP_CMD_DUMP; ASSERT(!edp_track_dump_parse(f, 71, &td));
    f->cmd = EDP_CMD_TRACK_DUMP; ASSERT(!edp_track_dump_parse(f, 128, &td));
}

static void test_track_mix(void)
{ /* track, level v14, mute；无 pan / solo */
    uint8_t a[5] = {3, 0, 0, 1, 9};                /* 鼓轨：level = G_DRLVL，mute 1，多余 1 字节 */
    edp_track_mix_t tm;
    edp_v14_enc(127, a + 1);
    edp_frame_t *f = mk_frame(EDP_CMD_TRACK_MIX, a, 5);
    ASSERT(edp_track_mix_parse(f, &tm) && tm.track == 3 && tm.level == 127 && tm.mute == 1);
    a[0] = 1; edp_v14_enc(0, a + 1); a[3] = 0;
    f = mk_frame(EDP_CMD_TRACK_MIX, a, 5);
    ASSERT(edp_track_mix_parse(f, &tm) && tm.track == 1 && tm.level == 0 && tm.mute == 0);
    f->argc = 3; ASSERT(!edp_track_mix_parse(f, &tm));           /* 截断 */
    f->argc = 4; f->cmd = EDP_CMD_TRACK_CHANGED; ASSERT(!edp_track_mix_parse(f, &tm));
}

static size_t put_str(uint8_t *a, size_t n, const char *s)
{
    memcpy(a + n, s, strlen(s) + 1);
    return n + strlen(s) + 1;
}

static void test_desc_unit(void)
{ /* unit 不保证为空（通用字符串，≤8 字符 + 0）：静态表 TP/GP 为空，引擎描述符可以带 */
    uint8_t a[6 + 7 + 9 + 1] = {0};
    size_t n = 0;
    edp_desc_t dd;
    edp_frame_t *f;
    /* eng_noise.c NOISE_CLK = {"CLK", F_INT, 0, 127, 0, 0, "st"} */
    a[n++] = 0; a[n++] = 7; a[n++] = 0;
    edp_v14_enc(0, a + n); n += 2; edp_v14_enc(127, a + n); n += 2; edp_v14_enc(0, a + n); n += 2;
    n = put_str(a, n, "CLK"); n = put_str(a, n, "st");
    f = mk_frame(EDP_CMD_DESC, a, n);
    memset(&dd, 0xAA, sizeof dd);
    ASSERT(edp_desc_parse(f, &dd) && dd.id == 7 && dd.fmt == 0);
    ASSERT(strcmp(dd.label, "CLK") == 0 && strcmp(dd.unit, "st") == 0 && dd.n_names == 0);
    /* params.c INSERT CRUSH：PU("RATE", F_INT, 96, N_IRATE, "Hz") */
    n = 0; a[n++] = 0; a[n++] = 7; a[n++] = 0;
    edp_v14_enc(0, a + n); n += 2; edp_v14_enc(127, a + n); n += 2; edp_v14_enc(96, a + n); n += 2;
    n = put_str(a, n, "RATE"); n = put_str(a, n, "Hz");
    f = mk_frame(EDP_CMD_DESC, a, n);
    ASSERT(edp_desc_parse(f, &dd) && dd.def == 96 && strcmp(dd.label, "RATE") == 0 && strcmp(dd.unit, "Hz") == 0);
    ASSERT(dd.unit[2] == '\0');
    f->argc = n - 1; ASSERT(!edp_desc_parse(f, &dd));         /* unit 的结尾 0 缺 ⇒ 截断 */
}

static void test_desc(void)
{ /* scope, id, fmt, min v14, max v14, def v14, label, unit[, 枚举名]；raw ASCII，无 pack7 */
    uint8_t a[6 + 7 + 9 + 1 + EDP_ENUM_NAMES_MAX * 9] = {0};
    size_t n = 0;
    edp_desc_t dd;
    /* params.c [P_LEVEL] = PD("LVL", F_DB, 0, 127, 104)：非枚举，这条的 unit 为空 */
    a[n++] = 0; a[n++] = 0; a[n++] = 6;
    edp_v14_enc(0, a + n); n += 2; edp_v14_enc(127, a + n); n += 2; edp_v14_enc(104, a + n); n += 2;
    n = put_str(a, n, "LVL"); n = put_str(a, n, "");
    edp_frame_t *f = mk_frame(EDP_CMD_DESC, a, n);           /* n = 14：9 + "LVL\0" + "\0" */
    ASSERT(edp_desc_parse(f, &dd));
    ASSERT(dd.scope == 0 && dd.id == 0 && dd.fmt == 6 && dd.min == 0 && dd.max == 127 && dd.def == 104);
    ASSERT(strcmp(dd.label, "LVL") == 0 && dd.unit[0] == '\0' && dd.n_names == 0);
    f->argc = 13; ASSERT(!edp_desc_parse(f, &dd));            /* unit 的 0 都缺 ⇒ 截断 */
    f->argc = 14; f->cmd = EDP_CMD_GET; ASSERT(!edp_desc_parse(f, &dd));
    /* [P_PAN] = PD("PAN", F_BIPCT, -64, 63, 0)：有符号 min */
    n = 0; a[n++] = 0; a[n++] = 39; a[n++] = 2;
    edp_v14_enc(-64, a + n); n += 2; edp_v14_enc(63, a + n); n += 2; edp_v14_enc(0, a + n); n += 2;
    n = put_str(a, n, "PAN"); n = put_str(a, n, ""); a[n++] = 77;   /* 非枚举：多余字节忽略 */
    f = mk_frame(EDP_CMD_DESC, a, n);
    ASSERT(edp_desc_parse(f, &dd) && dd.id == 39 && dd.min == -64 && dd.max == 63 && dd.def == 0 &&
           dd.n_names == 0 && strcmp(dd.label, "PAN") == 0);
    /* [P_LWAVE] = PE("WAVE", N_LWAVE, 0)：枚举 0..4 ⇒ 5 个名字 */
    n = 0; a[n++] = 0; a[n++] = 10; a[n++] = 8;
    edp_v14_enc(0, a + n); n += 2; edp_v14_enc(4, a + n); n += 2; edp_v14_enc(0, a + n); n += 2;
    n = put_str(a, n, "WAVE"); n = put_str(a, n, "");
    n = put_str(a, n, "SIN"); n = put_str(a, n, "TRI"); n = put_str(a, n, "SAW");
    n = put_str(a, n, "SQR"); n = put_str(a, n, "S&H");
    f = mk_frame(EDP_CMD_DESC, a, n);
    ASSERT(edp_desc_parse(f, &dd) && dd.fmt == 8 && dd.n_names == 5 && dd.max == 4);
    ASSERT(strcmp(dd.names[0], "SIN") == 0 && strcmp(dd.names[4], "S&H") == 0 && strcmp(dd.label, "WAVE") == 0);
    f->argc = n - 1; ASSERT(!edp_desc_parse(f, &dd));         /* 最后一个名字缺结尾 0 */
    f->argc = n - 3; ASSERT(!edp_desc_parse(f, &dd));         /* 少一个名字 */
    /* 鼓轨 P_E0 = KIT：8 字符 label 不被截，min/max 只给 2 个名字 */
    n = 0; a[n++] = 0; a[n++] = 63; a[n++] = 8;
    edp_v14_enc(0, a + n); n += 2; edp_v14_enc(1, a + n); n += 2; edp_v14_enc(0, a + n); n += 2;
    n = put_str(a, n, "ACOUSTIC"); n = put_str(a, n, "");
    n = put_str(a, n, "USR3+4"); n = put_str(a, n, "SYN1");
    f = mk_frame(EDP_CMD_DESC, a, n);
    ASSERT(edp_desc_parse(f, &dd) && strcmp(dd.label, "ACOUSTIC") == 0 && dd.n_names == 2 &&
           strcmp(dd.names[0], "USR3+4") == 0 && strcmp(dd.names[1], "SYN1") == 0);
    /* 枚举名上限 64：max − min + 1 = 101 也要 64 个；少一个 ⇒ false */
    n = 0; a[n++] = 1; a[n++] = 20; a[n++] = 8;
    edp_v14_enc(0, a + n); n += 2; edp_v14_enc(100, a + n); n += 2; edp_v14_enc(3, a + n); n += 2;
    n = put_str(a, n, "ENG"); n = put_str(a, n, "");
    for (int i = 0; i < EDP_ENUM_NAMES_MAX; i++) { a[n++] = (uint8_t)('A' + i % 26); a[n++] = 0; }
    f = mk_frame(EDP_CMD_DESC, a, n);
    ASSERT(edp_desc_parse(f, &dd) && dd.n_names == EDP_ENUM_NAMES_MAX && dd.names[63][0] == 'L');
    f->argc = n - 2; ASSERT(!edp_desc_parse(f, &dd));
}

static void test_live(void)
{ /* op + 49 字节：editor_live.c:154-189 */
    uint8_t a[EDP_LIVE_ARGC + 1] = {0};
    edp_live_t lv, keep;
    a[0] = 0;
    a[1] = 0x55;                                    /* playing | song 模式 | fill 进行中 | SONG REC */
    a[2] = 0x0E;                                    /* undo | redo | free take */
    edp_v14_enc(120, a + 3);
    a[5] = 3; a[6] = 0; a[7] = 4; a[8] = 2;         /* 播放段 3，请求段无，链 4 项、第 2 项 */
    a[9] = 0x05; a[10] = 0x02; a[11] = 0x08;        /* mutes 轨 0/2，solo 轨 1，REC 轨 3 */
    a[12] = 1; a[13] = 5; a[14] = 37;               /* 选中轨 1，效果 5，CPU 37% */
    a[15] = 5; a[16] = 7; a[17] = 2; a[18] = 4; a[19] = 0x0F;   /* song 条目 5/7，小节 2/4，A-D 已存 */
    static const uint8_t trk[12] = {63, 16, 127, 0, 32, 48, 7, 64, 0, 40, 16, 90};
    memcpy(a + 20, trk, 12);
    a[32] = 101; a[33] = 3;                         /* master：页面电平 100 + 1；THROW rev+echo */
    a[34] = 0x00; a[35] = 0x7F; a[36] = 0x70; a[49] = 0x38;   /* 鼓 0：tune −8 decay −4；1：+7/+3；2：−8/+3；15：0/−1 */
    edp_frame_t *f = mk_frame(EDP_CMD_LIVE, a, sizeof a);  /* argc 51 = 50 + 1 字节多余 */
    ASSERT(edp_live_parse(f, &lv));
    ASSERT(lv.op == 0 && lv.flags == 0x55 && lv.flags2 == 0x0E && lv.bpm == 120);
    ASSERT(lv.section == 2 && lv.asked == -1 && lv.chain_n == 4 && lv.chain_i == 2);
    ASSERT(lv.mutes == 0x05 && lv.solos == 0x02 && lv.recs == 0x08 && lv.sel == 1 && lv.punch == 4 && lv.cpu == 37);
    ASSERT(lv.song_entry == 5 && lv.song_entries == 7 && lv.song_bar == 2 && lv.song_bars == 4 && lv.stored == 0x0F);
    ASSERT(lv.step[0] == 63 && lv.len[0] == 16 && lv.meter[0] == 127 && lv.meter[1] == 48 && lv.meter[2] == 0 &&
           lv.step[3] == 40 && lv.len[3] == 16 && lv.meter[3] == 90);
    ASSERT(lv.master == 101 && lv.throws == 3);
    ASSERT(lv.drum_tune[0] == -8 && lv.drum_decay[0] == -4 && lv.drum_tune[1] == 7 && lv.drum_decay[1] == 3);
    ASSERT(lv.drum_tune[2] == -8 && lv.drum_decay[2] == 3);             /* 四个角值都覆盖 */
    ASSERT(lv.drum_tune[15] == 0 && lv.drum_decay[15] == -1);           /* 0x38：tune +8 → 0，decay 3 − 4 → −1 */
    keep = lv;
    f->argc = EDP_LIVE_ARGC; ASSERT(edp_live_parse(f, &lv));
    f->argc = EDP_LIVE_ARGC - 1; ASSERT(!edp_live_parse(f, &lv));      /* 早期 2.7 测试版的 32 字节 */
    ASSERT(memcmp(&lv, &keep, sizeof lv) == 0);
    f->argc = EDP_LIVE_ARGC; f->cmd = EDP_CMD_PING; ASSERT(!edp_live_parse(f, &lv));
    a[0] = 7; f = mk_frame(EDP_CMD_LIVE, a, EDP_LIVE_ARGC);
    ASSERT(edp_live_parse(f, &lv) && lv.op == 7);                      /* op 原样回显 */
}

static void test_push_args(void)
{ /* editor.c:311-368：CHANGED/TRACK_CHANGED scope|track,id,v14；RELOAD engine,preset,sel；STEP_CHANGED index,sel */
    edp_push_t p;
    uint8_t ch[4] = {1, 20, 0x64, 0x40};
    edp_frame_t *f = mk_frame(EDP_CMD_CHANGED, ch, 4);
    ASSERT(edp_push_parse(f, &p) && p.cmd == EDP_CMD_CHANGED && p.a0 == 1 && p.a1 == 20 && p.value == 100 &&
           !p.has_track && p.track == 0);
    uint8_t tc[5] = {3, 39, 0, 0, 9};              /* 多余字节容忍 */
    edp_v14_enc(-64, tc + 2);
    f = mk_frame(EDP_CMD_TRACK_CHANGED, tc, 5);
    ASSERT(edp_push_parse(f, &p) && p.cmd == EDP_CMD_TRACK_CHANGED && p.a0 == 3 && p.a1 == 39 && p.value == -64);
    uint8_t rl[3] = {12, 7, 3};
    f = mk_frame(EDP_CMD_RELOAD, rl, 3);
    ASSERT(edp_push_parse(f, &p) && p.cmd == EDP_CMD_RELOAD && p.a0 == 12 && p.a1 == 7 && p.value == 0 &&
           p.has_track && p.track == 3);
    f->argc = 2; ASSERT(edp_push_parse(f, &p) && !p.has_track && p.track == 0);   /* v2 固件：无选中轨字节 */
    f->argc = 1; ASSERT(!edp_push_parse(f, &p));
    uint8_t sc[2] = {17, 0};
    f = mk_frame(EDP_CMD_STEP_CHANGED, sc, 2);
    ASSERT(edp_push_parse(f, &p) && p.cmd == EDP_CMD_STEP_CHANGED && p.a0 == 17 && p.a1 == 0 && p.has_track && p.track == 0);
    f->argc = 1; ASSERT(edp_push_parse(f, &p) && !p.has_track);
    f->argc = 0; ASSERT(!edp_push_parse(f, &p));
    f = mk_frame(EDP_CMD_CHANGED, ch, 3); ASSERT(!edp_push_parse(f, &p));    /* 缺 v14 高字节 */
    f = mk_frame(EDP_CMD_PING, ch, 4); ASSERT(!edp_push_parse(f, &p));       /* 非推送号 */
    ASSERT(!edp_push_parse(NULL, &p) && !edp_push_parse(f, NULL));
}

int main(void)
{
    run("v14", test_v14);
    run("frame_build", test_frame_build);
    run("frame_parse", test_frame_parse);
    run("push", test_push);
    run("info", test_info);
    run("pack7_u35", test_pack7_u35);
    run("dump", test_dump);
    run("track_dump", test_track_dump);
    run("track_mix", test_track_mix);
    run("desc", test_desc);
    run("desc_unit", test_desc_unit);
    run("live", test_live);
    run("push_args", test_push_args);

    printf("EDITOR PROTO TEST %s (%d/%d)\n", g_failed ? "FAILED" : "PASSED", g_total - g_failed, g_total);
    return g_failed ? 1 : 0;
}
