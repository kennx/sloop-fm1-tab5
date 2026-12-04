/* host 单测用的 FreeRTOS.h 替身（fm1_session.c 原样编译）：单任务、无抢占——临界区是空操作，
 * 互斥量恒可得，二值信号量空时立刻「超时」。实现全部在 test/fm1_session_test.c。 */
#ifndef FREERTOS_H
#define FREERTOS_H

#include <stdbool.h>
#include <stdint.h>

typedef uint32_t TickType_t;
typedef unsigned long UBaseType_t;
typedef long BaseType_t;
typedef int portMUX_TYPE;
typedef void *TaskHandle_t;

#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(mux) ((void)(mux))
#define portEXIT_CRITICAL(mux) ((void)(mux))
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)
#define pdPASS 1
#define pdTRUE 1
#define pdFALSE 0

TickType_t xTaskGetTickCount(void);

#endif
