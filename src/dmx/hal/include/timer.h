/**
 * @file dmx/hal/include/timer.h
 * @author Mitch Weisbrod (mitch@theweisbrods.com)
 * @brief This file is the timer Hardware Abstraction Layer (HAL) of esp_dmx. It
 * contains low-level functions to perform tasks relating to the timer hardware.
 * The timer hardware is used for generating the timing for the DMX break and
 * mark-after-break. It is also used for RDM timing to ensure that proper packet
 * spacing is maintained on the RDM bus. This file is not considered part of the
 * API and should not be included by the user.
 */
#pragma once

#include "dmx/include/types.h"

#if ESP_IDF_VERSION_MAJOR >= 5
#include "driver/gptimer.h"
#include "esp_timer.h"
#else
#include "driver/timer.h"
#endif

#ifndef CONFIG_RDM_DISCOVERY_TRANSACTION_SPACING
/* The amount of time in microseconds that an RDM discovery transaction should
 * be.*/
#define CONFIG_RDM_DISCOVERY_TRANSACTION_SPACING (5800)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief RDM packet spacing constants. These values are the length of time in
 * microseconds between RDM packets that must elapse in certain situations.
 * These constants are defined in page 9 through 11 of the ANSI/ESTA e1.20
 * document.
 */
enum {
  RDM_TIMING_CONTROLLER_REQUEST_TO_REQUEST_MIN = 176,
  RDM_TIMING_CONTROLLER_REQUEST_TO_RESPONSE_MAX = 2800,
  RDM_TIMING_CONTROLLER_RESPONSE_LOST_MIN = 3000,
  RDM_TIMING_CONTROLLER_DISCOVERY_TO_REQUEST_MIN = 5800,
  RDM_TIMING_CONTROLLER_DISCOVERY_TRANSACTION_MIN =
      CONFIG_RDM_DISCOVERY_TRANSACTION_SPACING <
              RDM_TIMING_CONTROLLER_DISCOVERY_TO_REQUEST_MIN
          ? RDM_TIMING_CONTROLLER_DISCOVERY_TO_REQUEST_MIN
          : CONFIG_RDM_DISCOVERY_TRANSACTION_SPACING,

  RDM_TIMING_RESPONDER_MIN = 176,
  RDM_TIMING_RESPONDER_MAX = 2000,
  RDM_TIMING_RESPONDER_INTER_SLOT_MAX = 2000,
};

/**
 * @brief Initializes the DMX timer.
 *
 * @param dmx_num The DMX port number.
 * @param[inout] isr_context Context to be used in in the DMX timer ISR.
 * @param isr_flags Interrupt flags to be used for the DMX timer ISR.
 * @return A handle to the DMX timer or NULL on failure.
 */
bool dmx_timer_init(dmx_port_t dmx_num, void *isr_context, int isr_flags);

/**
 * @brief Quiesces the UART ISR and de-initializes the DMX timer.
 *
 * The UART ISR calls timer operations. This function first masks UART sources
 * and removes the UART ISR using dmx_uart_isr_quiesce(), whose successful
 * return guarantees no UART callback remains in flight. The UART peripheral
 * stays clocked until dmx_uart_deinit() is called after this function.
 * A failed teardown retains resources and can be retried.
 *
 * @param dmx_num The DMX port number.
 * @return true on success; false if quiescence or timer teardown fails.
 */
bool dmx_timer_deinit(dmx_port_t dmx_num);

/**
 * @brief Pauses the DMX timer.
 *
 * @param timer A handle to the DMX timer.
 */
void dmx_timer_stop(dmx_port_t dmx_num);

/**
 * @brief Sets the counter value for the DMX timer.
 *
 * @param timer A handle to the DMX timer.
 * @param counter The counter value to which to set the DMX timer.
 */
void dmx_timer_set_counter(dmx_port_t dmx_num, uint64_t counter);

/**
 * @brief Sets the alarm value for the DMX timer.
 *
 * @param timer A handle to the DMX timer.
 * @param alarm The alarm value to which to set the DMX timer.
 * @param auto_reload Set to true to automatically reload the alarm when the
 * alarm is triggered.
 */
void dmx_timer_set_alarm(dmx_port_t dmx_num, uint64_t alarm, bool auto_reload);

/**
 * @brief Starts the DMX timer.
 *
 * @param timer A handle to the DMX timer.
 */
typedef enum {
  DMX_TIMER_IDLE = 0,
  DMX_TIMER_TURNAROUND,
  DMX_TIMER_TX_BREAK,
  DMX_TIMER_TX_MAB,
  DMX_TIMER_CONTROLLER_SOP,
} dmx_timer_phase_t;

void dmx_timer_start(dmx_port_t dmx_num, dmx_timer_phase_t phase);
/* Cancel only the named owner; caller holds the port spinlock. */
void dmx_timer_cancel(dmx_port_t dmx_num, dmx_timer_phase_t phase);

/**
 * @brief Gets the number of microseconds that have elapsed since boot.
 *
 * @return The number of microseconds since boot.
 */
int64_t dmx_timer_get_micros_since_boot(void);

#ifdef __cplusplus
}
#endif
