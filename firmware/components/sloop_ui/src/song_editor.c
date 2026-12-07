#include "song_editor.h"

#include <string.h>

static bool config_valid(const sloop_song_config_t *cfg)
{
    if (cfg == NULL || cfg->count < 1u || cfg->count > SLOOP_SONG_ENTRIES || cfg->loop > 1u) return false;
    for (uint8_t i = 0; i < cfg->count; i++) {
        if (cfg->entry[i].scene > 3u || cfg->entry[i].bars < 1u || cfg->entry[i].bars > SLOOP_SONG_BARS_MAX) {
            return false;
        }
    }
    return true;
}

bool song_editor_load(song_editor_t *ed, const sloop_song_config_t *cfg)
{
    if (ed == NULL || !config_valid(cfg)) return false;
    song_editor_t next = {.loop = cfg->loop};
    for (uint8_t i = 0; i < cfg->count; i++) {
        const sloop_song_entry_t *src = &cfg->entry[i];
        if (next.count != 0u) {
            song_editor_row_t *last = &next.row[next.count - 1u];
            if (last->scene == src->scene && last->bars == src->bars) {
                last->times++;
                continue;
            }
        }
        next.row[next.count++] = (song_editor_row_t){src->scene, src->bars, 1u};
    }
    *ed = next;
    return true;
}

uint8_t song_editor_steps(const song_editor_t *ed)
{
    uint8_t n = 0;
    if (ed == NULL) return 0;
    for (uint8_t i = 0; i < ed->count; i++) n = (uint8_t)(n + ed->row[i].times);
    return n;
}

uint16_t song_editor_bars(const song_editor_t *ed)
{
    uint16_t n = 0;
    if (ed == NULL) return 0;
    for (uint8_t i = 0; i < ed->count; i++) n = (uint16_t)(n + ed->row[i].bars * ed->row[i].times);
    return n;
}

bool song_editor_expand(const song_editor_t *ed, sloop_song_config_t *out)
{
    if (ed == NULL || out == NULL || ed->count < 1u || ed->count > SLOOP_SONG_ENTRIES || ed->loop > 1u) return false;
    sloop_song_config_t cfg = {.count = song_editor_steps(ed), .loop = ed->loop};
    if (cfg.count < 1u || cfg.count > SLOOP_SONG_ENTRIES) return false;
    uint8_t at = 0;
    for (uint8_t i = 0; i < ed->count; i++) {
        const song_editor_row_t *row = &ed->row[i];
        if (row->scene > 3u || row->bars < 1u || row->bars > SLOOP_SONG_BARS_MAX || row->times < 1u) return false;
        for (uint8_t j = 0; j < row->times; j++) cfg.entry[at++] = (sloop_song_entry_t){row->scene, row->bars};
    }
    *out = cfg;
    return true;
}

uint8_t song_editor_max_times(const song_editor_t *ed, uint8_t row)
{
    if (ed == NULL || row >= ed->count) return 0;
    return (uint8_t)(SLOOP_SONG_ENTRIES - song_editor_steps(ed) + ed->row[row].times);
}

bool song_editor_add(song_editor_t *ed)
{
    if (ed == NULL || ed->count >= SLOOP_SONG_ENTRIES || song_editor_steps(ed) >= SLOOP_SONG_ENTRIES) return false;
    const song_editor_row_t *last = ed->count != 0u ? &ed->row[ed->count - 1u] : NULL;
    ed->row[ed->count++] = (song_editor_row_t){last != NULL ? (uint8_t)((last->scene + 1u) & 3u) : 0u,
                                               last != NULL ? last->bars : 4u, 1u};
    return true;
}

bool song_editor_delete(song_editor_t *ed, uint8_t row)
{
    if (ed == NULL || row >= ed->count || ed->count <= 1u) return false;
    memmove(&ed->row[row], &ed->row[row + 1u], (size_t)(ed->count - row - 1u) * sizeof(ed->row[0]));
    ed->count--;
    return true;
}

bool song_editor_move(song_editor_t *ed, uint8_t row, int8_t delta)
{
    if (ed == NULL || row >= ed->count || (delta != -1 && delta != 1)) return false;
    const int to = (int)row + delta;
    if (to < 0 || to >= ed->count) return false;
    const song_editor_row_t tmp = ed->row[row];
    ed->row[row] = ed->row[to];
    ed->row[to] = tmp;
    return true;
}

bool song_editor_scene(song_editor_t *ed, uint8_t row, uint8_t scene)
{
    if (ed == NULL || row >= ed->count || scene > 3u || ed->row[row].scene == scene) return false;
    ed->row[row].scene = scene;
    return true;
}

bool song_editor_bars_step(song_editor_t *ed, uint8_t row, int8_t delta)
{
    if (ed == NULL || row >= ed->count || (delta != -1 && delta != 1)) return false;
    const int next = (int)ed->row[row].bars + delta;
    if (next < 1 || next > (int)SLOOP_SONG_BARS_MAX) return false;
    ed->row[row].bars = (uint8_t)next;
    return true;
}

bool song_editor_times_step(song_editor_t *ed, uint8_t row, int8_t delta)
{
    if (ed == NULL || row >= ed->count || (delta != -1 && delta != 1)) return false;
    const int next = (int)ed->row[row].times + delta;
    if (next < 1 || next > song_editor_max_times(ed, row)) return false;
    ed->row[row].times = (uint8_t)next;
    return true;
}
