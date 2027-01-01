/* m5: real controller code (src/rdm/controller/utils.c rdm_send_request) with
 * real rdm_write(). Only the TX/transport edge is stubbed, so the test can
 * observe how many bytes the controller copies into its 257-byte stack buffer
 * `old_data` and whether the call can overrun it (ASan would abort).
 * Built twice: with asserts (ESP-IDF default) and with -DNDEBUG on utils.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include "host_mocks.h"
#include "rdm/controller/include/utils.h"
#include "test_framework.h"

static size_t last_tx_read_req, send_calls;
static uint8_t tx_buf[600];
static bool send_ok;
static int64_t start_observed;
size_t dmx_tx_read(dmx_port_t p, size_t off, void *dst, size_t n) {
  (void)p; last_tx_read_req = n; memcpy(dst, tx_buf + off, n); return n;   /* ASan checks dst bounds */
}
size_t dmx_send_num(dmx_port_t p, size_t n) { (void)p; ++send_calls; return send_ok ? n : 0; }
bool dmx_wait_sent(dmx_port_t p, TickType_t t) {
  (void)p; (void)t;
  if (send_ok) {
    hm_driver.controller_tx_done_observed_us = hm_now_us;
    hm_driver.controller_start_observed_us = start_observed;
    hm_now_us += 6000;
  }
  return true;
}
bool dmx_rdm_pool_acquire(dmx_port_t p, dmx_rx_lease_t *l, TickType_t w) { (void)p; (void)l; (void)w; return false; }
bool dmx_pool_release_lease(dmx_port_t p, dmx_rx_lease_t *l) { (void)p; (void)l; return true; }
const rdm_uid_t *rdm_uid_get(dmx_port_t p) { static const rdm_uid_t u = {0x05e0, 7}; (void)p; return &u; }
/* rdm_restore_tx_buffer (static in utils.c) writes via dmx_write_offset: */
size_t dmx_write_offset(dmx_port_t p, size_t off, const void *src, size_t n) { (void)p; if (off + n <= sizeof tx_buf) memcpy(tx_buf + off, src, n); return n; }

static size_t try_pdl(size_t pdl) {
  hm_reset(false); last_tx_read_req = 0; send_calls = 0;
  static uint8_t pd[1024]; memset(pd, 0xAB, sizeof pd);
  static const rdm_uid_t dest = {0x05e0, 1};
  rdm_request_t rq = {.dest_uid = &dest, .sub_device = 0, .cc = RDM_CC_SET_COMMAND,
                      .pid = 0x00f0, .format = "b", .pd = pd, .pdl = pdl};
  rdm_ack_t ack; return rdm_send_request(0, &rq, NULL, NULL, 0, &ack);
}
static void check_raw_loss(bool sent, int64_t start, bool no_response) {
  hm_reset(false);
  send_ok = sent;
  start_observed = start;
  static const rdm_uid_t dest = {0x05e0, 1};
  const rdm_request_t request = {.dest_uid = &dest, .cc = RDM_CC_GET_COMMAND,
                                 .pid = RDM_PID_DMX_START_ADDRESS};
  rdm_raw_reply_t reply;
  CHECK(!rdm_send_request_raw(0, &request, 0, &reply));
  CHECK(!reply.valid && reply.no_response == no_response);
  CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
  CHECK(hm_driver.controller_owner == NULL);
}
int main(void) {
  const size_t cases[] = {0, 1, 230, 231, 232, 233, 255, 256, 300, SIZE_MAX};
  for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
    const size_t pdl = cases[i];
    const size_t r = try_pdl(pdl);
    printf("INFO  pdl=%zu -> old_data bytes requested=%zu, send calls=%zu, result=%zu\n",
           pdl, last_tx_read_req, send_calls, r);
    CHECK(last_tx_read_req <= 257);
    if (pdl <= 231) {
      CHECK(last_tx_read_req == pdl + 26);
      CHECK(send_calls == 1);  /* valid request reaches the mocked transport */
    } else {
      CHECK(r == 0 && last_tx_read_req == 0 && send_calls == 0);
    }
    CHECK(hm_guards == 0 && hm_leases == 0 && hm_mutex_depth == 0);
    CHECK(hm_driver.controller_owner == NULL);
  }
  CHECK(RDM_PD_SIZE_MAX == 231);
  check_raw_loss(false, 0, false);
  check_raw_loss(true, 0, true);
  check_raw_loss(true, 6500, false);
  return tf_finish(0, 0, 0);
}
