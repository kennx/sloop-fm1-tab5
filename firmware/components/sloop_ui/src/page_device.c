/*
 * Device 页（5B-3；规格 docs/superpowers/specs/2026-12-02-phase5b3-device-design.md §3.2）。
 *
 * 一屏只读列出 FM-1 链路状态与 Tab5 侧固件信息：连接（色点 + CONNECTED / NO LINK）、设备
 * （product + VID:PID）、接口（MIDI if / IN / OUT 端点）、FM-1 的 SLOOP 版本、协议行
 * （proto/engines/P/G/STEP/E0/TRK）、升级提示（仅 link && (!info_valid || proto != 12) 时出现，
 * UI_ERROR 色；**不含** fm1_session_need_upgrade 的版本前缀项，见 DEV_PROTO_SUPPORTED 处注释）、收发统计（rx/tx/drops/to/stray）、Tab5 固件（APP 版本 + SLOOP CORE 基线）。
 * 未连接时中间四行显示 `-`。数据只读 AppState 副本的 link 投影（state_get_copy → update 的
 * 参数），本页不碰 usb_fm1 / fm1_session。
 *
 * 单对象自绘：一个全页 lv_obj（去掉全部样式）+ LV_EVENT_DRAW_MAIN 逐行 lv_draw_label；
 * 行高 36、16pt、第一行在页面区顶（绝对 y = UI_TAB_BAR_H）。文案全部 ASCII——色点不用
 * 字形而用 lv_draw_rect 画圆，避免依赖字体里的几何符号。
 *
 * 重画：30ms 拍的 update() 比较缓存与 st->link 的整结构签名（memcmp），不同才重排行文本并
 * invalidate 本对象；相同则什么都不做（页内没有其它状态）。
 *
 * 交互：无焦点、无键盘动作；TAP 一律 miss（ui.c page_tap 对本页直接返回 false）。
 * 颜色只在绘制时取 theme.h 的宏（主题切换走 sloop_ui_rebuild_all 重建页面，无样式缓存）。
 * 核心版本：sloop_core 没有版本 API，这里与 page_system.c 的先例一致显示上游基线字面量
 * `2.8.5`（AGENTS §2 基线 SLOOP 2.8.5 (bac9c05)），不新造版本号。
 */
#include "page_device.h"

#include <esp_attr.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "lvgl.h"
#include "theme.h"

/* 布局宏（页面区相对坐标；对象矩形 = 页面区，行 y 由行号算出） */
#define DEV_ROW_H     36
#define DEV_DOT_X     24
#define DEV_DOT_R     6
#define DEV_TEXT_X    48
#define DEV_W         UI_W
#define DEV_H         (UI_H - UI_TAB_BAR_H)
#define DEV_TEXT_LEN  96

/* 升级提示只取 fm1_session_need_upgrade 的协议项（proto != 12 ⇒ 需要升级 FM-1）加 info 无效；
 * **不含**它的版本前缀项（"FELUCCA SLOOP 2.8"）——state_link_t 没带版本政策位，所以 proto=12 但版本
 * 超范围的 FM-1 不出升级行，而 `FM1 STATUS need_upgrade=1`。5C 把版本政策位加进投影后对齐。 */
#define DEV_PROTO_SUPPORTED 12

/* 上游基线核心版本（page_system.c 的 SYSTEM 页版本标签同一字面量） */
#define DEV_CORE_VERSION "2.8.5"

enum {
    DEV_ROW_LINK = 0,
    DEV_ROW_PRODUCT,
    DEV_ROW_IFACE,
    DEV_ROW_VERSION,
    DEV_ROW_PROTO,
    DEV_ROW_UPGRADE, /* 仅需要升级时出现；其后的行依次上移一行 */
    DEV_ROW_STATS,
    DEV_ROW_TAB5,
    DEV_ROW_COUNT,
};

static EXT_RAM_BSS_ATTR lv_obj_t *s_obj;
static EXT_RAM_BSS_ATTR state_link_t s_cache;
static EXT_RAM_BSS_ATTR bool s_valid;
static EXT_RAM_BSS_ATTR char s_text[DEV_ROW_COUNT][DEV_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_tab5_version[32];

static bool need_upgrade(const state_link_t *l)
{
    return l->link && (!l->info_valid || l->proto != DEV_PROTO_SUPPORTED);
}

/* 行号 → 画在第几行：不需要升级时升级行不占位，统计/Tab5 行上移 */
static int32_t row_slot(int32_t row, bool upgrade)
{
    return row >= DEV_ROW_STATS && !upgrade ? row - 1 : row;
}

static void format_rows(const state_link_t *l)
{
    const bool linked = l->link;
    const bool info = linked && l->info_valid;

    snprintf(s_text[DEV_ROW_LINK], DEV_TEXT_LEN, "%s", linked ? "CONNECTED" : "NO LINK");

    if (linked) {
        snprintf(s_text[DEV_ROW_PRODUCT], DEV_TEXT_LEN, "%s  %04X:%04X",
                 l->product[0] ? l->product : "-", (unsigned)l->vid, (unsigned)l->pid);
        snprintf(s_text[DEV_ROW_IFACE], DEV_TEXT_LEN, "MIDI if=%u IN=0x%02X OUT=0x%02X",
                 (unsigned)l->midi_interface, (unsigned)l->ep_in, (unsigned)l->ep_out);
    } else {
        snprintf(s_text[DEV_ROW_PRODUCT], DEV_TEXT_LEN, "-");
        snprintf(s_text[DEV_ROW_IFACE], DEV_TEXT_LEN, "-");
    }

    if (info && l->version[0]) {
        snprintf(s_text[DEV_ROW_VERSION], DEV_TEXT_LEN, "%s", l->version);
    } else {
        snprintf(s_text[DEV_ROW_VERSION], DEV_TEXT_LEN, "-");
    }

    if (info) {
        snprintf(s_text[DEV_ROW_PROTO], DEV_TEXT_LEN,
                 "proto=%u engines=%u P=%u G=%u STEP=%u E0=%u TRK=%u", (unsigned)l->proto,
                 (unsigned)l->nengines, (unsigned)l->p_count, (unsigned)l->g_count,
                 (unsigned)l->nstep, (unsigned)l->pe0, (unsigned)l->ntrk);
    } else {
        snprintf(s_text[DEV_ROW_PROTO], DEV_TEXT_LEN, "-");
    }

    snprintf(s_text[DEV_ROW_UPGRADE], DEV_TEXT_LEN, "%s", "UPGRADE FM-1 FIRMWARE");
    snprintf(s_text[DEV_ROW_STATS], DEV_TEXT_LEN, "rx=%u tx=%u drops=%u to=%u stray=%u",
             (unsigned)l->rx_frames, (unsigned)l->tx_frames, (unsigned)l->rx_drops,
             (unsigned)l->timeouts, (unsigned)l->stray);
    snprintf(s_text[DEV_ROW_TAB5], DEV_TEXT_LEN, "TAB5 %s  SLOOP CORE %s", s_tab5_version,
             DEV_CORE_VERSION);
}

static void draw_row(lv_layer_t *layer, const lv_area_t *a, int32_t slot, const char *text,
                     uint32_t color)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.base.layer = layer;
    d.font = &lv_font_montserrat_16;
    d.color = lv_color_hex(color);
    /* 16pt 行高 ≈20px：文字区从行顶 +8 起，在 36px 行里竖直居中 */
    lv_area_t ta = {.x1 = a->x1 + DEV_TEXT_X, .y1 = a->y1 + slot * DEV_ROW_H + 8,
                    .x2 = a->x2, .y2 = a->y1 + (slot + 1) * DEV_ROW_H - 1};
    d.text = text;
    lv_draw_label(layer, &d, &ta);
}

static void device_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);

    /* 连接色点：已连接 = 强调色，未连接 = 次级文本色 */
    const bool linked = s_cache.link;
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.base.layer = layer;
    dot.radius = LV_RADIUS_CIRCLE;
    dot.bg_opa = LV_OPA_COVER;
    dot.bg_color = lv_color_hex(linked ? UI_ACCENT : UI_TEXT_DIM);
    lv_area_t da = {.x1 = a.x1 + DEV_DOT_X,
                    .y1 = a.y1 + DEV_ROW_LINK * DEV_ROW_H + (DEV_ROW_H - 2 * DEV_DOT_R) / 2,
                    .x2 = a.x1 + DEV_DOT_X + 2 * DEV_DOT_R - 1,
                    .y2 = a.y1 + DEV_ROW_LINK * DEV_ROW_H + (DEV_ROW_H - 2 * DEV_DOT_R) / 2 +
                          2 * DEV_DOT_R - 1};
    lv_draw_rect(layer, &dot, &da);

    const bool upgrade = need_upgrade(&s_cache);
    for (int32_t row = 0; row < DEV_ROW_COUNT; row++) {
        if (row == DEV_ROW_UPGRADE && !upgrade) continue;
        uint32_t color = UI_TEXT;
        if (row == DEV_ROW_LINK) color = linked ? UI_ACCENT : UI_TEXT_DIM;
        if (row == DEV_ROW_UPGRADE) color = UI_ERROR;
        if (row == DEV_ROW_TAB5) color = UI_TEXT_DIM;
        draw_row(layer, &a, row_slot(row, upgrade), s_text[row], color);
    }
}

lv_obj_t *page_device_build(lv_obj_t *parent)
{
    const esp_app_desc_t *app = esp_app_get_description();
    snprintf(s_tab5_version, sizeof(s_tab5_version), "%s", app->version);

    s_obj = lv_obj_create(parent);
    UI_BUILD_CHECK(s_obj);
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_scrollable(s_obj, false);
    lv_obj_set_pos(s_obj, 0, 0);
    lv_obj_set_size(s_obj, DEV_W, DEV_H);
    lv_obj_add_event_cb(s_obj, device_draw, LV_EVENT_DRAW_MAIN, NULL);

    /* 懒建重试时对象是全新的：复位签名缓存，首帧 update 必然重排并 invalidate */
    memset(&s_cache, 0, sizeof(s_cache));
    memset(s_text, 0, sizeof(s_text));
    s_valid = false;
    return parent;
}

void page_device_update(const app_state_t *st)
{
    if (s_obj == NULL) return;
    if (s_valid && memcmp(&s_cache, &st->link, sizeof(s_cache)) == 0) return;
    s_cache = st->link;
    s_valid = true;
    format_rows(&s_cache);
    lv_obj_invalidate(s_obj);
}

void page_device_forget(void)
{
    s_obj = NULL;
    s_valid = false;
}
