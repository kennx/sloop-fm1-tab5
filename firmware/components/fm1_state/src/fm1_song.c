/* SPDX-License-Identifier: GPL-3.0-only */
#include "fm1_song.h"

#include <string.h>

#include "editor_proto.h"

uint32_t fm1_song_crc32(const uint8_t *data, size_t len)
{
    static const uint32_t table[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    uint32_t crc = 0xFFFFFFFFu;

    if (data == NULL && len != 0) return 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        crc = (crc >> 4) ^ table[crc & 15u];
        crc = (crc >> 4) ^ table[crc & 15u];
    }
    return ~crc;
}

bool fm1_song_config_valid(const sloop_song_config_t *cfg)
{
    if (cfg == NULL || cfg->count < 1u || cfg->count > SLOOP_SONG_ENTRIES || cfg->loop > 1u) return false;
    for (uint8_t i = 0; i < cfg->count; i++) {
        if (cfg->entry[i].scene > 3u || cfg->entry[i].bars < 1u || cfg->entry[i].bars > SLOOP_SONG_BARS_MAX) {
            return false;
        }
    }
    return true;
}

static bool object_length(size_t len)
{
    return len == FM1_SONG_SETTINGS_LEN || len == FM1_SONG_SETTINGS_LEN_V22;
}

bool fm1_song_decode(const uint8_t *data, size_t len, sloop_song_config_t *out)
{
    edp_bk_song_t wire;
    sloop_song_config_t cfg;

    if (data == NULL || out == NULL || !object_length(len) || data[0] != 0x33u || data[1] != 0x52u ||
        data[2] != 0x45u || data[3] != 0x50u || !edp_bk_song_decode(data, len, &wire)) {
        return false;
    }
    cfg.count = wire.count;
    cfg.loop = wire.loop;
    for (uint8_t i = 0; i < SLOOP_SONG_ENTRIES; i++) {
        cfg.entry[i].scene = wire.entry[i].scene;
        cfg.entry[i].bars = wire.entry[i].bars;
    }
    if (!fm1_song_config_valid(&cfg)) return false;
    *out = cfg;
    return true;
}

bool fm1_song_encode(uint8_t *data, size_t len, const sloop_song_config_t *cfg)
{
    edp_bk_song_t wire;
    uint8_t bytes[EDP_BK_SONG_SIZE];

    if (data == NULL || !object_length(len) || !fm1_song_config_valid(cfg)) return false;
    wire.count = cfg->count;
    wire.loop = cfg->loop;
    for (uint8_t i = 0; i < SLOOP_SONG_ENTRIES; i++) {
        wire.entry[i].scene = i < cfg->count ? cfg->entry[i].scene : (uint8_t)(i % 4u);
        wire.entry[i].bars = i < cfg->count ? cfg->entry[i].bars : 4u;
    }
    edp_bk_song_encode(bytes, &wire);
    memcpy(data + EDP_BK_SONG_OFF, bytes, sizeof bytes);
    return true;
}

void fm1_song_init(fm1_song_t *song)
{
    if (song != NULL) memset(song, 0, sizeof *song);
}

static bool start(fm1_song_t *song, bool write)
{
    if (song == NULL || song->phase != FM1_SONG_IDLE) return false;
    song->writing = write;
    song->awaiting = false;
    song->reread = false;
    song->begun = false;
    song->rc = 0;
    song->len = 0;
    song->off = 0;
    song->crc = 0;
    song->phase = FM1_SONG_LIST;
    return true;
}

bool fm1_song_start_refresh(fm1_song_t *song)
{
    return start(song, false);
}

bool fm1_song_start_write(fm1_song_t *song, const sloop_song_config_t *cfg)
{
    if (song == NULL || !fm1_song_config_valid(cfg) || song->phase != FM1_SONG_IDLE) return false;
    song->pending = *cfg;
    return start(song, true);
}

static void finish(fm1_song_t *song);

bool fm1_song_busy(const fm1_song_t *song)
{
    /* 读刷新也算忙：start_write 在刷新期间同样拒绝（phase != IDLE）。 */
    return song != NULL && song->phase != FM1_SONG_IDLE;
}

void fm1_song_cancel(fm1_song_t *song)
{
    if (song == NULL || !song->writing || song->phase == FM1_SONG_IDLE) return;
    /* abort 已在飞（重复取消）或 commit 已发出 / 已提交后重读：不撤回，让它完成。 */
    if (song->phase == FM1_SONG_PUT_ABORT || song->reread ||
        (song->phase == FM1_SONG_PUT_COMMIT && song->awaiting)) {
        return;
    }
    song->rc = FM1_SONG_RC_CANCELLED;
    song->awaiting = false; /* 在飞请求的回执按 phase+scope 不会再被认领 */
    if (song->begun) {
        song->phase = FM1_SONG_PUT_ABORT;
    } else {
        finish(song);
    }
}

void fm1_song_link_down(fm1_song_t *song)
{
    if (song == NULL) return;
    if (song->phase == FM1_SONG_IDLE) {
        song->rc = 0; /* 上一次会话的结果不跨链路 */
        return;
    }
    fm1_song_cancel(song);
}

static void set_offset(sync_req_t *req, uint32_t off)
{
    req->arg[0] = (uint8_t)(off & 0x7Fu);
    req->arg[1] = (uint8_t)((off >> 7) & 0x7Fu);
    req->arg[2] = (uint8_t)((off >> 14) & 0x7Fu);
}

bool fm1_song_request(fm1_song_t *song, sync_req_t *out)
{
    if (song == NULL || out == NULL || song->phase == FM1_SONG_IDLE || song->awaiting) return false;
    memset(out, 0, sizeof *out);
    out->kind = SYNC_REQ_BK;
    out->id = FM1_SONG_SETTINGS_ID;
    switch (song->phase) {
    case FM1_SONG_LIST:
        out->scope = SYNC_BK_LIST;
        out->flags = SYNC_REQ_NO_RETRY;
        break;
    case FM1_SONG_GET:
        out->scope = SYNC_BK_GET;
        out->value = (int16_t)((song->len - song->off) > EDP_BK_CHUNK_MAX ? EDP_BK_CHUNK_MAX : song->len - song->off);
        set_offset(out, song->off);
        break;
    case FM1_SONG_PUT_BEGIN:
        out->scope = SYNC_BK_PUT_BEGIN;
        out->payload = &song->begin;
        break;
    case FM1_SONG_PUT_DATA:
        out->scope = SYNC_BK_PUT_DATA;
        out->value = (int16_t)((song->len - song->off) > EDP_BK_CHUNK_MAX ? EDP_BK_CHUNK_MAX : song->len - song->off);
        out->payload = song->object + song->off;
        set_offset(out, song->off);
        break;
    case FM1_SONG_PUT_COMMIT:
        out->scope = SYNC_BK_PUT_END;
        out->value = SYNC_BK_COMMIT;
        out->flags = SYNC_REQ_NO_RETRY;
        break;
    case FM1_SONG_PUT_ABORT:
        out->scope = SYNC_BK_PUT_END;
        out->value = SYNC_BK_ABORT;
        out->flags = SYNC_REQ_NO_RETRY;
        break;
    default:
        return false;
    }
    song->awaiting = true;
    return true;
}

static void finish(fm1_song_t *song)
{
    song->phase = FM1_SONG_IDLE;
    song->writing = false;
    song->awaiting = false;
    song->reread = false;
    song->begun = false;
    song->off = 0;
}

static void fail(fm1_song_t *song, uint8_t rc)
{
    song->rc = rc;
    song->awaiting = false;
    if (song->begun) {
        song->phase = FM1_SONG_PUT_ABORT;
    } else {
        finish(song);
    }
}

void fm1_song_request_failed(fm1_song_t *song)
{
    if (song == NULL || !song->awaiting) return;
    if (song->phase == FM1_SONG_PUT_ABORT) {
        finish(song);
    } else {
        fail(song, FM1_SONG_RC_TRANSPORT);
    }
}

static bool request_matches(const fm1_song_t *song, const sync_req_t *req)
{
    return song != NULL && req != NULL && song->awaiting && req->kind == SYNC_REQ_BK &&
           ((song->phase == FM1_SONG_LIST && req->scope == SYNC_BK_LIST) ||
            (song->phase == FM1_SONG_GET && req->scope == SYNC_BK_GET) ||
            (song->phase == FM1_SONG_PUT_BEGIN && req->scope == SYNC_BK_PUT_BEGIN) ||
            (song->phase == FM1_SONG_PUT_DATA && req->scope == SYNC_BK_PUT_DATA) ||
            (song->phase == FM1_SONG_PUT_COMMIT && req->scope == SYNC_BK_PUT_END && req->value == SYNC_BK_COMMIT) ||
            (song->phase == FM1_SONG_PUT_ABORT && req->scope == SYNC_BK_PUT_END && req->value == SYNC_BK_ABORT));
}

bool fm1_song_result(fm1_song_t *song, const sync_req_t *req, const fm1_result_t *res)
{
    sloop_song_config_t decoded;
    uint32_t off;

    if (!request_matches(song, req) || res == NULL) return false;
    song->awaiting = false;
    if (song->phase == FM1_SONG_PUT_ABORT) {
        finish(song);
        return true;
    }
    if (!res->ok) {
        fail(song, FM1_SONG_RC_TRANSPORT);
        return true;
    }
    if (res->byte != 0) {
        fail(song, res->byte);
        return true;
    }
    switch (song->phase) {
    case FM1_SONG_LIST: {
        const edp_bk_obj_t *object = NULL;
        for (uint8_t i = 0; i < res->u.bk.list.count; i++) {
            if (res->u.bk.list.obj[i].id == FM1_SONG_SETTINGS_ID) object = &res->u.bk.list.obj[i];
        }
        if (object == NULL || !object_length(object->len)) {
            fail(song, 2);
            return true;
        }
        song->len = object->len;
        song->off = 0;
        song->crc = object->crc;
        song->phase = FM1_SONG_GET;
        return true;
    }
    case FM1_SONG_GET:
        off = (uint32_t)req->arg[0] | (uint32_t)req->arg[1] << 7 | (uint32_t)req->arg[2] << 14;
        if (res->u.bk.get.id != FM1_SONG_SETTINGS_ID || res->u.bk.get.off != off || off != song->off ||
            res->u.bk.get.count != (uint16_t)req->value || res->u.bk.get.data_len != (size_t)req->value ||
            off + (uint32_t)req->value > song->len) {
            fail(song, 2);
            return true;
        }
        memcpy(song->object + off, res->u.bk.get.data, (size_t)req->value);
        song->off += (uint32_t)req->value;
        if (song->off < song->len) return true;
        /* fail closed：先核对 BK_LIST 的整对象 CRC，再解码/读-改-写。 */
        if (fm1_song_crc32(song->object, song->len) != song->crc ||
            !fm1_song_decode(song->object, song->len, &decoded)) {
            fail(song, 2);
            return true;
        }
        if (!song->writing || song->reread) {
            song->config = decoded;
            song->valid = true;
            song->rc = 0;
            finish(song);
            return true;
        }
        if (!fm1_song_encode(song->object, song->len, &song->pending)) {
            fail(song, 2);
            return true;
        }
        song->begin.len = song->len;
        song->begin.crc = fm1_song_crc32(song->object, song->len);
        song->begun = true;
        song->off = 0;
        song->phase = FM1_SONG_PUT_BEGIN;
        return true;
    case FM1_SONG_PUT_BEGIN:
        song->off = 0;
        song->phase = FM1_SONG_PUT_DATA;
        return true;
    case FM1_SONG_PUT_DATA:
        song->off += (uint32_t)req->value;
        song->phase = song->off == song->len ? FM1_SONG_PUT_COMMIT : FM1_SONG_PUT_DATA;
        return true;
    case FM1_SONG_PUT_COMMIT:
        song->begun = false;
        song->reread = true;
        song->off = 0;
        song->phase = FM1_SONG_LIST;
        return true;
    default:
        return false;
    }
}
