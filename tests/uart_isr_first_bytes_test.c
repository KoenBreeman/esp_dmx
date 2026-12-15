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

int main(void) {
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
