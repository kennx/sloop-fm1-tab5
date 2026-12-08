/*
 * sloop-fm1-tab5 — SLOOP 编辑器协议帧编解码（规则同上游 firmware/src/editor.c，见 editor_proto.h）
 */
#include <string.h>

#include "editor_proto.h"

#define EDP_SYSEX_START 0xF0
#define EDP_SYSEX_END   0xF7

static int32_t clamp32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void edp_v14_enc(int16_t v, uint8_t out[2])
{
    uint32_t u = (uint32_t)(clamp32(v, -8192, 8191) + 8192);
    out[0] = (uint8_t)(u & 0x7Fu);
    out[1] = (uint8_t)((u >> 7) & 0x7Fu);
}

int16_t edp_v14_dec(uint8_t lo, uint8_t hi)
{
    return (int16_t)((int32_t)((uint32_t)(lo & 0x7Fu) | (uint32_t)(hi & 0x7Fu) << 7) - 8192);
}

size_t edp_frame_build(uint8_t cmd, const uint8_t *args, size_t nargs, uint8_t *out, size_t cap)
{
    size_t i, len = nargs + 6;

    if (cap < len || cmd > 0x7Fu) {
        return 0;
    }
    for (i = 0; i < nargs; i++) {
        if (args[i] > 0x7Fu) {
            return 0;
        }
    }
    out[0] = EDP_SYSEX_START;
    out[1] = 0x7D;
    out[2] = 0x46;
    out[3] = 0x4C;
    out[4] = cmd;
    if (nargs) {
        memcpy(out + 5, args, nargs);
    }
    out[len - 1] = EDP_SYSEX_END;
    return len;
}

bool edp_frame_parse(const uint8_t *raw, size_t len, edp_frame_t *out)
{
    size_t i;
    if (!raw || !out || len < 6 || len - 6 > EDP_ARGS_MAX) {
        return false;
    }
    if (raw[0] != EDP_SYSEX_START || raw[1] != 0x7D || raw[2] != 0x46 || raw[3] != 0x4C ||
        raw[len - 1] != EDP_SYSEX_END) {
        return false;
    }
    for (i = 1; i < len - 1; i++) {     /* 首尾之外必须是 7 位数据字节 */
        if (raw[i] >= 0x80u) {
            return false;
        }
    }
    out->cmd = raw[4];
    out->argc = (uint16_t)(len - 6);
    memcpy(out->args, raw + 5, len - 6);
    return true;
}

bool edp_cmd_is_push(uint8_t cmd)
{
    return cmd == EDP_CMD_CHANGED || cmd == EDP_CMD_RELOAD || cmd == EDP_CMD_STEP_CHANGED ||
           cmd == EDP_CMD_TRACK_CHANGED;
}

/* 读一个 0 结尾的串（上游 ed_str 的发送侧：最多 max 字符再跟一个 0）；越界或缺结尾 0 返回 false */
static bool rd_str(const uint8_t *a, size_t argc, size_t *pos, char *dst, size_t max)
{
    size_t n = 0;

    while (*pos < argc && a[*pos] != 0) {
        if (n == max) {
            return false;
        }
        dst[n++] = (char)a[(*pos)++];
    }
    if (*pos == argc) {
        return false;
    }
    (*pos)++;
    dst[n] = '\0';
    return true;
}

bool edp_info_parse(const edp_frame_t *reply, edp_info_t *out)
{
    edp_info_t info;
    size_t pos = 0, i;

    if (!out || !reply || reply->cmd != EDP_CMD_INFO) {
        return false;
    }
    if (!rd_str(reply->args, reply->argc, &pos, info.version, sizeof info.version - 1)) {
        return false;
    }
    if (reply->argc - pos < 5) {
        return false;
    }
    info.nengines = reply->args[pos];
    info.p_count = reply->args[pos + 1];
    info.g_count = reply->args[pos + 2];
    info.nstep = reply->args[pos + 3];
    info.pe0 = reply->args[pos + 4];
    pos += 5;
    if (info.nengines > EDP_NENGINES_MAX) {
        return false;
    }
    for (i = 0; i < info.nengines; i++) {
        if (!rd_str(reply->args, reply->argc, &pos, info.engines[i], sizeof info.engines[i] - 1)) {
            return false;
        }
    }
    if (reply->argc - pos < 2) {
        return false;
    }
    info.ntrk = reply->args[pos];
    info.proto = reply->args[pos + 1];
    *out = info;
    return true;
}

/* 读一串 v14（LSB first）；pos 已由调用方按 argc 校验过 */
static void rd_v14s(const uint8_t *a, size_t pos, int16_t *dst, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        dst[i] = edp_v14_dec(a[pos + 2u * i], a[pos + 2u * i + 1u]);
    }
}

bool edp_dump_parse(const edp_frame_t *reply, uint8_t p_count, uint8_t g_count, edp_dump_t *out)
{ /* editor.c ED_DUMP：engine, preset, p_count × v14（选中轨）, g_count × v14 */
    edp_dump_t d;

    if (!reply || !out || reply->cmd != EDP_CMD_DUMP || p_count > EDP_P_COUNT_MAX ||
        g_count > EDP_G_COUNT_MAX) {
        return false;
    }
    if (reply->argc < 2u + 2u * (p_count + g_count)) {
        return false;
    }
    d.engine = reply->args[0];
    d.preset = reply->args[1];
    d.p_count = p_count;
    d.g_count = g_count;
    rd_v14s(reply->args, 2, d.p, p_count);
    rd_v14s(reply->args, 2u + 2u * p_count, d.g, g_count);
    *out = d;
    return true;
}

bool edp_track_dump_parse(const edp_frame_t *reply, uint8_t p_count, edp_track_dump_t *out)
{ /* editor.c ED_TRACK_DUMP：track, engine, preset, p_count × v14 */
    edp_track_dump_t d;

    if (!reply || !out || reply->cmd != EDP_CMD_TRACK_DUMP || p_count > EDP_P_COUNT_MAX ||
        reply->argc < 3u + 2u * p_count) {
        return false;
    }
    d.track = reply->args[0];
    d.engine = reply->args[1];
    d.preset = reply->args[2];
    d.p_count = p_count;
    rd_v14s(reply->args, 3, d.p, p_count);
    *out = d;
    return true;
}

bool edp_track_mix_parse(const edp_frame_t *reply, edp_track_mix_t *out)
{ /* editor.c ED_TRACK_MIX：track, level v14, mute（0/1） */
    if (!reply || !out || reply->cmd != EDP_CMD_TRACK_MIX || reply->argc < 4u) {
        return false;
    }
    out->track = reply->args[0];
    out->level = edp_v14_dec(reply->args[1], reply->args[2]);
    out->mute = reply->args[3];
    return true;
}

bool edp_desc_parse(const edp_frame_t *reply, edp_desc_t *out)
{ /* editor.c ED_DESC：scope, id, fmt, min, max, def（v14 各 2）, label, unit, 枚举名 × min(max − min + 1, 64) */
    edp_desc_t d;
    size_t pos = 9, i;
    int32_t span = 0;

    if (!reply || !out || reply->cmd != EDP_CMD_DESC || reply->argc < 9u) {
        return false;
    }
    d.scope = reply->args[0];
    d.id = reply->args[1];
    d.fmt = reply->args[2];
    d.min = edp_v14_dec(reply->args[3], reply->args[4]);
    d.max = edp_v14_dec(reply->args[5], reply->args[6]);
    d.def = edp_v14_dec(reply->args[7], reply->args[8]);
    if (d.fmt == EDP_FMT_ENUM) {
        span = (int32_t)d.max - d.min + 1;
        if (span > EDP_ENUM_NAMES_MAX) span = EDP_ENUM_NAMES_MAX;
    }
    if (span < 0) span = 0;
    if (!rd_str(reply->args, reply->argc, &pos, d.label, sizeof d.label - 1) ||
        !rd_str(reply->args, reply->argc, &pos, d.unit, sizeof d.unit - 1)) {
        return false;
    }
    for (i = 0; i < (size_t)span; i++) {
        if (!rd_str(reply->args, reply->argc, &pos, d.names[i], sizeof d.names[i] - 1)) {
            return false;
        }
    }
    d.n_names = (uint8_t)span;
    *out = d;
    return true;
}

bool edp_live_parse(const edp_frame_t *reply, edp_live_t *out)
{ /* editor_live.c：op 回显，flags, flags2, BPM v14, 段/请求段/链/混音/选中轨/效果/CPU/song（各 1），每轨 step,len,meter，
   * master, THROW, 16 鼓 (tune+8)|(decay+4)<<4 */
    const uint8_t *a;
    edp_live_t l;
    size_t i;

    if (!reply || !out || reply->cmd != EDP_CMD_LIVE || reply->argc < EDP_LIVE_ARGC) {
        return false;
    }
    a = reply->args;
    l.op = a[0];
    l.flags = a[1];
    l.flags2 = a[2];
    l.bpm = edp_v14_dec(a[3], a[4]);
    l.section = (int8_t)(a[5] - 1);
    l.asked = (int8_t)(a[6] - 1);
    l.chain_n = a[7];
    l.chain_i = a[8];
    l.mutes = a[9];
    l.solos = a[10];
    l.recs = a[11];
    l.sel = a[12];
    l.punch = (int8_t)(a[13] - 1);
    l.cpu = a[14];
    l.song_entry = a[15];
    l.song_entries = a[16];
    l.song_bar = a[17];
    l.song_bars = a[18];
    l.stored = a[19];
    for (i = 0; i < EDP_NTRK; i++) {
        l.step[i] = a[20u + 3u * i];
        l.len[i] = a[21u + 3u * i];
        l.meter[i] = a[22u + 3u * i];
    }
    l.master = a[32];
    l.throws = a[33];
    for (i = 0; i < 16u; i++) {
        l.drum_tune[i] = (int8_t)((a[34u + i] & 0x0Fu) - 8);
        l.drum_decay[i] = (int8_t)((a[34u + i] >> 4) - 4);
    }
    *out = l;
    return true;
}

bool edp_push_parse(const edp_frame_t *push, edp_push_t *out)
{ /* editor.c ed_sync：CHANGED/TRACK_CHANGED scope|track, id, v14；RELOAD engine, preset, sel；STEP_CHANGED index, sel
   * （后两条的 sel 是 v3 追加字节：可缺） */
    edp_push_t p;
    uint8_t cmd;
    size_t need;

    if (!push || !out || !edp_cmd_is_push(push->cmd)) {
        return false;
    }
    cmd = push->cmd;
    p.cmd = cmd;
    p.a0 = push->args[0];
    if (cmd == EDP_CMD_RELOAD || cmd == EDP_CMD_STEP_CHANGED) {
        need = cmd == EDP_CMD_RELOAD ? 2u : 1u;
        if (push->argc < need) {
            return false;
        }
        p.a1 = cmd == EDP_CMD_RELOAD ? push->args[1] : 0u;
        p.value = 0;
        p.has_track = push->argc > need;
        p.track = p.has_track ? push->args[need] : 0u;
    } else {
        if (push->argc < 4u) {
            return false;
        }
        p.a1 = push->args[1];
        p.value = edp_v14_dec(push->args[2], push->args[3]);
        p.has_track = false;
        p.track = 0;
    }
    *out = p;
    return true;
}

/* 每组最多 7 个数据字节，前面加 1 个高位字节 */
static size_t pack7_len(size_t n)
{
    return n + (n + 6) / 7;
}

size_t edp_pack7_pack(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    size_t need = pack7_len(n), i = 0, o = 0;

    if (cap < need) {
        return 0;
    }
    while (i < n) {
        size_t k = n - i < 7 ? n - i : 7, j;
        uint8_t m = 0;

        for (j = 0; j < k; j++) {
            m |= (uint8_t)((in[i + j] >> 7) << j);
        }
        out[o++] = m;
        for (j = 0; j < k; j++) {
            out[o++] = in[i + j] & 0x7Fu;
        }
        i += k;
    }
    return need;
}

size_t edp_pack7_unpack(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    size_t total = 0, i = 0, o = 0;

    while (i < n) {                       /* 先数解包后的字节数，容量不足就不写 */
        size_t k = n - i - 1 < 7 ? n - i - 1 : 7;
        total += k;
        i += k + 1;
    }
    if (cap < total) {
        return 0;
    }
    i = 0;
    while (i < n) {
        uint8_t m = in[i++];
        size_t k = n - i < 7 ? n - i : 7, j;

        for (j = 0; j < k; j++) {
            out[o++] = (uint8_t)((in[i + j] & 0x7Fu) | ((((uint32_t)m >> j) & 1u) << 7));
        }
        i += k;
    }
    return total;
}

void edp_u35_enc(uint32_t v, uint8_t out[5])
{
    uint32_t i;

    for (i = 0; i < 5u; i++) {
        out[i] = (uint8_t)((v >> (7u * i)) & 0x7Fu);
    }
}

uint32_t edp_u35_dec(const uint8_t in[5])
{
    uint32_t v = 0, i;

    for (i = 0; i < 5u; i++) {
        v |= (uint32_t)(in[i] & 0x7Fu) << (7u * i);
    }
    return v;
}

/* ---- 5D-0：步 / 锁 / 微调 / 填充 / 备份（editor.c ed_step_out / ed_step_in / ED_DRUM_STEP / ED_LOCK_* / ED_MICRO_* /
 * ED_FILL_* / ed_backup）。回复里的下标、轨号、rc、cond 都是设备已钳位的值，照原值换算 */

bool edp_step_parse(const edp_frame_t *reply, edp_step_t *out)
{ /* [track,] idx, n, note0..3, time, flags, vel, lvl, hi, rat：hi 位 0 = lvl 位 7，位 1 = rat 位 7 */
    edp_step_t s;
    const uint8_t *a;
    size_t off;

    if (!reply || !out) {
        return false;
    }
    if (reply->cmd == EDP_CMD_TRACK_STEP) {
        off = 1;
    } else if (reply->cmd != EDP_CMD_STEP_GET && reply->cmd != EDP_CMD_STEP_SET) {
        return false;
    } else {
        off = 0;
    }
    if (reply->argc < off + 12u) {
        return false;
    }
    a = reply->args;
    s.cmd = reply->cmd;
    s.has_track = off != 0;
    s.track = off ? a[0] : 0u;
    s.idx = a[off];
    s.n = a[off + 1u];
    memcpy(s.note, a + off + 2u, 4);
    s.time = a[off + 6u];
    s.flags = a[off + 7u];
    s.vel = a[off + 8u];
    s.lvl = (uint8_t)((a[off + 9u] & 0x7Fu) | ((a[off + 10u] & 1u) << 7));
    s.rat = (uint8_t)((a[off + 11u] & 0x7Fu) | (((a[off + 10u] >> 1) & 1u) << 7));
    *out = s;
    return true;
}

bool edp_drum_step_parse(const edp_frame_t *reply, edp_drum_step_t *out)
{ /* idx, on（3 × 7 位，共 16 位）, lvl（5）, rat（5） */
    edp_drum_step_t d;
    const uint8_t *a;

    if (!reply || !out || reply->cmd != EDP_CMD_DRUM_STEP || reply->argc < 14u) {
        return false;
    }
    a = reply->args;
    d.idx = a[0];
    d.on = (uint16_t)((uint32_t)a[1] | (uint32_t)a[2] << 7 | (uint32_t)(a[3] & 3u) << 14);
    d.lvl = edp_u35_dec(a + 4);
    d.rat = edp_u35_dec(a + 9);
    *out = d;
    return true;
}

uint8_t edp_drum_lvl(const edp_drum_step_t *step, uint8_t lane)
{
    return (uint8_t)((step->lvl >> (2u * (lane & 15u))) & 3u);
}

uint8_t edp_drum_rat(const edp_drum_step_t *step, uint8_t lane)
{
    return (uint8_t)((step->rat >> (2u * (lane & 15u))) & 3u);
}

bool edp_lock_parse(const edp_frame_t *reply, edp_lock_t *out)
{ /* LOCK_GET：track, n, n × (step, param, v14)；LOCK_SET：track, step, param, rc, has, v14 */
    edp_lock_t l;
    const uint8_t *a;
    size_t i;

    if (!reply || !out || (reply->cmd != EDP_CMD_LOCK_GET && reply->cmd != EDP_CMD_LOCK_SET)) {
        return false;
    }
    memset(&l, 0, sizeof l);
    l.cmd = reply->cmd;
    a = reply->args;
    if (reply->cmd == EDP_CMD_LOCK_GET) {
        if (reply->argc < 2u || a[1] > EDP_NLOCK_MAX) {
            return false;
        }
        l.track = a[0];
        l.n = a[1];
        if (reply->argc < 2u + 4u * l.n) {
            return false;
        }
        for (i = 0; i < l.n; i++) {
            l.lock[i].step = a[2u + 4u * i];
            l.lock[i].param = a[3u + 4u * i];
            l.lock[i].val = edp_v14_dec(a[4u + 4u * i], a[5u + 4u * i]);
        }
    } else {                                              /* track, step, param, rc, has, v14 = 7 字节 */
        if (reply->argc < 7u) {
            return false;
        }
        l.track = a[0];
        l.step = a[1];
        l.param = a[2];
        l.rc = a[3];
        l.has = a[4] != 0u;
        l.val = edp_v14_dec(a[5], a[6]);
    }
    *out = l;
    return true;
}

bool edp_micro_parse(const edp_frame_t *reply, edp_micro_t *out)
{ /* MICRO_GET：track, NSTEP × (nudge + 64)；MICRO_SET：track, step, nudge + 64 */
    edp_micro_t m;
    size_t i;

    if (!reply || !out || (reply->cmd != EDP_CMD_MICRO_GET && reply->cmd != EDP_CMD_MICRO_SET)) {
        return false;
    }
    memset(&m, 0, sizeof m);
    m.cmd = reply->cmd;
    if (reply->cmd == EDP_CMD_MICRO_GET) {
        if (reply->argc < 1u + EDP_NSTEP_MAX) {
            return false;
        }
        m.track = reply->args[0];
        for (i = 0; i < EDP_NSTEP_MAX; i++) {
            m.all[i] = (int8_t)(reply->args[1u + i] - 64);
        }
    } else {
        if (reply->argc < 3u) {
            return false;
        }
        m.track = reply->args[0];
        m.step = reply->args[1];
        m.nudge = (int8_t)(reply->args[2] - 64);
    }
    *out = m;
    return true;
}

bool edp_fill_parse(const edp_frame_t *reply, edp_fill_t *out)
{ /* FILL_GET：track, pack7(16 字节 = 19)；FILL_SET：track, step, cond */
    edp_fill_t f;
    static const size_t wire = EDP_FILL_BYTES + (EDP_FILL_BYTES + 6u) / 7u;

    if (!reply || !out || (reply->cmd != EDP_CMD_FILL_GET && reply->cmd != EDP_CMD_FILL_SET)) {
        return false;
    }
    memset(&f, 0, sizeof f);
    f.cmd = reply->cmd;
    if (reply->cmd == EDP_CMD_FILL_GET) {
        if (reply->argc < 1u + wire || edp_pack7_unpack(reply->args + 1, wire, f.raw, EDP_FILL_BYTES) != EDP_FILL_BYTES) {
            return false;
        }
        f.track = reply->args[0];
    } else {
        if (reply->argc < 3u) {
            return false;
        }
        f.track = reply->args[0];
        f.step = reply->args[1];
        f.cond = reply->args[2];
    }
    *out = f;
    return true;
}

uint8_t edp_fill_cond(const edp_fill_t *fill, uint8_t step)
{
    return (uint8_t)((fill->raw[(step & (EDP_NSTEP_MAX - 1u)) / 4u] >> (2u * (step % 4u))) & 3u);
}

bool edp_bk_parse(const edp_frame_t *reply, edp_bk_t *out)
{ /* BK_LIST：rc, count, count × (id, len u35, crc u35)；BK_GET：id, rc, off u35, count 2×7, pack7；BK_PUT：op, id, rc */
    edp_bk_t b;
    const uint8_t *a;
    size_t i;

    if (!reply || !out) {
        return false;
    }
    memset(&b, 0, sizeof b);
    b.cmd = reply->cmd;
    a = reply->args;
    switch (reply->cmd) {
    case EDP_CMD_BK_LIST:
        if (reply->argc < 2u || a[1] > EDP_BK_OBJ_MAX) {
            return false;
        }
        b.list.rc = a[0];
        b.list.count = a[1];
        if (reply->argc < 2u + 11u * b.list.count) {
            return false;
        }
        for (i = 0; i < b.list.count; i++) {
            b.list.obj[i].id = a[2u + 11u * i];
            b.list.obj[i].len = edp_u35_dec(a + 3u + 11u * i);
            b.list.obj[i].crc = edp_u35_dec(a + 8u + 11u * i);
        }
        break;
    case EDP_CMD_BK_GET:
        if (reply->argc < 9u) {
            return false;
        }
        b.get.id = a[0];
        b.get.rc = a[1];
        b.get.off = edp_u35_dec(a + 2);
        if (b.get.rc == 0u) {                              /* rc ≠ 0：设备把 count 发 0、不带数据 */
            uint16_t count = (uint16_t)((uint32_t)a[7] | (uint32_t)a[8] << 7);
            size_t wire;

            if (count > EDP_BK_CHUNK_MAX) {
                return false;
            }
            wire = count + (count + 6u) / 7u;
            if (reply->argc < 9u + wire) {
                return false;
            }
            b.get.count = count;
            b.get.data_len = edp_pack7_unpack(a + 9, wire, b.get.data, sizeof b.get.data);
        }
        break;
    case EDP_CMD_BK_PUT:
        if (reply->argc < 3u) {
            return false;
        }
        b.put.op = a[0];
        b.put.id = a[1];
        b.put.rc = a[2];
        break;
    default:
        return false;
    }
    *out = b;
    return true;
}

bool edp_bk_song_decode(const uint8_t *data, size_t len, edp_bk_song_t *out)
{ /* arr_config_t：count, loop, 2 保留, 16 × {section, bars}（project.c：偏移 48、长 36） */
    edp_bk_song_t s;
    const uint8_t *a;
    size_t i;

    if (!data || !out || len < EDP_BK_SONG_OFF + EDP_BK_SONG_SIZE) {
        return false;
    }
    a = data + EDP_BK_SONG_OFF;
    s.count = a[0];
    s.loop = a[1];
    for (i = 0; i < EDP_ARR_STEPS; i++) {
        s.entry[i].scene = a[4u + 2u * i];
        s.entry[i].bars = a[5u + 2u * i];
    }
    *out = s;
    return true;
}

void edp_bk_song_encode(uint8_t out[EDP_BK_SONG_SIZE], const edp_bk_song_t *song)
{
    size_t i;

    out[0] = song->count;
    out[1] = song->loop;
    out[2] = 0;
    out[3] = 0;
    for (i = 0; i < EDP_ARR_STEPS; i++) {
        out[4u + 2u * i] = song->entry[i].scene;
        out[5u + 2u * i] = song->entry[i].bars;
    }
}

/* ---- 5D-0 请求参数：上游 ed_step_in 对 n / note / time / flags / vel 的钳位与掩码在构造侧先做好 */

size_t edp_step_args(const edp_step_t *step, bool with_ext, uint8_t out[12])
{
    uint8_t hi = 0;
    size_t i, n = 9;

    if (!step || !out) {
        return 0;
    }
    out[0] = step->idx;
    out[1] = step->n > 4u ? 4u : step->n;
    for (i = 0; i < 4u; i++) {
        out[2u + i] = step->note[i] & 0x7Fu;
    }
    out[6] = step->time > EDP_ST_REST ? EDP_ST_REST : step->time;
    out[7] = step->flags & (EDP_SF_ACCENT | EDP_SF_SLIDE);
    out[8] = step->vel & 0x7Fu;
    if (with_ext) {
        hi = (uint8_t)(((step->lvl >> 7) & 1u) | (((step->rat >> 7) & 1u) << 1));
        out[9] = step->lvl & 0x7Fu;
        out[10] = hi;
        out[11] = step->rat & 0x7Fu;
        n = 12;
    }
    return n;
}

void edp_drum_step_args(const edp_drum_step_t *step, uint8_t out[14])
{
    out[0] = step->idx;
    out[1] = (uint8_t)(step->on & 0x7Fu);
    out[2] = (uint8_t)((step->on >> 7) & 0x7Fu);
    out[3] = (uint8_t)((step->on >> 14) & 3u);
    edp_u35_enc(step->lvl, out + 4);
    edp_u35_enc(step->rat, out + 9);
}

size_t edp_lock_args(uint8_t track, uint8_t step, uint8_t param, bool has_value, int16_t value, uint8_t out[5])
{
    if (!out) {
        return 0;
    }
    out[0] = track;
    out[1] = step;
    out[2] = param;
    if (has_value) {
        edp_v14_enc(value, out + 3);
        return 5;
    }
    return 3;
}

void edp_micro_args(uint8_t track, uint8_t step, int8_t nudge, uint8_t out[3])
{
    int32_t v = nudge;

    out[0] = track;
    out[1] = step;
    if (v < EDP_MICRO_MIN) v = EDP_MICRO_MIN;
    if (v > EDP_MICRO_MAX) v = EDP_MICRO_MAX;
    out[2] = (uint8_t)(v + 64);
}

void edp_fill_args(uint8_t track, uint8_t step, uint8_t cond, uint8_t out[3])
{
    out[0] = track;
    out[1] = step;
    out[2] = cond % 3u;
}

void edp_bk_get_args(uint8_t id, uint32_t off, uint16_t count, uint8_t out[8])
{
    out[0] = id;
    edp_u35_enc(off, out + 1);
    out[6] = (uint8_t)(count & 0x7Fu);
    out[7] = (uint8_t)((count >> 7) & 0x7Fu);
}

void edp_bk_put_begin_args(uint8_t id, uint32_t len, uint32_t crc, uint8_t out[12])
{
    out[0] = 0;
    out[1] = id;
    edp_u35_enc(len, out + 2);
    edp_u35_enc(crc, out + 7);
}

size_t edp_bk_put_data_args(uint8_t id, uint32_t off, const uint8_t *data, size_t n, uint8_t *out, size_t cap)
{
    size_t wire;

    if (!data || !out || n > EDP_BK_CHUNK_MAX) {
        return 0;
    }
    wire = edp_pack7_pack(data, n, out + 7, cap > 7u ? cap - 7u : 0u);
    if (wire == 0u) {
        return 0;
    }
    out[0] = 1;
    out[1] = id;
    edp_u35_enc(off, out + 2);
    return 7u + wire;
}

void edp_bk_put_end_args(uint8_t op, uint8_t id, uint8_t out[2])
{
    out[0] = op;
    out[1] = id;
}

/* ---- 5E-2 Task 9：SMP 采样槽（11..15；上游 editor.c ED_SMP_BEGIN/WRITE/END/ERASE/INFO）---- */

void edp_smp_slot_args(uint8_t slot, uint8_t out[1])
{
    if (out != NULL) out[0] = (uint8_t)(slot & 0x7Fu);
}

size_t edp_smp_write_args(uint8_t slot, uint32_t off, const uint8_t *data, size_t n, uint8_t *out, size_t cap)
{
    size_t wire;

    if (slot >= EDP_SMP_SLOTS || data == NULL || out == NULL || n == 0u || n > EDP_SMP_CHUNK_MAX ||
        off < EDP_SMP_DATA_OFF || (off & 0xFFu) != 0u || off > EDP_SMP_SLOT_SIZE - n) {
        return 0;
    }
    wire = edp_pack7_pack(data, n, out + 4, cap > 4u ? cap - 4u : 0u);
    if (wire == 0u) return 0;
    out[0] = slot;
    out[1] = (uint8_t)(off & 0x7Fu);
    out[2] = (uint8_t)((off >> 7) & 0x7Fu);
    out[3] = (uint8_t)((off >> 14) & 0x7Fu);
    return 4u + wire;
}

size_t edp_smp_end_args(uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN], uint8_t *out, size_t cap)
{
    size_t wire;
    size_t need = 1u + EDP_SMP_HDR_LEN + (EDP_SMP_HDR_LEN + 6u) / 7u; /* 1 + 549 = 550 */

    if (slot >= EDP_SMP_SLOTS || hdr == NULL || out == NULL || cap < need) return 0;
    wire = edp_pack7_pack(hdr, EDP_SMP_HDR_LEN, out + 1, cap - 1u);
    if (wire == 0u) return 0;
    out[0] = slot;
    return 1u + wire;
}

bool edp_smp_reply_parse(const edp_frame_t *reply, edp_smp_reply_t *out)
{
    edp_smp_reply_t r;

    if (reply == NULL || out == NULL) return false;
    memset(&r, 0, sizeof r);
    r.cmd = reply->cmd;
    switch (reply->cmd) {
    case EDP_CMD_SMP_BEGIN:
    case EDP_CMD_SMP_END:
    case EDP_CMD_SMP_ERASE:
        if (reply->argc < 2u) return false;
        r.slot = reply->args[0];
        r.rc = reply->args[1];
        break;
    case EDP_CMD_SMP_WRITE:
        if (reply->argc < 5u) return false;
        r.slot = reply->args[0];
        r.off = (uint32_t)reply->args[1] | (uint32_t)reply->args[2] << 7 | (uint32_t)reply->args[3] << 14;
        r.has_offset = true;
        r.rc = reply->args[4];
        break;
    default:
        return false;
    }
    *out = r;
    return true;
}

bool edp_smp_info_parse(const edp_frame_t *reply, edp_smp_info_t *out)
{ /* slots, slot KiB, then per slot: zones (0 = empty), name (ASCIZ, ≤8), data KiB */
    edp_smp_info_t info;
    const uint8_t *a;
    size_t i;

    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_SMP_INFO || reply->argc < 2u) return false;
    memset(&info, 0, sizeof info);
    a = reply->args;
    info.slots = a[0];
    info.slot_kib = a[1];
    if (info.slots > EDP_SMP_SLOTS_MAX) return false;
    i = 2;
    for (uint8_t k = 0; k < info.slots; k++) {
        edp_smp_slot_t *s = &info.slot[k];
        size_t j = 0;

        if (i >= reply->argc) return false;
        s->zones = a[i++];
        if (s->zones > EDP_SMP_ZONES_MAX) return false;
        while (j < EDP_SMP_NAME_MAX && i < reply->argc && a[i] != 0u) s->name[j++] = (char)a[i++];
        if (i >= reply->argc || a[i] != 0u) return false; /* 名称须在 8 字符内以 0 结尾 */
        i++;
        s->name[j] = '\0';
        if (i >= reply->argc) return false;
        s->data_kib = a[i++];
    }
    *out = info;
    return true;
}

/* ---- 5E-4 Task 18：FM6 155B voice（68..71；上游 editor_fm6.c）---- */

bool edp_fm6_target_valid(uint8_t target, uint8_t index)
{
    switch (target) {
    case EDP_FM6_TARGET_TRACK: return index < EDP_FM6_TRACKS;
    case EDP_FM6_TARGET_BANK: return index < EDP_FM6_BANK_SLOTS;
    case EDP_FM6_TARGET_FACTORY: return index < EDP_FM6_FACTORY_SLOTS;
    default: return false;
    }
}

void edp_fm6_target_args(uint8_t target, uint8_t index, uint8_t out[2])
{
    if (out == NULL) return;
    out[0] = (uint8_t)(target & 0x7Fu);
    out[1] = (uint8_t)(index & 0x7Fu);
}

size_t edp_fm6_put_args(uint8_t target, uint8_t index, const uint8_t packed[EDP_FM6_PACKED], uint8_t *out,
                        size_t cap)
{
    if (packed == NULL || out == NULL || !edp_fm6_target_valid(target, index)) return 0;
    if (cap < 2u + EDP_FM6_PACKED) return 0;
    for (size_t i = 0; i < EDP_FM6_PACKED; i++)
        if (packed[i] > 0x7Fu) return 0; /* 记录本身就是 7-bit，越界说明调用方没走 unpack */
    out[0] = target;
    out[1] = index;
    memcpy(out + 2, packed, EDP_FM6_PACKED);
    return 2u + EDP_FM6_PACKED;
}

void edp_fm6_erase_args(uint8_t index, uint8_t out[1])
{
    if (out != NULL) out[0] = (uint8_t)(index & 0x7Fu);
}

bool edp_fm6_get_parse(const edp_frame_t *reply, edp_fm6_get_t *out)
{ /* target, index, rc, [128B]；rc ≠ 0 只有前三项 */
    edp_fm6_get_t g;

    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_FM6_GET || reply->argc < 3u) return false;
    memset(&g, 0, sizeof g);
    g.target = reply->args[0];
    g.index = reply->args[1];
    g.rc = reply->args[2];
    if (g.rc == 0u) {
        if (reply->argc < 3u + EDP_FM6_PACKED) return false;
        memcpy(g.patch, reply->args + 3, EDP_FM6_PACKED);
        g.has_patch = true;
    }
    *out = g;
    return true;
}

bool edp_fm6_put_reply_parse(const edp_frame_t *reply, edp_fm6_put_reply_t *out)
{
    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_FM6_PUT || reply->argc < 3u) return false;
    out->target = reply->args[0];
    out->index = reply->args[1];
    out->rc = reply->args[2];
    return true;
}

bool edp_fm6_erase_reply_parse(const edp_frame_t *reply, edp_fm6_erase_reply_t *out)
{
    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_FM6_ERASE || reply->argc < 2u) return false;
    out->index = reply->args[0];
    out->rc = reply->args[1];
    return true;
}

/* ASCIZ 名称（上游 ed_str(s, 10)）：最多 10 个字符，之后必有一个 0。 */
static bool fm6_name(const uint8_t *a, size_t argc, size_t *i, char out[EDP_FM6_NAME_MAX + 1])
{
    size_t j = 0;

    while (*i < argc && j < EDP_FM6_NAME_MAX) {
        const uint8_t c = a[(*i)++];
        if (c == 0u) {
            out[j] = '\0';
            return true;
        }
        out[j++] = (char)c;
    }
    if (*i >= argc || a[*i] != 0u) return false;
    (*i)++;
    out[j] = '\0';
    return true;
}

bool edp_fm6_list_parse(const edp_frame_t *reply, edp_fm6_list_t *out)
{ /* factory 数, bank 数, 每槽 used +（used 时 ASCIZ 名字） */
    edp_fm6_list_t l;
    size_t i = 2;

    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_FM6_LIST || reply->argc < 2u) return false;
    memset(&l, 0, sizeof l);
    l.factory = reply->args[0];
    l.bank = reply->args[1];
    if (l.factory > EDP_FM6_FACTORY_SLOTS || l.bank > EDP_FM6_BANK_SLOTS) return false;
    for (uint8_t k = 0; k < (uint8_t)(l.factory + l.bank); k++) {
        if (i >= reply->argc) return false;
        l.slot[k].used = reply->args[i] != 0u ? 1u : 0u;
        i++;
        if (l.slot[k].used && !fm6_name(reply->args, reply->argc, &i, l.slot[k].name)) return false;
    }
    *out = l;
    return true;
}

/* ---- 5E-3 Task 13：DSYN 鼓合成（72..76；上游 editor_dsyn.c / drum_synth.c）---- */

void edp_dsyn_which_args(uint8_t which, uint8_t out[1])
{
    if (out != NULL) out[0] = (uint8_t)(which & 0x7Fu);
}

size_t edp_dsyn_put_args(uint8_t kit, uint8_t part, const uint8_t *data, size_t n, uint8_t *out, size_t cap)
{
    size_t len, wire;

    if (kit >= EDP_DSYN_KITS || part > EDP_DSYN_PART_FACTORY || data == NULL || out == NULL) return 0;
    if (part < EDP_DSYN_LANES) {
        len = EDP_DSYN_SOUND_LEN;
    } else if (part == EDP_DSYN_PART_HEAD) {
        len = EDP_DSYN_HEAD_LEN;
    } else {
        len = 1u;
    }
    if (n != len) return 0;
    wire = edp_pack7_pack(data, n, out + 2, cap > 2u ? cap - 2u : 0u);
    if (wire == 0u) return 0;
    out[0] = kit;
    out[1] = part;
    return 2u + wire;
}

void edp_dsyn_play_args(uint8_t kit, uint8_t lane, uint8_t velocity, uint8_t out[3])
{
    if (out == NULL) return;
    out[0] = (uint8_t)(kit & 0x7Fu);
    out[1] = (uint8_t)(lane & 0x7Fu);
    out[2] = (uint8_t)(velocity & 0x7Fu);
}

/* ASCIZ 名称（上游 ed_str(s, 8)）：最多 8 个字符，之后必有一个 0。 */
static bool dsyn_name(const uint8_t *a, size_t argc, size_t *i, char out[EDP_DSYN_NAME_MAX + 1])
{
    size_t j = 0;

    while (*i < argc && j < EDP_DSYN_NAME_MAX) {
        const uint8_t c = a[(*i)++];
        if (c == 0u) {
            out[j] = '\0';
            return true;
        }
        out[j++] = (char)c;
    }
    if (*i >= argc || a[*i] != 0u) return false;
    (*i)++;
    out[j] = '\0';
    return true;
}

bool edp_dsyn_get_parse(const edp_frame_t *reply, edp_dsyn_get_t *out)
{ /* which, rc, [name, pack7(crush, src, 16 × 22B)]；rc 1 = 没有这个 kit，回复只有前两项 */
    edp_dsyn_get_t g;
    uint8_t pack[EDP_DSYN_PACK_LEN];
    size_t i = 2;

    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_DSYN_GET || reply->argc < 2u) return false;
    memset(&g, 0, sizeof g);
    g.which = reply->args[0];
    g.rc = reply->args[1];
    if (g.rc == 0u) {
        if (!dsyn_name(reply->args, reply->argc, &i, g.name)) return false;
        if (edp_pack7_unpack(reply->args + i, reply->argc - i, pack, sizeof pack) != sizeof pack) return false;
        g.crush = pack[0];
        g.src = pack[1];
        memcpy(g.sound, pack + 2, sizeof g.sound);
    }
    *out = g;
    return true;
}

bool edp_dsyn_list_parse(const edp_frame_t *reply, edp_dsyn_list_t *out)
{ /* factory count, user count, stored, 32 × 工厂名, 4 ×（用户 kit 名 + src） */
    edp_dsyn_list_t l;
    size_t i = 3;

    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_DSYN_LIST || reply->argc < 3u) return false;
    memset(&l, 0, sizeof l);
    l.factory = reply->args[0];
    l.user = reply->args[1];
    l.stored = reply->args[2];
    if (l.factory > EDP_DSYN_FACTORY_KITS || l.user > EDP_DSYN_KITS) return false;
    for (uint8_t k = 0; k < l.factory; k++) {
        if (!dsyn_name(reply->args, reply->argc, &i, l.factory_name[k])) return false;
    }
    for (uint8_t k = 0; k < l.user; k++) {
        if (!dsyn_name(reply->args, reply->argc, &i, l.user_name[k])) return false;
        if (i >= reply->argc) return false;
        l.user_src[k] = reply->args[i++];
    }
    *out = l;
    return true;
}

bool edp_dsyn_put_reply_parse(const edp_frame_t *reply, edp_dsyn_put_reply_t *out)
{
    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_DSYN_PUT || reply->argc < 3u) return false;
    out->kit = reply->args[0];
    out->part = reply->args[1];
    out->rc = reply->args[2];
    return true;
}

bool edp_dsyn_store_parse(const edp_frame_t *reply, uint8_t *rc)
{
    if (reply == NULL || rc == NULL || reply->cmd != EDP_CMD_DSYN_STORE || reply->argc < 1u) return false;
    *rc = reply->args[0];
    return true;
}

bool edp_dsyn_play_reply_parse(const edp_frame_t *reply, edp_dsyn_play_reply_t *out)
{
    if (reply == NULL || out == NULL || reply->cmd != EDP_CMD_DSYN_PLAY || reply->argc < 3u) return false;
    out->kit = reply->args[0];
    out->lane = reply->args[1];
    out->rc = reply->args[2];
    return true;
}
