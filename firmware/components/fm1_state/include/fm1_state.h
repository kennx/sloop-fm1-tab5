/*
 * sloop-fm1-tab5 — FM-1 设备快照（5C-2 Task 2，DeviceState）
 *
 * 纯 C，不包含任何 RTOS/USB/IDF 头文件（host 可测，scripts/fm1-state-test.sh）。快照是 FM-1 当前状态的
 * 一份本地副本：参数缓存（DUMP / TRACK_DUMP / TRACK_MIX）、LIVE 状态、push 计数；写入只发生在会话/轮询
 * 上下文（固件侧由 fm1_state_task 串行化），读取一律取副本（fm1_state_copy）。
 *
 * 写入协议：每个成功写入的函数把 version 加两次——进入写入时 +1（奇数 = 写入中），写完 +1（偶数）。
 * fm1_state_copy 读前读后各取一次版本：起点是奇数、或两次不等，就是拷到了写入中/写入过的数据，
 * 重试一次，仍不稳返回 false 且不写出参。失败路径（越界、空指针、cmd 不符）不写任何字段、不动版本。
 * version 是 C11 原子量（大小与布局同 uint32_t）：普通的 ++ 会被编译器按 as-if 合并成一次 +2 落在数据之后，
 * 奇数窗口就看不见了（host -O2 实测）；原子的读改写不能合并也不能与数据写入换序。
 *
 * 参数维数与 id 镜像上游 core.h（2.8.5：P_COUNT 71、G_COUNT 50；FM-1 的 INFO 维数超出即拒绝应用——
 * 版本不一致由 5C-3 的版本门处理，这里不做旧版映射）。
 */
#ifndef FM1_STATE_H
#define FM1_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#include "editor_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FM1_STATE_P_COUNT 71u      /* = SLOOP_CORE_P_COUNT（上游 P_COUNT） */
#define FM1_STATE_G_COUNT 50u      /* = SLOOP_CORE_G_COUNT（上游 G_COUNT） */
#define FM1_STATE_NTRK EDP_NTRK
#define FM1_STATE_TRK_DRUM 3u
/* 上游 core.h 参数 id（镜像；host 测试 _Static_assert 逐项对照） */
#define FM1_STATE_P_LEVEL 0u
#define FM1_STATE_P_PAN 39u
#define FM1_STATE_P_MUTE 40u
#define FM1_STATE_G_BPM 0u
#define FM1_STATE_G_DRLVL 25u

typedef struct {
    bool valid;
    char version[25];
    uint8_t nengines, p_count, g_count, ntrk, proto;
} fm1_state_info_t;

typedef struct {
    uint8_t engine, preset;         /* 鼓轨选中时 DUMP 的 engine = NENGINES（原样保留） */
    int16_t level;                  /* 合成轨 = P_LEVEL；鼓轨 = G_DRLVL */
    bool mute;
    int16_t params[FM1_STATE_P_COUNT];
} fm1_state_track_t;

typedef struct {
    uint32_t changed, track_changed, reload, step_changed;
    bool has_last;
    edp_push_t last;
} fm1_state_push_stats_t;

/* 初载的步；failed_step 取失败的那一步（NONE = 最近一次初载成功 / 还没载过） */
typedef enum {
    FM1_STATE_STEP_NONE = 0,
    FM1_STATE_STEP_DUMP,
    FM1_STATE_STEP_TRACK_DUMP,
    FM1_STATE_STEP_TRACK_MIX,
    FM1_STATE_STEP_LIVE,
} fm1_state_load_step_t;

typedef struct {
    bool valid;                     /* 初载完成且链路未断 */
    bool stale;                     /* 链路断开或初载失败：内容不再代表 FM-1 */
    bool need_reload;               /* 收到 RELOAD push：由壳重做初载 */
    _Atomic uint32_t version;       /* 写入序号（见文件头） */
    fm1_state_info_t info;
    fm1_state_track_t tracks[FM1_STATE_NTRK];
    int16_t globals[FM1_STATE_G_COUNT];
    edp_live_t live;
    uint32_t live_polls;            /* 应用过的 LIVE 回复数 */
    fm1_state_push_stats_t push;
    fm1_state_load_step_t failed_step;
    uint32_t loads_ok, loads_failed;
} fm1_state_t;

/* 初载生命周期：begin 清 stale 与失败点（旧内容在结果出来前仍可读）；end 成功 ⇒ valid=1、stale=0，
 * 失败 ⇒ valid=0、stale=1 并记失败步。链路断开 ⇒ mark_stale（valid=0、stale=1，失败点不动）。 */
void fm1_state_begin_load(fm1_state_t *st);
void fm1_state_end_load(fm1_state_t *st, bool ok, fm1_state_load_step_t failed);
void fm1_state_mark_stale(fm1_state_t *st);
void fm1_state_set_info(fm1_state_t *st, const fm1_state_info_t *info);
void fm1_state_clear_reload(fm1_state_t *st);
/* 置 need_reload（快照仍 valid）：初载期间到过参数 push 时由壳调用——初载读到的可能早于那次修改，
 * 而 FM-1 的影子已更新、不会再推一次；下一次重载才拿到新值。不计入 push 计数 */
void fm1_state_request_reload(fm1_state_t *st);
/* 参数 push 的累计（changed + track_changed）：壳在初载前后各取一次，不等 ⇒ 初载期间有修改。
 * STEP_CHANGED 不计（步数据在独立的步数据区，见文末）；RELOAD 本身就置 need_reload */
uint32_t fm1_state_push_seq(const fm1_state_t *st);

/* DUMP 不带轨号：sel 是它所属的（选中）轨。维数超出 FM1_STATE_*_COUNT 或 sel 越界 ⇒ false */
bool fm1_state_apply_dump(fm1_state_t *st, const edp_dump_t *dump, uint8_t sel);
bool fm1_state_apply_track_dump(fm1_state_t *st, const edp_track_dump_t *td);
/* 合成轨：level 同时写进 params[P_LEVEL]；鼓轨：level 就是 globals[G_DRLVL]；mute = 回复非 0 */
bool fm1_state_apply_track_mix(fm1_state_t *st, const edp_track_mix_t *mix);
/* 只接受 op 0 的状态回复；每轨 mute 跟随 LIVE 的 mutes 位图，params[P_MUTE] 同步写成 0/1；live_polls+1 */
bool fm1_state_apply_live(fm1_state_t *st, const edp_live_t *live);
/* CHANGED scope 0 落在选中轨（live.sel）；TRACK_CHANGED 落在指定轨（id 限参数范围）——上游 ed_sync 发的是
 * trk[t].p[id]：鼓轨的 p[P_LEVEL] 是死参数（鼓电平走 G_DRLVL），所以两条推送里鼓轨的 P_LEVEL 都只进 params、
 * 不动 level / globals（鼓轨 level 只由 TRACK_MIX 与 CHANGED scope 1 的 G_DRLVL 更新）；RELOAD ⇒ need_reload（带选中轨字节时同步 live.sel）；STEP_CHANGED 只计数。每条计数并记 last；
 * cmd/范围不符 ⇒ false 不计数 */
bool fm1_state_apply_push(fm1_state_t *st, const edp_push_t *push);
/* 取副本（见文件头的版本协议）。false = 两次都没取到稳定版本，*out 不动 */
bool fm1_state_copy(const fm1_state_t *st, fm1_state_t *out);
/* 按 scope/id 读参数：scope 0 = 选中轨（live.sel 越界 ⇒ false），scope 1 = 全局；越界 ⇒ false */
bool fm1_state_param(const fm1_state_t *st, uint8_t scope, uint8_t id, int16_t *out);

/* ---- 步数据区（5D-0 Task 4）：选中轨的 64 步 + extras ---------------------------------------------------------------------------------
 * 与 fm1_state_t 分开的第二个区（固件里各自是 PSRAM 静态区）：fm1_state_t 的副本已被 LVGL 栈吃紧，不往里加。
 * 版本号自成一份（不并入 fm1_state_t.version）：两个区各自整份提交，读取方要「快照 + 步」对得上时先取
 * fm1_state_copy 再取 fm1_state_steps_copy 并核对 steps.track == 快照的 live.sel（固件侧所有读口都在同一把互斥量内）。
 * 内容只属于 track 这一条轨：选轨后整轨重读（约 115 ms），其间 valid 不变、track 仍是旧轨——读方按 track 判断。
 * extras 存会话层解析后的原样结构（micro.all / fill.raw / locks.lock, n）。 */
typedef struct {
    uint8_t track;                            /* 数据所属轨 */
    uint8_t nstep;                            /* 装载的步数 = INFO 的 nstep（≤ EDP_NSTEP_MAX）*/
    union {
        edp_step_t synth[EDP_NSTEP_MAX];      /* track != 鼓轨 */
        edp_drum_step_t drum[EDP_NSTEP_MAX];  /* track == 鼓轨 */
    };
    edp_micro_t micro;                        /* nudge 原值 −32..31 */
    edp_fill_t fill;                          /* 每步 2 bit，as stored（取条件用 edp_fill_cond）*/
    edp_lock_t locks;                         /* 整张锁表：locks.n 项 */
} fm1_state_steps_data_t;

typedef struct {
    _Atomic uint32_t version;                 /* 写入序号（协议同 fm1_state_t.version）*/
    bool valid;                               /* track 的整份装载完成；失败 ⇒ 0，直到下一次整轨装载成功 */
    fm1_state_steps_data_t d;
    uint32_t loads_ok, loads_failed;          /* 整轨装载（初载末尾 / 选轨 / 对账 / 自源重载）*/
    uint32_t last_ms;                         /* 最近一次整轨装载的请求耗时（壳填；0 = 未知）*/
    uint32_t refreshes;                       /* 单步刷新成功的步数（STEP_CHANGED ⇒ 单步重读 + extras）*/
} fm1_state_steps_t;

void fm1_state_steps_fail(fm1_state_steps_t *sp);                /* 整轨装载失败：valid = 0、loads_failed+1 */
/* 整份提交（壳的装载暂存区 → 步数据区）：track ≥ NTRK、nstep == 0 或 > EDP_NSTEP_MAX ⇒ false 且不写 */
bool fm1_state_steps_commit(fm1_state_steps_t *sp, const fm1_state_steps_data_t *data);
/* 单步刷新（下标 < nstep 且轨别相符，否则 false 不写）与 extras（各指针可为 NULL = 不改）*/
bool fm1_state_steps_set_synth(fm1_state_steps_t *sp, uint8_t idx, const edp_step_t *step);
bool fm1_state_steps_set_drum(fm1_state_steps_t *sp, uint8_t idx, const edp_drum_step_t *step);
bool fm1_state_steps_set_extras(fm1_state_steps_t *sp, const edp_micro_t *micro, const edp_fill_t *fill,
                                const edp_lock_t *lock);
/* 单步回显回灌（DI-80）：MICRO_SET / FILL_SET 的钳位回显；下标越界 ⇒ false 不写 */
bool fm1_state_steps_set_micro(fm1_state_steps_t *sp, uint8_t idx, int8_t nudge);
bool fm1_state_steps_set_fill(fm1_state_steps_t *sp, uint8_t idx, uint8_t cond);
bool fm1_state_steps_copy(const fm1_state_steps_t *sp, fm1_state_steps_t *out);
/* valid、track == sel ⇒ 这份步数据就是 sel 的 */
bool fm1_state_steps_current(const fm1_state_steps_t *sp, uint8_t sel);
/* 读口：区域无效 / 下标越界 / 轨别不符 ⇒ false 且 *out 不动 */
bool fm1_state_steps_get_synth(const fm1_state_steps_t *sp, uint8_t idx, edp_step_t *out);
bool fm1_state_steps_get_drum(const fm1_state_steps_t *sp, uint8_t idx, edp_drum_step_t *out);
bool fm1_state_steps_micro(const fm1_state_steps_t *sp, uint8_t idx, int8_t *nudge);
bool fm1_state_steps_fill(const fm1_state_steps_t *sp, uint8_t idx, uint8_t *cond);   /* 原值 0..3 */

/* 步数据刷新的触发簿记（壳在快照互斥内调用；只做内存判定，请求由壳发）。时间一律毫秒（TickType 换算后传入）*/
#define FM1_STATE_STEP_QUIET_MS 1200u    /* 步 push 静默这么久 ⇒ 整轨对账（Sloop Go 同）*/
#define FM1_STATE_SELF_RELOAD_MS 5000u   /* 自源标记的有效窗：超窗才到的 RELOAD 按外源处理（整载，偏安全）*/
#define FM1_STATE_SELF_EXTRA_MS 300u     /* 同一组 op 8 的后续 RELOAD 的信用窗：请求毫秒级完成，残留信用不得活到 5 s 吞掉外部重载 */
typedef struct {
    uint64_t pending;                         /* 待单步重读的步（bit i = STEP_CHANGED(i)）*/
    bool full;                                /* 待整轨重读：RELOAD / 选轨变化 / 他轨或越界的 STEP_CHANGED */
    bool quiet;                               /* 自上次整轨读之后到过步 push */
    uint32_t last_ms;                         /* 最近一条步 push 的时刻 */
    uint32_t full_seq;                        /* full 置位的序号：装载开始时记下，完成时只有没变才清（见 trig_done）*/
} fm1_state_step_trig_t;
/* STEP_CHANGED(idx[, track], now_ms)：idx < nstep 且（不带轨号或）是已装载的轨 ⇒ 进 pending；否则 full。并重启静默计时 */
void fm1_state_steps_trig_step(fm1_state_step_trig_t *t, const fm1_state_steps_t *sp, const edp_push_t *push,
                               uint32_t now_ms);
/* RELOAD push ⇒ full（参数重载与否由 fm1_state_apply_push 的 need_reload 决定；自源见下）*/
void fm1_state_steps_trig_reload(fm1_state_step_trig_t *t);
/* 自源标记（fm1_state_task_mark_self_reload 置位）：下一条 RELOAD 到来时调用——有效窗内 ⇒ true；超窗 ⇒ false。
 * 两种都清 *armed（标记只对一条 RELOAD 有效） */
bool fm1_state_self_reload_take(bool *armed, uint32_t armed_ms, uint32_t now_ms);
/* 带信用计数的自源 RELOAD 判定（5D-1b Task 5：一组 op 8 每条请求推一条 RELOAD，执行端每条标一次）。*armed = 主标记
 * （单发、SELF_RELOAD_MS 窗），*extra = 同组后续条数。回 true = 这条是自源：
 *  - 主窗口已过 ⇒ 标记与信用一并作废、回 false（外源）；
 *  - 信用 > 0 且距标记时刻 < SELF_EXTRA_MS ⇒ 信用 −1、回 true（标记留着给本组最后一条）；
 *  - 否则取走主标记（*armed = false、信用清零）、回 true。
 *  信用只在短窗内有效：合并的 push（上游 ed_sync 一个 tick 只推一条）或超时丢弃的 op 8 留下的计数，过了短窗就
 *  只剩主标记那一次，之后的外部重载照常按外源处理。NULL ⇒ false。 */
bool fm1_state_self_reload_take_ext(bool *armed, uint32_t armed_ms, uint8_t *extra, uint32_t now_ms);
bool fm1_state_steps_trig_quiet(const fm1_state_step_trig_t *t, uint32_t now_ms);
/* 一次重读完成：full = 整轨读——清 started（开始读时的 pending 快照）里的位，装载期间没有新 push 才清对账标记
 * （新到的位留着：那次读可能早于设备的修改）。full 标记只在 full_seq 没变时清：装载期间又来一条 RELOAD / 他轨 push
 * （那次读可能早于它）⇒ 留着，下一轮再整轨读——否则最后一条 RELOAD 被这次装载的完成吞掉，步数据区会卡在中途快照
 * （DI-96）。否则只清已重读的位（done_steps）。单步刷新期间同一步再推一次分辨不出来，由静默对账兜底 */
void fm1_state_steps_trig_done(fm1_state_step_trig_t *t, bool full, uint32_t full_seq, uint64_t started,
                               uint64_t done_steps);

#ifdef __cplusplus
}
#endif

#endif /* FM1_STATE_H */
