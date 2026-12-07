/* Song 页编排编辑缓冲的纯模型：READ 时折叠，SEND 时展开。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sloop_store.h"

typedef struct {
    uint8_t scene, bars, times;
} song_editor_row_t;

typedef struct {
    song_editor_row_t row[SLOOP_SONG_ENTRIES];
    uint8_t count;
    uint8_t loop;
} song_editor_t;

bool song_editor_load(song_editor_t *ed, const sloop_song_config_t *cfg);
bool song_editor_expand(const song_editor_t *ed, sloop_song_config_t *out);
uint8_t song_editor_steps(const song_editor_t *ed);
uint16_t song_editor_bars(const song_editor_t *ed);
uint8_t song_editor_max_times(const song_editor_t *ed, uint8_t row);
bool song_editor_add(song_editor_t *ed);
bool song_editor_delete(song_editor_t *ed, uint8_t row);
bool song_editor_move(song_editor_t *ed, uint8_t row, int8_t delta);
bool song_editor_scene(song_editor_t *ed, uint8_t row, uint8_t scene);
bool song_editor_bars_step(song_editor_t *ed, uint8_t row, int8_t delta);
bool song_editor_times_step(song_editor_t *ed, uint8_t row, int8_t delta);
