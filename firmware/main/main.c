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
#include "sloop_hal.h"
#include "sloop_state.h"
#include "sloop_ui.h"
#include "sys_selftest.h"
#include "tab5_keyboard.h"
#include "usb_fm1.h"

#include <stdatomic.h>
#include <string.h>

static const char *TAG = "sloop_tab5";

/* 回执回灌（DI-80，5D-0 Task 4）：fm1_ctrl 内核在队头弹出时按队列顺序回调（固件里跑在 fm1_ctrl 工作壳任务、持它
 * 的互斥量；SYNC FLUSH 时在控制台任务）。成功 ⇒ 设备值写回快照：参数 / 全局经 fm1_state_task_mutate（fm1_sync_result），
 * 步类写进步数据区（fm1_sync_result_steps）；失败（重试耗尽 / 断连 / flush）⇒ 乐观值留着等 push / 重载，只计数。
 * 为什么按序就够：内核只在队头弹出时回调，被合并掉的 SET 从没进过队列、没有回执 ⇒ 最后一份回执对应最后一次入队的
 * 编辑，快照收敛到设备最新值；中间的回执可能短暂盖掉更晚编辑的乐观值，但那正是设备此刻的值。执行端先入队后写
 * 乐观值（输入任务优先级高于工作壳），所以不存在「回执先于自己的乐观值」。
 * 锁序：只按 fm1_ctrl 互斥量 → fm1_state 互斥量进入，反向没有路径（fm1_state_task 不碰 fm1_ctrl）。回调里不得阻塞、
 * 不得再入队。s_results_* 是诊断计数（SYNC STATS 的 results_ok / results_fail）。 */
static _Atomic uint32_t s_results_ok, s_results_fail;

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
    if (!res->ok) {
        atomic_fetch_add(&s_results_fail, 1);
        return;
    }
    atomic_fetch_add(&s_results_ok, 1);
    (void)fm1_state_task_mutate(feedback_state, &ctx);
    (void)fm1_state_task_steps_mutate(feedback_steps, &ctx);
    if (ctx.steps == FM1_SYNC_RES_EXTRAS) fm1_state_task_steps_refresh_extras();
    if (req->kind == SYNC_REQ_TRACK) fm1_state_task_sel_echo(res->byte); /* 步数据按设备回显的选中轨重读 */
}

void app_fm1_feedback_stats(uint32_t *ok, uint32_t *fail)
{
    *ok = atomic_load(&s_results_ok);
    *fail = atomic_load(&s_results_fail);
}

/* 5B-3：FM-1 链路投影的只读提供者（规格 §3.1）。三个接口都是 spinlock 保护的结构体拷贝
 * （无阻塞），由状态层每拍 sync 在状态锁内调用；这里整结构体写入（先清零），valid 由状态层
 * 置位。product/version 定长拷贝并强制结尾 NUL（不依赖来源是否终止）。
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
}

static EXT_RAM_BSS_ATTR fm1_state_t s_exec_snap;
static EXT_RAM_BSS_ATTR sync_req_t s_exec_reqs[APP_STATE_PARAM_BATCH_MAX];

static void executor_optimistic(fm1_state_t *snap, void *user)
{
    fm1_sync_optimistic(snap, user);
}

/* state_apply 持状态锁调用：快照/请求数组放 PSRAM，避免占用 input/LVGL 栈。 */
static bool companion_executor(const edit_cmd_t *cmd, void *user)
{
    size_t n;

    (void)user;
    if (!fm1_state_task_copy(&s_exec_snap) || !s_exec_snap.valid || s_exec_snap.stale) return false;
    n = fm1_sync_xlate(cmd, &s_exec_snap, s_exec_reqs, APP_STATE_PARAM_BATCH_MAX);
    if (n == 0) return false;
    /* 一条命令可能翻成多条请求（非选中轨的换引擎/预置 = TRACK + SET）：整组预检、整组入队，
     * 不会只下发前半截。 */
    if (!fm1_ctrl_task_enqueue_group(s_exec_reqs, n)) return false;
    if (!fm1_state_task_mutate(executor_optimistic, (void *)cmd)) return false;
    if (cmd->type == CMD_SET_ENGINE || cmd->type == CMD_SET_PRESET) fm1_state_task_request_reload();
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
        /* 开机即启流（阶段 3 音频所有权，DI-8）：UI 渲染与音频并行；诊断命令
         * （ENG SELFTEST/AUD TONE/离线 PERF）需先 ENG AUDIO OFF。失败不阻断启动。*/
        esp_err_t audio_ret = sloop_hal_audio_start(sloop_core_render);
        if (audio_ret != ESP_OK) {
            ESP_LOGE(TAG, "音频流启动失败: %s（引擎静默，ENG AUDIO ON 可重试）",
                     esp_err_to_name(audio_ret));
        }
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
    state_set_executor(companion_executor, NULL);

    /* 5B-3：链路投影 provider——状态层每拍 sync 在状态锁内读三个只读接口填充 app_state_t.link
     * （Device 页只读该投影）。UI 启动前注册，首个 tick 起即有投影；未注册时投影全零。 */
    state_set_link_provider(link_provider);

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
