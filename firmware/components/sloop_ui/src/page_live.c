/*
 * Live 页（5D-2 Task 4；规格 docs/superpowers/specs/2026-12-06-phase5d2-live-page-design.md §2/§3.2，
 * 上游蓝本 Sloop Go 1.8.0 `LiveScreen.kt` / `DeviceController.kt`）：工具条（PLAY/STOP、BPM·tap tempo、
 * MST 标签 + 滑条、CPU）+ 混音卡（T1..T4 + PERF）+ 27 个 punch-in 垫（LOOP/GLITCH/FILTER/MOD）。
 *
 * 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）：
 *  - 工具条 y∈[0,68)：PLAY / STOP（88×40）、BPM 文本（tap）、`MST KNOB|MST n` 标签 + 160px 滑条、CPU 文本右贴；
 *  - 两张卡 y∈[76,640)：左 MixCard x∈[16,664)、右 FxCard x∈[676,1264)（≈1.15 : 1.05，与上游 Row 的
 *    weight 同比例）；
 *  - MixCard：5 列等宽（T1..T4 + PERF，列宽 121、间距 6）+ 7 行（行高 68、间距 6）。T 列：
 *    STU / DST / CHO / DLY / REV / MUTE / SOLO；**鼓轨（T4）**的 DST·CHO 是空位，REV/DLY 走全局 26/32
 *    （上游 `sends` 列表：null, null, REV→G_DRREV, DLY→G_DRDLY——与上游一样把 REV 放第 4 行、DLY 第 5 行）。
 *    PERF 列：FILL / NEXT BAR / REV THROW / ECHO THROW + 3 个空位；
 *  - FxCard：两列（左 LOOP 3 列 2 行 + GLITCH 3 列 2 行；右 FILTER 4 列 2 行 + MOD 4 列 3 行），组标题
 *    `LOOP HOLD` 等，垫色为上游四组固定色（LOOP 1ECC70 / GLITCH FF621A / FILTER 287CFF / MOD B07CFF；
 *    空闲 = 该色 16% 底 + 1px 边框、按下或生效 = 实色 + 黑字）。
 *
 * 瞬时语义（规格 §2）：垫 / THROW / FILL / STU / 发送 = 按下 = down、松开 = up：
 *  - 垫：CMD_LIVE_FX{a=效果, v=1|0}；THROW：CMD_LIVE_THROW{a=1|2|0}；FILL：CMD_FILL_CONTROL{a=1|0,b=0}；
 *  - STU：按住先读存 (46,48,45)，按上游顺序写 (46,16) (48,127) (45,2)，松开写回原值；
 *  - 发送（DST/CHO/DLY/REV 或鼓轨的全局 REV/DLY）：按住读存原值、写描述符最大值，松开写回；
 *  - MUTE/SOLO/FILL NEXT BAR = 点按（CMD_MUTE / CMD_SOLO / CMD_FILL_CONTROL{b=1}），PLAY/STOP = CMD_PLAY/STOP；
 *  - 滑条：按下/拖动 = CMD_MASTER{值 = floor(x×126/159)}（0..126；brief 的 /160 取不到 126——见
 *    live_slider_value 的注释）；`MST` 标签点按 = 127（交还旋钮）。
 *  **松开必须也发生在**：按住滑出（PRESS_LOST）、测试 indev 取消 / 诊断静默（`LV_EVENT_INDEV_RESET`，
 *  与 PRESS_LOST 同一处理）、离页（update 发现当前页变了 / 页面销毁的 forget）——走
 *  `page_live_release_all()`。**断链（快照 stale）不写也不丢**：update 标记「链路可用后补 up」，
 *  恢复后补发一次 `live_restore`（幂等；不能让读不到的 0 / 旧值覆盖真值），跨执行端才丢弃记录。
 *  **换模式在切换前还原**：`sloop_ui_set_mode` → `page_live_set_mode()`（hold 互斥覆盖
 *  「还原 + state_set_mode 返回」），写在旧执行端完成；切完才补的写会被 `cmd.c` 按新模式分派、
 *  串到新执行端（已复现并修复）。还原被拒而残留的记录只由 update 丢弃；`page_live_release_all`
 *  另对「按住时的执行端 ≠ 现在」直接丢弃（跨执行端绝不写）。本页没有对话框。
 *
 * 读口（两模式同一套，view.h）：CPU / master / throws / FILL 位走 Live 窄口；BPM / 播放 / MUTE / SOLO 走
 * 执行端视图副本（COMPANION 下即设备 LIVE 快照）。LOCAL 没有音频负载计量（DI-110）⇒ CPU 显示 `CPU N/A`
 * 且不是命中区（不显示假的 0%），其余控件两模式等价。按下推满的读存：LOCAL 读引擎该轨真值
 * （sloop_ui_track_param），COMPANION 读设备快照该轨。
 *
 * 点按节奏（BPM 文本 = tap tempo）：本地按最近 3 个间隔算平均 BPM（40..240 钳位）后写 CMD_SET_BPM。
 * 上游 LiveScreen 用 op 2 GLO 白键 15 让设备自己算；Tab5 没有通用层键命令，而用户可见结果相同（BPM 改变、
 * 两种模式下都生效），本页因此走 CMD_SET_BPM（报告记已知差异）。
 *
 * 自绘：一个全页 lv_obj（无样式）+ LV_EVENT_DRAW_MAIN 直画矩形与文本（seq_draw_rect / seq_draw_text，
 * 与 Sequencer 页同一组 helper）；命中用与绘制相同的布局宏，没有第二份坐标。重画按 live_key_t 逐字段比较，
 * 变了才失效本对象（30ms 拍）。
 */
#include "page_live.h"

#include <esp_attr.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "page_seq_roll.h"
#include "param_ids.h"
#include "sloop_core.h"
#include "sloop_ui.h"
#include "theme.h"
#include "view.h"

/* ---- 布局宏（页面区相对坐标；绘制与命中共用） ---- */
#define LIVE_W UI_W
#define LIVE_H (UI_H - UI_TAB_BAR_H)
#define LIVE_DRUM (APP_STATE_TRACKS - 1u)

/* 工具条 */
#define LIVE_TB_BTN_Y 14
#define LIVE_TB_BTN_H 40
#define LIVE_TB_BTN_W 88
#define LIVE_PLAY_X  16
#define LIVE_STOP_X  (LIVE_PLAY_X + LIVE_TB_BTN_W + 8)
#define LIVE_BPM_X   216
#define LIVE_BPM_W   130
#define LIVE_MST_X   360
#define LIVE_MST_W   110
#define LIVE_SLIDER_X 478
#define LIVE_SLIDER_W 160
#define LIVE_CPU_X    1130
#define LIVE_CPU_W    (LIVE_W - LIVE_CPU_X - 16)
#define LIVE_TB_RULE_Y 67

/* 两张卡 */
#define LIVE_CARD_Y 76
#define LIVE_CARD_H 564
#define LIVE_MIX_X  16
#define LIVE_MIX_W  648
#define LIVE_FX_X   676
#define LIVE_FX_W   588
#define LIVE_CARD_PAD 8
#define LIVE_CARD_RADIUS 10

/* MixCard：5 列 × 7 行 */
#define LIVE_COL_GAP   6
#define LIVE_COL_W     121
#define LIVE_COL_PITCH (LIVE_COL_W + LIVE_COL_GAP)
#define LIVE_MIX_X0    (LIVE_MIX_X + LIVE_CARD_PAD)
#define LIVE_MIX_TITLE_Y (LIVE_CARD_Y + LIVE_CARD_PAD)
#define LIVE_MIX_TITLE_H 26
#define LIVE_ROW_Y0    (LIVE_MIX_TITLE_Y + LIVE_MIX_TITLE_H + 8)
#define LIVE_ROW_H     68
#define LIVE_ROW_GAP   6
#define LIVE_ROW_PITCH (LIVE_ROW_H + LIVE_ROW_GAP)
#define LIVE_MIX_COLS  5u
#define LIVE_PERF_COL  (LIVE_MIX_COLS - 1u) /* 最后一列是 PERF；前 4 列 = T1..T4（T4 = 鼓轨） */
#define LIVE_MIX_ROWS  7u
#define LIVE_PAD_RADIUS 8

/* FxCard：两列、四组 */
#define LIVE_FX_X0        (LIVE_FX_X + LIVE_CARD_PAD)
#define LIVE_FX_COL_W     281
#define LIVE_FX_COL_GAP   10
#define LIVE_FX_RIGHT_X   (LIVE_FX_X0 + LIVE_FX_COL_W + LIVE_FX_COL_GAP)
#define LIVE_FX_TITLE_H   20
#define LIVE_FX_TITLE_GAP 2
#define LIVE_FX_GROUP_GAP 8
#define LIVE_FX_PAD_GAP   6
#define LIVE_FX_PAD_W3    ((LIVE_FX_COL_W - 2 * LIVE_FX_PAD_GAP) / 3) /* 89 */
#define LIVE_FX_PAD_W4    ((LIVE_FX_COL_W - 3 * LIVE_FX_PAD_GAP) / 4) /* 65 */
#define LIVE_FX_PAD_H_L   118
#define LIVE_FX_PAD_H_R   94
#define LIVE_FX_PAD_PITCH_L (LIVE_FX_PAD_H_L + LIVE_FX_PAD_GAP)
#define LIVE_FX_PAD_PITCH_R (LIVE_FX_PAD_H_R + LIVE_FX_PAD_GAP)

/* 组 = 标题 + N 行垫；y_pads 由上一组落下（与上游 FxGroupBlock 的权重分配同构） */
typedef struct {
    const char *title;
    uint32_t color;
    uint8_t cols, rows;
    int32_t x, y_pads, pad_w, pad_h, pad_pitch;
} live_group_t;

#define LIVE_FX_Y0 (LIVE_CARD_Y + LIVE_CARD_PAD)
#define LIVE_FX_LEFT_HEAD (LIVE_FX_Y0 + LIVE_FX_TITLE_H + LIVE_FX_TITLE_GAP) /* 左列第一组垫顶 */
#define LIVE_FX_RIGHT_HEAD (LIVE_FX_Y0 + LIVE_FX_TITLE_H + LIVE_FX_TITLE_GAP)
#define LIVE_FX_GLITCH_Y \
    (LIVE_FX_LEFT_HEAD + 2 * LIVE_FX_PAD_PITCH_L - LIVE_FX_PAD_GAP + LIVE_FX_GROUP_GAP + LIVE_FX_TITLE_H + \
     LIVE_FX_TITLE_GAP)
#define LIVE_FX_MOD_Y \
    (LIVE_FX_RIGHT_HEAD + 2 * LIVE_FX_PAD_PITCH_R - LIVE_FX_PAD_GAP + LIVE_FX_GROUP_GAP + LIVE_FX_TITLE_H + \
     LIVE_FX_TITLE_GAP)

/* 命中种类（页内；TAP 结果的 a 用 sloop_live_ctl_t） */
typedef enum {
    LIVE_HIT_NONE = 0, LIVE_HIT_PLAY, LIVE_HIT_STOP, LIVE_HIT_BPM, LIVE_HIT_MST, LIVE_HIT_SLIDER,
    LIVE_HIT_STU, LIVE_HIT_SEND, LIVE_HIT_MUTE, LIVE_HIT_SOLO, LIVE_HIT_FILL, LIVE_HIT_FILL_NEXT,
    LIVE_HIT_THROW_REV, LIVE_HIT_THROW_ECHO, LIVE_HIT_PAD,
} live_hit_kind_t;

typedef struct {
    uint8_t kind;  /* live_hit_kind_t */
    uint8_t track; /* 轨（STU/SEND/MUTE/SOLO）；滑条命中时暂存 0..126 的页面电平 */
    uint8_t id;    /* 发送参数 id（SEND） */
    uint8_t fx;    /* punch 效果（PAD） */
} live_hit_t;

/* 27 个效果（下标 = 协议 effect 0..26；标签与上游 FX_NAMES 逐项相同） */
static const char *const k_fx_label[SLOOP_LIVE_NFX] = {
    "LOOP 4", "LOOP 8", "LOOP 16", "LOOP 32", "STUTTER", "REVERSE", "STOP", "HALF", "LOW",
    "HIGH", "PHONE", "CRUSH", "ALIAS", "GATE", "ECHO", "WOBBLE", "KILL LOW", "KILL MID",
    "KILL HIGH", "REWIND", "OCT UP", "FLANGER", "AUTO-PAN", "FREEZE", "LOOP 8T", "MONO",
    "FADE OUT",
};
/* 四组（顺序 = 上游 FX_GROUPS；col/row 是在本组网格里的位置） */
typedef struct {
    uint8_t fx, col, row;
} live_pad_t;
static const live_pad_t k_loop_pads[] = {{0, 0, 0}, {1, 1, 0}, {2, 2, 0}, {3, 0, 1}, {24, 1, 1}};
static const live_pad_t k_glitch_pads[] = {{4, 0, 0}, {5, 1, 0}, {6, 2, 0}, {7, 0, 1}, {19, 1, 1}, {23, 2, 1}};
static const live_pad_t k_filter_pads[] = {{8, 0, 0}, {9, 1, 0}, {10, 2, 0}, {16, 3, 0}, {17, 0, 1}, {18, 1, 1}};
static const live_pad_t k_mod_pads[] = {{11, 0, 0}, {12, 1, 0}, {13, 2, 0}, {14, 3, 0}, {15, 0, 1},
                                        {20, 1, 1}, {21, 2, 1}, {22, 3, 1}, {25, 0, 2}, {26, 1, 2}};
static const live_pad_t *const k_pads[4] = {k_loop_pads, k_glitch_pads, k_filter_pads, k_mod_pads};
static const uint8_t k_pad_n[4] = {5, 6, 6, 10};

static const live_group_t k_groups[4] = {
    {"LOOP HOLD", 0x1ECC70u, 3u, 2u, LIVE_FX_X0, LIVE_FX_LEFT_HEAD, LIVE_FX_PAD_W3, LIVE_FX_PAD_H_L,
     LIVE_FX_PAD_PITCH_L},
    {"GLITCH HOLD", 0xFF621Au, 3u, 2u, LIVE_FX_X0, LIVE_FX_GLITCH_Y, LIVE_FX_PAD_W3, LIVE_FX_PAD_H_L,
     LIVE_FX_PAD_PITCH_L},
    {"FILTER HOLD", 0x287CFFu, 4u, 2u, LIVE_FX_RIGHT_X, LIVE_FX_RIGHT_HEAD, LIVE_FX_PAD_W4, LIVE_FX_PAD_H_R,
     LIVE_FX_PAD_PITCH_R},
    {"MOD HOLD", 0xB07CFFu, 4u, 3u, LIVE_FX_RIGHT_X, LIVE_FX_MOD_Y, LIVE_FX_PAD_W4, LIVE_FX_PAD_H_R,
     LIVE_FX_PAD_PITCH_R},
};

static int32_t group_title_y(uint8_t g)
{
    return k_groups[g].y_pads - LIVE_FX_TITLE_GAP - LIVE_FX_TITLE_H;
}

/* 控件配色（上游 LiveScreen 的常量） */
#define LIVE_C_SEND  0x287CFFu
#define LIVE_C_MUTE  0xFF621Au
#define LIVE_C_SOLO  0xFFC618u
#define LIVE_C_FILL  0x1ECC70u
#define LIVE_C_THROW 0xB07CFFu
#define LIVE_C_ON    0x000000u /* 实色底上的文字（上游用黑色） */

/* 松手的移动阈（与 Sequencer 页同值） */
#define LIVE_MOVE_PX 12
#define LIVE_TAP_GAP_MS 2000u /* tap tempo：超过 2s 重新起算 */
#define LIVE_TAP_N 3u         /* 平均最近 3 个间隔 */
#define LIVE_HINT_MS 2000u    /* 拒绝提示在 CPU 位顶替的时长 */

#define LIVE_FONT_PAD (&jbmono_14)
#define LIVE_FONT_TITLE (&jbmono_14)
#define LIVE_FONT_BIG (&jbmono_20)

static EXT_RAM_BSS_ATTR lv_obj_t *s_obj;
static EXT_RAM_BSS_ATTR bool s_key_valid;
static EXT_RAM_BSS_ATTR uint8_t s_pressed;    /* 当前按下的控件 kind（绘制反馈） */
static EXT_RAM_BSS_ATTR uint8_t s_press_kind; /* 本次按压命中的控件 kind */
static EXT_RAM_BSS_ATTR int16_t s_press_x, s_press_y;
static EXT_RAM_BSS_ATTR bool s_press_moved;
static EXT_RAM_BSS_ATTR bool s_rejected; /* 最近一条命令被拒（TAP 回显的 err） */
/* 按住态与还原写的串行化：按下/松开在 LVGL 任务，console `TAP` 在 REPL 任务，模式切换在
 * REPL/输入任务。**还原写在锁内完成**，所以「切模式」与「补 up」不会交错到两个执行端
 * （`page_live_release_before_mode_switch` 先还原、`sloop_ui_set_mode` 再切；见文件头）。 */
static SemaphoreHandle_t s_hold_mux;

/* 按住态（同一时刻至多一个瞬时控件；单指对象） */
typedef struct {
    uint8_t kind; /* live_hit_kind_t；NONE = 无 */
    uint8_t track, id, fx;
    uint8_t nval;
    int16_t val[3];
    bool companion; /* 按下时的执行端（换模式 ⇒ 补 up） */
    bool pend;      /* 断链期间到的 up：链路可用后补发（live_restore 幂等），不等用户重松 */
} live_hold_t;
static EXT_RAM_BSS_ATTR live_hold_t s_hold;

/* 每拍比较的绘制键（变了才失效） */
typedef struct {
    uint16_t bpm;
    uint8_t playing, master, throws, fill, cpu, cpu_avail, stale, mute, solo, pressed;
} live_key_t;
static EXT_RAM_BSS_ATTR live_key_t s_key;

/* 拒绝提示（state_apply 回 false：快照不可用 / 诊断冻结）——顶替 CPU 位 2s，不静默吞掉 */
static EXT_RAM_BSS_ATTR char s_hint[24];
static EXT_RAM_BSS_ATTR uint32_t s_hint_tick;

/* tap tempo 的最近间隔（毫秒） */
static EXT_RAM_BSS_ATTR uint32_t s_tap_ms[LIVE_TAP_N];
static EXT_RAM_BSS_ATTR uint8_t s_tap_n;
static EXT_RAM_BSS_ATTR uint32_t s_tap_last;

const char *sloop_ui_live_fx_label(uint8_t fx)
{
    return fx < SLOOP_LIVE_NFX ? k_fx_label[fx] : "?";
}

static bool is_drum(uint8_t track)
{
    return track == LIVE_DRUM;
}

/* 发送行（1..4）的参数：合成轨 = TRACK 33..36；鼓轨只有 REV/DLY，且是全局 26/32（上游 sends 列表）。
 * 返回 0xFF = 该行在鼓轨上是空位（垫也不画）。 */
static uint8_t send_id(uint8_t track, uint8_t row)
{
    if (is_drum(track)) {
        if (row == 3u) return L_G_DRREV; /* 第 4 行 REV */
        if (row == 4u) return L_G_DRDLY; /* 第 5 行 DLY */
        return 0xFFu;
    }
    static const uint8_t ids[4] = {L_P_DIST, L_P_CHOR, L_P_DLY, L_P_REV};
    return row >= 1u && row <= 4u ? ids[row - 1u] : 0xFFu;
}

static bool send_is_global(uint8_t track, uint8_t id)
{
    return is_drum(track) && (id == L_G_DRREV || id == L_G_DRDLY);
}

/* 发送行左边的标签（与 send_id 的行号一致） */
static const char *send_label(uint8_t track, uint8_t row)
{
    static const char *const k_synth[4] = {"DST", "CHO", "DLY", "REV"};
    static const char *const k_drum[2] = {"REV", "DLY"};
    if (!is_drum(track)) return row >= 1u && row <= 4u ? k_synth[row - 1u] : "";
    if (row == 3u) return k_drum[0];
    if (row == 4u) return k_drum[1];
    return "";
}

static int16_t send_max(uint8_t track, uint8_t id)
{
    sloop_desc_t d;
    if (send_is_global(track, id)) {
        if (sloop_core_desc(SLOOP_DESC_GLOBAL, 0, id, &d)) return d.max;
    } else if (sloop_ui_desc_track(track, id, &d)) {
        return d.max;
    }
    return 127;
}

/* 32 位 RGB 混合（a = fg 的不透明度 0..255；等价上游 accent.copy(alpha = 16% / 55%)） */
static uint32_t live_blend(uint32_t fg, uint32_t bg, uint8_t a)
{
    const uint32_t r = (((fg >> 16) & 0xFFu) * a + ((bg >> 16) & 0xFFu) * (255u - a)) / 255u;
    const uint32_t g = (((fg >> 8) & 0xFFu) * a + ((bg >> 8) & 0xFFu) * (255u - a)) / 255u;
    const uint32_t b = ((fg & 0xFFu) * a + (bg & 0xFFu) * (255u - a)) / 255u;
    return (r << 16) | (g << 8) | b;
}

/* ---- 状态写入口：所有动作都经 state_apply（两模式同一分派） ---- */
static bool live_set_param(uint8_t track, uint8_t id, int16_t v)
{
    const edit_cmd_t cmd = {.type = CMD_SET_PARAM, .a = track, .b = id, .v = v};
    return state_apply(&cmd);
}

static bool live_set_global(uint8_t id, int16_t v)
{
    const edit_cmd_t cmd = {.type = CMD_SET_GLOBAL, .a = id, .v = v};
    return state_apply(&cmd);
}

static bool live_send_write(uint8_t track, uint8_t id, int16_t v)
{
    return send_is_global(track, id) ? live_set_global(id, v) : live_set_param(track, id, v);
}

static bool live_cmd(uint8_t type, uint8_t a, uint8_t b, int16_t v)
{
    const edit_cmd_t cmd = {.type = type, .a = a, .b = b, .v = v};
    return state_apply(&cmd);
}

/* 只记提示（不碰 LVGL 对象）：模式切换前补 up 可能在 REPL/输入任务里跑，不能 invalidate。 */
static void live_hint_set(const char *text)
{
    s_rejected = true;
    snprintf(s_hint, sizeof(s_hint), "%s", text);
    s_hint_tick = lv_tick_get();
}

/* 写被拒（执行端不可用 / 队满 / 诊断冻结）的可见提示 + 控件失效；s_obj 为空时同 hint-only
 * （模式切换前的补 up 可能在 REPL / 输入任务里跑，不能 invalidate）。 */
static void live_result(bool applied)
{
    if (applied) return;
    live_hint_set("EDIT REJECTED");
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

static void hold_lock(void)
{
    if (s_hold_mux != NULL) xSemaphoreTake(s_hold_mux, portMAX_DELAY);
}

static void hold_unlock(void)
{
    if (s_hold_mux != NULL) xSemaphoreGive(s_hold_mux);
}

/* 补 up 的写集合：返回 false = 有写被拒（执行端不可用 / 队满 / 诊断冻结）。 */
static bool live_restore(const live_hold_t *h)
{
    bool ok = true;
    switch (h->kind) {
    case LIVE_HIT_STU: {
        static const uint8_t ids[3] = {L_P_SLPAT, L_P_SLDEPTH, L_P_SLCR};
        for (uint8_t i = 0; i < 3u; i++) ok = live_set_param(h->track, ids[i], h->val[i]) && ok;
        break;
    }
    case LIVE_HIT_SEND: ok = live_send_write(h->track, h->id, h->val[0]); break;
    case LIVE_HIT_FILL: ok = live_cmd(CMD_FILL_CONTROL, 0, 0, 0); break;
    case LIVE_HIT_THROW_REV:
    case LIVE_HIT_THROW_ECHO: ok = live_cmd(CMD_LIVE_THROW, 0, 0, 0); break;
    case LIVE_HIT_PAD: ok = live_cmd(CMD_LIVE_FX, h->fx, 0, 0); break;
    default: break;
    }
    return ok;
}

/* 按下：读存原值、写目标值（STU / 发送）或发 down 命令（垫 / THROW / FILL）。
 * 读存 + 记 hold + 写都在这把锁内：切模式的「先还原再切」与它互斥，不会出现「按下还
 * 没写完就被切走」；执行端不可用（COMPANION 快照 stale / 诊断冻结）**不捕获、不写**——
 * 否则会把读不到的值（0）当成原值，松开时覆盖真值。 */
static void live_down(const live_hit_t *h)
{
    live_hold_t cand = {.kind = h->kind};
    hold_lock();
    /* 执行端在锁内取：模式切换也持这把锁，取到的一定是「此刻（并持续到写）」的执行端。 */
    cand.companion = sloop_ui_companion();
    if (cand.companion && sloop_ui_view_stale()) {
        hold_unlock();
        live_hint_set("NO LINK"); /* 不按「已捕获」处理 */
        s_pressed = LIVE_HIT_NONE;
        if (s_obj != NULL) lv_obj_invalidate(s_obj);
        return;
    }
    if (s_hold.kind != LIVE_HIT_NONE) { /* 上一次还原没写成的残留按住：不许两笔叠加 */
        hold_unlock();
        live_hint_set("RELEASE TO RETRY");
        s_pressed = LIVE_HIT_NONE;
        if (s_obj != NULL) lv_obj_invalidate(s_obj);
        return;
    }
    bool ok = true;
    switch (h->kind) {
    case LIVE_HIT_STU: {
        /* 上游 stutterParams = (SLPAT 16, SLDEPTH 127, SLCR 2)：先读存三项，再按序写 */
        static const uint8_t ids[3] = {L_P_SLPAT, L_P_SLDEPTH, L_P_SLCR};
        static const int16_t vals[3] = {16, 127, 2};
        cand.track = h->track;
        cand.nval = 3;
        for (uint8_t i = 0; i < 3u; i++) cand.val[i] = sloop_ui_track_param(h->track, ids[i]);
        s_hold = cand;
        for (uint8_t i = 0; i < 3u; i++) ok = live_set_param(h->track, ids[i], vals[i]) && ok;
        break;
    }
    case LIVE_HIT_SEND: {
        cand.track = h->track;
        cand.id = h->id;
        cand.nval = 1;
        cand.val[0] = send_is_global(h->track, h->id) ? sloop_ui_global_value(h->id)
                                                      : sloop_ui_track_param(h->track, h->id);
        s_hold = cand;
        ok = live_send_write(h->track, h->id, send_max(h->track, h->id));
        break;
    }
    case LIVE_HIT_FILL:
    case LIVE_HIT_THROW_REV:
    case LIVE_HIT_THROW_ECHO:
    case LIVE_HIT_PAD:
        if (h->kind == LIVE_HIT_PAD) cand.fx = h->fx;
        s_hold = cand;
        if (h->kind == LIVE_HIT_FILL) {
            ok = live_cmd(CMD_FILL_CONTROL, 1, 0, 0);
        } else if (h->kind == LIVE_HIT_PAD) {
            ok = live_cmd(CMD_LIVE_FX, h->fx, 0, 1);
        } else {
            ok = live_cmd(CMD_LIVE_THROW,
                          (uint8_t)(h->kind == LIVE_HIT_THROW_REV ? SLOOP_LIVE_THR_REVERB : SLOOP_LIVE_THR_ECHO), 0, 0);
        }
        break;
    default:
        hold_unlock();
        return;
    }
    s_pressed = h->kind;
    hold_unlock();
    live_result(ok);
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

/* 松开：写回原值 / 发 up 命令；重复调用是空操作。所有「补 up」路径的唯一出口。
 * 还原写被拒（队满 / 执行端不可用 / 冻结）⇒ **保留按住记录**并提示「松开重试」：下一次
 * 松开 / 下一次按压的开头 / update 的兜底会再试一次（上游 STU restore 的语义同此：再松一次重试）。 */
void page_live_release_all(void)
{
    hold_lock();
    if (s_hold.kind == LIVE_HIT_NONE) {
        s_pressed = LIVE_HIT_NONE;
        s_press_kind = LIVE_HIT_NONE;
        s_press_moved = false;
        hold_unlock();
        if (s_obj != NULL) lv_obj_invalidate(s_obj);
        return;
    }
    const live_hold_t h = s_hold;
    s_hold.kind = LIVE_HIT_NONE;
    s_pressed = LIVE_HIT_NONE;
    s_press_kind = LIVE_HIT_NONE;
    s_press_moved = false;
    /* 按住时的执行端 ≠ 现在（还原被拒后跨过了一次模式切换）：丢弃，**绝不**把旧执行端的
     * 读存值写到新执行端（真机复现：COMPANION 的 STU 值写进本地参数）。 */
    const bool cross = h.companion != sloop_ui_companion();
    const bool ok = cross ? true : live_restore(&h);
    if (!ok) {
        s_hold = h; /* 保留：再松一次 / 下一拍兜底重试 */
        if (sloop_ui_companion() && sloop_ui_view_stale()) s_hold.pend = true; /* 断链期间到的 up：链路可用后补发 */
    }
    hold_unlock();
    if (!ok) live_hint_set("RELEASE TO RETRY");
    /* 成功时不把 s_rejected 清掉：console TAP 的「按下失败、松开成功」仍要回 ERR（page_live_tap 开头清）。 */
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

/* 模式切换的唯一入口（`sloop_ui_set_mode` 调它）：hold 互斥覆盖「还原 + state_set_mode 返回」，
 * 所以 REPL/输入任务的抢按不能插在还原与切换之间（否则按下会捕获旧端、写到新端）。不碰 LVGL
 * 对象（可能跑在 REPL / 输入任务）：控件由下一拍 update 按键变化失效。 */
void page_live_set_mode(app_mode_t mode)
{
    hold_lock();
    if (s_hold.kind != LIVE_HIT_NONE) {
        const live_hold_t h = s_hold;
        s_hold.kind = LIVE_HIT_NONE;
        s_pressed = LIVE_HIT_NONE;
        s_press_kind = LIVE_HIT_NONE;
        s_press_moved = false;
        if (h.companion != sloop_ui_companion()) {
            /* 更早一次切换的残留（不属于当前执行端）：丢弃，不跨执行端写 */
        } else if (!live_restore(&h)) {
            /* 旧执行端还留着 max：保留记录，下一拍 update 的 stale/mode 兜底只丢弃（不跨执行端写） */
            s_hold = h;
            live_hint_set("RELEASE TO RETRY");
        }
    }
    state_set_mode(mode);
    hold_unlock();
}

/* 丢弃按住记录、不写（仅用于**换执行端**：绝不把旧执行端的值写到新执行端）。断链不丢弃——
 * update 标记 `pend`，链路可用后由 `page_live_release_all` 补发。 */
static void live_discard_hold(void)
{
    hold_lock();
    const bool had = s_hold.kind != LIVE_HIT_NONE;
    s_hold.kind = LIVE_HIT_NONE;
    s_pressed = LIVE_HIT_NONE;
    s_press_kind = LIVE_HIT_NONE;
    s_press_moved = false;
    hold_unlock();
    if (had && s_obj != NULL) lv_obj_invalidate(s_obj);
}

/* ---- 命中模型（与绘制同一组布局宏） ---- */
static bool in_rect(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/* 滑条坐标 → 页面电平 0..126。brief / 上游写 floor(x×126/160)：160 宽时最右一像素只到 125，
 * 126（页面电平最大值）永远取不到；这里用 W−1 = 159 作分母，右端一像素 = 126。除最右一列外
 * 两者只差 ≤1 级（映射宽度 160 vs 159，最大偏差 0.8 级）。 */
static uint8_t live_slider_value(int32_t x)
{
    int32_t rel = x - LIVE_SLIDER_X;
    if (rel < 0) rel = 0;
    if (rel > LIVE_SLIDER_W - 1) rel = LIVE_SLIDER_W - 1;
    return (uint8_t)(rel * 126 / (LIVE_SLIDER_W - 1));
}

static live_hit_t live_hit(int32_t x, int32_t y)
{
    live_hit_t h = {0};
    /* 工具条 */
    if (y >= LIVE_TB_BTN_Y && y < LIVE_TB_BTN_Y + LIVE_TB_BTN_H) {
        if (in_rect(x, y, LIVE_PLAY_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H)) {
            h.kind = LIVE_HIT_PLAY;
        } else if (in_rect(x, y, LIVE_STOP_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H)) {
            h.kind = LIVE_HIT_STOP;
        } else if (in_rect(x, y, LIVE_BPM_X, LIVE_TB_BTN_Y, LIVE_BPM_W, LIVE_TB_BTN_H)) {
            h.kind = LIVE_HIT_BPM;
        } else if (in_rect(x, y, LIVE_MST_X, LIVE_TB_BTN_Y, LIVE_MST_W, LIVE_TB_BTN_H)) {
            h.kind = LIVE_HIT_MST;
        } else if (in_rect(x, y, LIVE_SLIDER_X, LIVE_TB_BTN_Y, LIVE_SLIDER_W, LIVE_TB_BTN_H)) {
            h.kind = LIVE_HIT_SLIDER;
        }
        return h;
    }
    /* MixCard：列 → 行 */
    if (x >= LIVE_MIX_X0 && x < LIVE_MIX_X0 + (int32_t)LIVE_MIX_COLS * LIVE_COL_PITCH - LIVE_COL_GAP) {
        const int32_t col = (x - LIVE_MIX_X0) / LIVE_COL_PITCH;
        if (col >= 0 && col < (int32_t)LIVE_MIX_COLS && (x - LIVE_MIX_X0) % LIVE_COL_PITCH < LIVE_COL_W) {
            const uint8_t track = (uint8_t)col;
            const int32_t rel = y - LIVE_ROW_Y0;
            if (rel >= 0) {
                const int32_t row = rel / LIVE_ROW_PITCH;
                const int32_t inset = rel % LIVE_ROW_PITCH;
                if (row >= 0 && row < (int32_t)LIVE_MIX_ROWS && inset < LIVE_ROW_H) {
                    if (track < LIVE_PERF_COL) {
                        if (row == 0) {
                            h.kind = LIVE_HIT_STU;
                        } else if (row >= 1 && row <= 4) {
                            const uint8_t id = send_id(track, (uint8_t)row);
                            if (id != 0xFFu) { /* 鼓轨的 DST / CHO 空位：miss（不发明控件） */
                                h.kind = LIVE_HIT_SEND;
                                h.id = id;
                            }
                        } else {
                            h.kind = row == 5 ? LIVE_HIT_MUTE : LIVE_HIT_SOLO;
                        }
                    } else if (row == 0) {
                        h.kind = LIVE_HIT_FILL;
                    } else if (row == 1) {
                        h.kind = LIVE_HIT_FILL_NEXT;
                    } else if (row == 2) {
                        h.kind = LIVE_HIT_THROW_REV;
                    } else if (row == 3) {
                        h.kind = LIVE_HIT_THROW_ECHO;
                    }
                    h.track = track;
                }
            }
            return h;
        }
    }
    /* FxCard 的 27 个垫 */
    for (uint8_t g = 0; g < 4u; g++) {
        const live_group_t *gr = &k_groups[g];
        for (uint8_t i = 0; i < k_pad_n[g]; i++) {
            const live_pad_t *p = &k_pads[g][i];
            const int32_t px = gr->x + (int32_t)p->col * (gr->pad_w + LIVE_FX_PAD_GAP);
            const int32_t py = gr->y_pads + (int32_t)p->row * gr->pad_pitch;
            if (in_rect(x, y, px, py, gr->pad_w, gr->pad_h)) {
                h.kind = LIVE_HIT_PAD;
                h.fx = p->fx;
                return h;
            }
        }
    }
    return h;
}

/* ---- 点按动作（物理松手与 console TAP 共用） ---- */
static uint8_t live_master_now(void)
{
    return sloop_ui_live_master();
}

static uint16_t live_tap_tempo(void)
{
    const uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    app_state_t st;
    sloop_ui_view_copy(&st); /* core.bpm（COMPANION 下是设备 LIVE 的 BPM） */
    if (s_tap_last != 0u && now - s_tap_last <= LIVE_TAP_GAP_MS) {
        if (s_tap_n == LIVE_TAP_N) {
            memmove(&s_tap_ms[0], &s_tap_ms[1], sizeof(s_tap_ms[0]) * (LIVE_TAP_N - 1u));
            s_tap_n = LIVE_TAP_N - 1u;
        }
        s_tap_ms[s_tap_n++] = now - s_tap_last;
    } else {
        s_tap_n = 0;
    }
    s_tap_last = now;
    if (s_tap_n == 0u) return st.core.bpm; /* 第一次点：只记时刻 */
    uint32_t sum = 0;
    for (uint8_t i = 0; i < s_tap_n; i++) sum += s_tap_ms[i];
    const uint32_t avg = sum / s_tap_n;
    if (avg == 0u) return st.core.bpm;
    uint32_t v = 60000u / avg;
    if (v < 40u) v = 40u;
    if (v > 240u) v = 240u;
    live_result(live_cmd(CMD_SET_BPM, 0, 0, (int16_t)v));
    return (uint16_t)v;
}

static void live_tap_action(const live_hit_t *h, sloop_tap_result_t *out)
{
    out->kind = SLOOP_TAP_LIVE;
    out->b = h->track;
    out->d = SLOOP_LIVE_TAP;
    switch (h->kind) {
    case LIVE_HIT_PLAY:
        out->a = SLOOP_LIVE_CTL_PLAY;
        out->v = 1;
        live_result(ui_transport_cmd(true));
        break;
    case LIVE_HIT_STOP:
        out->a = SLOOP_LIVE_CTL_STOP;
        live_result(ui_transport_cmd(false));
        break;
    case LIVE_HIT_BPM:
        out->a = SLOOP_LIVE_CTL_BPM;
        out->v = (int16_t)live_tap_tempo();
        break;
    case LIVE_HIT_MST: {
        out->a = SLOOP_LIVE_CTL_MST;
        const bool applied = live_cmd(CMD_MASTER, 127, 0, 0);
        live_result(applied);
        /* 127 成功即交还旋钮（master = 0）；被拒时回读现状，不假装成功 */
        out->v = applied ? 0 : live_master_now();
        break;
    }
    case LIVE_HIT_SLIDER: {
        out->a = SLOOP_LIVE_CTL_MASTER;
        out->v = h->track; /* 命中阶段把坐标折成 0..126 */
        live_result(live_cmd(CMD_MASTER, h->track, 0, 0));
        break;
    }
    case LIVE_HIT_MUTE:
    case LIVE_HIT_SOLO: {
        const bool solo = h->kind == LIVE_HIT_SOLO;
        out->a = solo ? SLOOP_LIVE_CTL_SOLO : SLOOP_LIVE_CTL_MUTE;
        live_result(live_cmd(solo ? CMD_SOLO : CMD_MUTE, h->track, 0, 0));
        app_state_t st;
        sloop_ui_view_copy(&st);
        out->v = solo ? st.core.trk[h->track].solo : st.core.trk[h->track].mute;
        break;
    }
    case LIVE_HIT_FILL_NEXT:
        out->a = SLOOP_LIVE_CTL_FILL_NEXT;
        out->v = 1;
        live_result(live_cmd(CMD_FILL_CONTROL, 0, 1, 0));
        break;
    case LIVE_HIT_STU:
    case LIVE_HIT_SEND:
    case LIVE_HIT_FILL:
    case LIVE_HIT_THROW_REV:
    case LIVE_HIT_THROW_ECHO:
    case LIVE_HIT_PAD:
        /* 瞬时：一对按下+松开 */
        live_down(h);
        switch (h->kind) {
        case LIVE_HIT_STU: out->a = SLOOP_LIVE_CTL_STU; break;
        case LIVE_HIT_SEND: out->a = SLOOP_LIVE_CTL_SEND; out->v = h->id; break;
        case LIVE_HIT_FILL: out->a = SLOOP_LIVE_CTL_FILL; out->v = 1; break;
        case LIVE_HIT_THROW_REV: out->a = SLOOP_LIVE_CTL_THROW_REV; out->v = 1; break;
        case LIVE_HIT_THROW_ECHO: out->a = SLOOP_LIVE_CTL_THROW_ECHO; out->v = 1; break;
        default: out->a = SLOOP_LIVE_CTL_PAD; out->b = h->fx; out->v = 1; break;
        }
        out->d = SLOOP_LIVE_PULSE;
        page_live_release_all();
        break;
    default:
        out->kind = SLOOP_TAP_MISS;
        break;
    }
}

bool page_live_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    /* console TAP 是同步的一对按下+松开：先补齐可能残留的物理按住态（不许两笔叠在一起） */
    if (s_hold.kind != LIVE_HIT_NONE) page_live_release_all();
    live_hit_t h = live_hit(x, y);
    if (h.kind == LIVE_HIT_SLIDER) h.track = live_slider_value(x);
    if (h.kind == LIVE_HIT_NONE) return false;
    sloop_tap_result_t r = {0};
    s_rejected = false;
    live_tap_action(&h, &r);
    if (r.kind != SLOOP_TAP_LIVE) return false;
    r.err = s_rejected ? SLOOP_LIVE_ERR_REJECTED : 0u;
    if (out != NULL) *out = r;
    return true;
}

/* ---- 物理触摸（唯一对象的事件） ---- */
static void live_point(lv_obj_t *obj, int32_t *x, int32_t *y)
{
    lv_indev_t *indev = lv_indev_active();
    lv_area_t a;
    *x = -1;
    *y = -1;
    if (indev == NULL) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_obj_get_coords(obj, &a);
    *x = p.x - a.x1;
    *y = p.y - a.y1;
}

static void live_gesture_press(lv_obj_t *obj)
{
    if (s_hold.kind != LIVE_HIT_NONE) page_live_release_all(); /* 上一次还原没写成的按住：先重试 */
    int32_t x, y;
    live_point(obj, &x, &y);
    s_press_x = (int16_t)x;
    s_press_y = (int16_t)y;
    s_press_moved = false;
    live_hit_t h = live_hit(x, y);
    s_press_kind = h.kind;
    s_pressed = h.kind;
    switch (h.kind) {
    case LIVE_HIT_STU:
    case LIVE_HIT_SEND:
    case LIVE_HIT_FILL:
    case LIVE_HIT_THROW_REV:
    case LIVE_HIT_THROW_ECHO:
    case LIVE_HIT_PAD:
        live_down(&h);
        break;
    case LIVE_HIT_SLIDER:
        live_result(live_cmd(CMD_MASTER, live_slider_value(x), 0, 0));
        break;
    default: break; /* 点按类在松手时动作 */
    }
    if (s_obj != NULL) lv_obj_invalidate(s_obj);
}

static void live_gesture_move(lv_obj_t *obj)
{
    int32_t x, y;
    live_point(obj, &x, &y);
    if (x < 0) return;
    if (!s_press_moved) {
        const int32_t dx = x - s_press_x, dy = y - s_press_y;
        if (dx > LIVE_MOVE_PX || dx < -LIVE_MOVE_PX || dy > LIVE_MOVE_PX || dy < -LIVE_MOVE_PX) {
            s_press_moved = true;
        }
    }
    if (s_press_kind == LIVE_HIT_SLIDER) {
        const uint8_t v = live_slider_value(x);
        /* 页面电平 = v + 1（live_master_now 的 0 = 旋钮）——两边同一编码才比得对 */
        if (v + 1u != live_master_now()) {
            live_result(live_cmd(CMD_MASTER, v, 0, 0));
            if (s_obj != NULL) lv_obj_invalidate(s_obj);
        }
    }
}

static void live_gesture_release(lv_obj_t *obj, bool lost)
{
    const uint8_t kind = s_press_kind;
    s_press_kind = LIVE_HIT_NONE;
    const bool moved = s_press_moved;
    s_press_moved = false;
    switch (kind) {
    case LIVE_HIT_STU:
    case LIVE_HIT_SEND:
    case LIVE_HIT_FILL:
    case LIVE_HIT_THROW_REV:
    case LIVE_HIT_THROW_ECHO:
    case LIVE_HIT_PAD:
        page_live_release_all(); /* 无论滑出 / 丢失都补 up */
        return;
    case LIVE_HIT_SLIDER:
        s_pressed = LIVE_HIT_NONE;
        if (s_obj != NULL) lv_obj_invalidate(obj);
        return;
    default:
        break;
    }
    /* 点按类：松手时仍在同一控件且没有移动才算点按 */
    s_pressed = LIVE_HIT_NONE;
    if (!lost && !moved && kind != LIVE_HIT_NONE) {
        int32_t x, y;
        live_point(obj, &x, &y);
        live_hit_t h = live_hit(x, y);
        if (h.kind == kind) {
            sloop_tap_result_t tmp;
            live_tap_action(&h, &tmp);
        }
    }
    page_live_release_all(); /* kind == NONE 的残留按压也清（幂等） */
    if (s_obj != NULL) lv_obj_invalidate(obj);
}

/* ---- 绘制（坐标 = 页面区相对 + 对象原点偏移；布局宏与命中共用） ---- */
static int32_t s_dx, s_dy; /* 本次绘制的原点偏移 = 对象屏幕坐标 − 页面区坐标 */

static void live_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t radius)
{
    seq_draw_rect(layer, x + s_dx, y + s_dy, w, h, color, radius);
}

static void live_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w, int32_t h,
                      uint32_t color, lv_text_align_t align, const char *text)
{
    const int32_t line = (int32_t)lv_font_get_line_height(font);
    seq_draw_text(layer, font, x + s_dx, y + s_dy + (h - line) / 2, w, line, color, align, text);
}

static void live_pad(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t accent,
                     bool pressed, bool active, const char *label)
{
    const bool on = pressed || active;
    if (on) {
        live_rect(layer, x, y, w, h, accent, LIVE_PAD_RADIUS);
    } else {
        /* 空闲 = 16% 底 + 1px 边框（上游 accent.copy(0.16) + border 0.55） */
        live_rect(layer, x, y, w, h, live_blend(accent, UI_PANEL, 140u), LIVE_PAD_RADIUS);
        live_rect(layer, x + 1, y + 1, w - 2, h - 2, live_blend(accent, UI_PANEL, 41u), LIVE_PAD_RADIUS - 1);
    }
    /* 14pt 等宽下窄垫（65px）的 "KILL HIGH" 需要 76px、带空格会折到第二行；这里按文本
     * 宽度分流：带空格且超宽 ⇒ 在空格处换成两行（竖排居中），否则只把文本盒放宽 4px
     * （2px/边，仍留在 6px 垫间距内）。不动垫矩形/命中（TAP 坐标不变）。 */
    const int32_t adv = (int32_t)lv_font_get_glyph_width(LIVE_FONT_PAD, 'M', '\0');
    const int32_t need = (int32_t)strlen(label) * adv;
    const char *space = strchr(label, ' ');
    if (need > w && space != NULL) {
        char two[32];
        snprintf(two, sizeof(two), "%s", label);
        two[space - label] = '\n';
        const int32_t line = (int32_t)lv_font_get_line_height(LIVE_FONT_PAD);
        seq_draw_text(layer, LIVE_FONT_PAD, x, y + (h - 2 * line) / 2, w, 2 * line,
                      on ? LIVE_C_ON : UI_TEXT, LV_TEXT_ALIGN_CENTER, two);
    } else {
        live_text(layer, LIVE_FONT_PAD, x - 2, y, w + 4, h, on ? LIVE_C_ON : UI_TEXT,
                  LV_TEXT_ALIGN_CENTER, label);
    }
}

static void live_draw_toolbar(lv_layer_t *layer, const live_key_t *k)
{
    char buf[32];
    /* PLAY / STOP */
    if (k->playing != 0u) {
        live_rect(layer, LIVE_PLAY_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H, UI_ACCENT, 8);
        live_text(layer, LIVE_FONT_TITLE, LIVE_PLAY_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H, UI_BG,
                  LV_TEXT_ALIGN_CENTER, "PLAY");
    } else {
        live_rect(layer, LIVE_PLAY_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H,
                  live_blend(UI_ACCENT, UI_PANEL, 41u), 8);
        live_text(layer, LIVE_FONT_TITLE, LIVE_PLAY_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H, UI_TEXT,
                  LV_TEXT_ALIGN_CENTER, "PLAY");
    }
    live_rect(layer, LIVE_STOP_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H, UI_PANEL_HI, 8);
    live_text(layer, LIVE_FONT_TITLE, LIVE_STOP_X, LIVE_TB_BTN_Y, LIVE_TB_BTN_W, LIVE_TB_BTN_H, UI_TEXT,
              LV_TEXT_ALIGN_CENTER, "STOP");
    /* BPM（tap tempo） */
    live_rect(layer, LIVE_BPM_X, LIVE_TB_BTN_Y, LIVE_BPM_W, LIVE_TB_BTN_H, UI_PANEL_HI, 8);
    snprintf(buf, sizeof(buf), "%u BPM", (unsigned)k->bpm);
    live_text(layer, LIVE_FONT_BIG, LIVE_BPM_X, LIVE_TB_BTN_Y, LIVE_BPM_W, LIVE_TB_BTN_H, UI_TEXT,
              LV_TEXT_ALIGN_CENTER, buf);
    /* MST 标签 + 滑条（master = 0 ⇒ 交还旋钮） */
    const bool knob = k->master == 0u;
    if (knob) {
        snprintf(buf, sizeof(buf), "MST KNOB");
    } else {
        snprintf(buf, sizeof(buf), "MST %u", (unsigned)(k->master - 1u));
    }
    live_text(layer, LIVE_FONT_TITLE, LIVE_MST_X, LIVE_TB_BTN_Y, LIVE_MST_W, LIVE_TB_BTN_H,
              knob ? UI_TEXT_DIM : UI_ACCENT, LV_TEXT_ALIGN_CENTER, buf);
    const int32_t sy = LIVE_TB_BTN_Y + LIVE_TB_BTN_H / 2 - 2;
    live_rect(layer, LIVE_SLIDER_X, sy, LIVE_SLIDER_W, 4, UI_PANEL_HI, 2);
    const uint8_t shown = knob ? 100u : (uint8_t)(k->master - 1u); /* 上游 knob 时画在 100/126 处 */
    const int32_t fill_w = (int32_t)((uint32_t)shown * (uint32_t)LIVE_SLIDER_W / 126u);
    if (fill_w > 0) {
        live_rect(layer, LIVE_SLIDER_X, sy, fill_w, 4, knob ? UI_TEXT_DIM : UI_ACCENT, 2);
    }
    int32_t knob_x = LIVE_SLIDER_X + fill_w - 3;
    if (knob_x < LIVE_SLIDER_X) knob_x = LIVE_SLIDER_X;
    if (knob_x > LIVE_SLIDER_X + LIVE_SLIDER_W - 6) knob_x = LIVE_SLIDER_X + LIVE_SLIDER_W - 6;
    live_rect(layer, knob_x, sy - 6, 6, 16, UI_TEXT, 3);
    /* CPU / NO LINK / N/A / 拒绝提示（右贴） */
    uint32_t color = UI_TEXT;
    if (s_hint[0] != '\0' && lv_tick_elaps(s_hint_tick) < LIVE_HINT_MS) {
        snprintf(buf, sizeof(buf), "%s", s_hint);
        color = UI_ERROR;
    } else if (k->stale != 0u) {
        snprintf(buf, sizeof(buf), "NO LINK");
        color = UI_ERROR;
    } else if (k->cpu_avail == 0u) {
        snprintf(buf, sizeof(buf), "CPU N/A");
        color = UI_TEXT_DIM;
    } else {
        snprintf(buf, sizeof(buf), "CPU %u%%", (unsigned)k->cpu);
        if (k->cpu > 85u) color = UI_ERROR;
    }
    live_text(layer, LIVE_FONT_TITLE, LIVE_CPU_X, LIVE_TB_BTN_Y, LIVE_CPU_W, LIVE_TB_BTN_H, color,
              LV_TEXT_ALIGN_RIGHT, buf);
    live_rect(layer, 0, LIVE_TB_RULE_Y, LIVE_W, 1, UI_PANEL_HI, 0);
}

static void live_draw_mix(lv_layer_t *layer, const live_key_t *k)
{
    live_rect(layer, LIVE_MIX_X, LIVE_CARD_Y, LIVE_MIX_W, LIVE_CARD_H, UI_PANEL, LIVE_CARD_RADIUS);
    for (uint8_t t = 0; t < LIVE_MIX_COLS; t++) {
        const int32_t x = LIVE_MIX_X0 + (int32_t)t * LIVE_COL_PITCH;
        live_rect(layer, x, LIVE_MIX_TITLE_Y, LIVE_COL_W, LIVE_CARD_Y + LIVE_CARD_H - LIVE_CARD_PAD - LIVE_MIX_TITLE_Y,
                  live_blend(UI_PANEL_HI, UI_PANEL, 128u), 8);
        char buf[16];
        if (t < LIVE_PERF_COL) {
            snprintf(buf, sizeof(buf), "T%u", (unsigned)(t + 1u));
            live_text(layer, LIVE_FONT_TITLE, x, LIVE_MIX_TITLE_Y, LIVE_COL_W, LIVE_MIX_TITLE_H, ui_track_color(t),
                      LV_TEXT_ALIGN_CENTER, buf);
        } else {
            live_text(layer, LIVE_FONT_TITLE, x, LIVE_MIX_TITLE_Y, LIVE_COL_W, LIVE_MIX_TITLE_H, UI_TEXT,
                      LV_TEXT_ALIGN_CENTER, "PERF");
        }
        for (uint8_t row = 0; row < LIVE_MIX_ROWS; row++) {
            const int32_t y = LIVE_ROW_Y0 + (int32_t)row * LIVE_ROW_PITCH;
            if (t < LIVE_PERF_COL) {
                if (row == 0u) {
                    const bool pressed = s_pressed == LIVE_HIT_STU && s_hold.track == t;
                    live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_SEND, pressed, false, "STU");
                } else if (row >= 1u && row <= 4u) {
                    const uint8_t id = send_id(t, row);
                    if (id == 0xFFu) continue; /* 鼓轨的 DST / CHO 空位 */
                    const bool pressed = s_pressed == LIVE_HIT_SEND && s_hold.track == t && s_hold.id == id;
                    live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_SEND, pressed, false, send_label(t, row));
                } else if (row == 5u) {
                    live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_MUTE, false, ((k->mute >> t) & 1u) != 0u,
                             "MUTE");
                } else {
                    live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_SOLO, false, ((k->solo >> t) & 1u) != 0u,
                             "SOLO");
                }
                continue;
            }
            /* PERF 列（t == LIVE_PERF_COL）：4 个控件 + 3 个空位 */
            if (row == 0u) {
                live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_FILL, s_pressed == LIVE_HIT_FILL,
                         (k->fill & SLOOP_UI_LIVE_FILL_NOW) != 0u, "FILL");
            } else if (row == 1u) {
                live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_FILL, false,
                         (k->fill & SLOOP_UI_LIVE_FILL_NEXT) != 0u, "FILL NEXT BAR");
            } else if (row == 2u) {
                live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_THROW, s_pressed == LIVE_HIT_THROW_REV,
                         (k->throws & SLOOP_LIVE_THR_REVERB) != 0u, "REV THROW");
            } else if (row == 3u) {
                live_pad(layer, x, y, LIVE_COL_W, LIVE_ROW_H, LIVE_C_THROW, s_pressed == LIVE_HIT_THROW_ECHO,
                         (k->throws & SLOOP_LIVE_THR_ECHO) != 0u, "ECHO THROW");
            }
        }
    }
}

static void live_draw_fx(lv_layer_t *layer)
{
    live_rect(layer, LIVE_FX_X, LIVE_CARD_Y, LIVE_FX_W, LIVE_CARD_H, UI_PANEL, LIVE_CARD_RADIUS);
    for (uint8_t g = 0; g < 4u; g++) {
        const live_group_t *gr = &k_groups[g];
        live_text(layer, LIVE_FONT_PAD, gr->x, group_title_y(g), LIVE_FX_COL_W, LIVE_FX_TITLE_H, gr->color,
                  LV_TEXT_ALIGN_LEFT, gr->title);
        for (uint8_t i = 0; i < k_pad_n[g]; i++) {
            const live_pad_t *p = &k_pads[g][i];
            const int32_t px = gr->x + (int32_t)p->col * (gr->pad_w + LIVE_FX_PAD_GAP);
            const int32_t py = gr->y_pads + (int32_t)p->row * gr->pad_pitch;
            const bool pressed = s_pressed == LIVE_HIT_PAD && s_hold.fx == p->fx;
            live_pad(layer, px, py, gr->pad_w, gr->pad_h, gr->color, pressed, false, k_fx_label[p->fx]);
        }
    }
}

static void live_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    s_dx = a.x1;
    s_dy = a.y1;
    live_draw_toolbar(layer, &s_key);
    live_draw_mix(layer, &s_key);
    live_draw_fx(layer);
}

static void live_event_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DRAW_MAIN: live_draw(e); break;
    case LV_EVENT_PRESSED: live_gesture_press(obj); break;
    case LV_EVENT_PRESSING: live_gesture_move(obj); break;
    case LV_EVENT_RELEASED: live_gesture_release(obj, false); break;
    case LV_EVENT_PRESS_LOST: live_gesture_release(obj, true); break;
    case LV_EVENT_INDEV_RESET: live_gesture_release(obj, true); break; /* 测试 indev / 静默取消：只补 up */
    default: break;
    }
}

/* ---- 构建 / 刷新 / 释放 ---- */
lv_obj_t *page_live_build(lv_obj_t *parent)
{
    if (s_hold_mux == NULL) s_hold_mux = xSemaphoreCreateMutex();
    if (s_hold_mux == NULL) return NULL;
    s_obj = lv_obj_create(parent);
    UI_BUILD_CHECK(s_obj);
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_scrollable(s_obj, false);
    lv_obj_set_clickable(s_obj, true);
    lv_obj_set_pos(s_obj, 0, 0);
    lv_obj_set_size(s_obj, LIVE_W, LIVE_H);
    lv_obj_add_event_cb(s_obj, live_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_obj, live_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_obj, live_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_obj, live_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_obj, live_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(s_obj, live_event_cb, LV_EVENT_INDEV_RESET, NULL);
    hold_lock();
    s_hold = (live_hold_t){0};
    s_pressed = LIVE_HIT_NONE;
    s_press_kind = LIVE_HIT_NONE;
    s_press_moved = false;
    hold_unlock();
    s_rejected = false;
    s_key_valid = false;
    s_hint[0] = '\0';
    s_tap_n = 0;
    s_tap_last = 0;
    return parent;
}

void page_live_update(const app_state_t *st)
{
    /* 按住态的兜底：离页（同组子页签也会隐藏本页）⇒ 在**同一执行端**补 up；换执行端 ⇒ 丢弃记录、
     * 绝不跨端写；断链（快照 stale）⇒ 不写也不丢，标记「链路可用后补 up」，恢复后由下一拍补发
     * （live_restore 幂等；正常路径已在 sloop_ui_set_mode 之前还原）。 */
    if (s_hold.kind != LIVE_HIT_NONE) {
        const bool off = sloop_ui_current_page() != APP_PAGE_LIVE;
        const bool mode = (st->mode == APP_MODE_COMPANION) != s_hold.companion;
        if (off) {
            page_live_release_all();
        } else if (mode) {
            live_discard_hold();
        } else if (sloop_ui_view_stale()) {
            hold_lock();
            if (s_hold.kind != LIVE_HIT_NONE) s_hold.pend = true;
            hold_unlock();
        } else if (s_hold.pend) {
            page_live_release_all(); /* 被拒（队满等）时记录保留，下一拍再试 */
        }
    }
    if (s_obj == NULL) return;
    live_key_t k = {
        .bpm = st->core.bpm,
        .playing = st->core.playing ? 1u : 0u,
        .master = sloop_ui_live_master(),
        .throws = sloop_ui_live_throws(),
        .fill = sloop_ui_live_fill(),
        .cpu = sloop_ui_live_cpu(),
        .cpu_avail = sloop_ui_live_cpu_available() ? 1u : 0u,
        .stale = sloop_ui_view_stale() ? 1u : 0u,
        .pressed = s_pressed,
    };
    for (uint8_t t = 0; t < APP_STATE_TRACKS; t++) {
        if (st->core.trk[t].mute) k.mute |= (uint8_t)(1u << t);
        if (st->core.trk[t].solo) k.solo |= (uint8_t)(1u << t);
    }
    if (!s_key_valid || memcmp(&k, &s_key, sizeof(k)) != 0) {
        s_key = k;
        s_key_valid = true;
        lv_obj_invalidate(s_obj);
    }
    /* 拒绝提示到点后让 CPU 位重画回正常值 */
    if (s_hint[0] != '\0' && lv_tick_elaps(s_hint_tick) >= LIVE_HINT_MS) {
        s_hint[0] = '\0';
        lv_obj_invalidate(s_obj);
    }
}

void page_live_forget(void)
{
    /* 调用方（ui.c 的 destroy_group_pages / 构建失败回收）已先 lv_obj_delete 本页对象：先清指针再补 up，
     * 否则 release_all 会对已释放对象调 lv_obj_invalidate（实测 Load access fault）。 */
    s_obj = NULL;
    page_live_release_all(); /* 页面销毁前补齐 up（离页 / 组作用域切换 / 构建失败重试） */
    s_key_valid = false;
    s_pressed = LIVE_HIT_NONE;
    s_press_kind = LIVE_HIT_NONE;
    s_press_moved = false;
    s_hint[0] = '\0';
}
