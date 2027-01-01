/**
 * @file dmx/include/driver.h
 * @author Mitch Weisbrod (mitch@theweisbrods.com)
 * @brief This header defines functions which allow for installation and
 * configuration of the DMX driver. This includes functions which modify DMX
 * timing and can enable or disable the DMX driver.
 */
#pragma once

#include "dmx/include/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Installs the DMX driver, sets the default configuration, and sets the
 * DMX personalities.
 *
 * @note The DMX driver will allocate a hardware timer to use. When using
 * ESP-IDF v4.4 the DMX driver will allocate a hardware timer group and timer
 * relative to the DMX port number. It is not recommended to use the hardware
 * timer that the DMX driver is using while the DMX driver is installed.
 *
 * @note The DMX interrupt service routine is installed on the same CPU core
 * that this function is running on.
 *
 * @param dmx_num The DMX port number.
 * @param[in] config A pointer to a DMX configuration which will be used to
 * setup the DMX driver.
 * @param[in] personalities A pointer to an array of DMX personalities which
 * the DMX driver will support.
 * @param personality_count The number of personalities in the previous
 * argument. This value must be between 0 and 255, inclusive. May be set to 0 if
 * this device does not support a DMX address.
 * @return true on success.
 * @return false on failure.
 */
bool dmx_driver_install(dmx_port_t dmx_num, const dmx_config_t *config,
                        const dmx_personality_t *personalities,
                        int personality_count);

/**
 * @brief Uninstalls the DMX driver.
 * @note Returns false immediately while an API guard or external RX lease is
 * active, or while the driver mutex cannot be acquired.
 *
 * @param dmx_num The DMX port number
 * @return true on success.
 * @return false on failure.
 */
bool dmx_driver_delete(dmx_port_t dmx_num);

/**
 * @brief Disables the DMX driver.
 *
 * @note When the DMX driver is not placed in IRAM, functions which disable the
 * cache, such as functions which read or write to flash, will also stop DMX
 * interrupts from firing. This can cause incoming DMX data to become corrupted.
 * To avoid this issue, the DMX driver should be disabled before disabling the
 * cache. When cache is reenabled, the DMX driver can be reenabled as well.
 * IRAM placement alone does not guarantee cache-off safety.
 * The complete ISR call chain, accessed data and registered callbacks
 * must also be cache-safe.
 *
 * @param dmx_num The DMX port number.
 * @return true on success.
 * @return false on failure.
 */
bool dmx_driver_disable(dmx_port_t dmx_num);

/**
 * @brief Enables the DMX driver.
 *
 * @note When the DMX driver is not placed in IRAM, functions which disable the
 * cache, such as functions which read or write to flash, will also stop DMX
 * interrupts from firing. This can cause incoming DMX data to become corrupted.
 * To avoid this issue, the DMX driver should be disabled before disabling the
 * cache. When cache is reenabled, the DMX driver can be reenabled as well.
 * IRAM placement alone does not guarantee cache-off safety.
 * The complete ISR call chain, accessed data and registered callbacks
 * must also be cache-safe.
 *
 * @param dmx_num The DMX port number.
 * @return true on success.
 * @return false on failure.
 */
bool dmx_driver_enable(dmx_port_t dmx_num);

/**
 * @brief Checks if DMX driver is installed.
 *
 * @param dmx_num The DMX port number.
 * @return true if the driver is installed.
 * @return false if the driver is not installed or DMX port does not exist.
 * */
bool dmx_driver_is_installed(dmx_port_t dmx_num);

/**
 * @brief Checks if the DMX driver is enabled.
 *
 * @note When the DMX driver is not placed in IRAM, functions which disable the
 * cache, such as functions which read or write to flash, will also stop DMX
 * interrupts from firing. This can cause incoming DMX data to become corrupted.
 * To avoid this issue, the DMX driver should be disabled before disabling the
 * cache. When cache is reenabled, the DMX driver can be reenabled as well.
 * IRAM placement alone does not guarantee cache-off safety.
 * The complete ISR call chain, accessed data and registered callbacks
 * must also be cache-safe.
 *
 * @param dmx_num The DMX port number.
 * @return true if the driver is enabled.
 * @return false if the driver is disabled.
 */
bool dmx_driver_is_enabled(dmx_port_t dmx_num);


/**
 * @brief Sets DMX pin number.
 *
 * @param dmx_num The DMX port number.
 * @param tx_pin The pin to which the TX signal will be assigned.
 * @param rx_pin The pin to which the RX signal will be assigned.
 * @param rts_pin The pin to which the RTS signal will be assigned.
 * @return true on success.
 * @return false on failure.
 */
bool dmx_set_pin(dmx_port_t dmx_num, int tx_pin, int rx_pin, int rts_pin);

/**
 * @brief Gets the DMX baud rate.
 *
 * @param dmx_num The DMX port number.
 * @return the current baud rate or 0 on error.
 */
uint32_t dmx_get_baud_rate(dmx_port_t dmx_num);

/**
 * @brief Sets the DMX baud rate. The baud rate will be clamped to DMX
 * specification. If the input baud rate is lower than DMX_MIN_BAUD_RATE it will
 * be set to DMX_MIN_BAUD_RATE. If the input baud rate is higher than
 * DMX_MAX_BAUD_RATE it will be set to DMX_MAX_BAUD_RATE.
 *
 * @param dmx_num The DMX port number.
 * @param baud_rate The baud rate to which to set the DMX driver.
 * @return the value that the baud rate was set to or 0 on error.
 */
uint32_t dmx_set_baud_rate(dmx_port_t dmx_num, uint32_t baud_rate);

/**
 * @brief Gets the DMX break length in microseconds.
 *
 * @param dmx_num The DMX port number.
 * @return the current DMX break length or 0 on error.
 */
uint32_t dmx_get_break_len(dmx_port_t dmx_num);

/**
 * @brief Sets the DMX break length in microseconds. The break length will be
 * clamped to DMX specification. If the input break length is lower than
 * DMX_MIN_BREAK_LEN_US it will be set to DMX_MIN_BREAK_LEN_US. If the input
 * break length is higher than DMX_MAX_BREAK_LEN_US it will be set to
 * DMX_MAX_BREAK_LEN_US.
 *
 * @note The DMX break length specification is not the same as the RDM break
 * length specification. It is possible to use this function to set the DMX
 * break length so that RDM is unusable. This function should be used carefully
 * to ensure correct RDM functionality!
 *
 * @param dmx_num The DMX port number.
 * @param break_num The length in microseconds of the DMX break.
 * @return the value that the DMX break length was set to or 0 on error.
 */
uint32_t dmx_set_break_len(dmx_port_t dmx_num, uint32_t break_len);

/**
 * @brief Gets the DMX mark-after-break length in microseconds.
 *
 * @param dmx_num The DMX port number.
 * @return the current DMX mark-after-break length or 0 on error.
 */
uint32_t dmx_get_mab_len(dmx_port_t dmx_num);

/**
 * @brief Sets the DMX mark-after-break length in microseconds. The
 * mark-after-break length will be clamped to DMX specification. If the input
 * mark-after-break length is lower than DMX_MIN_MAB_LEN_US it will be set to
 * DMX_MIN_MAB_LEN_US. If the input mark-after-break length is higher than
 * DMX_MAX_MAB_LEN_US it will be set to DMX_MAX_MAB_LEN_US.
 *
 * @note The DMX mark-after-break length specification is not the same as the
 * RDM mark-after-break length specification. It is possible to use this
 * function to set the DMX mark-after-break length so that RDM is unusable. This
 * function should be used carefully to ensure correct RDM functionality!
 *
 * @param dmx_num The DMX port number.
 * @param mab_len The length in microseconds of the DMX mark-after-break.
 * @return the value that the DMX mark-after-break length was set to or 0 on
 * error.
 */
uint32_t dmx_set_mab_len(dmx_port_t dmx_num, uint32_t mab_len);

/**
 * @brief Reads DMX data from the driver into a destination buffer with an
 * offset. This can be useful when a receiving DMX device only needs to process
 * a small footprint of the DMX packet.
 *
 * @param dmx_num The DMX port number.
 * @param offset The number of slots with which to offset the read. If set to 0
 * this function is equivalent to dmx_read().
 * @param[out] destination The destination buffer into which to read the DMX
 * data.
 * @param size The size of the destination buffer.
 * @return The number of bytes read from the DMX driver.
 */
size_t dmx_read_offset(dmx_port_t dmx_num, size_t offset, void *destination,
                       size_t size);

/**
 * @brief Reads DMX data from the driver into a destination buffer.
 *
 * @param dmx_num The DMX port number.
 * @param[out] destination The destination buffer into which to read the DMX
 * data.
 * @param size The size of the destination buffer.
 * @return The number of bytes read from the DMX driver.
 */
size_t dmx_read(dmx_port_t dmx_num, void *destination, size_t size);

/**
 * @brief Reads a single slot of DMX data.
 *
 * @param dmx_num The DMX port number.
 * @param slot_num The DMX slot number to read.
 * @return The value of the DMX slot or -1 on error.
 */
int dmx_read_slot(dmx_port_t dmx_num, size_t slot_num);

/**
 * @brief Writes DMX data from a source buffer into the DMX driver buffer with
 * an offset. Allows a source buffer to be written to a specific slot number in
 * the DMX driver buffer.
 *
 * @param dmx_num The DMX port number.
 * @param offset The number of slots with which to offset the write. If set to 0
 * this function is equivalent to dmx_write().
 * @param[in] source The source buffer which is copied to the DMX driver.
 * @param size The size of the source buffer.
 * @return The number of bytes written into the DMX driver.
 */
size_t dmx_write_offset(dmx_port_t dmx_num, size_t offset, const void *source,
                        size_t size);

/**
 * @brief Writes DMX data from a source buffer into the DMX driver buffer. Data
 * written into the DMX driver buffer can then be sent to DMX devices.
 *
 * @param dmx_num The DMX port number.
 * @param[in] source The source buffer which is copied to the DMX driver.
 * @param size The size of the source buffer.
 * @return The number of bytes written into the DMX driver.
 */
size_t dmx_write(dmx_port_t dmx_num, const void *source, size_t size);

/**
 * @brief Writes a single slot of DMX data.
 *
 * @param dmx_num The DMX port number.
 * @param slot_num The DMX slot number to write.
 * @return The value written to the DMX slot or -1 on error.
 */
int dmx_write_slot(dmx_port_t dmx_num, size_t slot_num, uint8_t value);

/**
 * @brief Receive a completed DMX or RDM frame, with RDM priority.
 *
 * Size limits the snapshot copy, not wire frame completion. A full non-RDM
 * frame completes at 513 bytes including start code; a shorter frame normally
 * completes at the following BREAK. RDM has its own completion rules.
 * Uses READY counters and a mixed receive wake hint. Zero wait is nonblocking.
 * Use one mixed consumer per port; do not combine with independent consumers.
 * @param dmx_num DMX port.
 * @param[out] packet Optional received frame metadata.
 * @param size Maximum number of bytes copied into the read snapshot.
 * @param wait_ticks Maximum receive wait in RTOS ticks.
 * @return Number of copied bytes, or zero on failure/timeout.
 */
size_t dmx_receive_num(dmx_port_t dmx_num, dmx_packet_t *packet, size_t size,
                       TickType_t wait_ticks);

/** Receive completed non-RDM frames without consuming RDM frames.
 * The size argument limits the read snapshot copy, not frame completion.
 * Zero wait is nonblocking. An empty poll takes the bus mutex only if a
 * physical TX-to-RX turnaround may be needed. One DMX consumer per port;
 * independent rdm_receive_request() is supported, mixed receive is not.
 * Returns copied bytes or zero. Read the snapshot with dmx_read(). */
size_t dmx_receive_dmx(dmx_port_t dmx_num, dmx_packet_t *packet, size_t size,
                       TickType_t wait_ticks);

// Hardware activation requires a validated cache-safe timer and UART backend.
#if defined(ESP_PLATFORM) && defined(CONFIG_DMX_EXPERIMENTAL_AUTO_TX) && CONFIG_DMX_EXPERIMENTAL_AUTO_TX
#if !defined(CONFIG_DMX_ISR_IN_IRAM) || !CONFIG_DMX_ISR_IN_IRAM
#error Autonomous DMX TX requires CONFIG_DMX_ISR_IN_IRAM
#endif
#if (!defined(CONFIG_GPTIMER_ISR_CACHE_SAFE) || !CONFIG_GPTIMER_ISR_CACHE_SAFE) && \
    (!defined(CONFIG_GPTIMER_ISR_IRAM_SAFE) || !CONFIG_GPTIMER_ISR_IRAM_SAFE)
#error Autonomous DMX TX requires cache-safe GPTimer interrupts
#endif
#if !defined(CONFIG_GPTIMER_CTRL_FUNC_IN_IRAM) || !CONFIG_GPTIMER_CTRL_FUNC_IN_IRAM
#error Autonomous DMX TX requires CONFIG_GPTIMER_CTRL_FUNC_IN_IRAM
#endif
#endif
#if defined(DMX_HAS_AUTO_TX)
#error DMX_HAS_AUTO_TX is a driver capability, not a build option
#endif
#if (defined(DMX_EXPERIMENTAL_TX_HOST) && defined(DMX_RX_POOL_HOST_TEST) && !defined(ESP_PLATFORM) && !defined(ARDUINO)) || \
    (defined(ESP_PLATFORM) && defined(CONFIG_DMX_EXPERIMENTAL_AUTO_TX) && CONFIG_DMX_EXPERIMENTAL_AUTO_TX && defined(CONFIG_DMX_ISR_IN_IRAM) && CONFIG_DMX_ISR_IN_IRAM)
#define DMX_HAS_AUTO_TX 1
typedef enum {
  DMX_AUTO_STOPPED, DMX_AUTO_INTERVAL, DMX_AUTO_BREAK, DMX_AUTO_MAB,
  DMX_AUTO_DATA, DMX_AUTO_RESERVED, DMX_AUTO_RDM_TX, DMX_AUTO_RDM_WAIT,
  DMX_AUTO_FAULT
} dmx_auto_phase_t;

typedef struct {
  dmx_auto_phase_t phase;
  uint32_t effective_us;
  uint64_t version, started, completed;
  bool stopping, clamped, missed_refresh;
} dmx_auto_status_t;

// Experimental single-port NSC scheduler. Start with a complete snapshot.
// Stop before changing configuration, disabling or deleting the port.
// A failed stop retains ownership until a successful retry.
bool dmx_auto_start(dmx_port_t port, const void *frame, size_t size,
                    uint32_t interval_ms, bool mixed);
bool dmx_auto_update(dmx_port_t port, size_t offset, const void *values, size_t count);
bool dmx_auto_stop(dmx_port_t port, TickType_t wait_ticks);
bool dmx_auto_status(dmx_port_t port, dmx_auto_status_t *status);
#endif

#define DMX_HAS_RECEIVE_INTO 1
typedef enum {
  DMX_RX_EMPTY, DMX_RX_COPIED, DMX_RX_REJECTED, DMX_RX_FAILED
} dmx_receive_result_t;

/** Single DMX consumer, independent of the responder ring. Consuming a frame
 * refreshes the full legacy read snapshot even on REJECTED. Capacity
 * limits the caller copy only. EMPTY includes disable before lease acquisition and leaves both buffers
 * intact. A lease already acquired can finish normally during disable.
 * packet->size reports raw bytes. COPIED writes min(size, capacity, 513).
 * REJECTED consumes a bad frame without writing. Discard output on FAILED.
 * Use a private destination disjoint from packet and driver storage. */
dmx_receive_result_t dmx_receive_dmx_into(dmx_port_t port, void *destination,
    size_t capacity, int required_start_code, dmx_packet_t *packet,
    TickType_t wait_ticks);

/** ISR notification only. Must be nonblocking, ISR-safe and IRAM-safe
 * when the driver uses IRAM interrupts. Do not call driver APIs here.
 * Set *task_awoken to pdTRUE if a higher-priority task is awakened;
 * never clear it. Callback runs outside the port spinlock, but still in ISR context. */
typedef void (*dmx_rx_ready_callback_t)(dmx_port_t port, void *context,
                                       BaseType_t *task_awoken);

/** Register or unregister (NULL) a DMX-ready notification callback.
 * Task context only. An active UART ISR makes registration return false.
 * After registration, check for already queued frames. */
bool dmx_set_rx_ready_callback(dmx_port_t port,
                               dmx_rx_ready_callback_t callback,
                               void *context);

/**
 * @brief Wait for an RDM request without consuming DMX frames.
 *
 * The request is retained internally for rdm_send_response(), which
 * must be called by the same task. The next RDM receive abandons an
 * unprocessed request.
 *
 * Use one RDM consumer per port. Do not combine this API with
 * dmx_receive() or dmx_receive_num() on the same port.
 * Independent dmx_receive_dmx() reception is supported.
 *
 * This function does not modify the DMX read snapshot.
 *
 * @param dmx_num DMX port.
 * @param wait_ticks Maximum receive wait in RTOS ticks.
 * @return True when a valid RDM request is available.
 */
bool rdm_receive_request(dmx_port_t dmx_num, TickType_t wait_ticks);

/**
 * @brief Receive a DMX or RDM frame from the bus.
 *
 * Eligible RDM frames take priority over queued DMX frames.
 * The received data is available through dmx_read().
 * An RDM request can be processed using rdm_send_response()
 * from the same task.
 *
 * Use one mixed receive consumer per port. Do not combine mixed
 * reception with independent DMX or RDM receive consumers.
 *
 * @param dmx_num The DMX port number.
 * @param[out] packet Optional received frame information.
 * @param wait_ticks Maximum receive wait in RTOS ticks.
 * @return Number of received bytes, or zero on failure or timeout.
 */
size_t dmx_receive(dmx_port_t dmx_num, dmx_packet_t *packet,
                   TickType_t wait_ticks);

/**
 * @brief Sends a DMX packet on the DMX bus. This function blocks until the DMX
 * driver is idle and then sends a packet.
 *
 * @note This function uses FreeRTOS direct-to-task notifications to block and
 * unblock. Using task notifications on the same task that calls this function
 * can lead to undesired behavior and program instability.
 *
 * @param dmx_num The DMX port number.
 * @param size The size of the packet to send. If 0, sends a full DMX packet. If
 * an RDM packet was written, this value is ignored.
 * @return The number of bytes sent on the DMX bus.
 */
size_t dmx_send_num(dmx_port_t dmx_num, size_t size);

/**
 * @brief Sends a DMX packet on the DMX bus. This function blocks until the DMX
 * driver is idle and then sends a packet. Calling this function is the same as
 * calling dmx_send_num(dmx_num, 0).
 *
 * @note This function uses FreeRTOS direct-to-task notifications to block and
 * unblock. Using task notifications on the same task that calls this function
 * can lead to undesired behavior and program instability.
 *
 * @param dmx_num The DMX port number.
 * @return The number of bytes sent on the DMX bus.
 */
size_t dmx_send(dmx_port_t dmx_num);

/**
 * @brief Waits until the DMX packet is done being sent. This function can be
 * used to ensure that calls to dmx_write() happen synchronously with the
 * current DMX frame.
 *
 * @note This function uses FreeRTOS direct-to-task notifications to block and
 * unblock. Using task notifications on the same task that calls this function
 * can lead to undesired behavior and program instability.
 *
 * @param dmx_num The DMX port number.
 * @param wait_ticks The number of ticks to wait before this function times out.
 * @retval true if the DMX driver is done sending.
 * @retval false if the function timed out.
 */
bool dmx_wait_sent(dmx_port_t dmx_num, TickType_t wait_ticks);

/**
 * @brief Checks whether manual TX is idle and available to the caller.
 *
 * Unlike dmx_wait_sent(), a previous transmission failure does not
 * prevent an idle result. This function does not wait or reserve TX.
 *
 * @param dmx_num The DMX port number.
 * @return True if manual TX is idle and available, otherwise false.
 */
#define DMX_HAS_TX_IS_IDLE 1
bool dmx_tx_is_idle(dmx_port_t dmx_num);

#ifdef __cplusplus
}
#endif
