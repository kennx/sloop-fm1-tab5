/*
 * sloop-fm1-tab5 — fm1_state 工作壳（接口见 fm1_state_task.h）
 *
 * 任务阻塞在任务通知上（通知来源：start()、push 到达、链路事件 fm1_state_task_on_link；SYNC LOAD 在调用方
 * 上下文同步跑，不通知它），最迟一个 LIVE 轮询周期醒一次（live.playing ⇒ 125ms = 8Hz，否则 1000ms = 1Hz）。每轮：
 *  1. 读链路（usb_fm1_get_status 的只读拷贝，兜底）与 INFO 缓存。链路不在 ⇒ fm1_state_mark_stale（valid=0、
 *     stale=1，已是这样就不重复写）；链路在且 INFO 有效 ⇒ 看 2。
 *  2. 需要初载（快照无效、need_reload——push 的 RELOAD 或初载期间到过参数 push）⇒ load_all()。初载失败 ⇒
 *     LOAD_RETRY_MS 内不再试（push / 链路事件把任务叫醒也不提前；链路重新建立即解除），连败只打一条 WARN
 *     （错误码或失败步变了再打一条；成功或链路重新建立后复位）。
 *  3. 快照有效 ⇒ 到了轮询时刻就发一次 LIVE(op 0)，预算 400ms（与会话 PING 的 400ms 相同：本任务优先级
 *     低于 fm1_session，释放请求互斥时 PING 先拿到，不会被一串请求挤掉）。FM-1 固件需要升级
 *     （fm1_session_need_upgrade）时不发 LIVE——旧固件没有这条命令，每秒一次 400ms 超时会独占请求互斥、
 *     挤掉 PING；此时快照里的 LIVE 保持上一份（冷启动为零）。
 * 链路事件（fm1_state_task_on_link，跑在 fm1_cli 任务上下文）：断开 ⇒ 立刻 mark_stale；建立 ⇒ 复位连败
 *  WARN 与退避，两种都唤醒工作壳。于是短于轮询周期的拔插也能被看到（周期性读链路只是兜底）。
 * 初载顺序（spec §3.4）：DUMP → 四轨 TRACK_DUMP → TRACK_MIX ×4 → LIVE(op 0)，共 10 次请求。四轨一律
 * TRACK_DUMP，不看任何选择提示（DI-77：曾按上一份快照的 live.sel——冷启动为 0——跳过一轨，FM-1 选中轨 ≠ 0
 * 时该轨从未被取）。DUMP 不带轨号：写入时落在 LIVE 回显的选中轨上，只贡献全局（该轨内容随后被它自己的
 * TRACK_DUMP 覆盖——TRACK_DUMP 请求都在 DUMP 之后，更新）；全部请求成功后才在锁内一次性写入快照——读到的
 * 要么是旧快照要么是整份新快照。需要升级的固件跳过 LIVE：DUMP 落在上一份快照的选中轨（内容同样被
 * TRACK_DUMP 覆盖），LIVE 字段不动。「取哪些请求」是常量（全部），没有可抽成纯函数的判定；顺序在 host 单测
 * fm1_state_test.c 的 load_ok 里镜像，本壳本身不在 host 单测里。
 * 初载期间到达的参数 push 由 on_push 先写进快照，随后会被本次初载（读到的可能早于那次修改）整份覆盖，而
 * FM-1 的影子已更新、不会再推一次 ⇒ 初载前后比较 fm1_state_push_seq()，变了就 fm1_state_request_reload()，
 * 下一轮重载；初载期间链路事件（s_link_seq 变了）⇒ 数据可能跨了两段链路，直接 mark_stale。
 * 快照的写入（apply_* / begin_load / end_load / push）都在 s_mux 内，请求期间不持锁（最长 400ms）；push 回调
 * 跑在 fm1_cli 任务上下文，只取锁、应用一条 push、唤醒本任务。读取（fm1_state_task_copy）全程持 s_mux
 * （从确认已启动到拷贝结束；写方持锁期间只做内存写入、不发请求，等待极短）。除 5D-3 编排配置的 BK 写工作流外，
 * 本壳对 FM-1 链路只读：不发 SET、不发 LIVE op≠0；快照的另一个写入者 fm1_state_task_mutate() 也只写内存。
 *
 * 步数据（5D-0 Task 4）：第二个 PSRAM 区 s_steps（fm1_state_steps_t，接口见 fm1_state.h）放**设备选中轨**的 64 步
 * + micro / fill / 锁表，每次整轨装载读 64 × TRACK_STEP 或 DRUM_STEP 读 + 3 个 extras（实测约 115ms，PING 不被
 * 饿死，不分批）。选中轨的真值 s_dev_sel 只来自 LIVE 回复、RELOAD push 的选中轨字节与 TRACK 的回执
 * （fm1_state_task_sel_echo）——不取快照的 live.sel，那是乐观值、HOLD 期间会先于设备变化。TRACK 回执到过之后
 *  （s_sel_seq 变了）才回来的那一份 LIVE / 初载回复带着旧选中轨：不拿它回退 s_dev_sel 与 live.sel，下一份回复
 *  自然是新轨。
 * 何时重读（每轮 steps_service，全部请求在 s_load_mux 内、不持 s_mux）：
 *  - 整轨：步数据区无效 / 不是 s_dev_sel 这条轨（初载末尾的装载在 load_all 里）、RELOAD push、步 push 静默
 *    FM1_STATE_STEP_QUIET_MS 后的对账、他轨或越界的 STEP_CHANGED。失败 ⇒ 区失效 + LOAD_RETRY_MS 退避。
 *  - 单步：STEP_CHANGED(idx) 记进 s_trig.pending，逐个重读 + 3 个 extras（上游 ed_step_sig 把该步的 nudge /
 *    fill / 锁也算进步签名，push 不说变的是哪一样）。半途失败 ⇒ 位留着，退避后重试。
 *  - extras：自源的 LOCK_SET（上游对编辑器自身的写不推 push）之后由 fm1_state_task_steps_refresh_extras() 请求。
 *  自源 RELOAD：fm1_state_task_mark_self_reload() 置位后 FM1_STATE_SELF_RELOAD_MS 内到的那条 RELOAD 只重读步
 *  （参数已由回执回灌），不重做 10 请求初载；超窗的 RELOAD 一律按外源处理。
 *
 * Late 草稿（5D-1a Task 4；纯逻辑 fm1_draft.c）：s_draft 放 Now/Late 开关与每轨的 64 步草稿（PSRAM）。Late 下该轨的
 * STEP_CHANGED 不进 s_trig——屏幕显示的是草稿，设备那几步此刻是什么无关，SEND 的 64 条写的读回会把步数据区对齐；
 * 丢弃草稿（fm1_state_task_drafts_discard）时置 s_trig.full 整轨重读一次。断链 ⇒ 草稿全丢、回 Now。
 */
#include "fm1_state_task.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fm1_draft.h"
#include "fm1_ctrl_task.h"
#include "fm1_dsyn.h"
#include "fm1_fm6.h"
#include "fm1_session.h"
#include "fm1_smp.h"
#include "fm1_song.h"
#include "usb_fm1.h"

static const char *TAG = "fm1_state";

#define STATE_TASK_STACK 6144
#define STATE_TASK_PRIO 3 /* 同 fm1_ctrl：低于音频（5）与 fm1_session / 输入任务（4） */
#define LIVE_PERIOD_PLAYING_MS 125 /* 8 Hz */
#define LIVE_PERIOD_IDLE_MS 1000   /* 1 Hz */
#define LOAD_RETRY_MS 1000         /* 初载失败后到下一次尝试的最短间隔 */
#define REQUEST_TIMEOUT pdMS_TO_TICKS(400)
#define SMP_TIMEOUT pdMS_TO_TICKS(1500) /* SMP 每请求预算（写 flash / END 校验比普通请求慢） */
#define DSYN_TIMEOUT pdMS_TO_TICKS(1500) /* DSYN 每请求预算（GET 416 参数 / STORE 写 flash） */
#define FM6_TIMEOUT pdMS_TO_TICKS(1500)  /* FM6 每请求预算（LIST 35 槽名 / 银行 PUT/ERASE 写 flash） */
#define BIT_WAKE (1u << 0)
#define SEL_UNKNOWN 0xFF

static EXT_RAM_BSS_ATTR fm1_state_t s_state;
static EXT_RAM_BSS_ATTR fm1_state_steps_t s_steps;            /* 步数据区 */
static EXT_RAM_BSS_ATTR fm1_state_steps_data_t s_steps_stage; /* 整轨装载暂存（s_load_mux 内）*/
static EXT_RAM_BSS_ATTR fm1_draft_t s_draft;                   /* Late 草稿仓（s_mux 内）*/
static EXT_RAM_BSS_ATTR fm1_song_t s_song;                     /* 编排 BK 会话与生效副本（s_mux 内）*/
static EXT_RAM_BSS_ATTR sync_req_t s_song_req;                 /* 入队期间的请求副本（仅工作壳）*/
static EXT_RAM_BSS_ATTR fm1_smp_t s_smp;                       /* COMPANION 采样上传会话（s_mux 内）*/
static EXT_RAM_BSS_ATTR fm1_dsyn_t s_dsyn;                     /* COMPANION DSYN kit 缓存与编辑会话（s_mux 内）*/
static EXT_RAM_BSS_ATTR fm1_fm6_t s_fm6;                       /* COMPANION FM6 patch / 银行会话（s_mux 内）*/
static bool s_song_refresh;                                    /* 待编排刷新（s_mux 内）*/
static StaticSemaphore_t s_mux_mem, s_load_mux_mem;
static SemaphoreHandle_t s_mux;      /* 快照写入互斥；start() 里建，其它接口看到空 = 还没启动过 */
static SemaphoreHandle_t s_load_mux; /* 初载互斥：工作壳与 SYNC LOAD 同一时刻只跑一份 */
static TaskHandle_t s_task;          /* s_mux 保护；非空 = 已启动 */
/* 以下都在 s_mux 内：链路事件计数（初载前后比对）；初载连败的 WARN 闸与重试退避 */
static uint32_t s_link_seq;
static bool s_fail_warned;
static esp_err_t s_fail_err;
static fm1_state_load_step_t s_fail_step;
static bool s_retry_pending;
static TickType_t s_retry_at;
/* 步数据的触发簿记与退避（同在 s_mux 内）*/
static fm1_state_step_trig_t s_trig;
static bool s_extras_req;         /* 待重读 extras（自源 LOCK_SET 之后）*/
static uint8_t s_dev_sel;         /* 设备选中轨（真值来源见文件头）；SEL_UNKNOWN = 还没有 */
static uint32_t s_sel_seq;        /* s_dev_sel 被 TRACK 回执改过的次数：在飞的 LIVE 回复带着旧选中轨，不拿它回退 */
static bool s_self_reload;        /* 自源 RELOAD 标记 */
static uint32_t s_self_reload_ms;
static uint8_t s_self_extra;      /* 同一组 op 8 里尚未到的自源 RELOAD 条数（见 self_reload_take）*/
static bool s_steps_retry;
static TickType_t s_steps_retry_at;
static esp_err_t s_steps_fail_err; /* 上一次打过 WARN 的步装载错误码（退避期间不重复打）*/

/* 持锁并确认已启动。返回 false（且不持锁）= 工作壳还没建：控制台比 main 里的启动点早起 */
static bool lock_started(void)
{
    if (s_mux == NULL) return false;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (s_task != NULL) return true;
    xSemaphoreGive(s_mux);
    return false;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static bool link_up(void)
{
    usb_fm1_status_t st;

    usb_fm1_get_status(&st);
    return st.link;
}

static const char *step_name(fm1_state_load_step_t step)
{
    switch (step) {
    case FM1_STATE_STEP_NONE: return "none";
    case FM1_STATE_STEP_DUMP: return "dump";
    case FM1_STATE_STEP_TRACK_DUMP: return "track_dump";
    case FM1_STATE_STEP_TRACK_MIX: return "track_mix";
    case FM1_STATE_STEP_LIVE: return "live";
    default: return "?";
    }
}

static bool playing_now(void)
{
    bool playing;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    playing = (s_state.live.flags & EDP_LIVE_F_PLAYING) != 0;
    xSemaphoreGive(s_mux);
    return playing;
}

static TickType_t live_period(void)
{
    return pdMS_TO_TICKS(playing_now() ? LIVE_PERIOD_PLAYING_MS : LIVE_PERIOD_IDLE_MS);
}

static void steps_fail(esp_err_t err);
static esp_err_t load_steps(uint8_t track, uint8_t nstep);

/* 一次完整初载（见文件头）。*step = 失败步（成功 = NONE）；返回第一个失败请求的错误码 */
static esp_err_t load_all(fm1_state_load_step_t *step)
{
    fm1_info_t info;
    fm1_state_info_t sinfo;
    edp_dump_t dump;
    edp_track_dump_t td[FM1_STATE_NTRK];
    edp_track_mix_t mix[FM1_STATE_NTRK];
    edp_live_t live;
    uint8_t t, sel;
    uint32_t push_seq, link_seq, sel_seq;
    bool upgrade;
    esp_err_t ret;

    *step = FM1_STATE_STEP_NONE;
    fm1_session_info_cached(&info);
    if (!info.valid) return ESP_ERR_NOT_ALLOWED;
    upgrade = fm1_session_need_upgrade(info.version, info.proto);
    if (info.p_count > FM1_STATE_P_COUNT || info.g_count > FM1_STATE_G_COUNT || info.ntrk != FM1_STATE_NTRK) {
        /* 版本不一致：不做旧版映射（5C-3 的版本门）。这里不打日志——每次重试都会进来，维数由工作壳
         * 带闸的「初载失败: ESP_ERR_NOT_SUPPORTED step=dump」那一条带出，fm1_session 另有 need_upgrade 告警 */
        *step = FM1_STATE_STEP_DUMP;
        xSemaphoreTake(s_mux, portMAX_DELAY);
        fm1_state_begin_load(&s_state);
        fm1_state_end_load(&s_state, false, *step);
        xSemaphoreGive(s_mux);
        return ESP_ERR_NOT_SUPPORTED;
    }

    xSemaphoreTake(s_load_mux, portMAX_DELAY);
    xSemaphoreTake(s_mux, portMAX_DELAY);
    fm1_state_begin_load(&s_state);
    sinfo.valid = true;
    memcpy(sinfo.version, info.version, sizeof sinfo.version);
    sinfo.nengines = info.nengines;
    sinfo.p_count = info.p_count;
    sinfo.g_count = info.g_count;
    sinfo.ntrk = info.ntrk;
    sinfo.proto = info.proto;
    fm1_state_set_info(&s_state, &sinfo);
    push_seq = fm1_state_push_seq(&s_state);
    link_seq = s_link_seq;
    sel_seq = s_sel_seq;
    sel = s_state.live.sel < FM1_STATE_NTRK ? s_state.live.sel : 0; /* 只在跳过 LIVE 时用（见文件头） */
    xSemaphoreGive(s_mux);

    ret = fm1_session_dump(&dump, REQUEST_TIMEOUT);
    if (ret != ESP_OK) *step = FM1_STATE_STEP_DUMP;
    for (t = 0; t < FM1_STATE_NTRK && ret == ESP_OK; t++) {
        ret = fm1_session_track_dump(t, &td[t], REQUEST_TIMEOUT);
        if (ret != ESP_OK) *step = FM1_STATE_STEP_TRACK_DUMP;
    }
    for (t = 0; t < FM1_STATE_NTRK && ret == ESP_OK; t++) {
        ret = fm1_session_track_mix_get(t, &mix[t], REQUEST_TIMEOUT);
        if (ret != ESP_OK) *step = FM1_STATE_STEP_TRACK_MIX;
    }
    if (ret == ESP_OK && !upgrade) {
        ret = fm1_session_live_status(&live, REQUEST_TIMEOUT);
        if (ret != ESP_OK) *step = FM1_STATE_STEP_LIVE;
        if (ret == ESP_OK && live.sel >= FM1_STATE_NTRK) { /* 回显选中轨越界：回复内容不符 */
            ret = ESP_ERR_INVALID_RESPONSE;
            *step = FM1_STATE_STEP_LIVE;
        }
        if (ret == ESP_OK) sel = live.sel;
    }

    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (ret == ESP_OK) {
        if (!upgrade && sel_seq != s_sel_seq) live.sel = s_dev_sel; /* 请求在飞期间来过 TRACK 回执：回复里的选中轨已过期 */
        bool ok = fm1_state_apply_dump(&s_state, &dump, sel);
        if (!upgrade) s_dev_sel = live.sel; /* 步数据按设备选中轨装载 */
        for (t = 0; t < FM1_STATE_NTRK; t++) {
            ok = fm1_state_apply_track_dump(&s_state, &td[t]) && ok;
        }
        for (t = 0; t < FM1_STATE_NTRK; t++) {
            ok = fm1_state_apply_track_mix(&s_state, &mix[t]) && ok;
        }
        if (!upgrade) ok = fm1_state_apply_live(&s_state, &live) && ok;
        fm1_state_end_load(&s_state, ok, FM1_STATE_STEP_LIVE); /* 维数已在上面拦：这里的 ok 恒为真 */
        if (link_seq != s_link_seq) {
            fm1_state_mark_stale(&s_state); /* 初载期间链路断过又回来：数据可能跨两段链路，下一轮重载 */
        } else if (fm1_state_push_seq(&s_state) != push_seq) {
            fm1_state_request_reload(&s_state); /* 初载期间到过参数 push：见文件头 */
        }
    } else {
        fm1_state_end_load(&s_state, false, *step);
    }
    xSemaphoreGive(s_mux);
    /* 参数快照就绪后装载选中轨的步（5D-0）：步装载失败只让步数据区失效，参数快照照常有效 */
    if (ret == ESP_OK && !upgrade) {
        if (info.nstep == 0 || info.nstep > EDP_NSTEP_MAX) {
            steps_fail(ESP_ERR_NOT_SUPPORTED);
        } else {
            (void)load_steps(sel, info.nstep);
        }
    }
    xSemaphoreGive(s_load_mux);
    return ret;
}

/* 持 s_mux 内调用之外均可：整轨装载失败 ⇒ 步数据区失效 + 退避；错误码变了才打 WARN */
static void steps_fail(esp_err_t err)
{
    bool warn;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    fm1_state_steps_fail(&s_steps);
    warn = s_steps_fail_err != err;
    s_steps_fail_err = err;
    s_steps_retry = true;
    s_steps_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(LOAD_RETRY_MS);
    xSemaphoreGive(s_mux);
    if (warn) {
        ESP_LOGW(TAG, "步数据装载失败: %s track=%u（%u ms 后重试）", esp_err_to_name(err), (unsigned)s_dev_sel,
                 (unsigned)LOAD_RETRY_MS);
    }
}

/* 整轨装载：nstep × TRACK_STEP / DRUM_STEP 读 + MICRO / FILL / LOCK_GET（约 115ms）。调用方持 s_load_mux；请求期间
 * 不持 s_mux，全部读完才整份提交（失败 = 区失效，已装载的内容不再算数）。返回第一个失败请求的错误码 */
static esp_err_t load_steps(uint8_t track, uint8_t nstep)
{
    fm1_state_steps_data_t *stage = &s_steps_stage;
    const bool drum = track == FM1_STATE_TRK_DRUM;
    const int64_t started = esp_timer_get_time();
    uint32_t elapsed_ms;
    uint64_t pending_at_start;
    uint32_t full_seq_at_start;
    esp_err_t ret;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    pending_at_start = s_trig.pending;   /* 装载期间到的新 push 留给下一轮：本次读可能早于那次修改 */
    full_seq_at_start = s_trig.full_seq; /* 装载期间再来的 RELOAD / 他轨 push 留给下一轮（见 trig_done）*/
    xSemaphoreGive(s_mux);
    memset(stage, 0, sizeof *stage);
    stage->track = track;
    stage->nstep = nstep;
    ret = ESP_OK;
    stage->track = track;
    stage->nstep = nstep;
    for (uint8_t i = 0; i < nstep && ret == ESP_OK; i++) {
        ret = drum ? fm1_session_drum_step_get(i, &stage->drum[i], REQUEST_TIMEOUT)
                   : fm1_session_track_step_get(track, i, &stage->synth[i], REQUEST_TIMEOUT);
    }
    if (ret == ESP_OK) ret = fm1_session_micro_get(track, &stage->micro, REQUEST_TIMEOUT);
    if (ret == ESP_OK) ret = fm1_session_fill_get(track, &stage->fill, REQUEST_TIMEOUT);
    if (ret == ESP_OK) ret = fm1_session_lock_get(track, &stage->locks, REQUEST_TIMEOUT);
    elapsed_ms = (uint32_t)((esp_timer_get_time() - started) / 1000);

    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (ret == ESP_OK) {
        fm1_state_steps_commit(&s_steps, stage);
        s_steps.last_ms = elapsed_ms;
        fm1_state_steps_trig_done(&s_trig, true, full_seq_at_start, pending_at_start, 0);
        s_steps_retry = false;
        s_steps_fail_err = ESP_OK;
    }
    xSemaphoreGive(s_mux);
    if (ret != ESP_OK) {
        steps_fail(ret);
        return ret;
    }
    if (s_steps.loads_ok == 1) { /* 退避重试与对账不刷屏 */
        ESP_LOGI(TAG, "步数据装载: track=%u nstep=%u %s 用时 %u ms", (unsigned)track, (unsigned)nstep,
                 drum ? "drum" : "synth", (unsigned)elapsed_ms);
    } else {
        ESP_LOGD(TAG, "步数据装载: track=%u nstep=%u %s 用时 %u ms", (unsigned)track, (unsigned)nstep,
                 drum ? "drum" : "synth", (unsigned)elapsed_ms);
    }
    return ESP_OK;
}

/* 单步刷新（调用方持 s_load_mux）：mask 里的步逐个重读并提交，再重读 3 个 extras。任一步 / extras 失败 ⇒ 位不清
 * （已写进去的步留着，下一轮重来），按退避重试 */
static void refresh_steps(uint64_t mask)
{
    edp_step_t synth;
    edp_drum_step_t drum;
    edp_micro_t micro;
    edp_fill_t fill;
    edp_lock_t lock;
    uint8_t track, nstep;
    bool drum_track;
    uint64_t done = 0;
    esp_err_t ret;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    track = s_steps.d.track;
    nstep = s_steps.d.nstep;
    xSemaphoreGive(s_mux);
    drum_track = track == FM1_STATE_TRK_DRUM;
    ret = ESP_OK;
    for (uint8_t i = 0; i < nstep && ret == ESP_OK; i++) {
        const uint64_t bit = 1ull << i;
        if ((mask & bit) == 0) continue;
        ret = drum_track ? fm1_session_drum_step_get(i, &drum, REQUEST_TIMEOUT)
                         : fm1_session_track_step_get(track, i, &synth, REQUEST_TIMEOUT);
        if (ret != ESP_OK) break;
        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (drum_track) {
            fm1_state_steps_set_drum(&s_steps, i, &drum);
        } else {
            fm1_state_steps_set_synth(&s_steps, i, &synth);
        }
        xSemaphoreGive(s_mux);
        done |= bit;
    }
    if (ret == ESP_OK) ret = fm1_session_micro_get(track, &micro, REQUEST_TIMEOUT);
    if (ret == ESP_OK) ret = fm1_session_fill_get(track, &fill, REQUEST_TIMEOUT);
    if (ret == ESP_OK) ret = fm1_session_lock_get(track, &lock, REQUEST_TIMEOUT);
    if (ret == ESP_OK) {
        xSemaphoreTake(s_mux, portMAX_DELAY);
        fm1_state_steps_set_extras(&s_steps, &micro, &fill, &lock);
        fm1_state_steps_trig_done(&s_trig, false, 0, 0, done);
        s_extras_req = false;
        s_steps_retry = false;
        xSemaphoreGive(s_mux);
    } else {
        xSemaphoreTake(s_mux, portMAX_DELAY);
        s_steps_retry = true;
        s_steps_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(LOAD_RETRY_MS);
        xSemaphoreGive(s_mux);
    }
}

/* 每轮一次（仅工作壳）：到点的整轨 / 单步 / extras 重读。不发请求时只取两次极短的 s_mux */
static void steps_service(void)
{
    uint8_t sel;
    uint64_t mask;
    bool full, extras;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    sel = s_dev_sel;
    mask = s_trig.pending;
    extras = s_extras_req;
    if (s_steps_retry && (int32_t)(xTaskGetTickCount() - s_steps_retry_at) < 0) {
        full = false;
    } else {
        full = s_trig.full || !fm1_state_steps_current(&s_steps, sel);
        if (!full && mask == 0 && !extras && fm1_state_steps_trig_quiet(&s_trig, now_ms())) full = true; /* 对账 */
    }
    xSemaphoreGive(s_mux);
    if (sel >= FM1_STATE_NTRK || (!full && mask == 0 && !extras)) return;

    fm1_info_t info;
    fm1_session_info_cached(&info);
    if (!info.valid || info.nstep == 0 || info.nstep > EDP_NSTEP_MAX) {
        if (full) steps_fail(ESP_ERR_NOT_SUPPORTED);
        return;
    }
    xSemaphoreTake(s_load_mux, portMAX_DELAY);
    if (full) {
        (void)load_steps(sel, info.nstep);
    } else {
        refresh_steps(mask);
    }
    xSemaphoreGive(s_load_mux);
}

static void song_service(bool link)
{
    bool have = false;
    TaskHandle_t task = NULL;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (link && s_song.phase == FM1_SONG_IDLE && s_song_refresh) {
        s_song_refresh = false;
        (void)fm1_song_start_refresh(&s_song);
    }
    have = fm1_song_request(&s_song, &s_song_req);
    if (!link && have) {
        fm1_song_request_failed(&s_song);
        if (fm1_song_request(&s_song, &s_song_req)) fm1_song_request_failed(&s_song);
        have = false;
    }
    task = s_task;
    xSemaphoreGive(s_mux);
    if (!have) return;

    /* 载荷指向 s_song，但 enqueue_group 在返回前拷进 ctrl 块池；状态锁绝不跨入 ctrl 锁。 */
    if (!fm1_ctrl_task_enqueue(&s_song_req)) {
        xSemaphoreTake(s_mux, portMAX_DELAY);
        fm1_song_request_failed(&s_song);
        xSemaphoreGive(s_mux);
        if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    }
}

/* SMP 采样上传：每轮推进一条请求（BEGIN → 256B WRITE … → END），发请求期间不持 s_mux。
 * 失败（协议层 rc ≠ 0 / 超时 / 链路错误）由 fm1_smp_result / request_failed 结束会话并保留 rc，
 * 不重发任何写。链路事件里的 fm1_smp_link_down 也会结束会话（在飞的回复随后不被认领）。 */
static void smp_service(bool link)
{
    fm1_smp_req_t req;
    TaskHandle_t task;
    uint8_t rc = 0;
    esp_err_t ret;
    bool have, more;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (!link) fm1_smp_link_down(&s_smp);
    have = link && fm1_smp_request(&s_smp, &req);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (!have) return;

    switch (req.kind) {
    case FM1_SMP_REQ_BEGIN:
        ret = fm1_session_smp_begin(req.slot, &rc, SMP_TIMEOUT);
        break;
    case FM1_SMP_REQ_WRITE:
        ret = fm1_session_smp_write(req.slot, req.off, req.data, req.len, &rc, SMP_TIMEOUT);
        break;
    default: /* FM1_SMP_REQ_END */
        ret = fm1_session_smp_end(req.slot, req.data, &rc, SMP_TIMEOUT);
        break;
    }

    xSemaphoreTake(s_mux, portMAX_DELAY);
    (void)fm1_smp_result(&s_smp, &req, ret == ESP_OK, rc);
    more = fm1_smp_busy(&s_smp);
    task = s_task;
    xSemaphoreGive(s_mux);
    /* 下一步（多半是下一块）不占额外的等待周期；LIVE / 步轮询照常在各轮之间进行 */
    if (more && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

/* DSYN kit 读写（5E-3 Task 13）：每轮推进一条请求（GET / PUT lane·head·factory / STORE / PLAY），
 * 防抖与 lane 合并由 fm1_dsyn 决定；发请求期间不持 s_mux。传输失败由 fm1_dsyn_result 计重试
 * （上限 2；STORE 带 NO_RETRY），协议层 rc 原样留给调用方。 */
static void dsyn_service(bool link)
{
    fm1_dsyn_req_t req;
    edp_dsyn_get_t get;
    TaskHandle_t task;
    uint8_t rc = 0;
    esp_err_t ret;
    bool have, more;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (!link) fm1_dsyn_link_down(&s_dsyn);
    have = link && fm1_dsyn_request(&s_dsyn, &req, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (!have) return;

    switch (req.kind) {
    case FM1_DSYN_REQ_GET:
        ret = fm1_session_dsyn_get((uint8_t)(EDP_DSYN_USER + req.kit), &get, DSYN_TIMEOUT);
        if (ret == ESP_OK) rc = get.rc;
        break;
    case FM1_DSYN_REQ_PUT:
        ret = fm1_session_dsyn_put(req.kit, req.part, req.data, req.len, &rc, DSYN_TIMEOUT);
        break;
    case FM1_DSYN_REQ_STORE:
        ret = fm1_session_dsyn_store(&rc, DSYN_TIMEOUT);
        break;
    default: /* FM1_DSYN_REQ_PLAY */
        ret = fm1_session_dsyn_play(req.kit, req.lane, req.velocity, &rc, DSYN_TIMEOUT);
        break;
    }

    xSemaphoreTake(s_mux, portMAX_DELAY);
    (void)fm1_dsyn_result(&s_dsyn, &req, ret == ESP_OK, ret == ESP_OK && req.kind == FM1_DSYN_REQ_GET ? &get : NULL,
                          rc);
    more = fm1_dsyn_busy(&s_dsyn) || fm1_dsyn_due_in(&s_dsyn, now_ms()) == 0u;
    task = s_task;
    xSemaphoreGive(s_mux);
    if (more && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

/* FM6 patch / 银行（5E-4 Task 18）：每轮推进一条请求（68 GET / 69 PUT / 70 LIST / 71 ERASE），
 * Live 防抖与 NO_RETRY 纪律由 fm1_fm6 决定；发请求期间不持 s_mux。传输失败由 fm1_fm6_result
 * 计重试（track PUT 上限 2；银行写带 NO_RETRY），协议层 rc 原样留给调用方。 */
static void fm6_service(bool link)
{
    fm1_fm6_req_t req;
    edp_fm6_get_t get;
    edp_fm6_list_t list;
    TaskHandle_t task;
    uint8_t rc = 0;
    esp_err_t ret;
    bool have, more;

    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (!link) fm1_fm6_link_down(&s_fm6);
    have = link && fm1_fm6_request(&s_fm6, &req, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (!have) return;

    switch (req.kind) {
    case FM1_FM6_REQ_GET:
        ret = fm1_session_fm6_get(req.target, req.index, &get, FM6_TIMEOUT);
        if (ret == ESP_OK) rc = get.rc;
        break;
    case FM1_FM6_REQ_PUT:
        ret = fm1_session_fm6_put(req.target, req.index, req.data, &rc, FM6_TIMEOUT);
        break;
    case FM1_FM6_REQ_LIST:
        ret = fm1_session_fm6_list(&list, FM6_TIMEOUT);
        break;
    default: /* FM1_FM6_REQ_ERASE */
        ret = fm1_session_fm6_erase(req.index, &rc, FM6_TIMEOUT);
        break;
    }

    xSemaphoreTake(s_mux, portMAX_DELAY);
    (void)fm1_fm6_result(&s_fm6, &req, ret == ESP_OK,
                         ret == ESP_OK && req.kind == FM1_FM6_REQ_GET ? &get : NULL,
                         ret == ESP_OK && req.kind == FM1_FM6_REQ_LIST ? &list : NULL, rc);
    more = fm1_fm6_busy(&s_fm6) || fm1_fm6_due_in(&s_fm6, now_ms()) == 0u;
    task = s_task;
    xSemaphoreGive(s_mux);
    if (more && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

static void worker_task(void *arg)
{
    TickType_t last_live = 0; /* 上一次 LIVE（含初载末尾那次）的时刻 */
    TickType_t wait = 0;      /* 启动先自查一次：链路可能在本任务建好之前就已建立 */

    for (;;) {
        uint32_t bits;
        fm1_info_t info;
        TickType_t now;
        bool link, info_ok, valid = false, need = false, upgrade = false;

        xTaskNotifyWait(0, UINT32_MAX, &bits, wait);
        link = link_up();
        fm1_session_info_cached(&info);
        info_ok = info.valid;
        upgrade = info_ok && fm1_session_need_upgrade(info.version, info.proto);

        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (!link) {
            if (s_state.valid || !s_state.stale) fm1_state_mark_stale(&s_state);
        } else if (info_ok) {
            /* 退避只限制「快照无效时的周期重试」（push / 链路事件叫醒也不提前）。有效快照上的重载请求
             * （RELOAD push、初载期间到过参数 push）不受它限制；退避期间不清 need_reload，请求留到退避结束后再执行 */
            if (!(s_retry_pending && !s_state.valid && (int32_t)(xTaskGetTickCount() - s_retry_at) < 0)) {
                need = !s_state.valid || s_state.need_reload;
                if (s_state.need_reload) fm1_state_clear_reload(&s_state); /* 初载期间再来的 RELOAD 会重新置位 */
            }
        }
        valid = s_state.valid;
        xSemaphoreGive(s_mux);

        now = xTaskGetTickCount();

        if (need) {
            fm1_state_load_step_t step;
            esp_err_t ret = load_all(&step);
            bool warn;

            xSemaphoreTake(s_mux, portMAX_DELAY);
            if (ret == ESP_OK) {
                s_fail_warned = false;
                s_retry_pending = false;
                warn = false;
            } else {
                warn = !s_fail_warned || s_fail_err != ret || s_fail_step != step;
                s_fail_warned = true;
                s_fail_err = ret;
                s_fail_step = step;
                s_retry_pending = true;
                s_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(LOAD_RETRY_MS);
            }
            xSemaphoreGive(s_mux);
            if (ret == ESP_OK) {
                ESP_LOGI(TAG, "初载完成: sel=%u engine=%u preset=%u bpm=%d playing=%d",
                         (unsigned)s_state.live.sel, (unsigned)s_state.tracks[s_state.live.sel].engine,
                         (unsigned)s_state.tracks[s_state.live.sel].preset, s_state.live.bpm,
                         (s_state.live.flags & EDP_LIVE_F_PLAYING) != 0);
            } else if (warn) {
                ESP_LOGW(TAG, "初载失败: %s step=%s", esp_err_to_name(ret), step_name(step));
            }
            valid = ret == ESP_OK;
            last_live = xTaskGetTickCount();
        }

        /* 编排 BK 会话一次只推进一步；回执只唤醒，下一条请求由这里在不持 s_mux 时入队。 */
        song_service(link && info_ok && !upgrade);

        /* COMPANION 采样上传（5E-2 Task 9a）：一次一块；失败即停（不重试 flash 写）。不看 INFO 维数
         * （SMP 自 v1 起就有），只看链路；链路事件另会清会话。 */
        smp_service(link);

        /* COMPANION DSYN kit（5E-3 Task 13）：80 ms 防抖 + 按 lane 合并，一次一条。 */
        dsyn_service(link);

        /* COMPANION FM6 patch / 银行（5E-4 Task 18）：Live 150 ms 防抖，一次一条。 */
        fm6_service(link);

        /* 步数据维护（5D-0）：整轨 / 单步 / extras，到点才发请求；在 LIVE 轮询之前 */
        if (link && info_ok && valid && !upgrade) steps_service();

        /* 轮询时刻与等待时长：链路在、INFO 有效、快照有效才轮询（需要升级的固件不发 LIVE）；没有链路 / INFO /
         * 有效快照 ⇒ 1s 后再看（周期性读链路只是兜底，断开主要由 on_link 事件立刻标记） */
        now = xTaskGetTickCount();
        wait = pdMS_TO_TICKS(LIVE_PERIOD_IDLE_MS);
        if (link && info_ok && valid) {
            if (!upgrade && (TickType_t)(now - last_live) >= live_period()) {
                edp_live_t live;
                uint32_t sel_seq;
                xSemaphoreTake(s_mux, portMAX_DELAY);
                sel_seq = s_sel_seq;
                xSemaphoreGive(s_mux);
                if (fm1_session_live_status(&live, REQUEST_TIMEOUT) == ESP_OK) {
                    xSemaphoreTake(s_mux, portMAX_DELAY);
                    if (sel_seq != s_sel_seq && s_dev_sel < FM1_STATE_NTRK) {
                        live.sel = s_dev_sel; /* 回复发出时还是旧轨：请求在飞期间 TRACK 回执已改选，不拿它回退 */
                    }
                    fm1_state_apply_live(&s_state, &live);
                    if (live.sel < FM1_STATE_NTRK) s_dev_sel = live.sel;
                    xSemaphoreGive(s_mux);
                }
                last_live = xTaskGetTickCount();
                now = last_live;
            }
            const TickType_t left = live_period() - (TickType_t)(now - last_live);
            wait = left > 0 ? left : 1;
            if (!upgrade) {
                /* 步 push 静默对账到点时醒来（晚于下一次 LIVE 轮询就不必另设）*/
                uint32_t since;
                xSemaphoreTake(s_mux, portMAX_DELAY);
                since = s_trig.quiet && s_trig.pending == 0 && !s_trig.full && !s_extras_req
                            ? now_ms() - s_trig.last_ms : 0;
                xSemaphoreGive(s_mux);
                if (since != 0) {
                    const uint32_t left_ms = since >= FM1_STATE_STEP_QUIET_MS ? 1 : FM1_STATE_STEP_QUIET_MS - since;
                    const TickType_t q = pdMS_TO_TICKS(left_ms) > 0 ? pdMS_TO_TICKS(left_ms) : 1;
                    if (q < wait) wait = q;
                }
            }
        }
        /* DSYN 80 ms 防抖窗口到点即醒（不依赖 LIVE 轮询周期）。 */
        if (link) {
            uint32_t due;
            xSemaphoreTake(s_mux, portMAX_DELAY);
            due = fm1_dsyn_due_in(&s_dsyn, now_ms());
            if (fm1_fm6_due_in(&s_fm6, now_ms()) < due) due = fm1_fm6_due_in(&s_fm6, now_ms());
            xSemaphoreGive(s_mux);
            if (due != UINT32_MAX) {
                const TickType_t d = due > 0u ? pdMS_TO_TICKS(due) : 1u;
                if (d < wait) wait = d;
            }
        }
    }
}

/* 持 s_mux：这条 RELOAD 是不是自源的（判定是纯函数 fm1_state_self_reload_take_ext）。同一组 op 8 每条请求推一条
 * RELOAD：主标记接第一条、s_self_extra 的信用接后续各条（信用只在 FM1_STATE_SELF_EXTRA_MS 短窗内有效，不吞外部重载）。
 * SIMRELOAD（foreign）恒按外源。*/
static bool self_reload_take(uint32_t now, bool foreign)
{
    return !foreign && fm1_state_self_reload_take_ext(&s_self_reload, s_self_reload_ms, &s_self_extra, now);
}

/* 持 s_mux：应用一条 push（真 push 与 SIMRELOAD 测试钩子共用）。foreign = 强制按外源 RELOAD 处理（不看自源窗口）*/
static void push_apply(const edp_push_t *push, uint32_t now, bool foreign)
{
    fm1_state_apply_push(&s_state, push);
    if (push->cmd == EDP_CMD_STEP_CHANGED) {
        /* Late 且这一轨有草稿：忽略（屏幕是草稿；丢弃草稿时整轨重读）*/
        if (!fm1_draft_ignores_step_push(&s_draft, s_steps.d.track)) {
            fm1_state_steps_trig_step(&s_trig, &s_steps, push, now);
        }
    } else if (push->cmd == EDP_CMD_RELOAD) {
        const bool self = self_reload_take(now, foreign);
        s_song_refresh = true;

        if (self) {
            fm1_state_clear_reload(&s_state); /* 自源：参数不动，只重读步 */
        } else {
            fm1_draft_reload(&s_draft, false); /* 外源：设备整份重载过，有草稿的轨基底已变（SEND 前要确认）*/
        }
        fm1_state_steps_trig_reload(&s_trig);
        if (!foreign && push->has_track && push->track < FM1_STATE_NTRK) s_dev_sel = push->track; /* SIMRELOAD 不改选中轨 */
    }
}

/* fm1_cli 任务上下文（fm1_session_on_frame）：只应用一条 push 并唤醒工作壳，不阻塞、不打日志 */
static void on_push(const edp_push_t *push, void *user)
{
    TaskHandle_t task;

    (void)user;
    if (s_mux == NULL) return;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    push_apply(push, now_ms(), false);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

void fm1_state_task_on_link(bool present)
{
    TaskHandle_t task = NULL;

    /* fm1_cli 任务上下文：不发请求、不打日志；只取 s_mux（写方持锁期间只做内存写入）改标记并唤醒 */
    if (s_mux == NULL) return;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_link_seq++;
    if (!present) {
        fm1_state_mark_stale(&s_state);
        fm1_draft_init(&s_draft); /* 断线：草稿只属于这一段链路，全丢并回 Now */
        s_song.valid = false;
        s_song_refresh = false;
        fm1_song_link_down(&s_song); /* 上一次会话的 rc 不跨链路；未提交的写丢弃 */
        fm1_smp_link_down(&s_smp);   /* 上传会话结束并置 rc = 0xFF；空闲时保留上一次结果 */
        fm1_dsyn_link_down(&s_dsyn); /* DSYN 缓存与待发编辑清空；在飞 rc = 0xFF */
        fm1_fm6_link_down(&s_fm6);   /* FM6 缓存与待发编辑清空；在飞 rc = 0xFF */
    } else {
        s_fail_warned = false;
        s_retry_pending = false;
        s_song_refresh = true;
    }
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

esp_err_t fm1_state_task_start(void)
{
    const uint32_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    TaskHandle_t task = NULL;

    if (s_mux == NULL) {
        s_mux = xSemaphoreCreateMutexStatic(&s_mux_mem);
        s_load_mux = xSemaphoreCreateMutexStatic(&s_load_mux_mem);
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool already = s_task != NULL;
    s_dev_sel = SEL_UNKNOWN;
    fm1_draft_init(&s_draft);
    fm1_song_init(&s_song);
    fm1_smp_init(&s_smp);
    fm1_dsyn_init(&s_dsyn);
    fm1_fm6_init(&s_fm6);
    s_song_refresh = true;
    xSemaphoreGive(s_mux);
    if (already) return ESP_ERR_INVALID_STATE;
    if (xTaskCreateWithCaps(worker_task, "fm1_state", STATE_TASK_STACK, NULL, STATE_TASK_PRIO, &task,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "fm1_state 任务创建失败");
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_task = task;
    xSemaphoreGive(s_mux);
    fm1_session_set_push_cb(on_push, NULL);
    xTaskNotify(task, BIT_WAKE, eSetBits);
    ESP_LOGI(TAG, "fm1_state 工作壳就绪（栈 %u 字节、快照 %u + 步数据 %u + 暂存 %u 字节在 PSRAM）: internal_free %u -> %u 字节",
             STATE_TASK_STACK, (unsigned)sizeof s_state, (unsigned)sizeof s_steps, (unsigned)sizeof s_steps_stage,
             (unsigned)internal_before,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}

bool fm1_state_task_copy(fm1_state_t *out)
{
    bool ok;

    if (!lock_started()) return false;
    ok = fm1_state_copy(&s_state, out);
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_mutate(fm1_state_mutate_fn fn, void *user)
{
    TaskHandle_t task = NULL;
    bool reload;

    if (fn == NULL || !lock_started()) return false;
    fn(&s_state, user);
    reload = s_state.need_reload;
    task = s_task;
    xSemaphoreGive(s_mux);
    if (reload && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return true;
}

void fm1_state_task_request_reload(void)
{
    TaskHandle_t task = NULL;

    if (!lock_started()) return;
    fm1_state_request_reload(&s_state);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

esp_err_t fm1_state_task_load(fm1_state_load_step_t *step)
{
    esp_err_t ret;

    if (step == NULL || !lock_started()) return ESP_ERR_INVALID_STATE;
    xSemaphoreGive(s_mux); /* load_all 自己取 s_mux（非递归）：不能带着它进去 */
    ret = load_all(step);
    if (ret == ESP_OK) {
        /* 手动初载成功 = 链路与数据都没问题：解除工作壳的连败告警闸与退避（否则 s_retry_pending 留着，
         * 退避窗口内到达的 RELOAD push 会被当成「还在退避」而推迟） */
        xSemaphoreTake(s_mux, portMAX_DELAY);
        s_fail_warned = false;
        s_retry_pending = false;
        xSemaphoreGive(s_mux);
    }
    return ret;
}

void fm1_state_task_clear_reload(void)
{
    if (!lock_started()) return;
    fm1_state_clear_reload(&s_state);
    xSemaphoreGive(s_mux);
}

bool fm1_state_task_song_copy(sloop_song_config_t *out)
{
    bool ok;

    if (out == NULL || !lock_started()) return false;
    ok = s_song.valid;
    if (ok) *out = s_song.config;
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_song_busy(void)
{
    bool busy;

    if (!lock_started()) return false;
    busy = fm1_song_busy(&s_song);
    xSemaphoreGive(s_mux);
    return busy;
}

uint8_t fm1_state_task_song_rc(void)
{
    uint8_t rc;

    if (!lock_started()) return 0;
    rc = s_song.rc;
    xSemaphoreGive(s_mux);
    return rc;
}

bool fm1_state_task_song_request_write(const sloop_song_config_t *cfg)
{
    TaskHandle_t task;
    bool ok;

    if (!fm1_song_config_valid(cfg) || !lock_started()) return false;
    ok = fm1_song_start_write(&s_song, cfg);
    if (ok) s_song_refresh = false; /* 写序列末尾已经整份重读 */
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

void fm1_state_task_song_refresh(void)
{
    TaskHandle_t task;

    if (!lock_started()) return;
    s_song_refresh = true;
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

void fm1_state_task_song_cancel(void)
{
    TaskHandle_t task;

    if (!lock_started()) return;
    if (!s_song.writing) {
        xSemaphoreGive(s_mux);
        return;
    }
    fm1_song_cancel(&s_song);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

void fm1_state_task_song_result(const sync_req_t *req, const fm1_result_t *res)
{
    TaskHandle_t task;
    bool consumed;

    if (req == NULL || req->kind != SYNC_REQ_BK || !lock_started()) return;
    consumed = fm1_song_result(&s_song, req, res);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (consumed && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

/* ---- COMPANION 采样上传（5E-2 Task 9a；接口见 fm1_state_task.h） ------------------------------------------------ */

bool fm1_state_task_smp_upload(uint8_t slot, const uint8_t hdr[EDP_SMP_HDR_LEN], const uint8_t *data, size_t len)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_smp_start_upload(&s_smp, slot, hdr, data, len);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_smp_busy(void)
{
    bool busy;

    if (!lock_started()) return false;
    busy = fm1_smp_busy(&s_smp);
    xSemaphoreGive(s_mux);
    return busy;
}

uint8_t fm1_state_task_smp_rc(void)
{
    uint8_t rc;

    if (!lock_started()) return 0;
    rc = fm1_smp_rc(&s_smp);
    xSemaphoreGive(s_mux);
    return rc;
}

/* 只读的 SMP_INFO：不占上传会话、不写 FM-1。链路不在 / 请求失败 / 槽号越界 ⇒ false。 */
bool fm1_state_task_smp_info(uint8_t slot, sloop_store_sample_info_t *out)
{
    edp_smp_info_t info;

    if (out == NULL || slot >= FM1_SMP_SLOTS || !link_up()) return false;
    if (fm1_session_smp_info(&info, SMP_TIMEOUT) != ESP_OK) return false;
    return fm1_smp_info_fill(&info, slot, out);
}

/* 同步 SMP_ERASE：一次请求，不占上传会话（上传进行中 ⇒ INVALID_STATE，不发帧）。 */
esp_err_t fm1_state_task_smp_erase(uint8_t slot, uint8_t *rc)
{
    esp_err_t err;

    if (slot >= FM1_SMP_SLOTS || rc == NULL) return ESP_ERR_INVALID_ARG;
    if (!lock_started()) return ESP_ERR_INVALID_STATE;
    if (fm1_smp_busy(&s_smp)) {
        xSemaphoreGive(s_mux);
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(s_mux);
    if (!link_up()) return ESP_ERR_NOT_ALLOWED;
    *rc = 0;
    err = fm1_session_smp_erase(slot, rc, SMP_TIMEOUT);
    return err;
}

/* ---- COMPANION DSYN kit（5E-3 Task 13；接口见 fm1_state_task.h / fm1_dsyn.h） ------------------------------ */

bool fm1_state_task_dsyn_copy(uint8_t kit, sloop_dsyn_kit_t *out)
{
    TaskHandle_t task;
    bool ok, get = false;

    if (out == NULL || !lock_started()) return false;
    ok = fm1_dsyn_copy(&s_dsyn, kit, out);
    if (!ok) get = fm1_dsyn_get(&s_dsyn, kit); /* 未读：登记一次 GET，下一次读口再交付 */
    task = s_task;
    xSemaphoreGive(s_mux);
    if (get && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_dsyn_set(uint8_t kit, uint8_t lane, const uint8_t sound[22])
{
    TaskHandle_t task;
    bool ok;

    if (sound == NULL || !lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_dsyn_set(&s_dsyn, kit, lane, sound, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_dsyn_head(uint8_t kit, const char name[8], uint8_t crush, uint8_t src)
{
    TaskHandle_t task;
    bool ok;

    if (name == NULL || !lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_dsyn_head(&s_dsyn, kit, name, crush, src, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_dsyn_factory(uint8_t kit, uint8_t src)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_dsyn_factory(&s_dsyn, kit, src, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_dsyn_store(void)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_dsyn_store(&s_dsyn, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_dsyn_play(uint8_t kit, uint8_t lane, uint8_t velocity)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_dsyn_play(&s_dsyn, kit, lane, velocity);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

void fm1_state_task_dsyn_flush(void)
{
    TaskHandle_t task;

    if (!lock_started()) return;
    fm1_dsyn_flush(&s_dsyn);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

bool fm1_state_task_dsyn_busy(void)
{
    bool busy;

    if (!lock_started()) return false;
    busy = fm1_dsyn_busy(&s_dsyn);
    xSemaphoreGive(s_mux);
    return busy;
}

uint8_t fm1_state_task_dsyn_rc(void)
{
    uint8_t rc;

    if (!lock_started()) return 0;
    rc = fm1_dsyn_rc(&s_dsyn);
    xSemaphoreGive(s_mux);
    return rc;
}

bool fm1_state_task_dsyn_unsaved(void)
{
    bool unsaved;

    if (!lock_started()) return false;
    unsaved = fm1_dsyn_unsaved(&s_dsyn);
    xSemaphoreGive(s_mux);
    return unsaved;
}

/* ---- COMPANION FM6 patch / 银行（5E-4 Task 18；接口见 fm1_state_task.h / fm1_fm6.h） ---------------- */

bool fm1_state_task_fm6_copy(uint8_t track, uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    ok = fm1_fm6_copy(&s_fm6, track, patch);
    if (!ok) (void)fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_TRACK, track); /* 未读：登记 GET，下一拍再交付 */
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL && !ok) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_fm6_refresh(uint8_t track)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_TRACK, track);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_fm6_send(uint8_t track, const uint8_t patch[SLOOP_FM6_PATCH_SIZE], bool live)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_fm6_send(&s_fm6, track, patch, live, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_fm6_bank_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    ok = fm1_fm6_bank_copy(&s_fm6, index, patch);
    if (!ok) (void)fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_BANK, index);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL && !ok) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_fm6_factory_get(uint8_t index, uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    ok = fm1_fm6_factory_copy(&s_fm6, index, patch);
    if (!ok) (void)fm1_fm6_get(&s_fm6, EDP_FM6_TARGET_FACTORY, index);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL && !ok) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_fm6_bank_put(uint8_t index, const uint8_t patch[SLOOP_FM6_PATCH_SIZE])
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_fm6_bank_put(&s_fm6, index, patch, now_ms());
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_fm6_bank_erase(uint8_t index)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    if (!link_up()) {
        xSemaphoreGive(s_mux);
        return false;
    }
    ok = fm1_fm6_bank_erase(&s_fm6, index);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (ok && task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

bool fm1_state_task_fm6_list(edp_fm6_list_t *out)
{
    TaskHandle_t task;
    bool ok;

    if (!lock_started()) return false;
    ok = fm1_fm6_list_copy(&s_fm6, out);
    if (!ok) (void)fm1_fm6_list_request(&s_fm6);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL && !ok) xTaskNotify(task, BIT_WAKE, eSetBits);
    return ok;
}

void fm1_state_task_fm6_bank_refresh(void)
{
    TaskHandle_t task;

    if (!lock_started()) return;
    (void)fm1_fm6_list_request(&s_fm6);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}

bool fm1_state_task_fm6_busy(void)
{
    bool busy;

    if (!lock_started()) return false;
    busy = fm1_fm6_busy(&s_fm6);
    xSemaphoreGive(s_mux);
    return busy;
}

uint8_t fm1_state_task_fm6_rc(void)
{
    uint8_t rc;

    if (!lock_started()) return 0;
    rc = fm1_fm6_rc(&s_fm6);
    xSemaphoreGive(s_mux);
    return rc;
}

/* ---- 步数据（5D-0 Task 4）：回灌入口与读口 ------------------------------------------------------------------------------- */

/* 调用方持 s_mux：快照有效且步数据就是当前选中轨的 */
static bool steps_readable(void)
{
    return s_state.valid && fm1_state_steps_current(&s_steps, s_state.live.sel);
}

/* 持 s_mux 并确认已启动，取任务句柄供唤醒 */
static TaskHandle_t lock_started_task(void)
{
    if (!lock_started()) return NULL;
    return s_task;
}

void fm1_state_task_mark_self_reload(void)
{
    uint32_t now;

    if (!lock_started()) return;
    now = now_ms();
    if (s_self_reload && (uint32_t)(now - s_self_reload_ms) < FM1_STATE_SELF_RELOAD_MS) {
        if (s_self_extra != UINT8_MAX) s_self_extra++; /* 同一组里又一第条 op 8：多接一条自源 RELOAD */
    } else {
        s_self_extra = 0; /* 上一组的窗口已过：残留的计数作废（之后到的 RELOAD 一律按外源）*/
    }
    s_self_reload = true;
    s_self_reload_ms = now;
    xSemaphoreGive(s_mux);
}

void fm1_state_task_sel_echo(uint8_t track)
{
    TaskHandle_t task = lock_started_task();

    if (task == NULL) return;
    if (track < FM1_STATE_NTRK) {
        s_dev_sel = track;
        s_sel_seq++; /* 在飞的 LIVE 轮询 / 初载回复带着旧选中轨：见 worker_task 与 load_all */
    }
    xSemaphoreGive(s_mux);
    xTaskNotify(task, BIT_WAKE, eSetBits);
}

void fm1_state_task_steps_refresh_extras(void)
{
    TaskHandle_t task = lock_started_task();

    if (task == NULL) return;
    s_extras_req = true;
    xSemaphoreGive(s_mux);
    xTaskNotify(task, BIT_WAKE, eSetBits);
}

void fm1_state_task_step_refresh(uint8_t idx)
{
    TaskHandle_t task = lock_started_task();

    if (task == NULL) return;
    if (idx < EDP_NSTEP_MAX) s_trig.pending |= 1ull << idx;
    xSemaphoreGive(s_mux);
    xTaskNotify(task, BIT_WAKE, eSetBits);
}

bool fm1_state_task_steps_mutate(void (*fn)(fm1_state_steps_t *steps, void *user), void *user)
{
    if (fn == NULL || !lock_started()) return false;
    fn(&s_steps, user);
    xSemaphoreGive(s_mux);
    return true;
}

bool fm1_state_task_steps_copy(fm1_state_steps_t *out)
{
    if (out == NULL || !lock_started()) return false;
    (void)fm1_state_steps_copy(&s_steps, out); /* 版本一直变也照交：这是诊断口，由调用方看 version */
    xSemaphoreGive(s_mux);
    return true;
}

bool fm1_state_task_steps_valid(void)
{
    bool ok;

    if (!lock_started()) return false;
    ok = steps_readable();
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_step(uint8_t idx, edp_step_t *out)
{
    bool ok;

    if (!lock_started()) return false;
    ok = steps_readable() && fm1_state_steps_get_synth(&s_steps, idx, out);
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_drum_step(uint8_t idx, edp_drum_step_t *out)
{
    bool ok;

    if (!lock_started()) return false;
    ok = steps_readable() && fm1_state_steps_get_drum(&s_steps, idx, out);
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_micro(uint8_t idx, int8_t *nudge)
{
    bool ok;

    if (!lock_started()) return false;
    ok = steps_readable() && fm1_state_steps_micro(&s_steps, idx, nudge);
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_fill(uint8_t idx, uint8_t *cond)
{
    bool ok;

    if (!lock_started()) return false;
    ok = steps_readable() && fm1_state_steps_fill(&s_steps, idx, cond);
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_locks(edp_lock_t *out)
{
    bool ok;

    if (!lock_started()) return false;
    ok = steps_readable();
    if (ok) *out = s_steps.d.locks;
    xSemaphoreGive(s_mux);
    return ok;
}

/* ---- Late 草稿与 Now/Late（5D-1a Task 4；接口注释见 fm1_state_task.h；都不发帧）------------------------ */

void fm1_state_task_set_late(bool late)
{
    if (!lock_started()) return;
    fm1_draft_set_late(&s_draft, late);
    xSemaphoreGive(s_mux);
}

bool fm1_state_task_late(void)
{
    bool late;

    if (!lock_started()) return false;
    late = s_draft.late;
    xSemaphoreGive(s_mux);
    return late;
}

uint8_t fm1_state_task_draft_mask(void)
{
    uint8_t mask;

    if (!lock_started()) return 0;
    mask = fm1_draft_mask(&s_draft);
    xSemaphoreGive(s_mux);
    return mask;
}

bool fm1_state_task_draft_copy(uint8_t track, fm1_state_steps_data_t *out)
{
    bool ok;

    if (out == NULL || !lock_started()) return false;
    ok = fm1_draft_get(&s_draft, track, out);
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_step_current(uint8_t track, fm1_state_steps_data_t *out)
{
    const fm1_state_steps_data_t *cur = NULL;
    bool ok;

    if (out == NULL || !lock_started()) return false;
    ok = fm1_draft_current(&s_draft, &s_steps, track, &cur);
    if (ok) *out = *cur;
    xSemaphoreGive(s_mux);
    return ok;
}

bool fm1_state_task_draft_put(uint8_t track, uint8_t idx, const edp_step_t *step, const edp_drum_step_t *drum)
{
    bool ok;

    if (!lock_started()) return false;
    ok = fm1_draft_put(&s_draft, &s_steps, track, idx, step, drum);
    xSemaphoreGive(s_mux);
    return ok;
}

uint8_t fm1_state_task_draft_clear(uint8_t track, uint8_t len)
{
    uint8_t n;

    if (!lock_started()) return 0;
    n = fm1_draft_clear(&s_draft, &s_steps, track, len);
    xSemaphoreGive(s_mux);
    return n;
}

void fm1_state_task_draft_drop(uint8_t track)
{
    if (!lock_started()) return;
    (void)fm1_draft_drop(&s_draft, track);
    xSemaphoreGive(s_mux);
}

void fm1_state_task_drafts_discard(void)
{
    TaskHandle_t task = lock_started_task();

    if (task == NULL) return;
    fm1_draft_init(&s_draft);
    s_trig.full = true; /* 草稿期间忽略过这一轨的步 push：整轨重读一次对齐设备 */
    xSemaphoreGive(s_mux);
    xTaskNotify(task, BIT_WAKE, eSetBits);
}

/* ---- 5D-1b Task 5：基底已变（ADR-014 附录 A.9）---- */

uint8_t fm1_state_task_draft_reload_mask(void)
{
    uint8_t mask;

    if (!lock_started()) return 0;
    mask = fm1_draft_reload_mask(&s_draft);
    xSemaphoreGive(s_mux);
    return mask;
}

/* 自源的 op 8 刚入队、将要改 track 的图案：该轨有草稿 ⇒ 标基底已变（设备图案变了、草稿还是旧的）*/
void fm1_state_task_draft_mark_stale(uint8_t track)
{
    if (!lock_started()) return;
    (void)fm1_draft_mark_stale(&s_draft, track);
    xSemaphoreGive(s_mux);
}

/* 重载确认对话框的 DISCARD：只丢这一轨的草稿（留在 Late；其余轨的草稿不动）*/
void fm1_state_task_draft_discard(uint8_t track)
{
    if (!lock_started()) return;
    (void)fm1_draft_drop(&s_draft, track);
    s_trig.full = true; /* 草稿期间忽略过这一轨的步 push：丢弃后整轨重读对齐设备 */
    xSemaphoreGive(s_mux);
}

/* 测试钩子（console `SYNC SIMRELOAD <track>`）：把一条**外源** RELOAD push 喂给与真 push 同一条路径——有草稿的轨
 * 标基底已变、need_reload、整轨重读。push **不带选中轨字节**：s_dev_sel 与快照的 live.sel 都不动（选中轨取快照），
 * track 只是回显里的标签。不看自源窗口（要的就是「外源」的确定结果）；不发帧、不碰 FM-1。随后工作壳的初载只是读。
 * track ≥ NTRK ⇒ 无操作。 */
void fm1_state_task_sim_reload(uint8_t track)
{
    TaskHandle_t task;
    const edp_push_t push = {.cmd = EDP_CMD_RELOAD, .track = track, .has_track = false};

    if (track >= FM1_STATE_NTRK || !lock_started()) return;
    push_apply(&push, now_ms(), true);
    task = s_task;
    xSemaphoreGive(s_mux);
    if (task != NULL) xTaskNotify(task, BIT_WAKE, eSetBits);
}
