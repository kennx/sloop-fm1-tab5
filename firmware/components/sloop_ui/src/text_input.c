/*
 * 共享文本输入模态（5E-1 Task 4，关 DI-37 的 UI 部分）：标题 + 输入框 + DEL / OK / CANCEL。
 *
 * 不新增 LVGL 页：一张卡片挂在**顶层 layer**（lv_layer_top），因此页面切换/组销毁都不影响
 * 它，也不占任何页面 est。模态的规则全在 text_input.h（纯模型，host 单测）；
 * 本文件只做三件事：
 *  - 键路由：input.c 在演奏/层路由之前调 sloop_ui_text_key()——模态打开时吞掉
 *    A–Z / 0–9 / space / del / backspace / enter / esc（enter = 确认、esc = 取消），
 *    tab 关模态后**透传**（照常切页）；模态关闭时一律返回 false（键盘行为与现状逐键一致）。
 *  - 30ms 拍：sloop_ui_text_tick() 在 UI 定时器（LVGL 上下文、已持锁）里按模型建/刷/拆卡片。
 *  - 命中：sloop_ui_text_tap() 与控件回调共用 text_action()（TAP 注入与物理触摸同一动作函数）。
 *
 * 几何（屏幕绝对坐标；卡片 640×280 居中于 1280×720）同时用于建控件与 TAP 命中：
 *   卡片 (320,220)-(959,499)；标题 (344,236,592,36)；输入框 (344,284,592,64)；
 *   DEL (344,396,160,56) / OK (560,396,160,56) / CANCEL (776,396,160,56)；
 *   提示行 (344,470,592,20)。scripts/screenshot 的像素探针按这些矩形取色。
 */
#include "text_input.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "theme.h"

_Static_assert(SLOOP_TEXT_MAX == SLOOP_UI_TEXT_MAX, "text_input.h 与 sloop_ui.h 的缓冲上限不同步");
_Static_assert(SLOOP_TEXT_TITLE_MAX == SLOOP_UI_TEXT_TITLE_MAX,
               "text_input.h 与 sloop_ui.h 的标题上限不同步");

static const char *TAG = "sloop_text";

/* 卡片几何（建控件与 TAP 命中共用；不另抄一份数字） */
#define TEXT_CARD_W 640
#define TEXT_CARD_H 280
#define TEXT_CARD_X ((UI_W - TEXT_CARD_W) / 2)
#define TEXT_CARD_Y ((UI_H - TEXT_CARD_H) / 2)
#define TEXT_TITLE_X (TEXT_CARD_X + 24)
#define TEXT_TITLE_Y (TEXT_CARD_Y + 16)
#define TEXT_FIELD_X (TEXT_CARD_X + 24)
#define TEXT_FIELD_Y (TEXT_CARD_Y + 64)
#define TEXT_FIELD_W 592
#define TEXT_FIELD_H 64
#define TEXT_BTN_W 160
#define TEXT_BTN_H 56
#define TEXT_BTN_Y (TEXT_CARD_Y + 176)
#define TEXT_BTN_PITCH 216
#define TEXT_BTN_X0 (TEXT_CARD_X + 24)
#define TEXT_HINT_Y (TEXT_CARD_Y + 250)

/* 控件（数值是 SLOOP_TAP_TEXT 的 a，也是 console/脚本的接口） */
enum { TEXT_CTL_DEL = 0, TEXT_CTL_OK = 1, TEXT_CTL_CANCEL = 2, TEXT_CTL_COUNT = 3 };

static const char *const k_ctl_text[TEXT_CTL_COUNT] = {"DEL", "OK", "CANCEL"};

/* 模型（console / 输入任务 / LVGL 任务并发访问：临界区只护 ≤40B 的拷贝与 5 次字符操作） */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static sloop_text_model_t s_model;
static char s_title[SLOOP_TEXT_TITLE_MAX + 1];

/* LVGL 对象（只在 LVGL 任务里建/刷/拆；s_built = 当前卡片存在） */
static bool s_built;
static lv_obj_t *s_layer;
static lv_obj_t *s_title_label;
static lv_obj_t *s_text_label;
static lv_obj_t *s_btn[TEXT_CTL_COUNT];
static char s_shown[SLOOP_TEXT_MAX + 2];
static char s_shown_title[SLOOP_TEXT_TITLE_MAX + 1];

static lv_obj_t *make_plain(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (obj == NULL) return NULL;
    lv_obj_remove_style_all(obj);
    lv_obj_set_scrollable(obj, false);
    return obj;
}

/* 命中矩形（屏幕绝对坐标；建控件同源） */
static void text_rect(uint8_t ctl, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
    switch (ctl) {
    case TEXT_CTL_DEL:
        *x = TEXT_BTN_X0;
        *y = TEXT_BTN_Y;
        *w = TEXT_BTN_W;
        *h = TEXT_BTN_H;
        break;
    case TEXT_CTL_OK:
        *x = TEXT_BTN_X0 + TEXT_BTN_PITCH;
        *y = TEXT_BTN_Y;
        *w = TEXT_BTN_W;
        *h = TEXT_BTN_H;
        break;
    case TEXT_CTL_CANCEL:
        *x = TEXT_BTN_X0 + 2 * TEXT_BTN_PITCH;
        *y = TEXT_BTN_Y;
        *w = TEXT_BTN_W;
        *h = TEXT_BTN_H;
        break;
    default: *x = *y = *w = *h = 0; break;
    }
}

/* 动作的唯一实现（LVGL 上下文或 console 任务；控件回调 / TAP 共用）。 */
static void text_action(uint8_t ctl)
{
    portENTER_CRITICAL(&s_mux);
    switch (ctl) {
    case TEXT_CTL_DEL: (void)sloop_text_model_backspace(&s_model); break;
    case TEXT_CTL_OK: sloop_text_model_confirm(&s_model); break;
    case TEXT_CTL_CANCEL: sloop_text_model_cancel(&s_model); break;
    default: break;
    }
    portEXIT_CRITICAL(&s_mux);
}

static void btn_clicked_cb(lv_event_t *e)
{
    text_action((uint8_t)(uintptr_t)lv_event_get_user_data(e));
}

static void text_destroy(void)
{
    if (s_layer != NULL) lv_obj_delete(s_layer);
    s_layer = NULL;
    s_title_label = NULL;
    s_text_label = NULL;
    for (uint8_t i = 0; i < TEXT_CTL_COUNT; i++) s_btn[i] = NULL;
    s_built = false;
    s_shown[0] = '\0';
    s_shown_title[0] = '\0';
}

static lv_obj_t *make_button(lv_obj_t *parent, uint8_t ctl)
{
    int32_t x, y, w, h;
    text_rect(ctl, &x, &y, &w, &h);
    lv_obj_t *btn = lv_label_create(parent);
    if (btn == NULL) return NULL;
    lv_label_set_text(btn, k_ctl_text[ctl]);
    lv_obj_set_pos(btn, x - TEXT_CARD_X, y - TEXT_CARD_Y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(ctl == TEXT_CTL_OK ? UI_ACCENT : UI_PANEL_HI), 0);
    lv_obj_set_style_text_color(btn, lv_color_hex(ctl == TEXT_CTL_OK ? UI_BG : UI_TEXT), 0);
    lv_obj_set_style_text_font(btn, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_align(btn, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(btn, 16, 0);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_set_clickable(btn, true);
    lv_obj_add_event_cb(btn, btn_clicked_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)ctl);
    return btn;
}

/* 按模型建卡片；任一控件分配失败即拆掉半成品（下一拍重试），不冒险留半张卡片。 */
static void text_build(const sloop_text_model_t *m, const char *title)
{
    s_layer = make_plain(lv_layer_top());
    if (s_layer == NULL) return;
    lv_obj_set_pos(s_layer, 0, 0);
    lv_obj_set_size(s_layer, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_layer, lv_color_hex(UI_BG), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_70, 0);
    lv_obj_set_clickable(s_layer, true); /* 压在页面上：模态期间页面收不到触摸 */

    lv_obj_t *card = make_plain(s_layer);
    if (card == NULL) {
        text_destroy();
        return;
    }
    lv_obj_set_pos(card, TEXT_CARD_X, TEXT_CARD_Y);
    lv_obj_set_size(card, TEXT_CARD_W, TEXT_CARD_H);
    lv_obj_set_style_bg_color(card, lv_color_hex(UI_PANEL), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_ACCENT), 0);

    s_title_label = lv_label_create(card);
    if (s_title_label == NULL) {
        text_destroy();
        return;
    }
    lv_label_set_text(s_title_label, title != NULL ? title : "");
    lv_obj_set_pos(s_title_label, TEXT_TITLE_X - TEXT_CARD_X, TEXT_TITLE_Y - TEXT_CARD_Y);
    lv_obj_set_size(s_title_label, TEXT_FIELD_W, 36);
    lv_obj_set_style_text_font(s_title_label, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_title_label, lv_color_hex(UI_TEXT), 0);

    lv_obj_t *field = make_plain(card);
    if (field == NULL) {
        text_destroy();
        return;
    }
    lv_obj_set_pos(field, TEXT_FIELD_X - TEXT_CARD_X, TEXT_FIELD_Y - TEXT_CARD_Y);
    lv_obj_set_size(field, TEXT_FIELD_W, TEXT_FIELD_H);
    lv_obj_set_style_bg_color(field, lv_color_hex(UI_PANEL_HI), 0);
    lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(field, 8, 0);

    s_text_label = lv_label_create(card);
    if (s_text_label == NULL) {
        text_destroy();
        return;
    }
    lv_obj_set_pos(s_text_label, TEXT_FIELD_X - TEXT_CARD_X + 16, TEXT_FIELD_Y - TEXT_CARD_Y + 14);
    lv_obj_set_size(s_text_label, TEXT_FIELD_W - 32, 40);
    lv_label_set_long_mode(s_text_label, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_text_label, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_text_label, lv_color_hex(UI_TEXT), 0);

    for (uint8_t i = 0; i < TEXT_CTL_COUNT; i++) {
        s_btn[i] = make_button(card, i);
        if (s_btn[i] == NULL) {
            text_destroy();
            return;
        }
    }

    lv_obj_t *hint = lv_label_create(card);
    if (hint == NULL) {
        text_destroy();
        return;
    }
    lv_label_set_text(hint, "KEYBOARD: ENTER=OK  ESC=CANCEL  TAB=CLOSE");
    lv_obj_set_pos(hint, TEXT_FIELD_X - TEXT_CARD_X, TEXT_HINT_Y - TEXT_CARD_Y);
    lv_obj_set_size(hint, TEXT_FIELD_W, 20);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(UI_TEXT_DIM), 0);

    s_shown[0] = '\0';
    s_shown_title[0] = '\0';
    s_built = true;
}

/* 文本 + 光标 `_`（模态没有光标移动，插入/退格都在尾部） */
static void text_refresh(const sloop_text_model_t *m, const char *title)
{
    char shown[SLOOP_TEXT_MAX + 2];
    snprintf(shown, sizeof(shown), "%s_", m->buf);
    if (strcmp(shown, s_shown) != 0) {
        lv_label_set_text(s_text_label, shown);
        snprintf(s_shown, sizeof(s_shown), "%s", shown);
    }
    if (title != NULL && strcmp(title, s_shown_title) != 0) {
        lv_label_set_text(s_title_label, title);
        snprintf(s_shown_title, sizeof(s_shown_title), "%s", title);
    }
}

/* 30ms UI 拍（LVGL 上下文、已持锁）：按模型建/刷/拆卡片。 */
void sloop_ui_text_tick(void)
{
    sloop_text_model_t m;
    char title[SLOOP_TEXT_TITLE_MAX + 1];
    portENTER_CRITICAL(&s_mux);
    m = s_model;
    memcpy(title, s_title, sizeof(title));
    portEXIT_CRITICAL(&s_mux);

    if (!m.active) {
        if (s_built) text_destroy();
        return;
    }
    if (!s_built) {
        text_build(&m, title);
        if (!s_built) {
            ESP_LOGE(TAG, "文本输入模态构建失败（LVGL 池不足？）");
            return;
        }
    }
    text_refresh(&m, title);
}

bool sloop_ui_text_key(uint8_t code, bool down)
{
    /* tab：关模态（丢弃）后**透传**——input.c 照常走 ACT_PAGE_NEXT 切页。 */
    if (code == K_TAB) {
        if (down) {
            portENTER_CRITICAL(&s_mux);
            if (s_model.active) sloop_text_model_cancel(&s_model);
            portEXIT_CRITICAL(&s_mux);
        }
        return false;
    }
    const char c = sloop_text_key_char(code);
    const bool owned = c != '\0' || code == K_ESC || code == K_ENTER || code == K_DEL || code == K_BSP;
    if (!owned) return false;

    portENTER_CRITICAL(&s_mux);
    const bool active = s_model.active;
    if (active && down) {
        switch (code) {
        case K_ESC: sloop_text_model_cancel(&s_model); break;
        case K_ENTER: sloop_text_model_confirm(&s_model); break;
        case K_DEL:
        case K_BSP: (void)sloop_text_model_backspace(&s_model); break;
        default: (void)sloop_text_model_insert(&s_model, c); break;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    return active;
}

bool sloop_ui_text_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    /* 模态没打开时不能吞页面命中：按钮矩形与正常页面控件重叠（DSYN 页第二行旋钮的
     * 中心就落在 DEL/OK 的 y 带里）。 */
    if (!sloop_ui_text_active()) return false;
    for (uint8_t ctl = 0; ctl < TEXT_CTL_COUNT; ctl++) {
        int32_t rx, ry, rw, rh;
        text_rect(ctl, &rx, &ry, &rw, &rh);
        if (x < rx || y < ry || x >= rx + rw || y >= ry + rh) continue;
        text_action(ctl);
        if (out != NULL) {
            portENTER_CRITICAL(&s_mux);
            out->kind = SLOOP_TAP_TEXT;
            out->a = ctl;
            out->b = s_model.len;
            out->v = s_model.active ? 1 : 0;
            portEXIT_CRITICAL(&s_mux);
        }
        return true;
    }
    return false;
}

bool sloop_ui_text_open(const char *title, const char *initial, uint8_t max_len, uint8_t charset)
{
    if (charset >= SLOOP_TEXT_CHARSET_COUNT) return false;
    char clean[SLOOP_TEXT_TITLE_MAX + 1];
    clean[0] = '\0';
    if (title != NULL) {
        /* 标题是 console 回显与屏幕上的单行文本：ASCII 可打印、上限 24 字节，超限拒绝。 */
        size_t n = strlen(title);
        if (n > SLOOP_TEXT_TITLE_MAX) return false;
        for (size_t i = 0; i < n; i++) {
            if ((unsigned char)title[i] < 0x20 || (unsigned char)title[i] > 0x7E) return false;
        }
        memcpy(clean, title, n + 1u);
    }
    portENTER_CRITICAL(&s_mux);
    sloop_text_model_init(&s_model, initial, max_len, charset);
    memcpy(s_title, clean, sizeof(s_title));
    portEXIT_CRITICAL(&s_mux);
    return true;
}

bool sloop_ui_text_active(void)
{
    portENTER_CRITICAL(&s_mux);
    const bool active = s_model.active;
    portEXIT_CRITICAL(&s_mux);
    return active;
}

bool sloop_ui_text_poll(char *out, size_t cap)
{
    portENTER_CRITICAL(&s_mux);
    const bool got = sloop_text_model_take(&s_model, out, cap);
    portEXIT_CRITICAL(&s_mux);
    return got;
}

bool sloop_ui_text_stat(sloop_ui_text_stat_t *out)
{
    if (out == NULL) return false;
    portENTER_CRITICAL(&s_mux);
    out->active = s_model.active;
    out->pending = s_model.pending;
    out->len = s_model.len;
    out->max_len = s_model.max_len;
    out->charset = s_model.charset;
    memcpy(out->title, s_title, sizeof(out->title));
    memcpy(out->text, s_model.buf, sizeof(out->text));
    portEXIT_CRITICAL(&s_mux);
    return true;
}

bool sloop_ui_text_type(char c)
{
    portENTER_CRITICAL(&s_mux);
    const bool ok = s_model.active && sloop_text_model_insert(&s_model, c);
    portEXIT_CRITICAL(&s_mux);
    return ok;
}

void sloop_ui_text_confirm(void)
{
    portENTER_CRITICAL(&s_mux);
    sloop_text_model_confirm(&s_model);
    portEXIT_CRITICAL(&s_mux);
}

void sloop_ui_text_cancel(void)
{
    portENTER_CRITICAL(&s_mux);
    sloop_text_model_cancel(&s_model);
    portEXIT_CRITICAL(&s_mux);
}
