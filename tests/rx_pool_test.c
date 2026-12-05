
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dmx/rx_pool.h"

static dmx_rx_frame_metadata_t metadata(size_t size, uint8_t start_code) {
  dmx_rx_frame_metadata_t result = {
      .size = size,
      .start_code = start_code,
      .error = 0,
      .sequence = 0,
      .dropped_before = 0,
  };
  return result;
}

static uint32_t reserved_sequence(dmx_rx_pool_t *pool, uint8_t index) {
  return pool->buffers[index].metadata.sequence;
}

static void test_reserved_policy_and_rdm_fallback(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 1));

  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX) == 1);
  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX) == 2);
  assert(pool.buffers[0].state == DMX_RX_BUFFER_FREE);

  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert(pool.dropped_dmx == 1);

  assert(dmx_rx_pool_abort_active(&pool, 1));

  uint8_t reserved = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(reserved == 0);

  uint8_t general_dmx = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(general_dmx == 1);

  uint8_t fallback_rdm = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(fallback_rdm == 2);
}

static void test_dmx_ring_fifo_and_independent_leases(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 2));

  uint8_t indices[2];
  uint32_t sequences[2];
  dmx_rx_frame_metadata_t info = metadata(65, 0x00);

  for (size_t i = 0; i < 2; ++i) {
    indices[i] = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
    assert(indices[i] == i + 1u);
    sequences[i] = reserved_sequence(&pool, indices[i]);
    assert(dmx_rx_pool_publish(&pool, indices[i], &info));
  }

  dmx_rx_lease_t first_lease;
  dmx_rx_lease_t second_lease;

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &first_lease));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &second_lease));

  assert(first_lease.index == indices[0]);
  assert(second_lease.index == indices[1]);
  assert(first_lease.metadata.sequence == sequences[0]);
  assert(second_lease.metadata.sequence == sequences[1]);

  assert(dmx_rx_pool_release(&pool, &first_lease));
  assert(dmx_rx_pool_release(&pool, &second_lease));
  assert(!dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &first_lease));
}

static void test_rdm_ring_fifo_and_kind_isolation(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 3));

  uint8_t indices[3];
  uint32_t sequences[3];
  dmx_rx_frame_metadata_t info = metadata(26, 0xcc);

  for (size_t i = 0; i < 3; ++i) {
    indices[i] = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
    assert(indices[i] == i);
    sequences[i] = reserved_sequence(&pool, indices[i]);
    assert(dmx_rx_pool_publish(&pool, indices[i], &info));
  }

  dmx_rx_lease_t leases[3];

  for (size_t i = 0; i < 3; ++i) {
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &leases[i]));
    assert(leases[i].index == indices[i]);
    assert(leases[i].metadata.sequence == sequences[i]);
  }

  dmx_rx_lease_t no_dmx;
  assert(!dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &no_dmx));

  for (size_t i = 0; i < 3; ++i) {
    assert(dmx_rx_pool_release(&pool, &leases[i]));
  }
}

static void test_generation_double_release_and_stale_handle(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 4));

  uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  dmx_rx_frame_metadata_t info = metadata(65, 0x00);

  assert(dmx_rx_pool_publish(&pool, index, &info));

  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));

  dmx_rx_lease_t stale_copy = lease;
  uint64_t old_generation = lease.generation;

  assert(dmx_rx_pool_release(&pool, &lease));
  assert(!dmx_rx_pool_release(&pool, &lease));

  index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(index == 1);
  assert(dmx_rx_pool_publish(&pool, index, &info));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));

  assert(lease.generation != old_generation);
  assert(!dmx_rx_pool_release(&pool, &stale_copy));
  assert(pool.buffers[index].state == DMX_RX_BUFFER_LEASED);

  assert(dmx_rx_pool_release(&pool, &lease));
}

static void test_owner_epoch_and_reinitialization(void) {
  dmx_rx_pool_t first;
  dmx_rx_pool_t second;

  assert(!dmx_rx_pool_init(&first, 0));
  assert(dmx_rx_pool_init(&first, 11));
  assert(dmx_rx_pool_init(&second, 12));

  uint8_t index = dmx_rx_pool_reserve(&first, DMX_RX_FRAME_KIND_RDM);
  dmx_rx_frame_metadata_t info = metadata(24, 0xcc);

  assert(dmx_rx_pool_publish(&first, index, &info));

  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&first, DMX_RX_FRAME_KIND_RDM, &lease));
  assert(!dmx_rx_pool_release(&second, &lease));

  dmx_rx_lease_t stale_epoch = lease;

  assert(dmx_rx_pool_init(&first, 13));
  assert(!dmx_rx_pool_release(&first, &stale_epoch));
}

static void test_invalid_kinds_and_indices(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 21));

  dmx_rx_frame_metadata_t info = metadata(1, 0);
  dmx_rx_lease_t lease = {0};

  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_NONE) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_reserve(&pool, (dmx_rx_frame_kind_t)99) ==
         DMX_RX_POOL_INVALID_INDEX);

  assert(!dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_NONE, &lease));
  assert(!dmx_rx_pool_acquire(&pool, (dmx_rx_frame_kind_t)99, &lease));

  assert(!dmx_rx_pool_publish(&pool, DMX_RX_POOL_INVALID_INDEX, &info));
  assert(!dmx_rx_pool_publish(&pool, DMX_RX_POOL_BUFFER_COUNT, &info));

  assert(!dmx_rx_pool_abort_active(&pool, DMX_RX_POOL_INVALID_INDEX));
  assert(!dmx_rx_pool_abort_active(&pool, DMX_RX_POOL_BUFFER_COUNT));

  assert(!dmx_rx_pool_release(&pool, NULL));

  lease.valid = true;
  lease.owner = &pool;
  lease.epoch = pool.epoch;
  lease.kind = DMX_RX_FRAME_KIND_DMX;
  lease.index = DMX_RX_POOL_INVALID_INDEX;

  assert(!dmx_rx_pool_release(&pool, &lease));

  lease.index = DMX_RX_POOL_BUFFER_COUNT;
  assert(!dmx_rx_pool_release(&pool, &lease));
}

static void test_invalid_metadata_abort_and_drop_counts(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 31));

  uint8_t rdm = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);

  dmx_rx_frame_metadata_t too_large =
      metadata(DMX_RX_POOL_BUFFER_SIZE + 1u, 0xcc);

  assert(!dmx_rx_pool_publish(&pool, rdm, &too_large));
  assert(pool.buffers[rdm].state == DMX_RX_BUFFER_FREE);
  assert(pool.dropped_rdm == 1);
  assert(pool.dropped_total == 1);

  uint8_t dmx = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);

  assert(dmx_rx_pool_abort_active(&pool, dmx));
  assert(pool.dropped_dmx == 1);
  assert(pool.dropped_total == 2);
  assert(!dmx_rx_pool_abort_active(&pool, dmx));
}

static void test_all_buffers_unavailable_drops_rdm(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 41));

  dmx_rx_frame_metadata_t info = metadata(1, 0);

  uint8_t reserved = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  uint8_t general_a = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  uint8_t general_b = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);

  assert(reserved == 0 && general_a == 1 && general_b == 2);

  assert(dmx_rx_pool_publish(&pool, reserved, &info));
  assert(dmx_rx_pool_publish(&pool, general_a, &info));
  assert(dmx_rx_pool_publish(&pool, general_b, &info));

  dmx_rx_lease_t leases[3];

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &leases[0]));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &leases[1]));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &leases[2]));

  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) ==
         DMX_RX_POOL_INVALID_INDEX);

  assert(pool.dropped_rdm == 1);
  assert(pool.dropped_dmx == 0);
  assert(pool.dropped_total == 1);

  for (size_t i = 0; i < 3; ++i) {
    assert(dmx_rx_pool_release(&pool, &leases[i]));
  }
}

int main(void) {
  test_reserved_policy_and_rdm_fallback();
  test_dmx_ring_fifo_and_independent_leases();
  test_rdm_ring_fifo_and_kind_isolation();
  test_generation_double_release_and_stale_handle();
  test_owner_epoch_and_reinitialization();
  test_invalid_kinds_and_indices();
  test_invalid_metadata_abort_and_drop_counts();
  test_all_buffers_unavailable_drops_rdm();

  puts("RX pool tests passed");
  return 0;
}
