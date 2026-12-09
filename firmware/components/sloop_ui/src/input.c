/*
 * sloop_ui InputManager：Tab5 Keyboard 事件码 → 层模型 → EditCmd（ADR-006）
 *
 * 唯一入口 sloop_ui_input_key(code, down)，两条路径共用：
 *  - input 任务（本文件）：tab5_kb_poll() 按 INPUT_POLL_TICKS 取事件（100Hz tick 下
 *    10ms，见下方 tick 地板说明），优先级 4（低于音频 5）；
 *  - console 注入 `KEY <code> <down|up>`（console.c），与物理按键同入口。
 * code 为 tab5_keyboard.h 的事件码（row<<4|col），键名见 tab5_kb_key_name()。
 *
 * 映射表（k_bindings）：{code, layer, action, param}。查表两遍——先找「所持层」
 * 的条目（同码多条按表层序，GLO > SEL > EDIT），没有再落基础层。因此层内功能
 * 覆盖同键的基础功能（如 EDIT 层 c/d/e/g 是音名键而不是演奏键），而方向键/走带
 * 这类未进层的键在任何层下都可用。
 *
 * 层键：Sym=FX（5C-3 起只有 Sym+enter = 切换 LOCAL/COMPANION，其余仍只置位 layer_held 位）、
 * Aa=EDIT、Ctrl=SEL、Alt=GLO；
 * 按住生效（DI-4 子集：键盘固件逐键独立上报 down/up，组合不吞事件——见
 * docs/design/006-keyboard-mapping.md）。layer_held 写 AppState（state_set_layer）。
 * 演奏键只在「无层或仅 FX」时发声：EDIT/SEL/GLO 按住期间演奏键不弹音符。
 *
 * 演奏路由（P4-C Task 6；5D-2 起选中轨取 `sloop_ui_selected_track()`——两模式同源，COMPANION 下
 * 跟随设备选中轨而不是冻结的本地副本）：选中合成轨走 24 音矩阵（`CMD_NOTE_ON/OFF`）；选中鼓轨
 * 走 `input_map.h` 的 16 lane 表（`CMD_DRUM_HIT`，松开 v=0），其它演奏键在鼓轨忽略
 * （不回落合成轨 0）。space 是**物理 PLAY 键**（`CMD_PLAY_BUTTON`，free take drop），
 * `0` = REC 切换，`-` 按住 = FILL，`+` 点按 = FILL NEXT（ADR-006）。
 *
 * 八度移转（DI-53）：del = −1、backspace = +1（基础层，任何层下可用），钳位 ±3，两键同按 = 0。
 * 只改 note-on 的音高（基音 + 键偏移 + 八度×12）；松开用按下时记下的音高，鼓轨不受影响。
 *
 * 参数页路由（ADR-008 §8）：当前页是参数页（GLOBAL/FX/ANALOG…）时，←/→ 在槽位间
 * 移动焦点、↑/↓ 调焦点槽的值（经 sloop_ui_param_*，只写状态层；控件由 30ms UI
 * 定时器刷新），不再驱动 STEP 焦点列/轨焦点。
 *
 * FILE 页路由（P4-B Task 12）：当前页是 PROJECTS/PRESETS 时 ←/→ 选槽、ENTER = LOAD
 * （经 sloop_ui_file_*，同样只写状态层/页内局部态；SAVE/ERASE 只走触摸按钮与 console，
 * 避免与演奏键冲突——spec §4.5）。
 *
 * 旧 STEP 页的路由（P4-C Task 9 的焦点环 / ENTER / 选中 lane）已随页面在 5D-1b 退役；
 * 鼓格的触摸编辑与键盘光标都在 Sequencer 页（page_seq.c）。
 *
 * TRANSPORT 页的键盘路由（工具焦点环、LVL/RAT/MIC/SPAN/SLIDE/ROT/LEN/TRANS 调值）
 * 已随页面在 5D-2 Task 6 退役：走带/录音在 Live 页与物理键，pattern 工具在 Sequencer
 * 第二行，步字段编辑在步对话框/EDIT 层。
 *
 * SONG 页路由（P4-C Task 11）：←/→ 在歌曲条目间移动选中项、↑/↓ 在 A–D section 卡
 * 间移动、ENTER = LOAD 选中 section（与页面 LOAD chip 同一条 CMD_SECTION_LOAD）。
 * 选中项是 UI 局部态（page_song.c 静态字节），状态改写只走状态层命令。
 *
 * MIXER 页路由（5B-2）：←/→ 选轨（4 轨环绕、留页）、↑/↓ 选中轨电平 ±1（CMD_SET_PARAM
 * 写 P_LEVEL）、ENTER = EDIT（选中轨 + 异步请求切 SOUND 页，与 EDIT 按钮同一动作函数）。
 * 都经 page_mixer.c 的 sloop_ui_mixer_*，不取 LVGL 锁，控件由 30ms UI 定时器刷新。
 *
 * SEQUENCER 页路由（5D-1a Task 3）：←/→ 选中步（0..LEN−1 环绕）、↑/↓ 选中鼓 lane（0..15 环绕）、
 * ENTER = 切换光标格的 lane 位（CMD_DRUM_STEP_WRITE，与点格同一动作函数；联动下被拒并提示）。
 * 都经 page_seq.c 的 sloop_ui_seq_*，不取 LVGL 锁；描边 / 滚进视口 / 状态行由 30ms 拍落地。
 * 步编辑对话框（5D-1b Task 8）开着时同一组键改走它：←/→ 上一步 / 下一步、esc 关闭、ENTER / ↑/↓ 无动作；
 * 合成步对话框上基础层的演奏键 = 在该步切换音高（不发 NOTE_ON，见 dispatch）；八度键只在这种对话框放行。
 *
 * 键码 / 动作枚举 / 绑定表 k_bindings / 查表 input_map_find_binding 在 input_map.h（P4-F Task 6 起：
 * 纯数据，host 单测 scripts/knob-test.sh 同源编译，校验「同层同键至多一条」与 EDIT 层
 * 步工具键的独占性）；本文件只留任务、层状态与派发。
 *
 * EDIT 层步工具（P4-F Task 6，ADR-006；5D-1b 随旧 STEP 页退役迁到 Sequencer 页）：Aa+k / Aa+l 把
 * 「本轨最后碰过的参数」锁到 Sequencer 页光标步 / 解锁，Aa+9（或 Aa+;）循环该步的 fill 条件，Aa+a–g 按音级
 * 擦除光标步的音——都经 page_seq_tools.c 的 sloop_ui_step_tool / sloop_ui_step_erase → state_apply
 * （CMD_LOCK_SET / CMD_LOCK_DEL / CMD_SET_FILL / CMD_ERASE_NOTE）；结果文本显示在 Sequencer 页状态行。
 *
 * 文本输入模态（5E-1 Task 4）：`sloop_ui_text_open()` 打开时，本文件在演奏/层路由之前把
 * A–Z / 0–9 / space / del / backspace / enter / esc 交给 `sloop_ui_text_key()` 吞掉（enter =
 * 确认、esc = 取消），tab 关模态后照常切页；模态关闭时键盘行为与现状逐键一致。
 *
 * 锁纪律：输入路径不调用任何 LVGL 入口（音符指示与切页都是无锁邮箱，由 30ms
 * UI 定时器消费），只取 input 互斥 → state 互斥 → 引擎互斥；console 注入与
 * input 任务并发时由本地互斥串行。
 */
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "input_map.h"
#include "sloop_state.h"
#include "sloop_store.h"
#include "sloop_ui.h"
#include "tab5_keyboard.h"
#include "text_input.h"
#include "view.h"

static const char *TAG = "sloop_input";

/* 8,192B（R13；原 4,096）：一次按键派发在最深处只放**一份** app_state_t 快照（host
 * sizeof ≈1.66KB：STEP 步工具 / 擦除 / 焦点 / 音符路由），其上是 state_apply → 状态层命令
 * 函数体（锁命令另有一块 142B 的共用缓冲）→ 引擎锁与 sloop_core 写入口的帧；console 的
 * `KEY` 注入跑在 console 任务上，量不到这条路径，所以按最坏链路留余量。高水位见
 * `KEY STATS input_stack_free`（在 input 任务自己的循环里采样）。 */
#define INPUT_TASK_STACK 8192
#define INPUT_TASK_PRIO  4 /* 低于音频任务（5），与键盘解码任务同级 */
#define INPUT_POLL_MS    5
/* tick 下限 1：CONFIG_FREERTOS_HZ=100 时 pdMS_TO_TICKS(5) 取整成 0，vTaskDelay(0)
 * 只 yield 不阻塞——input 任务会退化成全速自旋，每秒数十万次跨核 yield IPI
 * （esp_crosscore_int_send 的全局自旋锁），与 UI/DSP 并发时打死 FreeRTOS SMP
 * 端口的 IPI 路径（vPortYield busy-wait、IDLE 饿死；DI-11 的真因）。 */
#define INPUT_POLL_TICKS (pdMS_TO_TICKS(INPUT_POLL_MS) > 0 ? pdMS_TO_TICKS(INPUT_POLL_MS) : 1)
#define INPUT_BATCH      8

#define INPUT_NOTE_MAX  127u

static SemaphoreHandle_t s_mutex;
static TaskHandle_t s_task;
static bool s_started;

/* 八度移转的当前值（input_map.h 的 INPUT_OCT_MIN..MAX）：input 互斥内写；UI 任务经
 * sloop_ui_input_octave 无锁读（单字节写）。页内不持久化。 */
static volatile int8_t s_oct;
static bool s_oct_held[2]; /* [0] = del、[1] = backspace 正按着（两键同按 = 复位 0 的判据）*/

/* 诊断期静默（sloop_ui_quiesce）：标志置位后 input 任务只排空事件队列并计数，
 * 不再派发（因此不碰 state/引擎锁）；console 注入经 sloop_ui_input_key 也被拦下。
 * s_quiesce_ack 只在 input 任务回到「批次之间」时自增——quiesce 用它确认在途批次
 * 已收尾（置标志时任务可能正派发一批事件，只等标志不够）。 */
static volatile bool s_quiesce;
static volatile uint32_t s_quiesce_ack;
/* 丢弃计数由 input 任务与 console（KEY 注入被拒）两个上下文写：原子自增/清零，
 * 避免丢计数（诊断量级，不需要严格一致） */
static atomic_uint s_quiesce_dropped;

/* 按下的演奏键：note-off 用按下时的音符/轨号，不受层/选轨变化影响；鼓键单独记
 * （鼓是一次性 one-shot，PANIC 不发送 note-off，只补发自由录音需要的松开）。 */
static bool s_note_on[128];
static uint8_t s_note_val[128];
static uint8_t s_note_track[128];
static bool s_drum_on[128];
static bool s_play_down;
/* 输入任务自己的观测量（都在 input 任务里写）：phys = 由键盘轮询派发的事件数（物理按键；
 * console 的 `KEY` 注入不计——注入跑在 console 任务上，量不到输入任务的栈）；
 * s_stack_free = 循环里采样的任务栈高水位的**历史最小值**。 */
static volatile uint32_t s_phys_events;
static volatile uint32_t s_stack_free = 0xFFFFFFFFu;

/* 互斥的持有者任务：`sloop_ui_input_release_held` 在 Sym+enter 的 dispatch 内被调用时已持锁，
 * 以持有者判定走不锁路径（普通 FreeRTOS 互斥不可重入）。 */
static TaskHandle_t s_lock_owner;

static void input_lock(void)
{
    if (s_mutex != NULL) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_lock_owner = xTaskGetCurrentTaskHandle();
    }
}

static void input_unlock(void)
{
    if (s_mutex != NULL) {
        s_lock_owner = NULL;
        xSemaphoreGive(s_mutex);
    }
}

/* 演奏键：选中合成轨 = 24 音半音矩阵；选中鼓轨 = 16 lane 鼓键表（ADR-006），其它
 * 演奏键在鼓轨上忽略——**不回退 track 0**。释放**永远**按按下时记录的轨号收尾
 * （s_note_on/s_note_track），即使期间切到鼓轨也不进鼓分支（否则音符挂住）。 */
/* 快照纪律（R13）：本文件的每个动作函数至多在栈上放**一份** app_state_t（host sizeof
 * ≈1.66KB），动作之间不嵌套；sloop_ui_input_key 自己不再持有副本（层键位用
 * state_read_layer_held 窄读）——此前它持有一份、被调动作再持有一份，Aa+k 这类
 * 「外层查表 + 动作快照 + 命令体」的链路按估算会压穿 4KB 的任务栈。 */
static void act_note(uint8_t code, int8_t offset, bool down)
{
    if (!down) {
        if (!s_note_on[code]) return;
        s_note_on[code] = false;
        const edit_cmd_t cmd = { .type = CMD_NOTE_OFF, .a = s_note_track[code],
                                 .v = s_note_val[code] };
        state_apply(&cmd);
        ESP_LOGD(TAG, "note off track=%u note=%u", (unsigned)s_note_track[code],
                 (unsigned)s_note_val[code]);
        return;
    }

    /* 选中轨取执行端视图（5D-2）：COMPANION 下状态层的选中轨被冻结在切换时刻，页面显示的是设备
     * 选中轨；路由若读本地副本，鼓轨演奏会落到合成轨 0 上。sloop_ui_selected_track 两模式同源
     * （LOCAL = 状态层、COMPANION = 设备快照），view.h 的窄读本就允许输入任务调用。 */
    const uint8_t selected = sloop_ui_selected_track();
    const int route = input_map_key_route(selected, code, true);
    if (route == INPUT_ROUTE_IGNORE) return;

    if (route == INPUT_ROUTE_DRUM) {
        int8_t lane = input_map_drum_lane(code);
        if (s_drum_on[code]) return; /* 键盘不自动重复，防御重复 down */
        const edit_cmd_t cmd = { .type = CMD_DRUM_HIT, .a = (uint32_t)lane,
                                 .v = APP_STATE_VEL_DEFAULT };
        state_apply(&cmd);
        s_drum_on[code] = true;
        ESP_LOGD(TAG, "drum hit lane=%d", (int)lane);
        return;
    }

    const int note = (int)INPUT_BASE_NOTE + offset + (int)s_oct * 12;
    if (note < 0 || note > (int)INPUT_NOTE_MAX) return; /* 八度已钳位 ⇒ 恒在 12..108，防御不回绕 */
    if (s_note_on[code]) return; /* 键盘不自动重复，防御重复 down */
    const uint8_t track = selected;
    const edit_cmd_t cmd = { .type = CMD_NOTE_ON, .a = track, .v = (uint8_t)note };
    state_apply(&cmd);
    s_note_on[code] = true;
    s_note_val[code] = (uint8_t)note;
    s_note_track[code] = track;
    /* state_apply 已返回：此刻不持 state/引擎锁（sloop_ui.h 的契约） */
    sloop_ui_flash_note((uint8_t)note);
    ESP_LOGD(TAG, "note on track=%u note=%u", (unsigned)track, (unsigned)note);
}

/* 八度移转（DI-53）：按下沿 −1（del）/ +1（backspace），钳位 ±3；另一键还按着 ⇒ 复位 0
 * （两键都按住期间再按也只会是 0）。松开沿只清按住态、不改八度。 */
static void act_octave(bool up, bool down)
{
    s_oct = input_map_oct_edge(s_oct_held, up, down, s_oct);
    ESP_LOGD(TAG, "octave %d", (int)s_oct);
}

/* 鼓键松开：velocity 0 结束自由录音里的鼓音符段（上游 KS_DRUM 的 key-up）；不在
 * 自由录音时是无操作。 */
static void act_drum_release(uint8_t code)
{
    int8_t lane = input_map_drum_lane(code);
    s_drum_on[code] = false;
    if (lane < 0) return;
    const edit_cmd_t cmd = { .type = CMD_DRUM_HIT, .a = (uint32_t)lane, .v = 0 };
    state_apply(&cmd);
}

/* space：物理 PLAY 键（上游面板按钮路径）。自由录音进行中由引擎丢弃 take（drop）；
 * API PLAY（CMD_PLAY）仍是 close。按下/松开两沿都下发（按钮电平）。 */
static void act_play_button(bool down)
{
    if (s_play_down == down) return;
    s_play_down = down;
    const edit_cmd_t cmd = { .type = CMD_PLAY_BUTTON, .a = down ? 1u : 0u };
    state_apply(&cmd);
}

static void act_focus(bool step_axis, int8_t delta)
{
    app_state_t st;
    state_get_copy(&st);
    uint8_t track = st.focus_track < APP_STATE_TRACKS ? st.focus_track : 0u;
    uint8_t wlen = st.window.window_len;
    if (wlen < 1u) wlen = 1u;
    if (wlen > APP_STATE_STEPS) wlen = APP_STATE_STEPS;
    uint8_t step = st.focus_step < wlen ? st.focus_step : 0u;
    if (step_axis) {
        /* 焦点的步轴在窗口列内环绕（隐藏列不可聚焦，不绕到窗口外） */
        step = (uint8_t)((step + wlen + delta) % wlen);
    } else {
        /* 轨轴只在三条合成轨间环绕；当前停在鼓轨时按方向进入 2 或 0 */
        if (track >= 3u) {
            track = delta < 0 ? 2u : 0u;
        } else {
            track = (uint8_t)((track + 3u + delta) % 3u);
        }
    }
    state_set_focus(track, step);
}

static void act_layer(uint8_t bit, bool down)
{
    const uint8_t held = state_read_layer_held();
    uint8_t mask = down ? (uint8_t)(held | bit) : (uint8_t)(held & ~bit);
    if (mask == held) return;
    state_set_layer(mask);
    ESP_LOGD(TAG, "layer %s 0x%02X", down ? "down" : "up", (unsigned)mask);
}

static void dispatch(const key_binding_t *b, bool down)
{
    /* 页菜单（5F D3）：打开时 ↑/↓/ENTER/ESC 由壳先消费（模态优先于页面与 SEQ 对话框），
     * 页面收不到；TAB 关菜单后继续走下面的页轮转。其它键（演奏/层键/走带）不拦。 */
    if (down && sloop_ui_menu_active()) {
        switch (b->action) {
        case ACT_FOCUS_TRACK:
            if (b->param < 0) (void)sloop_ui_menu_prev();
            else (void)sloop_ui_menu_next();
            return;
        case ACT_FILE_LOAD:
            (void)sloop_ui_menu_confirm();
            return;
        case ACT_PAGE_PLAY:
            (void)sloop_ui_menu_close(); /* ESC = 只关菜单，不回 SEQ（spec §9） */
            return;
        case ACT_PAGE_NEXT:
            (void)sloop_ui_menu_close();
            break; /* TAB = 关菜单 + 按新页序轮转一页 */
        default:
            break;
        }
    }
    /* SEQUENCER 的对话框（未发送草稿 / 步编辑 / 锁选择器，page_seq.c）是模态的：按下沿只有 ←/→（焦点 / 上一步·下一步）、
     * ENTER（确认）、esc（关闭或 = CANCEL，不切页）与页签有动作，其余（SEL 选轨 / 空格 / Sym+enter / 录音 / 演奏键……）
     * 一律吞掉。页签照常切页（含同组子页签：SEQ 页只是被隐藏）——草稿对话框离页不关、回到本页还在；步编辑对话框
     * 离页即关（被隐藏的 SEQ 页下一拍 update 关，page_seq.c）。层键与松开沿放行：层键不得挂住；两沿动作
     * （PLAY / FILL 保持 / 演奏键）对没有对应按下的松开是空操作。 */
    /* 步编辑对话框（5D-1b Task 8）开着：合成步对话框上基础层的演奏键 = 在该步切换这个音高（toggle，长度 1；
     * 音高 = 基音 + 偏移 + 八度×12，与 note-on 同一算式），**不发 NOTE_ON**——松开沿没置 s_note_on ⇒ act_note
     * 空操作。放在模态闸之前；层键 / 方向键 / esc 照旧走下面的规则，八度键只在合成步对话框由模态闸放行。 */
    if (down && b->action == ACT_NOTE && b->layer == 0 && sloop_ui_seq_step_synth_active()) {
        const int32_t pitch = (int32_t)INPUT_BASE_NOTE + b->param + (int32_t)s_oct * 12;
        if (pitch >= 0 && pitch <= (int32_t)INPUT_NOTE_MAX) sloop_ui_seq_step_note_toggle((uint8_t)pitch);
        return;
    }
    /* 只有合成步对话框放行八度键（实体琴键在那里切音）；草稿 / 鼓步 / 锁选择器仍按模态吞掉。 */
    const bool step_oct = (b->action == ACT_OCT_DOWN || b->action == ACT_OCT_UP) && sloop_ui_seq_step_synth_active();
    if (down && sloop_ui_seq_dialog_open() && b->action != ACT_LAYER && b->action != ACT_FOCUS_STEP &&
        b->action != ACT_FILE_LOAD && b->action != ACT_PAGE_NEXT && !step_oct) {
        if (b->action == ACT_PAGE_PLAY) sloop_ui_seq_dialog_cancel();
        return;
    }
    switch (b->action) {
    case ACT_LAYER:
        act_layer((uint8_t)b->param, down);
        return;
    case ACT_NOTE:
        act_note(b->code, b->param, down);
        return;
    case ACT_OCT_DOWN:
    case ACT_OCT_UP: /* 八度移转：按下沿改八度，松开沿清按住态（两沿都下发） */
        act_octave(b->action == ACT_OCT_UP, down);
        return;
    case ACT_PLAY_TOGGLE: /* 物理 PLAY：两沿都下发（按钮电平，free take 的 drop 需要） */
        act_play_button(down);
        return;
    case ACT_FILL_HOLD: { /* FILL 保持：两沿都下发 */
        const edit_cmd_t cmd = { .type = CMD_FILL_CONTROL, .a = down ? 1u : 0u };
        state_apply(&cmd);
        return;
    }
    default:
        break;
    }
    if (!down) return; /* 其余动作只在按下沿触发 */

    switch (b->action) {
    case ACT_REC: {
        const edit_cmd_t cmd = { .type = CMD_REC_TOGGLE };
        state_apply(&cmd);
        break;
    }
    case ACT_FILL_NEXT: { /* 一次按下 = 上游 GLO + key 10 的**脉冲**：只翻转 fill_arm，
                           * 不读写 fill_held（held 只由 `-` 的 down/up 写）。 */
        const edit_cmd_t cmd = { .type = CMD_FILL_CONTROL, .a = 0, .b = 1 };
        state_apply(&cmd);
        break;
    }
    case ACT_PAGE_PLAY:
        /* esc：回启动页 SEQUENCER（组随页复位；PLAY 页 5D-2 Task 6 退役）。Sound 选择器打开时只关选择器，
         * 不切页（5B-1 Task 6）。SEQUENCER 的对话框开着时 esc 被上面的模态闸接走（只关对话框、留在本页），
         * 走不到这里。 */
        if (sloop_ui_sound_picker_active()) {
            sloop_ui_sound_picker_cancel();
            break;
        }
        sloop_ui_request_page(APP_PAGE_SEQUENCER);
        break;
    case ACT_PAGE_NEXT: {
        /* 只记目标页：切页在 30ms UI 定时器（LVGL 上下文）执行，输入路径不等锁。
         * 目标页 = ui_menu.h 页序表的下一张（ADR-005 §4；5F D5：菜单 = TAB = UI MEM
         * 行序；跳过未注册页）。
         * 「一拍一页」：目标页按**当前页**计算、邮箱只保留最后请求——同一 tick 内
         * 连按 N 次 tab 只前进一页（不是 N 页），多页跳转请用 console `UI`。 */
        uint8_t next = sloop_ui_page_order_next(sloop_ui_current_page());
        if (next < APP_STATE_PAGES) sloop_ui_request_page(next);
        break;
    }
    case ACT_FOCUS_STEP:
        /* SYSTEM 页：←/→ 调焦点行的值；FILE 页：←/→ 选槽（PROJECTS 卡 / PRESETS 格）；
         * 参数页：←/→ 在 8 槽间移动焦点（不再驱动 STEP 焦点列）；SONG 页：←/→ 移动歌曲条目；
         * MIXER 页：←/→ 选轨（环绕、留页）；
         * SEQUENCER 页：←/→ 选中步（对话框开着：草稿对话框移焦点 / 步编辑对话框上一步·下一步）*/
        if (sloop_ui_system_page_active()) {
            (void)sloop_ui_system_key(b->code);
        } else if (sloop_ui_file_page_active()) {
            sloop_ui_file_slot_move(b->param);
        } else if (sloop_ui_param_page_active()) {
            sloop_ui_param_focus_move(b->param);
        } else if (sloop_ui_dsyn_page_active()) {
            sloop_ui_dsyn_focus_move(b->param);
        } else if (sloop_ui_fm6p_page_active()) {
            sloop_ui_fm6p_focus_move(b->param);
        } else if (sloop_ui_sample_page_active()) {
            sloop_ui_sample_slot_move(b->param);
        } else if (sloop_ui_song_page_active()) {
            sloop_ui_song_entry_move(b->param);
        } else if (sloop_ui_mixer_page_active()) {
            sloop_ui_mixer_track_move(b->param);
        } else if (sloop_ui_recorder_page_active()) {
            sloop_ui_recorder_focus_move(b->param); /* ←/→：旋钮焦点 0..9（环绕） */
        } else if (sloop_ui_seq_page_active()) {
            if (sloop_ui_seq_dialog_open()) sloop_ui_seq_dialog_move(b->param); /* ←/→：对话框焦点 */
            else sloop_ui_seq_cursor_move(b->param, 0);
        } else {
            act_focus(true, b->param);
        }
        break;
    case ACT_FILE_LOAD:
        /* enter：SYSTEM 页 = 焦点行 +1/切换；SEQUENCER 页 = 切换光标格的鼓 lane 位；
         * FILE 页 = LOAD 选中槽；DEVICE 页 = 切换执行端模式（本页主动作，与 Sym+enter /
         * 模式按钮同一动作函数）；
         * SONG 页 = LOAD 选中 section；MIXER 页 = EDIT（选中轨 + 进 SOUND）；
         * SEQUENCER 页 = 切换光标格的 lane 位（CMD_DRUM_STEP_WRITE）；
         * 参数页 = 焦点槽 +1（P4-F Task 4；锁定槽无动作）；
        * Sound 选择器打开时 = 确认选择器里最后移动的那一行（它与 ↑ 走同一个 +1 分支，所以在这条链的
        * 最前面分流，5B-1 Task 6）。
         * 其它页保持无动作。 */
        if (sloop_ui_sound_picker_active()) {
            sloop_ui_sound_picker_confirm();
        } else if (sloop_ui_system_page_active()) {
            (void)sloop_ui_system_key(b->code);
        } else if (sloop_ui_file_page_active()) {
            sloop_ui_file_load();
        } else if (sloop_ui_song_page_active()) {
            sloop_ui_song_load();
        } else if (sloop_ui_sample_page_active()) {
            sloop_ui_sample_enter();
        } else if (sloop_ui_mixer_page_active()) {
            sloop_ui_mixer_edit(); /* 选中轨 + 异步进 SOUND（与 EDIT 按钮同一动作） */
        } else if (sloop_ui_device_page_active()) {
            (void)sloop_ui_mode_toggle();
        } else if (sloop_ui_seq_page_active()) {
            if (sloop_ui_seq_dialog_open()) sloop_ui_seq_dialog_confirm(); /* ENTER：选中对话框焦点项 */
            else sloop_ui_seq_cursor_toggle();
        } else if (sloop_ui_param_page_active()) {
            sloop_ui_param_adjust(1);
        }
        break;
    case ACT_FOCUS_TRACK:
        /* SYSTEM 页：↑/↓ 在八个设置行间移动焦点；参数页：↑/↓ 调整焦点槽的值
         * （up=+1；输入层只写状态层，控件由 UI 定时器刷新）；SONG 页：↑/↓ 在
         * A–D section 卡间移动；MIXER 页：↑/↓ 选中轨电平 ±1（up=+1）；
         * SEQUENCER 页：↑/↓ 选中鼓 lane（合成轨 = 音高光标） */
        if (sloop_ui_system_page_active()) {
            (void)sloop_ui_system_key(b->code);
        } else if (sloop_ui_param_page_active()) {
            sloop_ui_param_adjust((int8_t)-b->param);
        } else if (sloop_ui_dsyn_page_active()) {
            sloop_ui_dsyn_adjust((int8_t)-b->param);
        } else if (sloop_ui_fm6p_page_active()) {
            sloop_ui_fm6p_adjust((int8_t)-b->param);
        } else if (sloop_ui_sample_page_active()) {
            sloop_ui_sample_row_move((int8_t)-b->param);
        } else if (sloop_ui_song_page_active()) {
            sloop_ui_song_section_move(b->param);
        } else if (sloop_ui_mixer_page_active()) {
            sloop_ui_mixer_level_adjust((int8_t)-b->param); /* ↑ = +1 */
        } else if (sloop_ui_recorder_page_active()) {
            sloop_ui_recorder_adjust((int8_t)-b->param); /* ↑ = +1（压限旋钮 / 页内 ZOOM·SPEED） */
        } else if (sloop_ui_seq_page_active()) {
            if (!sloop_ui_seq_dialog_open()) sloop_ui_seq_cursor_move(0, b->param); /* 对话框开着：↑/↓ 无动作 */
        } else {
            act_focus(false, b->param);
        }
        break;
    case ACT_SELECT: {
        /* SEL 层 1–4 = 选轨（与 MIXER 卡片点击同一命令，同时设焦点轨） */
        const edit_cmd_t cmd = { .type = CMD_SELECT_TRACK, .a = (uint32_t)b->param };
        state_apply(&cmd);
        break;
    }
    case ACT_MUTE:
    case ACT_SOLO: {
        const edit_cmd_t cmd = { .type = b->action == ACT_MUTE ? CMD_MUTE : CMD_SOLO,
                                 .a = (uint32_t)b->param };
        state_apply(&cmd);
        break;
    }
    case ACT_ERASE: sloop_ui_step_erase((uint8_t)b->param); break;
    /* EDIT 层步工具（Sequencer 页光标步的参数锁 / fill 条件；非 SEQUENCER 页为空操作） */
    case ACT_STEP_LOCK: sloop_ui_step_tool(SLOOP_STEP_TOOL_LOCK); break;
    case ACT_STEP_UNLOCK: sloop_ui_step_tool(SLOOP_STEP_TOOL_UNLOCK); break;
    case ACT_STEP_FILL: sloop_ui_step_tool(SLOOP_STEP_TOOL_FILL); break;
    /* Sym+enter（任意页）：执行端模式切换——与 DEVICE 页 ENTER / 按钮 / `SYNC MODE` 同一动作函数。
     * Sound 选择器打开时只关选择器（与 esc 同规则：模式键不当成页内确认/切换）。 */
    case ACT_MODE_TOGGLE:
        if (sloop_ui_sound_picker_active()) {
            sloop_ui_sound_picker_cancel();
            break;
        }
        (void)sloop_ui_mode_toggle();
        break;
    /* Ctrl+TAB：页菜单开合（5F D3）。文本模态的 tab 在 input_key 里已先关模态并走页轮转。 */
    case ACT_MENU_TOGGLE:
        (void)sloop_ui_menu_toggle();
        break;
    default: break;
    }
}

void sloop_ui_input_key(uint8_t code, bool down)
{
    if (code > 0x7F) return;
    /* 诊断期：丢弃并计数（不派发 = 不碰 state/引擎锁）。批内竞态由 input 任务在
     * 批次边界确认，见 input_quiesce_begin()。 */
    if (s_quiesce) {
        atomic_fetch_add(&s_quiesce_dropped, 1u);
        return;
    }
    /* 自动存档的「无输入 ≥2.5s」计时（上游 ui_input_ms）：物理键与 console 注入同入口，
     * 按下与松开都算活动。只写时间戳，不取锁。 */
    sloop_store_note_activity((uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS));
    input_lock();
    if (s_quiesce) { /* 等锁期间进入静默（input 任务/另一注入者持有互斥） */
        atomic_fetch_add(&s_quiesce_dropped, 1u);
        input_unlock();
        return;
    }
    /* 释放先于层路由：按住演奏键期间再按层键（如 c 尚未松开就按 Aa）时，松开必须
     * 仍然按「演奏键释放」处理，否则会被 EDIT 层的同名条目吞掉、音符挂住。
     * 鼓键同样先处理松开（自由录音的鼓音符段以 velocity 0 结束）。 */
    if (!down && s_drum_on[code]) {
        act_drum_release(code);
        input_unlock();
        return;
    }
    if (!down && s_note_on[code]) {
        act_note(code, 0, false);
        input_unlock();
        return;
    }
    /* 共享文本输入模态（5E-1 Task 4）：打开时**先于**演奏/层路由吞掉 A–Z / 0–9 / space /
     * del / backspace / enter / esc（enter = 确认、esc = 取消）；tab 关模态后透传（照常切页）。
     * 松开沿一并吞掉（模态里的按下从不在演奏层建音符；先前按住的音符已在上面按原轨收尾）。
     * 模态关闭时一律不吞，键盘行为与现状逐键一致。 */
    const bool text_was_active = sloop_ui_text_active();
    if (sloop_ui_text_key(code, down)) {
        input_unlock();
        return;
    }
    /* 层键位窄读：这里不持整份快照（见文件头的快照纪律），快照留给真正需要的动作函数。 */
    const uint8_t layer_held = state_read_layer_held();
    const key_binding_t *b = input_map_find_binding(code, layer_held);
    /* 文本模态吞掉 tab（关闭模态）后透传切页——Ctrl 仍按着也不能被 SEL 层的
     * ACT_MENU_TOGGLE 截走（5F §9：文本模态优先，Ctrl+TAB 不开菜单）。 */
    if (text_was_active && down && code == K_TAB) b = input_map_find_binding(code, 0);
    /* EDIT/SEL/GLO 按住时演奏键不发声：否则 Aa+c（擦除 C）与 Aa+z（弹 C）行为不一致，
     * 且层内的误触会带出音符。FX 是 MVP 无功能层，保持演奏透明。 */
    if (b != NULL && b->action == ACT_NOTE && b->layer == 0 &&
        (layer_held & (APP_LAYER_EDIT | APP_LAYER_SEL | APP_LAYER_GLO)) != 0) {
        b = NULL;
    }
    if (b != NULL) {
        dispatch(b, down);
    } else if (down) {
        ESP_LOGD(TAG, "未映射键 0x%02X (%s)", (unsigned)code, tab5_kb_key_name(code));
    }
    input_unlock();
}

int8_t sloop_ui_input_octave(void)
{
    return s_oct;
}

/* 释放输入层按住的全部按键（音符 / 鼓键 / PLAY 位），经**当前**执行端写 note-off / drum-up。
 * 不重排八度、不清层键与待切页（PANIC 的职责）。调用方持输入互斥。返回释放的音符数。 */
static unsigned input_release_held_locked(void)
{
    unsigned released = 0;
    for (unsigned code = 0; code < 128u; code++) {
        if (!s_note_on[code]) continue;
        s_note_on[code] = false;
        const edit_cmd_t cmd = { .type = CMD_NOTE_OFF, .a = s_note_track[code],
                                 .v = s_note_val[code] };
        state_apply(&cmd);
        released++;
    }
    for (unsigned code = 0; code < 128u; code++) {
        if (!s_drum_on[code]) continue;
        act_drum_release((uint8_t)code); /* 自由录音里的鼓音符段也收口 */
    }
    if (s_play_down) act_play_button(false); /* 物理 PLAY 位不得挂住（否则下次 take 没有 drop 沿） */
    return released;
}

void sloop_ui_input_panic(void)
{
    input_lock();
    s_oct_held[0] = false; /* 八度键的按住态也是输入层追踪的：清掉，否则下一次按另一键会被当成同按 */
    s_oct_held[1] = false;
    const unsigned released = input_release_held_locked();
    state_set_layer(0);
    sloop_ui_cancel_pending_page(); /* 撤销待执行切页（专用清空，无读当前页竞态） */
    input_unlock();
    ESP_LOGW(TAG, "PANIC 释放 %u 个音符，层键/待切页已清", released);
}

void sloop_ui_input_release_held(void)
{
    /* Sym+enter 的 dispatch 内已持输入互斥：以持有者判定走不锁路径，避免自死锁 */
    const bool own = s_mutex != NULL && s_lock_owner == xTaskGetCurrentTaskHandle();
    if (!own) input_lock();
    (void)input_release_held_locked();
    if (!own) input_unlock();
}

static void input_task(void *arg)
{
    (void)arg;
    tab5_kb_event_t ev[INPUT_BATCH];
    while (1) {
        int n = tab5_kb_poll(ev, INPUT_BATCH);
        if (s_quiesce) {
            atomic_fetch_add(&s_quiesce_dropped, (unsigned)n); /* 静默期：排空队列、不派发 */
            s_quiesce_ack++;                  /* 已回到批次边界（不持任何锁/不占 I2C） */
            /* 阻塞等恢复通知（input_quiesce_end）：诊断期不再按轮询周期 yield */
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            /* 静默期积压的事件一律丢弃、不补发：诊断期 UI 已暂停，补发可能只有
             * note-on 而 note-off 已被驱动 FIFO 覆盖 → 挂音 */
            while ((n = tab5_kb_poll(ev, INPUT_BATCH)) > 0) {
                atomic_fetch_add(&s_quiesce_dropped, (unsigned)n);
            }
            continue;
        }
        for (int i = 0; i < n; i++) {
            sloop_ui_input_key(ev[i].code, ev[i].pressed);
        }
        /* 批次之后在任务自身上下文采样栈高水位（R13）：`KEY STATS` 报的是这里的最小值。 */
        {
            uint32_t free_words = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
            uint32_t free_bytes = free_words * sizeof(StackType_t);
            if (free_bytes < s_stack_free) s_stack_free = free_bytes;
        }
        s_phys_events += (uint32_t)n;
        vTaskDelay(INPUT_POLL_TICKS);
    }
}

esp_err_t input_start(void)
{
    if (s_started) return ESP_OK; /* 幂等：sloop_ui_start 重入/重复调用不建第二个任务 */
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            ESP_LOGE(TAG, "创建 InputManager 互斥失败");
            return ESP_ERR_NO_MEM;
        }
    }
    /* 栈放 PSRAM（TCB 仍在内部 RAM）：本任务不跑音频、不写 flash，但 8KB 栈占内部堆 */
    if (xTaskCreateWithCaps(input_task, "sloop_input", INPUT_TASK_STACK, NULL, INPUT_TASK_PRIO, &s_task,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "创建输入任务失败");
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    /* 打印生效周期（不是请求的 INPUT_POLL_MS）：周期以 tick 为单位，100Hz 下
     * 1 tick = 10ms，请求的 5ms 表达不出来（INPUT_POLL_MS 只是意图） */
    const unsigned period_ms = (unsigned)(INPUT_POLL_TICKS * portTICK_PERIOD_MS);
    ESP_LOGI(TAG, "InputManager 就绪：%u 条映射，轮询 %ums（%u tick @%uHz），任务优先级 %u",
             (unsigned)INPUT_MAP_BINDING_COUNT, period_ms, (unsigned)INPUT_POLL_TICKS,
             (unsigned)configTICK_RATE_HZ, (unsigned)INPUT_TASK_PRIO);
    return ESP_OK;
}

uint32_t sloop_ui_input_stack_free(void)
{
    if (s_task == NULL) return 0;
    /* 优先报 input 任务自己循环里采到的最小值；首个批次之前用内核的高水位（同一个量）。 */
    if (s_stack_free != 0xFFFFFFFFu) return s_stack_free;
    return (uint32_t)uxTaskGetStackHighWaterMark(s_task) * sizeof(StackType_t);
}

uint32_t sloop_ui_input_physical_events(void)
{
    return s_phys_events;
}

bool input_quiesce_begin(uint32_t timeout_ms)
{
    if (s_task == NULL) {
        s_quiesce = true; /* 无 input 任务（未启动/创建失败）：仅拦 console 注入 */
        return true;
    }
    /* base 必须在置位前取：置位之后 input 任务才可能自增 ack */
    uint32_t base = s_quiesce_ack;
    s_quiesce = true;
    TickType_t remaining = pdMS_TO_TICKS(timeout_ms);
    TimeOut_t timeout;
    vTaskSetTimeOutState(&timeout);
    while (s_quiesce_ack == base) {
        if (xTaskCheckForTimeOut(&timeout, &remaining) != pdFALSE) return false;
        vTaskDelay(1);
    }
    return true;
}

uint32_t input_quiesce_end(void)
{
    s_quiesce = false;
    s_quiesce_ack = 0;
    if (s_task != NULL) xTaskNotifyGive(s_task); /* 唤醒静默期阻塞的 input 任务 */
    uint32_t dropped = atomic_exchange(&s_quiesce_dropped, 0u); /* 恢复后清零（本轮量才有意义） */
    return dropped;
}

uint32_t input_quiesce_dropped(void)
{
    return atomic_load(&s_quiesce_dropped);
}
