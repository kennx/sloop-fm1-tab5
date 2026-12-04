/* host 单测用的 esp_heap_caps.h 替身。 */
#ifndef ESP_HEAP_CAPS_H
#define ESP_HEAP_CAPS_H

#include <stdint.h>

#define MALLOC_CAP_INTERNAL (1u << 10)
#define MALLOC_CAP_SPIRAM (1u << 11)

uint32_t heap_caps_get_free_size(uint32_t caps);

#endif
