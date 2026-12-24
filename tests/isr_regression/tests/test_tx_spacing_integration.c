/* Production send and TX_DONE. Simulate timer notification and line time. */
#define DMX_TEST_ISR_UNLOCK_HOOK
#include "isr_driver.h"
#include <string.h>
#include "test_framework.h"
#include "rdm/responder/include/queue_internal.h"
void dmx_uart_txfifo_reset(dmx_port_t p) { (void)p; }
#include "lifecycle_extract.inc"

extern uint64_t hm_timer_counter, hm_timer_alarm;
extern int64_t hm_break_at;
extern unsigned hm_break_count;
bool hm_timer_running(void);
void hm_timer_fire(int64_t advance);
void hm_timer_fail(int step);
static bool timer_initialized;
static unsigned waits;
static int early, timeout, early_alarm;
static bool turnaround_stop_fault;

BaseType_t hm_spacing_wait(uint32_t *value) {
  ++waits;
  CHECK(hm_driver.task_waiting != NULL);
  CHECK(hm_timer_alarm > hm_timer_counter);
  if (timeout) return pdFALSE;
  const unsigned before = hm_notify.count;
  TaskHandle_t waiter = hm_driver.task_waiting;
  const int64_t delay =
      (int64_t)(hm_timer_alarm - hm_timer_counter);

  if (early) {
    /* Independent injection of a premature task notification. */
    hm_now_us += delay - early;
    if (value) *value = DMX_OK;
    return pdTRUE;
  }

  if (turnaround_stop_fault) hm_timer_fail(4);
  if (early_alarm) {
    /* The real ISR must reject a premature hardware alarm. */
    hm_timer_fire(delay - 1);
    CHECK(hm_notify.count == before);
    CHECK(hm_timer_running());
    hm_timer_fire((int64_t)(hm_timer_alarm - hm_timer_counter));
  } else {
    hm_timer_fire(delay);
  }

  if (hm_notify.count == before) return pdFALSE;
  CHECK(hm_notify.task == waiter);
  CHECK(hm_notify.action == eSetValueWithOverwrite);
  if (value) *value = hm_notify.value;
  return pdTRUE;
}
static void reset_tx(void) {
  if (timer_initialized) {
    CHECK(dmx_timer_stop(0));
    CHECK(dmx_timer_deinit(0));
  }
  hm_reset(false);
  hm_now_us = 5000000000LL;
  CHECK(dmx_timer_init(0, &hm_driver, 0));
  timer_initialized = true;
  hm_driver.break_len = 92;
  hm_driver.mab_len = 12;
  hm_driver.dmx.data[0] = 0;
  waits = hm_break_count = 0;
  timeout = early = early_alarm = 0;
  turnaround_stop_fault = false;
}
static void done(int64_t duration) {
  const int64_t end = hm_now_us + duration;
  unsigned alarms = 0;
  while (hm_timer_running()) {
    CHECK(++alarms <= 2);
    if (alarms > 2) return;
    CHECK(hm_timer_alarm >= hm_timer_counter);
    hm_timer_fire((int64_t)(hm_timer_alarm - hm_timer_counter));
  }
  CHECK(hm_now_us <= end);
  hm_now_us = end;
  hm_hw_status |= DMX_INTR_TX_DONE;
  dmx_uart_isr(&hm_driver);
  CHECK(hm_driver.dmx.status == DMX_STATUS_IDLE);
  CHECK(!hm_guards && !hm_mutex_depth && !hm_driver.task_waiting);
}
static void short_and_full(void) {
  reset_tx();
  CHECK(dmx_send_num(0, 2) == 2 && !waits && hm_break_count == 1);
  for (int n = 1; n <= 26; ++n) {
    const int64_t start = hm_break_at;
    const int64_t length = 92 + 12 + 44 * (int64_t)hm_driver.dmx.size;
    done(length);
    const unsigned before = waits;
    CHECK(dmx_send_num(0, n) == (size_t)n);
    CHECK(waits == before + 1);
    CHECK(hm_break_at - start == (length + 176 > 1205 ? length + 176 : 1205));
  }
  done(1300);
  hm_now_us += 400;
  const unsigned before = waits;
  CHECK(dmx_send_num(0, 513) == 513 && waits == before);
  done(22700);
  const int64_t end = hm_now_us;
  CHECK(dmx_send_num(0, 2) == 2 && hm_break_at == end + 176);
}
static void failed_wait(void) {
  reset_tx();
  CHECK(dmx_send_num(0, 2) == 2);
  const int64_t first = hm_break_at;
  done(192);
  timeout = 1;
  CHECK(!dmx_send_num(0, 2) && hm_break_count == 1);
  timeout = 0; early = 1;
  CHECK(!dmx_send_num(0, 2) && hm_break_count == 1);
  CHECK(!hm_driver.task_waiting && !hm_mutex_depth && !hm_guards);
  CHECK(hm_driver.dmx.status == DMX_STATUS_IDLE);
  CHECK(!hm_timer_running());
  early = 0;
  CHECK(dmx_send_num(0, 2) == 2 && hm_break_at == first + 1205);

  /* Separate regression: premature hardware alarm. */
  reset_tx();
  CHECK(dmx_send_num(0, 2) == 2);
  const int64_t alarm_first = hm_break_at;
  done(192);
  early_alarm = 1;
  CHECK(dmx_send_num(0, 2) == 2);
  CHECK(hm_break_at == alarm_first + 1205);
  CHECK(!hm_driver.task_waiting);
  early_alarm = 0;
  done(192);
  CHECK(!hm_timer_running());
}
static void mixed(void) {
  reset_tx();
  CHECK(dmx_send_num(0, 2) == 2);
  const int64_t first = hm_break_at;
  done(192);
  size_t n = rdm_build(hm_driver.dmx.data, 0, RDM_CC_GET_COMMAND, false, RDM_PID_DEVICE_INFO);
  CHECK(dmx_send_num(0, n) == n && hm_break_at == first + 1205);
  done(1332);
  const int64_t end = hm_now_us;
  hm_driver.dmx.data[0] = 0;
  CHECK(dmx_send_num(0, 2) == 2 && hm_break_at == end + 3000);
  done(192);
  const int64_t floor = hm_driver.dmx.next_controller_break_us;
  const int64_t request_end = hm_now_us;
  n = rdm_build(hm_driver.dmx.data, 0, RDM_CC_GET_COMMAND_RESPONSE, false, RDM_PID_DEVICE_INFO);
  CHECK(dmx_send_num(0, n) == n && hm_break_at == request_end + 176);
  CHECK(hm_driver.dmx.next_controller_break_us == floor);
  done(1332);
  hm_now_us = request_end + 2001;
  CHECK(!dmx_send_num(0, n) && hm_break_count == 4);
}
static void lifecycle_and_discovery(void) {
  reset_tx();
  CHECK(dmx_send_num(0, 2) == 2);
  const int64_t start = hm_break_at;
  done(192);
  CHECK(dmx_driver_disable(0));
  CHECK(!dmx_send_num(0, 2) && hm_break_count == 1);
  CHECK(dmx_driver_enable(0));
  CHECK(dmx_send_num(0, 2) == 2 && hm_break_at == start + 1205);
  done(192);
  const int64_t floor = hm_driver.dmx.next_controller_break_us;
  const uint8_t uid[] = {1,2,3,4,5,6};
  size_t n = disc_response_build(hm_driver.dmx.data, 7, uid);
  CHECK(dmx_send_num(0, n) == n && hm_break_count == 2);
  CHECK(hm_driver.dmx.next_controller_break_us == floor);
  done(1056);
  reset_tx();
  n = rdm_build(hm_driver.dmx.data, 12, RDM_CC_DISC_COMMAND, true, RDM_PID_DISC_UNIQUE_BRANCH);
  CHECK(dmx_send_num(0, n) == n);
  done(1860);
  const int64_t end = hm_now_us;
  hm_driver.dmx.data[0] = 0;
  CHECK(dmx_send_num(0, 2) == 2 && hm_break_at == end + 5800);
}
static void reasons(void) {
  reset_tx();
  const char *why = NULL;
  size_t n = rdm_build(hm_driver.dmx.data, 0, RDM_CC_GET_COMMAND_RESPONSE,
                       false, RDM_PID_DEVICE_INFO);
  dmx_rx_lease_t lease = {0};
  lease.valid = true;
  lease.kind = DMX_RX_FRAME_KIND_RDM;
  lease.metadata.sequence = hm_driver.rx_request_sequence = 1;
  lease.metadata.completion_observed_us = hm_driver.rx_request_observed_us = hm_now_us;
  hm_driver.rx_responder_snapshot = &lease;
#define REJECT(label) do { \
  CHECK(!dmx_send_num_with_reason(0, n, &why)); \
  CHECK(why && !strcmp(why, label)); \
  CHECK(!hm_guards && !hm_mutex_depth && !hm_break_count && !hm_driver.task_waiting); \
} while (0)
  hm_mutex_busy = true;
  REJECT("mutex-busy");
  hm_mutex_busy = false;
  hm_driver.controller_owner = (TaskHandle_t)&lease;
  REJECT("owner-conflict");
  hm_driver.controller_owner = NULL;
  timeout = 1;
  REJECT("turnaround-timeout");
  timeout = 0; early = 1;
  REJECT("early-notification");
  early = 0;
  hm_now_us++;
  hm_driver.rx_request_sequence++;
  REJECT("stale-request");
  hm_driver.rx_request_sequence--;
  hm_fifo_len = 1;
  REJECT("rx-activity");
  hm_fifo_len = 0;
  hm_now_us = lease.metadata.completion_observed_us + 2000;
  hm_driver.dmx.controller_eop_timestamp = hm_now_us;
  REJECT("response-deadline");
  hm_now_us--;
  CHECK(dmx_send_num_with_reason(0, n, &why) == n && !why);
  CHECK(hm_break_count == 1);
#undef REJECT
}
static void timing_boundaries(void) {
  for (int delta = -1; delta <= 1; ++delta) {
    reset_tx();
    CHECK(dmx_send_num(0, 2) == 2);
    const int64_t start = hm_break_at;
    done(192);
    hm_now_us = start + 1205 + delta;
    CHECK(dmx_send_num(0, 2) == 2);
    CHECK(hm_break_at == start + 1205 + (delta > 0 ? delta : 0));
    CHECK(waits == (delta < 0));
    done(192);
  }

  const int offsets[] = {175, 176, 177, 1999, 2000, 2001};
  for (size_t i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
    reset_tx();
    const int64_t origin = hm_now_us;
    const int elapsed = offsets[i];
    const size_t n = rdm_build(hm_driver.dmx.data, 0, RDM_CC_GET_COMMAND_RESPONSE,
                               false, RDM_PID_DEVICE_INFO);
    dmx_rx_lease_t request = {0};
    request.valid = true;
    request.kind = DMX_RX_FRAME_KIND_RDM;
    request.metadata.sequence = hm_driver.rx_request_sequence = 1;
    request.metadata.completion_observed_us = hm_driver.rx_request_observed_us = origin;
    hm_driver.rx_responder_snapshot = &request;
    hm_now_us += elapsed;
    const char *why = NULL;
    const size_t sent = dmx_send_num_with_reason(0, n, &why);
    if (elapsed < 2000) {
      CHECK(sent == n && !why && hm_break_count == 1);
      CHECK(hm_break_at == origin + (elapsed < 176 ? 176 : elapsed));
      CHECK(waits == (elapsed < 176));
      done(1332);
    } else {
      CHECK(!sent && !hm_break_count && why && !strcmp(why, "response-deadline"));
    }
    hm_driver.rx_responder_snapshot = NULL;
    CHECK(!hm_driver.task_waiting && !hm_guards && !hm_mutex_depth);
  }
}

static void disable_during_capture(void) {
  reset_tx();
  isr_dmx_frame(24, 0x31); isr_break();
  dmx_rx_lease_t held;
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_DMX, &held));
  isr_byte(0); isr_byte(0x44);
  CHECK(hm_driver.rx_active_index != DMX_RX_POOL_INVALID_INDEX);
  hm_driver.uart_isr_active = true;
  CHECK(!dmx_driver_disable(0) && hm_driver.is_enabled);
  hm_driver.uart_isr_active = false;
  CHECK(dmx_driver_disable(0));
  CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
  CHECK(dmx_driver_enable(0));
  isr_byte(0x99); isr_break();
  CHECK(!hm_driver.rx_pool.dmx_ready.count);
  CHECK(held.metadata.size == 25 && held.data[24] == 0x31);
  CHECK(dmx_rx_pool_release(&hm_driver.rx_pool, &held));
  CHECK(!hm_guards && !hm_mutex_depth);
}

static unsigned tx_at_unlock;
static size_t interleaved_send;
static void (*after_unlock)(void);
static void commit_tx(void) {
  interleaved_send = dmx_send_num(0, 7);
}

void hm_after_isr_unlock(void) {
  if (tx_at_unlock && --tx_at_unlock == 0) after_unlock();
}

static void tx_from_ready_callback(dmx_port_t port, void *context,
                                  BaseType_t *awoken) {
  (void)port; (void)context; (void)awoken;
  ++hm_callbacks;
  commit_tx();
}

static void rx_tx_interleavings(void) {
  for (unsigned boundary = 0; boundary < 6; ++boundary) {
    reset_tx();
    interleaved_send = 0;
    after_unlock = commit_tx;
    uint8_t rdm[260];
    size_t rdm_size = 0;
    if (boundary == 5) {
      rdm_size = rdm_build(rdm, 0, RDM_CC_GET_COMMAND, false,
                           RDM_PID_DEVICE_INFO);
      isr_break();
      isr_bytes(rdm, rdm_size - 1);
    } else if (boundary == 4) {
      isr_break();
    } else {
      isr_dmx_frame(3, 0x31);
    }
    if (boundary == 0 || boundary >= 3) tx_at_unlock = 2;
    if (boundary == 1) hm_on_dmx_ready = commit_tx;
    if (boundary == 2) hm_driver.rx_ready_callback = tx_from_ready_callback;
    if (boundary == 5) {
      isr_byte(rdm[rdm_size - 1]);
      CHECK(!hm_rd.count && !hm_request.count);
      CHECK(hm_driver.rx_request_sequence == 0);
    } else if (boundary >= 3) {
      isr_byte(0);
    } else {
      isr_break();
    }
    CHECK(interleaved_send == 7 && hm_break_count == 1);
    CHECK(hm_driver.dmx.status == DMX_STATUS_SENDING);
    CHECK(hm_driver.dmx.progress == DMX_PROGRESS_IN_BREAK);
    CHECK(hm_driver.dmx.head == 0 && hm_driver.dmx.size == 7);
    CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
    CHECK(hm_driver.rx_pool.dropped_total == (boundary >= 3 ? 1u : 0u));
    CHECK(hm_callbacks == (boundary == 2));
    if (boundary < 3) {
      dmx_rx_lease_t lease;
      CHECK(hm_dm.count == 1 && hm_mixed.count == 1);
      if (dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_DMX, &lease)) {
        CHECK(lease.metadata.size == 4 && lease.data[3] == 0x31);
        CHECK(dmx_rx_pool_release(&hm_driver.rx_pool, &lease));
      } else {
        CHECK(false);
      }
    }
  }
}

static void return_bus_to_rx(void) {
  CHECK(dmx_receive_dmx(0, NULL, 0, 0) == 0);
}

static void turnaround_during_rdm_decode(void) {
  reset_tx();
  uint8_t rdm[260];
  const size_t size = rdm_build(rdm, 0, RDM_CC_GET_COMMAND, false,
                                RDM_PID_DEVICE_INFO);
  isr_break();
  isr_bytes(rdm, size - 1);
  hm_rts = 0;
  after_unlock = return_bus_to_rx;
  tx_at_unlock = 2;
  isr_byte(rdm[size - 1]);
  CHECK(hm_rts == 1 && hm_driver.dmx.progress == DMX_PROGRESS_STALE);
  CHECK(hm_driver.dmx.head == DMX_HEAD_WAITING_FOR_BREAK);
  CHECK(!hm_rd.count && !hm_request.count);
  CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
  CHECK(hm_driver.rx_pool.dropped_total == 1);
}


static void check_fault_cleanup(void) {
  CHECK(hm_driver.dmx.status == DMX_STATUS_IDLE);
  CHECK(!hm_driver.task_waiting);
  CHECK(!hm_mutex_depth);
  CHECK(!hm_guards);
}

static void check_fault_recovery(void) {
  hm_timer_fail(0);
  hm_now_us += 10000;
  CHECK(dmx_send_num(0, 2) == 2);
  done(192);
  CHECK(!hm_driver.tx_failed);
  CHECK(!hm_timer_running());
  check_fault_cleanup();
}

static void timer_faults(void) {
  /* Initial BREAK programming. */
  for (int step = 1; step <= 3; ++step) {
    reset_tx();
    const int64_t floor = hm_driver.dmx.next_controller_break_us;
    hm_timer_fail(step);
    CHECK(!dmx_send_num(0, 2));
    if (step < 3) {
      CHECK(hm_break_count == 0);
      CHECK(hm_driver.dmx.next_controller_break_us == floor);
    } else {
      CHECK(hm_break_count == 1);
      CHECK(hm_driver.dmx.next_controller_break_us ==
            hm_break_at + 1205);
    }
    check_fault_cleanup();
    CHECK(hm_rts == 1);
    CHECK(!hm_timer_running());
    check_fault_recovery();
  }

  /* Turnaround programming. */
  for (int step = 1; step <= 3; ++step) {
    reset_tx();
    CHECK(dmx_send_num(0, 2) == 2);
    done(192);
    const unsigned before = hm_break_count;
    hm_timer_fail(step);
    CHECK(!dmx_send_num(0, 2));
    CHECK(hm_break_count == before);
    check_fault_cleanup();
    CHECK(!hm_timer_running());
    check_fault_recovery();
  }

  /* BREAK-to-MAB programming. */
  for (int step = 1; step <= 2; ++step) {
    reset_tx();
    CHECK(dmx_send_num(0, 2) == 2);
    hm_timer_fail(step);
    hm_timer_fire(92);
    CHECK(hm_driver.tx_failed);
    CHECK(hm_rts == 1);
    CHECK(!hm_timer_running());
    check_fault_cleanup();
    check_fault_recovery();
  }

  /* MAB-to-DATA: counter reset or stop failure. */
  const int steps[] = {1, 4};
  for (unsigned i = 0; i < 2; ++i) {
    reset_tx();
    CHECK(dmx_send_num(0, 2) == 2);
    hm_timer_fire(92);
    CHECK(hm_driver.dmx.progress == DMX_PROGRESS_IN_MAB);
    hm_timer_fail(steps[i]);
    hm_timer_fire(12);
    CHECK(hm_driver.tx_failed);
    CHECK(hm_rts == 1);
    check_fault_cleanup();

    /* Late UART completion must not erase the failure. */
    hm_hw_status |= DMX_INTR_TX_DONE;
    dmx_uart_isr(&hm_driver);
    CHECK(hm_driver.tx_failed);
    check_fault_cleanup();

    check_fault_recovery();
  }
}


static void turnaround_stop_failure(void) {
  reset_tx();
  CHECK(dmx_send_num(0, 2) == 2);
  done(192);

  const unsigned before = hm_break_count;

  turnaround_stop_fault = true;
  CHECK(!dmx_send_num(0, 2));
  CHECK(hm_break_count == before);
  check_fault_cleanup();

  turnaround_stop_fault = false;
  hm_timer_fail(0);

  /* Recovery must happen through the production send path. */
  hm_now_us += 10000;
  const size_t sent = dmx_send_num(0, 2);
  CHECK(sent == 2);

  if (sent == 2) {
    done(192);
    CHECK(!hm_driver.tx_failed);
    CHECK(!hm_timer_running());
    check_fault_cleanup();
  }
}

int main(void) {
  TF_RUN(turnaround_stop_failure);

  TF_RUN(timer_faults);

  TF_RUN(rx_tx_interleavings);
  TF_RUN(turnaround_during_rdm_decode);
  TF_RUN(timing_boundaries);
  TF_RUN(disable_during_capture);
  TF_RUN(reasons);
  TF_RUN(lifecycle_and_discovery);
  TF_RUN(short_and_full);
  TF_RUN(failed_wait);
  TF_RUN(mixed);
  return tf_finish(0,0,0);
}
