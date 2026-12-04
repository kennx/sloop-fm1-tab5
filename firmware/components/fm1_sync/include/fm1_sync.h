/*
 * sloop-fm1-tab5 — EditCmd → FM-1 请求翻译与设备快照乐观更新（5C-3，ADR-014 附录 A）。
 * 纯 C、无 RTOS/USB/IDF 依赖；生产者由 main.c 接到 fm1_ctrl_task_enqueue。
 */
#ifndef FM1_SYNC_H
#define FM1_SYNC_H

#include <stddef.h>
#include <stdint.h>

#include "fm1_ctrl.h"
#include "fm1_state.h"
#include "sloop_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 翻译一条编辑命令。返回请求数（0..2，批量参数最多 APP_STATE_PARAM_BATCH_MAX）；
 * 返回 0 = 没有映射或输入非法，out 不写。容量不足以容纳整条命令时整条拒绝，不部分翻译。
 * CMD_SETTINGS_SET 等本地设置由 state_apply 在调用执行端之前分流，不会到这里请求远端写。 */
size_t fm1_sync_xlate(const edit_cmd_t *cmd, const fm1_state_t *snap, sync_req_t out[], size_t cap);
/* 入队成功后同步更新设备快照；设备 push / 重载的真值随后覆盖。引擎/预置只更新选择字段并置
 * need_reload，不伪造整份新参数集。调用方负责用 fm1_state_task 的互斥发布这次更新。 */
void fm1_sync_optimistic(fm1_state_t *snap, const edit_cmd_t *cmd);

/* 回执回灌（DI-80，5D-0 Task 4）：把一条**成功**回执里的设备值写进快照——SET / TRACK_PARAM 的钳位回显（电平 /
 * 静音视图跟随）、TRACK_MIX 的 level / mute、TRACK 的选中轨、PRESET 实际应用的下标（落在当时的 live.sel 轨上：换非选中轨
 * 的预置 = 先 TRACK 后 PRESET，回执按队列顺序到达）、LIVE / LIVE_OP 回复里的整份状态。GET / BK / 步类没有可写的 ⇒ 不动。
 * 调用方在 fm1_ctrl 的回执回调里、于 fm1_state_task_mutate 内逐条调用：回调按**队列顺序**到来（内核只在队头弹出时回调，
 * 被合并掉的 SET 从没进过队列、没有回执），所以最后一次回执对应最后一次入队的编辑，快照收敛到设备的最新值；中间的
 * 回执可能短暂盖掉更晚编辑的乐观值，但那正是设备此刻的真实值。失败回执不调用（乐观值留着，等 push / 重载）。 */
void fm1_sync_result(fm1_state_t *snap, const sync_req_t *req, const fm1_result_t *res);

typedef enum {
    FM1_SYNC_RES_NONE = 0,     /* 没有可写的（无关 kind、失败回执、步数据区不是这条轨 / 没装载、下标越界）*/
    FM1_SYNC_RES_WRITTEN,      /* 已写进步数据区 */
    FM1_SYNC_RES_EXTRAS,       /* 自源 LOCK_SET 成功：锁表变了但回复里没有整张表 ⇒ 调用方请求重读 extras */
} fm1_sync_res_t;
/* 步类回执回灌到步数据区：STEP / DRUM_STEP 的读回步（写请求 = 写后读回；轨别 / 轨号须与步数据区相符）、MICRO / FILL 单步写的
 * 钳位回显与整轨读、LOCK_GET 的整张表。 */
fm1_sync_res_t fm1_sync_result_steps(fm1_state_steps_t *steps, const sync_req_t *req, const fm1_result_t *res);

#ifdef __cplusplus
}
#endif

#endif /* FM1_SYNC_H */
