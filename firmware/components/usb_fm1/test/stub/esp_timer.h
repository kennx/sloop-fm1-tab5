/* host 单测用的 esp_timer.h 替身：假时钟由用例推进（每次发送 +1500us）。 */
#ifndef ESP_TIMER_H
#define ESP_TIMER_H

#include <stdint.h>

int64_t esp_timer_get_time(void);

#endif
