/*
 * Sequencer 页（5D-1a Task 2/3；规格 docs/superpowers/specs/2026-12-04-phase5d-sequencer-live-song-design.md
 * §3.6，ADR-010 音序语义）：Sloop Go SequencerScreen 的鼓格 + 控制条。Task 2 只读渲染；Task 3 接入
 * 鼓格手势与键盘编辑（LOCAL 经 state_apply 写本地鼓步；COMPANION 下 CMD_DRUM_STEP_WRITE 尚无执行端
 * 映射 ⇒ 被拒、不改任何状态，只给提示——映射与 Now/Late/SEND 在 Task 4）。控制条控件仍是画出来的。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 * - 控制条 y∈[0,68)：轨色块 + `T1`/`DRM` + 引擎·预置 / kit 名、`LIVE` 芯片（Store 下换成 `STORE`
 *   并在右侧出现 `SEND`）、`CLEAR`、`FIT`、`-12`/`+12`（禁用态），右贴状态行
 *   `LEN n | drafts n | queue n`——有提示时顶替 ≈2.4s（`STEP n <lane> <ON|OFF|力度>`、拒绝原因）；
 * - 网格视口 y∈[68,648)：左 64px lane 名列（固定不滚），右侧是横向滚动容器里的网格——26px 步号
 *   表头 + 16 行 × 该轨 LEN 列。格宽 Fit = clamp((1280−64)/16, 4, 64) = 64；内容宽 = LEN × 格宽，
 *   超出视口靠容器横滚（默认停在步 0）。
 * - 合成轨：同样 LEN 列，但只有顶行一条「音符数」带，下方占位 `PIANO ROLL IN 5D-1B`（卷帘 5D-1b），
 *   格不可点。
 *
 * 命中模型：seq_hit() 由布局宏 + 容器当前横滚量反算 (step, lane)——绘制用同一组宏正算格矩形，
 * 没有第二份坐标。console `TAP`、网格/lane 名对象的触摸回调、键盘光标共用下面的动作函数。
 *
 * 手势（Sloop Go SequencerScreen.kt:695-816 的语义；状态机见「手势」段）：
 * - 点格 = 切换该 lane（读-改-写一条 CMD_DRUM_STEP_WRITE；开 ⇒ 该 lane lvl=NORM、rat=x1）；
 *   点表头 = 选中步（列高亮）；点 lane 名 = 选中 lane；
 * - 长按（LVGL 阈值 400ms）亮格 + 上下拖 = 力度 4 档（每档 30px；档序 GHOST→SOFT→NORM→HARD，
 *   上拖加档），每换一档写一步、格即时按新力度透明；
 * - 长按空格 = 拖画：首格立即置 on，手指进入新格（不插值）即置 on；
 * - 长按手势起手后横滚容器在本次按压内不滚（scroll_dir 置 NONE，松手恢复）；长按前的普通拖动
 *   （>16px）仍是容器的横滚，之后的松手不算点击；
 * - 整 lane 拖动（Sloop Go 的长按 lane 名）留 5D-1b：它要读/写整条 lane 的 64 步与预览。
 *
 * 数据：全部经 view.h 的步读口（sloop_ui_selected_track / _seq_len / _steps_valid / _step，绝对步
 * 0..63，不用 sloop_state 的 16 列步窗），COMPANION 下即 FM-1 步数据源——编辑路径只在本文件的
 * 拒绝提示处出现 mode。播放头 = AppState 的 core.step_pos[轨]，按 `pos % LEN` 落列、只在走带中画。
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
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "sloop_ui.h"
#include "theme.h"
#include "view.h"

/* ---- 布局宏（绘制与命中判定 seq_hit 共用这一组；页面区相对坐标） ---- */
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

/* 手势 / 光标 */
#define SEQ_DRUM (APP_STATE_TRACKS - 1u)
#define SEQ_MOVE_PX 16     /* 按下后移动超过它：不再是点击，长按也不接手势（规格的移动阈） */
#define SEQ_LVL_STEP_PX 30 /* 力度拖动：每档 30px（Sloop Go 30dp） */
#define SEQ_HINT_MS 2400   /* 提示在状态行顶替的时长（STEP 页状态行同量级） */
/* 力度拖动的档序（Sloop Go DRUM_LV_ORDER）：上拖加档；k_lvl_rank 是它的逆表 */
static const uint8_t k_lvl_order[4] = {1, 2, 0, 3};
static const uint8_t k_lvl_rank[4] = {2, 0, 1, 3};
static const char *const k_lvl_name[4] = {"GHOST", "SOFT", "NORM", "HARD"};
/* 鼓格写的结果码（页内提示与 sloop_tap_result_t.err 同值）：0 成功；1..7 = app_seq_status_t；
 * 9 联动拒绝（执行端无映射，本地也没写）；10 步数据不可读 */
#define SEQ_ERR_REJECTED SLOOP_SEQ_ERR_REJECTED
#define SEQ_ERR_UNAVAILABLE SLOOP_SEQ_ERR_UNAVAILABLE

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
static EXT_RAM_BSS_ATTR sloop_ui_step_t s_steps_buf[SLOOP_UI_NSTEP]; /* 整轨读入的暂存 */
static EXT_RAM_BSS_ATTR seq_store_t s_store;
/* 最近一拍渲染用的键（draw 只读它）；playhead = 播放头列，0xFF = 无；hint 0 无 / 1 提示 / 2 错误 */
typedef struct {
    uint8_t track, len, queue, playhead, sel_step, sel_lane, hint;
    bool valid, playing, late, drum;
} seq_key_t;
static EXT_RAM_BSS_ATTR seq_key_t s_key;
static EXT_RAM_BSS_ATTR bool s_key_valid;
static EXT_RAM_BSS_ATTR uint8_t s_cols_shown; /* 网格对象当前的列数 */
static EXT_RAM_BSS_ATTR char s_track_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_voice_shown[SEQ_TEXT_LEN];
static EXT_RAM_BSS_ATTR char s_status_shown[SEQ_TEXT_LEN];

/* 页内选中（键盘光标；点表头 / 点格 / 点 lane 名也落在这里）：输入任务写、LVGL 任务读，字节写 */
static EXT_RAM_BSS_ATTR uint8_t s_sel_step, s_sel_lane;

/* 状态行提示邮箱：生产者 = LVGL 回调（触摸/TAP）或输入任务（键盘），消费者 = update。
 * text 是已格式化的整行；seq 每条 +1。 */
typedef struct {
    char text[SEQ_TEXT_LEN];
    uint8_t error;
    uint32_t seq;
} seq_hint_t;
static EXT_RAM_BSS_ATTR seq_hint_t s_hint;
static portMUX_TYPE s_hint_mux = portMUX_INITIALIZER_UNLOCKED;
static EXT_RAM_BSS_ATTR seq_hint_t s_hint_shown;
static EXT_RAM_BSS_ATTR uint32_t s_hint_tick;

static inline int32_t seq_fit_cw(void)
{
    return SEQ_CW_FIT > SEQ_CW_MAX ? SEQ_CW_MAX : (SEQ_CW_FIT < SEQ_CW_MIN ? SEQ_CW_MIN : SEQ_CW_FIT);
}
/* 格矩形（绘制 / 命中反算 / 光标描边同一组算式）：origin = 网格对象的左上角 */
static inline int32_t seq_col_x(int32_t origin, int32_t col) { return origin + col * seq_fit_cw(); }
static inline int32_t seq_row_y(int32_t origin, int32_t lane) { return origin + SEQ_HDR_H + lane * SEQ_ROW_H; }
/* 2 bit 打包字段（lane 在字节 lane/4 的位 2(lane%4)..+1） */
static inline uint8_t seq_get2(const uint8_t *packed, uint8_t lane)
{
    return (uint8_t)((packed[lane / 4u] >> (2u * (lane % 4u))) & 3u);
}
static inline void seq_set2(uint8_t *packed, uint8_t lane, uint8_t v)
{
    packed[lane / 4u] = (uint8_t)((packed[lane / 4u] & ~(3u << (2u * (lane % 4u)))) | (v << (2u * (lane % 4u))));
}

/* ---- 命中模型 ------------------------------------------------------------------------------------------ */
typedef enum { SEQ_HIT_NONE = 0, SEQ_HIT_HEADER, SEQ_HIT_CELL, SEQ_HIT_LANE } seq_hit_kind_t;
typedef struct {
    uint8_t kind; /* seq_hit_kind_t */
    uint8_t step; /* 绝对步号 0..63（表头 / 格） */
    uint8_t lane; /* 0..15（格 / lane 名） */
} seq_hit_t;

/* 点 (x,y)（页面区相对坐标）落在步号表头 / 格 / lane 名的哪里。列号含容器当前的横滚量：内容
 * x = 视口 x − scroll_x。网格对象宽于「列数×格宽」时的右侧留白 ⇒ NONE；合成轨的格不可点
 * （卷帘 5D-1b）⇒ CELL 也回 NONE，表头照常可选。只在 LVGL 上下文调用（读 scroll_x）。 */
static seq_hit_t seq_hit(int32_t x, int32_t y)
{
    seq_hit_t h = {.kind = SEQ_HIT_NONE, .step = 0, .lane = 0};
    const int32_t body = y - (SEQ_VIEW_Y + SEQ_HDR_H);
    if (x < SEQ_VIEW_X) {
        if (s_key.drum && body >= 0 && body < (int32_t)SEQ_ROWS * SEQ_ROW_H) {
            h.kind = SEQ_HIT_LANE;
            h.lane = (uint8_t)(body / SEQ_ROW_H);
        }
        return h;
    }
    if (s_scroll == NULL || y < SEQ_VIEW_Y) return h;
    const int32_t col = (x - SEQ_VIEW_X + lv_obj_get_scroll_x(s_scroll)) / seq_fit_cw();
    if (col < 0 || col >= s_cols_shown) return h;
    h.step = (uint8_t)col;
    if (y < SEQ_VIEW_Y + SEQ_HDR_H) {
        h.kind = SEQ_HIT_HEADER;
    } else if (s_key.drum && body >= 0 && body < (int32_t)SEQ_ROWS * SEQ_ROW_H) {
        h.kind = SEQ_HIT_CELL;
        h.lane = (uint8_t)(body / SEQ_ROW_H);
    }
    return h;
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
    /* 状态行：平时次级字；提示顶替时正常字，拒绝/失败用错误色 */
    draw_text(layer, SEQ_FONT_BAR, a.x1 + SEQ_STATUS_X, y, SEQ_STATUS_W, SEQ_BAR_BTN_H,
              s_key.hint == 2u ? UI_ERROR : s_key.hint == 1u ? UI_TEXT : UI_TEXT_DIM,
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
        const int32_t y = seq_row_y(a.y1, (int32_t)lane);
        draw_text(layer, SEQ_FONT_GRID, a.x1 + 6, y, SEQ_LANE_W - 8, SEQ_ROW_H, UI_TEXT_DIM,
                  LV_TEXT_ALIGN_LEFT, page_step_lane_name((uint8_t)lane));
    }
}

static void seq_select_lane(uint8_t lane);

/* lane 名列：点击 = 选中该 lane（光标跟过去；与 TAP 的 SEQ_HIT_LANE 同一动作函数） */
static void names_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_DRAW_MAIN) {
        names_draw(e);
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    const seq_hit_t h = seq_hit(p.x, p.y - UI_TAB_BAR_H);
    if (h.kind == SEQ_HIT_LANE) seq_select_lane(h.lane);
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

/* 格描边（画在格矩形内侧 2px；bg 透明） */
static void draw_outline(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.bg_opa = LV_OPA_TRANSP;
    dsc.radius = SEQ_CELL_RADIUS + 1;
    dsc.border_color = lv_color_hex(color);
    dsc.border_width = 2;
    dsc.border_opa = LV_OPA_COVER;
    lv_area_t a = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &a);
}

/* ------------------------------------------------------------ 动作（触摸 / TAP / 键盘共用） --- */

/* 选中步的列不在视口内就滚容器（列左缘贴视口左 / 列右缘贴视口右）。返回 true = 滚了 */
static bool seq_ensure_visible(uint8_t col)
{
    if (s_scroll == NULL || col >= s_cols_shown) return false;
    const int32_t cw = seq_fit_cw();
    const int32_t sx = lv_obj_get_scroll_x(s_scroll);
    const int32_t x = (int32_t)col * cw;
    if (x < sx) {
        lv_obj_scroll_to_x(s_scroll, x, LV_ANIM_OFF);
        return true;
    }
    if (x + cw > sx + SEQ_VIEW_W) {
        lv_obj_scroll_to_x(s_scroll, x + cw - SEQ_VIEW_W, LV_ANIM_OFF);
        return true;
    }
    return false;
}

static void hint_store(const char *text, uint8_t error)
{
    portENTER_CRITICAL(&s_hint_mux);
    snprintf(s_hint.text, sizeof(s_hint.text), "%s", text);
    s_hint.error = error;
    s_hint.seq++;
    portEXIT_CRITICAL(&s_hint_mux);
}

/* `STEP n <lane> <state>`：state = 给定的力度名，否则该 lane 的 ON/OFF；步不可读时只有前两段 */
static void hint_cell(uint8_t step, uint8_t lane, const char *state)
{
    char text[SEQ_TEXT_LEN];
    const char *name = page_step_lane_name(lane);
    sloop_ui_step_t s;
    if (state == NULL) {
        state = sloop_ui_step(SEQ_DRUM, step, &s) ? (((s.drum.on >> lane) & 1u) ? "ON" : "OFF") : "";
    }
    if (state[0] == '\0') {
        snprintf(text, sizeof(text), "STEP %u %s", (unsigned)step + 1u, name);
    } else {
        snprintf(text, sizeof(text), "STEP %u %s %s", (unsigned)step + 1u, name, state);
    }
    hint_store(text, 0);
}

/* 写入结果的提示：成功 = 该格状态；联动拒绝（执行端没有这条命令的映射，本地也没写）= 明说；
 * 其余按 app_seq_status_t。 */
static void hint_result(uint8_t err, uint8_t step, uint8_t lane)
{
    const char *text;
    switch (err) {
    case 0: hint_cell(step, lane, NULL); return;
    case SEQ_ERR_REJECTED: text = "NOT AVAILABLE IN COMPANION"; break;
    case SEQ_ERR_UNAVAILABLE: text = "STEP NOT AVAILABLE"; break;
    case SEQ_STATUS_FROZEN: text = "FROZEN"; break;
    case SEQ_STATUS_BLOCKED: text = "STOP FIRST"; break;
    default: text = "SEQ ERROR"; break;
    }
    hint_store(text, 1);
}

/* 整步写回（读-改-写的「写」，ADR-010 §8：POD 只在 state_apply 返回前有效）。返回 false = 联动模式
 * 被拒（本地未写）。读与写之间不持引擎锁：实时录音恰好在这一瞬写同一步的 lane 会被整步替换盖掉
 * （与 TRANSPORT 页鼓 lvl/rat 写同一窗口）。 */
static bool seq_dstep_write(uint8_t step, const sloop_ui_step_t *s)
{
    sloop_dstep_t d;
    d.on[0] = (uint8_t)(s->drum.on & 0xFFu);
    d.on[1] = (uint8_t)(s->drum.on >> 8);
    memcpy(d.lvl, s->drum.lvl, sizeof d.lvl);
    memcpy(d.rat, s->drum.rat, sizeof d.rat);
    const edit_cmd_t cmd = {.type = CMD_DRUM_STEP_WRITE, .b = step, .p = &d};
    return state_apply(&cmd);
}

/* 读当前鼓步 → 改一个 lane → 整步写回。set：-1 不动 on 位 / 0 关 / 1 开 / 2 翻转（开 ⇒ 该 lane
 * lvl=NORM、rat=x1，Sloop Go toggleDrum）；lvl：-1 不动 / 0..3 力度。bit/mask（可 NULL）= 写后
 * 回读。返回结果码（SEQ_ERR_* / app_seq_status_t）。 */
static uint8_t seq_lane_edit(uint8_t step, uint8_t lane, int8_t set, int8_t lvl, uint8_t *bit,
                             uint16_t *mask)
{
    sloop_ui_step_t s;
    if (!sloop_ui_step(SEQ_DRUM, step, &s)) return SEQ_ERR_UNAVAILABLE;
    if (set == 2) set = (int8_t)(((s.drum.on >> lane) & 1u) ? 0 : 1);
    if (set >= 0) {
        if (set == 1) {
            if (((s.drum.on >> lane) & 1u) == 0u) {
                seq_set2(s.drum.lvl, lane, 0);
                seq_set2(s.drum.rat, lane, 0);
            }
            s.drum.on = (uint16_t)(s.drum.on | (uint16_t)(1u << lane));
        } else {
            s.drum.on = (uint16_t)(s.drum.on & ~(uint16_t)(1u << lane));
        }
    }
    if (lvl >= 0) seq_set2(s.drum.lvl, lane, (uint8_t)lvl);

    uint8_t err;
    if (!seq_dstep_write(step, &s)) {
        err = SEQ_ERR_REJECTED;
    } else {
        const uint8_t status = state_read_seq_status();
        err = status == SEQ_STATUS_OK ? 0u : status;
    }
    /* 写后真值（被拒/失败时步没变，即写前真值） */
    if (!sloop_ui_step(SEQ_DRUM, step, &s)) s.drum.on = 0;
    if (bit != NULL) *bit = (uint8_t)((s.drum.on >> lane) & 1u);
    if (mask != NULL) *mask = s.drum.on;
    return err;
}

/* 点格 = 切换该 lane；光标跟到该格 */
static uint8_t seq_toggle(uint8_t step, uint8_t lane, uint8_t *bit, uint16_t *mask)
{
    s_sel_step = step;
    s_sel_lane = lane;
    const uint8_t err = seq_lane_edit(step, lane, 2, -1, bit, mask);
    hint_result(err, step, lane);
    return err;
}

static void seq_select_step(uint8_t step)
{
    s_sel_step = step;
    hint_cell(step, s_sel_lane, NULL);
}

static void seq_select_lane(uint8_t lane)
{
    s_sel_lane = lane;
    hint_cell(s_sel_step, lane, NULL);
}

/* ------------------------------------------------------------ 手势 --- */

static void grid_draw(lv_event_t *e);

typedef enum { SEQ_G_NONE = 0, SEQ_G_LEVEL = 1, SEQ_G_PAINT = 2 } seq_gesture_t;
/* 手势状态只在 LVGL 任务（网格事件回调）里读写 */
static EXT_RAM_BSS_ATTR bool s_g_active; /* 按下成立（有指针、网格对象在） */
static EXT_RAM_BSS_ATTR bool s_g_moved;  /* 按下后移动超过 SEQ_MOVE_PX：不是点击，长按也不接手势 */
static EXT_RAM_BSS_ATTR bool s_g_used;   /* 本次按压已被长按手势或点击消费 */
static EXT_RAM_BSS_ATTR seq_gesture_t s_g_kind;
static EXT_RAM_BSS_ATTR seq_hit_t s_g_hit; /* 按下点 */
static EXT_RAM_BSS_ATTR int32_t s_g_x0, s_g_y0;
static EXT_RAM_BSS_ATTR uint8_t s_g_track;           /* 起手时的选中轨：中途换轨即放弃 */
static EXT_RAM_BSS_ATTR uint8_t s_g_base, s_g_rank;  /* 力度拖动：起手档 / 当前档（k_lvl_order 下标） */
static EXT_RAM_BSS_ATTR uint8_t s_g_step, s_g_lane;  /* 手势正在操作的格（描边） */

static void gesture_press(void)
{
    s_g_active = s_grid != NULL;
    s_g_moved = false;
    s_g_used = false;
    s_g_kind = SEQ_G_NONE;
    s_g_hit = (seq_hit_t){.kind = SEQ_HIT_NONE};
    lv_indev_t *indev = lv_indev_active();
    if (!s_g_active || indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    s_g_x0 = p.x;
    s_g_y0 = p.y;
    s_g_track = sloop_ui_selected_track();
    s_g_hit = seq_hit(p.x, p.y - UI_TAB_BAR_H);
}

static bool gesture_point(lv_point_t *p)
{
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) return false;
    lv_indev_get_point(indev, p);
    return true;
}

/* 长按起手：亮格 ⇒ 力度拖动；空格 ⇒ 拖画（首格立即置 on）。手势接管指针，容器本次按压不滚。 */
static void gesture_begin(void)
{
    if (!s_g_active || s_g_moved || s_g_used || s_g_hit.kind != SEQ_HIT_CELL) return;
    s_g_used = true;
    if (sloop_ui_companion()) { /* 步编辑的执行端映射在 5D-1a Task 4：联动下鼓格不动 */
        hint_store("NOT AVAILABLE IN COMPANION", 1);
        return;
    }
    sloop_ui_step_t s;
    if (!sloop_ui_step(SEQ_DRUM, s_g_hit.step, &s)) return;
    s_g_step = s_g_hit.step;
    s_g_lane = s_g_hit.lane;
    s_sel_step = s_g_step;
    s_sel_lane = s_g_lane;
    lv_obj_set_scroll_dir(s_scroll, LV_DIR_NONE);
    lv_obj_invalidate(s_grid);
    if (((s.drum.on >> s_g_hit.lane) & 1u) != 0u) {
        s_g_kind = SEQ_G_LEVEL;
        s_g_base = k_lvl_rank[seq_get2(s.drum.lvl, s_g_hit.lane)];
        s_g_rank = s_g_base;
        hint_cell(s_g_step, s_g_lane, k_lvl_name[seq_get2(s.drum.lvl, s_g_lane)]);
        return;
    }
    s_g_kind = SEQ_G_PAINT;
    hint_result(seq_lane_edit(s_g_step, s_g_lane, 1, -1, NULL, NULL), s_g_step, s_g_lane);
}

static void gesture_move(void)
{
    if (!s_g_active) return;
    lv_point_t p;
    if (!gesture_point(&p)) return;
    if (!s_g_moved && (abs(p.x - s_g_x0) > SEQ_MOVE_PX || abs(p.y - s_g_y0) > SEQ_MOVE_PX)) {
        s_g_moved = true;
    }
    if (s_g_kind == SEQ_G_NONE) return; /* 长按前：横滚归容器，点击归松手 */
    if (sloop_ui_selected_track() != s_g_track) {
        s_g_kind = SEQ_G_NONE;
        lv_obj_set_scroll_dir(s_scroll, LV_DIR_HOR);
        lv_obj_invalidate(s_grid);
        return;
    }
    if (s_g_kind == SEQ_G_LEVEL) {
        /* 上拖加档，每档 30px（四舍五入），钳在 GHOST..HARD；换档才写 */
        const int32_t dy = s_g_y0 - p.y;
        const int32_t n = dy >= 0 ? (dy + SEQ_LVL_STEP_PX / 2) / SEQ_LVL_STEP_PX
                                  : (dy - SEQ_LVL_STEP_PX / 2) / SEQ_LVL_STEP_PX;
        int32_t rank = (int32_t)s_g_base + n;
        if (rank < 0) rank = 0;
        if (rank > 3) rank = 3;
        if ((uint8_t)rank == s_g_rank) return;
        s_g_rank = (uint8_t)rank;
        const uint8_t lvl = k_lvl_order[rank];
        const uint8_t err = seq_lane_edit(s_g_step, s_g_lane, -1, (int8_t)lvl, NULL, NULL);
        if (err == 0u) hint_cell(s_g_step, s_g_lane, k_lvl_name[lvl]);
        else hint_result(err, s_g_step, s_g_lane);
        return;
    }
    /* 拖画：只在手指进入新格时写（Sloop Go：不插值），已亮的不动 */
    const seq_hit_t h = seq_hit(p.x, p.y - UI_TAB_BAR_H);
    if (h.kind != SEQ_HIT_CELL || (h.step == s_g_step && h.lane == s_g_lane)) return;
    s_g_step = h.step;
    s_g_lane = h.lane;
    sloop_ui_step_t s;
    if (sloop_ui_step(SEQ_DRUM, h.step, &s) && ((s.drum.on >> h.lane) & 1u) != 0u) {
        lv_obj_invalidate(s_grid);
        return;
    }
    hint_result(seq_lane_edit(h.step, h.lane, 1, -1, NULL, NULL), h.step, h.lane);
    lv_obj_invalidate(s_grid);
}

/* 松手 / 丢失按压：结束手势、把横滚还给容器。moved / used 留给紧随的点击事件 */
static void gesture_end(void)
{
    if (s_g_kind != SEQ_G_NONE) {
        s_g_kind = SEQ_G_NONE;
        if (s_scroll != NULL) lv_obj_set_scroll_dir(s_scroll, LV_DIR_HOR);
        if (s_grid != NULL) lv_obj_invalidate(s_grid);
    }
    s_g_active = false;
}

/* 点击的唯一入口（SHORT_CLICKED 先于 CLICKED；长按后只有 CLICKED）：没移动过、也没被长按手势
 * 消费的按压才算点击，同一次松手只消费一次。按**按下点**动作。 */
static void gesture_click(void)
{
    const seq_hit_t h = s_g_hit;
    const bool click = !s_g_moved && !s_g_used && h.kind != SEQ_HIT_NONE;
    s_g_used = true;
    s_g_moved = false;
    s_g_hit.kind = SEQ_HIT_NONE;
    if (!click) return;
    if (h.kind == SEQ_HIT_HEADER) seq_select_step(h.step);
    else if (h.kind == SEQ_HIT_CELL) (void)seq_toggle(h.step, h.lane, NULL, NULL);
}

static void grid_event_cb(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: grid_draw(e); break;
    case LV_EVENT_PRESSED: gesture_press(); break;
    case LV_EVENT_PRESSING: gesture_move(); break;
    case LV_EVENT_LONG_PRESSED: gesture_begin(); break;
    case LV_EVENT_RELEASED: gesture_end(); break;
    case LV_EVENT_PRESS_LOST:
        s_g_moved = true; /* 不会再有 CLICKED：也别让残留的标志吞掉下一次点击 */
        gesture_end();
        break;
    case LV_EVENT_SHORT_CLICKED:
    case LV_EVENT_CLICKED: gesture_click(); break;
    default: break;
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
        const int32_t x = seq_col_x(a.x1, c);
        const bool on = c == ph;
        const bool sel = c == s_key.sel_step; /* 选中步：选中态底 + 正常字（播放头优先） */
        char num[12];
        snprintf(num, sizeof(num), "%u", (unsigned)(c + 1));
        draw_rect(layer, x, a.y1, cw, SEQ_HDR_H, on ? UI_ACCENT : sel ? UI_PANEL_SEL : group_bg(c), 0);
        draw_text(layer, SEQ_FONT_GRID, x, a.y1, cw, SEQ_HDR_H,
                  on ? UI_BG : c % 4 == 0 ? UI_ACCENT : sel ? UI_TEXT : UI_TEXT_DIM,
                  LV_TEXT_ALIGN_CENTER, num);
    }

    if (!s_key.valid) {
        draw_text(layer, SEQ_FONT_BAR, a.x1 + 8, a.y1 + SEQ_HDR_H, v.x2 - v.x1 - 16, rh, UI_ERROR,
                  LV_TEXT_ALIGN_LEFT, sloop_ui_view_stale() ? "FM-1 NOT CONNECTED" : "LOADING");
        return;
    }

    const uint32_t rows = s_key.drum ? SEQ_ROWS : 1u;
    const uint32_t color = ui_track_color(s_key.track);
    for (uint32_t r = 0; r < rows; r++) {
        const int32_t y = seq_row_y(a.y1, (int32_t)r);
        for (int32_t c = c0; c <= c1; c++) {
            const sloop_ui_step_t *s = &s_steps[c];
            const int32_t x = seq_col_x(a.x1, c);
            bool hit;
            uint8_t lvl, rat = 0;
            if (s_key.drum) {
                hit = ((s->drum.on >> r) & 1u) != 0;
                lvl = seq_get2(s->drum.lvl, (uint8_t)r);
                rat = seq_get2(s->drum.rat, (uint8_t)r);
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
        lv_area_t pa = {.x1 = seq_col_x(a.x1, ph), .y1 = a.y1 + SEQ_HDR_H,
                        .x2 = seq_col_x(a.x1, ph + 1) - 1, .y2 = a.y2};
        lv_draw_rect(layer, &dsc, &pa);
    }

    /* 键盘光标（选中步 × 选中 lane）白描边；长按手势正在操作的格用强调色描边（力度拖 / 拖画跟随手指） */
    if (s_key.drum) {
        if (s_g_kind != SEQ_G_NONE) {
            draw_outline(layer, seq_col_x(a.x1, s_g_step), seq_row_y(a.y1, s_g_lane), cw, rh, UI_ACCENT);
        }
        if (s_key.valid) {
            draw_outline(layer, seq_col_x(a.x1, s_key.sel_step), seq_row_y(a.y1, s_key.sel_lane), cw, rh,
                         UI_TEXT);
        }
    }
}

lv_obj_t *page_seq_build(lv_obj_t *parent)
{
    s_store = SEQ_NOW;
    s_key = (seq_key_t){.playhead = 0xFF};
    s_key_valid = false;
    s_cols_shown = SEQ_FIT_STEPS;
    memset(s_steps_prev, 0, sizeof(s_steps_prev));
    s_g_active = false;
    s_g_kind = SEQ_G_NONE;
    s_g_hit = (seq_hit_t){.kind = SEQ_HIT_NONE};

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
    lv_obj_add_event_cb(s_names, names_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_names, names_event_cb, LV_EVENT_CLICKED, NULL);

    /* 横滚容器：只横向、无滚动条、无弹性/惯性/链式滚动（截屏确定）。长按手势起手后 scroll_dir
     * 暂置 NONE（gesture_begin/gesture_end），普通拖动才是横滚 */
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

    /* 网格对象是滚动容器的可点子对象：格手势（点 = 切换、长按 = 力度 / 拖画）挂在它的指针事件上，
     * 长按前的拖动由容器横滚 */
    s_grid = lv_obj_create(s_scroll);
    UI_BUILD_CHECK(s_grid);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_scrollable(s_grid, false);
    lv_obj_set_pos(s_grid, 0, 0);
    lv_obj_set_size(s_grid, SEQ_FIT_STEPS * seq_fit_cw(), SEQ_VIEW_H);
    lv_obj_set_clickable(s_grid, true);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(s_grid, grid_event_cb, LV_EVENT_CLICKED, NULL);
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
        .playing = st->core.playing,
        .late = s_store == SEQ_LATE,
        .drum = drum,
        .playhead = 0xFF,
    };
    /* 光标留在 LEN 内（切到短轨 / 换工程）；提示邮箱有新条目就取走并重新计时 */
    if (len != 0u && s_sel_step >= len) s_sel_step = (uint8_t)(len - 1u);
    key.sel_step = s_sel_step;
    key.sel_lane = s_sel_lane;
    seq_hint_t hint;
    portENTER_CRITICAL(&s_hint_mux);
    hint = s_hint;
    portEXIT_CRITICAL(&s_hint_mux);
    if (hint.seq != s_hint_shown.seq) {
        s_hint_shown = hint;
        s_hint_tick = lv_tick_get();
    }
    key.hint = s_hint_shown.seq != 0u && lv_tick_elaps(s_hint_tick) < SEQ_HINT_MS
                   ? (s_hint_shown.error != 0u ? 2u : 1u)
                   : 0u;
    if (key.playing && len != 0u) {
        const uint8_t pos = st->core.step_pos[key.track];
        key.playhead = pos < SLOOP_UI_NSTEP ? (uint8_t)(pos % len) : 0xFF;
    }

    /* 整轨步数据一次取进暂存（每拍 1 次整轨读，不是 64 次单步读）；不可读 = COMPANION 初载中 /
     * 快照不可用 / 非设备选中轨 / LEN 0，此时格不画。 */
    key.valid = len != 0u && sloop_ui_steps(track, s_steps_buf);
    /* 与上一拍逐字节比较（任一步变了就整格重画） */
    bool steps_changed = false;
    for (uint32_t i = 0; i < SLOOP_UI_NSTEP; i++) {
        sloop_ui_step_t s = {0};
        if (i < len && key.valid) s = s_steps_buf[i];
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
    if (key.hint != 0u) {
        snprintf(status_text, sizeof(status_text), "%s", s_hint_shown.text);
    } else {
        snprintf(status_text, sizeof(status_text), "LEN %u | drafts 0 | queue %u", (unsigned)key.len,
                 (unsigned)key.queue);
    }
    const bool first = !s_key_valid;
    const bool bar_changed = first || s_key.track != key.track || s_key.drum != key.drum ||
                             s_key.late != key.late || s_key.hint != key.hint ||
                             strcmp(track_text, s_track_shown) != 0 ||
                             strcmp(voice_text, s_voice_shown) != 0 ||
                             strcmp(status_text, s_status_shown) != 0;
    const bool names_changed = first || s_key.drum != key.drum;
    const bool grid_changed = first || steps_changed || s_key.track != key.track ||
                              s_key.drum != key.drum || s_key.len != key.len ||
                              s_key.valid != key.valid || s_key.playing != key.playing ||
                              s_key.sel_step != key.sel_step || s_key.sel_lane != key.sel_lane;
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
    /* 光标列滚进视口（键盘 ←/→ 把它带出视口时；滚了网格就整格重画） */
    const bool scrolled = first || s_key.sel_step != key.sel_step
                              ? seq_ensure_visible(key.sel_step)
                              : false;
    memcpy(s_steps_prev, s_steps, sizeof(s_steps_prev));
    s_key = key;
    s_key_valid = true;

    if (bar_changed) lv_obj_invalidate(s_bar);
    if (names_changed) lv_obj_invalidate(s_names);
    if (grid_changed || scrolled) {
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
    s_g_active = false;
    s_g_kind = SEQ_G_NONE;
}

/* TAP hit-test（console）：与触摸回调同一命中模型与同一组动作函数。控制条控件还没接动作 ⇒ miss。 */
bool page_seq_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    const seq_hit_t h = seq_hit(x, y);
    if (h.kind == SEQ_HIT_NONE) return false;
    if (out != NULL) *out = (sloop_tap_result_t){.a = h.lane, .b = h.step};
    switch (h.kind) {
    case SEQ_HIT_HEADER:
        if (out != NULL) out->kind = SLOOP_TAP_SEQ_HEADER;
        seq_select_step(h.step);
        break;
    case SEQ_HIT_LANE:
        if (out != NULL) out->kind = SLOOP_TAP_SEQ_LANE;
        seq_select_lane(h.lane);
        break;
    default: {
        if (out != NULL) out->kind = SLOOP_TAP_SEQ_CELL;
        const uint8_t err = seq_toggle(h.step, h.lane, out != NULL ? (uint8_t *)&out->d : NULL,
                                       out != NULL ? (uint16_t *)&out->v : NULL);
        if (out != NULL) out->err = err;
        break;
    }
    }
    return true;
}

/* ------------------------------------------------------------ 键盘（输入任务；不取 LVGL 锁） --- */

bool sloop_ui_seq_page_active(void)
{
    return sloop_ui_current_page() == APP_PAGE_SEQUENCER;
}

/* ←/→ 选中步（0..LEN−1 环绕；dstep=±1）/ ↑/↓ 选中 lane（0..15 环绕；dlane=±1）。页内局部态，
 * 列高亮 / 光标描边 / 滚进视口由 30ms 拍落地。 */
void sloop_ui_seq_cursor_move(int8_t dstep, int8_t dlane)
{
    if (!sloop_ui_seq_page_active()) return;
    if (dstep != 0) {
        const uint8_t len = sloop_ui_seq_len(sloop_ui_selected_track());
        if (len == 0u) return;
        s_sel_step = (uint8_t)((s_sel_step + len + dstep) % len);
        hint_cell(s_sel_step, s_sel_lane, NULL);
    } else if (dlane != 0 && sloop_ui_selected_track() == SEQ_DRUM) {
        s_sel_lane = (uint8_t)((s_sel_lane + (uint8_t)SEQ_ROWS + dlane) % SEQ_ROWS);
        hint_cell(s_sel_step, s_sel_lane, NULL);
    }
}

/* ENTER：切换光标格的 lane 位（与点格同一动作函数的编辑部分）。合成轨（卷帘 5D-1b）无动作。 */
void sloop_ui_seq_cursor_toggle(void)
{
    if (!sloop_ui_seq_page_active() || sloop_ui_selected_track() != SEQ_DRUM) return;
    (void)seq_toggle(s_sel_step, s_sel_lane, NULL, NULL);
}

/* 状态行当前提示（屏幕同源；没有 = NULL）。*seq 是提示序号（每条 +1），console `KEY` 据此只在
 * 有新提示时追加回显。返回指针指向组件内静态缓冲（下一次调用覆盖）。不取 LVGL 锁。 */
const char *sloop_ui_seq_hint_text(uint32_t *seq)
{
    static char text[SEQ_TEXT_LEN];
    uint32_t n = 0;
    text[0] = '\0';
    portENTER_CRITICAL(&s_hint_mux);
    n = s_hint.seq;
    if (n != 0u) snprintf(text, sizeof(text), "%s", s_hint.text);
    portEXIT_CRITICAL(&s_hint_mux);
    if (seq != NULL) *seq = n;
    return text[0] != '\0' ? text : NULL;
}
