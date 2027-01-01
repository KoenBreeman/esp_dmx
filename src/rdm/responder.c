#include "rdm/responder.h"

#include <string.h>

#include "dmx/hal/include/timer.h"
#include "dmx/hal/include/uart.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/types.h"
#include "rdm/include/uid.h"
#include "rdm/lease_access.h"
#ifdef ESP_DMX_V51_DIAGNOSTICS
#include "rdm/v51/native_diagnostics.h"
#endif
#ifdef ESP_DMX_V51_CONTROLS
#include "rdm/v51/native_controls.h"
#endif
#ifdef ESP_DMX_V51_TAGS
#include "rdm/v51/native_tags_internal.h"
#endif
#include "rdm/responder/include/queue_internal.h"
#if defined(ESP_DMX_V51_HIRES) || defined(ESP_DMX_V51_UNICODE)
#include "rdm/v51/native_session.h"
#ifdef ESP_DMX_V51_UNICODE
#include "rdm/v51/rdm_v51_wire.h"
#endif
#endif
#ifdef ESP_DMX_V51_CHANNEL
#include "rdm/v51/native_channel.h"
#endif
#ifdef ESP_DMX_V54_NATIVE_INVENTORY
#include "rdm/v54/native_inventory.h"
#endif
#ifdef ESP_DMX_V54_NATIVE_PROPERTIES
#include "rdm/v54/native_properties.h"
#endif
#ifdef ESP_DMX_V54_NATIVE_POLICY
#include "rdm/v54/native_policy.h"
#endif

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
static bool rdm_send_response_with_lease(dmx_port_t dmx_num, const dmx_rx_lease_t *lease) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }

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
      .sequence = current_lease->metadata.sequence,
      .request_us = current_lease->metadata.completion_observed_us,
      .pending_us = lease == NULL ? driver->trace.pending_us : 0,
      .dispatch_us = dmx_timer_get_micros_since_boot(),
  };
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
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
      if (is_rdm) skip = "response-deadline";
#endif
      is_rdm = is_rdm && dmx_rdm_request_is_recent(current_lease);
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
#ifdef ESP_DMX_V51_STATUS
  const bool v51_status_request = (header.pid == RDM_PID_STATUS_MESSAGE ||
      header.pid == RDM_PID_QUEUED_MESSAGE) && rdm_v51_status_enabled_locked(driver);
#endif
#ifdef ESP_DMX_V51_PML
  const bool v51_pml_request = header.pid == 0x0053u;
#endif
#ifdef ESP_DMX_V51_PACKED
  const bool v51_packed_request = header.pid == 0x0058u || header.pid == 0x0059u;
#endif
#ifdef ESP_DMX_V51_DIAGNOSTICS
  const bool v51_test_data_request=header.pid==0x0016u;
#endif
#ifdef ESP_DMX_V54_NATIVE_INVENTORY
  const bool v54_list_request = (header.pid == 0x0900u || header.pid == 0x090bu) &&
      rdm_v54_inventory_enabled_locked(driver, header.pid);
#endif
  if ((header.pid != RDM_PID_SUPPORTED_PARAMETERS
#ifdef ESP_DMX_V54_NATIVE_INVENTORY
       && !v54_list_request
#endif
#ifdef ESP_DMX_V51_METADATA
       && header.pid != 0x0070u && header.pid != 0x0120u && header.pid != 0x0122u
#endif
#ifdef ESP_DMX_V51_DIAGNOSTICS
       && !v51_test_data_request
#endif
       &&
       header.pid != RDM_PID_SUPPORTED_PARAMETERS_ENHANCED
#ifdef ESP_DMX_V51_TAGS
       && header.pid != 0x0651u
#endif
#ifdef ESP_DMX_V51_SENSOR_SUBSCRIBE
       && header.pid != 0x0034u
#endif
#ifdef ESP_DMX_V51_STATUS
       && !v51_status_request
#endif
#ifdef ESP_DMX_V51_PML
       && !v51_pml_request
#endif
#ifdef ESP_DMX_V51_PACKED
       && !v51_packed_request
#endif
       ) ||
      driver->rdm.supported.pid != header.pid ||
      header.cc != RDM_CC_GET_COMMAND ||
#ifdef ESP_DMX_V54_NATIVE_INVENTORY
      (v54_list_request ? header.pdl != (header.pid == 0x090bu ? 2 : 0) : (
#endif
#ifdef ESP_DMX_V51_DIAGNOSTICS
      (v51_test_data_request ? header.pdl != 2 : (
#endif
#ifdef ESP_DMX_V51_PACKED
      header.pdl != (v51_packed_request ? (header.pid == 0x0058u ? 8 : 6) :
#ifdef ESP_DMX_V51_PML
                     v51_pml_request ? 2 :
#endif
#ifdef ESP_DMX_V51_STATUS
                     v51_status_request ? 1 :
#endif
                     0)
#else
#ifdef ESP_DMX_V51_PML
      header.pdl != (v51_pml_request ? 2 :
#ifdef ESP_DMX_V51_STATUS
                     v51_status_request ? 1 :
#endif
                     0)
#elif defined(ESP_DMX_V51_STATUS)
      header.pdl != (v51_status_request ? 1 : 0)
#else
      header.pdl != 0
#endif
#endif
#ifdef ESP_DMX_V51_DIAGNOSTICS
      ))
#endif
#ifdef ESP_DMX_V54_NATIVE_INVENTORY
      ))
#endif
      ||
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

  // Validate request fields before looking up any parameter. ALL is a valid RDM
  // address, but cannot be used as a parameter-table index.
  size_t packet_size;  // Size of the response packet
  if (header.sub_device >= RDM_SUB_DEVICE_MAX &&
      header.sub_device != RDM_SUB_DEVICE_ALL) {
    packet_size = rdm_write_nack_reason(
        dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
#ifdef ESP_DMX_V51_PACKED
  } else if (v51_packed_request &&
             (header.sub_device == RDM_SUB_DEVICE_ALL ||
              (header.pid == 0x0058u && header.sub_device != RDM_SUB_DEVICE_ROOT))) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
#endif
#ifdef ESP_DMX_V51_SESSION
  } else if (header.pid == 0x0056u && header.sub_device != RDM_SUB_DEVICE_ROOT) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
#endif
#ifdef ESP_DMX_V54_NATIVE_PROPERTIES
  } else if (header.sub_device != RDM_SUB_DEVICE_ROOT &&
             rdm_v54_property_enabled_locked(driver,header.pid)) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
#endif
  } else if (header.pdl > RDM_PD_SIZE_MAX) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_FORMAT_ERROR);
  } else if ((header.cc == RDM_CC_GET_COMMAND ||
              header.cc == RDM_CC_SET_COMMAND) &&
             (header.message_count & 0x03u)
#if defined(ESP_DMX_V51_HIRES) || defined(ESP_DMX_V51_UNICODE)
             && (header.message_count & 0x03u & ~rdm_v51_flags_locked(driver))
#endif
             ) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_DATA_OUT_OF_RANGE);
#ifdef ESP_DMX_V51_UNICODE
  } else if (header.cc == RDM_CC_SET_COMMAND && header.pid == RDM_PID_DEVICE_LABEL &&
             !rdm_v51_label_request_valid(dmx_num,&header,current_lease)) {
    packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_FORMAT_ERROR);
#endif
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
#ifdef ESP_DMX_V54_NATIVE_POLICY
    if(rdm_v54_policy_all_enabled_locked(driver,header.pid)){
      packet_size=rdm_v54_policy_all_locked(dmx_num,driver,&header,current_lease,answerless);
      if(packet_size==SIZE_MAX)packet_size=0;
    }else
#endif
#ifdef ESP_DMX_V51_CONTROLS
    if (header.pid == RDM_PID_IDENTIFY_DEVICE && rdm_v51_identify_all_owned_locked(driver)) {
      rdm_queue_t *const q = driver->rdm.queue;
      if (q && !answerless) q->active_request = &header;
      packet_size = rdm_v51_identify_all_locked(dmx_num, driver, &header, current_lease, answerless);
      if (q) q->active_request = NULL;
      if (packet_size == SIZE_MAX) packet_size = 0;
    } else
    if(rdm_v51_control_all_enabled_locked(driver,header.pid)){
      packet_size=rdm_v51_control_all_locked(dmx_num,driver,&header,current_lease,answerless);
      if(packet_size==SIZE_MAX)packet_size=0;
    }else
#endif
#ifdef ESP_DMX_V51_DIAGNOSTICS
    if(header.pid==0x0016u&&rdm_v51_test_data_all_enabled_locked(driver)){
      packet_size=rdm_v51_test_data_all_locked(dmx_num,driver,&header,current_lease,answerless);
      if(packet_size==SIZE_MAX)packet_size=0;
    }else
#endif
#ifdef ESP_DMX_V51_TAGS
    if(rdm_v51_tags_all_enabled_locked(driver,header.pid)){
      packet_size=rdm_v51_tags_set_locked(dmx_num,driver,&header,current_lease,answerless);
      if(packet_size==SIZE_MAX)packet_size=0;
    }else
#endif
#ifdef ESP_DMX_V51_STATUS
    if (header.pid == RDM_PID_CLEAR_STATUS_ID && rdm_v51_clear_enabled_locked(driver)) {
      packet_size = rdm_v51_clear_status_locked(dmx_num, driver, &header, current_lease, answerless);
      if (packet_size == SIZE_MAX) packet_size = 0;
    } else
#endif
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
#ifdef ESP_DMX_V51_CONTROLS
            if (header.pid == RDM_PID_IDENTIFY_DEVICE)
              rdm_v51_identify_timer_finished_locked(driver, q->provisional->token, false);
#endif
            rdm_timer_finish_locked(q, false);
            packet_size = rdm_write_nack_reason(dmx_num, &header, RDM_NR_HARDWARE_FAULT);
          }
        }
        // Validate the response
#ifdef ESP_DMX_V51_CONTROLS
        if((header.pid==0x0090u||header.pid==0x0140u||header.pid==0x1050u||
            (header.pid==RDM_PID_IDENTIFY_DEVICE && rdm_v51_identify_owned_locked(entry)))&&packet_size==SIZE_MAX)
          packet_size=0;
        else
#endif
#ifdef ESP_DMX_V51_METADATA
        if((header.pid==0x0070u||header.pid==0x0120u||header.pid==0x0122u)&&packet_size==SIZE_MAX){
          packet_size=0;driver->rdm.supported.staged=false;
        }else
#endif
#ifdef ESP_DMX_V51_DIAGNOSTICS
        if((header.pid==0x0015u||header.pid==0x0016u||header.pid==0x0656u)&&packet_size==SIZE_MAX){
          packet_size=0;driver->rdm.supported.staged=false;
        }else
#endif
#ifdef ESP_DMX_V51_NSC
        if(header.pid==0x0017u&&packet_size==SIZE_MAX)packet_size=0;
        else
#endif
#ifdef ESP_DMX_V51_TAGS
        if(header.pid>=0x0651u&&header.pid<=0x0655u&&packet_size==SIZE_MAX){
          packet_size=0;driver->rdm.supported.staged=false;driver->rdm.supported.next=0;
        }else
#endif
#ifdef ESP_DMX_V51_CHANNEL
        if (header.cc == RDM_CC_SET_COMMAND && def->set.handler == rdm_v51_channel_set &&
            packet_size == SIZE_MAX) {
          packet_size = 0;
          driver->rdm.supported.staged = false;
          driver->rdm.supported.next = 0;
        } else
#endif
#ifdef ESP_DMX_V51_SENSOR_SUBSCRIBE
        if (header.pid == 0x0034u && packet_size == SIZE_MAX) {
          packet_size = 0; /* Explicit stale/encoding DROP, not hardware fault. */
          driver->rdm.supported.staged = false;
          driver->rdm.supported.next = 0;
        } else
#endif
#ifdef ESP_DMX_V51_STATUS
        if ((v51_status_request ||
             ((header.pid == RDM_PID_CLEAR_STATUS_ID ||
               header.pid == RDM_PID_SUB_DEVICE_STATUS_REPORT_THRESHOLD) &&
              rdm_v51_status_enabled_locked(driver))) &&
            packet_size == SIZE_MAX) {
          packet_size = 0;
          driver->rdm.supported.staged = false;
          driver->rdm.supported.next = 0;
        } else
#endif
#ifdef ESP_DMX_V51_PML
        if (v51_pml_request && packet_size == SIZE_MAX) {
          packet_size = 0;
          driver->rdm.supported.staged = false;
          driver->rdm.supported.next = 0;
        } else
#endif
#ifdef ESP_DMX_V51_PACKED
        if (v51_packed_request && packet_size == SIZE_MAX) {
          packet_size = 0;
          driver->rdm.supported.staged = false;
          driver->rdm.supported.next = 0;
        } else
#endif
#ifdef ESP_DMX_V54_NATIVE_POLICY
        if(packet_size==SIZE_MAX&&rdm_v54_policy_enabled_locked(driver,header.sub_device,header.pid)){
          packet_size=0;
        }else
#endif
#ifdef ESP_DMX_V54_NATIVE_PROPERTIES
        if (packet_size == SIZE_MAX && rdm_v54_property_enabled_locked(driver,header.pid)) {
          packet_size = 0;
        } else
#endif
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

  // Do not send a response to non-discovery broadcast packets
  if (rdm_uid_is_broadcast(&header.dest_uid) &&
      header.pid != RDM_PID_DISC_UNIQUE_BRANCH) {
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
#ifdef ESP_DMX_V51_SENSOR_SUBSCRIBE
  if (header.pid == 0x0034u && !response_sent)
    driver->rdm.supported.next = 0;
#endif
#ifdef ESP_DMX_V54_NATIVE_INVENTORY
  /* Never append a continuation after an unconfirmed inventory response. */
  if (v54_list_request && !response_sent)
    driver->rdm.supported.next = 0;
#endif
  driver->rdm.supported.staged = false;
  if (driver->rdm.queue && driver->rdm.queue->provisional) {
#ifdef ESP_DMX_V51_CONTROLS
    if (header.pid == RDM_PID_IDENTIFY_DEVICE && !response_sent)
      rdm_v51_identify_timer_finished_locked(driver, driver->rdm.queue->provisional->token, false);
#endif
    rdm_timer_finish_locked(driver->rdm.queue, response_sent);
  }
#ifdef ESP_DMX_V51_STATUS
  if (v51_status_request) rdm_v51_status_finish_locked(driver, response_sent);
#endif
  rdm_queue_finish_locked(driver, response_sent);

  // ALL SET handlers may update multiple devices, so there is no single device
  // context for an after-response callback. Skip callbacks for ALL requests.
  // Check both validated request fields before using the parameter API.
  if (header.sub_device < RDM_SUB_DEVICE_MAX &&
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
