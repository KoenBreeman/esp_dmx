#include "rdm/responder.h"

#include <string.h>

#include "dmx/hal/include/timer.h"
#include "dmx/hal/include/uart.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/types.h"
#include "rdm/include/uid.h"

/**
 * @brief Implementation of RDM response sending with explicit lease support.
 *
 * This function contains the core logic for sending RDM responses. It is called
 * by both rdm_send_response() (via NULL lease) and rdm_send_response_with_lease()
 * (via explicit lease or NULL).
 */
bool rdm_send_response_with_lease(dmx_port_t dmx_num, const dmx_rx_lease_t *lease) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }

  /* If no lease was passed in, try to acquire one from the pool.
   * This protects rdm_read_header from reading concurrent ISR writes
   * to driver->dmx.data. Store it in rx_current_rdm_lease for the duration
   * of header and handler processing.
   *
   * If a lease was passed in, use it directly and skip pool acquisition.
   */
  dmx_rx_lease_t local_lease = {0};
  dmx_rx_lease_t *current_lease = (dmx_rx_lease_t *)lease;
  bool should_release = false;

  if (lease == NULL) {
    /*
     * No lease was passed in. Only attempt to acquire an RDM frame
     * when the RX semaphore indicates that a frame is available.
     */
    if (!xSemaphoreTake(driver->rx_ready, 0)) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }

    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    bool has_rdm_in_pool =
        dmx_rx_pool_acquire(&driver->rx_pool, DMX_RX_FRAME_KIND_RDM,
                            &local_lease);
    if (has_rdm_in_pool) {
      current_lease = &local_lease;
      driver->rx_current_rdm_lease = local_lease;
      should_release = true;
    }
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (!has_rdm_in_pool) {
      /*
       * The available frame was not an RDM frame.
       * Return the token so another receiver can consume it.
       */
      xSemaphoreGive(driver->rx_ready);
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }
  } else {
    /* Explicit lease: validate ownership, generation and frame kind. */
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool lease_valid =
        lease->kind == DMX_RX_FRAME_KIND_RDM &&
        dmx_rx_pool_lease_is_valid(&driver->rx_pool, lease);
    if (lease_valid) {
      driver->rx_current_rdm_lease = *lease;
    }
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (!lease_valid) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }

    current_lease = (dmx_rx_lease_t *)lease;
    should_release = false;
  }

  // Get the RDM header information and update miscellaneous RDM driver fields
  bool is_rdm;
  rdm_header_t header = {0};
  is_rdm = rdm_read_header(dmx_num, current_lease, &header);

  if (!rdm_cc_is_valid(header.cc)) {
    is_rdm = false;  // Packet is not RDM if CC is invalid
  }
  const rdm_uid_t *this_uid = rdm_uid_get(dmx_num);
  if (is_rdm) {
    // Packet is an RDM request packet
    if (rdm_uid_is_target(this_uid, &header.dest_uid)) {
      if (header.pid == driver->dmx.last_request_pid) {
        ++driver->dmx.last_request_pid_repeats;
      } else {
        driver->dmx.last_request_pid_repeats = 0;
      }
    }
  }

  // Return early if this packet isn't relevant to this device
  if (!is_rdm || !rdm_uid_is_target(this_uid, &header.dest_uid)) {
    // Release the lease if we acquired one
    if (should_release) {
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      dmx_rx_pool_release(&driver->rx_pool, &local_lease);
      memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    } else {
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    }
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  // Update PID of the last request to target this device
  driver->dmx.last_request_pid = header.pid;

  // Validate request fields before looking up any parameter. ALL is a valid RDM
  // address, but cannot be used as a parameter-table index.
  size_t packet_size;  // Size of the response packet
  if (header.sub_device >= RDM_SUB_DEVICE_MAX &&
      header.sub_device != RDM_SUB_DEVICE_ALL) {
    packet_size = rdm_write_nack_reason(
        dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  } else if (header.pdl >= RDM_PD_SIZE_MAX) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_FORMAT_ERROR);
  } else if (header.sub_device == RDM_SUB_DEVICE_ALL &&
             header.cc == RDM_CC_GET_COMMAND) {
    // GET requests cannot address all sub-devices, regardless of PID support.
    packet_size =
        rdm_write_nack_reason(dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  } else if (header.sub_device != RDM_SUB_DEVICE_ROOT &&
             header.sub_device != RDM_SUB_DEVICE_ALL &&
             !dmx_sub_device_exists(dmx_num, header.sub_device)) {
    // Validate that the subdevice exists for non-root, non-all requests
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  } else {
    // ALL requests use the ROOT definition for PID metadata. Keep header intact
    // so the response handler sees the original ALL sub-device address.
    const rdm_sub_device_t definition_sub_device =
        header.sub_device == RDM_SUB_DEVICE_ALL ? RDM_SUB_DEVICE_ROOT
                                               : header.sub_device;
    const rdm_parameter_definition_t *def =
        rdm_definition_get(dmx_num, definition_sub_device, header.pid);
    if (def == NULL) {
      // Unknown PID
      packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_UNKNOWN_PID);
    } else {
      // Validate the header against definition information
      const rdm_pid_cc_t pid_cc = def->pid_cc;
      if (pid_cc == RDM_CC_DISC && header.cc != RDM_CC_DISC_COMMAND) {
        packet_size = 0;  // Cannot send NACK to RDM_CC_DISC_COMMAND
      } else if ((pid_cc == RDM_CC_GET_SET &&
                  header.cc == RDM_CC_DISC_COMMAND) ||
                 (pid_cc == RDM_CC_GET && header.cc != RDM_CC_GET_COMMAND) ||
                 (pid_cc == RDM_CC_SET && header.cc != RDM_CC_SET_COMMAND)) {
        // Unsupported command class
        packet_size = rdm_write_nack_reason(
            dmx_num, &header, RDM_NR_UNSUPPORTED_COMMAND_CLASS);
      } else {
        // Call the response handler for the parameter, passing the RDM lease
        if (header.cc == RDM_CC_SET_COMMAND) {
          packet_size = def->set.handler(dmx_num, def, &header, current_lease);
        } else {
          // RDM_CC_DISC_COMMAND uses get.handler()
          packet_size = def->get.handler(dmx_num, def, &header, current_lease);
        }

        // Validate the response
        if (header.pid == RDM_PID_DISC_UNIQUE_BRANCH &&
            ((packet_size > 0 && packet_size < 17) || packet_size > 24)) {
          // Invalid RDM_CC_DISC_COMMAND_RESPONSE packet size
          packet_size = 0;  // Silence invalid discovery responses
          rdm_set_boot_loader(dmx_num);
        } else if (packet_size > 255 ||
                   (packet_size == 0 &&
                    !rdm_uid_is_broadcast(&header.dest_uid))) {
          // Response size is too large or zero after a non-broadcast request
          packet_size =
              rdm_write_nack_reason(dmx_num, &header, RDM_NR_HARDWARE_FAULT);
          rdm_set_boot_loader(dmx_num);
        }
      }
    }
  }

  // Do not send a response to non-discovery broadcast packets
  if (rdm_uid_is_broadcast(&header.dest_uid) &&
      header.pid != RDM_PID_DISC_UNIQUE_BRANCH) {
    packet_size = 0;
  }

  // Send the RDM response
  if (packet_size > 0) {
    /* Clear the lease before dmx_send_num() so it can read the TX header
     * from driver->dmx.data instead of the RX lease */
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (!dmx_send_num(dmx_num, packet_size)) {
      rdm_set_boot_loader(dmx_num);
      // Generate information for the warning message if a response wasn't sent
      const int64_t micros_elapsed = dmx_timer_get_micros_since_boot() -
                                     driver->dmx.controller_eop_timestamp;
      const char *cc_str = header.cc == RDM_CC_GET_COMMAND   ? "GET"
                           : header.cc == RDM_CC_SET_COMMAND ? "SET"
                                                             : "DISC";
      DMX_WARN(
          "PID 0x%04x did not send a response (cc: %s, size: %i, time: %lli "
          "us)",
          header.pid, cc_str, packet_size, micros_elapsed);
    } else {
      dmx_wait_sent(dmx_num, dmx_ms_to_ticks(23));
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
      dmx_uart_set_rts(dmx_num, 1);
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    }
  }

  // ALL SET handlers may update multiple devices, so there is no single device
  // context for an after-response callback. Skip callbacks for ALL requests.
  // Check both validated request fields before using the parameter API.
  if (header.sub_device < RDM_SUB_DEVICE_MAX &&
      header.pdl < RDM_PD_SIZE_MAX) {
    const dmx_parameter_t *parameter =
        dmx_parameter_get_entry(dmx_num, header.sub_device, header.pid);
    if (parameter != NULL && parameter->callback != NULL) {
      rdm_header_t response_header;
      /* Use NULL lease for reading the response header - reads from driver->dmx.data
       * which is the TX response. */
      if (!rdm_read_header(dmx_num, NULL, &response_header)) {
        // Set the response header to NULL if an RDM header can't be read
        memset(&response_header, 0, sizeof(response_header));
      }
      parameter->callback(dmx_num, &header, &response_header,
                          parameter->context);
    }
  }

  /* Release the RDM lease if we acquired one from the pool.
   * If the lease was passed in by the caller, they are responsible for its lifecycle.
   */
  if (should_release) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    dmx_rx_pool_release(&driver->rx_pool, &local_lease);
    memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  } else {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }

  xSemaphoreGiveRecursive(driver->mux);
  return (packet_size > 0);
}

/**
 * @brief Backward-compatible wrapper for sending RDM responses.
 *
 * This function maintains the original one-parameter API by calling
 * rdm_send_response_with_lease() with a NULL lease, allowing the
 * function to acquire and manage its own lease from the pool.
 */
bool rdm_send_response(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  return rdm_send_response_with_lease(dmx_num, NULL);
}
