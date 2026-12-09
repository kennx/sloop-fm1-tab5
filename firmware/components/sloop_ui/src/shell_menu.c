/*
 * 页菜单浮层（5F D3 / spec §7.1）。
 *
 * 单对象：全屏可点对象挂在 lv_layer_top，LV_EVENT_DRAW_MAIN 里直接画面板
 * [124,8,524,692]、17 行、分隔与选中态（不建子 label，池开销 = 1 个对象 + 2 个事件回调）。
 * 面板右移 60px 让出 ⋮ 按钮（64..112），菜单打开时再点 ⋮ 仍能关闭。打开建、关闭删；
 * 绘制/命中/选中几何全部来自 shell_menu.h（与 host 单测同源，不另抄坐标）。
 *
 * 模态：对象盖住整个屏幕，面板内点击由本文件分流（行 = 选页/Undo/Redo，分隔带 = 无动作），
 * 面板外点击只关菜单、不透传给页面；`TAP` 仍对 y<72 一律 miss（壳/菜单不是页面 hit-test）。
 *
 * 线程：所有函数都要求调用方已持 LVGL 锁（sloop_ui 的公共入口在 ui.c 里加锁）。
 */
#include "shell_menu.h"

#include <string.h>

#include "esp_log.h"
#include "lvgl.h"
#include "page_seq_roll.h"
#include "theme.h"

static const char *TAG = "sloop_menu";

static lv_obj_t *s_obj;   /* 浮层对象；NULL = 关闭 */
static uint8_t s_sel;     /* 选中行 0..16（关闭后保留，供 `UI MENU` 读回） */

static lv_obj_t *menu_make_plain(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (obj != NULL) {
        lv_obj_remove_style_all(obj);
        lv_obj_set_scrollable(obj, false);
    }
    return obj;
}

static const char *menu_row_text(uint8_t row)
{
    if (row < UI_MENU_COUNT) return ui_menu_name_at(row);
    return row == SHELL_MENU_UNDO_ROW ? "UNDO" : "REDO";
}

static void menu_draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    /* 面板底：不透明，盖住页面；面板外保持透明（页面在菜单下方仍可见） */
    seq_draw_rect(layer, SHELL_MENU_X, SHELL_MENU_Y, SHELL_MENU_W, SHELL_MENU_H, UI_PANEL, 10);
    /* 分隔带 608..612：面板内空白，点击不关闭 */
    seq_draw_rect(layer, SHELL_MENU_X + 8, SHELL_MENU_SEP_Y + 1, SHELL_MENU_W - 16, 2,
                  UI_PANEL_HI, 0);

    const int32_t line = lv_font_montserrat_20.line_height;
    const int32_t text_w = SHELL_MENU_W - (SHELL_MENU_TEXT_X - SHELL_MENU_X) - SHELL_MENU_TEXT_INSET;
    for (uint8_t i = 0; i < SHELL_MENU_ITEM_COUNT; i++) {
        const int32_t y = shell_menu_row_y(i);
        if (i == s_sel) {
            seq_draw_rect(layer, SHELL_MENU_X + 3, y + 3, SHELL_MENU_W - 6, SHELL_MENU_ROW_H - 6,
                          UI_PANEL_SEL, 8);
            seq_draw_rect(layer, SHELL_MENU_X + 3, y + 6, 4, SHELL_MENU_ROW_H - 12, UI_ACCENT, 2);
        }
        seq_draw_text(layer, &lv_font_montserrat_20, SHELL_MENU_TEXT_X,
                      y + (SHELL_MENU_ROW_H - line) / 2, text_w, line,
                      i == s_sel ? UI_ACCENT : UI_TEXT, LV_TEXT_ALIGN_LEFT, menu_row_text(i));
    }
}

static void menu_clicked_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    const int row = shell_menu_row_at(p.x, p.y);
    if (row == SHELL_MENU_HIT_OUTSIDE) {
        ui_shell_menu_outside_clicked();
    } else if (row >= 0) {
        ui_shell_menu_row_clicked((uint8_t)row);
    }
    /* 分隔带/面板内空白：不动作、不关闭 */
}

bool shell_menu_open(uint8_t current_page)
{
    if (s_obj != NULL) return true; /* 已打开：不改选中 */
    s_sel = shell_menu_initial_sel(current_page);
    lv_obj_t *obj = menu_make_plain(lv_layer_top());
    if (obj == NULL) {
        ESP_LOGE(TAG, "菜单浮层对象分配失败");
        return false;
    }
    lv_obj_set_pos(obj, 0, 0);
    lv_obj_set_size(obj, UI_W, UI_H);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_clickable(obj, true);
    lv_obj_add_event_cb(obj, menu_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(obj, menu_clicked_cb, LV_EVENT_CLICKED, NULL);
    s_obj = obj;
    return true;
}

void shell_menu_close(void)
{
    if (s_obj == NULL) return;
    lv_obj_delete(s_obj); /* 允许在自己的 CLICKED 回调里删（LVGL 置 e->deleted） */
    s_obj = NULL;
}

bool shell_menu_is_open(void)
{
    return s_obj != NULL;
}

uint8_t shell_menu_selected(void)
{
    return s_sel;
}

void shell_menu_set_selected(uint8_t sel)
{
    if (sel >= SHELL_MENU_ITEM_COUNT) return;
    s_sel = sel;
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

void shell_menu_step(int8_t delta)
{
    s_sel = shell_menu_wrap(s_sel, delta);
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

void shell_menu_refresh(void)
{
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}
