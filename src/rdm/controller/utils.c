#include "rdm/controller/include/utils.h"

#include <string.h>

#include "dmx/hal/include/timer.h"
#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/include/uid.h"

/* Restore the saved TX data without changing the physical bus direction.
 * The caller must hold driver->mux throughout this operation. */
static bool rdm_restore_tx_buffer(dmx_port_t dmx_num,
                                  dmx_driver_t *driver,
                                  const uint8_t *data,
                                  size_t size) {
  if (size > DMX_PACKET_SIZE_MAX) {
    return false;
  }

  (void)dmx_wait_sent(dmx_num, dmx_ms_to_ticks(23));

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const bool restored =
      driver->dmx.status != DMX_STATUS_SENDING;

  if (restored) {
    memcpy(driver->dmx.data, data, size);
  }

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return restored;
}

/* Release controller ownership before releasing the outer mutex. */
static void rdm_controller_finish(dmx_port_t dmx_num,
                                  dmx_driver_t *driver) {
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  driver->controller_owner = NULL;
#ifdef DMX_HAS_AUTO_TX
  dmx_auto_resume_locked(driver);
#endif
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  xSemaphoreGiveRecursive(driver->mux);

  /* Ownership changes can make queued RDM frames eligible. */
  xSemaphoreGive(driver->rx_mixed_ready);
  xSemaphoreGive(driver->rx_request_ready);
}

static size_t rdm_send_request_impl(dmx_port_t dmx_num, const rdm_request_t *request,
                        const char *format, void *pd, size_t size,
                        rdm_ack_t *ack, uint8_t flags, rdm_raw_reply_t *raw) {
  if (raw != NULL) memset(raw, 0, sizeof(*raw));
  if (ack != NULL) {
    memset(ack, 0, sizeof(*ack));
    ack->err = DMX_ERR_TIMEOUT;
    ack->type = RDM_RESPONSE_TYPE_NONE;
  }

  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  // Validate the full size_t before building the uint8_t wire fields.
  // This check must survive NDEBUG and run before ownership or TX access.
  if (request == NULL || request->pdl > RDM_PD_SIZE_MAX) {
    return 0;
  }
  if (raw != NULL &&
      (!request->dest_uid || rdm_uid_is_broadcast(request->dest_uid) ||
       (request->cc != RDM_CC_GET_COMMAND && request->cc != RDM_CC_SET_COMMAND) ||
       (flags & ~0x03u))) return 0;
  assert(request->dest_uid != NULL);
  if (request->sub_device > RDM_SUB_DEVICE_WIRE_MAX &&
      (request->sub_device != RDM_SUB_DEVICE_ALL ||
       request->cc != RDM_CC_SET_COMMAND)) {
    return 0;
  }
  assert(request->pid > 0);
  assert(rdm_cc_is_valid(request->cc) && rdm_cc_is_request(request->cc));
  assert(request->sub_device != RDM_SUB_DEVICE_ALL ||
         request->cc == RDM_CC_SET_COMMAND);
  assert(rdm_format_is_valid(request->format));
  assert(request->format != NULL || request->pd == NULL);
  assert(request->pd != NULL || request->pdl == 0);
  assert(rdm_format_is_valid(format));
  assert(dmx_driver_is_installed(dmx_num));

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  // Attempt to take the mutex and wait until the driver is done sending
  if (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) {
    return 0;
  }
#ifdef DMX_HAS_AUTO_TX
  if (!dmx_auto_reserve(driver)) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }
#endif
  bool ready = dmx_wait_sent(dmx_num, dmx_ms_to_ticks(23));
  if (!ready) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    ready = driver->tx_failed &&
            driver->dmx.status != DMX_STATUS_SENDING;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }
  if (!ready) {
#ifdef DMX_HAS_AUTO_TX
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    dmx_auto_resume_locked(driver);
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
#endif
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const bool claimed =
#ifdef DMX_HAS_AUTO_TX
      dmx_auto_granted_locked(driver) &&
#endif
      driver->is_enabled &&
      driver->controller_owner == NULL &&
      (driver->discovery_owner == NULL ||
       driver->discovery_owner == xTaskGetCurrentTaskHandle());

  if (claimed) {
    driver->controller_owner = xTaskGetCurrentTaskHandle();
#ifdef DMX_HAS_AUTO_TX
  } else {
    dmx_auto_resume_locked(driver);
#endif
  }

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!claimed) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  /* Once controller ownership is claimed, queued RDM frames cannot
   * belong to the upcoming transaction. Reclaim a bounded number before
   * TX, using the normal token and registry lease accounting. */
  for (size_t i = 0; i < DMX_RX_POOL_BUFFER_COUNT; ++i) {
    dmx_rx_lease_t stale = {0};
    if (!dmx_rdm_pool_acquire(dmx_num, &stale, 0)) {
      break;
    }
    if (!dmx_pool_release_lease(dmx_num, &stale)) {
      ESP_LOGE(TAG, "Failed to release pre-transaction RDM frame");
      rdm_controller_finish(dmx_num, driver);
      return 0;
    }
  }

  // Construct the header using the default arguments and the caller's arguments
  rdm_header_t header = {
      .message_len = 24 + request->pdl,
      .tn = rdm_get_transaction_num(dmx_num),
      .port_id = dmx_num + 1,
      .message_count = flags,
      .sub_device = request->sub_device,
      .cc = request->cc,
      .pid = request->pid,
      .pdl = request->pdl,
  };
  memcpy(&header.dest_uid, request->dest_uid, sizeof(header.dest_uid));
  memcpy(&header.src_uid, rdm_uid_get(dmx_num), sizeof(header.src_uid));

  const rdm_header_t request_header = header;
  const bool discovery_request =
      request_header.pid == RDM_PID_DISC_UNIQUE_BRANCH;

  // Copy the old data in the DMX buffer to a temporary buffer
  uint8_t old_data[257];
  const size_t packet_size = header.message_len + 2;
  if (dmx_tx_read(dmx_num, 0, old_data, packet_size) != packet_size) {
    rdm_controller_finish(dmx_num, driver);
    return 0;
  }

  /* Drain a previous activity hint before starting a new transaction. */
  (void)xSemaphoreTake(driver->rx_controller_start, 0);

  // Write and send the complete RDM request.
  const size_t written =
      rdm_write(dmx_num, &header, request->format, request->pd);

  if (written != packet_size ||
      dmx_send_num(dmx_num, written) != written) {
    const bool restored =
        rdm_restore_tx_buffer(dmx_num, driver, old_data, packet_size);

    if (!restored) {
      ESP_LOGE(TAG, "Failed to restore TX buffer after RDM send failure");
    }

    rdm_controller_finish(dmx_num, driver);

    if (ack != NULL) {
      ack->err = DMX_ERR_TIMEOUT;
    }

    return 0;
  }

  // Return early if no response is expected.
  if (rdm_uid_is_broadcast(request->dest_uid) &&
      request->pid != RDM_PID_DISC_UNIQUE_BRANCH) {
    const bool sent =
        dmx_wait_sent(dmx_num, dmx_ms_to_ticks(23));
    const bool restored =
        rdm_restore_tx_buffer(dmx_num, driver, old_data, packet_size);

    rdm_controller_finish(dmx_num, driver);
    if (ack != NULL) {
      ack->err = sent && restored ? DMX_OK : DMX_ERR_TIMEOUT;
      ack->size = 0;
      ack->src_uid = (rdm_uid_t){0, 0};
      ack->pid = 0;
      ack->type = RDM_RESPONSE_TYPE_NONE;
      ack->message_count = 0;
      ack->pdl = 0;
    }
    return 0;
  }

  /* TX_DONE establishes the final RX sequence boundary, including DUB. */
  if (!dmx_wait_sent(dmx_num, dmx_ms_to_ticks(23))) {
    if (!rdm_restore_tx_buffer(dmx_num, driver, old_data, packet_size)) {
      ESP_LOGE(TAG, "Failed to restore TX buffer after TX timeout");
    }
    rdm_controller_finish(dmx_num, driver);
    return 0;
  }
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const uint64_t response_sequence_min = driver->controller_rx_sequence_min;
  const int64_t tx_done_observed_us = driver->controller_tx_done_observed_us;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  /* Use one timeout budget for the complete response search.
   * Logical controller ownership remains active throughout. */
  TimeOut_t response_timeout;
  /* E1.20-2010 Table 3-3: maximum normal response duration is
   * 440 + 257 * 44 + 256 * 76 = 31204 us. Allow the controller
   * response-start window (2800 us) in addition to that duration.
   * This is a software completion budget, not a SOP deadline.
   * Keep the existing discovery budget until SOP detection is available. */
  TickType_t remaining_ticks =
      dmx_ms_to_ticks(discovery_request ? 23 : 35);
  vTaskSetTimeOutState(&response_timeout);

  /* Reuse the port timer only after TX_DONE, when BREAK/MAB and
   * turnaround timing have finished. The UART cancels this alarm on activity.
   * 5000 us is an observation allowance, not a physical SOP limit. */
  bool activity_seen;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  activity_seen = driver->controller_start_observed_us > 0;
  const int64_t deadline = tx_done_observed_us + 5000;
  const int64_t delay = deadline - dmx_timer_get_micros_since_boot();
  if (!activity_seen && tx_done_observed_us > 0 && delay > 0) {
    if (dmx_timer_stop(dmx_num) &&
        dmx_timer_set_counter(dmx_num, 0) &&
        dmx_timer_set_alarm(dmx_num, (uint64_t)delay, false) &&
        dmx_timer_start(dmx_num, DMX_TIMER_CONTROLLER_SOP)) {
      driver->controller_start_deadline_us = deadline;
    } else {
      driver->controller_start_deadline_us = 0;
    }
  }
  bool start_pending = driver->controller_start_deadline_us != 0;
  bool window_observed = start_pending || delay <= 0;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  while (start_pending) {
    xSemaphoreGiveRecursive(driver->mux);
    /* Existing total budget is only a fail-safe if the alarm fails.
     * Normal wakeup comes directly from UART or timer ISR. */
    const bool signaled =
        xSemaphoreTake(driver->rx_controller_start, remaining_ticks) == pdTRUE;
    while (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) {
      taskYIELD();
    }
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    if (!signaled && driver->controller_start_deadline_us != 0) {
      window_observed = false;
      dmx_timer_cancel(dmx_num, DMX_TIMER_CONTROLLER_SOP);
      driver->controller_start_deadline_us = 0;
    }
    activity_seen = driver->controller_start_observed_us > 0 &&
                    driver->controller_start_observed_us <= deadline;
    start_pending = driver->controller_start_deadline_us != 0;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }
  /* Also check activity already observed before the task was scheduled. */
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const int64_t observed_start = driver->controller_start_observed_us;
  activity_seen = observed_start > 0 && observed_start <= deadline;
  const int64_t dub_start = driver->controller_dub_start_observed_us;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  const bool timely_dub_activity = discovery_request &&
      tx_done_observed_us > 0 && dub_start >= tx_done_observed_us &&
      dub_start <= deadline;
  if (!activity_seen ||
      xTaskCheckForTimeOut(&response_timeout, &remaining_ticks)) {
    const bool restored = rdm_restore_tx_buffer(dmx_num, driver, old_data, packet_size);
    if (!restored) {
      ESP_LOGE(TAG, "Failed to restore TX buffer after response start timeout");
    }
    if (raw != NULL && restored && window_observed && tx_done_observed_us > 0 && observed_start == 0 &&
        dmx_timer_get_micros_since_boot() >= deadline) {
      raw->no_response = true;
    }
    rdm_controller_finish(dmx_num, driver);
    if (ack != NULL && timely_dub_activity) {
      /* The software budget expired before we could inspect this activity. */
      ack->type = RDM_RESPONSE_TYPE_INVALID;
    }
    return 0;
  }

  dmx_rx_lease_t response_lease = {0};
  dmx_packet_t packet = {0};
  packet.err = DMX_ERR_TIMEOUT;

  bool response_valid = false;
  bool invalid_response_seen = false;
  bool ignored_dub_activity = false;

  for (;;) {
    /* Release the general mutex while waiting for an RDM frame. */
    xSemaphoreGiveRecursive(driver->mux);

    const bool response_acquired =
        dmx_rdm_pool_acquire(dmx_num, &response_lease,
                             remaining_ticks);

    /* Reacquire before accessing transaction state or parsing. */
    while (!xSemaphoreTakeRecursive(driver->mux, portMAX_DELAY)) {
      taskYIELD();
    }

    if (!response_acquired) {
      break;
    }

    /* Frames reserved before this TX started cannot be its response. */
    if (response_lease.metadata.sequence < response_sequence_min) {
      if (!dmx_pool_release_lease(dmx_num, &response_lease)) {
        ESP_LOGE(TAG, "Failed to release stale RDM frame");
        break;
      }
      memset(&response_lease, 0, sizeof(response_lease));
      if (remaining_ticks == 0 ||
          xTaskCheckForTimeOut(&response_timeout, &remaining_ticks)) {
        break;
      }
      continue;
    }

    packet.err = (dmx_err_t)response_lease.metadata.error;
    packet.size = (int)response_lease.metadata.size;
    packet.sc = response_lease.metadata.start_code;
    packet.is_rdm = 1;

    /* A standard RDM packet is not a DUB response or collision. */
    if (discovery_request && packet.sc == RDM_SC) {
      /* A decoded standard RDM frame is unrelated, not DUB evidence. A
       * malformed 0xCC prefix is not sufficient to dismiss activity. */
      rdm_header_t unrelated;
      if (packet.err == DMX_OK &&
          rdm_read_header_with_lease(dmx_num, &response_lease, &unrelated)) {
        ignored_dub_activity |=
            response_lease.metadata.start_observed_us == dub_start;
      }
      if (!dmx_pool_release_lease(dmx_num, &response_lease)) {
        ESP_LOGE(TAG, "Failed to release unrelated RDM frame");
        break;
      }
      memset(&response_lease, 0, sizeof(response_lease));
      if (remaining_ticks == 0 ||
          xTaskCheckForTimeOut(&response_timeout, &remaining_ticks)) {
        break;
      }
      continue;
    }

    /* Validate frame integrity before inspecting its identity. */
    response_valid =
        packet.err == DMX_OK &&
        packet.size > 0 &&
        rdm_read_header_with_lease(dmx_num, &response_lease, &header);

    if (response_valid && discovery_request) {
      response_valid =
          header.cc == RDM_CC_DISC_COMMAND_RESPONSE &&
          header.pid == RDM_PID_DISC_UNIQUE_BRANCH &&
          request->pd != NULL &&
          request->pdl == 2 * sizeof(rdm_uid_t);

      if (response_valid) {
        rdm_uid_t lower_bound;
        rdm_uid_t upper_bound;

        memcpy(&lower_bound, request->pd, sizeof(lower_bound));
        memcpy(&upper_bound,
               (const uint8_t *)request->pd + sizeof(lower_bound),
               sizeof(upper_bound));

        const uint64_t lower =
            ((uint64_t)lower_bound.man_id << 32) |
            lower_bound.dev_id;

        const uint64_t upper =
            ((uint64_t)upper_bound.man_id << 32) |
            upper_bound.dev_id;

        const uint64_t received =
            ((uint64_t)header.src_uid.man_id << 32) |
            header.src_uid.dev_id;

        response_valid =
            received >= lower && received <= upper;
        if (!response_valid) {
          ignored_dub_activity |=
            response_lease.metadata.start_observed_us == dub_start;
          if (!dmx_pool_release_lease(dmx_num, &response_lease)) {
            ESP_LOGE(TAG, "Failed to release out-of-range DUB response");
            break;
          }
          memset(&response_lease, 0, sizeof(response_lease));
          if (remaining_ticks == 0 ||
              xTaskCheckForTimeOut(&response_timeout, &remaining_ticks)) {
            break;
          }
          continue;
        }
      }
    } else if (response_valid) {
      const bool same_command =
          header.pid == request_header.pid &&
          header.cc == request_header.cc + 1 &&
          header.sub_device == request_header.sub_device;
      /* GET QUEUED_MESSAGE retrieves an actual queued response, not a
       * PID encoded as a word. It may be a GET or SET response for a
       * different PID/sub-device. Keep the transaction and both UID checks. */
      /* Explicit raw STATUS LAST may replay a prior QUEUED response.
       * Do not change legacy matching or broaden normal STATUS GET. */
      const bool status_last = raw != NULL &&
          request_header.pid == RDM_PID_STATUS_MESSAGE &&
          request->pdl == 1 && request->pd != NULL && request->format != NULL &&
          (strcmp(request->format, "b") == 0 || strcmp(request->format, "b$") == 0) &&
          *(const uint8_t *)request->pd == RDM_STATUS_GET_LAST_MESSAGE;
      const bool queued_response =
          (request_header.pid == RDM_PID_QUEUED_MESSAGE || status_last) &&
          request_header.cc == RDM_CC_GET_COMMAND &&
          request_header.sub_device == RDM_SUB_DEVICE_ROOT &&
          header.pid != 0 &&
          (header.pid != RDM_PID_QUEUED_MESSAGE ||
           (status_last && header.response_type == RDM_RESPONSE_TYPE_NACK_REASON)) &&
          (header.cc == RDM_CC_GET_COMMAND_RESPONSE ||
           header.cc == RDM_CC_SET_COMMAND_RESPONSE) &&
          (header.sub_device <= RDM_SUB_DEVICE_WIRE_MAX ||
           (header.sub_device == RDM_SUB_DEVICE_ALL &&
            header.cc == RDM_CC_SET_COMMAND_RESPONSE)) &&
          header.response_type != RDM_RESPONSE_TYPE_ACK_TIMER &&
          (raw == NULL || header.response_type != 0x04u);
      response_valid =
          header.tn == request_header.tn &&
          (same_command || queued_response) &&
          header.dest_uid.man_id == request_header.src_uid.man_id &&
          header.dest_uid.dev_id == request_header.src_uid.dev_id &&
          header.src_uid.man_id == request_header.dest_uid.man_id &&
          header.src_uid.dev_id == request_header.dest_uid.dev_id &&
          (rdm_response_type_is_valid(header.response_type) ||
           (raw != NULL && (flags & 0x02u) && header.response_type == 0x04u));
    }

    if (response_valid && !discovery_request &&
        (header.response_type == RDM_RESPONSE_TYPE_ACK_TIMER ||
         header.response_type == RDM_RESPONSE_TYPE_NACK_REASON ||
         header.response_type == 0x04u)) {
      response_valid = header.pdl == 2;
    }

    if (response_valid) {
      /* ISR observation is not physical SOP. Report late observations
       * without rejecting potentially compliant responses. */
      const int64_t start = response_lease.metadata.start_observed_us;
      if (tx_done_observed_us > 0 && start >= tx_done_observed_us &&
          start - tx_done_observed_us > 2800) {
        ESP_LOGD(TAG, "RDM response start observed beyond 2800 us");
      }
      /* Retain the matching lease for parameter-data processing. */
      break;
    }

    invalid_response_seen = true;

    /* Rejected frames must not retain a pool buffer. */
    if (!dmx_pool_release_lease(dmx_num, &response_lease)) {
      ESP_LOGE(TAG, "Failed to release rejected RDM response");
      break;
    }

    memset(&response_lease, 0, sizeof(response_lease));

    /* An invalid discovery response may indicate a collision.
     * Preserve the existing discovery collision indication. */
    if (discovery_request) {
      break;
    }

    /* Never restart the response timeout after a rejected frame. */
    if (remaining_ticks == 0 ||
        xTaskCheckForTimeOut(&response_timeout, &remaining_ticks)) {
      break;
    }
  }

  if (!response_valid) {
    /* A timely no-BREAK DUB observation without a usable frame may be a
     * damaged response, pool drop or noise. It is not proof of collision.
     * Do not turn known out-of-range or unrelated replies into evidence.
     * The bounded discovery search handles this ambiguity conservatively. */
    const bool unusable_dub_activity = timely_dub_activity &&
        !ignored_dub_activity;
    const bool restored =
        rdm_restore_tx_buffer(dmx_num, driver, old_data, packet_size);

    if (!restored) {
      ESP_LOGE(TAG, "Failed to restore TX buffer after RDM response failure");
    }

    rdm_controller_finish(dmx_num, driver);

    if (ack != NULL) {
      if (discovery_request && (invalid_response_seen || unusable_dub_activity)) {
        ack->err = restored && invalid_response_seen
            ? (packet.err == DMX_OK ? DMX_ERR_IMPROPER_SLOT : packet.err)
            : DMX_ERR_TIMEOUT;
        ack->size = invalid_response_seen ? packet.size : 0;
        ack->type = RDM_RESPONSE_TYPE_INVALID;
      } else {
        ack->err = DMX_ERR_TIMEOUT;
        ack->size = 0;
        ack->type = RDM_RESPONSE_TYPE_NONE;
      }
    }

    return 0;
  }

  if (ack != NULL) {
    ack->err = packet.err;
    ack->size = packet.size;
  }

  bool pd_valid = true;
  if (raw != NULL) {
    raw->header = header;
    raw->received_us = response_lease.metadata.completion_observed_us;
    /* Copy exact network order bytes using the existing lease decoder.
     * Always own a full 231-byte destination, including timer/NACK PD. */
    pd_valid = raw->received_us > 0 &&
        (header.pdl == 0 || rdm_read_pd_with_lease(dmx_num, &response_lease,
            "b", raw->pd, sizeof(raw->pd)) == header.pdl);
  }
  // Copy ACK and ACK_OVERFLOW parameter data into the output.
  if ((header.response_type == RDM_RESPONSE_TYPE_ACK ||
       header.response_type == RDM_RESPONSE_TYPE_ACK_OVERFLOW) &&
      header.pid != RDM_PID_DISC_UNIQUE_BRANCH) {
    if (pd != NULL) {
      pd_valid = rdm_read_pd_with_lease(dmx_num, &response_lease, format, pd, size) == header.pdl;
    }
  }

  // Copy the results into the ack struct
  if (ack != NULL) {
    memcpy(&ack->src_uid, &header.src_uid, sizeof(rdm_uid_t));
    ack->pid = header.pid;
    ack->cc = header.cc;
    ack->sub_device = header.sub_device;
    if (!rdm_response_type_is_valid(header.response_type)) {
      ack->type = RDM_RESPONSE_TYPE_INVALID;
      ack->pdl = header.pdl;
    } else {
      const char *word_format = "w";
      ack->type = header.response_type;
      if (header.response_type == RDM_RESPONSE_TYPE_ACK_TIMER) {
        uint16_t timer = 0;
        pd_valid = rdm_read_pd_with_lease(dmx_num, &response_lease, word_format, &timer, sizeof(timer)) == 2;
        /* E1.20 ACK_TIMER uses unsigned 100 ms units. */
        ack->timer = dmx_ms_to_ticks((uint32_t)timer * 100u);
      } else if (header.response_type == RDM_RESPONSE_TYPE_NACK_REASON) {
        uint16_t nack_reason = 0;
        pd_valid = rdm_read_pd_with_lease(dmx_num, &response_lease, word_format, &nack_reason, sizeof(nack_reason)) == 2;
        ack->nack_reason = nack_reason;
      } else {
        ack->pdl = header.pdl;
      }
    }
    ack->message_count = header.message_count;
  }

  // Release the response lease after all header and PD reads are complete.
  const bool lease_released = dmx_pool_release_lease(dmx_num, &response_lease);

  // Restore TX data without changing the bus direction.
  const bool restored =
      rdm_restore_tx_buffer(dmx_num, driver, old_data, packet_size);

  // Give the mutex back and return the PDL or true on success.
  rdm_controller_finish(dmx_num, driver);

  if (!restored) {
    if (ack != NULL) {
      ack->err = DMX_ERR_TIMEOUT;
    }
    return 0;
  }
  if (!pd_valid || (raw != NULL && !lease_released)) {
    if (ack != NULL) ack->type = RDM_RESPONSE_TYPE_INVALID;
    return 0;
  }
  if (raw != NULL) raw->valid = true;
  if (header.response_type == RDM_RESPONSE_TYPE_ACK) {
    if (header.pdl == 0) {
      return 1;
    } else {
      return header.pdl;
    }
  } else {

    return 0;
  }
}

size_t rdm_send_request(dmx_port_t dmx_num, const rdm_request_t *request,
                        const char *format, void *pd, size_t size, rdm_ack_t *ack) {
  return rdm_send_request_impl(dmx_num, request, format, pd, size, ack, 0, NULL);
}

bool rdm_send_request_raw(dmx_port_t dmx_num, const rdm_request_t *request,
                          uint8_t negotiated_flags, rdm_raw_reply_t *reply) {
  if (reply == NULL) return false;
  (void)rdm_send_request_impl(dmx_num, request, NULL, NULL, 0, NULL,
                              negotiated_flags, reply);
  return reply->valid;
}

uint32_t rdm_get_transaction_num(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  assert(dmx_num < DMX_NUM_MAX);
  assert(dmx_driver_is_installed(dmx_num));

  uint32_t tn;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  tn = dmx_driver[dmx_num]->rdm.tn;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return tn;
}
