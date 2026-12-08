/**
 * @file dmx/hal/include/uart_lp.h
 * @brief Low-Power UART support declarations for ESP-IDF 5.2+
 *
 * This file documents LP-UART (Low-Power UART) support for SoCs like ESP32-C6.
 * LP-UART is a separate hardware peripheral from regular (HP) UART.
 *
 * Current status: Detection only. Full implementation planned.
 * 
 * LP-UART Integration Notes:
 * - LP-UART is available via SOC_UART_LP_NUM macro (typically on ESP32-C6+)
 * - LP-UART registers differ from HP-UART (separate uart_lp_dev_t type needed)
 * - LP-UART clock gating requires periph_module_enable(PERIPH_UART_LP0)
 * - LP-UART interrupts must be registered separately with specific IRQ number
 * - Current DMX driver architecture (dmx_port_t, dmx_uart_context array)
 *   would require extension to support LP-UART port numbers
 * 
 * Future work:
 * 1. Extend DMX_NUM_MAX enum to include LP-UART port(s)
 * 2. Add separate dmx_uart_lp_context array or conditional context selection
 * 3. Implement LP-UART clock/reset in dmx_uart_init() via LP-specific HAL calls
 * 4. Implement LP-UART ISR path to handle UART events (RX, TX, BREAK)
 * 5. Test on ESP32-C6 or other LP-UART capable SoCs
 */

#ifndef DMX_HAL_UART_LP_H_
#define DMX_HAL_UART_LP_H_

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Check if LP-UART is available on this SoC
 * @return true if SOC_UART_LP_NUM is defined and > 0, false otherwise
 *
 * Note: Availability does not mean LP-UART is currently initialized or
 * supported by the DMX driver. This is a capability check only.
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
 * @return Number of LP-UART instances (typically 0 or 1), or 0 if LP-UART not available
 *
 * Example: ESP32-C6 has SOC_UART_LP_NUM = 1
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
 * @return true if port is an LP-UART, false if HP-UART, uninitialized, or invalid
 *
 * Note: Current implementation only supports HP-UARTs (DMX_NUM_0, DMX_NUM_1, etc.)
 * LP-UART support is not yet implemented. This function always returns false.
 * 
 * Future: Once LP-UART is integrated into the DMX driver architecture,
 * this function will return true for LP-UART port numbers.
 */
static inline bool dmx_uart_port_is_lp(int port_num) {
  (void)port_num;  // Unused, suppresses compiler warning
  return false;    // LP-UART not yet implemented in DMX driver
}

/**
 * @brief Get the first LP-UART port number, if supported
 * @return The port number of the first LP-UART, or -1 if not available/supported
 *
 * Note: Current implementation does not support LP-UART.
 * This function is a placeholder for future LP-UART port allocation.
 */
static inline int dmx_uart_lp_get_first_port(void) {
#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
  // Future: Return the allocated DMX port number for LP-UART
  // For now, return -1 to indicate "not available"
  return -1;
#else
  return -1;
#endif
}

#ifdef __cplusplus
}
#endif

#endif  // DMX_HAL_UART_LP_H_
