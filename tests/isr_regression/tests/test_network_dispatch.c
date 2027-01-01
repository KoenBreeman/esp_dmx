#define main existing_responder_fixture_main
#define dmx_wait_sent fixture_wait_sent
#include "test_responder_set.c"
#undef dmx_wait_sent
#undef main

#include "rdm/responder/include/queue_status.h"
#include "rdm/v52/native_network.h"

static bool fail_tx;

bool dmx_wait_sent(dmx_port_t port, TickType_t wait) {
  return !fail_tx && fixture_wait_sent(port, wait);
}

static const v52_interface_t iface = {.id = 1, .type = 71, .get_mask = V52_PID_BIT(0x703)};
static const uint8_t hostname[] = "1-rig";
#define NETWORK_GET_MASK (1 | V52_PID_BIT(0x703) | V52_PID_BIT(0x70b) | V52_PID_BIT(0x70c))
static bool acquire(void *ctx, v52_snapshot_t *snapshot) {
  (void)ctx;
  *snapshot = (v52_snapshot_t){.interfaces = &iface, .count = 1,
      .get_mask = NETWORK_GET_MASK, .dns_available = 1,
      .hostname = {hostname, sizeof(hostname) - 1}};
  return true;
}
static void release(void *ctx) { (void)ctx; }

#ifdef ESP_DMX_V52_NETWORK_SET
static uint64_t armed;
static unsigned reservations;
static bool reserve(void *ctx, uint16_t pid, const uint8_t *pd, size_t size) {
  (void)ctx;
  assert(pid == 0x703 && size == 5 && pd[3] == 1 && pd[4] == 1);
  ++reservations;
  return true;
}
static void arm(void *ctx, uint64_t token) { (void)ctx; armed = token; }
static void abort_reservation(void *ctx) { (void)ctx; armed = 0; }
#endif

static void network_dispatch(void) {
  reset();
  assert(rdm_register_queued_message(0, 1, NULL, NULL));
  const v52_network_ops_t ops = {
      .acquire = acquire, .release = release, .get_mask = NETWORK_GET_MASK,
#ifdef ESP_DMX_V52_NETWORK_SET
      .reserve = reserve, .arm = arm, .abort = abort_reservation, .delay_ms = 100,
      .set_mask = V52_PID_BIT(0x703) | V52_PID_BIT(0x709) | V52_PID_BIT(0x70c),
#endif
  };
  assert(rdm_v52_register_network(0, &ops));
  assert(rdm_register_device_label(0, "Other provider", NULL, NULL));
  v52_network_ops_t different = ops;
  different.ctx = &different;
  CHECK(!rdm_v52_unregister_network(0, &different));
  const uint8_t set[] = {0, 0, 0, 1, 1};
  request(RDM_CC_GET_COMMAND, 0x703, 0, set, 4);
  expect_response(RDM_RESPONSE_TYPE_ACK, 5);
  CHECK(!memcmp(hm_driver.dmx.data + 24, set, 4) && hm_driver.dmx.data[28] == 0);
  const uint8_t zero_id[] = {0, 0, 0, 0}, missing_id[] = {0, 0, 0, 2};
  request(RDM_CC_GET_COMMAND, 0x703, 0, zero_id, sizeof(zero_id));
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  request(RDM_CC_GET_COMMAND, 0x703, 0, missing_id, sizeof(missing_id));
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  const uint8_t dns[] = {0, 1, 3};
  request(RDM_CC_GET_COMMAND, 0x70b, 0, dns, 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 5);
  request(RDM_CC_GET_COMMAND, 0x70b, 0, dns + 1, 1);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  request(RDM_CC_GET_COMMAND, 0x70b, 0, dns + 2, 1);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  request(RDM_CC_GET_COMMAND, 0x70b, 0, dns, 2);
  expect_nack(RDM_NR_FORMAT_ERROR);
  request(RDM_CC_GET_COMMAND, 0x70c, 0, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, sizeof(hostname) - 1);
  CHECK(!memcmp(hm_driver.dmx.data + 24, hostname, sizeof(hostname) - 1));
#ifdef ESP_DMX_V52_NETWORK_SET
  const uint8_t qualified[] = "rig.example";
  request(RDM_CC_SET_COMMAND, 0x70c, 0, qualified, sizeof(qualified) - 1);
  expect_nack(RDM_NR_DATA_OUT_OF_RANGE);
  CHECK(!reservations);
#endif
  request(RDM_CC_SET_COMMAND, 0x703, 0, set, sizeof(set));
#ifdef ESP_DMX_V52_NETWORK_SET
  expect_response(RDM_RESPONSE_TYPE_ACK_TIMER, 2);
  CHECK(reservations == 1 && rdm_response_pending(0, armed));
  CHECK(!rdm_v52_unregister_network(0, &ops));
  assert(rdm_complete_response(0, armed, RDM_RESPONSE_TYPE_ACK, NULL, 0));
  CHECK(!rdm_response_pending(0, armed));
  CHECK(rdm_v52_unregister_network(0, &ops));
  const uint8_t level = RDM_STATUS_WARNING;
  request(RDM_CC_GET_COMMAND, RDM_PID_QUEUED_MESSAGE, 0, &level, 1);
  expect_response(RDM_RESPONSE_TYPE_ACK, 0);
  CHECK(hm_driver.dmx.data[21] == 7 && hm_driver.dmx.data[22] == 3);
  assert(rdm_v52_register_network(0, &ops));
  fail_tx = true;
  request(RDM_CC_SET_COMMAND, 0x703, 0, set, sizeof(set));
  CHECK(reservations == 2 && !rdm_response_pending(0, armed));
  CHECK(!rdm_complete_response(0, armed, RDM_RESPONSE_TYPE_ACK, NULL, 0));
#else
  expect_nack(RDM_NR_UNSUPPORTED_COMMAND_CLASS);
#endif
  fail_tx = false;
  CHECK(rdm_v52_unregister_network(0, &ops));
  CHECK(!rdm_v52_unregister_network(0, &ops));
  request(RDM_CC_GET_COMMAND, 0x703, 0, set, 4);
  expect_nack(RDM_NR_UNKNOWN_PID);
  request(RDM_CC_GET_COMMAND, RDM_PID_DEVICE_LABEL, 0, NULL, 0);
  expect_response(RDM_RESPONSE_TYPE_ACK, sizeof("Other provider") - 1);
  CHECK(rdm_v52_register_network(0, &different));
  request(RDM_CC_GET_COMMAND, 0x703, 0, set, 4);
  expect_response(RDM_RESPONSE_TYPE_ACK, 5);
  rdm_queue_reset_locked(&hm_driver);
  cleanup();
}

int main(void) {
  TF_RUN(network_dispatch);
  return tf_finish(0, 0, 0);
}
