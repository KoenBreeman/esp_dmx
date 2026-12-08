/**
 * @file dmx/hal/include/uart_lp.h
 * @brief Low-Power UART support declarations for ESP-IDF 5.2+
 *
 * This file documents LP-UART (Low-Power UART) support for SoCs like ESP32-C6.
 * LP-UART is a separate hardware peripheral from regular (HP) UART.
 *
 * Current status: Detection-only (framework for future LP-UART support)
 * Full implementation requires separate register handling and ISR paths.
 */

#ifndef DMX_HAL_UART_LP_H_
#define DMX_HAL_UART_LP_H_

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Check if LP-UART is available on this SoC
 * @return true if SOC_UART_LP_NUM is defined and > 0, false otherwise
 */
static inline bool dmx_uart_lp_is_available(void) {
#if defined(SOC_UART_LP_NUM)
  return SOC_UART_LP_NUM > 0;
#else
  return false;
#endif
}

/**
 * @brief Get the number of available LP-UART instances
 * @return Number of LP-UART instances, or 0 if LP-UART not available
 */
static inline int dmx_uart_lp_num_instances(void) {
#if defined(SOC_UART_LP_NUM)
  return SOC_UART_LP_NUM;
#else
  return 0;
#endif
}

/**
 * @brief Check if a given UART port number is an LP-UART port
 * @param port_num The UART port number to check
 * @return true if port is an LP-UART, false if HP-UART or invalid
 *
 * Note: Current implementation does not support LP-UART.
 * This function always returns false. LP-UART support is planned.
 */
static inline bool dmx_uart_port_is_lp(int port_num) {
  (void)port_num;  // Unused, suppresses compiler warning
  return false;    // LP-UART not yet implemented
}

#ifdef __cplusplus
}
#endif

#endif  // DMX_HAL_UART_LP_H_
