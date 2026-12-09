/*
 * Recorder 页（5E-6 Task 31；规格 docs/superpowers/specs/2026-12-08-phase5e-sound-design-patterns-recorder-design.md
 * §2.5 / §3.1，上游蓝本 Sloop Go 1.8.0 的 RecorderScreen.kt / RecorderEditor.kt）。
 *
 * 版式（屏幕绝对坐标；画布 = 页面区 (0, 16) 的 1280×632，屏幕 y∈[88,720)）：
 *  - 页眉 y∈[96,136)：`RECORDER` 标题 / `Rec|Stop` 按钮 / `mm:ss` 计时 / `Test` 监听开关 /
 *    右上状态徽章（`REC` 红 / `NO FM-1` 黄 / `NO SD` 灰 / `READY` 绿）；
 *  - 设置行 y∈[144,184)：`NAME <prefix>`（文本模态 → sloop_rec_set_name）/ `+ date` 开关 /
 *    只读的 `WAV 44.1k 16 bit 2 ch SD ~10.6 MB/min`；
 *  - 三张旋钮卡 y∈[192,392)：Compressor 6 / Limiter 2 / Waveform 2；卡头带 COMP / LIM 开关；
 *  - 四张分析器卡 y∈[400,640)：Spectrum（192 点折线）/ Waveform（256 列 min/max）/ Pan
 *    （半圆 + 指针）/ Level（双通道 + clip + GR），各带电源开关；
 *  - 底部 y∈[648,720)：动作状态行 + `REC -> /sdcard/REC` / `Input test: levels only` / `NO SD CARD`。
 *
 * 数据路径（页面只读投影 + 只调媒体服务，与 Samples 页同层）：
 *  - 每拍 `state_get_copy` 的 `media_rec`（uac / monitoring / recording / frames / rate /
 *    bytes / gr_db / clip / date / file）+ `sloop_rec_state()`（文件前缀 name）+
 *    `sloop_rec_dyn()`（压限配置）+ `sloop_fs_ready(FS_SD)`（**只读**，不触发挂载）；
 *  - 写只走 `sloop_rec_monitor/record_ex/record/set_name/set_date/set_dyn`；页面不碰存储/引擎；
 *  - 分析器快照 `sloop_rec_an_t`（1.8 KB）一次 malloc 在 PSRAM，每 100 ms `sloop_rec_analyze`
 *    一次；四张卡全关时不调用（省 CPU），每张卡画 `OFF`；`valid=0` 画 `NO SIGNAL`（不画假数据）。
 *
 * 自绘：一个全页 lv_obj（无样式）+ LV_EVENT_DRAW_MAIN；几何与命中在 page_recorder_layout.h
 * （host 单测同源）。旋钮 = 环带命中 + 相对拖动（270° = 整个值域，ZOOM 对数域）+ 键盘 ±1
 * （与 SOUND/DSYN 页同一套数学，环心半径为两页之间的 40px）。update 只在键变化时失效重画。
 *
 * 线程：build/update/tap/forget 在 LVGL 锁内；`sloop_ui_recorder_*` 键盘路由在输入任务上下文，
 * 不取 LVGL 锁（只写服务 + 页内局部态，控件由 30ms 定时器刷新）；状态文本跨任务用临界区。
 */
#include "page_recorder.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "knob_math.h"
#include "page_recorder_layout.h"
#include "page_seq_roll.h" /* seq_draw_rect / seq_draw_text */
#include "sloop_fs.h"
#include "sloop_rec.h"
#include "text_input.h"
#include "theme.h"

static const char *TAG = "page_rec";

_Static_assert(REC_TAB_H == UI_TAB_BAR_H, "REC_TAB_H 必须等于 theme.h 的 UI_TAB_BAR_H");
_Static_assert((int)REC_CTL_REC == (int)SLOOP_REC_CTL_REC &&
                   (int)REC_CTL_STOP == (int)SLOOP_REC_CTL_STOP &&
                   (int)REC_CTL_TEST == (int)SLOOP_REC_CTL_TEST &&
                   (int)REC_CTL_DATE == (int)SLOOP_REC_CTL_DATE &&
                   (int)REC_CTL_NAME == (int)SLOOP_REC_CTL_NAME &&
                   (int)REC_CTL_COMP == (int)SLOOP_REC_CTL_COMP &&
                   (int)REC_CTL_LIM == (int)SLOOP_REC_CTL_LIM &&
                   (int)REC_CTL_KNOB == (int)SLOOP_REC_CTL_KNOB &&
                   (int)REC_CTL_ANA == (int)SLOOP_REC_CTL_ANA,
               "page_recorder_layout.h 的 REC_CTL_* 与 sloop_ui.h 的 SLOOP_REC_CTL_* 不同步");
_Static_assert(REC_KNOB_COUNT == 10, "RECORDER 页有 10 个旋钮（6 + 2 + 2）");

#define REC_AN_MS 100u        /* 分析器快照刷新（10 Hz；服务侧 15 Hz） */
#define REC_NAME_MAX 24u      /* sloop_rec_set_name 的前缀上限 */
#define REC_STATUS_MAX 96u

#define REC_FONT_SMALL (&lv_font_montserrat_14) /* 12pt 未编进镜像（sdkconfig）；小字用 14pt */
#define REC_FONT_TEXT (&lv_font_montserrat_14)
#define REC_FONT_TITLE (&lv_font_montserrat_16)
#define REC_FONT_BIG (&lv_font_montserrat_20)

/* ---------------------------------------------------------------- 页内状态 --- */
static EXT_RAM_BSS_ATTR lv_obj_t *s_obj;
static sloop_rec_an_t *s_an; /* PSRAM：一次分配，页面随组重建不释放（1.8 KB） */
static sloop_dyn_cfg_t s_cfg;
static sloop_rec_state_t s_rec;
static uint8_t s_an_mask = 0x0Fu; /* 位 = REC_ANA_*，电源开关（默认四张全开） */
static uint8_t s_focus;           /* 焦点旋钮扁平下标 0..9（跨组重建保留） */
static int16_t s_zoom_cs = 10;    /* Waveform 显示时间窗（10 ms 单位；1 = 10 ms、6000 = 60 s） */
static uint8_t s_speed = 100;     /* Waveform 滚动速度 %（纯显示） */
static uint8_t s_ana_seq;         /* analyze 版本（重画键） */
static uint32_t s_ana_at;
static uint8_t s_pressed = REC_HIT_NONE;
static int8_t s_drag_knob = -1;
static int32_t s_anchor_deg;
static int16_t s_anchor_value;

/* 状态行（跨任务：页面 update 写、console `TAP` 读） */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_status[REC_STATUS_MAX];
static char s_status_echo[REC_STATUS_MAX];
static uint8_t s_status_kind; /* 0 = 普通 / 1 = 成功 / 2 = 失败 */

/* 重画键（30ms 拍只比较，不重复排版） */
typedef struct {
    uint8_t uac, rec, mon, sd, date, mask, focus, pressed, clip, ana_seq, ratio10, atk, rel, knee,
        gain, limrel, speed;
    int8_t thr, ceil, gr;
    uint16_t rate, elapsed, zoom;
    int16_t comp_on, lim_on;
    char name[REC_NAME_MAX + 1];
    char status[REC_STATUS_MAX];
} rec_key_t;
static EXT_RAM_BSS_ATTR rec_key_t s_key;
static bool s_key_valid;

static void status_set(uint8_t kind, const char *text)
{
    portENTER_CRITICAL(&s_mux);
    snprintf(s_status, sizeof(s_status), "%s", text != NULL ? text : "");
    s_status_kind = kind;
    portEXIT_CRITICAL(&s_mux);
}

const char *sloop_ui_recorder_status_text(void)
{
    portENTER_CRITICAL(&s_mux);
    snprintf(s_status_echo, sizeof(s_status_echo), "%s", s_status);
    portEXIT_CRITICAL(&s_mux);
    return s_status_echo;
}

static uint8_t status_kind(void)
{
    portENTER_CRITICAL(&s_mux);
    const uint8_t k = s_status_kind;
    portEXIT_CRITICAL(&s_mux);
    return k;
}

const char *sloop_ui_recorder_knob_name(uint8_t flat)
{
    const rec_knob_def_t *d = rec_knob_def(flat);
    return d != NULL ? d->name : "?";
}

const char *sloop_ui_recorder_ana_name(uint8_t id)
{
    return rec_ana_name(id);
}

/* ---------------------------------------------------------------- 服务读 --- */

/* 当前旋钮值的服务真值（每调用一次都现读：console `REC DYN SET` 之后不等 30ms 拍）。 */
static int16_t knob_now(uint8_t flat)
{
    if (flat == 8) return s_zoom_cs;
    if (flat == 9) return (int16_t)s_speed;
    sloop_dyn_cfg_t cfg;
    if (!sloop_rec_dyn(&cfg)) return 0;
    switch (flat) {
    case 0: return cfg.thr_db;
    case 1: return (int16_t)cfg.ratio10;
    case 2: return (int16_t)cfg.atk_ms;
    case 3: return (int16_t)cfg.rel10;
    case 4: return (int16_t)cfg.knee_db;
    case 5: return (int16_t)cfg.makeup_db;
    case 6: return cfg.ceil10;
    case 7: return (int16_t)cfg.lim_rel10;
    default: return 0;
    }
}

/* 写一个旋钮（写后回读值）。失败时回读服务值返回（不假装成功）。 */
static int16_t knob_write(uint8_t flat, int16_t want)
{
    if (flat >= REC_KNOB_COUNT) return 0;
    const rec_knob_def_t *d = rec_knob_def(flat);
    int16_t v = rec_clamp16(want, d->min, d->max);
    if (flat == 8) {
        s_zoom_cs = v;
        return v;
    }
    if (flat == 9) {
        s_speed = (uint8_t)v;
        return v;
    }
    sloop_dyn_cfg_t cfg;
    if (!sloop_rec_dyn(&cfg)) return 0;
    switch (flat) {
    case 0: cfg.thr_db = (int8_t)v; break;
    case 1: cfg.ratio10 = (uint8_t)v; break;
    case 2: cfg.atk_ms = (uint8_t)v; break;
    case 3: cfg.rel10 = (uint8_t)v; break;
    case 4: cfg.knee_db = (uint8_t)v; break;
    case 5: cfg.makeup_db = (int8_t)v; break;
    case 6: cfg.ceil10 = v; break;
    case 7: cfg.lim_rel10 = (uint16_t)v; break;
    default: return 0;
    }
    if (sloop_rec_set_dyn(&cfg) != ESP_OK) {
        status_set(2, "DYN ERR");
        (void)sloop_rec_dyn(&cfg); /* 越界被拒：配置不变 */
    }
    s_cfg = cfg;
    return knob_now(flat);
}

/* 录音失败码 → 状态行令牌（`NO SD` / `REC ERR <token>`）。 */
static void status_rec_error(void)
{
    switch (sloop_rec_last_error()) {
    case SLOOP_REC_ERR_NO_UAC: status_set(2, "NO FM-1"); break;
    case SLOOP_REC_ERR_SD:
    case SLOOP_REC_ERR_SD_LOST:
    case SLOOP_REC_ERR_FULL: status_set(2, "NO SD"); break;
    case SLOOP_REC_ERR_NONE: status_set(2, "REC ERR"); break;
    default: {
        char buf[REC_STATUS_MAX];
        snprintf(buf, sizeof(buf), "REC ERR %s", sloop_rec_err_name(sloop_rec_last_error()));
        status_set(2, buf);
        break;
    }
    }
}

/* ---------------------------------------------------------------- 动作 --- */
/* 以下动作函数是物理触摸与 console `TAP` 的**同一**入口。 */

static void act_rec(sloop_tap_result_t *out)
{
    out->a = SLOOP_REC_CTL_REC;
    app_state_t st;
    state_get_copy(&st);
    if (st.media_rec.uac != 1) {
        status_set(2, "NO FM-1");
        out->err = 1;
        return;
    }
    /* SD 不在这里预判（`sloop_fs_ready` 只是**显示**口径，不触发挂载）：`sloop_rec_record_ex`
     * 内部 sloop_fs_ensure(FS_SD)，失败码统一映射成 `NO SD`。 */
    if (!st.media_rec.monitoring) (void)sloop_rec_monitor(true);
    const esp_err_t ret = sloop_rec_record_ex(true, false);
    if (ret != ESP_OK) {
        status_rec_error();
        out->err = 1;
        return;
    }
    status_set(0, "RECORDING");
    out->v = 1;
}

static void act_stop(sloop_tap_result_t *out)
{
    out->a = SLOOP_REC_CTL_STOP;
    if (sloop_rec_record(false) != ESP_OK) {
        status_rec_error();
        out->err = 1;
        return;
    }
    sloop_rec_state_t rs;
    sloop_rec_state(&rs);
    char buf[REC_STATUS_MAX];
    snprintf(buf, sizeof(buf), "SAVED %s",
             (rs.file != NULL && rs.file[0] != '\0') ? rs.file : "-");
    status_set(1, buf);
    out->v = 1;
}

static void act_test(sloop_tap_result_t *out)
{
    out->a = SLOOP_REC_CTL_TEST;
    app_state_t st;
    state_get_copy(&st);
    const bool on = st.media_rec.monitoring == 0;
    const esp_err_t ret = sloop_rec_monitor(on);
    if (ret != ESP_OK) {
        status_set(2, "NO FM-1");
        out->err = 1;
        out->v = st.media_rec.monitoring;
        return;
    }
    status_set(0, on ? "INPUT TEST" : "TEST OFF");
    out->v = on ? 1 : 0;
}

static void act_date(sloop_tap_result_t *out)
{
    out->a = SLOOP_REC_CTL_DATE;
    const bool on = !sloop_rec_date();
    if (sloop_rec_set_date(on) != ESP_OK) {
        out->err = 1;
        out->v = sloop_rec_date() ? 1 : 0;
        return;
    }
    status_set(0, on ? "DATE ON" : "DATE OFF");
    out->v = on ? 1 : 0;
}

static void act_name(sloop_tap_result_t *out)
{
    out->a = SLOOP_REC_CTL_NAME;
    sloop_rec_state_t rs;
    sloop_rec_state(&rs);
    if (!sloop_ui_text_open("REC NAME", (rs.name != NULL) ? rs.name : "FM1",
                            (uint8_t)REC_NAME_MAX, 1)) {
        status_set(2, "NAME ERR");
        out->err = 1;
    }
}

static void act_toggle_dyn(uint8_t ctl, bool lim, sloop_tap_result_t *out)
{
    out->a = ctl;
    sloop_dyn_cfg_t cfg;
    if (!sloop_rec_dyn(&cfg)) {
        out->err = 1;
        return;
    }
    const bool on = lim ? !cfg.lim_on : !cfg.comp_on;
    if (lim) {
        cfg.lim_on = on;
    } else {
        cfg.comp_on = on;
    }
    if (sloop_rec_set_dyn(&cfg) != ESP_OK) {
        status_set(2, "DYN ERR");
        out->err = 1;
        return;
    }
    s_cfg = cfg;
    status_set(0, lim ? (on ? "LIM ON" : "LIM OFF") : (on ? "COMP ON" : "COMP OFF"));
    out->v = on ? 1 : 0;
}

static void act_knob(uint8_t flat, int16_t anchor, int8_t dir, sloop_tap_result_t *out)
{
    out->a = SLOOP_REC_CTL_KNOB;
    out->b = flat;
    out->d = dir;
    const rec_knob_def_t *d = rec_knob_def(flat);
    if (d == NULL) {
        out->err = 1;
        return;
    }
    const int16_t now = anchor;
    s_focus = flat;
    const int16_t v = knob_write(flat, rec_knob_step(flat, now, dir));
    out->v = v;
}

static void act_ana(uint8_t id, sloop_tap_result_t *out)
{
    if (id >= REC_ANA_COUNT) return;
    out->a = SLOOP_REC_CTL_ANA;
    out->b = id;
    const bool on = (s_an_mask & (uint8_t)(1u << id)) == 0;
    if (on) s_an_mask |= (uint8_t)(1u << id);
    else s_an_mask &= (uint8_t)~(1u << id);
    char buf[REC_STATUS_MAX];
    snprintf(buf, sizeof(buf), "%s %s", rec_ana_name(id), on ? "ON" : "OFF");
    status_set(0, buf);
    out->v = on ? 1 : 0;
}

/* ---------------------------------------------------------------- 命中 --- */
bool page_recorder_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    if (s_obj == NULL) return false;
    rec_hit_t h;
    if (!page_recorder_layout_hit(x, y, &h)) return false;
    sloop_tap_result_t r = {0};
    r.kind = SLOOP_TAP_RECORDER;
    switch (h.kind) {
    case REC_HIT_REC: {
        app_state_t st;
        state_get_copy(&st);
        if (st.media_rec.recording) act_stop(&r);
        else act_rec(&r);
        break;
    }
    case REC_HIT_TEST: act_test(&r); break;
    case REC_HIT_DATE: act_date(&r); break;
    case REC_HIT_NAME: act_name(&r); break;
    case REC_HIT_COMP: act_toggle_dyn(SLOOP_REC_CTL_COMP, false, &r); break;
    case REC_HIT_LIM: act_toggle_dyn(SLOOP_REC_CTL_LIM, true, &r); break;
    case REC_HIT_KNOB: {
        int16_t cx, cy;
        if (!rec_knob_center(h.index, &cx, &cy)) return false;
        /* 命中环带（页面区 y + 页签条 = 屏幕 y，与布局宏同口径） */
        if (!rec_ring_hit((int32_t)x - cx, (int32_t)(y + REC_TAB_H) - cy)) return false;
        act_knob(h.index, knob_now(h.index), 1, &r);
        break;
    }
    case REC_HIT_ANA: act_ana(h.index, &r); break;
    default: return false;
    }
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
    if (out != NULL) *out = r;
    return true;
}

/* ---------------------------------------------------------------- 握手 --- */
static void page_point(lv_event_t *e, int32_t *x, int32_t *y)
{
    lv_indev_t *indev = lv_indev_active();
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    *x = -1;
    *y = -1;
    if (indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    *x = p.x;
    *y = p.y - UI_TAB_BAR_H; /* 页面区相对坐标 */
}

static void gesture_press(lv_event_t *e)
{
    int32_t x, y;
    page_point(e, &x, &y);
    s_drag_knob = -1;
    if (x < 0) return;
    rec_hit_t h;
    if (!page_recorder_layout_hit((int16_t)x, (int16_t)y, &h)) {
        s_pressed = REC_HIT_NONE;
        return;
    }
    s_pressed = h.kind;
    if (h.kind == REC_HIT_KNOB) {
        s_focus = h.index;
        int16_t cx, cy;
        if (!rec_knob_center(h.index, &cx, &cy)) return;
        if (!rec_ring_hit(x - cx, (y + REC_TAB_H) - cy)) return;
        s_drag_knob = (int8_t)h.index;
        s_anchor_deg = (int32_t)lv_atan2((y + REC_TAB_H) - cy, x - cx);
        s_anchor_value = knob_now(h.index);
    }
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

static void gesture_move(lv_event_t *e)
{
    if (s_drag_knob < 0) return;
    int32_t x, y;
    page_point(e, &x, &y);
    if (x < 0) return;
    int16_t cx, cy;
    if (!rec_knob_center((uint8_t)s_drag_knob, &cx, &cy)) return;
    if (!rec_ring_hit(x - cx, (y + REC_TAB_H) - cy)) return;
    const int32_t delta = knob_angle_delta(s_anchor_deg, (int32_t)lv_atan2((y + REC_TAB_H) - cy, x - cx));
    const int16_t v = rec_knob_drag((uint8_t)s_drag_knob, s_anchor_value, delta);
    if (v == knob_now((uint8_t)s_drag_knob)) return;
    (void)knob_write((uint8_t)s_drag_knob, v);
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

static void gesture_release(lv_event_t *e, bool lost)
{
    const uint8_t pressed = s_pressed;
    s_pressed = REC_HIT_NONE;
    const bool dragged = s_drag_knob >= 0;
    s_drag_knob = -1;
    if (!lost && !dragged && pressed != REC_HIT_NONE) {
        int32_t x, y;
        page_point(e, &x, &y);
        if (x >= 0) (void)page_recorder_tap((int16_t)x, (int16_t)y, NULL);
    }
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

static void recorder_event_cb(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED: gesture_press(e); break;
    case LV_EVENT_PRESSING: gesture_move(e); break;
    case LV_EVENT_RELEASED: gesture_release(e, false); break;
    case LV_EVENT_PRESS_LOST:
    case LV_EVENT_INDEV_RESET: gesture_release(e, true); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- 绘制 --- */
static int32_t s_dx, s_dy; /* 对象原点相对布局坐标系（REC_PAGE_Y）的偏移 */

static void rec_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                     int32_t radius)
{
    seq_draw_rect(layer, x + s_dx, y + s_dy, w, h, color, radius);
}

static void rec_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                     int32_t h, uint32_t color, lv_text_align_t align, const char *text)
{
    const int32_t line = (int32_t)lv_font_get_line_height(font);
    seq_draw_text(layer, font, x + s_dx, y + s_dy + (h - line) / 2, w, line, color, align, text);
}

static void rec_line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                     uint32_t color, int32_t width)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.base.layer = layer;
    d.p1.x = x1 + s_dx;
    d.p1.y = y1 + s_dy;
    d.p2.x = x2 + s_dx;
    d.p2.y = y2 + s_dy;
    d.color = lv_color_hex(color);
    d.width = width;
    d.opa = LV_OPA_COVER;
    d.round_start = 1;
    d.round_end = 1;
    lv_draw_line(layer, &d);
}

static void rec_arc(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t r, int32_t w, uint32_t color,
                    int32_t start_deg, int32_t end_deg)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.base.layer = layer;
    d.center.x = cx + s_dx;
    d.center.y = cy + s_dy;
    d.radius = r;
    d.width = w;
    d.color = lv_color_hex(color);
    d.opa = LV_OPA_COVER;
    d.rounded = 1;
    d.start_angle = start_deg;
    d.end_angle = end_deg;
    lv_draw_arc(layer, &d);
}

/* 32 位 RGB 混合（a = fg 的不透明度 0..255） */
static uint32_t rec_blend(uint32_t fg, uint32_t bg, uint8_t a)
{
    const uint32_t r = (((fg >> 16) & 0xFFu) * a + ((bg >> 16) & 0xFFu) * (255u - a)) / 255u;
    const uint32_t g = (((fg >> 8) & 0xFFu) * a + ((bg >> 8) & 0xFFu) * (255u - a)) / 255u;
    const uint32_t b = ((fg & 0xFFu) * a + (bg & 0xFFu) * (255u - a)) / 255u;
    return (r << 16) | (g << 8) | b;
}

static void draw_knob(lv_layer_t *layer, uint8_t flat)
{
    int16_t cx, cy, w, h, x, y;
    if (!rec_knob_center(flat, &cx, &cy) || !rec_knob_rect(flat, &x, &y, &w, &h)) return;
    const rec_knob_def_t *d = rec_knob_def(flat);
    const int16_t v = knob_now(flat);
    const bool focused = flat == s_focus;

    rec_text(layer, REC_FONT_SMALL, x, y + 2, w, 18, focused ? UI_ACCENT : UI_TEXT_DIM,
             LV_TEXT_ALIGN_CENTER, d->name);
    /* 环：底环 270°（135°→405°），值弧按 (v−min)/(max−min) */
    rec_arc(layer, cx, cy, REC_RING_R, 8, UI_PANEL_HI, 135, 405);
    if (d->max > d->min) {
        int32_t arc = ((int32_t)v - d->min) * 1000 / ((int32_t)d->max - d->min);
        if (arc < 0) arc = 0;
        if (arc > 1000) arc = 1000;
        if (arc > 0) {
            rec_arc(layer, cx, cy, REC_RING_R, 8, focused ? UI_ACCENT : UI_TEXT_DIM, 135,
                    135 + arc * 270 / 1000);
        }
    }
    char buf[24];
    if (flat == 1) {
        snprintf(buf, sizeof(buf), "%d.%d", v / 10, v % 10 < 0 ? -(v % 10) : v % 10);
    } else if (flat == 3 || flat == 7) {
        snprintf(buf, sizeof(buf), "%d ms", (int)v * 10);
    } else if (flat == 2) {
        snprintf(buf, sizeof(buf), "%d ms", (int)v);
    } else if (flat == 6) {
        snprintf(buf, sizeof(buf), "%d.%d dB", v / 10, v % 10 < 0 ? -(v % 10) : v % 10);
    } else if (flat == 4 || flat == 5) {
        snprintf(buf, sizeof(buf), "%d dB", (int)v);
    } else if (flat == 8) {
        if (v >= 100) snprintf(buf, sizeof(buf), "%d.%d s", v / 100, (v % 100) / 10);
        else snprintf(buf, sizeof(buf), "%d ms", (int)v * 10);
    } else if (flat == 9) {
        snprintf(buf, sizeof(buf), "%d %%", (int)v);
    } else {
        snprintf(buf, sizeof(buf), "%d dB", (int)v);
    }
    rec_text(layer, REC_FONT_SMALL, x, y + 102, w, 18, focused ? UI_TEXT : UI_TEXT_DIM,
             LV_TEXT_ALIGN_CENTER, buf);
}

static void draw_card(lv_layer_t *layer, int32_t x, int32_t w, const char *title, bool show_toggle,
                      bool toggle_on, const char *toggle_label)
{
    rec_rect(layer, x, REC_CARD_Y, w, REC_CARD_H, UI_PANEL, 10);
    rec_text(layer, REC_FONT_TITLE, x + REC_CARD_PAD + 8, REC_CARD_Y + 2, w - 120,
             REC_CARD_TITLE_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, title);
    if (show_toggle && toggle_label != NULL) {
        const int32_t tx = x + w - REC_CARD_PAD - REC_TOGGLE_W;
        const uint32_t bg = toggle_on ? UI_ACCENT : UI_PANEL_HI;
        rec_rect(layer, tx, REC_CARD_Y + 2, REC_TOGGLE_W, REC_TOGGLE_H, bg, 6);
        rec_text(layer, REC_FONT_SMALL, tx, REC_CARD_Y + 2, REC_TOGGLE_W, REC_TOGGLE_H,
                 toggle_on ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, toggle_label);
    }
}

static void draw_header(lv_layer_t *layer)
{
    char buf[32];
    const bool recording = s_key.rec != 0;
    const bool ready = s_key.uac == 1 && s_key.sd != 0;

    rec_text(layer, REC_FONT_BIG, REC_TITLE_X, REC_HEAD_Y, REC_TITLE_W, REC_HEAD_H, UI_TEXT,
             LV_TEXT_ALIGN_LEFT, "RECORDER");

    /* Rec / Stop */
    const uint32_t btn_bg = recording ? UI_ERROR : (ready ? UI_ACCENT : rec_blend(UI_ACCENT, UI_BG, 90));
    rec_rect(layer, REC_BTN_X, REC_HEAD_Y, REC_BTN_W, REC_BTN_H, btn_bg, REC_RADIUS);
    rec_text(layer, REC_FONT_TITLE, REC_BTN_X, REC_HEAD_Y, REC_BTN_W, REC_BTN_H,
             recording || ready ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, recording ? "Stop" : "Rec");

    /* 计时 mm:ss（frames / rate；只在录音中计时，停止后回 00:00） */
    const uint32_t seconds = recording ? s_key.elapsed : 0u;
    snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)(seconds / 60u), (unsigned)(seconds % 60u));
    rec_text(layer, REC_FONT_BIG, REC_TIME_X, REC_HEAD_Y, REC_TIME_W, REC_HEAD_H,
             recording ? UI_ERROR : UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, buf);

    /* Test（监听开关）：开 = 实色 */
    const bool monitor = s_key.mon != 0;
    rec_rect(layer, REC_TEST_X, REC_HEAD_Y, REC_TEST_W, REC_BTN_H, monitor ? UI_ACCENT : UI_PANEL_HI,
             REC_RADIUS);
    rec_text(layer, REC_FONT_TITLE, REC_TEST_X, REC_HEAD_Y, REC_TEST_W, REC_BTN_H,
             monitor ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, "Test");

    /* 状态徽章 */
    const char *badge = "READY";
    uint32_t badge_color = ui_track_color(1);
    if (recording) {
        badge = "REC";
        badge_color = UI_ERROR;
    } else if (s_key.uac != 1) {
        badge = "NO FM-1";
        badge_color = UI_ACCENT;
    } else if (s_key.sd == 0) {
        badge = "NO SD";
        badge_color = UI_TEXT_DIM;
    }
    rec_rect(layer, REC_BADGE_X, REC_HEAD_Y, REC_BADGE_W, REC_HEAD_H, badge_color, REC_RADIUS);
    rec_text(layer, REC_FONT_TITLE, REC_BADGE_X, REC_HEAD_Y, REC_BADGE_W, REC_HEAD_H, UI_BG,
             LV_TEXT_ALIGN_CENTER, badge);
}

static void draw_settings(lv_layer_t *layer)
{
    char buf[REC_STATUS_MAX];
    rec_rect(layer, REC_NAME_X, REC_SET_Y, REC_NAME_W, REC_SET_H, UI_PANEL_HI, REC_RADIUS);
    snprintf(buf, sizeof(buf), "NAME %s", s_key.name[0] != '\0' ? s_key.name : "-");
    rec_text(layer, REC_FONT_TEXT, REC_NAME_X + 10, REC_SET_Y, REC_NAME_W - 20, REC_SET_H, UI_TEXT,
             LV_TEXT_ALIGN_LEFT, buf);

    const bool date = s_key.date != 0;
    rec_rect(layer, REC_DATE_X, REC_SET_Y, REC_DATE_W, REC_SET_H,
             date ? rec_blend(UI_ACCENT, UI_PANEL, 90) : UI_PANEL_HI, REC_RADIUS);
    rec_text(layer, REC_FONT_TEXT, REC_DATE_X, REC_SET_Y, REC_DATE_W, REC_SET_H,
             date ? UI_ACCENT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "+ date");

    const uint32_t rate = s_key.rate != 0 ? s_key.rate : SLOOP_REC_OUT_RATE;
    const char *rate_txt = s_key.rate == 48000u ? "48k" : s_key.rate == 44100u ? "44.1k" : "--";
    const double mb = (double)rate * 2.0 * 2.0 * 60.0 / 1e6;
    snprintf(buf, sizeof(buf), "WAV  %s  16 bit  2 ch  %s  ~%.1f MB/min", rate_txt,
             s_key.sd != 0 ? "SD" : "NO SD", mb);
    rec_text(layer, REC_FONT_TEXT, REC_INFO_X, REC_SET_Y, REC_INFO_W, REC_SET_H, UI_TEXT_DIM,
             LV_TEXT_ALIGN_RIGHT, buf);
}

static const char *pan_text(int8_t pan)
{
    if (pan <= -6) return "L";
    if (pan >= 6) return "R";
    return "C";
}

static int32_t db_to_y(int32_t y0, int32_t h, float db)
{
    if (db < -90.0f) db = -90.0f;
    if (db > 0.0f) db = 0.0f;
    return y0 + (int32_t)((1.0f + db / 90.0f) * (float)(h - 1));
}

static void draw_spectrum(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h)
{
    if ((s_an_mask & (1u << REC_ANA_SPECTRUM)) == 0) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "OFF");
        return;
    }
    if (s_an == NULL || !s_an->valid) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "NO SIGNAL");
        return;
    }
    rec_line(layer, x, y + h - 1, x + w - 1, y + h - 1, UI_PANEL_HI, 1);
    int32_t px = x;
    int32_t py = db_to_y(y, h, s_an->spectrum[0]);
    for (int32_t i = 1; i < SLOOP_SPEC_POINTS; i++) {
        const int32_t nx = x + i * (w - 1) / (SLOOP_SPEC_POINTS - 1);
        const int32_t ny = db_to_y(y, h, s_an->spectrum[i]);
        rec_line(layer, px, py, nx, ny, UI_ACCENT, 2);
        px = nx;
        py = ny;
    }
}

static void draw_wave(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h)
{
    if ((s_an_mask & (1u << REC_ANA_WAVE)) == 0) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "OFF");
        return;
    }
    if (s_an == NULL || !s_an->valid) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "NO SIGNAL");
        return;
    }
    /* 一列 = 一个分析周期（≈66 ms）。ZOOM = 显示窗宽（ms），SPEED 缩放窗宽（纯显示：
     * 100% = ZOOM 窗宽，5% = 20 倍窗 = 滚动更慢），右缘恒为最新列。 */
    int32_t cols = (int32_t)s_zoom_cs * 10 / 66;
    if (cols < 1) cols = 1;
    if (cols > 256) cols = 256;
    cols = cols * 100 / (s_speed > 0 ? s_speed : 100);
    if (cols < 1) cols = 1;
    if (cols > 256) cols = 256;
    const int32_t mid = y + h / 2;
    rec_line(layer, x, mid, x + w - 1, mid, UI_PANEL_HI, 1);
    const int32_t step = w / cols;
    for (int32_t c = 0; c < cols; c++) {
        const int32_t col = 255 - cols + 1 + c; /* 右缘（255）= 最新 */
        if (col < 0) continue;
        const int32_t lo = (int32_t)s_an->wave_lo[col] * (h / 2) / 32768;
        const int32_t hi = (int32_t)s_an->wave_hi[col] * (h / 2) / 32768;
        const int32_t cx = x + c * step;
        rec_line(layer, cx, mid - hi, cx, mid - lo, ui_track_color(1), step > 1 ? step : 1);
    }
}

static void draw_pan(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h)
{
    if ((s_an_mask & (1u << REC_ANA_PAN)) == 0) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "OFF");
        return;
    }
    if (s_an == NULL || !s_an->valid) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "NO SIGNAL");
        return;
    }
    const int32_t cx = x + w / 2;
    const int32_t cy = y + h - 6;
    const int32_t r = h - 18;
    rec_arc(layer, cx, cy, r, 3, UI_PANEL_HI, 180, 360);
    rec_line(layer, cx, cy - r, cx, cy - r + 8, UI_PANEL_HI, 2); /* 中央刻度 */
    const int8_t pan = s_an->pan;
    const double deg = (180.0 + (double)(pan + 100) * 180.0 / 200.0) * 3.14159265358979 / 180.0;
    const int32_t px = cx + (int32_t)(cos(deg) * (double)(r - 4));
    const int32_t py = cy + (int32_t)(sin(deg) * (double)(r - 4));
    rec_line(layer, cx, cy, px, py, UI_ACCENT, 3);
    char buf[16];
    snprintf(buf, sizeof(buf), "%s %d", pan_text(pan), (int)pan);
    rec_text(layer, REC_FONT_SMALL, x, y, w, 18, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, buf);
}

static void draw_level(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h)
{
    if ((s_an_mask & (1u << REC_ANA_LEVEL)) == 0) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "OFF");
        return;
    }
    if (s_an == NULL || !s_an->valid) {
        rec_text(layer, REC_FONT_TEXT, x, y, w, h, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "NO SIGNAL");
        return;
    }
    const int32_t bar_x = x + 24;
    const int32_t bar_w = w - 48;
    for (uint8_t ch = 0; ch < 2; ch++) {
        const int32_t by = y + 8 + (int32_t)ch * 24;
        rec_rect(layer, bar_x, by, bar_w, 16, UI_PANEL_HI, 4);
        int32_t fill = (int32_t)((uint32_t)s_an->level[ch] * (uint32_t)bar_w / 32767u);
        if (fill > 0) {
            rec_rect(layer, bar_x, by, fill, 16, ch == 0 ? ui_track_color(0) : ui_track_color(1), 4);
        }
        rec_text(layer, REC_FONT_SMALL, x, by - 2, 20, 20, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER,
                 ch == 0 ? "L" : "R");
    }
    /* clip 灯 + GR */
    const bool clip = s_an->clip != 0;
    rec_rect(layer, bar_x, y + h - 18, 14, 14, clip ? UI_ERROR : UI_PANEL_HI, 3);
    rec_text(layer, REC_FONT_SMALL, bar_x + 20, y + h - 20, 44, 18, UI_TEXT_DIM,
             LV_TEXT_ALIGN_LEFT, "clip");
    char buf[24];
    snprintf(buf, sizeof(buf), "GR %d dB", (int)s_key.gr);
    rec_text(layer, REC_FONT_SMALL, bar_x + bar_w - 120, y + h - 20, 120, 18,
             s_key.gr < 0 ? UI_ACCENT : UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT, buf);
}

static void draw_analyzers(lv_layer_t *layer, int32_t ox, int32_t oy)
{
    static const char *const titles[REC_ANA_COUNT] = {"Spectrum", "Waveform", "Pan", "Level"};
    for (uint8_t id = 0; id < REC_ANA_COUNT; id++) {
        int16_t ax, ay, aw, ah;
        rec_ana_rect(id, &ax, &ay, &aw, &ah);
        rec_rect(layer, ax, ay, aw, ah, UI_PANEL, 10);
        rec_text(layer, REC_FONT_TITLE, ax + 12, ay + 2, aw - 100, REC_ANA_TITLE_H, UI_TEXT,
                 LV_TEXT_ALIGN_LEFT, titles[id]);
        const bool on = (s_an_mask & (1u << id)) != 0;
        int16_t tx, ty;
        rec_ana_toggle_rect(id, &tx, &ty);
        rec_rect(layer, tx, ty, REC_TOGGLE_W, REC_TOGGLE_H, on ? UI_ACCENT : UI_PANEL_HI, 6);
        rec_text(layer, REC_FONT_SMALL, tx, ty, REC_TOGGLE_W, REC_TOGGLE_H, on ? UI_BG : UI_TEXT_DIM,
                 LV_TEXT_ALIGN_CENTER, on ? "ON" : "OFF");
        const int32_t px = ax + REC_ANA_PLOT_PAD;
        const int32_t py = ay + REC_ANA_TITLE_H + 4;
        const int32_t pw = aw - 2 * REC_ANA_PLOT_PAD;
        (void)ox;
        (void)oy;
        switch (id) {
        case REC_ANA_SPECTRUM: draw_spectrum(layer, px, py, pw, REC_ANA_PLOT_H); break;
        case REC_ANA_WAVE: draw_wave(layer, px, py, pw, REC_ANA_PLOT_H); break;
        case REC_ANA_PAN: draw_pan(layer, px, py, pw, REC_ANA_PLOT_H); break;
        default: draw_level(layer, px, py, pw, REC_ANA_PLOT_H); break;
        }
    }
}

static void draw_footer(lv_layer_t *layer)
{
    char buf[REC_STATUS_MAX];
    const uint8_t kind = status_kind();
    const uint32_t color = kind == 1 ? ui_track_color(1) : kind == 2 ? UI_ERROR : UI_TEXT_DIM;
    const char *status = sloop_ui_recorder_status_text();
    if (status != NULL && status[0] != '\0') {
        snprintf(buf, sizeof(buf), "%s", status);
        rec_text(layer, REC_FONT_TEXT, 24, REC_STATUS_Y, REC_PAGE_W - 48, REC_STATUS_H, color,
                 LV_TEXT_ALIGN_LEFT, buf);
    }
    snprintf(buf, sizeof(buf), "REC -> /sdcard/REC%s%s", s_key.mon != 0 ? "   |   Input test: levels only" : "",
             s_key.sd == 0 ? "   |   NO SD CARD" : "");
    rec_text(layer, REC_FONT_TEXT, 24, REC_HINT_Y, REC_PAGE_W - 48, REC_HINT_H, UI_TEXT_DIM,
             LV_TEXT_ALIGN_LEFT, buf);
}

static void recorder_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    s_dx = a.x1;
    s_dy = a.y1 - REC_PAGE_Y;

    draw_header(layer);
    draw_settings(layer);

    draw_card(layer, REC_COMP_X, REC_COMP_W, "Compressor", true, s_key.comp_on != 0, "COMP");
    draw_card(layer, REC_LIM_X, REC_LIM_W, "Limiter", true, s_key.lim_on != 0, "LIM");
    draw_card(layer, REC_WAVE_X, REC_WAVE_W, "Waveform", false, false, NULL);
    for (uint8_t flat = 0; flat < REC_KNOB_COUNT; flat++) draw_knob(layer, flat);

    draw_analyzers(layer, 0, 0);
    draw_footer(layer);
}

/* ---------------------------------------------------------------- 构建 --- */
lv_obj_t *page_recorder_build(lv_obj_t *parent)
{
    if (s_an == NULL) {
        s_an = heap_caps_malloc(sizeof(*s_an), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_an == NULL) {
            /* 分析器不可用则画 NO SIGNAL（不 abort、不占 LVGL 池）；恢复靠下次重建重试 */
            ESP_LOGW(TAG, "分析器快照分配失败（SRAM 余量）：四张卡画 NO SIGNAL");
        } else {
            memset(s_an, 0, sizeof(*s_an));
        }
    }
    s_obj = lv_obj_create(parent);
    UI_BUILD_CHECK(s_obj);
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_scrollable(s_obj, false);
    lv_obj_set_clickable(s_obj, true);
    lv_obj_set_pos(s_obj, 0, REC_PAGE_Y - REC_TAB_H); /* 画布顶 = 屏幕 y 88 */
    lv_obj_set_size(s_obj, REC_PAGE_W, REC_PAGE_H);
    lv_obj_add_event_cb(s_obj, recorder_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_obj, recorder_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_obj, recorder_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_obj, recorder_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_obj, recorder_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(s_obj, recorder_event_cb, LV_EVENT_INDEV_RESET, NULL);

    /* 重建：脏检查作废（首个 update 必然重画）；页内局部态（焦点/分析器开关/缩放）保留 */
    s_key_valid = false;
    s_pressed = REC_HIT_NONE;
    s_drag_knob = -1;
    return parent;
}

void page_recorder_update(const app_state_t *st)
{
    if (s_obj == NULL || st == NULL) return;
    /* 页面可见时才让分析器跑 FFT（离开页面 = 后台零负载；REC AN 的 valid 归 0）。 */
    sloop_rec_an_enable(true);

    /* 名字模态确认 → sloop_rec_set_name（与页面 chip 同一动作的服务入口） */
    char text[SLOOP_UI_TEXT_MAX + 1];
    if (sloop_ui_text_poll(text, sizeof(text))) {
        if (sloop_rec_set_name(text) == ESP_OK) {
            char buf[REC_STATUS_MAX];
            snprintf(buf, sizeof(buf), "NAME %s", text);
            status_set(1, buf);
        } else {
            status_set(2, "NAME ERR");
        }
    }

    (void)sloop_rec_dyn(&s_cfg);
    sloop_rec_state(&s_rec);

    const uint8_t sd = (uint8_t)(sloop_fs_ready(FS_SD) ? 1u : 0u);
    const uint32_t rate = s_rec.rate != 0 ? s_rec.rate : st->media_rec.rate;

    /* 分析器快照：四张卡全关 ⇒ 不调用（省 CPU）；否则 ~10 Hz 更新 */
    const uint32_t now = lv_tick_get();
    if (s_an != NULL && s_an_mask != 0u && (s_ana_at == 0u || lv_tick_elaps(s_ana_at) >= REC_AN_MS)) {
        sloop_rec_analyze(s_an);
        s_ana_at = now;
        s_ana_seq++;
    }

    rec_key_t k = {
        .uac = st->media_rec.uac,
        .rec = st->media_rec.recording ? 1u : 0u,
        .mon = st->media_rec.monitoring ? 1u : 0u,
        .sd = sd,
        .date = st->media_rec.date ? 1u : 0u,
        .mask = s_an_mask,
        .focus = s_focus,
        .pressed = s_pressed,
        .clip = st->media_rec.clip ? 1u : 0u,
        .ana_seq = s_ana_seq,
        .ratio10 = s_cfg.ratio10,
        .atk = s_cfg.atk_ms,
        .rel = s_cfg.rel10,
        .knee = s_cfg.knee_db,
        .gain = s_cfg.makeup_db,
        .limrel = (uint8_t)s_cfg.lim_rel10,
        .speed = s_speed,
        .thr = s_cfg.thr_db,
        .ceil = (int8_t)s_cfg.ceil10,
        .gr = (int8_t)st->media_rec.gr_db,
        .rate = (uint16_t)(rate > 65535u ? 65535u : rate),
        .elapsed = (uint16_t)(rate != 0u ? st->media_rec.frames / rate : 0u),
        .zoom = (uint16_t)s_zoom_cs,
        .comp_on = s_cfg.comp_on ? 1 : 0,
        .lim_on = s_cfg.lim_on ? 1 : 0,
    };
    snprintf(k.name, sizeof(k.name), "%s", s_rec.name != NULL ? s_rec.name : "");
    snprintf(k.status, sizeof(k.status), "%s", sloop_ui_recorder_status_text());

    if (!s_key_valid || memcmp(&k, &s_key, sizeof(k)) != 0) {
        s_key = k;
        s_key_valid = true;
        lv_obj_invalidate(s_obj);
    }
}

void page_recorder_forget(void)
{
    sloop_rec_an_enable(false);
    s_obj = NULL; /* 控件由 ui.c 删除；s_an 保留（PSRAM 一次分配） */
    s_key_valid = false;
    s_pressed = REC_HIT_NONE;
    s_drag_knob = -1;
}

/* ---------------------------------------------------------------- 键盘 --- */
bool sloop_ui_recorder_page_active(void)
{
    return sloop_ui_current_page() == APP_PAGE_RECORDER;
}

void sloop_ui_recorder_focus_move(int8_t delta)
{
    if (!sloop_ui_recorder_page_active()) return;
    int32_t f = (int32_t)s_focus + delta;
    while (f < 0) f += REC_KNOB_COUNT;
    while (f >= REC_KNOB_COUNT) f -= REC_KNOB_COUNT;
    s_focus = (uint8_t)f;
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

void sloop_ui_recorder_adjust(int8_t delta)
{
    if (!sloop_ui_recorder_page_active() || delta == 0) return;
    const int16_t v = knob_write(s_focus, rec_knob_step(s_focus, knob_now(s_focus), delta));
    (void)v;
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}
