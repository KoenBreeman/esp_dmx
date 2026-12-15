#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dmx/rx_capture.h"

/* The UART's real chunk-capture helper and RX pool are used here. UART
 * interrupts, FIFO read and BREAK publication are simulated, not hardware. */
static void check_frame(dmx_rx_pool_t *pool, size_t size, size_t split,
                        uint8_t sc, dmx_rx_frame_kind_t kind) {
  uint8_t data[DMX_RX_POOL_BUFFER_SIZE];
  for (size_t i = 0; i < size; ++i) data[i] = (uint8_t)(i * 13u);
  data[0] = sc;
  uint8_t index = DMX_RX_POOL_INVALID_INDEX;
  uint64_t before = pool->next_sequence;
  /* BREAK / discovery turnaround with no data must not allocate. */
  index = dmx_rx_capture_chunk_isr(pool, index, 0, data, 0);
  assert(index == DMX_RX_POOL_INVALID_INDEX && pool->next_sequence == before);
  index = dmx_rx_capture_chunk_isr(pool, index, 0, data, split);
  assert(index != DMX_RX_POOL_INVALID_INDEX);
  assert(pool->buffers[index].kind == kind);
  assert(pool->next_sequence == before + 1);
  size_t offset = split;
  while (offset < size) {
    size_t chunk = size - offset > 17 ? 17 : size - offset;
    uint8_t next = dmx_rx_capture_chunk_isr(pool, index, offset, data + offset, chunk);
    assert(next == index && pool->next_sequence == before + 1);
    offset += chunk;
  }
  dmx_rx_frame_metadata_t meta = {.size = size, .start_code = sc, .error = 0};
  assert(dmx_rx_pool_publish_isr(pool, index, &meta));
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(pool, kind, &lease));
  assert(lease.metadata.size == size && lease.metadata.sequence == before);
  assert(memcmp(lease.data, data, size) == 0);
  assert(dmx_rx_pool_release(pool, &lease));
  assert(!pool->dropped_total);
}

/* Exercise the actual pool and first-byte helper. UART IRQs are not mocked
 * here; the separate source test checks the ISR's early-discard branch. */
static void check_dmx_only(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 2));
  assert(!pool.dmx_only);
  pool.dmx_only = true;
  check_frame(&pool, 513, 1, 0x00, DMX_RX_FRAME_KIND_DMX);
  check_frame(&pool, 13, 3, 0x01, DMX_RX_FRAME_KIND_DMX);
  const uint8_t codes[] = {0xcc, 0xfe, 0xaa};
  const uint64_t before = pool.next_sequence;
  for (size_t i = 0; i < sizeof(codes); ++i) {
    const uint8_t frame[] = {codes[i], 0x01, 0x02};
    assert(dmx_rx_capture_ignores_start_code(&pool, frame[0]));
    uint8_t index = dmx_rx_capture_chunk_isr(
        &pool, DMX_RX_POOL_INVALID_INDEX, 0, frame, 1);
    assert(index == DMX_RX_POOL_INVALID_INDEX);
    assert(dmx_rx_capture_chunk_isr(&pool, index, 1, frame + 1, 2) == index);
    assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) == index);
    assert(dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM) == index);
  }
  assert(pool.next_sequence == before && pool.dropped_total == 0);
  assert(pool.rdm_ready.count == 0);
  assert(!dmx_rx_capture_ignores_start_code(&pool, 0x00));
  assert(!dmx_rx_capture_ignores_start_code(&pool, 0x01));

  /* Three queued frames, including a non-RDM alternate start code. */
  for (uint8_t i = 0; i < DMX_RX_POOL_BUFFER_COUNT; ++i) {
    const uint8_t frame[] = {i == 2 ? 0x01 : 0x00, i};
    const uint8_t index = dmx_rx_capture_chunk_isr(
        &pool, DMX_RX_POOL_INVALID_INDEX, 0, frame, sizeof(frame));
    assert(index == i);
    const dmx_rx_frame_metadata_t meta = {
        .size = sizeof(frame), .start_code = frame[0], .error = 0};
    assert(dmx_rx_pool_publish_isr(&pool, index, &meta));
  }
  assert(pool.dmx_ready.count == 3 && pool.rdm_ready.count == 0);
  dmx_rx_lease_t held;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &held));
  assert(held.index == 0 && held.data[1] == 0);
  for (size_t i = 0; i < sizeof(codes); ++i) {
    assert(dmx_rx_capture_chunk_isr(&pool, DMX_RX_POOL_INVALID_INDEX,
                                   0, &codes[i], 1) == DMX_RX_POOL_INVALID_INDEX);
  }
  assert(pool.dropped_total == 0);
  const uint8_t dmx[] = {0, 0x77};
  uint8_t index = dmx_rx_capture_chunk_isr(
      &pool, DMX_RX_POOL_INVALID_INDEX, 0, dmx, 1);
  assert(index == DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_capture_chunk_isr(&pool, index, 1, dmx + 1, 1) == index);
  assert(pool.dropped_total == 1 && pool.dropped_dmx == 1 && pool.dropped_rdm == 0);
  assert(dmx_rx_pool_lease_is_valid(&pool, &held) && held.data[1] == 0);
  assert(dmx_rx_pool_release(&pool, &held));
  /* Reuse slot zero, preserving READY FIFO order. */
  index = dmx_rx_capture_chunk_isr(&pool, DMX_RX_POOL_INVALID_INDEX, 0, dmx, sizeof(dmx));
  assert(index == 0);
  const dmx_rx_frame_metadata_t meta = {.size = sizeof(dmx), .start_code = 0};
  assert(dmx_rx_pool_publish_isr(&pool, index, &meta));
  const uint8_t expected[] = {1, 2, 0x77};
  for (size_t i = 0; i < sizeof(expected); ++i) {
    dmx_rx_lease_t lease;
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
    assert(lease.data[1] == expected[i]);
    assert(dmx_rx_pool_release(&pool, &lease));
  }
  assert(pool.dmx_ready.count == 0 && pool.rdm_ready.count == 0);
  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX) == 0);
  assert(dmx_rx_pool_abort_active(&pool, 0));
  assert(dmx_rx_pool_init(&pool, 3));
  assert(!pool.dmx_only);
  assert(!dmx_rx_capture_ignores_start_code(&pool, 0xcc));
  assert(dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX) == 1);
  assert(dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM) == 0);
  puts("PASS: DMX-only filtering, three-slot FIFO, exact drops, lease safety and reset");
}

int main(void) {
  check_dmx_only();
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 1));
  const size_t sizes[] = {1, 13, 24, 200, 513};
  for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
    check_frame(&pool, sizes[i], 1, 0, DMX_RX_FRAME_KIND_DMX);
    check_frame(&pool, sizes[i], sizes[i], 0, DMX_RX_FRAME_KIND_DMX);
  }
  check_frame(&pool, 26, 1, 0xcc, DMX_RX_FRAME_KIND_RDM);
  check_frame(&pool, 26, 8, 0xcc, DMX_RX_FRAME_KIND_RDM);
  check_frame(&pool, 24, 1, 0xfe, DMX_RX_FRAME_KIND_RDM);
  check_frame(&pool, 17, 1, 0xaa, DMX_RX_FRAME_KIND_RDM);
  puts("PASS: first chunks, variable lengths, direct RDM classification and byte integrity");
  return 0;
}
