/*
 * Sequencer 页的钢琴卷帘（sloop_ui 内部接口；5D-1b Task 4 / Task 6）。page_seq.c 持有控制条 / 鼓格 / 对话框 /
 * 键盘派发与页面节拍（update），合成轨的卷帘视图、命中、音符表在这里——网格与卷帘的布局常量也归本文件
 * （控制条的高度除外，见下）：绘制与命中只用这一组宏，没有第二份坐标。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_ui.h"
#include "seq_notes.h"
#include "ui_nav.h"

/* ---- 布局（页面区相对坐标；页面区绝对 y 起点 = UI_TAB_BAR_H）------------------------------------------ */
#define SEQ_W UI_W
#define SEQ_H (UI_H - UI_TAB_BAR_H)

/* 控制条两行：第一行 = 轨 / 模式按钮 / 状态行，第二行 = 工具行（合成轨：SEL / DEL / … / R+；鼓轨只画底）*/
#define SEQ_BAR_H 108
#define SEQ_BAR_ROW1_H 68
#define SEQ_BAR_ROW2_H (SEQ_BAR_H - SEQ_BAR_ROW1_H)

/* 网格视口：滚动容器横跨整页 (0, VIEW_Y, SEQ_W, VIEW_H)；键列 / lane 名列占它最左 SEQ_LANE_W——内容列的
 * 页面区 x = SEQ_VIEW_X + col×格宽 − scroll_x（绘制与命中同一算式） */
#define SEQ_LANE_W 64
#define SEQ_VIEW_Y SEQ_BAR_H
#define SEQ_VIEW_H (SEQ_H - SEQ_VIEW_Y)
#define SEQ_VIEW_X SEQ_LANE_W
#define SEQ_VIEW_W (SEQ_W - SEQ_LANE_W)

#define SEQ_HDR_H 26
#define SEQ_FIT_STEPS 16 /* Fit：一屏 16 步 */
#define SEQ_CW_MIN 4
#define SEQ_CW_MAX 64
#define SEQ_CW_FIT ((SEQ_W - SEQ_LANE_W) / SEQ_FIT_STEPS)
/* 格矩形（绘制 / 命中反算 / 光标描边同一组算式）：origin = 网格对象的左上角 */
static inline int32_t seq_fit_cw(void)
{
    return SEQ_CW_FIT > SEQ_CW_MAX ? SEQ_CW_MAX : (SEQ_CW_FIT < SEQ_CW_MIN ? SEQ_CW_MIN : SEQ_CW_FIT);
}
static inline int32_t seq_col_x(int32_t origin, int32_t col) { return origin + col * seq_fit_cw(); }

/* 钢琴卷帘（合成轨）：128 行、音高 127 在顶。行高档表 k_roll_rh 由 FIT 选（不超过 (VIEW_H−HDR)/span 的最大档，
 * 至少 8）；音符条 = len×cw−3 × rh−4（圆角与把手只在 rh ≥ 12）*/
#define SEQ_ROLL_ROWS 128
#define SEQ_ROLL_MAX_PITCH 127
#define SEQ_ROLL_BODY_H (SEQ_VIEW_H - SEQ_HDR_H)
#define SEQ_ROLL_RH_DEFAULT 16 /* FIT 之前的起始档（页内局部态，首拍合成轨即 FIT）*/
#define SEQ_ROLL_H(rh) (SEQ_HDR_H + SEQ_ROLL_ROWS * (rh)) /* 网格内容高（行高档 rh）*/
#define SEQ_ROLL_RADIUS 4
#define SEQ_ROLL_GRIP_MIN_RH 12
#define SEQ_ROLL_LABEL_MIN_RH 16 /* C 行音名要放得下 14pt 字 */
#define SEQ_EDGE_ZONE_MAX 24     /* 音符两端把手区 = min(0.4×格宽, 24) */
static const uint8_t k_roll_rh[] = {8, 12, 16, 22, 32, 44};

/* ---- 绘制原语（page_seq.c 的控制条 / 鼓格 / 对话框与本文件共用）------------------------------------------ */
void seq_draw_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t radius);
/* 文案指向静态缓冲或字符串字面量 */
void seq_draw_text(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                   lv_text_align_t align, const char *text);
/* 描边（画在矩形内侧 2px；bg 透明）*/
void seq_draw_outline(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color);

/* ---- 状态 ------------------------------------------------------------------------------------------ */
/* 滚动容器（page_seq.c 建；页面不在时 NULL）：命中读它的滚量 */
lv_obj_t *page_seq_scroll_obj(void);
/* 本拍的行高（卷帘 = s_rh；调用方在鼓轨下用自己的行高）；ready = 已选过档（首拍 FIT 之前为假）*/
uint8_t page_seq_roll_rh(void);
bool page_seq_roll_ready(void);
/* 页面重建（page_seq_build）：行高未选过档 ⇒ 取默认档 */
void page_seq_roll_build(void);

/* 音符表：步数据变了 / 从鼓轨切来 / 页面刚重建时由 page_seq_update 调用（绘制与命中共用这一份）*/
void page_seq_roll_refresh(const sloop_ui_step_t steps[SLOOP_UI_NSTEP], uint8_t len);

/* ---- 绘制（grid_draw 的卷帘部分；cx0 / cy0 = 内容原点 = 网格对象左上角 + 键列宽 / 表头高）------------------- */
void page_seq_roll_draw_body(lv_layer_t *layer, const lv_area_t *v, int32_t cx0, int32_t cy0, int32_t cw, int32_t cols,
                             int32_t rh, int32_t r0, int32_t r1, int32_t c0, int32_t c1);
/* 音符条：steps = 本轨步数据（重音 flags），color = 轨色 */
void page_seq_roll_draw_notes(lv_layer_t *layer, int32_t cx0, int32_t cy0, int32_t cw, int32_t rh, int32_t r0, int32_t r1,
                              uint32_t color, const sloop_ui_step_t *steps);
/* 粘性键列（视口最左 SEQ_LANE_W，不透明盖住滚到底下的内容）+ 键列的角格；drum = 只画页面底与角格 */
void page_seq_roll_draw_keys(lv_layer_t *layer, const lv_area_t *v, int32_t cy0, int32_t rh, int32_t r0, int32_t r1,
                             bool drum);

/* ---- 命中 / FIT ------------------------------------------------------------------------------------ */
typedef enum { SEQ_ROLL_HIT_NONE = 0, SEQ_ROLL_HIT_KEYS, SEQ_ROLL_HIT_NOTE, SEQ_ROLL_HIT_CELL } seq_roll_hit_kind_t;
typedef struct {
    uint8_t step;  /* 列号 0..cols−1（NOTE = 音符的起点步）*/
    uint8_t pitch; /* 0..127 */
    uint8_t len;   /* NOTE：音符长度（步）*/
    int8_t edge;   /* NOTE：−1 左缘把手区 / +1 右缘 / 0 音身；其余 0 */
} seq_roll_hit_t;
/* 合成轨的点 (x,y)（页面区相对坐标）落在卷帘的哪里：x < SEQ_LANE_W ⇒ KEYS{pitch}；表头 ⇒ NONE（调用方先判）；
 * 其余按 (step, pitch) 查音符表——有音 ⇒ NOTE，把手区 = min(0.4×格宽, 24)：左缘只在 len > 1 时算；无音 ⇒ CELL。
 * cols = 网格对象当前的列数。只在 LVGL 上下文调用（读 scroll_x/y）。 */
seq_roll_hit_kind_t page_seq_roll_hit(int32_t x, int32_t y, int32_t cols, seq_roll_hit_t *out);

/* 卷帘 FIT（Sloop Go PianoRoll 的 fit 段）：音符表（[0,LEN) 内解码）的最低 / 最高音高——无音 36..60、
 * 单音 ±12、再各留 2 行（钳进 0..127）⇒ 取不超过 (VIEW_H−HDR)/span 的最大档行高（至少 8）；改行高；
 * sx / sy = 目标滚量：竖向让范围居中、横向到第一个音的列（越界由 lv_obj_scroll_to 钳位）。 */
void page_seq_roll_fit(bool valid, int32_t *sx, int32_t *sy);
