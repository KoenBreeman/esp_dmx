/* Production send and TX_DONE. Simulate timer notification and line time. */
#include "isr_driver.h"
#include <string.h>
#include "test_framework.h"
#include "rdm/responder/include/queue_internal.h"
void dmx_uart_txfifo_reset(dmx_port_t p) { (void)p; }
#include "lifecycle_extract.inc"

extern uint64_t hm_timer_counter, hm_timer_alarm;
extern int64_t hm_break_at;
extern unsigned hm_break_count;
static unsigned waits;
static int early, timeout;

BaseType_t hm_spacing_wait(void) {
  ++waits;
  CHECK(hm_driver.task_waiting != NULL);
  CHECK(hm_timer_alarm > hm_timer_counter);
  if (timeout) return pdFALSE;
  hm_now_us += (int64_t)(hm_timer_alarm - hm_timer_counter) - early;
  return pdTRUE;
}
static void reset_tx(void) {
  hm_reset(false);
  hm_now_us = 5000000000LL;
  hm_driver.break_len = 92;
  hm_driver.mab_len = 12;
  hm_driver.dmx.data[0] = 0;
  waits = hm_break_count = 0;
  timeout = early = 0;
}
static void done(int64_t duration) {
  hm_now_us += duration;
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
  CHECK(hm_driver.dmx.status == DMX_STATUS_IDLE && hm_timer_stops == 2);
  early = 0;
  CHECK(dmx_send_num(0, 2) == 2 && hm_break_at == first + 1205);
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
int main(void) {
  TF_RUN(reasons);
  TF_RUN(lifecycle_and_discovery);
  TF_RUN(short_and_full);
  TF_RUN(failed_wait);
  TF_RUN(mixed);
  return tf_finish(0,0,0);
}
