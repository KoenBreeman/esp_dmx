/**
 * @file tests/freertos/semphr.h
 * @brief Mock freertos/semphr.h header for host-side testing
 *
 * This header provides mock implementations of FreeRTOS semaphore primitives
 * needed for compilation on the host (non-ESP32) for testing.
 */

#ifndef TESTS_FREERTOS_SEMPHR_H_
#define TESTS_FREERTOS_SEMPHR_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include "FreeRTOS.h"

/** Mock semaphore handle (same as queue handle) */
typedef void* SemaphoreHandle_t;

/** Mock binary semaphore creation function */
static inline SemaphoreHandle_t xSemaphoreCreateBinary(void) {
  return NULL;
}

/** Mock counting semaphore creation function */
static inline SemaphoreHandle_t xSemaphoreCreateCounting(unsigned int uxMaxCount, unsigned int uxInitialCount) {
  (void)uxMaxCount;
  (void)uxInitialCount;
  return NULL;
}

/** Mock semaphore take function */
static inline int xSemaphoreTake(SemaphoreHandle_t xSemaphore, int xBlockTime) {
  (void)xSemaphore;
  (void)xBlockTime;
  return 0;  /* pdFALSE */
}

/** Mock semaphore give function */
static inline int xSemaphoreGive(SemaphoreHandle_t xSemaphore) {
  (void)xSemaphore;
  return 0;  /* pdFALSE */
}

/** Mock semaphore delete function */
static inline void vSemaphoreDelete(SemaphoreHandle_t xSemaphore) {
  (void)xSemaphore;
}

#ifndef TEST_FREERTOS_SEMPHR_EXTERNAL_RECURSIVE_MOCKS
/* Host-only uncontended mutex model. NULL remains a failure. */
static inline int xSemaphoreTakeRecursive(
    SemaphoreHandle_t semaphore, TickType_t ticks) {
  (void)ticks;
  return semaphore != NULL;
}

static inline int xSemaphoreGiveRecursive(SemaphoreHandle_t semaphore) {
  return semaphore != NULL;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* TESTS_FREERTOS_SEMPHR_H_ */
