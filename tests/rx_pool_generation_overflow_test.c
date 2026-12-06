#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>

#include "dmx/rx_pool.h"

static dmx_rx_frame_metadata_t metadata_for_kind(dmx_rx_frame_kind_t kind) {
  dmx_rx_frame_metadata_t metadata = {
      .size = kind == DMX_RX_FRAME_KIND_RDM ? 26 : 65,
      .start_code = kind == DMX_RX_FRAME_KIND_RDM ? 0xcc : 0x00,
      .error = 0,
      .sequence = 0,
      .dropped_before = 0,
  };
  return metadata;
}

static void exhaust_generation_with_reuse(dmx_rx_pool_t *pool,
                                          dmx_rx_frame_kind_t kind,
                                          uint8_t expected_index) {
  dmx_rx_frame_metadata_t metadata = metadata_for_kind(kind);
  for (uint8_t offset = 0; offset < 3; ++offset) {
    uint64_t generation = UINT64_MAX - 2 + offset;
    uint8_t index = dmx_rx_pool_reserve(pool, kind);
    assert(index == expected_index);
    assert(pool->buffers[index].generation == generation);
    assert(dmx_rx_pool_publish(pool, index, &metadata));

    dmx_rx_lease_t lease;
    assert(dmx_rx_pool_acquire(pool, kind, &lease));
    assert(lease.index == index);
    assert(dmx_rx_pool_release(pool, &lease));
    assert(pool->buffers[index].state == DMX_RX_BUFFER_FREE);
  }
  assert(pool->next_generation == 0);
}

static void assert_all_buffers_free(const dmx_rx_pool_t *pool) {
  for (uint8_t index = 0; index < DMX_RX_POOL_BUFFER_COUNT; ++index) {
    assert(pool->buffers[index].state == DMX_RX_BUFFER_FREE);
  }
}

static void test_rdm_reservation_after_exhaustion_with_free_buffers(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 1));

  exhaust_generation_with_reuse(&pool, DMX_RX_FRAME_KIND_RDM, 0);
  assert_all_buffers_free(&pool);

  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert_all_buffers_free(&pool);
  assert(pool.dropped_total == 1);
  assert(pool.dropped_rdm == 1);
  assert(pool.dropped_dmx == 0);
}

static void test_dmx_reservation_after_exhaustion(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 2));

  exhaust_generation_with_reuse(&pool, DMX_RX_FRAME_KIND_DMX, 1);
  assert_all_buffers_free(&pool);

  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert_all_buffers_free(&pool);
  assert(pool.dropped_total == 1);
  assert(pool.dropped_dmx == 1);
  assert(pool.dropped_rdm == 0);
}

static void test_occupied_buffers_and_reinitialization_after_exhaustion(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 17));

  dmx_rx_frame_metadata_t metadata =
      metadata_for_kind(DMX_RX_FRAME_KIND_RDM);

  uint8_t leased_index =
      dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(leased_index == 0);
  assert(pool.buffers[leased_index].generation == UINT64_MAX - 2);
  assert(dmx_rx_pool_publish(&pool, leased_index, &metadata));
  dmx_rx_lease_t existing_lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &existing_lease));
  dmx_rx_lease_t stale_lease_copy = existing_lease;

  uint8_t ready_index =
      dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(ready_index == 1);
  assert(pool.buffers[ready_index].generation == UINT64_MAX - 1);
  assert(dmx_rx_pool_publish(&pool, ready_index, &metadata));

  uint8_t active_index =
      dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(active_index == 2);
  assert(pool.buffers[active_index].generation == UINT64_MAX);
  assert(pool.next_generation == 0);

  assert(pool.buffers[leased_index].state == DMX_RX_BUFFER_LEASED);
  assert(pool.buffers[ready_index].state == DMX_RX_BUFFER_READY);
  assert(pool.buffers[active_index].state == DMX_RX_BUFFER_ACTIVE);

  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert(pool.buffers[leased_index].state == DMX_RX_BUFFER_LEASED);
  assert(pool.buffers[ready_index].state == DMX_RX_BUFFER_READY);
  assert(pool.buffers[active_index].state == DMX_RX_BUFFER_ACTIVE);
  assert(pool.dropped_total == 1 && pool.dropped_rdm == 1);

  assert(dmx_rx_pool_publish(&pool, active_index, &metadata));
  assert(pool.buffers[active_index].state == DMX_RX_BUFFER_READY);
  assert(dmx_rx_pool_release(&pool, &existing_lease));
  assert(!dmx_rx_pool_release(&pool, &stale_lease_copy));

  dmx_rx_lease_t ready_lease;
  dmx_rx_lease_t published_lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &ready_lease));
  assert(ready_lease.index == ready_index);
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &published_lease));
  assert(published_lease.index == active_index);
  dmx_rx_lease_t stale_ready_copy = ready_lease;
  assert(dmx_rx_pool_release(&pool, &ready_lease));
  assert(dmx_rx_pool_release(&pool, &published_lease));
  assert(!dmx_rx_pool_release(&pool, &stale_ready_copy));

  uint64_t old_incarnation = pool.incarnation;
  assert(dmx_rx_pool_init(&pool, 17));
  assert(pool.incarnation != old_incarnation);
  assert(pool.next_generation == UINT64_MAX - 2);

  uint8_t new_index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(new_index == leased_index);
  assert(pool.buffers[new_index].generation == UINT64_MAX - 2);
  assert(dmx_rx_pool_publish(&pool, new_index, &metadata));
  dmx_rx_lease_t new_lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &new_lease));
  assert(!dmx_rx_pool_release(&pool, &stale_lease_copy));
  assert(pool.buffers[new_index].state == DMX_RX_BUFFER_LEASED);
  assert(dmx_rx_pool_release(&pool, &new_lease));
}

int main(void) {
  test_rdm_reservation_after_exhaustion_with_free_buffers();
  test_dmx_reservation_after_exhaustion();
  test_occupied_buffers_and_reinitialization_after_exhaustion();
  return 0;
}
