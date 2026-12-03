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

#ifdef __cplusplus
}
#endif

#endif /* FM1_SYNC_H */
