/**
 * @file dmx/hal/include/uart_lp.h
 * @brief LP-UART capability detection.
 *
 * LP-UART capability detection for SoCs that expose a low-power UART.
 * The DMX UART HAL handles LP-UART through its dedicated low-power LL APIs.
 */

#pragma once

#include <stdbool.h>
#include "soc/soc_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline bool dmx_uart_lp_is_available(void) {
#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
  return true;
#else
  return false;
#endif
}

static inline int dmx_uart_lp_num_instances(void) {
#if defined(SOC_UART_LP_NUM)
  return SOC_UART_LP_NUM;
#else
  return 0;
#endif
}

#ifdef __cplusplus
}
#endif
