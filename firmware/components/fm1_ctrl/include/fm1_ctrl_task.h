/*
 * sloop-fm1-tab5 — fm1_ctrl 工作壳接口（5C-1 Task 2，ADR-014）
 *
 * 把纯内核（fm1_ctrl.h）接到 fm1_session 传输的一个 FreeRTOS 任务。入队来自任意任务（控制台、
 * 后续的状态层）；发送、ack/nack、断链清空只在任务壳里发生。所有函数线程安全、不阻塞在发送上。
 */
#ifndef FM1_CTRL_TASK_H
#define FM1_CTRL_TASK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "fm1_ctrl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 建工作壳任务（栈 4096，PSRAM，优先级 3）并绑定队列存储（16,384 条，PSRAM 静态数组）与载荷块池
 * （FM1_CTRL_PAYLOAD_BLOCKS × FM1_CTRL_PAYLOAD_BLOCK_SIZE，PSRAM；5D-0）。已启动回 ESP_ERR_INVALID_STATE；
 * 任务建不起来回 ESP_ERR_NO_MEM。 */
esp_err_t fm1_ctrl_task_start(void);
/* 入队并唤醒工作壳。返回 false = 未启动、无链路或被整组拒收（见下；内核不计 dropped）。 */
bool fm1_ctrl_task_enqueue(const sync_req_t *req);
/* 整组入队（一条编辑命令翻成 1..n 条请求，如非选中轨的换引擎 = TRACK + SET；SEND 的 64 步写）：先在锁内
 * 预检链路，再由内核预检容量（queue_len + n ≤ 容量，按不合并的最坏情况）、每条的字段与载荷池余量，全部通过
 * 才为带载荷的请求各领一块、拷入数据（调用方的缓冲此后可以释放）、逐条入队并唤醒一次；之后不会出现「前半组
 * 已排队、后半组被拒」的部分组，也不会有占了块却没入队的请求。n == 0 / NULL ⇒ false。 */
bool fm1_ctrl_task_enqueue_group(const sync_req_t *reqs, size_t n);
/* 统计快照 + 当前队列长度（含在飞的那条）。未启动回 ESP_ERR_INVALID_STATE，*out 不动。 */
esp_err_t fm1_ctrl_task_stats(fm1_ctrl_stats_t *out, size_t *queue_len);
/* 诊断清空（丢掉全部条目，含在飞项，计 dropped）；返回丢掉的条数。未启动回 0。 */
size_t fm1_ctrl_task_flush(void);
/* 诊断闸：on = 工作壳不再取新项（在飞的那条照常完成，链路轮询照常）；off = 恢复并唤醒。 */
void fm1_ctrl_task_set_hold(bool on);

#ifdef __cplusplus
}
#endif

#endif /* FM1_CTRL_TASK_H */
