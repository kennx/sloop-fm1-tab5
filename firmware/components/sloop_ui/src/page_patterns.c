/*
 * PATTERNS 页（5E-5 Task 24；上游 Sloop Go 1.8.0 MidiBrowserScreen.kt / ClipUi.kt）。
 *
 * 版式（页面区相对坐标；绝对 y = 页面区 + UI_TAB_BAR_H = 72）：
 *  - 页眉：`MIDI patterns` + `Piano roll` / `Drums` 两个 chip + 右侧状态行；
 *  - 列表：8 行可见（行高 70、间距 4、滚动后行 0 = 第 s_first 项）；每行 = 缩略图
 *    （鼓 = 每 lane 一行 × 步列格子；钢琴 = 音高区间的音符条）+ 名字 +
 *    `<steps> steps · <n> notes|hits` + Load / Rename / Delete；
 *  - 空态：从卷帘保存的提示。
 *
 * 数据/动作：列表只读 `sloop_patterns_list`（文档化只读例外，同 PROJECTS）；缩略图按
 * 名字缓存，读 clip 用 `sloop_patterns_read`（也是只读服务）。Load 走
 * `sloop_ui_pattern_apply`（`seq_clip_to_track` → 钢琴一条 CMD_STEP_WRITE、鼓每步一条
 * CMD_DRUM_STEP_WRITE、需要时 CMD_SET_PARAM{P_SLEN}）；Rename 用共享文本模态
 * （≤40）；Delete 两次点按确认（3s 内）。Save/Rename/Delete 在走带中拒绝
 * （`sloop_ui_transport_active()`：COMPANION 也看设备 playing）。
 *
 * 自绘：一个全页 lv_obj（无样式）+ LV_EVENT_DRAW_MAIN；几何与命中在
 * page_patterns_layout.h。update 只在签名变化时失效重画（30ms 拍不持续刷）。
 */
#include "page_patterns.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "page_patterns_layout.h"
#include "page_seq_roll.h" /* seq_draw_rect / seq_draw_text */
#include "param_ids.h"
#include "pattern_model.h"
#include "sloop_patterns.h"
#include "sloop_smf.h"
#include "theme.h"
#include "view.h"

#define PAT_MAX 32u /* 页面缓存的列表项上限（更多只在 total 里计数） */
#define PAT_REFRESH_MS 2000u
#define PAT_DELETE_ARM_MS 3000u
#define PAT_LOAD_WAIT_MS 3000u

typedef struct {
    char name[SLOOP_PATTERN_NAME_MAX + 1];
    uint8_t kind;
    uint8_t rows;
    uint64_t bits[16]; /* 每行 64 步：鼓 = lane 命中；钢琴 = 音高带的音符条 */
} pat_thumb_t;

static lv_obj_t *s_obj;
static uint8_t s_kind;
static uint8_t s_first, s_sel = 0xFFu, s_armed = 0xFFu;
static uint32_t s_armed_at;
static uint8_t s_count, s_bad;
static uint32_t s_sig = 1u, s_shown_sig;
static uint32_t s_refresh_at;
static bool s_was_current;

static EXT_RAM_BSS_ATTR sloop_pattern_info_t s_info[PAT_MAX];
static EXT_RAM_BSS_ATTR pat_thumb_t s_thumb[PAT_MAX];
static EXT_RAM_BSS_ATTR sloop_clip_note_t s_notes[SLOOP_SMF_MAX_NOTES];
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps[SLOOP_UI_NSTEP];
static EXT_RAM_BSS_ATTR sloop_ui_pattern_step_t s_pat_steps[SLOOP_UI_NSTEP];
static EXT_RAM_BSS_ATTR sloop_step_batch_t s_batch[SLOOP_STEP_BATCH_NMAX];

static char s_status[64];
static char s_status_echo[64];
static uint8_t s_status_color;
static portMUX_TYPE s_ui_mux = portMUX_INITIALIZER_UNLOCKED;

/* 库访问（apply/save）不可重入：页面 30ms 拍与 console PAT 可能同时进来。 */
static portMUX_TYPE s_lib_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_lib_busy;

static struct {
    bool active;
    uint8_t kind, index, track;
    char name[SLOOP_PATTERN_NAME_MAX + 1];
    uint32_t started_at;
} s_load;

static bool s_rename_active;
static uint8_t s_rename_kind;
static char s_rename_name[SLOOP_PATTERN_NAME_MAX + 1];

static int32_t s_dx, s_dy;
static bool s_pressed, s_drag;
static int16_t s_press_x, s_press_y;

static void status_store(const char *text, uint8_t color)
{
    portENTER_CRITICAL(&s_ui_mux);
    snprintf(s_status, sizeof(s_status), "%s", text != NULL ? text : "");
    s_status_color = color;
    portEXIT_CRITICAL(&s_ui_mux);
    s_sig++;
}

const char *sloop_ui_patterns_status_text(void)
{
    portENTER_CRITICAL(&s_ui_mux);
    snprintf(s_status_echo, sizeof(s_status_echo), "%s", s_status);
    portEXIT_CRITICAL(&s_ui_mux);
    return s_status_echo;
}

static void invalidate(void)
{
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

/* ------------------------------------------------------------ 缩略图 --- */

static void thumb_build(pat_thumb_t *t, const sloop_clip_t *c, const sloop_clip_note_t *notes)
{
    memset(t, 0, sizeof(*t));
    if (c->kind == SLOOP_CLIP_DRUM) {
        uint8_t lanes[SLOOP_SMF_LANE_COUNT];
        uint8_t n = 0;
        for (uint16_t i = 0; i < c->count; i++) {
            const uint8_t lane = (uint8_t)(notes[i].pitch & 15u);
            bool seen = false;
            for (uint8_t k = 0; k < n; k++) seen = seen || lanes[k] == lane;
            if (!seen && n < SLOOP_SMF_LANE_COUNT) lanes[n++] = lane;
        }
        for (uint8_t a = 1; a < n; a++) { /* 升序（上游 distinct().sorted()） */
            const uint8_t key = lanes[a];
            uint8_t b = a;
            while (b > 0 && lanes[b - 1] > key) {
                lanes[b] = lanes[b - 1];
                b--;
            }
            lanes[b] = key;
        }
        if (n == 0) {
            t->rows = 1;
            return;
        }
        t->rows = n;
        for (uint16_t i = 0; i < c->count; i++) {
            const uint8_t lane = (uint8_t)(notes[i].pitch & 15u);
            for (uint8_t r = 0; r < n; r++) {
                if (lanes[r] == lane && notes[i].start < 64u) {
                    t->bits[r] |= (uint64_t)1u << notes[i].start;
                }
            }
        }
        return;
    }

    uint8_t lo = 127, hi = 0;
    for (uint16_t i = 0; i < c->count; i++) {
        if (notes[i].pitch < lo) lo = notes[i].pitch;
        if (notes[i].pitch > hi) hi = notes[i].pitch;
    }
    if (c->count == 0u) {
        lo = 48;
        hi = 60;
    }
    uint8_t span = (uint8_t)(hi - lo + 1u);
    uint8_t rows = span < 8u ? 8u : span > 16u ? 16u : span;
    t->rows = rows;
    for (uint16_t i = 0; i < c->count; i++) {
        const uint8_t pitch = notes[i].pitch;
        const uint8_t start = notes[i].start < 64u ? notes[i].start : 63u;
        uint32_t end = (uint32_t)start + (notes[i].len > 0u ? notes[i].len : 1u);
        if (end > 64u) end = 64u;
        uint32_t pitch_off = (uint32_t)(pitch >= lo ? pitch - lo : 0u);
        uint32_t row = rows - 1u - (pitch_off * rows) / (span ? span : 1u);
        if (row >= rows) row = rows - 1u;
        for (uint32_t s = start; s < end; s++) t->bits[row] |= (uint64_t)1u << s;
    }
}

static bool thumb_matches(size_t i, const sloop_pattern_info_t *info)
{
    return s_thumb[i].name[0] != '\0' && s_thumb[i].kind == s_kind &&
           strcmp(s_thumb[i].name, info->name) == 0;
}

static void thumb_load(size_t i)
{
    const sloop_pattern_info_t *info = &s_info[i];
    if (thumb_matches(i, info)) return;
    sloop_clip_t clip;
    memset(&clip, 0, sizeof(clip));
    if (!sloop_patterns_read(s_kind, info->name, &clip, s_notes, SLOOP_SMF_MAX_NOTES)) {
        memset(&s_thumb[i], 0, sizeof(s_thumb[i]));
        return;
    }
    thumb_build(&s_thumb[i], &clip, s_notes);
    s_thumb[i].kind = s_kind;
    snprintf(s_thumb[i].name, sizeof(s_thumb[i].name), "%s", info->name);
}

static void thumb_fill_visible(void)
{
    const uint8_t end = s_first + PAT_VISIBLE < s_count ? (uint8_t)(s_first + PAT_VISIBLE) : s_count;
    for (uint8_t i = s_first; i < end; i++) thumb_load(i);
}

/* ------------------------------------------------------------- 列表 --- */

static void patterns_reload(void)
{
    const int total = sloop_patterns_list(s_kind, s_info, PAT_MAX);
    s_count = total > (int)PAT_MAX ? (uint8_t)PAT_MAX : (uint8_t)total;
    s_bad = (uint8_t)sloop_patterns_bad_count();
    if (s_sel >= s_count) s_sel = 0xFFu;
    if (s_armed >= s_count) s_armed = 0xFFu;
    const uint8_t max_first = s_count > PAT_VISIBLE ? (uint8_t)(s_count - PAT_VISIBLE) : 0u;
    if (s_first > max_first) s_first = max_first;
    thumb_fill_visible();
    s_refresh_at = lv_tick_get();
    s_sig++;
}

static void scroll_clamp(void)
{
    const uint8_t max_first = s_count > PAT_VISIBLE ? (uint8_t)(s_count - PAT_VISIBLE) : 0u;
    if (s_first > max_first) s_first = max_first;
}

/* ------------------------------------------------------------- 动作 --- */

static uint8_t patterns_load(uint8_t kind, uint8_t index)
{
    if (index >= s_count) return 1u;
    const uint8_t selected = sloop_ui_selected_track();
    const uint8_t track = kind == SLOOP_PATTERN_KIND_DRUM ? 3u : (selected < 3u ? selected : 0u);
    s_load.active = true;
    s_load.kind = kind;
    s_load.index = index;
    s_load.track = track;
    snprintf(s_load.name, sizeof(s_load.name), "%s", s_info[index].name);
    s_load.started_at = lv_tick_get();
    if (selected != track) {
        const edit_cmd_t cmd = {.type = CMD_SELECT_TRACK, .a = track};
        (void)state_apply(&cmd);
    }
    char b[64];
    snprintf(b, sizeof(b), "LOADING %s", s_info[index].name);
    status_store(b, 1);
    return 0;
}

static uint8_t patterns_rename(uint8_t kind, uint8_t index)
{
    if (index >= s_count) return 1u;
    if (sloop_ui_transport_active()) {
        status_store("STOP BEFORE RENAME", 2);
        return 1u;
    }
    if (!sloop_ui_text_open("RENAME PATTERN", s_info[index].name, SLOOP_PATTERN_NAME_MAX, 1)) {
        status_store("RENAME ERROR", 2);
        return 2u;
    }
    s_rename_active = true;
    s_rename_kind = kind;
    snprintf(s_rename_name, sizeof(s_rename_name), "%s", s_info[index].name);
    status_store("RENAME", 1);
    return 0;
}

static uint8_t patterns_delete(uint8_t kind, uint8_t index)
{
    if (index >= s_count) return 1u;
    if (sloop_ui_transport_active()) {
        s_armed = 0xFFu;
        status_store("STOP BEFORE DELETE", 2);
        return 1u;
    }
    if (s_armed == index && lv_tick_elaps(s_armed_at) < PAT_DELETE_ARM_MS) {
        s_armed = 0xFFu;
        const bool ok = sloop_patterns_delete(kind, s_info[index].name);
        status_store(ok ? "DELETED" : "DELETE ERROR", ok ? 1u : 2u);
        patterns_reload();
        return ok ? 0u : 2u;
    }
    s_armed = index;
    s_armed_at = lv_tick_get();
    status_store("DELETE? TAP AGAIN", 2);
    return 0u;
}

/* 返回 0 = 受理 / 1 = 拒绝（走带中/无数据）/ 2 = 失败。 */
static uint8_t patterns_action(uint8_t kind, uint8_t index, uint8_t action)
{
    if (action == PAT_ACT_KIND) {
        if (kind != s_kind) {
            s_kind = kind;
            s_first = 0;
            s_sel = 0xFFu;
            s_armed = 0xFFu;
            status_store("", 0);
            patterns_reload();
        }
        return 0u;
    }
    if (index >= s_count) return 1u;
    s_sel = index;
    switch (action) {
    case PAT_ACT_LOAD: return patterns_load(kind, index);
    case PAT_ACT_RENAME: return patterns_rename(kind, index);
    case PAT_ACT_DELETE: return patterns_delete(kind, index);
    default: s_armed = 0xFFu; return 0u;
    }
}

/* 页面 / console 共用：把 clip 应用到一条轨。调用前该轨步数据须可读。 */
bool sloop_ui_pattern_apply(uint8_t kind, const char *name, uint8_t track, uint8_t *len,
                            uint16_t *dropped, char *status, size_t status_n)
{
    if (status != NULL && status_n > 0u) status[0] = '\0';
    if (name == NULL || (kind == SLOOP_PATTERN_KIND_PIANO ? track >= 3u : track != 3u) ||
        kind > SLOOP_PATTERN_KIND_DRUM) {
        if (status != NULL) snprintf(status, status_n, "invalid");
        return false;
    }
    portENTER_CRITICAL(&s_lib_mux);
    if (s_lib_busy) {
        portEXIT_CRITICAL(&s_lib_mux);
        if (status != NULL) snprintf(status, status_n, "busy");
        return false;
    }
    s_lib_busy = true;
    portEXIT_CRITICAL(&s_lib_mux);

    bool ok = false;
    sloop_clip_t clip;
    memset(&clip, 0, sizeof(clip));
    const uint8_t track_len = sloop_ui_seq_len(track);
    if (!sloop_patterns_read(kind, name, &clip, s_notes, SLOOP_SMF_MAX_NOTES)) {
        if (status != NULL) snprintf(status, status_n, "read");
    } else if (track_len == 0u || !sloop_ui_steps(track, s_steps)) {
        if (status != NULL) snprintf(status, status_n, "read");
    } else {
        for (uint8_t i = 0; i < SLOOP_UI_NSTEP; i++) {
            s_pat_steps[i].idx = i;
            s_pat_steps[i].step = s_steps[i];
        }
        uint8_t new_len = 0;
        uint16_t drop = 0;
        size_t n = seq_clip_to_track(&clip, s_notes, track_len, s_pat_steps, &new_len, &drop);
        if (n == 0u || new_len == 0u) {
            if (status != NULL) snprintf(status, status_n, "invalid");
        } else {
            bool applied = true;
            if (new_len != track_len) {
                edit_cmd_t cmd = {.type = CMD_SET_PARAM, .a = track, .b = L_P_SLEN, .v = new_len};
                applied = state_apply(&cmd);
            }
            if (applied && kind == SLOOP_PATTERN_KIND_PIANO) {
                for (uint8_t i = 0; i < new_len; i++) {
                    const sloop_ui_step_t *src = &s_pat_steps[i].step;
                    s_batch[i].idx = i;
                    s_batch[i].step = (sloop_step_t){
                        .n = src->synth.n,
                        .vel = src->synth.vel,
                        .time = src->synth.time,
                        .flags = src->synth.flags,
                        .lvl = src->synth.lvl,
                        .rat = src->synth.rat,
                    };
                    memcpy(s_batch[i].step.note, src->synth.note, sizeof s_batch[i].step.note);
                }
                const edit_cmd_t cmd = {.type = CMD_STEP_WRITE, .a = track, .n = new_len, .p = s_batch};
                applied = state_apply(&cmd);
            } else if (applied) {
                for (uint8_t i = 0; i < new_len && applied; i++) {
                    sloop_dstep_t d;
                    d.on[0] = (uint8_t)(s_pat_steps[i].step.drum.on & 0xFFu);
                    d.on[1] = (uint8_t)(s_pat_steps[i].step.drum.on >> 8);
                    memcpy(d.lvl, s_pat_steps[i].step.drum.lvl, sizeof d.lvl);
                    memcpy(d.rat, s_pat_steps[i].step.drum.rat, sizeof d.rat);
                    const edit_cmd_t cmd = {.type = CMD_DRUM_STEP_WRITE, .b = i, .p = &d};
                    applied = state_apply(&cmd);
                }
            }
            if (applied) {
                if (len != NULL) *len = new_len;
                if (dropped != NULL) *dropped = drop;
                if (status != NULL) snprintf(status, status_n, "LOADED");
                ok = true;
            } else if (status != NULL) {
                snprintf(status, status_n, "rejected");
            }
        }
    }

    portENTER_CRITICAL(&s_lib_mux);
    s_lib_busy = false;
    portEXIT_CRITICAL(&s_lib_mux);
    return ok;
}

bool sloop_ui_pattern_save(uint8_t kind, const char *name, uint8_t track, char *status,
                           size_t status_n)
{
    if (status != NULL && status_n > 0u) status[0] = '\0';
    if (name == NULL || (kind == SLOOP_PATTERN_KIND_PIANO ? track >= 3u : track != 3u) ||
        kind > SLOOP_PATTERN_KIND_DRUM) {
        if (status != NULL) snprintf(status, status_n, "invalid");
        return false;
    }
    if (sloop_ui_transport_active()) {
        if (status != NULL) snprintf(status, status_n, "playing");
        return false;
    }
    portENTER_CRITICAL(&s_lib_mux);
    if (s_lib_busy) {
        portEXIT_CRITICAL(&s_lib_mux);
        if (status != NULL) snprintf(status, status_n, "busy");
        return false;
    }
    s_lib_busy = true;
    portEXIT_CRITICAL(&s_lib_mux);

    bool ok = false;
    const uint8_t len = sloop_ui_seq_len(track);
    if (len == 0u || !sloop_ui_steps(track, s_steps)) {
        if (status != NULL) snprintf(status, status_n, "read");
    } else {
        sloop_clip_t clip;
        memset(&clip, 0, sizeof(clip));
        seq_track_to_clip(&s_steps[0], len, kind, &clip, s_notes, SLOOP_SMF_MAX_NOTES);
        ok = sloop_patterns_save(kind, name, &clip, s_notes);
        if (status != NULL) snprintf(status, status_n, ok ? "SAVED" : "save");
    }

    portENTER_CRITICAL(&s_lib_mux);
    s_lib_busy = false;
    portEXIT_CRITICAL(&s_lib_mux);
    return ok;
}

static void load_pump(void)
{
    if (!s_load.active) return;
    if (!sloop_ui_steps_valid(s_load.track)) {
        if (lv_tick_elaps(s_load.started_at) < PAT_LOAD_WAIT_MS) return; /* 还在等设备整轨装载 */
        s_load.active = false;
        status_store("FM-1: TRACK NOT READY", 2);
        return;
    }
    char status[16] = "";
    uint8_t len = 0;
    uint16_t dropped = 0;
    const char *name = s_load.name;
    s_load.active = false;
    if (name[0] == '\0' || !sloop_ui_pattern_apply(s_load.kind, name, s_load.track, &len, &dropped,
                                                   status, sizeof status)) {
        char b[64];
        snprintf(b, sizeof(b), "LOAD ERROR: %s", status[0] ? status : "?");
        status_store(b, 2);
        return;
    }
    char b[64];
    if (dropped > 0u) {
        snprintf(b, sizeof(b), "LOADED %u STEPS (%u DROPPED)", (unsigned)len, (unsigned)dropped);
    } else {
        snprintf(b, sizeof(b), "LOADED %u STEPS", (unsigned)len);
    }
    status_store(b, 1);
}

/* ------------------------------------------------------------- 绘制 --- */

static void pat_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h,
                     uint32_t color, int32_t radius)
{
    seq_draw_rect(layer, x + s_dx, y + s_dy, w, h, color, radius);
}

static void pat_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                     int32_t h, uint32_t color, lv_text_align_t align, const char *text)
{
    const int32_t line = (int32_t)lv_font_get_line_height(font);
    seq_draw_text(layer, font, x + s_dx, y + s_dy + (h - line) / 2, w, line, color, align, text);
}

static void draw_chip(lv_layer_t *layer, int32_t x, const char *text, bool active)
{
    pat_rect(layer, x, PAT_CHIP_Y, PAT_CHIP_W, PAT_CHIP_H, active ? UI_ACCENT : UI_PANEL_HI, 7);
    pat_text(layer, &lv_font_montserrat_16, x + 2, PAT_CHIP_Y, PAT_CHIP_W - 4, PAT_CHIP_H,
             active ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, text);
}

static void draw_thumb(lv_layer_t *layer, int32_t x, int32_t y, const pat_thumb_t *t,
                       const sloop_pattern_info_t *info)
{
    const uint32_t accent = s_kind == SLOOP_PATTERN_KIND_DRUM ? ui_track_color(3) : UI_ACCENT;
    pat_rect(layer, x, y, PAT_THUMB_W, PAT_THUMB_H, UI_PANEL_HI, 5);
    const uint8_t cols = info->steps > 0u ? info->steps : 1u;
    const uint8_t rows = t->rows > 0u ? t->rows : 1u;
    for (uint8_t c = 0; c < cols; c++) {
        if ((c / 4u) % 2u == 0u) continue;
        const int32_t x1 = x + ((int32_t)c * PAT_THUMB_W) / cols;
        const int32_t x2 = x + ((int32_t)(c + 1) * PAT_THUMB_W) / cols;
        pat_rect(layer, x1, y + 2, x2 - x1, PAT_THUMB_H - 4, UI_PANEL, 0);
    }
    for (uint8_t r = 0; r < rows; r++) {
        const int32_t y1 = y + 2 + ((int32_t)r * (PAT_THUMB_H - 4)) / rows;
        const int32_t y2 = y + 2 + ((int32_t)(r + 1) * (PAT_THUMB_H - 4)) / rows;
        for (uint8_t c = 0; c < cols; c++) {
            if ((t->bits[r] & ((uint64_t)1u << c)) == 0u) continue;
            const int32_t x1 = x + ((int32_t)c * PAT_THUMB_W) / cols;
            const int32_t x2 = x + ((int32_t)(c + 1) * PAT_THUMB_W) / cols;
            pat_rect(layer, x1 + 1, y1 + 1, x2 - x1 > 2 ? x2 - x1 - 2 : 1,
                     y2 - y1 > 2 ? y2 - y1 - 2 : 1, accent, 1);
        }
    }
}

static void draw_row(lv_layer_t *layer, uint8_t r)
{
    const uint8_t index = (uint8_t)(s_first + r);
    if (index >= s_count) return;
    const sloop_pattern_info_t *info = &s_info[index];
    const int32_t y = PAT_LIST_Y0 + (int32_t)r * PAT_ROW_PITCH;
    const bool sel = index == s_sel;
    pat_rect(layer, PAT_LIST_X0, y, PAT_ROW_W, PAT_ROW_H, sel ? UI_PANEL_SEL : UI_PANEL, 8);
    if (s_armed == index) {
        pat_rect(layer, PAT_LIST_X0, y, PAT_ROW_W, 2, UI_ERROR, 0);
        pat_rect(layer, PAT_LIST_X0, y + PAT_ROW_H - 2, PAT_ROW_W, 2, UI_ERROR, 0);
        pat_rect(layer, PAT_LIST_X0, y, 2, PAT_ROW_H, UI_ERROR, 0);
        pat_rect(layer, PAT_LIST_X0 + PAT_ROW_W - 2, y, 2, PAT_ROW_H, UI_ERROR, 0);
    }

    draw_thumb(layer, PAT_LIST_X0 + PAT_THUMB_X, y + PAT_THUMB_Y, &s_thumb[index], info);

    pat_text(layer, &lv_font_montserrat_20, PAT_LIST_X0 + PAT_NAME_X, y + PAT_NAME_Y,
             PAT_NAME_W, PAT_NAME_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, info->name);
    char b[40];
    snprintf(b, sizeof(b), "%u steps - %u %s", (unsigned)info->steps, (unsigned)info->notes,
             s_kind == SLOOP_PATTERN_KIND_DRUM ? "hits" : "notes");
    pat_text(layer, &lv_font_montserrat_14, PAT_LIST_X0 + PAT_NAME_X, y + PAT_INFO_Y,
             PAT_NAME_W, PAT_INFO_H, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, b);

    static const char *const k_btn[3] = {"Load", "Rename", "Delete"};
    for (uint8_t a = 0; a < 3; a++) {
        const uint32_t fg = a == 2u ? UI_ERROR : UI_TEXT;
        pat_rect(layer, PAT_LIST_X0 + PAT_BTN_X0 + (int32_t)a * PAT_BTN_PITCH, y + PAT_BTN_Y,
                 PAT_BTN_W, PAT_BTN_H, UI_PANEL_HI, 7);
        pat_text(layer, &lv_font_montserrat_16, PAT_LIST_X0 + PAT_BTN_X0 + (int32_t)a * PAT_BTN_PITCH,
                 y + PAT_BTN_Y, PAT_BTN_W, PAT_BTN_H, fg, LV_TEXT_ALIGN_CENTER, k_btn[a]);
    }
}

static void patterns_draw(lv_layer_t *layer)
{
    char status[64];
    uint8_t color;
    portENTER_CRITICAL(&s_ui_mux);
    snprintf(status, sizeof(status), "%s", s_status);
    color = s_status_color;
    portEXIT_CRITICAL(&s_ui_mux);

    pat_text(layer, &lv_font_montserrat_28, PAT_TITLE_X, PAT_TITLE_Y, PAT_TITLE_W, PAT_TITLE_H,
             UI_TEXT, LV_TEXT_ALIGN_LEFT, "MIDI patterns");
    draw_chip(layer, PAT_CHIP_X0, "Piano roll", s_kind == SLOOP_PATTERN_KIND_PIANO);
    draw_chip(layer, PAT_CHIP_X0 + PAT_CHIP_W + PAT_CHIP_GAP, "Drums",
              s_kind == SLOOP_PATTERN_KIND_DRUM);
    if (s_bad > 0u && status[0] == '\0') {
        snprintf(status, sizeof(status), "%u BAD FILES", (unsigned)s_bad);
        color = 2u;
    }
    pat_text(layer, &lv_font_montserrat_16, PAT_STATUS_X, PAT_STATUS_Y, PAT_STATUS_W,
             PAT_STATUS_H, color == 2u ? UI_ERROR : color == 1u ? UI_ACCENT : UI_TEXT_DIM,
             LV_TEXT_ALIGN_RIGHT, status);

    if (s_count == 0u) {
        pat_text(layer, &lv_font_montserrat_20, 24, 180, PAT_PAGE_W - 48, 40, UI_TEXT_DIM,
                 LV_TEXT_ALIGN_CENTER, s_kind == SLOOP_PATTERN_KIND_DRUM
                                             ? "No saved drum patterns yet"
                                             : "No saved piano patterns yet");
        pat_text(layer, &lv_font_montserrat_16, 24, 224, PAT_PAGE_W - 48, 28, UI_TEXT_DIM,
                 LV_TEXT_ALIGN_CENTER,
                 "Save one from the sequencer (SEQ PATTERN SAVE) or with PAT SAVE");
        return;
    }

    for (uint8_t r = 0; r < PAT_VISIBLE; r++) {
        if (s_first + r >= s_count) break;
        draw_row(layer, r);
    }
}

/* ----------------------------------------------------------- 触摸 --- */

static void point_of(lv_obj_t *obj, int32_t *x, int32_t *y)
{
    lv_indev_t *indev = lv_indev_active();
    lv_area_t a;
    lv_point_t p;
    *x = *y = -1;
    if (indev == NULL) return;
    lv_indev_get_point(indev, &p);
    lv_obj_get_coords(obj, &a);
    *x = p.x - a.x1;
    *y = p.y - a.y1;
}

static void patterns_event_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DRAW_MAIN) {
        lv_area_t a;
        lv_obj_get_coords(obj, &a);
        s_dx = a.x1;
        s_dy = a.y1;
        patterns_draw(lv_event_get_layer(e));
        return;
    }
    if (code == LV_EVENT_PRESSED) {
        int32_t x, y;
        point_of(obj, &x, &y);
        s_press_x = (int16_t)x;
        s_press_y = (int16_t)y;
        s_pressed = true;
        s_drag = false;
        if (y < PAT_LIST_Y0) (void)page_patterns_tap((int16_t)x, (int16_t)y, NULL);
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        int32_t x, y;
        point_of(obj, &x, &y);
        if (s_pressed && s_count > PAT_VISIBLE) {
            const int delta = (int)(y - s_press_y);
            if (delta <= -(int)PAT_ROW_PITCH || delta >= (int)PAT_ROW_PITCH) {
                if (delta < 0 && s_first + PAT_VISIBLE < s_count) s_first++;
                if (delta > 0 && s_first > 0u) s_first--;
                s_press_y = (int16_t)y;
                s_drag = true;
                scroll_clamp();
                thumb_fill_visible();
                invalidate();
            }
        }
        return;
    }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST || code == LV_EVENT_INDEV_RESET) {
        if (code == LV_EVENT_RELEASED && s_pressed && !s_drag) {
            int32_t x, y;
            point_of(obj, &x, &y);
            (void)page_patterns_tap((int16_t)x, (int16_t)y, NULL);
        }
        s_pressed = false;
        s_drag = false;
        invalidate();
    }
}

/* ------------------------------------------------------------ 页面 --- */

lv_obj_t *page_patterns_build(lv_obj_t *parent)
{
    s_obj = lv_obj_create(parent);
    UI_BUILD_CHECK(s_obj);
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_scrollable(s_obj, false);
    lv_obj_set_clickable(s_obj, true);
    lv_obj_set_pos(s_obj, 0, 0);
    lv_obj_set_size(s_obj, PAT_PAGE_W, PAT_PAGE_H);
    lv_obj_add_event_cb(s_obj, patterns_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_obj, patterns_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_obj, patterns_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_obj, patterns_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_obj, patterns_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(s_obj, patterns_event_cb, LV_EVENT_INDEV_RESET, NULL);
    s_pressed = false;
    s_drag = false;
    s_shown_sig = 0xFFFFFFFFu;
    patterns_reload();
    return parent;
}

void page_patterns_forget(void)
{
    s_obj = NULL;
    s_pressed = false;
    s_drag = false;
    s_load.active = false;
    s_rename_active = false;
    s_was_current = false;
}

void page_patterns_update(const app_state_t *st)
{
    (void)st;
    if (s_obj == NULL) return;

    const bool current = sloop_ui_current_page() == APP_PAGE_PATTERNS;
    if (current && (!s_was_current || lv_tick_elaps(s_refresh_at) >= PAT_REFRESH_MS)) {
        patterns_reload();
    }
    s_was_current = current;

    if (s_rename_active) {
        char text[SLOOP_PATTERN_NAME_MAX + 1];
        if (sloop_ui_text_poll(text, sizeof text)) {
            s_rename_active = false;
            const bool ok = sloop_patterns_rename(s_rename_kind, s_rename_name, text);
            status_store(ok ? "RENAMED" : "RENAME ERROR", ok ? 1u : 2u);
            patterns_reload();
        } else if (!sloop_ui_text_active()) {
            s_rename_active = false; /* 取消 / tab 关闭：没有结果 */
        }
    }

    load_pump();
    scroll_clamp();

    if (s_sig != s_shown_sig) {
        s_shown_sig = s_sig;
        invalidate();
    }
}

bool page_patterns_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    pat_hit_t h;
    if (!page_patterns_layout_hit(x, y, s_kind, s_count, s_first, &h)) return false;
    const uint8_t err = patterns_action(h.kind, h.row, h.action);
    if (out != NULL) {
        out->kind = SLOOP_TAP_PATTERNS;
        out->a = h.kind;
        out->b = h.row;
        out->d = (int8_t)h.action;
        out->v = (int16_t)s_count;
        out->err = err;
    }
    invalidate();
    return true;
}
