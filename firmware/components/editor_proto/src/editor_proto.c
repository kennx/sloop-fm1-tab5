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
