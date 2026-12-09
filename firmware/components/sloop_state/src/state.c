/* sloop_state：AppState 容器、互斥、快照同步与复制（cmd.c 负责 EditCmd 分发）。 */
#include "state_internal.h"

#include <stdbool.h>
#include <string.h>

#include "sloop_store.h" /* sloop_store_note_activity（自动存档的活动计时） */
#include "sloop_hal.h"  /* 平台设置投影（sloop_hal_settings_* 的 getter） */

#ifdef HOST_TEST
/* host 单测单线程：互斥为空实现；设备上用 FreeRTOS mutex（见下）。 */
void state_lock(void) {}
void state_unlock(void) {}
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static SemaphoreHandle_t s_mutex;

void state_lock(void)
{
    if (s_mutex != NULL) xSemaphoreTake(s_mutex, portMAX_DELAY);
}

void state_unlock(void)
{
    if (s_mutex != NULL) xSemaphoreGive(s_mutex);
}
#endif

uint32_t state_now_ms(void)
{
#ifdef HOST_TEST
    return 0; /* host 单测没有自动存档（stub_engine.c 的 note_activity 空实现） */
#else
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
#endif
}

static app_state_t s_state;
static bool s_inited;
static state_executor_t s_executor; /* 联动模式的执行端（state_set_executor 注册；HOST_TEST 下随 state_init 清零） */

app_state_t *state_locked(void)
{
    return &s_state;
}

/* ---- P4-D Task 6：DSYN / FM6 patch 投影（调用方持 state_lock） ------------------
 * dsyn 按**当前选择**读：kit/lane 是 UI 局部态（与 step_window 同类），不是引擎真值；
 * dirty 取存储层的 DSU 记账（DSYN 编辑置位、任何成功的 settings 写清）。读失败（诊断
 * 冻结）时保留上一次的 22B/名字，dirty 仍如实刷新。
 * fm6p 按选中轨读：非 FM6 **合成**轨回 NOT_ALLOWED 且快照带 engine_ok=0——保留
 * patch/slot（UI 显示锁定）；鼓轨（TRK_DRUM = 3、NPART = 3 ⇒ 越界）与越界轨回
 * INVALID_ARG、诊断冻结回 INVALID_STATE，这两种情况把快照清零（没有可显示的
 * live patch）。 */
void state_refresh_dsyn_locked(void)
{
    sloop_dsyn_sound_t snd;
    char name[SLOOP_DSYN_NAME + 1];
    uint8_t crush = 0, src = 0;
    if (sloop_core_dsyn_read(s_state.dsyn.kit, s_state.dsyn.lane, &snd, name, &crush, &src) ==
        ESP_OK) {
        memcpy(s_state.dsyn.sound, snd.sound, sizeof s_state.dsyn.sound);
        memcpy(s_state.dsyn.name, name, sizeof s_state.dsyn.name);
        s_state.dsyn.crush = crush;
        s_state.dsyn.src = src;
    }
    s_state.dsyn.dirty = sloop_store_dsu_dirty() ? 1u : 0u;
}

void state_refresh_fm6_locked(void)
{
    sloop_fm6_patch_snapshot_t snap;
    esp_err_t ret = sloop_core_fm6_patch(s_state.core.selected_track, &snap);
    if (ret == ESP_OK || ret == ESP_ERR_NOT_ALLOWED) {
        s_state.fm6p = snap;
    } else {
        memset(&s_state.fm6p, 0, sizeof s_state.fm6p);
    }
}

/* ---- P4-E Task 4：settings 生效副本 / 平台设置投影（调用方持 state_lock）-------------
 * 两个来源都是无锁的 RAM 读（store 的 s_set 不取锁、HAL 的 getter 读字节），不引入新的
 * 锁序。在状态锁内读：与 state_apply 内的 CMD_SETTINGS_SET / CMD_SYS_* 串行化，sync 不会
 * 把这些命令之前的旧值写回投影；console 直调（STORE SETTINGS SET / DISP BRIGHT）不经过
 * 状态锁，差的一拍由下一拍 sync 自愈。 */
void state_refresh_settings_locked(void)
{
    const sloop_settings_t *st = sloop_store_settings();
    s_state.settings.palette = (uint8_t)st->f.palette;
    s_state.settings.lowcut = (uint8_t)st->f.lowcut;
    s_state.settings.zoom = (uint8_t)st->f.zoom;
    s_state.settings.lights = (uint8_t)st->f.lights_lvl;
    s_state.settings.theme_on = (uint8_t)st->f.theme_on;
    s_state.settings.theme_valid = st->theme_valid ? 1u : 0u;
    s_state.settings.reso = (uint8_t)st->f.flt_reso;
    s_state.settings.dirty = st->dirty ? 1u : 0u;
    memcpy(s_state.settings.theme_name, st->theme_name, sizeof s_state.settings.theme_name);
}

void state_refresh_sound_locked(void)
{
    sloop_core_sound_read(s_state.core.selected_track, &s_state.sound);
}

void state_refresh_sys_locked(void)
{
    s_state.sys.bright = sloop_hal_settings_bright();
    s_state.sys.vol = sloop_hal_settings_volume();
    s_state.sys.out = sloop_hal_settings_output();
    s_state.sys.nvs_dirty = sloop_hal_settings_nvs_dirty() ? 1u : 0u;
}

/* 5B-3：FM-1 链路投影（调用方持 state_lock）。provider 由 main.c 注册，内部只做三个只读接口
 * 的结构体拷贝（spinlock、无阻塞），锁序恒为 state mutex → usb spinlock 一个方向。未注册 ⇒
 * 全零。只在 state_sync_from_engine 的写回里调（每拍一次），整份刷新（state_refresh_locked）
 * 不动它：链路数据不是引擎真值。
 * 5D-1a：provider 还经 out->seq_status_rc 交付回执的设备侧结果（fm1_ctrl 的回执回调不得取状态锁）：
 * 调用后写进 seq_status 并清零，投影里不留。 */
static void (*s_link_provider)(state_link_t *out);

/* 5E-2 Task 8：媒体面（采样导入 job）provider 与 LOCAL 导入执行端。两者都由 main.c 注册；
 * provider 只在每拍 sync 的写回里调，执行端只在 CMD_SAMPLE_IMPORT 的 LOCAL 分支里调。 */
static void (*s_media_provider)(app_media_t *out, void *arg);
static void *s_media_arg;
static state_sample_import_fn s_sample_import;
static void *s_sample_import_arg;

/* ADR-015 §5：模式切换的音频钩子（main.c 注册 sloop_rec_monitor）。 */
static state_mode_audio_fn s_mode_audio;
static void *s_mode_audio_user;

static void state_refresh_link_locked(void)
{
    if (s_link_provider != NULL) {
        s_link_provider(&s_state.link);
        s_state.link.valid = true;
        if (s_state.link.seq_status_rc != 0u) {
            s_state.seq_status = s_state.link.seq_status_rc;
            s_state.link.seq_status_rc = 0u;
        }
    } else {
        memset(&s_state.link, 0, sizeof s_state.link);
    }
}

/* 5E-2 Task 8：媒体投影（调用方持 state_lock）。provider 整份写临时 app_media_t，这里只
 * 采纳 sample_job 与 5E-6 的 rec；未注册 ⇒ 清零。 */
static void state_refresh_media_locked(void)
{
    if (s_media_provider != NULL) {
        app_media_t media;
        memset(&media, 0, sizeof media);
        s_media_provider(&media, s_media_arg);
        s_state.sample_job = media.sample_job;
        s_state.media_rec = media.rec;
    } else {
        memset(&s_state.sample_job, 0, sizeof s_state.sample_job);
        memset(&s_state.media_rec, 0, sizeof s_state.media_rec);
    }
}

void state_init(void)
{
#ifndef HOST_TEST
    /* 设备上只算一次：重复调用不得清掉 UI 正在用的 AppState（只补建互斥）。 */
    if (s_inited) return;
    if (s_mutex == NULL) s_mutex = xSemaphoreCreateMutex();
#else
    /* host 单测每个用例都要一份干净的 AppState，重复调用等价于重置。 */
#endif
    memset(&s_state, 0, sizeof(s_state));
    s_state.last_param.id = 0xFF; /* 0 是合法参数 id：必须显式表示「还没碰过参数」 */
    sloop_core_read(&s_state.core);
    s_state.focus_track = s_state.core.selected_track;
    /* 参数投影与 core 同拍初化（p = 选中轨，g = 全局） */
    sloop_core_read_params(s_state.core.selected_track, s_state.p, s_state.g);
    /* 录音投影同拍初化（一次性 take 结果在开机时必为空） */
    sloop_seq_rec_read(&s_state.rec);
    /* Live 读口投影（5D-2 Task 3；LOCAL 的 punch/THROW/master/REC/电平） */
    sloop_seq_live_read(&s_state.live);
    /* arranger 只读投影（SONG 页/TRANSPORT 状态行） */
    sloop_seq_song_read(&s_state.song);
    /* DSYN / FM6 patch 投影（选择从 0/0 开始；dirty 取存储层记账） */
    state_refresh_dsyn_locked();
    state_refresh_fm6_locked();
    /* settings 生效副本 / 平台设置投影（开机默认或上一次落盘的值） */
    state_refresh_settings_locked();
    state_refresh_sys_locked();
    /* SOUND 页投影（选中轨的引擎/预置/kit 名） */
    state_refresh_sound_locked();
    /* 步窗默认 {0,0,16}：memset 后 len 为 0，必须显式给出（否则窗口为空） */
    s_state.window.bank = 0;
    s_state.window.window_start = 0;
    s_state.window.window_len = APP_STATE_STEPS;
    s_executor.fn = NULL; /* host：每个用例一份干净的执行端注册表（设备：只在此处清一次） */
    s_executor.user = NULL;
    s_inited = true;
}

void state_get_copy(app_state_t *out)
{
    if (out == NULL) return;
    state_lock();
    *out = s_state;
    state_unlock();
}

void step_window(step_window_t *out)
{
    if (out == NULL) return;
    state_lock();
    *out = s_state.window;
    state_unlock();
}

void state_sync_from_engine(void)
{
    /* 5D-2 Task 3：Live 读口（LOCAL 的 punch/THROW/master/REC/电平）。电平表**读即消费**峰值，
     * 所以每拍只取一次（放在重试循环外：循环内的两次 attempt 不该把同一段的峰值读两遍）。
     * 与下面几次引擎读一样在状态锁外取——不让引擎锁排队挡住输入任务。 */
    sloop_live_t live;
    sloop_seq_live_read(&live);
    /* 步窗与 DSYN 选择都是 UI 局部态（state 所有）。sync 在状态锁外读引擎（避免把输入
     * 任务堵在音频块的引擎锁后面），因此取快照与写回之间可能插入一次 CMD_SET_WINDOW /
     * state_set_dsyn_select：写回前复核两者，变了就按新值重取一次（最多两次）——否则会把
     * 旧基的投影留在 AppState 一拍，而 EDIT 擦除/DSYN 旋钮读的是这份投影。 */
    for (uint32_t attempt = 0; attempt < 2u; attempt++) {
        step_window_t win;
        uint8_t dsyn_kit, dsyn_lane;
        state_lock();
        win = s_state.window;
        dsyn_kit = s_state.dsyn.kit;
        dsyn_lane = s_state.dsyn.lane;
        state_unlock();

        sloop_core_snapshot_t snap;
        /* snapshot 的 step[][]/dstep[] 是窗口列投影（基 = win.window_start）。
         * 窗口快照在同一把引擎锁里取完 16 列（不是逐列 read_step），取锁次数仍为 1。 */
        sloop_core_read_window(win.window_start, &snap);
        /* 参数投影同拍取（第二次短锁）：p 的轨别取快照里的选中轨，与 core 一致；
         * 不逐项读 71+50 个参数。写回前与窗口一起复核。
         * 注意这是**多个快照**（窗口 + 参数 + DSYN + FM6 patch）而非一个原子快照：各次
         * 取锁之间若发生选轨/参数写/外部改动，本次写回的字段可能差一拍（≤1 个 sync
         * 周期，下一拍自愈）。与既有 core 快照语义一致；选中轨切换本身在 cmd_select_track
         * 里已即时刷新 p[]，不会出现「标题/参数跨轨」的帧。 */
        int16_t param_p[SLOOP_CORE_P_COUNT];
        int16_t param_g[SLOOP_CORE_G_COUNT];
        sloop_core_read_params(snap.selected_track, param_p, param_g);

        /* DSYN 按选择读、FM6 patch 按选中轨读（spec §4.3：每拍各一次）。 */
        sloop_dsyn_sound_t dsyn_snd;
        char dsyn_name[SLOOP_DSYN_NAME + 1];
        uint8_t dsyn_crush = 0, dsyn_src = 0;
        bool dsyn_ok = sloop_core_dsyn_read(dsyn_kit, dsyn_lane, &dsyn_snd, dsyn_name,
                                            &dsyn_crush, &dsyn_src) == ESP_OK;
        bool dsu_dirty = sloop_store_dsu_dirty();
        sloop_fm6_patch_snapshot_t fm6_snap;
        esp_err_t fm6_ret = sloop_core_fm6_patch(snap.selected_track, &fm6_snap);
        sloop_sound_snapshot_t sound;
        sloop_core_sound_read(snap.selected_track, &sound);

        state_lock();
        if (s_state.window.window_start == win.window_start &&
            s_state.dsyn.kit == dsyn_kit && s_state.dsyn.lane == dsyn_lane) {
            /* 全部字段取引擎真值：选轨/mute/solo 已由引擎写入口落地（sloop_core_select/
             * set_mute/set_solo），本层不再持有，也不做任何例外保持。窗口本身不被 sync
             * 改写；窗口基与快照基一致才写回（否则按新窗口重取）。 */
            if (snap.selected_track != s_state.core.selected_track)
                s_state.focus_track = snap.selected_track;
            s_state.core = snap;
            memcpy(s_state.p, param_p, sizeof(param_p));
            memcpy(s_state.g, param_g, sizeof(param_g));
            if (dsyn_ok) {
                memcpy(s_state.dsyn.sound, dsyn_snd.sound, sizeof s_state.dsyn.sound);
                memcpy(s_state.dsyn.name, dsyn_name, sizeof s_state.dsyn.name);
                s_state.dsyn.crush = dsyn_crush;
                s_state.dsyn.src = dsyn_src;
            }
            s_state.dsyn.dirty = dsu_dirty ? 1u : 0u;
            if (fm6_ret == ESP_OK || fm6_ret == ESP_ERR_NOT_ALLOWED) {
                s_state.fm6p = fm6_snap;
            } else {
                memset(&s_state.fm6p, 0, sizeof s_state.fm6p);
            }
            s_state.sound = sound;
            /* 录音快照只在写回成功的这一拍读一次：take 结果是一次性的（读即消费），
             * 重试循环里读会把结果丢在第一次 attempt 上。 */
            sloop_seq_rec_read(&s_state.rec);
            sloop_seq_song_read(&s_state.song);
            /* settings dirty 由 1s 任务清、NVS 由同一静默窗口提交：每拍重取才能把
             * 「已落盘」（set_dirty / set_nvs 归 0）反映给 UI/console。 */
            state_refresh_settings_locked();
            state_refresh_sys_locked();
            state_refresh_link_locked();
            state_refresh_media_locked();
            s_state.live = live;
            state_unlock();
            return;
        }
        state_unlock();
    }
    /* 连续两次窗口/选择变更（极端交错）：本次不写投影，下一拍按最新值重取并自愈 */
}

void state_set_page(uint8_t page)
{
    if (page >= APP_STATE_PAGES) return;
    state_lock();
    s_state.page = page;
    state_unlock();
}

void state_set_focus(uint8_t track, uint8_t step)
{
    state_lock();
    if (track < APP_STATE_TRACKS) s_state.focus_track = track;
    /* 焦点步是窗口列：窗口外的隐藏列不可聚焦（窗口缩小后旧焦点已由 SET_WINDOW 夹住） */
    if (step < s_state.window.window_len) s_state.focus_step = step;
    state_unlock();
    /* 只移焦点（不发声、不改引擎）也是一次面板动作：上游按「面板被碰过」计空闲
     * （ui_input_ms），否则边看边移焦点时自动存档会在用户眼前写 flash。 */
    sloop_store_note_activity(state_now_ms());
}

void state_set_layer(uint8_t mask)
{
    state_lock();
    s_state.layer_held = mask;
    state_unlock();
}

void state_set_dsyn_select(uint8_t kit, uint8_t lane)
{
    state_lock();
    s_state.dsyn.kit = kit < SLOOP_DSYN_KITS ? kit : (uint8_t)(SLOOP_DSYN_KITS - 1u);
    s_state.dsyn.lane = lane < SLOOP_DSYN_LANES ? lane : (uint8_t)(SLOOP_DSYN_LANES - 1u);
    state_refresh_dsyn_locked();
    state_unlock();
}

/* 窄读访问器（契约见 sloop_state.h）：各自在状态锁内读一个字段/一小块，不拷整份 AppState。 */
uint8_t state_read_layer_held(void)
{
    state_lock();
    uint8_t mask = s_state.layer_held;
    state_unlock();
    return mask;
}

uint8_t state_selected_track(void)
{
    state_lock();
    uint8_t track = s_state.core.selected_track;
    state_unlock();
    return track;
}

uint8_t state_selected_engine(void)
{
    state_lock();
    uint8_t track = s_state.core.selected_track;
    uint8_t engine = track < APP_STATE_TRACKS - 1u ? s_state.core.trk[track].engine : 0u;
    state_unlock();
    return engine;
}

int16_t state_read_p(uint8_t id)
{
    state_lock();
    int16_t v = id < SLOOP_CORE_P_COUNT ? s_state.p[id] : 0;
    state_unlock();
    return v;
}

int16_t state_read_g(uint8_t id)
{
    state_lock();
    int16_t v = id < SLOOP_CORE_G_COUNT ? s_state.g[id] : 0;
    state_unlock();
    return v;
}

void state_read_sound(sloop_sound_snapshot_t *out)
{
    if (out == NULL) return;
    state_lock();
    *out = s_state.sound;
    state_unlock();
}

/* 5D-2 Task 3：Live 读口投影（LOCAL）。取的是每拍 sync 拍好的那一份，不在这里取引擎锁。 */
void state_read_live(sloop_live_t *out)
{
    if (out == NULL) return;
    state_lock();
    *out = s_state.live;
    state_unlock();
}

void state_read_rec(sloop_rec_snapshot_t *out)
{
    if (out == NULL) return;
    state_lock();
    *out = s_state.rec;
    state_unlock();
}

uint8_t state_sound_status(void)
{
    state_lock();
    uint8_t st = s_state.sound_status;
    state_unlock();
    return st;
}

uint8_t state_read_seq_status(void)
{
    state_lock();
    uint8_t st = s_state.seq_status;
    state_unlock();
    return st;
}

bool state_take_selftest_request(void)
{
    state_lock();
    bool pending = s_state.selftest_req != 0;
    s_state.selftest_req = 0;
    state_unlock();
    return pending;
}

void state_set_selftest_result(uint32_t ran, uint32_t failed)
{
    state_lock();
    s_state.selftest_ran = ran;
    s_state.selftest_failed = failed;
    s_state.selftest_done = 1;
    s_state.settings_status = APP_SETTINGS_OK;
    state_unlock();
}

void state_set_selftest_available(bool available)
{
    state_lock();
    s_state.selftest_unavailable = available ? 0 : 1;
    state_unlock();
}

void state_set_link_provider(void (*fn)(state_link_t *out))
{
    state_lock();
    s_link_provider = fn;
    if (fn == NULL) memset(&s_state.link, 0, sizeof s_state.link);
    state_unlock();
}

void state_set_media_provider(void (*fn)(app_media_t *out, void *arg), void *arg)
{
    state_lock();
    s_media_provider = fn;
    s_media_arg = arg;
    if (fn == NULL) {
        memset(&s_state.sample_job, 0, sizeof s_state.sample_job);
        memset(&s_state.media_rec, 0, sizeof s_state.media_rec);
    }
    state_unlock();
}

void state_set_sample_import(state_sample_import_fn fn, void *user)
{
    state_lock();
    s_sample_import = fn;
    s_sample_import_arg = user;
    state_unlock();
}

state_sample_import_t state_sample_import_locked(void)
{
    state_sample_import_t reg = { s_sample_import, s_sample_import_arg };
    return reg;
}

void state_read_sample_job(app_sample_job_t *out)
{
    if (out == NULL) return;
    state_lock();
    *out = s_state.sample_job;
    state_unlock();
}

void state_refresh_locked(void)
{
    /* 调用方持 state_lock：窗口在此期间不会被 CMD_SET_WINDOW 改，故不需要 sync 的
     * 窗口复核循环。取快照的锁序与编辑命令一致（state → engine）；引擎锁只包住
     * 快照读取，存储层从不持有引擎锁做 flash 擦写（ADR-009 §3）。 */
    sloop_core_snapshot_t snap;
    int16_t param_p[SLOOP_CORE_P_COUNT];
    int16_t param_g[SLOOP_CORE_G_COUNT];
    sloop_core_read_window(s_state.window.window_start, &snap);
    sloop_core_read_params(snap.selected_track, param_p, param_g);
    if (snap.selected_track != s_state.core.selected_track)
        s_state.focus_track = snap.selected_track;
    s_state.core = snap;
    memcpy(s_state.p, param_p, sizeof(param_p));
    memcpy(s_state.g, param_g, sizeof(param_g));
    state_refresh_dsyn_locked();
    state_refresh_fm6_locked();
    sloop_seq_rec_read(&s_state.rec);
    sloop_seq_song_read(&s_state.song);
    state_refresh_settings_locked();
    state_refresh_sys_locked();
    state_refresh_sound_locked();
}

/* ---- 5C-3 Task 1：执行端注册与双模式切换（ADR-014） -----------------------------
 * 执行端只是注册表：分派在 cmd.c 的 state_apply。切换动作在状态锁内调引擎（锁序 state →
 * engine，与编辑命令一致）；两段都是纯数据函数（投影 ↔ 记录），引擎调用集中在 state_set_mode。 */
state_executor_t state_executor_locked(void)
{
    return s_executor;
}

void state_set_executor(state_executor_fn fn, void *user)
{
    state_lock();
    s_executor.fn = fn;
    s_executor.user = user;
    state_unlock();
}

/* 冻结记录 ← 投影（持锁）。 */
static void local_session_capture(app_state_t *s)
{
    s->local.was_playing = s->core.playing;
    s->local.selected_track = s->core.selected_track;
    for (uint32_t k = 0; k < APP_STATE_TRACKS; k++) {
        s->local.mute[k] = s->core.trk[k].mute;
        s->local.solo[k] = s->core.trk[k].solo;
    }
}

/* 投影 ← 冻结记录（持锁）。 */
static void local_session_restore(app_state_t *s)
{
    for (uint32_t k = 0; k < APP_STATE_TRACKS; k++) {
        s->core.trk[k].mute = s->local.mute[k];
        s->core.trk[k].solo = s->local.solo[k];
    }
    s->core.selected_track = s->local.selected_track;
    if (s->core.selected_track < APP_STATE_TRACKS) s->focus_track = s->core.selected_track;
}

void state_set_mode_audio(state_mode_audio_fn fn, void *user)
{
    state_lock();
    s_mode_audio = fn;
    s_mode_audio_user = user;
    state_unlock();
}

void state_set_mode(app_mode_t mode)
{
    if (mode != APP_MODE_LOCAL && mode != APP_MODE_COMPANION) return;
    state_lock();
    app_state_t *s = state_locked();
    if (s->mode == mode) {
        state_unlock();
        return;
    }
    const state_mode_audio_fn audio = s_mode_audio;
    void *const audio_user = s_mode_audio_user;

    if (mode == APP_MODE_COMPANION) {
        /* 顺序固定（ADR-015 §5）：静音 → 停走带 → 开监听（钩子）。先静音再停走带：切换的这一刻起
         * 本地不得出声。停止请求在下一音频块被消费（seq_stop：释放声部、还原参数锁），投影立即
         * 反映（与 cmd_play 同口径）。即使已停止也发：若有一个待消费的启动请求，这里把它取消掉
         * ——ENG SNAP playing 在联动期间恒 0。钩子在静音之后：UAC 是唯一声源。 */
        local_session_capture(s);
        sloop_core_output_mute(true);
        sloop_core_play(false);
        s->core.playing = false;
        if (audio != NULL) audio(APP_MODE_COMPANION, audio_user);
        s->mode = mode;
        state_unlock();
        return;
    }

    /* 回 LOCAL：先关监听（钩子），再持锁恢复会话与解除静音——解除静音时监听已经停止，
     * 切换瞬间既不会双声源也不会两者都静音。钩子在状态锁外（只读注册表），实现必须非阻塞。 */
    state_unlock();
    if (audio != NULL) audio(APP_MODE_LOCAL, audio_user);
    state_lock();
    s = state_locked();
    if (s->mode == mode) { /* 并发重复切换：另一个调用已经完成 */
        state_unlock();
        return;
    }
    /* 记录经引擎写入口落回（正常情况下与现值相同）；解除静音；走带保持停止（ADR-014 §4）。 */
    uint8_t solo = 0;
    for (uint32_t k = 0; k < APP_STATE_TRACKS; k++) {
        sloop_core_set_mute(k, s->local.mute[k] != 0u);
        if (s->local.solo[k] != 0u) solo |= (uint8_t)(1u << k);
    }
    sloop_core_set_solo(solo);
    sloop_core_select(s->local.selected_track);
    local_session_restore(s);
    sloop_core_output_mute(false);
    s->mode = mode;
    state_unlock();
}

app_mode_t state_mode(void)
{
    state_lock();
    app_mode_t mode = s_state.mode;
    state_unlock();
    return mode;
}
