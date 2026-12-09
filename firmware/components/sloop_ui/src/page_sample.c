/*
 * Samples 页（5E-2 Task 10；上游 Sloop Go 1.8.0 SamplesScreen.kt / SamplesEditor.kt / Smp.kt）。
 *
 * 版式（页面区相对坐标；绝对 y = 页面区 + UI_TAB_BAR_H = 72）：
 *  - 页眉 y∈[4,36)：`Samples` + 槽下拉（U1 ▾ name · nz）+ 名字框 + Send + Play on 1/2/3
 *    + 状态行；槽下拉展开 = USR1..4 + Erase USR1..4（旧 SAMPLE_SLOT / SAMPLE_ACTION）。
 *  - 引擎 6 槽卡 y∈[46,106)：当前 SAMPLE 引擎的 edit[0..5]（沿用原参数页语义；edit[5]/[7]
 *    是上游占位 ⇒ 只画 6 个真实槽）。点击中段设焦点，左/右 1/3 或横向拖动 ±1。
 *  - 主体卡 y∈[112,592)：Files / Chop 两个 chip + Open / Clear list + 提示行。
 *    Files = 用量条 + 每文件一行（播放 / 文件名 / 根音 / loop / 键域 / 时长 / 删除）；
 *    Chop = 波形（缓存的峰值，PSRAM）+ 标记 + 选中 chop 面板（keep/len/pos/Full）+
 *    两行工具（hits/sens、grid、equal、key、mode、loop、max len、Fit、All/None/Clear）。
 *  - 底部固定 16 个 chop 键垫 y∈[600,644)。
 *
 * 数据/动作：只经 sloop_sample 的 source（add_path/set/remove/clear/chop_set/chop_maxlen/
 * build/peaks/chop_*）与 job（build_slot/pump）；Open 的文件列表是文档化只读例外
 * （sloop_fs_list 只列 `/storage/in` 与 `/sdcard/WAV` 的 .wav）。页面绝不
 * sloop_fs_read_all / sloop_store_sample_* / 拼协议。Send 调 sample_job_build_slot：
 * LOCAL 写本地 USR 槽，COMPANION 在 job 的 WRITE 段交给 fm1_state 的 SMP 上传会话
 * （不写本地槽）。BUILD 段由本页 update 的 sample_job_pump() 推进（console 不在跑时
 * 是唯一调用者）；LVGL 任务短暂阻塞可接受（录/存同类），状态行显示 IMPORTING。
 *
 * 自绘：一个全页 lv_obj（无样式）+ LV_EVENT_DRAW_MAIN；几何与命中在
 * page_sample_layout.h（纯数据，host 单测同源）。重画按 s_sig 变化才失效。
 */
#include "page_sample.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "bsp/m5stack_tab5.h"
#include "freertos/FreeRTOS.h"
#include "page_sample_layout.h"
#include "knob_math.h"
#include "page_seq_roll.h"
#include "param_ids.h"
#include "sloop_core.h"
#include "sloop_fs.h"
#include "sloop_media.h"
#include "sloop_rec.h"
#include "sloop_sample.h"
#include "sloop_store.h"
#include "theme.h"
#include "view.h"

#define SAMPLE_ENGINE 4u /* 上游 ENGINES[] 的 SAMPLE */
#define SAMPLE_ENGINE_BASE (SLOOP_CORE_P_COUNT - 8u)
#define SAMPLE_WAVE_BUCKETS 304u
#define SAMPLE_RATE 22050u
#define SAMPLE_GRID_BPM 120u
#define SAMPLE_MAXLEN_STEPS 5u
#define SAMPLE_REC_SECONDS 5u /* Record chip 的固定 take 时长 */
#define SAMPLE_REC_MS (SAMPLE_REC_SECONDS * 1000u)

static lv_obj_t *s_obj;
static int32_t s_dx, s_dy;

/* 页内 UI 局部态（跨组页面重建保留，与 step_window / dsyn 选择同类）。 */
static uint8_t s_slot;
static uint8_t s_mode; /* 0 FILES / 1 CHOP */
static char s_name[9];
static bool s_menu_open;
static bool s_pick_open;

static uint32_t s_marks[SLOOP_SAMPLE_MAX_MARKS];
static uint8_t s_marks_n;
static uint8_t s_keep[SLOOP_SAMPLE_MAX_MARKS];
static uint8_t s_sel; /* 选中 chop（keep 后的序号） */
static uint8_t s_sens = 5;
static uint8_t s_div;      /* Grid 分度 0..4 = 1 bar / 1/2 / 1/4 / 1/8 / 1/16 */
static uint8_t s_eqn = 8;
static uint8_t s_key0 = 60;
static uint8_t s_chop_mode;
static uint8_t s_chop_loop;
static uint8_t s_maxlen_idx;
static uint8_t s_focus_row;
static uint8_t s_engine_focus;

static sloop_fs_entry_t s_pick_ent[SLOOP_SAMPLE_MAX_FILES];
static char s_pick_path[SLOOP_SAMPLE_MAX_FILES][SLOOP_FS_PATH_MAX + 8];
static uint8_t s_pick_n;

static sloop_store_sample_info_t s_info[SLOOP_STORE_SAMPLES];
static sample_src_info_t s_src[SAMPLE_SRC_MAX];
static uint8_t s_src_n;
static uint32_t s_src_rev;

static int16_t s_peaks[SAMPLE_WAVE_BUCKETS * 2u];
static size_t s_peaks_n;

static app_sample_job_t s_job;
static uint8_t s_job_shown = 0xFFu;

static char s_status[64];
static uint8_t s_status_color; /* 0 dim / 1 green / 2 error / 3 accent */
static uint32_t s_sig = 0xFFFFFFFFu;

/* Record 5s（5E-6 Task 30B）：页内 take 状态。s_rec_on = 正在录；s_was_monitoring
 * 记录点击前的监听态（false ⇒ 收尾时关掉本次开的监听）。s_rec_uac 是每拍的状态投影
 * 缓存（chip 置灰）。 */
static bool s_rec_on;
static uint32_t s_rec_start_ms;
static bool s_was_monitoring;
static uint8_t s_rec_uac;

/* 指针手势（物理触摸）：拖动标记 / 引擎卡横向调值 */
static uint8_t s_drag_mark = 0xFFu;
static bool s_press_existing; /* 按下时命中的是已有标记（长按才删除，新加的标记不删） */
static uint8_t s_press_ctl = 0xFFu;
static uint8_t s_press_row;
static int16_t s_press_x;
static int32_t s_eng_acc;

static uint32_t s_info_ms;
static bool s_info_valid;

static void sample_event_cb(lv_event_t *e);
static uint8_t chop_index_of_mark(uint8_t mark);

/* ------------------------------------------------------------------ 小工具 --- */
static char note_name(uint8_t note, char out[4])
{
    static const char *const pc[12] = {"C", "C#", "D", "D#", "E", "F",
                                      "F#", "G", "G#", "A", "A#", "B"};
    uint8_t n = note > 127u ? 127u : note;
    snprintf(out, 4, "%s%d", pc[n % 12u], (int)(n / 12u) - 1);
    return out[0];
}

static void fmt_sec(uint32_t frames, char *buf, size_t n)
{
    snprintf(buf, n, "%.2f s", (double)frames / (double)SAMPLE_RATE);
}

static uint8_t root_from_name(const char *name)
{
    if (name == NULL) return 60;
    for (const char *p = name; *p != '\0'; p++) {
        if (p > name && ((p[-1] >= 'A' && p[-1] <= 'Z') || (p[-1] >= 'a' && p[-1] <= 'z'))) {
            continue;
        }
        int pc = -1;
        switch (*p) {
        case 'C': pc = 0; break;
        case 'D': pc = 2; break;
        case 'E': pc = 4; break;
        case 'F': pc = 5; break;
        case 'G': pc = 7; break;
        case 'A': pc = 9; break;
        case 'B': pc = 11; break;
        default: break;
        }
        if (pc < 0) continue;
        const char *q = p + 1;
        if (*q == '#') { pc++; q++; }
        else if (*q == 'b') { pc--; q++; }
        if (*q < '0' || *q > '9') continue;
        int oct = 0;
        while (*q >= '0' && *q <= '9') {
            oct = oct * 10 + (*q - '0');
            q++;
        }
        int note = pc + (oct + 1) * 12;
        if (note < 0) note = 0;
        if (note > 127) note = 127;
        return (uint8_t)note;
    }
    return 60;
}

static const char *loop_text(uint8_t loop)
{
    return loop == 2u ? "loop+tail" : loop == 1u ? "loop" : "one shot";
}

/* USR1..USR4 的 SET 宏起点（与旧参数页同一派生：描述符值域末尾 4 个）。 */
static uint8_t usr_set_base(void)
{
    static int16_t cached = -1;
    if (cached < 0) {
        sloop_desc_t d;
        int16_t base = 0;
        if (sloop_core_desc(SLOOP_DESC_ENGINE, SAMPLE_ENGINE, 0u, &d) &&
            (int16_t)(d.max + 1 - d.min) > (int16_t)SLOOP_STORE_SAMPLES) {
            base = (int16_t)(d.max + 1 - (int16_t)SLOOP_STORE_SAMPLES);
        }
        cached = base;
    }
    return (uint8_t)cached;
}

static void status_store(const char *text, uint8_t color)
{
    snprintf(s_status, sizeof s_status, "%s", text != NULL ? text : "");
    s_status_color = color;
}

const char *page_sample_status_text(void)
{
    return s_obj != NULL ? s_status : NULL;
}

static void invalidate(void)
{
    if (s_obj == NULL) return;
    /* console 的 `UI SAMPLE …` 选择器在 REPL 任务里调这些动作函数；`lv_inv_area` 会派发
     * `LV_EVENT_INVALIDATE_AREA`（往**全局**事件链里 push 一个栈上事件）。不持 LVGL 锁就跨任务
     * 调用会把两条任务栈的事件链交织成环，`lv_event_mark_deleted` 随即死循环（WDT 复位）。
     * 锁是递归的：UI 定时器/事件回调已持锁时这里是空操作。 */
    if (!bsp_display_lock(1000)) return;
    lv_obj_invalidate(s_obj);
    bsp_display_unlock();
}

/* 绘制原语（页面区相对坐标 + 对象绝对偏移） */
static void srect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                  int32_t radius)
{
    seq_draw_rect(layer, x + s_dx, y + s_dy, w, h, color, radius);
}

static void stext(lv_layer_t *layer, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                  int32_t h, uint32_t color, lv_text_align_t align, const char *text)
{
    const int32_t line = (int32_t)lv_font_get_line_height(font);
    if (strchr(text, '\n') != NULL) {
        seq_draw_text(layer, font, x + s_dx, y + s_dy, w, h, color, align, text);
    } else {
        seq_draw_text(layer, font, x + s_dx, y + s_dy + (h - line) / 2, w, line, color, align,
                      text);
    }
}

static void schip_col(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h,
                      const char *text, uint32_t bg, uint32_t fg)
{
    srect(layer, x, y, w, h, bg, 7);
    stext(layer, &lv_font_montserrat_14, x + 2, y, w - 4, h, fg, LV_TEXT_ALIGN_CENTER, text);
}

static void schip(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                  bool active, bool enabled)
{
    const uint32_t bg = active ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_PANEL;
    const uint32_t fg = active ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM;
    schip_col(layer, x, y, w, h, text, bg, fg);
}

/* ------------------------------------------------------------- 源列表快照 --- */
static void src_snapshot(void)
{
    uint32_t rev = sample_src_rev();
    if (rev == s_src_rev) return;
    s_src_rev = rev;
    size_t n = sample_src_count();
    if (n > SAMPLE_SRC_MAX) n = SAMPLE_SRC_MAX;
    s_src_n = (uint8_t)n;
    for (uint8_t i = 0; i < s_src_n; i++) {
        if (!sample_src_info(i, &s_src[i])) memset(&s_src[i], 0, sizeof s_src[i]);
    }
    if (s_mode == SLOOP_UI_SAMPLE_MODE_CHOP) {
        s_peaks_n = sample_src_peaks(0u, s_peaks, SAMPLE_WAVE_BUCKETS);
    } else {
        s_peaks_n = 0;
    }
}

static void info_poll(bool force)
{
    uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    if (!force && s_info_valid && (uint32_t)(now - s_info_ms) < 500u) return;
    for (uint32_t k = 0; k < SLOOP_STORE_SAMPLES; k++) {
        if (!sloop_ui_sample_info((uint8_t)k, &s_info[k])) memset(&s_info[k], 0, sizeof s_info[k]);
    }
    s_info_ms = now;
    s_info_valid = true;
}

/* --------------------------------------------------------------- Record 5s --- */
static uint32_t rec_elapsed_s(void)
{
    if (!s_rec_on) return 0;
    return (uint32_t)((lv_tick_get() - s_rec_start_ms) / 1000u);
}

/* 收尾一次 take（提前停止 / 满 5 s / 离页 / 换模式共用）：停盘 → 取 take → 22 050 Hz
 * 单声道 → 归一 → 追加为采样源一行。返回 TAP 的 state（2 = 已加入；0 = 未在录；
 * 负 = 失败）。失败路径都留状态行（NO TAKE / NO SD / NO MEM / NO ROOM）。 */
static int16_t rec_finish(void)
{
    if (!s_rec_on) return 0;
    s_rec_on = false;
    const esp_err_t stop = sloop_rec_record(false);
    if (sloop_rec_last_error() == SLOOP_REC_ERR_SD_LOST || stop == ESP_FAIL) {
        status_store("NO SD", 2);
        if (!s_was_monitoring) (void)sloop_rec_monitor(false);
        return -2;
    }

    int16_t *take = NULL;
    size_t frames = 0;
    uint32_t rate = 0;
    uint8_t ch = 0;
    if (!sloop_rec_take_to_pcm(&take, &frames, &rate, &ch) || ch != 2u || frames == 0u ||
        rate == 0u) {
        heap_caps_free(take);
        status_store("NO TAKE", 2);
        if (!s_was_monitoring) (void)sloop_rec_monitor(false);
        return -3;
    }

    int16_t *mono = heap_caps_malloc(frames * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const size_t cap = (size_t)(((uint64_t)frames * SAMPLE_SRC_RATE) / rate) + 2u;
    int16_t *out = heap_caps_malloc(cap * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool ok = mono != NULL && out != NULL;
    size_t got = 0;
    if (ok) {
        for (size_t i = 0; i < frames; i++) {
            mono[i] = (int16_t)(((int32_t)take[i * 2u] + (int32_t)take[i * 2u + 1u]) / 2);
        }
        if (rate == SAMPLE_SRC_RATE) {
            got = frames < cap ? frames : cap;
            memcpy(out, mono, got * sizeof(int16_t));
        } else {
            got = media_resample_to(mono, frames, rate, SAMPLE_SRC_RATE, out, cap);
        }
        ok = got != 0u;
    }
    int16_t rc = -3;
    if (!ok) {
        status_store(mono == NULL || out == NULL ? "NO MEM" : "NO TAKE", 2);
    } else {
        media_normalize(out, got, 30000);
        const char rec_name[8] = "REC";
        if (sample_src_add_pcm(out, got, rec_name, 60)) {
            s_src_rev = 0;
            src_snapshot();
            status_store("ADDED", 1);
            rc = 2;
        } else {
            status_store("NO ROOM", 2);
        }
    }
    heap_caps_free(take);
    heap_caps_free(mono);
    heap_caps_free(out);
    if (!s_was_monitoring) (void)sloop_rec_monitor(false);
    return rc;
}

static uint32_t sig_mix(uint32_t h, uint32_t v)
{
    for (unsigned i = 0; i < 4; i++) {
        h ^= (v >> (i * 8u)) & 0xFFu;
        h *= 16777619u;
    }
    return h;
}

static uint32_t sample_sig(const app_state_t *st)
{
    uint32_t h = 2166136261u;
    h = sig_mix(h, s_slot);
    h = sig_mix(h, s_mode);
    h = sig_mix(h, s_menu_open);
    h = sig_mix(h, s_pick_open);
    h = sig_mix(h, s_pick_n);
    h = sig_mix(h, s_src_n);
    h = sig_mix(h, s_src_rev);
    h = sig_mix(h, s_marks_n);
    h = sig_mix(h, s_sel);
    h = sig_mix(h, s_focus_row);
    h = sig_mix(h, s_engine_focus);
    h = sig_mix(h, s_status_color);
    h = sig_mix(h, (uint32_t)s_job.state);
    h = sig_mix(h, (uint32_t)s_job.pct);
    h = sig_mix(h, s_sens);
    h = sig_mix(h, s_div);
    h = sig_mix(h, s_eqn);
    h = sig_mix(h, s_key0);
    h = sig_mix(h, s_chop_mode);
    h = sig_mix(h, s_chop_loop);
    h = sig_mix(h, s_maxlen_idx);
    h = sig_mix(h, s_rec_on);
    h = sig_mix(h, s_rec_uac);
    h = sig_mix(h, rec_elapsed_s());
    h = sig_mix(h, st->mode);
    h = sig_mix(h, (uint32_t)sloop_ui_selected_track());
    h = sig_mix(h, (uint32_t)sloop_ui_selected_engine());
    for (unsigned i = 0; i < sizeof s_name && s_name[i] != '\0'; i++) h = sig_mix(h, (uint8_t)s_name[i]);
    for (unsigned i = 0; i < sizeof s_status; i++) h = sig_mix(h, (uint8_t)s_status[i]);
    for (uint8_t i = 0; i < s_src_n; i++) {
        h = sig_mix(h, s_src[i].root);
        h = sig_mix(h, s_src[i].lo);
        h = sig_mix(h, s_src[i].hi);
        h = sig_mix(h, s_src[i].loop);
        h = sig_mix(h, s_src[i].frames);
    }
    for (uint8_t i = 0; i < s_marks_n; i++) {
        h = sig_mix(h, s_marks[i]);
        h = sig_mix(h, s_keep[i]);
    }
    for (uint8_t i = 0; i < SLOOP_STORE_SAMPLES; i++) {
        h = sig_mix(h, s_info[i].used);
        h = sig_mix(h, s_info[i].zones);
        h = sig_mix(h, (uint8_t)s_info[i].data_kb);
    }
    /* 引擎槽值（当前 SAMPLE 轨时） */
    for (uint8_t i = 0; i < 6; i++) {
        h = sig_mix(h, (uint16_t)sloop_ui_param_value(sloop_ui_selected_track(),
                                                      (uint8_t)(SAMPLE_ENGINE_BASE + i)));
    }
    return h;
}

/* --------------------------------------------------------------- Chop 模型 --- */
static uint8_t marks_kept(uint32_t *out)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < s_marks_n; i++) {
        if (s_keep[i] != 0u && n < SLOOP_SAMPLE_MAX_MARKS) out[n++] = s_marks[i];
    }
    return n;
}

/* keep 后的 chop 段（start/end）与对应标记下标。返回段数。 */
static uint8_t chop_segments(uint32_t *start, uint32_t *end, uint8_t *midx)
{
    uint32_t kept[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t mark_of[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = 0;
    for (uint8_t i = 0; i < s_marks_n; i++) {
        if (s_keep[i] != 0u) {
            kept[n] = s_marks[i];
            mark_of[n] = i;
            n++;
        }
    }
    const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
    const uint32_t maxlen = s_maxlen_idx == 0u ? 0u
                            : s_maxlen_idx == 1u ? SAMPLE_RATE / 4u
                            : s_maxlen_idx == 2u ? SAMPLE_RATE / 2u
                            : s_maxlen_idx == 3u ? SAMPLE_RATE
                                                 : SAMPLE_RATE * 2u;
    for (uint8_t i = 0; i < n; i++) {
        start[i] = kept[i];
        end[i] = i + 1u < n ? kept[i + 1u] : total;
        if (maxlen > 0u && end[i] > start[i] + maxlen) end[i] = start[i] + maxlen;
        if (end[i] <= start[i]) end[i] = start[i] + 1u;
        midx[i] = mark_of[i];
    }
    return n;
}

static void apply_marks(void)
{
    uint32_t kept[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = marks_kept(kept);
    sample_src_chop_set(kept, n, s_chop_loop);
    sample_src_chop_style(s_chop_mode, s_sel, s_key0);
    sample_src_chop_maxlen(s_maxlen_idx == 0u ? 0u
                          : s_maxlen_idx == 1u ? SAMPLE_RATE / 4u
                          : s_maxlen_idx == 2u ? SAMPLE_RATE / 2u
                          : s_maxlen_idx == 3u ? SAMPLE_RATE
                                               : SAMPLE_RATE * 2u);
}

static uint8_t mark_insert(uint32_t pos)
{
    if (s_marks_n >= SLOOP_SAMPLE_MAX_MARKS) return 0xFFu;
    uint8_t i = 0;
    while (i < s_marks_n && s_marks[i] < pos) i++;
    for (uint8_t k = s_marks_n; k > i; k--) {
        s_marks[k] = s_marks[k - 1u];
        s_keep[k] = s_keep[k - 1u];
    }
    s_marks[i] = pos;
    s_keep[i] = 1u;
    s_marks_n++;
    apply_marks();
    uint8_t ci = chop_index_of_mark(i);
    s_sel = ci != 0xFFu ? ci : 0u;
    return i;
}

static void mark_delete(uint8_t idx)
{
    if (idx >= s_marks_n) return;
    for (uint8_t k = idx; k + 1u < s_marks_n; k++) {
        s_marks[k] = s_marks[k + 1u];
        s_keep[k] = s_keep[k + 1u];
    }
    if (s_marks_n > 0u) s_marks_n--;
    if (s_sel >= s_marks_n) s_sel = s_marks_n > 0u ? (uint8_t)(s_marks_n - 1u) : 0u;
    apply_marks();
}

/* 选中的 chop（keep 后的序号）对应的标记下标。 */
static uint8_t sel_mark(void)
{
    uint32_t st[SLOOP_SAMPLE_MAX_MARKS], en[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = chop_segments(st, en, mi);
    if (n == 0u) return 0xFFu;
    if (s_sel >= n) s_sel = (uint8_t)(n - 1u);
    return mi[s_sel];
}

static uint32_t sel_len(void)
{
    uint32_t st[SLOOP_SAMPLE_MAX_MARKS], en[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = chop_segments(st, en, mi);
    if (n == 0u) return 0;
    if (s_sel >= n) s_sel = (uint8_t)(n - 1u);
    return en[s_sel] - st[s_sel];
}

/* --------------------------------------------------------------- 动作函数 --- */
static bool engine_editable(void)
{
    return sloop_ui_selected_track() < APP_STATE_TRACKS - 1u &&
           sloop_ui_selected_engine() == SAMPLE_ENGINE;
}

static void engine_write(uint8_t slot, int16_t value)
{
    if (slot >= 6u || !engine_editable()) {
        status_store("NOT SAMPLE TRACK", 3);
        return;
    }
    sloop_desc_t d;
    if (!sloop_core_desc(SLOOP_DESC_ENGINE, SAMPLE_ENGINE, slot, &d)) return;
    if (value < d.min) value = d.min;
    if (value > d.max) value = d.max;
    edit_cmd_t cmd = {0};
    cmd.type = CMD_SET_PARAM;
    cmd.a = sloop_ui_selected_track();
    cmd.b = (uint32_t)(SAMPLE_ENGINE_BASE + slot);
    cmd.v = value;
    state_apply(&cmd);
    s_engine_focus = slot;
    char b[48];
    snprintf(b, sizeof b, "%s %d", d.label != NULL ? d.label : "VALUE", (int)value);
    status_store(b, 1);
}

static void slot_select(uint8_t slot, bool write_set)
{
    if (slot >= SLOOP_STORE_SAMPLES) return;
    s_slot = slot;
    info_poll(true);
    if (write_set && engine_editable()) {
        uint8_t base = usr_set_base();
        if (base != 0u) {
            edit_cmd_t cmd = {0};
            cmd.type = CMD_SET_PARAM;
            cmd.a = sloop_ui_selected_track();
            cmd.b = (uint32_t)SAMPLE_ENGINE_BASE;
            cmd.v = (int16_t)(base + slot);
            state_apply(&cmd);
        }
    }
    if (s_info[slot].used) {
        size_t n = strnlen(s_info[slot].name, sizeof s_info[slot].name);
        if (n > 8u) n = 8u;
        memcpy(s_name, s_info[slot].name, n);
        s_name[n] = '\0';
    } else {
        s_name[0] = '\0';
    }
    char b[32];
    snprintf(b, sizeof b, "SET U%u", (unsigned)(slot + 1u));
    status_store(b, 1);
}

static void slot_erase(uint8_t slot)
{
    if (slot >= SLOOP_STORE_SAMPLES) return;
    edit_cmd_t cmd = {0};
    cmd.type = CMD_SAMPLE_ERASE;
    cmd.a = slot;
    const bool accepted = state_apply(&cmd);
    app_state_t st;
    state_get_copy(&st);
    if (!accepted) {
        status_store(sloop_ui_companion() ? "ERASE N/A IN COMPANION" : "ERASE ERROR", 2);
        info_poll(true);
        return;
    }
    if (st.synth_status == APP_SYNTH_STATUS_OK) {
        status_store("ERASE OK", 1);
    } else if (st.synth_status == APP_SYNTH_STATUS_BLOCKED) {
        status_store("STOP BEFORE ERASE", 2);
    } else if (!sloop_store_ready()) {
        status_store("NO STORAGE", 2);
    } else {
        status_store("ERASE ERROR", 2);
    }
    info_poll(true);
}

static void play_on(uint8_t track)
{
    if (track >= APP_STATE_TRACKS - 1u) return;
    uint8_t base = usr_set_base();
    if (base == 0u) {
        status_store("NOT SAMPLE", 2);
        return;
    }
    edit_cmd_t eng = {0};
    eng.type = CMD_SET_ENGINE;
    eng.a = track;
    eng.v = SAMPLE_ENGINE;
    state_apply(&eng);
    edit_cmd_t set = {0};
    set.type = CMD_SET_PARAM;
    set.a = track;
    set.b = (uint32_t)SAMPLE_ENGINE_BASE;
    set.v = (int16_t)(base + s_slot);
    state_apply(&set);
    edit_cmd_t sel = {0};
    sel.type = CMD_SELECT_TRACK;
    sel.a = track;
    state_apply(&sel);
    char b[32];
    snprintf(b, sizeof b, "PLAY ON %u", (unsigned)(track + 1u));
    status_store(b, 1);
}

static void files_resplit(void)
{
    /* 不读页面缓存 s_src（console / LVGL 两个任务都会走到这里）：直接从源列表取
     * 每行的当前 root/loop，排序后按根音中点写回键域。 */
    size_t n = sample_src_count();
    if (n == 0u) return;
    if (n > SAMPLE_SRC_MAX) n = SAMPLE_SRC_MAX;
    sample_src_info_t info[SAMPLE_SRC_MAX];
    for (size_t i = 0; i < n; i++) {
        if (!sample_src_info(i, &info[i])) memset(&info[i], 0, sizeof info[i]);
    }
    uint8_t order[SAMPLE_SRC_MAX];
    for (uint8_t i = 0; i < n; i++) order[i] = i;
    for (uint8_t i = 1; i < n; i++) {
        uint8_t v = order[i];
        int j = (int)i - 1;
        while (j >= 0 && info[order[j]].root > info[v].root) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = v;
    }
    for (uint8_t j = 0; j < n; j++) {
        const uint8_t idx = order[j];
        const uint8_t root = info[idx].root;
        uint8_t lo = j == 0u ? 0u : (uint8_t)((info[order[j - 1u]].root + root) / 2u + 1u);
        uint8_t hi = j + 1u == n ? 127u : (uint8_t)((root + info[order[j + 1u]].root) / 2u);
        if (lo > root) lo = root;
        if (hi < root) hi = root;
        sample_src_set(idx, root, lo, hi, info[idx].loop);
    }
    s_src_rev = 0; /* 强制下一拍重读 */
    src_snapshot();
}

static void file_root(uint8_t row, int8_t d)
{
    sample_src_info_t in;
    if (!sample_src_info(row, &in)) return;
    int32_t root = (int32_t)in.root + d;
    if (root < 24) root = 24;
    if (root > 95) root = 95;
    if (root == in.root) return;
    sample_src_set(row, (uint8_t)root, in.lo, in.hi, in.loop);
    files_resplit();
    char b[32], nb[4];
    note_name((uint8_t)root, nb);
    snprintf(b, sizeof b, "ROOT %s", nb);
    status_store(b, 1);
}

static void file_loop(uint8_t row)
{
    sample_src_info_t in;
    if (!sample_src_info(row, &in)) return;
    uint8_t loop = (uint8_t)((in.loop + 1u) % 3u);
    sample_src_set(row, in.root, in.lo, in.hi, loop);
    s_src_rev = 0;
    src_snapshot();
    status_store(loop_text(loop), 1);
}

static void file_range(uint8_t row, bool hi, int8_t d)
{
    sample_src_info_t in;
    if (!sample_src_info(row, &in)) return;
    int32_t v = (hi ? in.hi : in.lo) + d;
    if (v < 0) v = 0;
    if (v > 127) v = 127;
    uint8_t lo = hi ? in.lo : (uint8_t)v;
    uint8_t up = hi ? (uint8_t)v : in.hi;
    if (lo > up) lo = up;
    sample_src_set(row, in.root, lo, up, in.loop);
    s_src_rev = 0;
    src_snapshot();
    char b[32], n1[4], n2[4];
    note_name(lo, n1);
    note_name(up, n2);
    snprintf(b, sizeof b, "RANGE %s-%s", n1, n2);
    status_store(b, 1);
}

static void file_delete(uint8_t row)
{
    if (row >= s_src_n) return;
    sample_src_remove(row);
    s_src_rev = 0;
    src_snapshot();
    /* 源列表已变：旧标记属于旧的第一行，删除行后全部作废（否则 total=0 仍有标记）。 */
    s_marks_n = 0;
    s_sel = 0;
    apply_marks();
    if (s_focus_row >= row && s_focus_row > 0u) s_focus_row--;
    files_resplit();
    status_store("REMOVED", 1);
}

static void picker_build(void)
{
    s_pick_n = 0;
    static const struct {
        sloop_fs_vol_t vol;
        const char *dir;
    } dirs[] = {{FS_STORAGE, "/in"}, {FS_SD, "/WAV"}};
    for (unsigned k = 0; k < sizeof dirs / sizeof dirs[0] && s_pick_n < SLOOP_SAMPLE_MAX_FILES; k++) {
        sloop_fs_entry_t e[SLOOP_SAMPLE_MAX_FILES];
        size_t count = 0;
        if (sloop_fs_list(dirs[k].vol, dirs[k].dir, "wav", e, SLOOP_SAMPLE_MAX_FILES, &count) !=
            ESP_OK) {
            continue;
        }
        for (size_t i = 0; i < count && s_pick_n < SLOOP_SAMPLE_MAX_FILES; i++) {
            if (e[i].is_dir) continue;
            const int wrote = snprintf(s_pick_path[s_pick_n], sizeof s_pick_path[s_pick_n],
                                       "%s/%s", dirs[k].dir, e[i].name);
            /* 名字超过路径缓冲就跳过：截断会变成另一个文件的路径。 */
            if (wrote < 0 || (size_t)wrote >= sizeof s_pick_path[s_pick_n]) continue;
            s_pick_ent[s_pick_n] = e[i];
            s_pick_n++;
        }
    }
    s_pick_open = true;
}

static bool picker_open(size_t index)
{
    if (index >= s_pick_n) return false;
    const uint8_t root = root_from_name(s_pick_ent[index].name);
    if (!sample_src_add_path(s_pick_path[index], root, 0u, 127u, 0u)) {
        status_store("CANNOT READ", 2);
        return false;
    }
    s_pick_open = false;
    files_resplit();
    char b[48];
    snprintf(b, sizeof b, "ADDED %.30s", s_pick_ent[index].name);
    status_store(b, 1);
    return true;
}

static void chop_hits(void)
{
    uint32_t pos[SLOOP_SAMPLE_MAX_MARKS];
    size_t n = sample_src_chop_hits(s_sens, pos, SLOOP_SAMPLE_MAX_MARKS);
    if (n > SLOOP_SAMPLE_MAX_MARKS) n = SLOOP_SAMPLE_MAX_MARKS;
    s_marks_n = (uint8_t)n;
    for (uint8_t i = 0; i < s_marks_n; i++) {
        s_marks[i] = pos[i];
        s_keep[i] = 1u;
    }
    s_sel = 0;
    apply_marks();
    char b[32];
    snprintf(b, sizeof b, "%u CHOPS", (unsigned)s_marks_n);
    status_store(s_marks_n > 0u ? b : "NO HITS", s_marks_n > 0u ? 1u : 2u);
}

static void chop_grid(void)
{
    static const float beats[SAMPLE_MAXLEN_STEPS] = {4.0f, 2.0f, 1.0f, 0.5f, 0.25f};
    static const char *const div_txt[SAMPLE_MAXLEN_STEPS] = {"1 bar", "1/2", "1/4", "1/8", "1/16"};
    const uint8_t div = (uint8_t)(s_div % SAMPLE_MAXLEN_STEPS);
    uint32_t pos[SLOOP_SAMPLE_MAX_MARKS];
    size_t n = sample_src_chop_grid((float)SAMPLE_GRID_BPM, beats[div], pos,
                                     SLOOP_SAMPLE_MAX_MARKS);
    if (n > SLOOP_SAMPLE_MAX_MARKS) n = SLOOP_SAMPLE_MAX_MARKS;
    s_marks_n = (uint8_t)n;
    for (uint8_t i = 0; i < s_marks_n; i++) {
        s_marks[i] = pos[i];
        s_keep[i] = 1u;
    }
    s_sel = 0;
    apply_marks();
    char b[32];
    snprintf(b, sizeof b, "GRID %s", div_txt[div]);
    status_store(b, 1);
}

static void chop_equal(void)
{
    uint32_t pos[SLOOP_SAMPLE_MAX_MARKS];
    size_t n = sample_src_chop_equal(s_eqn, pos, SLOOP_SAMPLE_MAX_MARKS);
    if (n > SLOOP_SAMPLE_MAX_MARKS) n = SLOOP_SAMPLE_MAX_MARKS;
    s_marks_n = (uint8_t)n;
    for (uint8_t i = 0; i < s_marks_n; i++) {
        s_marks[i] = pos[i];
        s_keep[i] = 1u;
    }
    s_sel = 0;
    apply_marks();
    char b[32];
    snprintf(b, sizeof b, "EQUAL %u", (unsigned)s_eqn);
    status_store(b, 1);
}

static void chop_fit(void)
{
    uint32_t fit = sample_src_chop_fit(SAMPLE_SRC_MAX_FRAMES);
    if (fit == UINT32_MAX) {
        s_maxlen_idx = 0;
        status_store("FITS", 1);
    } else if (fit == 0u) {
        s_maxlen_idx = 1;
        status_store("FIT 0.25 s", 3);
    } else {
        /* 落到最近的档（0.25/0.5/1/2 s） */
        if (fit <= SAMPLE_RATE / 4u) s_maxlen_idx = 1u;
        else if (fit <= SAMPLE_RATE / 2u) s_maxlen_idx = 2u;
        else if (fit <= SAMPLE_RATE) s_maxlen_idx = 3u;
        else s_maxlen_idx = 4u;
        char b[32];
        snprintf(b, sizeof b, "FIT %s", s_maxlen_idx == 1u ? "0.25 s"
                                : s_maxlen_idx == 2u ? "0.5 s"
                                : s_maxlen_idx == 3u ? "1 s"
                                                     : "2 s");
        status_store(b, 1);
    }
    apply_marks();
}

static void name_normalize(void)
{
    char out[9];
    uint8_t n = 0;
    for (const char *p = s_name; *p != '\0' && n < 8u; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' ||
            c == '.') {
            out[n++] = c;
        }
    }
    if (n == 0u && s_src_n > 0u) {
        for (const char *p = s_src[0].name; *p != '\0' && n < 8u; p++) {
            char c = *p;
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out[n++] = c;
        }
    }
    out[n] = '\0';
    memcpy(s_name, out, (size_t)n + 1u);
}

bool sloop_ui_sample_send(void)
{
    uint32_t kept[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = 0;
    if (s_mode == SLOOP_UI_SAMPLE_MODE_CHOP) {
        n = marks_kept(kept);
        if (s_src_n == 0u || n == 0u) {
            status_store("NOTHING TO SEND", 2);
            return false;
        }
    } else if (s_src_n == 0u) {
        status_store("NOTHING TO SEND", 2);
        return false;
    }
    name_normalize();
    sample_src_set_name(s_name);
    if (s_mode == SLOOP_UI_SAMPLE_MODE_CHOP) {
        apply_marks();
    }
    if (!sample_job_build_slot(s_slot, s_mode)) {
        sloop_sample_job_stat_t job;
        sample_job_status(&job);
        if (strcmp(job.msg, "playing") == 0) status_store("STOP BEFORE SEND", 2);
        else if (strcmp(job.msg, "frozen") == 0) status_store("FROZEN", 2);
        else status_store("SEND ERROR", 2);
        return false;
    }
    s_job_shown = 0xFFu;
    status_store("IMPORTING", 3);
    return true;
}

static bool mark_action(uint8_t op, uint8_t index, int32_t delta)
{
    if (op == 0xFEu) { /* 页面动作：Clear list（console `UI SAMPLE CLEAR` 与 TAP 同一路径） */
        sample_src_clear();
        s_marks_n = 0;
        s_sel = 0;
        s_src_rev = 0;
        status_store("LIST CLEARED", 1);
        return true;
    }
    const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
    if (total == 0u && op != 2u) {
        status_store("NO SOURCE", 2);
        return false;
    }
    switch (op) {
    case 0u: { /* add at delta（<0 = 源中点） */
        uint32_t pos = delta < 0 ? total / 2u : (uint32_t)delta;
        if (pos >= total) pos = total - 1u;
        if (s_marks_n < SLOOP_SAMPLE_MAX_MARKS) pos = sample_src_chop_snap(pos, 0.05f);
        uint8_t idx = mark_insert(pos);
        if (idx == 0xFFu) {
            status_store("16 MARKS MAX", 2);
            return false;
        }
        char b[32];
        snprintf(b, sizeof b, "MARK %u", (unsigned)pos);
        status_store(b, 1);
        return true;
    }
    case 1u: { /* move */
        if (index >= s_marks_n) return false;
        int64_t pos = (int64_t)s_marks[index] + delta;
        uint32_t lo = index == 0u ? 0u : s_marks[index - 1u] + 1u;
        uint32_t hi = index + 1u < s_marks_n ? s_marks[index + 1u] - 1u : total - 1u;
        if (pos < (int64_t)lo) pos = lo;
        if (pos > (int64_t)hi) pos = hi;
        s_marks[index] = (uint32_t)pos;
        apply_marks();
        uint8_t ci = chop_index_of_mark(index);
        s_sel = ci != 0xFFu ? ci : 0u;
        char b[32];
        snprintf(b, sizeof b, "MARK %u", (unsigned)s_marks[index]);
        status_store(b, 1);
        return true;
    }
    case 2u: /* delete */
        if (index >= s_marks_n) {
            index = sel_mark();
            if (index == 0xFFu) return false;
        }
        mark_delete(index);
        status_store("MARK DEL", 1);
        return true;
    case 3u: chop_hits(); return true;
    case 4u: chop_grid(); return true;
    case 5u: chop_equal(); return true;
    default: return false;
    }
}

bool sloop_ui_sample_mark(uint8_t op, uint8_t index, int32_t delta)
{
    return mark_action(op, index, delta);
}

/* ------------------------------------------------------------------ 绘制 --- */
static void draw_header(lv_layer_t *layer)
{
    stext(layer, &lv_font_montserrat_16, SAMPLE_TITLE_X, SAMPLE_HEAD_Y, SAMPLE_TITLE_W,
          SAMPLE_HEAD_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, "Samples");

    char b[64], nb[9];
    size_t nn = strnlen(s_info[s_slot].name, sizeof s_info[s_slot].name);
    if (nn > 8u) nn = 8u;
    memcpy(nb, s_info[s_slot].name, nn);
    nb[nn] = '\0';
    snprintf(b, sizeof b, "U%u %c %s  %uz", (unsigned)(s_slot + 1u), s_menu_open ? '^' : 'v',
             s_info[s_slot].used ? nb : "EMPTY", (unsigned)s_info[s_slot].zones);
    schip(layer, SAMPLE_SLOT_X, SAMPLE_HEAD_Y, SAMPLE_SLOT_W, SAMPLE_HEAD_H, b, s_menu_open, true);
    schip(layer, SAMPLE_NAME_X, SAMPLE_HEAD_Y, SAMPLE_NAME_W, SAMPLE_HEAD_H,
          s_name[0] != '\0' ? s_name : "NAME", false, true);
    schip(layer, SAMPLE_SEND_X, SAMPLE_HEAD_Y, SAMPLE_SEND_W, SAMPLE_HEAD_H, "Send", false, true);
    stext(layer, &lv_font_montserrat_14, SAMPLE_PLAYON_LABEL_X, SAMPLE_HEAD_Y, SAMPLE_PLAYON_LABEL_W,
          SAMPLE_HEAD_H, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, "Play on");
    for (uint8_t i = 0; i < 3; i++) {
        char t[4];
        snprintf(t, sizeof t, "%u", (unsigned)(i + 1u));
        schip(layer, SAMPLE_PLAYON_X0 + i * SAMPLE_PLAYON_PITCH, SAMPLE_HEAD_Y, SAMPLE_PLAYON_W,
              SAMPLE_HEAD_H, t, false, true);
    }
    const uint32_t sc = s_status_color == 2u ? UI_ERROR : s_status_color == 1u ? ui_track_color(1)
                        : s_status_color == 3u ? UI_ACCENT : UI_TEXT_DIM;
    stext(layer, &lv_font_montserrat_14, SAMPLE_STATUS_X, SAMPLE_HEAD_Y, SAMPLE_STATUS_W,
          SAMPLE_HEAD_H, sc, LV_TEXT_ALIGN_RIGHT, s_status);
}

static void draw_engine(lv_layer_t *layer)
{
    const bool editable = engine_editable();
    for (uint8_t i = 0; i < 6; i++) {
        const int32_t x = SAMPLE_ENG_X0 + i * SAMPLE_ENG_PITCH;
        srect(layer, x, SAMPLE_ENG_Y, SAMPLE_ENG_W, SAMPLE_ENG_H,
              i == s_engine_focus ? UI_PANEL_SEL : UI_PANEL_HI, 8);
        sloop_desc_t d;
        char label[16] = "----";
        char value[16] = "--";
        if (sloop_core_desc(SLOOP_DESC_ENGINE, SAMPLE_ENGINE, i, &d)) {
            snprintf(label, sizeof label, "%s", d.label != NULL ? d.label : "----");
            if (editable) {
                int16_t v = sloop_ui_param_value(sloop_ui_selected_track(),
                                                 (uint8_t)(SAMPLE_ENGINE_BASE + i));
                knob_format_value(&d, v, value, sizeof value);
            }
        }
        stext(layer, &lv_font_montserrat_14, x + 10, SAMPLE_ENG_Y + 6, SAMPLE_ENG_W - 20, 18,
              UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, label);
        stext(layer, &lv_font_montserrat_16, x + 10, SAMPLE_ENG_Y + 28, SAMPLE_ENG_W - 20, 22,
              editable ? UI_ACCENT : UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, value);
    }
}

static void draw_record_chip(lv_layer_t *layer)
{
    /* FILES 动作行：idle `Record 5s`；录音中红色 `Stop (n s)`（n = 已录秒数）；
     * UAC 未开流（uac != 1）时灰。 */
    const bool on = s_rec_on;
    const bool enabled = s_rec_uac == 1u;
    char b[24];
    if (on) snprintf(b, sizeof b, "Stop (%u s)", (unsigned)rec_elapsed_s());
    else snprintf(b, sizeof b, "Record %us", (unsigned)SAMPLE_REC_SECONDS);
    const uint32_t bg = on ? UI_ERROR : enabled ? UI_PANEL_HI : UI_PANEL;
    const uint32_t fg = on ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM;
    schip_col(layer, SAMPLE_REC_X, SAMPLE_REC_Y, SAMPLE_REC_W, SAMPLE_REC_H, b, bg, fg);
}

static void draw_files(lv_layer_t *layer)
{
    uint32_t frames = 0;
    for (uint8_t i = 0; i < s_src_n; i++) frames += s_src[i].frames;
    const uint32_t pct = (uint32_t)(((uint64_t)frames * 1000u) / SAMPLE_SRC_MAX_FRAMES);
    srect(layer, SAMPLE_USAGE_X, SAMPLE_USAGE_Y, SAMPLE_USAGE_W, SAMPLE_USAGE_H, UI_PANEL_HI, 7);
    if (pct > 0u) {
        int32_t w = (int32_t)((uint64_t)SAMPLE_USAGE_W * (pct > 1000u ? 1000u : pct) / 1000u);
        srect(layer, SAMPLE_USAGE_X, SAMPLE_USAGE_Y, w, SAMPLE_USAGE_H, UI_ACCENT, 7);
    }
    char b[64], t1[16], t2[16];
    fmt_sec(frames, t1, sizeof t1);
    fmt_sec(SAMPLE_SRC_MAX_FRAMES, t2, sizeof t2);
    snprintf(b, sizeof b, "%s / %s", t1, t2);
    stext(layer, &lv_font_montserrat_14, SAMPLE_USAGE_TEXT_X, SAMPLE_USAGE_Y - 2,
          SAMPLE_USAGE_TEXT_W, SAMPLE_USAGE_H + 4, UI_TEXT, LV_TEXT_ALIGN_RIGHT, b);

    stext(layer, &lv_font_montserrat_14, SAMPLE_COL_NAME_X, SAMPLE_FILES_HDR_Y,
          SAMPLE_COL_NAME_W, 18, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, "FILE");
    stext(layer, &lv_font_montserrat_14, SAMPLE_COL_ROOT_X, SAMPLE_FILES_HDR_Y, SAMPLE_COL_ROOT_W,
          18, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "ROOT");
    stext(layer, &lv_font_montserrat_14, SAMPLE_COL_LOOP_X, SAMPLE_FILES_HDR_Y, SAMPLE_COL_LOOP_W,
          18, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "LOOP");
    stext(layer, &lv_font_montserrat_14, SAMPLE_COL_RANGE_X, SAMPLE_FILES_HDR_Y,
          SAMPLE_COL_RANGE_W, 18, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, "KEYS");
    stext(layer, &lv_font_montserrat_14, SAMPLE_COL_LEN_X, SAMPLE_FILES_HDR_Y, SAMPLE_COL_LEN_W,
          18, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT, "LEN");

    if (s_src_n == 0u) {
        stext(layer, &lv_font_montserrat_16, SAMPLE_CARD_X + 20, SAMPLE_FILES_ROW_Y + 20,
              SAMPLE_CARD_W - 40, 40, UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER,
              "Open to add WAV files (storage/in or sdcard/WAV)");
        return;
    }
    for (uint8_t i = 0; i < SAMPLE_FILES_ROWS && i < s_src_n; i++) {
        const int32_t y = SAMPLE_FILES_ROW_Y + i * SAMPLE_FILES_ROW_PITCH;
        if (i == s_focus_row) srect(layer, SAMPLE_CARD_X + 8, y, SAMPLE_CARD_W - 16,
                                    SAMPLE_FILES_ROW_H, UI_PANEL_SEL, 6);
        stext(layer, &lv_font_montserrat_16, SAMPLE_COL_PLAY_X, y, SAMPLE_COL_PLAY_W,
              SAMPLE_FILES_ROW_H, UI_ACCENT, LV_TEXT_ALIGN_CENTER, ">");
        stext(layer, &lv_font_montserrat_14, SAMPLE_COL_NAME_X, y, SAMPLE_COL_NAME_W,
              SAMPLE_FILES_ROW_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, s_src[i].name);
        char rn[4];
        note_name(s_src[i].root, rn);
        snprintf(b, sizeof b, "- %s +", rn);
        stext(layer, &lv_font_montserrat_14, SAMPLE_COL_ROOT_X, y, SAMPLE_COL_ROOT_W,
              SAMPLE_FILES_ROW_H, UI_TEXT, LV_TEXT_ALIGN_CENTER, b);
        stext(layer, &lv_font_montserrat_14, SAMPLE_COL_LOOP_X, y, SAMPLE_COL_LOOP_W,
              SAMPLE_FILES_ROW_H, UI_TEXT, LV_TEXT_ALIGN_CENTER, loop_text(s_src[i].loop));
        char l1[4], l2[4];
        note_name(s_src[i].lo, l1);
        note_name(s_src[i].hi, l2);
        snprintf(b, sizeof b, "%s-%s", l1, l2);
        stext(layer, &lv_font_montserrat_14, SAMPLE_COL_RANGE_X, y, SAMPLE_COL_RANGE_W,
              SAMPLE_FILES_ROW_H, UI_TEXT, LV_TEXT_ALIGN_CENTER, b);
        char sec[16];
        fmt_sec(s_src[i].frames, sec, sizeof sec);
        stext(layer, &lv_font_montserrat_14, SAMPLE_COL_LEN_X, y, SAMPLE_COL_LEN_W,
              SAMPLE_FILES_ROW_H, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT, sec);
        stext(layer, &lv_font_montserrat_14, SAMPLE_COL_DEL_X, y, SAMPLE_COL_DEL_W,
              SAMPLE_FILES_ROW_H, UI_ERROR, LV_TEXT_ALIGN_CENTER, "x");
    }
}

static void draw_chop(lv_layer_t *layer)
{
    const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
    uint32_t start[SLOOP_SAMPLE_MAX_MARKS], end[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = chop_segments(start, end, mi);

    srect(layer, SAMPLE_WAVE_X, SAMPLE_WAVE_Y, SAMPLE_WAVE_W, SAMPLE_WAVE_H, UI_PANEL_HI, 6);
    if (s_sel < n && total > 0u) {
        const int32_t x1 = SAMPLE_WAVE_X + (int32_t)((uint64_t)start[s_sel] * SAMPLE_WAVE_W / total);
        const int32_t x2 = SAMPLE_WAVE_X + (int32_t)((uint64_t)end[s_sel] * SAMPLE_WAVE_W / total);
        srect(layer, x1, SAMPLE_WAVE_Y, x2 > x1 ? x2 - x1 : 1, SAMPLE_WAVE_H, UI_PANEL_SEL, 0);
    }
    if (s_peaks_n > 0u) {
        const int32_t mid = SAMPLE_WAVE_Y + SAMPLE_WAVE_H / 2;
        for (size_t i = 0; i < s_peaks_n; i++) {
            const int32_t x = SAMPLE_WAVE_X + (int32_t)(i * SAMPLE_WAVE_W / s_peaks_n);
            const int32_t lo = (int32_t)s_peaks[i * 2u];
            const int32_t hi = (int32_t)s_peaks[i * 2u + 1u];
            int32_t y1 = mid - (int32_t)((int64_t)hi * (SAMPLE_WAVE_H / 2) / 30000);
            int32_t y2 = mid - (int32_t)((int64_t)lo * (SAMPLE_WAVE_H / 2) / 30000);
            if (y2 <= y1) y2 = y1 + 1;
            srect(layer, x, y1, 3, y2 - y1, UI_TEXT_DIM, 0);
        }
    }
    if (total > 0u && n == 0u) {
        stext(layer, &lv_font_montserrat_14, SAMPLE_WAVE_X + 12, SAMPLE_WAVE_Y + 12,
              SAMPLE_WAVE_W - 24, 20, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT,
              "tap the wave to add markers (hits / grid / equal also work)");
    }
    if (total > 0u) {
        for (uint8_t i = 0; i < n; i++) {
            const int32_t x = SAMPLE_WAVE_X + (int32_t)((uint64_t)start[i] * SAMPLE_WAVE_W / total);
            srect(layer, x, SAMPLE_WAVE_Y, i == s_sel ? 3 : 2, SAMPLE_WAVE_H,
                  i == s_sel ? UI_ACCENT : ui_track_color(2), 0);
            char b[16], nb[4];
            note_name((uint8_t)(s_key0 + i), nb);
            snprintf(b, sizeof b, "%u %s", (unsigned)(i + 1u), nb);
            stext(layer, &lv_font_montserrat_14, x + 3, SAMPLE_WAVE_Y + 2, 64, 18, UI_TEXT,
                  LV_TEXT_ALIGN_LEFT, b);
        }
    }

    /* 选中 chop 面板 */
    char b[48], nb[4];
    if (n > 0u) {
        if (s_sel >= n) s_sel = (uint8_t)(n - 1u);
        note_name((uint8_t)(s_key0 + s_sel), nb);
        snprintf(b, sizeof b, "Chop %u  %s", (unsigned)(s_sel + 1u), nb);
    } else {
        snprintf(b, sizeof b, "Chop -");
    }
    stext(layer, &lv_font_montserrat_16, SAMPLE_CHOP_PLAY_X, SAMPLE_CHOP_INFO_Y,
          SAMPLE_CHOP_PLAY_W, SAMPLE_CHOP_INFO_H, UI_ACCENT, LV_TEXT_ALIGN_CENTER, ">");
    stext(layer, &lv_font_montserrat_16, SAMPLE_CHOP_PLAY_X + 40, SAMPLE_CHOP_INFO_Y, 600,
          SAMPLE_CHOP_INFO_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, b);
    schip(layer, SAMPLE_KEEP_X, SAMPLE_CHOP_INFO_Y + 4, SAMPLE_KEEP_W, SAMPLE_CHOP_INFO_H - 8,
          "keep", n > 0u && s_keep[mi[s_sel < n ? s_sel : 0]] != 0u, n > 0u);
    schip(layer, SAMPLE_CHOP_DEL_X, SAMPLE_CHOP_INFO_Y + 4, SAMPLE_CHOP_DEL_W,
          SAMPLE_CHOP_INFO_H - 8, "del", false, n > 0u);

    /* len 行 */
    schip(layer, SAMPLE_LEN_DN_X, SAMPLE_LEN_Y, SAMPLE_STEP_W, SAMPLE_LEN_H, "<", false, n > 0u);
    schip(layer, SAMPLE_LEN_UP_X, SAMPLE_LEN_Y, SAMPLE_STEP_W, SAMPLE_LEN_H, ">", false, n > 0u);
    schip(layer, SAMPLE_LEN_FULL_X, SAMPLE_LEN_Y, SAMPLE_LEN_FULL_W, SAMPLE_LEN_H, "Full", false,
          n > 0u);
    srect(layer, SAMPLE_LEN_BAR_X, SAMPLE_LEN_Y + 6, SAMPLE_LEN_BAR_W, SAMPLE_LEN_H - 12,
          UI_PANEL_HI, 7);
    if (n > 0u && total > 0u) {
        const int32_t w = (int32_t)((uint64_t)sel_len() * SAMPLE_LEN_BAR_W / total);
        srect(layer, SAMPLE_LEN_BAR_X, SAMPLE_LEN_Y + 6, w > 0 ? w : 1, SAMPLE_LEN_H - 12,
              UI_ACCENT, 7);
        char s1[16], s2[16];
        fmt_sec(sel_len(), s1, sizeof s1);
        fmt_sec(total > start[s_sel] ? total - start[s_sel] : total, s2, sizeof s2);
        snprintf(b, sizeof b, "%s / %s", s1, s2);
        stext(layer, &lv_font_montserrat_14, SAMPLE_LEN_TEXT_X, SAMPLE_LEN_Y, SAMPLE_LEN_TEXT_W,
              SAMPLE_LEN_H, UI_TEXT, LV_TEXT_ALIGN_CENTER, b);
    }

    /* pos 微调 */
    static const char *const pos_txt[4] = {"-50", "-10", "+10", "+50"};
    for (uint8_t i = 0; i < 4; i++) {
        schip(layer, SAMPLE_POS_X0 + i * SAMPLE_POS_PITCH, SAMPLE_POS_Y, SAMPLE_POS_W,
              SAMPLE_POS_H, pos_txt[i], false, n > 0u);
    }
    stext(layer, &lv_font_montserrat_14, SAMPLE_POS_X0 + 4 * SAMPLE_POS_PITCH, SAMPLE_POS_Y,
          260, SAMPLE_POS_H, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, "ms");

    /* 工具两行 */
    static const char *const div_txt[SAMPLE_MAXLEN_STEPS] = {"1 bar", "1/2", "1/4", "1/8", "1/16"};
    static const char *const maxlen_txt[5] = {"max -", "0.25 s", "0.5 s", "1 s", "2 s"};
    schip(layer, SAMPLE_HITS_X, SAMPLE_TOOL1_Y, SAMPLE_HITS_W, SAMPLE_TOOL_H, "Chop hits",
          false, s_src_n > 0u);
    schip(layer, SAMPLE_SENS_DN_X, SAMPLE_TOOL1_Y, SAMPLE_SENS_W, SAMPLE_TOOL_H, "-", false,
          s_src_n > 0u);
    schip(layer, SAMPLE_SENS_UP_X, SAMPLE_TOOL1_Y, SAMPLE_SENS_W, SAMPLE_TOOL_H, "+", false,
          s_src_n > 0u);
    snprintf(b, sizeof b, "sens %u", (unsigned)s_sens);
    stext(layer, &lv_font_montserrat_14, SAMPLE_SENS_UP_X + SAMPLE_SENS_W + 6, SAMPLE_TOOL1_Y,
          96, SAMPLE_TOOL_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, b);
    schip(layer, SAMPLE_GRID_X, SAMPLE_TOOL1_Y, SAMPLE_GRID_W, SAMPLE_TOOL_H, "Grid", false,
          s_src_n > 0u);
    schip(layer, SAMPLE_GRID_X + SAMPLE_GRID_W + 4, SAMPLE_TOOL1_Y, SAMPLE_GRID_W, SAMPLE_TOOL_H,
          div_txt[s_div % SAMPLE_MAXLEN_STEPS], false, s_src_n > 0u);
    schip(layer, SAMPLE_EQUAL_X, SAMPLE_TOOL1_Y, SAMPLE_EQUAL_W, SAMPLE_TOOL_H, "Equal", false,
          s_src_n > 0u);
    schip(layer, SAMPLE_EQN_DN_X, SAMPLE_TOOL1_Y, SAMPLE_EQN_W, SAMPLE_TOOL_H, "-", false,
          s_src_n > 0u);
    schip(layer, SAMPLE_EQN_UP_X, SAMPLE_TOOL1_Y, SAMPLE_EQN_W, SAMPLE_TOOL_H, "+", false,
          s_src_n > 0u);
    snprintf(b, sizeof b, "%u", (unsigned)s_eqn);
    stext(layer, &lv_font_montserrat_14, SAMPLE_EQN_UP_X + SAMPLE_EQN_W + 6, SAMPLE_TOOL1_Y, 32,
          SAMPLE_TOOL_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, b);
    char kn[4];
    note_name(s_key0, kn);
    stext(layer, &lv_font_montserrat_14, SAMPLE_KEY_X, SAMPLE_TOOL1_Y, 28, SAMPLE_TOOL_H,
          UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, "KEY");
    stext(layer, &lv_font_montserrat_14, SAMPLE_KEY_X + 28, SAMPLE_TOOL1_Y, 22, SAMPLE_TOOL_H,
          UI_TEXT, LV_TEXT_ALIGN_LEFT, kn);
    schip(layer, SAMPLE_KEY_DN_X, SAMPLE_TOOL1_Y, SAMPLE_KEY_STEP_W, SAMPLE_TOOL_H, "-", false,
          s_src_n > 0u);
    schip(layer, SAMPLE_KEY_UP_X, SAMPLE_TOOL1_Y, SAMPLE_KEY_STEP_W, SAMPLE_TOOL_H, "+", false,
          s_src_n > 0u);

    schip(layer, SAMPLE_MODE_X, SAMPLE_TOOL2_Y, SAMPLE_MODE2_W, SAMPLE_TOOL_H,
          s_chop_mode == 0u ? "1 chop = 1 key" : "chop on all keys", s_chop_mode != 0u, true);
    schip(layer, SAMPLE_LOOP_X, SAMPLE_TOOL2_Y, SAMPLE_LOOP_W, SAMPLE_TOOL_H,
          s_chop_loop == 0u ? "one shot" : "loop", s_chop_loop != 0u, true);
    schip(layer, SAMPLE_MAXLEN_X, SAMPLE_TOOL2_Y, SAMPLE_MAXLEN_W, SAMPLE_TOOL_H,
          maxlen_txt[s_maxlen_idx % 5u], s_maxlen_idx != 0u, true);
    schip(layer, SAMPLE_FIT_X, SAMPLE_TOOL2_Y, SAMPLE_FIT_W, SAMPLE_TOOL_H, "Fit", false, true);
    schip(layer, SAMPLE_ALL_X, SAMPLE_TOOL2_Y, SAMPLE_ALL_W, SAMPLE_TOOL_H, "All", false, true);
    schip(layer, SAMPLE_NONE_X, SAMPLE_TOOL2_Y, SAMPLE_NONE_W, SAMPLE_TOOL_H, "None", false, true);
    schip(layer, SAMPLE_CLR_X, SAMPLE_TOOL2_Y, SAMPLE_CLR_W, SAMPLE_TOOL_H, "Clear", false, true);
    uint32_t sum = 0;
    for (uint8_t i = 0; i < s_src_n; i++) sum += s_src[i].frames;
    char u1[16], u2[16];
    fmt_sec(sum, u1, sizeof u1);
    fmt_sec(SAMPLE_SRC_MAX_FRAMES, u2, sizeof u2);
    snprintf(b, sizeof b, "%s / %s", u1, u2);
    stext(layer, &lv_font_montserrat_14, SAMPLE_CLR_X + SAMPLE_CLR_W + 32, SAMPLE_TOOL2_Y, 300,
          SAMPLE_TOOL_H, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, b);
}

static void draw_pads(lv_layer_t *layer)
{
    uint32_t st[SLOOP_SAMPLE_MAX_MARKS], en[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = chop_segments(st, en, mi);
    for (uint8_t i = 0; i < SLOOP_SAMPLE_MAX_PADS; i++) {
        const int32_t x = SAMPLE_PAD_X0 + i * SAMPLE_PAD_PITCH;
        const bool on = i < n;
        char b[16], nb[4];
        if (on) {
            note_name((uint8_t)(s_key0 + i), nb);
            snprintf(b, sizeof b, "%u %s", (unsigned)(i + 1u), nb);
        } else {
            snprintf(b, sizeof b, "%u -", (unsigned)(i + 1u));
        }
        schip(layer, x, SAMPLE_PAD_Y, SAMPLE_PAD_W, SAMPLE_PAD_H, b, on && i == s_sel, on);
    }
}

static void draw_overlays(lv_layer_t *layer)
{
    if (s_menu_open) {
        for (uint8_t i = 0; i < SAMPLE_MENU_ROWS; i++) {
            const int32_t y = SAMPLE_HEAD_Y + SAMPLE_HEAD_H + 2 + i * SAMPLE_MENU_ROW_H;
            const bool erase = i >= 4u;
            const uint8_t slot = erase ? (uint8_t)(i - 4u) : i;
            char b[48];
            if (erase) {
                snprintf(b, sizeof b, "Erase U%u", (unsigned)(slot + 1u));
            } else {
                char nb[9];
                size_t nn = strnlen(s_info[slot].name, sizeof s_info[slot].name);
                if (nn > 8u) nn = 8u;
                memcpy(nb, s_info[slot].name, nn);
                nb[nn] = '\0';
                snprintf(b, sizeof b, "U%u %s%s", (unsigned)(slot + 1u),
                         s_info[slot].used ? nb : "EMPTY",
                         slot == s_slot ? " *" : "");
            }
            srect(layer, SAMPLE_SLOT_X, y, SAMPLE_SLOT_W, SAMPLE_MENU_ROW_H, UI_PANEL_SEL, 4);
            stext(layer, &lv_font_montserrat_14, SAMPLE_SLOT_X + 10, y, SAMPLE_SLOT_W - 16,
                  SAMPLE_MENU_ROW_H, erase ? UI_ERROR : UI_TEXT, LV_TEXT_ALIGN_LEFT, b);
        }
    }
    if (s_pick_open) {
        seq_draw_dim(layer, s_dx, s_dy, SAMPLE_W, SAMPLE_H);
        srect(layer, SAMPLE_PICK_X, SAMPLE_PICK_Y, SAMPLE_PICK_W, SAMPLE_PICK_H, UI_PANEL, 10);
        srect(layer, SAMPLE_PICK_X, SAMPLE_PICK_Y, SAMPLE_PICK_W, 36, UI_PANEL_SEL, 10);
        stext(layer, &lv_font_montserrat_16, SAMPLE_PICK_X + 14, SAMPLE_PICK_Y, 600, 36, UI_TEXT,
              LV_TEXT_ALIGN_LEFT, "Open WAV  (storage/in, sdcard/WAV)");
        schip(layer, SAMPLE_PICK_CLOSE_X, SAMPLE_PICK_CLOSE_Y, SAMPLE_PICK_CLOSE_W,
              SAMPLE_PICK_CLOSE_H, "close", false, true);
        if (s_pick_n == 0u) {
            stext(layer, &lv_font_montserrat_14, SAMPLE_PICK_X + 16, SAMPLE_PICK_ROW_Y, 600, 30,
                  UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT, "no .wav files");
        }
        for (uint8_t i = 0; i < SAMPLE_PICK_ROWS && i < s_pick_n; i++) {
            const int32_t y = SAMPLE_PICK_ROW_Y + i * SAMPLE_PICK_ROW_H;
            srect(layer, SAMPLE_PICK_X + 8, y, SAMPLE_PICK_W - 16, SAMPLE_PICK_ROW_H - 2,
                  UI_PANEL_HI, 5);
            char b[64];
            snprintf(b, sizeof b, "%.40s  (%u B)", s_pick_ent[i].name, (unsigned)s_pick_ent[i].size);
            stext(layer, &lv_font_montserrat_14, SAMPLE_PICK_X + 18, y, SAMPLE_PICK_W - 36,
                  SAMPLE_PICK_ROW_H - 2, UI_TEXT, LV_TEXT_ALIGN_LEFT, b);
        }
    }
}

static void sample_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    s_dx = a.x1;
    s_dy = a.y1;

    srect(layer, 0, 0, SAMPLE_W, SAMPLE_H, UI_BG, 0);
    draw_header(layer);
    draw_engine(layer);
    srect(layer, SAMPLE_CARD_X, SAMPLE_CARD_Y, SAMPLE_CARD_W, SAMPLE_CARD_H, UI_PANEL, 10);
    schip(layer, SAMPLE_OPEN_X, SAMPLE_OPEN_Y, SAMPLE_OPEN_W, SAMPLE_OPEN_H, "Open", s_pick_open,
          true);
    schip(layer, SAMPLE_CLEAR_X, SAMPLE_OPEN_Y, SAMPLE_CLEAR_W, SAMPLE_OPEN_H, "Clear", false,
          s_src_n > 0u);
    if (s_mode == SLOOP_UI_SAMPLE_MODE_FILES) draw_record_chip(layer);
    stext(layer, &lv_font_montserrat_14, SAMPLE_HINT_X, SAMPLE_OPEN_Y, SAMPLE_HINT_W,
          SAMPLE_OPEN_H, UI_TEXT_DIM, LV_TEXT_ALIGN_LEFT,
          s_mode == SLOOP_UI_SAMPLE_MODE_CHOP
              ? "tap adds a marker; tap a marker selects it; drag moves it; hold deletes"
              : "each file becomes a zone; Send writes the selected USR slot");
    schip(layer, SAMPLE_FILES_X, SAMPLE_MODE_Y, SAMPLE_MODE_W, SAMPLE_MODE_H, "Files",
          s_mode == SLOOP_UI_SAMPLE_MODE_FILES, true);
    schip(layer, SAMPLE_CHOP_X, SAMPLE_MODE_Y, SAMPLE_MODE_W, SAMPLE_MODE_H, "Chop",
          s_mode == SLOOP_UI_SAMPLE_MODE_CHOP, true);
    if (s_mode == SLOOP_UI_SAMPLE_MODE_FILES) {
        draw_files(layer);
    } else {
        draw_chop(layer);
    }
    draw_pads(layer);
    draw_overlays(layer);
}

/* ------------------------------------------------------------- 触摸/注入 --- */
static sample_layout_ctx_t layout_ctx(void)
{
    uint32_t st[SLOOP_SAMPLE_MAX_MARKS], en[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
    return (sample_layout_ctx_t){
        .mode = s_mode,
        .files = s_src_n,
        .marks = s_marks_n,
        .pads = chop_segments(st, en, mi),
        .pick_open = s_pick_open ? 1u : 0u,
        .pick_count = s_pick_n,
        .menu_open = s_menu_open ? 1u : 0u,
    };
}

static void tap_set(sloop_tap_result_t *out, uint8_t ctl, uint8_t row, int16_t value, int8_t d,
                    uint8_t err)
{
    if (out == NULL) return;
    out->kind = SLOOP_TAP_SAMPLE_UI;
    out->a = ctl;
    out->b = row;
    out->v = value;
    out->d = d;
    out->err = err;
}

static uint8_t wave_marker_at(int16_t off)
{
    const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
    if (total == 0u) return 0xFFu;
    for (uint8_t i = 0; i < s_marks_n; i++) {
        const int32_t mx = (int32_t)((uint64_t)s_marks[i] * SAMPLE_WAVE_W / total);
        if (off >= mx - 8 && off <= mx + 8) return i;
    }
    return 0xFFu;
}

static uint8_t chop_index_of_mark(uint8_t mark)
{
    uint32_t st[SLOOP_SAMPLE_MAX_MARKS], en[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
    uint8_t n = chop_segments(st, en, mi);
    for (uint8_t i = 0; i < n; i++) {
        if (mi[i] == mark) return i;
    }
    return 0xFFu;
}

static bool sample_act(uint8_t ctl, uint8_t row, int16_t value, int8_t d, int16_t *result,
                       uint8_t *err)
{
    *err = 0;
    *result = 0;
    switch (ctl) {
    case SLOOP_SAMPLE_CTL_SLOT_MENU:
        s_menu_open = !s_menu_open;
        *result = s_menu_open ? 1 : 0;
        break;
    case SLOOP_SAMPLE_CTL_NAME: {
        sloop_ui_text_open("SLOT NAME", s_name, 8, 1);
        *result = (int16_t)strlen(s_name);
        break;
    }
    case SLOOP_SAMPLE_CTL_SEND:
        *result = sloop_ui_sample_send() ? 1 : 0;
        if (!*result) *err = 2;
        break;
    case SLOOP_SAMPLE_CTL_PLAYON:
        play_on(row);
        *result = row;
        break;
    case SLOOP_SAMPLE_CTL_FILES:
        if (s_mode != SLOOP_UI_SAMPLE_MODE_FILES && s_rec_on) (void)rec_finish();
        s_mode = SLOOP_UI_SAMPLE_MODE_FILES;
        s_peaks_n = 0;
        s_src_rev = 0;
        *result = 0;
        break;
    case SLOOP_SAMPLE_CTL_CHOP:
        if (s_mode != SLOOP_UI_SAMPLE_MODE_CHOP && s_rec_on) (void)rec_finish();
        s_mode = SLOOP_UI_SAMPLE_MODE_CHOP;
        s_src_rev = 0;
        *result = 1;
        break;
    case SLOOP_SAMPLE_CTL_OPEN:
        if (s_pick_open) {
            s_pick_open = false;
        } else {
            picker_build();
        }
        *result = s_pick_open ? (int16_t)s_pick_n : 0;
        break;
    case SLOOP_SAMPLE_CTL_CLEAR:
        sample_src_clear();
        s_marks_n = 0;
        s_sel = 0;
        apply_marks();
        s_src_rev = 0;
        status_store("LIST CLEARED", 1);
        break;
    case SLOOP_SAMPLE_CTL_PICK_CLOSE:
        s_pick_open = false;
        break;
    case SLOOP_SAMPLE_CTL_PICK_ROW:
        if (!picker_open(row)) *err = 2;
        *result = s_src_n;
        break;
    case SLOOP_SAMPLE_CTL_FILE_PLAY:
        s_focus_row = row;
        if (row < s_src_n) {
            char b[48];
            snprintf(b, sizeof b, "PLAY %s", s_src[row].name);
            status_store(b, 3);
        }
        *result = row;
        break;
    case SLOOP_SAMPLE_CTL_FILE_ROOT_DN:
    case SLOOP_SAMPLE_CTL_FILE_ROOT_UP:
        file_root(row, ctl == SLOOP_SAMPLE_CTL_FILE_ROOT_UP ? 1 : -1);
        *result = row < s_src_n ? s_src[row].root : 0;
        s_focus_row = row;
        break;
    case SLOOP_SAMPLE_CTL_FILE_LOOP:
        file_loop(row);
        *result = row < s_src_n ? s_src[row].loop : 0;
        s_focus_row = row;
        break;
    case SLOOP_SAMPLE_CTL_FILE_LO_DN:
    case SLOOP_SAMPLE_CTL_FILE_LO_UP:
    case SLOOP_SAMPLE_CTL_FILE_HI_DN:
    case SLOOP_SAMPLE_CTL_FILE_HI_UP: {
        const bool hi = ctl == SLOOP_SAMPLE_CTL_FILE_HI_DN || ctl == SLOOP_SAMPLE_CTL_FILE_HI_UP;
        const int8_t delta = (ctl == SLOOP_SAMPLE_CTL_FILE_LO_UP ||
                              ctl == SLOOP_SAMPLE_CTL_FILE_HI_UP)
                                 ? 1
                                 : -1;
        file_range(row, hi, delta);
        *result = row < s_src_n ? (hi ? s_src[row].hi : s_src[row].lo) : 0;
        s_focus_row = row;
        break;
    }
    case SLOOP_SAMPLE_CTL_FILE_DEL:
        file_delete(row);
        *result = s_src_n;
        break;
    case SLOOP_SAMPLE_CTL_WAVE: {
        uint8_t mark = wave_marker_at(value);
        if (mark != 0xFFu) {
            uint8_t ci = chop_index_of_mark(mark);
            if (ci != 0xFFu) s_sel = ci;
            s_focus_row = mark;
            *result = mark;
            break;
        }
        const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
        if (total == 0u) {
            *err = 2;
            break;
        }
        uint32_t pos = (uint32_t)((int64_t)value * total / SAMPLE_WAVE_W);
        if (pos >= total) pos = total - 1u;
        mark = mark_insert(pos);
        if (mark == 0xFFu) {
            *err = 2;
            break;
        }
        s_focus_row = mark;
        *result = mark;
        break;
    }
    case SLOOP_SAMPLE_CTL_KEEP: {
        uint8_t m = sel_mark();
        if (m == 0xFFu) {
            *err = 2;
            break;
        }
        s_keep[m] = s_keep[m] != 0u ? 0u : 1u;
        apply_marks();
        *result = s_keep[m];
        break;
    }
    case SLOOP_SAMPLE_CTL_LEN_DN:
    case SLOOP_SAMPLE_CTL_LEN_UP: {
        uint8_t m = sel_mark();
        const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
        if (m == 0xFFu || total == 0u) {
            *err = 2;
            break;
        }
        uint32_t next_mark = 0xFFu;
        for (uint8_t i = m + 1u; i < s_marks_n; i++) {
            if (s_keep[i] != 0u) {
                next_mark = i;
                break;
            }
        }
        const uint32_t start = s_marks[m];
        uint32_t end = next_mark != 0xFFu ? s_marks[next_mark] : total;
        const uint32_t step = SAMPLE_RATE / 100u; /* 10 ms */
        if (ctl == SLOOP_SAMPLE_CTL_LEN_UP) {
            end = end + step > total ? total : end + step;
        } else {
            const uint32_t min_end = start + step;
            end = end > min_end + step ? end - step : min_end;
        }
        if (end >= total) {
            if (next_mark != 0xFFu) mark_delete(next_mark);
            end = total;
        } else if (next_mark != 0xFFu) {
            s_marks[next_mark] = end;
            apply_marks();
        } else {
            mark_insert(end);
        }
        *result = (int16_t)((end > start ? end - start : 0u) / 10u);
        break;
    }
    case SLOOP_SAMPLE_CTL_FULL: {
        uint8_t m = sel_mark();
        if (m == 0xFFu) {
            *err = 2;
            break;
        }
        while (m + 1u < s_marks_n) {
            uint8_t next = 0xFFu;
            for (uint8_t i = m + 1u; i < s_marks_n; i++) {
                if (s_keep[i] != 0u) {
                    next = i;
                    break;
                }
            }
            if (next == 0xFFu) break;
            mark_delete(next);
        }
        *result = 0;
        status_store("LEN FULL", 1);
        break;
    }
    case SLOOP_SAMPLE_CTL_CHOP_DEL: {
        uint8_t m = sel_mark();
        if (m == 0xFFu) {
            *err = 2;
            break;
        }
        mark_delete(m);
        *result = s_marks_n;
        break;
    }
    case SLOOP_SAMPLE_CTL_POS_DN50:
    case SLOOP_SAMPLE_CTL_POS_DN10:
    case SLOOP_SAMPLE_CTL_POS_UP10:
    case SLOOP_SAMPLE_CTL_POS_UP50: {
        uint8_t m = sel_mark();
        if (m == 0xFFu) {
            *err = 2;
            break;
        }
        int32_t ms = ctl == SLOOP_SAMPLE_CTL_POS_DN50 ? -50
                     : ctl == SLOOP_SAMPLE_CTL_POS_DN10 ? -10
                     : ctl == SLOOP_SAMPLE_CTL_POS_UP10 ? 10
                                                          : 50;
        if (!mark_action(1u, m, ms * (int32_t)(SAMPLE_RATE / 1000u))) *err = 2;
        *result = s_marks[m];
        break;
    }
    case SLOOP_SAMPLE_CTL_HITS:
        chop_hits();
        *result = s_marks_n;
        break;
    case SLOOP_SAMPLE_CTL_SENS_DN:
    case SLOOP_SAMPLE_CTL_SENS_UP:
        if (ctl == SLOOP_SAMPLE_CTL_SENS_UP) {
            if (s_sens < 10u) s_sens++;
        } else if (s_sens > 1u) {
            s_sens--;
        }
        *result = s_sens;
        status_store("SENS", 1);
        break;
    case SLOOP_SAMPLE_CTL_GRID:
        s_div = (uint8_t)((s_div + 1u) % SAMPLE_MAXLEN_STEPS);
        chop_grid();
        *result = s_div;
        break;
    case SLOOP_SAMPLE_CTL_EQUAL:
        if (d > 0 && s_eqn < 16u) s_eqn++;
        else if (d < 0 && s_eqn > 2u) s_eqn--;
        else if (d == 0) s_eqn = s_eqn >= 16u ? 2u : (uint8_t)(s_eqn + 1u);
        chop_equal();
        *result = s_eqn;
        break;
    case SLOOP_SAMPLE_CTL_KEY_DN:
    case SLOOP_SAMPLE_CTL_KEY_UP:
        if (ctl == SLOOP_SAMPLE_CTL_KEY_UP) {
            if (s_key0 < 84u) s_key0++;
        } else if (s_key0 > 36u) {
            s_key0--;
        }
        *result = s_key0;
        break;
    case SLOOP_SAMPLE_CTL_MODE:
        s_chop_mode = s_chop_mode == 0u ? 1u : 0u;
        *result = s_chop_mode;
        break;
    case SLOOP_SAMPLE_CTL_LOOP:
        s_chop_loop = s_chop_loop == 0u ? 1u : 0u;
        apply_marks();
        *result = s_chop_loop;
        break;
    case SLOOP_SAMPLE_CTL_MAXLEN:
        s_maxlen_idx = (uint8_t)((s_maxlen_idx + 1u) % 5u);
        apply_marks();
        *result = s_maxlen_idx;
        break;
    case SLOOP_SAMPLE_CTL_FIT:
        chop_fit();
        *result = s_maxlen_idx;
        break;
    case SLOOP_SAMPLE_CTL_ALL:
        for (uint8_t i = 0; i < s_marks_n; i++) s_keep[i] = 1u;
        apply_marks();
        *result = s_marks_n;
        break;
    case SLOOP_SAMPLE_CTL_NONE:
        for (uint8_t i = 0; i < s_marks_n; i++) s_keep[i] = 0u;
        apply_marks();
        *result = 0;
        break;
    case SLOOP_SAMPLE_CTL_CLEAR_MARKS:
        s_marks_n = 0;
        s_sel = 0;
        apply_marks();
        *result = 0;
        status_store("MARKS CLEARED", 1);
        break;
    case SLOOP_SAMPLE_CTL_PAD: {
        uint32_t st[SLOOP_SAMPLE_MAX_MARKS], en[SLOOP_SAMPLE_MAX_MARKS];
        uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
        uint8_t n = chop_segments(st, en, mi);
        if (row == 0xFEu) {
            if (n > 0u) {
                if (s_sel >= n) s_sel = (uint8_t)(n - 1u);
                char b[32], nb[4];
                note_name((uint8_t)(s_key0 + s_sel), nb);
                snprintf(b, sizeof b, "CHOP %u %s", (unsigned)(s_sel + 1u), nb);
                status_store(b, 3);
                *result = s_sel;
            } else {
                *err = 2;
            }
            break;
        }
        if (row >= n) {
            *err = 2;
            break;
        }
        s_sel = row;
        char nb[4];
        note_name((uint8_t)(s_key0 + row), nb);
        status_store(nb, 3);
        *result = (int16_t)(s_key0 + row);
        break;
    }
    case SLOOP_SAMPLE_CTL_ENGINE: {
        if (!engine_editable()) {
            status_store("NOT SAMPLE TRACK", 3);
            *err = 2;
            break;
        }
        s_engine_focus = row;
        int16_t v = sloop_ui_param_value(sloop_ui_selected_track(),
                                         (uint8_t)(SAMPLE_ENGINE_BASE + row));
        if (d != 0) {
            engine_write(row, (int16_t)(v + d));
            v = sloop_ui_param_value(sloop_ui_selected_track(),
                                     (uint8_t)(SAMPLE_ENGINE_BASE + row));
        }
        *result = v;
        break;
    }
    case SLOOP_SAMPLE_CTL_RECORD: {
        if (s_rec_on) {
            *result = rec_finish();
            if (*result < 0) *err = 2;
            break;
        }
        sloop_rec_state_t rs;
        sloop_rec_state(&rs);
        s_rec_uac = rs.uac;
        if (rs.uac != 1u) {
            status_store("NO FM-1", 3);
            *result = -1;
            *err = 1;
            break;
        }
        s_was_monitoring = rs.monitoring != 0u;
        if (!s_was_monitoring && sloop_rec_monitor(true) != ESP_OK) {
            status_store("NO FM-1", 3);
            *result = -1;
            *err = 1;
            break;
        }
        if (sloop_rec_record_ex(true, false) != ESP_OK) {
            const sloop_rec_err_t e = sloop_rec_last_error();
            if (e == SLOOP_REC_ERR_SD || e == SLOOP_REC_ERR_SD_LOST) {
                status_store("NO SD", 2);
                *result = -2;
            } else if (e == SLOOP_REC_ERR_NO_UAC) {
                status_store("NO FM-1", 3);
                *result = -1;
            } else {
                status_store("REC ERR", 2);
                *result = -3;
            }
            *err = 1;
            if (!s_was_monitoring) (void)sloop_rec_monitor(false);
            break;
        }
        s_rec_on = true;
        s_rec_start_ms = lv_tick_get();
        status_store("REC", 3);
        *result = 1;
        break;
    }
    default:
        *err = 2;
        break;
    }
    return true;
}

/* ------------------------------------------------------------------- 构建 --- */
lv_obj_t *page_sample_build(lv_obj_t *parent)
{
    s_obj = lv_obj_create(parent);
    UI_BUILD_CHECK(s_obj);
    lv_obj_remove_style_all(s_obj);
    lv_obj_set_scrollable(s_obj, false);
    lv_obj_set_clickable(s_obj, true);
    lv_obj_set_pos(s_obj, 0, 0);
    lv_obj_set_size(s_obj, SAMPLE_W, SAMPLE_H);
    lv_obj_add_event_cb(s_obj, sample_event_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_obj, sample_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_obj, sample_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_obj, sample_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_obj, sample_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(s_obj, sample_event_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(s_obj, sample_event_cb, LV_EVENT_INDEV_RESET, NULL);
    s_drag_mark = 0xFFu;
    s_press_ctl = 0xFFu;
    s_info_valid = false;
    s_sig = 0xFFFFFFFFu;
    s_src_rev = 0;
    info_poll(true);
    src_snapshot();
    app_state_t st;
    state_get_copy(&st);
    s_rec_uac = st.media_rec.uac;
    if (s_info[s_slot].used) {
        size_t n = strnlen(s_info[s_slot].name, sizeof s_info[s_slot].name);
        if (n > 8u) n = 8u;
        memcpy(s_name, s_info[s_slot].name, n);
        s_name[n] = '\0';
    }
    return parent;
}

void page_sample_forget(void)
{
    /* 离页时仍在录：按完成路径收尾一次（不允许后台继续录而界面已走）。 */
    if (s_rec_on) (void)rec_finish();
    s_obj = NULL;
    s_drag_mark = 0xFFu;
    s_press_ctl = 0xFFu;
    s_menu_open = false;
    s_pick_open = false;
    s_sig = 0xFFFFFFFFu;
}

void page_sample_update(const app_state_t *st)
{
    if (s_obj == NULL || st == NULL) return;

    s_rec_uac = st->media_rec.uac;
    if (s_rec_on && (uint32_t)(lv_tick_get() - s_rec_start_ms) >= SAMPLE_REC_MS) {
        (void)rec_finish();
    }

    char text[64];
    if (sloop_ui_text_poll(text, sizeof text)) {
        snprintf(s_name, sizeof s_name, "%.8s", text);
        status_store("NAME", 1);
    }

    sloop_ui_sample_job(&s_job);
    if (s_job.state == SLOOP_SAMPLE_JOB_BUILD || s_job.state == SLOOP_SAMPLE_JOB_WRITE) {
        sample_job_pump();
        sloop_ui_sample_job(&s_job);
    }
    if (s_job.state != s_job_shown) {
        s_job_shown = s_job.state;
        if (s_job.state == SLOOP_SAMPLE_JOB_OK) {
            status_store("IMPORT OK", 1);
            info_poll(true);
        } else if (s_job.state == SLOOP_SAMPLE_JOB_ERR) {
            if (strcmp(s_job.msg, "playing") == 0) status_store("STOP BEFORE SEND", 2);
            else if (strcmp(s_job.msg, "frozen") == 0) status_store("FROZEN", 2);
            else status_store("IMPORT ERROR", 2);
        } else if (s_job.state == SLOOP_SAMPLE_JOB_UPLOAD) {
            status_store("IMPORTING", 3);
        }
    }
    info_poll(false);
    src_snapshot();
    if (s_mode == SLOOP_UI_SAMPLE_MODE_CHOP && s_peaks_n == 0u && s_src_n > 0u) {
        s_peaks_n = sample_src_peaks(0u, s_peaks, SAMPLE_WAVE_BUCKETS);
    }

    uint32_t sig = sample_sig(st);
    if (sig != s_sig) {
        s_sig = sig;
        invalidate();
    }
}

/* -------------------------------------------------------------------- TAP --- */
bool page_sample_tap(int16_t x, int16_t y, sloop_tap_result_t *out)
{
    const sample_layout_ctx_t ctx = layout_ctx();
    sample_layout_hit_t h = page_sample_layout_hit(x, y, &ctx);
    if (h.ctl == 0xFFu) {
        if (s_pick_open) {
            s_pick_open = false;
            tap_set(out, SLOOP_SAMPLE_CTL_PICK_CLOSE, 0, 0, 0, 0);
            invalidate();
            return true;
        }
        if (s_menu_open) {
            s_menu_open = false;
            tap_set(out, SLOOP_SAMPLE_CTL_SLOT_MENU, 0, 0, 0, 0);
            invalidate();
            return true;
        }
        return false;
    }
    if (h.ctl == SLOOP_SAMPLE_CTL_SLOT_MENU && ctx.menu_open) {
        /* 菜单行：0..3 选槽（旧 SAMPLE_SLOT）、4..7 擦除（旧 SAMPLE_ACTION） */
        if (h.d == 0) {
            slot_select(h.row, true);
            s_menu_open = false;
            if (out != NULL) {
                *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SAMPLE_SLOT, .a = APP_PAGE_SAMPLE,
                                            .b = h.row, .v = 1};
            }
        } else {
            uint8_t slot = (uint8_t)(h.row - 4u);
            slot_erase(slot);
            s_menu_open = false;
            if (out != NULL) {
                *out = (sloop_tap_result_t){.kind = SLOOP_TAP_SAMPLE_ACTION, .a = APP_PAGE_SAMPLE,
                                            .b = slot, .v = 2};
            }
        }
        invalidate();
        return true;
    }
    int16_t result = 0;
    uint8_t err = 0;
    const bool wave_near = h.ctl == SLOOP_SAMPLE_CTL_WAVE && wave_marker_at(h.value) != 0xFFu;
    (void)sample_act(h.ctl, h.row, h.value, h.d, &result, &err);
    if (h.ctl == SLOOP_SAMPLE_CTL_WAVE) {
        tap_set(out, h.ctl, h.row, result, wave_near ? 0 : 1, err);
    } else {
        tap_set(out, h.ctl, h.row, result, h.d, err);
    }
    invalidate();
    return true;
}

/* ------------------------------------------------------- 物理指针手势 --- */
static void sample_point(lv_obj_t *obj, int32_t *x, int32_t *y)
{
    lv_indev_t *indev = lv_indev_active();
    lv_area_t a;
    lv_point_t p;
    *x = *y = -1;
    if (indev == NULL) return;
    lv_indev_get_point(indev, &p);
    lv_obj_get_coords(obj, &a);
    *x = p.x - a.x1;
    *y = p.y - a.y1;
}

static void sample_event_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DRAW_MAIN) {
        sample_draw(e);
        return;
    }
    if (code == LV_EVENT_PRESSED) {
        int32_t x, y;
        sample_point(obj, &x, &y);
        s_press_x = (int16_t)x;
        s_eng_acc = 0;
        const sample_layout_ctx_t ctx = layout_ctx();
        sample_layout_hit_t h = page_sample_layout_hit((int16_t)x, (int16_t)y, &ctx);
        s_press_ctl = h.ctl;
        s_press_row = h.row;
        s_drag_mark = 0xFFu;
        if (h.ctl == SLOOP_SAMPLE_CTL_WAVE) {
            const int16_t off = (int16_t)(x - SAMPLE_WAVE_X);
            uint8_t m = wave_marker_at(off);
            s_press_existing = m != 0xFFu;
            if (m != 0xFFu) {
                s_drag_mark = m;
                uint8_t ci = chop_index_of_mark(m);
                if (ci != 0xFFu) s_sel = ci;
            } else {
                /* 空白处按下 = 加标记（上游：点波形加标记）；随后仍可拖动。 */
                const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
                if (total > 0u && s_marks_n < SLOOP_SAMPLE_MAX_MARKS) {
                    int64_t pos = (int64_t)off * total / SAMPLE_WAVE_W;
                    if (pos < 0) pos = 0;
                    if (pos >= (int64_t)total) pos = total - 1;
                    m = mark_insert((uint32_t)pos);
                    if (m != 0xFFu) {
                        s_drag_mark = m;
                        char b[32];
                        snprintf(b, sizeof b, "MARK %u", (unsigned)s_marks[m]);
                        status_store(b, 1);
                    }
                }
            }
        } else if (h.ctl != 0xFFu) {
            (void)page_sample_tap((int16_t)x, (int16_t)y, NULL);
        }
        invalidate();
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        int32_t x, y;
        sample_point(obj, &x, &y);
        if (s_drag_mark != 0xFFu && s_drag_mark < s_marks_n) {
            const uint32_t total = s_src_n > 0u ? s_src[0].frames : 0u;
            if (total > 0u) {
                int64_t pos = (int64_t)(x - SAMPLE_WAVE_X) * total / SAMPLE_WAVE_W;
                if (pos < 0) pos = 0;
                if (pos >= (int64_t)total) pos = total - 1;
                mark_action(1u, s_drag_mark, (int32_t)(pos - (int64_t)s_marks[s_drag_mark]));
                invalidate();
            }
        } else if (s_press_ctl == SLOOP_SAMPLE_CTL_ENGINE) {
            s_eng_acc += (int32_t)x - s_press_x;
            s_press_x = (int16_t)x;
            while (s_eng_acc >= 8 || s_eng_acc <= -8) {
                const int8_t d = s_eng_acc > 0 ? 1 : -1;
                int16_t v = sloop_ui_param_value(sloop_ui_selected_track(),
                                                 (uint8_t)(SAMPLE_ENGINE_BASE + s_press_row));
                engine_write(s_press_row, (int16_t)(v + d));
                s_eng_acc -= d * 8;
            }
        }
        return;
    }
    if (code == LV_EVENT_LONG_PRESSED) {
        if (s_press_existing && s_drag_mark != 0xFFu && s_drag_mark < s_marks_n) {
            mark_delete(s_drag_mark);
            s_drag_mark = 0xFFu;
            status_store("MARK DEL", 1);
            invalidate();
        }
        return;
    }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST || code == LV_EVENT_INDEV_RESET) {
        s_drag_mark = 0xFFu;
        s_press_ctl = 0xFFu;
        s_press_existing = false;
        return;
    }
}

/* ----------------------------------------------------------- 键盘 / 控制台 --- */
bool sloop_ui_sample_page_active(void)
{
    return s_obj != NULL && sloop_ui_current_page() == APP_PAGE_SAMPLE;
}

void sloop_ui_sample_slot_move(int8_t delta)
{
    int32_t slot = (int32_t)s_slot + delta;
    if (slot < 0) slot = SLOOP_STORE_SAMPLES - 1;
    if (slot >= (int32_t)SLOOP_STORE_SAMPLES) slot = 0;
    slot_select((uint8_t)slot, true);
    invalidate();
}

void sloop_ui_sample_row_move(int8_t delta)
{
    if (s_mode == SLOOP_UI_SAMPLE_MODE_FILES) {
        if (s_src_n == 0u) return;
        int32_t row = (int32_t)s_focus_row + delta;
        if (row < 0) row = s_src_n - 1;
        if (row >= s_src_n) row = 0;
        s_focus_row = (uint8_t)row;
    } else {
        uint32_t st[SLOOP_SAMPLE_MAX_MARKS], en[SLOOP_SAMPLE_MAX_MARKS];
        uint8_t mi[SLOOP_SAMPLE_MAX_MARKS];
        uint8_t n = chop_segments(st, en, mi);
        if (n == 0u) return;
        int32_t sel = (int32_t)s_sel + delta;
        if (sel < 0) sel = n - 1;
        if (sel >= n) sel = 0;
        s_sel = (uint8_t)sel;
    }
    invalidate();
}

void sloop_ui_sample_enter(void)
{
    if (s_mode == SLOOP_UI_SAMPLE_MODE_FILES) {
        if (s_focus_row < s_src_n) {
            int16_t result;
            uint8_t err;
            (void)sample_act(SLOOP_SAMPLE_CTL_FILE_PLAY, s_focus_row, 0, 0, &result, &err);
        }
    } else {
        int16_t result;
        uint8_t err;
        (void)sample_act(SLOOP_SAMPLE_CTL_PAD, 0xFEu, 0, 0, &result, &err);
    }
    invalidate();
}

uint8_t sloop_ui_sample_slot_get(void)
{
    return s_slot;
}

const char *sloop_ui_sample_name(void)
{
    return s_name;
}

void sloop_ui_sample_slot_set(uint8_t slot)
{
    slot_select(slot, true);
    invalidate();
}

uint8_t sloop_ui_sample_mode_get(void)
{
    return s_mode;
}

void sloop_ui_sample_mode_set(uint8_t mode)
{
    const uint8_t next = mode != 0u ? SLOOP_UI_SAMPLE_MODE_CHOP : SLOOP_UI_SAMPLE_MODE_FILES;
    if (next != s_mode && s_rec_on) (void)rec_finish();
    s_mode = next;
    s_src_rev = 0;
    s_peaks_n = 0;
    invalidate();
}

uint8_t sloop_ui_sample_sens_get(void)
{
    return s_sens;
}

uint32_t sloop_ui_sample_open_count(void)
{
    picker_build();
    return s_pick_n;
}

bool sloop_ui_sample_open_pick(uint32_t index)
{
    bool ok = picker_open(index);
    invalidate();
    return ok;
}
