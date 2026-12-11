/**
 * @file tests/freertos/FreeRTOS.h
 * @brief Mock FreeRTOS header for host-side testing
 *
 * This header provides mock implementations of FreeRTOS primitives
 * needed for compilation on the host (non-ESP32) for testing.
 */

#ifndef TESTS_FREERTOS_FREERTOS_H_
#define TESTS_FREERTOS_FREERTOS_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>

/** Mock return value type */
typedef int BaseType_t;

/** Mock FreeRTOS version macros */
#define portMAX_DELAY 0xffffffffUL

/** Mock task handle */
typedef void* TaskHandle_t;

/** Mock tick type */
typedef uint32_t TickType_t;

typedef struct {
  TickType_t dummy;
} TimeOut_t;


/** Mock notification value type */
typedef uint32_t UBaseType_t;

/** Mock spinlock type (simple uint32_t for host) */
typedef uint32_t spinlock_t;

/** Mock task notification action */
typedef enum {
  eNoAction = 0,
  eSetBits,
  eIncrement,
  eSetValueWithOverwrite,
  eSetValueWithoutOverwrite
} eNotifyAction;

/** Mock return value constants (defined before use) */
#define pdTRUE   ((BaseType_t) 1)
#define pdFALSE  ((BaseType_t) 0)

/** Mock critical section enter/exit (no-op for host tests) */
#define portENTER_CRITICAL(lock)
#define portEXIT_CRITICAL(lock)
#define portENTER_CRITICAL_ISR(lock)
#define portEXIT_CRITICAL_ISR(lock)

/** Mock task critical section aliases (no-op for host tests) */
#define taskENTER_CRITICAL(lock) portENTER_CRITICAL(lock)
#define taskEXIT_CRITICAL(lock)  portEXIT_CRITICAL(lock)

/** Mock tick rate configuration (1000 Hz for host tests) */
#define configTICK_RATE_HZ 1000

/** Convert milliseconds to ticks (simple 1ms = 1 tick on host) */
#define pdMS_TO_TICKS(ms) ((TickType_t) ms)

/** Mock task notification (no-op for host tests) */
static inline BaseType_t xTaskNotifyFromISR(TaskHandle_t xTaskToNotify,
                                            uint32_t ulValue,
                                            eNotifyAction eAction,
                                            BaseType_t *pxHigherPriorityTaskWoken) {
  (void)xTaskToNotify;
  (void)ulValue;
  (void)eAction;
  if (pxHigherPriorityTaskWoken) *pxHigherPriorityTaskWoken = 0;
  return pdFALSE;
}

static inline BaseType_t xTaskNotify(TaskHandle_t xTaskToNotify,
                                     uint32_t ulValue,
                                     eNotifyAction eAction) {
  (void)xTaskToNotify;
  (void)ulValue;
  (void)eAction;
  return pdFALSE;
}

/** Mock yield from ISR (no-op for host tests) */
#define portYIELD_FROM_ISR()

/** Mock return value constants */
#define pdTRUE   ((BaseType_t) 1)
#define pdFALSE  ((BaseType_t) 0)

/** Mock task handle from ISR (NULL for host tests) */
#define xTaskGetCurrentTaskHandle() NULL


static inline void vTaskSetTimeOutState(TimeOut_t *state) {
  state->dummy = 0;
}

static inline BaseType_t xTaskCheckForTimeOut(
    TimeOut_t *state, TickType_t *ticks) {
  (void)state;
  (void)ticks;
  return pdFALSE;
}

static inline BaseType_t xTaskNotifyStateClear(TaskHandle_t task) {
  (void)task;
  return pdFALSE;
}

static inline BaseType_t xTaskNotifyWait(
    uint32_t clear_on_entry, uint32_t clear_on_exit,
    uint32_t *value, TickType_t ticks) {
  (void)clear_on_entry;
  (void)clear_on_exit;
  (void)value;
  (void)ticks;
  return pdFALSE;
}

#ifndef __unreachable
#define __unreachable() __builtin_unreachable()
#endif


#ifdef __cplusplus
}
#endif

#endif  // TESTS_FREERTOS_FREERTOS_H_
