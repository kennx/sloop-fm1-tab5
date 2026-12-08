/*
 * Drum synth 编辑页（5E-3 Task 14；spec §2.2 / §5.1；版式对齐 Sloop Go 的 6.png）。
 *
 * 结构（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H=72）：
 * - 页眉：`Drum synth` / `SYNn v`（USR kit 循环）/ kit 名 / `Reset`（从工厂源还原当前
 *   lane）/ 右侧动作状态行。
 * - 动作卡（自绘单对象）：Store 横幅（`Stored on the FM-1` ↔ `Not stored yet: kept in
 *   RAM until you press Store`）+ Store / Use on drum track / 名字输入（文本模态，8 字符）
 *   / `From <工厂 kit> v` + Copy + 一行说明。
 * - 四张自绘参数卡（每卡 1 个 LVGL 对象 + 卡内命中矩形）：TONE 11 / NOISE 7 / FILTER 5
 *   （ON 是 FLT_MODE 的 ALL 位）/ OUTPUT 2 + CRUSH / S&H 两个 kit 级伪控件 = 24 虚拟字段
 *   + 2。几何表与组合写规则是纯数据/纯函数（dsyn_layout.{h,c}，host 单测）。
 * - 底部固定 16 lane 垫条（1 个对象，按住切 lane + 试听）。
 *
 * 值路径：页面只读 `sloop_ui_dsyn_*`（LOCAL = core 的 4 kit，COMPANION = fm1_state 的 kit
 * 缓存）。写走状态层命令：单字段 = CMD_DSYN_SET；CRUSH / S&H = CMD_DSYN_CRUSH；name =
 * CMD_DSYN_HEAD；Copy = CMD_DSYN_LOAD_KIT；Reset = CMD_DSYN_RESET_LANE（LOCAL；COMPANION
 * 的缓存没有工厂 kit，执行端拒绝并显示 `RESET: LOCAL ONLY`）；Store = CMD_DSYN_STORE；
 * lane 试听 = CMD_DSYN_AUDITION；Use = 选鼓轨 + CMD_SET_PARAM(P_E0 = SYNn)。
 * 拖动中 80 ms 防抖与松手 flush 由执行端 / `sloop_ui_dsyn_flush()` 负责，页面不直接碰
 * fm1_state。
 *
 * 文本只在本文件的 `knob_text` 里格式化（ms/Hz/dB/音名走 `sloop_core_dsyn_text`）；卡内
 * 旋钮的 ±1 / 拖动值与 dSYN 布局表同源。
 *
 * 线程：build/update/tap/forget 在 LVGL 锁内（ui.c）；`sloop_ui_dsyn_*` 键盘路由在输入
 * 任务上下文，不取 LVGL 锁（只写状态层/页内局部态，控件由 30ms 定时器刷新）。状态文本
 * 跨任务读写走同一临界区（与旧 DSYN 页同纪律）。
 */
#include "page_dsyn.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "bsp/m5stack_tab5.h"
#include "freertos/FreeRTOS.h"
#include "dsyn_layout.h"
#include "knob.h"
#include "knob_math.h"
#include "param_ids.h"
#include "sloop_core.h"
#include "sloop_store.h"
#include "text_input.h"
#include "theme.h"
#include "view.h"

/* ---------------------------------------------------------------- 页内状态 --- */
enum {
    ACT_NONE = 0xFF,
    ACT_SET = 0,
    ACT_STORE,
    ACT_USE,
    ACT_COPY,
    ACT_RESET,
    ACT_NAME,
    ACT_LANE,
};

enum { A_STORE = 0, A_USE, A_NAME, A_FROM, A_COPY, A_COUNT };
enum { RESULT_OK = 0, RESULT_ERR = 1, RESULT_LOCAL_ONLY = 2, RESULT_PENDING = 3 };

static lv_obj_t *s_title;
static lv_obj_t *s_kit_chip;
static lv_obj_t *s_name;
static lv_obj_t *s_reset;
static lv_obj_t *s_status;
static lv_obj_t *s_action;
static lv_obj_t *s_cards[DSYN_LAYOUT_CARDS];
static lv_obj_t *s_pads;

static lv_style_t s_st_chip;
static lv_style_t s_st_chip_on;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_focus;             /* 扁平旋钮下标 0..26（跨组重建保留） */
static char s_status_text[64];      /* 屏幕状态行（console TAP 同源） */
static char s_status_echo[64];      /* console TAP 回显专用（REPL 任务） */

static uint8_t s_act = ACT_NONE;
static uint8_t s_result = RESULT_OK;
static uint8_t s_synth_status = 0;
static bool s_action_companion;     /* 最近一次动作发生在 COMPANION（Store 的结果读 rc） */
static uint8_t s_factory;           /* From <工厂 kit> 的当前选择 */

/* 最近一拍读到的 kit（页面只读 sloop_ui_dsyn_*；LOCAL/COMPANION 同一形状）。 */
static EXT_RAM_BSS_ATTR sloop_dsyn_kit_t s_kit;
static bool s_kit_valid;
static uint8_t s_shown_kit = 0xFF;
static uint8_t s_chip_kit_shown = 0xFF;
static uint8_t s_shown_lane = 0xFF;
static int16_t s_values[DSYN_LAYOUT_KNOBS];
static sloop_desc_t s_desc[DSYN_LAYOUT_KNOBS];

/* 手势 */
static int8_t s_press_flat = -1;
static int8_t s_drag_flat = -1;
static bool s_drag_moved;
static int32_t s_anchor_deg;
static int16_t s_anchor_value;
static uint8_t s_anchor_kit, s_anchor_lane;

/* 脏检查 */
static uint32_t s_sig;
static bool s_sig_valid;
static char s_name_shown[12];
static char s_status_shown[64];
static uint32_t s_status_color_shown = 0xFFFFFFFFu;
static uint8_t s_focus_shown = 0xFF;

/* ZOOM 大读数（屏幕层懒建）：合成一个不建对象的 knob_t。 */
static knob_t s_zoom;

/* ---------------------------------------------------------------- 小工具 --- */
static void status_publish(void);

static lv_obj_t *make_plain(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (obj != NULL) {
        lv_obj_remove_style_all(obj);
        lv_obj_set_scrollable(obj, false);
    }
    return obj;
}

static bool rect_hit(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static uint8_t focus_get(void)
{
    portENTER_CRITICAL(&s_mux);
    uint8_t f = s_focus;
    portEXIT_CRITICAL(&s_mux);
    return f < DSYN_LAYOUT_KNOBS ? f : 0u;
}

static void focus_set(uint8_t flat)
{
    if (flat >= DSYN_LAYOUT_KNOBS) return;
    portENTER_CRITICAL(&s_mux);
    s_focus = flat;
    portEXIT_CRITICAL(&s_mux);
}

/* console `UI DSYN PAGE/KNOB` 在 REPL 任务里调页面函数；`lv_inv_area` 会派发
 * `LV_EVENT_INVALIDATE_AREA`（全局事件链上 push 栈事件），不持 LVGL 锁跨任务调用会把
 * 两个任务的事件链交织成环（`lv_event_mark_deleted` 死循环）。锁是递归的：UI 定时器 /
 * 物理触摸已持锁时这里是空操作。 */
static void invalidate_card(uint8_t card)
{
    if (card >= DSYN_LAYOUT_CARDS || s_cards[card] == NULL) return;
    if (!bsp_display_lock(1000)) return;
    lv_obj_invalidate(s_cards[card]);
    bsp_display_unlock();
}

static void status_store(const char *text)
{
    portENTER_CRITICAL(&s_mux);
    snprintf(s_status_text, sizeof(s_status_text), "%s", text);
    portEXIT_CRITICAL(&s_mux);
}

static uint8_t sel_kit(const app_state_t *st)
{
    return st->dsyn.kit < SLOOP_DSYN_KITS ? st->dsyn.kit : 0u;
}

static uint8_t sel_lane(const app_state_t *st)
{
    return st->dsyn.lane < SLOOP_DSYN_LANES ? st->dsyn.lane : 0u;
}

/* ------------------------------------------------------------ 值/写路径 --- */
static int16_t decode_value(uint8_t flat)
{
    if (flat >= DSYN_LAYOUT_KNOBS || !s_kit_valid) return 0;
    const dsyn_layout_knob_t *k = &k_dsyn_layout_knobs[flat];
    uint8_t lane = s_shown_lane < SLOOP_DSYN_LANES ? s_shown_lane : 0u;
    const uint8_t *snd = s_kit.sound[lane];
    switch (k->kind) {
    case DSYN_LAYOUT_CRUSH: return (int16_t)(s_kit.crush & 0x0F);
    case DSYN_LAYOUT_SH: return (int16_t)((s_kit.crush >> 4) & 0x0F);
    case DSYN_LAYOUT_FLT: return (int16_t)(sloop_dsyn_field_from_sound(snd, SLOOP_DSYN_FLT_MODE) & 3);
    case DSYN_LAYOUT_ALL:
        return (sloop_dsyn_field_from_sound(snd, SLOOP_DSYN_FLT_MODE) & 4) ? 1 : 0;
    default: {
        int16_t v = sloop_dsyn_field_from_sound(snd, k->field);
        return v == SLOOP_DSYN_INVALID ? 0 : v;
    }
    }
}

static void values_refresh(void)
{
    for (uint8_t i = 0; i < DSYN_LAYOUT_KNOBS; i++) s_values[i] = decode_value(i);
}

/* 选择变了、页面还没跑到下一拍：把镜像切到当前 kit/lane（写路径与键盘调值共用）。 */
static void mirror_sync(void)
{
    app_state_t cur;
    state_get_copy(&cur);
    uint8_t kit = sel_kit(&cur);
    uint8_t lane = sel_lane(&cur);
    if (kit == s_shown_kit && lane == s_shown_lane) return;
    s_shown_kit = kit;
    s_shown_lane = lane;
    if (sloop_ui_dsyn_copy(kit, &s_kit)) s_kit_valid = true;
    values_refresh();
}

/* 把焦点旋钮写到 want（值域/位组合由 dsyn_layout_compose 决定）；返回写后本页镜像。 */
static int16_t knob_write(uint8_t flat, int16_t want, bool render)
{
    if (flat >= DSYN_LAYOUT_KNOBS) return 0;
    const dsyn_layout_knob_t *k = &k_dsyn_layout_knobs[flat];
    mirror_sync();
    uint8_t kit = s_shown_kit < SLOOP_DSYN_KITS ? s_shown_kit : 0u;
    uint8_t lane = s_shown_lane < SLOOP_DSYN_LANES ? s_shown_lane : 0u;
    int16_t flt = s_kit_valid
                      ? sloop_dsyn_field_from_sound(s_kit.sound[lane], SLOOP_DSYN_FLT_MODE)
                      : 0;
    dsyn_layout_cmd_t c;
    dsyn_layout_compose(flat, flt, s_kit_valid ? s_kit.crush : 0u, want, &c);

    edit_cmd_t cmd = {0};
    if (c.cmd == 1u) {
        cmd.type = CMD_DSYN_CRUSH;
        cmd.a = kit;
        cmd.v = c.crush;
    } else {
        cmd.type = CMD_DSYN_SET;
        cmd.a = kit;
        cmd.b = lane;
        cmd.n = c.field;
        cmd.v = (uint16_t)c.value;
    }
    s_act = ACT_SET;
    s_action_companion = sloop_ui_companion();
    bool applied = state_apply(&cmd);
    app_state_t st;
    state_get_copy(&st);
    s_synth_status = st.synth_status;
    s_result = applied ? RESULT_OK : RESULT_ERR;

    /* 本页镜像：LOCAL 的投影与 COMPANION 的 fm1 缓存都由命令同步更新；这里先按纯函数
     * 改一份，拖动/键盘的下一拍不会看到旧值（守卫：只有值真的落在本控件值域内才改）。 */
    if (s_kit_valid) {
        if (c.cmd == 1u) {
            s_kit.crush = c.crush;
        } else {
            (void)sloop_dsyn_write_field(s_kit.sound[lane], c.field, c.value);
        }
        values_refresh();
    }
    status_publish();
    if (render) {
        invalidate_card(k->card);
    }
    return s_values[flat];
}

static void dsyn_select(uint8_t kit, uint8_t lane)
{
    state_set_dsyn_select(kit, lane);
    s_act = ACT_NONE;
    s_result = RESULT_OK;
}

static void after_apply(bool applied)
{
    app_state_t st;
    state_get_copy(&st);
    s_synth_status = st.synth_status;
    s_result = applied ? RESULT_OK : RESULT_ERR;
    s_action_companion = sloop_ui_companion();
    status_publish();
}

static void act_store(void)
{
    s_act = ACT_STORE;
    edit_cmd_t cmd = {.type = CMD_DSYN_STORE};
    after_apply(state_apply(&cmd));
}

static void act_use(void)
{
    s_act = ACT_USE;
    uint8_t kit = s_shown_kit < SLOOP_DSYN_KITS ? s_shown_kit : 0u;
    sloop_desc_t d;
    int32_t idx = -1;
    if (sloop_ui_desc_track(APP_STATE_TRACKS - 1u, L_P_E0, &d) && d.enums != NULL) {
        char want[8];
        snprintf(want, sizeof(want), "SYN%u", (unsigned)(kit + 1u));
        for (uint8_t i = 0; i < d.enum_count; i++) {
            if (d.enums[i] != NULL && strcmp(d.enums[i], want) == 0) {
                idx = i;
                break;
            }
        }
    }
    bool ok = false;
    if (idx >= 0) {
        edit_cmd_t sel = {.type = CMD_SELECT_TRACK, .a = APP_STATE_TRACKS - 1u};
        (void)state_apply(&sel);
        edit_cmd_t set = {.type = CMD_SET_PARAM, .a = APP_STATE_TRACKS - 1u, .b = L_P_E0,
                          .v = (uint16_t)(d.min + idx)};
        ok = state_apply(&set);
    }
    after_apply(ok);
}

static void act_copy(void)
{
    s_act = ACT_COPY;
    uint8_t kit = s_shown_kit < SLOOP_DSYN_KITS ? s_shown_kit : 0u;
    edit_cmd_t cmd = {.type = CMD_DSYN_LOAD_KIT, .a = kit, .b = s_factory};
    after_apply(state_apply(&cmd));
}

static void act_reset(void)
{
    s_act = ACT_RESET;
    if (sloop_ui_companion()) {
        s_result = RESULT_LOCAL_ONLY;
        s_action_companion = true;
        status_publish();
        return;
    }
    uint8_t kit = s_shown_kit < SLOOP_DSYN_KITS ? s_shown_kit : 0u;
    uint8_t lane = s_shown_lane < SLOOP_DSYN_LANES ? s_shown_lane : 0u;
    uint8_t src = s_kit_valid && s_kit.src < SLOOP_DSYN_FACTORY_KITS ? s_kit.src : 0u;
    edit_cmd_t cmd = {.type = CMD_DSYN_RESET_LANE, .a = kit, .b = lane, .v = src};
    after_apply(state_apply(&cmd));
}

static void act_name_open(void)
{
    s_act = ACT_NAME;
    s_result = RESULT_PENDING;
    s_action_companion = sloop_ui_companion();
    (void)sloop_ui_text_open("KIT NAME", s_kit_valid ? s_kit.name : "", SLOOP_DSYN_NAME,
                             SLOOP_TEXT_CHARSET_NAME);
    status_publish();
}

static void act_lane(uint8_t lane)
{
    uint8_t kit = s_shown_kit < SLOOP_DSYN_KITS ? s_shown_kit : 0u;
    dsyn_select(kit, lane);
    edit_cmd_t cmd = {.type = CMD_DSYN_AUDITION, .a = kit, .b = lane, .v = 100};
    after_apply(state_apply(&cmd));
    s_act = ACT_LANE;
    status_publish();
}

static bool action_rect(uint8_t i, int16_t *x, int16_t *y, int16_t *w, int16_t *h)
{
    switch (i) {
    case A_STORE: *x = DSYN_STORE_X; *y = DSYN_BTN_Y; *w = DSYN_STORE_W; *h = DSYN_BTN_H; return true;
    case A_USE: *x = DSYN_USE_X; *y = DSYN_BTN_Y; *w = DSYN_USE_W; *h = DSYN_BTN_H; return true;
    case A_NAME: *x = DSYN_EDITNAME_X; *y = DSYN_BTN_Y; *w = DSYN_EDITNAME_W; *h = DSYN_BTN_H; return true;
    case A_FROM: *x = DSYN_FROM_X; *y = DSYN_BTN_Y; *w = DSYN_FROM_W; *h = DSYN_BTN_H; return true;
    case A_COPY: *x = DSYN_COPY_X; *y = DSYN_BTN_Y; *w = DSYN_COPY_W; *h = DSYN_BTN_H; return true;
    default: return false;
    }
}

/* ------------------------------------------------------------ 状态行文本 --- */
static void status_compose(char *buf, size_t n)
{
    uint8_t act = s_act;
    bool dirty = sloop_ui_dsyn_dirty();
    const char *mark = dirty ? " DIRTY" : "";
    const bool companion = s_action_companion;
    switch (act) {
    case ACT_SET:
        if (companion) {
            snprintf(buf, n, "%s%s", s_result == RESULT_OK ? "EDIT OK" : "EDIT ERROR", mark);
        } else {
            (void)ui_dsyn_status_text(buf, n, UI_DSYN_ACT_SET, s_synth_status, dirty,
                                      sloop_store_ready());
        }
        break;
    case ACT_STORE:
        if (sloop_ui_dsyn_busy()) {
            snprintf(buf, n, "STORING%s", mark);
        } else if (companion) {
            uint8_t rc = sloop_ui_dsyn_rc();
            if (rc == 0u) snprintf(buf, n, "STORE OK%s", mark);
            else if (rc == 3u) snprintf(buf, n, "STOP BEFORE STORE%s", mark);
            else if (rc == 4u || rc == 0xFFu) snprintf(buf, n, "STORE ERROR%s", mark);
            else snprintf(buf, n, "STORE RC %u%s", (unsigned)rc, mark);
        } else {
            (void)ui_dsyn_status_text(buf, n, UI_DSYN_ACT_STORE, s_synth_status, dirty,
                                      sloop_store_ready());
        }
        break;
    case ACT_USE: snprintf(buf, n, "%s%s", s_result == RESULT_OK ? "USE OK" : "USE ERROR", mark); break;
    case ACT_COPY: snprintf(buf, n, "%s%s", s_result == RESULT_OK ? "COPY OK" : "COPY ERROR", mark); break;
    case ACT_RESET:
        if (s_result == RESULT_LOCAL_ONLY) snprintf(buf, n, "RESET: LOCAL ONLY%s", mark);
        else snprintf(buf, n, "%s%s", s_result == RESULT_OK ? "RESET OK" : "RESET ERROR", mark);
        break;
    case ACT_NAME:
        if (s_result == RESULT_PENDING) snprintf(buf, n, "NAME: ENTER TEXT%s", mark);
        else snprintf(buf, n, "%s%s", s_result == RESULT_OK ? "NAME OK" : "NAME ERROR", mark);
        break;
    case ACT_LANE: snprintf(buf, n, "AUDITION%s", mark); break;
    default: snprintf(buf, n, "%s", dirty ? "DIRTY" : ""); break;
    }
}

static uint32_t status_color(const char *text)
{
    if (text[0] == '\0') return UI_TEXT_DIM;
    if (strstr(text, "ERROR") != NULL || strstr(text, "STOP BEFORE") != NULL ||
        strstr(text, "LOCAL ONLY") != NULL) {
        return UI_ERROR;
    }
    if (strstr(text, "OK") != NULL) return ui_track_color(1);
    return UI_ACCENT;
}

/* 动作/拖动后立刻发布状态文本（console TAP 在同一拍读；屏幕 label 由下一拍 update 落地）。
 * 可从输入任务调用：只写临界区缓冲，不碰 LVGL。 */
static void status_publish(void)
{
    char text[64];
    status_compose(text, sizeof(text));
    status_store(text);
}

/* ---------------------------------------------------------------- 自绘 --- */
static void draw_text(lv_layer_t *layer, const lv_font_t *font, uint32_t color, lv_text_align_t align,
                      const lv_area_t *area, const char *text)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.base.layer = layer;
    d.font = font;
    d.color = lv_color_hex(color);
    d.align = align;
    d.text = text;
    lv_draw_label(layer, &d, area);
}

static void draw_rect(lv_layer_t *layer, const lv_area_t *a, uint32_t bg, int32_t radius, uint32_t border,
                      int32_t border_w)
{
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.base.layer = layer;
    r.bg_color = lv_color_hex(bg);
    r.bg_opa = LV_OPA_COVER;
    r.radius = radius;
    if (border_w > 0) {
        r.border_color = lv_color_hex(border);
        r.border_width = border_w;
        r.border_opa = LV_OPA_COVER;
    }
    lv_draw_rect(layer, &r, a);
}

static void draw_ring(lv_layer_t *layer, int32_t cx, int32_t cy, uint32_t color, int32_t end_angle)
{
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.base.layer = layer;
    arc.center.x = cx;
    arc.center.y = cy;
    arc.radius = DSYN_RING_R;
    arc.width = DSYN_RING_W;
    arc.rounded = 1;
    arc.opa = LV_OPA_COVER;
    arc.start_angle = 135;
    arc.end_angle = end_angle;
    arc.color = lv_color_hex(color);
    lv_draw_arc(layer, &arc);
}

/* 卡内旋钮值文本（页面唯一格式化处；ms/Hz/dB/音名走 core 的索引表）。 */
static void knob_text(uint8_t flat, int16_t v, char *buf, size_t n)
{
    if (n == 0) return;
    buf[0] = '\0';
    const dsyn_layout_knob_t *k = &k_dsyn_layout_knobs[flat];
    switch (flat) {
    case 1: { /* PITCH：音名 + Hz（含 FINE） */
        static const char *const note[12] = {"C", "C#", "D", "D#", "E", "F",
                                             "F#", "G", "G#", "A", "A#", "B"};
        int16_t fine = s_values[2]; /* FINE 控件 */
        double hz = 440.0 * pow(2.0, ((double)v + fine / 16.0 - 69.0) / 12.0);
        if (hz >= 1000.0) snprintf(buf, n, "%s%d %.1fk", note[v % 12], v / 12 - 1, hz / 1000.0);
        else snprintf(buf, n, "%s%d %dHz", note[v % 12], v / 12 - 1, (int)(hz + 0.5));
        return;
    }
    case 2: snprintf(buf, n, "+%d /16", (int)v); return;
    case 3: snprintf(buf, n, "%d st", (int)v); return;
    case 5: /* TONE HOLD */
    case 14: /* NOISE HOLD */
        snprintf(buf, n, "%d ms", (int)v * 2);
        return;
    case 8: /* 2ND */
        if (v == 0) snprintf(buf, n, "OFF");
        else snprintf(buf, n, "x%.2f", (double)v / 32.0);
        return;
    case 12: snprintf(buf, n, "%s", v != 0 ? "ON" : "OFF"); return; /* CLAP */
    case 18: { /* FILTER 模式（低 2 位） */
        static const char *const m[4] = {"OFF", "LP", "BP", "HP"};
        snprintf(buf, n, "%s", m[v & 3]);
        return;
    }
    case 19: snprintf(buf, n, "%s", v != 0 ? "ALL" : "NOISE"); return; /* ON */
    case 21: snprintf(buf, n, "%d%%", (int)((v * 100 + 15) / 31)); return; /* RES */
    case 22: snprintf(buf, n, "%+.1f oct", (double)v / 12.6); return; /* ENV（上游 STEPS_PER_OCT） */
    case 25: /* CRUSH：v 是 0..15 的丢位数 */
        if (v != 0) snprintf(buf, n, "-%d bits", (int)v);
        else snprintf(buf, n, "OFF");
        return;
    case 26: /* S&H：v 是 0..15 的保持倍数 − 1 */
        if (v != 0) snprintf(buf, n, "1/%d", (int)v + 1);
        else snprintf(buf, n, "OFF");
        return;
    default: break;
    }
    if (sloop_core_dsyn_text(k->field, v, buf, n) > 0) return;
    if (k->field < SLOOP_DSYN_FIELDS) {
        sloop_desc_t d;
        if (sloop_core_dsyn_desc(k->field, &d)) {
            d.label = k->label;
            knob_format_value(&d, v, buf, n);
            return;
        }
    }
    snprintf(buf, n, "%d", (int)v);
}

static void card_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    uint8_t card = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (card >= DSYN_LAYOUT_CARDS) return;
    const dsyn_layout_card_t *cd = &k_dsyn_layout_cards[card];
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    draw_rect(layer, &a, UI_PANEL, 10, 0, 0);

    lv_area_t ta = {.x1 = a.x1 + 12, .y1 = a.y1 + 6, .x2 = a.x2 - 12, .y2 = a.y1 + 6 + 18};
    draw_text(layer, &lv_font_montserrat_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, &ta, cd->title);

    uint8_t first = 0;
    for (uint8_t c = 0; c < card; c++) first = (uint8_t)(first + k_dsyn_layout_cards[c].knobs);
    uint8_t focus = focus_get();
    for (uint8_t s = 0; s < cd->knobs; s++) {
        uint8_t flat = (uint8_t)(first + s);
        int16_t rx, ry, rw, rh;
        if (!dsyn_layout_knob_rect(flat, &rx, &ry, &rw, &rh)) continue;
        int32_t cell_x = a.x1 + (rx - cd->x);
        int32_t cell_y = a.y1 + (ry - cd->y);
        int32_t cx = cell_x + rw / 2;
        int32_t cy = cell_y + DSYN_RING_CY;
        const dsyn_layout_knob_t *k = &k_dsyn_layout_knobs[flat];

        if (flat == focus) {
            lv_area_t fa = {.x1 = cell_x + 2, .y1 = cell_y + 2, .x2 = cell_x + rw - 3,
                            .y2 = cell_y + rh - 3};
            draw_rect(layer, &fa, UI_PANEL, 8, UI_ACCENT, 2);
        }
        if (!s_kit_valid) {
            lv_area_t va = {.x1 = cx - rw / 2, .y1 = cy - 10, .x2 = cx + rw / 2, .y2 = cy + 10};
            draw_text(layer, &lv_font_montserrat_16, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, &va, "--");
        } else {
            draw_ring(layer, cx, cy, UI_PANEL_HI, 405);
            int32_t arc = knob_value_to_arc(&s_desc[flat], s_values[flat]);
            if (arc > 0) {
                draw_ring(layer, cx, cy, flat == focus ? UI_ACCENT : UI_TEXT_DIM,
                          135 + (arc * 270) / KNOB_ARC_RANGE);
            }
            char text[24];
            knob_text(flat, s_values[flat], text, sizeof(text));
            lv_area_t va = {.x1 = cx - rw / 2, .y1 = cy - 10, .x2 = cx + rw / 2, .y2 = cy + 10};
            draw_text(layer, &lv_font_montserrat_16, UI_TEXT, LV_TEXT_ALIGN_CENTER, &va, text);
        }
        lv_area_t na = {.x1 = cell_x, .y1 = cell_y, .x2 = cell_x + rw - 1, .y2 = cell_y + DSYN_NAME_H};
        draw_text(layer, &lv_font_montserrat_14, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, &na, k->label);
    }
}

static void action_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    draw_rect(layer, &a, UI_PANEL, 10, 0, 0);

    bool dirty = sloop_ui_dsyn_dirty();
    char banner[72];
    snprintf(banner, sizeof(banner), "%s",
             dirty ? "Not stored yet: kept in RAM until you press Store" : "Stored on the FM-1");
    lv_area_t ba = {.x1 = a.x1 + 12, .y1 = a.y1 + 8, .x2 = a.x2 - 12, .y2 = a.y1 + 8 + 18};
    draw_text(layer, &lv_font_montserrat_14, dirty ? UI_ACCENT : ui_track_color(1),
              LV_TEXT_ALIGN_LEFT, &ba, banner);

    static const char *const labels[A_COUNT] = {"Store", "Use on drum track", "", "From", "Copy"};
    char from[24];
    char fname[12];
    (void)sloop_core_dsyn_factory_name(s_factory, fname, sizeof(fname));
    snprintf(from, sizeof(from), "From %s", fname[0] != '\0' ? fname : "-");
    for (uint8_t i = 0; i < A_COUNT; i++) {
        int16_t x, y, w, h;
        if (!action_rect(i, &x, &y, &w, &h)) continue;
        lv_area_t r = {.x1 = a.x1 + x, .y1 = a.y1 + y, .x2 = a.x1 + x + w - 1, .y2 = a.y1 + y + h - 1};
        bool accent = (i == A_STORE);
        draw_rect(layer, &r, accent ? UI_ACCENT : UI_PANEL_HI, 8, accent ? UI_ACCENT : UI_TEXT_DIM, 1);
        const char *text = labels[i];
        if (i == A_NAME) text = s_kit_valid ? s_kit.name : "--";
        else if (i == A_FROM) text = from;
        lv_area_t ta = {.x1 = r.x1 + 4, .y1 = r.y1 + 7, .x2 = r.x2 - 4, .y2 = r.y2};
        draw_text(layer, &lv_font_montserrat_16, accent ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, &ta,
                  text);
    }
    lv_area_t ha = {.x1 = a.x1 + 12, .y1 = a.y1 + 72, .x2 = a.x2 - 12, .y2 = a.y1 + 96};
    draw_text(layer, &lv_font_montserrat_14, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, &ha,
              "Every change plays at once. Store keeps SYN1-SYN4 in flash with the settings "
              "(stop the song first).");
}

static void pads_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    uint8_t lane = s_shown_lane < DSYN_LAYOUT_LANES ? s_shown_lane : 0u;
    for (uint8_t i = 0; i < DSYN_LAYOUT_LANES; i++) {
        lv_area_t r = {.x1 = a.x1 + i * DSYN_PAD_PITCH, .y1 = a.y1,
                       .x2 = a.x1 + i * DSYN_PAD_PITCH + DSYN_PAD_W - 1, .y2 = a.y2};
        bool on = i == lane;
        draw_rect(layer, &r, on ? UI_ACCENT : UI_PANEL_HI, 8, on ? UI_ACCENT : UI_TEXT_DIM, 1);
        lv_area_t ta = {.x1 = r.x1 + 2, .y1 = r.y1 + 8, .x2 = r.x2 - 2, .y2 = r.y2 - 2};
        draw_text(layer, &lv_font_montserrat_14, on ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, &ta,
                  k_dsyn_lane_names[i]);
    }
}

/* ---------------------------------------------------------------- 手势 --- */
static void card_press(uint8_t card, int32_t px, int32_t py)
{
    s_press_flat = -1;
    s_drag_flat = -1;
    s_drag_moved = false;
    int16_t flat = dsyn_layout_knob_at((int16_t)px, (int16_t)py);
    if (flat < 0 || dsyn_layout_card_of((uint8_t)flat) != card) return;
    s_press_flat = (int8_t)flat;
    focus_set((uint8_t)flat);
    int16_t cx, cy;
    if (!dsyn_layout_knob_center((uint8_t)flat, &cx, &cy)) return;
    if (!dsyn_layout_ring_hit(px - cx, py - cy) || !s_kit_valid) {
        if (s_cards[card] != NULL) lv_obj_invalidate(s_cards[card]);
        return;
    }
    s_anchor_deg = (int32_t)lv_atan2(py - cy, px - cx);
    s_anchor_value = s_values[flat];
    s_anchor_kit = s_shown_kit;
    s_anchor_lane = s_shown_lane;
    s_drag_flat = (int8_t)flat;
    if (s_cards[card] != NULL) lv_obj_invalidate(s_cards[card]);
}

static void card_move(int32_t px, int32_t py)
{
    if (s_drag_flat < 0 || !s_kit_valid) return;
    app_state_t cur;
    state_get_copy(&cur);
    if (s_anchor_kit != sel_kit(&cur) || s_anchor_lane != sel_lane(&cur)) {
        s_drag_flat = -1;
        return;
    }
    int16_t cx, cy;
    if (!dsyn_layout_knob_center((uint8_t)s_drag_flat, &cx, &cy)) return;
    if (!dsyn_layout_ring_hit(px - cx, py - cy)) return;
    int32_t delta = knob_angle_delta(s_anchor_deg, (int32_t)lv_atan2(py - cy, px - cx));
    int16_t v = knob_drag_value(&s_desc[s_drag_flat], s_anchor_value, delta);
    if (v == s_values[s_drag_flat]) return;
    s_drag_moved = true;
    (void)knob_write((uint8_t)s_drag_flat, v, true);
}

static void card_release(void)
{
    if (s_drag_flat >= 0) sloop_ui_dsyn_flush();
    s_drag_flat = -1;
    s_press_flat = -1;
    s_drag_moved = false;
}

/* 指针点在页面区相对坐标。 */
static void event_page_point(lv_event_t *e, int32_t *x, int32_t *y)
{
    lv_indev_t *indev = lv_indev_active();
    *x = 0;
    *y = 0;
    if (indev == NULL) {
        lv_area_t a;
        lv_obj_get_coords(lv_event_get_target_obj(e), &a);
        *x = a.x1 + 1;
        *y = a.y1 + 1 - UI_TAB_BAR_H;
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    *x = p.x;
    *y = p.y - UI_TAB_BAR_H;
}

static void card_event_cb(lv_event_t *e)
{
    uint8_t card = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    int32_t x, y;
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: card_draw(e); break;
    case LV_EVENT_PRESSED:
        event_page_point(e, &x, &y);
        card_press(card, x, y);
        break;
    case LV_EVENT_PRESSING:
        event_page_point(e, &x, &y);
        card_move(x, y);
        break;
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST: card_release(); break;
    case LV_EVENT_CLICKED:
        if (!s_drag_moved && s_press_flat >= 0) focus_set((uint8_t)s_press_flat);
        break;
    default: break;
    }
}

static void action_exec(uint8_t i)
{
    switch (i) {
    case A_STORE: act_store(); break;
    case A_USE: act_use(); break;
    case A_NAME: act_name_open(); break;
    case A_FROM:
        s_factory = (uint8_t)((s_factory + 1u) % SLOOP_DSYN_FACTORY_KITS);
        s_act = ACT_COPY;
        s_result = RESULT_OK;
        status_publish();
        break;
    case A_COPY: act_copy(); break;
    default: break;
    }
    if (s_action != NULL) lv_obj_invalidate(s_action);
}

static void action_event_cb(lv_event_t *e)
{
    int32_t x, y;
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: action_draw(e); break;
    case LV_EVENT_CLICKED:
        event_page_point(e, &x, &y);
        for (uint8_t i = 0; i < A_COUNT; i++) {
            int16_t rx, ry, rw, rh;
            if (!action_rect(i, &rx, &ry, &rw, &rh)) continue;
            if (rect_hit(x, y, DSYN_ACTION_X + rx, DSYN_ACTION_Y + ry, rw, rh)) {
                action_exec(i);
                break;
            }
        }
        break;
    default: break;
    }
}

static void pads_event_cb(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: pads_draw(e); break;
    case LV_EVENT_PRESSED: {
        int32_t x, y;
        event_page_point(e, &x, &y);
        if (y >= DSYN_PADS_Y && y < DSYN_PADS_Y + DSYN_PADS_H && x >= DSYN_PADS_X &&
            x < DSYN_PADS_X + DSYN_LAYOUT_LANES * DSYN_PAD_PITCH) {
            uint8_t lane = (uint8_t)((x - DSYN_PADS_X) / DSYN_PAD_PITCH);
            if (lane < DSYN_LAYOUT_LANES) act_lane(lane);
        }
        break;
    }
    default: break;
    }
}

static void kit_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    app_state_t st;
    state_get_copy(&st);
    uint8_t kit = (uint8_t)((sel_kit(&st) + 1u) % SLOOP_DSYN_KITS);
    dsyn_select(kit, sel_lane(&st));
    if (s_kit_chip != NULL) lv_obj_invalidate(s_kit_chip);
}

static void reset_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    act_reset();
    if (s_status != NULL) lv_obj_invalidate(s_status);
}

/* ---------------------------------------------------------------- 构建 --- */
static void styles_init(void)
{
    static bool done;
    if (done) return;
    done = true;
    lv_style_init(&s_st_chip);
    lv_style_set_radius(&s_st_chip, 10);
    lv_style_set_bg_opa(&s_st_chip, LV_OPA_COVER);
    lv_style_set_bg_color(&s_st_chip, lv_color_hex(UI_PANEL_HI));
    lv_style_set_text_font(&s_st_chip, &lv_font_montserrat_16);
    lv_style_set_text_color(&s_st_chip, lv_color_hex(UI_TEXT));
    lv_style_set_text_align(&s_st_chip, LV_TEXT_ALIGN_CENTER);
    lv_style_set_pad_top(&s_st_chip, 6);

    lv_style_init(&s_st_chip_on);
    lv_style_set_bg_color(&s_st_chip_on, lv_color_hex(UI_ACCENT));
    lv_style_set_text_color(&s_st_chip_on, lv_color_hex(UI_BG));
}

static lv_obj_t *make_chip(lv_obj_t *parent, int16_t x, int16_t y, int16_t w, int16_t h,
                           const char *text, lv_event_cb_t cb)
{
    lv_obj_t *chip = lv_label_create(parent);
    if (chip == NULL) return NULL;
    lv_obj_set_clickable(chip, true);
    lv_obj_set_pos(chip, x, y);
    lv_obj_set_size(chip, w, h);
    lv_obj_add_style(chip, &s_st_chip, 0);
    lv_label_set_text(chip, text);
    if (cb != NULL) lv_obj_add_event_cb(chip, cb, LV_EVENT_CLICKED, NULL);
    return chip;
}

static void descs_init(void)
{
    for (uint8_t i = 0; i < DSYN_LAYOUT_KNOBS; i++) {
        const dsyn_layout_knob_t *k = &k_dsyn_layout_knobs[i];
        sloop_desc_t d = {"?", NULL, SLOOP_DESC_FMT_INT, 0, 1, 0, NULL, 0};
        if (k->kind == DSYN_LAYOUT_FIELD && k->field < SLOOP_DSYN_FIELDS) {
            sloop_core_dsyn_desc(k->field, &d);
        }
        d.label = k->label;
        d.min = k->min;
        d.max = k->max;
        d.fmt = SLOOP_DESC_FMT_INT;
        d.enums = NULL;
        d.enum_count = 0;
        if (k->field == SLOOP_DSYN_WAVE) {
            static const char *const w[] = {"OFF", "SINE", "TRI", "SQR", "FM", "BELL"};
            d.fmt = SLOOP_DESC_FMT_ENUM;
            d.enums = w;
            d.enum_count = 6;
        } else if (k->field == SLOOP_DSYN_SRC) {
            static const char *const w[] = {"OFF", "WHITE", "METAL", "CYM", "CHIP"};
            d.fmt = SLOOP_DESC_FMT_ENUM;
            d.enums = w;
            d.enum_count = 5;
        } else if (k->kind == DSYN_LAYOUT_FLT) {
            static const char *const w[] = {"OFF", "LP", "BP", "HP"};
            d.fmt = SLOOP_DESC_FMT_ENUM;
            d.enums = w;
            d.enum_count = 4;
        } else if (k->kind == DSYN_LAYOUT_ALL) {
            static const char *const w[] = {"NOISE", "ALL"};
            d.fmt = SLOOP_DESC_FMT_ENUM;
            d.enums = w;
            d.enum_count = 2;
        }
        s_desc[i] = d;
    }
}

lv_obj_t *page_dsyn_build(lv_obj_t *parent)
{
    if (parent == NULL) return NULL;
    styles_init();
    descs_init();
    memset(s_cards, 0, sizeof(s_cards));
    s_action = NULL;
    s_pads = NULL;
    s_title = s_kit_chip = s_name = s_reset = s_status = NULL;
    s_kit_valid = false;
    s_shown_kit = 0xFF;
    s_chip_kit_shown = 0xFF;
    s_shown_lane = 0xFF;
    s_factory = 0;
    s_sig_valid = false;
    s_focus_shown = 0xFF;
    s_name_shown[0] = '\0';
    s_status_shown[0] = '\0';
    s_status_color_shown = 0xFFFFFFFFu;
    s_act = ACT_NONE;
    s_result = RESULT_OK;
    s_press_flat = -1;
    s_drag_flat = -1;
    s_drag_moved = false;
    status_store("");

    s_title = lv_label_create(parent);
    UI_BUILD_CHECK(s_title);
    lv_obj_set_pos(s_title, DSYN_TITLE_X, DSYN_HEAD_Y);
    lv_obj_set_size(s_title, DSYN_TITLE_W, DSYN_HEAD_H);
    lv_obj_set_style_text_font(s_title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_title, lv_color_hex(UI_TEXT), 0);
    lv_obj_set_style_pad_top(s_title, 4, 0);
    lv_label_set_text(s_title, "Drum synth");

    s_kit_chip = make_chip(parent, DSYN_KIT_X, DSYN_HEAD_Y, DSYN_KIT_W, DSYN_HEAD_H, "SYN1 v", kit_cb);
    UI_BUILD_CHECK(s_kit_chip);
    lv_label_set_text_fmt(s_kit_chip, "SYN1 %s", LV_SYMBOL_DOWN);

    s_name = lv_label_create(parent);
    UI_BUILD_CHECK(s_name);
    lv_obj_set_pos(s_name, DSYN_NAME_X, DSYN_HEAD_Y);
    lv_obj_set_size(s_name, DSYN_NAME_W, DSYN_HEAD_H);
    lv_obj_set_style_text_font(s_name, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_name, lv_color_hex(UI_TEXT), 0);
    lv_obj_set_style_pad_top(s_name, 6, 0);
    lv_label_set_text(s_name, "--");

    s_reset = make_chip(parent, DSYN_RESET_X, DSYN_HEAD_Y, DSYN_RESET_W, DSYN_HEAD_H, "Reset", reset_cb);
    UI_BUILD_CHECK(s_reset);

    s_status = lv_label_create(parent);
    UI_BUILD_CHECK(s_status);
    lv_obj_set_pos(s_status, DSYN_STATUS_X, DSYN_HEAD_Y);
    lv_obj_set_size(s_status, DSYN_STATUS_W, DSYN_HEAD_H);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(UI_TEXT_DIM), 0);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_pad_top(s_status, 6, 0);
    lv_label_set_text(s_status, "");

    s_action = make_plain(parent);
    UI_BUILD_CHECK(s_action);
    lv_obj_set_pos(s_action, DSYN_ACTION_X, DSYN_ACTION_Y);
    lv_obj_set_size(s_action, DSYN_ACTION_W, DSYN_ACTION_H);
    lv_obj_set_clickable(s_action, true);
    lv_obj_add_event_cb(s_action, action_event_cb, LV_EVENT_ALL, NULL);

    for (uint8_t c = 0; c < DSYN_LAYOUT_CARDS; c++) {
        const dsyn_layout_card_t *cd = &k_dsyn_layout_cards[c];
        lv_obj_t *card = make_plain(parent);
        UI_BUILD_CHECK(card);
        s_cards[c] = card;
        lv_obj_set_pos(card, cd->x, cd->y);
        lv_obj_set_size(card, cd->w, cd->h);
        lv_obj_set_clickable(card, true);
        lv_obj_add_event_cb(card, card_event_cb, LV_EVENT_ALL, (void *)(uintptr_t)c);
    }

    s_pads = make_plain(parent);
    UI_BUILD_CHECK(s_pads);
    lv_obj_set_pos(s_pads, DSYN_PADS_X, DSYN_PADS_Y);
    lv_obj_set_size(s_pads, DSYN_LAYOUT_LANES * DSYN_PAD_PITCH, DSYN_PADS_H);
    lv_obj_set_clickable(s_pads, true);
    lv_obj_add_event_cb(s_pads, pads_event_cb, LV_EVENT_ALL, NULL);

    return parent;
}

/* ---------------------------------------------------------------- 刷新 --- */
static void kit_labels_update(const app_state_t *st)
{
    uint8_t kit = sel_kit(st);
    if (s_kit_chip != NULL && kit != s_chip_kit_shown) {
        s_chip_kit_shown = kit;
        lv_label_set_text_fmt(s_kit_chip, "SYN%u %s", (unsigned)(kit + 1u), LV_SYMBOL_DOWN);
        lv_obj_invalidate(s_kit_chip);
    }
}

static void header_labels_update(void)
{
    const char *name = s_kit_valid ? s_kit.name : "--";
    if (strcmp(name, s_name_shown) != 0 && s_name != NULL) {
        snprintf(s_name_shown, sizeof(s_name_shown), "%s", name);
        lv_label_set_text(s_name, s_name_shown);
    }
}

static void status_update(const app_state_t *st)
{
    (void)st;
    char text[64];
    status_compose(text, sizeof(text));
    uint32_t color = status_color(text);
    bool text_changed = strcmp(text, s_status_shown) != 0;
    if (text_changed) {
        snprintf(s_status_shown, sizeof(s_status_shown), "%s", text);
        if (s_status != NULL) lv_label_set_text(s_status, s_status_shown);
        status_store(text);
    }
    if (s_status != NULL && (text_changed || color != s_status_color_shown)) {
        s_status_color_shown = color;
        lv_obj_set_style_text_color(s_status, lv_color_hex(color), 0);
    }
}

static uint32_t sig_compute(const char *status)
{
    uint32_t h = 2166136261u;
    const uint8_t *p = (const uint8_t *)s_values;
    for (size_t i = 0; i < sizeof(s_values); i++) h = (h ^ p[i]) * 16777619u;
    h = (h ^ s_shown_kit) * 16777619u;
    h = (h ^ s_shown_lane) * 16777619u;
    h = (h ^ focus_get()) * 16777619u;
    h = (h ^ s_kit.crush) * 16777619u;
    h = (h ^ (s_kit_valid ? 1u : 0u)) * 16777619u;
    h = (h ^ s_factory) * 16777619u;
    h = (h ^ (sloop_ui_dsyn_dirty() ? 1u : 0u)) * 16777619u;
    for (const char *q = status; *q != '\0'; q++) h = (h ^ (uint8_t)*q) * 16777619u;
    return h;
}

void page_dsyn_update(const app_state_t *st)
{
    if (st == NULL || s_action == NULL) return;

    /* 文本模态确认：name → head（LOCAL 置 dsu_dirty；COMPANION 下发 part 16）。 */
    char text[SLOOP_UI_TEXT_MAX + 1];
    if (sloop_ui_text_poll(text, sizeof(text))) {
        s_act = ACT_NAME;
        edit_cmd_t cmd = {.type = CMD_DSYN_HEAD, .a = sel_kit(st), .b = s_kit.crush,
                          .n = s_kit.src, .p = text};
        after_apply(state_apply(&cmd));
        if (s_kit_valid) snprintf(s_kit.name, sizeof(s_kit.name), "%.8s", text);
    } else if (s_act == ACT_NAME && s_result == RESULT_PENDING && !sloop_ui_text_active()) {
        s_act = ACT_NONE; /* 模态被取消：不把「等待输入」留在状态行 */
        s_result = RESULT_OK;
        status_publish();
    }

    uint8_t kit = sel_kit(st);
    uint8_t lane = sel_lane(st);
    bool kit_changed = kit != s_shown_kit;
    s_shown_kit = kit;
    s_shown_lane = lane;
    if (kit_changed) s_factory = 0;

    bool got = sloop_ui_dsyn_copy(kit, &s_kit);
    if (got) {
        if (kit_changed || s_factory == 0xFFu) s_factory = s_kit.src;
        s_kit_valid = true;
    } else if (kit_changed) {
        s_kit_valid = false;
        memset(&s_kit, 0, sizeof(s_kit));
    }
    if (s_factory >= SLOOP_DSYN_FACTORY_KITS) s_factory = 0;
    values_refresh();

    kit_labels_update(st);
    header_labels_update();
    status_update(st);

    uint32_t sig = sig_compute(s_status_shown);
    if (!s_sig_valid || sig != s_sig) {
        s_sig = sig;
        s_sig_valid = true;
        for (uint8_t c = 0; c < DSYN_LAYOUT_CARDS; c++) {
            if (s_cards[c] != NULL) lv_obj_invalidate(s_cards[c]);
        }
        if (s_action != NULL) lv_obj_invalidate(s_action);
        if (s_pads != NULL) lv_obj_invalidate(s_pads);
    }
    if (focus_get() != s_focus_shown) s_focus_shown = focus_get();

    /* ZOOM 大读数：合成一个不建对象的 knob_t（键盘焦点在输入任务里也会变）。 */
    uint8_t f = focus_get();
    s_zoom.desc = s_desc[f];
    s_zoom.value = s_values[f];
    s_zoom.shown = s_kit_valid;
    s_zoom.locked = !s_kit_valid;
    sloop_ui_zoom_knob(&s_zoom);
}

void page_dsyn_forget(void)
{
    memset(s_cards, 0, sizeof(s_cards));
    s_title = s_kit_chip = s_name = s_reset = s_status = NULL;
    s_action = s_pads = NULL;
    s_sig_valid = false;
    s_chip_kit_shown = 0xFF;
    s_focus_shown = 0xFF;
    s_name_shown[0] = '\0';
    s_status_shown[0] = '\0';
    s_status_color_shown = 0xFFFFFFFFu;
    s_press_flat = -1;
    s_drag_flat = -1;
    s_drag_moved = false;
    status_store("");
}

/* ---------------------------------------------------------------- TAP --- */
static void out_sel(sloop_tap_result_t *out, uint8_t kit, uint8_t lane, uint8_t card, int16_t flat)
{
    if (out == NULL) return;
    out->kind = SLOOP_TAP_DSYN_SEL;
    out->a = kit;
    out->b = lane;
    out->d = (int8_t)card;
    out->v = flat;
    out->kit = kit;
    out->lane = lane;
}

static void out_action(sloop_tap_result_t *out, uint8_t act, uint8_t kit, uint8_t lane, int16_t value,
                       uint8_t err)
{
    if (out == NULL) return;
    out->kind = SLOOP_TAP_DSYN_ACTION;
    out->a = act;
    out->b = kit;
    out->d = (int8_t)lane;
    out->v = value;
    out->err = err;
    out->kit = kit;
    out->lane = lane;
}

bool page_dsyn_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    if (s_action == NULL) return false;
    app_state_t st;
    state_get_copy(&st);
    uint8_t kit = sel_kit(&st);
    uint8_t lane = sel_lane(&st);

    /* 页眉 kit chip：点击 = 下一个 USR kit（与物理触摸同一动作函数）。 */
    if (rect_hit(x, y, DSYN_KIT_X, DSYN_HEAD_Y, DSYN_KIT_W, DSYN_HEAD_H)) {
        uint8_t next = (uint8_t)((kit + 1u) % SLOOP_DSYN_KITS);
        dsyn_select(next, lane);
        out_sel(out, next, lane, 0xFFu, -1);
        return true;
    }
    if (rect_hit(x, y, DSYN_RESET_X, DSYN_HEAD_Y, DSYN_RESET_W, DSYN_HEAD_H)) {
        act_reset();
        out_action(out, SLOOP_DSYN_ACT_RESET, kit, lane,
                   s_result == RESULT_LOCAL_ONLY ? 0 : (s_result == RESULT_OK ? 1 : 0),
                   s_result == RESULT_OK ? 0u : 1u);
        return true;
    }

    /* 动作卡按钮 */
    if (rect_hit(x, y, DSYN_ACTION_X, DSYN_ACTION_Y, DSYN_ACTION_W, DSYN_ACTION_H)) {
        for (uint8_t i = 0; i < A_COUNT; i++) {
            int16_t rx, ry, rw, rh;
            if (!action_rect(i, &rx, &ry, &rw, &rh)) continue;
            if (!rect_hit(x, y, DSYN_ACTION_X + rx, DSYN_ACTION_Y + ry, rw, rh)) continue;
            switch (i) {
            case A_STORE:
                act_store();
                out_action(out, SLOOP_DSYN_ACT_STORE, kit, lane, sloop_ui_dsyn_rc(),
                           s_result == RESULT_OK ? 0u : 1u);
                return true;
            case A_USE:
                act_use();
                out_action(out, SLOOP_DSYN_ACT_USE, kit, lane, s_result == RESULT_OK ? 1 : 0,
                           s_result == RESULT_OK ? 0u : 1u);
                return true;
            case A_NAME:
                act_name_open();
                out_action(out, SLOOP_DSYN_ACT_NAME, kit, lane, (int16_t)strlen(s_kit.name), 0u);
                return true;
            case A_FROM:
                s_factory = (uint8_t)((s_factory + 1u) % SLOOP_DSYN_FACTORY_KITS);
                s_act = ACT_COPY;
                s_result = RESULT_OK;
                status_publish();
                out_action(out, SLOOP_DSYN_ACT_FROM, kit, lane, s_factory, 0u);
                if (s_action != NULL) lv_obj_invalidate(s_action);
                return true;
            case A_COPY:
                act_copy();
                out_action(out, SLOOP_DSYN_ACT_COPY, kit, lane, s_factory,
                           s_result == RESULT_OK ? 0u : 1u);
                return true;
            default: return false;
            }
        }
        return false;
    }

    /* 四张卡：旋钮命中 = 设焦点（TAP 不拖拽；拖动走 UI DSYN KNOB / 物理触摸）。 */
    int16_t flat = dsyn_layout_knob_at(x, y);
    if (flat >= 0) {
        uint8_t card = dsyn_layout_card_of((uint8_t)flat);
        focus_set((uint8_t)flat);
        out_sel(out, kit, lane, card, flat);
        for (uint8_t c = 0; c < DSYN_LAYOUT_CARDS; c++) {
            if (s_cards[c] != NULL) lv_obj_invalidate(s_cards[c]);
        }
        return true;
    }

    /* 底部 16 lane 垫：切 lane + 试听。 */
    if (y >= DSYN_PADS_Y && y < DSYN_PADS_Y + DSYN_PADS_H && x >= DSYN_PADS_X &&
        x < DSYN_PADS_X + DSYN_LAYOUT_LANES * DSYN_PAD_PITCH) {
        uint8_t nl = (uint8_t)((x - DSYN_PADS_X) / DSYN_PAD_PITCH);
        if (nl < DSYN_LAYOUT_LANES) {
            act_lane(nl);
            out_action(out, SLOOP_DSYN_ACT_LANE, kit, nl, 100,
                       s_result == RESULT_OK ? 0u : 1u);
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------- 读口 / 注入 --- */
const char *page_dsyn_status_text(void)
{
    if (s_action == NULL) return NULL;
    portENTER_CRITICAL(&s_mux);
    snprintf(s_status_echo, sizeof(s_status_echo), "%s", s_status_text);
    portEXIT_CRITICAL(&s_mux);
    return s_status_echo;
}

const char *sloop_ui_dsyn_field_name(uint8_t code)
{
    if (code == 0x80u) return "CRUSH";
    if (code == 0x81u) return "S&H";
    if (code >= SLOOP_DSYN_FIELDS) return NULL;
    sloop_desc_t d;
    return sloop_core_dsyn_desc(code, &d) ? d.label : NULL;
}

uint8_t sloop_ui_dsyn_page_get(void)
{
    return dsyn_layout_card_of(focus_get());
}

void sloop_ui_dsyn_page_set(uint8_t page)
{
    if (page >= DSYN_LAYOUT_CARDS) return;
    uint8_t first = 0;
    for (uint8_t c = 0; c < page; c++) first = (uint8_t)(first + k_dsyn_layout_cards[c].knobs);
    focus_set(first);
    invalidate_card(page);
}

void sloop_ui_dsyn_clear_action(void)
{
    portENTER_CRITICAL(&s_mux);
    s_act = ACT_NONE;
    portEXIT_CRITICAL(&s_mux);
}

/* `UI DSYN KNOB <flat> press|drag <dx> <dy>`：合成点 = 旋钮中心 + dx/dy，走与物理触摸
 * 相同的相对拖动换算；drag 结束即 flush（注入没有松手沿）。 */
esp_err_t page_dsyn_test_knob(uint8_t flat, int32_t dx, int32_t dy, bool press, int16_t *value)
{
    if (s_action == NULL) return ESP_ERR_INVALID_STATE;
    if (flat >= DSYN_LAYOUT_KNOBS) return ESP_ERR_INVALID_ARG;
    mirror_sync();
    if (value != NULL) *value = s_values[flat];
    if (!s_kit_valid) return ESP_ERR_NOT_FOUND;
    int16_t cx, cy;
    if (!dsyn_layout_knob_center(flat, &cx, &cy)) return ESP_ERR_NOT_FOUND;
    if (press) {
        if (!dsyn_layout_ring_hit(dx, dy)) return ESP_ERR_NOT_FOUND;
        focus_set(flat);
        s_press_flat = (int8_t)flat;
        s_drag_flat = (int8_t)flat;
        s_drag_moved = false;
        s_anchor_deg = (int32_t)lv_atan2(dy, dx);
        s_anchor_value = s_values[flat];
        s_anchor_kit = s_shown_kit;
        s_anchor_lane = s_shown_lane;
        invalidate_card(k_dsyn_layout_knobs[flat].card);
        return ESP_OK;
    }
    if (s_drag_flat != (int8_t)flat || s_anchor_kit != s_shown_kit || s_anchor_lane != s_shown_lane) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!dsyn_layout_ring_hit(dx, dy)) return ESP_ERR_NOT_FOUND;
    int32_t delta = knob_angle_delta(s_anchor_deg, (int32_t)lv_atan2(dy, dx));
    int16_t v = knob_drag_value(&s_desc[flat], s_anchor_value, delta);
    v = knob_write(flat, v, true);
    sloop_ui_dsyn_flush();
    if (value != NULL) *value = v;
    return ESP_OK;
}

/* ------------------------------------------------------- InputManager 路由 --- */
bool sloop_ui_dsyn_page_active(void)
{
    return sloop_ui_current_page() == APP_PAGE_DSYN;
}

void sloop_ui_dsyn_focus_move(int8_t delta)
{
    if (delta == 0) return;
    focus_set(dsyn_layout_flat_move(focus_get(), delta));
}

void sloop_ui_dsyn_adjust(int8_t delta)
{
    if (delta == 0) return;
    mirror_sync();
    uint8_t flat = focus_get();
    (void)knob_write(flat, (int16_t)(s_values[flat] + delta), false);
}
