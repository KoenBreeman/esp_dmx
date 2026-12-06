#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>

#include "dmx/rx_pool.h"

static dmx_rx_frame_metadata_t rdm_metadata(void) {
  dmx_rx_frame_metadata_t metadata = {
      .size = 26,
      .start_code = 0xcc,
      .error = 0,
      .sequence = 0,
      .dropped_before = 0,
  };
  return metadata;
}

int main(void) {
  dmx_rx_pool_t before_exhaustion;
  dmx_rx_pool_t last_token;
  assert(dmx_rx_pool_init(&before_exhaustion, 1));
  assert(before_exhaustion.incarnation == UINT64_MAX - 1);
  assert(dmx_rx_pool_init(&last_token, 2));
  assert(last_token.incarnation == UINT64_MAX);

  uint8_t index =
      dmx_rx_pool_reserve(&before_exhaustion, DMX_RX_FRAME_KIND_RDM);
  dmx_rx_frame_metadata_t metadata = rdm_metadata();
  assert(dmx_rx_pool_publish(&before_exhaustion, index, &metadata));
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&before_exhaustion, DMX_RX_FRAME_KIND_RDM,
                             &lease));
  dmx_rx_lease_t stale_lease = lease;

  assert(!dmx_rx_pool_init(&before_exhaustion, 3));
  assert(before_exhaustion.incarnation == 0);
  assert(!dmx_rx_pool_release(&before_exhaustion, &stale_lease));
  assert(dmx_rx_pool_reserve(&before_exhaustion, DMX_RX_FRAME_KIND_RDM) ==
         DMX_RX_POOL_INVALID_INDEX);

  dmx_rx_pool_t after_exhaustion;
  assert(!dmx_rx_pool_init(&after_exhaustion, 4));
  assert(after_exhaustion.incarnation == 0);
  assert(dmx_rx_pool_reserve(&after_exhaustion, DMX_RX_FRAME_KIND_DMX) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert(!dmx_rx_pool_publish(&after_exhaustion, 0, &metadata));
  assert(!dmx_rx_pool_abort_active(&after_exhaustion, 0));
  assert(!dmx_rx_pool_acquire(&after_exhaustion, DMX_RX_FRAME_KIND_DMX,
                              &lease));
  assert(!lease.valid);
  assert(!dmx_rx_pool_release(&after_exhaustion, &lease));

  return 0;
}
