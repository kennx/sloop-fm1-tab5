/*
 * Mixer 页（5B-2；规格 docs/superpowers/specs/2026-11-29-phase5b2-mixer-design.md §3/§4）。
 *
 * 四条竖向通道条，一屏看齐四轨的电平、Mute/Solo 与编辑入口。页 id 沿用
 * APP_PAGE_TRACKS（1），页名 `mixer`（`tracks` 别名已删）。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 * - 通道条 k：x = 24 + k*312（宽 296，间距 16），y = 40..640；
 * - 标题行 y=40..76（20pt）：`1 DRUM` / `2 ANALOG` 等（合成轨取引擎名，鼓轨 = DRUM），
 *   选中轨用轨色 ui_track_color(k)，其余 UI_TEXT；
 * - 电平读数 y=80..104（16pt，居中）：0..127（**鼓轨 = 全局 `L_G_DRLVL`**，见下）；
 * - 推子带 y=112..520：轨道 24×300（水平居中、竖直居中于本带）⇒ **可见轨道** y=166..466，
 *   滑块 88×24；轨道底 UI_PANEL_HI、已选高度 UI_ACCENT、滑块 UI_TEXT；
 * - 三按钮 y=536..580（高 44、宽 88、间距 16）：MUTE / SOLO / EDIT——**各为单个 label
 *   对象**（底色用叠加样式画在 label 上），不建 object+label 两层：24 个对象 ≈7,250B
 *   （Task 0 实测 20 对象的 TRACKS = 6,040B），拆成 32 个对象只剩 5.6% 余量。
 *   MUTE 开 ⇒ 文案 MUTED + UI_ERROR 底 + UI_BG 文字（与强调色同一对比约定）；SOLO 开 ⇒
 *   UI_ACCENT 底 + UI_BG 文字；EDIT 选中轨 ⇒ 文案 EDITING。
 *
 * 推子映射（Task 1 评审裁决；终审修复：滑块中心对齐手指）：命中高度按**可见轨道**的
 * y 范围（页内 166..466）线性 0..127，但值域对齐**滑块中心的行程**（轨道两端各内缩
 * `MIXER_KNOB_H/2` = 12px）——轨道顶 = 127、轨道底 = 0、中点 ∈ {63,64}；滑块中心落点
 * 与命中点同高（旧映射让端点处滑块中心离手指 12px、最多差 ≈5 级）。轨道上下的 54px
 * 边距（推子带 112..520 的其余部分）按端点钳位 127/0。
 *
 * 鼓轨电平（终审 C1）：轨 3 的 `P_LEVEL` 是**死参数**——上游 `drums.c` 的鼓总线增益读
 * 全局 `song.g[G_DRLVL]`（`fx.c` 只对 k < NPART 应用 `P_LEVEL`；编辑器协议也把鼓轨的
 * `P_LEVEL` 标为未用，详见 web/EDITOR_PROTOCOL.md）。故本页对鼓轨的推子/键盘/读数一律
 * 走 `L_G_DRLVL`（值域 0..127，与 `P_LEVEL` 同尺度；SOUND 的 Drums 卡 `GS(L_G_DRLVL)`
 * 是同一个参数），轨 0–2 仍走 `P_LEVEL`。
 *
 * 交互（规格 §4）：标题行 TAP = 只选轨（SLOOP_TAP_TRACK_CARD，回显沿用
 * `-> TRACKS select track=`，脚本依赖）；推子 TAP = 选中该轨 + 按命中高度设电平
 * （SLOOP_TAP_MIXER_LEVEL）；MUTE/SOLO = 翻转（SLOOP_TAP_MIXER_MUTE/SOLO）；EDIT =
 * 选中该轨并发起切到 SOUND 页（SLOOP_TAP_MIXER_EDIT；**异步请求**，30ms UI 定时器
 * 落地）。**已选中轨的 EDIT 按钮不可点**（文案 EDITING，TAP ⇒ miss，规格 §3 与上游
 * Sloop Go 的 MixerScreen 同义）；要进当前轨的 SOUND 页用键盘 ENTER（显式意图，
 * 与 EDIT 按钮共用同一「选中 + 进 SOUND」动作函数 sloop_ui_mixer_edit）。
 * 电平读数行、按钮行与推子带之间、按钮之间的空隙都不在任何命中区 ⇒ miss。
 * 物理触摸：标题、推子与三按钮各是**可点击的 LVGL 对象**（label 加 CLICKABLE 位），
 * `LV_EVENT_CLICKED` 里取 indev 点（屏幕绝对坐标，减页签条高度）调用 `page_mixer_tap()`——
 * 物理触摸、console `TAP` 与绘制共用同一条动作路径与同一张命中矩形（`UI CLICK` 用临时
 * pointer indev 把合成点喂给 LVGL 的命中测试，见 ui.c `sloop_ui_test_click`）。
 * 键盘（InputManager 路由，sloop_ui.h 的 sloop_ui_mixer_*）：←/→ 选轨（环绕、留页）、
 * ↑/↓ 选中轨电平 ±1、ENTER = EDIT（当前轨也进 SOUND）；输入路径不碰 LVGL，控件由
 * 30ms UI 定时器刷新。
 *
 * 联动模式（5C-3，view.h）：本页的读值（update 的副本、TAP/键盘的窄读）都经执行端视图——COMPANION
 * 下是 FM-1 快照（选中轨 = LIVE sel、四轨 engine/level/mute/solo，鼓轨电平 = G_DRLVL），本文件不出现
 * mode 分支；编辑仍走 state_apply（被接管 ⇒ 下发 FM-1，乐观更新立刻反映到下一拍）。
 *
 * 样式：静态共享 lv_style_t（同 page_tools.c 纪律）；styles_init 只初始化一次，之后的
 * 调用只按当前主题重设颜色——组作用域生命周期会反复销毁/重建本页，重跑 lv_style_init
 * 会丢掉已分配的 props 数组（漏 LVGL 池）。
 * 脏检查：每轨缓存 (sel,engine,level,mute,solo) 五字节，memcmp 不等才刷新本轨；
 * 每个文本/底色只在**自己的字段**变化时重设（标题随引擎、读数随电平、MUTE/SOLO/EDIT
 * 各自随自己的位，标题色与推子随选中/电平）——每 30ms 无条件重设会让 LVGL 持续
 * 失效重绘。
 */
#include "page_mixer.h"

#include <esp_attr.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "param_ids.h"
#include "sloop_core.h"
#include "sloop_state.h"
#include "theme.h"
#include "view.h"

/* 布局宏：建控件、自绘与 TAP 命中同源 */
#define MIXER_STRIP_X0   24
#define MIXER_STRIP_W    296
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
/* 推子带内轨道的竖直偏移（300 高居中于 408 高的带）与可见轨道顶边（页面区坐标） */
#define MIXER_TRACK_DY ((MIXER_FADER_H - MIXER_TRACK_H) / 2)
#define MIXER_TRACK_Y  (MIXER_FADER_Y + MIXER_TRACK_DY)
/* 通道条间距 = 布局的 16px 网格（与按钮间距同值） */
#define MIXER_STRIP_PITCH (MIXER_STRIP_W + MIXER_BTN_GAP)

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

/* 鼓轨（轨 3）的电平是全局 G_DRLVL，不是轨道参数 P_LEVEL（见文件头） */
static bool is_drum(uint8_t k)
{
    return k == (uint8_t)(APP_STATE_TRACKS - 1u);
}

/* 电平真值：轨 0–2 取快照投影的 P_LEVEL，鼓轨取全局投影 g[L_G_DRLVL] */
static uint8_t level_of(const app_state_t *st, uint8_t k)
{
    if (is_drum(k)) {
        const int16_t v = st->g[L_G_DRLVL];
        return (uint8_t)(v < 0 ? 0 : (v > MIXER_LEVEL_MAX ? MIXER_LEVEL_MAX : v));
    }
    return st->core.trk[k].level;
}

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
        lv_style_set_text_color(&s_st_btn_err, lv_color_hex(UI_BG));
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
    /* 与强调色同一对比约定（深色文字在彩色底上）：UI_BG 对 UI_ERROR ≈4.8:1，
     * 比 UI_TEXT 的 ≈3.5:1 更易读 */
    lv_style_set_text_color(&s_st_btn_err, lv_color_hex(UI_BG));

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
    /* 电平真值来自状态层投影（引擎写入后回读，描述符钳位 0..127），不在此防守 */
    const uint8_t level = s_level[k];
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

/* 物理触摸：LVGL 命中测试 → CLICKED → 与 console TAP/绘制同一条 page_mixer_tap()。
 * indev 给的是屏幕绝对坐标（含 72px 页签条），页面区坐标 = 减 UI_TAB_BAR_H——与
 * console TAP 的换算逐字相同（TAP 也在 page_tap() 里减同一个常量）。命中矩形与页面
 * 归属都由 page_mixer_tap 按坐标重算，控件回调不另存一份坐标。 */
static void strip_clicked_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    (void)page_mixer_tap((int16_t)p.x, (int16_t)(p.y - UI_TAB_BAR_H), NULL);
}

/* 可点击的触摸面：label 默认不可点，需显式 CLICKABLE 位；回调只记一次（与绘制回调分开） */
static void make_clickable(lv_obj_t *obj)
{
    lv_obj_set_clickable(obj, true);
    lv_obj_add_event_cb(obj, strip_clicked_cb, LV_EVENT_CLICKED, NULL);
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
    /* 字段级脏检查：prev == NULL = 页面刚建（全部要设）；否则只动**自己的字段**变了的
     * 控件——每拍无条件 lv_label_set_text 会让 LVGL 持续失效重绘。 */
    const bool fresh = prev == NULL;
    char buf[24];
    if (fresh || cv->engine != prev->engine) {
        strip_title_text(k, cv, buf, sizeof(buf));
        lv_label_set_text(s_titles[k], buf);
    }

    if (fresh || cv->sel != prev->sel) {
        lv_obj_set_style_text_color(s_titles[k],
                                    lv_color_hex(cv->sel ? ui_track_color(k) : UI_TEXT), 0);
    }

    if (fresh || cv->level != prev->level) {
        snprintf(buf, sizeof(buf), "%u", (unsigned)cv->level);
        lv_label_set_text(s_levels[k], buf);
        s_level[k] = cv->level;
        lv_obj_invalidate(s_faders[k]);
    }

    if (fresh || cv->mute != prev->mute) {
        const bool muted = cv->mute != 0;
        lv_label_set_text(s_mute[k], muted ? "MUTED" : "MUTE");
        if (muted) lv_obj_add_style(s_mute[k], &s_st_btn_err, 0);
        else lv_obj_remove_style(s_mute[k], &s_st_btn_err, 0);
    }

    if (fresh || cv->solo != prev->solo) {
        /* 文案恒定 SOLO（开/关只换底色），不需要重设文本 */
        if (cv->solo != 0) lv_obj_add_style(s_solo[k], &s_st_btn_acc, 0);
        else lv_obj_remove_style(s_solo[k], &s_st_btn_acc, 0);
    }

    if (fresh || cv->sel != prev->sel) {
        lv_label_set_text(s_edit[k], cv->sel != 0 ? "EDITING" : "EDIT");
    }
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
        make_clickable(s_titles[k]);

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
        make_clickable(s_faders[k]);

        lv_obj_t **buttons[3] = {&s_mute[k], &s_solo[k], &s_edit[k]};
        for (uint8_t b = 0; b < 3; b++) {
            lv_obj_t *btn = lv_label_create(parent);
            UI_BUILD_CHECK(btn);
            *buttons[b] = btn;
            lv_obj_add_style(btn, &s_st_btn, 0);
            lv_obj_set_pos(btn, x0 + b * MIXER_BTN_PITCH, MIXER_BTN_Y);
            lv_obj_set_size(btn, MIXER_BTN_W, MIXER_BTN_H);
            lv_label_set_text(btn, k_btn_text[b]);
            make_clickable(btn);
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
            .level = level_of(st, k),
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

/* 可见轨道顶 = 127、轨道底 = 0，但值域对齐**滑块中心的行程**：轨道两端各内缩
 * MIXER_KNOB_H/2（12px），命中点与滑块中心同高（旧映射端点差 12px ≈ 5 级）；轨道上下的
 * 边距钳位到端点。分母取行程 MIXER_TRACK_H − MIXER_KNOB_H，四舍五入用 +H/2。 */
static uint8_t level_from_y(int32_t y)
{
    const int32_t inset = MIXER_KNOB_H / 2;
    const int32_t rel = y - MIXER_TRACK_Y - inset;
    if (rel < 0) return MIXER_LEVEL_MAX;
    const int32_t travel = MIXER_TRACK_H - MIXER_KNOB_H;
    if (rel >= travel) return 0;
    return (uint8_t)(((travel - rel) * MIXER_LEVEL_MAX + travel / 2) / travel);
}

/* 动作函数：控件回调与 TAP 注入的唯一共同路径（调用方已持 LVGL 锁） */
static void mixer_select(uint8_t k)
{
    const edit_cmd_t cmd = {.type = CMD_SELECT_TRACK, .a = k};
    state_apply(&cmd); /* 选轨 + focus_track（见 cmd.c cmd_select_track） */
}

static void mixer_set_level(uint8_t k, uint8_t level)
{
    if (is_drum(k)) {
        /* 鼓总线增益在上游是全局参数（drums.c 读 song.g[G_DRLVL]）；写 P_LEVEL 只会改
         * 一个没人读的投影值（终端 C1） */
        const edit_cmd_t cmd = {.type = CMD_SET_GLOBAL, .a = L_G_DRLVL, .v = level};
        state_apply(&cmd);
        return;
    }
    const edit_cmd_t cmd = {.type = CMD_SET_PARAM, .a = k, .b = L_P_LEVEL, .v = level};
    state_apply(&cmd);
}

/* 写后回读：轨 0–2 = 选中轨 P_LEVEL 投影（cmd_set_param 同拍刷新），鼓轨 = 全局投影
 * g[L_G_DRLVL]（CMD_SET_GLOBAL 同拍回读）；联动模式下两者都取设备快照的乐观更新（view.h） */
static int16_t level_now(uint8_t k)
{
    return (int16_t)sloop_ui_track_level(k);
}

static void mixer_toggle(uint8_t k, bool solo)
{
    const edit_cmd_t cmd = {.type = solo ? CMD_SOLO : CMD_MUTE, .a = k};
    state_apply(&cmd);
}

/* 取状态副本（含执行端视图）并立即刷新本页（TAP 路径已持锁；回读值 = 页面所示的真值） */
static void mixer_refresh(app_state_t *st)
{
    sloop_ui_view_copy(st);
    page_mixer_update(st);
}

bool page_mixer_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    /* 命中矩形由建控件所用的同一组布局宏推导（无第二份坐标表）。区域：标题行、
     * 推子带、按钮行；其余（读数行、行间空隙、按钮间空隙）⇒ miss。 */
    uint8_t k = APP_STATE_TRACKS;
    int32_t x0 = 0;
    for (uint8_t i = 0; i < APP_STATE_TRACKS; i++) {
        const int32_t sx = MIXER_STRIP_X0 + (int32_t)i * MIXER_STRIP_PITCH;
        if (x < sx || x >= sx + MIXER_STRIP_W) continue;
        k = i;
        x0 = sx;
        break;
    }
    if (k >= APP_STATE_TRACKS) return false;

    if (y >= MIXER_TITLE_Y && y < MIXER_TITLE_Y + MIXER_TITLE_H) {
        /* 只选轨、留在本页；种类与回显沿用旧 TRACKS（脚本的 select_track() 依赖） */
        app_state_t st;
        mixer_select(k);
        mixer_refresh(&st);
        if (out != NULL) {
            out->kind = SLOOP_TAP_TRACK_CARD;
            out->a = k;
        }
        return true;
    }

    if (y >= MIXER_FADER_Y && y < MIXER_FADER_Y + MIXER_FADER_H) {
        /* 选中该轨 + 按下即设电平（无按下/拖动分离；映射见文件头） */
        app_state_t st;
        mixer_select(k);
        mixer_set_level(k, level_from_y(y));
        mixer_refresh(&st);
        if (out != NULL) {
            out->kind = SLOOP_TAP_MIXER_LEVEL;
            out->a = k;
            /* 写后回读：轨 0–2 读 p[]（选中轨投影），鼓轨读全局 g[L_G_DRLVL]；
             * trk[].level 由下一拍 state_sync 落地（≤30ms），不能用作即时回显 */
            out->v = level_now(k);
        }
        return true;
    }

    if (y >= MIXER_BTN_Y && y < MIXER_BTN_Y + MIXER_BTN_H) {
        const int32_t rel = x - x0;
        const uint8_t b = (uint8_t)(rel / MIXER_BTN_PITCH);
        if (rel - (int32_t)b * MIXER_BTN_PITCH >= MIXER_BTN_W) return false; /* 按钮间空隙 */
        app_state_t st;
        switch (b) {
        case 0:
        case 1: {
            const bool solo = b == 1u;
            mixer_toggle(k, solo);
            mixer_refresh(&st);
            if (out != NULL) {
                out->kind = solo ? SLOOP_TAP_MIXER_SOLO : SLOOP_TAP_MIXER_MUTE;
                out->a = k;
                out->v = solo ? st.core.trk[k].solo : st.core.trk[k].mute;
            }
            return true;
        }
        case 2:
            /* 已选中轨的 EDIT 不可点（文案 EDITING）：与「按钮间空隙」同口径回 miss，
             * 不写状态、不改页；要进当前轨的 SOUND 页用键盘 ENTER（显式意图） */
            if (k == sloop_ui_selected_track()) return false;
            /* 选中该轨并进 SOUND：切页走异步邮箱（输入路径同一入口，30ms 落地），
             * 本页随后被组作用域销毁——此函数返回前不得再碰任何控件指针 */
            mixer_select(k);
            mixer_refresh(&st);
            sloop_ui_request_page(APP_PAGE_ANALOG); /* SOUND */
            if (out != NULL) {
                out->kind = SLOOP_TAP_MIXER_EDIT;
                out->a = k;
            }
            return true;
        default:
            return false;
        }
    }

    return false;
}

/* ------------------------------------------------------- InputManager 路由 --- */

bool sloop_ui_mixer_page_active(void)
{
    return sloop_ui_current_page() == APP_PAGE_TRACKS;
}

void sloop_ui_mixer_track_move(int8_t delta)
{
    const uint8_t sel = sloop_ui_selected_track();
    int32_t v = (int32_t)(sel < APP_STATE_TRACKS ? sel : 0u) + delta;
    while (v < 0) v += (int32_t)APP_STATE_TRACKS;
    while (v >= (int32_t)APP_STATE_TRACKS) v -= (int32_t)APP_STATE_TRACKS;
    mixer_select((uint8_t)v); /* 输入任务上下文：不碰控件，描边由下一拍 update 落地 */
}

void sloop_ui_mixer_level_adjust(int8_t delta)
{
    const uint8_t k = sloop_ui_selected_track();
    if (k >= APP_STATE_TRACKS) return;
    const int16_t cur = level_now(k); /* 轨 0–2 的 P_LEVEL / 鼓轨的 G_DRLVL */
    int32_t v = (int32_t)cur + delta;
    if (v < 0) v = 0;
    if (v > MIXER_LEVEL_MAX) v = MIXER_LEVEL_MAX;
    if (v == cur) return; /* 已在端点：不发空写 */
    mixer_set_level(k, (uint8_t)v);
}

void sloop_ui_mixer_edit(void)
{
    const uint8_t k = sloop_ui_selected_track();
    if (k < APP_STATE_TRACKS) mixer_select(k); /* 与 EDIT 按钮同一「选中 + 进 SOUND」语义 */
    sloop_ui_request_page(APP_PAGE_ANALOG);    /* 异步：30ms UI 定时器落地 */
}

uint16_t sloop_ui_mixer_level(uint8_t track)
{
    if (track >= APP_STATE_TRACKS) return 0;
    app_state_t st;
    sloop_ui_view_copy(&st); /* console 任务：一次副本（含执行端视图），与页面所示同值 */
    return level_of(&st, track);
}
