/*
 * Sequencer 页（5D-1a Task 2；规格 docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md
 * §3.6，ADR-010 音序语义）：Sloop Go SequencerScreen 的鼓格 + 控制条骨架。本任务**只读渲染**——
 * 鼓格手势与编辑（Task 3）、Now/Late 切换与 SEND（Task 4）之后接进来，控制条上的控件先画出来。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 * - 控制条 y∈[0,68)：轨色块 + `T1`/`DRM` + 引擎·预置 / kit 名、`LIVE` 芯片（Store 下换成 `STORE`
 *   并在右侧出现 `SEND`）、`CLEAR`、`FIT`、`-12`/`+12`（禁用态），右贴状态行
 *   `LEN n | drafts n | queue n`；
 * - 网格视口 y∈[68,648)：左 64px lane 名列（固定不滚），右侧是横向滚动容器里的网格——26px 步号
 *   表头 + 16 行 × 该轨 LEN 列。格宽 Fit = clamp((1280−64)/16, 4, 64) = 64；内容宽 = LEN × 格宽，
 *   超出视口靠容器横滚（默认停在步 0）。
 * - 合成轨：同样 LEN 列，但只有顶行一条「音符数」带，下方占位 `PIANO ROLL IN 5D-1B`（卷帘 5D-1b）。
 *
 * 数据：全部经 view.h 的步读口（sloop_ui_selected_track / _seq_len / _steps_valid / _step，绝对步
 * 0..63，不用 sloop_state 的 16 列步窗），COMPANION 下即 FM-1 步数据源——本文件不出现 mode 分支。
 * 播放头 = AppState 的 core.step_pos[轨]（view.c 在 COMPANION 下取 LIVE step[]；LOCAL 是
 * seq_idx 模 len），按 `pos % LEN` 落列、只在走带中画。
 *
 * 内存（账本 §0.5：STEP/TRANSPORT 留在 SEQ 组期间，SEQ→FILE / SEQ→SONG 的实测过渡余量 ⇒ 本页实测
 * 池增量须 ≤≈2KB）：四个无样式自绘 lv_obj（控制条 / lane 名列 / 滚动容器 / 网格），文字全部在
 * DRAW_MAIN 里 lv_draw_label 直画，不建 label；步数据与文本缓冲在 PSRAM 静态区。
 *
 * 脏检查：update 每拍把整轨步读进 s_steps 并与上一拍逐字节比较。控制条与网格各有自己的键，变了才
 * 失效各自的对象；只有播放头移动时只失效新旧两列。步数据不可读（COMPANION 初载中 / 快照不可用）
 * 时网格画提示行、格不画。
 */
#include "page_seq.h"

#include <esp_attr.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "sloop_ui.h"
#include "theme.h"
#include "view.h"

/* ---- 布局宏（绘制与 Task 3 的命中判定共用这一组；页面区相对坐标） ---- */
#define SEQ_W UI_W
#define SEQ_H (UI_H - UI_TAB_BAR_H)

/* 控制条 */
#define SEQ_BAR_H 68
#define SEQ_BAR_PAD 16
#define SEQ_BAR_BTN_Y 18
#define SEQ_BAR_BTN_H 32
#define SEQ_BAR_RADIUS 8
#define SEQ_BAR_GAP 8
#define SEQ_TRACK_SW 10 /* 轨色块宽 */
#define SEQ_TRACK_X (SEQ_BAR_PAD + SEQ_TRACK_SW + 8)
#define SEQ_TRACK_W 48
#define SEQ_VOICE_X (SEQ_TRACK_X + SEQ_TRACK_W)
#define SEQ_VOICE_W 280
#define SEQ_BTN_X0 368
#define SEQ_STATUS_X 900
#define SEQ_STATUS_W (SEQ_W - SEQ_BAR_PAD - SEQ_STATUS_X)

/* 网格视口：lane 名列 + 滚动容器 */
#define SEQ_LANE_W 64
#define SEQ_VIEW_Y SEQ_BAR_H
#define SEQ_VIEW_H (SEQ_H - SEQ_VIEW_Y)
#define SEQ_VIEW_X SEQ_LANE_W
#define SEQ_VIEW_W (SEQ_W - SEQ_LANE_W)

/* 网格内容（滚动容器内；网格对象宽 = max(列数×格宽, 视口宽)） */
#define SEQ_HDR_H 26
#define SEQ_FIT_STEPS 16 /* Fit：一屏 16 步 */
#define SEQ_CW_MIN 4
#define SEQ_CW_MAX 64
#define SEQ_CW_FIT ((SEQ_W - SEQ_LANE_W) / SEQ_FIT_STEPS)
#define SEQ_ROWS SLOOP_UI_LANES
#define SEQ_ROW_H ((SEQ_VIEW_H - SEQ_HDR_H) / SEQ_ROWS)
#define SEQ_CELL_INSET 1
#define SEQ_CELL_RADIUS 4
#define SEQ_CELL_PAD 4 /* ratchet 线与格上下缘的距离 */
#define SEQ_PLACEHOLDER_Y 48 /* 占位文字与音符带的距离 */

#define SEQ_FONT_BAR (&lv_font_montserrat_16)
#define SEQ_FONT_GRID (&lv_font_montserrat_14)
#define SEQ_FONT_PLACEHOLDER (&lv_font_montserrat_28)
#define SEQ_TEXT_LEN 48

/* Now/Late（Sloop Go 的 Live/Store）：页内局部态。Task 2 只有 Now；切换与草稿仓在 Task 4。 */
typedef enum { SEQ_NOW = 0, SEQ_LATE = 1 } seq_store_t;

enum {
    SEQ_BTN_LIVE = 0,
    SEQ_BTN_SEND,
    SEQ_BTN_CLEAR,
    SEQ_BTN_FIT,
    SEQ_BTN_TR_DOWN,
    SEQ_BTN_TR_UP,
    SEQ_BTN_COUNT,
};
static const char *const k_btn_text[SEQ_BTN_COUNT] = {"LIVE", "SEND", "CLEAR", "FIT", "-12", "+12"};
static const int32_t k_btn_w[SEQ_BTN_COUNT] = {88, 80, 96, 72, 64, 64};

static EXT_RAM_BSS_ATTR lv_obj_t *s_bar;
static EXT_RAM_BSS_ATTR lv_obj_t *s_names;
static EXT_RAM_BSS_ATTR lv_obj_t *s_scroll;
static EXT_RAM_BSS_ATTR lv_obj_t *s_grid;
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps[SLOOP_UI_NSTEP];
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps_prev[SLOOP_UI_NSTEP];
static EXT_RAM_BSS_ATTR seq_store_t s_store;
/* 最近一拍渲染用的键（draw 只读它）；playhead = 播放头列，0xFF = 无 */
typedef struct {
    uint8_t track, len, queue, playhead;
    bool valid, playing, late, drum;
} seq_key_t;
static EXT_RAM_BSS_ATTR seq_key_t s_key;
static EXT_RAM_BSS_ATTR bool s_key_valid;
static EXT_RAM_BSS_ATTR uint8_t s_cols_shown; /* 网格对象当前的列数 */
static EXT_RAM_BSS_ATTR char s_track_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_voice_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_status_shown[SEQ_TEXT_LEN];

static inline int32_t seq_fit_cw(void)
{
    return SEQ_CW_FIT > SEQ_CW_MAX ? SEQ_CW_MAX : (SEQ_CW_FIT < SEQ_CW_MIN ? SEQ_CW_MIN : SEQ_CW_FIT);
}

/* 控制条按钮左缘 x：SEND 只在 Store 下占位，其后的按钮跟着左移 */
static int32_t bar_btn_x(int btn)
{
    int32_t x = SEQ_BTN_X0;
    for (int i = 0; i < btn; i++) {
        if (i == SEQ_BTN_SEND && s_store != SEQ_LATE) continue;
        x += k_btn_w[i] + SEQ_BAR_GAP;
    }
    return x;
}

static void draw_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                      int32_t radius)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_color = lv_color_hex(color);
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = radius;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
}

/* 文案指向本文件的静态缓冲或字符串字面量（text_local = 0） */
static void draw_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                      int32_t h, uint32_t color, lv_text_align_t align, const char *text)
{
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.font = font;
    dsc.color = lv_color_hex(color);
    dsc.align = align;
    dsc.text = text;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_label(layer, &dsc, &a);
}

static void bar_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t y = a.y1 + SEQ_BAR_BTN_Y;

    /* 轨色块 + 轨名 + 引擎·预置 / kit 名 */
    draw_rect(layer, a.x1 + SEQ_BAR_PAD, y, SEQ_TRACK_SW, SEQ_BAR_BTN_H,
              ui_track_color(s_key.track), 3);
    draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_TRACK_X, y, SEQ_TRACK_W, SEQ_BAR_BTN_H,
              ui_track_color(s_key.track), LV_TEXT_ALIGN_LEFT, s_track_shown);
    draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_VOICE_X, y, SEQ_VOICE_W, SEQ_BAR_BTN_H, UI_TEXT,
              LV_TEXT_ALIGN_LEFT, s_voice_shown);

    /* 按钮：LIVE = 强调色底 + 背景色字（页签/模式按钮同一约定）；-12/+12 禁用态 = 页面底 + 次级字 */
    for (int btn = 0; btn < SEQ_BTN_COUNT; btn++) {
        if (btn == SEQ_BTN_SEND && s_store != SEQ_LATE) continue;
        const bool selected = btn == SEQ_BTN_LIVE;
        const bool enabled = btn != SEQ_BTN_TR_DOWN && btn != SEQ_BTN_TR_UP;
        const int32_t x = a.x1 + bar_btn_x(btn);
        draw_rect(layer, x, y, k_btn_w[btn], SEQ_BAR_BTN_H,
                  selected ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_BG, SEQ_BAR_RADIUS);
        draw_text(layer, SEQ_FONT_BAR, x, y, k_btn_w[btn], SEQ_BAR_BTN_H,
                  selected ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER,
                  k_btn_text[btn]);
    }
    draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_STATUS_X, y, SEQ_STATUS_W, SEQ_BAR_BTN_H, UI_TEXT_DIM,
              LV_TEXT_ALIGN_RIGHT, s_status_shown);
    draw_rect(layer, a.x1, a.y1 + SEQ_BAR_H - 1, SEQ_W, 1, UI_PANEL_HI, 0);
}

static void names_draw(lv_event_t *e)
{
    if (!s_key.drum) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    for (uint32_t lane = 0; lane < SEQ_ROWS; lane++) {
        const int32_t y = a.y1 + SEQ_HDR_H + (int32_t)lane * SEQ_ROW_H;
        draw_text(layer, SEQ_FONT_GRID, a.x1 + 6, y, SEQ_LANE_W - 8, SEQ_ROW_H, UI_TEXT_DIM,
                  LV_TEXT_ALIGN_LEFT, page_step_lane_name((uint8_t)lane));
    }
}

/* 表头 / 空格的「每 4 步一组」交替底色 */
static uint32_t group_bg(int32_t col)
{
    return (col / 4) % 2 == 0 ? UI_PANEL : UI_PANEL_HI;
}

/* 力度 → 不透明度（Sloop Go：NORM 0.85 / GHOST 0.40 / SOFT 0.65 / HARD 1.0，轨色 alpha） */
static lv_opa_t lvl_opa(uint8_t lvl)
{
    static const lv_opa_t k_opa[4] = {LV_OPA_80, LV_OPA_40, LV_OPA_60, LV_OPA_COVER};
    return k_opa[lvl & 3u];
}

/* 一个格：off = 组交替底；on = 轨色按力度透明，ratchet x2..x4 画 rat 条背景色竖线 */
static void draw_cell(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, int32_t col,
                      bool on, uint8_t lvl, uint8_t rat, uint32_t color)
{
    x += SEQ_CELL_INSET;
    y += SEQ_CELL_INSET;
    w -= 2 * SEQ_CELL_INSET;
    h -= 2 * SEQ_CELL_INSET;
    if (!on) {
        draw_rect(layer, x, y, w, h, group_bg(col), SEQ_CELL_RADIUS);
        return;
    }
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_color = lv_color_hex(color);
    dsc.bg_opa = lvl_opa(lvl);
    dsc.radius = SEQ_CELL_RADIUS;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
    for (uint32_t k = 1; k <= (rat & 3u); k++) {
        draw_rect(layer, x + (int32_t)k * w / ((rat & 3u) + 1u), y + SEQ_CELL_PAD, 2,
                  h - 2 * SEQ_CELL_PAD, UI_BG, 0);
    }
}

/* 合成步带的最强力度：HARD 优先，其次任一 NORM（只决定轨色透明度） */
static uint8_t synth_lvl(const sloop_ui_step_t *s)
{
    uint8_t lvl = 0;
    bool norm = false;
    for (uint32_t k = 0; k < s->synth.n && k < 4u; k++) {
        const uint8_t l = (uint8_t)((s->synth.lvl >> (2u * k)) & 3u);
        if (l == 3u) return 3u;
        if (l == 0u) norm = true;
    }
    return norm ? 0u : lvl;
}

static void grid_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a, v;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    lv_obj_get_coords(s_scroll, &v);
    const int32_t cw = seq_fit_cw();
    const int32_t rh = SEQ_ROW_H;
    const int32_t cols = s_cols_shown;
    /* 只画视口内的列（对象宽可达 64×64px） */
    int32_t c0 = (v.x1 - a.x1) / cw;
    int32_t c1 = (v.x2 - a.x1) / cw;
    if (c0 < 0) c0 = 0;
    if (c1 > cols - 1) c1 = cols - 1;
    const int32_t ph = s_key.playhead; /* 0xFF = 无播放头 */

    for (int32_t c = c0; c <= c1; c++) {
        const int32_t x = a.x1 + c * cw;
        const bool on = c == ph;
        char num[12];
        snprintf(num, sizeof(num), "%u", (unsigned)(c + 1));
        draw_rect(layer, x, a.y1, cw, SEQ_HDR_H, on ? UI_ACCENT : group_bg(c), 0);
        draw_text(layer, SEQ_FONT_GRID, x, a.y1, cw, SEQ_HDR_H,
                  on ? UI_BG : c % 4 == 0 ? UI_ACCENT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, num);
    }

    if (!s_key.valid) {
        draw_text(layer, SEQ_FONT_BAR, a.x1 + 8, a.y1 + SEQ_HDR_H, v.x2 - v.x1 - 16, rh, UI_ERROR,
                  LV_TEXT_ALIGN_LEFT, sloop_ui_view_stale() ? "FM-1 NOT CONNECTED" : "LOADING");
        return;
    }

    const uint32_t rows = s_key.drum ? SEQ_ROWS : 1u;
    const uint32_t color = ui_track_color(s_key.track);
    for (uint32_t r = 0; r < rows; r++) {
        const int32_t y = a.y1 + SEQ_HDR_H + (int32_t)r * rh;
        for (int32_t c = c0; c <= c1; c++) {
            const sloop_ui_step_t *s = &s_steps[c];
            const int32_t x = a.x1 + c * cw;
            bool hit;
            uint8_t lvl, rat = 0;
            if (s_key.drum) {
                hit = ((s->drum.on >> r) & 1u) != 0;
                lvl = (uint8_t)((s->drum.lvl[r / 4u] >> (2u * (r % 4u))) & 3u);
                rat = (uint8_t)((s->drum.rat[r / 4u] >> (2u * (r % 4u))) & 3u);
            } else {
                /* 有音 = n>0 且 time==NOTE（state_step_is_on） */
                hit = state_step_is_on(s->synth.n, s->synth.time);
                lvl = synth_lvl(s);
            }
            draw_cell(layer, x, y, cw, rh, c, hit, lvl, rat, color);
            if (!s_key.drum && hit) {
                char count[4];
                snprintf(count, sizeof(count), "%u", (unsigned)s->synth.n);
                draw_text(layer, SEQ_FONT_GRID, x + 4, y, cw - 8, rh, UI_BG, LV_TEXT_ALIGN_RIGHT,
                          count);
            }
        }
    }

    if (!s_key.drum) {
        draw_text(layer, SEQ_FONT_PLACEHOLDER, a.x1 + 24, a.y1 + SEQ_HDR_H + rh + SEQ_PLACEHOLDER_Y,
                  SEQ_VIEW_W - 48, 40, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "PIANO ROLL IN 5D-1B");
    }

    /* 播放头：表头下整列强调色 20%（压在格上，Sloop Go 同） */
    if (ph >= c0 && ph <= c1) {
        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.base.layer = layer;
        dsc.bg_color = lv_color_hex(UI_ACCENT);
        dsc.bg_opa = LV_OPA_20;
        lv_area_t pa = {.x1 = a.x1 + ph * cw, .y1 = a.y1 + SEQ_HDR_H,
                        .x2 = a.x1 + (ph + 1) * cw - 1, .y2 = a.y2};
        lv_draw_rect(layer, &dsc, &pa);
    }
}

lv_obj_t *page_seq_build(lv_obj_t *parent)
{
    s_store = SEQ_NOW;
    s_key = (seq_key_t){.playhead = 0xFF};
    s_key_valid = false;
    s_cols_shown = SEQ_FIT_STEPS;
    memset(s_steps_prev, 0, sizeof(s_steps_prev));

    s_bar = lv_obj_create(parent);
    UI_BUILD_CHECK(s_bar);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_scrollable(s_bar, false);
    lv_obj_set_pos(s_bar, 0, 0);
    lv_obj_set_size(s_bar, SEQ_W, SEQ_BAR_H);
    lv_obj_add_event_cb(s_bar, bar_draw, LV_EVENT_DRAW_MAIN, NULL);

    s_names = lv_obj_create(parent);
    UI_BUILD_CHECK(s_names);
    lv_obj_remove_style_all(s_names);
    lv_obj_set_scrollable(s_names, false);
    lv_obj_set_pos(s_names, 0, SEQ_VIEW_Y);
    lv_obj_set_size(s_names, SEQ_LANE_W, SEQ_VIEW_H);
    lv_obj_add_event_cb(s_names, names_draw, LV_EVENT_DRAW_MAIN, NULL);

    /* 横滚容器：只横向、无滚动条、无弹性/惯性/链式滚动（截屏确定；手势在 Task 3） */
    s_scroll = lv_obj_create(parent);
    UI_BUILD_CHECK(s_scroll);
    lv_obj_remove_style_all(s_scroll);
    lv_obj_set_pos(s_scroll, SEQ_VIEW_X, SEQ_VIEW_Y);
    lv_obj_set_size(s_scroll, SEQ_VIEW_W, SEQ_VIEW_H);
    lv_obj_set_scroll_dir(s_scroll, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(s_scroll, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_elastic(s_scroll, false);
    lv_obj_set_scroll_momentum(s_scroll, false);
    lv_obj_set_scroll_chain(s_scroll, false);
    lv_obj_set_clickable(s_scroll, false);

    /* 网格对象是滚动容器的可点子对象：按下它，拖动才由容器滚（Task 3 的格手势也挂在它上面） */
    s_grid = lv_obj_create(s_scroll);
    UI_BUILD_CHECK(s_grid);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_scrollable(s_grid, false);
    lv_obj_set_pos(s_grid, 0, 0);
    lv_obj_set_size(s_grid, SEQ_FIT_STEPS * seq_fit_cw(), SEQ_VIEW_H);
    lv_obj_set_clickable(s_grid, true);
    lv_obj_add_event_cb(s_grid, grid_draw, LV_EVENT_DRAW_MAIN, NULL);
    return parent;
}

void page_seq_update(const app_state_t *st)
{
    if (s_grid == NULL) return;
    const uint8_t track = sloop_ui_selected_track();
    const uint8_t len = sloop_ui_seq_len(track);
    const bool drum = track == APP_STATE_TRACKS - 1u;
    seq_key_t key = {
        .track = track < APP_STATE_TRACKS ? track : 0u,
        .len = len,
        .queue = st->link.queue_len > 255u ? 255u : (uint8_t)st->link.queue_len,
        .valid = sloop_ui_steps_valid(track) && len != 0u,
        .playing = st->core.playing,
        .late = s_store == SEQ_LATE,
        .drum = drum,
        .playhead = 0xFF,
    };
    if (key.playing && len != 0u) {
        const uint8_t pos = st->core.step_pos[key.track];
        key.playhead = pos < SLOOP_UI_NSTEP ? (uint8_t)(pos % len) : 0xFF;
    }

    /* 整轨步数据：读进 s_steps 并与上一拍比较（任一步变了就整格重画） */
    bool steps_changed = false;
    for (uint32_t i = 0; i < SLOOP_UI_NSTEP; i++) {
        sloop_ui_step_t s = {0};
        if (i < len && key.valid) (void)sloop_ui_step(track, (uint8_t)i, &s);
        if (memcmp(&s, &s_steps_prev[i], sizeof(s)) != 0) steps_changed = true;
        s_steps[i] = s;
    }

    /* 控制条文案（每拍重排，与已画文本比较；名字/计数变了才失效控制条） */
    char track_text[SEQ_TEXT_LEN], voice_text[SEQ_TEXT_LEN], status_text[SEQ_TEXT_LEN];
    if (drum) {
        snprintf(track_text, sizeof(track_text), "DRM");
        snprintf(voice_text, sizeof(voice_text), "%s", st->sound.kit_name);
    } else {
        snprintf(track_text, sizeof(track_text), "T%u", (unsigned)key.track + 1u);
        snprintf(voice_text, sizeof(voice_text), "%s %s", st->sound.engine_name,
                 st->sound.preset_name);
    }
    snprintf(status_text, sizeof(status_text), "LEN %u | drafts 0 | queue %u", (unsigned)key.len,
             (unsigned)key.queue);
    const bool first = !s_key_valid;
    const bool bar_changed = first || s_key.track != key.track || s_key.drum != key.drum ||
                             s_key.late != key.late ||
                             strcmp(track_text, s_track_shown) != 0 ||
                             strcmp(voice_text, s_voice_shown) != 0 ||
                             strcmp(status_text, s_status_shown) != 0;
    const bool names_changed = first || s_key.drum != key.drum;
    const bool grid_changed = first || steps_changed || s_key.track != key.track ||
                              s_key.drum != key.drum || s_key.len != key.len ||
                              s_key.valid != key.valid || s_key.playing != key.playing;
    const uint8_t old_ph = s_key.playhead;

    const uint8_t cols = len != 0u ? len : SEQ_FIT_STEPS;
    if (cols != s_cols_shown) {
        s_cols_shown = cols;
        const int32_t w = (int32_t)cols * seq_fit_cw();
        lv_obj_set_width(s_grid, w > SEQ_VIEW_W ? w : SEQ_VIEW_W);
    }

    if (bar_changed) {
        snprintf(s_track_shown, sizeof(s_track_shown), "%s", track_text);
        snprintf(s_voice_shown, sizeof(s_voice_shown), "%s", voice_text);
        snprintf(s_status_shown, sizeof(s_status_shown), "%s", status_text);
    }
    memcpy(s_steps_prev, s_steps, sizeof(s_steps_prev));
    s_key = key;
    s_key_valid = true;

    if (bar_changed) lv_obj_invalidate(s_bar);
    if (names_changed) lv_obj_invalidate(s_names);
    if (grid_changed) {
        lv_obj_invalidate(s_grid);
    } else if (old_ph != key.playhead) {
        /* 只有播放头移动：失效新旧两列 */
        lv_area_t a;
        lv_obj_get_coords(s_grid, &a);
        const int32_t cw = seq_fit_cw();
        const uint8_t cols_px[2] = {old_ph, key.playhead};
        for (int i = 0; i < 2; i++) {
            const uint8_t col = cols_px[i];
            if (col >= s_cols_shown) continue;
            lv_area_t ca = {.x1 = a.x1 + (int32_t)col * cw, .y1 = a.y1,
                            .x2 = a.x1 + (int32_t)(col + 1u) * cw - 1, .y2 = a.y2};
            lv_obj_invalidate_area(s_grid, &ca);
        }
    }
}

void page_seq_forget(void)
{
    s_bar = NULL;
    s_names = NULL;
    s_scroll = NULL;
    s_grid = NULL;
    s_key_valid = false;
}

bool page_seq_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    (void)x;
    (void)y;
    (void)out;
    return false;
}
