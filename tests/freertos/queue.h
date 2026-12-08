/**
 * @file tests/freertos/queue.h
 * @brief Mock freertos/queue.h header for host-side testing
 *
 * This header provides mock implementations of FreeRTOS queue primitives
 * needed for compilation on the host (non-ESP32) for testing.
 */

#ifndef TESTS_FREERTOS_QUEUE_H_
#define TESTS_FREERTOS_QUEUE_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

/** Mock queue handle */
typedef void* QueueHandle_t;

/** Mock queue creation function (returns NULL on host) */
static inline QueueHandle_t xQueueCreate(size_t uxQueueLength, size_t uxItemSize) {
  (void)uxQueueLength;
  (void)uxItemSize;
  return NULL;
}

/** Mock queue send function (always fails on host) */
static inline int xQueueSend(QueueHandle_t xQueue, const void* pvItemToQueue, int xTicksToWait) {
  (void)xQueue;
  (void)pvItemToQueue;
  (void)xTicksToWait;
  return 0;  /* pdFALSE */
}

/** Mock queue receive function (always fails on host) */
static inline int xQueueReceive(QueueHandle_t xQueue, void* pvBuffer, int xTicksToWait) {
  (void)xQueue;
  (void)pvBuffer;
  (void)xTicksToWait;
  return 0;  /* pdFALSE */
}

/** Mock queue delete function (no-op on host) */
static inline void vQueueDelete(QueueHandle_t xQueue) {
  (void)xQueue;
}

#ifdef __cplusplus
}
#endif

#endif  // TESTS_FREERTOS_QUEUE_H_
