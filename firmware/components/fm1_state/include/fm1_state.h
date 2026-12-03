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
 *
 * 参数维数与 id 镜像上游 core.h（2.8.5：P_COUNT 71、G_COUNT 50；FM-1 的 INFO 维数超出即拒绝应用——
 * 版本不一致由 5C-3 的版本门处理，这里不做旧版映射）。
 */
#ifndef FM1_STATE_H
#define FM1_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
    uint32_t version;               /* 写入序号（见文件头） */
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
 * STEP_CHANGED 不计（快照没有步数据）；RELOAD 本身就置 need_reload */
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

#ifdef __cplusplus
}
#endif

#endif /* FM1_STATE_H */
