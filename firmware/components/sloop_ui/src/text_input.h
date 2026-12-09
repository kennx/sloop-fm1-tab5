/*
 * 共享文本输入模态（5E-1 Task 4，关 DI-37 的 UI 部分）：**纯模型**，无 LVGL/FreeRTOS。
 *
 * 键盘有 A–Z / 0–9 / space / del / backspace / enter / esc，但底层 A–Z 全是演奏键；
 * 模态打开时 input.c 先于演奏/层路由把字符键吞掉（见 text_input.c 的 sloop_ui_text_key）。
 * 本文件只放可 host 测试的规则：缓冲、字符集过滤、上限、确认/取消、键码 → 字符；
 * 控件、命中矩形与 30ms 刷新在 text_input.c（LVGL 上下文）。
 *
 * 字符集（调用方给的 charset；上限 8/10/40 由调用方给 max_len）：
 *   0 DEFAULT = 大写 A–Z、0–9、space、`- _ . # + ( ) &`（DI-37 的名字输入口径）
 *   1 NAME    = 大写 A–Z、0–9、space、`- _ .`（文件/工程名，不含符号族）
 *   2 FULL    = 可打印 ASCII 0x20..0x7E
 * 初值同样过字符集与上限（超长截断、非法字符丢弃）。
 *
 * 确认语义：confirm 只置 pending（页面在 update 里 take 一次即清）；cancel 清空缓冲与
 * pending（没有结果）。模态**不做光标移动**——输入与退格都在尾部。
 */
#ifndef SLOOP_UI_TEXT_INPUT_H
#define SLOOP_UI_TEXT_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "input_map.h"

/* 与公共契约 sloop_ui.h 的 SLOOP_UI_TEXT_MAX / _TITLE_MAX 同值（text_input.c 用 static_assert
 * 钉住）；此处不复用公共头，避免 host 单测（knob-test）为了纯模型去拉 lvgl.h。 */
#define SLOOP_TEXT_MAX 40
#define SLOOP_TEXT_TITLE_MAX 24

/* 字符集编号（console `TEXT OPEN <title> <initial> <max> [charset]` 的最后一个参数）*/
enum {
    SLOOP_TEXT_CHARSET_DEFAULT = 0,
    SLOOP_TEXT_CHARSET_NAME = 1,
    SLOOP_TEXT_CHARSET_FULL = 2,
    SLOOP_TEXT_CHARSET_COUNT,
};

/* 模态的纯状态（text_input.c 用临界区保护一份实例；host 测试自建实例）*/
typedef struct {
    char buf[SLOOP_TEXT_MAX + 1];
    uint8_t len;
    uint8_t max_len;
    uint8_t charset;
    bool active;  /* 模态打开 */
    bool pending; /* 已确认、页面还没接走 */
} sloop_text_model_t;

static inline bool sloop_text_char_ok(uint8_t charset, char c)
{
    if (c == '\0') return false;
    if (charset == SLOOP_TEXT_CHARSET_FULL) return c >= 0x20 && c <= 0x7E;
    const bool upper = c >= 'A' && c <= 'Z';
    const bool digit = c >= '0' && c <= '9';
    const bool plain = c == ' ' || c == '-' || c == '_' || c == '.';
    if (upper || digit || plain) return true;
    if (charset == SLOOP_TEXT_CHARSET_NAME) return false;
    return c == '#' || c == '+' || c == '(' || c == ')' || c == '&';
}

/* 打开（或重开）模态：装入初值、钳 max_len、清 pending。 */
static inline void sloop_text_model_init(sloop_text_model_t *m, const char *initial, uint8_t max_len,
                                         uint8_t charset)
{
    if (m == NULL) return;
    if (max_len == 0u || max_len > SLOOP_TEXT_MAX) max_len = SLOOP_TEXT_MAX;
    m->len = 0;
    m->max_len = max_len;
    m->charset = charset;
    m->active = true;
    m->pending = false;
    m->buf[0] = '\0';
    if (initial == NULL) return;
    for (const char *p = initial; *p != '\0' && m->len < m->max_len; p++) {
        if (!sloop_text_char_ok(charset, *p)) continue;
        m->buf[m->len++] = *p;
    }
    m->buf[m->len] = '\0';
}

/* 尾部追加一个字符；字符集拒绝或已满返回 false（不改状态）。 */
static inline bool sloop_text_model_insert(sloop_text_model_t *m, char c)
{
    if (m == NULL || !sloop_text_char_ok(m->charset, c)) return false;
    if (m->len >= m->max_len) return false;
    m->buf[m->len++] = c;
    m->buf[m->len] = '\0';
    return true;
}

/* 退格一个字符；空缓冲返回 false。 */
static inline bool sloop_text_model_backspace(sloop_text_model_t *m)
{
    if (m == NULL || m->len == 0u) return false;
    m->len--;
    m->buf[m->len] = '\0';
    return true;
}

/* 确认（enter / OK 按钮 / `TEXT OK`）：关模态、置 pending，缓冲留给页面接走。 */
static inline void sloop_text_model_confirm(sloop_text_model_t *m)
{
    if (m == NULL) return;
    m->active = false;
    m->pending = true;
}

/* 取消（esc / CANCEL 按钮 / `TEXT CANCEL` / tab 关模态）：没有结果。 */
static inline void sloop_text_model_cancel(sloop_text_model_t *m)
{
    if (m == NULL) return;
    m->active = false;
    m->pending = false;
    m->len = 0;
    m->buf[0] = '\0';
}

/* 页面接走确认结果：pending 时把缓冲拷进 out（NUL 终止，cap 不够则截断）并清 pending、
 * 返回 true；否则返回 false（不改 out）。*/
static inline bool sloop_text_model_take(sloop_text_model_t *m, char *out, size_t cap)
{
    if (m == NULL || !m->pending) return false;
    m->pending = false;
    if (out == NULL || cap == 0) return true;
    size_t n = m->len;
    if (n >= cap) n = cap - 1u;
    memcpy(out, m->buf, n);
    out[n] = '\0';
    return true;
}

/* 物理键码 → ASCII 字符（tab5_keyboard 事件码，input_map.h 的 K_*）。控制键（enter/esc/
 * del/backspace/tab/层键）返回 '\0'——它们由 input.c 的模态路由处理。 */
static inline char sloop_text_key_char(uint8_t code)
{
    switch (code) {
    /* 高行 q w e r t y u i */
    case K_Q: return 'Q';
    case K_W: return 'W';
    case K_E: return 'E';
    case K_R: return 'R';
    case K_T: return 'T';
    case K_Y: return 'Y';
    case K_U: return 'U';
    case K_I: return 'I';
    /* 中行 a s d f g h j k l */
    case K_A: return 'A';
    case K_S: return 'S';
    case K_D: return 'D';
    case K_F: return 'F';
    case K_G: return 'G';
    case K_H: return 'H';
    case K_J: return 'J';
    case K_K: return 'K';
    case K_L: return 'L';
    /* 低行 z x c v b n m */
    case K_Z: return 'Z';
    case K_X: return 'X';
    case K_C: return 'C';
    case K_V: return 'V';
    case K_B: return 'B';
    case K_N: return 'N';
    case K_M: return 'M';
    /* 数字行（0 在末位）+ 底行符号 */
    case K_1: return '1';
    case K_2: return '2';
    case K_3: return '3';
    case K_4: return '4';
    case K_5: return '5';
    case K_6: return '6';
    case K_7: return '7';
    case K_8: return '8';
    case K_9: return '9';
    case K_0: return '0';
    case K_SPACE: return ' ';
    case K_MINUS: return '-';
    case K_PLUS: return '+';
    case K_COMMA: return '.'; /* 键名表印 "." */
    default: return '\0';
    }
}

/* ---- LVGL/输入任务侧（text_input.c；不参与 host 单测）------------------------------------
 * input.c：模态打开时在演奏/层路由之前调用；true = 本事件已被模态吞掉（tab 恒 false：
 * 关模态后透传切页）。ui.c：30ms UI 拍调 tick（持 LVGL 锁），TAP 注入先调 tap。 */
bool sloop_ui_text_key(uint8_t code, bool down);
void sloop_ui_text_tick(void);
struct sloop_tap_result; /* sloop_ui.h 的 sloop_tap_result_t（前向声明，避免纯模型头拉 lvgl.h）*/
bool sloop_ui_text_tap(int16_t x, int16_t y, struct sloop_tap_result *out);

#endif
