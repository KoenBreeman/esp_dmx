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
/* Fix 12: a non-RDM prefix in a no-BREAK DUB capture is not DMX.
 * Check both active and already timed-out transactions; a real BREAK
 * must still arm a normal DMX frame, including a zero start code. */
static void t_dub_bad_prefix_not_dmx(void) {
  const uint8_t bad[] = {0x00, 0x11};
  for (unsigned late = 0; late < 2; ++late) {
    for (unsigned i = 0; i < sizeof bad; ++i) {
      hm_reset(false);
      isr_tx_done(true);
      if (late) hm_driver.controller_owner = NULL;
      else {
        hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
        hm_driver.controller_start_deadline_us = hm_now_us + 5000;
      }
      isr_byte(bad[i]);
      CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
      CHECK(hm_driver.dmx.progress == DMX_PROGRESS_STALE);
      CHECK(hm_driver.dmx.head == DMX_HEAD_WAITING_FOR_BREAK);
      CHECK(hm_driver.dmx.err == DMX_ERR_IMPROPER_SLOT);
      CHECK(hm_driver.dmx.last_controller_pid == RDM_PID_DISC_UNIQUE_BRANCH);
      CHECK(hm_driver.rx_start_observed_us > 0);
      if (!late) {
        CHECK(hm_driver.controller_start_observed_us > 0);
        CHECK(hm_driver.controller_start_deadline_us == 0 && hm_start.count == 1);
      }
      for (int j = 0; j < 20; ++j) isr_byte(0x11);
      isr_break();
      CHECK(POOL.dmx_ready.count == 0 && hm_dm.count == 0);
      CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0);
      CHECK(POOL.dropped_total == 0);
      hm_driver.controller_owner = NULL;
      /* The BREAK above is a valid new DMX start. */
      isr_byte(0); isr_byte(42); isr_break();
      dmx_packet_t p = {0};
      CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 2);
      CHECK(p.err == DMX_OK && p.sc == 0 && !p.is_rdm);
      CHECK(dmx_read_slot(0, 1) == 42);
      CHECK(hm_dm.count == 0 && POOL.dmx_ready.count == 0);
      settle();
    }
  }
}

/* The two READY DMX frames may occupy their slots while a DUB response
 * is captured in the reserved RDM slot. Exercise real IO consumers. */
static void t_dub_with_full_dmx_queue(void) {
  hm_reset(false);
  isr_dmx_frame(10, 0x31); isr_dmx_frame(12, 0x32); isr_break();
  CHECK(POOL.dmx_ready.count == 2 && hm_dm.count == 2);
  uint8_t wire[32]; const uint8_t uid[6] = {0x05, 0xe0, 1, 2, 3, 4};
  const size_t n = disc_response_build(wire, 7, uid);
  isr_tx_done(true);
  hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
  isr_bytes(wire, 8);
  CHECK(hm_driver.rx_active_index == 0 && POOL.rdm_ready.count == 0);
  dmx_packet_t p = {0};
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 11);
  CHECK(dmx_read_slot(0, 10) == 0x31);
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 13);
  CHECK(dmx_read_slot(0, 12) == 0x32);
  CHECK(hm_driver.rx_active_index == 0 && hm_dm.count == 0);
  isr_bytes(wire + 8, n - 8);
  dmx_rx_lease_t l;
  CHECK(POOL.rdm_ready.count == 1 && hm_rd.count == 1);
  assert(dmx_rdm_pool_acquire(0, &l, 0));
  CHECK(l.metadata.error == DMX_OK && l.metadata.size == n);
  CHECK(memcmp(l.data, wire, n) == 0);
  CHECK(dmx_pool_release_lease(0, &l));
  CHECK(POOL.dropped_total == 0 && hm_rd.count == 0 && POOL.rdm_ready.count == 0);
  hm_driver.controller_owner = NULL;
  settle();
}

/* All three slots occupied (two READY DMX + caller-held RDM lease).
 * No new token, no overwrite or retry of the failed reservation; recover
 * when capacity is returned. The lease is deliberately retained by the test. */
static void t_dub_all_slots_busy(void) {
  hm_reset(false);
  isr_dmx_frame(10, 0x31); isr_dmx_frame(12, 0x32); isr_break();
  uint8_t old[260]; const size_t old_n = rdm_build(old, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_bytes(old, old_n);
  dmx_rx_lease_t held, response;
  assert(dmx_rdm_pool_acquire(0, &held, 0));
  CHECK(held.index == 0 && hm_leases == 1 && hm_dm.count == 2 && hm_rd.count == 0);
  uint8_t wire[32]; const uint8_t uid[6] = {0x05, 0xe0, 1, 2, 3, 4};
  const size_t n = disc_response_build(wire, 7, uid);
  isr_tx_done(true);
  hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
  isr_bytes(wire, n);
  CHECK(POOL.dropped_rdm == 1 && POOL.dropped_total == 1);
  CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
  CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0);
  CHECK(!dmx_rdm_pool_acquire(0, &response, 0));
  CHECK(dmx_rx_pool_lease_is_valid(&POOL, &held) && memcmp(held.data, old, old_n) == 0);
  CHECK(POOL.dmx_ready.count == 2 && hm_dm.count == 2);
  CHECK(dmx_pool_release_lease(0, &held));
  isr_tx_done(true);
  hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
  isr_bytes(wire, n);
  assert(dmx_rdm_pool_acquire(0, &response, 0));
  CHECK(response.metadata.error == DMX_OK && response.metadata.size == n);
  CHECK(memcmp(response.data, wire, n) == 0);
  CHECK(dmx_pool_release_lease(0, &response));
  dmx_packet_t p = {0};
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 11);
  CHECK(dmx_read_slot(0, 10) == 0x31);
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 13);
  CHECK(dmx_read_slot(0, 12) == 0x32);
  CHECK(POOL.dropped_total == 1 && hm_dm.count == 0 && hm_rd.count == 0);
  CHECK(POOL.dmx_ready.count == 0 && POOL.rdm_ready.count == 0);
  hm_driver.controller_owner = NULL;
  settle();
}

/* A recognizable incomplete DUB is not a valid UID. It can remain ACTIVE
 * until a new capture boundary; test both existing recovery paths, not a
 * claim of immediate timeout cleanup or complete collision detection. */
static void t_dub_partial_recovery(void) {
  uint8_t wire[32]; const uint8_t uid[6] = {0x05, 0xe0, 1, 2, 3, 4};
  const size_t n = disc_response_build(wire, 7, uid);
  for (unsigned next_break = 0; next_break < 2; ++next_break) {
    hm_reset(false);
    isr_tx_done(true);
    hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
    isr_bytes(wire, 12);
    CHECK(hm_driver.rx_active_index == 0 && hm_rd.count == 0);
    dmx_rx_lease_t l;
    CHECK(!dmx_rdm_pool_acquire(0, &l, 0));
    if (next_break) {
      isr_break();
      assert(dmx_rdm_pool_acquire(0, &l, 0));
      CHECK(l.metadata.error == DMX_ERR_NOT_ENOUGH_SLOTS);
      CHECK(l.metadata.size == 12 && l.metadata.completion_observed_us == 0);
      CHECK(dmx_pool_release_lease(0, &l));
      CHECK(POOL.dropped_total == 0);
    }
    isr_tx_done(true);
    hm_driver.controller_owner = xTaskGetCurrentTaskHandle();
    CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
    CHECK(POOL.dropped_total == (next_break ? 0u : 1u));
    isr_bytes(wire, n);
    assert(dmx_rdm_pool_acquire(0, &l, 0));
    CHECK(l.metadata.error == DMX_OK && l.metadata.size == n);
    CHECK(memcmp(l.data, wire, n) == 0);
    CHECK(dmx_pool_release_lease(0, &l));
    CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0);
    CHECK(POOL.dmx_ready.count == 0 && hm_dm.count == 0);
    hm_driver.controller_owner = NULL;
    settle();
  }
}

static void t_break_overflow_consumer(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    isr_dmx_frame(3, 0x42);
    hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
    isr_break();
    dmx_packet_t p = {0};
    CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 4);
    CHECK(p.err == DMX_ERR_UART_OVERFLOW && !p.is_rdm && p.size == 4);
    uint8_t out[4];
    CHECK(dmx_read_offset(0, 0, out, 4) == 4 && out[0] == 0 && out[3] == 0x42);
    CHECK(!POOL.dmx_ready.count && !hm_dm.count);
    isr_byte(0); isr_byte(0x33); isr_break();
    CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 2 && p.err == DMX_OK);
    CHECK(!dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0));
    settle();
  }

  hm_reset(false);
  uint8_t f[260];
  const size_t n = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_break(); isr_bytes(f, n - 1);
  hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
  isr_break();
  // Inspect the ready ring without consuming the frame or its wake token.
  CHECK(POOL.rdm_ready.count == 1 && hm_rd.count == 1 && hm_request.count == 1);
  assert(POOL.rdm_ready.count == 1);
  const uint8_t index = POOL.rdm_ready.indices[POOL.rdm_ready.head];
  assert(index < DMX_RX_POOL_BUFFER_COUNT);
  const dmx_rx_buffer_t *pending = &POOL.buffers[index];
  CHECK(pending->state == DMX_RX_BUFFER_READY && pending->kind == DMX_RX_FRAME_KIND_RDM);
  CHECK(pending->metadata.error == DMX_ERR_NOT_ENOUGH_SLOTS);
  CHECK(pending->metadata.start_code == RDM_SC && pending->metadata.size == n - 1);
  CHECK(memcmp(pending->data, f, n - 1) == 0);
  CHECK(!rdm_receive_request(0, 0));
  CHECK(!POOL.rdm_ready.count && !hm_rd.count && !hm_dm.count);
  CHECK(pending->state == DMX_RX_BUFFER_FREE);
  isr_bytes(f, n);
  CHECK(rdm_receive_request(0, 0));
  settle();
}

static void t_rx_boundaries_and_waits(void) {
  const size_t slots[] = {0, 1, 24, 25, 511, 512, 24, 1};
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    dmx_packet_t p = {0};
    isr_break();
    for (size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); ++i) {
      const size_t n = slots[i];
      isr_byte(0);
      for (size_t j = 0; j < n; ++j) {
        if (j == n / 2) {
          hm_now_us += 500000;  // A legal MARK, not end of packet.
          CHECK(!dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 1));
          CHECK(p.err == DMX_ERR_TIMEOUT && !hm_dm.count);
        }
        isr_byte((uint8_t)(j + 1));
      }
      if (n < 512) {
        CHECK(!dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0));
        hm_now_us += 1300;
        isr_break();
      }
      CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == n + 1);
      CHECK(p.err == DMX_OK && hm_driver.dmx.size == n);
      uint8_t bytes[DMX_PACKET_SIZE_MAX];
      assert(dmx_read_offset(0, 0, bytes, sizeof bytes) == n + 1);
      CHECK(bytes[0] == 0 && bytes[n] == (uint8_t)n);
      if (n == 512) isr_break();
      CHECK(!dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0));
      settle();
    }
    CHECK(!POOL.dropped_total);
  }
}

static void t_silence_is_not_completion(void) {
  hm_reset(false);
  isr_dmx_frame(24, 0x11);
  const int64_t start = hm_driver.rx_start_observed_us;
  const uint8_t active = hm_driver.rx_active_index;
  dmx_packet_t p = {0};
  for (int delta = -1; delta <= 1; ++delta) {
    hm_now_us = start + 1250000 + delta;
    CHECK(!dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0));
    CHECK(p.err == DMX_ERR_TIMEOUT && !hm_dm.count && !POOL.dmx_ready.count);
    CHECK(hm_driver.rx_active_index == active);
  }
  // The next BREAK delimits the old prefix. It is not a new update.
  isr_break();
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 25);
  CHECK(!hm_dm.count && !POOL.dmx_ready.count);
  isr_byte(0); isr_byte(0x66); isr_break();
  CHECK(dmx_receive_dmx(0, &p, DMX_PACKET_SIZE_MAX, 0) == 2 && p.err == DMX_OK);
  settle();
}

int main(void) {
  TF_RUN(t_rx_boundaries_and_waits);
  TF_RUN(t_silence_is_not_completion);
  TF_RUN(t_break_overflow_consumer);
  TF_RUN(t_dub_bad_prefix_not_dmx);
  TF_RUN(t_dub_with_full_dmx_queue);
  TF_RUN(t_dub_all_slots_busy);
  TF_RUN(t_dub_partial_recovery);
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
