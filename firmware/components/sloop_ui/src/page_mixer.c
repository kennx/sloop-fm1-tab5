/*
 * Mixer 页（5B-2；规格 docs/superpowers/specs/2026-11-29-phase5b2-mixer-design.md §3）。
 *
 * 四条竖向通道条，一屏看齐四轨的电平、Mute/Solo 与编辑入口。页 id 沿用
 * APP_PAGE_TRACKS（1），页名 `mixer`（`tracks` 别名已删）。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 * - 通道条 k：x = 24 + k*312，宽 296，y = 40..640；
 * - 标题行 y=40..76（20pt）：`1 DRUM` / `2 ANALOG` 等（合成轨取引擎名，鼓轨 = DRUM），
 *   选中轨用轨色 ui_track_color(k)，其余 UI_TEXT；
 * - 电平读数 y=80..104（16pt，居中）：0..127；
 * - 推子 y=112..520：轨道 24×300（水平居中、竖直居中于本带），滑块 88×24；轨道底
 *   UI_PANEL_HI、已选高度 UI_ACCENT、滑块 UI_TEXT。整条带线性映射 0..127（顶部 127、
 *   底部 0），滑块在轨道内随值移动（带缘的 ±54px 只钳位，视觉上滑块不出轨道）；
 * - 三按钮 y=536..580（高 44、宽 88、间距 16）：MUTE / SOLO / EDIT——**各为单个 label
 *   对象**（底色用叠加样式画在 label 上），不建 object+label 两层：24 个对象 ≈7,250B
 *   （Task 0 实测 20 对象的 TRACKS = 6,040B），拆成 32 个对象只剩 5.6% 余量。
 *   MUTE 开 ⇒ 文案 MUTED + UI_ERROR 底；SOLO 开 ⇒ UI_ACCENT 底；EDIT 选中轨 ⇒ 文案
 *   EDITING（不可点在 Task 2 接）。
 *
 * 样式：静态共享 lv_style_t（同 page_tools.c 纪律）；styles_init 只初始化一次，之后的
 * 调用只按当前主题重设颜色——组作用域生命周期会反复销毁/重建本页，重跑 lv_style_init
 * 会丢掉已分配的 props 数组（漏 LVGL 池）。
 * 脏检查：每轨缓存 (sel,engine,level,mute,solo) 五字节，memcmp 不等才重设文本/样式/失效
 * 推子（每 30ms 无条件重设会让 LVGL 持续失效重绘）。
 *
 * 本任务只做静态页：page_mixer_tap() 恒 miss（交互在 5B-2 Task 2）。
 */
#include "page_mixer.h"

#include <esp_attr.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "sloop_core.h"
#include "sloop_state.h"
#include "theme.h"

/* 布局宏：建控件、自绘与（Task 2）TAP 命中同源 */
#define MIXER_STRIP_X0   24
#define MIXER_STRIP_W    296
#define MIXER_STRIP_PITCH 312
#define MIXER_TITLE_Y    40
#define MIXER_TITLE_H    36
#define MIXER_LEVEL_Y    80
#define MIXER_LEVEL_H    24
#define MIXER_FADER_Y    112
#define MIXER_FADER_H    408
#define MIXER_TRACK_W    24
#define MIXER_TRACK_H    300
#define MIXER_KNOB_W     88
#define MIXER_KNOB_H     24
#define MIXER_BTN_Y      536
#define MIXER_BTN_W      88
#define MIXER_BTN_H      44
#define MIXER_BTN_GAP    16
#define MIXER_BTN_PITCH  (MIXER_BTN_W + MIXER_BTN_GAP)

#define MIXER_LEVEL_MAX 127
/* 推子带内轨道的竖直偏移（300 高居中于 408 高的带） */
#define MIXER_TRACK_DY ((MIXER_FADER_H - MIXER_TRACK_H) / 2)

typedef struct {
    uint8_t sel;
    uint8_t engine;
    uint8_t level;
    uint8_t mute;
    uint8_t solo;
} strip_view_t;

static EXT_RAM_BSS_ATTR lv_obj_t *s_titles[APP_STATE_TRACKS];
static EXT_RAM_BSS_ATTR lv_obj_t *s_levels[APP_STATE_TRACKS];
static EXT_RAM_BSS_ATTR lv_obj_t *s_faders[APP_STATE_TRACKS];
static EXT_RAM_BSS_ATTR lv_obj_t *s_mute[APP_STATE_TRACKS];
static EXT_RAM_BSS_ATTR lv_obj_t *s_solo[APP_STATE_TRACKS];
static EXT_RAM_BSS_ATTR lv_obj_t *s_edit[APP_STATE_TRACKS];
static EXT_RAM_BSS_ATTR uint8_t s_level[APP_STATE_TRACKS]; /* 推子自绘读的当前值 */
static EXT_RAM_BSS_ATTR strip_view_t s_cache[APP_STATE_TRACKS];
static EXT_RAM_BSS_ATTR bool s_valid;

static lv_style_t s_st_title;
static lv_style_t s_st_level;
static lv_style_t s_st_btn;
static lv_style_t s_st_btn_err;
static lv_style_t s_st_btn_acc;

static const char *const k_btn_text[3] = {"MUTE", "SOLO", "EDIT"};

static void styles_init(void)
{
    /* 只初始化一次：组作用域下页面会反复销毁/重建，lv_style_init 是 memzero——
     * 重跑会丢掉静态样式已分配的 props 数组（每次跨组往返漏约 300B LVGL 池）。 */
    static bool done;
    if (done) {
        lv_style_set_text_color(&s_st_title, lv_color_hex(UI_TEXT));
        lv_style_set_text_color(&s_st_level, lv_color_hex(UI_TEXT));
        lv_style_set_bg_color(&s_st_btn, lv_color_hex(UI_PANEL_HI));
        lv_style_set_text_color(&s_st_btn, lv_color_hex(UI_TEXT));
        lv_style_set_bg_color(&s_st_btn_err, lv_color_hex(UI_ERROR));
        lv_style_set_bg_color(&s_st_btn_acc, lv_color_hex(UI_ACCENT));
        lv_style_set_text_color(&s_st_btn_acc, lv_color_hex(UI_BG));
        return;
    }
    done = true;

    lv_style_init(&s_st_title);
    lv_style_set_text_font(&s_st_title, &lv_font_montserrat_20);
    lv_style_set_text_color(&s_st_title, lv_color_hex(UI_TEXT));
    lv_style_set_pad_left(&s_st_title, 8);
    lv_style_set_pad_top(&s_st_title, 6);

    lv_style_init(&s_st_level);
    lv_style_set_text_font(&s_st_level, &lv_font_montserrat_16);
    lv_style_set_text_color(&s_st_level, lv_color_hex(UI_TEXT));
    lv_style_set_text_align(&s_st_level, LV_TEXT_ALIGN_CENTER);
    lv_style_set_pad_top(&s_st_level, 3);

    /* 按钮：单 object label + 底样式（88×44，14pt 居中；"EDITING" 7 字符放得下） */
    lv_style_init(&s_st_btn);
    lv_style_set_radius(&s_st_btn, 8);
    lv_style_set_bg_opa(&s_st_btn, LV_OPA_COVER);
    lv_style_set_bg_color(&s_st_btn, lv_color_hex(UI_PANEL_HI));
    lv_style_set_text_font(&s_st_btn, &lv_font_montserrat_14);
    lv_style_set_text_color(&s_st_btn, lv_color_hex(UI_TEXT));
    lv_style_set_text_align(&s_st_btn, LV_TEXT_ALIGN_CENTER);
    lv_style_set_pad_top(&s_st_btn, 12);

    lv_style_init(&s_st_btn_err);
    lv_style_set_bg_color(&s_st_btn_err, lv_color_hex(UI_ERROR));

    lv_style_init(&s_st_btn_acc);
    lv_style_set_bg_color(&s_st_btn_acc, lv_color_hex(UI_ACCENT));
    lv_style_set_text_color(&s_st_btn_acc, lv_color_hex(UI_BG));
}

static void fader_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    const uint8_t k = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);

    const int32_t cx = a.x1 + MIXER_STRIP_W / 2;
    const int32_t track_x1 = cx - MIXER_TRACK_W / 2;
    const int32_t track_x2 = track_x1 + MIXER_TRACK_W - 1;
    const int32_t track_y1 = a.y1 + MIXER_TRACK_DY;
    const int32_t track_y2 = track_y1 + MIXER_TRACK_H - 1;
    const uint8_t level = s_level[k] > MIXER_LEVEL_MAX ? MIXER_LEVEL_MAX : s_level[k];
    /* 滑块中心在轨道内移动：值 127 ⇒ 轨道顶，0 ⇒ 轨道底 */
    const int32_t travel = MIXER_TRACK_H - MIXER_KNOB_H;
    const int32_t knob_y1 = track_y2 + 1 - MIXER_KNOB_H - (level * travel) / MIXER_LEVEL_MAX;
    const int32_t knob_x1 = cx - MIXER_KNOB_W / 2;

    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.base.layer = layer;
    rect.radius = 6;
    rect.bg_opa = LV_OPA_COVER;

    /* 轨道底 */
    lv_area_t track = {.x1 = track_x1, .y1 = track_y1, .x2 = track_x2, .y2 = track_y2};
    rect.bg_color = lv_color_hex(UI_PANEL_HI);
    lv_draw_rect(layer, &rect, &track);

    /* 已选高度：从滑块中心到轨道底（电平 0 不画） */
    int32_t fill_y1 = knob_y1 + MIXER_KNOB_H / 2;
    if (level > 0 && fill_y1 <= track_y2) {
        lv_area_t fill = {.x1 = track_x1, .y1 = fill_y1, .x2 = track_x2, .y2 = track_y2};
        rect.bg_color = lv_color_hex(UI_ACCENT);
        lv_draw_rect(layer, &rect, &fill);
    }

    /* 滑块 */
    lv_area_t knob = {.x1 = knob_x1, .y1 = knob_y1,
                      .x2 = knob_x1 + MIXER_KNOB_W - 1, .y2 = knob_y1 + MIXER_KNOB_H - 1};
    rect.bg_color = lv_color_hex(UI_TEXT);
    lv_draw_rect(layer, &rect, &knob);
}

static lv_obj_t *make_plain(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (obj != NULL) {
        lv_obj_remove_style_all(obj);
        lv_obj_set_scrollable(obj, false);
    }
    return obj;
}

static void strip_title_text(uint8_t k, const strip_view_t *cv, char *buf, size_t n)
{
    if (k == APP_STATE_TRACKS - 1u) {
        snprintf(buf, n, "%u DRUM", (unsigned)(k + 1u));
        return;
    }
    char name[SLOOP_ENGINE_NAME];
    if (!sloop_core_engine_name(cv->engine, name, sizeof(name)) || name[0] == '\0') {
        snprintf(buf, n, "%u TRACK", (unsigned)(k + 1u));
    } else {
        snprintf(buf, n, "%u %s", (unsigned)(k + 1u), name);
    }
}

static void strip_apply(uint8_t k, const strip_view_t *cv, const strip_view_t *prev)
{
    char buf[24];
    strip_title_text(k, cv, buf, sizeof(buf));
    lv_label_set_text(s_titles[k], buf);

    if (prev == NULL || cv->sel != prev->sel) {
        lv_obj_set_style_text_color(s_titles[k],
                                    lv_color_hex(cv->sel ? ui_track_color(k) : UI_TEXT), 0);
    }

    snprintf(buf, sizeof(buf), "%u", (unsigned)cv->level);
    lv_label_set_text(s_levels[k], buf);

    if (prev == NULL || cv->level != prev->level) {
        s_level[k] = cv->level;
        lv_obj_invalidate(s_faders[k]);
    }

    bool muted = cv->mute != 0;
    lv_label_set_text(s_mute[k], muted ? "MUTED" : "MUTE");
    if (prev == NULL || (prev->mute != 0) != muted) {
        if (muted) lv_obj_add_style(s_mute[k], &s_st_btn_err, 0);
        else lv_obj_remove_style(s_mute[k], &s_st_btn_err, 0);
    }

    bool solo = cv->solo != 0;
    lv_label_set_text(s_solo[k], "SOLO");
    if (prev == NULL || (prev->solo != 0) != solo) {
        if (solo) lv_obj_add_style(s_solo[k], &s_st_btn_acc, 0);
        else lv_obj_remove_style(s_solo[k], &s_st_btn_acc, 0);
    }

    bool sel = cv->sel != 0;
    lv_label_set_text(s_edit[k], sel ? "EDITING" : "EDIT");
}

lv_obj_t *page_mixer_build(lv_obj_t *parent)
{
    styles_init();
    /* 懒建重试时控件是全新的：复位脏检查缓存与推子值 */
    memset(s_cache, 0, sizeof(s_cache));
    memset(s_level, 0, sizeof(s_level));
    s_valid = false;

    for (uint8_t k = 0; k < APP_STATE_TRACKS; k++) {
        const int32_t x0 = MIXER_STRIP_X0 + k * MIXER_STRIP_PITCH;

        s_titles[k] = lv_label_create(parent);
        UI_BUILD_CHECK(s_titles[k]);
        lv_obj_add_style(s_titles[k], &s_st_title, 0);
        lv_obj_set_pos(s_titles[k], x0, MIXER_TITLE_Y);
        lv_obj_set_size(s_titles[k], MIXER_STRIP_W, MIXER_TITLE_H);
        lv_label_set_text(s_titles[k], "");

        s_levels[k] = lv_label_create(parent);
        UI_BUILD_CHECK(s_levels[k]);
        lv_obj_add_style(s_levels[k], &s_st_level, 0);
        lv_obj_set_pos(s_levels[k], x0, MIXER_LEVEL_Y);
        lv_obj_set_size(s_levels[k], MIXER_STRIP_W, MIXER_LEVEL_H);
        lv_label_set_text(s_levels[k], "0");

        s_faders[k] = make_plain(parent);
        UI_BUILD_CHECK(s_faders[k]);
        lv_obj_set_pos(s_faders[k], x0, MIXER_FADER_Y);
        lv_obj_set_size(s_faders[k], MIXER_STRIP_W, MIXER_FADER_H);
        lv_obj_add_event_cb(s_faders[k], fader_draw, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)k);

        lv_obj_t **buttons[3] = {&s_mute[k], &s_solo[k], &s_edit[k]};
        for (uint8_t b = 0; b < 3; b++) {
            lv_obj_t *btn = lv_label_create(parent);
            UI_BUILD_CHECK(btn);
            *buttons[b] = btn;
            lv_obj_add_style(btn, &s_st_btn, 0);
            lv_obj_set_pos(btn, x0 + b * MIXER_BTN_PITCH, MIXER_BTN_Y);
            lv_obj_set_size(btn, MIXER_BTN_W, MIXER_BTN_H);
            lv_label_set_text(btn, k_btn_text[b]);
        }
    }
    return parent;
}

void page_mixer_update(const app_state_t *st)
{
    const uint8_t sel = st->core.selected_track < APP_STATE_TRACKS ? st->core.selected_track : 0;
    for (uint8_t k = 0; k < APP_STATE_TRACKS; k++) {
        const strip_view_t cv = {
            .sel = (uint8_t)(k == sel),
            .engine = st->core.trk[k].engine,
            .level = st->core.trk[k].level,
            .mute = st->core.trk[k].mute,
            .solo = st->core.trk[k].solo,
        };
        if (s_valid && memcmp(&cv, &s_cache[k], sizeof(cv)) == 0) continue;
        strip_apply(k, &cv, s_valid ? &s_cache[k] : NULL);
        s_cache[k] = cv;
    }
    s_valid = true;
}

void page_mixer_forget(void)
{
    memset(s_titles, 0, sizeof(s_titles));
    memset(s_levels, 0, sizeof(s_levels));
    memset(s_faders, 0, sizeof(s_faders));
    memset(s_mute, 0, sizeof(s_mute));
    memset(s_solo, 0, sizeof(s_solo));
    memset(s_edit, 0, sizeof(s_edit));
    memset(s_cache, 0, sizeof(s_cache));
    s_valid = false;
}

bool page_mixer_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    (void)x;
    (void)y;
    (void)out;
    return false;
}
