#pragma once
/* Reuse the host declarations, replacing only the simulated task clock. */
#define xTaskGetCurrentTaskHandle host_unused_current_task
#define vTaskSetTimeOutState host_unused_set_timeout
#define xTaskCheckForTimeOut host_unused_check_timeout
#define xTaskNotifyFromISR host_unused_notify_from_isr
#include "../../freertos/FreeRTOS.h"
#undef xTaskNotifyFromISR
#undef xTaskGetCurrentTaskHandle
#undef vTaskSetTimeOutState
#undef xTaskCheckForTimeOut
TaskHandle_t xTaskGetCurrentTaskHandle(void);
void vTaskSetTimeOutState(TimeOut_t *state);
BaseType_t xTaskCheckForTimeOut(TimeOut_t *state, TickType_t *ticks);
BaseType_t xTaskNotifyFromISR(TaskHandle_t, uint32_t, eNotifyAction, BaseType_t *);
#define taskENTER_CRITICAL_ISR(lock) portENTER_CRITICAL_ISR(lock)
#define taskEXIT_CRITICAL_ISR(lock) portEXIT_CRITICAL_ISR(lock)
