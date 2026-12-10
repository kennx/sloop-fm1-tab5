/*
 * 页菜单浮层（5F D3；sloop_ui 内部头文件）。
 *
 * 单对象自绘：打开时在 lv_layer_top 建一个全屏可点对象，LV_EVENT_DRAW_MAIN 只画面板
 * [124,8,524,692]、15 个页行 + 分隔 + Undo/Redo（共 17 行 × 40px）与选中态；关闭即删对象。
 * 本头文件的几何/命中/选中模型是纯数据（无 LVGL），shell_menu.c 的绘制与命中、
 * console `UI MENU` 与 host 单测（scripts/knob-test.sh）同源；禁止另抄一份坐标。
 *
 * 行下标：0..14 = ui_menu.h 页序表（菜单全名），15 = Undo、16 = Redo；
 * y ∈ [8,608) 为页行，(608,612) 分隔带不响应，612..692 为 Undo/Redo。
 * 面板外点击 = 关闭菜单且不透传页面；面板内空白（分隔带）不关闭。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui_menu.h"

/* 面板与行（屏幕绝对坐标；spec 5F §7.1）。x=124：面板左缘在 ⋮（64..112）右侧，
 * 菜单打开时 ⋮ 仍可点 ⇒ 再点一次关闭（开/关 toggle）。 */
#define SHELL_MENU_X        124
#define SHELL_MENU_Y        8
#define SHELL_MENU_W        400
#define SHELL_MENU_H        684
#define SHELL_MENU_ROW_H    40
#define SHELL_MENU_ROWS     UI_MENU_COUNT /* 15 个页行 */
#define SHELL_MENU_UNDO_ROW SHELL_MENU_ROWS
#define SHELL_MENU_REDO_ROW (SHELL_MENU_ROWS + 1)
#define SHELL_MENU_ITEM_COUNT (SHELL_MENU_ROWS + 2) /* 17 */
#define SHELL_MENU_SEP_Y    (SHELL_MENU_Y + SHELL_MENU_ROW_H * SHELL_MENU_ROWS) /* 608 */
#define SHELL_MENU_SEP_H    4
#define SHELL_MENU_TEXT_X   (SHELL_MENU_X + 16) /* 140 */
#define SHELL_MENU_TEXT_INSET 16

/* 命中结果：行下标 0..16；分隔带/面板内空白 = NONE；面板外 = OUTSIDE。 */
enum { SHELL_MENU_HIT_NONE = -1, SHELL_MENU_HIT_OUTSIDE = -2 };

/* 第 i 行（0..16）的屏幕 y。页行 8+40i；分隔后 Undo 612、Redo 652。 */
static inline int32_t shell_menu_row_y(uint8_t i)
{
    return i < SHELL_MENU_ROWS ? SHELL_MENU_Y + SHELL_MENU_ROW_H * (int32_t)i
                               : SHELL_MENU_SEP_Y + SHELL_MENU_SEP_H +
                                     SHELL_MENU_ROW_H * (int32_t)(i - SHELL_MENU_UNDO_ROW);
}

static inline int32_t shell_menu_row_h(uint8_t i)
{
    (void)i;
    return SHELL_MENU_ROW_H;
}

/* 点在面板内（含边界）。x/y 为屏幕绝对坐标。 */
static inline bool shell_menu_inside(int32_t x, int32_t y)
{
    return x >= SHELL_MENU_X && x < SHELL_MENU_X + SHELL_MENU_W && y >= SHELL_MENU_Y &&
           y < SHELL_MENU_Y + SHELL_MENU_H;
}

/* 命中行：面板外 OUTSIDE；分隔带/面板内空白 NONE；否则 0..16。 */
static inline int shell_menu_row_at(int32_t x, int32_t y)
{
    if (!shell_menu_inside(x, y)) return SHELL_MENU_HIT_OUTSIDE;
    if (y < SHELL_MENU_SEP_Y) return (int)((y - SHELL_MENU_Y) / SHELL_MENU_ROW_H);
    if (y < SHELL_MENU_SEP_Y + SHELL_MENU_SEP_H) return SHELL_MENU_HIT_NONE;
    return (int)(SHELL_MENU_UNDO_ROW + (y - (SHELL_MENU_SEP_Y + SHELL_MENU_SEP_H)) /
                                             SHELL_MENU_ROW_H);
}

/* 选中环绕 0..16（↑/↓ 到两端回绕）。 */
static inline uint8_t shell_menu_wrap(int sel, int delta)
{
    int n = SHELL_MENU_ITEM_COUNT;
    int v = (sel + delta) % n;
    if (v < 0) v += n;
    return (uint8_t)v;
}

/* 打开时的初值 = 当前页在 ui_menu.h 页序表里的下标；不在表里（含未注册页）落 0。 */
static inline uint8_t shell_menu_initial_sel(uint8_t page)
{
    int idx = ui_menu_index_of(page);
    return idx >= 0 ? (uint8_t)idx : 0;
}

/* ---- LVGL 侧（shell_menu.c；调用方必须已持 LVGL 锁） ---------------------------------- */

/* 打开：建浮层对象并选中当前页对应行。已打开时只返回 true（不改选中）。分配失败 false。 */
bool shell_menu_open(uint8_t current_page);
/* 关闭：删对象。未打开时空操作（幂等——切页失败路径也会调用）。 */
void shell_menu_close(void);
bool shell_menu_is_open(void);
uint8_t shell_menu_selected(void);
void shell_menu_set_selected(uint8_t sel);
void shell_menu_step(int8_t delta); /* ↑ = -1、↓ = +1，环绕 */
void shell_menu_refresh(void);      /* 主题切换后重画 */

/* ---- ui.c 提供的落地动作（LVGL 上下文、已持锁；本文件的行点击回调调用） ---------------- */
/* 行被点击：页行 = 关菜单后切页；Undo/Redo = 关菜单后执行 Sequencer 第二行同一动作。 */
void ui_shell_menu_row_clicked(uint8_t row);
/* 面板外被点击：只关菜单（模态，不透传给页面）。 */
void ui_shell_menu_outside_clicked(void);
