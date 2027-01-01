#include <string.h>
#include <stdint.h>

#include "dmx/hal/include/gpio.h"
#include "dmx/hal/include/nvs.h"
#include "dmx/hal/include/timer.h"
#include "dmx/hal/include/uart.h"
#include "dmx/include/driver.h"
#include "dmx/include/parameter.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/lease_access.h"
#include "rdm/include/uid.h"
#include "rdm/responder/include/utils.h"
#include "esp_idf_version.h"
#include <stdlib.h>
#include "dmx/include/packet_duration.h"
#include <limits.h>

// ANSI E1.11-2024 Table 6. Allow one extra tick for microsecond quantization.
enum { DMX_TX_BREAK_SPACING_US = 1204 + 1 };

#ifdef DMX_HAS_AUTO_TX
#include "auto_tx.inc"
#endif

static bool dmx_pending_rdm_store(dmx_port_t port, dmx_driver_t *driver,
                                  dmx_rx_lease_t *lease);

static bool dmx_rdm_request_is_current(dmx_driver_t *driver,
                                       const dmx_rx_lease_t *lease) {
  taskENTER_CRITICAL(DMX_SPINLOCK(driver->dmx_num));
  const bool current = dmx_rdm_request_is_current_locked(driver, lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(driver->dmx_num));
  return current;
}

/* The private pending snapshot is stable under driver->mux. An answerless
 * broadcast remains owned even after the next BREAK invalidates TX identity. */
static bool dmx_pending_rdm_is_protected(dmx_driver_t *driver) {
  const dmx_rx_lease_t *lease = &driver->rx_pending_rdm_lease;
  if (dmx_rdm_request_is_current(driver, lease)) return true;
  if (!lease->valid || lease->data != driver->rx_pending_rdm_data ||
      lease->metadata.size == 0 ||
      lease->metadata.size > sizeof(driver->rx_pending_rdm_data)) return false;
  rdm_header_t header = {0};
  return rdm_read_header_from_data(lease->data, lease->metadata.size, &header) &&
      dmx_rdm_answerless_is_eligible(driver, lease, &header);
}

static bool dmx_receive_pool_next(dmx_port_t dmx_num, dmx_rx_lease_t *lease,
                                  TickType_t wait_ticks, dmx_receive_result_t *result);

size_t dmx_tx_read(dmx_port_t dmx_num, size_t offset, void *destination,
                   size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(destination != NULL, 0, "destination is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  if (offset >= DMX_PACKET_SIZE_MAX) return 0;
  const size_t available = DMX_PACKET_SIZE_MAX - offset;
  if (size > available) size = available;

  dmx_driver_t *const driver = dmx_driver[dmx_num];
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  memcpy(destination, driver->dmx.data + offset, size);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return size;
}
size_t dmx_read_offset(dmx_port_t dmx_num, size_t offset, void *destination,
                       size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(destination, 0, "destination is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const size_t snapshot_size = driver->rx_snapshot_size;

  if (snapshot_size > sizeof(driver->rx_snapshot_data) ||
      offset >= snapshot_size) {
    size = 0;
  } else {
    const size_t available = snapshot_size - offset;
    if (size > available) size = available;
    memcpy(destination, driver->rx_snapshot_data + offset, size);
  }

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  return size;
}

size_t dmx_read(dmx_port_t dmx_num, void *destination, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(destination, 0, "destination is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_read_offset(dmx_num, 0, destination, size);
}

int dmx_read_slot(dmx_port_t dmx_num, size_t slot_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, -1);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, -1, "dmx_num error");
  DMX_CHECK(slot_num < DMX_PACKET_SIZE_MAX, -1, "slot_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), -1, "driver is not installed");

  uint8_t slot;
  if (dmx_read_offset(dmx_num, slot_num, &slot, 1) != 1) {
    return -1;
  }

  return slot;
}

size_t dmx_write_offset(dmx_port_t dmx_num, size_t offset, const void *source,
                        size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(offset < DMX_PACKET_SIZE_MAX, 0, "offset error");
  DMX_CHECK(source, 0, "source is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  // Clamp size without allowing size + offset to overflow
  if (size == 0) {
    return 0;
  }

  const size_t max_size = DMX_PACKET_SIZE_MAX - offset;
  if (size > max_size) {
    size = max_size;
  }

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const TaskHandle_t owner_task = xTaskGetCurrentTaskHandle();

  const bool owner_allowed =
#ifdef DMX_HAS_AUTO_TX
      !driver->automatic &&
#endif
      (driver->controller_owner == NULL ||
       driver->controller_owner == owner_task) &&
      (driver->discovery_owner == NULL ||
       driver->discovery_owner == owner_task);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!owner_allowed) {
    xSemaphoreGiveRecursive(driver->mux);
    return 0;
  }

  /* Serialize TX validation, direction changes and buffer writes.
   * The UART ISR must not change TX state between these operations. */
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (driver->dmx.status == DMX_STATUS_SENDING) {
    rdm_header_t header;
    const bool is_rdm =
        driver->dmx.size > 0 &&
        rdm_read_header_from_data(driver->dmx.data,
                                  (size_t)driver->dmx.size, &header);
    if (is_rdm) {
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
      xSemaphoreGiveRecursive(driver->mux);
      return 0;
    }
  }

  if (dmx_uart_get_rts(dmx_num) == 1) {
    dmx_uart_set_rts(dmx_num, 0);
  }

  memcpy(driver->dmx.data + offset, source, size);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  xSemaphoreGiveRecursive(driver->mux);

  return size;
}

size_t dmx_write(dmx_port_t dmx_num, const void *source, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(source, 0, "source is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");

  return dmx_write_offset(dmx_num, 0, source, size);
}

int dmx_write_slot(dmx_port_t dmx_num, size_t slot_num, uint8_t value) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, -1);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, -1, "dmx_num error");
  DMX_CHECK(slot_num < DMX_PACKET_SIZE_MAX, -1, "slot_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), -1, "driver is not installed");

  if (dmx_write_offset(dmx_num, slot_num, &value, 1) != 1) {
    return -1;
  }

  return value;
}

/* Independent DMX-only receive path. */
size_t dmx_receive_dmx(dmx_port_t dmx_num, dmx_packet_t *packet, size_t size,
                       TickType_t wait_ticks) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), 0, "driver is not enabled");

  if (size > DMX_PACKET_SIZE_MAX) size = DMX_PACKET_SIZE_MAX;

  dmx_rx_lease_t lease = {0};
  if (!dmx_receive_pool_next(dmx_num, &lease, wait_ticks, NULL)) {
    if (packet != NULL) {
      packet->err = DMX_ERR_TIMEOUT;
      packet->sc = -1;
      packet->size = 0;
      packet->is_rdm = 0;
    }
    return 0;
  }

  bool lease_valid;
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  lease_valid = dmx_rx_pool_lease_is_valid(&dmx_driver[dmx_num]->rx_pool, &lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!lease_valid) {
    dmx_pool_release_lease(dmx_num, &lease);
    if (packet != NULL) {
      packet->err = DMX_ERR_TIMEOUT;
      packet->sc = -1;
      packet->size = 0;
      packet->is_rdm = 0;
    }
    return 0;
  }

  const size_t frame_size = lease.metadata.size;
  size_t copy_size = frame_size;
  if (copy_size > size) copy_size = size;
  if (copy_size > DMX_PACKET_SIZE_MAX) copy_size = DMX_PACKET_SIZE_MAX;

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  const dmx_err_t frame_error = lease.metadata.error;
  const int start_code = lease.metadata.start_code;

  /* Keep the buffer pointer before release invalidates the lease.
   * The pool spinlock prevents reuse until the snapshot is copied. */
  const uint8_t *const frame_data = lease.data;

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const bool released = dmx_rx_pool_release(&driver->rx_pool, &lease);
  if (released) {
    if (copy_size > 0) {
      memcpy(driver->rx_snapshot_data, frame_data, copy_size);
    }
    driver->rx_snapshot_size = copy_size;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!released) {
    ESP_LOGE(TAG, "%s", "Failed to release DMX RX lease");
    if (packet != NULL) {
      packet->err = DMX_ERR_TIMEOUT;
      packet->sc = -1;
      packet->size = 0;
      packet->is_rdm = 0;
    }
    return 0;
  }

  dmx_driver_lease_released(dmx_num);

  if (packet != NULL) {
    packet->err = frame_error;
    packet->sc = start_code;
    packet->size = (int)copy_size;
    packet->is_rdm = dmx_start_code_is_rdm(start_code);
  }

  return copy_size;
}

/* Immediate mixed receive. Prefer RDM over DMX. */
static size_t dmx_receive_mixed_now(dmx_port_t dmx_num,
                                    dmx_packet_t *packet, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), 0, "driver is not enabled");

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

  if (packet != NULL) {
    packet->err = DMX_ERR_TIMEOUT;
    packet->sc = -1;
    packet->size = 0;
    packet->is_rdm = 0;
  }

  if (size == 0) {
    return 0;
  }

  if (size > DMX_PACKET_SIZE_MAX) {
    size = DMX_PACKET_SIZE_MAX;
  }

  if (xSemaphoreTakeRecursive(driver->mux, 0)) {
    const TaskHandle_t this_task = xTaskGetCurrentTaskHandle();

    /* Do not replace a request owned by another consumer. */
    if (driver->rx_pending_rdm_valid &&
        driver->rx_pending_rdm_owner != this_task &&
        dmx_pending_rdm_is_protected(driver)) {
      xSemaphoreGiveRecursive(driver->mux);
      return 0;
    }

    /* A new legacy receive abandons the previous pending request. */
    if (!dmx_pending_rdm_release(dmx_num, driver)) {
      xSemaphoreGiveRecursive(driver->mux);
      return 0;
    }

    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool responder_allowed =
        driver->is_enabled &&
        driver->controller_owner == NULL &&
        driver->discovery_owner == NULL;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    dmx_rx_lease_t lease = {0};

    if (responder_allowed &&
        dmx_rdm_pool_acquire(dmx_num, &lease, 0)) {
      size_t copy_size = lease.metadata.size;

      if (copy_size > size) {
        copy_size = size;
      }

      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      const bool valid =
          copy_size > 0 &&
          dmx_rx_pool_lease_is_valid(&driver->rx_pool, &lease);

      if (valid) {
        memcpy(driver->rx_snapshot_data, lease.data, copy_size);
        driver->rx_snapshot_size = copy_size;
      }
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

      if (!valid) {
        dmx_pool_release_lease(dmx_num, &lease);
        xSemaphoreGiveRecursive(driver->mux);
        return 0;
      }

      if (!dmx_pending_rdm_store(dmx_num, driver, &lease)) {
        xSemaphoreGiveRecursive(driver->mux);
        return 0;
      }

      if (packet != NULL) {
        packet->err = (dmx_err_t)driver->rx_pending_rdm_lease.metadata.error;
        packet->sc = driver->rx_pending_rdm_lease.metadata.start_code;
        packet->size = (int)copy_size;
        packet->is_rdm = 1;
      }

      xSemaphoreGiveRecursive(driver->mux);
      return copy_size;
    }

    xSemaphoreGiveRecursive(driver->mux);
  } else {
    /* Do not bypass pending-request cleanup when the mutex is busy. */
    return 0;
  }

  return dmx_receive_dmx(dmx_num, packet, size, 0);
}

/* Mixed receive uses a binary wake hint. The individual counting
 * semaphores remain the authoritative READY frame counters.
 */
size_t dmx_receive_num(dmx_port_t dmx_num, dmx_packet_t *packet, size_t size,
                       TickType_t wait_ticks) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), 0, "driver is not enabled");

  dmx_driver_t *const driver = _dmx_driver_guard.driver;

  if (packet != NULL) {
    packet->err = DMX_ERR_TIMEOUT;
    packet->sc = -1;
    packet->size = 0;
    packet->is_rdm = 0;
  }

  if (size == 0) {
    return 0;
  }

  TimeOut_t timeout;
  TickType_t remaining = wait_ticks;
  vTaskSetTimeOutState(&timeout);

  for (;;) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool enabled = driver->is_enabled;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (!enabled) {
      return 0;
    }

    /* Always inspect the queues before sleeping. A publication
     * between this check and the semaphore take leaves a wake hint.
     */
    if (xSemaphoreTakeRecursive(driver->mux, remaining) != pdTRUE) {
      return 0;
    }

    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool still_enabled = driver->is_enabled;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    if (!still_enabled) {
      xSemaphoreGiveRecursive(driver->mux);
      return 0;
    }

    const size_t received =
        dmx_receive_mixed_now(dmx_num, packet, size);

    xSemaphoreGiveRecursive(driver->mux);

    if (received > 0) {
      return received;
    }

    if (remaining == 0 ||
        xTaskCheckForTimeOut(&timeout, &remaining) == pdTRUE) {
      return 0;
    }

    /* No driver mutex or pool spinlock is held while waiting. */
    if (xSemaphoreTake(driver->rx_mixed_ready, remaining) != pdTRUE) {
      return 0;
    }

    /* A wake hint is not a frame token. Recheck RDM and DMX. */
  }
}

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
bool rdm_receive_identified(dmx_port_t dmx_num, TickType_t wait_ticks,
                            uint64_t *identity) {
  if (identity) *identity = 0;
  int64_t resume = 0, lock_begin = 0, lock_end = 0;
#else
bool rdm_receive_request(dmx_port_t dmx_num, TickType_t wait_ticks) {
#endif
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false,
            "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), false,
            "driver is not enabled");

  dmx_driver_t *const driver = _dmx_driver_guard.driver;
  const TaskHandle_t this_task = xTaskGetCurrentTaskHandle();

  TimeOut_t timeout;
  TickType_t remaining = wait_ticks;
  /* A zero-wait receive may inspect at most one pool worth of stale frames. */
  unsigned drain_budget = DMX_RX_POOL_BUFFER_COUNT;
  vTaskSetTimeOutState(&timeout);

  for (;;) {
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    lock_begin = dmx_timer_get_micros_since_boot();
#endif
    if (xSemaphoreTakeRecursive(driver->mux, remaining) != pdTRUE) {
      return false;
    }
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    lock_end = dmx_timer_get_micros_since_boot();
#endif
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool enabled = driver->is_enabled;
    const bool allowed =
        enabled &&
        driver->controller_owner == NULL &&
        driver->discovery_owner == NULL;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (!enabled) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }

    if (driver->rx_pending_rdm_valid &&
        driver->rx_pending_rdm_owner != this_task &&
        dmx_pending_rdm_is_protected(driver)) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }

    if (!dmx_pending_rdm_release(dmx_num, driver)) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }

    bool discarded = false;

    if (allowed) {
      dmx_rx_lease_t lease = {0};

      if (dmx_rdm_pool_acquire(dmx_num, &lease, 0)) {
        rdm_header_t header = {0};

        const bool parsed =
            lease.metadata.error == DMX_OK &&
            rdm_read_header_with_lease(dmx_num, &lease, &header) &&
            rdm_cc_is_valid(header.cc) &&
            rdm_cc_is_request(header.cc);
        const bool valid = parsed &&
            (dmx_rdm_is_answerless_broadcast(&header)
                 ? dmx_rdm_answerless_is_eligible(driver, &lease, &header)
                 : dmx_rdm_request_is_current(driver, &lease));

        if (valid) {
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
          const uint64_t seq = lease.metadata.sequence;
#endif
          const bool stored = dmx_pending_rdm_store(dmx_num, driver, &lease);
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
          if (stored) {
            if (identity) *identity = seq;
            driver->trace.snapshot_seq = seq;
            driver->trace.rx_try_us = lock_begin;
            driver->trace.rx_taken_us = lock_end;
            driver->trace.ready_us = resume;
          }
#endif
          xSemaphoreGiveRecursive(driver->mux);
          return stored;
        }

        if (!dmx_pool_release_lease(dmx_num, &lease)) {
          xSemaphoreGiveRecursive(driver->mux);
          return false;
        }

        discarded = true;
      }
    }

    xSemaphoreGiveRecursive(driver->mux);

    if (wait_ticks == 0) {
      if (discarded && --drain_budget > 0) continue;
      return false;
    }
    if (remaining == 0 ||
        xTaskCheckForTimeOut(&timeout, &remaining) == pdTRUE) {
      return false;
    }

    /* Inspect remaining queued frames after discarding a candidate.
     * This is queue draining, not periodic polling.
     */
    if (discarded) {
      continue;
    }

    /* Never wait while holding the driver mutex or pool spinlock. */
    if (xSemaphoreTake(driver->rx_request_ready, remaining) != pdTRUE) {
      return false;
    }
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    resume = dmx_timer_get_micros_since_boot();
#endif
  }
}
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
bool rdm_receive_request(dmx_port_t port, TickType_t ticks) {
  return rdm_receive_identified(port, ticks, NULL);
}
#endif

size_t dmx_receive(dmx_port_t dmx_num, dmx_packet_t *packet,
                   TickType_t wait_ticks) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), 0, "driver is not enabled");

  return dmx_receive_num(dmx_num, packet, DMX_PACKET_SIZE_MAX, wait_ticks);
}
// Both callers hold an installed driver guard through release.
static bool dmx_receive_pool_next(dmx_port_t dmx_num, dmx_rx_lease_t *lease,
                                  TickType_t wait_ticks, dmx_receive_result_t *result) {
  dmx_driver_t *const driver = dmx_driver[dmx_num];
  memset(lease, 0, sizeof(*lease));

  TimeOut_t timeout;
  vTaskSetTimeOutState(&timeout);

  const TickType_t poll_ticks =
      pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1;

  /* READY DMX frames are independent of bus ownership.
   * Only physical bus turnaround requires the driver mutex. */
  for (;;) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool enabled = driver->is_enabled;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    if (!enabled) return false;

    if (xSemaphoreTake(driver->rx_dmx_ready, 0)) {
      break;
    }

    /* An empty queue normally needs no bus control. Taking the mutex while
     * already in RX can make the responder's zero-wait take fail. Probe
     * under the port spinlock, release it before taking the mutex, then
     * revalidate everything under both locks before changing direction. */
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool needs_turnaround =
        driver->is_enabled &&
#ifdef DMX_HAS_AUTO_TX
        !driver->automatic &&
#endif
        driver->controller_owner == NULL &&
        driver->discovery_owner == NULL &&
        driver->dmx.status != DMX_STATUS_SENDING &&
        dmx_uart_get_rts(dmx_num) == 0;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (needs_turnaround && xSemaphoreTakeRecursive(driver->mux, 0)) {
      taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
      if (driver->is_enabled &&
#ifdef DMX_HAS_AUTO_TX
        !driver->automatic &&
#endif
          driver->controller_owner == NULL &&
          driver->discovery_owner == NULL &&
          driver->dmx.status != DMX_STATUS_SENDING &&
          dmx_uart_get_rts(dmx_num) == 0) {
        driver->rx_dmx_at_capacity = false;
        if (driver->rx_active_index != DMX_RX_POOL_INVALID_INDEX) {
          dmx_rx_pool_abort_active_isr(&driver->rx_pool, driver->rx_active_index);
          driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
        }
        driver->dmx.progress = DMX_PROGRESS_STALE;
        driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
        dmx_uart_set_rts(dmx_num, 1);
      }
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
      xSemaphoreGiveRecursive(driver->mux);
    }

    if (wait_ticks == 0) {
      return false;
    }

    if (wait_ticks != portMAX_DELAY &&
        xTaskCheckForTimeOut(&timeout, &wait_ticks)) {
      return false;
    }

    TickType_t wait_slice = poll_ticks;
    if (wait_ticks != portMAX_DELAY && wait_ticks < wait_slice) {
      wait_slice = wait_ticks;
    }

    if (xSemaphoreTake(driver->rx_dmx_ready, wait_slice)) {
      break;
    }
  }

  /* Pool ownership is protected by the spinlock, not the bus mutex. */
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const bool allowed = driver->is_enabled;
  const bool acquired =
      allowed &&
      dmx_rx_pool_acquire(&driver->rx_pool,
                          DMX_RX_FRAME_KIND_DMX, lease);

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!allowed) {
    /* Disabled driver: the READY frame has not been consumed. */
    xSemaphoreGive(driver->rx_dmx_ready);
    return false;
  }

  if (result) *result = DMX_RX_FAILED;
  if (!acquired) {
    /* No corresponding READY frame: discard the inconsistent token. */
    return false;
  }

  if (!dmx_driver_lease_acquired(dmx_num)) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    dmx_rx_pool_release(&driver->rx_pool, lease);
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    return false;
  }

  return true;
}

dmx_receive_result_t dmx_receive_dmx_into(dmx_port_t port, void *destination,
    size_t capacity, int required_start_code, dmx_packet_t *packet,
    TickType_t wait_ticks) {
  if ((unsigned)port >= DMX_NUM_MAX || !destination || !capacity || !packet ||
      (unsigned)required_start_code > UINT8_MAX) return DMX_RX_FAILED;
  DMX_DRIVER_GUARD_OR_RETURN(port, DMX_RX_FAILED);
  if (!dmx_driver_is_installed(port)) return DMX_RX_FAILED;
  dmx_driver_t *driver = _dmx_driver_guard.driver;
  dmx_rx_lease_t lease;
  dmx_receive_result_t result = DMX_RX_EMPTY;
  *packet = (dmx_packet_t){.err = DMX_ERR_TIMEOUT, .sc = -1};
  if (!dmx_receive_pool_next(port, &lease, wait_ticks, &result)) return result;

  // Only release may recycle LEASED. Disable aborts ACTIVE, delete rejects
  // guards and leases. No driver lock or user callback during the copy.
  packet->err = lease.metadata.error;
  packet->sc = lease.metadata.start_code;
  packet->size = lease.metadata.size;
  packet->is_rdm = dmx_start_code_is_rdm(packet->sc);
  result = DMX_RX_REJECTED;
  if (packet->err == DMX_OK && packet->sc == required_start_code &&
      lease.metadata.size > 0) {
    size_t n = lease.metadata.size;
    if (n > capacity) n = capacity;
    if (n > DMX_PACKET_SIZE_MAX) n = DMX_PACKET_SIZE_MAX;
    memcpy(destination, lease.data, n);
    result = DMX_RX_COPIED;
  }
  // Legacy readers must see the full consumed frame, including rejects.
  // Release and snapshot publication share the port lock with dmx_read_offset.
  const uint8_t *frame = lease.data;
  size_t raw = lease.metadata.size;
  if (raw > DMX_PACKET_SIZE_MAX) raw = DMX_PACKET_SIZE_MAX;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  const bool released = dmx_rx_pool_release(&driver->rx_pool, &lease);
  if (released) {
    memcpy(driver->rx_snapshot_data, frame, raw);
    driver->rx_snapshot_size = raw;
  } else {
    driver->rx_snapshot_size = 0;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  if (!released) return DMX_RX_FAILED;
  dmx_driver_lease_released(port);
  return result;
}

bool dmx_rdm_pool_acquire(dmx_port_t dmx_num, dmx_rx_lease_t *lease,
                          TickType_t wait_ticks) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(lease != NULL, false, "lease is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), false, "driver is not enabled");

  dmx_driver_t *const driver = _dmx_driver_guard.driver;
  const TaskHandle_t this_task = xTaskGetCurrentTaskHandle();
  memset(lease, 0, sizeof(*lease));

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const bool controller_owned =
      driver->controller_owner == this_task;

  const bool controller_active =
      driver->controller_owner != NULL;

  const bool discovery_active =
      driver->discovery_owner != NULL;

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  /* Only the active controller transaction may consume RDM
   * frames during a discovery session. */
  if ((controller_active || discovery_active) && !controller_owned) {
    return false;
  }

  bool mux_held = false;

  if (!controller_owned) {
    /* Responders may only acquire immediately, under the bus mutex.
     * This serializes token acquisition with controller ownership claims. */
    if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
      return false;
    }

    mux_held = true;
    wait_ticks = 0;

    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

    const bool allowed =
        driver->is_enabled &&
        driver->controller_owner == NULL &&
        driver->discovery_owner == NULL;

    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (!allowed) {
      xSemaphoreGiveRecursive(driver->mux);
      return false;
    }
  }

  /* Only the logical controller owner may block here without the mutex. */
  if (!xSemaphoreTake(driver->rx_rdm_ready, wait_ticks)) {
    if (mux_held) {
      xSemaphoreGiveRecursive(driver->mux);
    }
    return false;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const bool allowed =
      driver->is_enabled &&
      (controller_owned
           ? driver->controller_owner == this_task &&
                 (driver->discovery_owner == NULL ||
                  driver->discovery_owner == this_task)
           : driver->controller_owner == NULL &&
                 driver->discovery_owner == NULL);

  const bool acquired =
      allowed &&
      dmx_rx_pool_acquire(&driver->rx_pool,
                          DMX_RX_FRAME_KIND_RDM, lease);

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!allowed) {
    /* The READY frame has not been consumed. */
    xSemaphoreGive(driver->rx_rdm_ready);
  }

  if (mux_held) {
    xSemaphoreGiveRecursive(driver->mux);
  }

  if (!acquired) {
    /* Do not restore an inconsistent token without a READY frame. */
    return false;
  }

  if (!dmx_driver_lease_acquired(dmx_num)) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    dmx_rx_pool_release(&driver->rx_pool, lease);
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    memset(lease, 0, sizeof(*lease));
    return false;
  }

  return true;
}

bool dmx_pool_release_lease(dmx_port_t dmx_num, dmx_rx_lease_t *lease) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");
  DMX_CHECK(lease != NULL, false, "lease is null");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  /* Serialize lease validation, release and invalidation under the pool
   * spinlock. Releasing an RX lease must not depend on the driver mutex. */
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const bool released = dmx_rx_pool_release(&driver->rx_pool, lease);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  /* Update the registry outside the pool critical section. */
  if (released) dmx_driver_lease_released(dmx_num);

  return released;
}

bool dmx_rdm_request_is_recent(const dmx_rx_lease_t *lease) {
  const int64_t observed = lease->metadata.completion_observed_us;
  const int64_t now = dmx_timer_get_micros_since_boot();
  return observed > 0 && now >= observed &&
      now - observed < RDM_TIMING_RESPONDER_MAX;
}

bool dmx_pending_rdm_release(dmx_port_t port, dmx_driver_t *driver) {
  (void)port;
  if (driver->rx_responder_snapshot != NULL) return false;
  memset(&driver->rx_pending_rdm_lease, 0,
         sizeof(driver->rx_pending_rdm_lease));
  driver->rx_pending_rdm_owner = NULL;
  driver->rx_pending_rdm_valid = false;
  return true;
}

/* Caller owns the mutex and the source pool lease. */
static bool dmx_pending_rdm_store(dmx_port_t port, dmx_driver_t *driver,
                                  dmx_rx_lease_t *lease) {
  dmx_rx_lease_t view = *lease;
  const size_t size = view.metadata.size;
  if (size == 0 || size > sizeof(driver->rx_pending_rdm_data)) {
    dmx_pool_release_lease(port, lease);
    return false;
  }
  memcpy(driver->rx_pending_rdm_data, view.data, size);
  if (!dmx_pool_release_lease(port, lease)) return false;
  view.owner = NULL;
  view.data = driver->rx_pending_rdm_data;
  driver->rx_pending_rdm_lease = view;
  driver->rx_pending_rdm_owner = xTaskGetCurrentTaskHandle();
  driver->rx_pending_rdm_valid = true;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  driver->trace.pending_us = dmx_timer_get_micros_since_boot();
#endif
  return true;
}

/* Both entry points hold a lifetime guard throughout the transaction. */
static size_t DMX_RDM_TASK_ATTR send_num_guarded(dmx_port_t dmx_num, size_t size,
                               const char **reason) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  if (reason) *reason = "driver-disabled";
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), 0, "driver is not enabled");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  // Block until the mutex can be taken
  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    if (reason) *reason = "mutex-busy";
    return 0;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const TaskHandle_t owner_task = xTaskGetCurrentTaskHandle();

  const bool owner_allowed =
#ifdef DMX_HAS_AUTO_TX
      (!driver->automatic || (driver->controller_owner == owner_task &&
                              dmx_auto_granted_locked(driver))) &&
#endif
      (driver->controller_owner == NULL ||
       driver->controller_owner == owner_task) &&
      (driver->discovery_owner == NULL ||
       driver->discovery_owner == owner_task);
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!owner_allowed) {
    xSemaphoreGiveRecursive(driver->mux);
    if (reason) *reason = "owner-conflict";
    return 0;
  }

  // Block until the driver is done sending.
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  if (driver->rx_responder_snapshot)
    driver->trace.previous_tx_begin_us = dmx_timer_get_micros_since_boot();
#endif
  const bool previous_sent = dmx_wait_sent(dmx_num, dmx_ms_to_ticks(23));
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  if (driver->rx_responder_snapshot)
    driver->trace.previous_tx_end_us = dmx_timer_get_micros_since_boot();
#endif
  if (!previous_sent) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    const bool recoverable =
        driver->tx_failed &&
        driver->dmx.status != DMX_STATUS_SENDING;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    if (!recoverable) {
      xSemaphoreGiveRecursive(driver->mux);
      if (reason) *reason = "previous-tx-unconfirmed";
      return 0;
    }
  }

  // Normalize the public size before any parser accesses the TX buffer.
  if (size == 0 || size > DMX_PACKET_SIZE_MAX) {
    size = DMX_PACKET_SIZE_MAX;
  }

  // Determine if the packet was an RDM packet
  bool is_rdm;
  rdm_header_t header;
  is_rdm = rdm_read_header_from_data(driver->dmx.data, size, &header);
  if (is_rdm && !rdm_cc_is_valid(header.cc)) {
    is_rdm = false;
  }

  /* Reject impossible durations before arming turnaround or touching TX. */
  if (!is_rdm &&
      !dmx_packet_duration_valid(driver->break_len, driver->mab_len,
                                 size, dmx_uart_get_baud_rate(dmx_num))) {
    xSemaphoreGiveRecursive(driver->mux);
    if (reason) *reason = "packet-duration";
    return 0;
  }

  // Determine if this device is the controller
  const bool is_controller = !is_rdm || rdm_cc_is_request(header.cc);

  // Determine if it is necessary to set a hardware timeout alarm
  int64_t timer_alarm;
  if (is_controller) {
    if (driver->dmx.last_controller_pid != RDM_PID_DISC_UNIQUE_BRANCH) {
      if (driver->dmx.responder_sent_last ||
          driver->dmx.last_controller_pid == 0 ||
          driver->dmx.last_request_was_broadcast) {
        timer_alarm = RDM_TIMING_CONTROLLER_REQUEST_TO_REQUEST_MIN;
      } else {
        timer_alarm = RDM_TIMING_CONTROLLER_RESPONSE_LOST_MIN;
      }
    } else {
      if (driver->dmx.responder_sent_last) {
        /* Preserve the full discovery window even after a valid response.
         * Configuration may extend, but not shorten, the minimum spacing. */
        timer_alarm = RDM_TIMING_CONTROLLER_DISCOVERY_TRANSACTION_MIN;
      } else {
        timer_alarm = RDM_TIMING_CONTROLLER_DISCOVERY_TO_REQUEST_MIN;
      }
    }
  } else {
    timer_alarm = RDM_TIMING_RESPONDER_MIN;
  }

  const dmx_rx_lease_t *response = driver->rx_responder_snapshot;

  // If necessary, set an alarm to wait the minimum duration before sending
  int64_t timer_elapsed;
  const TaskHandle_t this_task_handle = xTaskGetCurrentTaskHandle();
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  int64_t timing_origin = response != NULL
      ? response->metadata.completion_observed_us
      : driver->dmx.controller_eop_timestamp;
  const int64_t now_us = dmx_timer_get_micros_since_boot();
  if (now_us < 0 || timing_origin < 0 || now_us < timing_origin ||
      (is_controller && now_us > INT64_MAX - DMX_TX_BREAK_SPACING_US)) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    xSemaphoreGiveRecursive(driver->mux);
    if (reason) *reason = "invalid-clock";
    return 0;
  }
  timer_elapsed = now_us - timing_origin;
  // Wait once for the later of the two limits. A responder always keeps
  // its request-relative window, including a no-BREAK discovery reply.
  if (is_controller && driver->dmx.next_controller_break_us > now_us) {
    const int64_t remaining = driver->dmx.next_controller_break_us - now_us;
    if (remaining > timer_alarm - timer_elapsed) {
      timing_origin = now_us;
      timer_elapsed = 0;
      timer_alarm = remaining;
    }
  }
  bool timer_ready = true;
  if (timer_elapsed < timer_alarm) {
    timer_ready =
        dmx_timer_stop(dmx_num) &&
        dmx_timer_set_counter(dmx_num, timer_elapsed) &&
        dmx_timer_set_alarm(dmx_num, timer_alarm, false);
    if (timer_ready) {
      driver->task_waiting = this_task_handle;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
      if (response) driver->trace.timer_arm_us = dmx_timer_get_micros_since_boot();
#endif
      timer_ready = dmx_timer_start(dmx_num, DMX_TIMER_TURNAROUND);
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
      if (response && timer_ready)
        driver->trace.started_us = dmx_timer_get_micros_since_boot();
#endif
    }
    if (!timer_ready) {
      driver->task_waiting = NULL;
    }
  }
  const bool discovery_response_wait = is_controller &&
      driver->controller_rx_window && driver->controller_rx_is_discovery &&
      driver->controller_rx_complete;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!timer_ready) {
    xSemaphoreGiveRecursive(driver->mux);
    if (reason) *reason = "turnaround-timer-failure";
    return 0;
  }

  // Block if an alarm was set
  if (timer_elapsed < timer_alarm) {
    uint32_t timer_result = DMX_ERR_TIMEOUT;
    TickType_t watchdog = dmx_ms_to_ticks(20);
    if (discovery_response_wait) {
      /* C2.9 F09: allow the selected discovery floor plus tick phase and
       * one tick of delivery allowance; retain a finite watchdog. */
      const uint64_t remaining = (uint64_t)(timer_alarm - timer_elapsed);
      const uint64_t rate = configTICK_RATE_HZ;
      const uint64_t finite_max = (uint64_t)portMAX_DELAY - 1;
      uint64_t budget = finite_max;
      if (rate && remaining <= (UINT64_MAX - 999999) / rate) {
        budget = (remaining * rate + 999999) / 1000000;
        budget = budget >= finite_max - 2 ? finite_max : budget + 2;
      }
      if (budget > watchdog) watchdog = (TickType_t)budget;
    }
    const bool notified =
        xTaskNotifyWait(0, UINT32_MAX, &timer_result, watchdog);
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    if (response) driver->trace.timer_resume_us = dmx_timer_get_micros_since_boot();
#endif

    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
    driver->task_waiting = NULL;
    const bool timer_cancelled =
        dmx_timer_cancel(dmx_num, DMX_TIMER_TURNAROUND);
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (!timer_cancelled || (notified && timer_result != DMX_OK)) {
      xSemaphoreGiveRecursive(driver->mux);
      if (reason) *reason = "turnaround-timer-failure";
      return 0;
    }

    if (!notified) {
      xSemaphoreGiveRecursive(driver->mux);
      if (reason) *reason = "turnaround-timeout";
      return 0;
    }
  }

  // Recalculate elapsed time after the timer wait.
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const int64_t wake_us = dmx_timer_get_micros_since_boot();
  const bool wake_clock_valid = wake_us >= now_us && wake_us >= timing_origin;
  timer_elapsed = wake_clock_valid ? wake_us - timing_origin : 0;
  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  if (!wake_clock_valid) {
    xSemaphoreGiveRecursive(driver->mux);
    if (reason) *reason = "invalid-clock";
    return 0;
  }

  // The wait already stopped its timer. An early notification cannot
  // authorize either a short controller interval or a premature response.
  if (timer_elapsed < timer_alarm) {
    xSemaphoreGiveRecursive(driver->mux);
    if (reason) *reason = "early-notification";
    return 0;
  }

  // Return early if it is too late to send a response packet
  if (!is_controller) {
    if (timer_elapsed > RDM_TIMING_RESPONDER_MAX) {
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
      if (response) {
        driver->trace.deadline_gate = 2;
        driver->trace.gate_us = wake_us;
      }
#endif
      xSemaphoreGiveRecursive(driver->mux);
      if (reason) *reason = "response-deadline";
      return 0;
    }
  }

  // Determine the size of the packet to send
  if (is_rdm) {
    if (header.cc == RDM_CC_DISC_COMMAND_RESPONSE &&
        header.pid == RDM_PID_DISC_UNIQUE_BRANCH) {
      size = header.message_len;  // Send an RDM_PID_DISC_UNIQUE_BRANCH response
    } else {
      size = header.message_len + 2;  // Send a standard RDM packet
    }
  } else if (size == 0 || size > DMX_PACKET_SIZE_MAX) {
    size = DMX_PACKET_SIZE_MAX;  // Send a standard DMX packet
  }
  // Commit TX state only after the final transaction check.
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));
  const char *failure = NULL;
  if (!driver->is_enabled) {
    failure = "driver-disabled";
  } else if (is_controller &&
             driver->dmx.next_controller_break_us >
                 dmx_timer_get_micros_since_boot()) {
    /* A response may complete while the turnaround timer is waiting. */
    failure = "controller-spacing-changed";
  } else if (is_controller && driver->is_controller && driver->controller_rx_window &&
             driver->controller_tx_done_observed_us > 0 &&
             (driver->uart_isr_active ||
              (dmx_uart_get_interrupt_status(dmx_num) & DMX_INTR_RX_ALL) != 0 ||
              dmx_uart_get_rxfifo_len(dmx_num) != 0)) {
    /* Let the existing ISR finish before it can lose a pending RX boundary. */
    failure = "controller-rx-pending";
  } else if (is_controller && driver->is_controller && driver->controller_rx_window &&
             driver->controller_tx_done_observed_us > 0 &&
             !driver->controller_rx_complete &&
             driver->controller_rx_started &&
             (dmx_timer_get_micros_since_boot() < driver->controller_tx_done_observed_us ||
              dmx_timer_get_micros_since_boot() - driver->controller_tx_done_observed_us <
                  DMX_CONTROLLER_RESPONSE_BUDGET_US)) {
    /* Bound incomplete activity by the provisional normal-response envelope. */
    failure = "controller-rx-incomplete";
  } else if (response != NULL) {
    if (is_controller)
      failure = "invalid-response";
    else if (!dmx_rdm_request_is_current_locked(driver, response))
      failure = "stale-request";
    else if (!dmx_rdm_request_is_recent(response)) {
      failure = "response-deadline";
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
      driver->trace.deadline_gate = 3;
      driver->trace.gate_us = dmx_timer_get_micros_since_boot();
#endif
    }
    else if ((dmx_uart_get_interrupt_status(dmx_num) & DMX_INTR_RX_ALL) != 0 ||
             dmx_uart_get_rxfifo_len(dmx_num) != 0)
      failure = "rx-activity";
  }
  if (!failure && !dmx_timer_stop(dmx_num)) {
    failure = "tx-timer-recovery-failure";
  }
  /* Timer recovery is fallible and consumes time. Revalidate before
   * invalidating RX ownership, while the lease is still available. */
  if (!failure && response && !dmx_rdm_request_is_recent(response)) {
    failure = "response-deadline";
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    driver->trace.deadline_gate = 3;
    driver->trace.gate_us = dmx_timer_get_micros_since_boot();
#endif
  }
  if (failure) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
    xSemaphoreGiveRecursive(driver->mux);
    if (reason) *reason = failure;
    return 0;
  }
  driver->tx_failed = false;
  driver->controller_rx_window = false;
  driver->controller_rx_is_discovery = false;
  driver->controller_rx_started = false;
  driver->controller_rx_complete = false;
#ifdef DMX_HAS_AUTO_TX
  if (driver->automatic) driver->automatic->status.phase = DMX_AUTO_RDM_TX;
#endif
  driver->rx_request_observed_us = 0;
  driver->rx_request_sequence = 0;
  driver->rx_dmx_at_capacity = false;
  // TX takes ownership of the shared position. Do not retain an incomplete
  // capture after that position has been repurposed for transmission.
  if (driver->rx_active_index != DMX_RX_POOL_INVALID_INDEX) {
    dmx_rx_pool_abort_active_isr(&driver->rx_pool, driver->rx_active_index);
    driver->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
  }
  driver->is_controller = is_controller;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  if (response != NULL) {
    driver->trace.tx_commit_us = dmx_timer_get_micros_since_boot();
    driver->trace.tx_done_us = 0;
  }
#endif
  driver->dmx.size = size;
  if (is_controller) {
    const rdm_pid_t pid = is_rdm ? header.pid : 0;
    driver->dmx.last_controller_pid = pid;
    driver->dmx.last_request_was_broadcast =
        is_rdm && rdm_uid_is_broadcast(&header.dest_uid);
    driver->dmx.responder_sent_last = false;
    if (pid != 0) {
      ++driver->rdm.tn;
      driver->controller_tx_done_observed_us = 0;
      driver->controller_dub_start_observed_us = 0;
      driver->controller_rx_sequence_min = driver->rx_pool.next_sequence;
    }
  } else {
    driver->dmx.last_responder_pid = header.pid;
    driver->dmx.responder_sent_last = true;
  }

  if (dmx_uart_get_rts(dmx_num) == 1) {
    dmx_uart_set_rts(dmx_num, 0);
  }

  // Determine if a DMX break is required and send the packet
  if (is_rdm && header.cc == RDM_CC_DISC_COMMAND_RESPONSE &&
      header.pid == RDM_PID_DISC_UNIQUE_BRANCH) {
    // RDM discovery responses do not send a DMX break - write immediately
    driver->dmx.status = DMX_STATUS_SENDING;

    int write_len = driver->dmx.size;
    dmx_uart_write_txfifo(dmx_num, driver->dmx.data, &write_len);
    driver->dmx.head = write_len;

    // Enable DMX write interrupts
    dmx_uart_enable_interrupt(dmx_num, DMX_INTR_TX_ALL);
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  } else {
    // Send the packet by starting the DMX break
    driver->dmx.head = 0;
    driver->dmx.progress = DMX_PROGRESS_IN_BREAK;
    driver->dmx.status = DMX_STATUS_SENDING;
    uint32_t tx_break_len = driver->break_len;
    driver->tx_mab_len = driver->mab_len;
    if (is_rdm) {
      if (tx_break_len < RDM_BREAK_LEN_MIN_US)
        tx_break_len = RDM_BREAK_LEN_MIN_US;
      if (tx_break_len > RDM_BREAK_LEN_MAX_US)
        tx_break_len = RDM_BREAK_LEN_MAX_US;
      if (driver->tx_mab_len < RDM_MAB_LEN_MIN_US)
        driver->tx_mab_len = RDM_MAB_LEN_MIN_US;
      if (driver->tx_mab_len > RDM_MAB_LEN_MAX_US)
        driver->tx_mab_len = RDM_MAB_LEN_MAX_US;
    }
    bool started = false;
    if (dmx_timer_set_counter(dmx_num, 0) &&
        dmx_timer_set_alarm(dmx_num, tx_break_len, true)) {
      dmx_uart_invert_tx(dmx_num, 1);
      started = dmx_timer_start(dmx_num, DMX_TIMER_TX_BREAK);
      if (is_controller) {
        // Preserve spacing even if timer start fails after BREAK assertion.
        driver->dmx.next_controller_break_us =
            dmx_timer_get_micros_since_boot() + DMX_TX_BREAK_SPACING_US;
      }
    }
    if (!started) {
      dmx_timer_stop(dmx_num);
      dmx_uart_disable_interrupt(dmx_num, DMX_INTR_TX_ALL);
      dmx_uart_clear_interrupt(dmx_num, DMX_INTR_TX_ALL);
      dmx_uart_invert_tx(dmx_num, 0);
      dmx_uart_rxfifo_reset(dmx_num);
      dmx_uart_set_rts(dmx_num, 1);
      driver->dmx.progress = DMX_PROGRESS_STALE;
      driver->dmx.head = DMX_HEAD_WAITING_FOR_BREAK;
      driver->dmx.status = DMX_STATUS_IDLE;
      driver->tx_failed = true;
#ifdef DMX_HAS_AUTO_TX
      if (driver->automatic) dmx_auto_timer_fault_locked(driver);
#endif
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
      xSemaphoreGiveRecursive(driver->mux);
      if (reason) *reason = "tx-timer-start-failure";
      return 0;
    }
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  }

  // Give the mutex back
  xSemaphoreGiveRecursive(driver->mux);
  if (reason) *reason = NULL;
  return size;
}

size_t dmx_send_num(dmx_port_t dmx_num, size_t size) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  return send_num_guarded(dmx_num, size, NULL);
}

size_t DMX_RDM_TASK_ATTR dmx_send_num_with_reason(dmx_port_t dmx_num, size_t size,
                                const char **reason) {
  if (reason) *reason = "driver-unavailable";
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  return send_num_guarded(dmx_num, size, reason);
}

size_t dmx_send(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, 0);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), 0, "driver is not enabled");

  return dmx_send_num(dmx_num, DMX_PACKET_SIZE);
}

bool dmx_tx_is_idle(dmx_port_t dmx_num) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false,
            "driver is not installed");
  DMX_CHECK(dmx_driver_is_enabled(dmx_num), false,
            "driver is not enabled");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  if (!xSemaphoreTakeRecursive(driver->mux, 0)) {
    return false;
  }

  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const TaskHandle_t owner_task = xTaskGetCurrentTaskHandle();
  const bool idle =
#ifdef DMX_HAS_AUTO_TX
      !driver->automatic &&
#endif
      (driver->controller_owner == NULL ||
       driver->controller_owner == owner_task) &&
      (driver->discovery_owner == NULL ||
       driver->discovery_owner == owner_task) &&
      driver->dmx.status == DMX_STATUS_IDLE;

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
  xSemaphoreGiveRecursive(driver->mux);

  return idle;
}

bool dmx_wait_sent(dmx_port_t dmx_num, TickType_t wait_ticks) {
  DMX_DRIVER_GUARD_OR_RETURN(dmx_num, false);
  DMX_CHECK(dmx_num < DMX_NUM_MAX, false, "dmx_num error");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), false, "driver is not installed");

  dmx_driver_t *const driver = dmx_driver[dmx_num];

  // Block until the mutex can be taken
  TimeOut_t timeout;
  vTaskSetTimeOutState(&timeout);
  if (!xSemaphoreTakeRecursive(driver->mux, wait_ticks)) {
    return false;
  }

  if (wait_ticks && xTaskCheckForTimeOut(&timeout, &wait_ticks)) {
    xSemaphoreGiveRecursive(driver->mux);
    return false;
  }

  /* Do not replace the controller's TX waiter during its transaction. */
  taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

  const TaskHandle_t owner_task = xTaskGetCurrentTaskHandle();

  const bool owner_allowed =
      (driver->controller_owner == NULL ||
       driver->controller_owner == owner_task) &&
      (driver->discovery_owner == NULL ||
       driver->discovery_owner == owner_task);

#ifdef DMX_HAS_AUTO_TX
  const dmx_auto_state_t *automatic = driver->automatic;
  const uint64_t ticket = automatic ? automatic->status.started : 0;
  const bool waiting_auto = automatic && ticket != automatic->status.completed;
#endif
  const bool already_sent =
      !driver->tx_failed &&
      driver->dmx.status != DMX_STATUS_SENDING;

  taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

  if (!owner_allowed) {
    xSemaphoreGiveRecursive(driver->mux);
    return already_sent;
  }

  /* Notifications are wake-up hints, not proof of TX completion.
   * Always verify the actual transmission state. */
  bool result = false;
  const TaskHandle_t this_task = xTaskGetCurrentTaskHandle();

  for (;;) {
    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (driver->dmx.status != DMX_STATUS_SENDING
#ifdef DMX_HAS_AUTO_TX
        || (waiting_auto && automatic->status.completed >= ticket)
#endif
    ) {
      result = !driver->tx_failed;
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
      break;
    }

    if (wait_ticks == 0) {
      taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));
      break;
    }

    driver->task_waiting = this_task;
    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    const bool notified =
        xTaskNotifyWait(0, UINT32_MAX, NULL, wait_ticks);

    taskENTER_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (driver->task_waiting == this_task) {
      driver->task_waiting = NULL;
    }

    result = driver->dmx.status != DMX_STATUS_SENDING;
#ifdef DMX_HAS_AUTO_TX
    if (waiting_auto && automatic->status.completed >= ticket) result = true;
#endif
    const bool failed = driver->tx_failed;
    result = result && !failed;

    taskEXIT_CRITICAL(DMX_SPINLOCK(dmx_num));

    if (result || failed || !notified) {
      break;
    }

    if (wait_ticks != portMAX_DELAY &&
        xTaskCheckForTimeOut(&timeout, &wait_ticks)) {
      break;
    }
  }

  xSemaphoreGiveRecursive(driver->mux);
  return result;
}
