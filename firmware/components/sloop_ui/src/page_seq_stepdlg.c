/* Sequencer 页的步编辑对话框：几何、命中、动作、绘制与锁回复监视。 */
#include "page_seq_stepdlg.h"

#include <esp_attr.h>
#include <stdio.h>
#include <string.h>

#include "page_seq.h"
#include "page_seq_tools.h"
#include "param_ids.h"
#include "theme.h"
#include "view.h"

/* 力度码的名字（view.h：0 NORM / 1 GHOST / 2 SOFT / 3 HARD）——鼓步对话框的 LVL 芯片与提示按**码**取；
 * page_seq.c 的 k_lvl_name 是长按拖动的档序表（k_lvl_order 的下标），两者下标含义不同。 */
static const char *const k_lvl_code[4] = {"NORM", "GHOST", "SOFT", "HARD"};

/* ---- 步编辑对话框（5D-1b Task 8）：几何与命中 ----------------------------------------------------------------
 * 一张自绘卡片盖在网格视口上（宽 = 页宽 × 96%、高 480，视口 540 上下各留 30；裁在滚动容器里），底下的整页
 * （控制条 + 视口）半透明压暗；没有 LVGL 对象。
 * 合成轨（Sloop Go StepEditor）：标题行 `STEP n` + ◀ ▶ ×；A 行 LENGTH − N + | REST TIE ACCENT SLIDE；
 * B 行 NUDGE − v + | FILL ALWAYS / FILL / NO FILL；两排屏上钢琴 C3..B3 / C4..B4（24 键，间隔 4）；
 * LOCKS 标签行（右侧 `+ LOCK`）+ 最多 8 行「参数名 = 值 ×」。鼓轨（DrumStepEditor）：16 行 lane ×
 * ON | LVL NORM GHOST SOFT HARD | RAT x1..x4。锁选择器 = 合成卡片之上的第二张卡片（3 列 × 14 行）。
 * 以下都是**卡片内**坐标；seq_hit 换算。*/
#define SEQ_SD_W 1228
#define SEQ_SD_H 480
_Static_assert(SEQ_SD_H + 24 <= SEQ_VIEW_H, "步对话框卡片须落在网格视口内（上下各留 12）");
#define SEQ_SD_X ((SEQ_W - SEQ_SD_W) / 2)
#define SEQ_SD_Y (SEQ_VIEW_Y + (SEQ_VIEW_H - SEQ_SD_H) / 2)
#define SEQ_SD_BTN_W 40
#define SEQ_SD_BTN_H 32
#define SEQ_SD_CHIP_H 32
#define SEQ_SD_ROW_A_Y 44
#define SEQ_SD_ROW_B_Y 84
#define SEQ_SD_KEY_Y0 126
#define SEQ_SD_KEY_PITCH 100 /* 键距 = 键宽 96 + 间隔 4 */
#define SEQ_SD_KEY_H 48
#define SEQ_SD_KEY_ROW_PITCH 52
#define SEQ_SD_KEY_BASE 48   /* C3 */
#define SEQ_SD_LOCK_LABEL_Y 236
#define SEQ_SD_LOCK_Y 268
#define SEQ_SD_LOCK_ROW_H 24
#define SEQ_SD_LOCK_ROWS 8
#define SEQ_SD_DRUM_Y0 40
#define SEQ_SD_DRUM_ROW_H 26
#define SEQ_SD_DRUM_ROW_HGT 24
#define SEQ_SD_PICK_W 1000
#define SEQ_SD_PICK_ROWS 14
#define SEQ_SD_PICK_COLS 3
#define SEQ_SD_PICK_H (52 + SEQ_SD_PICK_ROWS * SEQ_SD_DRUM_ROW_H + 12) /* 428 */
#define SEQ_SD_PICK_X (SEQ_SD_X + (SEQ_SD_W - SEQ_SD_PICK_W) / 2)
#define SEQ_SD_PICK_Y (SEQ_SD_Y + (SEQ_SD_H - SEQ_SD_PICK_H) / 2)
#define SEQ_SD_PICK_COL_PITCH 328
#define SEQ_SD_PICK_COL_W 316
/* 锁选择器列表的容量 = 卡片的 3 列 × 14 行。上限的来源：可锁参数（上游 p_lockable）共 42 个 id——TP 0..16（17）、
 * SGATE（1）、DIST..REV（4）、GLIDE / PAN（2）、DETUNE（1）、SLCR..SLDEPTH（4）、TFLT（1）、IA..IMIX（4）、
 * E0..E7（8）——即便每一轨每个 id 都有描述符也正好放满，sd_pick_build 的循环不会截断（循环本身仍以容量为界兜底）；
 * 下面的静态断言把这笔账钉住。 */
#define SEQ_SD_PICK_NMAX (SEQ_SD_PICK_ROWS * SEQ_SD_PICK_COLS)
#define SEQ_SD_LOCKABLE_IDS (17u + 1u + 4u + 2u + 1u + 4u + 1u + 4u + 8u)
_Static_assert(SEQ_SD_LOCKABLE_IDS == SEQ_SD_PICK_NMAX, "锁选择器的格数须 ≥ 可锁参数 id 的个数（否则列表尾部被静默丢弃）");

/* 控件矩形（卡片内 x, y, w, h；绘制与命中共用）：LEN_DN / LEN_UP、NUDGE_DN / NUDGE_UP、REST / TIE / ACCENT / SLIDE、
 * FILL ×3、CLOSE / PREV / NEXT、LOCK_ADD、× （row = 第几行锁）；KEY 的 row = 八度 ×12 + 半音；
 * 鼓步对话框的 ON（row = lane）、LVL / RAT（row = lane×4 + 档）*/
static void sd_rect(uint8_t ctl, int32_t row, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
    *w = SEQ_SD_BTN_W; /* 缺省 = 方按钮（CLOSE / PREV / NEXT 只给 x）*/
    *h = SEQ_SD_CHIP_H;
    switch (ctl) {
    case SLOOP_SEQ_SD_LEN_DN: *x = 120; *y = SEQ_SD_ROW_A_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_LEN_UP: *x = 224; *y = SEQ_SD_ROW_A_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_REST: *x = 290; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_TIE: *x = 386; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_ACCENT: *x = 482; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_SLIDE: *x = 578; *y = SEQ_SD_ROW_A_Y; *w = 88; break;
    case SLOOP_SEQ_SD_NUDGE_DN: *x = 120; *y = SEQ_SD_ROW_B_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_NUDGE_UP: *x = 240; *y = SEQ_SD_ROW_B_Y; *w = SEQ_SD_BTN_W; break;
    case SLOOP_SEQ_SD_FILL_0: *x = 330; *y = SEQ_SD_ROW_B_Y; *w = 110; break;
    case SLOOP_SEQ_SD_FILL_1: *x = 448; *y = SEQ_SD_ROW_B_Y; *w = 90; break;
    case SLOOP_SEQ_SD_FILL_2: *x = 546; *y = SEQ_SD_ROW_B_Y; *w = 130; break;
    case SLOOP_SEQ_SD_CLOSE: *x = SEQ_SD_W - 56; *y = 4; break;
    case SLOOP_SEQ_SD_NEXT: *x = SEQ_SD_W - 104; *y = 4; break;
    case SLOOP_SEQ_SD_PREV: *x = SEQ_SD_W - 152; *y = 4; break;
    case SLOOP_SEQ_SD_LOCK_ADD: *x = SEQ_SD_W - 152; *y = SEQ_SD_LOCK_LABEL_Y; *w = 136; *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_LOCK_DEL: *x = SEQ_SD_W - 56; *y = SEQ_SD_LOCK_Y + row * SEQ_SD_LOCK_ROW_H; *w = SEQ_SD_BTN_W;
        *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_KEY: *x = 16 + (row % 12) * SEQ_SD_KEY_PITCH; *y = SEQ_SD_KEY_Y0 + (row / 12) * SEQ_SD_KEY_ROW_PITCH;
        *w = 96; *h = SEQ_SD_KEY_H; break;
    case SLOOP_SEQ_SD_DRUM_ON: *x = 180; *y = SEQ_SD_DRUM_Y0 + row * SEQ_SD_DRUM_ROW_H; *w = 64; *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_DRUM_LVL: *x = 312 + (row % 4) * 96; *y = SEQ_SD_DRUM_Y0 + (row / 4) * SEQ_SD_DRUM_ROW_H; *w = 88;
        *h = SEQ_SD_DRUM_ROW_HGT; break;
    case SLOOP_SEQ_SD_DRUM_RAT: *x = 752 + (row % 4) * 64; *y = SEQ_SD_DRUM_Y0 + (row / 4) * SEQ_SD_DRUM_ROW_H; *w = 56;
        *h = SEQ_SD_DRUM_ROW_HGT; break;
    default: *x = *y = *w = *h = 0; break;
    }
}

static EXT_RAM_BSS_ATTR uint8_t s_dlg_step; /* 步对话框的步（0..LEN−1；输入任务写、LVGL 读，字节写）*/
static EXT_RAM_BSS_ATTR bool s_dlg_mode;    /* 打开时的执行端（companion）：换了 ⇒ 关闭 */
/* 锁选择器列表（打开时算一次；PSRAM）：可锁参数（上游 p_lockable）且有描述符的 id 与当时的值 */
typedef struct { uint8_t id; int16_t value; } sd_pick_t;
static EXT_RAM_BSS_ATTR struct { uint8_t n; sd_pick_t item[SEQ_SD_PICK_NMAX]; } s_pick;
/* 本拍的对话框读数（update 在 LVGL 上下文写；与上一拍逐字节比较决定是否重画）*/
typedef struct {
    int8_t micro;
    uint8_t fill, time, flags, n, note_len; /* 该步的 time / flags / n、起点在该步的最短音长（0 = 无）*/
    uint8_t nlocks;
    struct { uint8_t param; int16_t value; } lk[SLOOP_UI_NLOCK]; /* 该步的锁（按参数 id 升序）*/
} seq_sd_t;
static EXT_RAM_BSS_ATTR seq_sd_t s_sd, s_sd_shown;
/* 联动下锁写的设备侧结果异步到达（rc 3 ⇒ 下一拍 seq_status = FULL）：发出后这么多拍内盯 seq_status 与锁表 */
static EXT_RAM_BSS_ATTR uint8_t s_lock_wait;
static EXT_RAM_BSS_ATTR uint8_t s_lock_param;

static EXT_RAM_BSS_ATTR uint8_t s_dlg_track;

static bool sd_len_room(uint8_t step, uint8_t len);

/* ------------------------------------------------------------ 步编辑对话框（5D-1b Task 8） ---
 * 命中（页面区坐标 ⇒ 卡片内控件）；动作 = 唯一入口（触摸 CLICKED 与 console TAP 共用，LVGL 上下文）。合成轨的
 * 音 / 时值 / REST·TIE·重音·滑音走卷帘的整步写（page_seq_roll_step_*，一条 CMD_STEP_WRITE）；NUDGE / FILL / 锁是
 * 状态层命令（CMD_SET_MICRO / CMD_SET_FILL / CMD_LOCK_SET·DEL）；鼓步 = seq_lane_edit（读-改-写一条
 * CMD_DRUM_STEP_WRITE）。COMPANION 下都由执行端下发；每一下即时提交。结果进提示邮箱、回显字段进 out。 */
seq_hit_t page_seq_stepdlg_hit(int32_t x, int32_t y)
{
    seq_hit_t h = {.kind = SEQ_HIT_NONE, .step = s_dlg_step, .lane = 0, .btn = 0, .pitch = 0, .edge = -1};
    const bool synth = page_seq_dialog_get() != SEQ_DLG_STEP_DRUM;
    int32_t rx, ry, rw, rh;
    bool hit = false;

#define SD_IN(ctl, row) (sd_rect((ctl), (row), &rx, &ry, &rw, &rh), x >= rx && x < rx + rw && y >= ry && y < ry + rh)
    x -= SEQ_SD_X;
    y -= SEQ_SD_Y;
    if (x < 0 || y < 0 || x >= SEQ_SD_W || y >= SEQ_SD_H) return h;
    if (page_seq_dialog_get() == SEQ_DLG_LOCK_PICK) { /* 第二张卡片盖在步对话框上：只有列表响应 */
        x += SEQ_SD_X - SEQ_SD_PICK_X;
        y += SEQ_SD_Y - SEQ_SD_PICK_Y;
        for (uint32_t i = 0; i < s_pick.n && !hit; i++) {
            const int32_t px = 16 + (int32_t)(i / SEQ_SD_PICK_ROWS) * SEQ_SD_PICK_COL_PITCH;
            const int32_t py = 52 + (int32_t)(i % SEQ_SD_PICK_ROWS) * SEQ_SD_DRUM_ROW_H;
            if (x >= px && x < px + SEQ_SD_PICK_COL_W && y >= py && y < py + SEQ_SD_DRUM_ROW_HGT) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_PICK_ITEM;
                h.lane = (uint8_t)i;
                hit = true;
            }
        }
        return h;
    }
    for (uint8_t c = SLOOP_SEQ_SD_CLOSE; c <= SLOOP_SEQ_SD_NEXT && !hit; c++) {
        if (SD_IN(c, 0)) {
            h.kind = SEQ_HIT_STEPDLG;
            h.btn = c;
            hit = true;
        }
    }
    if (synth) {
        static const uint8_t k_fixed[] = {SLOOP_SEQ_SD_LEN_DN, SLOOP_SEQ_SD_LEN_UP, SLOOP_SEQ_SD_REST, SLOOP_SEQ_SD_TIE,
                                          SLOOP_SEQ_SD_ACCENT, SLOOP_SEQ_SD_SLIDE, SLOOP_SEQ_SD_NUDGE_DN, SLOOP_SEQ_SD_NUDGE_UP,
                                          SLOOP_SEQ_SD_FILL_0, SLOOP_SEQ_SD_FILL_1, SLOOP_SEQ_SD_FILL_2, SLOOP_SEQ_SD_LOCK_ADD};
        for (size_t i = 0; i < sizeof k_fixed && !hit; i++) {
            if (SD_IN(k_fixed[i], 0)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = k_fixed[i];
                hit = true;
            }
        }
        for (int32_t k = 0; k < 24 && !hit; k++) { /* 屏上钢琴 C3..B4 */
            if (SD_IN(SLOOP_SEQ_SD_KEY, k)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_KEY;
                h.pitch = (uint8_t)(SEQ_SD_KEY_BASE + k);
                hit = true;
            }
        }
        const uint8_t rows = s_sd_shown.nlocks < SEQ_SD_LOCK_ROWS ? s_sd_shown.nlocks : SEQ_SD_LOCK_ROWS;
        for (int32_t i = 0; i < rows && !hit; i++) {
            if (SD_IN(SLOOP_SEQ_SD_LOCK_DEL, i)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_LOCK_DEL;
                h.lane = (uint8_t)i;
                hit = true;
            }
        }
    } else {
        for (int32_t lane = 0; lane < (int32_t)SEQ_ROWS && !hit; lane++) {
            if (SD_IN(SLOOP_SEQ_SD_DRUM_ON, lane)) {
                h.kind = SEQ_HIT_STEPDLG;
                h.btn = SLOOP_SEQ_SD_DRUM_ON;
                h.lane = (uint8_t)lane;
                hit = true;
                break;
            }
            for (int32_t k = 0; k < 4 && !hit; k++) {
                if (SD_IN(SLOOP_SEQ_SD_DRUM_LVL, lane * 4 + k)) {
                    h.btn = SLOOP_SEQ_SD_DRUM_LVL;
                    hit = true;
                } else if (SD_IN(SLOOP_SEQ_SD_DRUM_RAT, lane * 4 + k)) {
                    h.btn = SLOOP_SEQ_SD_DRUM_RAT;
                    hit = true;
                }
                if (hit) {
                    h.kind = SEQ_HIT_STEPDLG;
                    h.lane = (uint8_t)lane;
                    h.edge = (int8_t)k;
                }
            }
        }
    }
#undef SD_IN
    return h;
}

/* 可锁参数 = 上游 seq.c 的 p_lockable（乐音参数：TP 0..16、SGATE、DIST..REV、GLIDE、PAN、DETUNE、SLCR..SLDEPTH、
 * TFLT、INSERT 的 IA..IMIX、引擎的 E0..E7）；音序 / 琶音 / 键 / 声部模式的不锁。与 vendored 2.8.5 同表。 */
static bool sd_lockable(uint8_t id)
{
    return id <= L_P_LD_AMP || id == L_P_SGATE || (id >= L_P_DIST && id <= L_P_REV) || id == L_P_GLIDE ||
           id == L_P_PAN || id == L_P_DETUNE || (id >= L_P_SLCR && id <= L_P_SLDEPTH) || id == L_P_TFLT ||
           (id >= L_P_IA && id <= L_P_IMIX) || (id >= L_P_E0 && id <= L_P_E0 + 7);
}

/* 参数短名（描述符的 label；没有描述符 = `P<id>`）*/
static void sd_param_label(uint8_t track, uint8_t id, char *buf, size_t n)
{
    sloop_desc_t d;
    if (id < L_P_E0 + 8u && sloop_ui_desc_track(track, id, &d) && d.label != NULL) snprintf(buf, n, "%s", d.label);
    else snprintf(buf, n, "P%u", (unsigned)id);
}

/* 音序命令的失败提示（鼓格写的 hint_result 同一套 + 锁表的 NOT LOCKABLE / FULL）*/
static void sd_hint_status(uint8_t err, const char *what)
{
    switch (err) {
    case SEQ_ERR_REJECTED: page_seq_hint_reject(what); break;
    case SEQ_ERR_UNAVAILABLE: page_seq_hint("STEP NOT AVAILABLE", 1); break;
    case SLOOP_SEQ_ERR_MAX4: page_seq_hint("MAX 4 NOTES PER STEP", 1); break;
    case SEQ_STATUS_FROZEN: page_seq_hint("FROZEN", 0); break;
    case SEQ_STATUS_BLOCKED: page_seq_hint("STOP FIRST", 1); break;
    case SEQ_STATUS_NOT_FOUND: page_seq_hint("NO STEP", 1); break;
    default: page_seq_hint("SEQ ERROR", 1); break;
    }
}

static void sd_hint_lock_status(uint8_t err, const char *what)
{
    if (err == SEQ_STATUS_INVALID) page_seq_hint("NOT LOCKABLE", 1);
    else if (err == SEQ_STATUS_FULL) page_seq_hint("LOCK TABLE FULL", 1);
    else if (err == SEQ_STATUS_NOT_FOUND) page_seq_hint("NO LOCK", 1);
    else sd_hint_status(err, what);
}

/* 上一步 / 下一步（0..LEN−1 环绕；页内光标跟着走）。任何上下文可调（字节写 + 提示邮箱）*/
void page_seq_stepdlg_move(int8_t delta)
{
    const uint8_t len = sloop_ui_seq_len(s_dlg_track);
    char text[SEQ_TEXT_LEN];

    if (len == 0u || delta == 0) return;
    s_dlg_step = (uint8_t)((s_dlg_step + len + delta) % len);
    page_seq_cursor_set(s_dlg_step);
    snprintf(text, sizeof(text), "STEP %u", (unsigned)s_dlg_step + 1u);
    page_seq_hint(text, 0);
}

/* 该步是不是起音步（NOTE 且 n>0：重音 / 滑音 / LENGTH 只对它有意义）——读本拍的读数 */
static bool sd_is_note(void) { return s_sd_shown.time == 0u && s_sd_shown.n != 0u; }

/* 锁选择器列表：可锁且有描述符的参数（按 id 升序）与当时的值 */
static void sd_pick_build(uint8_t track)
{
    s_pick.n = 0;
    for (uint8_t id = 0; id <= L_P_E0 + 7u && s_pick.n < SEQ_SD_PICK_NMAX; id++) { /* 以容量为界兜底；静态断言保证不会真截断 */
        if (!sd_lockable(id)) continue;
        s_pick.item[s_pick.n].id = id;
        s_pick.item[s_pick.n].value = sloop_ui_param_value(track, id);
        if (sloop_ui_desc_track(track, id, NULL)) s_pick.n++;
    }
}

/* NUDGE / FILL：状态层命令 → 回读 seq_status；成功 = 值的提示。返回 err，*now = 写后的值（失败 = 写前）*/
static uint8_t sd_extra(edit_cmd_t cmd, const char *ok_fmt, int32_t want, int16_t *now)
{
    if (!state_apply(&cmd)) {
        page_seq_hint_reject(cmd.type == CMD_SET_MICRO ? "NUDGE" : "FILL");
        return SEQ_ERR_REJECTED;
    }
    const uint8_t status = state_read_seq_status();
    if (status != SEQ_STATUS_OK) {
        sd_hint_status(status, cmd.type == CMD_SET_MICRO ? "NUDGE" : "FILL");
        return status;
    }
    char text[SEQ_TEXT_LEN];
    if (cmd.type == CMD_SET_MICRO) snprintf(text, sizeof(text), ok_fmt, (int)want);
    else snprintf(text, sizeof(text), "%s", ok_fmt);
    page_seq_hint(text, 0);
    *now = want;
    return 0;
}

/* 步对话框动作的唯一实现（LVGL 上下文）。out：kind = SLOOP_TAP_SEQ_STEPDLG，a = 控件，b = 对话框步（移动后 = 新步），
 * v / d / sel 按控件；**sel = 0xFF = 点在禁用态控件上（什么都没发）**。返回 err（写进 out->err）。 */
uint8_t page_seq_stepdlg_action(const seq_hit_t *h, sloop_tap_result_t *out)
{
    const uint8_t step = s_dlg_step, track = s_dlg_track;
    sloop_tap_result_t r = {.kind = SLOOP_TAP_SEQ_STEPDLG, .a = h->btn, .b = step, .v = 0, .d = -1, .sel = 0, .err = 0};
    char text[SEQ_TEXT_LEN], label[16];
    edit_cmd_t cmd = {0};

    if (track != sloop_ui_selected_track()) {
        r.err = SEQ_ERR_UNAVAILABLE; /* 起手后换轨：旧对话框的任何控件都不得写新轨 */
        if (out != NULL) *out = r;
        return r.err;
    }

    switch (h->btn) {
    case SLOOP_SEQ_SD_CLOSE: page_seq_dialog_set(SEQ_DLG_CLOSED); break;
    case SLOOP_SEQ_SD_PREV:
    case SLOOP_SEQ_SD_NEXT:
        page_seq_stepdlg_move(h->btn == SLOOP_SEQ_SD_NEXT ? 1 : -1);
        r.b = s_dlg_step;
        break;
    case SLOOP_SEQ_SD_LEN_DN:
    case SLOOP_SEQ_SD_LEN_UP: {
        const int8_t cur = (int8_t)s_sd_shown.note_len; /* 0 = 该步不是起音步 */
        const int8_t dl = h->btn == SLOOP_SEQ_SD_LEN_UP ? 1 : -1;
        r.v = cur;
        if (cur <= 0 || (dl < 0 ? cur <= 1 : !sd_len_room(step, (uint8_t)cur))) { /* + 的前提见 sd_len_room */
            r.sel = 0xFF;
            break;
        }
        uint8_t len_now = 0;
        r.err = page_seq_roll_step_length(step, dl, false, &len_now);
        if (r.err == 0u) {
            r.v = len_now;
            snprintf(text, sizeof(text), "LEN %u", (unsigned)len_now);
            page_seq_hint(text, 0);
        } else {
            sd_hint_status(r.err, "LENGTH");
        }
        break;
    }
    case SLOOP_SEQ_SD_REST:
    case SLOOP_SEQ_SD_TIE:
        r.err = h->btn == SLOOP_SEQ_SD_REST ? page_seq_roll_step_rest(step, false) : page_seq_roll_step_tie(step, false);
        r.v = h->btn == SLOOP_SEQ_SD_REST ? 2 : 1;
        if (r.err == 0u) page_seq_hint(h->btn == SLOOP_SEQ_SD_REST ? "REST" : "TIE", 0);
        else sd_hint_status(r.err, h->btn == SLOOP_SEQ_SD_REST ? "REST" : "TIE");
        break;
    case SLOOP_SEQ_SD_ACCENT:
    case SLOOP_SEQ_SD_SLIDE: {
        const uint8_t bit = h->btn == SLOOP_SEQ_SD_ACCENT ? 1u : 2u;
        r.v = s_sd_shown.flags;
        if (!sd_is_note()) { /* 非起音步：禁用态 */
            r.sel = 0xFF;
            break;
        }
        uint8_t flags = 0;
        r.err = page_seq_roll_step_flags(step, bit, false, &flags);
        if (r.err == 0u) {
            r.v = flags;
            snprintf(text, sizeof(text), "%s %s", h->btn == SLOOP_SEQ_SD_ACCENT ? "ACCENT" : "SLIDE",
                     (flags & bit) != 0u ? "ON" : "OFF");
            page_seq_hint(text, 0);
        } else {
            sd_hint_status(r.err, "FLAGS");
        }
        break;
    }
    case SLOOP_SEQ_SD_KEY: {
        bool added = true;
        r.d = (int8_t)h->pitch;
        r.err = page_seq_roll_step_toggle(step, h->pitch, false, &added);
        r.v = added ? 1 : 0;
        page_seq_roll_hint_note(r.err, step, h->pitch, added);
        break;
    }
    case SLOOP_SEQ_SD_NUDGE_DN:
    case SLOOP_SEQ_SD_NUDGE_UP: {
        const int32_t cur = s_sd_shown.micro, want = cur + (h->btn == SLOOP_SEQ_SD_NUDGE_UP ? 1 : -1);
        r.v = (int16_t)cur;
        if (want < -32 || want > 31) {
            r.sel = 0xFF;
            break;
        }
        cmd = (edit_cmd_t){.type = CMD_SET_MICRO, .a = track, .b = step, .v = (uint16_t)(int16_t)want};
        r.err = sd_extra(cmd, want > 0 ? "NUDGE +%d" : "NUDGE %d", want, &r.v);
        break;
    }
    case SLOOP_SEQ_SD_FILL_0:
    case SLOOP_SEQ_SD_FILL_1:
    case SLOOP_SEQ_SD_FILL_2: {
        static const char *const k_fill[3] = {"FILL NORMAL", "FILL ONLY", "FILL NO FILL"};
        const uint8_t want = (uint8_t)(h->btn - SLOOP_SEQ_SD_FILL_0), cur = s_sd_shown.fill;
        r.v = cur == 3u ? 0 : cur;
        if (want == r.v) {
            r.sel = 0xFF;
            break;
        }
        cmd = (edit_cmd_t){.type = CMD_SET_FILL, .a = track, .b = step, .v = want};
        r.err = sd_extra(cmd, k_fill[want], want, &r.v);
        break;
    }
    case SLOOP_SEQ_SD_LOCK_DEL: {
        if (h->lane >= s_sd_shown.nlocks) break;
        const uint8_t param = s_sd_shown.lk[h->lane].param;
        r.d = (int8_t)param;
        r.v = s_sd_shown.lk[h->lane].value;
        cmd = (edit_cmd_t){.type = CMD_LOCK_DEL, .a = track, .b = step, .n = param};
        if (!state_apply(&cmd)) {
            page_seq_hint_reject("UNLOCK");
            r.err = SEQ_ERR_REJECTED;
            break;
        }
        r.err = state_read_seq_status();
        if (r.err == SEQ_STATUS_OK) r.err = 0;
        if (r.err == 0u) page_seq_hint("UNLOCKED", 0);
        else sd_hint_lock_status(r.err, "UNLOCK");
        break;
    }
    case SLOOP_SEQ_SD_LOCK_ADD:
        sd_pick_build(track);
        r.v = s_pick.n;
        if (s_pick.n == 0u) page_seq_hint("NO LOCKABLE PARAM", 1);
        else page_seq_dialog_set(SEQ_DLG_LOCK_PICK);
        break;
    case SLOOP_SEQ_SD_PICK_ITEM: {
        if (h->lane >= s_pick.n) break;
        const uint8_t param = s_pick.item[h->lane].id;
        sloop_lock_t locks[SLOOP_UI_NLOCK];
        bool has = false;
        const uint8_t n = sloop_ui_locks(track, locks);
        for (uint8_t i = 0; i < n; i++) has = has || (locks[i].step == step && locks[i].param == param);
        page_seq_dialog_set(SEQ_DLG_STEP_SYNTH); /* 选了就回步对话框（锁表满：关选择器 + 提示）*/
        r.d = (int8_t)param;
        /* 预检：这一键没有锁而锁表（上游 NLOCK）已满 ⇒ 设备必回 rc 3，不发（LOCAL 由引擎判）*/
        if (!has && n >= SLOOP_UI_NLOCK) {
            page_seq_hint("LOCK TABLE FULL", 1);
            r.err = SEQ_STATUS_FULL;
            break;
        }
        /* 锁值 = 该轨当前参数（上游 LOCK 旋钮从现值起）：COMPANION = 设备 TRACK_DUMP 的线上值 */
        r.v = sloop_ui_param_value(track, param);
        cmd = (edit_cmd_t){.type = CMD_LOCK_SET, .a = track, .b = step, .n = param, .v = (uint16_t)r.v};
        if (!state_apply(&cmd)) {
            page_seq_hint_reject("LOCK");
            r.err = SEQ_ERR_REJECTED;
            break;
        }
        r.err = state_read_seq_status();
        if (r.err == SEQ_STATUS_OK) r.err = 0;
        if (r.err == 0u) {
            sd_param_label(track, param, label, sizeof label);
            snprintf(text, sizeof(text), "LOCKED %s", label);
            page_seq_hint(text, 0);
            if (sloop_ui_companion()) { /* 设备侧结果稍后才到（rc 3 ⇒ seq_status = FULL，update 盯）*/
                s_lock_wait = 80;
                s_lock_param = param;
            }
        } else {
            sd_hint_lock_status(r.err, "LOCK");
        }
        break;
    }
    case SLOOP_SEQ_SD_DRUM_ON: {
        uint8_t bit = 0;
        uint16_t mask = 0;
        r.d = (int8_t)h->lane;
        r.err = seq_lane_edit(step, h->lane, 2, -1, -1, &bit, &mask);
        r.v = (int16_t)mask;
        r.sel = bit;
        page_seq_hint_result(r.err, step, h->lane);
        break;
    }
    case SLOOP_SEQ_SD_DRUM_LVL:
    case SLOOP_SEQ_SD_DRUM_RAT: {
        const bool lvl = h->btn == SLOOP_SEQ_SD_DRUM_LVL;
        const uint8_t lane = h->lane, k = (uint8_t)h->edge;
        r.d = (int8_t)lane;
        r.v = lvl ? seq_get2(page_seq_steps()[step].drum.lvl, lane) : seq_get2(page_seq_steps()[step].drum.rat, lane);
        if (((page_seq_steps()[step].drum.on >> lane) & 1u) == 0u) { /* 没开的 lane：LVL / RAT 是禁用态——不写、只回显 */
            r.sel = 0xFF;
            break;
        }
        r.err = seq_lane_edit(step, lane, -1, lvl ? (int8_t)k : -1, lvl ? -1 : (int8_t)k, NULL, NULL);
        if (r.err == 0u) {
            r.v = k;
            if (lvl) page_seq_hint_cell(step, lane, k_lvl_code[k]);
            else {
                snprintf(text, sizeof(text), "STEP %u %s RAT x%u", (unsigned)step + 1u, sloop_ui_seq_lane_name(lane),
                         (unsigned)k + 1u);
                page_seq_hint(text, 0);
            }
        } else {
            page_seq_hint_result(r.err, step, lane);
        }
        break;
    }
    default: break;
    }
    if (out != NULL) *out = r;
    return r.err;
}

/* ---- 步编辑对话框的绘制（5D-1b Task 8；读 s_sd_shown / s_dlg_step，几何与 sd_hit 同一组宏）------------------ */
static void sd_chip(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, const char *text, bool on, bool enabled)
{
    seq_draw_rect(layer, x, y, w, h, on ? UI_ACCENT : enabled ? UI_PANEL_HI : UI_BG, SEQ_BAR_RADIUS);
    seq_draw_text(layer, SEQ_FONT_BAR, x, y, w, h, on ? UI_BG : enabled ? UI_TEXT : UI_TEXT_DIM, LV_TEXT_ALIGN_CENTER, text);
}

/* 卡片：2px 强调色边框 + 面板底（与「未发送草稿」对话框同一外观）*/
static void sd_card(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h)
{
    for (int i = 0; i < 2; i++) {
        seq_draw_rect(layer, x - 2 + i, y - 2 + i, w + 4 - 2 * i, 2, UI_ACCENT, 0);
        seq_draw_rect(layer, x - 2 + i, y + h + i, w + 4 - 2 * i, 2, UI_ACCENT, 0);
        seq_draw_rect(layer, x - 2 + i, y - 2 + i, 2, h + 4 - 2 * i, UI_ACCENT, 0);
        seq_draw_rect(layer, x + w + i, y - 2 + i, 2, h + 4 - 2 * i, UI_ACCENT, 0);
    }
    seq_draw_rect(layer, x, y, w, h, UI_PANEL, 8);
}

/* LENGTH + 的前提（与动作同一判定）：音尾之后还有一步且那一步不是新起音 */
static bool sd_len_room(uint8_t step, uint8_t len)
{
    const uint8_t plen = sloop_ui_seq_len(s_dlg_track);
    return len != 0u && step < plen && step + len < plen &&
           !state_step_is_on(page_seq_steps()[step + len].synth.n, page_seq_steps()[step + len].synth.time);
}

static void sd_draw_title(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    char text[16];
    int32_t x, y, w, h;
    snprintf(text, sizeof(text), "STEP %u", (unsigned)s_dlg_step + 1u);
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + 4, 200, SEQ_SD_BTN_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, text);
    sd_rect(SLOOP_SEQ_SD_PREV, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "<", false, true);
    sd_rect(SLOOP_SEQ_SD_NEXT, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, ">", false, true);
    sd_rect(SLOOP_SEQ_SD_CLOSE, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "X", false, true);
}

static void sd_draw_synth(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    static const char *const k_name[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const bool k_black[12] = {false, true, false, true, false, false, true, false, true, false, true, false};
    static const char *const k_fill[3] = {"ALWAYS", "FILL", "NO FILL"};
    static const uint8_t k_fill_ctl[3] = {SLOOP_SEQ_SD_FILL_0, SLOOP_SEQ_SD_FILL_1, SLOOP_SEQ_SD_FILL_2};
    char text[32];
    const bool note = sd_is_note();
    const uint8_t len = s_sd_shown.note_len, step = s_dlg_step;
    int32_t x, y, w, h;

    /* A 行：LENGTH − N + | REST TIE ACCENT SLIDE */
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_ROW_A_Y, 96, SEQ_SD_CHIP_H, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
                  "LENGTH");
    snprintf(text, sizeof(text), "%u", (unsigned)len);
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 168, cy + SEQ_SD_ROW_A_Y, 48, SEQ_SD_CHIP_H, len != 0u ? UI_TEXT : UI_TEXT_DIM,
                  LV_TEXT_ALIGN_CENTER, len != 0u ? text : "-");
    sd_rect(SLOOP_SEQ_SD_LEN_DN, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "-", false, len > 1u);
    sd_rect(SLOOP_SEQ_SD_LEN_UP, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "+", false, sd_len_room(step, len));
    sd_rect(SLOOP_SEQ_SD_REST, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "REST", s_sd_shown.time == 2u || (s_sd_shown.time == 0u && s_sd_shown.n == 0u), true);
    sd_rect(SLOOP_SEQ_SD_TIE, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "TIE", s_sd_shown.time == 1u, true);
    sd_rect(SLOOP_SEQ_SD_ACCENT, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "ACCENT", (s_sd_shown.flags & 1u) != 0u, note);
    sd_rect(SLOOP_SEQ_SD_SLIDE, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "SLIDE", (s_sd_shown.flags & 2u) != 0u, note);

    /* B 行：NUDGE − v + | FILL ALWAYS / FILL / NO FILL */
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_ROW_B_Y, 96, SEQ_SD_CHIP_H, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
                  "NUDGE");
    snprintf(text, sizeof(text), "%+d", (int)s_sd_shown.micro);
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 168, cy + SEQ_SD_ROW_B_Y, 64, SEQ_SD_CHIP_H, UI_TEXT, LV_TEXT_ALIGN_CENTER, text);
    sd_rect(SLOOP_SEQ_SD_NUDGE_DN, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "-", false, s_sd_shown.micro > -32);
    sd_rect(SLOOP_SEQ_SD_NUDGE_UP, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "+", false, s_sd_shown.micro < 31);
    const uint8_t fill = s_sd_shown.fill == 3u ? 0u : s_sd_shown.fill; /* raw 3 = NORMAL，按 ALWAYS 显示 */
    for (int i = 0; i < 3; i++) {
        sd_rect(k_fill_ctl[i], 0, &x, &y, &w, &h);
        sd_chip(layer, cx + x, cy + y, w, h, k_fill[i], fill == (uint8_t)i, true);
    }

    /* 屏上钢琴 C3..B3 / C4..B4（Sloop Go 的 Piano：两排 × 12，点 = 该步 toggle）：在该步响着的音 = 轨色 */
    const uint32_t color = ui_track_color(s_dlg_track);
    for (int k = 0; k < 24; k++) {
        const uint8_t pitch = (uint8_t)(SEQ_SD_KEY_BASE + k), semi = (uint8_t)(k % 12);
        const bool on = page_seq_roll_step_has_pitch(step, pitch);
        sd_rect(SLOOP_SEQ_SD_KEY, k, &x, &y, &w, &h);
        seq_draw_rect(layer, cx + x, cy + y, w, h, on ? color : k_black[semi] ? UI_BG : UI_PANEL_HI, 6);
        snprintf(text, sizeof(text), "%s%u", k_name[semi], (unsigned)(pitch / 12u) - 1u);
        seq_draw_text(layer, SEQ_FONT_BAR, cx + x, cy + y, w, h, on ? UI_BG : UI_TEXT, LV_TEXT_ALIGN_CENTER, text);
    }

    /* LOCKS：标签行（放不下的写在标签里）+ `+ LOCK`；每行「参数名 = 值」+ × */
    if (s_sd_shown.nlocks > SEQ_SD_LOCK_ROWS) {
        snprintf(text, sizeof(text), "LOCKS (+%u MORE)", (unsigned)(s_sd_shown.nlocks - SEQ_SD_LOCK_ROWS));
    } else {
        snprintf(text, sizeof(text), "LOCKS%s", s_sd_shown.nlocks == 0u ? " NONE" : "");
    }
    seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_LOCK_LABEL_Y, SEQ_SD_W - 200, SEQ_SD_DRUM_ROW_HGT, UI_TEXT_DIM,
                  LV_TEXT_ALIGN_LEFT, text);
    sd_rect(SLOOP_SEQ_SD_LOCK_ADD, 0, &x, &y, &w, &h);
    sd_chip(layer, cx + x, cy + y, w, h, "+ LOCK", false, true);
    for (int i = 0; i < SEQ_SD_LOCK_ROWS && i < s_sd_shown.nlocks; i++) {
        char label[16];
        sd_param_label(s_dlg_track, s_sd_shown.lk[i].param, label, sizeof label);
        snprintf(text, sizeof(text), "%s = %d", label, (int)s_sd_shown.lk[i].value);
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, cy + SEQ_SD_LOCK_Y + i * SEQ_SD_LOCK_ROW_H, SEQ_SD_W - 96,
                      SEQ_SD_DRUM_ROW_HGT, UI_TEXT, LV_TEXT_ALIGN_LEFT, text);
        sd_rect(SLOOP_SEQ_SD_LOCK_DEL, i, &x, &y, &w, &h);
        sd_chip(layer, cx + x, cy + y, w, h, "X", false, true);
    }
}

static void sd_draw_drum(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    char text[32];
    int32_t x, y, w, h;
    const sloop_ui_step_t *s = &page_seq_steps()[s_dlg_step];

    for (int lane = 0; lane < (int32_t)SEQ_ROWS; lane++) {
        const bool on = ((s->drum.on >> lane) & 1u) != 0u;
        const int32_t ry = cy + SEQ_SD_DRUM_Y0 + lane * SEQ_SD_DRUM_ROW_H;
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 16, ry, 150, SEQ_SD_DRUM_ROW_HGT, on ? UI_TEXT : UI_TEXT_DIM,
                      LV_TEXT_ALIGN_LEFT, sloop_ui_seq_lane_name((uint8_t)lane));
        sd_rect(SLOOP_SEQ_SD_DRUM_ON, lane, &x, &y, &w, &h);
        sd_chip(layer, cx + x, cy + y, w, h, "ON", on, true);
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 264, ry, 44, SEQ_SD_DRUM_ROW_HGT, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT, "LVL");
        for (int k = 0; k < 4; k++) {
            sd_rect(SLOOP_SEQ_SD_DRUM_LVL, lane * 4 + k, &x, &y, &w, &h);
            sd_chip(layer, cx + x, cy + y, w, h, k_lvl_code[k], on && seq_get2(s->drum.lvl, (uint8_t)lane) == (uint8_t)k, on);
        }
        seq_draw_text(layer, SEQ_FONT_BAR, cx + 700, ry, 44, SEQ_SD_DRUM_ROW_HGT, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT, "RAT");
        for (int k = 0; k < 4; k++) {
            sd_rect(SLOOP_SEQ_SD_DRUM_RAT, lane * 4 + k, &x, &y, &w, &h);
            snprintf(text, sizeof(text), "x%u", (unsigned)k + 1u);
            sd_chip(layer, cx + x, cy + y, w, h, text, on && seq_get2(s->drum.rat, (uint8_t)lane) == (uint8_t)k, on);
        }
    }
}

/* 锁选择器：合成卡片之上的第二张卡片（3 列 × 14 行；这一步已有锁的参数 = 选中态；行 = 参数名 + 当时的值）*/
static void sd_draw_pick(lv_layer_t *layer, int32_t cx, int32_t cy)
{
    char text[40], label[16];
    const int32_t x0 = cx + SEQ_SD_PICK_X - SEQ_SD_X, y0 = cy + SEQ_SD_PICK_Y - SEQ_SD_Y;

    sd_card(layer, x0, y0, SEQ_SD_PICK_W, SEQ_SD_PICK_H);
    seq_draw_text(layer, SEQ_FONT_BAR, x0 + 16, y0 + 10, 400, SEQ_SD_BTN_H, UI_TEXT, LV_TEXT_ALIGN_LEFT, "LOCK PARAM");
    seq_draw_text(layer, SEQ_FONT_BAR, x0 + SEQ_SD_PICK_W - 516, y0 + 10, 500, SEQ_SD_BTN_H, UI_TEXT_DIM, LV_TEXT_ALIGN_RIGHT,
                  "TAP = LOCK AT CURRENT VALUE");
    for (uint32_t i = 0; i < s_pick.n; i++) {
        const int32_t ix = x0 + 16 + (int32_t)(i / SEQ_SD_PICK_ROWS) * SEQ_SD_PICK_COL_PITCH;
        const int32_t iy = y0 + 52 + (int32_t)(i % SEQ_SD_PICK_ROWS) * SEQ_SD_DRUM_ROW_H;
        const uint8_t id = s_pick.item[i].id;
        bool has = false;
        for (uint8_t k = 0; k < s_sd_shown.nlocks; k++) has = has || s_sd_shown.lk[k].param == id;
        sd_param_label(s_dlg_track, id, label, sizeof label);
        snprintf(text, sizeof(text), "%s  %d", label, (int)s_pick.item[i].value);
        seq_draw_rect(layer, ix, iy, SEQ_SD_PICK_COL_W, SEQ_SD_DRUM_ROW_HGT, has ? UI_ACCENT : UI_PANEL_HI, SEQ_BAR_RADIUS);
        seq_draw_text(layer, SEQ_FONT_BAR, ix + 12, iy, SEQ_SD_PICK_COL_W - 24, SEQ_SD_DRUM_ROW_HGT, has ? UI_BG : UI_TEXT,
                      LV_TEXT_ALIGN_LEFT, text);
    }
}

void page_seq_stepdlg_draw(lv_layer_t *layer, const lv_area_t *v, uint8_t dialog)
{
    seq_draw_dim(layer, v->x1, v->y1, v->x2 - v->x1 + 1, v->y2 - v->y1 + 1);
    const int32_t cx = v->x1 + SEQ_SD_X, cy = v->y1 + SEQ_SD_Y - SEQ_VIEW_Y;
    sd_card(layer, cx, cy, SEQ_SD_W, SEQ_SD_H);
    sd_draw_title(layer, cx, cy);
    if (dialog == SEQ_DLG_STEP_DRUM) sd_draw_drum(layer, cx, cy);
    else {
        sd_draw_synth(layer, cx, cy);
        if (dialog == SEQ_DLG_LOCK_PICK) sd_draw_pick(layer, cx, cy);
    }
}

/* 步对话框的读数（update，LVGL 上下文）：micro / fill / 该步的 time·flags·n·音长 + 该步的锁（按参数 id 升序）*/
bool page_seq_stepdlg_refresh(uint8_t track, uint8_t step)
{
    seq_sd_t d = {0};
    int8_t micro = 0;
    uint8_t bitmap[SLOOP_UI_FILL_BYTES] = {0};
    sloop_lock_t locks[SLOOP_UI_NLOCK];

    if (sloop_ui_micro(track, step, &micro)) d.micro = micro;
    if (sloop_ui_fill(track, bitmap)) d.fill = (uint8_t)(seq_get2(bitmap, step) & 3u);
    d.time = page_seq_steps()[step].synth.time;
    d.flags = page_seq_steps()[step].synth.flags;
    d.n = page_seq_steps()[step].synth.n;
    const int8_t len = page_seq_roll_step_len(step);
    d.note_len = len > 0 ? (uint8_t)len : 0u;
    const uint8_t n = sloop_ui_locks(track, locks);
    for (uint8_t i = 0; i < n && d.nlocks < SLOOP_UI_NLOCK; i++) {
        if (locks[i].step != step) continue;
        uint8_t k = d.nlocks;
        while (k > 0u && d.lk[k - 1u].param > locks[i].param) { /* 插入排序：设备回的锁表无序 */
            d.lk[k] = d.lk[k - 1u];
            k--;
        }
        d.lk[k].param = locks[i].param;
        d.lk[k].value = locks[i].value;
        d.nlocks++;
    }
    s_sd = d;
    return memcmp(&s_sd, &s_sd_shown, sizeof s_sd) != 0;
}

bool sloop_ui_seq_step_dialog_active(void)
{
    /* 带页检查：同组子页签切换只是隐藏页面（ui.c 对每个已建页都跑 update），关闭要等 SEQ 页的下一拍 update——
     * 这一拍里模态闸不再挡（闸看的是当前页），琴键分流必须自己判「不在 Sequencer 页就不算开着」。 */
    return sloop_ui_seq_page_active() && page_seq_dialog_get() >= SEQ_DLG_STEP_SYNTH;
}

bool sloop_ui_seq_step_synth_active(void)
{
    return sloop_ui_seq_page_active() && page_seq_dialog_get() == SEQ_DLG_STEP_SYNTH;
}

bool sloop_ui_seq_step_dialog_open(uint8_t step)
{
    const uint8_t track = sloop_ui_selected_track();
    char text[SEQ_TEXT_LEN];

    if (!sloop_ui_seq_page_active() || page_seq_dialog_get() != SEQ_DLG_CLOSED) return false;
    if (step == SLOOP_SEQ_STEP_CURSOR) step = page_seq_cursor_step();
    const uint8_t len = sloop_ui_seq_len(track);
    if (len == 0u || !sloop_ui_steps_valid(track)) {
        page_seq_hint("STEP NOT AVAILABLE", 1);
        return false;
    }
    if (step >= len) return false;
    s_dlg_track = track;
    s_dlg_mode = sloop_ui_companion();
    s_dlg_step = step;
    page_seq_cursor_set(step); /* 页内光标跟着走（关闭后光标停在最后编辑的步）*/
    s_lock_wait = 0;
    page_seq_dialog_set(track == SEQ_DRUM ? SEQ_DLG_STEP_DRUM : SEQ_DLG_STEP_SYNTH);
    snprintf(text, sizeof(text), "STEP %u", (unsigned)step + 1u);
    page_seq_hint(text, 0);
    return true;
}

void sloop_ui_seq_step_note_toggle(uint8_t pitch)
{
    bool added = true;

    if (page_seq_dialog_get() != SEQ_DLG_STEP_SYNTH || s_dlg_track != sloop_ui_selected_track() || pitch > 127u) {
        return; /* 鼓步 / 锁选择器 / 起手后换轨：琴键无动作 */
    }
    const uint8_t err = page_seq_roll_step_toggle(s_dlg_step, pitch, true, &added);

    page_seq_roll_hint_note(err, s_dlg_step, pitch, added);
}

void sloop_ui_seq_step_dialog_state(const char **kind, uint8_t *step)
{
    static const char *const k_kind[7] = {"closed", "send_all", "discard", "cancel", "step_synth", "step_drum", "lock_pick"};
    if (kind != NULL) *kind = k_kind[page_seq_dialog_get() < 7u ? page_seq_dialog_get() : 0u];
    if (step != NULL) *step = page_seq_dialog_get() >= SEQ_DLG_STEP_SYNTH ? s_dlg_step : page_seq_cursor_step();
}

const char *sloop_ui_seq_stepdlg_desc(const sloop_tap_result_t *r, char *buf, size_t n)
{
    static const char *const k_ctl[] = {"close", "prev", "next", "len dn", "len up", "rest", "tie", "accent", "slide",
                                        "note", "nudge dn", "nudge up", "fill always", "fill fill", "fill no fill",
                                        "lock del", "lock add", "lock", "drum on", "drum lvl", "drum rat"};
    const bool ign = r->sel == 0xFFu;
    const unsigned u = (unsigned)r->a;
    char tail[64];

    tail[0] = '\0';
    if (u < sizeof k_ctl / sizeof k_ctl[0]) {
        switch (r->a) {
        case SLOOP_SEQ_SD_PREV:
        case SLOOP_SEQ_SD_NEXT:
        case SLOOP_SEQ_SD_CLOSE: break;
        case SLOOP_SEQ_SD_KEY:
            snprintf(tail, sizeof(tail), " note=%d op=%s", (int)r->d,
                     r->err != 0u ? "none" : r->v != 0 ? "add" : "remove");
            break;
        case SLOOP_SEQ_SD_ACCENT:
        case SLOOP_SEQ_SD_SLIDE: snprintf(tail, sizeof(tail), " flags=%u", (unsigned)r->v); break;
        case SLOOP_SEQ_SD_LOCK_DEL:
        case SLOOP_SEQ_SD_PICK_ITEM: snprintf(tail, sizeof(tail), " param=%d value=%d", (int)r->d, (int)r->v); break;
        case SLOOP_SEQ_SD_LOCK_ADD: snprintf(tail, sizeof(tail), " items=%d", (int)r->v); break;
        case SLOOP_SEQ_SD_DRUM_ON:
            snprintf(tail, sizeof(tail), " lane=%u bit=%u mask=0x%04X", (unsigned)r->d + 1u, (unsigned)r->sel,
                     (unsigned)(uint16_t)r->v);
            break;
        case SLOOP_SEQ_SD_DRUM_LVL:
        case SLOOP_SEQ_SD_DRUM_RAT: snprintf(tail, sizeof(tail), " lane=%u value=%d", (unsigned)r->d + 1u, (int)r->v); break;
        case SLOOP_SEQ_SD_REST:
        case SLOOP_SEQ_SD_TIE: snprintf(tail, sizeof(tail), " time=%d", (int)r->v); break;
        default: snprintf(tail, sizeof(tail), " value=%d", (int)r->v); break; /* LEN / NUDGE / FILL */
        }
        snprintf(buf, n, "SEQ stepdlg %s step=%u%s%s", k_ctl[u], (unsigned)r->b + 1u, tail, ign ? " ignored (disabled)" : "");
    } else {
        snprintf(buf, n, "SEQ stepdlg ?%u step=%u", u, (unsigned)r->b + 1u);
    }
    return buf;
}

void page_seq_stepdlg_reset(void)
{
    s_lock_wait = 0;
}

void page_seq_stepdlg_commit(void)
{
    s_sd_shown = s_sd;
}

void page_seq_stepdlg_tick(uint8_t track)
{
    /* 联动下锁写的设备侧结果：受理时是 OK，rc 3 / 2 稍后才改成 FULL / INVALID（link_provider 每拍交付）*/
    if (s_lock_wait != 0u) {
        sloop_lock_t locks[SLOOP_UI_NLOCK];
        const uint8_t n = sloop_ui_locks(track, locks);
        bool has = false;
        for (uint8_t i = 0; i < n; i++) has = has || (locks[i].step == s_dlg_step && locks[i].param == s_lock_param);
        const uint8_t lock_status = state_read_seq_status();
        if (has) {
            s_lock_wait = 0;
        } else if (lock_status == SEQ_STATUS_FULL || lock_status == SEQ_STATUS_INVALID) {
            page_seq_hint(lock_status == SEQ_STATUS_FULL ? "LOCK TABLE FULL" : "NOT LOCKABLE", 1);
            s_lock_wait = 0;
        } else {
            s_lock_wait--;
        }
    }
}

bool page_seq_stepdlg_expired(uint8_t track, bool companion, bool valid, uint8_t len)
{
    return s_dlg_track != track || s_dlg_mode != companion || !valid || s_dlg_step >= len;
}

uint8_t page_seq_stepdlg_step(void)
{
    return s_dlg_step;
}

void page_seq_stepdlg_cancel(void)
{
    if (page_seq_dialog_get() == SEQ_DLG_LOCK_PICK) page_seq_dialog_set(SEQ_DLG_STEP_SYNTH);
    else if (page_seq_dialog_get() >= SEQ_DLG_STEP_SYNTH) page_seq_dialog_set(SEQ_DLG_CLOSED);
}
