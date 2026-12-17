/* Fix 08: real controller request logic, production ISR, decoder and pool.
 * Only TX/transport and registry/RTOS edges are mocked. Actual io.c consumer
 * behaviour is covered separately by test_rx_consumer_io.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "isr_driver.h"
#include "rdm/controller/include/utils.h"
#include "test_framework.h"

enum dub_case { SILENCE, VALID, BAD_MASK, BAD_CHECKSUM, BAD_DELIMITER,
                OUT_OF_RANGE, UNRELATED_RDM };
static enum dub_case scenario;
static unsigned sent;
size_t dmx_tx_read(dmx_port_t p, size_t off, void *dst, size_t n) {
  (void)p;
  assert(off + n <= sizeof hm_driver.dmx.data);
  memcpy(dst, hm_driver.dmx.data + off, n);
  return n;
}
size_t dmx_write_offset(dmx_port_t p, size_t off, const void *src, size_t n) {
  (void)p;
  assert(off + n <= sizeof hm_driver.dmx.data);
  memcpy(hm_driver.dmx.data + off, src, n);
  return n;
}
bool dmx_wait_sent(dmx_port_t p, TickType_t t) { (void)p; (void)t; return true; }
const rdm_uid_t *rdm_uid_get(dmx_port_t p) {
  static const rdm_uid_t uid = {0x05e0, 7}; (void)p; return &uid;
}
bool dmx_rdm_pool_acquire(dmx_port_t p, dmx_rx_lease_t *l, TickType_t w) {
  if (xSemaphoreTake(hm_driver.rx_rdm_ready, w) != pdTRUE) return false;
  assert(dmx_rx_pool_acquire(&hm_driver.rx_pool, DMX_RX_FRAME_KIND_RDM, l));
  return dmx_driver_lease_acquired(p);
}
bool dmx_pool_release_lease(dmx_port_t p, dmx_rx_lease_t *l) {
  if (!dmx_rx_pool_release(&hm_driver.rx_pool, l)) return false;
  dmx_driver_lease_released(p);
  return true;
}
size_t dmx_send_num(dmx_port_t p, size_t n) {
  (void)p;
  ++sent;
  CHECK(n == 38);
  CHECK(hm_driver.dmx.data[0] == RDM_SC && hm_driver.dmx.data[20] == RDM_CC_DISC_COMMAND);
  /* The controller already owns the transaction. Simulate physical TX_DONE
   * without changing that ownership, then inject the selected wire data. */
  TaskHandle_t owner = hm_driver.controller_owner;
  isr_tx_done(true);
  hm_driver.controller_owner = owner;
  if (scenario == SILENCE) return n;
  if (scenario == UNRELATED_RDM) {
    uint8_t f[260]; size_t len = rdm_build(f, 0, RDM_CC_GET_COMMAND_RESPONSE, false, 0x0060);
    isr_break(); isr_bytes(f, len); return n;
  }
  uint8_t uid[6] = {0x05, 0xe0, 1, 2, 3, 4};
  if (scenario == OUT_OF_RANGE) uid[4] = 4;
  uint8_t r[32]; size_t len = disc_response_build(r, 7, uid);
  if (scenario == BAD_MASK) r[8] = 0x11;
  if (scenario == BAD_CHECKSUM) r[len - 1] ^= 0x80;
  if (scenario == BAD_DELIMITER) r[7] = 0x11;
  isr_bytes(r, len);
  return n;
}
static void run_case(enum dub_case c) {
  hm_reset(false); scenario = c; sent = 0;
  const rdm_uid_t bounds[2] = {{0x05e0, 0x01020300}, {0x05e0, 0x010203ff}};
  const rdm_request_t rq = {.dest_uid = &RDM_UID_BROADCAST_ALL,
      .sub_device = RDM_SUB_DEVICE_ROOT, .cc = RDM_CC_DISC_COMMAND,
      .pid = RDM_PID_DISC_UNIQUE_BRANCH, .format = "uu$", .pd = bounds, .pdl = sizeof bounds};
  rdm_ack_t ack = {0};
  size_t result = rdm_send_request(0, &rq, NULL, NULL, 0, &ack);
  CHECK(sent == 1);
  if (c == VALID) {
    CHECK(result == 1 && ack.type == RDM_RESPONSE_TYPE_ACK && ack.err == DMX_OK);
    CHECK(ack.src_uid.man_id == 0x05e0 && ack.src_uid.dev_id == 0x01020304);
  } else if (c == BAD_MASK || c == BAD_CHECKSUM || c == BAD_DELIMITER) {
    CHECK(result == 0 && ack.type == RDM_RESPONSE_TYPE_INVALID);
    CHECK(ack.err == DMX_ERR_IMPROPER_SLOT && ack.size > 0);
  } else {
    CHECK(result == 0 && ack.type == RDM_RESPONSE_TYPE_NONE && ack.err == DMX_ERR_TIMEOUT);
  }
  CHECK(hm_driver.rx_pool.rdm_ready.count == 0 && hm_rd.count == 0);
  CHECK(hm_driver.controller_owner == NULL && hm_driver.controller_start_deadline_us == 0);
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
}
static void test_dub_outcomes(void) {
  for (int c = SILENCE; c <= UNRELATED_RDM; ++c) run_case((enum dub_case)c);
}
int main(void) {
  TF_RUN(test_dub_outcomes);
  return tf_finish(0, 0, 0);
}
