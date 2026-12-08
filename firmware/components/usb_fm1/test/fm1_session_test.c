/* fm1_session host 单测（scripts/usb-fm1-test.sh）：5D-0 的步 / 锁 / 微调 / 填充 / 通用 LIVE / 备份请求——帧构造与
 * 回显核对；外加既有请求的帧形状回归（request() 的发送缓冲改为静态、live_status / live_key 改走 fm1_session_live）。
 *
 * fm1_session.c 原样编译；ESP-IDF / FreeRTOS 头由 test/stub/ 顶替（单任务、无抢占：互斥量恒可得，二值信号量空时
 * 立刻「超时」）；传输由假 usb_fm1_send_frame 顶替：记下请求帧，按脚本回一帧，或不应答（= 设备对越界下标不回复）。
 * 期望的请求字节按上游 firmware/src/editor.c 的请求格式手写，不从实现反推；回复里的 u35 / pack7 用 editor_proto 的
 * 编码器生成（它们在 editor-proto-test 自有 golden 用例）。
 * 纪律断言：失败时出参不动（先下毒 0xA5）、参数非法时不发帧、TIMEOUT / INVALID_RESPONSE 不混。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "fm1_session.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb_fm1.h"

static int g_failures;
static int g_passed;
static int g_case_failed;
static const char *g_case;

#define CHECK(expr)                                                                  \
    do {                                                                             \
        if (!(expr)) {                                                               \
            printf("  FAIL %s: line %d: %s\n", g_case, __LINE__, #expr);             \
            g_case_failed = 1;                                                       \
        }                                                                            \
    } while (0)

static void run(const char *name, void (*fn)(void))
{
    g_case = name;
    g_case_failed = 0;
    fn();
    if (g_case_failed) {
        printf("FAIL %s\n", name);
        g_failures++;
    } else {
        printf("PASS %s\n", name);
        g_passed++;
    }
}

#define T pdMS_TO_TICKS(400)

/* ---- 替身：FreeRTOS / ESP-IDF 的最小实现（单任务、无抢占） --------------------------------------------------- */

static int64_t g_us;
static bool g_late; /* 回复不在发送返回前到手，而在请求方等回复时到手 */

int64_t esp_timer_get_time(void) { return g_us; }

TickType_t xTaskGetTickCount(void) { return 100; }

uint32_t heap_caps_get_free_size(uint32_t caps) { return caps == MALLOC_CAP_INTERNAL ? 400000u : 30000000u; }

const char *esp_err_to_name(esp_err_t code)
{
    switch (code) {
    case ESP_OK: return "ESP_OK";
    case ESP_ERR_INVALID_ARG: return "ESP_ERR_INVALID_ARG";
    case ESP_ERR_INVALID_STATE: return "ESP_ERR_INVALID_STATE";
    case ESP_ERR_INVALID_RESPONSE: return "ESP_ERR_INVALID_RESPONSE";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    case ESP_ERR_NOT_ALLOWED: return "ESP_ERR_NOT_ALLOWED";
    default: return "ESP_ERR_?";
    }
}

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *mem) { mem->mutex = 1; mem->count = 1; return mem; }
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *mem) { mem->mutex = 0; mem->count = 0; return mem; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem) { sem->count = 1; return pdTRUE; }

static void deliver(void);

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks)
{
    if (sem->mutex) return pdTRUE;
    if (ticks != 0 && sem->count == 0 && g_late) { /* 排空用的零等待不触发 */
        g_late = false;
        deliver(); /* 阻塞等回复期间回复到手 */
    }
    if (sem->count != 0) {
        sem->count = 0;
        return pdTRUE;
    }
    return pdFALSE;
}

static TaskFunction_t g_task_fn;
BaseType_t xTaskNotifyWait(uint32_t clear_on_entry, uint32_t clear_on_exit, uint32_t *notified, TickType_t ticks)
{
    (void)clear_on_entry; (void)clear_on_exit; (void)notified; (void)ticks;
    return pdFALSE;
}
BaseType_t xTaskNotify(TaskHandle_t task, uint32_t value, eNotifyAction action)
{
    (void)task; (void)value; (void)action;
    return pdTRUE;
}
BaseType_t xTaskCreateWithCaps(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                               TaskHandle_t *out, UBaseType_t caps)
{
    (void)name; (void)stack; (void)arg; (void)prio; (void)caps;
    g_task_fn = fn; /* 只登记，不运行：协商 / PING 循环不在 host 上跑 */
    *out = (TaskHandle_t)&g_task_fn;
    return pdPASS;
}

/* ---- 假传输：记请求帧、按脚本回复 ------------------------------------------------------------------------------- */

static edp_frame_t g_tx;   /* 最近一次请求 */
static unsigned g_sends;   /* usb_fm1_send_frame 被调用的次数 */
static esp_err_t g_send_err; /* 非 ESP_OK：传输层直接失败（如下线的 INVALID_STATE） */
static uint8_t g_reply_cmd, g_reply_args[EDP_ARGS_MAX];
static uint16_t g_reply_argc;
static bool g_have_reply;
static unsigned g_exp_timeouts, g_exp_stray; /* stats 用例的期望累计 */

static void deliver(void)
{
    uint8_t raw[EDP_ARGS_MAX + 6];
    size_t n = edp_frame_build(g_reply_cmd, g_reply_args, g_reply_argc, raw, sizeof raw);

    fm1_session_on_frame(raw, n, NULL);
    g_have_reply = false;
}

esp_err_t usb_fm1_send_frame(const uint8_t *frame, size_t len, TickType_t timeout)
{
    (void)timeout;
    if (g_send_err != ESP_OK) return g_send_err;
    if (!edp_frame_parse(frame, len, &g_tx)) {
        printf("  FAIL %s: 发出的帧不合法（长度 %zu）\n", g_case, len);
        g_case_failed = 1;
        return ESP_FAIL;
    }
    g_sends++;
    g_us += 1500;
    if (g_have_reply && !g_late) deliver();
    return ESP_OK;
}

static void reply_n(uint8_t cmd, const uint8_t *args, size_t n)
{
    g_reply_cmd = cmd;
    g_reply_argc = (uint16_t)n;
    memcpy(g_reply_args, args, n);
    g_have_reply = true;
    g_late = false;
}
#define REPLY(c_, ...) do { const uint8_t a_[] = {__VA_ARGS__}; reply_n((c_), a_, sizeof a_); } while (0)
static void silence(void) { g_have_reply = false; g_late = false; }
/* 期望超时：设备不应答（stray = false）或回了不被接受的帧（stray = true：cmd 不符 / 长度不足） */
static void exp_timeout(bool stray)
{
    g_exp_timeouts++;
    if (stray) g_exp_stray++;
}

static void poison(void *p, size_t n) { memset(p, 0xA5, n); }
static bool untouched(const void *p, size_t n)
{
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) {
        if (b[i] != 0xA5) return false;
    }
    return true;
}
static bool tx_is(uint8_t cmd, const uint8_t *args, size_t n)
{
    return g_tx.cmd == cmd && g_tx.argc == n && (n == 0 || memcmp(g_tx.args, args, n) == 0);
}
#define TX_IS(c_, ...) do { const uint8_t a_[] = {__VA_ARGS__}; CHECK(tx_is((c_), a_, sizeof a_)); } while (0)
#define TX_ARGC(c_, n_) CHECK(g_tx.cmd == (c_) && g_tx.argc == (n_))

/* ---- 用例 ---------------------------------------------------------------------------------------------------- */

static edp_live_t g_live;

/* LIVE 回复：op + 49 字节状态（editor_live.c 的顺序） */
static void live_reply(uint8_t op)
{
    uint8_t a[EDP_LIVE_ARGC];
    memset(a, 0, sizeof a);
    a[0] = op;
    a[1] = EDP_LIVE_F_PLAYING | EDP_LIVE_F_FILL_NEXT;
    a[2] = EDP_LIVE_F2_UNDO | EDP_LIVE_F2_FREE_TAKE;
    a[3] = 120; a[4] = 64;              /* bpm 120：v14 = 值 + 8192 */
    a[5] = 2; a[6] = 0;                 /* section B, 没有请求的段 */
    a[7] = 2; a[8] = 1;                 /* chain 2 段、在放第 2 段 */
    a[9] = 5; a[10] = 0; a[11] = 1;     /* mutes, solos, recs */
    a[12] = 2;                          /* 选中轨 2 */
    a[13] = 4;                          /* punch 效果 3 */
    a[14] = 7;                          /* cpu */
    a[15] = 1; a[16] = 3; a[17] = 2; a[18] = 8; a[19] = 15;   /* song + 四段都存了 */
    for (int i = 0; i < EDP_NTRK; i++) {
        a[20 + 3 * i] = (uint8_t)(i + 1);
        a[21 + 3 * i] = 16;
        a[22 + 3 * i] = (uint8_t)(9 * i);
    }
    a[32] = 3;                          /* master：页面电平 2 */
    a[33] = EDP_LIVE_THR_REVERB | EDP_LIVE_THR_ECHO;
    a[34] = 0x48;                       /* 鼓 0：tune 0, decay 0 */
    a[35] = 0x7F;                       /* 鼓 1：tune +7, decay +3 */
    a[36] = 0x70;                       /* 鼓 2：tune -8, decay +3 */
    reply_n(EDP_CMD_LIVE, a, sizeof a);
}

static void check_live(void)
{
    CHECK(g_live.flags == (EDP_LIVE_F_PLAYING | EDP_LIVE_F_FILL_NEXT) && g_live.flags2 == (EDP_LIVE_F2_UNDO | EDP_LIVE_F2_FREE_TAKE));
    CHECK(g_live.bpm == 120 && g_live.section == 1 && g_live.asked == -1 && g_live.punch == 3);
    CHECK(g_live.chain_n == 2 && g_live.chain_i == 1 && g_live.mutes == 5 && g_live.solos == 0 && g_live.recs == 1);
    CHECK(g_live.sel == 2 && g_live.cpu == 7);
    CHECK(g_live.song_entry == 1 && g_live.song_entries == 3 && g_live.song_bar == 2 && g_live.song_bars == 8 && g_live.stored == 15);
    for (int i = 0; i < EDP_NTRK; i++) CHECK(g_live.step[i] == i + 1 && g_live.len[i] == 16 && g_live.meter[i] == 9 * i);
    CHECK(g_live.master == 3 && g_live.throws == (EDP_LIVE_THR_REVERB | EDP_LIVE_THR_ECHO));
    CHECK(g_live.drum_tune[0] == 0 && g_live.drum_decay[0] == 0);
    CHECK(g_live.drum_tune[1] == 7 && g_live.drum_decay[1] == 3);
    CHECK(g_live.drum_tune[2] == -8 && g_live.drum_decay[2] == 3);
}

static void test_not_started(void)
{
    edp_step_t s;
    poison(&s, sizeof s);
    poison(&g_live, sizeof g_live);
    CHECK(fm1_session_track_step_get(0, 0, &s, T) == ESP_ERR_NOT_ALLOWED);
    CHECK(fm1_session_live(0, NULL, 0, &g_live, T) == ESP_ERR_NOT_ALLOWED);
    CHECK(g_sends == 0 && untouched(&s, sizeof s) && untouched(&g_live, sizeof g_live));
    CHECK(fm1_session_start() == ESP_OK);
    CHECK(fm1_session_start() == ESP_ERR_INVALID_STATE); /* 重复启动 */
    fm1_session_on_link(true, NULL);
}

static void test_track_step_get(void)
{
    edp_step_t s;
    const unsigned s0 = g_sends;
    poison(&s, sizeof s);
    /* 轨 2 第 5 步：双音 60/64、accent、vel 100、lvl = 0x41、rat 借位 0x82 */
    REPLY(30, 2, 5, 2, 60, 64, 0, 0, 0, 1, 100, 0x41, 2, 0x02);
    CHECK(fm1_session_track_step_get(2, 5, &s, T) == ESP_OK);
    TX_IS(30, 2, 5);
    CHECK(s.cmd == 30 && s.has_track && s.track == 2 && s.idx == 5);
    CHECK(s.n == 2 && s.note[0] == 60 && s.note[1] == 64 && s.note[2] == 0 && s.note[3] == 0);
    CHECK(s.time == EDP_ST_NOTE && s.flags == EDP_SF_ACCENT && s.vel == 100 && s.lvl == 0x41 && s.rat == 0x82);
    /* 参数非法：不发帧 */
    poison(&s, sizeof s);
    CHECK(fm1_session_track_step_get(4, 0, &s, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_track_step_get(0, 0, NULL, T) == ESP_ERR_INVALID_ARG);
    CHECK(g_sends == s0 + 1 && untouched(&s, sizeof s));
    /* 回复晚到（请求方已在等）：同样收到 */
    poison(&s, sizeof s);
    REPLY(30, 0, 63, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0);
    g_late = true;
    CHECK(fm1_session_track_step_get(0, 63, &s, T) == ESP_OK && s.has_track && s.track == 0 && s.idx == 63);
    CHECK(s.time == EDP_ST_REST && s.n == 0 && g_sends == s0 + 2);
}

static void test_track_step_echo(void)
{
    edp_step_t s;
    poison(&s, sizeof s);
    REPLY(30, 3, 5, 2, 60, 64, 0, 0, 0, 1, 100, 0, 0, 0);   /* track 回显不符 */
    CHECK(fm1_session_track_step_get(2, 5, &s, T) == ESP_ERR_INVALID_RESPONSE);
    CHECK(untouched(&s, sizeof s) && g_exp_timeouts == 0);
    REPLY(30, 2, 6, 2, 60, 64, 0, 0, 0, 1, 100, 0, 0, 0);   /* idx 回显不符 */
    CHECK(fm1_session_track_step_get(2, 5, &s, T) == ESP_ERR_INVALID_RESPONSE && untouched(&s, sizeof s));
    REPLY(6, 2, 5, 2, 60, 64, 0, 0, 0, 1, 100, 0, 0, 0);    /* cmd 不符：计 stray 后等到超时 */
    exp_timeout(true);
    CHECK(fm1_session_track_step_get(2, 5, &s, T) == ESP_ERR_TIMEOUT && untouched(&s, sizeof s));
    REPLY(30, 2, 5, 2, 60, 64, 0, 0, 0, 1, 100, 0, 0);      /* 截断：12 字节 */
    exp_timeout(true);
    CHECK(fm1_session_track_step_get(2, 5, &s, T) == ESP_ERR_TIMEOUT && untouched(&s, sizeof s));
    silence();                                              /* idx ≥ NSTEP：设备不回复 */
    exp_timeout(false);
    CHECK(fm1_session_track_step_get(2, 64, &s, T) == ESP_ERR_TIMEOUT && untouched(&s, sizeof s));
    g_send_err = ESP_ERR_INVALID_STATE;                     /* 传输层失败原样透传，不计超时 */
    CHECK(fm1_session_track_step_get(2, 5, &s, T) == ESP_ERR_INVALID_STATE && untouched(&s, sizeof s));
    g_send_err = ESP_OK;
    TX_IS(30, 2, 64);                                        /* 传输失败的那次没有发帧：最近请求帧仍是上一条 */
}

static void test_track_step_set(void)
{
    const unsigned s0 = g_sends;
    edp_step_t s, in = {.idx = 99, .n = 2, .note = {200, 61, 0, 0}, .time = 9, .flags = 0xFF, .vel = 0xFF,
                        .lvl = 0x81, .rat = 0x82};
    poison(&s, sizeof s);
    REPLY(30, 1, 7, 2, 72, 61, 0, 0, 2, 3, 127, 1, 3, 2);
    CHECK(fm1_session_track_step_set(1, 7, &in, &s, T) == ESP_OK);
    /* idx 取参数不取 step->idx；构造器先掩好：note &7F、time→REST、flags &3、vel &7F、lvl/rat 的位 7 进 hi */
    TX_IS(30, 1, 7, 2, 72, 61, 0, 0, 2, 3, 127, 1, 3, 2);
    CHECK(s.idx == 7 && s.track == 1 && s.has_track && s.lvl == 0x81 && s.rat == 0x82);   /* hi 的两位回到位 7 */
    poison(&s, sizeof s);
    CHECK(fm1_session_track_step_set(4, 7, &in, &s, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_track_step_set(1, 7, NULL, &s, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_track_step_set(1, 7, &in, NULL, T) == ESP_ERR_INVALID_ARG);
    CHECK(g_sends == s0 + 1 && untouched(&s, sizeof s));
    REPLY(30, 1, 8, 2, 72, 61, 0, 0, 2, 3, 127, 1, 3, 2);  /* 写后读回的 idx 不符 */
    CHECK(fm1_session_track_step_set(1, 7, &in, &s, T) == ESP_ERR_INVALID_RESPONSE && untouched(&s, sizeof s));
    CHECK(g_sends == s0 + 2);
}

static void test_drum_step(void)
{
    const unsigned s0 = g_sends;
    edp_drum_step_t d, in = {.idx = 0, .on = 0xFFFF, .lvl = 0xFFFFFFFFu, .rat = 0x04030201u};
    poison(&d, sizeof d);
    REPLY(33, 9, 0x11, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00);
    CHECK(fm1_session_drum_step_get(9, &d, T) == ESP_OK);
    TX_IS(33, 9);
    CHECK(d.idx == 9 && d.on == 0x11 && d.lvl == 0x14 && d.rat == 0x20);
    CHECK(edp_drum_lvl(&d, 2) == 1 && edp_drum_lvl(&d, 0) == 0 && edp_drum_rat(&d, 2) == 2 && edp_drum_rat(&d, 3) == 0);
    poison(&d, sizeof d);
    REPLY(33, 8, 0x11, 0, 0, 0x14, 0, 0, 0, 0, 0x20, 0, 0, 0, 0);   /* idx 回显不符 */
    CHECK(fm1_session_drum_step_get(9, &d, T) == ESP_ERR_INVALID_RESPONSE && untouched(&d, sizeof d));
    REPLY(33, 13, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);             /* 截断 */
    exp_timeout(true);
    CHECK(fm1_session_drum_step_get(9, &d, T) == ESP_ERR_TIMEOUT && untouched(&d, sizeof d));
    CHECK(fm1_session_drum_step_get(9, NULL, T) == ESP_ERR_INVALID_ARG);

    poison(&d, sizeof d);
    REPLY(33, 5, 0x7F, 0x7F, 3, 0x7F, 0x7F, 0x7F, 0x7F, 0x0F, 1, 4, 0x0C, 0x20, 0);
    CHECK(fm1_session_drum_step_set(5, &in, &d, T) == ESP_OK);
    TX_IS(33, 5, 0x7F, 0x7F, 3, 0x7F, 0x7F, 0x7F, 0x7F, 0x0F, 1, 4, 0x0C, 0x20, 0);
    CHECK(d.idx == 5 && d.on == 0xFFFF && d.lvl == 0xFFFFFFFFu && d.rat == 0x04030201u);
    poison(&d, sizeof d);
    CHECK(fm1_session_drum_step_set(5, NULL, &d, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_drum_step_set(5, &in, NULL, T) == ESP_ERR_INVALID_ARG);
    CHECK(g_sends == s0 + 4 && untouched(&d, sizeof d));
}

static void test_lock(void)
{
    edp_lock_t l;
    uint8_t v100[2], vm5[2];
    uint8_t rc;
    edp_v14_enc(100, v100);
    edp_v14_enc(-5, vm5);

    poison(&l, sizeof l);
    {
        const uint8_t r[] = {3, 2, 1, 5, v100[0], v100[1], 10, 9, vm5[0], vm5[1]};
        reply_n(37, r, sizeof r);
    }
    CHECK(fm1_session_lock_get(3, &l, T) == ESP_OK);
    TX_IS(37, 3);
    CHECK(l.cmd == 37 && l.track == 3 && l.n == 2);
    CHECK(l.lock[0].step == 1 && l.lock[0].param == 5 && l.lock[0].val == 100);
    CHECK(l.lock[1].step == 10 && l.lock[1].param == 9 && l.lock[1].val == -5);
    CHECK(v100[0] == 100 && v100[1] == 64 && vm5[0] == 123 && vm5[1] == 63); /* v14 = 值 + 8192：100 → 64 40、-5 → 7B 3F */
    REPLY(37, 0, 0);                                          /* track 回显不符 */
    poison(&l, sizeof l);
    CHECK(fm1_session_lock_get(3, &l, T) == ESP_ERR_INVALID_RESPONSE && untouched(&l, sizeof l));
    poison(&l, sizeof l);
    REPLY(37, 3, 25);                                         /* n > NLOCK：解析拒绝 */
    CHECK(fm1_session_lock_get(3, &l, T) == ESP_ERR_INVALID_RESPONSE && untouched(&l, sizeof l));
    CHECK(fm1_session_lock_get(4, &l, T) == ESP_ERR_INVALID_ARG && fm1_session_lock_get(0, NULL, T) == ESP_ERR_INVALID_ARG);

    poison(&l, sizeof l);
    poison(&rc, sizeof rc);
    {
        const uint8_t r[] = {1, 3, 9, 0, 1, vm5[0], vm5[1]};
        reply_n(38, r, sizeof r);
    }
    CHECK(fm1_session_lock_set(1, 3, 9, true, -5, &rc, &l, T) == ESP_OK);
    TX_IS(38, 1, 3, 9, 123, 63);
    CHECK(rc == 0 && l.cmd == 38 && l.rc == 0 && l.has && l.val == -5 && l.step == 3 && l.param == 9);
    {   /* rc 3 = 没有空槽：回复到手是传输成功，rc 是协议结果 */
        const uint8_t r[] = {1, 3, 9, 3, 0, 0, 64};
        reply_n(38, r, sizeof r);
    }
    CHECK(fm1_session_lock_set(1, 3, 9, true, -5, &rc, &l, T) == ESP_OK && rc == 3 && !l.has && l.val == 0);
    {   /* 删锁：不带值（3 字节）；只要 rc */
        const uint8_t r[] = {1, 3, 9, 0, 0, 0, 64};
        reply_n(38, r, sizeof r);
    }
    CHECK(fm1_session_lock_set(1, 3, 9, false, 0, &rc, NULL, T) == ESP_OK && rc == 0);
    TX_IS(38, 1, 3, 9);
    {   /* rc 1（越界）：设备照旧回显收到的 step / param */
        const uint8_t r[] = {1, 64, 9, 1, 0, 0, 64};
        reply_n(38, r, sizeof r);
    }
    CHECK(fm1_session_lock_set(1, 64, 9, true, 1, &rc, NULL, T) == ESP_OK && rc == 1);
    poison(&rc, sizeof rc);
    poison(&l, sizeof l);
    {
        const uint8_t r[] = {1, 4, 9, 0, 0, 0, 64};          /* step 回显不符 */
        reply_n(38, r, sizeof r);
    }
    CHECK(fm1_session_lock_set(1, 3, 9, true, 1, &rc, &l, T) == ESP_ERR_INVALID_RESPONSE);
    CHECK(untouched(&rc, sizeof rc) && untouched(&l, sizeof l));
    CHECK(fm1_session_lock_set(1, 3, 9, true, 1, NULL, &l, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_lock_set(4, 3, 9, true, 1, &rc, &l, T) == ESP_ERR_INVALID_ARG);
    silence();                                                 /* 设备不应答 */
    exp_timeout(false);
    CHECK(fm1_session_lock_set(1, 3, 9, true, 1, &rc, &l, T) == ESP_ERR_TIMEOUT);
    CHECK(untouched(&rc, sizeof rc) && untouched(&l, sizeof l));
}

static void test_micro(void)
{
    edp_micro_t m;
    int8_t nudge;
    uint8_t r[1 + EDP_NSTEP_MAX];

    poison(&m, sizeof m);
    r[0] = 2;
    for (size_t i = 0; i < EDP_NSTEP_MAX; i++) r[1 + i] = (uint8_t)(64 + (int)(i % 3) - 1);
    reply_n(39, r, sizeof r);
    CHECK(fm1_session_micro_get(2, &m, T) == ESP_OK);
    TX_IS(39, 2);
    CHECK(m.cmd == 39 && m.track == 2 && m.all[0] == -1 && m.all[1] == 0 && m.all[2] == 1 && m.all[63] == -1);
    poison(&m, sizeof m);
    r[0] = 1;
    reply_n(39, r, sizeof r);
    CHECK(fm1_session_micro_get(2, &m, T) == ESP_ERR_INVALID_RESPONSE && untouched(&m, sizeof m));
    poison(&m, sizeof m);
    reply_n(39, r, sizeof r - 1);                             /* 只回 63 步 */
    exp_timeout(true);
    CHECK(fm1_session_micro_get(2, &m, T) == ESP_ERR_TIMEOUT && untouched(&m, sizeof m));
    CHECK(fm1_session_micro_get(4, &m, T) == ESP_ERR_INVALID_ARG && fm1_session_micro_get(0, NULL, T) == ESP_ERR_INVALID_ARG);

    poison(&nudge, sizeof nudge);
    REPLY(40, 2, 10, 95);
    CHECK(fm1_session_micro_set(2, 10, 40, &nudge, T) == ESP_OK);
    TX_IS(40, 2, 10, 95);                                     /* 40 钳到 31 ⇒ 95 */
    CHECK(nudge == 31);
    REPLY(40, 2, 10, 32);
    CHECK(fm1_session_micro_set(2, 10, -40, &nudge, T) == ESP_OK && nudge == -32);
    TX_IS(40, 2, 10, 32);
    REPLY(40, 2, 10, 33);                                     /* 设备存下别的值：以回复为准 */
    CHECK(fm1_session_micro_set(2, 10, 0, &nudge, T) == ESP_OK && nudge == -31);
    TX_IS(40, 2, 10, 64);
    poison(&nudge, sizeof nudge);
    REPLY(40, 2, 11, 64);                                     /* step 回显不符 */
    CHECK(fm1_session_micro_set(2, 10, 0, &nudge, T) == ESP_ERR_INVALID_RESPONSE && untouched(&nudge, sizeof nudge));
    CHECK(fm1_session_micro_set(4, 10, 0, &nudge, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_micro_set(2, 10, 0, NULL, T) == ESP_ERR_INVALID_ARG);
}

static void test_fill(void)
{
    edp_fill_t f;
    uint8_t raw[EDP_FILL_BYTES], wire[EDP_FILL_BYTES + 3];
    uint8_t cond;

    for (size_t i = 0; i < sizeof raw; i++) raw[i] = (uint8_t)(i * 17 + 0x5A);
    CHECK(edp_pack7_pack(raw, sizeof raw, wire, sizeof wire) == 19);
    poison(&f, sizeof f);
    {
        uint8_t r[20];
        r[0] = 1;
        memcpy(r + 1, wire, 19);
        reply_n(41, r, sizeof r);
    }
    CHECK(fm1_session_fill_get(1, &f, T) == ESP_OK);
    TX_IS(41, 1);
    CHECK(f.cmd == 41 && f.track == 1 && memcmp(f.raw, raw, sizeof raw) == 0);
    CHECK(edp_fill_cond(&f, 0) == (raw[0] & 3) && edp_fill_cond(&f, 9) == ((raw[2] >> 2) & 3));
    poison(&f, sizeof f);
    {
        uint8_t r[19];
        r[0] = 1;
        memcpy(r + 1, wire, 18);                              /* 截断 */
        reply_n(41, r, sizeof r);
    }
    exp_timeout(true);
    CHECK(fm1_session_fill_get(1, &f, T) == ESP_ERR_TIMEOUT && untouched(&f, sizeof f));
    {
        uint8_t r[20];
        r[0] = 0;
        memcpy(r + 1, wire, 19);
        reply_n(41, r, sizeof r);                             /* track 回显不符 */
    }
    CHECK(fm1_session_fill_get(1, &f, T) == ESP_ERR_INVALID_RESPONSE && untouched(&f, sizeof f));
    CHECK(fm1_session_fill_get(4, &f, T) == ESP_ERR_INVALID_ARG && fm1_session_fill_get(0, NULL, T) == ESP_ERR_INVALID_ARG);

    poison(&cond, sizeof cond);
    REPLY(42, 0, 4, 2);
    CHECK(fm1_session_fill_set(0, 4, 5, &cond, T) == ESP_OK);
    TX_IS(42, 0, 4, 2);                                       /* 5 % 3 = 2 */
    CHECK(cond == 2);
    REPLY(42, 0, 4, 0);
    CHECK(fm1_session_fill_set(0, 4, 3, &cond, T) == ESP_OK && cond == 0);   /* 3 → NORM */
    TX_IS(42, 0, 4, 0);
    poison(&cond, sizeof cond);
    REPLY(42, 1, 4, 2);                                       /* track 回显不符 */
    CHECK(fm1_session_fill_set(0, 4, 1, &cond, T) == ESP_ERR_INVALID_RESPONSE && untouched(&cond, sizeof cond));
    CHECK(fm1_session_fill_set(4, 4, 1, &cond, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_fill_set(0, 4, 1, NULL, T) == ESP_ERR_INVALID_ARG);
}

static void test_live(void)
{
    uint8_t args[15];

    poison(&g_live, sizeof g_live);
    live_reply(0);
    CHECK(fm1_session_live_status(&g_live, T) == ESP_OK);
    TX_IS(77, 0);                                             /* 只发 op 0 一个字节：只读 */
    CHECK(g_live.op == 0);
    check_live();

    poison(&g_live, sizeof g_live);
    live_reply(8);
    CHECK(fm1_session_live(8, (uint8_t[]){1, 0, 1}, 3, &g_live, T) == ESP_OK);
    TX_IS(77, 8, 1, 0, 1);
    CHECK(g_live.op == 8);
    check_live();

    poison(&g_live, sizeof g_live);
    live_reply(12);
    CHECK(fm1_session_live(12, (uint8_t[]){3, 15, 7}, 3, &g_live, T) == ESP_OK && g_live.op == 12);
    TX_IS(77, 12, 3, 15, 7);
    for (size_t i = 0; i < 15; i++) args[i] = (uint8_t)(i + 1);
    poison(&g_live, sizeof g_live);
    live_reply(9);
    CHECK(fm1_session_live(9, args, 15, &g_live, T) == ESP_OK);   /* 上限 15 个参数 */
    TX_ARGC(77, 16);
    CHECK(g_tx.args[15] == 15);

    poison(&g_live, sizeof g_live);
    live_reply(1);
    CHECK(fm1_session_live(8, (uint8_t[]){1, 0, 1}, 3, &g_live, T) == ESP_ERR_INVALID_RESPONSE);   /* op 回显不符 */
    CHECK(untouched(&g_live, sizeof g_live));
    CHECK(fm1_session_live(9, args, 16, &g_live, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_live(2, NULL, 1, &g_live, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_live(0, NULL, 0, NULL, T) == ESP_ERR_INVALID_ARG);
    TX_IS(77, 8, 1, 0, 1);                                    /* 参数非法的三次都没发帧：最近请求帧仍是上一条 */

    /* live_key 是 op 2 的包装 */
    poison(&g_live, sizeof g_live);
    live_reply(2);
    CHECK(fm1_session_live_key(5, 3, 1, &g_live, T) == ESP_OK && g_live.op == 2);
    TX_IS(77, 2, 5, 3, 1);
    check_live();
    live_reply(2);
    CHECK(fm1_session_live_key(5, 3, 0, &g_live, T) == ESP_OK);
    TX_IS(77, 2, 5, 3, 0);
    live_reply(2);
    CHECK(fm1_session_live_key(0x80, 3, 1, &g_live, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_live_key(5, 3, 2, &g_live, T) == ESP_ERR_INVALID_ARG);
    TX_IS(77, 2, 5, 3, 0);                                    /* 参数非法的两次都没发帧 */

    live_reply(1);
    CHECK(fm1_session_live(0, NULL, 0, &g_live, T) == ESP_ERR_INVALID_RESPONSE);
    {
        uint8_t a[49];                                        /* 早期 32 字节测试版固件：长度不足 */
        memset(a, 0x7F, sizeof a);
        reply_n(77, a, sizeof a);
    }
    exp_timeout(true);
    CHECK(fm1_session_live_status(&g_live, T) == ESP_ERR_TIMEOUT);
}

static void test_bk(void)
{
    edp_bk_t b;
    uint8_t rc;
    uint8_t data[36], wire[42], good[51];

    /* LIST：2 个对象（1 = 设置 88 字节、6 = 预置银行） */
    poison(&b, sizeof b);
    {
        uint8_t r[24];
        memset(r, 0, sizeof r);
        r[0] = 0;
        r[1] = 2;
        r[2] = 1; r[3] = 88;
        edp_u35_enc(0xDEADBEEFu, r + 8);
        r[13] = 6;
        edp_u35_enc(1234u, r + 14);
        edp_u35_enc(0x0BADF00Du, r + 19);
        reply_n(34, r, sizeof r);
    }
    CHECK(fm1_session_bk_list(&b, T) == ESP_OK);
    TX_ARGC(34, 0);
    CHECK(b.cmd == 34 && b.list.rc == 0 && b.list.count == 2);
    CHECK(b.list.obj[0].id == 1 && b.list.obj[0].len == 88 && b.list.obj[0].crc == 0xDEADBEEFu);
    CHECK(b.list.obj[1].id == 6 && b.list.obj[1].len == 1234 && b.list.obj[1].crc == 0x0BADF00Du);
    poison(&b, sizeof b);
    REPLY(34, 4);                                             /* 无 flash 的设备只回 rc */
    exp_timeout(true);
    CHECK(fm1_session_bk_list(&b, T) == ESP_ERR_TIMEOUT && untouched(&b, sizeof b));
    REPLY(34, 0, 17);                                         /* 超过 16 项 */
    CHECK(fm1_session_bk_list(&b, T) == ESP_ERR_INVALID_RESPONSE && untouched(&b, sizeof b));
    CHECK(fm1_session_bk_list(NULL, T) == ESP_ERR_INVALID_ARG);

    /* GET：对象 1、偏移 48、36 字节（歌曲顺序） */
    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 7 + 1);
    CHECK(edp_pack7_pack(data, sizeof data, wire, sizeof wire) == 42);
    poison(&b, sizeof b);
    {
        const uint8_t head[] = {1, 0, 48, 0, 0, 0, 0, 36, 0};
        memcpy(good, head, sizeof head);
        memcpy(good + 9, wire, 42);
        reply_n(35, good, sizeof good);
    }
    CHECK(fm1_session_bk_get(1, 48, 36, &b, T) == ESP_OK);
    TX_IS(35, 1, 48, 0, 0, 0, 0, 36, 0);
    CHECK(b.cmd == 35 && b.get.id == 1 && b.get.rc == 0 && b.get.off == 48 && b.get.count == 36);
    CHECK(b.get.data_len == 36 && memcmp(b.get.data, data, 36) == 0);
    poison(&b, sizeof b);
    REPLY(35, 1, 5, 48, 0, 0, 0, 0, 0, 0);                    /* rc 5：快照没了（先 LIST）——仍是传输成功 */
    CHECK(fm1_session_bk_get(1, 48, 36, &b, T) == ESP_OK && b.get.rc == 5 && b.get.count == 0 && b.get.data_len == 0);
    poison(&b, sizeof b);
    {   /* 偏移回显不符：其余内容（rc 0 + 36 字节数据）都齐全，只有回显的偏移不对 */
        static uint8_t r[51];
        memcpy(r, good, sizeof r);
        r[2] = 49;
        reply_n(35, r, sizeof r);
    }
    CHECK(fm1_session_bk_get(1, 48, 36, &b, T) == ESP_ERR_INVALID_RESPONSE && untouched(&b, sizeof b));
    REPLY(35, 2, 0, 48, 0, 0, 0, 0, 36, 0);                   /* 对象号回显不符 */
    CHECK(fm1_session_bk_get(1, 48, 36, &b, T) == ESP_ERR_INVALID_RESPONSE && untouched(&b, sizeof b));
    CHECK(fm1_session_bk_get(1, 48, 0, &b, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_bk_get(1, 48, 257, &b, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_bk_get(1, 48, 36, NULL, T) == ESP_ERR_INVALID_ARG);
    TX_IS(35, 1, 48, 0, 0, 0, 0, 36, 0);                      /* 参数非法的三次都没发帧：最近请求帧仍是上一条（回显不符的是回复） */

    /* PUT begin → data → commit：三段的回复都是 op, id, rc */
    poison(&rc, sizeof rc);
    REPLY(36, 0, 1, 0);
    CHECK(fm1_session_bk_put_begin(1, 88, 0x12345678u, &rc, T) == ESP_OK && rc == 0);
    TX_IS(36, 0, 1, 88, 0, 0, 0, 0, 0x78, 0x2C, 0x51, 0x11, 0x01);   /* u35 手算 */
    REPLY(36, 0, 1, 3);
    CHECK(fm1_session_bk_put_begin(1, 88, 0x12345678u, &rc, T) == ESP_OK && rc == 3);
    poison(&rc, sizeof rc);
    REPLY(36, 1, 1, 0);                                       /* op 回显不符 */
    CHECK(fm1_session_bk_put_begin(1, 88, 0x12345678u, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));
    poison(&rc, sizeof rc);
    CHECK(fm1_session_bk_put_begin(1, 88, 0, NULL, T) == ESP_ERR_INVALID_ARG);
    CHECK(untouched(&rc, sizeof rc));

    poison(&rc, sizeof rc);
    REPLY(36, 1, 1, 0);
    CHECK(fm1_session_bk_put_data(1, 0, data, sizeof data, &rc, T) == ESP_OK && rc == 0);
    CHECK(g_tx.cmd == 36 && g_tx.argc == 49 && g_tx.args[0] == 1 && g_tx.args[1] == 1);
    {
        uint8_t back[64];
        for (int i = 2; i < 7; i++) CHECK(g_tx.args[i] == 0);
        CHECK(edp_pack7_unpack(g_tx.args + 7, 42, back, sizeof back) == 36 && memcmp(back, data, 36) == 0);
    }
    poison(&rc, sizeof rc);
    CHECK(fm1_session_bk_put_data(1, 0, data, EDP_BK_CHUNK_MAX + 1u, &rc, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_bk_put_data(1, 0, NULL, 36, &rc, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_bk_put_data(1, 0, data, 36, NULL, T) == ESP_ERR_INVALID_ARG);
    CHECK(untouched(&rc, sizeof rc) && g_tx.argc == 49);
    REPLY(36, 1, 2, 0);                                       /* 对象号回显不符 */
    CHECK(fm1_session_bk_put_data(1, 0, data, sizeof data, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));
    {   /* 满块 256 字节：参数 = 7 + 293 */
        static uint8_t big[EDP_BK_CHUNK_MAX];
        REPLY(36, 1, 1, 0);
        CHECK(fm1_session_bk_put_data(1, 0, big, sizeof big, &rc, T) == ESP_OK && rc == 0);
        CHECK(g_tx.cmd == 36 && g_tx.argc == 300);
    }

    poison(&rc, sizeof rc);
    REPLY(36, 2, 1, 3);                                       /* commit：rc 3 = 先停歌 */
    CHECK(fm1_session_bk_put_end(1, true, &rc, T) == ESP_OK && rc == 3);
    TX_IS(36, 2, 1);
    REPLY(36, 3, 1, 0);
    CHECK(fm1_session_bk_put_end(1, false, &rc, T) == ESP_OK && rc == 0);
    TX_IS(36, 3, 1);
    poison(&rc, sizeof rc);
    REPLY(36, 3, 1, 0);                                       /* commit 却回了 abort 的 op */
    CHECK(fm1_session_bk_put_end(1, true, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));
    CHECK(fm1_session_bk_put_end(1, true, NULL, T) == ESP_ERR_INVALID_ARG);
    silence();                                                /* flash 忙等：设备不回复 */
    exp_timeout(false);
    CHECK(fm1_session_bk_put_end(1, true, &rc, T) == ESP_ERR_TIMEOUT && untouched(&rc, sizeof rc));
}

static void test_smp(void)
{ /* 11..15：BEGIN/ERASE = slot→slot,rc；WRITE = slot,off 3×7,pack7→slot,off,rc；END = slot,pack7(480)→slot,rc；INFO */
    uint8_t rc, data[256], hdr[EDP_SMP_HDR_LEN], back[EDP_SMP_HDR_LEN];
    edp_smp_info_t info;

    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 3 + 0x80);
    for (size_t i = 0; i < sizeof hdr; i++) hdr[i] = (uint8_t)(i * 5 + 0x81);

    poison(&rc, sizeof rc);
    REPLY(11, 2, 0);
    CHECK(fm1_session_smp_begin(2, &rc, T) == ESP_OK && rc == 0);
    TX_IS(11, 2);
    poison(&rc, sizeof rc);
    REPLY(11, 3, 1);                                          /* 槽号回显不符 */
    CHECK(fm1_session_smp_begin(2, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));
    CHECK(fm1_session_smp_begin(4, &rc, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_smp_begin(2, NULL, T) == ESP_ERR_INVALID_ARG);

    poison(&rc, sizeof rc);
    REPLY(12, 2, 0, 4, 0, 3);                                 /* off 512、rc 3 = write */
    CHECK(fm1_session_smp_write(2, 512, data, sizeof data, &rc, T) == ESP_OK && rc == 3);
    CHECK(g_tx.cmd == 12 && g_tx.argc == 297 && g_tx.args[0] == 2 && g_tx.args[1] == 0 && g_tx.args[2] == 4 &&
          g_tx.args[3] == 0);
    CHECK(edp_pack7_unpack(g_tx.args + 4, 293, back, sizeof back) == sizeof data && memcmp(back, data, sizeof data) == 0);
    poison(&rc, sizeof rc);
    REPLY(12, 2, 0, 5, 0, 0);                                 /* 偏移回显不符（640） */
    CHECK(fm1_session_smp_write(2, 512, data, sizeof data, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));
    REPLY(12, 3, 0, 4, 0, 0);                                 /* 槽号回显不符 */
    CHECK(fm1_session_smp_write(2, 512, data, sizeof data, &rc, T) == ESP_ERR_INVALID_RESPONSE);
    CHECK(fm1_session_smp_write(4, 512, data, 1, &rc, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_smp_write(2, 513, data, 1, &rc, T) == ESP_ERR_INVALID_ARG);
    CHECK(fm1_session_smp_write(2, 512, data, 257, &rc, T) == ESP_ERR_INVALID_ARG);

    poison(&rc, sizeof rc);
    REPLY(13, 1, 5);
    CHECK(fm1_session_smp_end(1, hdr, &rc, T) == ESP_OK && rc == 5);
    CHECK(g_tx.cmd == 13 && g_tx.argc == 550 && g_tx.args[0] == 1);
    CHECK(edp_pack7_unpack(g_tx.args + 1, 549, back, sizeof back) == EDP_SMP_HDR_LEN &&
          memcmp(back, hdr, EDP_SMP_HDR_LEN) == 0);
    poison(&rc, sizeof rc);
    REPLY(13, 2, 0);                                          /* 槽号回显不符 */
    CHECK(fm1_session_smp_end(1, hdr, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));

    REPLY(14, 0, 1);
    CHECK(fm1_session_smp_erase(0, &rc, T) == ESP_OK && rc == 1);
    TX_IS(14, 0);

    /* INFO：4 槽，slot 0 = 3 zones "KICK" 12 KiB，其余空 */
    {
        uint8_t a[32];
        size_t n = 0;
        a[n++] = 4; a[n++] = 80;
        a[n++] = 3; memcpy(a + n, "KICK", 4); n += 4; a[n++] = 0; a[n++] = 12;
        for (int k = 1; k < 4; k++) { a[n++] = 0; a[n++] = 0; a[n++] = 0; }
        reply_n(15, a, n);
    }
    poison(&info, sizeof info);
    CHECK(fm1_session_smp_info(&info, T) == ESP_OK && info.slots == 4 && info.slot_kib == 80);
    CHECK(info.slot[0].zones == 3 && strcmp(info.slot[0].name, "KICK") == 0 && info.slot[0].data_kib == 12);
    CHECK(info.slot[1].zones == 0 && info.slot[1].name[0] == 0);
    TX_ARGC(15, 0);
    poison(&info, sizeof info);
    REPLY(15, 4, 80, 3);                                      /* 截断：slot 0 少了名字与 data KiB */
    CHECK(fm1_session_smp_info(&info, T) == ESP_ERR_INVALID_RESPONSE && untouched(&info, sizeof info));
    CHECK(fm1_session_smp_info(NULL, T) == ESP_ERR_INVALID_ARG);
}

static void test_fm6(void)
{ /* 5E-4 Task 18：68 GET = target,index → target,index,rc,[128B]；69 PUT = target,index,128B；
   * 70 LIST = 无参；71 ERASE = index。128B 记录原样（全 7-bit、不 pack7）。 */
    uint8_t packed[EDP_FM6_PACKED], reply[3 + EDP_FM6_PACKED], rc;
    edp_fm6_get_t get;
    edp_fm6_list_t list;

    for (size_t i = 0; i < sizeof packed; i++) packed[i] = (uint8_t)((i * 5 + 3) & 0x7F);

    poison(&get, sizeof get);
    reply[0] = EDP_FM6_TARGET_BANK;
    reply[1] = 5;
    reply[2] = 0;
    memcpy(reply + 3, packed, EDP_FM6_PACKED);
    reply_n(EDP_CMD_FM6_GET, reply, sizeof reply);
    CHECK(fm1_session_fm6_get(EDP_FM6_TARGET_BANK, 5, &get, T) == ESP_OK && get.target == 1 && get.index == 5 &&
          get.rc == 0 && get.has_patch && memcmp(get.patch, packed, EDP_FM6_PACKED) == 0);
    TX_IS(EDP_CMD_FM6_GET, 1, 5);
    CHECK(fm1_session_fm6_get(0, 3, &get, T) == ESP_ERR_INVALID_ARG); /* 鼓轨没有 patch */
    CHECK(fm1_session_fm6_get(3, 0, &get, T) == ESP_ERR_INVALID_ARG && fm1_session_fm6_get(0, 0, NULL, T) == ESP_ERR_INVALID_ARG);

    /* rc ≠ 0：回复只有三项（合法） */
    poison(&get, sizeof get);
    REPLY(EDP_CMD_FM6_GET, 1, 4, 2);
    CHECK(fm1_session_fm6_get(1, 4, &get, T) == ESP_OK && get.rc == 2 && !get.has_patch);
    /* rc 0 但负载缺失 ⇒ 解析失败（出参不动） */
    poison(&get, sizeof get);
    REPLY(EDP_CMD_FM6_GET, 1, 4, 0);
    CHECK(fm1_session_fm6_get(1, 4, &get, T) == ESP_ERR_INVALID_RESPONSE && untouched(&get, sizeof get));

    poison(&rc, sizeof rc);
    REPLY(EDP_CMD_FM6_PUT, 1, 4, 0);
    CHECK(fm1_session_fm6_put(1, 4, packed, &rc, T) == ESP_OK && rc == 0);
    CHECK(g_tx.cmd == EDP_CMD_FM6_PUT && g_tx.argc == 2u + EDP_FM6_PACKED && g_tx.args[0] == 1 &&
          g_tx.args[1] == 4 && memcmp(g_tx.args + 2, packed, EDP_FM6_PACKED) == 0);
    poison(&rc, sizeof rc);
    REPLY(EDP_CMD_FM6_PUT, 1, 5, 3); /* index 回显不符 */
    CHECK(fm1_session_fm6_put(1, 4, packed, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));
    CHECK(fm1_session_fm6_put(1, 27, packed, &rc, T) == ESP_ERR_INVALID_ARG);
    packed[0] = 0x80;
    CHECK(fm1_session_fm6_put(1, 4, packed, &rc, T) == ESP_ERR_INVALID_ARG);
    packed[0] = 0;

    /* LIST：factory 8 / bank 27，首个工厂名 "F1"、银行 0 空、银行 1 "MINE" */
    {
        uint8_t a[2 + EDP_FM6_FACTORY_SLOTS * 4 + EDP_FM6_BANK_SLOTS * 6];
        size_t n = 0;
        a[n++] = EDP_FM6_FACTORY_SLOTS;
        a[n++] = EDP_FM6_BANK_SLOTS;
        for (unsigned k = 0; k < EDP_FM6_FACTORY_SLOTS; k++) {
            a[n++] = 1;
            a[n++] = 'F';
            a[n++] = (uint8_t)('1' + k);
            a[n++] = 0;
        }
        for (unsigned k = 0; k < EDP_FM6_BANK_SLOTS; k++) {
            if (k == 0) {
                a[n++] = 0;
            } else if (k == 1) {
                a[n++] = 1;
                memcpy(a + n, "MINE", 4);
                n += 4;
                a[n++] = 0;
            } else {
                a[n++] = 1;
                a[n++] = 'B';
                a[n++] = 0;
            }
        }
        poison(&list, sizeof list);
        reply_n(EDP_CMD_FM6_LIST, a, n);
        CHECK(fm1_session_fm6_list(&list, T) == ESP_OK && list.factory == 8 && list.bank == 27 &&
              strcmp(list.slot[0].name, "F1") == 0 && !list.slot[EDP_FM6_FACTORY_SLOTS].used &&
              strcmp(list.slot[EDP_FM6_FACTORY_SLOTS + 1u].name, "MINE") == 0);
        TX_ARGC(EDP_CMD_FM6_LIST, 0);
        poison(&list, sizeof list);
        REPLY(EDP_CMD_FM6_LIST, 8, 27); /* 截断：没有任何槽项 */
        CHECK(fm1_session_fm6_list(&list, T) == ESP_ERR_INVALID_RESPONSE && untouched(&list, sizeof list));
        CHECK(fm1_session_fm6_list(NULL, T) == ESP_ERR_INVALID_ARG);
    }

    poison(&rc, sizeof rc);
    REPLY(EDP_CMD_FM6_ERASE, 7, 0);
    CHECK(fm1_session_fm6_erase(7, &rc, T) == ESP_OK && rc == 0);
    TX_IS(EDP_CMD_FM6_ERASE, 7);
    poison(&rc, sizeof rc);
    REPLY(EDP_CMD_FM6_ERASE, 8, 1);
    CHECK(fm1_session_fm6_erase(7, &rc, T) == ESP_ERR_INVALID_RESPONSE && untouched(&rc, sizeof rc));
    CHECK(fm1_session_fm6_erase(27, &rc, T) == ESP_ERR_INVALID_ARG && fm1_session_fm6_erase(0, NULL, T) == ESP_ERR_INVALID_ARG);
}

static void test_legacy_frames(void)
{
    int16_t v;
    uint8_t sel, re, rp, r;
    edp_track_mix_t mix;
    uint32_t us;

    REPLY(2, 0, 5, 100, 64);                                 /* v14：100 → 64 40 */
    CHECK(fm1_session_get(0, 5, &v, T) == ESP_OK && v == 100);
    TX_IS(2, 0, 5);
    REPLY(3, 1, 3, 123, 63);
    CHECK(fm1_session_set(1, 3, -5, &v, T) == ESP_OK && v == -5);
    TX_IS(3, 1, 3, 123, 63);
    REPLY(3, 0, 3, 123, 63);
    CHECK(fm1_session_set(1, 3, -5, &v, T) == ESP_ERR_INVALID_RESPONSE);
    REPLY(22, 3);
    CHECK(fm1_session_watch(3, &r, T) == ESP_OK && r == 3);
    TX_IS(22, 3);
    REPLY(31, 2, 7, 0x2C, 0x42);                             /* v14：300 → 2C 42 */
    CHECK(fm1_session_track_param(2, 7, 300, &v, T) == ESP_OK && v == 300);
    TX_IS(31, 2, 7, 0x2C, 0x42);
    {
        uint8_t a[23];
        memset(a, 0, sizeof a);
        a[0] = 1; a[1] = 4;
        reply_n(27, a, sizeof a);
    }
    CHECK(fm1_session_track(1, &sel, T) == ESP_OK && sel == 1);
    TX_IS(27, 1);
    REPLY(28, 3, 100, 64, 1);
    CHECK(fm1_session_track_mix_get(3, &mix, T) == ESP_OK && mix.level == 100 && mix.mute == 1);
    TX_IS(28, 3);
    REPLY(28, 3, 123, 63, 1);
    CHECK(fm1_session_track_mix_set(3, -5, 1, &mix, T) == ESP_OK && mix.level == -5 && mix.track == 3);
    TX_IS(28, 3, 123, 63, 1);
    REPLY(28, 3, 123, 63, 0);
    CHECK(fm1_session_track_mix_set(3, -5, 1, &mix, T) == ESP_ERR_INVALID_RESPONSE);   /* mute 回显不符 */
    REPLY(8, 2, 3);
    CHECK(fm1_session_preset(2, 7, &re, &rp, T) == ESP_OK && re == 2 && rp == 3);   /* 回绕只会变小 */
    TX_IS(8, 2, 7);
    REPLY(8, 3, 7);
    CHECK(fm1_session_preset(2, 7, &re, &rp, T) == ESP_ERR_INVALID_RESPONSE);
    REPLY(25, 0);
    CHECK(fm1_session_ping(&us, T) == ESP_OK && us == 1500);
    TX_ARGC(25, 0);
}

static void test_stats(void)
{
    fm1_session_stats_t s;
    fm1_session_stats(&s);
    CHECK(s.timeouts == g_exp_timeouts && s.stray == g_exp_stray);
    if (s.timeouts != g_exp_timeouts || s.stray != g_exp_stray) {
        printf("  timeouts %u (want %u)  stray %u (want %u)\n", (unsigned)s.timeouts, g_exp_timeouts, (unsigned)s.stray, g_exp_stray);
    }
    CHECK(s.pings == 1);
}

int main(void)
{
    run("not_started", test_not_started);
    run("track_step_get", test_track_step_get);
    run("track_step_echo", test_track_step_echo);
    run("track_step_set", test_track_step_set);
    run("drum_step", test_drum_step);
    run("lock", test_lock);
    run("micro", test_micro);
    run("fill", test_fill);
    run("live", test_live);
    run("bk", test_bk);
    run("smp", test_smp);
    run("fm6", test_fm6);
    run("legacy_frames", test_legacy_frames);
    run("stats", test_stats);
    printf("%s: %d passed, %d failed\n", g_failures ? "FM1 SESSION TEST FAILED" : "fm1_session test", g_passed, g_failures);
    return g_failures ? 1 : 0;
}
