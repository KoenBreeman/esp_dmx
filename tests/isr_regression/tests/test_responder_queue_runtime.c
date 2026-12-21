/* Actual ISR, consumer, dispatcher, queue and codec; TX edges are simulated. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "isr_driver.h"
#include "rdm/responder.h"
#include "rdm/lease_access.h"
#include "dmx/hal/include/nvs.h"
#include "rdm/responder/include/queue_internal.h"
#include "test_framework.h"
void dmx_uart_txfifo_reset(dmx_port_t p) { (void)p; }
#include "lifecycle_extract.inc"

static size_t tx_size;
static bool fail_start, fail_done;
static uint8_t tn, source;
const rdm_uid_t *rdm_uid_get(dmx_port_t p) { (void)p; return &hm_driver.uid; }
bool dmx_driver_is_accessible(dmx_port_t p) { return p == 0; }
bool dmx_nvs_set(dmx_port_t p, rdm_sub_device_t s, rdm_pid_t pid,
                 const void *data, size_t n) {
  (void)p; (void)s; (void)pid; (void)data; (void)n; return true;
}
size_t dmx_send_num_with_reason(dmx_port_t p, size_t n, const char **reason) {
  *reason = NULL;
  (void)p; tx_size = n; return fail_start ? 0 : n;
}
bool dmx_wait_sent(dmx_port_t p, TickType_t t) { (void)p; (void)t; return !fail_done; }

static void reset(size_t capacity) {
  hm_reset(false);
  hm_driver.uid = (rdm_uid_t){0x05e0, 0x01020304};
  tx_size = 0; fail_start = fail_done = false; tn = 254; source = 9;
  assert(rdm_register_queued_message(0, capacity, NULL, NULL));
}
static void cleanup(void) {
  rdm_queue_reset_locked(&hm_driver);
  hm_driver.rdm.queue = NULL;
  for (size_t i = 0; i < hm_driver.device.root.parameter_count; ++i) {
    dmx_parameter_t *p = hm_driver.device.root.parameters[i];
    if (p->type == DMX_PARAMETER_TYPE_DYNAMIC) free(p->data);
    free(p);
  }
  free(hm_driver.device.root.parameters);
  hm_driver.device.root.parameters = NULL;
  hm_driver.device.root.parameter_count = 0;
}
static bool poll(uint8_t status, uint16_t sd, size_t pdl) {
  uint8_t f[260];
  size_t n = rdm_build(f, pdl, RDM_CC_GET_COMMAND, false, RDM_PID_QUEUED_MESSAGE);
  f[14] = source; f[15] = ++tn;
  f[18] = sd >> 8; f[19] = (uint8_t)sd;
  if (pdl) f[24] = status;
  unsigned sum = 0;
  for (size_t i = 0; i < n-2; ++i) sum += f[i];
  f[n-2] = sum >> 8; f[n-1] = (uint8_t)sum;
  isr_break(); isr_bytes(f,n);
  assert(rdm_receive_request(0, 0));
  bool sent = rdm_send_response(0);
  CHECK(!hm_driver.rx_pending_rdm_valid && !hm_driver.rx_responder_snapshot);
  CHECK(!hm_driver.rdm.queue ||
        (!hm_driver.rdm.queue->busy && !hm_driver.rdm.queue->staged));
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
  return sent;
}
static void response(rdm_pid_t pid, rdm_sub_device_t sd, rdm_cc_t cc,
                     rdm_response_type_t type, uint8_t count,
                     const uint8_t *pd, size_t pdl) {
  rdm_header_t h = {0};
  CHECK(rdm_read_header_from_data(hm_driver.dmx.data, tx_size, &h));
  CHECK(h.pid == pid && h.sub_device == sd && h.cc == cc);
  CHECK(h.response_type == type && h.message_count == count);
  CHECK(h.tn == tn && h.pdl == pdl && tx_size == 26 + pdl);
  CHECK(h.dest_uid.man_id == 0x05e0 && h.dest_uid.dev_id == (0x09090900u | source));
  CHECK(rdm_uid_is_eq(&h.src_uid, &hm_driver.uid));
  if (pdl) CHECK(memcmp(hm_driver.dmx.data + 24, pd, pdl) == 0);
}
static void nack(rdm_nr_t reason, rdm_sub_device_t sd, uint8_t count) {
  uint8_t pd[] = {reason >> 8, reason & 0xFF};
  response(RDM_PID_QUEUED_MESSAGE, sd, RDM_CC_GET_COMMAND_RESPONSE,
           RDM_RESPONSE_TYPE_NACK_REASON, count, pd, 2);
}
static void t_raw_and_replay(void) {
  reset(3);
  uint8_t pd[] = {0x12, 0x34};
  uint8_t want[] = {0x12, 0x34};
  uint8_t fault[] = {0, RDM_NR_HARDWARE_FAULT};
  CHECK(rdm_queue_push_response(0, 0x8001, 1, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 1, pd, 2));
  pd[0] = 0; /* immutable, copied at enqueue */
  CHECK(rdm_queue_push_response(0, 0x8001, RDM_SUB_DEVICE_ALL, RDM_CC_SET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 2, NULL, 0));
  CHECK(rdm_queue_push_response(0, 0x8002, 1, RDM_CC_SET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_NACK_REASON, 2, fault, 2));
  CHECK(!rdm_queue_push_response(0, 0x8003, 0, RDM_CC_GET_COMMAND_RESPONSE,
                                RDM_RESPONSE_TYPE_ACK, 0, NULL, 0));
  CHECK(rdm_queue_pop(0) == 0 && rdm_queue_size(0) == 3);
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE,
           RDM_RESPONSE_TYPE_ACK, 3, NULL, 0);
  CHECK(rdm_queue_size(0) == 3);
  CHECK(poll(RDM_STATUS_ERROR, 0, 1)); /* status threshold doesn't filter ready queue */
  response(0x8001, RDM_SUB_DEVICE_ALL, RDM_CC_SET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 2, NULL, 0);
  source = 7; /* replay uses current requesting identity and TN */
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(0x8001, RDM_SUB_DEVICE_ALL, RDM_CC_SET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 2, NULL, 0);
  CHECK(rdm_queue_size(0) == 2 && rdm_queue_previous(0) == 0x8001);
  CHECK(poll(RDM_STATUS_WARNING, 0, 1));
  response(0x8002, 1, RDM_CC_SET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_NACK_REASON, 1, fault, 2);
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(0x8002, 1, RDM_CC_SET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_NACK_REASON, 1, fault, 2);
  CHECK(poll(RDM_STATUS_ADVISORY, 0, 1));
  response(0x8001, 1, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, want, 2);
  CHECK(rdm_queue_size(0) == 0);
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  cleanup();
}
static void t_failure_boundary_lifecycle(void) {
  reset(2);
  uint8_t pd[231]; memset(pd, 0xAB, sizeof pd);
  CHECK(rdm_queue_push_response(0, 0x8001, 0, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 0, pd, 231));
  CHECK(!rdm_queue_push_response(0, 0x8002, 0, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 0, pd, 232));
  CHECK(!rdm_queue_push_response(0, 0x8002, 0, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 0, pd, SIZE_MAX));
  CHECK(!rdm_queue_push_response(0, 0x8002, RDM_SUB_DEVICE_ALL, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 0, NULL, 0));
  CHECK(!rdm_queue_push_response(0, 0x8002, 0, RDM_CC_SET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_NACK_REASON, 0, pd, 1));
  CHECK(!rdm_queue_push_response(0, 0x8002, 0, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK_TIMER, 0, pd, 2));
  CHECK(poll(RDM_STATUS_ERROR, 0, 2)); nack(RDM_NR_FORMAT_ERROR, 0, 1);
  CHECK(poll(0xff, 0, 1)); nack(RDM_NR_DATA_OUT_OF_RANGE, 0, 1);
  CHECK(rdm_queue_size(0) == 1);
  fail_start = true;
  CHECK(!poll(RDM_STATUS_ERROR, 0, 1));
  CHECK(rdm_queue_size(0) == 1 && !hm_driver.rdm.queue->last_valid);
  fail_start = false; fail_done = true;
  CHECK(!poll(RDM_STATUS_ERROR, 0, 1));
  CHECK(rdm_queue_size(0) == 1 && !hm_driver.rdm.queue->last_valid);
  fail_done = false;
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(0x8001, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, pd, 231);
  CHECK(rdm_queue_size(0) == 0 && hm_driver.rdm.queue->last_valid);
  CHECK(rdm_queue_push_response(0, 0x8002, 0, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 0, pd, 231));
  CHECK(dmx_driver_disable(0));
  CHECK(rdm_queue_size(0) == 0 && !hm_driver.rdm.queue->last_valid);
  CHECK(!rdm_queue_push_response(0, 0x8002, 0, RDM_CC_GET_COMMAND_RESPONSE,
                               RDM_RESPONSE_TYPE_ACK, 0, pd, 231));
  CHECK(dmx_driver_enable(0));
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  cleanup();
}
static void t_empty_without_storage(void) {
  reset(0);
  CHECK(!hm_driver.rdm.queue);
  CHECK(poll(RDM_STATUS_NONE, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE,
           RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE,
           RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  cleanup();
}

static void t_saturation(void) {
  reset(256);
  for (int i=0; i<256; ++i)
    CHECK(rdm_queue_push_response(0, 0x8001, 0, RDM_CC_GET_COMMAND_RESPONSE,
                                   RDM_RESPONSE_TYPE_ACK, 0, NULL, 0));
  CHECK(rdm_queue_size(0)==255);
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(0x8001,0,RDM_CC_GET_COMMAND_RESPONSE,RDM_RESPONSE_TYPE_ACK,255,NULL,0);
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(0x8001,0,RDM_CC_GET_COMMAND_RESPONSE,RDM_RESPONSE_TYPE_ACK,254,NULL,0);
  cleanup();
}
static uint64_t ticket;
static uint32_t estimate;
static bool replace_timer, try_remove;
static size_t defer_handler(dmx_port_t port, const rdm_parameter_definition_t *def,
                            const rdm_header_t *h, const dmx_rx_lease_t *lease) {
  (void)def; (void)lease;
  size_t n = rdm_defer_response(port, h, estimate, &ticket);
  if (!n) return rdm_write_nack_reason(port, h, RDM_NR_BUFFER_FULL);
  CHECK(!rdm_complete_response(port, ticket, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  CHECK(!rdm_response_pending(port, ticket));
  if (try_remove) CHECK(!dmx_device_remove(port, h->sub_device));
  if (replace_timer) return rdm_write_nack_reason(port, h, RDM_NR_FORMAT_ERROR);
  return n;
}
static bool issue_timer_for(uint32_t ms, rdm_cc_t cc, uint16_t sd) {
  uint8_t f[260];
  estimate = ms;
  size_t n = rdm_build(f, 0, cc, false, 0x8051);
  f[15] = ++tn; f[18] = sd >> 8; f[19] = (uint8_t)sd;
  unsigned sum = 0;
  for (size_t i = 0; i < n-2; ++i) sum += f[i];
  f[n-2] = sum >> 8; f[n-1] = (uint8_t)sum;
  isr_break(); isr_bytes(f,n);
  assert(rdm_receive_request(0, 0));
  bool sent = rdm_send_response(0);
  CHECK(!hm_driver.rdm.queue->provisional && !hm_driver.rdm.queue->active_request);
  CHECK(!hm_guards && !hm_leases && !hm_mutex_depth);
  return sent;
}
static bool issue_timer(uint32_t ms, rdm_cc_t cc) {
  return issue_timer_for(ms, cc, 0);
}
static void t_remove_target(void) {
  reset(3);
  static const rdm_parameter_definition_t def = {
    .pid_cc = RDM_CC_GET_SET, .get.handler = defer_handler, .set.handler = defer_handler
  };
  for (int i = 1; i <= 2; ++i) {
    assert(dmx_parameter_add(0, i, 0x8051, DMX_PARAMETER_TYPE_STATIC, NULL, 0));
    assert(rdm_definition_set(0, i, 0x8051, &def));
  }
  try_remove = true;
  CHECK(issue_timer_for(100, RDM_CC_GET_COMMAND, 2));
  try_remove = false;
  const uint64_t a = ticket;
  CHECK(issue_timer_for(100, RDM_CC_GET_COMMAND, 1));
  const uint64_t b = ticket;
  CHECK(issue_timer_for(100, RDM_CC_GET_COMMAND, 2));
  const uint64_t c = ticket;
  CHECK(hm_driver.rdm.queue->reserved == 3 && !rdm_queue_size(0));
  CHECK(!dmx_device_remove(0, 1));
  CHECK(dmx_device_remove(0, 2));
  CHECK(!dmx_device_remove(0, 2));
  CHECK(hm_driver.rdm.queue->reserved == 1 && rdm_queue_size(0) == 2);
  CHECK(!rdm_response_pending(0, a) && !rdm_response_pending(0, c));
  CHECK(rdm_response_pending(0, b));
  CHECK(dmx_device_add(0, 2));
  CHECK(!rdm_complete_response(0, a, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  CHECK(!rdm_complete_response(0, c, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  CHECK(rdm_complete_response(0, b, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  CHECK(dmx_device_remove(0, 2));
  const uint8_t reason[] = {0, RDM_NR_SUB_DEVICE_OUT_OF_RANGE};
  fail_done = true;
  CHECK(!poll(RDM_STATUS_ERROR, 0, 1) && rdm_queue_size(0) == 3);
  fail_done = false;
  for (int count = 2; count >= 1; --count) {
    CHECK(poll(RDM_STATUS_ERROR, 0, 1));
    response(0x8051, 2, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_NACK_REASON, count, reason, 2);
  }
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(0x8051, 1, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  CHECK(dmx_device_remove(0, 1));
  cleanup();
}
static void t_timer(void) {
  reset(2);
  static const rdm_parameter_definition_t def = {
    .pid_cc = RDM_CC_GET_SET, .get.handler = defer_handler, .set.handler = defer_handler
  };
  assert(dmx_parameter_add(0, 0, 0x8051, DMX_PARAMETER_TYPE_STATIC, NULL, 0));
  assert(rdm_definition_set(0, 0, 0x8051, &def));
  const uint8_t delay[] = {0, 2}, max[] = {255,255}, fault[] = {0,RDM_NR_HARDWARE_FAULT};
  CHECK(issue_timer(0, RDM_CC_GET_COMMAND) && !ticket);
  CHECK(issue_timer(6553501, RDM_CC_GET_COMMAND) && !ticket);
  CHECK(issue_timer(101, RDM_CC_GET_COMMAND));
  response(0x8051, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK_TIMER, 0, delay, 2);
  uint64_t first = ticket;
  CHECK(first && !rdm_queue_size(0));
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  CHECK(issue_timer(6553500, RDM_CC_SET_COMMAND));
  response(0x8051, 0, RDM_CC_SET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK_TIMER, 0, max, 2);
  uint64_t second = ticket;
  CHECK(second && second != first && !rdm_queue_push(0, 1));
  CHECK(issue_timer(1, RDM_CC_GET_COMMAND) && !ticket);
  CHECK(!rdm_complete_response(0, first, RDM_RESPONSE_TYPE_ACK, fault, SIZE_MAX));
  CHECK(!rdm_complete_response(0, second, RDM_RESPONSE_TYPE_NACK_REASON, fault, 1));
  CHECK(rdm_complete_response(0, second, RDM_RESPONSE_TYPE_NACK_REASON, fault, 2));
  CHECK(!rdm_complete_response(0, second, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  uint8_t data[231]; memset(data, 0x5a, sizeof data);
  CHECK(rdm_complete_response(0, first, RDM_RESPONSE_TYPE_ACK, data, sizeof data));
  fail_done = true;
  CHECK(!poll(RDM_STATUS_ERROR, 0, 1));
  CHECK(rdm_queue_size(0) == 2);
  fail_done = false;
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(0x8051, 0, RDM_CC_SET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_NACK_REASON, 1, fault, 2);
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(0x8051, 0, RDM_CC_SET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_NACK_REASON, 1, fault, 2);
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(0x8051, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, data, sizeof data);
  fail_start = true;
  CHECK(!issue_timer(1, RDM_CC_GET_COMMAND));
  CHECK(!rdm_complete_response(0, ticket, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  fail_start = false; fail_done = true;
  CHECK(!issue_timer(1, RDM_CC_GET_COMMAND));
  CHECK(!hm_driver.rdm.queue->reserved);
  fail_done = false; replace_timer = true;
  CHECK(issue_timer(100, RDM_CC_GET_COMMAND) && !hm_driver.rdm.queue->reserved);
  CHECK(ticket && !rdm_response_pending(0, ticket));
  replace_timer = false;
  const uint8_t one_unit[] = {0, 1};
  CHECK(issue_timer(99, RDM_CC_GET_COMMAND));
  response(0x8051, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK_TIMER, 0, one_unit, 2);
  CHECK(rdm_complete_response(0, ticket, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  CHECK(issue_timer(100, RDM_CC_GET_COMMAND));
  response(0x8051, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK_TIMER, 0, one_unit, 2);
  CHECK(rdm_response_pending(0, ticket));
  const int64_t start = hm_now_us;
  hm_now_us = start + 120000;
  CHECK(rdm_queue_size(0) == 0);
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(RDM_PID_STATUS_MESSAGE, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, NULL, 0);
  CHECK(rdm_response_pending(0, ticket));
  hm_now_us = start + 150000;
  CHECK(rdm_complete_response(0, ticket, RDM_RESPONSE_TYPE_ACK, data, 2));
  CHECK(!rdm_response_pending(0, ticket) && rdm_queue_size(0) == 1);
  CHECK(poll(RDM_STATUS_ERROR, 0, 1));
  response(0x8051, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, data, 2);
  CHECK(poll(RDM_STATUS_GET_LAST_MESSAGE, 0, 1));
  response(0x8051, 0, RDM_CC_GET_COMMAND_RESPONSE, RDM_RESPONSE_TYPE_ACK, 0, data, 2);
  CHECK(issue_timer(100, RDM_CC_GET_COMMAND));
  first = ticket;
  CHECK(dmx_driver_disable(0) && dmx_driver_enable(0));
  CHECK(issue_timer(100, RDM_CC_GET_COMMAND));
  CHECK(!rdm_response_pending(0, first));
  CHECK(!rdm_complete_response(0, first, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  CHECK(rdm_complete_response(0, ticket, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  cleanup();
}
int main(void) {
  TF_RUN(t_timer); TF_RUN(t_remove_target);
  TF_RUN(t_raw_and_replay); TF_RUN(t_failure_boundary_lifecycle); TF_RUN(t_empty_without_storage);
  TF_RUN(t_saturation);
  return tf_finish(0,0,0);
}
