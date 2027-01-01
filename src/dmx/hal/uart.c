#include "include/uart.h"

#include "esp_idf_version.h"
#include "esp_log.h"
#include "hal/uart_ll.h"
#include "esp_clk_tree.h"
#include "soc/clk_tree_defs.h"
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include "esp_private/esp_clk_tree_common.h"
#include "esp_private/periph_ctrl.h"
#endif

#include "dmx/hal/include/timer.h"
#include "dmx/include/service.h"
#include "dmx/rx_capture.h"
#include "driver/uart.h"
#include "endian.h"
#include "rdm/include/driver.h"

/* Private ISR-only entrypoint; deliberately not declared in a public header. */
extern bool rdm_read_header_isr(dmx_port_t dmx_num, size_t frame_size, rdm_header_t *header);
#include "rdm/include/uid.h"

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include "hal/uart_periph.h"
#include "esp_private/esp_clk.h"
#include "esp_timer.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#else
#include "esp_private/esp_clk.h"
#include "esp_private/periph_ctrl.h"
#include "esp_timer.h"

#if __has_include("soc/uart_periph.h")
#include "soc/uart_periph.h"
#endif

#endif

// LP-UART specific includes (available on ESP32-C6, ESP32-H2, etc.)
#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
#if __has_include("soc/uart_lp_struct.h")
#include "soc/uart_lp_struct.h"
#endif
#endif

/* LP-UART Support (Low-Power UART for ESP32-C6 and later)
 * LP-UART shares the same uart_ll_* API with HP-UART in modern ESP-IDF.
 * The main differences are:
 * - Hardware register location (accessed via UART_LL_GET_HW(uart_port_t))
 * - Clock source and gating (handled via periph_module_enable)
 * - Interrupt IRQ number (from uart_periph_signal)
 */

#define DMX_UART_FULL_DEFAULT 1
#define DMX_UART_EMPTY_DEFAULT 8

static struct dmx_uart_t {
  const int num;
  uart_dev_t *const dev;
  intr_handle_t isr_handle;
  bool peripheral_enabled;
  bool clock_source_acquired;
  bool is_lp;  // Track if this is an LP-UART port
} dmx_uart_context[DMX_NUM_MAX] = {
    {.num = 0, .dev = UART_LL_GET_HW(0), .is_lp = false},
    {.num = 1, .dev = UART_LL_GET_HW(1), .is_lp = false},
#if defined(SOC_UART_HP_NUM)
#if SOC_UART_HP_NUM > 2
    {.num = 2, .dev = UART_LL_GET_HW(2), .is_lp = false},
#endif
#else
#if SOC_UART_NUM > 2 && !CONFIG_IDF_TARGET_ESP32C6
    {.num = 2, .dev = UART_LL_GET_HW(2), .is_lp = false},
#endif
#endif
#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
    // LP-UART port: Use UART_LP_NUM_0 as the UART port number for access to uart_periph_signal
    // UART_LL_GET_HW will return the correct register base for LP-UART
    {.num = SOC_UART_HP_NUM, .dev = UART_LL_GET_HW(SOC_UART_HP_NUM), .is_lp = true},
#endif
};

static bool dmx_uart_get_sclk_freq(struct dmx_uart_t *uart, uint32_t *freq) {
#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
  if (uart->is_lp) {
    soc_module_clk_t source_clk;
    lp_uart_ll_get_sclk(uart->dev, &source_clk);
    return esp_clk_tree_src_get_freq_hz(
               source_clk, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, freq) == ESP_OK;
  }
#endif
  return uart_get_sclk_freq(UART_SCLK_DEFAULT, freq) == ESP_OK;
}

static bool dmx_uart_set_baud_rate_hw(struct dmx_uart_t *uart,
                                      uint32_t baud_rate,
                                      uint32_t *sclk_freq) {
  if (!dmx_uart_get_sclk_freq(uart, sclk_freq)) {
    return false;
  }

#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
  if (uart->is_lp) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    return lp_uart_ll_set_baudrate(uart->dev, baud_rate, *sclk_freq);
#else
    lp_uart_ll_set_baudrate(uart->dev, baud_rate, *sclk_freq);
    return true;
#endif
  }
#endif

#if CONFIG_IDF_TARGET_ESP32P4
  PERIPH_RCC_ATOMIC() {
    uart_ll_set_baudrate(uart->dev, baud_rate, *sclk_freq);
  }
#else
  uart_ll_set_baudrate(uart->dev, baud_rate, *sclk_freq);
#endif
  return true;
}

enum {
  RDM_TYPE_IS_NOT_RDM = 0,  // The packet is not RDM.
  RDM_TYPE_IS_DISCOVERY,    // The packet is an RDM discovery request.
  RDM_TYPE_IS_RESPONSE,     // The packet is an RDM response.
  RDM_TYPE_IS_BROADCAST,    // The packet is a non-discovery RDM broadcast.
  RDM_TYPE_IS_REQUEST,      // The packet is a standard RDM request.
  RDM_TYPE_IS_UNKNOWN,      // The packet is RDM, but it is unclear what type it is.
};

static void DMX_ISR_ATTR dmx_uart_isr(void *arg) {
  dmx_driver_t *const driver = arg;
  const dmx_port_t dmx_num = driver->dmx_num;
  BaseType_t task_awoken = pdFALSE;

  /* Serialize ISR lifetime with the nonblocking disable operation. */
  taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
  if (!driver->is_enabled) {
    dmx_uart_clear_interrupt(dmx_num, DMX_INTR_RX_ALL);
    taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
    return;
  }
  driver->uart_isr_active = true;
  taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));

  while (true) {
    const uint32_t intr_flags = dmx_uart_get_interrupt_status(dmx_num);
    if (intr_flags == 0) break;
    const int64_t now = dmx_timer_get_micros_since_boot();

    // DMX Receive ####################################################
    // Outside an RX reset, acknowledge only sampled bits so later events
    // with different bits survive for the next ISR pass.
    const uint32_t rx_flags = intr_flags & DMX_INTR_RX_ALL;
    if (rx_flags) {
      taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      if (driver->dmx.status == DMX_STATUS_SENDING) {
        // RX during TX must not overwrite the shared head or progress.
        // Leave TX interrupts pending for the next snapshot.
        dmx_uart_rxfifo_reset(dmx_num);
        dmx_uart_clear_interrupt(dmx_num, rx_flags);
        taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
        continue;
      }

      // Handle DMX break condition FIRST (before reading data from FIFO)
      // The first received start code determines the new frame's pool kind.
      if (intr_flags & DMX_INTR_RX_BREAK) {
        if (driver->controller_rx_window) {
          driver->controller_rx_started = true;
          driver->controller_rx_complete = false;
        }
        const int dmx_head = driver->dmx.head;
        const bool fifo_pending = dmx_uart_get_rxfifo_len(dmx_num) != 0;
        const uint32_t break_flags =
            rx_flags | dmx_uart_get_interrupt_status(dmx_num);
        // Reset the FIFO and retire its error latches at this software
        // boundary. The UART does not tag the latches with a frame index.
        // Keep unsampled DATA/BREAK bits. Handle errors after W1C normally,
        // even on the first byte of the next frame.
        dmx_uart_rxfifo_reset(dmx_num);
        dmx_uart_clear_interrupt(dmx_num, rx_flags | DMX_INTR_RX_ERR);
        driver->rx_dmx_at_capacity = false;
        driver->rx_request_observed_us = 0;
        driver->rx_request_sequence = 0;
        BaseType_t rx_frame_published = pdFALSE;
        uint8_t published_start_code = 0;
        if (driver->dmx.progress == DMX_PROGRESS_IN_DATA && dmx_head > 0) {
          const uint8_t start_code = driver->rx_staging_data[0];
          dmx_err_t frame_error;
          if (dmx_head > DMX_PACKET_SIZE_MAX) {
            frame_error = DMX_ERR_IMPROPER_SLOT;
          } else if (dmx_rx_capture_is_rdm(start_code)) {
            frame_error = DMX_ERR_NOT_ENOUGH_SLOTS;
          } else if (break_flags & DMX_INTR_RX_FIFO_OVERFLOW) {
            // The captured prefix may be incomplete after FIFO overflow.
            frame_error = DMX_ERR_UART_OVERFLOW;
          } else {
            frame_error = DMX_OK;
          }

          // FIFO bytes at BREAK have no timestamp relative to the boundary.
          // Keep the staged prefix, but do not learn an uncertain length.
          if (frame_error == DMX_OK && !fifo_pending) {
            driver->dmx.size = dmx_head - 1;
          }

          // Publish the completed frame to the pool if one is reserved
          uint8_t active_index = driver->rx_active_index;
          if (active_index != DMX_RX_POOL_INVALID_INDEX) {

            dmx_rx_frame_metadata_t metadata;
            metadata.size = dmx_head;  // Include start code
            metadata.start_code = start_code;
            metadata.error = frame_error;
            /* BREAK publication does not establish the previous EOP. */
            metadata.start_observed_us = driver->rx_start_observed_us;
            metadata.completion_observed_us = 0;
            metadata.dropped_before = 0;

            if (dmx_rx_pool_publish_isr(&driver->rx_pool, active_index,
                                        &metadata)) {
              rx_frame_published = pdTRUE;
              published_start_code = start_code;
            }

            driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
          }

          // Set progress to complete and notify task
          driver->dmx.err = frame_error;
          driver->dmx.progress = DMX_PROGRESS_COMPLETE;
          if (driver->task_waiting) {
            xTaskNotifyFromISR(driver->task_waiting, frame_error,
                               eSetValueWithOverwrite, &task_awoken);
          }

        }

        // Arm the next capture before another core can commit TX.
        // Abort any remaining active buffer
        uint8_t active_index = driver->rx_active_index;
        if (active_index != DMX_RX_POOL_INVALID_INDEX) {
          dmx_rx_pool_abort_active_isr(&driver->rx_pool, active_index);
          driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
        }

        /* BREAK alone is not a frame and does not determine its kind. */
        driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;

        driver->dmx.status = DMX_STATUS_RECEIVING;
        driver->rx_start_observed_us = now;
        if (driver->controller_owner != NULL &&
            driver->controller_tx_done_observed_us > 0 &&
            driver->controller_start_observed_us == 0) {
          driver->controller_start_observed_us = now;
          if (driver->controller_start_deadline_us != 0) {
            dmx_timer_cancel(dmx_num, DMX_TIMER_CONTROLLER_SOP);
            driver->controller_start_deadline_us = 0;
          }
          xSemaphoreGiveFromISR(driver->rx_controller_start, &task_awoken);
        }
        driver->dmx.progress = DMX_PROGRESS_IN_BREAK;
        driver->dmx.head = 0;
        taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));

        // Notify the receiving task only after the frame is published.
        if (rx_frame_published) {
          const bool rdm_frame = published_start_code == RDM_SC ||
              published_start_code == RDM_PREAMBLE || published_start_code == RDM_DELIMITER;
          const BaseType_t signaled = xSemaphoreGiveFromISR(
              rdm_frame ? driver->rx_rdm_ready : driver->rx_dmx_ready,
              &task_awoken);
          if (signaled == pdTRUE) {
            xSemaphoreGiveFromISR(driver->rx_mixed_ready, &task_awoken);
            if (rdm_frame) {
              xSemaphoreGiveFromISR(driver->rx_request_ready, &task_awoken);
            }
          }
          if (!rdm_frame && signaled == pdTRUE) {
            /* Capture callback under lock; invoke only after unlock. */
            taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
            dmx_rx_ready_callback_t callback =
                driver->is_enabled ? driver->rx_ready_callback : NULL;
            void *callback_context = driver->rx_ready_context;
            taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
            if (callback != NULL) {
              callback(dmx_num, callback_context, &task_awoken);
            }
          }
        }

        continue;  // Nothing else to do on DMX break
      }

      /* Keep the active buffer, RX head and FIFO copy synchronized.
       * No task may invalidate the active buffer during this operation. */
      uint8_t rx_index;
      int dmx_head;

      if (!driver->is_enabled) {
        dmx_uart_rxfifo_reset(dmx_num);
        dmx_uart_clear_interrupt(dmx_num, DMX_INTR_RX_ALL);
        taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
        continue;
      }

      rx_index = driver->rx_active_index;
      dmx_head = driver->dmx.head;

      if (dmx_head >= 0 && dmx_head < DMX_PACKET_SIZE_MAX) {
        int read_len = DMX_PACKET_SIZE_MAX - dmx_head;

        // Read into the private RX staging buffer.
        dmx_uart_read_rxfifo(dmx_num, &driver->rx_staging_data[dmx_head], &read_len);
        if (read_len > 0 && driver->controller_rx_window)
          driver->controller_rx_started = true;

        /* TX_DONE arms DUB capture without BREAK (IDLE + IN_DATA).
         * A non-RDM prefix there is not a DMX start code: accepting it
         * would reserve a DMX slot and a subsequent BREAK could publish
         * a fictitious DMX frame. This also covers late bytes after the
         * transaction owner has timed out. Preserve the activity hint
         * below, but do not infer a UID or collision from arbitrary noise. */
        const bool dub_prefix =
            dmx_head == 0 && read_len > 0 &&
            driver->dmx.status == DMX_STATUS_IDLE &&
            driver->dmx.progress == DMX_PROGRESS_IN_DATA &&
            driver->is_controller &&
            driver->dmx.last_controller_pid == RDM_PID_DISC_UNIQUE_BRANCH;
        if (dub_prefix && driver->controller_owner != NULL &&
            driver->controller_tx_done_observed_us > 0 &&
            now >= driver->controller_tx_done_observed_us &&
            driver->controller_dub_start_observed_us == 0) {
          driver->controller_dub_start_observed_us = now;
        }
        const bool invalid_dub_prefix = dub_prefix &&
            !dmx_rx_capture_is_rdm(driver->rx_staging_data[0]);

        /* Reserve exactly once, for the actual start code, under this same
         * lock. A failed first reservation drops the whole frame; subsequent
         * chunks must not retry and count that frame again. */
        if (!invalid_dub_prefix && driver->dmx.status != DMX_STATUS_SENDING &&
            (driver->dmx.progress == DMX_PROGRESS_IN_BREAK ||
             driver->dmx.progress == DMX_PROGRESS_IN_MAB ||
             driver->dmx.progress == DMX_PROGRESS_IN_DATA)) {
          /* In DMX-only mode discard RDM before reserving or parsing it.
           * Stay stale until the next BREAK, including later RX error IRQs. */
          if (dmx_head == 0 && read_len > 0 &&
              dmx_rx_capture_ignores_start_code(&driver->rx_pool,
                                               driver->rx_staging_data[0])) {
            driver->dmx.status = DMX_STATUS_IDLE;
            driver->dmx.progress = DMX_PROGRESS_STALE;
            driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
            dmx_uart_clear_interrupt(dmx_num, rx_flags);
            taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
            continue;
          }
          driver->rx_active_index = dmx_rx_capture_chunk_isr(
              &driver->rx_pool, rx_index, (size_t)dmx_head,
              &driver->rx_staging_data[dmx_head], (size_t)read_len);
        }

        if (dmx_head == 0 && read_len > 0 &&
            driver->rx_start_observed_us == 0) {
          if (driver->controller_rx_window) driver->controller_rx_complete = false;
          driver->rx_start_observed_us = now;
          if (driver->controller_owner != NULL &&
              driver->controller_tx_done_observed_us > 0 &&
              driver->controller_start_observed_us == 0) {
            driver->controller_start_observed_us = now;
            if (driver->controller_start_deadline_us != 0) {
              dmx_timer_cancel(dmx_num, DMX_TIMER_CONTROLLER_SOP);
              driver->controller_start_deadline_us = 0;
            }
            xSemaphoreGiveFromISR(driver->rx_controller_start, &task_awoken);
          }
        }
        if (invalid_dub_prefix) {
          /* TX_DONE armed an empty capture; no pool slot was reserved.
           * Stay stale until a new BREAK or a new DUB TX_DONE. */
          driver->dmx.err = DMX_ERR_IMPROPER_SLOT;
          driver->dmx.progress = DMX_PROGRESS_STALE;
          driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
          dmx_uart_rxfifo_reset(dmx_num);
          dmx_uart_clear_interrupt(dmx_num, rx_flags);
          taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
          continue;
        }
        dmx_head += read_len;
        if (dmx_head == DMX_PACKET_SIZE_MAX &&
            dmx_uart_get_rxfifo_len(dmx_num) > 0) {
          // Excess bytes in the same FIFO chunk also invalidate the frame.
          dmx_head = DMX_PACKET_SIZE_MAX + 1;
          dmx_uart_rxfifo_reset(dmx_num);
        }
        driver->dmx.head = dmx_head;
      } else {
        if (dmx_head > 0 && dmx_uart_get_rxfifo_len(dmx_num) > 0) {
          /* A full DMX frame may already have been delivered. Never mutate
           * READY/LEASED data or publish it again. Count trailing overlength
           * separately from actual pool drops, once until the next BREAK. */
          if (driver->rx_dmx_at_capacity && dmx_head == DMX_PACKET_SIZE_MAX &&
              driver->dmx.progress == DMX_PROGRESS_COMPLETE &&
              driver->dmx.status == DMX_STATUS_IDLE) {
            if (driver->rx_dmx_trailing_overlength != UINT32_MAX) {
              ++driver->rx_dmx_trailing_overlength;
            }
            driver->dmx.err = DMX_ERR_IMPROPER_SLOT;
            driver->rx_dmx_at_capacity = false;
          }
          // Saturate at one past capacity: enough to reject an overlong frame,
          // without unbounded arithmetic or a false valid truncated length.
          dmx_head = DMX_PACKET_SIZE_MAX + 1;
          driver->dmx.head = dmx_head;
        }
        dmx_uart_rxfifo_reset(dmx_num);
      }

      dmx_uart_clear_interrupt(dmx_num, rx_flags);

      // Transition and check progress under the same lock as the FIFO copy.
      if (driver->dmx.progress == DMX_PROGRESS_IN_BREAK ||
          driver->dmx.progress == DMX_PROGRESS_IN_MAB) {
        driver->dmx.progress = DMX_PROGRESS_IN_DATA;
      }
      if (driver->dmx.progress != DMX_PROGRESS_IN_DATA) {
        taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
        continue;
      }

      // Process the data depending on the type of packet that was received
      dmx_err_t err;
      int rdm_type;
      bool packet_is_complete = false;
      bool dmx_full_frame = false;
      if (intr_flags & DMX_INTR_RX_ERR) {
        rdm_type = RDM_TYPE_IS_NOT_RDM;
        packet_is_complete = true;
        err = intr_flags & DMX_INTR_RX_FIFO_OVERFLOW
                  ? DMX_ERR_UART_OVERFLOW
                  : DMX_ERR_IMPROPER_SLOT;
      } else {
        // An empty FIFO interrupt must not classify stale staging data.
        if (dmx_head <= 0) {
          taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
          continue;
        }
        // Determine the type of the packet that was received
        const uint8_t sc = driver->rx_staging_data[0];  // DMX start-code.
        if (sc == RDM_SC) {
          rdm_type = RDM_TYPE_IS_UNKNOWN;  // Determine actual type later
        } else if (sc == RDM_PREAMBLE || sc == RDM_DELIMITER) {
          rdm_type = RDM_TYPE_IS_DISCOVERY;
        } else {
          rdm_type = RDM_TYPE_IS_NOT_RDM;
          // Get the best resolution on the controller EOP timestamp
          driver->dmx.controller_eop_timestamp = now;
        }

        /* Do not reprogram the shared TX/start timer on RX classification.
         * This path did not start an inter-slot timer or handle its expiry. */

        err = DMX_OK;
      }

      /* Recognize the wire-length boundary before dropping the lock for
       * header decoding. Ownership can end while the ISR is decoding, but
       * that does not make an already received reply cease to require a
       * response-relative controller spacing floor. */
      int64_t completion_observed_us = now;
      bool controller_response_complete = false;
      if (err == DMX_OK && driver->is_controller && driver->controller_rx_window &&
          driver->controller_tx_done_observed_us > 0 &&
          driver->rx_start_observed_us >= driver->controller_tx_done_observed_us) {
        if (rdm_type == RDM_TYPE_IS_UNKNOWN &&
            dmx_head >= (int)sizeof(rdm_header_t) + 2 &&
            driver->rx_staging_data[1] == RDM_SUB_SC &&
            driver->rx_staging_data[2] >= sizeof(rdm_header_t) &&
            dmx_head >= driver->rx_staging_data[2] + 2) {
          controller_response_complete = true;
        } else if (rdm_type == RDM_TYPE_IS_DISCOVERY &&
                   driver->controller_rx_is_discovery) {
          int delimiter = 0;
          while (delimiter < 8 && delimiter < dmx_head &&
                 driver->rx_staging_data[delimiter] == RDM_PREAMBLE) {
            ++delimiter;
          }
          controller_response_complete = delimiter < 8 &&
              dmx_head >= delimiter + 17 &&
              driver->rx_staging_data[delimiter] == RDM_DELIMITER;
        }
      }
      if (controller_response_complete) {
        driver->controller_rx_complete = true;
        /* This observation follows the FIFO copy, not the physical EOP. */
        completion_observed_us = dmx_timer_get_micros_since_boot();
        const int64_t floor = completion_observed_us >
            INT64_MAX - RDM_TIMING_CONTROLLER_REQUEST_TO_REQUEST_MIN
            ? INT64_MAX : completion_observed_us +
              RDM_TIMING_CONTROLLER_REQUEST_TO_REQUEST_MIN;
        if (driver->dmx.next_controller_break_us < floor) {
          driver->dmx.next_controller_break_us = floor;
        }
        if (driver->controller_rx_is_discovery) {
          const int64_t guard = RDM_TIMING_CONTROLLER_DISCOVERY_TRANSACTION_MIN;
          const int64_t done = driver->controller_tx_done_observed_us;
          const int64_t discovery_floor = done > INT64_MAX - guard
              ? INT64_MAX : done + guard;
          if (driver->dmx.next_controller_break_us < discovery_floor)
            driver->dmx.next_controller_break_us = discovery_floor;
        }
      }

      while (err == DMX_OK) {
        if (rdm_type == RDM_TYPE_IS_DISCOVERY) {
          // Parse an RDM discovery response packet
          if (dmx_head < 17) {
            packet_is_complete = false;
            break;
          }

          // Get the delimiter index
          int delimiter_idx = 0;
          for (; delimiter_idx <= 7; ++delimiter_idx) {
            const uint8_t slot_value = driver->rx_staging_data[delimiter_idx];
            if (slot_value != RDM_PREAMBLE) {
              if (slot_value != RDM_DELIMITER) {
                delimiter_idx = 9;
              }
              break;
            }
          }
          // A DUB delimiter is only legal at offsets 0 through 7.
          const bool bad_delimiter = delimiter_idx > 7;
          if (!bad_delimiter && dmx_head < delimiter_idx + 17) {
            packet_is_complete = false;
            break;
          }

          rdm_header_t temp_header;
          if (bad_delimiter ||
              !rdm_read_header_isr(dmx_num, (size_t)dmx_head, &temp_header)) {
            const bool expected_dub = driver->is_controller &&
                driver->controller_owner != NULL &&
                driver->dmx.last_controller_pid == RDM_PID_DISC_UNIQUE_BRANCH &&
                driver->controller_tx_done_observed_us > 0 &&
                driver->rx_start_observed_us >= driver->controller_tx_done_observed_us;
            if (!expected_dub) {
              // Preserve the old discard policy outside a DUB transaction.
              uint8_t active_index = driver->rx_active_index;
              if (active_index != DMX_RX_POOL_INVALID_INDEX) {
                dmx_rx_pool_abort_active_isr(&driver->rx_pool, active_index);
                driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
              }
            }
            if (expected_dub) {
              /* Recognizable malformed DUB data is evidence of activity,
               * not a valid UID and not proof of an electrical collision.
               * Publish once via the usual RDM error/READY path. */
              err = DMX_ERR_IMPROPER_SLOT;
              packet_is_complete = true;
              break;
            }
            rdm_type = RDM_TYPE_IS_NOT_RDM;
            continue;
          }
          driver->dmx.last_responder_pid = RDM_PID_DISC_UNIQUE_BRANCH;
          driver->dmx.responder_sent_last = true;
          packet_is_complete = true;
          break;
        } else if (rdm_type != RDM_TYPE_IS_NOT_RDM) {
          // Parse a standard RDM packet
          uint8_t msg_len;
          if (dmx_head < sizeof(rdm_header_t) + 2) {
            packet_is_complete = false;
            break;
          } else if (driver->rx_staging_data[1] != RDM_SUB_SC ||
                     !rdm_cc_is_valid(driver->rx_staging_data[20]) ||
                     (msg_len = driver->rx_staging_data[2]) < sizeof(rdm_header_t)) {
            rdm_type = RDM_TYPE_IS_NOT_RDM;
            // Abort active pool buffer if one is reserved
            uint8_t active_index = driver->rx_active_index;
            if (active_index != DMX_RX_POOL_INVALID_INDEX) {
              dmx_rx_pool_abort_active_isr(&driver->rx_pool, active_index);
              driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
            }
            continue;
          } else if (dmx_head < msg_len + 2) {
            packet_is_complete = false;
            break;
          } else {
            rdm_header_t temp_header;
            taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
            const bool valid_header =
                rdm_read_header_isr(dmx_num, (size_t)dmx_head, &temp_header);
            taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
            // Staging is ISR-private. The shared capture can still end
            // while decoding, through TX commit or task-side turnaround.
            if (driver->dmx.status == DMX_STATUS_SENDING ||
                driver->dmx.progress != DMX_PROGRESS_IN_DATA ||
                driver->dmx.head != dmx_head) {
              break;
            }
            if (!valid_header) {
              rdm_type = RDM_TYPE_IS_NOT_RDM;
              // Abort active pool buffer if one is reserved
              uint8_t active_index = driver->rx_active_index;
              if (active_index != DMX_RX_POOL_INVALID_INDEX) {
                dmx_rx_pool_abort_active_isr(&driver->rx_pool, active_index);
                driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
              }
              continue;
            } else {
              bool responder_sent_last;
              const rdm_cc_t cc = driver->rx_staging_data[20];
              const rdm_pid_t *pid = (rdm_pid_t *)&driver->rx_staging_data[21];
              const rdm_uid_t *uid_ptr = (rdm_uid_t *)&driver->rx_staging_data[3];
              const rdm_uid_t dest_uid = {
                  .man_id = bswap16(uid_ptr->man_id),
                  .dev_id = bswap32(uid_ptr->dev_id)};

              if (!rdm_cc_is_request(cc)) {
                rdm_type = RDM_TYPE_IS_RESPONSE;
                responder_sent_last = true;
              } else if (rdm_uid_is_broadcast(&dest_uid)) {
                rdm_type = RDM_TYPE_IS_BROADCAST;
                responder_sent_last = false;
              } else {
                rdm_type = RDM_TYPE_IS_REQUEST;
                responder_sent_last = false;
              }

              if (!responder_sent_last) {
                driver->dmx.controller_eop_timestamp = now;
                driver->rx_request_observed_us = now;
                driver->dmx.last_controller_pid = bswap16(*pid);
              } else {
                driver->dmx.last_responder_pid = bswap16(*pid);
              }

              driver->dmx.responder_sent_last = responder_sent_last;
              packet_is_complete = true;
              break;
            }
          }
        } else {
          // Parse a standard DMX packet
          // TODO: verify that a data collision hasn't happened
          driver->dmx.last_controller_pid = 0;
          driver->dmx.responder_sent_last = false;
          /* A BREAK-armed, non-RDM frame has no further legal data slots at
           * capacity. No size learning or short-idle heuristic. A malformed
           * RDM prefix falling back here is not a DMX frame. A DUB window
           * armed without BREAK has IDLE status, not RECEIVING. */
          dmx_full_frame = dmx_head == DMX_PACKET_SIZE_MAX &&
              driver->dmx.status == DMX_STATUS_RECEIVING &&
              !dmx_rx_capture_is_rdm(driver->rx_staging_data[0]);
          packet_is_complete = dmx_full_frame;
          break;
        }
      }

      if (!packet_is_complete) {
        taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
        continue;
      }
      if (controller_response_complete) {
        /* Couple the deadline observation to the READY publication below.
         * The earlier sample is retained only for the BREAK floor. */
        completion_observed_us = dmx_timer_get_micros_since_boot();
      }
      // Publish to pool if buffer is active, else keep in fallback buffer
      BaseType_t rx_frame_published = pdFALSE;
      BaseType_t rdm_ready_signaled = pdFALSE;

      rx_index = driver->rx_active_index;
      uint8_t start_code = driver->rx_staging_data[0];

      if (rx_index != DMX_RX_POOL_INVALID_INDEX) {
        // The buffer kind was selected from the first captured start code.
        // Publication still validates the start code against that kind.

        dmx_rx_frame_metadata_t metadata;
        metadata.size = dmx_head;
        metadata.start_code = start_code;
        metadata.error = err;
        /* ISR observation time, not an exact wire-level EOP timestamp. */
        metadata.start_observed_us = driver->rx_start_observed_us;
        metadata.completion_observed_us = completion_observed_us;
        metadata.dropped_before = 0;

        if (dmx_rx_pool_publish_isr(&driver->rx_pool, rx_index, &metadata)) {
          rx_frame_published = pdTRUE;
          if (start_code == RDM_SC || start_code == RDM_PREAMBLE ||
              start_code == RDM_DELIMITER) {
            /* The READY token and completion observation become visible
             * together under the port lock, including at a deadline edge. */
            rdm_ready_signaled = xSemaphoreGiveFromISR(driver->rx_rdm_ready,
                                                       &task_awoken);
          }
          if (err == DMX_OK && (rdm_type == RDM_TYPE_IS_REQUEST ||
                                rdm_type == RDM_TYPE_IS_BROADCAST)) {
            driver->rx_request_sequence =
                driver->rx_pool.buffers[rx_index].metadata.sequence;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
            driver->trace.published_seq = driver->rx_request_sequence;
            driver->trace.published_us = dmx_timer_get_micros_since_boot();
#endif
          }
        } else {
          // If publish fails, the buffer was consumed and freed.
          rx_index = DMX_RX_POOL_INVALID_INDEX;
        }
      }

      // Set driver flags and notify task
      if (dmx_full_frame) {
        // Same learned slot count as BREAK publication (excluding start code).
        driver->dmx.size = dmx_head - 1;
        driver->rx_dmx_at_capacity = true;
      }
      driver->dmx.err = err;
      driver->dmx.progress = DMX_PROGRESS_COMPLETE;
      driver->dmx.status = DMX_STATUS_IDLE;
      driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
      if (driver->task_waiting) {
        xTaskNotifyFromISR(driver->task_waiting, err, eSetValueWithOverwrite,
                           &task_awoken);
      }
      taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));

      // Wake the RX consumer after the completed frame is available.
      if (rx_frame_published) {
        const bool rdm_frame = start_code == RDM_SC ||
            start_code == RDM_PREAMBLE || start_code == RDM_DELIMITER;
        const BaseType_t signaled = rdm_frame ? rdm_ready_signaled :
            xSemaphoreGiveFromISR(driver->rx_dmx_ready, &task_awoken);
        if (signaled == pdTRUE) {
          xSemaphoreGiveFromISR(driver->rx_mixed_ready, &task_awoken);
          if (rdm_frame) {
            xSemaphoreGiveFromISR(driver->rx_request_ready, &task_awoken);
          }
        }
        if (!rdm_frame && signaled == pdTRUE) {
          /* Capture callback under lock; invoke only after unlock. */
          taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
          dmx_rx_ready_callback_t callback =
              driver->is_enabled ? driver->rx_ready_callback : NULL;
          void *callback_context = driver->rx_ready_context;
          taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
          if (callback != NULL) {
            callback(dmx_num, callback_context, &task_awoken);
          }
        }
      }
    }

    // DMX Transmit #####################################################
    else if (intr_flags & DMX_INTR_TX_DATA) {
      taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      if (driver->dmx.status != DMX_STATUS_SENDING) {
        dmx_uart_clear_interrupt(dmx_num, DMX_INTR_TX_DATA);
        taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
        continue;
      }
      // Write data to the UART and clear the interrupt
      int write_len = driver->dmx.size - driver->dmx.head;
      dmx_uart_write_txfifo(dmx_num, &driver->dmx.data[driver->dmx.head],
                            &write_len);
      driver->dmx.head += write_len;
      dmx_uart_clear_interrupt(dmx_num, DMX_INTR_TX_DATA);

      // Allow FIFO to empty when done writing data
      if (driver->dmx.head == driver->dmx.size) {
        dmx_uart_disable_interrupt(dmx_num, DMX_INTR_TX_DATA);
      }
      taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
    } else if (intr_flags & DMX_INTR_TX_DONE) {
      // Disable write interrupts and clear the interrupt
      dmx_uart_disable_interrupt(dmx_num, DMX_INTR_TX_ALL);
      dmx_uart_clear_interrupt(dmx_num, DMX_INTR_TX_DONE);

      // Complete bus turnaround before publishing TX completion.
      taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
      if (driver->tx_failed &&
          driver->dmx.status != DMX_STATUS_SENDING) {
        taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
        continue;
      }
      driver->rx_dmx_at_capacity = false;
      if (driver->is_controller) {
        driver->dmx.controller_eop_timestamp = now;
      }
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
      if (!driver->is_controller && driver->trace.tx_commit_us &&
          !driver->trace.tx_done_us) {
        driver->trace.tx_done_us = now;
      }
#endif

      const bool expects_response =
          driver->is_controller && driver->dmx.last_controller_pid != 0 &&
          (!driver->dmx.last_request_was_broadcast ||
           driver->dmx.last_controller_pid == RDM_PID_DISC_UNIQUE_BRANCH);
      driver->controller_rx_window = expects_response;
      driver->controller_rx_is_discovery = expects_response &&
          driver->dmx.last_controller_pid == RDM_PID_DISC_UNIQUE_BRANCH;
      driver->controller_rx_complete = false;
      driver->controller_rx_started = false;
      if (driver->controller_rx_is_discovery) {
        const int64_t guard = RDM_TIMING_CONTROLLER_DISCOVERY_TO_REQUEST_MIN;
        const int64_t floor = now > INT64_MAX - guard ? INT64_MAX : now + guard;
        if (driver->dmx.next_controller_break_us < floor)
          driver->dmx.next_controller_break_us = floor;
      }

      if (!driver->is_controller || expects_response) {
        /* Exclude frames reserved before physical TX completion. */
        if (expects_response) {
          driver->controller_rx_sequence_min = driver->rx_pool.next_sequence;
          driver->controller_tx_done_observed_us = now;
          driver->controller_start_observed_us = 0;
          driver->controller_dub_start_observed_us = 0;
        }
        driver->rx_start_observed_us = 0;
        int progress;
        if (expects_response &&
            driver->dmx.last_controller_pid == RDM_PID_DISC_UNIQUE_BRANCH) {
          uint8_t active_index = driver->rx_active_index;
          if (active_index != DMX_RX_POOL_INVALID_INDEX) {
            dmx_rx_pool_abort_active_isr(&driver->rx_pool, active_index);
          }

          /* A discovery response has no BREAK. Arm capture, but do not reserve
           * or count a dropped frame unless actual response bytes arrive. */
          driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
          progress = DMX_PROGRESS_IN_DATA;
          driver->dmx.head = 0;
        } else {
          progress = DMX_PROGRESS_STALE;
          driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
        }

        // Release the physical bus before waking any waiting task.
        dmx_uart_rxfifo_reset(dmx_num);
        dmx_uart_set_rts(dmx_num, 1);
        driver->dmx.progress = progress;
      } else {
        driver->dmx.progress = DMX_PROGRESS_COMPLETE;
      }
      driver->dmx.status = DMX_STATUS_IDLE;
#ifdef DMX_HAS_AUTO_TX
      dmx_auto_done_locked(driver, now);
#endif
      if (driver->task_waiting) {
        xTaskNotifyFromISR(driver->task_waiting, DMX_OK, eNoAction,
                           &task_awoken);
      }
      taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
    }
  }

  taskENTER_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));
  driver->uart_isr_active = false;
  taskEXIT_CRITICAL_ISR(DMX_SPINLOCK(dmx_num));

  if (task_awoken) portYIELD_FROM_ISR();
}

bool dmx_uart_init(dmx_port_t dmx_num, void *isr_context, int isr_flags) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];

  if (uart->peripheral_enabled || uart->clock_source_acquired) {
    return false;
  }

  uart->isr_handle = NULL;

  printf("DMX_UART INIT: port=%d, baudrate=%lu\n", (int)dmx_num,
         (unsigned long)DMX_BAUD_RATE);

#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
  if (uart->is_lp) {
    const int lp_num = uart->num - SOC_UART_HP_NUM;

    // Keep clock-tree calls and failure returns outside the RCC lock.
    PERIPH_RCC_ATOMIC() {
      lp_uart_ll_enable_bus_clock(lp_num, true);
      lp_uart_ll_set_source_clk(
          uart->dev, (soc_periph_lp_uart_clk_src_t)LP_UART_SCLK_DEFAULT);
    }

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    if (esp_clk_tree_enable_src(
            (soc_module_clk_t)LP_UART_SCLK_DEFAULT, true) != ESP_OK) {
      PERIPH_RCC_ATOMIC() {
        lp_uart_ll_enable_bus_clock(lp_num, false);
      }
      return false;
    }
    uart->clock_source_acquired = true;
#endif

    PERIPH_RCC_ATOMIC() {
      lp_uart_ll_reset_register(lp_num);
    }

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    lp_uart_ll_sclk_enable(lp_num);
#endif
  } else
#endif
  {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    PERIPH_RCC_ATOMIC() {
      uart_ll_enable_bus_clock((uart_port_t)uart->num, true);
      uart_ll_reset_register((uart_port_t)uart->num);
    }
#if CONFIG_IDF_TARGET_ESP32P4
    PERIPH_RCC_ATOMIC() {
      uart_ll_set_sclk(uart->dev, UART_SCLK_DEFAULT);
      uart_ll_sclk_enable(uart->dev);
    }
#else
    uart_ll_set_sclk(uart->dev, UART_SCLK_DEFAULT);
    uart_ll_sclk_enable(uart->dev);
#endif
#else
    periph_module_enable((periph_module_t)(dmx_num + 1));
    if (dmx_num != 0) {
#if SOC_UART_REQUIRE_CORE_RESET
      uart_ll_set_reset_core(uart->dev, true);
      periph_module_enable((periph_module_t)(dmx_num + 1));
      uart_ll_set_reset_core(uart->dev, false);
#else
      periph_module_enable((periph_module_t)(dmx_num + 1));
#endif
    }
#endif
  }

  uart->peripheral_enabled = true;

  uint32_t sclk_freq = 0;
  if (!dmx_uart_set_baud_rate_hw(uart, DMX_BAUD_RATE, &sclk_freq)) {
    printf("ERROR: Could not configure UART clock or baud rate\n");
    dmx_uart_deinit(dmx_num);
    return false;
  }
  printf("UART clock: %lu Hz\n", (unsigned long)sclk_freq);

  uart_ll_set_mode(uart->dev, UART_MODE_UART);
  uart_ll_set_parity(uart->dev, UART_PARITY_DISABLE);
  uart_ll_set_data_bit_num(uart->dev, UART_DATA_8_BITS);
  uart_ll_set_stop_bits(uart->dev, UART_STOP_BITS_2);

  uint32_t actual_baud = uart_ll_get_baudrate(uart->dev, sclk_freq);

  uart_word_length_t data_bits;
  uart_stop_bits_t stop_bits;
  uart_parity_t parity;

  uart_ll_get_data_bit_num(uart->dev, &data_bits);
  uart_ll_get_stop_bits(uart->dev, &stop_bits);
  uart_ll_get_parity(uart->dev, &parity);

  printf("UART CONFIG CHECK:\n");
  printf("  baud rate = %lu\n", (unsigned long)actual_baud);
  printf("  data bits = %d\n", (int)data_bits);
  printf("  stop bits = %d\n", (int)stop_bits);
  printf("  parity    = %d\n", (int)parity);

  uart_ll_tx_break(uart->dev, 0);
  uart_ll_set_tx_idle_num(uart->dev, 0);
  uart_ll_set_hw_flow_ctrl(uart->dev, UART_HW_FLOWCTRL_DISABLE, 0);
  uart_ll_set_txfifo_empty_thr(uart->dev, DMX_UART_EMPTY_DEFAULT);
  uart_ll_set_rxfifo_full_thr(uart->dev, DMX_UART_FULL_DEFAULT);

  dmx_uart_rxfifo_reset(dmx_num);
  dmx_uart_txfifo_reset(dmx_num);
  dmx_uart_disable_interrupt(dmx_num, UART_LL_INTR_MASK);
  dmx_uart_clear_interrupt(dmx_num, UART_LL_INTR_MASK);

  esp_err_t err = esp_intr_alloc(
      uart_periph_signal[dmx_num].irq,
      isr_flags,
      dmx_uart_isr,
      isr_context,
      &uart->isr_handle);

  if (err != ESP_OK) {
    uart->isr_handle = NULL;
    printf("ERROR: Could not allocate UART interrupt: %s\n",
           esp_err_to_name(err));
    dmx_uart_deinit(dmx_num);
    return false;
  }

  return true;
}

bool dmx_uart_isr_quiesce(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];

  if (uart->isr_handle != NULL) {
    // Mask and clear peripheral sources first, then free the interrupt handle.
    // In IDF 5.3.2 esp_intr_free() dispatches removal to the owning CPU and
    // waits for that call to finish. Since an ISR runs on that CPU, its
    // successful return is the quiescence boundary for this callback.
    dmx_uart_disable_interrupt(dmx_num, UART_LL_INTR_MASK);
    dmx_uart_clear_interrupt(dmx_num, UART_LL_INTR_MASK);
    if (esp_intr_free(uart->isr_handle) != ESP_OK) {
      return false;
    }
    uart->isr_handle = NULL;
  }
  return true;
}

bool dmx_uart_deinit(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];

  if (!dmx_uart_isr_quiesce(dmx_num)) {
    return false;
  }

  bool success = true;

  if (uart->peripheral_enabled && uart->num != 0) {
#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
    if (uart->is_lp) {
      const int lp_num = uart->num - SOC_UART_HP_NUM;

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
      lp_uart_ll_sclk_disable(lp_num);
#endif
      PERIPH_RCC_ATOMIC() {
        lp_uart_ll_enable_bus_clock(lp_num, false);
      }
    } else
#endif
    {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#if CONFIG_IDF_TARGET_ESP32P4
      PERIPH_RCC_ATOMIC() {
        uart_ll_sclk_disable(uart->dev);
      }
#else
      uart_ll_sclk_disable(uart->dev);
#endif
      PERIPH_RCC_ATOMIC() {
        uart_ll_enable_bus_clock((uart_port_t)uart->num, false);
      }
#else
      periph_module_disable((periph_module_t)(uart->num + 1));
#endif
    }
  }

#if defined(SOC_UART_LP_NUM) && SOC_UART_LP_NUM > 0
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  if (uart->clock_source_acquired) {
    if (esp_clk_tree_enable_src((soc_module_clk_t)LP_UART_SCLK_DEFAULT, false) == ESP_OK) {
      uart->clock_source_acquired = false;
    } else {
      success = false;
    }
  }
#endif
#endif

  uart->peripheral_enabled = false;
  return success;
}

bool dmx_uart_set_pin(dmx_port_t dmx_num, int tx, int rx, int rts) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];

  esp_err_t err = uart_set_pin(uart->num, tx, rx, rts, -1);
  return err == ESP_OK;
}

uint32_t dmx_uart_get_baud_rate(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uint32_t sclk_freq;
  if (!dmx_uart_get_sclk_freq(uart, &sclk_freq)) return 0;
  return uart_ll_get_baudrate(uart->dev, sclk_freq);
}

void dmx_uart_set_baud_rate(dmx_port_t dmx_num, uint32_t baud_rate) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uint32_t sclk_freq;
  (void)dmx_uart_set_baud_rate_hw(uart, baud_rate, &sclk_freq);
}

void DMX_ISR_ATTR dmx_uart_invert_tx(dmx_port_t dmx_num, int invert) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
#if CONFIG_IDF_TARGET_ESP32C6 || CONFIG_IDF_TARGET_ESP32H2 || \
    CONFIG_IDF_TARGET_ESP32P4 || CONFIG_IDF_TARGET_ESP32C5 || \
    CONFIG_IDF_TARGET_ESP32C61
  uart->dev->conf0_sync.txd_inv = invert;
  uart_ll_update(uart->dev);
#else
  uart->dev->conf0.txd_inv = invert;
#endif
}

int dmx_uart_get_rts(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
#if CONFIG_IDF_TARGET_ESP32C6 || CONFIG_IDF_TARGET_ESP32H2 || \
    CONFIG_IDF_TARGET_ESP32P4 || CONFIG_IDF_TARGET_ESP32C5 || \
    CONFIG_IDF_TARGET_ESP32C61
  return uart->dev->conf0_sync.sw_rts;
#else
  return uart->dev->conf0.sw_rts;
#endif
}

int DMX_ISR_ATTR dmx_uart_get_interrupt_status(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  return uart_ll_get_intsts_mask(uart->dev);
}

void DMX_ISR_ATTR dmx_uart_enable_interrupt(dmx_port_t dmx_num, int mask) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uart_ll_ena_intr_mask(uart->dev, mask);
}

void DMX_ISR_ATTR dmx_uart_disable_interrupt(dmx_port_t dmx_num, int mask) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uart_ll_disable_intr_mask(uart->dev, mask);
}

void DMX_ISR_ATTR dmx_uart_clear_interrupt(dmx_port_t dmx_num, int mask) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uart_ll_clr_intsts_mask(uart->dev, mask);
}

uint32_t DMX_ISR_ATTR dmx_uart_get_rxfifo_len(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  return uart_ll_get_rxfifo_len(uart->dev);
}

void DMX_ISR_ATTR dmx_uart_read_rxfifo(dmx_port_t dmx_num, uint8_t *buf,
                                       int *size) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  const int rxfifo_len = uart_ll_get_rxfifo_len(uart->dev);
  if (*size > rxfifo_len) {
    *size = rxfifo_len;
  }
  uart_ll_read_rxfifo(uart->dev, buf, *size);
}

void DMX_ISR_ATTR dmx_uart_set_rts(dmx_port_t dmx_num, int set) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uart_ll_set_rts_active_level(uart->dev, set);
}

void DMX_ISR_ATTR dmx_uart_rxfifo_reset(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uart_ll_rxfifo_rst(uart->dev);
}

uint32_t DMX_ISR_ATTR dmx_uart_get_txfifo_len(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  return uart_ll_get_txfifo_len(uart->dev);
}

void DMX_ISR_ATTR dmx_uart_write_txfifo(dmx_port_t dmx_num, const void *buf,
                                        int *size) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  const int txfifo_len = uart_ll_get_txfifo_len(uart->dev);
  if (*size > txfifo_len) *size = txfifo_len;
  uart_ll_write_txfifo(uart->dev, (uint8_t *)buf, *size);
}

void DMX_ISR_ATTR dmx_uart_txfifo_reset(dmx_port_t dmx_num) {
  struct dmx_uart_t *uart = &dmx_uart_context[dmx_num];
  uart_ll_txfifo_rst(uart->dev);
}
