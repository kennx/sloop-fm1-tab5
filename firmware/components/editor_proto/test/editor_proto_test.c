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

/* EDP_ARGS_MAX = 600（DI-59）：416（DSYN_GET 回复）/ 549（SMP_END 的 480B 头 pack7）/ 600 接受，601 拒绝；
 * 390（旧上限 384 下的实际最大整帧）仍须通过。末尾字节落在 args[] 内，验证 argc/数组边界同步扩容。 */
static void test_frame_limits(void)
{
    static uint8_t args[EDP_ARGS_MAX + 1], raw[6 + EDP_ARGS_MAX + 1];
    edp_frame_t f;
    static const size_t accept[] = {390, 416, 549, 600};

    _Static_assert(EDP_ARGS_MAX == 600, "EDP_ARGS_MAX 应与上游 ed_out[600] 对齐");
    _Static_assert(sizeof f.args == EDP_ARGS_MAX, "args 维数须等于 EDP_ARGS_MAX");

    for (size_t i = 0; i < sizeof args; i++) {
        args[i] = (uint8_t)(i & 0x7Fu);
    }
    for (size_t i = 0; i < sizeof accept / sizeof accept[0]; i++) {
        size_t n = edp_frame_build(EDP_CMD_SET, args, accept[i], raw, sizeof raw);
        ASSERT(n == accept[i] + 6);
        ASSERT(edp_frame_parse(raw, n, &f) && f.cmd == EDP_CMD_SET && f.argc == accept[i]);
        ASSERT(f.args[accept[i] - 1] == args[accept[i] - 1]);
    }
    size_t n = edp_frame_build(EDP_CMD_SET, args, EDP_ARGS_MAX + 1, raw, sizeof raw);
    ASSERT(n == EDP_ARGS_MAX + 7 && !edp_frame_parse(raw, n, &f));   /* 601 参数 ⇒ 拒绝 */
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

/* ---- 5D-0 Task 1：步 / 锁 / 微调 / 填充 / 备份的解析与构造。帧按上游 editor.c 手工构造：ED_STEP_GET/ED_STEP_SET
 * （ed_step_out :219、ed_step_in :251）、ED_TRACK_STEP（:1015）、ED_DRUM_STEP（:1030）、ED_LOCK_GET/ED_LOCK_SET
 * （:1082-1131）、ED_MICRO_*（:1133-1154）、ED_FILL_*（:1157-1177）、ed_backup（:568-655）；歌曲顺序的 36 字节取
 * project.c persist_t 的 _Static_assert（arrangement 在偏移 48）。真机原始回复另见
 * docs/dev/verify/5-pd0-2026-12-04/task-0-measure.log。 */

static void test_step(void)
{ /* STEP_GET 回复 = idx, n, note0..3, time, flags, vel, lvl, hi, rat（12 字节：v5 三字节恒在）；作用于选中轨 */
    uint8_t a[12 + 1] = {0};
    edp_step_t s, keep;
    edp_frame_t *f;
    a[0] = 17; a[1] = 2; a[2] = 60; a[3] = 64;             /* 两个音：C4 / E4 */
    a[6] = EDP_ST_TIE; a[7] = 3; a[8] = 100;
    a[9] = 0x05; a[10] = 0x02; a[11] = 0x02;                /* hi = 2：只有 rat 借位（rat 位 7 在 hi 的位 1；lvl 位 7 在位 0） */
    f = mk_frame(EDP_CMD_STEP_GET, a, sizeof a);            /* argc 13 = 12 + 1 字节多余 */
    memset(&s, 0xAA, sizeof s);
    ASSERT(edp_step_parse(f, &s) && s.cmd == EDP_CMD_STEP_GET && s.idx == 17 && !s.has_track && s.track == 0);
    ASSERT(s.n == 2 && s.note[0] == 60 && s.note[1] == 64 && s.note[2] == 0 && s.note[3] == 0);
    ASSERT(s.time == EDP_ST_TIE && s.flags == 3 && s.vel == 100);
    ASSERT(s.lvl == 0x05 && s.rat == 0x82);
    f->argc = 12; ASSERT(edp_step_parse(f, &s));
    f->argc = 11; keep = s; ASSERT(!edp_step_parse(f, &s) && memcmp(&s, &keep, sizeof s) == 0);   /* 截断：输出不动 */
    f->argc = 12; f->cmd = EDP_CMD_DRUM_STEP; ASSERT(!edp_step_parse(f, &s));                      /* 错 cmd */
    f->cmd = EDP_CMD_STEP_SET; ASSERT(edp_step_parse(f, &s) && s.cmd == EDP_CMD_STEP_SET);        /* 写后读回同形 */
    ASSERT(!edp_step_parse(NULL, &s) && !edp_step_parse(f, NULL));
    /* 四音、力度 127、全部 HARD / x4 */
    static const uint8_t four[12] = {0, 4, 36, 48, 60, 127, EDP_ST_NOTE, EDP_SF_ACCENT, 127, 0x7F, 3, 0x7F};
    f = mk_frame(EDP_CMD_STEP_GET, four, sizeof four);
    ASSERT(edp_step_parse(f, &s) && s.idx == 0 && s.n == 4 && s.note[3] == 127 && s.time == EDP_ST_NOTE &&
           s.flags == EDP_SF_ACCENT && s.vel == 127 && s.lvl == 0xFF && s.rat == 0xFF);
    /* 反向不对称：hi = 1，只有 lvl 借位 */
    static const uint8_t lv7[12] = {2, 1, 60, 0, 0, 0, EDP_ST_NOTE, 0, 96, 0x7F, 1, 0x7F};
    f = mk_frame(EDP_CMD_STEP_GET, lv7, sizeof lv7);
    ASSERT(edp_step_parse(f, &s) && s.lvl == 0xFF && s.rat == 0x7F);
    /* 空步（REST）；原值不钳位：n / time / flags 越域照样照抄 */
    static const uint8_t rest[12] = {63, 0, 0, 0, 0, 0, EDP_ST_REST, 0, 0, 0, 0, 0};
    f = mk_frame(EDP_CMD_STEP_GET, rest, sizeof rest);
    ASSERT(edp_step_parse(f, &s) && s.idx == 63 && s.n == 0 && s.time == EDP_ST_REST && s.lvl == 0 && s.rat == 0);
    static const uint8_t odd[12] = {1, 7, 0, 0, 0, 0, 9, 0x7F, 0x7F, 0, 0, 0};   /* 帧内字节本就 ≤ 0x7F */
    f = mk_frame(EDP_CMD_STEP_GET, odd, sizeof odd);
    ASSERT(edp_step_parse(f, &s) && s.n == 7 && s.time == 9 && s.flags == 0x7F && s.vel == 127);
}

static void test_track_step(void)
{ /* TRACK_STEP 回复在 STEP 形状前多一个 track 回显 */
    uint8_t a[13 + 1] = {3, 17, 1, 60, 0, 0, 0, EDP_ST_NOTE, EDP_SF_SLIDE, 110, 0, 0, 0, 9};
    edp_step_t s;
    edp_frame_t *f = mk_frame(EDP_CMD_TRACK_STEP, a, sizeof a);
    ASSERT(edp_step_parse(f, &s) && s.cmd == EDP_CMD_TRACK_STEP && s.has_track && s.track == 3 && s.idx == 17);
    ASSERT(s.n == 1 && s.note[0] == 60 && s.time == EDP_ST_NOTE && s.flags == EDP_SF_SLIDE && s.vel == 110);
    f->argc = 13; ASSERT(edp_step_parse(f, &s));
    f->argc = 12; ASSERT(!edp_step_parse(f, &s));              /* 按 30 的 12 字节是截断 */
    f->cmd = EDP_CMD_STEP_GET; f->argc = 13;                   /* 同样的字节按 6 读：idx 3、无 track，尾字节多余 */
    ASSERT(edp_step_parse(f, &s) && !s.has_track && s.idx == 3 && s.n == 17);
    f->cmd = EDP_CMD_STEP_CHANGED; ASSERT(!edp_step_parse(f, &s));
}

static void test_step_args(void)
{ /* STEP_SET 请求 = idx, n, note0..3, time, flags, vel[, lvl, hi, rat]；上游 ed_step_in 的钳位先在构造侧做好 */
    edp_step_t s, back;
    uint8_t a[13], t[14], raw[6 + EDP_ARGS_MAX];   /* t：track 字节 + 12 字节步参数 */
    edp_frame_t fr;
    memset(&s, 0, sizeof s);
    s.idx = 5; s.n = 7; s.note[0] = 0xE0; s.note[1] = 64; s.time = 9; s.flags = 0xFF; s.vel = 0xFF;
    s.lvl = 0x85; s.rat = 0x02;                               /* 只有 lvl 借位 ⇒ hi = 1 */
    static const uint8_t want[12] = {5, 4, 0x60, 64, 0, 0, EDP_ST_REST, 3, 0x7F, 0x05, 0x01, 0x02};
    size_t n = edp_step_args(&s, true, a);
    ASSERT(n == 12 && memcmp(a, want, 12) == 0);
    n = edp_step_args(&s, false, a);                           /* 不带 v5 三字节：设备把该步 lvl/rat 清 0 */
    ASSERT(n == 9 && memcmp(a, want, 9) == 0);
    ASSERT(edp_step_args(NULL, true, a) == 0);
    /* 往返：构造 → 帧 → 解析 == 原值；TRACK_STEP 的 track 写在前面 */
    t[0] = 2; n = edp_step_args(&s, true, t + 1);
    ASSERT(edp_frame_build(EDP_CMD_TRACK_STEP, t, n + 1, raw, sizeof raw) != 0);
    ASSERT(edp_frame_parse(raw, 6 + n + 1, &fr) && edp_step_parse(&fr, &back));
    ASSERT(back.cmd == EDP_CMD_TRACK_STEP && back.has_track && back.track == 2 && back.idx == 5);
    ASSERT(back.n == 4 && back.note[0] == 0x60 && back.note[1] == 64 && back.time == EDP_ST_REST && back.flags == 3);
    ASSERT(back.vel == 0x7F && back.lvl == 0x85 && back.rat == 0x02);
    s.n = 0; s.lvl = 0; s.rat = 0; s.time = EDP_ST_NOTE; s.flags = 0; s.vel = 0; s.note[1] = 0; s.note[0] = 0;
    n = edp_step_args(&s, true, a);
    ASSERT(edp_frame_build(EDP_CMD_STEP_SET, a, n, raw, sizeof raw) != 0);
    ASSERT(edp_frame_parse(raw, 6 + n, &fr) && edp_step_parse(&fr, &back) && back.cmd == EDP_CMD_STEP_SET);
    ASSERT(!back.has_track && back.n == 0 && back.time == EDP_ST_NOTE && back.vel == 0 && back.lvl == 0 && back.rat == 0);
}

static void test_drum_step(void)
{ /* DRUM_STEP 回复 = idx, on（16 位：3 × 7 位，第 3 字节只有低 2 位）, lvl（5）, rat（5）：lane l 在位 2l..2l+1 */
    uint8_t a[14 + 1] = {0};
    edp_drum_step_t d, keep;
    edp_frame_t *f;
    uint32_t lv = 0, rt = 0;
    for (int l = 0; l < 16; l++) {
        lv |= (uint32_t)(l % 4) << (2 * l);
        rt |= (uint32_t)((l + 1) % 4) << (2 * l);
    }
    a[0] = 63; a[1] = 0x7F; a[2] = 0x7F; a[3] = 3;            /* on = 0xFFFF */
    edp_u35_enc(lv, a + 4);
    edp_u35_enc(rt, a + 9);
    f = mk_frame(EDP_CMD_DRUM_STEP, a, sizeof a);             /* argc 15 = 14 + 1 字节多余 */
    memset(&d, 0xAA, sizeof d);
    ASSERT(edp_drum_step_parse(f, &d) && d.idx == 63 && d.on == 0xFFFF && d.lvl == lv && d.rat == rt);
    for (int l = 0; l < 16; l++) {
        ASSERT(edp_drum_lvl(&d, l) == (uint32_t)(l % 4) && edp_drum_rat(&d, l) == (uint32_t)((l + 1) % 4));
    }
    f->argc = 14; ASSERT(edp_drum_step_parse(f, &d));
    f->argc = 13; keep = d; ASSERT(!edp_drum_step_parse(f, &d) && memcmp(&d, &keep, sizeof d) == 0);
    f->argc = 14; f->cmd = EDP_CMD_STEP_SET; ASSERT(!edp_drum_step_parse(f, &d));
    ASSERT(!edp_drum_step_parse(NULL, &d) && !edp_drum_step_parse(f, NULL));
    /* 字面量：on = 0x8001（lane 0 与 15）；lane 15 HARD → lvl 的第 5 字节 0x0C；lane 12 x2 → rat 的第 4 字节 8 */
    static const uint8_t lit[15] = {9, 0x01, 0x00, 0x02, 0, 0, 0, 0, 0x0C, 0, 0, 0, 8, 0, 77};
    f = mk_frame(EDP_CMD_DRUM_STEP, lit, sizeof lit);
    ASSERT(edp_drum_step_parse(f, &d) && d.idx == 9 && d.on == 0x8001);
    ASSERT(edp_drum_lvl(&d, 15) == EDP_LV_HARD && edp_drum_lvl(&d, 0) == EDP_LV_NORM);
    ASSERT(edp_drum_rat(&d, 12) == 1 && edp_drum_rat(&d, 15) == 0);
    static const uint8_t empty[14] = {0};                     /* 空步 */
    f = mk_frame(EDP_CMD_DRUM_STEP, empty, sizeof empty);
    ASSERT(edp_drum_step_parse(f, &d) && d.idx == 0 && d.on == 0 && d.lvl == 0 && d.rat == 0);
}

static void test_drum_step_args(void)
{ /* DRUM_STEP 写请求 = idx, on 3, lvl 5, rat 5（整步替换）；关着的 lane 设备读回 0 */
    edp_drum_step_t d, back;
    uint8_t a[14], raw[6 + EDP_ARGS_MAX];
    edp_frame_t fr;
    memset(&d, 0, sizeof d);
    d.idx = 9; d.on = 0x8001; d.lvl = 3u << 30; d.rat = 1u << 24;
    static const uint8_t want[14] = {9, 0x01, 0x00, 0x02, 0, 0, 0, 0, 0x0C, 0, 0, 0, 8, 0};
    memset(a, 0xAA, sizeof a);                                /* 先下毒：没写到的字节不会被 0 蒙混 */
    edp_drum_step_args(&d, a);
    ASSERT(memcmp(a, want, 14) == 0);
    d.on = 0xB6DB; d.lvl = 0xE4E4E4E4u; d.rat = 0x4E4E4E4Eu;    /* 全 16 lane 各异的 lvl / rat */
    edp_drum_step_args(&d, a);
    ASSERT(edp_frame_build(EDP_CMD_DRUM_STEP, a, 14, raw, sizeof raw) == 20);
    ASSERT(edp_frame_parse(raw, 20, &fr) && edp_drum_step_parse(&fr, &back));
    ASSERT(back.idx == 9 && back.on == d.on && back.lvl == d.lvl && back.rat == d.rat);
    for (int l = 0; l < 16; l++) {
        ASSERT(edp_drum_lvl(&back, l) == edp_drum_lvl(&d, l) && edp_drum_rat(&back, l) == edp_drum_rat(&d, l));
    }
}

static void test_lock_get(void)
{ /* LOCK_GET 回复 = track, n, n × (step, param, v14)：整张锁表（无序），n ≤ 24 */
    uint8_t a[2 + 4 * (EDP_NLOCK_MAX + 1)] = {0};
    edp_lock_t l, keep;
    edp_frame_t *f;
    a[0] = 2; a[1] = 2; a[2] = 17; a[3] = 39; edp_v14_enc(-64, a + 4);
    a[6] = 63; a[7] = 50; edp_v14_enc(8191, a + 8);
    f = mk_frame(EDP_CMD_LOCK_GET, a, 10 + 1);                /* argc 11 = 10 + 1 字节多余 */
    memset(&l, 0xAA, sizeof l);
    ASSERT(edp_lock_parse(f, &l) && l.cmd == EDP_CMD_LOCK_GET && l.track == 2 && l.n == 2);
    ASSERT(l.lock[0].step == 17 && l.lock[0].param == 39 && l.lock[0].val == -64);
    ASSERT(l.lock[1].step == 63 && l.lock[1].param == 50 && l.lock[1].val == 8191);
    ASSERT(l.step == 0 && l.param == 0 && l.rc == 0 && !l.has && l.val == 0);    /* SET 字段清零 */
    f->argc = 10; ASSERT(edp_lock_parse(f, &l));
    f->argc = 9; keep = l; ASSERT(!edp_lock_parse(f, &l) && memcmp(&l, &keep, sizeof l) == 0);
    a[1] = 0; f = mk_frame(EDP_CMD_LOCK_GET, a, 2);           /* 无锁 */
    ASSERT(edp_lock_parse(f, &l) && l.n == 0);
    a[1] = EDP_NLOCK_MAX;                                     /* 满表 24 */
    for (int i = 0; i < EDP_NLOCK_MAX; i++) {
        a[2 + 4 * i] = (uint8_t)i; a[3 + 4 * i] = (uint8_t)i; edp_v14_enc((int16_t)(i * 10), a + 4 + 4 * i);
    }
    f = mk_frame(EDP_CMD_LOCK_GET, a, 2 + 4 * EDP_NLOCK_MAX);
    ASSERT(edp_lock_parse(f, &l) && l.n == EDP_NLOCK_MAX && l.lock[23].step == 23 && l.lock[23].val == 230);
    f->argc = 2 + 4 * EDP_NLOCK_MAX - 1; ASSERT(!edp_lock_parse(f, &l));     /* 少最后一个 v14 高字节 */
    a[2 + 4 * EDP_NLOCK_MAX] = 64; a[3 + 4 * EDP_NLOCK_MAX] = 71;
    a[1] = EDP_NLOCK_MAX + 1;                                   /* 25 项、帧长也给足：只因 n 超 NLOCK 拒绝 */
    f = mk_frame(EDP_CMD_LOCK_GET, a, sizeof a);
    ASSERT(f->argc == 102 && !edp_lock_parse(f, &l));
    f->argc = 1; ASSERT(!edp_lock_parse(f, &l));
    ASSERT(!edp_lock_parse(NULL, &l) && !edp_lock_parse(f, NULL));
}

static void test_lock_set(void)
{ /* LOCK_SET 回复 = track, step, param, rc, has, v14；请求 = track, step, param[, v14]（无值 = 删锁） */
    uint8_t a[8] = {1, 17, 39, 0, 1, 0, 0, 9}, g[5];
    memset(g, 0xAA, sizeof g);                              /* 构造前下毒：没写到的字节不会被 0 蒙混 */
    edp_lock_t l;
    edp_frame_t *f;
    edp_v14_enc(100, a + 5);
    f = mk_frame(EDP_CMD_LOCK_SET, a, sizeof a);              /* argc 8 = 7 + 1 字节多余 */
    memset(&l, 0xAA, sizeof l);
    ASSERT(edp_lock_parse(f, &l) && l.cmd == EDP_CMD_LOCK_SET && l.track == 1 && l.step == 17 && l.param == 39);
    ASSERT(l.rc == 0 && l.has && l.val == 100 && l.n == 0);
    f->argc = 7; ASSERT(edp_lock_parse(f, &l));
    f->argc = 6; ASSERT(!edp_lock_parse(f, &l));
    f->argc = 7; f->cmd = EDP_CMD_PING; ASSERT(!edp_lock_parse(f, &l));
    ASSERT(!edp_lock_parse(NULL, &l) && !edp_lock_parse(f, NULL));
    /* rc 1（step ≥ NSTEP / param ≥ P_COUNT）：设备不查锁 ⇒ has 0、值 0 */
    static const uint8_t r1[7] = {1, 64, 39, 1, 0, 0, 0x40};              /* 无锁：v14(0) = 00 40 */
    f = mk_frame(EDP_CMD_LOCK_SET, r1, sizeof r1);
    ASSERT(edp_lock_parse(f, &l) && l.rc == 1 && l.step == 64 && !l.has && l.val == 0);
    /* rc 2（参数不可锁）：此时步合法，设备仍回报该 (step, param) 现有的锁 */
    static const uint8_t r2[7] = {1, 17, 17, 2, 1, 0x40, 0x3F};
    f = mk_frame(EDP_CMD_LOCK_SET, r2, sizeof r2);
    ASSERT(edp_lock_parse(f, &l) && l.rc == 2 && l.has && l.val == -64);
    /* rc 3（无空槽）与删锁后的 rc 0 / has 0 */
    static const uint8_t r3[7] = {1, 17, 39, 3, 0, 0, 0x40};
    f = mk_frame(EDP_CMD_LOCK_SET, r3, sizeof r3);
    ASSERT(edp_lock_parse(f, &l) && l.rc == 3 && !l.has && l.val == 0);
    static const uint8_t r0[7] = {1, 17, 39, 0, 0, 0, 0x40};
    f = mk_frame(EDP_CMD_LOCK_SET, r0, sizeof r0);
    ASSERT(edp_lock_parse(f, &l) && l.rc == 0 && !l.has && l.val == 0);
    /* 构造：带值 5 字节；删锁 3 字节 */
    size_t n = edp_lock_args(1, 17, 39, true, -64, g);
    ASSERT(n == 5 && g[0] == 1 && g[1] == 17 && g[2] == 39 && g[3] == 0x40 && g[4] == 0x3F);
    n = edp_lock_args(1, 17, 39, false, 100, g);
    ASSERT(n == 3 && g[0] == 1 && g[1] == 17 && g[2] == 39);
    ASSERT(edp_lock_args(1, 17, 39, true, -64, NULL) == 0);
}

static void test_micro(void)
{ /* MICRO_GET 回复 = track + 64 × (nudge + 64)；MICRO_SET 回复 = track, step, nudge + 64（钳位后） */
    uint8_t a[1 + EDP_NSTEP_MAX + 1] = {0}, s[4] = {3, 17, 95, 9}, g[3];
    edp_micro_t m, keep;
    edp_frame_t *f;
    a[0] = 3;
    for (int i = 0; i < EDP_NSTEP_MAX; i++) a[1 + i] = 64;
    a[1] = 32; a[2] = 95; a[63] = 0; a[64] = 127;            /* 步 0 = −32、步 1 = 31、步 62 = −64、步 63 = 63（越域值原样，不钳） */
    f = mk_frame(EDP_CMD_MICRO_GET, a, sizeof a);            /* argc 66 = 65 + 1 字节多余 */
    memset(&m, 0xAA, sizeof m);
    ASSERT(edp_micro_parse(f, &m) && m.cmd == EDP_CMD_MICRO_GET && m.track == 3);
    ASSERT(m.all[0] == -32 && m.all[1] == 31 && m.all[2] == 0 && m.all[32] == 0);
    ASSERT(m.all[62] == -64 && m.all[63] == 63);
    ASSERT(m.step == 0 && m.nudge == 0);                     /* SET 字段清零 */
    f->argc = 65; ASSERT(edp_micro_parse(f, &m));
    f->argc = 64; keep = m; ASSERT(!edp_micro_parse(f, &m) && memcmp(&m, &keep, sizeof m) == 0);
    f = mk_frame(EDP_CMD_MICRO_SET, s, sizeof s);
    ASSERT(edp_micro_parse(f, &m) && m.cmd == EDP_CMD_MICRO_SET && m.track == 3 && m.step == 17 && m.nudge == 31 && m.all[0] == 0);
    s[2] = 32; f = mk_frame(EDP_CMD_MICRO_SET, s, 3);
    ASSERT(edp_micro_parse(f, &m) && m.nudge == -32);
    f->argc = 2; ASSERT(!edp_micro_parse(f, &m));
    f->argc = 3; f->cmd = EDP_CMD_PING; ASSERT(!edp_micro_parse(f, &m));
    ASSERT(!edp_micro_parse(NULL, &m) && !edp_micro_parse(f, NULL));
    /* 构造：nudge 钳到 −32..31 再 + 64 */
    memset(g, 0xAA, sizeof g);                              /* 构造前下毒 */
    edp_micro_args(3, 17, -32, g); ASSERT(g[0] == 3 && g[1] == 17 && g[2] == 32);
    edp_micro_args(3, 17, 31, g);  ASSERT(g[2] == 95);
    edp_micro_args(3, 17, 0, g);   ASSERT(g[2] == 64);
    edp_micro_args(3, 17, 40, g);  ASSERT(g[2] == 95);
    edp_micro_args(3, 17, -64, g); ASSERT(g[2] == 32);
    edp_micro_args(3, 17, -5, g);
    f = mk_frame(EDP_CMD_MICRO_SET, g, 3);
    ASSERT(edp_micro_parse(f, &m) && m.cmd == EDP_CMD_MICRO_SET && m.step == 17 && m.nudge == -5);
}

static void test_fill(void)
{ /* FILL_GET 回复 = track + pack7(16 字节) = 19 字节；FILL_SET 回复 = track, step, cond（as stored） */
    uint8_t raw[EDP_FILL_BYTES], a[1 + 19 + 1] = {0}, packed[19], s[3] = {1, 63, 2}, g[3];
    edp_fill_t fl, keep;
    edp_frame_t *f;
    for (int i = 0; i < EDP_FILL_BYTES; i++) raw[i] = (uint8_t)(0x1B + i);   /* 借 bit 7：高位字节非零 */
    raw[0] = 0xAA; raw[1] = 0xE4;                                /* 步 0..3 全 NOFILL；步 4..7 = NORM/FILL/NOFILL/3 */
    a[0] = 1;
    ASSERT(edp_pack7_pack(raw, EDP_FILL_BYTES, packed, sizeof packed) == 19);
    memcpy(a + 1, packed, 19);
    f = mk_frame(EDP_CMD_FILL_GET, a, sizeof a);               /* argc 21 = 20 + 1 字节多余 */
    memset(&fl, 0xAA, sizeof fl);
    ASSERT(edp_fill_parse(f, &fl) && fl.cmd == EDP_CMD_FILL_GET && fl.track == 1 && memcmp(fl.raw, raw, EDP_FILL_BYTES) == 0);
    for (int i = 0; i < 4; i++) ASSERT(edp_fill_cond(&fl, i) == EDP_FC_NOFILL);
    ASSERT(edp_fill_cond(&fl, 4) == EDP_FC_NORM && edp_fill_cond(&fl, 5) == EDP_FC_FILL);
    ASSERT(edp_fill_cond(&fl, 6) == EDP_FC_NOFILL && edp_fill_cond(&fl, 7) == 3);     /* 3 原值（上游按 NORM 播） */
    ASSERT(edp_fill_cond(&fl, 8) == EDP_FC_FILL && edp_fill_cond(&fl, 60) == EDP_FC_NOFILL);
    ASSERT(fl.step == 0 && fl.cond == 0);                      /* SET 字段清零 */
    f->argc = 20; ASSERT(edp_fill_parse(f, &fl));
    f->argc = 19; keep = fl; ASSERT(!edp_fill_parse(f, &fl) && memcmp(&fl, &keep, sizeof fl) == 0);
    f = mk_frame(EDP_CMD_FILL_SET, s, 3);
    ASSERT(edp_fill_parse(f, &fl) && fl.cmd == EDP_CMD_FILL_SET && fl.track == 1 && fl.step == 63 && fl.cond == 2);
    ASSERT(fl.raw[0] == 0);
    f->argc = 2; ASSERT(!edp_fill_parse(f, &fl));
    f->argc = 3; f->cmd = EDP_CMD_PING; ASSERT(!edp_fill_parse(f, &fl));
    ASSERT(!edp_fill_parse(NULL, &fl) && !edp_fill_parse(f, NULL));
    /* 构造：cond % 3（上游 step_fill_set 写 v % 3：3 = NORM） */
    memset(g, 0xAA, sizeof g);
    edp_fill_args(1, 63, 2, g); ASSERT(g[0] == 1 && g[1] == 63 && g[2] == 2);
    edp_fill_args(1, 5, 3, g);  ASSERT(g[2] == 0);
    edp_fill_args(1, 5, 4, g);  ASSERT(g[2] == 1);
    edp_fill_args(1, 5, 5, g);  ASSERT(g[2] == 2);
    edp_fill_args(1, 5, 0xFF, g); ASSERT(g[2] == 0);
    /* 往返：构造 → 帧 → 解析 */
    edp_fill_args(1, 5, 1, g);
    f = mk_frame(EDP_CMD_FILL_SET, g, 3);
    ASSERT(edp_fill_parse(f, &fl) && fl.cmd == EDP_CMD_FILL_SET && fl.step == 5 && fl.cond == EDP_FC_FILL);
}

static void test_bk(void)
{ /* BK_LIST = rc, count, count × (id, len u35, crc u35)；BK_GET = id, rc, off u35, count 2×7, pack7；BK_PUT = op, id, rc */
    uint8_t a[2 + 11 * EDP_BK_OBJ_MAX] = {0}, g[8], p[12], chunk[300], dat[7 + EDP_BK_CHUNK_MAX + 37];
    uint8_t r[9 + 43 + 1] = {0}, pr[3] = {2, 1, 0};
    edp_bk_t b, keep;
    edp_frame_t *f;
    size_t n;
    for (int i = 0; i < 300; i++) chunk[i] = (uint8_t)(i * 7 + 0x80);     /* 借 bit 7 */
    /* BK_LIST：rc 0，两项（1 = 设置 88 字节；8 = FM6 银行 3816 字节） */
    a[0] = 0; a[1] = 2; a[2] = 1; edp_u35_enc(88, a + 3); edp_u35_enc(0xDEADBEEFu, a + 8);
    a[13] = 8; edp_u35_enc(3816, a + 14); edp_u35_enc(0x12345678u, a + 19);
    f = mk_frame(EDP_CMD_BK_LIST, a, 24 + 1);                 /* argc 25 = 24 + 1 字节多余 */
    memset(&b, 0xAA, sizeof b);
    ASSERT(edp_bk_parse(f, &b) && b.cmd == EDP_CMD_BK_LIST && b.list.rc == 0 && b.list.count == 2);
    ASSERT(b.list.obj[0].id == 1 && b.list.obj[0].len == 88 && b.list.obj[0].crc == 0xDEADBEEFu);
    ASSERT(b.list.obj[1].id == 8 && b.list.obj[1].len == 3816 && b.list.obj[1].crc == 0x12345678u);
    f->argc = 24; ASSERT(edp_bk_parse(f, &b));
    f->argc = 23; keep = b; ASSERT(!edp_bk_parse(f, &b) && memcmp(&b, &keep, sizeof b) == 0);
    /* rc 4（无 flash）：count 0、无对象 */
    a[0] = 4; a[1] = 0; f = mk_frame(EDP_CMD_BK_LIST, a, 2);
    ASSERT(edp_bk_parse(f, &b) && b.list.rc == 4 && b.list.count == 0);
    /* 满表 16 项；17 项放不进 */
    a[0] = 0; a[1] = EDP_BK_OBJ_MAX;
    for (int i = 0; i < EDP_BK_OBJ_MAX; i++) {
        a[2 + 11 * i] = (uint8_t)i; edp_u35_enc((uint32_t)i * 100u, a + 3 + 11 * i); edp_u35_enc(0u, a + 8 + 11 * i);
    }
    f = mk_frame(EDP_CMD_BK_LIST, a, 2 + 11 * EDP_BK_OBJ_MAX);
    ASSERT(edp_bk_parse(f, &b) && b.list.count == EDP_BK_OBJ_MAX && b.list.obj[15].id == 15 && b.list.obj[15].len == 1500);
    f->argc = 2 + 11 * EDP_BK_OBJ_MAX - 1; ASSERT(!edp_bk_parse(f, &b));    /* 少一个字节 */
    {
        static uint8_t many[2 + 11 * (EDP_BK_OBJ_MAX + 1)];   /* 17 项、帧长给足：只因超 EDP_BK_OBJ_MAX 拒绝 */
        many[1] = EDP_BK_OBJ_MAX + 1;
        f = mk_frame(EDP_CMD_BK_LIST, many, sizeof many);
        ASSERT(f->argc == 2 + 11 * (EDP_BK_OBJ_MAX + 1) && !edp_bk_parse(f, &b));
    }
    f->argc = 1; ASSERT(!edp_bk_parse(f, &b));
    ASSERT(!edp_bk_parse(NULL, &b) && !edp_bk_parse(f, NULL));
    /* BK_GET 请求：id, off u35（256 = 2 << 7）, count 2×7 */
    memset(g, 0xAA, sizeof g);
    edp_bk_get_args(1, 256, 36, g);
    static const uint8_t wget[8] = {1, 0, 2, 0, 0, 0, 36, 0};
    ASSERT(memcmp(g, wget, 8) == 0);
    edp_bk_get_args(1, 0, 256, g);                            /* count 的第 2 个 7 位字节 */
    ASSERT(g[1] == 0 && g[6] == 0x00 && g[7] == 0x02);
    /* BK_PUT begin：op 0, id, len u35, crc u35（0x12345678 → 78 2C 51 11 01） */
    memset(p, 0xAA, sizeof p);
    edp_bk_put_begin_args(1, 88, 0x12345678u, p);
    static const uint8_t wbegin[12] = {0, 1, 88, 0, 0, 0, 0, 0x78, 0x2C, 0x51, 0x11, 0x01};
    ASSERT(memcmp(p, wbegin, 12) == 0);
    /* BK_PUT data：op 1, id, off u35, pack7(36 字节) = 42 字节 → 49 */
    n = edp_bk_put_data_args(1, 256, chunk, 36, dat, sizeof dat);
    ASSERT(n == 49 && dat[0] == 1 && dat[1] == 1 && dat[2] == 0 && dat[3] == 2 && dat[4] == 0 && dat[5] == 0 && dat[6] == 0);
    ASSERT(dat[7] == 0x7F && (dat[8] & 0x7Fu) == 0 && (dat[9] & 0x7Fu) == 7);  /* 首组 7 字节都借位 ⇒ 高位字节 0x7F；数据字节去 bit7 */
    ASSERT(edp_bk_put_data_args(1, 0, chunk, EDP_BK_CHUNK_MAX + 1, dat, sizeof dat) == 0);     /* 超 256 */
    {
        static uint8_t room[7 + EDP_BK_CHUNK_MAX + 1 + 38];    /* 容量给足：超 256 仍被协议上限拒绝 */
        ASSERT(edp_bk_put_data_args(1, 0, chunk, EDP_BK_CHUNK_MAX + 1, room, sizeof room) == 0);
    }
    ASSERT(edp_bk_put_data_args(1, 0, chunk, 36, dat, 20) == 0);                              /* 容量不足 */
    ASSERT(edp_bk_put_data_args(1, 0, NULL, 36, dat, sizeof dat) == 0);
    n = edp_bk_put_data_args(1, 0, chunk, EDP_BK_CHUNK_MAX, dat, sizeof dat);                 /* 256 字节 = 293 */
    ASSERT(n == 300 && dat[7] == 0x7F);
    /* BK_PUT commit / abort */
    memset(g, 0xAA, sizeof g);
    edp_bk_put_end_args(2, 1, g); ASSERT(g[0] == 2 && g[1] == 1);
    edp_bk_put_end_args(3, 1, g); ASSERT(g[0] == 3 && g[1] == 1);
    /* BK_GET 回复：id, rc, off u35, count, pack7 data —— 用上面 data 请求里的 pack7 段当数据 */
    edp_bk_put_data_args(1, 256, chunk, 36, dat, sizeof dat);
    r[0] = 1; r[1] = 0; edp_u35_enc(256, r + 2); r[7] = 36; r[8] = 0;
    memcpy(r + 9, dat + 7, 42);
    f = mk_frame(EDP_CMD_BK_GET, r, sizeof r);                /* argc 52 = 51 + 1 字节多余 */
    memset(&b, 0xAA, sizeof b);
    ASSERT(edp_bk_parse(f, &b) && b.cmd == EDP_CMD_BK_GET && b.get.id == 1 && b.get.rc == 0);
    ASSERT(b.get.off == 256 && b.get.count == 36 && b.get.data_len == 36 && memcmp(b.get.data, chunk, 36) == 0);
    ASSERT(b.list.count == 0 && b.put.rc == 0);
    f->argc = 51; ASSERT(edp_bk_parse(f, &b));
    f->argc = 50; keep = b; ASSERT(!edp_bk_parse(f, &b) && memcmp(&b, &keep, sizeof b) == 0);
    /* rc ≠ 0：设备把 count 发 0、不带数据（5 = 快照没了，先 LIST） */
    static const uint8_t r5[9] = {1, 5, 0, 2, 0, 0, 0, 0, 0};
    f = mk_frame(EDP_CMD_BK_GET, r5, sizeof r5);
    ASSERT(edp_bk_parse(f, &b) && b.get.rc == 5 && b.get.off == 256 && b.get.count == 0 && b.get.data_len == 0);
    f->argc = 8; ASSERT(!edp_bk_parse(f, &b));
    r[0] = 1; r[1] = 5; edp_u35_enc(256, r + 2); r[7] = 36; r[8] = 0;   /* rc ≠ 0 却带着 count 与数据（r+9 仍是上面的 pack7）：一律不理 */
    f = mk_frame(EDP_CMD_BK_GET, r, sizeof r);
    ASSERT(edp_bk_parse(f, &b) && b.get.rc == 5 && b.get.count == 0 && b.get.data_len == 0 && b.get.data[0] == 0);
    {
        static uint8_t big[9 + EDP_BK_CHUNK_MAX + 1 + 37];    /* 设备声称 257 字节且帧长给足：count 超上限 ⇒ false */
        big[0] = 1; big[7] = 0x01; big[8] = 0x02;
        f = mk_frame(EDP_CMD_BK_GET, big, sizeof big);
        ASSERT(!edp_bk_parse(f, &b));
    }
    /* BK_PUT 回复：op, id, rc（2 = 无效对象 / 歌曲顺序；3 = 先停歌） */
    f = mk_frame(EDP_CMD_BK_PUT, pr, sizeof pr);
    ASSERT(edp_bk_parse(f, &b) && b.cmd == EDP_CMD_BK_PUT && b.put.op == 2 && b.put.id == 1 && b.put.rc == 0);
    pr[2] = 2; f = mk_frame(EDP_CMD_BK_PUT, pr, sizeof pr); ASSERT(edp_bk_parse(f, &b) && b.put.rc == 2);
    pr[2] = 3; f = mk_frame(EDP_CMD_BK_PUT, pr, sizeof pr); ASSERT(edp_bk_parse(f, &b) && b.put.rc == 3);
    pr[2] = 5; f = mk_frame(EDP_CMD_BK_PUT, pr, sizeof pr); ASSERT(edp_bk_parse(f, &b) && b.put.rc == 5);
    f->argc = 2; ASSERT(!edp_bk_parse(f, &b));
    f->argc = 3; f->cmd = EDP_CMD_PING; ASSERT(!edp_bk_parse(f, &b));
    ASSERT(!edp_bk_parse(NULL, &b) && !edp_bk_parse(f, NULL));
}

static void test_smp_args(void)
{ /* SMP_BEGIN/WRITE/END/ERASE/INFO：11..15；WRITE = slot, off 3×7 LSB first, pack7 ≤256；END = slot, pack7 480 */
    uint8_t a[EDP_ARGS_MAX], data[EDP_SMP_CHUNK_MAX], hdr[EDP_SMP_HDR_LEN], back[EDP_SMP_HDR_LEN];
    size_t n;

    ASSERT(EDP_CMD_SMP_BEGIN == 11 && EDP_CMD_SMP_WRITE == 12 && EDP_CMD_SMP_END == 13);
    ASSERT(EDP_CMD_SMP_ERASE == 14 && EDP_CMD_SMP_INFO == 15);
    edp_smp_slot_args(3, a); ASSERT(a[0] == 3);
    edp_smp_slot_args(0, a); ASSERT(a[0] == 0);

    for (int i = 0; i < (int)sizeof data; i++) data[i] = (uint8_t)(i * 3 + 0x80); /* 借 bit7 */
    for (int i = 0; i < (int)sizeof hdr; i++) hdr[i] = (uint8_t)(i * 5 + 0x81);
    /* 256 字节 = 36 组 × 8 + 1 + 4 = 293；+ slot + 3 个偏移字节 = 297 */
    n = edp_smp_write_args(2, 512, data, sizeof data, a, sizeof a);
    ASSERT(n == 297 && a[0] == 2 && a[1] == 0 && a[2] == 4 && a[3] == 0);
    ASSERT(edp_pack7_unpack(a + 4, n - 4, back, sizeof back) == sizeof data);
    ASSERT(memcmp(back, data, sizeof data) == 0);
    /* 100 字节 = 14 组 × 8 + 1 + 2 = 115；偏移 8192 = 0 | 64<<7 | 0<<14 */
    n = edp_smp_write_args(0, 8192, data, 100, a, sizeof a);
    ASSERT(n == 119 && a[1] == 0 && a[2] == 64 && a[3] == 0);
    ASSERT(edp_pack7_unpack(a + 4, n - 4, back, sizeof back) == 100 && memcmp(back, data, 100) == 0);
    /* 非法：槽号 / offset < 512 / 非 256 倍数 / 长度 / 越槽尾 / 空指针 / 容量 */
    ASSERT(edp_smp_write_args(4, 512, data, 1, a, sizeof a) == 0);
    ASSERT(edp_smp_write_args(0, 511, data, 1, a, sizeof a) == 0);
    ASSERT(edp_smp_write_args(0, 513, data, 1, a, sizeof a) == 0);
    ASSERT(edp_smp_write_args(0, 512, data, 0, a, sizeof a) == 0);
    ASSERT(edp_smp_write_args(0, 512, data, EDP_SMP_CHUNK_MAX + 1, a, sizeof a) == 0);
    ASSERT(edp_smp_write_args(0, 512, NULL, 1, a, sizeof a) == 0);
    ASSERT(edp_smp_write_args(0, EDP_SMP_SLOT_SIZE, data, 1, a, sizeof a) == 0);
    ASSERT(edp_smp_write_args(0, 512, data, 1, a, 5) == 0);
    /* 槽尾正好放得下 */
    ASSERT(edp_smp_write_args(0, EDP_SMP_SLOT_SIZE - EDP_SMP_CHUNK_MAX, data, EDP_SMP_CHUNK_MAX, a,
                              sizeof a) != 0);
    /* END：480 字节头 = 68 组 × 8 + 1 + 4 = 549；+ slot = 550 */
    n = edp_smp_end_args(1, hdr, a, sizeof a);
    ASSERT(n == 550 && a[0] == 1);
    ASSERT(edp_pack7_unpack(a + 1, n - 1, back, sizeof back) == EDP_SMP_HDR_LEN);
    ASSERT(memcmp(back, hdr, EDP_SMP_HDR_LEN) == 0);
    ASSERT(edp_smp_end_args(0, hdr, a, 549) == 0);
    ASSERT(edp_smp_end_args(0, NULL, a, sizeof a) == 0);
    ASSERT(edp_smp_end_args(4, hdr, a, sizeof a) == 0);
}

static void test_smp_reply(void)
{ /* BEGIN/END/ERASE = slot, rc；WRITE = slot, off 3×7, rc */
    edp_smp_reply_t r, keep;
    edp_frame_t *f;

    static const uint8_t begin[2] = {3, 0};
    f = mk_frame(EDP_CMD_SMP_BEGIN, begin, sizeof begin);
    memset(&r, 0xAA, sizeof r);
    ASSERT(edp_smp_reply_parse(f, &r) && r.cmd == EDP_CMD_SMP_BEGIN && r.slot == 3 && r.rc == 0 && !r.has_offset);
    static const uint8_t wr[5] = {2, 0, 4, 0, 3}; /* off 512, rc 3 = write */
    f = mk_frame(EDP_CMD_SMP_WRITE, wr, sizeof wr);
    ASSERT(edp_smp_reply_parse(f, &r) && r.cmd == EDP_CMD_SMP_WRITE && r.slot == 2 && r.off == 512 &&
           r.has_offset && r.rc == 3);
    static const uint8_t end[2] = {1, 5};
    f = mk_frame(EDP_CMD_SMP_END, end, sizeof end);
    ASSERT(edp_smp_reply_parse(f, &r) && r.cmd == EDP_CMD_SMP_END && r.rc == 5 && !r.has_offset);
    static const uint8_t erase[2] = {0, 1};
    f = mk_frame(EDP_CMD_SMP_ERASE, erase, sizeof erase);
    ASSERT(edp_smp_reply_parse(f, &r) && r.cmd == EDP_CMD_SMP_ERASE && r.slot == 0 && r.rc == 1);
    f->argc = 1;
    keep = r;
    ASSERT(!edp_smp_reply_parse(f, &r) && memcmp(&r, &keep, sizeof r) == 0);
    f->argc = 2;
    f->cmd = EDP_CMD_PING;
    ASSERT(!edp_smp_reply_parse(f, &r));
    ASSERT(!edp_smp_reply_parse(NULL, &r) && !edp_smp_reply_parse(f, NULL));
}

static void test_smp_info(void)
{ /* INFO 回复：slots, slot KiB, 每槽 zones, name（ASCIZ）, data KiB */
    uint8_t a[64];
    size_t n = 0;
    edp_smp_info_t info, keep;
    edp_frame_t *f;

    a[n++] = 4;  /* slots */
    a[n++] = 80; /* slot KiB（0x14000 / 1024） */
    a[n++] = 3; memcpy(a + n, "KICK", 4); n += 4; a[n++] = 0; a[n++] = 12;
    a[n++] = 0;  a[n++] = 0;                        a[n++] = 0;
    a[n++] = 16; memcpy(a + n, "ABCDEFGH", 8); n += 8; a[n++] = 0; a[n++] = 79;
    a[n++] = 1;  memcpy(a + n, "USR4", 4); n += 4; a[n++] = 0; a[n++] = 0;
    f = mk_frame(EDP_CMD_SMP_INFO, a, n);
    memset(&info, 0xAA, sizeof info);
    ASSERT(edp_smp_info_parse(f, &info) && info.slots == 4 && info.slot_kib == 80);
    ASSERT(info.slot[0].zones == 3 && strcmp(info.slot[0].name, "KICK") == 0 && info.slot[0].data_kib == 12);
    ASSERT(info.slot[1].zones == 0 && info.slot[1].name[0] == '\0' && info.slot[1].data_kib == 0);
    ASSERT(info.slot[2].zones == 16 && strcmp(info.slot[2].name, "ABCDEFGH") == 0 && info.slot[2].data_kib == 79);
    ASSERT(info.slot[3].zones == 1 && strcmp(info.slot[3].name, "USR4") == 0 && info.slot[3].data_kib == 0);
    /* 尾字节容忍；截断 / 名称无 NUL / 槽数超上限 / 空出参 ⇒ false 且不写出参 */
    a[n] = 0x55;
    f = mk_frame(EDP_CMD_SMP_INFO, a, n + 1);
    ASSERT(edp_smp_info_parse(f, &info));
    f = mk_frame(EDP_CMD_SMP_INFO, a, n - 1);
    keep = info;
    ASSERT(!edp_smp_info_parse(f, &info) && memcmp(&info, &keep, sizeof info) == 0);
    {
        uint8_t bad[8] = {1, 80, 1, 'A', 'B', 'C', 7, 0}; /* 名称里没有 NUL：data_kib 被吃进名字 */
        f = mk_frame(EDP_CMD_SMP_INFO, bad, sizeof bad);
        ASSERT(!edp_smp_info_parse(f, &info));
        bad[0] = EDP_SMP_SLOTS_MAX + 1; /* 槽数超上限 */
        bad[2] = 0; bad[3] = 0; bad[4] = 0;
        f = mk_frame(EDP_CMD_SMP_INFO, bad, 5);
        ASSERT(!edp_smp_info_parse(f, &info));
    }
    f->cmd = EDP_CMD_SMP_END;
    ASSERT(!edp_smp_info_parse(f, &info) && !edp_smp_info_parse(NULL, &info) && !edp_smp_info_parse(f, NULL));
}

/* ---- 5E-3 Task 13：DSYN 鼓合成（72..76；上游 editor_dsyn.c）---- */

static void test_dsyn_args(void)
{ /* GET：which；PUT：k, part, pack7(data)；PLAY：k, lane, velocity */
    uint8_t a[64], back[32], sound[22], head[10];
    size_t n;

    ASSERT(EDP_CMD_DSYN_LIST == 72 && EDP_CMD_DSYN_GET == 73 && EDP_CMD_DSYN_PUT == 74);
    ASSERT(EDP_CMD_DSYN_STORE == 75 && EDP_CMD_DSYN_PLAY == 76);
    ASSERT(EDP_DSYN_USER == 64 && EDP_DSYN_KITS == 4 && EDP_DSYN_LANES == 16 && EDP_DSYN_SOUND_LEN == 22);
    ASSERT(EDP_DSYN_PART_HEAD == 16 && EDP_DSYN_PART_FACTORY == 17);

    edp_dsyn_which_args(EDP_DSYN_USER + 2, a);
    ASSERT(a[0] == 66);
    edp_dsyn_play_args(3, 15, 127, a);
    ASSERT(a[0] == 3 && a[1] == 15 && a[2] == 127);

    for (int i = 0; i < 22; i++) sound[i] = (uint8_t)(i * 7 + 0x80); /* 借 bit7：pack7 必须还原 */
    n = edp_dsyn_put_args(2, 5, sound, 22, a, sizeof a);
    ASSERT(n == 2 + 26 && a[0] == 2 && a[1] == 5);
    ASSERT(edp_pack7_unpack(a + 2, n - 2, back, sizeof back) == 22 && memcmp(back, sound, 22) == 0);

    for (int i = 0; i < 10; i++) head[i] = (uint8_t)(0x81 + i);
    n = edp_dsyn_put_args(0, EDP_DSYN_PART_HEAD, head, 10, a, sizeof a);
    ASSERT(n == 2 + 12 && a[0] == 0 && a[1] == 16);
    ASSERT(edp_pack7_unpack(a + 2, n - 2, back, sizeof back) == 10 && memcmp(back, head, 10) == 0);

    n = edp_dsyn_put_args(3, EDP_DSYN_PART_FACTORY, head, 1, a, sizeof a);
    ASSERT(n == 2 + 2 && a[0] == 3 && a[1] == 17);
    ASSERT(edp_pack7_unpack(a + 2, n - 2, back, sizeof back) == 1 && back[0] == head[0]);

    /* 非法：kit / part / 长度 / 空指针 / 容量 */
    ASSERT(edp_dsyn_put_args(4, 0, sound, 22, a, sizeof a) == 0);
    ASSERT(edp_dsyn_put_args(0, 18, head, 1, a, sizeof a) == 0);
    ASSERT(edp_dsyn_put_args(0, 0, sound, 21, a, sizeof a) == 0);
    ASSERT(edp_dsyn_put_args(0, EDP_DSYN_PART_HEAD, head, 9, a, sizeof a) == 0);
    ASSERT(edp_dsyn_put_args(0, EDP_DSYN_PART_FACTORY, head, 2, a, sizeof a) == 0);
    ASSERT(edp_dsyn_put_args(0, 0, NULL, 22, a, sizeof a) == 0);
    ASSERT(edp_dsyn_put_args(0, 0, sound, 22, a, 3) == 0);
}

static void test_dsyn_get_reply(void)
{ /* 回复：which, rc, name（ASCIZ ≤8）, pack7(crush, src, 16 × 22B)；完整回复 = 416 参数 */
    uint8_t a[EDP_ARGS_MAX], pack[EDP_DSYN_PACK_LEN];
    static const char name[8] = {'S', 'Y', 'N', '2', ' ', ' ', ' ', ' '};
    edp_dsyn_get_t g, keep;
    edp_frame_t *f;
    size_t n = 0, wire;

    a[n++] = EDP_DSYN_USER + 1;
    a[n++] = 0;
    memcpy(a + n, name, 8); n += 8;
    a[n++] = 0;
    pack[0] = 0x35; /* crush */
    pack[1] = 7;    /* src */
    for (int i = 0; i < (int)(EDP_DSYN_LANES * EDP_DSYN_SOUND_LEN); i++) pack[2 + i] = (uint8_t)(i * 3 + 0x80);
    wire = edp_pack7_pack(pack, sizeof pack, a + n, sizeof a - n);
    ASSERT(wire != 0);
    n += wire;
    ASSERT(n == 416);
    f = mk_frame(EDP_CMD_DSYN_GET, a, n);
    memset(&g, 0xAA, sizeof g);
    ASSERT(edp_dsyn_get_parse(f, &g) && g.which == 65 && g.rc == 0);
    ASSERT(strcmp(g.name, "SYN2    ") == 0 && g.crush == 0x35 && g.src == 7);
    ASSERT(memcmp(g.sound[0], pack + 2, 22) == 0);
    ASSERT(g.sound[15][21] == pack[2 + 15 * 22 + 21]);

    /* 工厂 kit 名短（4 字符 + NUL）：仍解析，长度不是固定 9 */
    n = 0;
    a[n++] = 3; a[n++] = 0;
    memcpy(a + n, "KICK", 4); n += 4;
    a[n++] = 0;
    wire = edp_pack7_pack(pack, sizeof pack, a + n, sizeof a - n);
    ASSERT(wire != 0);
    n += wire;
    f = mk_frame(EDP_CMD_DSYN_GET, a, n);
    ASSERT(edp_dsyn_get_parse(f, &g) && g.which == 3 && strcmp(g.name, "KICK") == 0);

    /* rc 1 = 没有这个 kit：回复只有 which, rc */
    {
        static const uint8_t bad[2] = {127, 1};
        f = mk_frame(EDP_CMD_DSYN_GET, bad, sizeof bad);
        ASSERT(edp_dsyn_get_parse(f, &g) && g.which == 127 && g.rc == 1);
    }
    /* 截断的 pack7 / 名称无 NUL / 非法 which 的取值范围由调用方判：解析只认结构 */
    f = mk_frame(EDP_CMD_DSYN_GET, a, n - 1);
    keep = g;
    ASSERT(!edp_dsyn_get_parse(f, &g) && memcmp(&g, &keep, sizeof g) == 0);
    {
        uint8_t bad_name[64];
        size_t bn = 0;
        bad_name[bn++] = 0; bad_name[bn++] = 0;
        memset(bad_name + bn, 'A', 9); bn += 9; /* 9 个名称字节都没有 0：名称须在 8 字符内结束 */
        bn += edp_pack7_pack(pack, sizeof pack, bad_name + bn, sizeof bad_name - bn);
        f = mk_frame(EDP_CMD_DSYN_GET, bad_name, bn);
        ASSERT(!edp_dsyn_get_parse(f, &g));
    }
    f->cmd = EDP_CMD_DSYN_PUT;
    ASSERT(!edp_dsyn_get_parse(f, &g) && !edp_dsyn_get_parse(NULL, &g) && !edp_dsyn_get_parse(f, NULL));
}

static void test_dsyn_list(void)
{ /* 72：factory count, user count, stored, 32 × 工厂名, 4 ×（用户 kit 名 + src） */
    uint8_t a[400];
    edp_dsyn_list_t l, keep;
    edp_frame_t *f;
    size_t n = 0;

    a[n++] = 32; a[n++] = 4; a[n++] = 1;
    for (int i = 0; i < 32; i++) {
        a[n++] = 'F';
        a[n++] = (uint8_t)('0' + i / 10);
        a[n++] = (uint8_t)('0' + i % 10);
        a[n++] = 0;
    }
    for (int i = 0; i < 4; i++) {
        static const char *const user_names[4] = {"USER1   ", "USER2   ", "USER3   ", "USER4   "};
        memcpy(a + n, user_names[i], 8); n += 8;
        a[n++] = 0;
        a[n++] = (uint8_t)i;
    }
    f = mk_frame(EDP_CMD_DSYN_LIST, a, n);
    memset(&l, 0xAA, sizeof l);
    ASSERT(edp_dsyn_list_parse(f, &l) && l.factory == 32 && l.user == 4 && l.stored == 1);
    ASSERT(strcmp(l.factory_name[0], "F00") == 0 && strcmp(l.factory_name[31], "F31") == 0);
    ASSERT(strcmp(l.user_name[0], "USER1   ") == 0 && l.user_src[0] == 0);
    ASSERT(strcmp(l.user_name[3], "USER4   ") == 0 && l.user_src[3] == 3);
    /* 截断 / 工厂数超上限 / 空出参 */
    keep = l;
    f = mk_frame(EDP_CMD_DSYN_LIST, a, n - 1);
    ASSERT(!edp_dsyn_list_parse(f, &l) && memcmp(&l, &keep, sizeof l) == 0);
    a[0] = EDP_DSYN_FACTORY_KITS + 1;
    f = mk_frame(EDP_CMD_DSYN_LIST, a, n);
    ASSERT(!edp_dsyn_list_parse(f, &l));
    f->cmd = EDP_CMD_DSYN_GET;
    ASSERT(!edp_dsyn_list_parse(f, &l) && !edp_dsyn_list_parse(NULL, &l) && !edp_dsyn_list_parse(f, NULL));
}

static void test_dsyn_put_store_play_reply(void)
{ /* PUT 回复 k, part, rc；STORE 回复 rc；PLAY 回复 k, lane, rc */
    edp_dsyn_put_reply_t put, put_keep;
    edp_dsyn_play_reply_t play;
    edp_frame_t *f;
    uint8_t rc = 0xFF;

    static const uint8_t pa[3] = {3, 16, 0};
    f = mk_frame(EDP_CMD_DSYN_PUT, pa, sizeof pa);
    memset(&put, 0xAA, sizeof put);
    ASSERT(edp_dsyn_put_reply_parse(f, &put) && put.kit == 3 && put.part == 16 && put.rc == 0);
    static const uint8_t pe[3] = {2, 17, 1};
    f = mk_frame(EDP_CMD_DSYN_PUT, pe, sizeof pe);
    ASSERT(edp_dsyn_put_reply_parse(f, &put) && put.rc == 1);
    f->argc = 2;
    put_keep = put;
    ASSERT(!edp_dsyn_put_reply_parse(f, &put) && memcmp(&put, &put_keep, sizeof put) == 0);

    static const uint8_t st[1] = {3};
    f = mk_frame(EDP_CMD_DSYN_STORE, st, sizeof st);
    ASSERT(edp_dsyn_store_parse(f, &rc) && rc == 3);
    f->argc = 0;
    ASSERT(!edp_dsyn_store_parse(f, &rc) && rc == 3 && !edp_dsyn_store_parse(f, NULL));

    static const uint8_t pl[3] = {1, 4, 0};
    f = mk_frame(EDP_CMD_DSYN_PLAY, pl, sizeof pl);
    memset(&play, 0xAA, sizeof play);
    ASSERT(edp_dsyn_play_reply_parse(f, &play) && play.kit == 1 && play.lane == 4 && play.rc == 0);
    f->cmd = EDP_CMD_DSYN_STORE;
    ASSERT(!edp_dsyn_play_reply_parse(f, &play) && !edp_dsyn_play_reply_parse(NULL, &play) &&
           !edp_dsyn_play_reply_parse(f, NULL));
    ASSERT(!edp_dsyn_put_reply_parse(NULL, &put) && !edp_dsyn_put_reply_parse(f, NULL));
}

static void test_fm6(void)
{ /* 5E-4 Task 18：FM6_GET 68 / PUT 69 / LIST 70 / ERASE 71（上游 editor_fm6.c）
   * target 0 轨（0..2）/ 1 银行（0..26）/ 2 工厂（0..7 只读）；128B packed 全 7-bit。 */
    uint8_t packed[EDP_FM6_PACKED], out[2 + EDP_FM6_PACKED], a[4 + EDP_FM6_PACKED];
    uint8_t x;

    ASSERT(EDP_CMD_FM6_GET == 68 && EDP_CMD_FM6_PUT == 69 && EDP_CMD_FM6_LIST == 70 && EDP_CMD_FM6_ERASE == 71);
    for (x = 0; x < EDP_FM6_PACKED; x++) packed[x] = (uint8_t)(x & 0x7F);

    /* GET/PUT 请求参数：target, index（target 边界按轨 / 银行 / 工厂分别判） */
    edp_fm6_target_args(EDP_FM6_TARGET_BANK, 26, out);
    ASSERT(out[0] == EDP_FM6_TARGET_BANK && out[1] == 26);
    ASSERT(edp_fm6_put_args(EDP_FM6_TARGET_TRACK, 2, packed, a, sizeof a) == 2u + EDP_FM6_PACKED);
    ASSERT(a[0] == 0 && a[1] == 2 && memcmp(a + 2, packed, EDP_FM6_PACKED) == 0);
    ASSERT(edp_fm6_put_args(EDP_FM6_TARGET_BANK, 26, packed, a, sizeof a) != 0);
    ASSERT(edp_fm6_put_args(EDP_FM6_TARGET_FACTORY, 7, packed, a, sizeof a) != 0);
    ASSERT(edp_fm6_put_args(EDP_FM6_TARGET_TRACK, 3, packed, a, sizeof a) == 0);   /* 鼓轨没有 patch */
    ASSERT(edp_fm6_put_args(EDP_FM6_TARGET_BANK, 27, packed, a, sizeof a) == 0);
    ASSERT(edp_fm6_put_args(EDP_FM6_TARGET_FACTORY, 8, packed, a, sizeof a) == 0);
    ASSERT(edp_fm6_put_args(3, 0, packed, a, sizeof a) == 0 && edp_fm6_put_args(0, 0, NULL, a, sizeof a) == 0 &&
           edp_fm6_put_args(0, 0, packed, NULL, sizeof a) == 0 &&
           edp_fm6_put_args(0, 0, packed, a, 2u + EDP_FM6_PACKED - 1u) == 0);
    packed[0] = 0x80;                                                              /* 非 7-bit：拒绝 */
    ASSERT(edp_fm6_put_args(0, 0, packed, a, sizeof a) == 0);
    packed[0] = 0x7F;
    edp_fm6_erase_args(26, out);
    ASSERT(out[0] == 26);

    /* GET 回复：target, index, rc, [128B]；rc ≠ 0 只有前三项 */
    {
        edp_fm6_get_t g;
        edp_frame_t *f;
        uint8_t ga[3 + EDP_FM6_PACKED];
        ga[0] = EDP_FM6_TARGET_BANK;
        ga[1] = 5;
        ga[2] = 0;
        for (x = 0; x < EDP_FM6_PACKED; x++) ga[3 + x] = (uint8_t)(x ^ 0x55);
        f = mk_frame(EDP_CMD_FM6_GET, ga, sizeof ga);
        memset(&g, 0xAA, sizeof g);
        ASSERT(edp_fm6_get_parse(f, &g) && g.target == 1 && g.index == 5 && g.rc == 0 && g.has_patch &&
               memcmp(g.patch, ga + 3, EDP_FM6_PACKED) == 0);
        ga[2] = 2; /* 空槽 */
        f = mk_frame(EDP_CMD_FM6_GET, ga, 3);
        ASSERT(edp_fm6_get_parse(f, &g) && g.rc == 2 && !g.has_patch);
        ga[2] = 0;
        f = mk_frame(EDP_CMD_FM6_GET, ga, 3 + EDP_FM6_PACKED - 1u); /* rc 0 但负载缺一字节 */
        ASSERT(!edp_fm6_get_parse(f, &g));
        ASSERT(!edp_fm6_get_parse(NULL, &g) && !edp_fm6_get_parse(f, NULL));
    }

    /* PUT 回复：target, index, rc */
    {
        edp_fm6_put_reply_t p, keep;
        edp_frame_t *f;
        static const uint8_t pa[3] = {EDP_FM6_TARGET_BANK, 26, 3};
        f = mk_frame(EDP_CMD_FM6_PUT, pa, sizeof pa);
        memset(&p, 0xAA, sizeof p);
        ASSERT(edp_fm6_put_reply_parse(f, &p) && p.target == 1 && p.index == 26 && p.rc == 3);
        keep = p;
        f->argc = 2;
        ASSERT(!edp_fm6_put_reply_parse(f, &p) && memcmp(&p, &keep, sizeof p) == 0);
        ASSERT(!edp_fm6_put_reply_parse(NULL, &p) && !edp_fm6_put_reply_parse(f, NULL));
    }

    /* ERASE 回复：index, rc */
    {
        edp_fm6_erase_reply_t e, keep;
        edp_frame_t *f;
        static const uint8_t ea[2] = {7, 1};
        f = mk_frame(EDP_CMD_FM6_ERASE, ea, sizeof ea);
        memset(&e, 0xAA, sizeof e);
        ASSERT(edp_fm6_erase_reply_parse(f, &e) && e.index == 7 && e.rc == 1);
        keep = e;
        f->argc = 1;
        ASSERT(!edp_fm6_erase_reply_parse(f, &e) && memcmp(&e, &keep, sizeof e) == 0);
        ASSERT(!edp_fm6_erase_reply_parse(NULL, &e) && !edp_fm6_erase_reply_parse(f, NULL));
    }

    /* LIST 回复：factory 数, bank 数, 每槽 used +（used 时 ASCIZ ≤10）名字 */
    {
        edp_fm6_list_t l;
        edp_frame_t *f;
        uint8_t la[2 + EDP_FM6_FACTORY_SLOTS * 12 + EDP_FM6_BANK_SLOTS];
        size_t n = 0;
        la[n++] = EDP_FM6_FACTORY_SLOTS;
        la[n++] = EDP_FM6_BANK_SLOTS;
        for (x = 0; x < EDP_FM6_FACTORY_SLOTS; x++) {
            char nm[4] = {'F', (char)('1' + x), 0};
            la[n++] = 1;
            la[n++] = (uint8_t)nm[0];
            la[n++] = (uint8_t)nm[1];
            la[n++] = 0;
        }
        for (x = 0; x < EDP_FM6_BANK_SLOTS; x++) {
            if (x == 1 || x == 20) {
                la[n++] = 0; /* 空槽：只有一个 used 字节 */
            } else {
                la[n++] = 1;
                la[n++] = 'B';
                la[n++] = (uint8_t)('a' + (x % 26));
                la[n++] = 0;
            }
        }
        f = mk_frame(EDP_CMD_FM6_LIST, la, n);
        memset(&l, 0xAA, sizeof l);
        ASSERT(edp_fm6_list_parse(f, &l) && l.factory == EDP_FM6_FACTORY_SLOTS && l.bank == EDP_FM6_BANK_SLOTS);
        ASSERT(l.slot[0].used && strcmp(l.slot[0].name, "F1") == 0 && l.slot[7].used &&
               strcmp(l.slot[7].name, "F8") == 0);
        ASSERT(l.slot[EDP_FM6_FACTORY_SLOTS + 0].used && strcmp(l.slot[EDP_FM6_FACTORY_SLOTS + 0].name, "Ba") == 0);
        ASSERT(!l.slot[EDP_FM6_FACTORY_SLOTS + 1].used && !l.slot[EDP_FM6_FACTORY_SLOTS + 20].used);
        ASSERT(l.slot[EDP_FM6_FACTORY_SLOTS + 26].used);
        /* 名称须在 10 字符内以 0 结尾；超长 / 截断 ⇒ false */
        n = 2;
        la[n++] = 1;
        for (x = 0; x < 11; x++) la[n++] = 'A';
        f = mk_frame(EDP_CMD_FM6_LIST, la, n);
        ASSERT(!edp_fm6_list_parse(f, &l));
        f = mk_frame(EDP_CMD_FM6_LIST, la, 1);
        ASSERT(!edp_fm6_list_parse(f, &l) && !edp_fm6_list_parse(NULL, &l) && !edp_fm6_list_parse(f, NULL));
    }
}

static void test_bk_song(void)
{ /* 设置对象（id 1）字节 48..83 = arr_config_t：count, loop, 2 保留, 16 × {section, bars}（project.c _Static_assert） */
    uint8_t obj[EDP_BK_SONG_OFF + EDP_BK_SONG_SIZE] = {0}, slice[EDP_BK_SONG_SIZE], obj2[sizeof obj];
    edp_bk_song_t song, back;
    obj[0] = 0x33; obj[1] = 0x52; obj[2] = 0x45; obj[3] = 0x50;      /* "PER3" 小端 */
    obj[EDP_BK_SONG_OFF] = 3; obj[EDP_BK_SONG_OFF + 1] = 1;
    obj[EDP_BK_SONG_OFF + 2] = 7; obj[EDP_BK_SONG_OFF + 3] = 9;      /* 保留字节：解包忽略 */
    for (int i = 0; i < EDP_ARR_STEPS; i++) {
        obj[EDP_BK_SONG_OFF + 4 + 2 * i] = (uint8_t)(i % 4);
        obj[EDP_BK_SONG_OFF + 5 + 2 * i] = (uint8_t)(i + 1);
    }
    memset(&song, 0xAA, sizeof song);
    ASSERT(edp_bk_song_decode(obj, sizeof obj, &song) && song.count == 3 && song.loop == 1);
    ASSERT(song.entry[0].scene == 0 && song.entry[0].bars == 1);
    ASSERT(song.entry[15].scene == 3 && song.entry[15].bars == 16);
    ASSERT(!edp_bk_song_decode(obj, sizeof obj - 1, &song));
    ASSERT(!edp_bk_song_decode(NULL, sizeof obj, &song) && !edp_bk_song_decode(obj, sizeof obj, NULL));
    song.count = EDP_ARR_STEPS; song.loop = 0;
    for (int i = 0; i < EDP_ARR_STEPS; i++) {
        song.entry[i].scene = (uint8_t)((i * 3) % 4);
        song.entry[i].bars = (uint8_t)(64 - i);
    }
    edp_bk_song_encode(slice, &song);
    ASSERT(slice[0] == EDP_ARR_STEPS && slice[1] == 0 && slice[2] == 0 && slice[3] == 0);
    ASSERT(slice[4] == 0 && slice[5] == 64 && slice[34] == 1 && slice[35] == 49);    /* entry 15：scene 45 % 4 = 1，bars 64 − 15 */
    memcpy(obj2 + EDP_BK_SONG_OFF, slice, EDP_BK_SONG_SIZE);
    memset(&back, 0, sizeof back);
    ASSERT(edp_bk_song_decode(obj2, sizeof obj2, &back) && memcmp(&back, &song, sizeof song) == 0);
}

static void test_device_vectors(void)
{ /* 真机原始回复（FM-1 SLOOP 2.8.5 / proto 12，只读抓取，docs/dev/verify/5-pd0-2026-12-04/task-0-measure.log 与
 * task-0-stepdump.log 的 R / Q / X / T 行 = 回复 args 的原字节）：钉住 argc 与字段拆分 */
    edp_frame_t *f, fr;
    edp_step_t st;
    edp_drum_step_t d;
    edp_micro_t m;
    edp_fill_t fl;
    edp_lock_t l;
    /* TRACK_STEP 轨 0 步 0：四音和弦 53/57/60/64，力度 96（argc 13，track 回显在前） */
    static const uint8_t chord[13] = {0x00, 0x00, 0x04, 0x35, 0x39, 0x3C, 0x40, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00};
    f = mk_frame(EDP_CMD_TRACK_STEP, chord, sizeof chord);
    ASSERT(edp_step_parse(f, &st) && st.has_track && st.track == 0 && st.idx == 0 && st.n == 4);
    ASSERT(st.note[0] == 53 && st.note[1] == 57 && st.note[2] == 60 && st.note[3] == 64);
    ASSERT(st.time == EDP_ST_NOTE && st.flags == 0 && st.vel == 96 && st.lvl == 0 && st.rat == 0);
    /* 鼓轨经 TRACK_STEP：前 4 个开着的 lane 投成 GM 音高 36 / 42，力度 100，lvl/hi/rat 0 */
    static const uint8_t drum_old[13] = {0x03, 0x00, 0x02, 0x24, 0x2A, 0x00, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00};
    f = mk_frame(EDP_CMD_TRACK_STEP, drum_old, sizeof drum_old);
    ASSERT(edp_step_parse(f, &st) && st.track == 3 && st.idx == 0 && st.n == 2 && st.note[0] == 36 && st.note[1] == 42);
    ASSERT(st.time == EDP_ST_NOTE && st.flags == 0 && st.vel == 100 && st.lvl == 0 && st.rat == 0);
    static const uint8_t drum_rest[13] = {0x03, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
    f = mk_frame(EDP_CMD_TRACK_STEP, drum_rest, sizeof drum_rest);
    ASSERT(edp_step_parse(f, &st) && st.track == 3 && st.idx == 16 && st.n == 0 && st.time == EDP_ST_REST);
    /* STEP_GET（选中轨 2）步 2：单音 76，力度 96（argc 12） */
    static const uint8_t note[12] = {0x02, 0x01, 0x4C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00};
    f = mk_frame(EDP_CMD_STEP_GET, note, sizeof note);
    ASSERT(edp_step_parse(f, &st) && st.cmd == EDP_CMD_STEP_GET && !st.has_track && st.idx == 2 && st.n == 1);
    ASSERT(st.note[0] == 76 && st.time == EDP_ST_NOTE && st.vel == 96);
    /* DRUM_STEP 步 0 / 4 / 15：on = 0x0011 / 0x0014 / 0x0020，lvl / rat 全 0（argc 14） */
    static const uint8_t ds0[14] = {0x00, 0x11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t ds4[14] = {0x04, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t ds15[14] = {0x0F, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    f = mk_frame(EDP_CMD_DRUM_STEP, ds0, sizeof ds0);
    ASSERT(edp_drum_step_parse(f, &d) && d.idx == 0 && d.on == 0x0011 && edp_drum_lvl(&d, 0) == EDP_LV_NORM && edp_drum_lvl(&d, 4) == EDP_LV_NORM);
    f = mk_frame(EDP_CMD_DRUM_STEP, ds4, sizeof ds4);
    ASSERT(edp_drum_step_parse(f, &d) && d.idx == 4 && d.on == 0x0014);
    f = mk_frame(EDP_CMD_DRUM_STEP, ds15, sizeof ds4);
    ASSERT(edp_drum_step_parse(f, &d) && d.idx == 15 && d.on == 0x0020);
    /* MICRO_GET 轨 2：track + 64 × 0x40（全在网格上，argc 65）；FILL_GET：track + 19 × 0（argc 20）；LOCK_GET：02 00（无锁） */
    uint8_t ex[1 + EDP_NSTEP_MAX] = {2};
    memset(ex + 1, 0x40, EDP_NSTEP_MAX);
    f = mk_frame(EDP_CMD_MICRO_GET, ex, sizeof ex);
    ASSERT(f->argc == 65 && edp_micro_parse(f, &m) && m.track == 2 && m.nudge == 0);
    for (int i = 0; i < EDP_NSTEP_MAX; i++) ASSERT(m.all[i] == 0);
    uint8_t fe[20] = {2};
    f = mk_frame(EDP_CMD_FILL_GET, fe, sizeof fe);
    ASSERT(f->argc == 20 && edp_fill_parse(f, &fl) && fl.track == 2 && fl.cond == 0);
    for (int i = 0; i < EDP_NSTEP_MAX; i++) ASSERT(edp_fill_cond(&fl, i) == EDP_FC_NORM);
    static const uint8_t le[2] = {2, 0};
    f = mk_frame(EDP_CMD_LOCK_GET, le, sizeof le);
    ASSERT(edp_lock_parse(f, &l) && l.track == 2 && l.n == 0);
    (void)fr;
}

int main(void)
{
    run("v14", test_v14);
    run("frame_build", test_frame_build);
    run("frame_parse", test_frame_parse);
    run("frame_limits", test_frame_limits);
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
    run("step", test_step);
    run("track_step", test_track_step);
    run("step_args", test_step_args);
    run("drum_step", test_drum_step);
    run("drum_step_args", test_drum_step_args);
    run("lock_get", test_lock_get);
    run("lock_set", test_lock_set);
    run("micro", test_micro);
    run("fill", test_fill);
    run("bk", test_bk);
    run("bk_song", test_bk_song);
    run("smp_args", test_smp_args);
    run("smp_reply", test_smp_reply);
    run("smp_info", test_smp_info);
    run("dsyn_args", test_dsyn_args);
    run("dsyn_get_reply", test_dsyn_get_reply);
    run("dsyn_list", test_dsyn_list);
    run("dsyn_put_store_play_reply", test_dsyn_put_store_play_reply);
    run("fm6", test_fm6);
    run("device_vectors", test_device_vectors);

    printf("EDITOR PROTO TEST %s (%d/%d)\n", g_failed ? "FAILED" : "PASSED", g_total - g_failed, g_total);
    return g_failed ? 1 : 0;
}
