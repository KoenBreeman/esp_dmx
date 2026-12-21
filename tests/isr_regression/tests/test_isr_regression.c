/* Regression tests that drive the VERBATIM production dmx_uart_isr()
 * (extracted from src/dmx/hal/uart.c at build time) together with the real
 * rx_pool.c and rdm/driver.c (rdm_read_header_isr).
 *
 * Finding IDs refer to the review report. REQUIRE_FIXED(id, ...) marks a
 * requirement that the reviewed commit is KNOWN to violate (XFAIL).
 * Limits: deterministic single-thread host model; no real interrupts, no
 * multicore, no wire timing. Not a hardware test. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include "isr_driver.h"
#include "test_framework.h"

static dmx_rx_lease_t lease;
static bool take(dmx_rx_frame_kind_t k) { return dmx_rx_pool_acquire(&hm_driver.rx_pool, k, &lease); }
static void done(void) { assert(dmx_rx_pool_release(&hm_driver.rx_pool, &lease)); }
#define POOL (hm_driver.rx_pool)

/* ---- B1: DMX frames are completed only by the next BREAK ---------------- */
static void t_b1_frame_ready_without_next_break(void) {
  hm_reset(false); isr_dmx_frame(24, 0x11);          /* 25 bytes incl. start code */
  REQUIRE_FIXED("B1", POOL.dmx_ready.count == 1 && hm_dm.count == 1);
  isr_break();                                       /* characterization: published here */
  CHECK(POOL.dmx_ready.count == 1 && hm_dm.count == 1);
  CHECK(take(DMX_RX_FRAME_KIND_DMX));
  CHECK(lease.metadata.size == 25 && lease.metadata.error == DMX_OK && lease.data[0] == 0x00 && lease.data[24] == 0x11);
  done();
}
/* Guard for any B1 fix: a LONGER frame after a shorter learned length must not
 * be published prematurely (size-based completion must not truncate it). */
static void t_b1_longer_next_frame_not_published_prematurely(void) {
  hm_reset(false); isr_dmx_frame(24, 0x11); isr_break();      /* learns size 24 */
  CHECK(hm_driver.dmx.size == 24);
  assert(take(DMX_RX_FRAME_KIND_DMX)); done();
  isr_byte(0x00);
  for (int i = 1; i <= 40; ++i) {                              /* back-to-back slots, no idle */
    isr_byte((uint8_t)i);
    CHECK(POOL.dmx_ready.count == 0);                          /* nothing READY mid-frame */
  }
  isr_break();
  CHECK(POOL.dmx_ready.count == 1);
  CHECK(take(DMX_RX_FRAME_KIND_DMX));
  CHECK(lease.metadata.size == 41 && lease.data[40] == 40 && lease.data[25] == 25);
  done();
}
static void t_b1_shorter_next_frame(void) {
  hm_reset(false); isr_dmx_frame(24, 0x11); isr_break();
  assert(take(DMX_RX_FRAME_KIND_DMX)); done();
  isr_byte(0x00); for (int i = 1; i <= 9; ++i) isr_byte((uint8_t)i);
  isr_break();
  CHECK(POOL.dmx_ready.count == 1 && take(DMX_RX_FRAME_KIND_DMX) && lease.metadata.size == 10);
  done();
}

/* ---- B2: discovery responses ---------------------------------------- */
static void t_b2_valid_dub_response(void) {
  static const uint8_t uid[6] = {0x05, 0xe0, 1, 2, 3, 4};
  for (int pre = 0; pre <= 7; pre += 7) {
    hm_reset(false); uint8_t r[32]; const size_t n = disc_response_build(r, pre, uid);
    isr_tx_done(true); isr_bytes(r, n);
    CHECK(POOL.rdm_ready.count == 1 && hm_rd.count == 1 && hm_request.count == 1);
    CHECK(take(DMX_RX_FRAME_KIND_RDM));
    CHECK(lease.metadata.size == n && lease.metadata.error == DMX_OK);
    CHECK(lease.metadata.completion_observed_us > 0 && memcmp(lease.data, r, n) == 0);
    CHECK(POOL.dropped_total == 0);
    done();
  }
}
static void t_b2_garbled_dub_response_is_reported(void) {
  hm_reset(false); isr_tx_done(true);
  for (int i = 0; i < 7; ++i) isr_byte(0xFE);
  isr_byte(0xAA); for (int i = 0; i < 16; ++i) isr_byte(0x11);   /* violates 0xAA/0x55 masks */
  /* A controller must be able to tell a collision from silence. */
  CHECK(POOL.rdm_ready.count == 1 && hm_rd.count == 1);
  CHECK(hm_dm.count == 0 && hm_request.count == 1);
  CHECK(take(DMX_RX_FRAME_KIND_RDM));
  CHECK(lease.metadata.error == DMX_ERR_IMPROPER_SLOT && lease.metadata.size == 24);
  CHECK(lease.metadata.start_code == RDM_PREAMBLE && lease.metadata.completion_observed_us > 0);
  done();
  for (int i = 0; i < 20; ++i) isr_byte(0x11);                   /* continued collision noise */
  CHECK(POOL.rdm_ready.count == 0 && POOL.dropped_rdm == 0);
  CHECK(hm_rd.count == 1 && hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
}
static void t_b2_bad_delimiter_and_checksum(void) {
  static const uint8_t uid[6] = {0x05, 0xe0, 1, 2, 3, 4};
  for (int mode = 0; mode < 4; ++mode) {
    hm_reset(false);
    uint8_t r[32]; size_t n = disc_response_build(r, 7, uid);
    if (mode == 0) r[7] = 0x11;  /* invalid delimiter */
    if (mode == 1) r[7] = 0xFE;  /* eight preambles */
    if (mode == 2) r[n - 1] ^= 0x80; /* valid mask, invalid checksum */
    if (mode == 3) { n = disc_response_build(r, 0, uid); r[n - 1] ^= 0x80; }
    isr_tx_done(true); isr_bytes(r, n);
    CHECK(POOL.rdm_ready.count == 1 && hm_rd.count == 1);
    CHECK(take(DMX_RX_FRAME_KIND_RDM));
    CHECK(lease.metadata.error == DMX_ERR_IMPROPER_SLOT);
    CHECK(lease.metadata.completion_observed_us > 0 && POOL.dropped_total == 0);
    done();
    isr_bytes(r, n); /* no second publication until a new capture */
    CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 1);
  }
}
static void t_b2_corrupt_outside_dub_is_discarded(void) {
  hm_reset(false); isr_break();
  for (int i = 0; i < 7; ++i) isr_byte(0xFE);
  isr_byte(0xAA); for (int i = 0; i < 16; ++i) isr_byte(0x11);
  CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0);
  CHECK(POOL.dropped_rdm == 1 && hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
}
static void t_b2_collision_with_framing_error(void) {
  hm_reset(false); isr_tx_done(true);
  for (int i = 0; i < 9; ++i) isr_byte(i < 7 ? 0xFE : 0xAA);
  isr_error_byte(0x11, DMX_INTR_RX_FRAMING_ERR);
  INFO_VAL("framing-error collision -> rdm_ready=%u dropped_rdm=%u dropped_dmx=%u",
           (unsigned)POOL.rdm_ready.count, POOL.dropped_rdm, POOL.dropped_dmx);
  /* Characterization (works today): a collision that also raises a UART error
   * IRQ IS visible to the controller as an error-flagged frame. */
  CHECK(POOL.rdm_ready.count == 1);
  CHECK(take(DMX_RX_FRAME_KIND_RDM)); CHECK(lease.metadata.error != DMX_OK); done();
}

/* ---- M1: request identity (characterization of the mechanism) -------- */
static void t_m1_identity_flips_on_next_break(void) {
  hm_reset(false); uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_SET_COMMAND, true, 0x00f0);
  isr_break(); isr_bytes(f, n);
  CHECK(POOL.rdm_ready.count == 1 && hm_driver.rx_request_sequence != 0);
  assert(take(DMX_RX_FRAME_KIND_RDM));
  CHECK(dmx_rdm_request_is_current_locked(&hm_driver, &lease));
  isr_break();                                      /* controller starts its next packet */
  CHECK(!dmx_rdm_request_is_current_locked(&hm_driver, &lease));
  done();
}

/* ---- M2: truncated RDM frame --------------------------------------- */
static void t_m2_truncated_rdm_not_published_as_ok(void) {
  hm_reset(false);
  isr_dmx_frame(24, 0x11); isr_break();
  assert(take(DMX_RX_FRAME_KIND_DMX)); done();
  CHECK(hm_driver.dmx.size == 24);
  uint8_t f[260]; rdm_build(f, 16, RDM_CC_SET_COMMAND, false, 0x00f0);
  isr_bytes(f, 30); isr_break();
  CHECK(POOL.rdm_ready.count == 1 && hm_rd.count == 1);
  assert(take(DMX_RX_FRAME_KIND_RDM));
  CHECK(lease.metadata.size == 30);
  CHECK(lease.metadata.error == DMX_ERR_NOT_ENOUGH_SLOTS);
  CHECK(lease.metadata.completion_observed_us == 0);
  CHECK(memcmp(lease.data, f, 30) == 0);
  CHECK(hm_driver.dmx.err == DMX_ERR_NOT_ENOUGH_SLOTS);
  CHECK(hm_driver.rx_request_sequence == 0);
  CHECK(hm_driver.dmx.size == 24);
  done();
}

/* ---- M3: corrupt RDM frame drop accounting -------------------------- */
static void t_m3_bad_checksum_single_drop(void) {
  hm_reset(false); uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_SET_COMMAND, false, 0x00f0); f[n - 1] ^= 1;
  isr_break(); isr_bytes(f, n);
  const uint64_t seq_before = POOL.next_sequence;
  for (int i = 0; i < 100; ++i) isr_byte(0x55);
  CHECK(POOL.rdm_ready.count == 0 && POOL.dmx_ready.count == 0);
  CHECK(POOL.dropped_rdm <= 1 && POOL.dropped_total <= 1);
  CHECK(POOL.next_sequence == seq_before);                         /* no reserve churn */
  CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
  isr_dmx_frame(5, 7); isr_break();                                 /* port recovers on next BREAK */
  CHECK(POOL.dmx_ready.count == 1);
}
static void t_m3_garbage_after_valid_rdm_not_republished(void) {
  hm_reset(false); uint8_t f[260]; const size_t n = rdm_build(f, 4, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_break(); isr_bytes(f, n); for (int i = 0; i < 50; ++i) isr_byte(0x77);
  CHECK(POOL.rdm_ready.count == 1 && POOL.dropped_total == 0);
}

/* ---- start-code driven reservation ------------------------------------- */
static void t_sc_break_alone_reserves_nothing(void) {
  hm_reset(false); const uint64_t seq = POOL.next_sequence;
  isr_break(); isr_break();
  CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
  CHECK(POOL.dropped_total == 0 && POOL.next_sequence == seq);
}
static void t_sc_kind_from_first_byte(void) {
  hm_reset(false); isr_break(); isr_byte(0x00);
  uint8_t i = hm_driver.rx_active_index;
  CHECK(i != DMX_RX_POOL_INVALID_INDEX && POOL.buffers[i].kind == DMX_RX_FRAME_KIND_DMX && i >= 1);
  hm_reset(false); uint8_t f[260]; rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_break(); isr_byte(f[0]);
  i = hm_driver.rx_active_index;
  CHECK(i == 0 && POOL.buffers[i].kind == DMX_RX_FRAME_KIND_RDM);
  for (int sc = 0; sc < 3; ++sc) {                                  /* 0xFE / 0xAA also RDM-class */
    hm_reset(false); isr_break(); isr_byte(sc == 0 ? 0xFE : sc == 1 ? 0xAA : 0xCC);
    CHECK(POOL.buffers[hm_driver.rx_active_index].kind == DMX_RX_FRAME_KIND_RDM);
  }
}
static void t_sc_dmx_never_uses_rdm_buffer_and_never_overwrites(void) {
  hm_reset(false);
  isr_dmx_frame(4, 0xA1); isr_dmx_frame(4, 0xA2); isr_dmx_frame(4, 0xA3);  /* third BREAK publishes 2nd */
  isr_break();
  CHECK(POOL.dmx_ready.count == 2);                                /* buffers 1,2 only */
  isr_dmx_frame(4, 0xA4); isr_break();                              /* both READY: must drop, not overwrite */
  CHECK(POOL.dmx_ready.count == 2 && POOL.dropped_dmx >= 1);
  CHECK(take(DMX_RX_FRAME_KIND_DMX)); CHECK(lease.data[1] == 0xA1); done();
  CHECK(take(DMX_RX_FRAME_KIND_DMX)); CHECK(lease.data[1] == 0xA2); done();   /* FIFO order, intact */
}
static void t_sc_rdm_survives_full_dmx_pool(void) {
  hm_reset(false); isr_dmx_frame(4, 1); isr_dmx_frame(4, 2); isr_break();      /* buffers 1,2 READY */
  uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  const uint32_t d0 = POOL.dropped_total;
  isr_break(); isr_bytes(f, n);
  CHECK(POOL.rdm_ready.count == 1 && POOL.dropped_total == d0);    /* buffer 0 reserved for RDM */
}

/* ---- DMX-only mode --------------------------------------------------- */
static void t_dmx_only_ignores_rdm_without_reserve_or_drop(void) {
  uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  const uint8_t scs[3] = {0xCC, 0xFE, 0xAA};
  for (int k = 0; k < 3; ++k) {
    hm_reset(true); const uint64_t seq = POOL.next_sequence;
    isr_break(); f[0] = scs[k]; isr_bytes(f, n);
    CHECK(POOL.rdm_ready.count == 0 && POOL.dmx_ready.count == 0 && POOL.dropped_total == 0);
    CHECK(POOL.next_sequence == seq && hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
    CHECK(hm_driver.dmx.progress == DMX_PROGRESS_STALE && hm_driver.dmx.head == DMX_HEAD_WAITING_FOR_BREAK);
    isr_dmx_frame(6, 9); isr_break();                                /* DMX recovers on next BREAK */
    CHECK(POOL.dmx_ready.count == 1 && hm_dm.count == 1 && hm_rd.count == 0);
  }
}
static void t_dmx_only_rdm_followed_by_rx_error(void) {
  hm_reset(true); isr_break(); isr_byte(0xCC); isr_error_byte(0x00, DMX_INTR_RX_FRAMING_ERR);
  CHECK(POOL.dmx_ready.count == 0 && POOL.rdm_ready.count == 0 && POOL.dropped_total == 0);
}
static void t_dmx_only_uses_all_buffers_no_overwrite(void) {
  hm_reset(true);
  for (uint8_t v = 1; v <= 4; ++v) isr_dmx_frame(3, v);
  isr_break();
  CHECK(POOL.dmx_ready.count == 3 && POOL.dropped_dmx == 1);
  for (uint8_t v = 1; v <= 3; ++v) { CHECK(take(DMX_RX_FRAME_KIND_DMX)); CHECK(lease.data[1] == v); done(); }
}
static void t_default_mode_has_only_two_dmx_buffers(void) {
  hm_reset(false);
  for (uint8_t v = 1; v <= 4; ++v) isr_dmx_frame(3, v);
  isr_break();
  CHECK(POOL.dmx_ready.count == 2 && POOL.dropped_dmx == 2);
}

/* ---- error / overlength / lifecycle ----------------------------------- */
static void t_rx_error_publishes_flagged_frame_once(void) {
  hm_reset(false); isr_break(); isr_byte(0x00); for (int i = 1; i < 5; ++i) isr_byte((uint8_t)i);
  isr_error_byte(0x55, DMX_INTR_RX_FRAMING_ERR);
  for (int i = 0; i < 10; ++i) isr_byte(0x66);
  isr_break();
  CHECK(POOL.dmx_ready.count == 1 && take(DMX_RX_FRAME_KIND_DMX));
  CHECK(lease.metadata.error == DMX_ERR_IMPROPER_SLOT && lease.metadata.size == 6);
  done();
}
static void t_overlong_frame_memory_safe(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    isr_dmx_frame(24, 0x11); isr_break();
    assert(take(DMX_RX_FRAME_KIND_DMX)); done();
    CHECK(hm_driver.dmx.size == 24);
    isr_byte(0x00);
    for (int i = 0; i < DMX_PACKET_SIZE_MAX - 1; ++i) isr_byte((uint8_t)i);
    CHECK(POOL.dmx_ready.count == 1 && hm_rd.count == 0);
    assert(take(DMX_RX_FRAME_KIND_DMX));
    CHECK(lease.metadata.size == DMX_PACKET_SIZE_MAX && lease.metadata.error == DMX_OK);
    CHECK(lease.data[512] == 255);
    const uint64_t sequence = lease.metadata.sequence;
    for (int i = 512; i < 700; ++i) isr_byte((uint8_t)i);
    CHECK(hm_driver.dmx.head == DMX_PACKET_SIZE_MAX + 1);
    CHECK(hm_driver.rx_dmx_trailing_overlength == 1);
    CHECK(hm_driver.dmx.err == DMX_ERR_IMPROPER_SLOT);
    CHECK(lease.data[512] == 255 && lease.metadata.sequence == sequence);
    CHECK(lease.metadata.error == DMX_OK && lease.metadata.size == DMX_PACKET_SIZE_MAX);
    CHECK(dmx_rx_pool_lease_is_valid(&POOL, &lease)); done();
    isr_break();
    CHECK(POOL.dmx_ready.count == 0 && POOL.dropped_dmx == 0);
    CHECK(hm_driver.dmx.size == DMX_PACKET_SIZE_MAX - 1);
    CHECK(hm_driver.rx_dmx_trailing_overlength == 1);
    isr_dmx_frame(3, 1); isr_break();
    CHECK(POOL.dmx_ready.count == 1 && hm_driver.dmx.size == 3);
    assert(take(DMX_RX_FRAME_KIND_DMX));
    CHECK(lease.metadata.size == 4 && lease.metadata.error == DMX_OK); done();
  }
}
static void t_overlong_same_fifo_chunk(void) {
  hm_reset(false); isr_break(); isr_byte(0);
  for (int i = 0; i < DMX_PACKET_SIZE_MAX - 2; ++i) isr_byte(1);
  // One byte fits, two additional bytes do not. Inject one FIFO IRQ.
  assert(hm_fifo_len == 0);
  hm_fifo[0] = 2; hm_fifo[1] = 3; hm_fifo[2] = 4; hm_fifo_len = 3;
  hm_hw_status |= DMX_INTR_RX_DATA;
  dmx_uart_isr(&hm_driver);
  CHECK(hm_driver.dmx.head == DMX_PACKET_SIZE_MAX + 1 && hm_fifo_len == 0);
  CHECK(POOL.dmx_ready.count == 0 && hm_driver.rx_dmx_trailing_overlength == 0);
  isr_break();
  CHECK(POOL.dmx_ready.count == 0 && POOL.dropped_dmx == 1);
  CHECK(hm_driver.dmx.err == DMX_ERR_IMPROPER_SLOT);
  CHECK(hm_driver.dmx.size == DMX_PACKET_SIZE_MAX);
}
static void t_maximum_dmx_length_valid(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    isr_dmx_frame(DMX_PACKET_SIZE_MAX - 2, 0x33);
    CHECK(POOL.dmx_ready.count == 0 && hm_dm.count == 0);
    isr_byte(0x44); /* Exactly 513 bytes, no next BREAK. */
    CHECK(POOL.dmx_ready.count == 1 && hm_dm.count == 1 && POOL.dropped_total == 0);
    CHECK(hm_driver.rx_dmx_at_capacity && hm_driver.dmx.size == DMX_PACKET_SIZE_MAX - 1);
    assert(take(DMX_RX_FRAME_KIND_DMX));
    CHECK(lease.metadata.size == DMX_PACKET_SIZE_MAX && lease.metadata.error == DMX_OK);
    CHECK(lease.metadata.completion_observed_us > 0);
    CHECK(lease.data[DMX_PACKET_SIZE_MAX - 1] == 0x44); done();
    isr_break();
    CHECK(POOL.dmx_ready.count == 0 && !hm_driver.rx_dmx_at_capacity);
    CHECK(hm_driver.rx_dmx_trailing_overlength == 0);
  }
}
static void t_full_frame_pool_exhaustion(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    const unsigned capacity = mode ? 3 : 2;
    for (unsigned i = 0; i < capacity; ++i) isr_dmx_frame(512, (uint8_t)(i + 1));
    CHECK(POOL.dmx_ready.count == capacity && hm_dm.count == capacity);
    isr_dmx_frame(512, 0x77);
    CHECK(POOL.dmx_ready.count == capacity && POOL.dropped_dmx == 1);
    isr_byte(0x88); isr_byte(0x99); isr_break();
    CHECK(POOL.dropped_dmx == 1 && hm_driver.rx_dmx_trailing_overlength == 1);
    for (unsigned i = 0; i < capacity; ++i) {
      assert(take(DMX_RX_FRAME_KIND_DMX));
      CHECK(lease.data[512] == i + 1 && lease.metadata.error == DMX_OK); done();
    }
  }
}
static void t_disabled_port_ignores_rx(void) {
  hm_reset(false); hm_driver.is_enabled = false; isr_dmx_frame(4, 1); isr_break();
  CHECK(POOL.dmx_ready.count == 0 && POOL.dropped_total == 0 && !hm_driver.uart_isr_active);
}
static void cb(dmx_port_t p, void *ctx, BaseType_t *w) { (void)p; (void)w; ++*(unsigned *)ctx; }
static void t_break_fifo_overflow(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    for (int data = 0; data <= 1; ++data) {
      hm_reset(mode != 0);
      unsigned calls = 0;
      hm_driver.rx_ready_callback = cb;
      hm_driver.rx_ready_context = &calls;
      isr_dmx_frame(24, 0x42);
      hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
      const int previous = hm_driver.dmx.size;
      CHECK(previous != 24);
      if (data) {
        hm_fifo[hm_fifo_len++] = 0xaa;
        hm_hw_status |= DMX_INTR_RX_DATA;
      }
      hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
      isr_break();
      CHECK(hm_driver.dmx.size == previous);
      CHECK(hm_driver.dmx.err == DMX_ERR_UART_OVERFLOW);
      CHECK(hm_notify.count == 1 && hm_notify.task == hm_driver.task_waiting);
      CHECK(hm_notify.action == eSetValueWithOverwrite);
      CHECK(hm_notify.value == DMX_ERR_UART_OVERFLOW);
      CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
      CHECK(POOL.dmx_ready.count == 1 && hm_dm.count == 1 && calls == 1);
      CHECK(hm_mixed.count == 1 && !hm_rd.count && !hm_request.count);
      assert(take(DMX_RX_FRAME_KIND_DMX));
      CHECK(lease.metadata.error == DMX_ERR_UART_OVERFLOW);
      CHECK(lease.metadata.size == 25 && lease.data[24] == 0x42);
      done();
      // The same BREAK must arm the next frame.
      isr_byte(0); isr_byte(0x55); isr_break();
      CHECK(hm_driver.dmx.size == 1 && calls == 2);
      CHECK(hm_driver.dmx.err == DMX_OK && hm_notify.count == 2 && hm_notify.value == DMX_OK);
      assert(take(DMX_RX_FRAME_KIND_DMX));
      CHECK(lease.metadata.error == DMX_OK && lease.metadata.size == 2 && lease.data[1] == 0x55);
      done();
      CHECK(!POOL.dmx_ready.count);
    }
  }
}
static void t_break_overflow_empty(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    isr_break();
    hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
    hm_driver.dmx.err = DMX_ERR_IMPROPER_SLOT;
    hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
    isr_break();
    CHECK(hm_driver.dmx.head == 0 && hm_driver.dmx.progress == DMX_PROGRESS_IN_BREAK);
    CHECK(hm_driver.dmx.err == DMX_ERR_IMPROPER_SLOT && hm_driver.dmx.size == DMX_PACKET_SIZE_MAX);
    CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX && !POOL.dropped_total);
    CHECK(!POOL.dmx_ready.count && !POOL.rdm_ready.count && !hm_notify.count);
    CHECK(!hm_dm.count && !hm_rd.count && !hm_request.count && !hm_mixed.count);
    isr_byte(0); isr_byte(0x33); isr_break();
    CHECK(hm_notify.count == 1 && hm_notify.value == DMX_OK);
    assert(take(DMX_RX_FRAME_KIND_DMX));
    CHECK(lease.metadata.size == 2 && lease.data[1] == 0x33 && lease.metadata.error == DMX_OK);
    done();
  }
}

static void t_break_overflow_dub(void) {
  for (int partial = 0; partial <= 1; ++partial) {
    hm_reset(false);
    isr_tx_done(true);
    CHECK(hm_driver.dmx.progress == DMX_PROGRESS_IN_DATA && hm_driver.dmx.head == 0);
    if (partial) isr_byte(RDM_PREAMBLE);
    hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
    hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
    isr_break();
    CHECK(!hm_dm.count && !POOL.dmx_ready.count && !POOL.dropped_total);
    CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
    CHECK(hm_driver.dmx.progress == DMX_PROGRESS_IN_BREAK && hm_driver.dmx.head == 0);
    CHECK(hm_driver.controller_start_observed_us > 0 && hm_start.count == 1);
    CHECK(hm_driver.dmx.size == DMX_PACKET_SIZE_MAX);
    if (partial) {
      CHECK(hm_rd.count == 1 && POOL.rdm_ready.count == 1 && hm_request.count == 1);
      CHECK(hm_notify.count == 1 && hm_notify.value == DMX_ERR_NOT_ENOUGH_SLOTS);
      CHECK(hm_driver.dmx.err == DMX_ERR_NOT_ENOUGH_SLOTS);
      assert(take(DMX_RX_FRAME_KIND_RDM));
      CHECK(lease.metadata.error == DMX_ERR_NOT_ENOUGH_SLOTS);
      CHECK(lease.metadata.size == 1 && lease.data[0] == RDM_PREAMBLE);
      done();
    } else {
      CHECK(!hm_rd.count && !POOL.rdm_ready.count && !hm_request.count && !hm_mixed.count);
      CHECK(!hm_notify.count && !hm_driver.controller_dub_start_observed_us);
    }
  }
}

static void t_break_overflow_overlong(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    isr_dmx_frame(DMX_PACKET_SIZE_MAX - 2, 0x11);
    // Cross capacity in one FIFO read, before the BREAK/overflow IRQ.
    hm_fifo[0] = 2; hm_fifo[1] = 3; hm_fifo_len = 2;
    hm_hw_status |= DMX_INTR_RX_DATA;
    dmx_uart_isr(&hm_driver);
    CHECK(hm_driver.dmx.head == DMX_PACKET_SIZE_MAX + 1);
    hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
    hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
    isr_break();
    CHECK(hm_driver.dmx.err == DMX_ERR_IMPROPER_SLOT);
    CHECK(hm_notify.count == 1 && hm_notify.value == DMX_ERR_IMPROPER_SLOT);
    CHECK(hm_driver.dmx.size == DMX_PACKET_SIZE_MAX && POOL.dropped_dmx == 1);
    CHECK(!POOL.dmx_ready.count && !POOL.rdm_ready.count && !hm_dm.count && !hm_rd.count);
    CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
  }
}

static void t_break_overflow_pool_pressure(void) {
  for (int mode = 0; mode <= 1; ++mode) {
    hm_reset(mode != 0);
    hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
    isr_break();
    CHECK(!hm_dm.count && !hm_rd.count && !POOL.dmx_ready.count);
    isr_dmx_frame(512, 0x11);
    assert(take(DMX_RX_FRAME_KIND_DMX));
    const unsigned queued = mode ? 2 : 1;
    for (unsigned i = 0; i < queued; ++i) isr_dmx_frame(512, 0x22);
    isr_dmx_frame(3, 0x33);
    hm_hw_status |= DMX_INTR_RX_FIFO_OVERFLOW;
    isr_break();
    CHECK(hm_driver.dmx.size == 512 && POOL.dropped_dmx == 1);
    CHECK(POOL.dmx_ready.count == queued && hm_dm.count == queued + 1);
    CHECK(lease.metadata.error == DMX_OK && lease.data[512] == 0x11);
    done();
    for (unsigned i = 0; i < queued; ++i) {
      assert(take(DMX_RX_FRAME_KIND_DMX));
      CHECK(lease.metadata.error == DMX_OK && lease.data[512] == 0x22);
      done();
    }
  }
}
static void t_callback_only_for_dmx_frames(void) {
  hm_reset(false); unsigned calls = 0; hm_driver.rx_ready_callback = cb; hm_driver.rx_ready_context = &calls;
  isr_dmx_frame(3, 1); isr_break(); CHECK(calls == 1 && !hm_driver.uart_isr_active);
  uint8_t f[260]; const size_t n = rdm_build(f, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  isr_break(); isr_bytes(f, n); CHECK(calls == 1);
}
/* The ISR must not acknowledge a different event that arrived after its read. */
static void t_rx_late_flags(void) {
  // A discarded RDM prefix in DMX-only mode must not swallow a later BREAK.
  hm_reset(true);
  isr_break();
  hm_before_clear = DMX_INTR_RX_BREAK;
  isr_byte(RDM_SC);
  CHECK(hm_driver.dmx.progress == DMX_PROGRESS_IN_BREAK && !hm_rd.count);

  hm_reset(false);
  isr_tx_done(true);
  hm_before_clear = DMX_INTR_RX_BREAK;
  isr_byte(0x11);  // not a discovery prefix
  CHECK(hm_driver.dmx.progress == DMX_PROGRESS_IN_BREAK && !hm_dm.count);

  const uint32_t flags[] = {DMX_INTR_RX_BREAK, DMX_INTR_RX_FIFO_OVERFLOW,
                            DMX_INTR_RX_FRAMING_ERR};
  const dmx_err_t errors[] = {DMX_OK, DMX_ERR_UART_OVERFLOW, DMX_ERR_IMPROPER_SLOT};
  for (int mode = 0; mode <= 1; ++mode) {
    for (unsigned i = 0; i < 3; ++i) {
      hm_reset(mode != 0);
      isr_dmx_frame(23, 0x11);
      hm_before_clear = flags[i];
      isr_byte(0x55);
      CHECK(!hm_hw_status && !hm_before_clear && !hm_driver.uart_isr_active);
      CHECK(POOL.dmx_ready.count == 1 && hm_dm.count == 1);
      if (!POOL.dmx_ready.count) continue;
      assert(take(DMX_RX_FRAME_KIND_DMX));
      CHECK(lease.metadata.size == 25 && lease.data[24] == 0x55);
      CHECK(lease.metadata.error == errors[i] && hm_driver.dmx.err == errors[i]);
      CHECK(hm_driver.dmx.size == (i == 0 ? 24 : DMX_PACKET_SIZE_MAX));
      CHECK(hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
      done();
      isr_break();
      CHECK(!POOL.dmx_ready.count && !POOL.dropped_total && hm_dm.count == 1);
    }
  }
}

static void t_break_error_cutover(void) {
  const uint32_t faults[] = {DMX_INTR_RX_FRAMING_ERR, DMX_INTR_RX_FIFO_OVERFLOW,
                            DMX_INTR_RX_FRAMING_ERR | DMX_INTR_RX_FIFO_OVERFLOW};
  uint8_t rdm[260];
  const size_t rdm_len = rdm_build(rdm, 0, RDM_CC_GET_COMMAND, false, 0x0060);
  for (size_t i = 0; i < sizeof faults / sizeof faults[0]; ++i) {
    for (int kind = 0; kind <= 1; ++kind) {
      for (int data_irq = 0; data_irq <= 1; ++data_irq) {
        hm_reset(false);
        isr_dmx_frame(3, 0x42);
        hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
        const uint8_t sc = kind ? RDM_SC : 0;
        const int64_t next_start = hm_now_us;
        hm_irq_byte = sc;
        hm_before_clear = faults[i] | (data_irq ? DMX_INTR_RX_DATA : 0);
        isr_break();
        CHECK(hm_notify.count == 1 && hm_notify.value == DMX_OK);
        CHECK(hm_driver.dmx.err == DMX_OK && !POOL.dropped_total);
        CHECK(POOL.dmx_ready.count == 1 && hm_dm.count == 1);
        CHECK(POOL.rdm_ready.count == 0 && hm_rd.count == 0);
        CHECK(hm_driver.dmx.head == data_irq);
        if (take(DMX_RX_FRAME_KIND_DMX)) {
          CHECK(lease.metadata.size == 4 && lease.data[3] == 0x42);
          CHECK(lease.metadata.completion_observed_us == 0);
          done();
        }
        if (!data_irq) isr_byte(sc);
        if (kind) isr_bytes(rdm + 1, rdm_len - 1);
        else { isr_byte(0x55); isr_break(); }
        CHECK(hm_notify.count == 2 && hm_notify.value == DMX_OK);
        CHECK(kind ? hm_rd.count == 1 && hm_request.count == 1 : hm_dm.count == 2);
        bool ready = take(kind ? DMX_RX_FRAME_KIND_RDM : DMX_RX_FRAME_KIND_DMX);
        CHECK(ready);
        if (ready) {
          CHECK(lease.metadata.start_observed_us == next_start);
          CHECK(lease.metadata.error == DMX_OK && lease.metadata.start_code == sc);
          CHECK(lease.metadata.size == (kind ? rdm_len : 2));
          CHECK(kind ? !memcmp(lease.data, rdm, rdm_len) : lease.data[1] == 0x55);
          CHECK(lease.metadata.dropped_before == 0);
          done();
        }
        isr_break();
        CHECK(!POOL.dmx_ready.count && !POOL.rdm_ready.count && !POOL.dropped_total);
        CHECK(hm_notify.count == 2 && !hm_hw_status && !hm_driver.uart_isr_active);
      }

      hm_reset(false);
      hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
      hm_irq_byte = kind ? RDM_SC : 0;
      hm_after_clear = DMX_INTR_RX_DATA | faults[i]; // Real error in the first chunk.
      isr_break();
      const dmx_err_t error = i == 0 ? DMX_ERR_IMPROPER_SLOT : DMX_ERR_UART_OVERFLOW;
      CHECK(hm_notify.count == 1 && hm_notify.value == error && hm_driver.dmx.err == error);
      CHECK(kind ? hm_rd.count == 1 && hm_request.count == 1 : hm_dm.count == 1);
      bool ready = take(kind ? DMX_RX_FRAME_KIND_RDM : DMX_RX_FRAME_KIND_DMX);
      CHECK(ready);
      if (ready) {
        CHECK(lease.metadata.size == 1 && lease.metadata.error == error);
        CHECK(lease.metadata.start_code == hm_irq_byte && lease.metadata.dropped_before == 0);
        done();
      }
      CHECK(!POOL.dropped_total && hm_driver.rx_active_index == DMX_RX_POOL_INVALID_INDEX);
    }
  }
}

static void t_break_during_tx(void) {
  for (int tx_done = 0; tx_done <= 1; ++tx_done) {
    hm_reset(false);
    hm_driver.dmx.status = DMX_STATUS_SENDING;
    hm_driver.dmx.progress = DMX_PROGRESS_IN_DATA;
    hm_driver.dmx.head = 12;
    hm_driver.dmx.size = 25;
    hm_driver.is_controller = true; // DMX send, no expected RDM response.
    hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
    hm_hw_status = DMX_INTR_RX_BREAK | DMX_INTR_RX_FIFO_OVERFLOW |
                   (tx_done ? DMX_INTR_TX_DONE : 0);
    dmx_uart_isr(&hm_driver);
    CHECK(hm_driver.dmx.status == (tx_done ? DMX_STATUS_IDLE : DMX_STATUS_SENDING));
    CHECK(hm_driver.dmx.progress == (tx_done ? DMX_PROGRESS_COMPLETE : DMX_PROGRESS_IN_DATA));
    CHECK(hm_driver.dmx.head == 12 && hm_driver.dmx.size == 25);
    CHECK(!POOL.dmx_ready.count && !POOL.rdm_ready.count && !POOL.dropped_total);
    CHECK(hm_notify.count == (unsigned)tx_done && !hm_hw_status);
    if (tx_done) CHECK(hm_notify.action == eNoAction && hm_notify.value == DMX_OK);
  }
}

static void t_break_late_overflow_pool_pressure(void) {
  hm_reset(false);
  const unsigned capacity = DMX_RX_POOL_BUFFER_COUNT - 1; // One reserved for RDM.
  for (unsigned i = 0; i < capacity; ++i) {
    isr_dmx_frame(3, 0x11);
    isr_break();
  }
  isr_dmx_frame(4, 0x22);
  CHECK(POOL.dropped_dmx == 1 && POOL.dropped_total == 1);
  hm_driver.task_waiting = xTaskGetCurrentTaskHandle();
  hm_after_snapshot = DMX_INTR_RX_FIFO_OVERFLOW;
  isr_break();
  CHECK(hm_notify.count == 1 && hm_notify.value == DMX_ERR_UART_OVERFLOW);
  CHECK(hm_driver.dmx.err == DMX_ERR_UART_OVERFLOW && hm_driver.dmx.size == 3);
  CHECK(hm_driver.dmx.progress == DMX_PROGRESS_IN_BREAK && hm_driver.dmx.head == 0);
  CHECK(POOL.dropped_dmx == 1 && hm_dm.count == capacity);
  while (take(DMX_RX_FRAME_KIND_DMX)) done();
  isr_byte(0); isr_byte(0x33); isr_break();
  CHECK(hm_notify.count == 2 && hm_notify.value == DMX_OK);
  bool ready = take(DMX_RX_FRAME_KIND_DMX);
  CHECK(ready);
  if (ready) {
    CHECK(lease.metadata.size == 2 && lease.data[1] == 0x33);
    CHECK(lease.metadata.dropped_before == 0 && lease.metadata.error == DMX_OK);
    done();
  }
  CHECK(POOL.dropped_total == 1);
}

/* FIFO data at BREAK has no per-byte timestamp. Preserve the staged
 * prefix, but an ambiguous boundary must not teach a new length. */
static void t_break_pending_fifo(void) {
  hm_reset(false);
  hm_before_clear = DMX_INTR_RX_DATA;
  isr_break();
  CHECK(hm_driver.dmx.head == 1 && !hm_fifo_len && !hm_hw_status);
  isr_byte(0x33); isr_break();
  assert(take(DMX_RX_FRAME_KIND_DMX));
  CHECK(lease.metadata.size == 2 && lease.data[0] == 0 && lease.data[1] == 0x33);
  done();
  for (int mode = 0; mode <= 1; ++mode) {
    for (int tail = 0; tail <= 2; ++tail) {
      hm_reset(mode != 0);
      isr_dmx_frame(24, 0x11); isr_break();
      assert(take(DMX_RX_FRAME_KIND_DMX));
      done();
      CHECK(hm_driver.dmx.size == 24);
      isr_dmx_frame(12, 0x44);
      for (int i = 0; i < tail; ++i) hm_fifo[hm_fifo_len++] = (uint8_t)(0x77 + i);
      hm_hw_status |= DMX_INTR_RX_DATA;
      isr_break();
      CHECK(hm_driver.dmx.size == (tail ? 24 : 12));
      CHECK(!hm_fifo_len && POOL.dmx_ready.count == 1 && !POOL.dropped_total);
      assert(take(DMX_RX_FRAME_KIND_DMX));
      CHECK(lease.metadata.size == 13 && lease.data[12] == 0x44);
      CHECK(lease.metadata.completion_observed_us == 0);
      done();
      isr_byte(0); isr_byte(0x66); isr_break();
      assert(take(DMX_RX_FRAME_KIND_DMX));
      CHECK(lease.metadata.size == 2 && lease.data[1] == 0x66 && lease.metadata.error == DMX_OK);
      done();
      CHECK(hm_driver.dmx.size == 1 && !POOL.dmx_ready.count);
    }
  }
}

static void t_isr_cost_informational(void) {      /* operation count, not time */
  hm_reset(false); isr_break(); isr_byte(0); hm_crit_enters = 0;
  for (int i = 0; i < 200; ++i) isr_byte(1);
  INFO_VAL("critical-section entries per received DMX slot: %.2f (host operation count, not a latency measurement)",
           hm_crit_enters / 200.0);
}

int main(void) {
  TF_RUN(t_b1_frame_ready_without_next_break);
  TF_RUN(t_b1_longer_next_frame_not_published_prematurely);
  TF_RUN(t_b1_shorter_next_frame);
  TF_RUN(t_b2_valid_dub_response);
  TF_RUN(t_b2_garbled_dub_response_is_reported);
  TF_RUN(t_b2_bad_delimiter_and_checksum);
  TF_RUN(t_b2_corrupt_outside_dub_is_discarded);
  TF_RUN(t_b2_collision_with_framing_error);
  TF_RUN(t_m1_identity_flips_on_next_break);
  TF_RUN(t_m2_truncated_rdm_not_published_as_ok);
  TF_RUN(t_m3_bad_checksum_single_drop);
  TF_RUN(t_m3_garbage_after_valid_rdm_not_republished);
  TF_RUN(t_sc_break_alone_reserves_nothing);
  TF_RUN(t_sc_kind_from_first_byte);
  TF_RUN(t_sc_dmx_never_uses_rdm_buffer_and_never_overwrites);
  TF_RUN(t_sc_rdm_survives_full_dmx_pool);
  TF_RUN(t_dmx_only_ignores_rdm_without_reserve_or_drop);
  TF_RUN(t_dmx_only_rdm_followed_by_rx_error);
  TF_RUN(t_dmx_only_uses_all_buffers_no_overwrite);
  TF_RUN(t_default_mode_has_only_two_dmx_buffers);
  TF_RUN(t_rx_error_publishes_flagged_frame_once);
  TF_RUN(t_overlong_frame_memory_safe);
  TF_RUN(t_overlong_same_fifo_chunk);
  TF_RUN(t_maximum_dmx_length_valid);
  TF_RUN(t_full_frame_pool_exhaustion);
  TF_RUN(t_disabled_port_ignores_rx);
  TF_RUN(t_callback_only_for_dmx_frames);
  TF_RUN(t_break_fifo_overflow);
  TF_RUN(t_break_overflow_empty);
  TF_RUN(t_break_overflow_dub);
  TF_RUN(t_break_overflow_overlong);
  TF_RUN(t_break_overflow_pool_pressure);
  TF_RUN(t_rx_late_flags);
  TF_RUN(t_break_error_cutover);
  TF_RUN(t_break_during_tx);
  TF_RUN(t_break_late_overflow_pool_pressure);
  TF_RUN(t_break_pending_fifo);
  TF_RUN(t_isr_cost_informational);
  return tf_finish(1, 0, 0);
}
