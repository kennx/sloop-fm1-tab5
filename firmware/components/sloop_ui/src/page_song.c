/*
 * SONG 编排编辑器（5D-3 Task 2）：保留 section / chain / SONG REC，主体与 Sloop Go
 * SongScreen 一致。一个无样式全页对象自绘，绘制与 TAP/触摸命中只使用本文件的布局宏。
 *
 * READ 会直接从 view 重读并丢弃未提交修改（与 Sloop Go 一致，不另加确认框）；COMPANION
 * 同时登记一次 BK_GET。普通 update/RELOAD 只在缓冲干净时接纳新配置，dirty 或 SEND 中
 * 绝不覆盖编辑。SEND 展开折叠卡为 1..16 个独立条目；LOCAL 同步完成，COMPANION 等 BK
 * 工作流结束后按 rc 决定重读清 dirty 或保留编辑并显示原因。READ/SEND 在忙碌时拒绝。
 */
#include "theme.h"

#include <esp_attr.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "page_seq_roll.h"
#include "song_editor.h"
#include "sloop_state.h"
#include "sloop_store.h"
#include "view.h"

#define SONG_W UI_W
#define SONG_H (UI_H - UI_TAB_BAR_H)
#define SONG_SECTIONS SLOOP_STORE_PROJECTS
#define SONG_VISIBLE_CARDS 8u
#define SONG_REPEAT_FIRST_MS 450u
#define SONG_REPEAT_NEXT_MS 90u

#define SONG_STATUS_Y 8
#define SONG_CARD_Y 64
#define SONG_CARD_H 62
#define SONG_CARD_X0 16
#define SONG_CARD_W 300
#define SONG_CARD_PITCH 312
#define SONG_ACT_Y 134
#define SONG_ACT_H 40
#define SONG_SEC_X0 16
#define SONG_MODE_X0 640
#define SONG_ACT_PITCH 148
#define SONG_ACT_W 140
#define SONG_EDITOR_Y 182
#define SONG_EDITOR_H 330
#define SONG_ENTRY_X0 16
#define SONG_ENTRY_W 140
#define SONG_ENTRY_PITCH 148
#define SONG_ENTRY_H 314
#define SONG_BOTTOM_Y 520
#define SONG_BOTTOM_H 112
#define SONG_CTL_Y 570
#define SONG_CTL_H 44
#define SONG_LOOP_X 360
#define SONG_LOOP_W 140
#define SONG_ADD_X 540
#define SONG_READ_X 740
#define SONG_SEND_X 940
#define SONG_CTL_W 180
#define SONG_SEND_W 220
/* 编排卡内几何：绘制与命中必须取同一组宏（卡内坐标，相对卡左上）。 */
#define SONG_ENTRY_BTN_Y 8
#define SONG_ENTRY_BTN_H 38
#define SONG_ENTRY_BTN_W 30
#define SONG_ENTRY_LEFT_X 38
#define SONG_ENTRY_RIGHT_X 70
#define SONG_ENTRY_DELETE_X 102
#define SONG_ENTRY_SEC_X 8
#define SONG_ENTRY_SEC_Y 58
#define SONG_ENTRY_SEC_W 58
#define SONG_ENTRY_SEC_H 46
#define SONG_ENTRY_SEC_PITCH_X 68
#define SONG_ENTRY_SEC_PITCH_Y 50
#define SONG_ENTRY_STEP_W 36
#define SONG_ENTRY_STEP_H 42
#define SONG_ENTRY_STEP_MINUS_X 6
#define SONG_ENTRY_STEP_PLUS_X 98
#define SONG_ENTRY_STEP_LABEL_X 42
#define SONG_ENTRY_STEP_LABEL_W 56
#define SONG_ENTRY_STEP_LABEL_DY (-10)
#define SONG_ENTRY_BARS_Y 174
#define SONG_ENTRY_TIMES_Y 246

static const char *const k_sec_text[4] = {"STORE", "LOAD", "ERASE", "JUMP"};
static const char *const k_top_text[4] = {"SONG", "CHAIN", "CANCEL", "REC"};
static const uint8_t k_sec_act[4] = {
    SLOOP_SONG_STORE, SLOOP_SONG_LOAD, SLOOP_SONG_ERASE, SLOOP_SONG_JUMP,
};
static const uint8_t k_top_act[4] = {
    SLOOP_SONG_MODE, SLOOP_SONG_CHAIN, SLOOP_SONG_CANCEL, SLOOP_SONG_REC,
};
static const char *const k_seq_token[8] = {"IDLE", "OK", "EMPTY", "INVALID",
                                           "FULL", "BLOCKED", "FROZEN", "ERROR"};
static const char *const k_rec_text[3] = {"OFF", "ARMED", "RECORDING"};

static lv_obj_t *s_obj;
static EXT_RAM_BSS_ATTR song_editor_t s_ed;
static EXT_RAM_BSS_ATTR sloop_song_config_t s_source;
static EXT_RAM_BSS_ATTR char s_status_text[64];
static EXT_RAM_BSS_ATTR char s_status_echo[64];
static bool s_ed_valid, s_dirty, s_sending, s_source_valid;
static bool s_buffer_companion;
static uint8_t s_status_color;
static uint8_t s_sec, s_entry, s_first;
static bool s_collect;
static uint8_t s_chain_list[SLOOP_SONG_CHAIN_MAX], s_chain_n;
static portMUX_TYPE s_ui_mux = portMUX_INITIALIZER_UNLOCKED;

static uint8_t s_press_ctl = 0xFFu, s_press_row;
static int16_t s_press_x;
static uint32_t s_repeat_at;

typedef struct {
    sloop_song_snapshot_t song;
    song_editor_t ed;
    char status[64];
    uint8_t sec, entry, first, collect, status_color;
    uint8_t valid, dirty, sending, stale, companion;
} song_key_t;
static EXT_RAM_BSS_ATTR song_key_t s_key;
static bool s_key_valid;
static int32_t s_dx, s_dy;
static void song_draw(lv_layer_t *layer, const song_key_t *key);

static char scene_letter(uint8_t scene)
{
    return scene < SONG_SECTIONS ? (char)('A' + scene) : '-';
}

static void status_store(const char *text, uint8_t color)
{
    portENTER_CRITICAL(&s_ui_mux);
    snprintf(s_status_text, sizeof(s_status_text), "%s", text);
    s_status_color = color;
    portEXIT_CRITICAL(&s_ui_mux);
}

const char *page_song_status_text(void)
{
    portENTER_CRITICAL(&s_ui_mux);
    snprintf(s_status_echo, sizeof(s_status_echo), "%s", s_status_text);
    portEXIT_CRITICAL(&s_ui_mux);
    return s_status_echo;
}

static void invalidate(void)
{
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

static void song_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h,
                      uint32_t color, int32_t radius)
{
    seq_draw_rect(layer, x + s_dx, y + s_dy, w, h, color, radius);
}

static void song_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                      int32_t h, uint32_t color, lv_text_align_t align, const char *text)
{
    const int32_t line = (int32_t)lv_font_get_line_height(font);
    if (strchr(text, '\n') != NULL) seq_draw_text(layer, font, x + s_dx, y + s_dy, w, h, color, align, text);
    else seq_draw_text(layer, font, x + s_dx, y + s_dy + (h - line) / 2, w, line, color, align, text);
}

static void song_chip(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h,
                      const char *text, bool active, bool enabled)
{
    const uint32_t bg = active ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_PANEL;
    const uint32_t fg = active ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM;
    song_rect(layer, x, y, w, h, bg, 7);
    song_text(layer, &lv_font_montserrat_16, x + 2, y, w - 4, h, fg, LV_TEXT_ALIGN_CENTER, text);
}

static uint8_t seq_rc(uint8_t status)
{
    return status == SEQ_STATUS_OK ? 0u : status;
}

/* 一次动作的结果只看 state_apply 的布尔值：COMPANION 下执行端拒绝时状态层**不刷新**
 * seq_status（上一次编辑的 OK/BLOCKED 会留在那里），读它会把没发生的写显示成成功。 */
static uint8_t song_apply_result(const edit_cmd_t *cmd)
{
    if (!state_apply(cmd)) return SEQ_STATUS_BLOCKED;
    return seq_rc(state_read_seq_status());
}

static void status_seq(uint8_t err, const char *what)
{
    char b[64];
    snprintf(b, sizeof(b), "%s: %s", what, err < 8u ? k_seq_token[err] : "ERROR");
    status_store(b, err == SEQ_STATUS_IDLE ? 0u : 2u);
}

static void status_section(uint8_t act, uint8_t sec, uint8_t err)
{
    char b[64];
    snprintf(b, sizeof(b), "%s %c: %s", k_sec_text[act & 3u], scene_letter(sec),
             err == 0u ? "OK" : err < 8u ? k_seq_token[err] : "ERROR");
    status_store(b, err == 0u ? 1u : 2u);
}

static void chain_preview(void)
{
    char b[64] = "CHAIN:";
    size_t n = strlen(b);
    for (uint8_t i = 0; i < s_chain_n && n + 3u < sizeof(b); i++) {
        b[n++] = ' ';
        b[n++] = scene_letter(s_chain_list[i]);
    }
    b[n] = '\0';
    status_store(b, 3);
}

static void song_select_section(uint8_t sec)
{
    if (sec >= SONG_SECTIONS) return;
    s_sec = sec;
    if (s_collect) {
        if (s_chain_n >= SLOOP_SONG_CHAIN_MAX) status_store("CHAIN: FULL", 2);
        else {
            s_chain_list[s_chain_n++] = sec;
            chain_preview();
        }
    }
}

static void scroll_to_entry(void)
{
    if (s_entry < s_first) s_first = s_entry;
    if (s_entry >= s_first + SONG_VISIBLE_CARDS) s_first = s_entry - SONG_VISIBLE_CARDS + 1u;
    if (s_ed.count <= SONG_VISIBLE_CARDS) s_first = 0;
    else if (s_first > s_ed.count - SONG_VISIBLE_CARDS) s_first = s_ed.count - SONG_VISIBLE_CARDS;
}

static bool song_transport_active(void)
{
    app_state_t st;
    sloop_ui_view_copy(&st);
    return st.core.playing || st.song.running;
}

static bool song_edit_allowed(void)
{
    if (s_sending || sloop_ui_song_busy()) {
        /* SEND 成功后会整份重读并清 dirty；期间放行编辑会被那次重读静默覆盖。 */
        status_store(s_sending ? "SEND IN PROGRESS" : "SONG BUSY", 3);
        return false;
    }
    if (!s_ed_valid) {
        status_store("SONG N/A - READ", 2);
        return false;
    }
    if (!sloop_ui_companion() && !sloop_store_ready()) {
        status_store("NO STORAGE", 2);
        return false;
    }
    if (song_transport_active()) {
        status_store("STOP FIRST", 2);
        return false;
    }
    return true;
}

static bool song_read(bool *accepted)
{
    *accepted = false;
    if (s_sending || sloop_ui_song_busy()) {
        status_store("SONG BUSY", 3);
        return true;
    }
    sloop_song_config_t cfg;
    if (!sloop_ui_song_config(&cfg) || !song_editor_load(&s_ed, &cfg)) {
        /* 读不到时保留现有缓冲（含 dirty）：丢弃编辑却留下 SEND* 更糟。 */
        status_store("READ N/A", 2);
        return true;
    }
    s_source = cfg;
    s_source_valid = true;
    s_ed_valid = true;
    s_dirty = false;
    s_entry = 0;
    s_first = 0;
    if (sloop_ui_companion()) {
        sloop_ui_song_refresh();
        status_store("READ REQUESTED", 3);
    } else {
        status_store("READ LOCAL", 1);
    }
    *accepted = true;
    invalidate();
    return true;
}

static void song_send_done(void)
{
    const uint8_t rc = sloop_ui_song_rc();
    s_sending = false;
    if (rc == 0u) {
        sloop_song_config_t cfg;
        if (sloop_ui_song_config(&cfg) && song_editor_load(&s_ed, &cfg)) {
            s_source = cfg;
            s_source_valid = true;
            s_ed_valid = true;
            s_dirty = false;
            if (s_entry >= s_ed.count) s_entry = s_ed.count - 1u;
            scroll_to_entry();
            status_store("SONG SENT", 1);
            return;
        }
    }
    if (rc == 3u) status_store("STOP FIRST", 2);
    else if (rc == 0xFFu) status_store("SEND LINK ERROR", 2);
    else {
        char b[40];
        snprintf(b, sizeof(b), "SEND ERROR rc=%u", (unsigned)rc);
        status_store(b, 2);
    }
}

static bool song_send(bool *accepted)
{
    *accepted = false;
    if (s_sending || sloop_ui_song_busy()) {
        status_store("SONG BUSY", 3);
        return true;
    }
    if (!song_edit_allowed()) return true;
    sloop_song_config_t cfg;
    if (!song_editor_expand(&s_ed, &cfg)) {
        status_store("INVALID SONG", 2);
        return true;
    }
    edit_cmd_t cmd = {.type = CMD_SONG_SET, .p = &cfg};
    const uint8_t err = song_apply_result(&cmd);
    if (err != 0u) {
        if (err == SEQ_STATUS_BLOCKED) status_store("STOP FIRST", 2);
        else status_seq(err, "SEND");
        return true;
    }
    if (sloop_ui_companion()) {
        s_sending = true; /* state_apply 已同步登记 BK 写，busy 位在返回前已置。 */
        status_store("SENDING...", 3);
    } else if (sloop_ui_song_config(&cfg) && song_editor_load(&s_ed, &cfg)) {
        s_source = cfg;
        s_source_valid = true;
        s_dirty = false;
        if (s_entry >= s_ed.count) s_entry = s_ed.count - 1u;
        scroll_to_entry();
        status_store("SONG SENT", 1);
    }
    *accepted = true;
    invalidate();
    return true;
}

static bool song_edit_action(uint8_t ctl, uint8_t row, int16_t value, uint8_t *err, int16_t *result)
{
    bool accepted = false;
    *err = 0;
    *result = 0;
    if (ctl == SLOOP_SONG_EDIT_READ) {
        const bool hit = song_read(&accepted);
        *err = accepted ? 0u : SEQ_STATUS_BLOCKED;
        return hit;
    }
    if (ctl == SLOOP_SONG_EDIT_SEND) {
        const bool hit = song_send(&accepted);
        *err = accepted ? 0u : SEQ_STATUS_BLOCKED;
        return hit;
    }
    if (row >= s_ed.count && ctl != SLOOP_SONG_EDIT_ADD && ctl != SLOOP_SONG_EDIT_LOOP) return false;
    if (ctl == SLOOP_SONG_EDIT_SELECT) {
        s_entry = row;
        scroll_to_entry();
        status_store("ENTRY SELECTED", 1);
        *result = row + 1;
        return true;
    }
    if (!song_edit_allowed()) {
        *err = SEQ_STATUS_BLOCKED;
        return true;
    }
    bool changed = false;
    switch (ctl) {
    case SLOOP_SONG_EDIT_LEFT: changed = song_editor_move(&s_ed, row, -1); break;
    case SLOOP_SONG_EDIT_RIGHT: changed = song_editor_move(&s_ed, row, 1); break;
    case SLOOP_SONG_EDIT_DELETE: changed = song_editor_delete(&s_ed, row); break;
    case SLOOP_SONG_EDIT_SECTION: changed = song_editor_scene(&s_ed, row, (uint8_t)value); break;
    case SLOOP_SONG_EDIT_BARS_DN: changed = song_editor_bars_step(&s_ed, row, -1); break;
    case SLOOP_SONG_EDIT_BARS_UP: changed = song_editor_bars_step(&s_ed, row, 1); break;
    case SLOOP_SONG_EDIT_TIMES_DN: changed = song_editor_times_step(&s_ed, row, -1); break;
    case SLOOP_SONG_EDIT_TIMES_UP: changed = song_editor_times_step(&s_ed, row, 1); break;
    case SLOOP_SONG_EDIT_LOOP:
        s_ed.loop = s_ed.loop ? 0u : 1u;
        changed = true;
        break;
    case SLOOP_SONG_EDIT_ADD: changed = song_editor_add(&s_ed); break;
    default: return false;
    }
    if (!changed) {
        status_store("LIMIT", 3);
        *err = SEQ_STATUS_INVALID;
        return true;
    }
    switch (ctl) {
    case SLOOP_SONG_EDIT_LEFT: s_entry = row - 1u; break;
    case SLOOP_SONG_EDIT_RIGHT: s_entry = row + 1u; break;
    case SLOOP_SONG_EDIT_ADD: s_entry = s_ed.count - 1u; break;
    case SLOOP_SONG_EDIT_DELETE: s_entry = row >= s_ed.count ? s_ed.count - 1u : row; break;
    case SLOOP_SONG_EDIT_SECTION:
    case SLOOP_SONG_EDIT_BARS_DN:
    case SLOOP_SONG_EDIT_BARS_UP:
    case SLOOP_SONG_EDIT_TIMES_DN:
    case SLOOP_SONG_EDIT_TIMES_UP: s_entry = row; break;
    default: break; /* LOOP 不是行控件：不能拿 row=0xFF 当选中项。 */
    }
    s_dirty = true;
    scroll_to_entry();
    if (row < s_ed.count) {
        *result = ctl == SLOOP_SONG_EDIT_SECTION ? s_ed.row[row].scene
                  : ctl == SLOOP_SONG_EDIT_TIMES_DN || ctl == SLOOP_SONG_EDIT_TIMES_UP ? s_ed.row[row].times
                  : ctl == SLOOP_SONG_EDIT_BARS_DN || ctl == SLOOP_SONG_EDIT_BARS_UP ? s_ed.row[row].bars
                  : row + 1;
    } else {
        *result = song_editor_steps(&s_ed);
    }
    if (ctl == SLOOP_SONG_EDIT_LOOP) *result = s_ed.loop;
    char b[64];
    if (ctl == SLOOP_SONG_EDIT_ADD) snprintf(b, sizeof(b), "ADD: %u STEPS", (unsigned)song_editor_steps(&s_ed));
    else if (ctl == SLOOP_SONG_EDIT_LOOP) snprintf(b, sizeof(b), "LOOP %s", s_ed.loop ? "ON" : "OFF");
    else snprintf(b, sizeof(b), "ENTRY %u EDIT *", (unsigned)s_entry + 1u);
    status_store(b, 3);
    invalidate();
    return true;
}

static uint8_t song_action(uint8_t act, int16_t *value)
{
    app_state_t st;
    sloop_ui_view_copy(&st);
    *value = 0;
    if (!sloop_ui_companion() && !sloop_store_ready()) {
        status_store("NO STORAGE", 2);
        return SEQ_STATUS_ERROR;
    }
    const bool transport_active = st.core.playing || st.song.running;
    edit_cmd_t cmd = {0};
    uint8_t err;
    switch (act) {
    case SLOOP_SONG_STORE:
    case SLOOP_SONG_LOAD:
    case SLOOP_SONG_ERASE:
    case SLOOP_SONG_JUMP:
        if (act == SLOOP_SONG_ERASE && sloop_ui_companion()) {
            status_store("ERASE N/A IN COMPANION", 2);
            return SEQ_STATUS_BLOCKED;
        }
        cmd = (edit_cmd_t){.a = s_sec};
        cmd.type = act == SLOOP_SONG_STORE ? CMD_SECTION_STORE
                   : act == SLOOP_SONG_LOAD ? CMD_SECTION_LOAD
                   : act == SLOOP_SONG_ERASE ? CMD_SECTION_ERASE : CMD_SECTION_REQUEST;
        err = song_apply_result(&cmd);
        status_section(act, s_sec, err);
        return err;
    case SLOOP_SONG_MODE:
        if (transport_active) {
            status_store("STOP FIRST", 2);
            return SEQ_STATUS_BLOCKED;
        }
        {
            /* 目标模式取**输入**副本（COMPANION 下是设备 overlay）；写后不读本地 arranger 决定
             * 文本，COMPANION 的异步回执前那里仍是旧值。 */
            const bool want_song = !st.song.enabled;
            cmd = (edit_cmd_t){.type = CMD_SONG_MODE, .a = want_song ? 1u : 0u};
            err = song_apply_result(&cmd);
            if (err == 0u) {
                status_store(want_song ? "MODE: SONG" : "MODE: LOOP", 1);
                *value = (int16_t)(want_song ? 1 : 0);
            } else status_seq(err, "MODE");
            return err;
        }
    case SLOOP_SONG_REC:
        {
            /* 同 MODE：取输入副本的 REC 位算翻到哪一侧；结果文本只由 state_apply 的返回值决定。 */
            const uint8_t rec_now = st.song.srec <= 2u ? st.song.srec : 0u;
            const uint8_t rec_want = rec_now == 0u ? 1u : 0u;
            cmd = (edit_cmd_t){.type = CMD_SONG_REC};
            err = song_apply_result(&cmd);
            if (err == 0u) {
                char b[24];
                snprintf(b, sizeof(b), "REC: %s", k_rec_text[rec_want]);
                status_store(b, rec_want ? 3u : 1u);
                *value = rec_want;
            } else status_seq(err, "REC");
            return err;
        }
    case SLOOP_SONG_CHAIN:
        if (!s_collect) {
            cmd = (edit_cmd_t){.type = CMD_CHAIN_BEGIN, .a = s_sec};
            err = song_apply_result(&cmd);
            if (err != 0u) {
                status_seq(err, "CHAIN");
                return err;
            }
            s_chain_list[0] = s_sec;
            s_chain_n = 1;
            s_collect = true;
            chain_preview();
            *value = 1;
            return 0;
        }
        cmd = (edit_cmd_t){.type = CMD_CHAIN_COMMIT, .p = s_chain_list, .n = s_chain_n};
        const uint8_t n = s_chain_n;
        err = song_apply_result(&cmd);
        if (err != 0u) {
            status_seq(err, "CHAIN"); /* 拒绝保留采集列表。 */
            return err;
        }
        chain_preview();
        s_collect = false;
        s_chain_n = 0;
        *value = n;
        return 0;
    case SLOOP_SONG_CANCEL:
        cmd = (edit_cmd_t){.type = CMD_CHAIN_CANCEL};
        err = song_apply_result(&cmd);
        if (err != 0u) {
            /* 设备侧没取消：本地采集列表也保留，下一次 CHAIN 仍是 COMMIT。 */
            status_seq(err, "CHAIN");
            return err;
        }
        s_collect = false;
        s_chain_n = 0;
        status_store("CHAIN: CANCEL", 1);
        return 0;
    default:
        return SEQ_STATUS_INVALID;
    }
}

static bool inside(int16_t x, int16_t y, int32_t bx, int32_t by, int32_t w, int32_t h)
{
    return x >= bx && x < bx + w && y >= by && y < by + h;
}

typedef struct {
    uint8_t ctl, row;
    int16_t value;
} song_hit_t;

static song_hit_t song_hit(int16_t x, int16_t y)
{
    song_hit_t h = {.ctl = 0xFFu, .row = 0xFFu};
    if (inside(x, y, SONG_LOOP_X, SONG_CTL_Y, SONG_LOOP_W, SONG_CTL_H)) h.ctl = SLOOP_SONG_EDIT_LOOP;
    else if (inside(x, y, SONG_ADD_X, SONG_CTL_Y, SONG_CTL_W, SONG_CTL_H)) h.ctl = SLOOP_SONG_EDIT_ADD;
    else if (inside(x, y, SONG_READ_X, SONG_CTL_Y, SONG_CTL_W, SONG_CTL_H)) h.ctl = SLOOP_SONG_EDIT_READ;
    else if (inside(x, y, SONG_SEND_X, SONG_CTL_Y, SONG_SEND_W, SONG_CTL_H)) h.ctl = SLOOP_SONG_EDIT_SEND;
    if (h.ctl != 0xFFu) return h;
    if (y < SONG_EDITOR_Y || y >= SONG_EDITOR_Y + SONG_ENTRY_H) return h;
    const int col = (x - SONG_ENTRY_X0) / SONG_ENTRY_PITCH;
    if (col < 0 || col >= (int)SONG_VISIBLE_CARDS) return h;
    const int row = s_first + col;
    if (row >= s_ed.count) return h;
    const int cx = SONG_ENTRY_X0 + col * SONG_ENTRY_PITCH;
    const int rx = x - cx;
    const int ry = y - SONG_EDITOR_Y;
    if (rx < 0 || rx >= SONG_ENTRY_W) return (song_hit_t){.ctl = 0xFFu, .row = 0xFFu};
    h.row = (uint8_t)row;
    h.ctl = SLOOP_SONG_EDIT_SELECT;
    if (ry >= SONG_ENTRY_BTN_Y && ry < SONG_ENTRY_BTN_Y + SONG_ENTRY_BTN_H) {
        if (inside(rx, ry, SONG_ENTRY_LEFT_X, SONG_ENTRY_BTN_Y, SONG_ENTRY_BTN_W, SONG_ENTRY_BTN_H)) {
            h.ctl = SLOOP_SONG_EDIT_LEFT;
        } else if (inside(rx, ry, SONG_ENTRY_RIGHT_X, SONG_ENTRY_BTN_Y, SONG_ENTRY_BTN_W, SONG_ENTRY_BTN_H)) {
            h.ctl = SLOOP_SONG_EDIT_RIGHT;
        } else if (inside(rx, ry, SONG_ENTRY_DELETE_X, SONG_ENTRY_BTN_Y, SONG_ENTRY_BTN_W, SONG_ENTRY_BTN_H)) {
            h.ctl = SLOOP_SONG_EDIT_DELETE;
        }
    } else {
        /* 2×2 section chip：与 draw_editor 的同一组宏（含 chip 之间的 4px 缝）。 */
        const int sx = (rx - SONG_ENTRY_SEC_X) / SONG_ENTRY_SEC_PITCH_X;
        const int sy = (ry - SONG_ENTRY_SEC_Y) / SONG_ENTRY_SEC_PITCH_Y;
        if (sx >= 0 && sx < 2 && sy >= 0 && sy < 2 &&
            inside(rx, ry, SONG_ENTRY_SEC_X + sx * SONG_ENTRY_SEC_PITCH_X,
                   SONG_ENTRY_SEC_Y + sy * SONG_ENTRY_SEC_PITCH_Y, SONG_ENTRY_SEC_W, SONG_ENTRY_SEC_H)) {
            h.ctl = SLOOP_SONG_EDIT_SECTION;
            h.value = (int16_t)(sy * 2 + sx);
        } else if (inside(rx, ry, SONG_ENTRY_STEP_MINUS_X, SONG_ENTRY_BARS_Y, SONG_ENTRY_STEP_W,
                          SONG_ENTRY_STEP_H)) {
            h.ctl = SLOOP_SONG_EDIT_BARS_DN;
        } else if (inside(rx, ry, SONG_ENTRY_STEP_PLUS_X, SONG_ENTRY_BARS_Y, SONG_ENTRY_STEP_W,
                          SONG_ENTRY_STEP_H)) {
            h.ctl = SLOOP_SONG_EDIT_BARS_UP;
        } else if (inside(rx, ry, SONG_ENTRY_STEP_MINUS_X, SONG_ENTRY_TIMES_Y, SONG_ENTRY_STEP_W,
                          SONG_ENTRY_STEP_H)) {
            h.ctl = SLOOP_SONG_EDIT_TIMES_DN;
        } else if (inside(rx, ry, SONG_ENTRY_STEP_PLUS_X, SONG_ENTRY_TIMES_Y, SONG_ENTRY_STEP_W,
                          SONG_ENTRY_STEP_H)) {
            h.ctl = SLOOP_SONG_EDIT_TIMES_UP;
        }
    }
    return h;
}

static void song_tap_fill(sloop_tap_result_t *out, const song_hit_t *h, uint8_t err, int16_t value)
{
    if (out == NULL) return;
    out->kind = SLOOP_TAP_SONG_EDIT;
    out->a = h->ctl;
    out->b = h->row;
    out->v = value;
    out->err = err;
}

bool page_song_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    for (uint8_t i = 0; i < 4; i++) {
        if (inside(x, y, SONG_SEC_X0 + i * SONG_ACT_PITCH, SONG_ACT_Y, SONG_ACT_W, SONG_ACT_H)) {
            int16_t value;
            const uint8_t err = song_action(k_sec_act[i], &value);
            if (out != NULL) *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SONG_ACTION, .a = APP_PAGE_SONG,
                                                        .b = k_sec_act[i], .v = value, .d = (int8_t)s_sec, .err = err};
            return true;
        }
        if (inside(x, y, SONG_MODE_X0 + i * SONG_ACT_PITCH, SONG_ACT_Y, SONG_ACT_W, SONG_ACT_H)) {
            if (i == 2u && !s_collect) return false;
            int16_t value;
            const uint8_t err = song_action(k_top_act[i], &value);
            if (out != NULL) *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SONG_ACTION, .a = APP_PAGE_SONG,
                                                        .b = k_top_act[i], .v = value, .d = (int8_t)s_sec, .err = err};
            return true;
        }
        if (inside(x, y, SONG_CARD_X0 + i * SONG_CARD_PITCH, SONG_CARD_Y, SONG_CARD_W, SONG_CARD_H)) {
            song_select_section(i);
            if (out != NULL) *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SONG_SECTION, .a = APP_PAGE_SONG, .b = i};
            invalidate();
            return true;
        }
    }
    song_hit_t h = song_hit(x, y);
    if (h.ctl == 0xFFu) return false;
    uint8_t err;
    int16_t value;
    if (!song_edit_action(h.ctl, h.row, h.value, &err, &value)) return false;
    song_tap_fill(out, &h, err, value);
    invalidate();
    return true;
}

static void song_point(lv_obj_t *obj, int32_t *x, int32_t *y)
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

static void song_press_apply(uint8_t ctl, uint8_t row)
{
    uint8_t err;
    int16_t result;
    (void)song_edit_action(ctl, row, 0, &err, &result);
}

static bool song_repeatable(uint8_t ctl)
{
    return ctl >= SLOOP_SONG_EDIT_BARS_DN && ctl <= SLOOP_SONG_EDIT_TIMES_UP;
}

static void song_event_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DRAW_MAIN) {
        lv_layer_t *layer = lv_event_get_layer(e);
        lv_area_t a;
        lv_obj_get_coords(obj, &a);
        s_dx = a.x1;
        s_dy = a.y1;
        song_draw(layer, &s_key);
        return;
    }
    if (code == LV_EVENT_PRESSED) {
        int32_t x, y;
        song_point(obj, &x, &y);
        s_press_x = (int16_t)x;
        if (y < SONG_EDITOR_Y && page_song_tap((int16_t)x, (int16_t)y, NULL)) {
            s_press_ctl = 0xFFu;
            invalidate();
            return;
        }
        const song_hit_t h = song_hit((int16_t)x, (int16_t)y);
        s_press_ctl = h.ctl;
        s_press_row = h.row;
        if (h.ctl != 0xFFu) {
            if (h.ctl == SLOOP_SONG_EDIT_SECTION) {
                uint8_t err;
                int16_t result;
                song_edit_action(h.ctl, h.row, h.value, &err, &result);
            } else song_press_apply(h.ctl, h.row);
            s_repeat_at = lv_tick_get() + SONG_REPEAT_FIRST_MS;
        }
    } else if (code == LV_EVENT_PRESSING) {
        int32_t x, y;
        song_point(obj, &x, &y);
        if (s_press_ctl == SLOOP_SONG_EDIT_SELECT && s_ed.count > SONG_VISIBLE_CARDS) {
            const int delta = (int)(x - s_press_x);
            if (delta <= -SONG_ENTRY_PITCH || delta >= SONG_ENTRY_PITCH) {
                if (delta < 0 && s_first < s_ed.count - SONG_VISIBLE_CARDS) s_first++;
                if (delta > 0 && s_first > 0u) s_first--;
                s_press_x = (int16_t)x;
                invalidate();
            }
        }
        if (song_repeatable(s_press_ctl) && lv_tick_elaps(s_repeat_at) < 0x80000000u) {
            song_press_apply(s_press_ctl, s_press_row);
            s_repeat_at = lv_tick_get() + SONG_REPEAT_NEXT_MS;
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST || code == LV_EVENT_INDEV_RESET) {
        s_press_ctl = 0xFFu;
    }
    invalidate();
}

static void draw_status(lv_layer_t *layer, const song_key_t *k)
{
    char b[192];
    char ready[5];
    for (uint8_t i = 0; i < 4; i++) ready[i] = (k->song.ready & (1u << i)) ? scene_letter(i) : '-';
    ready[4] = '\0';
    const uint8_t rec = k->song.srec <= 2u ? k->song.srec : 0u;
    if (k->stale) {
        snprintf(b, sizeof(b), "SONG N/A  LINK/STALE\n%s", k->status);
    } else {
        char last[8] = "N/A";
        if (!k->companion) {
            if (k->song.srec_done == 0xFFu) snprintf(last, sizeof(last), "NO SONG");
            else if (k->song.srec_done != 0u) snprintf(last, sizeof(last), "%u", (unsigned)k->song.srec_done);
            else snprintf(last, sizeof(last), "none");
        }
        snprintf(b, sizeof(b), "%s  %s  ENTRY %u  BAR %u  LIVE %c  READY %s\nREC %s  CHAIN %u/%u  LAST %s  | %s",
                 k->song.enabled ? "SONG" : "LOOP", k->song.running ? "PLAY" : "STOP",
                 (unsigned)k->song.index + 1u, (unsigned)k->song.bar, scene_letter(k->song.live), ready,
                 k_rec_text[rec], (unsigned)k->song.chain_count, (unsigned)k->song.chain_index, last, k->status);
    }
    const uint32_t color = k->status_color == 2u ? UI_ERROR : k->status_color == 3u ? UI_ACCENT : UI_TEXT;
    song_text(layer, &lv_font_montserrat_16, 16, SONG_STATUS_Y, 1248, 48, color, LV_TEXT_ALIGN_LEFT, b);
}

static void draw_sections(lv_layer_t *layer, const song_key_t *k)
{
    for (uint8_t i = 0; i < 4; i++) {
        const int x = SONG_CARD_X0 + i * SONG_CARD_PITCH;
        const bool used = (k->song.ready & (1u << i)) != 0u;
        char b[32];
        snprintf(b, sizeof(b), "%c  %s%s%s", scene_letter(i), used ? "STORED" : "EMPTY",
                 k->song.live == i ? "  LIVE" : "", k->sec == i ? "  >" : "");
        song_rect(layer, x, SONG_CARD_Y, SONG_CARD_W, SONG_CARD_H,
                  k->sec == i ? UI_PANEL_SEL : UI_PANEL, 9);
        if (k->sec == i) seq_draw_outline(layer, x + s_dx, SONG_CARD_Y + s_dy, SONG_CARD_W, SONG_CARD_H, 9, UI_ACCENT);
        song_text(layer, &lv_font_montserrat_20, x + 8, SONG_CARD_Y, SONG_CARD_W - 16, SONG_CARD_H,
                  used ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, b);
        song_chip(layer, SONG_SEC_X0 + i * SONG_ACT_PITCH, SONG_ACT_Y, SONG_ACT_W, SONG_ACT_H,
                  k_sec_text[i], false, true);
        const bool hidden = i == 2u && k->collect == 0u;
        if (!hidden) song_chip(layer, SONG_MODE_X0 + i * SONG_ACT_PITCH, SONG_ACT_Y, SONG_ACT_W, SONG_ACT_H,
                               i == 1u && k->collect ? "COMMIT" : k_top_text[i],
                               (i == 0u && k->song.enabled) || (i == 1u && k->collect) ||
                                   (i == 3u && k->song.srec != 0u), true);
    }
}

static void draw_editor(lv_layer_t *layer, const song_key_t *k)
{
    song_rect(layer, 0, SONG_EDITOR_Y - 4, SONG_W, SONG_EDITOR_H + 8, UI_BG, 0);
    if (!k->valid) {
        song_text(layer, &lv_font_montserrat_20, 16, SONG_EDITOR_Y, 1248, SONG_ENTRY_H,
                  UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "ARRANGEMENT N/A - READ");
        return;
    }
    char b[40];
    for (uint8_t i = 0; i < SONG_VISIBLE_CARDS; i++) {
        const uint8_t row = k->first + i;
        if (row >= k->ed.count) break;
        const song_editor_row_t *r = &k->ed.row[row];
        const int x = SONG_ENTRY_X0 + i * SONG_ENTRY_PITCH;
        const bool sel = row == k->entry;
        song_rect(layer, x, SONG_EDITOR_Y, SONG_ENTRY_W, SONG_ENTRY_H, sel ? UI_PANEL_SEL : UI_PANEL, 9);
        if (sel) seq_draw_outline(layer, x + s_dx, SONG_EDITOR_Y + s_dy, SONG_ENTRY_W, SONG_ENTRY_H, 9, UI_ACCENT);
        snprintf(b, sizeof(b), "%02u", (unsigned)row + 1u);
        song_text(layer, &lv_font_montserrat_16, x + 4, SONG_EDITOR_Y + 8, 32, 38, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, b);
        song_chip(layer, x + SONG_ENTRY_LEFT_X, SONG_EDITOR_Y + SONG_ENTRY_BTN_Y, SONG_ENTRY_BTN_W,
                  SONG_ENTRY_BTN_H, "<", false, row > 0u);
        song_chip(layer, x + SONG_ENTRY_RIGHT_X, SONG_EDITOR_Y + SONG_ENTRY_BTN_Y, SONG_ENTRY_BTN_W,
                  SONG_ENTRY_BTN_H, ">", false, row + 1u < k->ed.count);
        song_chip(layer, x + SONG_ENTRY_DELETE_X, SONG_EDITOR_Y + SONG_ENTRY_BTN_Y, SONG_ENTRY_BTN_W,
                  SONG_ENTRY_BTN_H, "X", false, k->ed.count > 1u);
        for (uint8_t sec = 0; sec < 4; sec++) {
            char name[2] = {(char)('A' + sec), '\0'};
            song_chip(layer, x + SONG_ENTRY_SEC_X + (sec & 1u) * SONG_ENTRY_SEC_PITCH_X,
                      SONG_EDITOR_Y + SONG_ENTRY_SEC_Y + (sec >> 1u) * SONG_ENTRY_SEC_PITCH_Y,
                      SONG_ENTRY_SEC_W, SONG_ENTRY_SEC_H, name, r->scene == sec, true);
        }
        song_chip(layer, x + SONG_ENTRY_STEP_MINUS_X, SONG_EDITOR_Y + SONG_ENTRY_BARS_Y,
                  SONG_ENTRY_STEP_W, SONG_ENTRY_STEP_H, "-", false, r->bars > 1u);
        snprintf(b, sizeof(b), "BARS\n%u", (unsigned)r->bars);
        song_text(layer, &lv_font_montserrat_16, x + SONG_ENTRY_STEP_LABEL_X,
                  SONG_EDITOR_Y + SONG_ENTRY_BARS_Y + SONG_ENTRY_STEP_LABEL_DY, SONG_ENTRY_STEP_LABEL_W, 64,
                  UI_ACCENT, LV_TEXT_ALIGN_CENTER, b);
        song_chip(layer, x + SONG_ENTRY_STEP_PLUS_X, SONG_EDITOR_Y + SONG_ENTRY_BARS_Y,
                  SONG_ENTRY_STEP_W, SONG_ENTRY_STEP_H, "+", false, r->bars < SLOOP_SONG_BARS_MAX);
        song_chip(layer, x + SONG_ENTRY_STEP_MINUS_X, SONG_EDITOR_Y + SONG_ENTRY_TIMES_Y,
                  SONG_ENTRY_STEP_W, SONG_ENTRY_STEP_H, "-", false, r->times > 1u);
        snprintf(b, sizeof(b), "TIMES\n%u", (unsigned)r->times);
        song_text(layer, &lv_font_montserrat_16, x + SONG_ENTRY_STEP_LABEL_X,
                  SONG_EDITOR_Y + SONG_ENTRY_TIMES_Y + SONG_ENTRY_STEP_LABEL_DY, SONG_ENTRY_STEP_LABEL_W, 64,
                  UI_ACCENT, LV_TEXT_ALIGN_CENTER, b);
        song_chip(layer, x + SONG_ENTRY_STEP_PLUS_X, SONG_EDITOR_Y + SONG_ENTRY_TIMES_Y,
                  SONG_ENTRY_STEP_W, SONG_ENTRY_STEP_H, "+", false,
                  r->times < song_editor_max_times(&k->ed, row));
    }
    if (k->ed.count > SONG_VISIBLE_CARDS) {
        song_rect(layer, 16, SONG_EDITOR_Y + SONG_ENTRY_H + 5, 1248, 4, UI_PANEL_HI, 2);
        const int w = 1248 * SONG_VISIBLE_CARDS / k->ed.count;
        const int x = 16 + (1248 - w) * k->first / (k->ed.count - SONG_VISIBLE_CARDS);
        song_rect(layer, x, SONG_EDITOR_Y + SONG_ENTRY_H + 5, w, 4, UI_ACCENT, 2);
    }
}

static void draw_bottom(lv_layer_t *layer, const song_key_t *k)
{
    char b[80];
    song_rect(layer, 0, SONG_BOTTOM_Y, SONG_W, SONG_BOTTOM_H, UI_PANEL, 0);
    if (k->valid) snprintf(b, sizeof(b), "%u of 16 steps  |  %u bars", (unsigned)song_editor_steps(&k->ed),
                           (unsigned)song_editor_bars(&k->ed));
    else snprintf(b, sizeof(b), "N/A of 16 steps  |  N/A bars");
    song_text(layer, &lv_font_montserrat_20, 16, SONG_BOTTOM_Y + 6, 500, 34, UI_TEXT, LV_TEXT_ALIGN_LEFT, b);
    if (k->sending) song_text(layer, &lv_font_montserrat_16, 560, SONG_BOTTOM_Y + 6, 680, 34,
                              UI_ACCENT, LV_TEXT_ALIGN_RIGHT, "BK WRITE IN PROGRESS");
    song_chip(layer, SONG_LOOP_X, SONG_CTL_Y, SONG_LOOP_W, SONG_CTL_H, k->ed.loop ? "LOOP ON" : "LOOP OFF",
              k->valid && k->ed.loop, k->valid);
    song_chip(layer, SONG_ADD_X, SONG_CTL_Y, SONG_CTL_W, SONG_CTL_H, "ADD", false,
              k->valid && song_editor_steps(&k->ed) < SLOOP_SONG_ENTRIES);
    song_chip(layer, SONG_READ_X, SONG_CTL_Y, SONG_CTL_W, SONG_CTL_H, "READ", false, !k->sending);
    song_chip(layer, SONG_SEND_X, SONG_CTL_Y, SONG_SEND_W, SONG_CTL_H, k->dirty ? "SEND *" : "SEND",
              k->dirty, k->valid && !k->sending);
}

static void song_draw(lv_layer_t *layer, const song_key_t *k)
{
    draw_status(layer, k);
    draw_sections(layer, k);
    draw_editor(layer, k);
    draw_bottom(layer, k);
}

lv_obj_t *page_song_build(lv_obj_t *parent)
{
    const bool companion = sloop_ui_companion();
    if (!s_ed_valid || s_buffer_companion != companion) {
        memset(&s_ed, 0, sizeof s_ed);
        s_ed_valid = false;
        s_dirty = false;
        s_sending = false;
        s_source_valid = false;
        s_buffer_companion = companion;
    }
    s_sec = s_entry = s_first = 0;
    s_collect = false;
    s_chain_n = 0;
    s_press_ctl = 0xFFu;
    s_key_valid = false;
    status_store("", 0);
    s_obj = lv_obj_create(parent);
    UI_BUILD_CHECK(s_obj);
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_scrollable(s_obj, false);
    lv_obj_set_clickable(s_obj, true);
    lv_obj_set_pos(s_obj, 0, 0);
    lv_obj_set_size(s_obj, SONG_W, SONG_H);
    lv_obj_add_event_cb(s_obj, song_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_obj, song_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_obj, song_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_obj, song_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_obj, song_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(s_obj, song_event_cb, LV_EVENT_INDEV_RESET, NULL);
    return parent;
}

void page_song_forget(void)
{
    s_obj = NULL;
    s_key_valid = false;
    s_press_ctl = 0xFFu;
}

void page_song_update(const app_state_t *st)
{
    if (s_obj == NULL) return;
    /* 模式切换是全局的（键盘 / Device 页 / console `SYNC MODE`），页面不会重建：缓冲必须跟
     * 执行端一起作废，否则旧执行端的 dirty 编排会被 SEND 到另一侧。 */
    if (s_buffer_companion != sloop_ui_companion()) {
        memset(&s_ed, 0, sizeof s_ed);
        s_ed_valid = false;
        s_dirty = false;
        s_sending = false;
        s_source_valid = false;
        s_buffer_companion = sloop_ui_companion();
        s_collect = false;
        s_chain_n = 0;
        s_entry = 0;
        s_first = 0;
        status_store("MODE CHANGED - BUFFER RESET", 2);
        s_key_valid = false;
    }
    if (s_sending && !sloop_ui_song_busy()) song_send_done();
    sloop_song_config_t cfg;
    const bool config_valid = sloop_ui_song_config(&cfg);
    if (!s_ed_valid && config_valid) {
        if (song_editor_load(&s_ed, &cfg)) {
            s_source = cfg;
            s_source_valid = true;
            s_ed_valid = true;
        }
    } else if (s_ed_valid && !s_dirty && !s_sending && config_valid &&
               (!s_source_valid || memcmp(&cfg, &s_source, sizeof cfg) != 0)) {
        if (song_editor_load(&s_ed, &cfg)) {
            s_source = cfg;
            s_source_valid = true;
            if (s_entry >= s_ed.count) s_entry = s_ed.count - 1u;
            scroll_to_entry();
        }
    }
    song_key_t key;
    memset(&key, 0, sizeof key);
    key.song = st->song;
    key.ed = s_ed;
    key.sec = s_sec;
    key.entry = s_entry;
    key.first = s_first;
    key.collect = s_collect;
    key.valid = s_ed_valid;
    key.dirty = s_dirty;
    key.sending = s_sending;
    key.stale = sloop_ui_view_stale();
    key.companion = sloop_ui_companion();
    portENTER_CRITICAL(&s_ui_mux);
    snprintf(key.status, sizeof(key.status), "%s", s_status_text);
    key.status_color = s_status_color;
    portEXIT_CRITICAL(&s_ui_mux);
    if (!s_key_valid || memcmp(&key, &s_key, sizeof key) != 0) {
        s_key = key;
        s_key_valid = true;
        invalidate();
    }
}

bool sloop_ui_song_page_active(void)
{
    return sloop_ui_current_page() == APP_PAGE_SONG;
}

void sloop_ui_song_entry_move(int8_t delta)
{
    if (!s_ed_valid || s_ed.count == 0u) return;
    int v = (int)s_entry + delta;
    while (v < 0) v += s_ed.count;
    while (v >= s_ed.count) v -= s_ed.count;
    s_entry = (uint8_t)v;
    scroll_to_entry();
}

void sloop_ui_song_section_move(int8_t delta)
{
    int v = (int)s_sec + delta;
    while (v < 0) v += SONG_SECTIONS;
    while (v >= (int)SONG_SECTIONS) v -= SONG_SECTIONS;
    s_sec = (uint8_t)v;
}

void sloop_ui_song_load(void)
{
    int16_t value;
    (void)song_action(SLOOP_SONG_LOAD, &value);
}
