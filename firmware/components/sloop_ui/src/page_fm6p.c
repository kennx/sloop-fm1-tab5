/*
 * FM6 patch 编辑页（5E-4 Task 19；版式对齐 Sloop Go 的 4.png / Fm6Screen.kt）。
 *
 * 结构（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H = 72）：
 *  - 页眉（自绘对象）：`FM6 patches` + Live/Store 芯片 + 右侧状态字（live / unsent
 *    edits / sending）+ 动作状态行。
 *  - 库条卡（自绘）：Track 三轨 chip（`1 · FM6`）转成该轨引擎名、Read from track /
 *    Send to track、Slot 下拉、Load into editor / Store in Bn / Use on track n /
 *    Erase；非 FM6 轨多一行提示 + `Switch track n to FM6`。
 *  - Voice 卡（自绘）：NAME（文本模态，10 字符）、Init/Random/Random+、算法链图
 *    （fm6_alg_layout 的 boxes/mods/fb，可点选算子）、`‹ ALG n ▾ ›`、FB/TRNSP/OKS。
 *  - 6 张算子卡（每卡 1 个对象）：`OPn` + 频率文本；三行 21 旋钮（8+8+5，第三行空位
 *    放 EG 曲线）。
 *  - LFO / PITCH EG 并排卡（7 + 8 旋钮）。
 *  - 槽菜单 / ALG 菜单各用一个全页浮层对象（隐藏时不建控件）。
 *
 * 值路径：页面持一份 155B 编辑缓冲（s_buf）。LOCAL 的 Live = 每个旋钮一条
 * `CMD_FM6_SET`（ALG 写由状态层同锁清 P_E0）；COMPANION 的 Live = 改缓冲后
 * `sloop_ui_fm6_send(track, buf, true)`（fm1_state 的 150ms 防抖）；Store 芯片 =
 * 只改缓冲，`Send` 时 LOCAL 按字段差逐条 `CMD_FM6_SET`、COMPANION
 * `sloop_ui_fm6_send(..., false)` 单发。名字写 145..154（大写、空格补齐，保留字段
 * API 的哨兵语义；LOCAL 没有写名字的 core 入口，见 deferred-issues 的 DI-37）。
 * 库条：Load/Store/Erase 走 `sloop_ui_fm6_bank_*`（LOCAL = sloop_store / COMPANION =
 * fm1_state 的 68..71）；Use = `CMD_SET_PARAM(P_E7 = slot)`；Switch = 写 P_E0 = FM6。
 *
 * 线程：build/update/tap/forget 在 LVGL 锁内（ui.c）；`sloop_ui_fm6p_*` 键盘路由在
 * 输入任务上下文，不取 LVGL 锁；console `UI FM6P` 在 REPL 任务。状态文本跨任务读写
 * 走同一临界区（与 DSYN/SONG 页同纪律）。
 */
#include "page_fm6p.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "bsp/m5stack_tab5.h"
#include "freertos/FreeRTOS.h"
#include "fm6_alg_layout.h"
#include "knob.h"
#include "knob_math.h"
#include "page_fm6p_layout.h"
#include "param_ids.h"
#include "sloop_core.h"
#include "sloop_store.h"
#include "text_input.h"
#include "theme.h"
#include "view.h"

/* ---------------------------------------------------------------- 页内状态 --- */
enum {
    F6ACT_NONE = 0xFF,
    F6ACT_EDIT = 0,
    F6ACT_READ,
    F6ACT_SEND,
    F6ACT_LOAD,
    F6ACT_STORE,
    F6ACT_USE,
    F6ACT_ERASE,
    F6ACT_SWITCH,
    F6ACT_NAME,
    F6ACT_ALG,
    F6ACT_INIT,
    F6ACT_RANDOM,
    F6ACT_TRACK,
    F6ACT_MODE,
};

#define FM6P_ALG_FIELD SLOOP_FM6_ALG_FIELD
#define FM6P_P_E0 ((uint8_t)(SLOOP_CORE_P_COUNT - 8u))
#define FM6P_P_E7 ((uint8_t)(SLOOP_CORE_P_COUNT - 8u + 7u))
#define FM6P_NAME_OFF 145u
#define FM6P_NAME_LEN 10u
#define FM6P_ENGINE_FM6 "FM6"

static lv_obj_t *s_header;
static lv_obj_t *s_lib;
static lv_obj_t *s_voice;
static lv_obj_t *s_ops[FM6P_OPS];
static lv_obj_t *s_lfo;
static lv_obj_t *s_peg;
static lv_obj_t *s_menu;

static lv_style_t s_st_panel;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_status_text[64];
static char s_status_echo[64];

/* 页内 UI 局部态（跨组页面重建保留）：选中轨 / 槽 / Live / 选中算子 / 焦点 / 菜单。 */
static uint8_t s_track;
static uint8_t s_slot;
static bool s_live = true;
static uint8_t s_op;
static uint8_t s_focus;
static uint8_t s_menu_mode; /* 0 关 / 1 槽 / 2 算法 */

/* 只读快照（PSRAM，不占 LVGL/console 栈）：`s_view` = 最近一拍传给 update 的视图
 * （绘制/命中用它取轨引擎）；`s_action_st` = LVGL 上下文动作临时副本（TAP/点击
 * 与动作函数被 LVGL 锁串行化）。页面动作在深层调用里复用同一份，避免 1.7KB 级的
 * app_state_t 多份叠在 LVGL 任务栈上（5E-4 Task 19 的 Load access fault 排查）。 */
static EXT_RAM_BSS_ATTR app_state_t s_view;
static EXT_RAM_BSS_ATTR app_state_t s_action_st;

/* 编辑缓冲（155B）。s_applied = 最近一次已下发/已应用的副本（脏 = 两者不同）。 */
static EXT_RAM_BSS_ATTR uint8_t s_buf[SLOOP_FM6_PATCH_SIZE];
static EXT_RAM_BSS_ATTR uint8_t s_applied[SLOOP_FM6_PATCH_SIZE];
static bool s_buf_valid;
static bool s_applied_valid;

static uint8_t s_act = F6ACT_NONE;
static bool s_msg_err;
static char s_msg[64];

/* 挂起（COMPANION 的 GET / PUT / 银行写）：下一拍开始轮询结果。 */
static bool s_pending_read;
static bool s_pending_send;
static bool s_pending_store;
static bool s_pending_erase;
static bool s_pending_started;
static bool s_load_started;
static uint8_t s_pending_slot; /* LOAD / STORE / ERASE 的目标槽 */
static uint8_t s_pending_load;
static uint32_t s_pending_deadline_ms;
static uint32_t s_pending_not_before_ms;

/* 手势 */
static int8_t s_drag_flat = -1;
static bool s_drag_moved;
static int32_t s_anchor_deg;
static int16_t s_anchor_value;

/* 脏检查 */
static uint32_t s_sig;
static bool s_sig_valid;

/* ZOOM 大读数（屏幕层懒建）：合成一个不建对象的 knob_t。 */
static knob_t s_zoom;

/* ---------------------------------------------------------------- 小工具 --- */
static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void say(const char *text, bool err)
{
    portENTER_CRITICAL(&s_mux);
    snprintf(s_msg, sizeof(s_msg), "%s", text);
    s_msg_err = err;
    snprintf(s_status_text, sizeof(s_status_text), "%s", text);
    portEXIT_CRITICAL(&s_mux);
}

static const char *msg_get(bool *err)
{
    portENTER_CRITICAL(&s_mux);
    snprintf(s_status_echo, sizeof(s_status_echo), "%s", s_msg);
    if (err != NULL) *err = s_msg_err;
    portEXIT_CRITICAL(&s_mux);
    return s_status_echo;
}

static uint8_t track_get(void)
{
    portENTER_CRITICAL(&s_mux);
    uint8_t t = s_track;
    portEXIT_CRITICAL(&s_mux);
    return t < 3u ? t : 0u;
}

static uint8_t slot_get(void)
{
    portENTER_CRITICAL(&s_mux);
    uint8_t s = s_slot;
    portEXIT_CRITICAL(&s_mux);
    return s < FM6P_SLOTS ? s : 0u;
}

static uint8_t focus_get(void)
{
    portENTER_CRITICAL(&s_mux);
    uint8_t f = s_focus;
    portEXIT_CRITICAL(&s_mux);
    return f < FM6P_KNOBS ? f : 0u;
}

static void focus_set(uint8_t f)
{
    if (f >= FM6P_KNOBS) return;
    portENTER_CRITICAL(&s_mux);
    s_focus = f;
    portEXIT_CRITICAL(&s_mux);
}

static bool rect_hit(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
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

/* FM6 页只认引擎名 "FM6"（上游 ENGINES[9]；不写死下标，预置/固件换表也不误判）。
 * 引擎参数取 `sloop_ui_param_value(track, P_E0)`：COMPANION 下 `state.core.trk[].engine`
 * 要等设备下一条状态帧才跟到 P_E0，刚切换完会读到旧引擎；P_E0 的窄读口同拍就是
 * 快照里的 p[63]（LOCAL 则读本地选中轨的 p[]）。 */
static uint8_t track_engine(const app_state_t *st, uint8_t track)
{
    if (st == NULL || track >= APP_STATE_TRACKS) return SLOOP_CORE_NENGINES;
    /* LOCAL：eng_req 是换引擎的即时真值（音频停流时 p[P_E0] 可能还没被 eng_sync 跟随）；
     * COMPANION：本地 eng_req 不是设备状态，取快照的 p[P_E0]。 */
    if (!sloop_ui_companion()) return st->core.trk[track].engine;
    return (uint8_t)sloop_ui_param_value(track, L_P_E0);
}

static bool track_fm6(const app_state_t *st, uint8_t track)
{
    char name[SLOOP_ENGINE_NAME];
    return sloop_core_engine_name(track_engine(st, track), name, sizeof(name)) &&
           strcmp(name, FM6P_ENGINE_FM6) == 0;
}

static void patch_name(const uint8_t *p, char out[11])
{
    size_t n = FM6P_NAME_LEN;
    for (size_t i = 0; i < FM6P_NAME_LEN; i++) {
        const uint8_t c = p[FM6P_NAME_OFF + i];
        out[i] = (char)(c >= 32u && c <= 126u ? c : ' ');
    }
    while (n > 0u && out[n - 1u] == ' ') n--;
    out[n] = '\0';
}

/* 字段号 → 155B 偏移（与 core 的 fm6_field_offset 同源：op 0..5 = op*21+field，
 * 全局 0..18 = 126+field；名字 145..154 单独处理）。 */
static int32_t field_off(uint8_t op, uint8_t field)
{
    if (op < SLOOP_FM6_GLOBAL_OP) {
        return field < SLOOP_FM6_OP_FIELDS ? (int32_t)(op * SLOOP_FM6_OP_FIELDS + field) : -1;
    }
    if (op == SLOOP_FM6_GLOBAL_OP && field < 19u) return (int32_t)(126u + field);
    return -1;
}

static bool slot_used(uint8_t slot)
{
    bool used = false;
    (void)sloop_ui_fm6_slot_info(slot, NULL, &used, NULL);
    return used;
}

/* 槽显示文本：F1 / B1 NAME / B1 — empty —。 */
static void slot_label(uint8_t slot, char *buf, size_t n)
{
    char base[8];
    fm6p_slot_name(slot, base, sizeof(base));
    char name[11];
    bool known = false, used = false;
    (void)sloop_ui_fm6_slot_info(slot, &known, &used, name);
    if (used && name[0] != '\0') {
        snprintf(buf, n, "%s %s", base, name);
    } else if (used || slot < FM6P_FACTORY_SLOTS) {
        snprintf(buf, n, "%s", base);
    } else if (!known) {
        snprintf(buf, n, "%s ...", base);
    } else {
        snprintf(buf, n, "%s - empty -", base);
    }
}

static bool buf_dirty(void)
{
    return s_buf_valid && s_applied_valid && memcmp(s_buf, s_applied, SLOOP_FM6_PATCH_SIZE) != 0;
}

/* 采纳执行端真值（载入/读回）：缓冲与「已下发」副本一致。 */
static void buf_set(const uint8_t *p)
{
    memcpy(s_buf, p, SLOOP_FM6_PATCH_SIZE);
    memcpy(s_applied, p, SLOOP_FM6_PATCH_SIZE);
    s_buf_valid = true;
    s_applied_valid = true;
}

/* 只装进编辑缓冲（Load into editor / Init / Random）：已下发副本保持不变，
 * 于是 Send 知道要下发哪些字段（Store 模式的整个语义）。 */
static void buf_editor(const uint8_t *p)
{
    memcpy(s_buf, p, SLOOP_FM6_PATCH_SIZE);
    s_buf_valid = true;
    /* 载入的是「待发送的编辑缓冲」：基线取 live，buf_dirty() 才反映「载入的 patch 与
     * 当前 live 不同」。此前仅在 s_applied 无效时把 applied 设成载入值——编辑过一次之后
     * applied 有效，Load → Send 会因为 !buf_dirty() 静默不发（5E-6 Task 33 复现：
     * 存 B1(R1=42) → R1 改 7 → Load B1 → Send 后 R1 仍是 7）。 */
    uint8_t live[SLOOP_FM6_PATCH_SIZE];
    if (sloop_ui_fm6_copy(track_get(), live)) {
        memcpy(s_applied, live, SLOOP_FM6_PATCH_SIZE);
        s_applied_valid = true;
    } else if (!s_applied_valid) {
        memcpy(s_applied, p, SLOOP_FM6_PATCH_SIZE);
        s_applied_valid = true;
    }
}

/* 把编辑缓冲同步到执行端（没有未发送编辑时才采纳，避免把刚编辑的值冲掉）。 */
static void try_adopt(const app_state_t *st)
{
    if (!track_fm6(st, track_get())) {
        s_buf_valid = false;
        return;
    }
    if (buf_dirty() || s_pending_send || s_pending_store || s_pending_read || s_pending_load != 0u) return;
    uint8_t tmp[SLOOP_FM6_PATCH_SIZE];
    if (!sloop_ui_fm6_copy(track_get(), tmp)) return;
    if (!s_buf_valid || memcmp(tmp, s_buf, SLOOP_FM6_PATCH_SIZE) != 0) buf_set(tmp);
    s_buf_valid = true;
}

static void refresh_all(void)
{
    /* console `UI FM6P TRACK/SLOT/OP/FOCUS/MODE` 在 REPL 任务里调这些选择器；
     * `lv_obj_invalidate` 会派发 `LV_EVENT_INVALIDATE_AREA`（全局事件链 push 栈事件），
     * 不持 LVGL 锁跨任务调用会把两个任务的事件链交织成环——真机在后续页切换的
     * `lv_event_mark_deleted` 里 Load access fault。锁是递归的：UI 定时器 / 触摸 /
     * TAP 已持锁时这里是空操作（与 page_dsyn.c 的 invalidate_card 同一纪律）。 */
    if (!bsp_display_lock(1000)) return;
    const lv_obj_t *objs[] = {s_header, s_lib, s_voice, s_lfo, s_peg};
    for (size_t i = 0; i < sizeof(objs) / sizeof(objs[0]); i++) {
        if (objs[i] != NULL) lv_obj_invalidate(objs[i]);
    }
    for (uint8_t i = 0; i < FM6P_OPS; i++) {
        if (s_ops[i] != NULL) lv_obj_invalidate(s_ops[i]);
    }
    /* 菜单对象是整页大小的浮层：关闭时不能失效（隐藏对象的整页失效会在模态/顶层
     * 对象销毁前后留下大面积重绘任务，5E-4 Task 19 的 Load access fault 排查）。 */
    if (s_menu != NULL && s_menu_mode != 0u) lv_obj_invalidate(s_menu);
    bsp_display_unlock();
}

/* ------------------------------------------------------------ 绘制小工具 --- */
typedef struct {
    lv_layer_t *layer;
} fm6p_draw_t;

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

static void draw_line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t color,
                      int32_t width)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.base.layer = layer;
    d.p1.x = x1;
    d.p1.y = y1;
    d.p2.x = x2;
    d.p2.y = y2;
    d.color = lv_color_hex(color);
    d.width = width;
    d.opa = LV_OPA_COVER;
    d.round_start = 1;
    d.round_end = 1;
    lv_draw_line(layer, &d);
}

static void draw_ring(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t r, int32_t w, uint32_t color,
                      int32_t start_deg, int32_t end_deg)
{
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.base.layer = layer;
    arc.center.x = cx;
    arc.center.y = cy;
    arc.radius = r;
    arc.width = w;
    arc.rounded = 1;
    arc.opa = LV_OPA_COVER;
    arc.start_angle = start_deg;
    arc.end_angle = end_deg;
    arc.color = lv_color_hex(color);
    lv_draw_arc(layer, &arc);
}

static void draw_chip_font(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h,
                           const char *text, bool on, bool enabled, const lv_font_t *font)
{
    lv_area_t r = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    const uint32_t bg = on ? UI_ACCENT : UI_PANEL_HI;
    const uint32_t fg = on ? UI_BG : (enabled ? UI_TEXT : UI_TEXT_DIM);
    draw_rect(layer, &r, bg, 8, 0, 0);
    lv_area_t ta = {.x1 = x + 3, .y1 = y + 6, .x2 = x + w - 4, .y2 = y + h};
    draw_text(layer, font, fg, LV_TEXT_ALIGN_CENTER, &ta, text);
}

static void draw_chip(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                      bool on, bool enabled)
{
    draw_chip_font(layer, x, y, w, h, text, on, enabled, &jbmono_14);
}

static void draw_button(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                        bool filled, bool enabled)
{
    lv_area_t r = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    const uint32_t bg = filled && enabled ? UI_ACCENT : UI_PANEL_HI;
    const uint32_t border = filled && enabled ? UI_ACCENT : UI_TEXT_DIM;
    const uint32_t fg = filled && enabled ? UI_BG : (enabled ? UI_TEXT : UI_TEXT_DIM);
    draw_rect(layer, &r, bg, 8, border, 1);
    lv_area_t ta = {.x1 = x + 4, .y1 = y + 7, .x2 = x + w - 5, .y2 = y + h};
    draw_text(layer, &jbmono_14, fg, LV_TEXT_ALIGN_CENTER, &ta, text);
}

static void draw_label(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                       uint32_t color, lv_text_align_t align, const lv_font_t *font)
{
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    draw_text(layer, font, color, align, &a, text);
}

#define FRAME_W_FOCUS 4

/* 一个旋钮单元：焦点框、环、值（环内）与名称（上方）。 */
static void draw_knob(lv_layer_t *layer, uint8_t flat, bool locked, bool focus)
{
    int16_t rx, ry, rw, rh, cx, cy;
    int16_t r = fm6p_knob_radius(flat);
    if (!fm6p_knob_rect(flat, &rx, &ry, &rw, &rh) || !fm6p_knob_center(flat, &cx, &cy)) return;
    ry = (int16_t)(ry + UI_TAB_BAR_H);
    cy = (int16_t)(cy + UI_TAB_BAR_H);
    if (focus) {
        lv_area_t fa = {.x1 = rx + 2, .y1 = ry + 1, .x2 = rx + rw - 3, .y2 = ry + rh - 2};
        draw_rect(layer, &fa, UI_PANEL, 7, UI_ACCENT, 2);
    }
    const fm6p_knob_t *k = &k_fm6p_knobs[flat];
    sloop_desc_t d;
    if (!sloop_core_fm6_desc(k->op, k->field, &d)) return;
    d.label = k->label;

    char label[10];
    snprintf(label, sizeof(label), "%s", k->label);
    draw_label(layer, rx, ry, rw, 14, label, focus ? UI_ACCENT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER,
               &jbmono_14);

    if (locked || !s_buf_valid) {
        draw_label(layer, rx, cy - 9, rw, 18, "--", UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER,
                   &jbmono_14);
        return;
    }
    const int16_t v = sloop_fm6_field_from_patch(s_buf, k->op, k->field);
    draw_ring(layer, cx, cy, r, FM6P_RING_W, UI_PANEL_HI, 135, 405);
    const int32_t arc = knob_value_to_arc(&d, v);
    if (arc > 0) {
        draw_ring(layer, cx, cy, r, focus ? FRAME_W_FOCUS : FM6P_RING_W, focus ? UI_ACCENT : UI_TEXT_DIM,
                  135, 135 + (arc * 270) / KNOB_ARC_RANGE);
    }
    char text[20];
    knob_format_value(&d, v, text, sizeof(text));
    draw_label(layer, cx - rw / 2, cy - 8, rw, 16, text, UI_TEXT, LV_TEXT_ALIGN_CENTER,
               &jbmono_14);
}

/* ------------------------------------------------------------ 算法链图 --- */
static void draw_alg_diagram(lv_layer_t *layer, uint8_t alg)
{
    fm6p_alg_geom_t g;
    fm6p_alg_geom(alg, &g);
    if (g.cell <= 0) return;
    for (uint8_t i = 0; i < FM6P_OPS; i++) g.cy[i] = (int16_t)(g.cy[i] + UI_TAB_BAR_H);
    g.bus_y = (int16_t)(g.bus_y + UI_TAB_BAR_H);
    const sloop_alg_layout_t *l = sloop_fm6_alg_layout(alg);
    if (l == NULL) return;
    const int32_t half = g.box / 2;
    const int32_t gap = (int32_t)g.cell - g.box;
    const int32_t line_w = (int32_t)(g.box * 0.09f);
    const uint32_t wire = UI_TEXT_DIM;
    const uint8_t carriers = l->carriers;

    /* 调制线：从源方框底边向下、横移到目标列、再向上进目标顶边 */
    for (uint8_t i = 0; i < l->mods && i < 6u; i++) {
        const uint8_t from = l->mod[i][0];
        const uint8_t to = l->mod[i][1];
        if (from < 1u || from > 6u || to < 1u || to > 6u) continue;
        const int32_t ax = g.cx[from - 1u];
        const int32_t ay = g.cy[from - 1u] + half;
        const int32_t bx = g.cx[to - 1u];
        const int32_t by = g.cy[to - 1u] - half;
        const int32_t mid = by - gap / 2;
        draw_line(layer, ax, ay, ax, mid, wire, line_w);
        draw_line(layer, ax, mid, bx, mid, wire, line_w);
        draw_line(layer, bx, mid, bx, by, wire, line_w);
    }
    /* 载波到输出总线 */
    int32_t out_min = 0, out_max = 0;
    bool have_out = false;
    for (uint8_t op = 0; op < FM6P_OPS; op++) {
        if ((carriers & (1u << op)) == 0u) continue;
        const int32_t x = g.cx[op];
        const int32_t y = g.cy[op] + half;
        draw_line(layer, x, y, x, g.bus_y, wire, line_w);
        if (!have_out || x < out_min) out_min = x;
        if (!have_out || x > out_max) out_max = x;
        have_out = true;
    }
    if (have_out) draw_line(layer, out_min, g.bus_y, out_max, g.bus_y, wire, line_w + 1);

    /* 反馈环：源右侧向上、横移、下到目标顶边（橙色） */
    if (l->fb_from >= 1u && l->fb_to >= 1u && l->fb_from <= 6u && l->fb_to <= 6u) {
        const int32_t sx = g.cx[l->fb_from - 1u];
        const int32_t sy = g.cy[l->fb_from - 1u];
        const int32_t dx = g.cx[l->fb_to - 1u];
        const int32_t dy = g.cy[l->fb_to - 1u] - half;
        const int32_t right = (sx > dx ? sx : dx) + half + gap / 2;
        const int32_t over = dy - gap / 2;
        draw_line(layer, sx + half, sy, right, sy, ui_track_color(3), line_w);
        draw_line(layer, right, sy, right, over, ui_track_color(3), line_w);
        draw_line(layer, right, over, dx, over, ui_track_color(3), line_w);
        draw_line(layer, dx, over, dx, dy, ui_track_color(3), line_w);
    }

    /* 方框：载波实色（绿）、其余面板色；选中的算子加强调边框；框内下方一条电平条 */
    for (uint8_t op = 0; op < FM6P_OPS; op++) {
        const bool carrier = (carriers & (1u << op)) != 0u;
        const bool sel = op == s_op;
        lv_area_t r = {.x1 = g.cx[op] - half, .y1 = g.cy[op] - half,
                       .x2 = g.cx[op] + half - 1, .y2 = g.cy[op] + half - 1};
        draw_rect(layer, &r, carrier ? UI_ACCENT : UI_PANEL_HI, 4, sel ? UI_TEXT : (carrier ? UI_ACCENT : UI_TEXT_DIM),
                  sel ? 2 : 1);
        char num[4];
        snprintf(num, sizeof(num), "%u", (unsigned)(op + 1u));
        draw_label(layer, r.x1, r.y1 + 2, (int32_t)(r.x2 - r.x1 + 1), (int32_t)(r.y2 - r.y1),
                   num, carrier ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, &jbmono_14);
        if (s_buf_valid) {
            const int16_t ol = sloop_fm6_field_from_patch(s_buf, op, 16);
            if (ol > 0 && g.box >= 14) {
                const int32_t bar_h = g.box / 8 < 2 ? 2 : g.box / 8;
                const int32_t inset = g.box / 7;
                const int32_t bw = (int32_t)((g.box - 2 * inset) * ol / 99);
                lv_area_t br = {.x1 = r.x1 + inset, .y1 = r.y2 - inset - bar_h,
                                .x2 = r.x1 + inset + bw, .y2 = r.y2 - inset};
                if (bw > 0) draw_rect(layer, &br, carrier ? UI_BG : UI_ACCENT, 0, 0, 0);
            }
        }
    }
}

/* ------------------------------------------------------------ 页眉/卡片 --- */
static void header_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    char text[64];

    draw_label(layer, a.x1 + FM6P_TITLE_X, a.y1 + FM6P_TITLE_Y, FM6P_TITLE_W, FM6P_TITLE_H,
               "FM6 patches", UI_TEXT, LV_TEXT_ALIGN_LEFT, &jbmono_20);
    draw_chip(layer, a.x1 + FM6P_LIVE_X, a.y1 + FM6P_CHIP_Y, FM6P_MODE_W, FM6P_CHIP_H, "Live", s_live, true);
    draw_chip(layer, a.x1 + FM6P_STORE_X, a.y1 + FM6P_CHIP_Y, FM6P_STORE_W, FM6P_CHIP_H, "Store", !s_live,
              true);

    const char *word = s_pending_read || s_pending_send || s_pending_store || s_pending_erase
                           ? "busy"
                           : (!s_live && buf_dirty() ? "unsent edits" : "live");
    draw_label(layer, a.x1 + FM6P_STATE_X, a.y1 + FM6P_CHIP_Y, FM6P_STATE_W, FM6P_CHIP_H, word,
               s_live && !s_pending_send ? UI_ACCENT : UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
               &jbmono_14);

    bool err = false;
    const char *msg = msg_get(&err);
    snprintf(text, sizeof(text), "%s", msg);
    draw_label(layer, a.x1 + FM6P_STATUS_X, a.y1 + FM6P_STATUS_Y, FM6P_STATUS_W, FM6P_STATUS_H, text,
               err ? UI_ERROR : (text[0] != '\0' ? ui_track_color(1) : UI_TEXT_DIM), LV_TEXT_ALIGN_LEFT,
               &jbmono_14);
}

static void lib_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const app_state_t *st = &s_view;
    const bool fm6 = track_fm6(st, track_get());
    char text[80];
    char name[SLOOP_ENGINE_NAME];

    draw_rect(layer, &a, UI_PANEL, 10, 0, 0);
    draw_label(layer, a.x1 + FM6P_LIB_LABEL_X, a.y1 + FM6P_LIB_ROW1_Y, FM6P_LIB_LABEL_W, FM6P_LIB_BTN_H,
               "Track", UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, &jbmono_14);
    for (uint8_t t = 0; t < 3u; t++) {
        if (!sloop_core_engine_name(track_engine(st, t), name, sizeof(name)) || name[0] == '\0') {
            snprintf(name, sizeof(name), "TRACK");
        }
        snprintf(text, sizeof(text), "%u - %s", (unsigned)(t + 1u), name);
        draw_chip(layer, a.x1 + FM6P_LIB_TRACK_X + t * FM6P_LIB_TRACK_PITCH, a.y1 + FM6P_LIB_ROW1_Y,
                  FM6P_LIB_TRACK_W, FM6P_LIB_BTN_H, text, t == track_get(), true);
    }
    draw_button(layer, a.x1 + FM6P_LIB_READ_X, a.y1 + FM6P_LIB_ROW1_Y, FM6P_LIB_READ_W,
                FM6P_LIB_BTN_H, "Read from track", false, fm6);
    draw_button(layer, a.x1 + FM6P_LIB_SEND_X, a.y1 + FM6P_LIB_ROW1_Y, FM6P_LIB_SEND_W,
                FM6P_LIB_BTN_H, "Send to track", true, fm6);

    draw_label(layer, a.x1 + FM6P_LIB_LABEL_X, a.y1 + FM6P_LIB_ROW2_Y, FM6P_LIB_LABEL_W, FM6P_LIB_BTN_H,
               "Slot", UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, &jbmono_14);
    slot_label(slot_get(), text, sizeof(text));
    char slot_text[128];
    snprintf(slot_text, sizeof(slot_text), "%s %s", text, LV_SYMBOL_DOWN);
    /* 槽 chip 含 LV_SYMBOL_DOWN（JetBrains Mono 无此码位）：显式 Montserrat 16。 */
    draw_chip_font(layer, a.x1 + FM6P_LIB_SLOT_X, a.y1 + FM6P_LIB_ROW2_Y, FM6P_LIB_SLOT_W,
                   FM6P_LIB_BTN_H, slot_text, false, true, &lv_font_montserrat_16);
    draw_button(layer, a.x1 + FM6P_LIB_LOAD_X, a.y1 + FM6P_LIB_ROW2_Y, FM6P_LIB_LOAD_W, FM6P_LIB_BTN_H,
                "Load into editor", false, fm6);
    const bool bank_slot = slot_get() >= FM6P_FACTORY_SLOTS;
    snprintf(text, sizeof(text), "Store in %s", bank_slot ? "Bn" : "bank");
    draw_button(layer, a.x1 + FM6P_LIB_STORE_X, a.y1 + FM6P_LIB_ROW2_Y, FM6P_LIB_STORE_W, FM6P_LIB_BTN_H,
                text, true, fm6 && bank_slot);
    snprintf(text, sizeof(text), "Use on track %u", (unsigned)(track_get() + 1u));
    draw_button(layer, a.x1 + FM6P_LIB_USE_X, a.y1 + FM6P_LIB_ROW2_Y, FM6P_LIB_USE_W, FM6P_LIB_BTN_H,
                text, false, fm6);
    draw_button(layer, a.x1 + FM6P_LIB_ERASE_X, a.y1 + FM6P_LIB_ROW2_Y, FM6P_LIB_ERASE_W, FM6P_LIB_BTN_H,
                "Erase", false, fm6 && bank_slot);

    if (!fm6) {
        snprintf(text, sizeof(text), "Track %u does not play FM6, so a patch would not sound on it.",
                 (unsigned)(track_get() + 1u));
        draw_label(layer, a.x1 + FM6P_LIB_HINT_X, a.y1 + FM6P_LIB_HINT_Y, FM6P_LIB_HINT_W, FM6P_LIB_HINT_H,
                   text, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, &jbmono_14);
        snprintf(text, sizeof(text), "Switch track %u to FM6", (unsigned)(track_get() + 1u));
        draw_button(layer, a.x1 + FM6P_LIB_SWITCH_X, a.y1 + FM6P_LIB_SWITCH_Y, FM6P_LIB_SWITCH_W,
                    FM6P_LIB_SWITCH_H, text, true, true);
    } else {
        draw_label(layer, a.x1 + FM6P_LIB_HINT_X, a.y1 + FM6P_LIB_HINT_Y, FM6P_LIB_HINT_W, FM6P_LIB_HINT_H,
                   s_live ? "Live: every knob change goes to the track at once."
                          : "Store: edits stay here until Send.",
                   UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, &jbmono_14);
    }
}

static void voice_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    char text[64];

    draw_rect(layer, &a, UI_PANEL, 10, 0, 0);
    draw_label(layer, a.x1 + FM6P_NAME_LABEL_X, a.y1 + FM6P_NAME_LABEL_Y, FM6P_NAME_LABEL_W, 28, "NAME",
               UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, &jbmono_14);
    lv_area_t nb = {.x1 = a.x1 + FM6P_NAME_BOX_X, .y1 = a.y1 + FM6P_NAME_BOX_Y,
                    .x2 = a.x1 + FM6P_NAME_BOX_X + FM6P_NAME_BOX_W - 1,
                    .y2 = a.y1 + FM6P_NAME_BOX_Y + FM6P_NAME_BOX_H - 1};
    draw_rect(layer, &nb, UI_PANEL_HI, 8, UI_TEXT_DIM, 1);
    if (s_buf_valid) {
        patch_name(s_buf, text);
    } else {
        snprintf(text, sizeof(text), "--");
    }
    draw_label(layer, nb.x1 + 8, nb.y1 + 6, (int32_t)(nb.x2 - nb.x1 - 15), 22, text, UI_TEXT,
               LV_TEXT_ALIGN_LEFT, &jbmono_14);

    draw_button(layer, a.x1 + FM6P_INIT_X, a.y1 + FM6P_VOICE_BTN_Y, FM6P_INIT_W, FM6P_VOICE_BTN_H, "Init",
                false, s_buf_valid);
    draw_button(layer, a.x1 + FM6P_RANDOM_X, a.y1 + FM6P_VOICE_BTN_Y, FM6P_RANDOM_W, FM6P_VOICE_BTN_H,
                "Random", true, s_buf_valid);
    draw_button(layer, a.x1 + FM6P_RANDOM_PLUS_X, a.y1 + FM6P_VOICE_BTN_Y, FM6P_RANDOM_PLUS_W,
                FM6P_VOICE_BTN_H, "Random+", true, s_buf_valid);

    if (s_buf_valid) draw_alg_diagram(layer, (uint8_t)sloop_fm6_field_from_patch(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD));

    /* ALG 选择器：‹ [ALG n ▾] › */
    const int32_t ax = a.x1 + FM6P_ALG_X;
    const int32_t ay = a.y1 + FM6P_ALG_Y;
    lv_area_t ar = {.x1 = ax, .y1 = ay, .x2 = ax + FM6P_ALG_W - 1, .y2 = ay + FM6P_ALG_H - 1};
    draw_rect(layer, &ar, UI_PANEL_HI, 8, 0, 0);
    /* ‹/› 是 LV_SYMBOL_*：显式 Montserrat 16。 */
    draw_label(layer, ax, ay + 6, FM6P_ALG_STEP_W, 22, LV_SYMBOL_LEFT, UI_TEXT, LV_TEXT_ALIGN_CENTER,
               &lv_font_montserrat_16);
    draw_label(layer, ax + FM6P_ALG_W - FM6P_ALG_STEP_W, ay + 6, FM6P_ALG_STEP_W, 22, LV_SYMBOL_RIGHT,
               UI_TEXT, LV_TEXT_ALIGN_CENTER, &lv_font_montserrat_16);
    int32_t alg = 0;
    if (s_buf_valid) alg = sloop_fm6_field_from_patch(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD);
    snprintf(text, sizeof(text), "ALG %ld %s", (long)(alg + 1), LV_SYMBOL_DOWN);
    draw_label(layer, ax + FM6P_ALG_STEP_W, ay + 6, FM6P_ALG_W - 2 * FM6P_ALG_STEP_W, 22, text, UI_TEXT,
               LV_TEXT_ALIGN_CENTER, &lv_font_montserrat_16);

    const bool locked = !s_buf_valid;
    for (uint8_t i = 0; i < FM6P_VOICE_KNOBS; i++) {
        draw_knob(layer, (uint8_t)(FM6P_OP_KNOBS + i), locked, focus_get() == FM6P_OP_KNOBS + i);
    }
}

static void op_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    const uint8_t card = (uint8_t)((uintptr_t)lv_event_get_user_data(e) - 3u);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const bool locked = !s_buf_valid;
    char text[32];

    draw_rect(layer, &a, UI_PANEL, 10, card == s_op ? UI_ACCENT : 0, card == s_op ? 2 : 0);
    uint32_t carriers = 0;
    int32_t alg = 0;
    if (s_buf_valid) {
        alg = sloop_fm6_field_from_patch(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD);
        const sloop_alg_layout_t *l = sloop_fm6_alg_layout((uint8_t)alg);
        if (l != NULL) carriers = l->carriers;
    }
    const bool carrier = (carriers & (1u << card)) != 0u;
    snprintf(text, sizeof(text), "OP%u%s", (unsigned)(card + 1u), carrier ? " *" : "");
    draw_label(layer, a.x1 + 10, a.y1 + 2, 80, 18, text, carrier ? UI_ACCENT : UI_TEXT, LV_TEXT_ALIGN_LEFT,
               &jbmono_14);

    if (s_buf_valid) {
        const int16_t fc = sloop_fm6_field_from_patch(s_buf, card, 18);
        const int16_t ff = sloop_fm6_field_from_patch(s_buf, card, 19);
        const int16_t mode = sloop_fm6_field_from_patch(s_buf, card, 17);
        if (mode != 0) {
            double hz = 1.0;
            for (int i = 0; i < (fc & 3); i++) hz *= 10.0;
            hz *= 1.0 + (double)ff / 100.0;
            snprintf(text, sizeof(text), "%.4g Hz", hz);
        } else {
            const double ratio = (fc != 0 ? (double)fc : 0.5) * (1.0 + (double)ff / 100.0);
            snprintf(text, sizeof(text), "x%.2f", ratio);
        }
    } else {
        snprintf(text, sizeof(text), "--");
    }
    draw_label(layer, a.x1 + FM6P_OP_W - 110, a.y1 + 2, 100, 18, text, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
               &jbmono_14);

    for (uint8_t s = 0; s < FM6P_OP_FIELDS; s++) {
        const uint8_t flat = (uint8_t)(card * FM6P_OP_FIELDS + s);
        draw_knob(layer, flat, locked, focus_get() == flat);
    }
    if (!s_buf_valid) return;

    /* EG 曲线（第三行三个空位）：R1..R4 / L1..L4，与 Fm6Screen.kt 的 EgPreview 同形 */
    const int32_t ex = a.x1 + FM6P_EG_X;
    const int32_t ey = a.y1 + FM6P_EG_Y;
    const int32_t ew = FM6P_EG_W;
    const int32_t eh = FM6P_EG_H;
    draw_line(layer, ex, ey + eh - 1, ex + ew - 1, ey + eh - 1, UI_TEXT_DIM, 1);
    int16_t r[4], lv[4];
    for (uint8_t i = 0; i < 4u; i++) {
        r[i] = sloop_fm6_field_from_patch(s_buf, card, (uint8_t)i);
        lv[i] = sloop_fm6_field_from_patch(s_buf, card, (uint8_t)(4u + i));
    }
    float t[4];
    float total = 0.5f;
    for (uint8_t i = 0; i < 4u; i++) {
        t[i] = (100.0f - (float)r[i]) / 100.0f + 0.04f;
        total += t[i];
    }
    const float scale = (float)ew / total;
    float x = 0.0f;
    int32_t px = ex;
    int32_t py = ey + eh - 1 - (int32_t)((float)lv[3] / 99.0f * (float)(eh - 2));
    for (uint8_t i = 0; i < 4u; i++) {
        x += t[i];
        const int32_t nx = ex + (int32_t)(x * scale);
        const int32_t ny = ey + eh - 1 - (int32_t)((float)lv[i] / 99.0f * (float)(eh - 2));
        draw_line(layer, px, py, nx, ny, ui_track_color((uint8_t)(card % 4u)), 2);
        px = nx;
        py = ny;
    }
    /* 保持段（SUS）与释放段：保持 0.5 拍再回到 L4 */
    const int32_t sx = px + (int32_t)(0.5f * scale);
    draw_line(layer, px, py, sx, py, ui_track_color((uint8_t)(card % 4u)), 2);
    x += 0.5f;
    x += t[3];
    const int32_t fx = ex + (int32_t)(x * scale);
    const int32_t fy = ey + eh - 1 - (int32_t)((float)lv[3] / 99.0f * (float)(eh - 2));
    draw_line(layer, sx, py, fx < ex + ew ? fx : ex + ew - 1, fy, ui_track_color((uint8_t)(card % 4u)), 2);
}

static void block_draw(lv_event_t *e, uint8_t first, uint8_t count, const char *title)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    draw_rect(layer, &a, UI_PANEL, 10, 0, 0);
    draw_label(layer, a.x1 + 10, a.y1 + 2, 160, 20, title, UI_TEXT, LV_TEXT_ALIGN_LEFT,
               &jbmono_14);
    for (uint8_t i = 0; i < count; i++) {
        const uint8_t flat = (uint8_t)(first + i);
        draw_knob(layer, flat, !s_buf_valid, focus_get() == flat);
    }
}

static void lfo_draw(lv_event_t *e)
{
    block_draw(e, (uint8_t)(FM6P_OP_KNOBS + FM6P_VOICE_KNOBS), FM6P_LFO_KNOBS, "LFO");
}

static void peg_draw(lv_event_t *e)
{
    block_draw(e, (uint8_t)(FM6P_OP_KNOBS + FM6P_VOICE_KNOBS + FM6P_LFO_KNOBS), FM6P_PEG_KNOBS,
               "PITCH EG");
}

static void menu_draw(lv_event_t *e)
{
    if (s_menu_mode == 0u) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    char text[48];

    draw_rect(layer, &a, UI_BG, 0, 0, 0);
    const int32_t mx = a.x1 + FM6P_MENU_X;
    const int32_t my = a.y1 + FM6P_MENU_Y;
    if (s_menu_mode == 1u) {
        draw_label(layer, mx + 20, my + 4, 300, 24, "Slot", UI_TEXT, LV_TEXT_ALIGN_LEFT,
                   &jbmono_20);
        const app_state_t *st = &s_view;
        const int32_t ptch = st->fm6p.slot;
        for (uint8_t i = 0; i < FM6P_SLOTS; i++) {
            int16_t rx, ry, rw, rh;
            if (!fm6p_menu_row_rect(i, &rx, &ry, &rw, &rh)) continue;
            const bool cur = i == slot_get();
            const bool used = slot_used(i);
            const bool track_slot = (int32_t)i == ptch;
            lv_area_t row = {.x1 = a.x1 + rx, .y1 = a.y1 + ry, .x2 = a.x1 + rx + rw - 1,
                             .y2 = a.y1 + ry + rh - 1};
            draw_rect(layer, &row, cur ? UI_PANEL_SEL : UI_PANEL, 4, cur ? UI_ACCENT : 0, cur ? 1 : 0);
            slot_label(i, text, sizeof(text));
            char line[56];
            snprintf(line, sizeof(line), "%s%s", track_slot ? "> " : "  ", text);
            draw_label(layer, row.x1 + 6, row.y1 + 4, rw - 10, rh, line,
                       used ? (cur ? UI_ACCENT : UI_TEXT) : UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT,
                       &jbmono_14);
        }
    } else {
        draw_label(layer, mx + 20, my + 4, 400, 24, "Algorithm", UI_TEXT, LV_TEXT_ALIGN_LEFT,
                   &jbmono_20);
        const int32_t alg = s_buf_valid ? sloop_fm6_field_from_patch(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD) : 0;
        for (uint8_t i = 0; i < SLOOP_FM6_ALG_COUNT; i++) {
            int16_t rx, ry, rw, rh;
            if (!fm6p_alg_cell_rect(i, &rx, &ry, &rw, &rh)) continue;
            const bool cur = i == (uint8_t)alg;
            lv_area_t cell = {.x1 = a.x1 + rx + 2, .y1 = a.y1 + ry + 2, .x2 = a.x1 + rx + rw - 3,
                              .y2 = a.y1 + ry + rh - 3};
            draw_rect(layer, &cell, cur ? UI_ACCENT : UI_PANEL, 8, cur ? UI_ACCENT : UI_TEXT_DIM, 1);
            snprintf(text, sizeof(text), "%u", (unsigned)(i + 1u));
            draw_label(layer, cell.x1, cell.y1 + rh / 2 - 28, rw - 6, rh, text,
                       cur ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, &jbmono_20);
            /* 小图：当前算法画完整图，其余只给一个占位方框（31 张小图会拖慢重绘） */
            if (cur) {
                draw_label(layer, cell.x1, cell.y2 - 16, rw - 6, 16, "current", UI_BG, LV_TEXT_ALIGN_CENTER,
                           &jbmono_14);
            }
        }
    }
}

/* ------------------------------------------------------------ 值路径 --- */
static void clear_macro(void)
{
    edit_cmd_t cmd = {.type = CMD_SET_PARAM, .a = track_get(), .b = FM6P_P_E0, .v = 0};
    (void)state_apply(&cmd);
}

/* LOCAL：把缓冲与已应用副本的差逐字段写成 CMD_FM6_SET（名字字节没有本地写入口）。 */
static bool apply_diff_local(void)
{
    bool ok = true;
    bool name_skipped = false;
    app_state_t *st = &s_action_st;
    for (uint16_t off = 0; off < SLOOP_FM6_PATCH_SIZE; off++) {
        if (s_buf[off] == s_applied[off]) continue;
        if (off >= FM6P_NAME_OFF) {
            name_skipped = true;
            continue;
        }
        const uint8_t op = off < FM6P_OP_KNOBS ? (uint8_t)(off / SLOOP_FM6_OP_FIELDS)
                                                    : SLOOP_FM6_GLOBAL_OP;
        const uint8_t field = off < FM6P_OP_KNOBS ? (uint8_t)(off % SLOOP_FM6_OP_FIELDS)
                                                       : (uint8_t)(off - 126u);
        edit_cmd_t cmd = {.type = CMD_FM6_SET, .a = track_get(), .b = op, .n = field, .v = s_buf[off]};
        if (!state_apply(&cmd)) {
            ok = false;
            break;
        }
        sloop_ui_view_copy(st);
        if (st->synth_status != APP_SYNTH_STATUS_OK) {
            ok = false;
            break;
        }
    }
    if (ok) {
        memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
        s_applied_valid = true;
        if (name_skipped) say("SENT (NAME: LOCAL EDITOR ONLY)", false);
    }
    return ok;
}

/* 写一个旋钮字段：改缓冲 → Live 下发（LOCAL 一条 CMD_FM6_SET / COMPANION 整 patch 防抖）。 */
static bool write_flat(uint8_t flat, int16_t want, bool render)
{
    if (flat >= FM6P_KNOBS || !s_buf_valid) return false;
    app_state_t st; /* 输入任务与 LVGL 拖拽可能并发：每次调用各自一份 */
    sloop_ui_view_copy(&st);
    if (!track_fm6(&st, track_get())) {
        say("NOT FM6", true);
        return false;
    }
    const fm6p_knob_t *k = &k_fm6p_knobs[flat];
    sloop_desc_t d;
    if (!sloop_core_fm6_desc(k->op, k->field, &d)) return false;
    if (want < d.min) want = d.min;
    if (want > d.max) want = d.max;
    if (!sloop_fm6_write_field(s_buf, k->op, k->field, want)) return false;
    const int32_t off = field_off(k->op, k->field);
    int16_t applied = sloop_fm6_field_from_patch(s_buf, k->op, k->field);
    bool ok = true;

    if (s_live) {
        if (sloop_ui_companion()) {
            sloop_ui_fm6_send(track_get(), s_buf, true);
            s_pending_send = true;
            s_pending_deadline_ms = now_ms() + 1500u;
            memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
            s_applied_valid = true;
            if (k->op == SLOOP_FM6_GLOBAL_OP && k->field == FM6P_ALG_FIELD) clear_macro();
        } else {
            edit_cmd_t cmd = {.type = CMD_FM6_SET, .a = track_get(), .b = k->op, .n = k->field,
                              .v = (uint16_t)applied};
            ok = state_apply(&cmd);
            sloop_ui_view_copy(&st);
            if (ok && st.synth_status == APP_SYNTH_STATUS_OK && s_track == st.core.selected_track &&
                st.fm6p.engine_ok) {
                const int16_t rb = sloop_fm6_field_from_patch(st.fm6p.patch, k->op, k->field);
                if (rb != SLOOP_FM6_INVALID) {
                    if (off >= 0) s_buf[off] = (uint8_t)rb;
                    applied = rb;
                }
            }
            ok = ok && st.synth_status == APP_SYNTH_STATUS_OK;
            memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
            s_applied_valid = true;
        }
    }
    s_act = F6ACT_EDIT;
    if (ok) {
        char text[48];
        snprintf(text, sizeof(text), "%s %d", k->label, (int)applied);
        say(text, false);
    } else {
        say("EDIT ERROR", true);
    }
    if (render) refresh_all();
    return ok;
}

/* 整份发送（Send / Init / Random / Live→Store 切换时补发）。LOCAL = 字段差。 */
static bool send_now(bool live_send)
{
    if (!s_buf_valid) {
        say("NOT FM6", true);
        return false;
    }
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    if (!track_fm6(st, track_get())) {
        say("NOT FM6", true);
        return false;
    }
    char name[11];
    patch_name(s_buf, name);
    if (!buf_dirty()) {
        char text[48];
        snprintf(text, sizeof(text), "SENT to track %u: %s", (unsigned)(track_get() + 1u), name);
        say(text, false);
        s_act = F6ACT_SEND;
        return true;
    }
    const bool alg_changed = s_buf[134] != s_applied[134];
    if (sloop_ui_companion()) {
        sloop_ui_fm6_send(track_get(), s_buf, live_send);
        s_pending_send = true;
        s_pending_deadline_ms = now_ms() + 1500u;
        if (alg_changed) clear_macro();
        memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
        s_applied_valid = true;
        char text[48];
        snprintf(text, sizeof(text), "SENDING to track %u...", (unsigned)(track_get() + 1u));
        say(text, false);
        s_act = F6ACT_SEND;
        return true;
    }
    (void)alg_changed;
    const bool ok = apply_diff_local();
    s_act = F6ACT_SEND;
    if (ok) {
        char text[48];
        snprintf(text, sizeof(text), "SENT to track %u: %s", (unsigned)(track_get() + 1u), name);
        if (msg_get(NULL)[0] == '\0' || strncmp(msg_get(NULL), "SENT (", 6) != 0) say(text, false);
    } else {
        say("SEND ERROR", true);
    }
    return ok;
}

/* ------------------------------------------------------------ 动作 --- */
static void act_read(void)
{
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    s_act = F6ACT_READ;
    if (!track_fm6(st, track_get())) {
        say("NOT FM6", true);
        return;
    }
    uint8_t tmp[SLOOP_FM6_PATCH_SIZE];
    if (sloop_ui_fm6_copy(track_get(), tmp)) {
        buf_set(tmp);
        char name[11];
        patch_name(s_buf, name);
        char text[48];
        snprintf(text, sizeof(text), "READ track %u: %s", (unsigned)(track_get() + 1u), name);
        say(text, false);
        return;
    }
    s_pending_read = true;
    s_pending_started = false;
    s_pending_deadline_ms = now_ms() + 2500u;
    s_pending_not_before_ms = now_ms() + 120u;
    if (sloop_ui_companion()) sloop_ui_fm6_refresh(track_get());
    say("READING...", false);
}

static void act_load(uint8_t slot)
{
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    s_act = F6ACT_LOAD;
    if (!track_fm6(st, track_get())) {
        say("NOT FM6", true);
        return;
    }
    bool known = false, used = false;
    (void)sloop_ui_fm6_slot_info(slot, &known, &used, NULL);
    if (known && !used) {
        say("EMPTY SLOT", true);
        return;
    }
    uint8_t tmp[SLOOP_FM6_PATCH_SIZE];
    bool ok = false;
    if (slot < FM6P_FACTORY_SLOTS) {
        if (!sloop_ui_companion()) {
            say("FACTORY SLOT: COMPANION ONLY", true);
            return;
        }
        ok = sloop_ui_fm6_factory_get(slot, tmp);
    } else {
        ok = sloop_ui_fm6_bank_get((uint8_t)(slot - FM6P_FACTORY_SLOTS), tmp);
    }
    if (ok) {
        buf_editor(tmp);
        char sl[24], name[11];
        fm6p_slot_name(slot, sl, sizeof(sl));
        patch_name(s_buf, name);
        char text[48];
        snprintf(text, sizeof(text), "LOADED %s: %s", sl, name);
        say(text, false);
        return;
    }
    s_pending_load = (uint8_t)(slot + 1u);
    s_load_started = false;
    s_pending_deadline_ms = now_ms() + 2500u;
    s_pending_not_before_ms = now_ms() + 120u;
    say("LOADING...", false);
}

static void act_store(void)
{
    const uint8_t slot = slot_get();
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    s_act = F6ACT_STORE;
    if (!track_fm6(st, track_get())) {
        say("NOT FM6", true);
        return;
    }
    if (slot < FM6P_FACTORY_SLOTS) {
        say("BANK SLOT ONLY", true);
        return;
    }
    if (!s_buf_valid) {
        say("EMPTY EDITOR", true);
        return;
    }
    char name[11];
    patch_name(s_buf, name);
    char sl[8];
    fm6p_slot_name(slot, sl, sizeof(sl));
    if (sloop_ui_companion()) {
        if (!sloop_ui_fm6_bank_put((uint8_t)(slot - FM6P_FACTORY_SLOTS), s_buf)) {
            say("STORE BUSY", true);
            return;
        }
        s_pending_store = true;
        s_pending_slot = slot;
        s_pending_deadline_ms = now_ms() + 2000u;
        char text[48];
        snprintf(text, sizeof(text), "STORING %s...", sl);
        say(text, false);
        return;
    }
    /* LOCAL：先把编辑缓冲落到选中的 live patch（CMD_BANK_PUT 存的是选中轨的 live patch）。 */
    if (st->core.selected_track != track_get()) {
        edit_cmd_t sel = {.type = CMD_SELECT_TRACK, .a = track_get()};
        (void)state_apply(&sel);
    }
    if (buf_dirty() && !apply_diff_local()) {
        say("STORE ERROR: SEND FIRST", true);
        return;
    }
    edit_cmd_t cmd = {.type = CMD_BANK_PUT, .a = (uint32_t)(slot - FM6P_FACTORY_SLOTS)};
    const bool ok = state_apply(&cmd);
    sloop_ui_view_copy(st);
    if (ok && st->store_status == APP_STORE_STATUS_OK) {
        char text[48];
        snprintf(text, sizeof(text), "STORED %s: %s", sl, name);
        say(text, false);
    } else if (ok && st->store_status == APP_STORE_STATUS_PLAYING) {
        say("STOP BEFORE STORE", true);
    } else if (ok && st->store_status == APP_STORE_STATUS_DRUM) {
        say("NOT FM6", true);
    } else {
        say("STORE ERROR", true);
    }
}

static void act_erase(void)
{
    const uint8_t slot = slot_get();
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    s_act = F6ACT_ERASE;
    if (!track_fm6(st, track_get())) {
        say("NOT FM6", true);
        return;
    }
    if (slot < FM6P_FACTORY_SLOTS) {
        say("BANK SLOT ONLY", true);
        return;
    }
    bool known = false, used = false;
    (void)sloop_ui_fm6_slot_info(slot, &known, &used, NULL);
    if (known && !used) {
        say("EMPTY SLOT", true);
        return;
    }
    char sl[8];
    fm6p_slot_name(slot, sl, sizeof(sl));
    if (sloop_ui_companion()) {
        if (!sloop_ui_fm6_bank_erase((uint8_t)(slot - FM6P_FACTORY_SLOTS))) {
            say("ERASE BUSY", true);
            return;
        }
        char text[40];
        snprintf(text, sizeof(text), "ERASING %s...", sl);
        say(text, false);
        s_pending_erase = true;
        s_pending_slot = slot;
        s_pending_deadline_ms = now_ms() + 2000u;
        return;
    }
    edit_cmd_t cmd = {.type = CMD_BANK_ERASE, .a = (uint32_t)(slot - FM6P_FACTORY_SLOTS)};
    const bool ok = state_apply(&cmd);
    sloop_ui_view_copy(st);
    if (ok && st->store_status == APP_STORE_STATUS_OK) {
        char text[40];
        snprintf(text, sizeof(text), "ERASED %s", sl);
        say(text, false);
    } else if (ok && st->store_status == APP_STORE_STATUS_PLAYING) {
        say("STOP BEFORE ERASE", true);
    } else {
        say("ERASE ERROR", true);
    }
}

static void act_use(void)
{
    const uint8_t slot = slot_get();
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    s_act = F6ACT_USE;
    if (!track_fm6(st, track_get())) {
        say("NOT FM6", true);
        return;
    }
    bool known = false, used = false;
    (void)sloop_ui_fm6_slot_info(slot, &known, &used, NULL);
    if (known && !used) {
        say("EMPTY SLOT", true);
        return;
    }
    if (st->core.selected_track != track_get()) {
        edit_cmd_t sel = {.type = CMD_SELECT_TRACK, .a = track_get()};
        (void)state_apply(&sel);
    }
    edit_cmd_t cmd = {.type = CMD_SET_PARAM, .a = track_get(), .b = FM6P_P_E7, .v = slot};
    const bool ok = state_apply(&cmd);
    char sl[8];
    fm6p_slot_name(slot, sl, sizeof(sl));
    char text[40];
    snprintf(text, sizeof(text), "%s track %u plays %s", ok ? "OK -" : "USE ERROR -",
             (unsigned)(track_get() + 1u), sl);
    say(text, !ok);
    if (ok) {
        /* 设备/本地引擎已换音；缓冲在下一拍采纳新 patch */
        memset(s_applied, 0xFF, SLOOP_FM6_PATCH_SIZE);
        s_applied_valid = false;
        s_buf_valid = false;
        if (sloop_ui_companion()) sloop_ui_fm6_refresh(track_get());
    }
}

static void act_switch(void)
{
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    s_act = F6ACT_SWITCH;
    /* 引擎下标按名字找（P_E0 的描述符在不同执行端不一定带枚举名；上游 ENGINES[9]
     * 是 FM6，但写死下标会在换表时静默选错引擎）。 */
    int32_t idx = -1;
    char name[SLOOP_ENGINE_NAME];
    for (uint8_t i = 0; i < SLOOP_CORE_NENGINES; i++) {
        if (sloop_core_engine_name(i, name, sizeof(name)) && strcmp(name, FM6P_ENGINE_FM6) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        say("NO FM6 ENGINE", true);
        return;
    }
    if (st->core.selected_track != track_get()) {
        edit_cmd_t sel = {.type = CMD_SELECT_TRACK, .a = track_get()};
        (void)state_apply(&sel);
    }
    edit_cmd_t cmd = {.type = CMD_SET_PARAM, .a = track_get(), .b = L_P_E0, .v = (uint16_t)idx};
    const bool ok = state_apply(&cmd);
    char text[40];
    snprintf(text, sizeof(text), "TRACK %u = FM6", (unsigned)(track_get() + 1u));
    say(ok ? text : "SWITCH ERROR", !ok);
    if (ok) {
        s_buf_valid = false;
        s_applied_valid = false;
        if (sloop_ui_companion()) sloop_ui_fm6_refresh(track_get());
    }
}

static void act_name(void)
{
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    s_act = F6ACT_NAME;
    if (!track_fm6(st, track_get()) || !s_buf_valid) {
        say("NOT FM6", true);
        return;
    }
    char name[11];
    patch_name(s_buf, name);
    (void)sloop_ui_text_open("PATCH NAME", name, FM6P_NAME_LEN, SLOOP_TEXT_CHARSET_NAME);
    say("NAME: ENTER TEXT", false);
}

static void name_apply(const char *text)
{
    char t[FM6P_NAME_LEN];
    memset(t, ' ', sizeof(t));
    size_t n = 0;
    for (const char *p = text; *p != '\0' && n < FM6P_NAME_LEN; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c < 32 || c > 126) c = ' ';
        t[n++] = c;
    }
    for (size_t i = 0; i < FM6P_NAME_LEN; i++) s_buf[FM6P_NAME_OFF + i] = (uint8_t)t[i];
    s_act = F6ACT_NAME;
    if (s_live) {
        if (sloop_ui_companion()) {
            sloop_ui_fm6_send(track_get(), s_buf, true);
            s_pending_send = true;
            s_pending_deadline_ms = now_ms() + 1500u;
            memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
            s_applied_valid = true;
            say("NAME SENT", false);
        } else {
            /* LOCAL 没有写名字字节的 core 入口（字段 API 对名字保持哨兵语义）；名字只
             * 进入编辑缓冲（DI-37 的余项）。 */
            say("NAME: EDITOR ONLY (LOCAL)", true);
        }
    } else {
        say(buf_dirty() ? "NAME STAGED" : "NAME OK", false);
    }
    refresh_all();
}

static void act_init(void)
{
    uint8_t patch[SLOOP_FM6_PATCH_SIZE];
    if (!sloop_core_fm6_patch_unpack(k_fm6p_init_packed, patch)) {
        say("INIT ERROR", true);
        return;
    }
    memcpy(s_buf, patch, SLOOP_FM6_PATCH_SIZE);
    s_buf_valid = true;
    s_act = F6ACT_INIT;
    if (s_live) {
        (void)send_now(true);
    } else {
        say("INIT STAGED", false);
    }
    memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
    s_applied_valid = true;
    refresh_all();
}

/* 写 ALG 字段（Voice 卡的 ‹ › 与算法选择器共用）：LOCAL 一条 CMD_FM6_SET（同锁清宏），
 * COMPANION 整 patch 防抖 + 单独清 P_E0。 */
static bool write_alg(uint8_t alg)
{
    if (!s_buf_valid) return false;
    (void)sloop_fm6_write_field(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD, (int16_t)alg);
    if (s_live) {
        if (sloop_ui_companion()) {
            sloop_ui_fm6_send(track_get(), s_buf, true);
            s_pending_send = true;
            s_pending_deadline_ms = now_ms() + 1500u;
            memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
            s_applied_valid = true;
            clear_macro();
        } else {
            edit_cmd_t cmd = {.type = CMD_FM6_SET, .a = track_get(), .b = SLOOP_FM6_GLOBAL_OP,
                              .n = FM6P_ALG_FIELD, .v = alg};
            (void)state_apply(&cmd);
            memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
            s_applied_valid = true;
        }
    }
    s_act = F6ACT_ALG;
    char text[24];
    snprintf(text, sizeof(text), "ALG %u", (unsigned)(alg + 1u));
    say(text, false);
    refresh_all();
    return true;
}

static void randomize(bool full)
{
    app_state_t *st = &s_action_st;
    sloop_ui_view_copy(st);
    if (!s_buf_valid || !track_fm6(st, track_get())) {
        say("NOT FM6", true);
        return;
    }
    for (uint8_t op = 0; op < FM6P_OPS; op++) {
        for (uint8_t f = 0; f < SLOOP_FM6_OP_FIELDS; f++) {
            sloop_desc_t d;
            if (!sloop_core_fm6_desc(op, f, &d)) continue;
            const int16_t v = (int16_t)(esp_random() % (uint32_t)(d.max + 1));
            (void)sloop_fm6_write_field(s_buf, op, f, v);
        }
    }
    if (full) {
        for (uint8_t f = 0; f < 19u; f++) {
            sloop_desc_t d;
            if (!sloop_core_fm6_desc(SLOOP_FM6_GLOBAL_OP, f, &d)) continue;
            const int16_t v = (int16_t)(esp_random() % (uint32_t)(d.max + 1));
            (void)sloop_fm6_write_field(s_buf, SLOOP_FM6_GLOBAL_OP, f, v);
        }
    } else {
        const int32_t alg = sloop_fm6_field_from_patch(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD);
        const sloop_alg_layout_t *l = sloop_fm6_alg_layout((uint8_t)alg);
        if (l != NULL) {
            for (uint8_t op = 0; op < FM6P_OPS; op++) {
                if ((l->carriers & (1u << op)) == 0u) continue;
                int16_t v = sloop_fm6_field_from_patch(s_buf, op, 16);
                if (v < 70) (void)sloop_fm6_write_field(s_buf, op, 16, 70);
                v = sloop_fm6_field_from_patch(s_buf, op, 0);
                if (v < 40) (void)sloop_fm6_write_field(s_buf, op, 0, 40);
                v = sloop_fm6_field_from_patch(s_buf, op, 4);
                if (v < 80) (void)sloop_fm6_write_field(s_buf, op, 4, 80);
                (void)sloop_fm6_write_field(s_buf, op, 7, 0);
                (void)sloop_fm6_write_field(s_buf, op, 9, 0);
                (void)sloop_fm6_write_field(s_buf, op, 10, 0);
            }
        }
    }
    s_act = full ? F6ACT_RANDOM : F6ACT_RANDOM;
    if (s_live) {
        (void)send_now(true);
    } else {
        say(full ? "RANDOM+ STAGED" : "RANDOM STAGED", false);
    }
    memcpy(s_applied, s_buf, SLOOP_FM6_PATCH_SIZE);
    s_applied_valid = true;
    refresh_all();
}

static void set_track(uint8_t t)
{
    if (t >= 3u) return;
    portENTER_CRITICAL(&s_mux);
    s_track = t;
    portEXIT_CRITICAL(&s_mux);
    edit_cmd_t sel = {.type = CMD_SELECT_TRACK, .a = t};
    (void)state_apply(&sel);
    s_buf_valid = false;
    s_applied_valid = false;
    s_pending_read = s_pending_send = s_pending_store = s_pending_erase = false;
    s_pending_started = false;
    s_load_started = false;
    s_pending_load = 0;
    s_act = F6ACT_TRACK;
    char text[24];
    snprintf(text, sizeof(text), "TRACK %u", (unsigned)(t + 1u));
    say(text, false);
    refresh_all();
}

static void set_mode(bool live)
{
    portENTER_CRITICAL(&s_mux);
    s_live = live;
    portEXIT_CRITICAL(&s_mux);
    s_act = F6ACT_MODE;
    if (!live) {
        say("STORE MODE: SEND TO TRACK", false);
    } else if (buf_dirty() || (s_applied_valid && s_buf_valid && memcmp(s_buf, s_applied, SLOOP_FM6_PATCH_SIZE) != 0)) {
        say("LIVE: SENDING...", false);
        (void)send_now(true);
    } else {
        say("LIVE MODE", false);
    }
    refresh_all();
}

/* ------------------------------------------------------------ 手势 --- */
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

static void drag_press(int32_t x, int32_t y)
{
    s_drag_flat = -1;
    s_drag_moved = false;
    if (s_menu_mode != 0u) return;
    const int16_t flat = fm6p_knob_at((int16_t)x, (int16_t)y);
    if (flat < 0) return;
    focus_set((uint8_t)flat);
    int16_t cx, cy;
    if (!fm6p_knob_center((uint8_t)flat, &cx, &cy)) return;
    if (!fm6p_ring_hit((uint8_t)flat, x - cx, y - cy) || !s_buf_valid) {
        refresh_all();
        return;
    }
    app_state_t st;
    sloop_ui_view_copy(&st);
    if (!track_fm6(&st, track_get())) {
        refresh_all();
        return;
    }
    s_drag_flat = (int8_t)flat;
    s_anchor_deg = (int32_t)lv_atan2(y - cy, x - cx);
    s_anchor_value = sloop_fm6_field_from_patch(s_buf, k_fm6p_knobs[flat].op, k_fm6p_knobs[flat].field);
    refresh_all();
}

static void drag_move(int32_t x, int32_t y)
{
    if (s_drag_flat < 0) return;
    const uint8_t flat = (uint8_t)s_drag_flat;
    int16_t cx, cy;
    if (!fm6p_knob_center(flat, &cx, &cy)) return;
    if (!fm6p_ring_hit(flat, x - cx, y - cy)) return;
    sloop_desc_t d;
    if (!sloop_core_fm6_desc(k_fm6p_knobs[flat].op, k_fm6p_knobs[flat].field, &d)) return;
    const int32_t delta = knob_angle_delta(s_anchor_deg, (int32_t)lv_atan2(y - cy, x - cx));
    const int16_t v = knob_drag_value(&d, s_anchor_value, delta);
    const int16_t cur = sloop_fm6_field_from_patch(s_buf, k_fm6p_knobs[flat].op, k_fm6p_knobs[flat].field);
    if (v == cur) return;
    s_drag_moved = true;
    (void)write_flat(flat, v, true);
}

static void drag_release(void)
{
    s_drag_flat = -1;
}

/* ------------------------------------------------------------ 事件回调 --- */
static void card_event_cb(lv_event_t *e)
{
    const uint8_t role = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    int32_t x, y;
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN:
        switch (role) {
        case 0: header_draw(e); break;
        case 1: lib_draw(e); break;
        case 2: voice_draw(e); break;
        case 3:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8: op_draw(e); break;
        case 9: lfo_draw(e); break;
        case 10: peg_draw(e); break;
        case 11: menu_draw(e); break;
        default: break;
        }
        break;
    case LV_EVENT_PRESSED:
        if (role != 11u) {
            event_page_point(e, &x, &y);
            drag_press(x, y);
        }
        break;
    case LV_EVENT_PRESSING:
        if (role != 11u) {
            event_page_point(e, &x, &y);
            drag_move(x, y);
        }
        break;
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST: drag_release(); break;
    case LV_EVENT_CLICKED:
        event_page_point(e, &x, &y);
        if (!s_drag_moved) (void)page_fm6p_tap((int16_t)x, (int16_t)y, NULL);
        break;
    default: break;
    }
}

/* ---------------------------------------------------------------- 构建 --- */
static void styles_init(void)
{
    static bool done;
    if (done) return;
    done = true;
    lv_style_init(&s_st_panel);
    lv_style_set_radius(&s_st_panel, 10);
    lv_style_set_bg_opa(&s_st_panel, LV_OPA_COVER);
    lv_style_set_bg_color(&s_st_panel, lv_color_hex(UI_PANEL));
    lv_style_set_border_width(&s_st_panel, 0);
}

static lv_obj_t *make_card(lv_obj_t *parent, int16_t x, int16_t y, int16_t w, int16_t h, uint8_t role)
{
    lv_obj_t *obj = make_plain(parent);
    if (obj == NULL) return NULL;
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_clickable(obj, true);
    lv_obj_add_event_cb(obj, card_event_cb, LV_EVENT_ALL, (void *)(uintptr_t)role);
    return obj;
}

lv_obj_t *page_fm6p_build(lv_obj_t *parent)
{
    if (parent == NULL) return NULL;
    styles_init();

    s_header = s_lib = s_voice = s_lfo = s_peg = s_menu = NULL;
    memset(s_ops, 0, sizeof(s_ops));
    s_buf_valid = false;
    s_applied_valid = false;
    s_act = F6ACT_NONE;
    s_msg[0] = '\0';
    s_status_text[0] = '\0';
    s_pending_read = s_pending_send = s_pending_store = s_pending_erase = false;
    s_pending_started = false;
    s_load_started = false;
    s_pending_load = 0;
    s_drag_flat = -1;
    s_drag_moved = false;
    s_sig_valid = false;
    s_menu_mode = 0;

    app_state_t st;
    sloop_ui_view_copy(&st);
    portENTER_CRITICAL(&s_mux);
    s_track = st.core.selected_track < 3u ? st.core.selected_track : 0u;
    portEXIT_CRITICAL(&s_mux);

    s_header = make_card(parent, 0, 0, FM6P_PAGE_W, 56, 0);
    UI_BUILD_CHECK(s_header);
    s_lib = make_card(parent, 0, 0, 0, 0, 1);
    UI_BUILD_CHECK(s_lib);
    lv_obj_set_pos(s_lib, FM6P_LIB_X, FM6P_LIB_Y);
    lv_obj_set_size(s_lib, FM6P_LIB_W, FM6P_LIB_H);
    s_voice = make_card(parent, FM6P_VOICE_X, FM6P_VOICE_Y, FM6P_VOICE_W, FM6P_VOICE_H, 2);
    UI_BUILD_CHECK(s_voice);
    for (uint8_t i = 0; i < FM6P_OPS; i++) {
        int16_t x, y;
        fm6p_op_card_origin(i, &x, &y);
        s_ops[i] = make_card(parent, x, y, FM6P_OP_W, FM6P_OP_H, (uint8_t)(3u + i));
        UI_BUILD_CHECK(s_ops[i]);
    }
    s_lfo = make_card(parent, FM6P_LFO_X, FM6P_LFO_Y, FM6P_LFO_W, FM6P_LFO_H, 9);
    UI_BUILD_CHECK(s_lfo);
    s_peg = make_card(parent, FM6P_PEG_X, FM6P_PEG_Y, FM6P_PEG_W, FM6P_PEG_H, 10);
    UI_BUILD_CHECK(s_peg);
    s_menu = make_card(parent, 0, 0, FM6P_PAGE_W, FM6P_PAGE_H, 11);
    UI_BUILD_CHECK(s_menu);
    lv_obj_set_hidden(s_menu, true);
    return parent;
}

/* ---------------------------------------------------------------- 刷新 --- */
static uint32_t sig_compute(const app_state_t *st)
{
    uint32_t h = 2166136261u;
    const uint8_t *p = (const uint8_t *)s_buf;
    for (size_t i = 0; i < SLOOP_FM6_PATCH_SIZE; i++) h = (h ^ p[i]) * 16777619u;
    h = (h ^ s_buf_valid) * 16777619u;
    h = (h ^ s_track) * 16777619u;
    h = (h ^ s_slot) * 16777619u;
    h = (h ^ (s_live ? 1u : 0u)) * 16777619u;
    h = (h ^ s_op) * 16777619u;
    h = (h ^ focus_get()) * 16777619u;
    h = (h ^ s_menu_mode) * 16777619u;
    h = (h ^ st->fm6p.slot) * 16777619u;
    h = (h ^ (uint32_t)st->synth_status) * 16777619u;
    h = (h ^ (uint32_t)st->store_status) * 16777619u;
    const char *msg = msg_get(NULL);
    for (const char *q = msg; *q != '\0'; q++) h = (h ^ (uint8_t)*q) * 16777619u;
    h = (h ^ (s_pending_read ? 1u : 0u)) * 16777619u;
    h = (h ^ (s_pending_send ? 2u : 0u)) * 16777619u;
    h = (h ^ (s_pending_store ? 4u : 0u)) * 16777619u;
    h = (h ^ (s_pending_erase ? 8u : 0u)) * 16777619u;
    for (uint8_t i = 0; i < 3u; i++) h = (h ^ track_engine(st, i)) * 16777619u;
    return h;
}

/* COMPANION 挂起动作的轮询（READ / LOAD / SEND / STORE / ERASE）。 */
static void pending_poll(const app_state_t *st)
{
    const uint32_t now = now_ms();
    const bool busy = sloop_ui_fm6_busy();
    if (s_pending_read) {
        uint8_t tmp[SLOOP_FM6_PATCH_SIZE];
        if (!s_pending_started) {
            sloop_ui_fm6_refresh(track_get());
            s_pending_started = true;
        }
        if (busy) {
            s_pending_deadline_ms = now + 2500u;
            s_pending_not_before_ms = now + 120u;
        } else if ((int32_t)(now - s_pending_not_before_ms) >= 0 && sloop_ui_fm6_copy(track_get(), tmp)) {
            buf_set(tmp);
            s_pending_read = false;
            char name[11];
            patch_name(s_buf, name);
            char text[48];
            snprintf(text, sizeof(text), "READ track %u: %s", (unsigned)(track_get() + 1u), name);
            say(text, false);
            return;
        }
        if ((int32_t)(now - s_pending_deadline_ms) > 0) {
            s_pending_read = false;
            say("READ ERROR", true);
        }
    }
    if (s_pending_load != 0u) {
        const uint8_t slot = (uint8_t)(s_pending_load - 1u);
        uint8_t tmp[SLOOP_FM6_PATCH_SIZE];
        if (busy) {
            s_pending_deadline_ms = now + 2500u;
            s_pending_not_before_ms = now + 120u;
        } else if ((int32_t)(now - s_pending_not_before_ms) >= 0) {
            const bool ok = slot < FM6P_FACTORY_SLOTS ? sloop_ui_fm6_factory_get(slot, tmp)
                                                      : sloop_ui_fm6_bank_get((uint8_t)(slot - FM6P_FACTORY_SLOTS), tmp);
            if (ok) {
                buf_editor(tmp);
                s_pending_load = 0;
                char sl[8], name[11];
                fm6p_slot_name(slot, sl, sizeof(sl));
                patch_name(s_buf, name);
                char text[48];
                snprintf(text, sizeof(text), "LOADED %s: %s", sl, name);
                say(text, false);
                return;
            }
            if (!s_load_started) {
                if (slot < FM6P_FACTORY_SLOTS) (void)sloop_ui_fm6_factory_get(slot, tmp);
                else (void)sloop_ui_fm6_bank_get((uint8_t)(slot - FM6P_FACTORY_SLOTS), tmp);
                s_load_started = true;
                s_pending_not_before_ms = now + 120u;
            }
        }
        if ((int32_t)(now - s_pending_deadline_ms) > 0) {
            s_pending_load = 0;
            say("EMPTY SLOT", true);
        }
    }
    if (s_pending_send || s_pending_store || s_pending_erase) {
        if (busy) {
            s_pending_deadline_ms = now + 500u;
            return;
        }
        if ((int32_t)(now - s_pending_deadline_ms) < 0) return;
        const uint8_t rc = sloop_ui_fm6_rc();
        if (s_pending_send) {
            s_pending_send = false;
            char name[11];
            patch_name(s_buf, name);
            char text[48];
            if (rc == 0u) {
                snprintf(text, sizeof(text), "SENT to track %u: %s", (unsigned)(track_get() + 1u), name);
                say(text, false);
            } else if (rc == 3u) {
                say("STOP BEFORE SEND", true);
            } else {
                say("SEND ERROR", true);
            }
        }
        if (s_pending_store) {
            s_pending_store = false;
            char sl[8];
            fm6p_slot_name(s_pending_slot, sl, sizeof(sl));
            if (rc == 0u) {
                char text[48];
                snprintf(text, sizeof(text), "STORED %s", sl);
                say(text, false);
            } else if (rc == 3u) {
                say("STOP BEFORE STORE", true);
            } else {
                say("STORE ERROR", true);
            }
        }
        if (s_pending_erase) {
            s_pending_erase = false;
            char sl[8];
            fm6p_slot_name(s_pending_slot, sl, sizeof(sl));
            if (rc == 0u) {
                char text[40];
                snprintf(text, sizeof(text), "ERASED %s", sl);
                say(text, false);
            } else if (rc == 3u) {
                say("STOP BEFORE ERASE", true);
            } else {
                say("ERASE ERROR", true);
            }
        }
    }
    (void)st;
}

void page_fm6p_update(const app_state_t *st)
{
    if (st == NULL || s_header == NULL) return;
    s_view = *st;

    /* 文本模态确认：名字 → 145..154（COMPANION 随整 patch 下发；LOCAL 只进缓冲）。 */
    char text[SLOOP_UI_TEXT_MAX + 1];
    if (sloop_ui_text_poll(text, sizeof(text))) {
        name_apply(text);
    } else if (s_act == F6ACT_NAME && strncmp(msg_get(NULL), "NAME: ENTER TEXT", 16) == 0 &&
               !sloop_ui_text_active()) {
        say("", false);
    }

    try_adopt(st);
    pending_poll(st);
    try_adopt(st);

    const uint32_t sig = sig_compute(st);
    if (!s_sig_valid || sig != s_sig) {
        s_sig = sig;
        s_sig_valid = true;
        if (s_menu != NULL) lv_obj_set_hidden(s_menu, s_menu_mode == 0u);
        refresh_all();
    }

    /* ZOOM 大读数：合成一个不建对象的 knob_t。 */
    const uint8_t f = focus_get();
    sloop_desc_t d;
    if (sloop_core_fm6_desc(k_fm6p_knobs[f].op, k_fm6p_knobs[f].field, &d)) {
        d.label = k_fm6p_knobs[f].label;
        s_zoom.desc = d;
        s_zoom.value = s_buf_valid ? sloop_fm6_field_from_patch(s_buf, k_fm6p_knobs[f].op,
                                                                k_fm6p_knobs[f].field)
                                   : 0;
        s_zoom.shown = s_buf_valid;
        s_zoom.locked = !s_buf_valid;
        sloop_ui_zoom_knob(s_buf_valid ? &s_zoom : NULL);
    } else {
        sloop_ui_zoom_knob(NULL);
    }
}

void page_fm6p_forget(void)
{
    s_header = s_lib = s_voice = s_lfo = s_peg = s_menu = NULL;
    memset(s_ops, 0, sizeof(s_ops));
    s_buf_valid = false;
    s_applied_valid = false;
    s_drag_flat = -1;
    s_sig_valid = false;
    s_status_text[0] = '\0';
    s_msg[0] = '\0';
}

/* ---------------------------------------------------------------- TAP --- */
const char *page_fm6p_status_text(void)
{
    if (s_header == NULL) return NULL;
    portENTER_CRITICAL(&s_mux);
    snprintf(s_status_echo, sizeof(s_status_echo), "%s", s_status_text);
    portEXIT_CRITICAL(&s_mux);
    return s_status_echo;
}

const char *sloop_ui_fm6p_field_name(uint8_t op, uint8_t field)
{
    for (uint8_t i = 0; i < FM6P_KNOBS; i++) {
        if (k_fm6p_knobs[i].op == op && k_fm6p_knobs[i].field == field) return k_fm6p_knobs[i].label;
    }
    return NULL;
}

static void out_sel(sloop_tap_result_t *out, uint8_t op, uint16_t flat)
{
    if (out == NULL) return;
    out->kind = SLOOP_TAP_FM6P_SEL;
    out->a = track_get();
    out->b = slot_get();
    out->d = (int8_t)op;
    out->v = (int16_t)flat;
    out->err = 0;
    if (flat < FM6P_KNOBS) {
        out->kit = k_fm6p_knobs[flat].op;
        out->lane = k_fm6p_knobs[flat].field;
    } else {
        out->kit = SLOOP_FM6_GLOBAL_OP;
        out->lane = 0;
    }
}

static uint8_t action_err(void)
{
    bool err = false;
    (void)msg_get(&err);
    return err ? 1u : 0u;
}

static void out_action(sloop_tap_result_t *out, uint8_t act, uint8_t err)
{
    if (out == NULL) return;
    out->kind = SLOOP_TAP_FM6P_SAVE;
    out->a = act;
    out->b = slot_get();
    out->v = (int16_t)sloop_ui_fm6_rc();
    out->err = err;
    out->kit = track_get();
}

static void out_field(sloop_tap_result_t *out, uint8_t op, uint8_t field, int16_t v, uint8_t err)
{
    if (out == NULL) return;
    out->kind = SLOOP_TAP_FM6P_FIELD;
    out->a = op;
    out->b = field;
    out->v = v;
    out->err = err;
}

static void open_menu(uint8_t which)
{
    portENTER_CRITICAL(&s_mux);
    s_menu_mode = which;
    portEXIT_CRITICAL(&s_mux);
    if (s_menu != NULL) lv_obj_move_foreground(s_menu);
    refresh_all();
}

bool page_fm6p_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    if (s_header == NULL) return false;
    const app_state_t *st = &s_view;
    const bool fm6 = track_fm6(st, track_get());

    /* 菜单开着：行/格子命中优先；点外面关闭并消费这次点击。 */
    if (s_menu_mode != 0u) {
        if (s_menu_mode == 1u) {
            for (uint8_t i = 0; i < FM6P_SLOTS; i++) {
                int16_t rx, ry, rw, rh;
                if (!fm6p_menu_row_rect(i, &rx, &ry, &rw, &rh) || !rect_hit(x, y, rx, ry, rw, rh)) continue;
                portENTER_CRITICAL(&s_mux);
                s_slot = i;
                portEXIT_CRITICAL(&s_mux);
                s_menu_mode = 0;
                say("SLOT SELECTED", false);
                if (out != NULL) {
                    out->kind = SLOOP_TAP_FM6P_BANK;
                    out->a = i;
                    out->d = 0;
                    out->v = 1;
                }
                refresh_all();
                return true;
            }
        } else {
            for (uint8_t i = 0; i < SLOOP_FM6_ALG_COUNT; i++) {
                int16_t rx, ry, rw, rh;
                if (!fm6p_alg_cell_rect(i, &rx, &ry, &rw, &rh) || !rect_hit(x, y, rx, ry, rw, rh)) continue;
                s_menu_mode = 0;
                if (write_alg(i)) {
                    out_field(out, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD, (int16_t)(i + 1), 0);
                }
                return true;
            }
        }
        s_menu_mode = 0;
        refresh_all();
        return false;
    }

    const int16_t ctl = fm6p_control_at(x, y);

    /* 算法图：点方框选算子。 */
    if (rect_hit(x, y, FM6P_DIAG_X, FM6P_VOICE_Y + FM6P_DIAG_Y, FM6P_DIAG_W, FM6P_DIAG_H) && s_buf_valid) {
        const uint8_t alg = (uint8_t)sloop_fm6_field_from_patch(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD);
        const uint8_t op = fm6p_alg_op_at_alg(alg, x, y);
        if (op != 0u) {
            portENTER_CRITICAL(&s_mux);
            s_op = (uint8_t)(op - 1u);
            s_focus = (uint8_t)((op - 1u) * FM6P_OP_FIELDS);
            portEXIT_CRITICAL(&s_mux);
            out_sel(out, s_op, s_focus);
            refresh_all();
            return true;
        }
    }

    if (ctl < 200 && ctl >= 0) {
        portENTER_CRITICAL(&s_mux);
        s_focus = (uint8_t)ctl;
        if (ctl < FM6P_OP_KNOBS) s_op = (uint8_t)(ctl / FM6P_OP_FIELDS);
        portEXIT_CRITICAL(&s_mux);
        out_sel(out, s_op, (uint16_t)ctl);
        refresh_all();
        return true;
    }

    switch (ctl) {
    case FM6P_CTL_LIVE: set_mode(true); out_action(out, SLOOP_FM6P_ACT_LIVE, 0); return true;
    case FM6P_CTL_STORE_MODE: set_mode(false); out_action(out, SLOOP_FM6P_ACT_STORE_MODE, 0); return true;
    case FM6P_CTL_TRACK0: set_track(0); out_sel(out, s_op, 0xFFFFu); return true;
    case FM6P_CTL_TRACK1: set_track(1); out_sel(out, s_op, 0xFFFFu); return true;
    case FM6P_CTL_TRACK2: set_track(2); out_sel(out, s_op, 0xFFFFu); return true;
    case FM6P_CTL_READ:
        if (!fm6) { say("NOT FM6", true); out_action(out, SLOOP_FM6P_ACT_READ, 1); return true; }
        act_read();
        out_action(out, SLOOP_FM6P_ACT_READ, action_err());
        return true;
    case FM6P_CTL_SEND:
        if (!fm6) { say("NOT FM6", true); out_action(out, SLOOP_FM6P_ACT_SEND, 1); return true; }
        (void)send_now(s_live);
        out_action(out, SLOOP_FM6P_ACT_SEND, action_err());
        return true;
    case FM6P_CTL_SLOT:
        open_menu(1);
        out_sel(out, s_op, 0xFFFFu);
        return true;
    case FM6P_CTL_LOAD:
        if (!fm6) { say("NOT FM6", true); out_action(out, SLOOP_FM6P_ACT_LOAD, 1); return true; }
        act_load(slot_get());
        out_action(out, SLOOP_FM6P_ACT_LOAD, action_err());
        return true;
    case FM6P_CTL_STORE:
        act_store();
        out_action(out, SLOOP_FM6P_ACT_STORE, action_err());
        return true;
    case FM6P_CTL_USE:
        act_use();
        out_action(out, SLOOP_FM6P_ACT_USE, action_err());
        return true;
    case FM6P_CTL_ERASE:
        act_erase();
        out_action(out, SLOOP_FM6P_ACT_ERASE, action_err());
        return true;
    case FM6P_CTL_SWITCH:
        act_switch();
        out_action(out, SLOOP_FM6P_ACT_SWITCH, action_err());
        return true;
    case FM6P_CTL_NAME:
        if (!fm6) { say("NOT FM6", true); out_action(out, SLOOP_FM6P_ACT_NAME, 1); return true; }
        act_name();
        out_action(out, SLOOP_FM6P_ACT_NAME, action_err());
        return true;
    case FM6P_CTL_INIT:
        if (!fm6) { say("NOT FM6", true); out_action(out, SLOOP_FM6P_ACT_INIT, 1); return true; }
        act_init();
        out_action(out, SLOOP_FM6P_ACT_INIT, action_err());
        return true;
    case FM6P_CTL_RANDOM:
        randomize(false);
        out_action(out, SLOOP_FM6P_ACT_RANDOM, action_err());
        return true;
    case FM6P_CTL_RANDOM_PLUS:
        randomize(true);
        out_action(out, SLOOP_FM6P_ACT_RANDOM, action_err());
        return true;
    case FM6P_CTL_ALG_PREV:
    case FM6P_CTL_ALG_NEXT: {
        if (!s_buf_valid) { say("NOT FM6", true); return true; }
        int32_t alg = sloop_fm6_field_from_patch(s_buf, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD);
        alg += ctl == FM6P_CTL_ALG_PREV ? -1 : 1;
        if (alg < 0) alg = SLOOP_FM6_ALG_COUNT - 1;
        if (alg >= SLOOP_FM6_ALG_COUNT) alg = 0;
        (void)write_alg((uint8_t)alg);
        out_field(out, SLOOP_FM6_GLOBAL_OP, FM6P_ALG_FIELD, (int16_t)(alg + 1), 0);
        return true;
    }
    case FM6P_CTL_ALG_PICK: open_menu(2); out_sel(out, s_op, 0xFFFFu); return true;
    default: break;
    }
    if (ctl >= FM6P_CTL_ALG_OP0 && ctl < FM6P_CTL_ALG_OP0 + FM6P_OPS) {
        portENTER_CRITICAL(&s_mux);
        s_op = (uint8_t)(ctl - FM6P_CTL_ALG_OP0);
        s_focus = (uint8_t)(s_op * FM6P_OP_FIELDS);
        portEXIT_CRITICAL(&s_mux);
        out_sel(out, s_op, s_focus);
        refresh_all();
        return true;
    }
    return false;
}

/* ------------------------------------------------------- 页内选择器/键盘 --- */
uint8_t sloop_ui_fm6p_track_get(void) { return track_get(); }

void sloop_ui_fm6p_track_set(uint8_t track)
{
    if (track >= 3u) return;
    set_track(track);
}

uint8_t sloop_ui_fm6p_slot_get(void) { return slot_get(); }

void sloop_ui_fm6p_slot_set(uint8_t slot)
{
    if (slot >= FM6P_SLOTS) return;
    portENTER_CRITICAL(&s_mux);
    s_slot = slot;
    portEXIT_CRITICAL(&s_mux);
    refresh_all();
}

bool sloop_ui_fm6p_mode_get(void) { return s_live; }

void sloop_ui_fm6p_mode_set(bool live) { set_mode(live); }

uint8_t sloop_ui_fm6p_op_get(void) { return s_op < FM6P_OPS ? s_op : 0u; }

void sloop_ui_fm6p_op_set(uint8_t op)
{
    if (op >= FM6P_OPS) return;
    portENTER_CRITICAL(&s_mux);
    s_op = op;
    s_focus = (uint8_t)(op * FM6P_OP_FIELDS);
    portEXIT_CRITICAL(&s_mux);
    refresh_all();
}

uint8_t sloop_ui_fm6p_focus_get(void) { return focus_get(); }

void sloop_ui_fm6p_focus_set(uint8_t flat)
{
    if (flat >= FM6P_KNOBS) return;
    focus_set(flat);
    refresh_all();
}

bool sloop_ui_fm6p_page_active(void)
{
    return sloop_ui_current_page() == APP_PAGE_FM6P;
}

void sloop_ui_fm6p_focus_move(int8_t delta)
{
    if (delta == 0) return;
    const uint8_t f = fm6p_flat_move(focus_get(), delta);
    focus_set(f);
    portENTER_CRITICAL(&s_mux);
    s_op = (uint8_t)(f / FM6P_OP_FIELDS);
    if (s_op >= FM6P_OPS) s_op = FM6P_OPS - 1u;
    portEXIT_CRITICAL(&s_mux);
}

void sloop_ui_fm6p_adjust(int8_t delta)
{
    if (delta == 0) return;
    app_state_t st;
    sloop_ui_view_copy(&st);
    if (!track_fm6(&st, track_get())) return;
    if (!s_buf_valid) return;
    const uint8_t flat = focus_get();
    const fm6p_knob_t *k = &k_fm6p_knobs[flat];
    const int16_t v = sloop_fm6_field_from_patch(s_buf, k->op, k->field);
    if (v == SLOOP_FM6_INVALID) return;
    (void)write_flat(flat, (int16_t)(v + delta), false);
}
