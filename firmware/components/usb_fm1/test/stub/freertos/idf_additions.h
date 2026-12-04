/* host 单测用的 idf_additions.h 替身：xTaskCreateWithCaps 只登记入口，不建任务。 */
#ifndef IDF_ADDITIONS_H
#define IDF_ADDITIONS_H

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

BaseType_t xTaskCreateWithCaps(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                               TaskHandle_t *out, UBaseType_t caps);

#endif
