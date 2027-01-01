#include "rdm/responder.h"

#include <string.h>

#include "dmx/hal/include/timer.h"
#include "dmx/hal/include/uart.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/types.h"
#include "rdm/include/uid.h"
#include "rdm/lease_access.h"
#include "rdm/responder/include/queue_internal.h"

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
/* Single writer under the responder mutex. Only publication and one-record
 * reads share the port spinlock. Capture the result before warning output. */
static void trace_publish(dmx_port_t port, dmx_driver_t *driver,
                          rdm_response_trace_t *record, const char *outcome) {
  record->result_us = dmx_timer_get_micros_since_boot();
  record->outcome = outcome;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  if (record->attempt_us && driver->trace.tx_commit_us) {
    record->tx_commit_us = driver->trace.tx_commit_us;
    record->tx_done_us = driver->trace.tx_done_us;
  }
  if (record->attempt_us) {
    record->previous_tx_begin_us = driver->trace.previous_tx_begin_us;
    record->previous_tx_end_us = driver->trace.previous_tx_end_us;
    record->started_us = driver->trace.started_us;
    record->timer_entry_us = driver->trace.timer_entry_us;
    record->timer_arm_us = driver->trace.timer_arm_us;
    record->timer_isr_us = driver->trace.timer_isr_us;
    record->timer_resume_us = driver->trace.timer_resume_us;
    record->gate_us = driver->trace.gate_us;
    record->deadline_gate = driver->trace.deadline_gate;
  }
  record->waited = record->timer_arm_us != 0;
  record->started = record->started_us != 0;
  if (record->request_us) record->valid |= 1u << 0;
  if (record->pending_us) record->valid |= 1u << 1;
  if (record->publication_us) record->valid |= 1u << 2;
  if (record->ready_us) record->valid |= 1u << 3;
  if (record->rx_try_us) record->valid |= 1u << 4;
  if (record->rx_taken_us) record->valid |= 1u << 5;
  if (record->driver_try_us) record->valid |= 1u << 6;
  if (record->driver_taken_us) record->valid |= 1u << 7;
  if (record->dispatch_us) record->valid |= 1u << 8;
  if (record->handler_begin_us) record->valid |= 1u << 9;
  if (record->handler_end_us) record->valid |= 1u << 10;
  if (record->attempt_us) record->valid |= 1u << 11;
  if (record->previous_tx_begin_us) record->valid |= 1u << 12;
  if (record->previous_tx_end_us) record->valid |= 1u << 13;
  if (record->timer_arm_us) record->valid |= 1u << 14;
  if (record->started_us) record->valid |= 1u << 15;
  if (record->timer_entry_us) record->valid |= 1u << 16;
  if (record->timer_isr_us) record->valid |= 1u << 17;
  if (record->timer_resume_us) record->valid |= 1u << 18;
  if (record->gate_us) record->valid |= 1u << 19;
  if (record->tx_commit_us) record->valid |= 1u << 20;
  if (record->tx_done_us) record->valid |= 1u << 21;
  if (record->result_us) record->valid |= 1u << 22;
  driver->trace.timer_arm_us = 0;
  driver->trace.tx_commit_us = 0;
  const unsigned capacity = CONFIG_DMX_RDM_TRACE_DEPTH;
  const unsigned slot = (driver->trace.head + driver->trace.count) % capacity;
  driver->trace.records[slot] = *record;
  if (driver->trace.count == capacity) {
    driver->trace.head = (driver->trace.head + 1u) % capacity;
    if (driver->trace.overwritten != UINT32_MAX) ++driver->trace.overwritten;
  } else {
    ++driver->trace.count;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
}

bool rdm_response_trace_pop(dmx_port_t dmx_num, rdm_response_trace_t *out,
                            uint32_t *overwritten) {
  if (!out || (unsigned)dmx_num >= DMX_NUM_MAX) return false;
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  dmx_driver_t *driver = dmx_driver[dmx_num];
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const bool available = driver->trace.count != 0;
  if (available) {
    *out = driver->trace.records[driver->trace.head];
    driver->trace.head = (driver->trace.head + 1u) % CONFIG_DMX_RDM_TRACE_DEPTH;
    --driver->trace.count;
  }
  const uint32_t lost = driver->trace.overwritten;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  if (overwritten) *overwritten = lost;
  return available;
}
#endif

/**
 * @brief Implementation of RDM response sending with explicit lease support.
 *
 * This function contains the core logic for sending RDM responses. It is called
 * by both rdm_send_response() (via NULL lease) and rdm_send_response_with_lease()
 * (via explicit lease or NULL).
 */
static bool DMX_RDM_TASK_ATTR __attribute__((noinline)) rdm_send_response_with_lease(dmx_port_t dmx_num, const dmx_rx_lease_t *lease) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  const int64_t driver_try = dmx_timer_get_micros_since_boot();
#endif
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  const int64_t driver_taken = dmx_timer_get_micros_since_boot();
#endif

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const bool controller_active =
      driver->controller_owner != NULL ||
      driver->discovery_owner != NULL;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (controller_active || driver->rx_responder_snapshot != NULL) {
    xSemaphoreGiveRecursive(driver->mux);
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
    /* Prefer the request returned by the legacy receive API.
     * The driver mutex protects the pending lease and its owner.
     * Transfer ownership without acquiring another semaphore token
     * or registering another pool lease.
     */
    if (driver->rx_pending_rdm_valid) {
      if (driver->rx_pending_rdm_owner !=
          xTaskGetCurrentTaskHandle()) {
        xSemaphoreGiveRecursive(driver->mux);
        return false;
      }

      local_lease = driver->rx_pending_rdm_lease;
      if (!local_lease.valid || local_lease.owner != NULL ||
          local_lease.data != driver->rx_pending_rdm_data ||
          local_lease.kind != DMX_RX_FRAME_KIND_RDM ||
          local_lease.metadata.size == 0 ||
          local_lease.metadata.size > sizeof(driver->rx_pending_rdm_data)) {
        xSemaphoreGiveRecursive(driver->mux);
        return false;
      }
      dmx_pending_rdm_release(dmx_num, driver);
      driver->rx_responder_snapshot = &local_lease;
    } else {
      /* No matching receive: never substitute a different queued request. */
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }

    current_lease = &local_lease;
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    driver->rx_current_rdm_lease = local_lease;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    should_release = driver->rx_responder_snapshot == NULL;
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
    driver->rx_responder_snapshot = current_lease;
    should_release = false;
  }

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  rdm_response_trace_t sample = {
      .driver_try_us = driver_try,
      .driver_taken_us = driver_taken,
      .sequence = current_lease->metadata.sequence,
      .request_us = current_lease->metadata.completion_observed_us,
      .pending_us = lease == NULL ? driver->trace.pending_us : 0,
      .dispatch_us = dmx_timer_get_micros_since_boot(),
  };
#endif
 #if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  if (!lease && sample.sequence == driver->trace.snapshot_seq) {
    sample.rx_try_us = driver->trace.rx_try_us;
    sample.rx_taken_us = driver->trace.rx_taken_us;
    sample.ready_us = driver->trace.ready_us;
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    if (sample.sequence == driver->trace.published_seq)
      sample.publication_us = driver->trace.published_us;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  } else {
    sample.pending_us = 0;
  }
#endif
  // Get the RDM header information and update miscellaneous RDM driver fields
  bool is_rdm;
  rdm_header_t header = {0};
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const bool current_request =
      dmx_rdm_request_is_current_locked(driver, current_lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  is_rdm = current_lease->metadata.error == DMX_OK &&
      rdm_read_header_with_lease(dmx_num, current_lease, &header) &&
      rdm_cc_is_valid(header.cc) && rdm_cc_is_request(header.cc);

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  const bool valid_request = is_rdm;
  sample.pid = header.pid;
  sample.cc = header.cc;
  sample.tn = header.tn;
  sample.sub_device = header.sub_device;
  const char *skip = "stale-request";
#endif
  const bool answerless = is_rdm && dmx_rdm_is_answerless_broadcast(&header);
  if (is_rdm) {
    if (answerless) {
      is_rdm = dmx_rdm_answerless_is_eligible(driver, current_lease, &header);
    } else {
      /* Do not extend the TX deadline or authorize stale unicast/DUB. A
       * BREAK could have arrived while parsing the leased header. */
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      is_rdm = current_request &&
          dmx_rdm_request_is_current_locked(driver, current_lease);
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
      if (is_rdm && !dmx_rdm_request_is_recent(current_lease)) {
        is_rdm = false;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
        skip = "response-deadline";
        sample.deadline_gate = 1;
        sample.gate_us = dmx_timer_get_micros_since_boot();
#endif
      }
    }
  }
  const rdm_uid_t *this_uid = &driver->uid;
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
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    if (valid_request && !answerless && !is_rdm &&
        rdm_uid_is_target(this_uid, &header.dest_uid))
      trace_publish(dmx_num, driver, &sample, skip);
#endif
    // Release the lease if we acquired one
    if (should_release) {
      dmx_pool_release_lease(dmx_num, &local_lease);
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    } else {
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    }
    driver->rx_responder_snapshot = NULL;
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  /* Claim once before calling application handlers. A repeated explicit
   * lease or an older sequence cannot replay a state-changing broadcast.
   * Do not clear the current TX identity of a newer queued request. */
  if (answerless) {
    driver->rx_answerless_sequence_consumed = current_lease->metadata.sequence;
  }

  // E1.20-2010 6.3.2: another targeted command aborts overflow.
  // Source UID + port identify the controller; sub-device is part of the key.
  // TN is echoed by each response, not used as a continuation index.
  driver->rdm.supported.staged = false;
  if ((header.pid != RDM_PID_SUPPORTED_PARAMETERS &&
       header.pid != RDM_PID_SUPPORTED_PARAMETERS_ENHANCED) ||
      driver->rdm.supported.pid != header.pid ||
      header.cc != RDM_CC_GET_COMMAND || header.pdl != 0 ||
      header.sub_device >= RDM_SUB_DEVICE_MAX || answerless ||
      !rdm_uid_is_eq(&driver->rdm.supported.source, &header.src_uid) ||
      !rdm_uid_is_eq(&driver->rdm.supported.destination, &header.dest_uid) ||
      driver->rdm.supported.port_id != header.port_id ||
      driver->rdm.supported.sub_device != header.sub_device) {
    driver->rdm.supported.next = 0;
  }
  driver->rdm.supported.pid = header.pid;
  driver->rdm.supported.source = header.src_uid;
  driver->rdm.supported.destination = header.dest_uid;
  driver->rdm.supported.port_id = header.port_id;
  driver->rdm.supported.sub_device = header.sub_device;

  // Update PID of the last request to target this device
  driver->dmx.last_request_pid = header.pid;

  const bool discovery = header.cc == RDM_CC_DISC_COMMAND;
  const bool dub = discovery && header.pid == RDM_PID_DISC_UNIQUE_BRANCH;
  const bool reject_discovery = discovery &&
      (header.sub_device != RDM_SUB_DEVICE_ROOT ||
       (dub && (!rdm_uid_is_eq(&header.dest_uid, &RDM_UID_BROADCAST_ALL) ||
                header.pdl != 12)) ||
       ((header.pid == RDM_PID_DISC_MUTE || header.pid == RDM_PID_DISC_UN_MUTE) &&
        header.pdl != 0));

  // Validate request fields before looking up any parameter. ALL is a valid RDM
  // address, but cannot be used as a parameter-table index.
  size_t packet_size;  // Size of the response packet
  if (reject_discovery) {
    // E1.20-2025 6.3/7.5: no DUB NACK; omit optional format NACKs.
    packet_size = 0;
  } else if (header.sub_device >= RDM_SUB_DEVICE_MAX &&
      header.sub_device != RDM_SUB_DEVICE_ALL) {
    packet_size = rdm_write_nack_reason(
        dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  } else if (header.pdl > RDM_PD_SIZE_MAX) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_FORMAT_ERROR);
  } else if ((header.cc == RDM_CC_GET_COMMAND ||
              header.cc == RDM_CC_SET_COMMAND) &&
             (header.message_count & 0x03u)) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_DATA_OUT_OF_RANGE);
  } else if (header.cc == RDM_CC_GET_COMMAND &&
             (header.sub_device == RDM_SUB_DEVICE_ALL ||
              (header.sub_device != RDM_SUB_DEVICE_ROOT &&
               (header.pid == RDM_PID_QUEUED_MESSAGE ||
                header.pid == RDM_PID_PARAMETER_DESCRIPTION)))) {
    // GET requests cannot address all sub-devices, regardless of PID support.
    packet_size =
        rdm_write_nack_reason(dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  } else if (header.sub_device != RDM_SUB_DEVICE_ROOT &&
             header.sub_device != RDM_SUB_DEVICE_ALL &&
             dmx_device_find(driver, header.sub_device) == NULL) {
    // Validate that the subdevice exists for non-root, non-all requests
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  } else if (header.sub_device == RDM_SUB_DEVICE_ALL) {
    packet_size = rdm_set_all_locked(dmx_num, driver, &header, current_lease,
                                     answerless);
  } else {
    const dmx_parameter_t *entry =
        dmx_entry_locked(dmx_device_find(driver, header.sub_device), header.pid);
    const rdm_parameter_definition_t *def = entry ? entry->definition : NULL;
    if (!def && header.sub_device != RDM_SUB_DEVICE_ROOT &&
        (header.pid == RDM_PID_SUPPORTED_PARAMETERS ||
         header.pid == RDM_PID_SUPPORTED_PARAMETERS_ENHANCED ||
         header.pid == RDM_PID_DEVICE_INFO ||
         header.pid == RDM_PID_LANGUAGE_CAPABILITIES)) {
      entry = dmx_entry_locked(&driver->device.root, header.pid);
      def = entry ? entry->definition : NULL;
    }
    uint8_t personality = 0;
    if (def && def->personalities) {
      const dmx_parameter_t *mode =
          dmx_entry_locked(dmx_device_find(driver, header.sub_device), RDM_PID_DMX_PERSONALITY);
      if (mode && mode->data && mode->size) personality = *(const uint8_t *)mode->data;
    }
    if (!rdm_parameter_applies(def, personality)) {
      // Unknown PID or unavailable in the addressed personality
      packet_size = dub ? 0 :
          rdm_write_nack_reason(dmx_num, &header, RDM_NR_UNKNOWN_PID);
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
        rdm_queue_t *const q = driver->rdm.queue;
        if (q && !rdm_uid_is_broadcast(&header.dest_uid) &&
            (header.cc == RDM_CC_GET_COMMAND || header.cc == RDM_CC_SET_COMMAND))
          q->active_request = &header;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
        sample.handler_begin_us = dmx_timer_get_micros_since_boot();
#endif
        // Call the response handler for the parameter, passing the RDM lease
        if (header.cc == RDM_CC_SET_COMMAND) {
          packet_size = def->set.handler(dmx_num, def, &header, current_lease);
        } else {
          // RDM_CC_DISC_COMMAND uses get.handler()
          packet_size = def->get.handler(dmx_num, def, &header, current_lease);
        }

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
        sample.handler_end_us = dmx_timer_get_micros_since_boot();
#endif
        if (q) {
          q->active_request = NULL;
          if (q->provisional &&
              (packet_size != sizeof(q->timer_frame) ||
               memcmp(q->timer_frame, driver->dmx.data, sizeof(q->timer_frame)) != 0)) {
            rdm_timer_finish_locked(q, false);
            packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_HARDWARE_FAULT);
          }
        }
        // Validate the response
        if (header.pid == RDM_PID_DISC_UNIQUE_BRANCH &&
            ((packet_size > 0 && packet_size < 17) || packet_size > 24)) {
          // Invalid RDM_CC_DISC_COMMAND_RESPONSE packet size
          packet_size = 0;  // Silence invalid discovery responses
          rdm_set_boot_loader(dmx_num);
        } else if (packet_size > 257 ||
                   (packet_size == 0 &&
                    header.cc != RDM_CC_DISC_COMMAND &&
                    !rdm_uid_is_broadcast(&header.dest_uid))) {
          // Response size is too large or zero after a non-broadcast request
          packet_size =
              rdm_write_nack_reason(dmx_num, &header, RDM_NR_HARDWARE_FAULT);
          rdm_set_boot_loader(dmx_num);
        }
      }
    }
  }

  // Only a DUB may reply to a broadcast.
  if (rdm_uid_is_broadcast(&header.dest_uid) && !dub) {
    packet_size = 0;
  }

  // Send the RDM response
  bool response_sent = false;
  if (packet_size > 0) {
    /* Clear the lease before dmx_send_num() so it can read the TX header
     * from driver->dmx.data instead of the RX lease */
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    const char *reason = NULL;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    driver->trace.previous_tx_begin_us = 0;
    driver->trace.previous_tx_end_us = 0;
    driver->trace.timer_arm_us = 0;
    driver->trace.started_us = 0;
    driver->trace.timer_entry_us = 0;
    driver->trace.timer_isr_us = 0;
    driver->trace.timer_resume_us = 0;
    driver->trace.gate_us = 0;
    driver->trace.deadline_gate = 0;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    sample.evaluated = true;
    sample.attempt_us = dmx_timer_get_micros_since_boot();
#endif
    const size_t sent = dmx_send_num_with_reason(dmx_num, packet_size, &reason);
    if (sent == packet_size) {
      response_sent = dmx_wait_sent(dmx_num, dmx_ms_to_ticks(23));
      if (!response_sent) reason = "tx-completion-unconfirmed";
    } else if (!reason) {
      reason = "tx-size-mismatch";
    }
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    trace_publish(dmx_num, driver, &sample, response_sent ? "sent" : reason);
#endif
    if (!response_sent) {
      /* Report age at observation, not the exact instant of the TX gate.
       * Subsequent RX can already have replaced the live EOP timestamp. */
      const long long age = (long long)(dmx_timer_get_micros_since_boot() -
          current_lease->metadata.completion_observed_us);
      DMX_WARN("RDM PID 0x%04x cc=0x%02x size=%u reason=%s request_age_us=%lld",
               (unsigned)header.pid, (unsigned)header.cc, (unsigned)packet_size,
               reason, age);
      (void)age;
    }
  }

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  if (!packet_size)
    trace_publish(dmx_num, driver, &sample, answerless ? "answerless" : "no-tx");
#endif
  // Only commit a prepared continuation after confirmed transmission.
  // Failed encoding, TX start or TX completion leaves the previous cursor.
  if (response_sent && driver->rdm.supported.staged) {
    driver->rdm.supported.next = driver->rdm.supported.staged_next;
    driver->rdm.supported.limit = driver->rdm.supported.staged_limit;
  }
  driver->rdm.supported.staged = false;
  if (driver->rdm.queue && driver->rdm.queue->provisional)
    rdm_timer_finish_locked(driver->rdm.queue, response_sent);
  rdm_queue_finish_locked(driver, response_sent);

  // ALL SET handlers may update multiple devices, so there is no single device
  // context for an after-response callback. Skip callbacks for ALL requests.
  // Check both validated request fields before using the parameter API.
  if (!reject_discovery && header.sub_device < RDM_SUB_DEVICE_MAX &&
      header.pdl <= RDM_PD_SIZE_MAX) {
    const dmx_parameter_t *parameter =
        dmx_entry_locked(dmx_device_find(driver, header.sub_device), header.pid);
    if (parameter != NULL && parameter->callback != NULL) {
      rdm_header_t response_header;
      if (!rdm_read_header_from_data(driver->dmx.data, packet_size, &response_header)) {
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
    dmx_pool_release_lease(dmx_num, &local_lease);
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  } else {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    memset(&driver->rx_current_rdm_lease, 0, sizeof(driver->rx_current_rdm_lease));
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }

  /* Consume the request identity even when no response is transmitted.
   * Never invalidate a newer request published during handler processing. */
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  if (dmx_rdm_request_is_current_locked(driver, current_lease)) {
    driver->rx_request_sequence = 0;
    driver->rx_request_observed_us = 0;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  driver->rx_responder_snapshot = NULL;
  xSemaphoreGiveRecursive(driver->mux);
  return response_sent;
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
