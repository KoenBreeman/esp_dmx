/* End-to-end RX path: VERBATIM production ISR (producer) -> real rx_pool.c ->
 * real io.c consumers (dmx_receive_dmx, dmx_receive_num, rdm_receive_request)
 * with real rdm/driver.c header parsing. Same limits as test_isr_regression.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include "isr_driver.h"
#include "test_framework.h"
#define POOL (hm_driver.rx_pool)

static void settle(void) { assert(!hm_guards && !hm_leases && !hm_mutex_depth); }

/* B1 as seen by the application: frame complete on the wire, bus idle. */
static void t_b1_dmx_receive_after_last_slot(void) {
  hm_reset(false); isr_dmx_frame(24, 0x42);
  dmx_packet_t p; memset(&p, 0, sizeof p);
  const size_t n = dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0);
  REQUIRE_FIXED("B1", n == 25);
  isr_break();                                   /* characterization: next BREAK delivers it */
  memset(&p, 0, sizeof p);
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 25 && p.err == DMX_OK);
  uint8_t out[25]; CHECK(dmx_read_offset(0, 0, out, 25) == 25 && out[0] == 0 && out[24] == 0x42);
  settle();
}

/* M1: a broadcast SET needs no response; it must still reach the responder
 * even when the controller's next BREAK arrives before the task runs. */
static void t_m1_broadcast_set_survives_next_break(void) {
  hm_reset(false); uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_SET_COMMAND, true, 0x00f0);
  isr_break(); isr_bytes(f, n);                  /* broadcast SET */
  isr_dmx_frame(8, 1);                           /* next packet begins before the task is scheduled */
  const bool got = rdm_receive_request(0, 0);
  CHECK(got);
  settle();
}
/* Unicast request: late response is protocol-invalid, dropping is correct. */
static void t_m1_unicast_request_stale_after_next_break_is_dropped(void) {
  hm_reset(false); uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_break(); isr_bytes(f, n);
  isr_break(); isr_byte(0x00);
  CHECK(!rdm_receive_request(0, 0));
  CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0 && hm_leases == 0);   /* stale frame released, not leaked */
  settle();
}
static void t_rdm_request_delivered_when_current(void) {
  hm_reset(false); uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_break(); isr_bytes(f, n);
  CHECK(rdm_receive_request(0, 0));
  settle();
}
/* Two back-to-back broadcasts: both are state changes (e.g. UN_MUTE then SET). */
static void t_m1_two_queued_broadcasts_both_delivered(void) {
  hm_reset(false); uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_SET_COMMAND, true, 0x00f0);
  isr_break(); isr_bytes(f, n); isr_break(); isr_bytes(f, n);
  unsigned got = 0;
  while (rdm_receive_request(0, 0)) { ++got; if (got > 3) break; }
  CHECK(got == 2);
  settle();
}

/* B2 as seen by the controller: a colliding DUB response must be observable. */
static void t_b2_collision_observable_to_consumer(void) {
  hm_reset(false); isr_tx_done(true);
  for (int i = 0; i < 7; ++i) isr_byte(0xFE);
  isr_byte(0xAA); for (int i = 0; i < 16; ++i) isr_byte(0x11);
  dmx_rx_lease_t l;
  /* TX_DONE helper uses a synthetic owner. Confirm the production consumer
   * rejects a foreign task before testing the actual controller owner. */
  CHECK(hm_driver.controller_owner != xTaskGetCurrentTaskHandle());
  CHECK(!dmx_rdm_pool_acquire(0, &l, 0));
  CHECK(POOL.rdm_ready.count == 1 && hm_rd.count == 1);
  hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
  const bool seen = dmx_rdm_pool_acquire(0, &l, 0);
  CHECK(seen);
  if (seen) {
    CHECK(l.metadata.error == DMX_ERR_IMPROPER_SLOT && l.metadata.size == 24);
    CHECK(dmx_pool_release_lease(0, &l));
  }
  CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0);
  CHECK(!dmx_rdm_pool_acquire(0, &l, 0));
  hm_driver.controller_owner = NULL;
  settle();
}

static void t_m2_truncated_rdm_consumer_error(void) {
  uint8_t f[260]; rdm_build(f, 16, RDM_CC_SET_COMMAND, false, 0x00f0);
  hm_reset(false); isr_break(); isr_bytes(f, 30); isr_break();
  dmx_packet_t p = {0};
  CHECK(dmx_receive_num(0, &p, DMX_PACKET_SIZE_MAX, 0) == 30);
  CHECK(p.is_rdm && p.err == DMX_ERR_NOT_ENOUGH_SLOTS);
  CHECK(p.sc == RDM_SC && p.size == 30);
  CHECK(hm_rd.count == 0 && POOL.rdm_ready.count == 0);
  settle();

  hm_reset(false); isr_break(); isr_bytes(f, 30); isr_break();
  CHECK(!rdm_receive_request(0, 0));
  CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0);
  settle();
}

/* Mixed consumer: independent DMX and RDM streams, FIFO order, no loss. */
static void t_mixed_consumers_independent(void) {
  hm_reset(false); isr_dmx_frame(10, 0x31); isr_break();
  uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_bytes(f, n);
  dmx_packet_t p; memset(&p, 0, sizeof p);
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 11);              /* DMX unaffected by RDM */
  CHECK(rdm_receive_request(0, 0));                                          /* RDM unaffected by DMX read */
  settle();
}
static void t_full_dmx_consumer_before_break(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    isr_dmx_frame(DMX_PACKET_SIZE_MAX - 1, 0x42);
    dmx_packet_t p = {0};
    CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == DMX_PACKET_SIZE_MAX);
    CHECK(p.err == DMX_OK && p.size == DMX_PACKET_SIZE_MAX && !p.is_rdm);
    CHECK(POOL.dmx_ready.count == 0 && hm_dm.count == 0);
    isr_byte(0x99); isr_byte(0x88); isr_break();
    CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 0);
    uint8_t out[DMX_PACKET_SIZE_MAX];
    CHECK(dmx_read_offset(0, 0, out, sizeof out) == sizeof out && out[512] == 0x42);
    CHECK(hm_driver.rx_dmx_trailing_overlength == 1);
    settle();
  }
}
int main(void) {
  TF_RUN(t_b1_dmx_receive_after_last_slot);
  TF_RUN(t_full_dmx_consumer_before_break);
  TF_RUN(t_m1_broadcast_set_survives_next_break);
  TF_RUN(t_m1_unicast_request_stale_after_next_break_is_dropped);
  TF_RUN(t_rdm_request_delivered_when_current);
  TF_RUN(t_m1_two_queued_broadcasts_both_delivered);
  TF_RUN(t_b2_collision_observable_to_consumer);
  TF_RUN(t_m2_truncated_rdm_consumer_error);
  TF_RUN(t_mixed_consumers_independent);
  return tf_finish(1, 0, 0);
}
