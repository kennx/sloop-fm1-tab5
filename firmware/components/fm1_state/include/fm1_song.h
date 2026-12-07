/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef FM1_SONG_H
#define FM1_SONG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fm1_ctrl.h"
#include "sloop_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_SONG_SETTINGS_ID 1u
#define FM1_SONG_SETTINGS_LEN 88u
#define FM1_SONG_SETTINGS_LEN_V22 84u
#define FM1_SONG_RC_TRANSPORT 0xFFu

typedef enum {
    FM1_SONG_IDLE = 0,
    FM1_SONG_LIST,
    FM1_SONG_GET,
    FM1_SONG_PUT_BEGIN,
    FM1_SONG_PUT_DATA,
    FM1_SONG_PUT_COMMIT,
    FM1_SONG_PUT_ABORT,
} fm1_song_phase_t;

typedef struct {
    fm1_song_phase_t phase;
    bool writing;
    bool awaiting;
    bool reread;
    bool begun;
    bool valid;
    uint8_t rc;
    uint32_t len;
    uint32_t off;
    sloop_song_config_t config;
    sloop_song_config_t pending;
    uint8_t object[FM1_SONG_SETTINGS_LEN];
    sync_bk_begin_t begin;
} fm1_song_t;

uint32_t fm1_song_crc32(const uint8_t *data, size_t len);
bool fm1_song_config_valid(const sloop_song_config_t *cfg);
bool fm1_song_decode(const uint8_t *data, size_t len, sloop_song_config_t *out);
bool fm1_song_encode(uint8_t *data, size_t len, const sloop_song_config_t *cfg);

void fm1_song_init(fm1_song_t *song);
bool fm1_song_start_refresh(fm1_song_t *song);
bool fm1_song_start_write(fm1_song_t *song, const sloop_song_config_t *cfg);
bool fm1_song_busy(const fm1_song_t *song);
bool fm1_song_request(fm1_song_t *song, sync_req_t *out);
void fm1_song_request_failed(fm1_song_t *song);
bool fm1_song_result(fm1_song_t *song, const sync_req_t *req, const fm1_result_t *res);

#ifdef __cplusplus
}
#endif

#endif
