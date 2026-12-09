/*
 * sloop-fm1-tab5 — sloop_ui 公共接口（LVGL 页面框架：分组页签 + 页面注册表）
 *
 * 单容器屏 + 顶部两行页签（ADR-005「导航决策」）：上行 8 个组签
 * MIXER|EDIT|MIX|SYNTH|SEQ|SONG|FILE|SYS（无已注册页的组不显示），下行显示当前组的
 * 已注册子页；组内顺序 = 子页顺序，`TAB` 按 ui_menu.h 的页序表扁平轮转（5F D5：
 * 菜单 = TAB = UI MEM 行序；5E-5 Task 24 起 14 页 / 8 组、
 * 5E-6 Task 31 起 15 页 / 9 组（REC 是单页组），
 * MIXER 沿用 APP_PAGE_TRACKS 的 id）。PLAY 与 TRANSPORT 两页同任务退役
 * （APP_PAGE_PLAY=0 / APP_PAGE_TRANSPORT=3 留给 console 页名表做空位）。
 * 页面**首次访问时构建**，离开组时销毁该组全部已建页（组作用域生命周期：跨组
 * 切换峰值 = 源组已建 Σ + 目标页 est，见 ADR-005 §3/§5）；SEQUENCER（启动页）在
 * sloop_ui_start() 内立即构建，保证开机首帧非空白。SYSTEM 为最后的 SYS 单页组。
 * 池增量与构建耗时记入
 * 日志/`UI MEM`（按页与按组两种口径）。
 * 构建失败（控件分配失败/预算不足）显示状态条错误文本 + ERROR 日志，
 * 同步切页返回 ESP_ERR_NO_MEM（console 打印 `UI ERR page_build <id>`）。
 *
 * 线程：所有 LVGL 调用在 bsp_display_lock 内（esp_lvgl_port 递归锁，与
 * display.c 同一纪律）；UI 定时器 30ms 运行在 LVGL 任务里（已持锁）。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lvgl.h"
#include "sloop_state.h"
#include "sloop_store.h"
#include "sloop_sample_ctl.h"

/* 组数（与 ui_nav.h 的组表 UI_GROUP_LIST 静态比对）：MIXER / EDIT / MIX / SYNTH /
 * SEQ / SONG / FILE / SYS / REC（ADR-005；MIXER 使用 APP_PAGE_TRACKS 的页 id，5B-2；
 * PLAY 组 5D-2 Task 6 删除；REC 组 5E-6 Task 31 追加，单页 RECORDER） */
#define SLOOP_UI_GROUPS 9

/* 页面注册表条目（ADR-008）。注册顺序 = 子签顺序（组内），组顺序见
 * sloop_ui_page_order_next()。id 为 app_page_t（< APP_STATE_PAGES）。
 * build：在 parent 内建本页控件，成功返回 parent，任一控件分配失败返回 NULL
 *        （页内用 theme.h 的 UI_BUILD_CHECK 逐个检查）。
 * update：只对该页已建控件做脏检查刷新（未建页不会被调用）。
 * est_bytes：构建前预算门槛——LVGL 池剩余低于该值直接拒绝构建（失败可见，不冒险
 *        半途分配失败）。数值来源见 `docs/design/008-param-pages.md` 的实测表。 */
typedef struct {
    uint8_t id;
    const char *title;
    lv_obj_t *(*build)(lv_obj_t *parent);
    void (*update)(const app_state_t *st);
    uint32_t est_bytes;
} ui_page_t;

/* 注册一页（须在 sloop_ui_start() 之前调用；sloop_ui_start 内置注册现有 15 页 / 9 组）。
 * 注册表只增不删：先注册的外部页在内置页注册之后仍保留（内置注册幂等）。
 * 注册表只保存指针：ui_page_t 与 title 必须是静态生命周期（不得指向栈/临时内存）。
 * 返回：ESP_OK；ESP_ERR_INVALID_ARG（参数/页 id 非法或重复）；ESP_ERR_NO_MEM
 * （注册表满）；ESP_ERR_INVALID_STATE（UI 已启动）。 */
esp_err_t ui_page_register(const ui_page_t *page);

/* 已注册页数（注册顺序；输入层的 tab 轮转按 ui_menu.h 的页序表扁平轮转，不按本计数）。
 * 注册表只在 start 前写入，读无需加锁；UI 未启动时返回已注册的外部页数（通常 0）。 */
uint8_t sloop_ui_page_count(void);

/* `TAB` 的下一张页（ADR-005 §4）：按 ui_menu.h 的页序表（D5：菜单 = TAB = UI MEM 行序）
 * 顺序前进、末尾回卷，**跳过未注册页**（空位/退役 id 不在表里，外部注册页也不进轮转）。
 * page 未注册/非法时返回表中第一个已注册页；无任何已注册页返回 0xFF。页序号只依赖
 * 注册表（start 前可调用）。 */
uint8_t sloop_ui_page_order_next(uint8_t page);

/* 组签/子签的程序化入口（console `UI TAB <group>` / `UI SUB <index>`，R32）：与物理
 * 页签点击走**同一**动作函数（`group_select_locked`/`sub_select_locked`），因此覆盖
 * 「点组进上次子页 / 点子签切页」的导航路径（TAP 对 y<72 一律 miss，无法覆盖它）。
 * - sloop_ui_group_count()/sloop_ui_group_name(g)：组表（MIXER/EDIT/MIX/SYNTH/SEQ/
 *   SONG/FILE/SYS），名字为静态生命周期；越界 name 返回 NULL。
 * - group_select(group)：进入该组上次的子页（未记录/已未注册则首个已注册成员）；
 *   空组（没有已注册页的组）返回 ESP_ERR_INVALID_ARG。
 * - sub_select(index)：切到**当前组**第 index 张子签（0 起）；单页组（MIXER/SONG）
 *   子行为空 ⇒ 任何 index 都返回 ESP_ERR_INVALID_ARG（与视觉/命中一致），
 *   index ≥ 5（下行固定 5 个子签槽位，组内最多 5 页）同样。
 * 两者：ESP_ERR_INVALID_STATE（UI 未启动）、ESP_ERR_TIMEOUT（LVGL 锁超时，未派发）、
 * ESP_ERR_NO_MEM（目标页构建失败，页面已切到错误状态条）。切页内部分别经 show_page，
 * 会作废同一 30ms 拍内排队的异步切页（R30）。 */
uint8_t sloop_ui_group_count(void);
const char *sloop_ui_group_name(uint8_t group);
esp_err_t sloop_ui_group_select(uint8_t group);
esp_err_t sloop_ui_sub_select(uint8_t index);

typedef enum {
    SLOOP_UI_PAGE_UNBUILT = 0, /* 尚未进入过（懒建）/ 已随源组销毁 */
    SLOOP_UI_PAGE_BUILT = 1,   /* 已建，控件保留 */
    SLOOP_UI_PAGE_FAILED = 2,  /* 上次构建失败（下次访问重试） */
} sloop_ui_page_state_t;

typedef struct {
    uint8_t id;
    const char *title;
    uint8_t state;         /* sloop_ui_page_state_t */
    uint32_t est_bytes;    /* 预算（注册表） */
    int32_t delta_bytes;   /* 最近一次成功构建的池 free 减少量（含块头；采样于首帧 update
                            * 之前，不含首帧文本分配）；0 = 未建/从未成功 */
    uint32_t build_ms;     /* 最近一次构建耗时（毫秒；0 = 未建） */
} sloop_ui_page_stat_t;

/* 分组水位（ADR-005 §5）：sum_est = 组内**已注册**成员 est 之和（组的静态预算），
 * sum_delta = 组内**已建**成员最近一次构建的池增量之和（当前占用），
 * build_ms = 最近一次「跨组进入本组」或「组内首次构建兄弟页」的耗时
 * （≤100ms 预算的口径，含目标页构建 + 切换 + 源组销毁；0 = 尚未进入）。 */
typedef struct {
    const char *name;
    uint8_t page_count;                 /* 已注册成员数 */
    uint8_t built;                      /* 已建成员数（离开组后为 0） */
    uint32_t sum_est, sum_delta;
    uint32_t build_ms;
} sloop_ui_group_stat_t;

typedef struct {
    uint32_t pool_total, pool_free, pool_used; /* LVGL 池（lv_mem_monitor） */
    uint32_t lvgl_stack_free; /* LVGL 任务栈的历史最小余量（字节；每拍在任务内取高水位，
                               * 含 30ms 拍/切页构建/控件回调/渲染。门禁 ≥2,048，ADR-008 §8.10） */
    uint8_t registered, built, failed;
    sloop_ui_page_stat_t pages[APP_STATE_PAGES]; /* 按注册（页签）顺序 */
    uint8_t group_count;                         /* 组数（当前 9） */
    uint8_t current_group;                       /* 当前页所属组下标；0xFF = 无 */
    sloop_ui_group_stat_t groups[SLOOP_UI_GROUPS];
} sloop_ui_pool_stats_t;

/* 注册表/池水位统计（console `UI MEM`）：内部取 LVGL 锁调 lv_mem_monitor。
 * 返回 ESP_ERR_INVALID_ARG（out=NULL）、ESP_ERR_INVALID_STATE（UI 未启动）、
 * ESP_ERR_TIMEOUT（LVGL 锁超时）。 */
esp_err_t sloop_ui_page_pool_stats(sloop_ui_pool_stats_t *out);

/* 页菜单（5F D3；单对象自绘浮层，打开建、关闭删）。行序 = ui_menu.h 页序表（15 页）
 * + 分隔 + Undo + Redo（17 项）；Undo/Redo 与 Sequencer 第二行同一动作函数。
 * 打开时 ↑/↓ 移选中、ENTER 执行、ESC 只关、TAB 关后照常轮转一页；Ctrl+TAB 开合。
 * 开合/选中在内部取 LVGL 锁；`sloop_ui_menu_active()` 不取锁、可从输入任务调用。
 * 切页（`UI <页名>`/`UI TAB|SUB`/TAB/菜单行）都会先关闭菜单。 */
typedef struct {
    bool open;        /* 浮层是否在屏上 */
    uint8_t sel;      /* 选中行 0..16（0..14 页行、15 Undo、16 Redo；关闭后保留） */
    uint8_t items;    /* 固定 17 */
    const char *page; /* 选中行的 console 页名（sel<15）；Undo/Redo 为 "-" */
} sloop_ui_menu_stat_t;

bool sloop_ui_menu_active(void);
esp_err_t sloop_ui_menu_open(void);
/* 已关闭时返回 ESP_ERR_INVALID_STATE（console `UI ERR menu (closed)`）。 */
esp_err_t sloop_ui_menu_close(void);
esp_err_t sloop_ui_menu_toggle(void);
/* sel 越界 ESP_ERR_INVALID_ARG；未打开 ESP_ERR_INVALID_STATE。SEL 只移选中、不改页。 */
esp_err_t sloop_ui_menu_select(uint8_t sel);
esp_err_t sloop_ui_menu_next(void);
esp_err_t sloop_ui_menu_prev(void);
/* ENTER：关菜单后切页（页行）或执行 Undo/Redo；未打开 ESP_ERR_INVALID_STATE。 */
esp_err_t sloop_ui_menu_confirm(void);
bool sloop_ui_menu_stat(sloop_ui_menu_stat_t *out);

/* 调试注入（console `UI FORCEFAIL <page>`）：强制该页构建失败（验证失败可见性）。
 * 未建页：挂起到下一次构建（一次性，构建尝试后自动解除）。
 * 已建当前页：删除其控件并立即重建，注入当场被消费、页面进入失败态（state=failed）。
 * 已建非当前页：只删除其控件、回到未建态（回显 state=unbuilt），注入保持待命，
 * 下次访问时构建失败。
 * `off` 只撤销尚未消费的注入，不会重建已失败页（失败页在下次访问时重试）。
 * 返回 ESP_ERR_INVALID_ARG / ESP_ERR_INVALID_STATE / ESP_ERR_TIMEOUT。 */
esp_err_t sloop_ui_force_page_build_failure(uint8_t page, bool on);

/* 创建页签 + 页面注册表并注册 30ms UI 定时器；SEQUENCER（启动页）立即构建（开机非空白），
 * 其余页首次访问时构建（ADR-008）。须在 state_init() 与显示初始化之后调用。
 * 成功时接管控件树（清掉 bring-up 测试图）；框架级失败（根容器/页签/定时器建不出）
 * 返回错误，调用方回退 app_display_draw_test_pattern()。单页构建失败不算框架失败：
 * 错误状态条留在屏上，本函数仍返回 ESP_OK。 */
esp_err_t sloop_ui_start(void);

/* P4-E Task 5：palette/side theme 的运行时应用与 ZOOM 大读数条。主题应用复用组切换
 * 销毁序；ZOOM 是屏幕层懒建的唯一 label，不计入任何页面 est。 */
struct knob;
void sloop_ui_theme_apply(const sloop_settings_t *s);
void sloop_ui_rebuild_all(void);
void sloop_ui_zoom_knob(const struct knob *k);

/* 切页：0=PLAY(退役) 1=MIXER 2=STEP(退役) 3=TRANSPORT(退役) 4=GLOBAL(退役) 5=FX(退役) 6=SOUND
 * 7=(空位，未注册) 8=SAMPLE 9=PROJECTS 10=PRESETS 11=SONG 12=DSYN 13=FM6P 14=SYSTEM
 * 15=MOD(退役) 16=SCALE(退役) 17=VOICE(退役) 18=TOOLS（同 app_page_t；退役页 id 不
 * 重编号、也不再注册）；首次进入时构建该页。
 * 组作用域（ADR-005 §3）：目标页与当前页不同组时，顺序固定为「建目标页 →
 * 切到目标页 → 销毁源组全部已建页（含原当前页）」——因此离开组后源组 built=0；
 * 同组内切页只改显隐（已建页不重建）。快照里的组/子签选中态随页更新。
 * 可从任意任务调用（内部加锁）。返回：ESP_OK = 已落地；ESP_ERR_INVALID_ARG =
 * 非法页 id 或该页未注册（console 打印 `UI ERR not_registered <id>`）；
 * ESP_ERR_INVALID_STATE = UI 未启动；ESP_ERR_TIMEOUT = LVGL 锁超时
 * （**未切页**，console `UI` 据此打印 `UI ERR lock_timeout`）；ESP_ERR_NO_MEM =
 * 目标页构建失败（页面已切到错误状态条，console 打印 `UI ERR page_build <id>`）。 */
esp_err_t sloop_ui_switch_page(uint8_t page);

/* 请求切页（异步）：只记目标页，30ms UI 定时器在 LVGL 上下文执行。可从任意任务
 * 调用、不取任何锁；输入层（esc/tab）用它避免在输入路径上等 LVGL 锁。
 * 越界忽略；连续请求保留最后一个。 */
void sloop_ui_request_page(uint8_t page);

/* 当前页；UI 未启动返回 0xFF。 */
uint8_t sloop_ui_current_page(void);

/* 音符触发指示（原 PLAY 页大号指示）：API 保留（输入任务的调用点不动），**邮箱仍在**；
 * PLAY 页 5D-2 Task 6 退役后暂无消费者（30ms 定时器只清空邮箱，不点亮），闪现可后续落到 Live
 * 工具条（规格 §4 裁决）。契约：不取 LVGL/state/引擎锁——可从任意任务调用；
 * 只保留最新一个音符（无队列、无阻塞）。 */
void sloop_ui_flash_note(uint8_t note);

/* InputManager 入口（input.c）：code = tab5_keyboard 事件码（row<<4|col），
 * down = 按下/释放。物理键盘（input 任务按 tick 地板轮询，100Hz 下 10ms）与 console
 * `KEY` 注入共用；
 * 可从任意任务调用（内部互斥 + 状态层互斥），不得在 ISR 中调用。 */
void sloop_ui_input_key(uint8_t code, bool down);

/* 全停（console `KEY PANIC`）：释放输入层跟踪的所有已按下音符（逐条 note-off）、
 * 清 layer_held、撤销待执行切页。可从任意任务调用，不取 LVGL 锁。 */
void sloop_ui_input_panic(void);

/* 释放输入层按住的音符 / 鼓键 / PLAY 位（经**当前**执行端写 note-off 等），不改八度、不清层键 /
 * 待切页。`sloop_ui_set_mode` 在切换分派前调用：否则按住音符的松开沿会被派到新执行端，旧端的
 * FM-1 音挂住。可从任意任务调用；调用方已持输入互斥（Sym+enter 的 dispatch 内）也安全。 */
void sloop_ui_input_release_held(void);

/* 键盘八度移转（DI-53；del = −1 / backspace = +1，钳位 −3…+3，两键同按 = 0）：当前八度，只加在
 * note-on 的音高上（基音 48 + 键偏移 0..24 + 八度×12）。UI 局部态、不持久化；无锁读（单字节写），
 * 可在 UI 任务调用。 */
int8_t sloop_ui_input_octave(void);

/* 撤销待执行切页（清空异步切页邮箱）。console 同步切页（`UI`）与 `KEY PANIC`
 * 共用：避免「读当前页→请求同页」在切页中途读到旧值而漏撤销。不取 LVGL 锁。 */
void sloop_ui_cancel_pending_page(void);

/* TAP 注入（console `TAP <x> <y>`）：坐标 = 屏幕绝对坐标（含页签条，与触摸 indev
 * 同口径）。按当前页 hit-test 表命中矩形，执行与控件回调**相同的动作函数**
 * （EditCmd 层等价，见 ADR-005；不声称原始指针事件等价）。
 * 返回值区分四条路径：OK（命中，动作/参数填进 out，out 可为 NULL）、MISS（矩形
 * 表未命中，不改状态）、LOCK_TIMEOUT（未派发——console 打印
 * `TAP ERR lvgl_lock_timeout`）、QUIESCED（诊断期静默，未派发——console 打印
 * `TAP ERR quiesced`）。脚本不得把后两者与正常 miss 混判。
 * 内部取 LVGL 锁（命中后要改控件文本/立即刷新），仅 console 注入路径调用。 */
typedef enum {
    SLOOP_TAP_MISS = 0,
    SLOOP_TAP_STEP_CELL,     /* 空位（旧 STEP 页，5D-1b 退役）：数值是脚本与日志的接口，只增不重排 */
    SLOOP_TAP_STEP_DRUM,     /* 空位（同上）；没有页面再产生这两个种类 */
    SLOOP_TAP_TRACK_CARD,    /* a=track：CMD_SELECT_TRACK */
    /* 4..7 = 空位（TRANSPORT 页，5D-2 Task 6 退役）：没有页面再产生这四个种类，
     * 数值是脚本与日志的接口，只增不重排（与上面的 STEP 空位同一先例）。 */
    SLOOP_TAP_TRANSPORT_PLAY, /* 空位（退役） */
    SLOOP_TAP_TRANSPORT_STOP, /* 空位（退役） */
    SLOOP_TAP_TRANSPORT_BPM,  /* 空位（退役） */
    SLOOP_TAP_TRANSPORT_TOOL, /* 空位（退役） */
    SLOOP_TAP_PARAM_STEP,    /* 参数页 ± ：a=槽位 b=参数绝对 id v=落地后的值 d=±1（console 回显） */
    SLOOP_TAP_PARAM_FOCUS,   /* 参数页弧线/数值文本：a=槽位（只设焦点，不改值） */
    SLOOP_TAP_PARAM_LOCKED,  /* 参数页槽位不可编辑（引擎页不适用/鼓轨逐槽规则）：a=槽位 */
    SLOOP_TAP_PARAM_CHIP,    /* chip 页的 chip 行：a=页 id b=chip 下标（选中即生效） */
    SLOOP_TAP_FILE_SLOT,     /* FILE 页槽位（PROJECTS 卡 A–D / PRESETS 格）：
                              * a=页 id（PROJECTS/PRESETS）b=槽号（0..3 / 0..31） */
    SLOOP_TAP_FILE_ACTION,   /* FILE 页动作按钮：a=页 id b=槽号 v=0 SAVE/1 LOAD/2 ERASE。
                              * 动作后 store_status 的变化再由状态行/console 回显体现 */
    SLOOP_TAP_SOUND_ENGINE,  /* SOUND 页眉 ENGINE 行 ±（P4-F Task 5）：a=**写后回读**的引擎
                              * 下标(0..11) d=±1 err=sound_status（1 OK / 2 INVALID / 3 FROZEN）。
                              * 一条 CMD_SET_ENGINE（引擎默认值 + 预置 0）；名字由
                              * `sloop_ui_sound_status_text` 同源的 console 回显给出。 */
    SLOOP_TAP_SOUND_PRESET,  /* SOUND 页眉 PRESET 行 ±：a=写后回读的预置下标 d=±1
                              * err=sound_status。一条 CMD_SET_PRESET（预置的整份声音）。 */
    SLOOP_TAP_SOUND_KIT,     /* SOUND 页在**鼓轨**上的 KIT 行 ±：a=写后回读的 kit 号
                              * (P_E0) d=±1 err=0 已下发（CMD_SET_PARAM）/ 3 FROZEN。
                              * 鼓轨没有 ENGINE/PRESET 行。 */
    SLOOP_TAP_BANK_SLOT,     /* SOUND 页 bank 目标槽 ±（仅选中轨引擎为 FM6 时行可见，其余
                              * 引擎整行隐藏 ⇒ TAP miss）：a=页 id（SOUND）b=新槽号(0..26)
                              * d=±1。只改目标槽，不写存储/引擎 */
    SLOOP_TAP_BANK_STORE,    /* SOUND 页 BANK SAVE：a=页 id b=目标槽 v=0（CMD_BANK_PUT；
                              * 动作结果由状态行/console 回显体现） */
    SLOOP_TAP_BANK_ERASE,    /* SOUND 页 BANK ERASE：a=页 id b=目标槽 v=2（CMD_BANK_ERASE） */
    SLOOP_TAP_SAMPLE_SLOT,   /* SAMPLE 页槽管理行 U1..U4（P4-D Task 8）：a=页 id b=槽号(0..3)。
                              * 命中即把该槽写成 SET 宏（P_E0 = base + b，base 由 SAMPLE 的
                              * SET 描述符派生）经 CMD_SET_PARAM 下发；锁定页（选中轨引擎
                              * ≠ SAMPLE）不下发：此时 b=0xFF、v=0，console 回
                              * `slot=- select status="…"`（v=1 = 已下发）。 */
    SLOOP_TAP_SAMPLE_ACTION, /* SAMPLE 页 ERASE chip：a=页 id b=槽号(0..3) v=2（CMD_SAMPLE_ERASE；
                              * 当前 SET 不在 USR1..USR4 时页面本地拒绝、不下发命令）。
                              * 动作结果文本由 `sloop_ui_sample_status_text()` 与屏幕同源给出。 */
    SLOOP_TAP_DSYN_SEL,      /* DSYN 页选择（5E-3 Task 14）：kit chip / lane 垫 / 卡片旋钮
                              * （只设焦点）。a=kit(0..3) b=lane(0..15) d=卡片(0..3)
                              * v=旋钮扁平下标（卡片命中为 0xFF）。 */
    SLOOP_TAP_DSYN_FIELD,    /* DSYN 页单字段写（旋钮拖动 / 键盘 / `UI DSYN KNOB`）：
                              * a=字段码（0..23）b=卡片(0..3) d=卡内旋钮 v=**写后回读**
                              * err=0 成功 / 2 = 命令失败（synth_status != OK）。
                              * 字段名由 `sloop_ui_dsyn_field_name()` 给出。 */
    SLOOP_TAP_DSYN_STORE,    /* 空位（5E-3 Task 14 起 Store 走 SLOOP_TAP_DSYN_ACTION） */
    SLOOP_TAP_DSYN_AUDITION, /* 空位（5E-3 Task 14 起 lane 垫走 SLOOP_TAP_DSYN_ACTION） */
    SLOOP_TAP_DSYN_KIT,      /* 空位（5E-3 Task 14 起 Copy 走 SLOOP_TAP_DSYN_ACTION） */
    SLOOP_TAP_FM6P_SEL,      /* FM6P 页选择（5E-4 Task 19）：Track chip / 槽菜单 / 算子卡 /
                              * 旋钮命中（只设焦点）。a=track(0..2) b=slot(0..34)
                              * d=op(0..5) v=扁平旋钮下标(0..143) 或 0xFFFF（非旋钮）。
                              * 槽菜单选中改走 SLOOP_TAP_FM6P_BANK。 */
    SLOOP_TAP_FM6P_FIELD,    /* FM6P 单字段写（旋钮拖动 / 键盘 / ALG ±）：a=op(0..6，6=全局)
                              * b=字段号 v=**写后回读值**（ALG 是屏幕 1..32）err=0 成功 /
                              * 1 = 拒绝（NOT FM6 / 空槽）。字段名由
                              * `sloop_ui_fm6p_field_name()` 给出。 */
    SLOOP_TAP_FM6P_BANK,     /* 槽下拉选中：a=新槽号(0..34)（只改页内目标槽） */
    SLOOP_TAP_FM6P_SAVE,     /* FM6P 动作结果（库条芯片 / Voice 按钮）：a=sloop_fm6p_act_t
                              * b=槽号(0..34) v=COMPANION 的 rc（0/1/2/3，0xFF 传输失败）
                              * err=0 成功 / 1 = 拒绝或失败；结果文本由
                              * `sloop_ui_fm6p_status_text()` 与屏幕同源给出。 */
    SLOOP_TAP_SONG_SECTION,  /* SONG 页 A–D 卡：a=页 id b=section(0..3)（UI 局部选中，不写引擎） */
    SLOOP_TAP_SONG_ENTRY,    /* SONG 页歌曲条目 **0 起**（0..15）：a=页 id b=entry（UI
                              * 局部选中；屏幕 `01`/`ENTRY 2` 是 1 起，刻意的两种口径） */
    SLOOP_TAP_SONG_ACTION,   /* SONG 页动作 chip（P4-C Task 11）：
                              * a=页 id b=sloop_song_act_t v=写后回读值（scene/bars/count/
                              * loop/chain 项数；STORE/LOAD/… = 0）d=落点 section(0..3)
                              * err=0 成功 / 1..7 = app_seq_status_t（映射见 console）；
                              * 页面守卫（未就绪/走带中 MODE 或配置）回 7/5 且不发命令。
                              * 动作结果文本由 `sloop_ui_song_status_text()` 与屏幕同源给出。 */
    SLOOP_TAP_SYSTEM,        /* SYSTEM 页：a=行（0..8）v=写后回读值 d=±1 err=settings_status */
    SLOOP_TAP_TOOLS,         /* TOOLS 页三张 chip（P4-F Task 6）：a=动作（0 CLRSEQ / 1 INITSOUND /
                             * 2 NEWPRJ = sloop_tool_t）v=1 本次点按**只进入/保持预备态**
                             * （未执行，1.5s 内再点同一 chip 才执行）/ 0 已执行（一条
                             * CMD_TOOLS）。结果文本由 `ui_tools_status_text` 与屏幕同源给出
                             * （`AGAIN TO CONFIRM` / `PATTERN CLEARED` / `STOP THE SONG FIRST`…）。
                             * 5D-2 Task 5：a=3 QNT / 4 MODE / 5 START = REC 配置行（原 TRANSPORT
                             * 页，该页 5D-2 Task 6 退役；3 起接在 chip 后）——v=**写后回读**的原始值（quant_off /
                             * tempo_mode / count_mode），err=0 / 1 执行端拒绝（COMPANION 无映射）/
                             * 2..7 app_seq_status_t。 */
    SLOOP_TAP_SOUND_FOCUS,   /* SOUND 仪表盘的槽（5B-1）：a=卡片 b=卡内槽 v=成员表扁平下标
                             * （sound_layout_slot_index）。命中**存在**槽的矩形：只设焦点、不改值
                             * （作用域与锁定态由 console 经 sloop_ui_sound_slot_info 取）。 */
    SLOOP_TAP_SOUND_CARD,    /* SOUND 仪表盘的卡片标题行（5B-1）：a=卡片 v=**翻转后**的该卡折叠位
                             * （命中即翻折叠位，重排在下一拍）。 */
    SLOOP_TAP_SOUND_PICK_OPEN, /* SOUND 页眉行的名字区（5B-1 Task 6，中段；左右 42px 仍是 ∓1）：a=行
                             * （0 = ENGINE，鼓轨 = KIT / 1 = PRESET）。命中即打开选择器。 */
    SLOOP_TAP_SOUND_PICK,    /* SOUND 选择器（5B-1 Task 6）：a=0 引擎（d=1 时是鼓 kit）/ 1 预置，
                             * b=下标，v=命令值（**已下发**时；否则 0），d=1 鼓轨，
                             * err=SLOOP_PICK_ERR_*（0 已下发且状态层回 OK / 1 只移动 chip 高亮 /
                             * 2 预览别的引擎时点了预置行，未下发 / 3 确认的就是当前项，未下发、
                             * 已关闭 / 4 上下文已变，未下发、已关闭 / 5 FROZEN / 6 INVALID）。 */
    SLOOP_TAP_MIXER_LEVEL,   /* MIXER 推子（5B-2）：a=轨 v=**写后回读**的电平。轨 0–2 写
                             * CMD_SET_PARAM{P_LEVEL}；轨 3（鼓）写 CMD_SET_GLOBAL{L_G_DRLVL}
                             * ——鼓总线增益在上游读 song.g[G_DRLVL]，鼓轨的 P_LEVEL 是死参数。
                             * 命中同时选中该轨；电平按**滑块中心行程**（轨道 166..466 两端各
                             * 内缩 MIXER_KNOB_H/2=12px）线性 0..127，轨道上下的 54px 边距钳位
                             * 到 127/0（规格 §3）。 */
    SLOOP_TAP_MIXER_MUTE,    /* MIXER MUTE 按钮：a=轨 v=翻转后回读的 mute 位 0/1（CMD_MUTE） */
    SLOOP_TAP_MIXER_SOLO,    /* MIXER SOLO 按钮：a=轨 v=翻转后回读的 solo 位 0/1（CMD_SOLO） */
    SLOOP_TAP_MIXER_EDIT,    /* MIXER EDIT 按钮：a=轨；已选中该轨并发起切到 SOUND 页
                              * （异步请求：30ms UI 定时器落地，与 ENTER 同一动作函数） */
    SLOOP_TAP_MODE,          /* DEVICE 页模式按钮（5C-3，ADR-014 §7）：a=切换**后**的模式
                              * （0 LOCAL / 1 COMPANION）；与 `SYNC MODE`、键盘 Sym+enter、DEVICE 页
                              * 裸 ENTER 共用同一动作函数 sloop_ui_set_mode */
    SLOOP_TAP_SEQ_HEADER,    /* SEQUENCER 页步号表头（5D-1a Task 3）：b=绝对步号（页内选中步，
                              * 列高亮；不写引擎） */
    SLOOP_TAP_SEQ_CELL,      /* SEQUENCER 页鼓格：a=lane(0..15) b=绝对步号 d=写后回读的 bit
                              * v=写后回读的 16 lane 位图 err=0 成功 / 1..7 app_seq_status_t /
                              * 9 = SLOOP_SEQ_ERR_REJECTED / 10 = SLOOP_SEQ_ERR_UNAVAILABLE
                              * （CMD_DRUM_STEP_WRITE 读-改-写；失败时 v/d 为写前真值） */
    SLOOP_TAP_SEQ_LANE,      /* SEQUENCER 页 lane 名：a=lane(0..15)（页内选中 lane；不写引擎） */
    SLOOP_TAP_SEQ_BAR,       /* SEQUENCER 页控制条（5D-1a Task 4；第二行工具条 5D-1b Task 6a）：a=按钮（SLOOP_SEQ_BTN_*：
                              * 0 LIVE/STORE 芯片 / 1 SEND / 2 CLEAR / 3 FIT / 4 −12 / 5 +12 / 6 SEL / 7 DEL / 8 ♪ / 9 Q /
                              * 10 TIE / 11 R− / 12 R+ / 13 STEP n / 14 ROT / 15 LEN×2 / 16 LEN÷2 / 17 UNDO / 18 REDO）或
                              * SLOOP_SEQ_BAR_DIALOG；
                              * err=0 成功 / 1 拒绝（执行端回 false）/ 2 SEND 没有草稿 / 3 禁用态按钮 / 4 LOCAL 下
                              * 不可用；b / v / d 按 按钮 见 console 回显；5D-1b：LIVE 芯片 / SEND 弹的是重载确认时
                              * err=0 且 d = SLOOP_SEQ_BAR_DLG_RELOAD_*（对话框开着，见 sloop_ui_seq_dialog_open）*/
    SLOOP_TAP_SEQ_ROLL,      /* SEQUENCER 页合成轨卷帘的空格 / 音符（5D-1b Task 4 / 6a）：a=pitch b=绝对步号
                              * （音符 = 它的起点步）v=op（1 add / 2 remove / 3 select / 4 deselect / 5 clear /
                              * 0 none = 没写成）d=edge（−1 左缘把手区 / +1 右缘 / 0）sel=写后的选择音数
                              * err=0 成功 / 9 拒绝 / 10 步不可读 / 11 MAX 4 / 1..7 app_seq_status_t。
                              * 非选择态：点空格加音、点音符删整音（一条 CMD_STEP_WRITE）；选择态：点音切选择位、
                              * 点空格清选择，不写步 */
    SLOOP_TAP_SEQ_KEYS,      /* SEQUENCER 页卷帘的粘性键列（5D-1b Task 4 / 6a）：a=该行的音高（落页内音高光标 = 键盘
                              * ↑/↓ / ENTER 的音高光标，不写步） */
    SLOOP_TAP_SEQ_STEPDLG,   /* SEQUENCER 页的步编辑对话框（5D-1b Task 8）：a=控件 sloop_seq_sd_ctl_t b=对话框步（0 起）
                              * v / d / sel 按控件（见 sloop_seq_sd_ctl_t）err=0 成功 / 1..7 app_seq_status_t / 9 拒绝 /
                              * 10 步不可读 / 11 MAX 4；禁用态控件被点 = err 0、v 为写前真值（desc 里写 ignored）*/
    SLOOP_TAP_LIVE,          /* LIVE 页（5D-2 Task 4）：a = 控件（sloop_live_ctl_t）、b = 轨（0..3）/ punch 效果
                              * （0..26）、v = 主值（BPM / master 电平 / mute·solo 位 / 发送参数 id 在 b）、
                              * d = 相位（0 单动作 / 3 脉冲 = console TAP 的按下+松开；物理按压走 LVGL 事件，
                              * 不产生 TAP 结果）、err = 0 受理 / 1 执行端拒绝（SLOOP_LIVE_ERR_REJECTED） */
    SLOOP_TAP_SONG_EDIT,     /* SONG 编排编辑器：a=sloop_song_edit_ctl_t、b=折叠卡 0 起（底栏 0xFF）、
                              * v=操作后的值、err=0 成功/受理，否则 app_seq_status_t；提示与屏幕同源。 */
    SLOOP_TAP_TEXT,          /* 共享文本输入模态（5E-1 Task 4；挂顶层 layer）：a=控件
                              * （0 DEL / 1 OK / 2 CANCEL）、b=操作后的长度、v=操作后 active。
                              * 模态打开时先于页面 hit-test 命中（矩形见 page 文件头）*/
    SLOOP_TAP_RECORDER = 55, /* RECORDER 页（5E-6 Task 31）：a=SLOOP_REC_CTL_*、b=旋钮/分析器
                              * 序号、v=写后值（开关 = 0/1；旋钮 = 服务字段原始值；REC/STOP =
                              * 1）、d=方向（旋钮 TAP = +1）、err=0 成功 / 1 未动作或失败。
                              * 回显见 docs/dev/reference/console-and-injection.md。 */
    SLOOP_TAP_SAMPLE_UI = 56, /* Samples 页的其余控件（5E-2 Task 10）：a=sloop_sample_ctl_t、
                               * b=行/序号、v=写后回读值、d=方向、err=0 成功 / 2 命令失败 /
                               * sloop_sample_ctl.h 的语义。槽选择与 ERASE 仍走
                               * SLOOP_TAP_SAMPLE_SLOT / SAMPLE_ACTION（数值不变）。 */
    SLOOP_TAP_DSYN_ACTION,   /* DSYN 动作卡 / lane 垫（5E-3 Task 14）：a=sloop_dsyn_act_t、
                              * b=kit、d=lane、v=动作结果（STORE=rc、USE/COPY/RESET/NAME=1 成功、
                              * LANE=velocity）、err=0 成功 / 1 被拒 / 2 命令失败。 */
    SLOOP_TAP_PATTERNS = 58, /* PATTERNS 页（5E-5 Task 24）：a=kind（0 piano / 1 drum）、
                              * b=列表绝对下标（kind chip = 0xFF）、d=PAT_ACT_*（0 选中 /
                              * 1 Load / 2 Rename / 3 Delete / 4 kind chip）、
                              * v=写后行数/步数、err=0 成功 / 1 拒绝（走带中/无数据）/
                              * 2 命令失败。规格 §5.1 写的 54 与 5E-1 的 SLOOP_TAP_TEXT 冲突，
                              * 按「只增不重排」从末尾追加（见 docs/dev/reference/console-and-injection.md）。 */
} sloop_tap_kind_t;

/* SLOOP_TAP_LIVE 的 a（控件编号是脚本与日志的接口，只增不重排）。瞬时控件（垫 / THROW / FILL / STU / 发送）
 * 的 TAP 会发一对按下+松开（d = 3）；物理按住时由 PRESSED/RELEASED 产生 d = 1 / 2。
 *  - BPM：tap tempo（本地按节奏算 BPM 后写 G_BPM；见 page_live.c 文件头）
 *  - MST：工具条标签（v = 0 交还旋钮 = op 11 值 127；否则 v = 页面电平 + 1 的回读）
 *  - MASTER：工具条滑条（v = 页面电平 0..126）
 *  - SEND：b = 轨、v = 参数 id（合成轨 33..36；鼓轨 = 全局 REV 26 / DLY 32——见 page_live.c）*/
typedef enum {
    SLOOP_LIVE_CTL_PLAY = 0, SLOOP_LIVE_CTL_STOP, SLOOP_LIVE_CTL_BPM, SLOOP_LIVE_CTL_MST,
    SLOOP_LIVE_CTL_MASTER, SLOOP_LIVE_CTL_STU, SLOOP_LIVE_CTL_SEND, SLOOP_LIVE_CTL_MUTE,
    SLOOP_LIVE_CTL_SOLO, SLOOP_LIVE_CTL_FILL, SLOOP_LIVE_CTL_FILL_NEXT, SLOOP_LIVE_CTL_THROW_REV,
    SLOOP_LIVE_CTL_THROW_ECHO, SLOOP_LIVE_CTL_PAD, SLOOP_LIVE_CTL_COUNT
} sloop_live_ctl_t;
/* SLOOP_TAP_LIVE 的 d（相位）：console TAP 只有两种——单动作与瞬时控件的「按下+松开」一对。
 * 物理按压走 LVGL 事件、不产生 TAP 结果，所以没有 down / up 两个相位（不复用输入路径）。 */
#define SLOOP_LIVE_TAP    0u /* 单动作（PLAY/STOP/BPM/MST/MUTE/SOLO/FILL NEXT/滑条） */
#define SLOOP_LIVE_PULSE  3u /* console TAP：按下+松开一对（数值 1/2 曾用作 down/up，已删、不重排） */
/* SLOOP_TAP_LIVE 的 err：0 = 命令已受理；1 = 执行端拒绝（快照不可用 / 诊断冻结，未下发） */
#define SLOOP_LIVE_ERR_REJECTED 1u

/* SLOOP_TAP_RECORDER（5E-6 Task 31）的 a：RECORDER 页控件编号（脚本与日志的接口，只增不重排）。
 * b = 旋钮扁平下标 0..9 / 分析器下标 0..3；v = 写后值（开关 0/1、旋钮原始值、REC/STOP 1）；
 * d = 方向（旋钮 TAP = +1）；err = 0 成功 / 1 未动作或失败（屏幕状态行给出原因）。 */
enum {
    SLOOP_REC_CTL_REC = 0,
    SLOOP_REC_CTL_STOP,
    SLOOP_REC_CTL_TEST,
    SLOOP_REC_CTL_DATE,
    SLOOP_REC_CTL_NAME,
    SLOOP_REC_CTL_COMP,
    SLOOP_REC_CTL_LIM,
    SLOOP_REC_CTL_KNOB,
    SLOOP_REC_CTL_ANA,
};

typedef enum {
    SLOOP_SONG_EDIT_SELECT = 0, SLOOP_SONG_EDIT_LEFT, SLOOP_SONG_EDIT_RIGHT, SLOOP_SONG_EDIT_DELETE,
    SLOOP_SONG_EDIT_SECTION, SLOOP_SONG_EDIT_BARS_DN, SLOOP_SONG_EDIT_BARS_UP,
    SLOOP_SONG_EDIT_TIMES_DN, SLOOP_SONG_EDIT_TIMES_UP,
    SLOOP_SONG_EDIT_LOOP, SLOOP_SONG_EDIT_ADD, SLOOP_SONG_EDIT_READ, SLOOP_SONG_EDIT_SEND,
} sloop_song_edit_ctl_t;

#define SLOOP_SEQ_BAR_DIALOG 0xFFu /* SLOOP_TAP_SEQ_BAR 的 a：对话框按钮，b=1 SEND ALL（重载确认的单轨变体 = SEND）/ 2 DISCARD / 3 CANCEL；
                                    * d=1 该变体 */
/* SLOOP_TAP_SEQ_BAR 的 d（控制条）：LIVE 芯片弹对话框时 d = 2 = 重载确认（全部草稿）；SEND 弹对话框时 d = 1（b = 轨号）*/
#define SLOOP_SEQ_BAR_DLG_RELOAD_ALL 2u
#define SLOOP_SEQ_BAR_DLG_RELOAD_TRACK 1u
/* SLOOP_TAP_SEQ_BAR 的 a：控制条按钮下标（数值是 console 回显的接口）。第一行 0..5（page_seq.c 的按钮表，
 * SLOOP_SEQ_BTN_COUNT = 第一行的个数）；第二行工具条（5D-1b Task 6a，合成轨；page_seq_roll.c）从 6 起接在后面。 */
enum { SLOOP_SEQ_BTN_LIVE = 0, SLOOP_SEQ_BTN_SEND, SLOOP_SEQ_BTN_CLEAR, SLOOP_SEQ_BTN_FIT,
       SLOOP_SEQ_BTN_TR_DOWN, SLOOP_SEQ_BTN_TR_UP, SLOOP_SEQ_BTN_COUNT,
       SLOOP_SEQ_BTN_SEL = SLOOP_SEQ_BTN_COUNT, SLOOP_SEQ_BTN_DEL, SLOOP_SEQ_BTN_LEN, SLOOP_SEQ_BTN_QUANT,
       SLOOP_SEQ_BTN_TIE, SLOOP_SEQ_BTN_RH_DOWN, SLOOP_SEQ_BTN_RH_UP,
       SLOOP_SEQ_BTN_STEP, /* 第二行 `STEP n`（5D-1b Task 8）：两种轨型都有；b = 打开的对话框步（0 起）*/
       /* 5D-2 Task 5：原 TRANSPORT 页的 pattern 工具并入第二行（两种轨型都有；ROT = 轮转一步，LEN 的 ×2 / ÷2 一对，
        * UNDO / REDO 各一步）。b = 写后回读值：ROT = 0、×2/÷2 = 轨 LEN、UNDO/REDO = 0。
        * 5E-5 Task 25：`SAVE` 打开文本模态（名字）→ `sloop_ui_pattern_save`；b = 0 */
       SLOOP_SEQ_BTN_ROT, SLOOP_SEQ_BTN_LEN_X2, SLOOP_SEQ_BTN_LEN_D2, SLOOP_SEQ_BTN_UNDO, SLOOP_SEQ_BTN_REDO,
       SLOOP_SEQ_BTN_SAVE,
       SLOOP_SEQ_BTN_MAX };
/* 步编辑对话框（5D-1b Task 8）的 TAP 种类（SLOOP_TAP_SEQ_STEPDLG）：a = 控件（sloop_seq_sd_ctl_t）、b = 对话框步
 * （0 起）、v / d / sel 按控件（文案由 sloop_ui_seq_stepdlg_desc 给出）、err = 结果码。 */
typedef enum {
    SLOOP_SEQ_SD_CLOSE = 0, SLOOP_SEQ_SD_PREV, SLOOP_SEQ_SD_NEXT,
    SLOOP_SEQ_SD_LEN_DN, SLOOP_SEQ_SD_LEN_UP,       /* v = 写后音长（0 = 该步不是起音步）*/
    SLOOP_SEQ_SD_REST, SLOOP_SEQ_SD_TIE,            /* v = 写后 time */
    SLOOP_SEQ_SD_ACCENT, SLOOP_SEQ_SD_SLIDE,        /* v = 写后 flags */
    SLOOP_SEQ_SD_KEY,                               /* d = 音高 0..127，v = 1 加 / 0 删 */
    SLOOP_SEQ_SD_NUDGE_DN, SLOOP_SEQ_SD_NUDGE_UP,   /* v = 写后 micro */
    SLOOP_SEQ_SD_FILL_0, SLOOP_SEQ_SD_FILL_1, SLOOP_SEQ_SD_FILL_2, /* v = 写后 fill */
    SLOOP_SEQ_SD_LOCK_DEL,                          /* d = 参数 id，v = 被删的锁值 */
    SLOOP_SEQ_SD_LOCK_ADD,                          /* 打开锁选择器（v = 可锁参数条数）*/
    SLOOP_SEQ_SD_PICK_ITEM,                         /* d = 参数 id，v = 锁值 */
    SLOOP_SEQ_SD_DRUM_ON,                           /* d = lane，v = 写后 bit，sel = 写后 16 lane 位图 */
    SLOOP_SEQ_SD_DRUM_LVL, SLOOP_SEQ_SD_DRUM_RAT,   /* d = lane，v = 写后 2-bit 值 */
} sloop_seq_sd_ctl_t;

/* 5B-2：新 tap 种类从 40 起追加（追加前最后一项 SOUND_PICK = 39），只增不重排——
 * 数值是脚本与日志的接口。 */
_Static_assert(SLOOP_TAP_MIXER_LEVEL == 40 && SLOOP_TAP_MIXER_EDIT == 43 && SLOOP_TAP_MODE == 44 &&
                   SLOOP_TAP_SEQ_CELL == 46 && SLOOP_TAP_SEQ_BAR == 48 && SLOOP_TAP_SEQ_ROLL == 49 &&
                   SLOOP_TAP_SEQ_KEYS == 50 && SLOOP_TAP_SEQ_STEPDLG == 51 && SLOOP_TAP_LIVE == 52 && SLOOP_TAP_SONG_EDIT == 53 &&
                   SLOOP_TAP_TEXT == 54 && SLOOP_TAP_RECORDER == 55 && SLOOP_TAP_PATTERNS == 58,
               "SLOOP_TAP_MIXER_* 必须从 40 起追加；SLOOP_TAP_MODE = 44（5C-3）、SLOOP_TAP_SEQ_CELL = 46 / "
               "SLOOP_TAP_SEQ_BAR = 48（5D-1a）/ SLOOP_TAP_SEQ_ROLL = 49 / SLOOP_TAP_SEQ_KEYS = 50 / "
               "SLOOP_TAP_SEQ_STEPDLG == 51（5D-1b）/ SLOOP_TAP_LIVE == 52（5D-2）/ SLOOP_TAP_TEXT == 54（5E-1）/ "
               "SLOOP_TAP_RECORDER == 55（5E-6）/ SLOOP_TAP_PATTERNS == 58（5E-5；只增不重排）");

/* SEQUENCER 页鼓格写的两种非 app_seq_status_t 结果（sloop_tap_result_t.err；屏幕提示同源） */
#define SLOOP_SEQ_ERR_REJECTED 9u    /* 执行端拒绝：没下发、本地也没写（快照不可用 / 入队或载荷池整组预检没过） */
#define SLOOP_SEQ_ERR_UNAVAILABLE 10u /* 步数据不可读（COMPANION 初载中 / 快照不可用），未下发 */
#define SLOOP_SEQ_ERR_MAX4 11u        /* 卷帘：编码后某步发声音 > 4（SLOOP_TAP_SEQ_ROLL；整轨不改，提示 MAX 4 NOTES PER STEP）*/

/* SLOOP_TAP_SOUND_PICK 的结果码（sloop_tap_result_t.err） */
typedef enum {
    SLOOP_PICK_ERR_NONE = 0,
    SLOOP_PICK_ERR_HIGHLIGHT, /* 只移动 chip 高亮（预览），未下发 */
    SLOOP_PICK_ERR_PREVIEW,   /* chip 高亮 ≠ 当前引擎时点预置行：列表只读，未下发（回显 preview engine=<高亮>） */
    SLOOP_PICK_ERR_CURRENT,   /* 确认的就是当前引擎/预置/kit：未下发，选择器关闭 */
    SLOOP_PICK_ERR_CONTEXT,   /* 打开后选中轨/引擎已变：未下发，选择器关闭 */
    SLOOP_PICK_ERR_FROZEN,
    SLOOP_PICK_ERR_INVALID,
} sloop_pick_err_t;

/* SONG 页动作（P4-C Task 11）：控件回调与 console `TAP` 共用同一编号与同一个动作
 * 函数；一条动作 = 一条状态层命令（SECTION_* / CHAIN_* / SONG_MODE / SONG_REC /
 * SONG_SET），绝不直接写上游全局。CHAIN 的触摸语义 = SAVE 层 begin/commit：
 * 第一次按 = begin（立即请求选中 section）；链中 tap A–D 卡只进 UI 临时列表；
 * 再按 = commit（一次原子安装）。CANCEL = CMD_CHAIN_CANCEL。
 * BARS-/COUNT- 等按钮各是一条 CMD_SONG_SET（整份 cfg 随命令下发）。 */
typedef enum {
    SLOOP_SONG_STORE = 0, SLOOP_SONG_LOAD, SLOOP_SONG_ERASE, SLOOP_SONG_JUMP,
    SLOOP_SONG_MODE, SLOOP_SONG_CHAIN, SLOOP_SONG_CANCEL, SLOOP_SONG_REC,
    SLOOP_SONG_SCENE, SLOOP_SONG_BARS_DN, SLOOP_SONG_BARS_UP,
    SLOOP_SONG_COUNT_DN, SLOOP_SONG_COUNT_UP, SLOOP_SONG_LOOP,
    SLOOP_SONG_ACT_COUNT,
} sloop_song_act_t;

typedef struct sloop_tap_result {
    sloop_tap_kind_t kind;
    uint8_t a, b;
    int16_t v;
    int8_t d;  /* SLOOP_TAP_PARAM_STEP / SLOOP_TAP_BANK_SLOT：±1 步进/选槽方向 */
    uint8_t err; /* 结果码（按 kind）：0 = 成功；否则多为 app_seq_status_t（6 frozen /
                  * 5 blocked / 4 full / 3 invalid / 2 not_found / 7 error）；
                  * SLOOP_TAP_SEQ_* 的专用码见各自的 SLOOP_SEQ_ERR_* 。 */
    uint8_t sel; /* SLOOP_TAP_SEQ_ROLL：写后 / 切换后的选择音数（5D-1b Task 6a；其余种类 0）*/
    uint8_t kit; /* SLOOP_TAP_DSYN_*：当前 kit（其它 kind 0） */
    uint8_t lane; /* SLOOP_TAP_DSYN_*：当前 / 命中的 lane（其它 kind 0） */
} sloop_tap_result_t;

typedef enum {
    SLOOP_TAP_RESULT_OK = 0,
    SLOOP_TAP_RESULT_MISS,        /* 矩形表未命中（正常未命中，不改状态） */
    SLOOP_TAP_RESULT_NOT_STARTED, /* UI 未启动 */
    SLOOP_TAP_RESULT_LOCK_TIMEOUT, /* LVGL 锁超时：未派发 */
    SLOOP_TAP_RESULT_QUIESCED     /* 诊断期静默：未派发（console 打印 TAP ERR quiesced） */
} sloop_tap_result_status_t;

sloop_tap_result_status_t sloop_ui_input_tap(int16_t x, int16_t y, sloop_tap_result_t *out);

/* 共享文本输入模态（5E-1 Task 4，关 DI-37 的 UI 部分）：标题 + 输入框 + DEL / OK / CANCEL，
 * 挂在**顶层 layer**（不新增 LVGL 页、不占页面 est；页面切换不销毁模态）。字符输入走键盘
 * （输入任务在演奏/层路由之前吞掉 A–Z / 0–9 / space / del / backspace / enter / esc；
 * `tab` 透传并关闭模态），页面用 poll 在 update 里接走确认结果。
 * - open：title 可 NULL；initial 过字符集与 max_len（0 或 >40 钳到 40）；charset 见
 *   `docs/dev/reference/console-and-injection.md` 的 TEXT 行（0 默认 / 1 名字 / 2 全可打印）。
 *   返回 false = 参数非法（title 超过 24 字节或含非可打印字符）。
 * - active：模态是否打开（任意任务，不取 LVGL 锁）。
 * - poll：true = **刚**确认；把文本拷进 out（cap 不够则截断）并清一次性 pending。
 * - stat：console `TEXT STAT` 用的只读快照（active/pending/len/max/charset/title/text）。
 * 线程：open/poll/stat 可从任意任务调用；控件在下一个 30ms UI 拍落地。 */
#define SLOOP_UI_TEXT_MAX 40      /* 输入缓冲上限（调用方的 8/10/40 由它钳住；5E-5 起 pattern 名 40）*/
#define SLOOP_UI_TEXT_TITLE_MAX 24 /* 标题上限（ASCII）*/
typedef struct {
    bool active;  /* 模态打开 */
    bool pending; /* 已确认、还未被 poll 接走 */
    uint8_t len, max_len, charset;
    char title[SLOOP_UI_TEXT_TITLE_MAX + 1];
    char text[SLOOP_UI_TEXT_MAX + 1];
} sloop_ui_text_stat_t;

bool sloop_ui_text_open(const char *title, const char *initial, uint8_t max_len, uint8_t charset);
bool sloop_ui_text_active(void);
bool sloop_ui_text_poll(char *out, size_t cap);
bool sloop_ui_text_stat(sloop_ui_text_stat_t *out);
/* console `TEXT TYPE|OK|CANCEL` 与页面动作的模型入口（与键盘路由走同一份纯模型：字符集与
 * 上限同源）。type 返回 false = 字符被字符集/上限拒绝；confirm/cancel 与 enter/esc 同义。 */
bool sloop_ui_text_type(char c);
void sloop_ui_text_confirm(void);
void sloop_ui_text_cancel(void);

/* FILE 页上下文（InputManager 路由，P4-B Task 12）：当前页是 PROJECTS/PRESETS 时
 * ←/→ 在槽位间移动选中槽、ENTER = LOAD（SAVE/ERASE 只走触摸按钮与 console，避免与
 * 演奏键冲突）。
 * 三个函数都不取 LVGL 锁（可在输入任务调用）：选中槽是 UI 局部态，页面描边由 30ms
 * UI 定时器的 update() 落地；LOAD 走状态层 CMD_PRESET_LOAD/CMD_PROJECT_LOAD。
 * 非 FILE 页/UI 未启动时为空操作。sloop_ui_file_status_text 返回当前 FILE 页状态行
 * 文本（console `TAP` 回显与屏幕文本同源）；非 FILE 页返回 NULL。 */
bool sloop_ui_file_page_active(void);
void sloop_ui_file_slot_move(int8_t delta); /* ←/→：±1 槽位（环绕） */
void sloop_ui_file_load(void);              /* ENTER：LOAD 选中槽 */
const char *sloop_ui_file_status_text(void);

/* 参数页上下文（InputManager 路由，ADR-008）：当前页是参数页（GLOBAL/FX/SOUND…）
 * 时 ←/→ 选槽、↑/↓ 调值，不再驱动 STEP 焦点/轨焦点。
 * 三个函数都不取 LVGL 锁（可在输入任务调用）：焦点是 UI 局部态（临界区保护），
 * 调值走状态层 CMD_SET_PARAM/CMD_SET_GLOBAL，页面控件由 30ms UI 定时器刷新。
 * 非参数页/UI 未启动时为空操作；不可编辑的引擎页（所选轨引擎与页不符）忽略调值。 */
bool sloop_ui_param_page_active(void);
void sloop_ui_param_focus_move(int8_t delta); /* ←/→：±1 槽位（跳过空槽/隐藏槽，环绕） */
void sloop_ui_param_adjust(int8_t delta);     /* ↑/↓ 与 ENTER(+1)：±1 原始步进（钳位在引擎） */

/* 参数页 chip 框架（P4-F Task 4/5；布局表 page_layout.c，ADR-008 §8.9）：MOD/SCALE/VOICE/
 * GLOBAL/FX 页由多个 chip 复用同一组 8 个旋钮，选中 chip 是**页内 UI 局部态**（chip 行、键盘
 * 与 console `UI <page> CHIP <n>` 共用；切 chip 零分配重配，下一个 30ms 拍落地）。
 * - sloop_ui_param_page(page)：该页 id 在参数页布局表里（GLOBAL/FX/SOUND/SAMPLE/
 *   MOD/SCALE/VOICE；APP_PAGE_FM6 是空位 id ⇒ false）；未启动前即可调用（只查表）。
 * - sloop_ui_param_chip_count(page)：页的有名 chip 数（0 = 整页，无 chip 行：SOUND/SAMPLE）。
 * - sloop_ui_param_chip_set(page, chip)：写选中 chip；越界/非 chip 页 =
 *   ESP_ERR_INVALID_ARG，条件 chip 在当前上下文隐藏 = ESP_ERR_NOT_ALLOWED（不改选择），
 *   另有 INVALID_STATE（UI 未启动/诊断期静默）、TIMEOUT（LVGL 锁超时）。
 * - sloop_ui_param_chip_get(page)：生效 chip（隐藏时 = 夹后的首个可见 chip）；非参数页 0。
 * - sloop_ui_param_slot_locked(page, chip, slot)：槽位是否锁定（显示 -- 且拒绝编辑：
 *   引擎页不适用、鼓轨逐槽规则、槽不存在）。只读状态层快照与布局表，不取 LVGL 锁。 */
bool sloop_ui_param_page(uint8_t page);
uint8_t sloop_ui_param_chip_count(uint8_t page);
esp_err_t sloop_ui_param_chip_set(uint8_t page, uint8_t chip);
uint8_t sloop_ui_param_chip_get(uint8_t page);
bool sloop_ui_param_slot_locked(uint8_t page, uint8_t chip, uint8_t slot);
/* 槽位诊断（console `UI <page> CHIP` 的逐槽行）：id = 状态层命令里的绝对 id，label =
 * 旋钮正在显示的名称（"-" = 无控件），locked = 显示 -- 且拒绝编辑。槽不存在回 false。 */
bool sloop_ui_param_slot_info(uint8_t page, uint8_t chip, uint8_t slot, uint8_t *id,
                              const char **label, bool *locked);

/* Sound 仪表盘（SOUND 页；5B-1 Task 3，逻辑在 page_sound.c）：脚本靠它定位槽、滚动视口并
 * 注入槽级拖动。槽一律用成员表的扁平下标（卡片 × 卡内槽 ⇄ 扁平下标：
 * sloop_ui_sound_slot_index）。错误码：UI 未启动或当前页不是仪表盘 = ESP_ERR_INVALID_STATE；
 * 页对象未建（含诊断期静默）= ESP_ERR_INVALID_STATE；下标越界 = ESP_ERR_INVALID_ARG；
 * 槽不存在（当前上下文没有这个槽）= ESP_ERR_NOT_FOUND；持锁入口另有 ESP_ERR_TIMEOUT。
 * 不取锁的入口只读 PSRAM 里的槽状态与单字节当前页，最坏读到相邻拍的解析结果。 */
bool sloop_ui_sound_dashboard_active(void);                 /* 无锁 */
uint16_t sloop_ui_sound_slot_index(uint8_t card, uint8_t slot); /* 卡片/卡内槽 → 扁平下标；越界 0xFFFF。无锁、只查表 */
uint16_t sloop_ui_sound_slot_total(void);                   /* 当前上下文存在的槽数。无锁 */
uint16_t sloop_ui_sound_collapsed(void);                    /* 折叠位掩码（一位一张卡）。无锁 */
esp_err_t sloop_ui_sound_slot_info(uint16_t flat, uint8_t *card, uint8_t *slot, uint8_t *scope,
                                   uint8_t *id, const char **label, bool *locked, int16_t *value); /* 无锁 */
esp_err_t sloop_ui_sound_slot_rect(uint16_t flat, int16_t *x, int16_t *y, int16_t *w, int16_t *h); /* 持锁；屏幕绝对坐标 */
esp_err_t sloop_ui_sound_scroll_get(int16_t *y, int16_t *max_y); /* 持锁 */
esp_err_t sloop_ui_sound_scroll_set(int16_t y);                /* 持锁；钳位 [0, max] */
/* 槽级旋钮注入（console `UI SOUND KNOB <flat> <press|drag> <dx> <dy>`，dx/dy 相对槽圆心）：
 * 与 `UI KNOB` 同语义（press 记锚点不改值；drag = 相对锚点的角度差 → 值差），走与物理触摸
 * 相同的处理路径。ESP_OK = 接受；ESP_ERR_NOT_FOUND = 环带外/无锚点或槽不存在；
 * ESP_ERR_NOT_ALLOWED = 锁定槽。*value 回填槽当前值（可 NULL）。持锁 */
esp_err_t sloop_ui_sound_test_knob(uint16_t flat, int32_t dx, int32_t dy, bool press, int16_t *value);

/* Sound 仪表盘的焦点与折叠（5B-1 Task 4，逻辑在 page_sound.c）。焦点槽悬空或被折叠时，按扁平序
 * 移到下一个可聚焦的槽；无处可移而焦点槽仍存在（全部折叠）则保持焦点并拒绝编辑，焦点槽已不存在
 * 才回退到首个存在槽。没有存在槽 ⇒ NONE。←/→ 跳过折叠卡片；滚动与重排在随后的 30ms 拍里。 */
esp_err_t sloop_ui_sound_focus_get(uint16_t *flat, uint8_t *card, uint8_t *slot); /* 无锁；flat/card/slot 可 NULL */
/* 写焦点并立即滚到可见（持锁）。flat 越界 ESP_ERR_INVALID_ARG；当前上下文不存在的槽
 * ESP_ERR_NOT_FOUND；页对象未建 ESP_ERR_INVALID_STATE；锁超时 ESP_ERR_TIMEOUT。 */
esp_err_t sloop_ui_sound_focus_set(uint16_t flat);
/* 翻第 card 张卡的折叠位（持锁；卡片重排在下一拍）。card ≥ 13 回 ESP_ERR_INVALID_ARG。 */
esp_err_t sloop_ui_sound_card_toggle(uint8_t card);

/* Sound 选择器（5B-1 Task 6，逻辑在 page_sound_picker.c）：点页眉行名字区（TAP 回
 * SLOOP_TAP_SOUND_PICK_OPEN）打开的引擎/预置/鼓 kit 面板；chip 只高亮，列表行选择各发一条
 * CMD_SET_ENGINE / CMD_SET_PRESET / CMD_SET_PARAM（kit）并关闭。下面三个**不取 LVGL 锁**，给键盘
 * 路由（输入任务）用：active = 面板打开；confirm = ENTER（焦点在列表 ⇒ 选中该行——row 1 预览态不动作；
 * 焦点在 chip 行 ⇒ 换引擎）；cancel = ESC（只关面板，不切页）。选择器打开时 ←/→/↑/↓ 仍走
 * sloop_ui_param_focus_move / sloop_ui_param_adjust，由页面层转给选择器。 */
bool sloop_ui_sound_picker_active(void);
void sloop_ui_sound_picker_confirm(void);
void sloop_ui_sound_picker_cancel(void);
/* console `UI SOUND PICK [<n>]`（持锁）：第 n 行的文字与是否当前项 / 屏幕矩形（含 72px 页签条），
 * 以及状态行（打开的行、当前引擎、chip 高亮、列表行数）。未打开（或不在仪表盘页）
 * ESP_ERR_INVALID_STATE；n ≥ 行数 ESP_ERR_NOT_FOUND；锁超时 ESP_ERR_TIMEOUT。 */
esp_err_t sloop_ui_sound_pick_rect(uint8_t n, int16_t *x, int16_t *y, int16_t *w, int16_t *h);
esp_err_t sloop_ui_sound_pick_info(uint8_t n, char *buf, uint32_t buf_n, bool *current);
esp_err_t sloop_ui_sound_pick_status(uint8_t *row, uint8_t *engine, uint8_t *highlight, uint8_t *rows);
/* 调试注入（持锁；console `UI SOUND PICK press|release <x> <y>`，屏幕坐标）：一次按下 / 松手，走与
 * 触摸回调相同的入口，返回下面的落点码；未打开 / 不在仪表盘页 = SLOOP_PICK_TAP_OUTSIDE。 */
int8_t sloop_ui_sound_picker_touch(bool press, int16_t x, int16_t y, sloop_tap_result_t *out);
/* 松手点（TAP / 触摸回调 / 注入共用）的落点码：sloop_ui_sound_picker_touch 的返回值 */
#define SLOOP_PICK_TOUCH_MOVED (-2) /* 松手点离按下点超过 4px：不算点击，未执行任何动作 */
#define SLOOP_PICK_TOUCH_NO_PRESS (-3) /* 没有在前的按下点：裸 release 不算点击 */
#define SLOOP_PICK_TAP_OUTSIDE 0    /* 面板外：不归选择器 */
#define SLOOP_PICK_TAP_HIT     1    /* 命中 chip / 列表行：已执行动作 */
#define SLOOP_PICK_TAP_BLANK  (-1)  /* 面板内空白：未执行（TAP 注入按 miss 回显） */

/* SEQUENCER 页光标（5D-1a Task 3；InputManager 路由，逻辑在 page_seq.c / page_seq_roll.c）：选中步 × 选中 lane
 * 是页内局部态（点表头 / 点格 / 点 lane 名 / ←→↑↓ 都落在这里），列高亮、光标描边与滚进视口由 30ms 拍落地。
 * - ←/→：选中步在 0..LEN−1 环绕（合成轨上的提示同样是 `STEP n <音名>`）；↑/↓：鼓轨 = 选中 lane 0..15 环绕；
 * - ENTER：鼓轨 = 切换光标格的 lane 位（CMD_DRUM_STEP_WRITE 读-改-写，与点格同一动作函数）；联动模式下经执行端
 *   下发（5D-1a Task 4：Now 立即入队 / Late 只进草稿），设备快照不可用时被拒并提示。
 * 5D-1b Task 6a：合成轨上 ↑/↓ 移动**音高光标**（0..127 环绕，把该行滚进视口；提示 `STEP n <音名>`），ENTER =
 * 在光标处 toggle(步, 音高, ♪ 新音长)——命中 ⇒ 删整音，否则加音；变化步打包成一条 CMD_STEP_WRITE（与卷帘点按
 * 同一路径），编码出 MAX 4 / 执行端拒绝 / 步不可读 ⇒ 不改、提示（KEY 回显的 seq= 同源）。
 * 这些入口都不取 LVGL 键（输入任务/console 可调用）；非 SEQUENCER 页为空操作。 */
bool sloop_ui_seq_page_active(void);
void sloop_ui_seq_cursor_move(int8_t dstep, int8_t dlane); /* ←/→ = ±1 步；↑/↓ = ±1 lane（只给一个） */
void sloop_ui_seq_cursor_toggle(void);                     /* ENTER：切换光标格 */
/* Sequencer 页选中的鼓 lane（页内局部态 0..15，跨组页面重建保留；= 上面的选中 lane 的读写口）：console
 * `UI LANE [<n>]` 与网格光标共用（原 TRANSPORT 页鼓轨 LVL/RAT/MIC 的写入目标已随页退役）。set 越界忽略；
 * 不取 LVGL 锁。 */
uint8_t sloop_ui_seq_lane_get(void);
void sloop_ui_seq_lane_set(uint8_t lane);
/* Sequencer 页的模态对话框（页内局部态；两种来路，同一套几何与规则）：
 *  - 「未发送的 Store 草稿」（Store → Live 且有草稿）：SEND ALL / DISCARD / CANCEL；
 *  - 重载确认 `SEQ_DLG_RELOAD_SEND`（5D-1b Task 5）：要发的草稿基底已变（草稿之后设备重载过——外源 RELOAD，或 op 8 改了
 *    这条轨），SEND 会盖掉设备上的新图案。单轨 SEND 弹的是 SEND / DISCARD / CANCEL（发完留在 Store；DISCARD 只丢这一轨），
 *    Store → Live 时全部草稿只问一次（SEND ALL / DISCARD / CANCEL，同上一种）。
 * 打开时焦点在 CANCEL；←/→ 移动焦点、ENTER 选中、esc = CANCEL；网格手势、控制条按钮与其余键盘动作（SEL 选轨 / 空格 /
 * Sym+enter / 录音……，input.c 的模态闸）都不响应；↑/↓ 无动作。与 TAP 同一动作函数。
 * 前提是 COMPANION 的 Late：切回 Now / 断线 / 换到 LOCAL ⇒ page_seq_update 关闭它。 */
bool sloop_ui_seq_dialog_open(void);
void sloop_ui_seq_dialog_move(int8_t delta);  /* ±1，环绕 */
void sloop_ui_seq_dialog_confirm(void);       /* ENTER = 选中焦点项 */
void sloop_ui_seq_dialog_cancel(void);        /* esc = CANCEL（留在 Store）*/
/* 5D-1b Task 8：步编辑对话框（Sloop Go 的 StepDialog / StepEditor / DrumStepEditor）开着时同一组入口改走它——move =
 * 上一步 / 下一步（0..LEN−1 环绕，页内光标跟着走；锁选择器开着无动作）、confirm 无动作、cancel = 关闭（锁选择器 ⇒
 * 回步对话框）；sloop_ui_seq_dialog_open 对两种对话框都为 true（input.c 的模态闸据此）。
 * 入口 = 第二行 `STEP n`（两种轨型；n = 页内选中步）或 sloop_ui_seq_step_dialog_open；合成轨 = 步对话框、鼓轨 = 鼓步
 * 对话框，`+ LOCK` 之上再叠一层锁选择器。每一下即时提交（没有 OK / Cancel）。前提：选中轨的步数据可读；换轨 /
 * 换模式 / 断线（步数据不可读）⇒ page_seq_update 关闭它。不取 LVGL 锁；非 SEQUENCER 页 / 步不可读 / 已有别的
 * 对话框 ⇒ 不开（返回 false）。离页（含同组子页签）⇒ SEQ 页的下一拍 update 关闭；`_active` 自带页检查，
 * 隐藏页上的琴键分流不会命中。 */
#define SLOOP_SEQ_STEP_CURSOR 0xFFu /* sloop_ui_seq_step_dialog_open 的 step：页内光标步（`STEP n` 按钮同值）*/
bool sloop_ui_seq_step_dialog_open(uint8_t step);
bool sloop_ui_seq_step_dialog_active(void); /* 步对话框（合成 / 鼓）或其上的锁选择器开着 */
bool sloop_ui_seq_step_synth_active(void);  /* 仅合成步对话框本身（不含鼓步 / 锁选择器） */
/* 实体琴键（input.c 的模态闸之前分流；仅合成步对话框、锁选择器没开时）：在该步 toggle(音高, 长度 1)，
 * 不发 NOTE_ON / NOTE_OFF（键松开是空操作）。同一状态层命令路径（一条 CMD_STEP_WRITE），结果进提示邮箱。 */
void sloop_ui_seq_step_note_toggle(uint8_t pitch);
/* 对话框的当前状态（console `UI STEPDLG`）：kind = closed / send_all / discard / cancel（焦点）/ step_synth /
 * step_drum / lock_pick，step = 对话框步（0 起；closed 时为页内选中步）。 */
void sloop_ui_seq_step_dialog_state(const char **kind, uint8_t *step);
/* TAP 回显文案（console `TAP` 的 SLOOP_TAP_SEQ_STEPDLG）：`SEQ stepdlg <控件> step=<n>[ …]`（不含 hint / ERR 令牌）。
 * 返回指针指向 buf。 */
const char *sloop_ui_seq_stepdlg_desc(const sloop_tap_result_t *r, char *buf, size_t n);
/* Now / Late 与草稿（5D-1a Task 4；规格 §3.5；实现在 view.c，只读内存）：
 * Late（控制条 STORE）下该轨的步编辑只进 fm1_state 的 RAM 草稿、不下发，步读口对有草稿的轨返回草稿；
 * micro / fill / 锁两种模式都立即发送、不进草稿。LOCAL 恒为 Now、无草稿。 */
bool sloop_ui_seq_late(void);      /* Late = true（COMPANION 才可能为 true）*/
uint8_t sloop_ui_seq_drafts(void); /* 位 t = 轨 t 有草稿（Sloop Go 的 drafts 1,3）*/
/* 位 t = 轨 t 有草稿**且基底已变**（5D-1b Task 5：草稿之后设备重载过——外源 RELOAD，或 op 8 改了这条轨的图案）；
 * 对这类轨 SEND 会盖掉设备上的新图案 ⇒ Sequencer 页先弹重载确认对话框（SEQ_DLG_RELOAD_SEND）。 */
uint8_t sloop_ui_seq_draft_reload(void);
/* 状态行当前提示（屏幕同源：`STEP n <lane> <ON|OFF|力度>` / `STEP EDIT: NOT SENT` / …）；
 * *seq = 提示序号（每条 +1，可 NULL）。返回指针指向组件内静态缓冲（下一次调用覆盖），没有提示
 * = NULL。不取 LVGL 锁。 */
const char *sloop_ui_seq_hint_text(uint32_t *seq);

/* EDIT 层步工具（P4-F Task 6，ADR-006；原 STEP 页的步工具，5D-1b 随旧页退役迁到 Sequencer 页；InputManager
 * 的 Aa+k / Aa+l / Aa+9（或 Aa+;）与 console `KEY` 注入共用）：作用于 **SEQUENCER 页**的选中轨 × 页内选中步
 * （绝对步 0..LEN−1；非 SEQUENCER 页为空操作）。读 view 步读口、写 state_apply——LOCAL 写本地引擎，
 * COMPANION 由执行端下发（ADR-014 A.8）。
 *  - LOCK：把状态层记录的 last_param（本轨最后碰过的参数）以该轨当前值锁到光标步（CMD_LOCK_SET）；
 *    UNLOCK：删除该键的锁（CMD_LOCK_DEL，无锁 = NO LOCK）；FILL：光标步的 fill 条件循环
 *    NORMAL → FILL ONLY → NO FILL → NORMAL（CMD_SET_FILL，值取读口里的当前条件 +1）。
 *    可锁性、锁表容量、空步与冻结的判定都在状态层/引擎或执行端，本层只回读 seq_status。
 *  - 结果文本进 Sequencer 页的状态行提示邮箱（顶替 ≈2.4s）：`LOCKED <参数名>` / `UNLOCKED` / `FILL <模式>` /
 *    `NO STEP` / `NO PARAM` / `NO LOCK` / `NOT LOCKABLE` / `LOCK TABLE FULL` / `FROZEN`；console `KEY` 经
 *    sloop_ui_seq_hint_text 取同一份（行尾 `seq="…"`）。 */
typedef enum {
    SLOOP_STEP_TOOL_LOCK = 0,
    SLOOP_STEP_TOOL_UNLOCK,
    SLOOP_STEP_TOOL_FILL,
} sloop_step_tool_t;
void sloop_ui_step_tool(uint8_t tool);
/* EDIT 层 Aa+a–g（pitch_class 0..11）：删除 SEQUENCER 页光标步里所有该音级的音符（合成轨；
 * CMD_ERASE_NOTE 显式带绝对步号，经 state_apply；非 SEQUENCER 页为空操作）。不取 LVGL 锁。 */
void sloop_ui_step_erase(uint8_t pitch_class);

/* TOOLS 页状态行文本（console `TAP` 回显与屏幕同源；P4-F Task 6）：预备态给出
 * `AGAIN TO CONFIRM`，否则是最近一次执行动作的结果（theme.h 的 ui_tools_status_text
 * 单一映射）。当前页不是 TOOLS、或页未建（已随 MIX 组销毁）时返回 NULL。不取 LVGL 锁。 */
const char *sloop_ui_tools_status_text(void);

/* SOUND 页 bank 存取行（P4-F Task 5 起随 FM6 引擎出现在 SOUND 页底部；原属 FM6 页）的
 * 状态行文本（console `TAP` 回显与屏幕文本同源；P4-B Task 13）：当前页不是 SOUND、
 * bank 行尚未构建（页未建/已随源组销毁）、或行隐藏（选中轨不是 FM6 引擎的合成轨——
 * 那时 TAP 不命中）时返回 NULL。映射复用 theme.h 的 ui_file_status_text（act 0 SAVE /
 * 2 ERASE，与 FILE 页同一套
 * 文案：`SAVE OK` / `ERASE OK` / `STOP BEFORE SAVE` / `NO STORAGE` /
 * `DRUM TRACK: NO SOUND`）。不取 LVGL 锁（只读 UI 局部态 + 状态层快照），可在
 * console/任意任务调用。 */
const char *sloop_ui_bank_status_text(void);

/* SAMPLE 页槽管理行的状态行文本（console `TAP` 回显与屏幕文本同源；P4-D Task 8）：
 * 当前页不是 SAMPLE、或槽管理行尚未构建（页未建/已随源组销毁）时返回 NULL。页面本地
 * 拒绝（SET 不在 USR1..USR4，或选中轨引擎 ≠ SAMPLE）返回 `NOT USR`；其余映射由
 * theme.h 的 ui_sample_status_text 单一给出（`SET U<n>` 槽选中已写入 SET /
 * `ERASE OK` / `STOP BEFORE ERASE` / `NO STORAGE` / `ERASE ERROR`）。不取 LVGL 锁
 * （只读 UI 局部态 + 状态层快照），可在 console/任意任务调用。 */
const char *sloop_ui_sample_status_text(void);

/* Samples 页（5E-2 Task 10；独立页，从参数页框架摘出）：
 *  - 模式 / 选中槽 / 名字是页内 UI 局部态；console `UI SAMPLE ...` 与页面控件共用。
 *  - open_count/open_pick 只服务注入与无人值守验证：Open 把 `/storage/in` 与
 *    `/sdcard/WAV` 的 .wav 列进页面缓冲，open_pick(n) 与点文件行同一动作函数
 *    （sample_src_add_path，只有 Send 才写槽/上传）。
 *  - mark(op, index, delta)：0 加标记（index 忽略）、1 移动（delta = 采样帧）、
 *    2 删除、3 按 hits、4 按网格、5 按等分。与页面按钮同一动作函数。
 *  - send 用当前源列表/标记调 sample_job_build_slot（LOCAL 写槽 / COMPANION 上传）。
 *  - 键盘：←/→ 选槽、↑/↓ 选行/标记、ENTER 播放/选中。 */
#define SLOOP_UI_SAMPLE_MODE_FILES 0u
#define SLOOP_UI_SAMPLE_MODE_CHOP  1u
uint8_t sloop_ui_sample_slot_get(void);
const char *sloop_ui_sample_name(void);
void sloop_ui_sample_slot_set(uint8_t slot);
uint8_t sloop_ui_sample_mode_get(void);
void sloop_ui_sample_mode_set(uint8_t mode);
uint8_t sloop_ui_sample_sens_get(void);
uint32_t sloop_ui_sample_open_count(void);
bool sloop_ui_sample_open_pick(uint32_t index);
bool sloop_ui_sample_send(void);
bool sloop_ui_sample_mark(uint8_t op, uint8_t index, int32_t delta);
bool sloop_ui_sample_page_active(void);
void sloop_ui_sample_slot_move(int8_t delta);
void sloop_ui_sample_row_move(int8_t delta);
void sloop_ui_sample_enter(void);

/* DSYN 页（5E-3 Task 14；SYNTH 组的鼓合成编辑页，版式对齐 Sloop Go）：
 *  - kit/lane 选择是状态层保存的 UI 局部态（`state_set_dsyn_select`）：页眉 `SYNn` chip /
 *    底部 lane 垫与 console `UI DSYN KIT/LANE` 共用，TAP 之后 `STATE SNAP` 的
 *    dsyn_kit/dsyn_lane 即刻反映屏幕；DSYN 与选中轨无关，本页没有锁定态。
 *  - 四张卡片（TONE 11 / NOISE 7 / FILTER 5 / OUTPUT 2 + CRUSH / S&H）常驻；`PAGE 0..3`
 *    只把焦点挪到该卡首旋钮（页内 UI 局部态，跨组重建保留）。
 *  - ←/→ 在 27 个旋钮的扁平序里移动焦点（环绕），↑/↓ 调焦点旋钮 ±1（经状态层命令，
 *    控件由下一拍刷新）。CRUSH / S&H 是 kit 级伪控件（`CMD_DSYN_CRUSH`）；FILTER 的
 *    `ON` 与 `FILTER` 共用 `SLOOP_DSYN_FLT_MODE` 的位；name 走 `CMD_DSYN_HEAD`；
 *    Copy = `CMD_DSYN_LOAD_KIT`；Reset = `CMD_DSYN_RESET_LANE`（LOCAL；COMPANION 无工厂
 *    lane 数据，执行端拒绝）。非 DSYN 页为空操作；都不取 LVGL 锁（输入任务调用）。
 *  - `sloop_ui_dsyn_status_text` 是 console `TAP … status="…"` 的文本源（与屏幕同源）；
 *    页未建（控件已随组作用域销毁）或当前页不是 DSYN 时返回 NULL。
 *  - `sloop_ui_dsyn_field_name` 把 TAP 回显的字段码翻译成显示名（0x80/0x81 = CRUSH /
 *    S&H 伪控件），未知码返回 NULL。 */
#define SLOOP_UI_DSYN_PAGES 4u
/* SLOOP_TAP_DSYN_ACTION 的 a（动作编号是脚本与日志的接口，只增不重排）。 */
typedef enum {
    SLOOP_DSYN_ACT_STORE = 0,
    SLOOP_DSYN_ACT_USE,
    SLOOP_DSYN_ACT_COPY,
    SLOOP_DSYN_ACT_RESET,
    SLOOP_DSYN_ACT_NAME,
    SLOOP_DSYN_ACT_LANE,
    SLOOP_DSYN_ACT_FROM,
    SLOOP_DSYN_ACT_COUNT,
} sloop_dsyn_act_t;
bool sloop_ui_dsyn_page_active(void);
void sloop_ui_dsyn_focus_move(int8_t delta); /* ←/→：27 个旋钮的扁平序 ±1（环绕） */
void sloop_ui_dsyn_adjust(int8_t delta);     /* ↑/↓：焦点旋钮 ±1 原始单位 */
uint8_t sloop_ui_dsyn_page_get(void);
void sloop_ui_dsyn_page_set(uint8_t page);   /* 0..3 = 卡片（TONE/NOISE/FILTER/OUTPUT） */
/* 调试注入（`UI DSYN KNOB <flat> press|drag <dx> <dy>`）：合成点 = 旋钮中心 + dx/dy，
 * 走与物理触摸相同的相对拖动换算。返回 ESP_OK / INVALID_STATE / NOT_FOUND。 */
esp_err_t sloop_ui_dsyn_test_knob(uint8_t flat, int32_t dx, int32_t dy, bool press, int16_t *value);
/* kit 只读副本（console TAP 回显 / 诊断）：LOCAL = core 的 4 kit，COMPANION = fm1_state
 * 缓存（未读时登记 GET 并返回 false）。 */
bool sloop_ui_dsyn_kit(uint8_t kit, sloop_dsyn_kit_t *out);
/* 清掉「最近一次动作」的结果（状态行下一拍回到 DIRTY/空）。console `UI DSYN KIT/LANE`
 * 与页面 chip 同语义：换 kit/lane 是上下文切换，不继续显示旧 lane 的 EDIT OK。 */
void sloop_ui_dsyn_clear_action(void);
const char *sloop_ui_dsyn_status_text(void);
const char *sloop_ui_dsyn_field_name(uint8_t code);

/* FM6P 页（5E-4 Task 19 重做；SYNTH 组第 3 张子签，页 id 13）：
 *  - 页面内 UI 局部态：选中轨（0..2）/ 目标槽（0..34 = F1..F8 + B1..B27）/ Live
 *    芯片（true = 每次编辑下发，false = 只改编辑缓冲，Send 时单发）/ 选中算子 0..5 /
 *    焦点扁平下标 0..143（6 张算子卡各 21 + Voice 3 + LFO 7 + PEG 8）。跨组页面
 *    重建保留；`UI FM6P TRACK/SLOT/MODE/OP/FOCUS` 与页面 chip 共用。
 *  - ←/→ 在 144 个旋钮间移动焦点（环绕），↑/↓ 调焦点旋钮 ±1（经 `CMD_FM6_SET` /
 *    COMPANION 的整 patch 下发，控件由下一拍刷新）。锁定页（选中轨不是 FM6）为空操作；
 *    都不取 LVGL 锁（输入任务调用）。
 *  - `sloop_ui_fm6p_status_text` 是 console `TAP … status="…"` 的文本源（与屏幕同源）；
 *    页未建（控件已随组作用域销毁）或当前页不是 FM6P 时返回 NULL。
 *  - `sloop_ui_fm6p_field_name` 把 TAP 回显的 (op, field) 翻译成屏幕标签（如 `ALG` /
 *    `R1` / `WAVE`），未知返回 NULL。 */
#define SLOOP_UI_FM6P_OPS 6u
#define SLOOP_UI_FM6P_SLOTS 35u
#define SLOOP_UI_FM6P_KNOBS 144u
/* SLOOP_TAP_FM6P_SAVE 的 a（动作编号是脚本与日志的接口，只增不重排）。 */
typedef enum {
    SLOOP_FM6P_ACT_READ = 0,
    SLOOP_FM6P_ACT_SEND,
    SLOOP_FM6P_ACT_LOAD,
    SLOOP_FM6P_ACT_STORE,
    SLOOP_FM6P_ACT_USE,
    SLOOP_FM6P_ACT_ERASE,
    SLOOP_FM6P_ACT_SWITCH,
    SLOOP_FM6P_ACT_LIVE,
    SLOOP_FM6P_ACT_STORE_MODE,
    SLOOP_FM6P_ACT_NAME,
    SLOOP_FM6P_ACT_INIT,
    SLOOP_FM6P_ACT_RANDOM,
    SLOOP_FM6P_ACT_ALG,
    SLOOP_FM6P_ACT_COUNT,
} sloop_fm6p_act_t;
bool sloop_ui_fm6p_page_active(void);
void sloop_ui_fm6p_focus_move(int8_t delta); /* ←/→：144 个旋钮的扁平序 ±1（环绕） */
void sloop_ui_fm6p_adjust(int8_t delta);     /* ↑/↓：焦点旋钮 ±1 原始单位（锁定页忽略） */
uint8_t sloop_ui_fm6p_op_get(void);
void sloop_ui_fm6p_op_set(uint8_t op);       /* 0..5 = OP1..OP6（同时把焦点放到该卡首槽） */
uint8_t sloop_ui_fm6p_track_get(void);
void sloop_ui_fm6p_track_set(uint8_t track); /* 0..2：选中该合成轨（CMD_SELECT_TRACK） */
uint8_t sloop_ui_fm6p_slot_get(void);
void sloop_ui_fm6p_slot_set(uint8_t slot);   /* 0..34 = F1..F8 + B1..B27（页内量） */
bool sloop_ui_fm6p_mode_get(void);           /* true = Live / false = Store */
void sloop_ui_fm6p_mode_set(bool live);
uint8_t sloop_ui_fm6p_focus_get(void);
void sloop_ui_fm6p_focus_set(uint8_t flat);
const char *sloop_ui_fm6p_status_text(void);
const char *sloop_ui_fm6p_field_name(uint8_t op, uint8_t field);

/* PATTERNS 页（5E-5 Task 24；SEQ 组第三张子签，页 id 22）：MIDI pattern 库的只读列表 +
 * Load / Rename / Delete（库在 Tab5 本地 `/storage/midi/{piano,drum}`，与执行端模式无关）。
 *  - 页面只读 `sloop_patterns_list`（文档化只读例外，同 PROJECTS）；改名/删除/保存经
 *    `sloop_patterns_*`，Load 的步写与卷帘/键盘同一条 `CMD_STEP_WRITE` /
 *    `CMD_DRUM_STEP_WRITE` / `CMD_SET_PARAM{P_SLEN}` 路径。
 *  - `sloop_ui_transport_active`：LOCAL = 本地引擎 playing，COMPANION = 设备快照 playing；
 *    pattern 的 Save/Rename/Delete 在走带中拒绝（屏幕上 `STOP BEFORE …`）。
 *  - `sloop_ui_pattern_apply`：把一个 pattern（按列表名字）应用成 track 的整轨图案
 *    （`seq_clip_to_track`：LEN 撑到 clip 长度 + 整轨替换；钢琴一条 `CMD_STEP_WRITE`，
 *    鼓每步一条 `CMD_DRUM_STEP_WRITE`）。调用前该轨步数据必须可读
 *    （`sloop_ui_steps_valid()`）；kind 与轨型不符（钢琴 0..2 / 鼓 3）返回 false。
 *    `*len` / `*dropped` 回填写出的 LEN 与丢音数（可 NULL）；status 是给屏幕/console 的
 *    短令牌（`LOADED` / `invalid` / `read` / `rejected`）。
 *  - `sloop_ui_pattern_save`：把 track 的当前图案采集为 clip 并保存为 name（同名拒绝）。
 *    走带中 / 步不可读 / 写盘失败分别给 `playing` / `read` / `save`；成功 `SAVED`。 */
bool sloop_ui_transport_active(void);
/* 选中轨（0..3；COMPANION = 设备 LIVE sel）与「该轨步数据现在可读」（COMPANION = 设备选中轨且
 * 整轨装载完成）。窄读口，不取 LVGL 锁；console `PAT` 选轨后的等待用它。 */
uint8_t sloop_ui_selected_track(void);
bool sloop_ui_steps_valid(uint8_t track);
bool sloop_ui_pattern_apply(uint8_t kind, const char *name, uint8_t track, uint8_t *len,
                            uint16_t *dropped, char *status, size_t status_n);
bool sloop_ui_pattern_save(uint8_t kind, const char *name, uint8_t track, char *status,
                           size_t status_n);
const char *sloop_ui_patterns_status_text(void);

/* RECORDER 页（5E-6 Task 31；REC 组唯一页，页 id 23）：FM-1 的 UAC1 音频 → 监听/写 WAV +
 * 压限配置 + 四张分析器卡。页面只读 `app_state_t.media_rec` / `sloop_rec_state()` /
 * `sloop_rec_dyn()` / `sloop_fs_ready(FS_SD)`，写只走 `sloop_rec_*`（媒体服务，与 Samples 页
 * 同层）；不碰存储与引擎。
 *  - ←/→：焦点旋钮 0..9（环绕）；↑/↓：焦点旋钮 ±1（经 `sloop_rec_set_dyn` 写回；ZOOM/SPEED
 *    是页内纯显示量）。非 RECORDER 页为空操作；都不取 LVGL 锁（输入任务调用）。
 *  - `sloop_ui_recorder_status_text`：最近一次动作的状态行文本（与屏幕同源）；页未建或当前页
 *    不是 RECORDER 时仍返回最近一次文本（console `TAP` 在动作同拍读取）。 */
bool sloop_ui_recorder_page_active(void);
void sloop_ui_recorder_focus_move(int8_t delta);
void sloop_ui_recorder_adjust(int8_t delta);
const char *sloop_ui_recorder_status_text(void);
const char *sloop_ui_recorder_knob_name(uint8_t flat);
const char *sloop_ui_recorder_ana_name(uint8_t id);

/* SONG 页上下文（InputManager 路由，P4-C Task 11）：当前页是 SONG 时
 *  - ←/→ 在 1..count 个歌曲条目间移动选中项（环绕）；
 *  - ↑/↓ 在 A–D section 卡间移动选中 section（环绕）；
 *  - ENTER = LOAD 选中 section（与页面 LOAD chip 同一条 CMD_SECTION_LOAD）。
 * 这些函数都不取 LVGL 锁（可在输入任务调用）：选中项是 UI 局部态，页面描边/文本由
 * 30ms UI 定时器的 update() 落地；LOAD 走状态层命令。非 SONG 页/UI 未启动时为空操作。
 * sloop_ui_song_status_text 返回最近一次动作的状态文本（console `TAP` 回显与屏幕
 * **同源**）；非 SONG 页/UI 未启动返回 NULL。 */
bool sloop_ui_song_page_active(void);
void sloop_ui_song_entry_move(int8_t delta);    /* ←/→：±1 条目（在 count 内环绕） */
void sloop_ui_song_section_move(int8_t delta);  /* ↑/↓：±1 section（A–D 环绕） */
void sloop_ui_song_load(void);                  /* ENTER：LOAD 选中 section */
const char *sloop_ui_song_status_text(void);

/* LIVE 页的 punch 效果短标签（27 项；console `TAP` 回显与屏幕同源；越界回 "?"）。 */
const char *sloop_ui_live_fx_label(uint8_t fx);

/* MIXER 页上下文（InputManager 路由，5B-2）：当前页是 MIXER（页 id 沿用 APP_PAGE_TRACKS）时
 *  - ←/→ 选轨（4 轨环绕，停留本页）；
 *  - ↑/↓ 调**选中轨**的电平 ±1（轨 0–2 写 `P_LEVEL`（CMD_SET_PARAM），鼓轨写全局
 *    `G_DRLVL`（CMD_SET_GLOBAL）——鼓总线增益在上游读全局；钳位 0..127）；
 *  - ENTER = EDIT：选中轨 + 切到 SOUND 页（选中语义与 EDIT 按钮同一条动作函数）。
 * 这些函数都不取 LVGL 锁（可在输入任务调用）：电平/选中由状态层命令落地，控件由
 * 30ms UI 定时器的 update() 刷新；切页是异步请求（邮箱只保留最后一个目标页）。
 * 非 MIXER 页/UI 未启动时为空操作。 */
bool sloop_ui_mixer_page_active(void);
void sloop_ui_mixer_track_move(int8_t delta);   /* ←/→：±1 轨（环绕） */
void sloop_ui_mixer_level_adjust(int8_t delta); /* ↑/↓：选中轨电平 ±1（钳位 0..127） */
void sloop_ui_mixer_edit(void);                 /* ENTER：选中轨 + 请求切 SOUND 页 */
/* 逐轨电平读口（console `UI MIXER LEVEL <k>`）：轨 0–2 = 该轨 `P_LEVEL` 投影；鼓轨
 * （轨 3）= 全局鼓音量 `G_DRLVL`——上游 drum 总线增益读 song.g[G_DRLVL]，鼓轨的
 * `P_LEVEL` 是死参数（drums.c / EDITOR_PROTOCOL.md）。不取 LVGL 锁。 */
uint16_t sloop_ui_mixer_level(uint8_t track);

/* 执行端模式切换的唯一动作函数（5C-3，ADR-014 §7）：Device 页按钮（TAP / 触摸）、键盘 Sym+enter
 * （FX 层 + enter，任意页）与 DEVICE 页裸 ENTER、console `SYNC MODE local|companion` 都调它。
 * 实现 = state_set_mode（LOCAL ⇒ COMPANION 冻结本地会话 + 静音；COMPANION ⇒ LOCAL 原样恢复）；
 * 不取 LVGL 锁、可在任意任务调用，页面由 30ms 定时器按新模式刷新。FM-1 接入不自动切换（只提示）。
 * sloop_ui_mode_toggle 返回切换后的模式（console `TAP -> MODE` 的回显取它）。 */
void sloop_ui_set_mode(app_mode_t mode);
app_mode_t sloop_ui_mode_toggle(void);
bool sloop_ui_device_page_active(void);

/* SYSTEM 页（P4-E Task 6）：↑/↓ 移焦点、←/→ 调值、ENTER=+1/切换；输入路径不碰 LVGL。 */
bool sloop_ui_system_page_active(void);
esp_err_t sloop_ui_system_key(uint32_t code);
const char *sloop_ui_system_status_text(void);
/* 诊断注入（console `SYS SELFTEST ARM`）：清 SYSTEM 页 SELFTEST chip 的「本 boot 已跑过」标记
 * 与结果缓存（两者都在 .noinit，跨 esptool 硬复位存活），下一次 chip 走完整 worker 路径。
 * 自检进行中返回 ESP_ERR_INVALID_STATE。不碰 LVGL。 */
esp_err_t sloop_ui_system_selftest_arm(void);

/* 调试注入（console `UI KNOB <slot> press|drag <dx> <dy>`，ADR-008 §8.2/§8.5）：
 * 向**当前**参数页第 slot 槽旋钮派发合成的 PRESSED/PRESSING 事件（dx/dy 相对旋钮
 * 中心），走与物理触摸相同的处理路径（press = 设焦点 + 记录锚点且不改值；
 * drag = 相对锚点的角度差 → 值差）。用于在无手指/无触摸注入的环境里机器验证
 * 「回调接线 + 相对拖拽」——物理拖拽手感仍需人测（DI-16）。
 * 内部取 LVGL 锁。返回：ESP_OK（事件被接受；*value = 旋钮当前值）；ESP_ERR_NOT_FOUND
 * （环带外，事件未接受，值不变）；ESP_ERR_NOT_ALLOWED（引擎页不适用，旋钮显示 --，
 * console 回 `ignored (locked)`）；ESP_ERR_INVALID_ARG（非参数页/槽位无控件）；
 * ESP_ERR_INVALID_STATE（UI 未启动或目标页未建）；ESP_ERR_TIMEOUT（LVGL 锁超时，
 * 未派发）。诊断期静默（quiesce）时返回 ESP_ERR_INVALID_STATE（console 打印
 * `UI ERR quiesced` 由调用方区分）。 */
esp_err_t sloop_ui_test_knob(uint8_t slot, int32_t dx, int32_t dy, bool press, int16_t *value);

/* 调试注入（console `UI CLICK <x> <y>`，5B-2 终审 C2）：把屏幕绝对坐标的一次点击
 * （按下+松手）喂给一个**临时** pointer indev，走 LVGL 的命中测试 → CLICKED → 控件
 * 回调——即物理触摸那条链。`TAP` 直接调页面的 hit-test/动作函数，绕过 LVGL 回调，
 * 证明不了「控件真的接了回调」；本入口补这一环（仍不是手指按压：多点/惯性/长按不在
 * 覆盖内）。内部取 LVGL 锁，indev 用完即删。返回 ESP_OK / ESP_ERR_INVALID_STATE
 * （UI 未启动或诊断期静默）/ ESP_ERR_TIMEOUT（LVGL 锁超时）/ ESP_ERR_NO_MEM。 */
esp_err_t sloop_ui_test_click(int16_t x, int16_t y);

/* 调试注入（console `UI DOWN x y` / `UI MOVE x y` / `UI UP`，5D-1b 收尾）：与 CLICK 同一 pointer
 * indev 路径，但 DOWN 后不松手，允许脚本在 MOVE 与 UP 之间注入键盘等其它输入。每次调用各自取放
 * LVGL 锁；UP 复用 DRAG 的惯性动画清理。MOVE / UP 没有活动按压时返回 ESP_ERR_INVALID_STATE。 */
esp_err_t sloop_ui_test_down(int16_t x, int16_t y);
esp_err_t sloop_ui_test_move(int16_t x, int16_t y);
esp_err_t sloop_ui_test_up(void);
/* 安全取消拆分按压：reset indev 后直接销毁，不喂 RELEASED；quiesce ON 与新注入也走同一清理。
 * 控制台会话（重）建时调用。无活动按压为空操作；锁超时返回 ESP_ERR_TIMEOUT。 */
esp_err_t sloop_ui_test_inject_reset(void);

/* 调试注入（console `UI DRAG x1 y1 x2 y2 [steps]` / `UI LPRESS x y [ms]`，5D-1a Task 1）：
 * 与 `UI CLICK` 同一个临时 pointer indev、同一套坐标反算（屏幕绝对逻辑坐标，含页签条）。
 *  - drag：在 (x1,y1) 按下 → 沿直线分 steps 段移动（每段 1 个 FreeRTOS 拍 = 10ms）→ 在
 *    (x2,y2) 松手。steps 0 ⇒ ESP_ERR_INVALID_ARG（不取锁）。
 *  - lpress：按下 → 等 LVGL 时钟走满 ms → 同点再读一次按下 → 松手。LVGL 在第二次按下读里
 *    按 `long_press_time`（默认 400ms）发 `LV_EVENT_LONG_PRESSED`；ms ≥ 1。
 * 整个手势期间持 LVGL 锁（LVGL 任务在锁上等，刷新暂停；lv_tick 由 esp_timer 驱动不受影响）。
 * 松手时 LVGL 照发 CLICKED（长按/移动都不抑制 CLICKED，只抑制 SHORT_CLICKED；进入滚动
 * 除外）——页面回调若按松手点做命中测试，拖出控件的 DRAG 就不触发它。
 * 返回 ESP_OK / ESP_ERR_INVALID_STATE（UI 未启动或诊断期静默）/ ESP_ERR_TIMEOUT（LVGL 锁
 * 超时）/ ESP_ERR_NO_MEM / ESP_ERR_INVALID_ARG（见上）。 */
/* hold_ms > 0：按下后先停 hold_ms（≥400 = LVGL 长按阈）并同点再读一次（LVGL 在这一读发
 * LONG_PRESSED），再开始移动——长按起手的手势（5D-1a Task 3）。 */
/* latch（5D-1b Task 6b）：Sequencer 页卷帘上这一次拖动**松手不提交**——移动 / 时值 / 起点的预览留在屏幕上，
 * 供紧随的截屏与像素探针证明「拖动中音符画在落点」；喂完手势即解除（一次性），下一次按压起手时预览作废。
 * 只对卷帘的单音拖动有意义；其余页面 / 手势忽略。 */
esp_err_t sloop_ui_test_drag(int16_t x1, int16_t y1, int16_t x2, int16_t y2, uint8_t steps, uint32_t hold_ms, bool latch);
esp_err_t sloop_ui_test_lpress(int16_t x, int16_t y, uint32_t ms);

/* 调试注入（console `UI SCROLL x y`，5D-1b Task 4）：Sequencer 页的滚动容器滚到内容坐标 (x, y)
 * （lv_obj_scroll_to，LVGL 钳位；鼓轨只横滚 ⇒ y 恒 0，合成轨卷帘两轴）。回显只有参数，落点由
 * `TAP` 的卷帘命中回显 / 截屏证明。内部取 LVGL 锁。返回 ESP_OK / ESP_ERR_INVALID_STATE（UI 未启动或
 * 诊断期静默）/ ESP_ERR_NOT_ALLOWED（当前页不是 SEQUENCER 或未建）/ ESP_ERR_TIMEOUT（LVGL 锁超时）。 */
esp_err_t sloop_ui_test_scroll(int32_t x, int32_t y);

/* 调试读口（console `UI ROLL`，5D-1b Task 6a）：Sequencer 页卷帘的页内局部态。rh = 行高档、scroll = 滚动容器的
 * 滚量（−1 = 页面不在）、pitch = 键盘音高光标、step = 选中步（0 起）、sel_mode / sel_count = SEL 开关与选择音数、
 * new_len = ♪、quant = Q（0 = 关）、show_tie = TIE 显示线、drag = 进行中的拖动（0 无 / 1 移动 / 2 时值 / 3 起点 / 4 群移·拷贝 / 5 框选）。内部取 LVGL 锁；返回值同 sloop_ui_test_scroll。 */
typedef struct {
    uint8_t rh, pitch, step, sel_mode, sel_count, new_len, quant, show_tie, drag;
    int32_t scroll_x, scroll_y;
} sloop_ui_roll_t;
esp_err_t sloop_ui_test_roll(sloop_ui_roll_t *out);

/* 卷帘音符表的一条（start / len / 音高；与 sloop_ui 内部的 seq_note_t 同形）*/
typedef struct { uint8_t start, len, pitch; } sloop_ui_note_t;
#define SLOOP_UI_NOTE_MAX 256 /* 64 步 × 4 音 */
/* 选中**合成轨**的音符表（console `SEQ NOTES`；5D-1b Task 4）：现读 view 步读口 + 页面绘制同一份纯解码
 * （seq_notes_decode，len = 该轨 LEN）。返回表内条数，至多 cap 条拷进 out；鼓轨或步数据不可读 = −1。
 * 不取 LVGL 锁（只读），可在 console 任务调用。 */
int sloop_ui_seq_notes(sloop_ui_note_t *out, uint16_t cap);

/* 输入任务栈余量（高水位，字节；未启动返回 0）：input 任务在自己的轮询循环里采样的
 * 历史最小值（R13）。它只在**物理按键**派发过深路径后才会下降——console 的 `KEY` 注入跑在
 * console 任务上，量不到输入任务的栈；`sloop_ui_input_physical_events` 给出物理事件数，
 * 场景据此区分「量过」与「本轮没有物理按键」（后者不得当作通过）。诊断/门禁用。 */
uint32_t sloop_ui_input_stack_free(void);
uint32_t sloop_ui_input_physical_events(void);

/* 诊断期静默（`ENG SELFTEST` 全量运行期间；sloop_core_selftest 经
 * sloop_core_diag_quiesce_hook 调用，console `UI QUIESCE <on|off>` 可用于复验）：
 *  - on：先置输入丢弃标志并等 input 任务回到批次边界（≤50ms，超时记 WARN），
 *    再在 LVGL 锁内暂停 30ms UI 定时器、`lvgl_port_stop()` 停 LVGL 的刷新/indev
 *    定时器、`lv_indev_enable(NULL, false)` 禁用触摸 indev（物理触摸不再派发），
 *    并作废待执行切页。此后键盘事件只被计数、KEY/TAP 注入被拒
 *    （`SLOOP_TAP_RESULT_QUIESCED` / `KEY ERR quiesced`）。
 *  - off：`lvgl_port_resume()` + 恢复 30ms 定时器（下一拍 state_sync + 已建页刷新），
 *    唤醒 input 任务并清零/打印本轮丢弃量。
 * 返回值：true = 已达到目标状态；false = 未达到（on 取 LVGL 锁超时 → 输入静默已
 * 回滚、UI 仍在运行，selftest 据此拒绝执行；off 取锁重试后仍超时 → 保持 quiesce
 * 态，可再次调用 off）。UI 未启动时为空操作并返回 true；幂等。可从任意任务调用，
 * 不得在 ISR 中调用。 */
bool sloop_ui_quiesce(bool on);

/* 当前是否处于诊断期静默（UI 未启动恒为 false）。 */
bool sloop_ui_quiesced(void);

/* 截屏用：只暂停 30ms UI 定时器（页面 update/重绘），不动输入/indev/LVGL 定时器。
 * 与 quiesce 的区别：拖拽/按压等输入侧状态跨截屏保持。返回是否已处于目标态。 */
bool sloop_ui_render_pause(bool on);

/* 注入调试（console `UI PAUSE`）：暂停 30ms 页面定时器**并**禁用触摸 indev（LVGL 的 indev 轮询会
 * 持续给按压注入喂 PRESSING，换轨时把走了一半的拖动取消——要让 gesture_end 的轨守卫用例可复现，
 * 这段窗口必须连触摸轮询一起停掉）。键盘注入走 sloop_ui_input_key，不受影响；`UI UP` 之前须先 off。
 * 与 quiesce 的区别：输入事件不丢弃（只是不轮询 indev），LVGL 刷新定时器不停止。取锁超时 ⇒ false。 */
bool sloop_ui_input_pause(bool on);

/* 诊断期丢弃的键盘事件数（恢复后清零；KEY STATS 回读）。 */
uint32_t sloop_ui_input_quiesce_dropped(void);


