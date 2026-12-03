/*
 * sloop-fm1-tab5 — fm1_state 工作壳接口（5C-2 Task 3）
 *
 * 把快照纯函数（fm1_state.h）接到 fm1_session 传输的一个 FreeRTOS 任务：链路就绪后初载、RELOAD 重载、
 * LIVE 轮询、push 应用；读取一律取副本。本壳对 FM-1 **只读**：只发 DUMP / TRACK_DUMP / TRACK_MIX 读 /
 * LIVE op 0，不发任何会改变 FM-1 状态的帧。
 */
#ifndef FM1_STATE_TASK_H
#define FM1_STATE_TASK_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "fm1_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 建工作壳任务（栈 6144，PSRAM，优先级 3）并登记 push 订阅者。已启动回 ESP_ERR_INVALID_STATE；
 * 任务建不起来回 ESP_ERR_NO_MEM。快照存 PSRAM 静态区。 */
esp_err_t fm1_state_task_start(void);
/* 取快照副本：先以 portMAX_DELAY 取 s_mux 只为确认工作壳已启动（写方持锁期间只做内存写入、不发请求，等待极短），
 * 拷贝本身按 fm1_state.h 的版本协议无锁进行。false = 未启动，或版本在拷贝期间一直变（*out 不动）。 */
bool fm1_state_task_copy(fm1_state_t *out);
/* 在调用方上下文同步做一次初载（SYNC LOAD）：与工作壳的初载互斥（同一时刻只有一份在跑）。
 * 返回本次初载的结果；*step 是失败步（成功 = FM1_STATE_STEP_NONE）。未启动回 ESP_ERR_INVALID_STATE。 */
esp_err_t fm1_state_task_load(fm1_state_load_step_t *step);
/* 清 need_reload 标记（SYNC RELOAD 诊断）。未启动无效果。 */
void fm1_state_task_clear_reload(void);

#ifdef __cplusplus
}
#endif

#endif /* FM1_STATE_TASK_H */
