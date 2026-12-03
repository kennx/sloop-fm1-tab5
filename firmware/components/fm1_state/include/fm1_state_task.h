/*
 * sloop-fm1-tab5 — fm1_state 工作壳接口（5C-2 Task 3）
 *
 * 把快照纯函数（fm1_state.h）接到 fm1_session 传输的一个 FreeRTOS 任务：链路就绪后初载、RELOAD 重载、
 * LIVE 轮询、push 应用；读取一律取副本。本壳对 FM-1 的**链路**只读：只发 DUMP / TRACK_DUMP / TRACK_MIX 读 /
 * LIVE op 0，不发任何会改变 FM-1 状态的帧。快照本身有两个写入者：初载 / push（真值），以及
 * fm1_state_task_mutate() 的乐观更新（只写内存、不发请求，随后被真值覆盖）。链路事件经
 * fm1_state_task_on_link() 送进来（main.c 把 usb_fm1 的 on_link 同时接到 fm1_session_on_link 与这里）。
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
/* 取快照副本：全程持有 s_mux（portMAX_DELAY）——从确认工作壳已启动到拷贝结束。写方持锁期间只做内存写入、
 * 不发请求，等待极短；SYNC LOAD 的请求期间不持锁。false = 未启动，或版本在拷贝期间一直变（*out 不动）。 */
bool fm1_state_task_copy(fm1_state_t *out);
/* 在快照互斥内应用一次乐观更新（fn 只做内存写、不发请求、不回调状态层）。用于执行端入队后的
 * 即时 UI 反馈；fn 抛出的内容被后续 push/重载真值覆盖。false = 未启动。 */
typedef void (*fm1_state_mutate_fn)(fm1_state_t *snap, void *user);
bool fm1_state_task_mutate(fm1_state_mutate_fn fn, void *user);
/* 请求一次重载并唤醒工作壳；未启动无效果。 */
void fm1_state_task_request_reload(void);
/* 在调用方上下文同步做一次初载（SYNC LOAD）：与工作壳的初载互斥（同一时刻只有一份在跑）。
 * 返回本次初载的结果；*step 是失败步（成功 = FM1_STATE_STEP_NONE）。未启动回 ESP_ERR_INVALID_STATE；已启动但
 * INFO 缓存无效（链路未协商完或已断开）回 ESP_ERR_NOT_ALLOWED、*step = NONE——两种情况下都不发帧。
 * 成功时顺带解除工作壳的连败告警闸与重试退避。 */
esp_err_t fm1_state_task_load(fm1_state_load_step_t *step);
/* 清 need_reload 标记（SYNC RELOAD 诊断）。未启动无效果。 */
void fm1_state_task_clear_reload(void);
/* 链路事件（usb_fm1 的 on_link，跑在 fm1_cli 任务上下文；未启动无效果）。断开 ⇒ 快照立刻 stale；建立 ⇒
 * 解除初载的连败告警闸与重试退避。两者都唤醒工作壳，使短于轮询周期的拔插也能触发重载。只改标记、
 * 不发请求、不阻塞、不打日志。 */
void fm1_state_task_on_link(bool present);

#ifdef __cplusplus
}
#endif

#endif /* FM1_STATE_TASK_H */
