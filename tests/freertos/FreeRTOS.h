
/**
 * @file tests/freertos/FreeRTOS.h
 * @brief Mock FreeRTOS header for host-side testing.
 */
#ifndef TESTS_FREERTOS_FREERTOS_H_
#define TESTS_FREERTOS_FREERTOS_H_

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int BaseType_t;
typedef uint32_t UBaseType_t;
typedef void *TaskHandle_t;
typedef uint32_t TickType_t;

typedef struct {
  TickType_t dummy;
} TimeOut_t;

typedef uint32_t spinlock_t;
typedef uint32_t portMUX_TYPE;

#define portMUX_INITIALIZER_UNLOCKED ((portMUX_TYPE)0)
#define portMAX_DELAY 0xffffffffUL

#define pdTRUE  ((BaseType_t)1)
#define pdFALSE ((BaseType_t)0)

#define configTICK_RATE_HZ 1000
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

#define portENTER_CRITICAL(lock)       ((void)(lock))
#define portEXIT_CRITICAL(lock)        ((void)(lock))
#define portENTER_CRITICAL_ISR(lock)   ((void)(lock))
#define portEXIT_CRITICAL_ISR(lock)    ((void)(lock))
#define taskENTER_CRITICAL(lock)       portENTER_CRITICAL(lock)
#define taskEXIT_CRITICAL(lock)        portEXIT_CRITICAL(lock)
#define portYIELD_FROM_ISR() ((void)0)

typedef enum {
  eNoAction = 0,
  eSetBits,
  eIncrement,
  eSetValueWithOverwrite,
  eSetValueWithoutOverwrite
} eNotifyAction;

static inline BaseType_t xTaskNotifyFromISR(
    TaskHandle_t task, uint32_t value, eNotifyAction action,
    BaseType_t *higher_priority_task_woken) {
  (void)task;
  (void)value;
  (void)action;
  if (higher_priority_task_woken != NULL) {
    *higher_priority_task_woken = pdFALSE;
  }
  return pdFALSE;
}

static inline BaseType_t xTaskNotify(
    TaskHandle_t task, uint32_t value, eNotifyAction action) {
  (void)task;
  (void)value;
  (void)action;
  return pdFALSE;
}

static inline TaskHandle_t xTaskGetCurrentTaskHandle(void) {
  return NULL;
}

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

#endif
