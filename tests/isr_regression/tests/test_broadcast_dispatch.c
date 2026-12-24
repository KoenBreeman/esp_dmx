/* Fix 09: production ISR -> pool -> IO -> responder dispatch.
 * Application parameter definitions/handlers and hardware/RTOS are mocked.
 * No claim of real task concurrency or hardware timing. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "isr_driver.h"
#include "rdm/responder.h"
#include "rdm/include/uid.h"
#include "test_framework.h"

static unsigned calls, nack_calls, boot_calls;
static rdm_pid_t order[8];
static uint16_t address;
static bool muted;
static int foreign_owner;

const rdm_uid_t *rdm_uid_get(dmx_port_t p) { (void)p; return &hm_driver.uid; }
bool dmx_sub_device_exists(dmx_port_t p, dmx_device_num_t n) { (void)p; (void)n; return false; }
dmx_parameter_t *dmx_parameter_get_entry(dmx_port_t p, dmx_device_num_t n, rdm_pid_t pid) {
  (void)p; (void)n; (void)pid; return NULL;
}
/* Application storage is absent in this fixture. The wire ALL coordinator
 * is exercised with real storage by test_responder_set and the U probe. */
size_t rdm_set_all_locked(dmx_port_t p, dmx_driver_t *driver,
                          const rdm_header_t *h, const dmx_rx_lease_t *lease,
                          bool answerless) {
  (void)p; (void)driver; (void)h; (void)lease; (void)answerless;
  return 0;
}
void rdm_set_boot_loader(dmx_port_t p) { (void)p; ++boot_calls; }
size_t rdm_write_nack_reason(dmx_port_t p, const rdm_header_t *h, rdm_nr_t reason) {
  (void)p; (void)h; (void)reason; ++nack_calls; return 28;
}
size_t rdm_write_ack(dmx_port_t p, const rdm_header_t *h, const char *f, const void *pd, size_t n) {
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  if (h->cc == RDM_CC_GET_COMMAND) {
    hm_now_us += 25;
    return rdm_build(hm_driver.dmx.data, 0, RDM_CC_GET_COMMAND_RESPONSE,
                     false, h->pid);
  }
#endif
  (void)p; (void)h; (void)f; (void)pd; (void)n; return 26;
}
static size_t handle(dmx_port_t p, const rdm_parameter_definition_t *def,
                     const rdm_header_t *h, const dmx_rx_lease_t *lease) {
  (void)def;
  assert(calls < sizeof order / sizeof *order);
  order[calls++] = h->pid;
  if (h->pid == RDM_PID_DISC_MUTE) muted = true;
  else if (h->pid == RDM_PID_DISC_UN_MUTE) muted = false;
  else if (h->cc == RDM_CC_SET_COMMAND) {
    uint16_t value = 0;
    CHECK(rdm_read_pd_with_lease(p, lease, "w", &value, sizeof value) == sizeof value);
    address = value;
  }
  return rdm_write_ack(p, h, NULL, NULL, 0);
}
static const rdm_parameter_definition_t set_def = {
    .pid_cc = RDM_CC_GET_SET, .get = {.handler = handle}, .set = {.handler = handle}};
static const rdm_parameter_definition_t disc_def = {
    .pid_cc = RDM_CC_DISC, .get = {.handler = handle}};
static dmx_parameter_t entries[] = {
  {.pid = RDM_PID_DISC_MUTE, .definition = &disc_def},
  {.pid = RDM_PID_DISC_UN_MUTE, .definition = &disc_def},
  {.pid = RDM_PID_DISC_UNIQUE_BRANCH, .definition = &disc_def},
  {.pid = RDM_PID_DMX_START_ADDRESS, .definition = &set_def},
};
static dmx_parameter_t *parameters[] = {
  &entries[0], &entries[1], &entries[2], &entries[3],
};
static void reset(void) {
  hm_reset(false);
  hm_driver.device.root.parameters = parameters;
  hm_driver.device.root.parameter_count = 4;
  hm_driver.device.root.parameter_capacity = 4;
  hm_driver.uid = (rdm_uid_t){0x05e0, 0x01020304};
  calls = nack_calls = boot_calls = 0; address = 1; muted = false;
  memset(order, 0, sizeof order);
}
static void inject(rdm_cc_t cc, rdm_pid_t pid, uint16_t man, bool broadcast,
                   uint16_t sub, uint16_t value) {
  uint8_t f[260];
  const size_t pdl = pid == RDM_PID_DISC_UNIQUE_BRANCH ? 12 : cc == RDM_CC_SET_COMMAND ? 2 : 0;
  const size_t n = rdm_build(f, pdl, cc, broadcast, pid);
  f[3] = man >> 8; f[4] = (uint8_t)man;
  f[18] = sub >> 8; f[19] = (uint8_t)sub;
  if (pdl == 2) { f[24] = value >> 8; f[25] = (uint8_t)value; }
  if (pdl == 12) memset(f + 30, 0xff, 6);
  unsigned checksum = 0;
  for (size_t i = 0; i < n - 2; ++i) checksum += f[i];
  f[n - 2] = checksum >> 8; f[n - 1] = (uint8_t)checksum;
  isr_break(); isr_bytes(f, n);
}
static void dispatch(void) {
  assert(rdm_receive_request(0, 0));
  CHECK(!rdm_send_response(0)); /* no response, not a dispatch status */
  CHECK(!hm_driver.rx_pending_rdm_valid && hm_driver.rx_responder_snapshot == NULL);
  CHECK(!hm_driver.is_controller && hm_rts == 1 && hm_driver.dmx.status != DMX_STATUS_SENDING);
  CHECK(!rdm_send_response(0)); /* a second call cannot replay */
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
}
static void t_fifo_handlers(void) {
  reset();
  inject(RDM_CC_DISC_COMMAND, RDM_PID_DISC_MUTE, 0xffff, true, 0, 0);
  inject(RDM_CC_DISC_COMMAND, RDM_PID_DISC_UN_MUTE, 0xffff, true, 0, 0);
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0x05e0, true, 0, 123);
  isr_break(); hm_now_us += 10000;
  CHECK(hm_driver.rx_pool.rdm_ready.count == 3 && hm_rd.count == 3);
  dispatch(); CHECK(calls == 1 && muted && order[0] == RDM_PID_DISC_MUTE);
  dispatch(); CHECK(calls == 2 && !muted && order[1] == RDM_PID_DISC_UN_MUTE);
  dispatch(); CHECK(calls == 3 && address == 123 && order[2] == RDM_PID_DMX_START_ADDRESS);
  CHECK(hm_driver.rx_pool.rdm_ready.count == 0 && hm_rd.count == 0);
  CHECK(!rdm_receive_request(0, 0) && !rdm_send_response(0));
  CHECK(calls == 3 && nack_calls == 0 && boot_calls == 0);
}
static void t_pending_other_owner(void) {
  reset();
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0xffff, true, 0, 11);
  assert(rdm_receive_request(0, 0));
  TaskHandle_t owner = hm_driver.rx_pending_rdm_owner;
  const uint64_t sequence = hm_driver.rx_pending_rdm_lease.metadata.sequence;
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0xffff, true, 0, 12);
  isr_break();
  /* Simulate a different owner without pretending to model concurrent tasks. */
  hm_driver.rx_pending_rdm_owner = (TaskHandle_t)&foreign_owner;
  CHECK(!rdm_receive_request(0, 0));
  dmx_packet_t pkt = {0}; CHECK(dmx_receive_num(0, &pkt, DMX_PACKET_SIZE_MAX, 0) == 0);
  CHECK(hm_driver.rx_pending_rdm_valid && hm_driver.rx_pending_rdm_lease.metadata.sequence == sequence);
  CHECK(!rdm_send_response(0) && calls == 0);
  hm_driver.rx_pending_rdm_owner = owner;
  CHECK(!rdm_send_response(0) && calls == 1 && address == 11);
  dispatch(); CHECK(calls == 2 && address == 12);
}
static void t_stale_and_foreign(void) {
  reset();
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0x1234, true, 0, 77);
  isr_break(); CHECK(!rdm_receive_request(0, 0));
  inject(RDM_CC_DISC_COMMAND, RDM_PID_DISC_UNIQUE_BRANCH, 0xffff, true, 0, 0);
  isr_break(); CHECK(!rdm_receive_request(0, 0));
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0x05e0, false, RDM_SUB_DEVICE_ALL, 77);
  isr_break(); CHECK(!rdm_receive_request(0, 0));
  CHECK(calls == 0 && address == 1 && hm_rd.count == 0);
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0xffff, true, 0, 22);
  /* Model the sequence invalidation performed by disable; driver lifecycle is
   * tested separately, this is not a real disable/re-enable test. */
  hm_driver.rx_answerless_sequence_consumed = hm_driver.rx_pool.next_sequence - 1;
  CHECK(!rdm_receive_request(0, 0) && calls == 0);
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0xffff, true, 0, 23);
  dispatch(); CHECK(calls == 1 && address == 23);
}
static void t_old_broadcast_does_not_consume_new_identity(void) {
  reset();
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0xffff, true, 0, 55);
  inject(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0x05e0, false, 0, 0);
  const uint64_t seq = hm_driver.rx_request_sequence;
  const int64_t stamp = hm_driver.rx_request_observed_us;
  dispatch(); CHECK(calls == 1 && address == 55);
  CHECK(seq != 0 && hm_driver.rx_request_sequence == seq && hm_driver.rx_request_observed_us == stamp);
  CHECK(rdm_receive_request(0, 0));
  isr_break(); CHECK(!rdm_send_response(0) && calls == 1);
}
/* Model a foreign responder attempt at the exact mutex acquisition edge.
 * This is deterministic fault injection, not a FreeRTOS multicore test. */
static bool responder_attempted;
static void respond_while_poll_owns_mutex(void) {
  responder_attempted = true;
  assert(hm_mutex_depth == 1);
  hm_mutex_busy = true;
  CHECK(!rdm_send_response(0));
  hm_mutex_busy = false;
}
static void t_empty_dmx_poll_does_not_block_pending_broadcast(void) {
  reset();
  inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0xffff, true, 0, 123);
  assert(rdm_receive_request(0, 0));
  assert(hm_rts == 1 && hm_dm.count == 0);
  responder_attempted = false;
  hm_on_mutex_acquired = respond_while_poll_owns_mutex;
  dmx_packet_t packet = {0};
  CHECK(dmx_receive_dmx(0, &packet, DMX_PACKET_SIZE_MAX, 0) == 0);
  CHECK(!responder_attempted); /* The old empty-poll path fails here. */
  hm_on_mutex_acquired = NULL;
  if (!responder_attempted) {
    CHECK(!rdm_send_response(0)); /* Broadcast has no wire response. */
  }
  CHECK(calls == 1 && address == 123);
  CHECK(!hm_driver.rx_pending_rdm_valid && hm_driver.rx_responder_snapshot == NULL);
  CHECK(!rdm_send_response(0) && calls == 1);
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
}

#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
static bool suppress_done;
BaseType_t hm_spacing_wait(uint32_t *value) {
  if (suppress_done || hm_driver.dmx.status != DMX_STATUS_SENDING)
    return pdFALSE;
  hm_now_us += 1350;
  hm_hw_status |= DMX_INTR_TX_DONE;
  dmx_uart_isr(&hm_driver);
  hm_now_us += 70;
  if (value) *value = DMX_OK;
  return pdTRUE;
}
static void trace_request(void) {
  inject(RDM_CC_GET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0x05e0, false, 0, 0);
  assert(rdm_receive_request(0, 0));
  hm_now_us += 200;
}
static void t_trace(void) {
  reset();
  rdm_response_trace_t r = {0};
  uint32_t lost = 99;
  CHECK(!rdm_response_trace_pop(0, NULL, NULL));
  CHECK(!rdm_response_trace_pop(0, &r, &lost) && !lost);
  hm_now_us = 5000000000LL;
  trace_request();
  const int64_t request = hm_driver.rx_request_observed_us;
  CHECK(rdm_send_response(0));
  hm_mutex_busy = true;
  CHECK(rdm_response_trace_pop(0, &r, &lost) && !lost);
  hm_mutex_busy = false;
  CHECK(r.request_us == request && r.pending_us == request + 44);
  CHECK(r.dispatch_us == r.pending_us + 200 && r.sequence != 0);
  CHECK(r.handler_begin_us == r.dispatch_us && r.handler_end_us == r.dispatch_us + 25);
  CHECK(r.attempt_us == r.handler_end_us && r.tx_commit_us == r.attempt_us);
  CHECK(r.tx_done_us == r.tx_commit_us + 1350 && r.result_us == r.tx_done_us + 70);
  CHECK(r.pid == RDM_PID_DMX_START_ADDRESS && r.tn == 1 && !strcmp(r.outcome, "sent"));
  trace_request();
  isr_break();
  CHECK(!rdm_send_response(0));
  CHECK(rdm_response_trace_pop(0, &r, NULL) && !strcmp(r.outcome, "stale-request"));
  CHECK(!r.handler_begin_us && !r.tx_commit_us && !r.tx_done_us);
  trace_request();
  hm_now_us += 2000;
  CHECK(!rdm_send_response(0));
  CHECK(rdm_response_trace_pop(0, &r, NULL) && !strcmp(r.outcome, "response-deadline"));
  trace_request();
  suppress_done = true;
  CHECK(!rdm_send_response(0));
  suppress_done = false;
  CHECK(rdm_response_trace_pop(0, &r, NULL) && !strcmp(r.outcome, "tx-completion-unconfirmed"));
  CHECK(r.tx_commit_us && !r.tx_done_us);
  CHECK(!rdm_response_trace_pop(0, &r, NULL) && !hm_mutex_depth && !hm_guards);
  reset();
  const unsigned capacity = CONFIG_DMX_RDM_TRACE_DEPTH;
  uint64_t latest = 0;
  for (unsigned i = 0; i < 2 * capacity + 1; ++i) {
    calls = 0;  /* Reuse the handler's small per-request scratch array. */
    inject(RDM_CC_SET_COMMAND, RDM_PID_DMX_START_ADDRESS, 0xffff, true, 0, 22);
    latest = hm_driver.rx_pool.next_sequence - 1;
    dispatch();
    CHECK(hm_driver.trace.count == (i < capacity ? i + 1 : capacity));
    CHECK(hm_driver.trace.overwritten == (i < capacity ? 0 : i + 1 - capacity));
  }
  for (unsigned i = 0; i < capacity; ++i) {
    CHECK(rdm_response_trace_pop(0, &r, &lost) && lost == capacity + 1);
    CHECK(r.sequence == latest - capacity + 1 + i);
    CHECK(!strcmp(r.outcome, "answerless") && !r.attempt_us && !r.tx_done_us);
  }
  CHECK(!rdm_response_trace_pop(0, &r, &lost) && lost == capacity + 1);
  CHECK(!hm_mutex_depth && !hm_guards && !hm_leases);
}
#endif
int main(void) {
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  TF_RUN(t_trace);
#endif
  TF_RUN(t_empty_dmx_poll_does_not_block_pending_broadcast);
  TF_RUN(t_fifo_handlers);
  TF_RUN(t_pending_other_owner);
  TF_RUN(t_stale_and_foreign);
  TF_RUN(t_old_broadcast_does_not_consume_new_identity);
  return tf_finish(0, 0, 0);
}
