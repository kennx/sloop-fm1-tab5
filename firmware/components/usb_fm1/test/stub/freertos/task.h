/* host 单测用的 task.h 替身：任务只登记不运行（会话任务的协商 / PING 循环不在 host 上跑）。 */
#ifndef TASK_H
#define TASK_H

#include "freertos/FreeRTOS.h"

typedef void (*TaskFunction_t)(void *);
typedef enum { eNoAction = 0, eSetBits } eNotifyAction;

BaseType_t xTaskNotifyWait(uint32_t clear_on_entry, uint32_t clear_on_exit, uint32_t *notified, TickType_t ticks);
BaseType_t xTaskNotify(TaskHandle_t task, uint32_t value, eNotifyAction action);

#endif
