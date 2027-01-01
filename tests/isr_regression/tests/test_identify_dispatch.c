#define main existing_responder_fixture_main
#define dmx_wait_sent fixture_wait_sent
#include "test_responder_set.c"
#undef dmx_wait_sent
#undef main

#include "rdm/responder/include/device_control.h"
#include "rdm/responder/include/queue_status.h"
#include "rdm/v51/native_controls.h"

static bool fail_tx;
bool dmx_wait_sent(dmx_port_t port, TickType_t wait) {
  return !fail_tx && fixture_wait_sent(port, wait);
}

static unsigned calls;
static void legacy_callback(dmx_port_t port, rdm_header_t *req, rdm_header_t *resp,
                            void *ctx) {
  (void)port; (void)req; (void)resp; (void)ctx;
  ++calls;
}

static void broadcast_set(rdm_pid_t pid, uint16_t sd, const uint8_t *pd, size_t size) {
  uint8_t frame[260];
  const size_t n = rdm_build(frame, size, RDM_CC_SET_COMMAND, true, pid);
  frame[18] = sd >> 8;
  frame[19] = sd;
  memcpy(frame + 24, pd, size);
  unsigned sum = 0;
  for (size_t i = 0; i < n - 2; ++i) sum += frame[i];
  frame[n - 2] = sum >> 8;
  frame[n - 1] = sum;
  tx_size = 0;
  isr_break();
  isr_bytes(frame, n);
  assert(rdm_receive_request(0, 0));
  CHECK(!rdm_send_response(0) && !tx_size);
}

static void set_identify(uint16_t sd, uint8_t value, bool broadcast) {
  if (broadcast)
    broadcast_set(RDM_PID_IDENTIFY_DEVICE, sd, &value, 1);
  else
    request(RDM_CC_SET_COMMAND, RDM_PID_IDENTIFY_DEVICE, sd, &value, 1);
}

static void get_identify(uint16_t sd, uint8_t value) {
  request(RDM_CC_GET_COMMAND, RDM_PID_IDENTIFY_DEVICE, sd, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, 1);
  CHECK(hm_driver.dmx.data[24] == value);
}

static void legacy(void) {
  reset();
  calls = 0;
  assert(rdm_register_identify_device(0, legacy_callback, NULL));
  set_identify(0, 1, false);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  get_identify(0, 1);
  CHECK(calls == 2);
  cleanup();
}

#ifdef ESP_DMX_V51_CONTROLS
void dmx_uart_txfifo_reset(dmx_port_t port) { (void)port; }
#include "lifecycle_extract.inc"

static v51_identify_op_t slots[3];
static v51_identify_ops_t operations;
static v51_identify_member_t members[3];
static v51_identify_bank_t bank;
static v51_identify_binding_t binding = {&operations, &bank, 100};

static void bind_fixture(unsigned subdevices, unsigned queue_size, unsigned capacity) {
  reset();
  calls = 0;
  operations = (v51_identify_ops_t){0};
  memset(members, 0, sizeof(members));
  assert(rdm_register_identify_device(0, legacy_callback, NULL));
  assert(rdm_register_queued_message(0, queue_size, NULL, NULL));
  for (unsigned sd = 1; sd <= subdevices; ++sd) {
    members[sd].sd = sd;
    assert(dmx_device_add(0, sd));
    assert(rdm_subdevice_parameter_clone(0, sd, RDM_PID_IDENTIFY_DEVICE));
  }
  assert(v51_identify_ops_init(&operations, slots, capacity, 1));
  assert(v51_identify_bank_init(&bank, members, subdevices + 1));
  assert(rdm_v51_identify_bind(0, &binding));
}

static void stop_fixture(void) {
  assert(dmx_driver_disable(0));
  cleanup();
}

static v51_identify_op_t take(uint64_t now, uint16_t sd, bool active) {
  v51_identify_op_t work;
  assert(rdm_v51_identify_take(0, &binding, now, &work));
  CHECK(work.identity.sub_device == sd && work.active == active);
  CHECK(!hm_mutex_depth && !hm_guards);
  return work;
}

static void finish(v51_identify_op_t work, v51_identify_result_t result, uint64_t now) {
  CHECK(rdm_v51_identify_finish(0, &binding, work.identity, result, now) ==
        V51_IDENTIFY_COMPLETE_OK);
}

static void queued(rdm_response_type_t type, uint16_t sd, uint8_t pdl) {
  const uint8_t level = RDM_STATUS_WARNING;
  request(RDM_CC_GET_COMMAND, RDM_PID_QUEUED_MESSAGE, 0, &level, 1);
  expect_response(type, pdl);
  CHECK(hm_driver.dmx.data[21] == 0x10 && hm_driver.dmx.data[22] == 0);
  CHECK(((hm_driver.dmx.data[18] << 8) | hm_driver.dmx.data[19]) == sd);
}

static void unicast(void) {
  bind_fixture(1, 1, 2);
  set_identify(0, 2, false);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  CHECK(!rdm_set_identify_device(0, true));
  CHECK(!rdm_register_identify_device(0, legacy_callback, NULL));
  set_identify(0, 1, false);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER, 2);
  get_identify(0, 0);
  v51_identify_op_t work = take(100, 0, true);
  set_identify(0, 1, false);
  expect_nack(RDM_NR_BUFFER_FULL);
  set_identify(1, 1, false);
  expect_nack(RDM_NR_BUFFER_FULL);
  get_identify(1, 0);
  finish(work, V51_IDENTIFY_RESULT_SUCCESS, 110);
  get_identify(0, 1);
  queued(RDM_RESPONSE_TYPE_ACK, 0, 0);
  set_identify(0, 1, false);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER, 2);
  finish(take(120, 0, true), V51_IDENTIFY_RESULT_SUCCESS, 130);
  CHECK(members[0].timer.started_us == 110);
  queued(RDM_RESPONSE_TYPE_ACK, 0, 0);
  set_identify(1, 1, false);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER, 2);
  finish(take(140, 1, true), V51_IDENTIFY_RESULT_REJECTED, 150);
  queued(RDM_RESPONSE_TYPE_NACK_REASON, 1, 2);
  CHECK(response_word() == RDM_NR_HARDWARE_FAULT && !calls);
  get_identify(1, 0);
  stop_fixture();
}

static void broadcasts(void) {
  bind_fixture(2, 1, 2);
  set_identify(0, 1, true);
  set_identify(RDM_SUB_DEVICE_ALL, 1, true);
  finish(take(10, 0, true), V51_IDENTIFY_RESULT_SUCCESS, 10);
  v51_identify_op_t work;
  CHECK(!rdm_v51_identify_take(0, &binding, 10, &work));
  set_identify(RDM_SUB_DEVICE_ALL, 1, false);
  expect_nack(RDM_NR_ALL_CALL_SET_FAIL);
  set_identify(RDM_SUB_DEVICE_ALL, 1, true);
  CHECK(!rdm_v51_identify_take(0, &binding, 11, &work));
  get_identify(0, 1);
  get_identify(1, 0);
  get_identify(2, 0);
  CHECK(!rdm_queue_size(0) && !calls);
  stop_fixture();

  bind_fixture(1, 1, 1);
  set_identify(RDM_SUB_DEVICE_ALL, 1, true);
  finish(take(11, 1, true), V51_IDENTIFY_RESULT_SUCCESS, 11);
  get_identify(0, 0);
  get_identify(1, 1);
  CHECK(!rdm_queue_size(0) && !calls);
  set_identify(RDM_SUB_DEVICE_ALL, 0, false);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER, 2);
  get_identify(1, 1);
  finish(take(12, 1, false), V51_IDENTIFY_RESULT_SUCCESS, 12);
  queued(RDM_RESPONSE_TYPE_ACK, RDM_SUB_DEVICE_ALL, 0);
  get_identify(1, 0);
  set_identify(RDM_SUB_DEVICE_ALL, 1, false);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER, 2);
  finish(take(13, 1, true), V51_IDENTIFY_RESULT_REJECTED, 13);
  queued(RDM_RESPONSE_TYPE_NACK_REASON, RDM_SUB_DEVICE_ALL, 2);
  CHECK(response_word() == RDM_NR_ALL_CALL_SET_FAIL);
  get_identify(1, 0);
  set_identify(RDM_SUB_DEVICE_ALL, 1, false);
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER, 2);
  work = take(14, 1, true);
  CHECK(dmx_device_remove(0, 1));
  CHECK(rdm_v51_identify_finish(0, &binding, work.identity, V51_IDENTIFY_RESULT_SUCCESS, 15) ==
        V51_IDENTIFY_COMPLETE_INVALID);
  CHECK(rdm_v51_identify_rolled_back(0, &binding, work.identity));
  queued(RDM_RESPONSE_TYPE_NACK_REASON, RDM_SUB_DEVICE_ALL, 2);
  CHECK(response_word() == RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  stop_fixture();
}

static void lifecycle(void) {
  bind_fixture(1, 1, 2);
  fail_tx = true;
  set_identify(0, 1, false);
  fail_tx = false;
  v51_identify_op_t work;
  CHECK(!rdm_v51_identify_take(0, &binding, 10, &work));
  set_identify(1, 1, false);
  work = take(10, 1, true);
  CHECK(dmx_device_remove(0, 1));
  CHECK(rdm_v51_identify_finish(0, &binding, work.identity, V51_IDENTIFY_RESULT_SUCCESS, 11) ==
        V51_IDENTIFY_COMPLETE_INVALID);
  CHECK(rdm_v51_identify_rolled_back(0, &binding, work.identity));
  queued(RDM_RESPONSE_TYPE_NACK_REASON, 1, 2);
  CHECK(response_word() == RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
  set_identify(0, 1, false);
  work = take(12, 0, true);
  CHECK(dmx_driver_disable(0) && dmx_driver_enable(0));
  set_identify(0, 1, false);
  expect_nack(RDM_NR_HARDWARE_FAULT);
  CHECK(rdm_v51_identify_finish(0, &binding, work.identity, V51_IDENTIFY_RESULT_SUCCESS, 13) ==
        V51_IDENTIFY_COMPLETE_INVALID);
  CHECK(rdm_v51_identify_rolled_back(0, &binding, work.identity));
  set_identify(0, 1, false);
  v51_identify_op_t fresh = take(14, 0, true);
  CHECK(fresh.identity.generation != work.identity.generation);
  finish(fresh, V51_IDENTIFY_RESULT_SUCCESS, 15);
  queued(RDM_RESPONSE_TYPE_ACK, 0, 0);
  stop_fixture();
}

static void uncertain(void) {
  bind_fixture(0, 1, 1);
  set_identify(0, 1, false);
  const v51_identify_op_t work = take(10, 0, true);
  CHECK(rdm_v51_identify_finish(0, &binding, work.identity, V51_IDENTIFY_RESULT_UNCERTAIN, 11) ==
        V51_IDENTIFY_COMPLETE_UNCERTAIN);
  queued(RDM_RESPONSE_TYPE_NACK_REASON, 0, 2);
  CHECK(response_word() == RDM_NR_HARDWARE_FAULT);
  get_identify(0, 0);
  set_identify(0, 1, false);
  expect_nack(RDM_NR_BUFFER_FULL);
  CHECK(rdm_v51_identify_rolled_back(0, &binding, work.identity));
  set_identify(0, 1, false);
  const v51_identify_op_t fresh = take(12, 0, true);
  CHECK(rdm_v51_identify_finish(0, &binding, work.identity, V51_IDENTIFY_RESULT_SUCCESS, 12) ==
        V51_IDENTIFY_COMPLETE_INVALID);
  finish(fresh, V51_IDENTIFY_RESULT_SUCCESS, 12);
  queued(RDM_RESPONSE_TYPE_ACK, 0, 0);
  stop_fixture();
}

static bool clock_now(void *ctx, uint64_t *now) {
  *now = *(uint64_t *)ctx;
  return true;
}

static void timeout(void) {
  bind_fixture(0, 1, 1);
  uint64_t now = 100;
  v51_identify_bank_owner_t clock = {&bank, clock_now, &now};
  assert(rdm_v51_register_identify_bank(0, 0, &clock));
  const uint8_t enabled[] = {0, 1}, disabled[] = {0, 0};
  request(RDM_CC_SET_COMMAND, 0x1050, 0, enabled, 2);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  set_identify(0, 1, false);
  finish(take(100, 0, true), V51_IDENTIFY_RESULT_SUCCESS, 100);
  v51_identify_op_t off;
  uint64_t delay;
  CHECK(!rdm_v51_identify_expiry_take(0, &binding, 99, &off, &delay) && delay == UINT64_MAX);
  CHECK(!rdm_v51_identify_expiry_take(0, &binding, 1000099, &off, &delay) && delay == 1);
  assert(rdm_v51_identify_expiry_take(0, &binding, 1000100, &off, &delay));
  CHECK(off.kind == V51_IDENTIFY_OP_EXPIRY && !off.active);
  now = 1000100;
  request(RDM_CC_SET_COMMAND, 0x1050, 0, disabled, 2);
  expect_nack(RDM_NR_BUFFER_FULL);
  finish(off, V51_IDENTIFY_RESULT_SUCCESS, 1000100);
  get_identify(0, 0);
  CHECK(members[0].timer.off_event_pending);
  CHECK(!rdm_v51_identify_expiry_take(0, &binding, 1000101, &off, &delay));
  CHECK(members[0].timer.off_event_pending);
  queued(RDM_RESPONSE_TYPE_ACK, 0, 0);
  set_identify(0, 1, false);
  expect_nack(RDM_NR_BUFFER_FULL);
  CHECK(!rdm_v51_identify_expiry_take(0, &binding, 1000102, &off, &delay));
  CHECK(!members[0].timer.off_event_pending && rdm_queue_size(0) == 1);
  queued(RDM_RESPONSE_TYPE_ACK, 0, 1);
  CHECK(hm_driver.dmx.data[24] == 0);
  CHECK(!rdm_v51_identify_expiry_take(0, &binding, 1000103, &off, &delay) && !rdm_queue_size(0));
  now = 1000103;
  request(RDM_CC_SET_COMMAND, 0x1050, 0, disabled, 2);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  set_identify(0, 1, false);
  finish(take(now, 0, true), V51_IDENTIFY_RESULT_SUCCESS, now);
  CHECK(!rdm_v51_identify_expiry_take(0, &binding, 10000000, &off, &delay) && delay == UINT64_MAX);
  CHECK(rdm_v51_identify_quiesce(0, &binding));
  queued(RDM_RESPONSE_TYPE_ACK, 0, 0);
  set_identify(0, 0, false);
  expect_nack(RDM_NR_HARDWARE_FAULT);
  stop_fixture();
}

static void timeout_all_and_removed_expiry(void) {
  bind_fixture(2, 1, 1);
  uint64_t now = 100;
  v51_identify_bank_owner_t clock = {&bank, clock_now, &now};
  for (uint16_t sd = 0; sd < 3; ++sd)
    assert(rdm_v51_register_identify_bank(0, sd, &clock));
  const uint8_t three[] = {0, 3}, one[] = {0, 1};
  request(RDM_CC_SET_COMMAND, 0x1050, RDM_SUB_DEVICE_ALL, three, sizeof(three));
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  CHECK(members[0].timer.seconds == 0);
  CHECK(members[1].timer.seconds == 3 && members[2].timer.seconds == 3);
  set_identify(2, 1, true);
  finish(take(now, 2, true), V51_IDENTIFY_RESULT_SUCCESS, now);
  now += 2000000;
  broadcast_set(0x1050, RDM_SUB_DEVICE_ALL, one, sizeof(one));
  CHECK(members[0].timer.seconds == 0 && members[2].timer.seconds == 1);
  v51_identify_op_t off;
  uint64_t delay;
  assert(rdm_v51_identify_expiry_take(0, &binding, now, &off, &delay));
  CHECK(off.identity.sub_device == 2 && !off.active);
  finish(off, V51_IDENTIFY_RESULT_REJECTED, now);
  CHECK(dmx_device_remove(0, 2));
  set_identify(1, 1, true);
  finish(take(now, 1, true), V51_IDENTIFY_RESULT_SUCCESS, now);
  get_identify(1, 1);
  stop_fixture();
}

#ifdef DMX_HOST_IDENTIFY_LINKED
v51_identify_binding_t *native_identify_begin(void) {
  reset();
  operations = (v51_identify_ops_t){0};
  memset(members, 0, sizeof(members));
  assert(rdm_register_identify_device(0, legacy_callback, NULL));
  assert(rdm_register_queued_message(0, 4, NULL, NULL));
  assert(v51_identify_ops_init(&operations, slots, 1, 1));
  assert(v51_identify_bank_init(&bank, members, 1));
  return &binding;
}

bool native_identify_set(bool active) {
  set_identify(0, active, false);
  rdm_header_t h;
  return rdm_read_header_from_data(hm_driver.dmx.data, tx_size, &h) &&
      h.response_type == RDM_RESPONSE_TYPE_ACK_TIMER;
}

bool native_identify_timeout(void) {
  const uint8_t enabled[] = {0, 1};
  request(RDM_CC_SET_COMMAND, 0x1050, 0, enabled, 2);
  rdm_header_t h;
  return rdm_read_header_from_data(hm_driver.dmx.data, tx_size, &h) &&
      h.response_type == RDM_RESPONSE_TYPE_ACK;
}

bool native_identify_get(void) {
  bool active = false;
  assert(rdm_get_identify_device(0, &active));
  return active;
}

bool native_identify_unlocked(void) { return !hm_mutex_depth && !hm_guards; }
void native_identify_end(void) { stop_fixture(); }
#endif
#endif

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  TF_RUN(legacy);
#ifdef ESP_DMX_V51_CONTROLS
  TF_RUN(unicast);
  TF_RUN(broadcasts);
  TF_RUN(lifecycle);
  TF_RUN(uncertain);
  TF_RUN(timeout);
  TF_RUN(timeout_all_and_removed_expiry);
#endif
  return tf_finish(0, 0, 0);
}
