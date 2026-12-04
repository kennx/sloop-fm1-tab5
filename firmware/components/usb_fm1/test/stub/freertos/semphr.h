/* host 单测用的 semphr.h 替身：互斥量恒可得；二值信号量空时 xSemaphoreTake 先给用例一次「此刻回复到手」的
 * 机会（late 机制），仍空则回 pdFALSE（= 等回复超时）。 */
#ifndef SEMPHR_H
#define SEMPHR_H

#include "freertos/FreeRTOS.h"

typedef struct { int mutex; int count; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *mem);
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *mem);
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem);

#endif
