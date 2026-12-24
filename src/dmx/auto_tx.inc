#if defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
#endif

/* Experimental backend. Included by io.c only for the instrumented host HAL.
 * All *_locked calls, including UART completion, hold the port spinlock.
 * Only task code takes mux. Never take mux while holding the spinlock. */
typedef struct dmx_auto_state {
  dmx_auto_status_t status;
  dmx_driver_guard_t pin;
  size_t size;
  uint32_t brk, mab;
  int64_t last_nsc, due;
  bool mixed, reserved, armed;
  uint8_t master[DMX_PACKET_SIZE_MAX];
} dmx_auto_state_t;

static int64_t DMX_ISR_ATTR auto_later(int64_t a, int64_t b) { return a > b ? a : b; }

static bool DMX_ISR_ATTR auto_cancel_locked(dmx_driver_t *d) {
  dmx_auto_state_t *a = d->automatic;
  ++d->alarm_epoch;
  if (a->armed && !dmx_auto_alarm_cancel(d->dmx_num)) {
    a->status.phase = DMX_AUTO_FAULT;
    return false;
  }
  a->armed = false;
  return true;
}

static bool DMX_ISR_ATTR auto_arm_locked(dmx_driver_t *d, dmx_auto_phase_t phase,
                            int64_t now, int64_t due) {
  dmx_auto_state_t *a = d->automatic;
  a->due = auto_later(now + 1, due);
  if (a->armed || a->due - now > UINT32_MAX ||
      !dmx_auto_alarm_arm(d->dmx_num, ++d->alarm_epoch, (uint32_t)(a->due - now))) {
    a->status.phase = DMX_AUTO_FAULT;
    return false;
  }
  a->armed = true;
  a->status.phase = phase;
  return true;
}

static int64_t DMX_ISR_ATTR auto_earliest_locked(const dmx_driver_t *d) {
  return auto_later(d->dmx.next_controller_break_us,
                    d->dmx.controller_eop_timestamp + 176);
}

static bool DMX_ISR_ATTR auto_schedule_locked(dmx_driver_t *d, int64_t now) {
  dmx_auto_state_t *a = d->automatic;
  if (a->status.stopping || a->reserved) {
    a->status.phase = DMX_AUTO_RESERVED;
    return true;
  }
  int64_t next = a->last_nsc ? a->last_nsc + a->status.effective_us : now;
  return auto_arm_locked(d, DMX_AUTO_INTERVAL, now,
                         auto_later(next, auto_earliest_locked(d)));
}

bool dmx_auto_start(dmx_port_t port, const void *frame, size_t size,
                    uint32_t interval_ms, bool mixed) {
  if ((unsigned)port >= DMX_NUM_MAX || !frame || !size ||
      size > DMX_PACKET_SIZE_MAX || *(const uint8_t *)frame || !interval_ms) return false;
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!dmx_driver_is_installed(port) || !xSemaphoreTakeRecursive(d->mux, 0))
    return false;
#if defined(ESP_PLATFORM)
  dmx_auto_state_t *a = heap_caps_calloc(
      1, sizeof(*a), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
  dmx_auto_state_t *a = calloc(1, sizeof(*a));
#endif
  if (!a) {
    xSemaphoreGiveRecursive(d->mux);
    return false;
  }
  a->size = size;
  a->mixed = mixed;
  a->status.version = 1;
  memcpy(a->master, frame, size);
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  bool ok = !d->automatic && d->is_enabled && !d->controller_owner &&
            !d->discovery_owner && !d->sniffer.is_enabled && !d->task_waiting &&
            !d->rx_pending_rdm_valid && !d->rx_responder_snapshot &&
            d->dmx.status == DMX_STATUS_IDLE;
  if (ok) {
    a->brk = d->break_len;
    a->mab = d->mab_len;
    if (mixed) {
      if (a->brk < 176) a->brk = 176;
      if (a->brk > 352) a->brk = 352;
      if (a->mab < 12) a->mab = 12;
      if (a->mab > 88) a->mab = 88;
    }
    const int64_t requested = (int64_t)interval_ms * 1000;
    const int64_t wire = (int64_t)a->brk + a->mab + 44 * size + 176;
    // Leave scheduling margin below the one-second NSC refresh limit.
    const int64_t period = auto_later(wire, auto_later(DMX_TX_BREAK_SPACING_US,
                                        requested < 990000 ? requested : 990000));
    ok = a->brk >= 92 && a->mab >= 12 && period <= 990000;
    if (ok) {
      a->status.effective_us = (uint32_t)period;
      a->status.clamped = period != requested;
      d->automatic = a;
      ok = auto_schedule_locked(d, dmx_timer_get_micros_since_boot());
      if (ok) {
        a->pin = _dmx_driver_guard;
        _dmx_driver_guard.driver = NULL;
      } else {
        d->automatic = NULL;
      }
    }
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  xSemaphoreGiveRecursive(d->mux);
  if (!ok) free(a);
  return ok;
}

bool dmx_auto_update(dmx_port_t port, size_t offset, const void *values, size_t count) {
  if (!values || !count || !offset || (unsigned)port >= DMX_NUM_MAX) return false;
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  dmx_auto_state_t *a = _dmx_driver_guard.driver->automatic;
  const bool ok = a && !a->status.stopping && a->status.phase != DMX_AUTO_FAULT &&
                  offset < a->size && count <= a->size - offset;
  if (ok) {
    memcpy(a->master + offset, values, count);
    ++a->status.version;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return ok;
}

bool dmx_auto_status(dmx_port_t port, dmx_auto_status_t *status) {
  if (!status || (unsigned)port >= DMX_NUM_MAX) return false;
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  const dmx_auto_state_t *a = _dmx_driver_guard.driver->automatic;
  *status = a ? a->status : (dmx_auto_status_t){.phase = DMX_AUTO_STOPPED};
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  return true;
}

void DMX_ISR_ATTR dmx_auto_timer_fault_locked(dmx_driver_t *d) {
  dmx_auto_state_t *a = d->automatic;
  if (!a) return;
  ++d->alarm_epoch;
  if (a->status.phase == DMX_AUTO_BREAK || a->status.phase == DMX_AUTO_MAB) {
    dmx_uart_invert_tx(d->dmx_num, 0);
    dmx_uart_set_rts(d->dmx_num, 1);
    d->tx_failed = true;
    d->dmx.status = DMX_STATUS_IDLE;
    d->dmx.progress = DMX_PROGRESS_STALE;
  }
  a->status.phase = DMX_AUTO_FAULT;
}

void DMX_ISR_ATTR dmx_auto_alarm_locked(dmx_driver_t *d, uint64_t epoch, int64_t now) {
  dmx_auto_state_t *a = d->automatic;
  if (!a || !a->armed || epoch != d->alarm_epoch || !d->is_enabled) return;
  const dmx_port_t p = d->dmx_num;
  a->armed = false;
  if (now < a->due) {
    const dmx_auto_phase_t phase = a->status.phase;
    if (!auto_arm_locked(d, phase, now, a->due)) {
      a->status.phase = phase;
      dmx_auto_timer_fault_locked(d);
    }
    return;
  }
  switch (a->status.phase) {
    case DMX_AUTO_INTERVAL:
      if (a->reserved || a->status.stopping || d->controller_owner ||
          d->dmx.status == DMX_STATUS_SENDING) {
        a->status.phase = DMX_AUTO_FAULT;
        return;
      }
      if (now < auto_earliest_locked(d)) {
        auto_schedule_locked(d, now);
        return;
      }
      memcpy(d->dmx.data, a->master, a->size);
      d->dmx.size = a->size;
      d->rx_request_observed_us = 0;
      d->rx_request_sequence = 0;
      d->rx_dmx_at_capacity = false;
      if (d->rx_active_index != DMX_RX_POOL_INVALID_INDEX) {
        dmx_rx_pool_abort_active_isr(&d->rx_pool, d->rx_active_index);
        d->rx_active_index = DMX_RX_POOL_INVALID_INDEX;
      }
      d->is_controller = true;
      d->dmx.last_controller_pid = 0;
      d->dmx.last_request_was_broadcast = false;
      d->dmx.responder_sent_last = false;
      d->dmx.head = 0;
      d->tx_failed = false;
      d->dmx.status = DMX_STATUS_SENDING;
      d->dmx.progress = DMX_PROGRESS_IN_BREAK;
      d->tx_mab_len = a->mab;
      dmx_uart_set_rts(p, 0);
      dmx_uart_invert_tx(p, 1);
      now = dmx_timer_get_micros_since_boot();
      // Preserve BREAK spacing even if the alarm cannot be armed.
      d->dmx.next_controller_break_us = now + DMX_TX_BREAK_SPACING_US;
      if (!auto_arm_locked(d, DMX_AUTO_BREAK, now, now + a->brk)) {
        d->tx_failed = true;
        dmx_uart_invert_tx(p, 0);
        dmx_uart_set_rts(p, 1);
        d->dmx.status = DMX_STATUS_IDLE;
        d->dmx.progress = DMX_PROGRESS_STALE;
        return;
      }
      if (a->last_nsc && now - a->last_nsc > 1000000) a->status.missed_refresh = true;
      a->last_nsc = now;
      ++a->status.started;
      break;
    case DMX_AUTO_BREAK:
      dmx_uart_invert_tx(p, 0);
      if (!auto_arm_locked(d, DMX_AUTO_MAB, now, now + a->mab)) {
        dmx_uart_set_rts(p, 1);
        d->tx_failed = true;
        d->dmx.status = DMX_STATUS_IDLE;
        d->dmx.progress = DMX_PROGRESS_STALE;
        return;
      }
      d->dmx.progress = DMX_PROGRESS_IN_MAB;
      break;
    case DMX_AUTO_MAB: {
      int n = (int)d->dmx.size;
      d->dmx.progress = DMX_PROGRESS_IN_DATA;
      dmx_uart_write_txfifo(p, d->dmx.data, &n);
      d->dmx.head = n;
      a->status.phase = DMX_AUTO_DATA;
      dmx_uart_enable_interrupt(p, DMX_INTR_TX_ALL);
      break;
    }
    default:
      a->status.phase = DMX_AUTO_FAULT;
  }
}

void DMX_ISR_ATTR dmx_auto_done_locked(dmx_driver_t *d, int64_t now) {
  dmx_auto_state_t *a = d->automatic;
  if (!a) return;
  if (a->status.phase == DMX_AUTO_DATA) {
    a->status.completed = a->status.started;
    auto_schedule_locked(d, now);
  } else if (a->status.phase == DMX_AUTO_RDM_TX) {
    a->status.phase = DMX_AUTO_RDM_WAIT;
    const bool dub = d->dmx.last_controller_pid == RDM_PID_DISC_UNIQUE_BRANCH;
    const int64_t guard = dub ? RDM_TIMING_CONTROLLER_DISCOVERY_TRANSACTION_MIN : d->dmx.last_request_was_broadcast ? 176 : 3000;
    d->dmx.next_controller_break_us =
        auto_later(d->dmx.next_controller_break_us, now + guard);
  }
}

// Called under mux, before waiting for a previous frame. A forced refresh
// uses the next interval interrupt without consuming a discovery attempt.
bool dmx_auto_reserve(dmx_driver_t *d) {
  const dmx_port_t p = d->dmx_num;
  taskENTER_CRITICAL(DMX_SPINLOCK(p));
  dmx_auto_state_t *a = d->automatic;
  if (!a) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(p));
    return true;
  }
  bool ok = a->mixed && !a->reserved && !a->status.stopping &&
            a->status.phase != DMX_AUTO_FAULT && !d->controller_owner &&
            (!d->discovery_owner || d->discovery_owner == xTaskGetCurrentTaskHandle());
  if (ok && a->status.phase == DMX_AUTO_INTERVAL) {
    const int64_t now = dmx_timer_get_micros_since_boot();
    // Evaluate the refresh requirement before cancelling the interval.
    const bool refresh =
        !a->last_nsc || now - a->last_nsc >= 920000 ||
        ((now - a->last_nsc >= a->status.effective_us ||
          now >= a->due) &&
         a->status.started == a->status.completed);
    ok = auto_cancel_locked(d);
    if (ok && refresh) {
      const uint64_t completed = a->status.completed;
      ok = auto_arm_locked(d, DMX_AUTO_INTERVAL, now, auto_earliest_locked(d));
      if (ok) {
        TimeOut_t timeout;
        TickType_t remaining = dmx_ms_to_ticks(35);
        const TaskHandle_t waiter = xTaskGetCurrentTaskHandle();
        vTaskSetTimeOutState(&timeout);

        // Notifications are hints; require a newly completed NSC frame.
        while (a->status.completed == completed &&
               a->status.phase != DMX_AUTO_FAULT && remaining) {
          d->task_waiting = waiter;
          taskEXIT_CRITICAL(DMX_SPINLOCK(p));
          const bool notified =
              xTaskNotifyWait(0, UINT32_MAX, NULL, remaining);
          taskENTER_CRITICAL(DMX_SPINLOCK(p));

          if (d->task_waiting == waiter) d->task_waiting = NULL;

          if (a->status.completed != completed ||
              a->status.phase == DMX_AUTO_FAULT ||
              !notified ||
              xTaskCheckForTimeOut(&timeout, &remaining)) {
            break;
          }
        }

        ok = a->status.completed != completed &&
             a->status.phase == DMX_AUTO_INTERVAL &&
             d->dmx.status == DMX_STATUS_IDLE &&
             auto_cancel_locked(d);
      }
    }
    if (ok) a->status.phase = DMX_AUTO_RESERVED;
  }
  if (ok) a->reserved = true;
  taskEXIT_CRITICAL(DMX_SPINLOCK(p));
  return ok;
}

bool dmx_auto_granted_locked(const dmx_driver_t *d) {
  const dmx_auto_state_t *a = d->automatic;
  return !a || (a->reserved && a->status.phase == DMX_AUTO_RESERVED &&
                !a->status.stopping && d->dmx.status == DMX_STATUS_IDLE);
}

void dmx_auto_resume_locked(dmx_driver_t *d) {
  dmx_auto_state_t *a = d->automatic;
  if (!a || !a->reserved) return;
  a->reserved = false;
  if (a->status.phase == DMX_AUTO_RDM_TX) {
    // Completion unconfirmed. Never resume over an outstanding exchange.
    a->status.phase = DMX_AUTO_FAULT;
    return;
  }
  if (a->status.phase == DMX_AUTO_RESERVED || a->status.phase == DMX_AUTO_RDM_WAIT) {
    const int64_t now = dmx_timer_get_micros_since_boot();
    d->dmx.next_controller_break_us =
        auto_later(d->dmx.next_controller_break_us, now + 176);
    auto_schedule_locked(d, now);
  }
}

bool dmx_auto_stop(dmx_port_t port, TickType_t wait_ticks) {
  if ((unsigned)port >= DMX_NUM_MAX) return false;
  DMX_DRIVER_GUARD_OR_RETURN(port, false);
  dmx_driver_t *d = _dmx_driver_guard.driver;
  if (!xSemaphoreTakeRecursive(d->mux, 0)) return false;
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  dmx_auto_state_t *a = d->automatic;
  if (!a) {
    taskEXIT_CRITICAL(DMX_SPINLOCK(port));
    xSemaphoreGiveRecursive(d->mux);
    return true;
  }
  bool ok = !a->reserved;
  if (ok) {
    a->status.stopping = true;
    if (a->status.phase == DMX_AUTO_INTERVAL || a->status.phase == DMX_AUTO_FAULT)
      ok = auto_cancel_locked(d);
  }
  const bool needs_wait = ok && d->dmx.status != DMX_STATUS_IDLE;
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  if (needs_wait) {
    // Transmission success and safe quiescence are distinct.
    // The final locked checks determine whether teardown is safe.
    (void)dmx_wait_sent(port, wait_ticks);
  }
  taskENTER_CRITICAL(DMX_SPINLOCK(port));
  if (ok && !a->armed && !d->uart_isr_active && d->dmx.status == DMX_STATUS_IDLE) {
    ++d->alarm_epoch;
    d->automatic = NULL;
  } else {
    ok = false;
  }
  taskEXIT_CRITICAL(DMX_SPINLOCK(port));
  if (ok) {
    dmx_driver_guard_release(&a->pin);
    free(a);
  }
  xSemaphoreGiveRecursive(d->mux);
  return ok;
}
