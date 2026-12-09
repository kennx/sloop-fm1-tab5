/*
 * Samples 页的控件编号（5E-2 Task 10）：SLOOP_TAP_SAMPLE_UI 的 `a`，也是 console
 * `TAP` 回显与注入脚本的接口。纯数据头（无 LVGL），host 单测（knob-test）与固件同源。
 *
 * 槽选择 / ERASE 仍走既有的 SLOOP_TAP_SAMPLE_SLOT / SLOOP_TAP_SAMPLE_ACTION（P4-D
 * Task 8 的语义不变）；本表覆盖其余控件。数值只增不重排。
 */
#pragma once

#include <stdint.h>

#define SLOOP_SAMPLE_MAX_FILES 16u
#define SLOOP_SAMPLE_MAX_MARKS 16u
#define SLOOP_SAMPLE_MAX_PADS 16u

typedef enum {
    SLOOP_SAMPLE_CTL_SLOT_MENU = 0, /* 页眉槽下拉（打开/关闭） */
    SLOOP_SAMPLE_CTL_NAME,          /* 名字输入（文本模态） */
    SLOOP_SAMPLE_CTL_SEND,          /* Send → sample_job_build_slot */
    SLOOP_SAMPLE_CTL_PLAYON,        /* Play on 1/2/3：b = 轨 0..2 */
    SLOOP_SAMPLE_CTL_FILES,         /* Files 模式 chip */
    SLOOP_SAMPLE_CTL_CHOP,          /* Chop 模式 chip */
    SLOOP_SAMPLE_CTL_OPEN,          /* Open（文件列表） */
    SLOOP_SAMPLE_CTL_CLEAR,         /* Clear list */
    SLOOP_SAMPLE_CTL_FILE_PLAY,     /* 文件行播放：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_ROOT_DN,  /* 根音 −：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_ROOT_UP,  /* 根音 +：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_LOOP,     /* loop 模式切换：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_LO_DN,    /* 键域 lo −：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_LO_UP,    /* 键域 lo +：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_HI_DN,    /* 键域 hi −：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_HI_UP,    /* 键域 hi +：b = 行 */
    SLOOP_SAMPLE_CTL_FILE_DEL,      /* 删除文件行：b = 行 */
    SLOOP_SAMPLE_CTL_WAVE,          /* 波形画布：点空白加标记 / 点标记选中 */
    SLOOP_SAMPLE_CTL_KEEP,          /* 选中 chop 的 keep 开关 */
    SLOOP_SAMPLE_CTL_LEN_DN,        /* len ‹ */
    SLOOP_SAMPLE_CTL_LEN_UP,        /* len › */
    SLOOP_SAMPLE_CTL_POS_DN50,      /* pos −50 ms */
    SLOOP_SAMPLE_CTL_POS_DN10,
    SLOOP_SAMPLE_CTL_POS_UP10,
    SLOOP_SAMPLE_CTL_POS_UP50,
    SLOOP_SAMPLE_CTL_FULL,          /* len = Full（到源尾） */
    SLOOP_SAMPLE_CTL_CHOP_DEL,      /* 删除选中标记 */
    SLOOP_SAMPLE_CTL_HITS,          /* Chop on hits（sens） */
    SLOOP_SAMPLE_CTL_SENS_DN,
    SLOOP_SAMPLE_CTL_SENS_UP,
    SLOOP_SAMPLE_CTL_GRID,          /* Grid（BPM × div） */
    SLOOP_SAMPLE_CTL_EQUAL,         /* Equal n */
    SLOOP_SAMPLE_CTL_KEY_DN,        /* 键垫基音 − */
    SLOOP_SAMPLE_CTL_KEY_UP,
    SLOOP_SAMPLE_CTL_MODE,          /* 一 chop 一键 / 选中覆盖全键盘 */
    SLOOP_SAMPLE_CTL_LOOP,          /* one shot / loop */
    SLOOP_SAMPLE_CTL_MAXLEN,        /* max len 循环 */
    SLOOP_SAMPLE_CTL_FIT,           /* 用量 Fit */
    SLOOP_SAMPLE_CTL_ALL,           /* 全部 keep */
    SLOOP_SAMPLE_CTL_NONE,          /* 全部 unkeep */
    SLOOP_SAMPLE_CTL_CLEAR_MARKS,   /* 清空标记 */
    SLOOP_SAMPLE_CTL_PAD,           /* chop 键垫：b = 序号 0..15 */
    SLOOP_SAMPLE_CTL_PICK_ROW,      /* 文件选择器行：b = 序号 */
    SLOOP_SAMPLE_CTL_PICK_CLOSE,    /* 关闭文件选择器 */
    SLOOP_SAMPLE_CTL_ENGINE,        /* 引擎槽卡：b = 槽 0..5；d = ±1 */
    SLOOP_SAMPLE_CTL_RECORD,        /* Record 5s：FILES 动作行（点击开始/提前停止） */
    SLOOP_SAMPLE_CTL_COUNT
} sloop_sample_ctl_t;
