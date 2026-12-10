/*
 * TOOLS 页（MIX 组，P4-F Task 6）：上游 TOOLS 页的三个 GO 按钮——CLEAR SEQ / INIT SOUND /
 * NEW（ui_input.c:568-612；清单 012 §4）。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 * - 状态行 (24,20) 28pt、文本右贴（宽 1240）：`READY` / `AGAIN TO CONFIRM` / 上游的三句结果
 *   （`PATTERN CLEARED` / `SOUND INIT` / `NEW LOOP, A-D KEPT`）与拒绝
 *   （`STOP THE SONG FIRST` / `DRUM TRACK: NO SOUND` / `FROZEN`），映射见 theme.h 的
 *   ui_tools_status_text（屏幕与 console `TAP` 回显同源）；
 * - 三张大 chip y=120、360×140、x = 24 + i*384：CLEAR SEQ / INIT SOUND / NEW；chip 下方
 *   (y=280) 一行 20pt 说明（前两项作用于**选中轨**，说明随选轨更新）；
 * - REC 配置行（5D-2 Task 5，从 TRANSPORT 归置过来）y=316：一个自绘可点击对象画标题 + 三格
 *   QNT / MODE / START（x = 24 + i*192、180×56）；文本即 rec 投影（`QNT ON` / `MODE FREE` /
 *   `START NOTE`），点一格翻转该项并发**整份** CMD_REC_CONFIG（另两项取 rec 投影）。COMPANION 下
 *   没有执行端映射：格子画禁用态、标题写 `LOCAL ONLY`，点按回显 ERR rejected 且标题转错误色 2.4s；
 * - 底部提示 (24,596) 16pt。
 *
 * 两段式确认（上游 ui.arm / ui.arm_t = 90 ≈ 1.5s）：第一次点 chip = **预备**——chip 换
 * 强调底色、状态行 `AGAIN TO CONFIRM`；1.5s 内再点同一 chip 才执行（一条 CMD_TOOLS），
 * 超时自动取消；预备期间点另一张 chip = 改为预备那一张。动作语义、走带守卫与返回码
 * 都在状态层/sloop_core_tools，本页只做确认态与文案。
 *
 * 动作的唯一实现是 tools_press()：控件回调与 console `TAP` 注入共用（都持 LVGL 锁），
 * 预备态/超时是页内 UI 局部态（跨组页面重建时复位——离开 MIX 组页面即销毁）。
 * 时钟用 esp_timer 毫秒（上游 ui.arm_t 由 fm1_ms 每帧递减；本页在 30ms UI 拍里比较）。
 *
 * 内存：状态行 + 3 chip + 3 说明 + 提示共 8 个单对象 label + REC 配置行（1 个自绘对象），样式为静态共享 lv_style_t
 * （styles_init 只初始化一次——组作用域下页面会被销毁重建，重跑 lv_style_init 会漏掉
 * props 数组）。
 */
#include "page_tools.h"

#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "theme.h"
#include "view.h"

/* 布局宏：几何同时用于建控件与 TAP 命中（scripts/inject/inject.py 的 TOOLS_* 同名同值） */
#define TOOLS_CHIP_X0    24
#define TOOLS_CHIP_Y     120
#define TOOLS_CHIP_W     360
#define TOOLS_CHIP_H     140
#define TOOLS_CHIP_PITCH 384
#define TOOLS_DESC_Y     280
#define TOOLS_HINT_Y     596
#define TOOLS_ARM_MS     1500u /* 上游 ui.arm_t = 90 帧 ≈ 1.5s */

/* REC 配置行（5D-2 Task 5：从 TRANSPORT 归置过来）：一个自绘可点击对象画标题 + 三格（QNT / MODE / START，
 * 宽 180、间距 192，右端 588）；行顶 316（说明行 280 之下、底部提示 596 之上）。三格与 TRANSPORT 的行同一
 * 语义：点一格 = 整份 CMD_REC_CONFIG（另两项取 rec 投影）。COMPANION 下没有执行端映射 ⇒ 格子画禁用态，
 * 标题注明 LOCAL ONLY；仍可点（回显 ERR + 标题转错误色 2.4s）。 */
#define TOOLS_REC_X0    24
#define TOOLS_REC_Y     316
#define TOOLS_REC_W     180
#define TOOLS_REC_PITCH 192
#define TOOLS_REC_H     56
#define TOOLS_REC_TITLE_H 40
#define TOOLS_REC_CELLS 3u
#define TOOLS_REC_ROW_W (2 * TOOLS_REC_PITCH + TOOLS_REC_W)
#define TOOLS_REC_ERR_MS 2400u

#define TOOLS_NO_ACT 0xFFu

enum { TOOLS_CLR = 0, TOOLS_INIT = 1, TOOLS_NEW = 2, TOOLS_COUNT = 3 };

/* chip → sloop_tool_t：顺序即 CMD_TOOLS 的 action 编号（控制台回显按它取名） */
_Static_assert((int)SLOOP_TOOL_CLRSEQ == TOOLS_CLR && (int)SLOOP_TOOL_INITSOUND == TOOLS_INIT &&
                   (int)SLOOP_TOOL_NEWPRJ == TOOLS_NEW,
               "chip 下标必须等于 sloop_tool_t 的动作编号");

static const char *const k_chip_text[TOOLS_COUNT] = {"CLEAR SEQ", "INIT SOUND", "NEW"};

static lv_obj_t *s_status;
static lv_obj_t *s_chip[TOOLS_COUNT];
static lv_obj_t *s_desc[TOOLS_COUNT];
static lv_obj_t *s_rec_row; /* REC 配置行：一个自绘可点击对象画标题 + 三格 */

static lv_style_t s_st_chip;
static lv_style_t s_st_chip_armed;
static lv_style_t s_st_desc;
static lv_style_t s_st_hint;

/* 页内 UI 局部态：预备中的动作（TOOLS_NO_ACT = 无）与其时刻、最近一次执行的动作 */
static uint8_t s_arm = TOOLS_NO_ACT;
static uint32_t s_arm_ms;
static uint8_t s_act = TOOLS_NO_ACT;

/* 脏检查缓存 */
static int8_t s_arm_shown = -1;
static int8_t s_track_shown = -1;
static uint32_t s_status_key = 0xFFFFFFFFu;
static char s_status_buf[48];  /* 状态行文本（LVGL 任务写、喂给 label） */
static char s_status_echo[48]; /* console TAP 回显专用（另一任务，避免与定时器交错写） */

/* REC 配置行：三格的显示文本（自绘读）与拒绝时刻（LVGL 任务写、回显只报告 err） */
static char s_rec_text[TOOLS_REC_CELLS][12];
static uint32_t s_rec_err_until; /* 0 = 无错误提示；否则错误底色持续到这个 esp_timer 毫秒 */
static int8_t s_rec_companion = -1; /* 已画的模式（-1 = 尚未画）*/

static void styles_init(void)
{
    /* 只初始化一次：组作用域下页面会反复销毁/重建，lv_style_init 会 memzero 掉
     * 已分配的 props 数组（LVGL 在 ASSERT_STYLE 下也会告警「Potential memory leak」） */
    static bool done;
    if (done) {
        lv_style_set_bg_color(&s_st_chip, lv_color_hex(UI_PANEL_HI));
        lv_style_set_text_color(&s_st_chip, lv_color_hex(UI_TEXT));
        lv_style_set_bg_color(&s_st_chip_armed, lv_color_hex(UI_ACCENT));
        lv_style_set_text_color(&s_st_chip_armed, lv_color_hex(UI_BG));
        lv_style_set_text_color(&s_st_desc, lv_color_hex(UI_TEXT_DIM));
        lv_style_set_text_color(&s_st_hint, lv_color_hex(UI_TEXT_DIM));
        return;
    }
    done = true;

    /* 大 chip：28pt 居中（140 高、行高 ~36：上下各 52） */
    lv_style_init(&s_st_chip);
    lv_style_set_radius(&s_st_chip, 16);
    lv_style_set_bg_opa(&s_st_chip, LV_OPA_COVER);
    lv_style_set_bg_color(&s_st_chip, lv_color_hex(UI_PANEL_HI));
    lv_style_set_text_font(&s_st_chip, &jbmono_28);
    lv_style_set_text_color(&s_st_chip, lv_color_hex(UI_TEXT));
    lv_style_set_text_align(&s_st_chip, LV_TEXT_ALIGN_CENTER);
    lv_style_set_pad_top(&s_st_chip, 52);

    /* 预备态：强调底色（叠加在 s_st_chip 之上，按状态 add/remove） */
    lv_style_init(&s_st_chip_armed);
    lv_style_set_bg_color(&s_st_chip_armed, lv_color_hex(UI_ACCENT));
    lv_style_set_text_color(&s_st_chip_armed, lv_color_hex(UI_BG));

    lv_style_init(&s_st_desc);
    lv_style_set_text_font(&s_st_desc, &jbmono_20);
    lv_style_set_text_color(&s_st_desc, lv_color_hex(UI_TEXT_DIM));

    lv_style_init(&s_st_hint);
    lv_style_set_text_font(&s_st_hint, &jbmono_14);
    lv_style_set_text_color(&s_st_hint, lv_color_hex(UI_TEXT_DIM));
}

static uint32_t tools_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void refresh(void)
{
    app_state_t st;
    state_get_copy(&st);
    page_tools_update(&st);
}

/* 动作的唯一实现（LVGL 上下文、调用方已持锁；控件回调与 TAP 的共同路径）：
 * 返回 true = 本次点按进入/保持预备态（未执行）；false = 已执行（一条 CMD_TOOLS）。 */
static bool tools_press(uint8_t act)
{
    const uint32_t now = tools_now_ms();
    /* 窗口在这里也判（不只是 update 拍里清预备）：两击之间若没有 UI 拍——quiesce 期间、或
     * 两次注入同一拍——过了 1.5s 的旧预备不得执行（终审 B）。 */
    if (s_arm != act || now - s_arm_ms >= TOOLS_ARM_MS) {
        s_arm = act;
        s_arm_ms = now;
        return true;
    }
    s_arm = TOOLS_NO_ACT;
    s_act = act;
    const edit_cmd_t cmd = {.type = CMD_TOOLS, .a = act};
    state_apply(&cmd);
    return false;
}

static void chip_clicked_cb(lv_event_t *e)
{
    (void)tools_press((uint8_t)(uintptr_t)lv_event_get_user_data(e));
    refresh();
}

/* ---- REC 配置行（5D-2 Task 5：原 TRANSPORT 的 QNT / MODE / START）-------------------------------
 * 点一格 = 整份三元组 CMD_REC_CONFIG（另两项取 rec 投影；状态层成功后同拍重取投影）。返回 0 = 已受理，
 * 1 = 执行端拒绝（COMPANION 无映射 / 队列满），否则 app_seq_status_t。写后回读放 out_value。 */
static uint8_t rec_press(uint8_t cell, uint8_t *out_value)
{
    app_state_t st;
    state_get_copy(&st);
    uint8_t v[TOOLS_REC_CELLS] = {st.rec.quant_off ? 1u : 0u, st.rec.tempo_mode ? 1u : 0u,
                                  st.rec.count_mode ? 1u : 0u};
    v[cell] ^= 1u;
    const edit_cmd_t cmd = {.type = CMD_REC_CONFIG, .a = v[0], .b = v[1], .v = v[2]};
    uint8_t err = 0;
    if (!state_apply(&cmd)) {
        err = 1;
    } else {
        const uint8_t status = state_read_seq_status();
        if (status != SEQ_STATUS_OK && status != SEQ_STATUS_IDLE) err = status;
    }
    state_get_copy(&st);
    if (out_value != NULL)
        *out_value = cell == 0u ? (st.rec.quant_off ? 1u : 0u)
                     : cell == 1u ? (st.rec.tempo_mode ? 1u : 0u)
                                  : (st.rec.count_mode ? 1u : 0u);
    if (err != 0u) {
        s_rec_err_until = tools_now_ms() + TOOLS_REC_ERR_MS;
        /* 对象 remove_style_all 后 LVGL 不会自己失效：窗口起点的这次重绘必须显式请求，否则标题的
         * `REC CONFIG: REJECTED` 要等下一次文本/模式变化才出现（恒错过 2.4s 窗口）。 */
        if (s_rec_row != NULL) lv_obj_invalidate(s_rec_row);
    }
    return err;
}

/* 绘制：标题（16pt；平时 UI_TEXT_DIM，拒绝后 2.4s 内 UI_ERROR；COMPANION 下写 LOCAL ONLY）+ 三格（圆角底 +
 * 居中 16pt 文本，格间 12px 缝）。 */
static void rec_row_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t row;
    lv_obj_get_coords(lv_event_get_target_obj(e), &row);
    const bool companion = sloop_ui_companion();
    const bool err = s_rec_err_until != 0u && tools_now_ms() < s_rec_err_until;
    const char *title = err ? "REC CONFIG: REJECTED"
                       : companion ? "REC CONFIG  LOCAL ONLY"
                                   : "REC CONFIG";
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.base.layer = layer;
    label.font = &jbmono_14;
    label.color = lv_color_hex(err ? UI_ERROR : UI_TEXT_DIM);
    label.align = LV_TEXT_ALIGN_LEFT;
    label.text = title;
    label.text_local = false;
    lv_area_t ta = {.x1 = row.x1, .y1 = row.y1 + 8, .x2 = row.x1 + TOOLS_REC_ROW_W - 1,
                    .y2 = row.y1 + TOOLS_REC_TITLE_H};
    lv_draw_label(layer, &label, &ta);
    for (uint32_t i = 0; i < TOOLS_REC_CELLS; i++) {
        const int32_t x = row.x1 + (int32_t)i * TOOLS_REC_PITCH;
        const int32_t y = row.y1 + TOOLS_REC_TITLE_H;
        lv_area_t area = {.x1 = x, .y1 = y, .x2 = x + TOOLS_REC_W - 1, .y2 = y + TOOLS_REC_H - 1};
        lv_draw_rect_dsc_t rect;
        lv_draw_rect_dsc_init(&rect);
        rect.base.layer = layer;
        rect.bg_color = lv_color_hex(companion ? UI_PANEL : UI_PANEL_HI);
        rect.bg_opa = LV_OPA_COVER;
        rect.radius = 12;
        lv_draw_rect(layer, &rect, &area);
        lv_draw_label_dsc_t cell;
        lv_draw_label_dsc_init(&cell);
        cell.base.layer = layer;
        cell.font = &jbmono_14;
        cell.color = lv_color_hex(companion ? UI_TEXT_DIM : UI_TEXT);
        cell.align = LV_TEXT_ALIGN_CENTER;
        cell.text = s_rec_text[i];
        cell.text_local = false;
        lv_area_t ca = {.x1 = x, .y1 = y + 18, .x2 = x + TOOLS_REC_W - 1, .y2 = y + TOOLS_REC_H - 1};
        lv_draw_label(layer, &cell, &ca);
    }
}

/* 点击：指针落在哪一格就翻转哪一项（分格与绘制 / TAP 同一组宏）。 */
static void rec_row_event_cb(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: rec_row_draw(e); break;
    case LV_EVENT_CLICKED: {
        lv_indev_t *indev = lv_indev_active();
        if (indev == NULL) return;
        lv_point_t p;
        lv_indev_get_point(indev, &p);
        lv_area_t a;
        lv_obj_get_coords(lv_event_get_target_obj(e), &a);
        const int32_t off = p.x - a.x1;
        const int32_t cell = off / TOOLS_REC_PITCH;
        if (cell < 0 || cell >= (int32_t)TOOLS_REC_CELLS || off % TOOLS_REC_PITCH >= TOOLS_REC_W ||
            p.y < a.y1 + TOOLS_REC_TITLE_H)
            return;
        (void)rec_press((uint8_t)cell, NULL);
        refresh();
        break;
    }
    default: break;
    }
}

bool page_tools_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    for (uint8_t i = 0; i < TOOLS_COUNT; i++) {
        const int32_t cx = TOOLS_CHIP_X0 + (int32_t)i * TOOLS_CHIP_PITCH;
        if (x < cx || x >= cx + TOOLS_CHIP_W || y < TOOLS_CHIP_Y ||
            y >= TOOLS_CHIP_Y + TOOLS_CHIP_H)
            continue;
        const bool armed = tools_press(i);
        refresh();
        if (out != NULL) {
            out->kind = SLOOP_TAP_TOOLS;
            out->a = i;
            out->v = armed ? 1 : 0; /* 1 = 进入/保持预备态（未执行） */
        }
        return true;
    }
    /* REC 配置行：只命中三格（标题行 / 格间缝 miss，与其它 chip 的间距一致） */
    if (x >= TOOLS_REC_X0 && x < TOOLS_REC_X0 + TOOLS_REC_ROW_W && y >= TOOLS_REC_Y + TOOLS_REC_TITLE_H &&
        y < TOOLS_REC_Y + TOOLS_REC_TITLE_H + TOOLS_REC_H) {
        const int32_t off = x - TOOLS_REC_X0;
        const int32_t cell = off / TOOLS_REC_PITCH;
        if (cell < (int32_t)TOOLS_REC_CELLS && off % TOOLS_REC_PITCH < TOOLS_REC_W) {
            uint8_t value = 0;
            const uint8_t err = rec_press((uint8_t)cell, &value);
            refresh();
            if (out != NULL) {
                out->kind = SLOOP_TAP_TOOLS;
                out->a = (uint8_t)(TOOLS_COUNT + cell); /* 3 QNT / 4 MODE / 5 START（console 回显的接口）*/
                out->v = value;                         /* 写后回读（失败 = 写前真值）*/
                out->err = err;
            }
            return true;
        }
    }
    return false;
}

lv_obj_t *page_tools_build(lv_obj_t *parent)
{
    styles_init();
    /* 懒建/组作用域重建：控件是全新的，复位脏检查缓存、预备态（离开本页即取消）与
     * 「最近一次执行」（与 FILE 页同一取舍：重新进页不重放上一次的结果，状态行回 READY）。 */
    s_arm = TOOLS_NO_ACT;
    s_act = TOOLS_NO_ACT;
    memset(s_chip, 0, sizeof(s_chip));
    memset(s_desc, 0, sizeof(s_desc));
    memset(s_rec_text, 0, sizeof(s_rec_text));
    s_rec_row = NULL;
    s_rec_err_until = 0;
    s_rec_companion = -1;
    s_arm_shown = -1;
    s_track_shown = -1;
    s_status_key = 0xFFFFFFFFu;

    s_status = lv_label_create(parent);
    UI_BUILD_CHECK(s_status);
    lv_label_set_text(s_status, "READY");
    lv_obj_set_size(s_status, 1240, 40);
    lv_obj_set_style_text_font(s_status, &jbmono_28, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(UI_TEXT_DIM), 0);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_status, 24, 20);

    for (uint8_t i = 0; i < TOOLS_COUNT; i++) {
        lv_obj_t *chip = lv_label_create(parent);
        UI_BUILD_CHECK(chip);
        lv_obj_set_clickable(chip, true);
        lv_obj_set_pos(chip, TOOLS_CHIP_X0 + (int32_t)i * TOOLS_CHIP_PITCH, TOOLS_CHIP_Y);
        lv_obj_set_size(chip, TOOLS_CHIP_W, TOOLS_CHIP_H);
        lv_obj_add_style(chip, &s_st_chip, 0);
        lv_label_set_text(chip, k_chip_text[i]);
        lv_obj_add_event_cb(chip, chip_clicked_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        s_chip[i] = chip;

        s_desc[i] = lv_label_create(parent);
        UI_BUILD_CHECK(s_desc[i]);
        lv_obj_add_style(s_desc[i], &s_st_desc, 0);
        lv_obj_set_pos(s_desc[i], TOOLS_CHIP_X0 + (int32_t)i * TOOLS_CHIP_PITCH + 8,
                       TOOLS_DESC_Y);
        /* 盒宽用整段 chip 间距（368）而不是 chip 内宽（344）：14pt 等宽下
         * `TRACK 1  ·  DEFAULTS, PRESET 1` 需要 360px，否则末字换行（只改文本盒）。 */
        lv_obj_set_width(s_desc[i], TOOLS_CHIP_PITCH - 16);
    }

    lv_obj_t *hint = lv_label_create(parent);
    UI_BUILD_CHECK(hint);
    lv_label_set_text(hint,
                      "TAP = ARM, TAP AGAIN WITHIN 1.5 S = RUN   |   SECTIONS A-D AND SETTINGS "
                      "ARE KEPT");
    lv_obj_add_style(hint, &s_st_hint, 0);
    lv_obj_set_pos(hint, 24, TOOLS_HINT_Y);

    /* REC 配置行：一个自绘可点击对象（标题 + 三格）。文本来自 s_rec_text（update 脏检查后改写并失效本对象）。 */
    s_rec_row = lv_obj_create(parent);
    UI_BUILD_CHECK(s_rec_row);
    lv_obj_remove_style_all(s_rec_row);
    lv_obj_set_scrollable(s_rec_row, false);
    lv_obj_set_clickable(s_rec_row, true);
    lv_obj_set_pos(s_rec_row, TOOLS_REC_X0, TOOLS_REC_Y);
    lv_obj_set_size(s_rec_row, TOOLS_REC_ROW_W, TOOLS_REC_TITLE_H + TOOLS_REC_H);
    lv_obj_add_event_cb(s_rec_row, rec_row_event_cb, LV_EVENT_ALL, NULL);
    return parent;
}

void page_tools_update(const app_state_t *st)
{
    /* 预备超时：1.5s 内没有第二次点按 ⇒ 取消（芯片回普通底色、状态行回上一次结果） */
    if (s_arm != TOOLS_NO_ACT && tools_now_ms() - s_arm_ms > TOOLS_ARM_MS)
        s_arm = TOOLS_NO_ACT;

    if ((int8_t)s_arm != s_arm_shown) {
        s_arm_shown = (int8_t)s_arm;
        for (uint8_t i = 0; i < TOOLS_COUNT; i++) {
            if (s_chip[i] == NULL) continue;
            if (i == s_arm) lv_obj_add_style(s_chip[i], &s_st_chip_armed, 0);
            else lv_obj_remove_style(s_chip[i], &s_st_chip_armed, 0);
        }
    }

    /* 说明行：CLEAR/INIT 作用于选中轨（NEW 是全部轨） */
    const uint8_t track = st->core.selected_track < APP_STATE_TRACKS ? st->core.selected_track : 0u;
    if ((int8_t)track != s_track_shown) {
        s_track_shown = (int8_t)track;
        char buf[72];
        snprintf(buf, sizeof(buf), "TRACK %u  ·  UNDO IN SEQ", (unsigned)track + 1u);
        if (s_desc[TOOLS_CLR] != NULL) lv_label_set_text(s_desc[TOOLS_CLR], buf);
        snprintf(buf, sizeof(buf), "TRACK %u  ·  DEFAULTS, PRESET 1", (unsigned)track + 1u);
        if (s_desc[TOOLS_INIT] != NULL) lv_label_set_text(s_desc[TOOLS_INIT], buf);
        if (s_desc[TOOLS_NEW] != NULL)
            lv_label_set_text(s_desc[TOOLS_NEW], "EVERY TRACK  ·  LOOP MODE");
    }

    /* REC 配置行：三格文本 = rec 投影（CMD_REC_CONFIG 成功后同拍刷新）。拒绝底色的 2.4s 窗口在这里过期并重画
     * （COMPANION 的 LOCAL ONLY 标题也随模式重画）。 */
    {
        char buf[12];
        bool changed = false;
        snprintf(buf, sizeof(buf), "QNT %s", st->rec.quant_off ? "OFF" : "ON");
        changed |= strcmp(s_rec_text[0], buf) != 0;
        snprintf(s_rec_text[0], sizeof(s_rec_text[0]), "%s", buf);
        snprintf(buf, sizeof(buf), "MODE %s", st->rec.tempo_mode ? "TEMPO" : "FREE");
        changed |= strcmp(s_rec_text[1], buf) != 0;
        snprintf(s_rec_text[1], sizeof(s_rec_text[1]), "%s", buf);
        snprintf(buf, sizeof(buf), "START %s", st->rec.count_mode ? "COUNT" : "NOTE");
        changed |= strcmp(s_rec_text[2], buf) != 0;
        snprintf(s_rec_text[2], sizeof(s_rec_text[2]), "%s", buf);
        if (s_rec_err_until != 0u && tools_now_ms() >= s_rec_err_until) {
            s_rec_err_until = 0;
            changed = true;
        }
        const int8_t companion = sloop_ui_companion() ? 1 : 0;
        if (companion != s_rec_companion) {
            s_rec_companion = companion;
            changed = true;
        }
        if (changed && s_rec_row != NULL) lv_obj_invalidate(s_rec_row);
    }

    /* 状态行：预备 > 最近一次执行的结果；四要素不变就不动文本。 */
    const bool drum = track == APP_STATE_TRACKS - 1u;
    uint32_t key = (uint32_t)s_arm | ((uint32_t)s_act << 8) | ((uint32_t)st->tools_status << 16) |
                   ((uint32_t)drum << 24);
    if (key != s_status_key) {
        s_status_key = key;
        const uint8_t shown = s_arm != TOOLS_NO_ACT ? s_arm : s_act;
        ui_tools_status_text(s_status_buf, sizeof(s_status_buf), shown, s_arm != TOOLS_NO_ACT,
                             st->tools_status, drum);
        lv_label_set_text(s_status, s_status_buf);
        lv_obj_set_style_text_color(
            s_status, lv_color_hex(ui_tools_status_color(shown, s_arm != TOOLS_NO_ACT,
                                                         st->tools_status)),
            0);
    }
}

const char *page_tools_status_text(void)
{
    app_state_t st;
    state_get_copy(&st);
    const uint8_t track = st.core.selected_track < APP_STATE_TRACKS ? st.core.selected_track : 0u;
    const uint8_t shown = s_arm != TOOLS_NO_ACT ? s_arm : s_act;
    return ui_tools_status_text(s_status_echo, sizeof(s_status_echo), shown, s_arm != TOOLS_NO_ACT,
                                st.tools_status, track == APP_STATE_TRACKS - 1u);
}
