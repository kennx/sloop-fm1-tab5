/*
 * sloop-fm1-tab5 — 应用入口（阶段 1 bring-up + 阶段 2 引擎 + 阶段 3 UI）
 *
 * 阶段 1 平台 bring-up 已落地（2026-11-19，机器侧门禁全绿）：MIPI-DSI 显示与
 * 测试图（display.c）、console SCR/KB/AUD/ENG 命令（console.c，AGENTS §5.3）、
 * Tab5 Keyboard 驱动（components/tab5_keyboard，I2C 0x6D @ G0/G1 + INT G50，
 * FW 0x01）、ES8388 扬声器正弦自检（audio_tone.c，44.1kHz/2ch/16bit）。
 * 键盘全矩阵/触摸校准/听音为人工验证项（docs/dev/verification-log.md）。
 * 阶段 2 已接入 sloop_core 同源自测组合 TU、RAM 存储与 ES8388 引擎音频流
 * （阶段 3 起开机即启流，ENG AUDIO ON|OFF 可停启，DI-8）。
 * 阶段 3 起 sloop_ui（LVGL 页面框架；P4-B 5 组 / 11 页，P4-C Task 11 起 6 组 / 12 页，
 * P4-D Task 8 起 7 组 / 14 页）在引擎/状态层就绪后接管屏幕；启动失败
 * 回退 bring-up 测试图（app_display_draw_test_pattern）并记 ERROR。
 */
#include "audio_tone.h"
#include "console.h"
#include "display.h"
#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "fm1_ctrl_task.h"
#include "fm1_state_task.h"
#include "fm1_sync.h"
#include "fm1_session.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sloop_core.h"
#include "sloop_fs.h"
#include "sloop_hal.h"
#include "sloop_patterns.h"
#include "sloop_sample.h"
#include "sloop_state.h"
#include "sloop_ui.h"
#include "sys_selftest.h"
#include "tab5_keyboard.h"
#include "app_audio.h"
#include "rtc_clock.h"
#include "sloop_rec.h"
#include "usb_fm1.h"

#include <stdatomic.h>
#include <string.h>

static const char *TAG = "sloop_tab5";

/* 回执回灌（DI-80，5D-0 Task 4）：fm1_ctrl 内核在队头弹出时按队列顺序回调（固件里跑在 fm1_ctrl 工作壳任务、持它
 * 的互斥量；SYNC FLUSH 时在控制台任务）。成功 ⇒ 设备值写回快照：参数 / 全局经 fm1_state_task_mutate（fm1_sync_result），
 * 步类写进步数据区（fm1_sync_result_steps）；失败（重试耗尽 / 断连 / flush）⇒ 计数，参数类的乐观值留着等 push / 重载，
 * 步类写另请求重读该步（乐观值不得留作下一次整步写的底）。
 * 为什么按序就够：内核只在队头弹出时回调，被合并掉的 SET 从没进过队列、没有回执 ⇒ 最后一份回执对应最后一次入队的
 * 编辑，快照收敛到设备最新值；中间的回执可能短暂盖掉更晚编辑的乐观值，但那正是设备此刻的值。执行端先入队后写
 * 乐观值（输入任务优先级高于工作壳），所以不存在「回执先于自己的乐观值」。
 * 锁序：只按 fm1_ctrl 互斥量 → fm1_state 互斥量进入，反向没有路径（fm1_state 工作壳会入队 BK，但入队前释放自己的
 * 互斥量）；对 sloop_state 的
 * 互斥量则**只出不进**——执行端入队按 state → fm1_ctrl 进入，所以回调里取状态锁会成环。回调里不得阻塞、不得再入队、
 * 不得回调 sloop_state 的写入口：锁写的设备侧结果只存进 s_lock_rc_status（原子），由 link_provider 每拍在状态锁内
 * 经 state_link_t.seq_status_rc 交付给状态层。s_results_* 是诊断计数（SYNC STATS 的 results_ok / results_fail）。 */
static _Atomic uint32_t s_results_ok, s_results_fail;
static _Atomic uint8_t s_lock_rc_status; /* 锁写回执的 seq_status（0 = 没有；link_provider 取走） */

typedef struct {
    const sync_req_t *req;
    const fm1_result_t *res;
    fm1_sync_res_t steps; /* 步类回执的结果 */
} fm1_result_ctx_t;

static void feedback_state(fm1_state_t *snap, void *user)
{
    const fm1_result_ctx_t *ctx = user;

    fm1_sync_result(snap, ctx->req, ctx->res);
}

static void feedback_steps(fm1_state_steps_t *steps, void *user)
{
    fm1_result_ctx_t *ctx = user;

    ctx->steps = fm1_sync_result_steps(steps, ctx->req, ctx->res);
}

static void on_sync_result(const sync_req_t *req, const fm1_result_t *res, void *user)
{
    fm1_result_ctx_t ctx = {.req = req, .res = res, .steps = FM1_SYNC_RES_NONE};

    (void)user;
    fm1_state_task_song_result(req, res);
    if (!res->ok) {
        atomic_fetch_add(&s_results_fail, 1);
        /* 步类写没落地（重试耗尽 / 断连 / flush）：重读这一步（顺带 extras），乐观值不得留作下一次整步写的底 */
        if ((req->flags & SYNC_REQ_WRITE) != 0 &&
            (req->kind == SYNC_REQ_STEP || req->kind == SYNC_REQ_DRUM_STEP ||
             req->kind == SYNC_REQ_MICRO || req->kind == SYNC_REQ_FILL)) {
            fm1_state_task_step_refresh((uint8_t)req->id);
        }
        return;
    }
    atomic_fetch_add(&s_results_ok, 1);
    (void)fm1_state_task_mutate(feedback_state, &ctx);
    (void)fm1_state_task_steps_mutate(feedback_steps, &ctx);
    if (ctx.steps == FM1_SYNC_RES_EXTRAS) fm1_state_task_steps_refresh_extras();
    if (req->kind == SYNC_REQ_TRACK) fm1_state_task_sel_echo(res->byte); /* 步数据按设备回显的选中轨重读 */
    /* 5D-1a：锁写的设备侧结果（ADR-014 A.8）——rc 3 无空槽 ⇒ FULL、2 参数不可锁 ⇒ INVALID、0 ⇒ OK；受理时写的是 OK。
     * 这里持 fm1_ctrl 的互斥量、不得取状态锁：只存原子槽，下一拍 link_provider 交付 */
    if (req->kind == SYNC_REQ_LOCK && (req->flags & SYNC_REQ_WRITE) != 0) {
        atomic_store(&s_lock_rc_status, fm1_sync_lock_rc_status(res->byte));
    }
}

void app_fm1_feedback_stats(uint32_t *ok, uint32_t *fail)
{
    *ok = atomic_load(&s_results_ok);
    *fail = atomic_load(&s_results_fail);
}

/* 5B-3：FM-1 链路投影的只读提供者（规格 §3.1）。三个接口都是 spinlock 保护的结构体拷贝
 * （无阻塞），由状态层每拍 sync 在状态锁内调用；这里整结构体写入（先清零），valid 由状态层
 * 置位。5D-1a 起还经 seq_status_rc 交付锁写回执的状态（见 on_sync_result 的锁序说明）。
 * product/version 定长拷贝并强制结尾 NUL（不依赖来源是否终止）。
 * INFO 字段（version/nengines/p_count/g_count/nstep/pe0/ntrk/proto）只在 info.valid 时拷入：
 * fm1_session 在拆链时只清 valid、保留旧值，投影必须像 `FM1 INFO` 一样表示「INFO 此刻有效」。 */
/* usb_fm1 的链路事件（fm1_cli 任务上下文）：事务层与设备快照工作壳都要看 */
static void on_link(bool present, void *user)
{
    fm1_session_on_link(present, user);
    fm1_state_task_on_link(present);
}

static EXT_RAM_BSS_ATTR fm1_state_t s_link_snap; /* link_provider 的快照副本（状态锁内串行） */
static void link_provider(state_link_t *out)
{
    usb_fm1_status_t st;
    fm1_info_t info;
    fm1_session_stats_t stats;
    usb_fm1_get_status(&st);
    fm1_session_info_cached(&info);
    fm1_session_stats(&stats);

    memset(out, 0, sizeof *out);
    out->host_ok = st.host_ok;
    out->link = st.link;
    out->vid = st.vid;
    out->pid = st.pid;
    memcpy(out->product, st.product, sizeof out->product);
    out->product[sizeof out->product - 1] = '\0';
    out->midi_interface = st.midi_interface;
    out->ep_in = st.ep_in;
    out->ep_out = st.ep_out;
    out->rx_frames = st.rx_frames;
    out->tx_frames = st.tx_frames;
    out->rx_drops = st.rx_drops;
    out->open_fail = st.open_fail;
    out->info_valid = info.valid;
    if (info.valid) {
        memcpy(out->version, info.version, sizeof out->version);
        out->version[sizeof out->version - 1] = '\0';
        out->nengines = info.nengines;
        out->p_count = info.p_count;
        out->g_count = info.g_count;
        out->nstep = info.nstep;
        out->pe0 = info.pe0;
        out->ntrk = info.ntrk;
        out->proto = info.proto;
    }
    out->pings = stats.pings;
    out->timeouts = stats.timeouts;
    out->stray = stats.stray;
    out->events_total = stats.total;
    out->watch_on = stats.watch_on;
    /* 5C-3：执行端投影（设备快照 + 同步请求队列）。两个工作壳都只做内存读、持锁极短；
     * 任一未启动 ⇒ 对应字段保持清零（Device 页显示 0 / stale）。快照副本放 PSRAM 静态区：provider 在
     * 状态锁内运行（串行），而调用它的 LVGL 任务栈放不下 ≈0.8KB 的临时副本。 */
    out->snap_stale = true;
    if (fm1_state_task_copy(&s_link_snap)) {
        out->snap_valid = s_link_snap.valid;
        out->snap_stale = s_link_snap.stale;
    }
    fm1_ctrl_stats_t ctrl;
    size_t queue_len = 0;
    if (fm1_ctrl_task_stats(&ctrl, &queue_len) == ESP_OK) {
        out->queue_len = (uint32_t)queue_len;
        out->enqueued = ctrl.enqueued;
        out->acked = ctrl.acked;
        out->timed_out = ctrl.timed_out;
        out->dropped = ctrl.dropped;
        out->dropped_on_disconnect = ctrl.dropped_on_disconnect;
    }
    /* 锁写回执的设备侧结果：状态层在 provider 返回后写进 seq_status 并清零（每拍一次，回调到交付 ≤ 1 拍） */
    out->seq_status_rc = atomic_exchange(&s_lock_rc_status, 0u);
}

/* 5E-2 Task 8：媒体投影 provider（状态锁内每拍调用）。只读 sample_job_status 的临界区副本；
 * 5E-6 Task 28 追加录音/UAC 投影（sloop_rec_state）。 */
static void media_provider(app_media_t *out, void *arg)
{
    (void)arg;
    sloop_sample_job_stat_t st;
    sample_job_status(&st);
    memset(out, 0, sizeof *out);
    out->sample_job.state = st.state;
    out->sample_job.slot = st.slot;
    out->sample_job.kind = st.kind;
    out->sample_job.pct = st.pct;
    memcpy(out->sample_job.msg, st.msg, sizeof out->sample_job.msg);
    out->sample_job.msg[sizeof out->sample_job.msg - 1] = '\0';

    sloop_rec_state_t rec;
    sloop_rec_state(&rec);
    out->rec.uac = rec.uac;
    out->rec.rate = rec.rate;
    out->rec.channels = rec.channels;
    out->rec.bits = rec.bits;
    out->rec.monitoring = rec.monitoring;
    out->rec.recording = rec.recording;
    out->rec.frames = rec.frames;
    out->rec.bytes = rec.bytes;
    out->rec.under = rec.under;
    out->rec.over = rec.over;
    out->rec.xrun = rec.xrun;
    out->rec.lock = rec.lock;
    out->rec.peak[0] = rec.peak[0];
    out->rec.peak[1] = rec.peak[1];
    out->rec.gr_db = rec.gr_db;
    out->rec.clip = rec.clip;
    out->rec.date = rec.date;
    if (rec.file != NULL) {
        snprintf(out->rec.file, sizeof out->rec.file, "%s", rec.file);
    }
}

/* ADR-015 §5：模式切换的音频钩子。进 COMPANION 在本地静音之后开监听；回 LOCAL 在解除
 * 静音之前关监听。sloop_rec_monitor 非阻塞（环预填在音频任务里做），故可在状态锁内调用。 */
static void mode_audio_hook(app_mode_t to, void *arg)
{
    (void)arg;
    const esp_err_t err = sloop_rec_monitor(to == APP_MODE_COMPANION);
    if (err != ESP_OK && to == APP_MODE_COMPANION) {
        ESP_LOGW(TAG, "联动模式开监听失败: %s", esp_err_to_name(err));
    }
}

/* 5E-2 Task 8：LOCAL 采样导入执行端（路径已在状态层拷成栈缓冲）。只入队异步 job；
 * 解码/组装/写槽由调用方在 state_apply 返回后 pump（console / LVGL tick）。 */
static bool sample_import_exec(uint8_t slot, uint8_t kind, const char *path, void *user)
{
    (void)user;
    return sample_job_import(slot, kind, path);
}

static EXT_RAM_BSS_ATTR fm1_state_t s_exec_snap;
static EXT_RAM_BSS_ATTR sync_req_t s_exec_reqs[APP_STATE_PARAM_BATCH_MAX];
/* 5D-1a：步编辑的工作区（都只在状态锁内、本执行端里用）*/
static EXT_RAM_BSS_ATTR fm1_state_steps_data_t s_exec_steps; /* 该轨「当前步数据」的副本（步数据区，或 Late 草稿）*/
static EXT_RAM_BSS_ATTR fm1_state_steps_data_t s_exec_draft; /* SEND 的草稿副本：64 条写请求的载荷指向它（入队即拷走）*/
static EXT_RAM_BSS_ATTR fm1_sync_step_t s_exec_step;         /* 单条步写的载荷 */
static EXT_RAM_BSS_ATTR edp_step_t s_exec_step_batch[EDP_NSTEP_MAX]; /* 整步写：每条变化步一个载荷 */

static void executor_optimistic(fm1_state_t *snap, void *user)
{
    fm1_sync_optimistic(snap, user);
}

/* 步数据区的乐观更新（入队成功后）：请求里的值当作回显回灌 */
static void feedback_optimistic(fm1_state_steps_t *steps, void *user)
{
    (void)fm1_sync_optimistic_steps(steps, user);
}

/* 一组步类请求（SEND / CLEAR）逐条乐观回灌 */
static void feedback_bulk(fm1_state_steps_t *steps, void *user)
{
    const size_t n = *(const size_t *)user;

    for (size_t i = 0; i < n; i++) (void)fm1_sync_optimistic_steps(steps, &s_exec_reqs[i]);
}

static uint8_t step_cmd_track(const edit_cmd_t *cmd)
{
    if (cmd->type == CMD_DRUM_STEP_WRITE) return FM1_STATE_TRK_DRUM;
    if (cmd->type == CMD_STEP_EDIT) {
        const sloop_step_edit_t *e = cmd->p;
        return e != NULL ? e->track : (uint8_t)FM1_STATE_NTRK;
    }
    return (uint8_t)cmd->a;
}

/* 步编辑（TOGGLE_STEP / ERASE_NOTE / STEP_EDIT / DRUM_STEP_WRITE）：读-改-写以**设备步**为底（步数据区，或 Late
 * 草稿——view 给页面的也是它）。Now：一条写请求入队 + 乐观；Late：只写草稿、不入队（ADR-014 A.8）。
 * STEP_WRITE（5D-1b）是整步：整步已在命令里，**不读设备步**（下面的越界 / step_current 守卫对它不适用）。 */
static bool exec_step_edit(const edit_cmd_t *cmd)
{
    const uint8_t track = step_cmd_track(cmd);
    sync_req_t req = {0};

    if (cmd->type == CMD_STEP_WRITE) {
        /* 一个手势的变化步整批**一组**入队：fm1_ctrl_task_enqueue_group 先对整组预检（容量 + 载荷池）再入队，被拒 ⇒
         * 一条都不下发、步数据区不动（只下发半批，设备上的步数据就不是这一次手势的结果）；入队后才按载荷乐观回灌。
         * Late：逐条写草稿、不入队（同其余步编辑）。 */
        size_t n = fm1_sync_step_write_requests(cmd, s_exec_reqs, s_exec_step_batch, APP_STATE_PARAM_BATCH_MAX);

        if (n == 0) return false;
        if (fm1_state_task_late()) {
            for (size_t i = 0; i < n; i++) {
                if (!fm1_state_task_draft_put(track, s_exec_reqs[i].id, &s_exec_step_batch[i], NULL)) return false;
            }
            return true;
        }
        if (!fm1_ctrl_task_enqueue_group(s_exec_reqs, n)) return false;
        (void)fm1_state_task_steps_mutate(feedback_bulk, &n);
        return true;
    }
    if (track >= FM1_STATE_NTRK || !fm1_state_task_step_current(track, &s_exec_steps) ||
        !fm1_sync_step_xlate(cmd, &s_exec_steps, &s_exec_step, &req)) return false;
    if (fm1_state_task_late()) {
        return fm1_state_task_draft_put(track, req.id, req.kind == SYNC_REQ_STEP ? &s_exec_step.step : NULL,
                                        req.kind == SYNC_REQ_DRUM_STEP ? &s_exec_step.drum : NULL);
    }
    if (!fm1_ctrl_task_enqueue_group(&req, 1)) return false;
    return fm1_state_task_steps_mutate(feedback_optimistic, &req);
}

/* SEND：这一轨的草稿整份（nstep 条、按步号）一组入队——整组预检（容量 + 载荷池），失败则草稿原样保留；成功 ⇒
 * 步数据区按草稿乐观回灌（回执的读回值随后覆盖），再丢弃草稿（先回灌后丢：view 草稿优先，两步之间不露旧值）。 */
static bool exec_send(uint8_t track)
{
    size_t n;

    if (!fm1_state_task_draft_copy(track, &s_exec_draft)) return false;
    n = fm1_sync_send_requests(&s_exec_draft, s_exec_reqs, APP_STATE_PARAM_BATCH_MAX);
    if (n == 0 || !fm1_ctrl_task_enqueue_group(s_exec_reqs, n)) return false;
    (void)fm1_state_task_steps_mutate(feedback_bulk, &n);
    fm1_state_task_draft_drop(track);
    return true;
}

static bool exec_send_cmd(uint32_t a)
{
    uint8_t track = 0;
    const fm1_sync_send_t action = fm1_sync_send_action(a, &track); /* 0xFF（SEND ALL）先于 0x80 标签位匹配 */
    const uint8_t mask = fm1_state_task_draft_mask();

    if (action == FM1_SYNC_SEND_INVALID) return false;
    if (action == FM1_SYNC_SEND_DISCARD) { /* 重载确认对话框的 DISCARD：只丢这一轨的草稿，留在 Late */
        fm1_state_task_draft_discard(track);
        return true;
    }
    if (action == FM1_SYNC_SEND_ALL) { /* 按轨号依次各发一组：载荷池 = 四轨 × 64 块，全部轨的草稿同时装得下（池被别的
                                        * 带载荷请求占着时后面某一轨仍可能被拒 ⇒ 留着它的草稿、回 false；页面按草稿位图
                                        * 的前后对比点名剩余的轨） */
        for (uint8_t t = 0; t < FM1_STATE_NTRK; t++) {
            if ((mask & (1u << t)) != 0 && !exec_send(t)) break;
        }
        return fm1_state_task_draft_mask() == 0;
    }
    return (mask & (1u << track)) != 0 && exec_send(track);
}

/* Now / Late（控制条 LIVE / STORE）：0 Now（有草稿时不许直接切——页面先问、带草稿走对话框）、1 Late、
 * 2 丢弃全部草稿并回 Now */
static bool exec_store(uint32_t a)
{
    switch (a) {
    case 0u:
        if (fm1_state_task_draft_mask() != 0) return false;
        fm1_state_task_set_late(false);
        return true;
    case 1u:
        fm1_state_task_set_late(true);
        return true;
    case 2u:
        fm1_state_task_drafts_discard();
        return true;
    default:
        return false;
    }
}

/* 清空选中轨（Sloop Go clearPattern 的口径）：LEN 之内非空的步各一条空步写；Late 下只清草稿、不发 */
static bool exec_pattern_clear(const edit_cmd_t *cmd)
{
    uint8_t len;
    size_t n;

    if (cmd->a >= FM1_STATE_NTRK || cmd->b != SEQ_PATTERN_CLEAR) return false;
    len = s_exec_snap.live.len[cmd->a];
    if (len == 0u || len > EDP_NSTEP_MAX || !fm1_state_task_step_current((uint8_t)cmd->a, &s_exec_steps)) return false;
    if (fm1_state_task_late()) {
        (void)fm1_state_task_draft_clear((uint8_t)cmd->a, len); /* 本来就空 ⇒ 纯函数不留幻影草稿 */
        return true;
    }
    n = fm1_sync_clear_requests(&s_exec_steps, len, s_exec_reqs, APP_STATE_PARAM_BATCH_MAX);
    if (n == 0) return true; /* 本来就空：无事可做 */
    if (!fm1_ctrl_task_enqueue_group(s_exec_reqs, n)) return false;
    return fm1_state_task_steps_mutate(feedback_bulk, &n);
}

/* DSYN（COMPANION 5E-3 Task 13）：页面命令 → fm1_state 的 kit 缓存 / lane 脏集。
 * 单字段写是读-改-写：缓存 lane（22B）→ sloop_dsyn_write_field 改一个虚拟字段 → DSYN_PUT。
 * 缓存未载入（copy=false，已登记 GET）⇒ 受理失败，页面下一拍再试。 */
static bool exec_dsyn(const edit_cmd_t *cmd)
{
    sloop_dsyn_kit_t kit;
    uint8_t sound[22];
    const uint8_t k = (uint8_t)cmd->a;

    switch (cmd->type) {
    case CMD_DSYN_SET:
        if (k >= SLOOP_DSYN_KITS || cmd->b >= SLOOP_DSYN_LANES || cmd->n >= SLOOP_DSYN_FIELDS) return false;
        if (!fm1_state_task_dsyn_copy(k, &kit)) return false;
        memcpy(sound, kit.sound[cmd->b], sizeof sound);
        (void)sloop_dsyn_write_field(sound, cmd->n, (int16_t)cmd->v);
        return fm1_state_task_dsyn_set(k, (uint8_t)cmd->b, sound);
    case CMD_DSYN_CRUSH:
        if (k >= SLOOP_DSYN_KITS || !fm1_state_task_dsyn_copy(k, &kit)) return false;
        return fm1_state_task_dsyn_head(k, kit.name, (uint8_t)cmd->v, kit.src);
    case CMD_DSYN_HEAD:
        if (k >= SLOOP_DSYN_KITS || cmd->p == NULL) return false;
        {
            /* 页面给的是 NUL 结尾串；fm1_dsyn 固定拷 8 字节，先补零避免越界读。 */
            char nm[8] = {0};
            size_t len = strnlen((const char *)cmd->p, sizeof nm);
            memcpy(nm, cmd->p, len);
            return fm1_state_task_dsyn_head(k, nm, (uint8_t)cmd->b, (uint8_t)cmd->n);
        }
    case CMD_DSYN_RESET_LANE:
        /* 工厂 kit 的 lane 数据不在 COMPANION 的 4-kit 缓存里（Task 13 只缓存
         * SYN1..4）；本动作是 LOCAL-only，执行端拒绝，页面显示不可用。 */
        return false;
    case CMD_DSYN_LOAD_KIT:
        if (k >= SLOOP_DSYN_KITS || cmd->b >= SLOOP_DSYN_FACTORY_KITS) return false;
        return fm1_state_task_dsyn_factory(k, (uint8_t)cmd->b);
    case CMD_DSYN_STORE:
        return fm1_state_task_dsyn_store();
    case CMD_DSYN_AUDITION:
        return fm1_state_task_dsyn_play(k, (uint8_t)cmd->b, (uint8_t)cmd->v);
    default:
        return false;
    }
}

static bool exec_dsyn_cmd(edit_cmd_type_t type)
{
    switch (type) {
    case CMD_DSYN_SET:
    case CMD_DSYN_LOAD_KIT:
    case CMD_DSYN_STORE:
    case CMD_DSYN_AUDITION:
    case CMD_DSYN_CRUSH:
    case CMD_DSYN_HEAD:
    case CMD_DSYN_RESET_LANE: return true;
    default: return false;
    }
}

/* FM6（COMPANION 5E-4 Task 18）：155B patch 的读-改-写与整份下发。
 * CMD_FM6_SET：取该轨缓存（未读 ⇒ false，已登记 68 GET）→ sloop_fm6_write_field 改一个
 * 字段 → fm1_state_task_fm6_send(live=true)（最后一次编辑后 150 ms 由工作壳下发整 patch）。
 * Store 模式的显式 Send 由页面走 sloop_ui_fm6_send(false)（不等防抖），不经本执行端。
 * ALG（op 6 field 8）另入队一条 TRACK_PARAM P_E0 = 0：上游 FM6_PUT 不清 ALG 宏，而
 * fm6_sync 会用 P_E0 覆盖 patch 的 ALG——与 LOCAL 的同锁清宏语义等价（本地/设备各一份）。
 * CMD_BANK_PUT：选中轨的 155B patch → 银行槽（FM6_PUT target 1）；CMD_BANK_ERASE：FM6_ERASE。 */
#define EXEC_P_E0 (SLOOP_CORE_P_COUNT - 8u) /* 上游 P_E0（引擎槽起点，FM6 的 ALG 宏） */

static bool exec_fm6(const edit_cmd_t *cmd)
{
    uint8_t patch[SLOOP_FM6_PATCH_SIZE];

    switch (cmd->type) {
    case CMD_FM6_SET: {
        const uint8_t track = (uint8_t)cmd->a;
        if (track >= FM1_STATE_TRK_DRUM) return false; /* 鼓轨没有 live patch */
        if (!fm1_state_task_fm6_copy(track, patch)) return false;
        if (!sloop_fm6_write_field(patch, (uint32_t)cmd->b, (uint32_t)cmd->n, (int16_t)cmd->v)) return false;
        if (cmd->b == SLOOP_FM6_GLOBAL_OP && cmd->n == SLOOP_FM6_ALG_FIELD) {
            sync_req_t req = {.kind = SYNC_REQ_TRACK_PARAM, .scope = track, .id = (uint8_t)EXEC_P_E0,
                              .value = 0, .flags = 0};
            if (!fm1_ctrl_task_enqueue_group(&req, 1)) return false;
        }
        return fm1_state_task_fm6_send(track, patch, true);
    }
    case CMD_BANK_PUT: {
        const uint8_t track = s_exec_snap.live.sel;
        if (cmd->a >= EDP_FM6_BANK_SLOTS || track >= FM1_STATE_TRK_DRUM) return false;
        if (!fm1_state_task_fm6_copy(track, patch)) return false;
        return fm1_state_task_fm6_bank_put((uint8_t)cmd->a, patch);
    }
    case CMD_BANK_ERASE:
        return cmd->a < EDP_FM6_BANK_SLOTS && fm1_state_task_fm6_bank_erase((uint8_t)cmd->a);
    default:
        return false;
    }
}

static bool exec_fm6_cmd(edit_cmd_type_t type)
{
    return type == CMD_FM6_SET || type == CMD_BANK_PUT || type == CMD_BANK_ERASE;
}

/* state_apply 持状态锁调用：快照/请求数组放 PSRAM，避免占用 input/LVGL 栈。 */
static bool companion_executor(const edit_cmd_t *cmd, void *user)
{
    size_t n;

    (void)user;
    if (cmd->type == CMD_PLAY_BUTTON && cmd->a == 0u) return true; /* 松开沿：设备的 PLAY 键是按下触发 */
    if (exec_dsyn_cmd(cmd->type)) return exec_dsyn(cmd); /* 与快照无关：DSYN 缓存由 fm1_state 自己维护 */
    if (!fm1_state_task_copy(&s_exec_snap) || !s_exec_snap.valid || s_exec_snap.stale) return false;
    if (exec_fm6_cmd(cmd->type)) return exec_fm6(cmd); /* BANK_PUT 要快照的选中轨 */
    if (cmd->type == CMD_SONG_SET) {
        return fm1_state_task_song_request_write((const sloop_song_config_t *)cmd->p);
    }
    if (cmd->type == CMD_SEQ_STORE) return exec_store(cmd->a);
    if (cmd->type == CMD_SEQ_SEND) return exec_send_cmd(cmd->a);
    if (fm1_sync_is_step_cmd(cmd->type)) return exec_step_edit(cmd);
    if (cmd->type == CMD_PATTERN && cmd->b == SEQ_PATTERN_CLEAR) return exec_pattern_clear(cmd);
    /* CHAIN_COMMIT 与 LOCAL 同一条走带前提：停止 / SONG 播放中拒绝；不能让设备忽略的 op 9 变成页面的假成功。 */
    if (cmd->type == CMD_CHAIN_COMMIT && !fm1_sync_chain_commit_allowed(&s_exec_snap)) return false;
    /* 本地态 / 无操作（CHAIN_BEGIN、设备没有链时 CANCEL 与 n = 0 的 COMMIT、与设备现行模式相同的 SONG_MODE）：不发请求、
     * 即受理；有链时 CANCEL / n = 0 的 COMMIT 由下面的 xlate 发一条 op 9 [9, 0] 停链 */
    if (fm1_sync_accepted_silent(cmd, &s_exec_snap)) return true;
    if (cmd->type == CMD_CHAIN_COMMIT && cmd->n != 0u) { /* LIVE op 9：参数放不进 arg[3] ⇒ 载荷（入队即拷走）*/
        static EXT_RAM_BSS_ATTR uint8_t chain_args[FM1_SYNC_CHAIN_ARGS_MAX];
        sync_req_t req;

        if (!fm1_sync_chain_xlate(cmd, &req, chain_args)) return false;
        return fm1_ctrl_task_enqueue_group(&req, 1);
    }
    n = fm1_sync_xlate(cmd, &s_exec_snap, s_exec_reqs, APP_STATE_PARAM_BATCH_MAX);
    if (n == 0) return false;
    /* 一条命令可能翻成多条请求（非选中轨的换引擎/预置 = TRACK + SET）：整组预检、整组入队，
     * 不会只下发前半截。 */
    if (!fm1_ctrl_task_enqueue_group(s_exec_reqs, n)) return false;
    /* 演奏音符（原始 MIDI）没有设备状态要乐观改写：入队即受理，不为每个音符再取 fm1_state 互斥
     * （输入任务路径；设备不回回复，快照由 LIVE 轮询/回复自行收敛）*/
    if (cmd->type == CMD_NOTE_ON || cmd->type == CMD_NOTE_OFF || cmd->type == CMD_DRUM_HIT) return true;
    if (!fm1_state_task_mutate(executor_optimistic, (void *)cmd)) return false;
    if (n == 1) (void)fm1_state_task_steps_mutate(feedback_optimistic, s_exec_reqs); /* micro / fill：钳位前的请求值 */
    if (cmd->type == CMD_SET_ENGINE || cmd->type == CMD_SET_PRESET) fm1_state_task_request_reload();
    if (cmd->type == CMD_PATTERN && (cmd->b == SEQ_PATTERN_ROTATE || cmd->b == SEQ_PATTERN_LENGTH ||
                                     cmd->b == SEQ_PATTERN_TRANSPOSE)) {
        /* op 8 每条各改一次图案 ⇒ 设备每条推一条自源 RELOAD（ADR-014 A.9）：标记按条数立起，RELOAD 只重读步；
         * 请求的 LIVE 回复本就带整份状态，不需要重做初载 */
        for (size_t i = 0; i < n; i++) fm1_state_task_mark_self_reload();
        fm1_state_task_draft_mark_stale((uint8_t)cmd->a); /* 该轨有草稿：草稿还是旧图案 ⇒ SEND 前要确认 */
    }
    return true;
}

static void log_hardware_summary(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    ESP_LOGI(TAG, "SoC: ESP32-P4 rev v%d.%d, %d cores", chip.revision / 100, chip.revision % 100,
             chip.cores);

    uint32_t flash_bytes = 0;
    esp_err_t ret = esp_flash_get_size(NULL, &flash_bytes);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Flash: %u MB %s, PSRAM: %s", (unsigned)(flash_bytes / (1024 * 1024)),
                 (chip.features & CHIP_FEATURE_EMB_FLASH) ? "embedded" : "external",
                 CONFIG_SPIRAM ? "enabled" : "disabled");
    } else {
        ESP_LOGW(TAG, "Flash: 容量读取失败 (%s), PSRAM: %s", esp_err_to_name(ret),
                 CONFIG_SPIRAM ? "enabled" : "disabled");
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "sloop-fm1-tab5 bootstrap (IDF %s)", esp_get_idf_version());
    log_hardware_summary();

    /* 平台设置（NVS：亮度/音量/路由）先于显示与音频初始化——两者在各自 init 里取存值
     * 应用；失败不阻断启动（RAM 默认值照常生效，只是不持久化）。 */
    esp_err_t ret = sloop_hal_settings_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "平台设置初始化失败: %s", esp_err_to_name(ret));
    }

    ret = app_display_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "显示初始化失败: %s", esp_err_to_name(ret));
    }

    ret = app_console_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "console 初始化失败: %s", esp_err_to_name(ret));
    }

    /* Tab5 Keyboard 自检（0x6D 无应答不算致命——键盘可能未接 Ext.Port1，
     * 驱动就位等待硬件接入；全键矩阵核对见 §5.4/任务报告人测清单）*/
    ret = tab5_keyboard_init();
    if (ret != ESP_OK && ret != ESP_ERR_NOT_FOUND) {
        ESP_LOGE(TAG, "键盘初始化失败: %s", esp_err_to_name(ret));
    }
    ESP_LOGI(TAG, "keyboard: %s", tab5_keyboard_probe() ? "OK (0x6D)" : "NOT FOUND");

    /* 扬声器 codec 自检（ES8388，44.1kHz/2ch/16bit；失败不算致命——
     * 仅损失 AUD TONE 自检能力，等待硬件复查）*/
    ret = audio_tone_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "音频初始化失败: %s", esp_err_to_name(ret));
    }

    ret = sloop_hal_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SLOOP HAL 初始化失败: %s", esp_err_to_name(ret));
    }
    ret = sloop_core_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SLOOP 引擎初始化失败: %s", esp_err_to_name(ret));
    }
    /* AppState 须在 UI 的任何读/写之前初始化（sloop_state.h 的前置条件）：引擎
     * 成功路径取引擎快照，失败路径取全零快照——UI 仍可渲染；state_init 幂等。 */
    state_init();
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "SLOOP 引擎初始化完成: rate=%u frames=%u",
                 (unsigned)sloop_core_rate(), (unsigned)sloop_core_frames());
    }

    /* 5E-1 Task 2：FATFS storage（/storage，pattern 库与测试导入）开机挂载；SD（/sdcard，录音/导入）
     * **按需**挂载（sloop_fs_ensure，开机不挂卡/不探测）。在 sloop_core_init → sloop_store_init
     * 之后调用；失败不阻断启动（日志可见，FS STAT 诊断）。 */
    esp_err_t fs_ret = sloop_fs_init();
    if (fs_ret != ESP_OK) {
        ESP_LOGW(TAG, "sloop_fs 初始化未完成: %s（FS STAT 查看卷状态）", esp_err_to_name(fs_ret));
    } else {
        /* 5E-5 Task 22：pattern 库首次挂载后写一次内置曲（`.seeded` 标记；失败只 WARN，
         * 下次开机只补缺失、不覆盖）。种子表是静态数据，写盘缓冲在 PSRAM。 */
        sloop_patterns_seed();
    }

    /* USB-A host 常驻（5A Task 1，ADR-002）+ 事务层（5A Task 5：链路建立后 INFO + WATCH 3，
     * 此后每秒 PING 保活）；任务栈在 PSRAM。失败不阻断启动——联动模式不可用，独立模式照常。 */
    esp_err_t usb_ret = usb_fm1_start(&(usb_fm1_config_t){
        .on_frame = fm1_session_on_frame,
        .on_link = on_link,
    });
    if (usb_ret != ESP_OK) {
        ESP_LOGE(TAG, "USB host 启动失败: %s（FM1 联动不可用）", esp_err_to_name(usb_ret));
    } else {
        esp_err_t session_ret = fm1_session_start();
        if (session_ret != ESP_OK) {
            ESP_LOGE(TAG, "fm1_session 启动失败: %s（FM1 请求类子命令不可用）", esp_err_to_name(session_ret));
        } else {
            /* 5C-1 Task 2：同步请求队列的工作壳——只在事务层可用时启动（没有会话，队列里的请求无处
             * 可发）。失败不阻断启动：SYNC 诊断命令不可用，其余照常。 */
            esp_err_t ctrl_ret = fm1_ctrl_task_start();
            if (ctrl_ret != ESP_OK) {
                ESP_LOGE(TAG, "fm1_ctrl 工作壳启动失败: %s（SYNC 命令不可用）", esp_err_to_name(ctrl_ret));
            }
            /* 5C-2 Task 3：设备快照工作壳——链路就绪后初载、LIVE 轮询、push 应用（对 FM-1 只读）。
             * 失败不阻断启动：SYNC SNAP/LIVE 不可用，其余照常。 */
            esp_err_t state_ret = fm1_state_task_start();
            if (state_ret != ESP_OK) {
                ESP_LOGE(TAG, "fm1_state 工作壳启动失败: %s（设备快照不可用）", esp_err_to_name(state_ret));
            }
            /* DI-80：登记回执回灌。须在有任何请求可入队之前（执行端在下面才登记；控制台的 SYNC ENQUE 早于此刻
             * 入队的请求会照常发出、只是回执不回灌）。 */
            fm1_ctrl_set_result_cb(on_sync_result, NULL);
        }
    }
    /* 5E-6 Task 28：FM-1 UAC1 采集客户端。USB Host Library 已由 usb_fm1 安装，这里只装 UAC 类
     * 驱动 + 事件/采集任务（栈在 PSRAM）；联动下 FM-1 音频经监听混音进本机 ES8388。
     * 失败不阻断启动（REC INFO 报 uac=2，FM1 UAC 命令回 no_dev）。 */
    if (usb_ret == ESP_OK) {
        esp_err_t rec_ret = sloop_rec_init();
        if (rec_ret != ESP_OK) {
            ESP_LOGW(TAG, "UAC 采集客户端不可用: %s（REC/FM1 UAC 诊断降级）", esp_err_to_name(rec_ret));
        }
    }
    /* 5E-6 Task 30：录音命名的时间源（板载 RX8130CE，只读）。与 UAC 无关——无 FM-1 时
     * REC SELFTEST 仍要用它决定文件名；RTC 无效时命名回退递增序号。 */
    sloop_rec_set_clock(app_rtc_now);

    state_set_executor(companion_executor, NULL);

    /* 5B-3：链路投影 provider——状态层每拍 sync 在状态锁内读三个只读接口填充 app_state_t.link
     * （Device 页只读该投影）。UI 启动前注册，首个 tick 起即有投影；未注册时投影全零。 */
    state_set_link_provider(link_provider);
    /* 5E-2 Task 8：采样导入 job 的每拍投影与 LOCAL 执行端（导入在命令调用任务内同步完成）。 */
    state_set_media_provider(media_provider, NULL);
    state_set_sample_import(sample_import_exec, NULL);
    /* 5E-6 Task 29：模式切换的监听顺序（静音 → 开监听；关监听 → 解除静音）。 */
    state_set_mode_audio(mode_audio_hook, NULL);

    /* 阶段 3 UI：状态层就绪后接管屏幕（单容器屏 + 两行页签：7 组 / 14 页，P4-D Task 8）。
     * 失败回退 bring-up
     * 测试图并记 ERROR——不留空白屏；UI 成功时测试图不再是开机画面。 */
    ESP_LOGI(TAG, "UI 启动前内部堆剩余 %u 字节",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    ret = sloop_ui_start();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UI 启动失败: %s（回退 bring-up 测试图）", esp_err_to_name(ret));
        app_display_draw_test_pattern();
    } else {
        /* UI 接管屏幕：关掉 bring-up 触摸准星与坐标日志（会盖住生产页面/截图）；
         * DI-10 的幽灵按压事件仍可能到达，不在本任务修 */
        app_display_touch_feedback_enable(false);
    }

    /* 开机即启流（阶段 3 音频所有权，DI-8）：放在 UI 起来之后——开流早于页面构建时，
     * 开机画面/首屏构建的冷缓存瞬态会把音频块挤过预算（5E-6 DI-115 实测首启 xrun
     * 19 次，全部来自这段窗口）。走带此时未播放，晚 1s 开流不改变产品行为；诊断命令
     * （ENG SELFTEST/AUD TONE/离线 PERF）仍需先 ENG AUDIO OFF。失败不阻断启动。 */
    if (sloop_core_status() == ESP_OK) {
        esp_err_t audio_ret = app_audio_start();
        if (audio_ret != ESP_OK) {
            ESP_LOGE(TAG, "音频流启动失败: %s（引擎静默，ENG AUDIO ON 可重试）",
                     esp_err_to_name(audio_ret));
        }
    }

    /* SELFTEST chip 的唯一执行者：等状态层请求、跑完自删；在 UI 启动后创建，确保
     * sloop_core_selftest 的 quiesce 钩子已注册。 */
    ret = sys_selftest_start();
    state_set_selftest_available(ret == ESP_OK);
    if (ret != ESP_OK) ESP_LOGE(TAG, "SELFTEST 任务创建失败: %s", esp_err_to_name(ret));

    /* 回归守卫（device-notes §12，DI-74）：惰性 FPU 换主会把本任务的 pxStack 推进 132B，高水位
     * < 148B 即误报栈溢出；启动日志的 main stack hwm 须 ≥ 512B（verification-gates §5.5）。 */
    ESP_LOGI(TAG, "main stack hwm=%u bytes",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
