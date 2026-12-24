/* Force-included: tiny compatibility shims for IDF macros missing from the
 * repository's own host mocks. */
#pragma once
#ifdef DMX_TEST_TX_SPACING
#include "freertos/FreeRTOS.h"
BaseType_t hm_spacing_wait(uint32_t *value);
#define xTaskNotifyWait(entry, exit_mask, value, ticks) hm_spacing_wait(value)
#endif
#ifndef ESP_LOGD
#define ESP_LOGD(tag, ...) ((void)(tag))
#endif
/* Responder logging is an unused hardware edge in the host harness. */
#ifndef ESP_LOGW
#define ESP_LOGW(tag, ...) ((void)(tag))
#endif
#ifndef taskYIELD
#define taskYIELD() ((void)0)
#endif
