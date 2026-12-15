#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dmx/rx_capture.h"

/* Regression for the former speculative DMX -> RDM refinement path.
 * The UART now classifies on its first nonempty FIFO chunk. This test calls
 * that same production helper, not a reimplementation of pool allocation. */
static uint8_t publish(dmx_rx_pool_t *pool, uint8_t sc, uint8_t value) {
  const uint8_t data[] = {sc, value, value};
  uint8_t idx = dmx_rx_capture_chunk_isr(pool, DMX_RX_POOL_INVALID_INDEX,
                                         0, data, sizeof(data));
  assert(idx != DMX_RX_POOL_INVALID_INDEX);
  dmx_rx_frame_metadata_t meta = {.size = sizeof(data), .start_code = sc};
  assert(dmx_rx_pool_publish_isr(pool, idx, &meta));
  return idx;
}

static void test_reserved_rdm_and_drops(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 1));
  uint8_t dm1 = publish(&pool, 0, 0x11);
  uint8_t dm2 = publish(&pool, 0, 0x22);
  assert(dm1 == 1 && dm2 == 2);
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  /* One DMX is LEASED, the other READY. RDM must use slot zero without
   * a fictitious DMX drop, and without overwriting either DMX frame. */
  assert(publish(&pool, 0xcc, 0x33) == 0);
  assert(!pool.dropped_total && !pool.dropped_dmx && !pool.dropped_rdm);
  const uint8_t rd[] = {0xcc, 0x44, 0x45};
  uint8_t index = dmx_rx_capture_chunk_isr(&pool, DMX_RX_POOL_INVALID_INDEX, 0, rd, 1);
  assert(index == DMX_RX_POOL_INVALID_INDEX);
  assert(pool.dropped_total == 1 && pool.dropped_rdm == 1 && !pool.dropped_dmx);
  /* Release a buffer after the first chunk; never salvage a partial frame. */
  assert(lease.data[1] == 0x11);
  assert(dmx_rx_pool_release(&pool, &lease));
  index = dmx_rx_capture_chunk_isr(&pool, index, 1, rd + 1, 2);
  assert(index == DMX_RX_POOL_INVALID_INDEX && pool.dropped_total == 1);
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.data[1] == 0x22 && dmx_rx_pool_release(&pool, &lease));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
  assert(lease.data[1] == 0x33 && dmx_rx_pool_release(&pool, &lease));
  assert(publish(&pool, 0xfe, 0x55) == 0);
  assert(pool.dropped_total == 1);
}

static void test_dmx_drop_and_exhaustion(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 2));
  publish(&pool, 0, 1);
  publish(&pool, 0, 2);
  const uint8_t dm[] = {0, 9};
  uint8_t index = dmx_rx_capture_chunk_isr(&pool, DMX_RX_POOL_INVALID_INDEX, 0, dm, 1);
  assert(index == DMX_RX_POOL_INVALID_INDEX);
  assert(pool.dropped_total == 1 && pool.dropped_dmx == 1 && !pool.dropped_rdm);
  assert(dmx_rx_capture_chunk_isr(&pool, index, 1, dm + 1, 1) == index);
  assert(pool.dropped_total == 1);
  /* The reserve-only RDM slot is still free. Simulate generation exhaustion. */
  pool.next_generation = 0;
  const uint8_t dub[] = {0xaa, 0x55};
  index = dmx_rx_capture_chunk_isr(&pool, DMX_RX_POOL_INVALID_INDEX, 0, dub, 1);
  assert(index == DMX_RX_POOL_INVALID_INDEX);
  assert(pool.dropped_total == 2 && pool.dropped_dmx == 1 && pool.dropped_rdm == 1);
  assert(dmx_rx_capture_chunk_isr(&pool, index, 1, dub + 1, 1) == index);
  assert(pool.dropped_total == 2);
}

static void test_sequence_exhaustion(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 3));
  pool.next_sequence = UINT64_MAX;
  const uint8_t rd[] = {0xcc, 0x01};
  uint8_t index = dmx_rx_capture_chunk_isr(&pool, DMX_RX_POOL_INVALID_INDEX, 0, rd, 2);
  assert(index == DMX_RX_POOL_INVALID_INDEX);
  assert(pool.dropped_total == 1 && pool.dropped_rdm == 1 && !pool.dropped_dmx);
}

int main(void) {
  test_reserved_rdm_and_drops();
  test_dmx_drop_and_exhaustion();
  test_sequence_exhaustion();
  puts("PASS: no fictitious/double drops, RDM reserve, exhaustion and no partial recovery");
  return 0;
}
