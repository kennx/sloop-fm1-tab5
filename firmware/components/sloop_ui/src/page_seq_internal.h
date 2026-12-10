#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "page_seq_roll.h"
#include "sloop_state.h"
#include "sloop_ui.h"
#include "theme.h"

#define SEQ_ROWS SLOOP_UI_LANES
#define SEQ_DRUM (APP_STATE_TRACKS - 1u)
#define SEQ_TEXT_LEN 48
#define SEQ_BAR_RADIUS 8
#define SEQ_FONT_BAR (&jbmono_14)

#define SEQ_ERR_REJECTED SLOOP_SEQ_ERR_REJECTED
#define SEQ_ERR_UNAVAILABLE SLOOP_SEQ_ERR_UNAVAILABLE

typedef enum { SEQ_HIT_NONE = 0, SEQ_HIT_HEADER, SEQ_HIT_CELL, SEQ_HIT_LANE, SEQ_HIT_BAR, SEQ_HIT_DIALOG,
               SEQ_HIT_NOTE, SEQ_HIT_KEYS, SEQ_HIT_STEPDLG } seq_hit_kind_t;
typedef struct {
    uint8_t kind;  /* seq_hit_kind_t */
    uint8_t step;  /* 绝对步号 0..63（表头 / 格 / 卷帘空格；音符 = 它的起点步）*/
    uint8_t btn;   /* 控制条按钮（SLOOP_SEQ_BTN_*）/ 对话框选项（SEQ_DLG_*）/ 步对话框控件（SLOOP_SEQ_SD_*）*/
    uint8_t pitch; /* 卷帘行 0..127（CELL 空格 / NOTE / KEYS）/ 步对话框的屏上钢琴键（48..71）*/
    int8_t edge;   /* NOTE：−1 左缘把手区 / +1 右缘 / 0 音身；STEPDLG = 鼓步对话框 LVL / RAT 芯片的档（0..3）；其余 0 */
    uint8_t lane;  /* 格 / lane 名 0..15；STEPDLG = 鼓 lane / 锁列表行 / 锁选择器条目 */
} seq_hit_t;

/* 对话框选项 = s_dialog 的值（0 = 关闭）；焦点默认在 CANCEL 上（误触不会发出或丢弃草稿）*/
enum { SEQ_DLG_CLOSED = 0, SEQ_DLG_SEND_ALL = 1, SEQ_DLG_DISCARD = 2, SEQ_DLG_CANCEL = 3,
       SEQ_DLG_STEP_SYNTH = 4, SEQ_DLG_STEP_DRUM = 5, SEQ_DLG_LOCK_PICK = 6 };

static inline uint8_t seq_get2(const uint8_t *packed, uint8_t lane)
{
    return (uint8_t)((packed[lane / 4u] >> (2u * (lane % 4u))) & 3u);
}

uint8_t page_seq_dialog_get(void);
void page_seq_dialog_set(uint8_t dialog);
void page_seq_cursor_set(uint8_t step);
const sloop_ui_step_t *page_seq_steps(void);
uint8_t seq_lane_edit(uint8_t step, uint8_t lane, int8_t set, int8_t lvl, int8_t rat, uint8_t *bit, uint16_t *mask);
void page_seq_hint_cell(uint8_t step, uint8_t lane, const char *state);
void page_seq_hint_result(uint8_t err, uint8_t step, uint8_t lane);
