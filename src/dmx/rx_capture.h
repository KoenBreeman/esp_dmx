#pragma once

#include <string.h>
#include "dmx/rx_pool.h"

static inline __attribute__((always_inline)) bool dmx_rx_capture_is_rdm(
    uint8_t sc) {
  return sc == 0xccu || sc == 0xfeu || sc == 0xaau;
}

/* Call only with an actual first byte, never stale staging data. */
static inline __attribute__((always_inline)) bool dmx_rx_capture_ignores_start_code(
    const dmx_rx_pool_t *pool, uint8_t sc) {
  return pool->dmx_only && dmx_rx_capture_is_rdm(sc);
}

/* Internal UART RX helper. The caller holds the port spinlock and passes
 * a chunk already read into staging. An offset of zero is the first data
 * of a new frame, not a speculative BREAK or TX_DONE reservation.
 * Once a frame has failed reservation, later chunks must not retry it:
 * the missing prefix cannot be published, and the drop was already counted.
 * Forced inline keeps the same IRAM memcpy/reserve call path as the UART ISR.
 */
static inline __attribute__((always_inline)) uint8_t dmx_rx_capture_chunk_isr(
    dmx_rx_pool_t *pool, uint8_t index, size_t offset,
    const uint8_t *chunk, size_t length) {
  if (length == 0 || offset >= DMX_RX_POOL_BUFFER_SIZE ||
      length > DMX_RX_POOL_BUFFER_SIZE - offset) {
    return index;
  }
  if (index == DMX_RX_POOL_INVALID_INDEX && offset == 0) {
    /* Keep classification aligned with dmx_start_code_is_rdm(). */
    const uint8_t sc = chunk[0];
    const dmx_rx_frame_kind_t kind =
        dmx_rx_capture_is_rdm(sc)
            ? DMX_RX_FRAME_KIND_RDM : DMX_RX_FRAME_KIND_DMX;
    index = dmx_rx_pool_reserve_isr(pool, kind);
  }
  if (index != DMX_RX_POOL_INVALID_INDEX) {
    memcpy(pool->buffers[index].data + offset, chunk, length);
  }
  return index;
}
