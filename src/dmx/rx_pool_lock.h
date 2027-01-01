#pragma once

#if defined(ESP_PLATFORM) || defined(ARDUINO_ARCH_ESP32)

#include "freertos/FreeRTOS.h"

typedef portMUX_TYPE dmx_rx_pool_lock_t;

#define DMX_RX_POOL_LOCK_INITIALIZER portMUX_INITIALIZER_UNLOCKED

static inline void dmx_rx_pool_lock(dmx_rx_pool_lock_t *lock) {
  portENTER_CRITICAL(lock);
}

static inline void dmx_rx_pool_unlock(dmx_rx_pool_lock_t *lock) {
  portEXIT_CRITICAL(lock);
}

#elif defined(DMX_RX_POOL_HOST_TEST)

#include <stdatomic.h>

typedef atomic_flag dmx_rx_pool_lock_t;

#define DMX_RX_POOL_LOCK_INITIALIZER ATOMIC_FLAG_INIT

static inline void dmx_rx_pool_lock(dmx_rx_pool_lock_t *lock) {
  while (atomic_flag_test_and_set_explicit(lock, memory_order_acquire)) {
  }
}

static inline void dmx_rx_pool_unlock(dmx_rx_pool_lock_t *lock) {
  atomic_flag_clear_explicit(lock, memory_order_release);
}

#else

#error "RX pool requires ESP-IDF/Arduino-ESP32 or the explicit host-test lock"

#endif
