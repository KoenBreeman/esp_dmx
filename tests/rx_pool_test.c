#ifdef NDEBUG
#undef NDEBUG
#endif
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

static uint64_t reserved_sequence(dmx_rx_pool_t *pool, uint8_t index) {
  return pool->buffers[index].metadata.sequence;
}

static dmx_rx_frame_metadata_t metadata_for_kind(dmx_rx_frame_kind_t kind) {
  return kind == DMX_RX_FRAME_KIND_RDM ? metadata(26, 0xcc)
                                      : metadata(65, 0x00);
}

static dmx_rx_lease_t set_buffer_state(dmx_rx_pool_t *pool, uint8_t index,
                                       dmx_rx_frame_kind_t kind,
                                       dmx_rx_buffer_state_t state) {
  dmx_rx_lease_t lease = {0};
  if (state == DMX_RX_BUFFER_ACTIVE) return lease;

  dmx_rx_frame_metadata_t info = metadata_for_kind(kind);
  assert(dmx_rx_pool_publish(pool, index, &info));
  if (state == DMX_RX_BUFFER_LEASED) {
    assert(dmx_rx_pool_acquire(pool, kind, &lease));
    assert(lease.index == index);
  } else {
    assert(state == DMX_RX_BUFFER_READY);
  }
  return lease;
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
  assert(dmx_rx_pool_abort_active(&pool, 2));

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
  uint64_t sequences[2];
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

static void test_ring_wraparound_fifo(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 22));
  dmx_rx_frame_metadata_t info = metadata_for_kind(DMX_RX_FRAME_KIND_RDM);

  for (size_t i = 0; i < DMX_RX_POOL_BUFFER_COUNT; ++i) {
    uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
    assert(index == i);
    assert(dmx_rx_pool_publish(&pool, index, &info));
  }

  dmx_rx_lease_t first;
  dmx_rx_lease_t second;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &first));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &second));
  assert(first.metadata.sequence == 1);
  assert(second.metadata.sequence == 2);
  assert(dmx_rx_pool_release(&pool, &first));
  assert(dmx_rx_pool_release(&pool, &second));

  for (uint8_t expected_index = 0; expected_index < 2; ++expected_index) {
    uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
    assert(index == expected_index);
    assert(dmx_rx_pool_publish(&pool, index, &info));
  }

  const uint64_t expected_sequences[] = {3, 4, 5};
  const uint8_t expected_indices[] = {2, 0, 1};
  dmx_rx_lease_t lease;
  for (size_t i = 0; i < 3; ++i) {
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
    assert(lease.metadata.sequence == expected_sequences[i]);
    assert(lease.index == expected_indices[i]);
    assert(dmx_rx_pool_release(&pool, &lease));
  }
  assert(!dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
}

static void test_rdm_ring_fifo_and_kind_isolation(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 3));

  uint8_t indices[3];
  uint64_t sequences[3];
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
  assert(dmx_rx_pool_lease_is_valid(&pool, &stale_copy));

  assert(dmx_rx_pool_release(&pool, &lease));
  assert(!dmx_rx_pool_release(&pool, &lease));
  assert(!dmx_rx_pool_lease_is_valid(&pool, &stale_copy));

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

static void test_same_epoch_reinitialization_and_zero_epoch(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 0));
  assert(pool.epoch == 0);

  uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  dmx_rx_frame_metadata_t info = metadata_for_kind(DMX_RX_FRAME_KIND_RDM);
  assert(dmx_rx_pool_publish(&pool, index, &info));

  dmx_rx_lease_t old_lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &old_lease));
  dmx_rx_lease_t stale_copy = old_lease;
  uint64_t old_incarnation = old_lease.incarnation;

  assert(dmx_rx_pool_init(&pool, 0));
  assert(pool.incarnation != old_incarnation);
  index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(dmx_rx_pool_publish(&pool, index, &info));

  dmx_rx_lease_t new_lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &new_lease));
  assert(!dmx_rx_pool_release(&pool, &stale_copy));
  assert(pool.buffers[index].state == DMX_RX_BUFFER_LEASED);
  assert(dmx_rx_pool_release(&pool, &new_lease));

  assert(dmx_rx_pool_init(&pool, 7));
  index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(dmx_rx_pool_publish(&pool, index, &info));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &old_lease));
  stale_copy = old_lease;

  assert(dmx_rx_pool_init(&pool, 7));
  index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(dmx_rx_pool_publish(&pool, index, &info));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &new_lease));
  assert(!dmx_rx_pool_release(&pool, &stale_copy));
  assert(pool.buffers[index].state == DMX_RX_BUFFER_LEASED);
  assert(dmx_rx_pool_release(&pool, &new_lease));
}

static void test_incarnation_uniqueness_across_pools(void) {
  dmx_rx_pool_t first;
  dmx_rx_pool_t second;
  dmx_rx_pool_t third;
  assert(dmx_rx_pool_init(&first, 0));
  assert(dmx_rx_pool_init(&second, 0));
  assert(dmx_rx_pool_init(&third, 7));

  assert(first.incarnation != second.incarnation);
  assert(first.incarnation != third.incarnation);
  assert(second.incarnation != third.incarnation);

  uint64_t first_incarnation = first.incarnation;
  assert(dmx_rx_pool_init(&first, 0));
  assert(first.incarnation != first_incarnation);
  assert(first.incarnation != second.incarnation);
  assert(first.incarnation != third.incarnation);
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
  assert(!lease.valid);
  lease.valid = true;
  lease.owner = &pool;
  assert(!dmx_rx_pool_acquire(&pool, (dmx_rx_frame_kind_t)99, &lease));
  assert(!lease.valid && lease.owner == NULL);
  lease.valid = true;
  lease.owner = &pool;
  assert(!dmx_rx_pool_acquire(NULL, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(!lease.valid && lease.owner == NULL);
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

  dmx_rx_frame_metadata_t invalid_metadata[] = {
      metadata(0, 0x00),
      metadata(DMX_RX_POOL_BUFFER_SIZE + 1u, 0x00),
  };
  for (size_t i = 0; i < 3; ++i) {
    uint8_t dmx = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
    bool published = i == 0
                         ? dmx_rx_pool_publish(&pool, dmx, NULL)
                         : dmx_rx_pool_publish(
                               &pool, dmx, &invalid_metadata[i - 1]);
    assert(!published);
    assert(pool.buffers[dmx].state == DMX_RX_BUFFER_FREE);
    assert(pool.dropped_dmx == i + 1u);
    assert(pool.dropped_total == i + 1u);

    uint8_t recovered = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
    assert(recovered == dmx);
    dmx_rx_frame_metadata_t valid = metadata_for_kind(DMX_RX_FRAME_KIND_DMX);
    assert(dmx_rx_pool_publish(&pool, recovered, &valid));
    dmx_rx_lease_t lease;
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
    assert(dmx_rx_pool_release(&pool, &lease));
  }

  uint8_t dmx = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(dmx_rx_pool_abort_active(&pool, dmx));
  assert(pool.dropped_dmx == 4);
  assert(pool.dropped_total == 4);
  assert(!dmx_rx_pool_abort_active(&pool, dmx));
}

static void test_maximum_frame_size(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 33));
  uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  dmx_rx_frame_metadata_t info =
      metadata(DMX_RX_POOL_BUFFER_SIZE, 0x00);

  assert(dmx_rx_pool_publish(&pool, index, &info));
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.metadata.size == DMX_RX_POOL_BUFFER_SIZE);
  assert(dmx_rx_pool_release(&pool, &lease));
}

static void test_dropped_before_metadata_is_preserved(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 34));

  const uint32_t dropped_before_values[] = {0, 7};
  for (size_t i = 0; i < sizeof(dropped_before_values) /
                              sizeof(dropped_before_values[0]);
       ++i) {
    uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
    dmx_rx_frame_metadata_t info = metadata_for_kind(DMX_RX_FRAME_KIND_DMX);
    info.dropped_before = dropped_before_values[i];
    assert(dmx_rx_pool_publish(&pool, index, &info));

    dmx_rx_lease_t lease;
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
    assert(lease.metadata.dropped_before == dropped_before_values[i]);
    assert(dmx_rx_pool_release(&pool, &lease));
  }
}

static void test_frame_kind_start_code_consistency(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 32));

  const uint8_t rdm_start_codes[] = {0xcc, 0xfe, 0xaa};
  for (size_t i = 0; i < sizeof(rdm_start_codes); ++i) {
    uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
    dmx_rx_frame_metadata_t info = metadata(1, rdm_start_codes[i]);
    assert(dmx_rx_pool_publish(&pool, index, &info));
    dmx_rx_lease_t lease;
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
    assert(lease.metadata.start_code == rdm_start_codes[i]);
    assert(dmx_rx_pool_release(&pool, &lease));
  }

  uint8_t dmx = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  dmx_rx_frame_metadata_t alternate_dmx = metadata(1, 0x17);
  assert(dmx_rx_pool_publish(&pool, dmx, &alternate_dmx));
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(dmx_rx_pool_release(&pool, &lease));

  dmx = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  dmx_rx_frame_metadata_t rdm_as_dmx = metadata(1, 0xcc);
  assert(!dmx_rx_pool_publish(&pool, dmx, &rdm_as_dmx));
  assert(pool.buffers[dmx].state == DMX_RX_BUFFER_FREE);
  assert(pool.dropped_dmx == 1 && pool.dropped_total == 1);

  uint8_t rdm = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  dmx_rx_frame_metadata_t dmx_as_rdm = metadata(1, 0x00);
  assert(!dmx_rx_pool_publish(&pool, rdm, &dmx_as_rdm));
  assert(pool.buffers[rdm].state == DMX_RX_BUFFER_FREE);
  assert(pool.dropped_rdm == 1 && pool.dropped_total == 2);
}

static void test_rdm_fallback_for_buffer_states(void) {
  const dmx_rx_buffer_state_t states[] = {
      DMX_RX_BUFFER_ACTIVE,
      DMX_RX_BUFFER_READY,
      DMX_RX_BUFFER_LEASED,
  };

  for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
    dmx_rx_pool_t pool;
    assert(dmx_rx_pool_init(&pool, 50 + i));
    uint8_t reserved = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
    dmx_rx_lease_t held =
        set_buffer_state(&pool, reserved, DMX_RX_FRAME_KIND_RDM, states[i]);
    assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) == 1);
    if (held.valid) assert(dmx_rx_pool_release(&pool, &held));
  }

  for (size_t state0 = 0; state0 < 3; ++state0) {
    for (size_t state1 = 0; state1 < 3; ++state1) {
      dmx_rx_pool_t pool;
      assert(dmx_rx_pool_init(&pool, 60 + state0 * 3 + state1));
      uint8_t reserved = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
      uint8_t general = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
      assert(reserved == 0 && general == 1);

      dmx_rx_lease_t held0 =
          set_buffer_state(&pool, reserved, DMX_RX_FRAME_KIND_RDM,
                           states[state0]);
      dmx_rx_lease_t held1 =
          set_buffer_state(&pool, general, DMX_RX_FRAME_KIND_DMX,
                           states[state1]);
      assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) == 2);
      assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) ==
             DMX_RX_POOL_INVALID_INDEX);
      assert(pool.dropped_rdm == 1 && pool.dropped_total == 1);

      if (held0.valid) assert(dmx_rx_pool_release(&pool, &held0));
      if (held1.valid) assert(dmx_rx_pool_release(&pool, &held1));
    }
  }
}

static void test_invalid_state_transitions_and_repeated_operations(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 70));
  uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  dmx_rx_frame_metadata_t info = metadata_for_kind(DMX_RX_FRAME_KIND_DMX);

  assert(!dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX,
                              &(dmx_rx_lease_t){0}));
  assert(!dmx_rx_pool_abort_active(&pool, DMX_RX_POOL_BUFFER_COUNT));
  assert(dmx_rx_pool_publish(&pool, index, &info));
  assert(!dmx_rx_pool_publish(&pool, index, &info));
  assert(!dmx_rx_pool_abort_active(&pool, index));

  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  dmx_rx_lease_t held_lease = lease;
  assert(!dmx_rx_pool_acquire(&pool, (dmx_rx_frame_kind_t)99, &lease));
  assert(!lease.valid);
  assert(!dmx_rx_pool_publish(&pool, index, &info));
  assert(!dmx_rx_pool_abort_active(&pool, index));
  assert(dmx_rx_pool_release(&pool, &held_lease));

  index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(index == 1);
  assert(dmx_rx_pool_abort_active(&pool, index));
  assert(!dmx_rx_pool_abort_active(&pool, index));
  assert(pool.dropped_dmx == 1 && pool.dropped_total == 1);
}

static void test_active_and_ready_exhaustion_recovery(void) {
  for (size_t ready = 0; ready < 2; ++ready) {
    dmx_rx_pool_t pool;
    assert(dmx_rx_pool_init(&pool, 80 + ready));
    uint8_t indices[DMX_RX_POOL_BUFFER_COUNT];
    dmx_rx_frame_metadata_t info = metadata_for_kind(DMX_RX_FRAME_KIND_RDM);

    for (size_t i = 0; i < DMX_RX_POOL_BUFFER_COUNT; ++i) {
      indices[i] = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
      assert(indices[i] == i);
      if (ready != 0) {
        assert(dmx_rx_pool_publish(&pool, indices[i], &info));
      }
    }

    assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) ==
           DMX_RX_POOL_INVALID_INDEX);
    assert(pool.dropped_rdm == 1 && pool.dropped_total == 1);

    if (ready == 0) {
      for (size_t i = 0; i < DMX_RX_POOL_BUFFER_COUNT; ++i) {
        assert(dmx_rx_pool_abort_active(&pool, indices[i]));
      }
      assert(pool.dropped_rdm == 4 && pool.dropped_total == 4);
    } else {
      dmx_rx_lease_t lease;
      for (size_t i = 0; i < DMX_RX_POOL_BUFFER_COUNT; ++i) {
        assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
        assert(lease.index == indices[i]);
        assert(dmx_rx_pool_release(&pool, &lease));
      }
      assert(pool.dropped_rdm == 1 && pool.dropped_total == 1);
    }

    assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) == 0);
  }
}

static void test_all_buffers_unavailable_drops_rdm(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 41));

  uint8_t reserved = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM);
  uint8_t general_a = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  uint8_t general_b = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);

  assert(reserved == 0 && general_a == 1 && general_b == 2);

  dmx_rx_frame_metadata_t rdm_info = metadata_for_kind(DMX_RX_FRAME_KIND_RDM);
  dmx_rx_frame_metadata_t dmx_info = metadata_for_kind(DMX_RX_FRAME_KIND_DMX);
  assert(dmx_rx_pool_publish(&pool, reserved, &rdm_info));
  assert(dmx_rx_pool_publish(&pool, general_a, &dmx_info));
  assert(dmx_rx_pool_publish(&pool, general_b, &dmx_info));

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
  assert(dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_RDM) == 0);
}

static void test_isr_invalid_inputs(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 95));

  dmx_rx_frame_metadata_t info = metadata_for_kind(DMX_RX_FRAME_KIND_DMX);
  uint32_t drops_before = pool.dropped_total;

  assert(dmx_rx_pool_reserve_isr(NULL, DMX_RX_FRAME_KIND_DMX) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_NONE) ==
         DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_reserve_isr(&pool, (dmx_rx_frame_kind_t)99) ==
         DMX_RX_POOL_INVALID_INDEX);

  assert(!dmx_rx_pool_publish_isr(NULL, 1, &info));
  assert(!dmx_rx_pool_publish_isr(&pool, DMX_RX_POOL_INVALID_INDEX, &info));
  assert(!dmx_rx_pool_publish_isr(&pool, DMX_RX_POOL_BUFFER_COUNT, &info));

  assert(!dmx_rx_pool_abort_active_isr(NULL, 1));
  assert(!dmx_rx_pool_abort_active_isr(&pool, DMX_RX_POOL_INVALID_INDEX));
  assert(!dmx_rx_pool_abort_active_isr(&pool, DMX_RX_POOL_BUFFER_COUNT));

  /* Publishing or aborting a non-active buffer must fail. */
  assert(!dmx_rx_pool_publish_isr(&pool, 1, &info));
  assert(!dmx_rx_pool_abort_active_isr(&pool, 1));

  assert(pool.dropped_total == drops_before);
  assert(pool.dropped_dmx == 0);
  assert(pool.dropped_rdm == 0);
}

static void test_isr_reserve_publish_and_acquire(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 90));

  uint8_t index =
      dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);

  assert(index == 1);
  assert(pool.buffers[index].state == DMX_RX_BUFFER_ACTIVE);

  uint32_t reserved = reserved_sequence(&pool, index);

  /* The pool must preserve its reserved sequence number. */
  dmx_rx_frame_metadata_t info = metadata(65, 0x00);
  info.sequence = 999;
  info.error = 17;
  info.dropped_before = 4;

  assert(dmx_rx_pool_publish_isr(&pool, index, &info));
  assert(pool.buffers[index].state == DMX_RX_BUFFER_READY);

  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));

  assert(lease.index == index);
  assert(lease.metadata.sequence == reserved);
  assert(lease.metadata.sequence != 999);
  assert(lease.metadata.size == 65);
  assert(lease.metadata.start_code == 0x00);
  assert(lease.metadata.error == 17);
  assert(lease.metadata.dropped_before == 4);

  assert(dmx_rx_pool_release(&pool, &lease));
}

static void test_isr_rdm_reservation_and_fallback(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 91));

  uint8_t rdm_reserved =
      dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM);
  uint8_t dmx_reserved =
      dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  uint8_t rdm_fallback =
      dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM);

  assert(rdm_reserved == 0);
  assert(dmx_reserved == 1);
  assert(rdm_fallback == 2);

  dmx_rx_frame_metadata_t rdm_info = metadata(26, 0xcc);

  assert(dmx_rx_pool_publish_isr(&pool, rdm_reserved, &rdm_info));
  assert(dmx_rx_pool_publish_isr(&pool, rdm_fallback, &rdm_info));

  dmx_rx_lease_t first;
  dmx_rx_lease_t second;

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &first));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &second));

  assert(first.index == 0);
  assert(second.index == 2);

  assert(dmx_rx_pool_release(&pool, &first));
  assert(dmx_rx_pool_release(&pool, &second));
}

static void test_isr_abort_and_invalid_publish(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 92));

  uint8_t index =
      dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);

  assert(index == 1);

  /* Invalid start code for a DMX frame must be rejected. */
  dmx_rx_frame_metadata_t invalid = metadata(65, 0xcc);

  assert(!dmx_rx_pool_publish_isr(&pool, index, &invalid));
  assert(pool.buffers[index].state == DMX_RX_BUFFER_FREE);
  assert(pool.dropped_dmx == 1);
  assert(pool.dropped_total == 1);

  /* The buffer must be reusable after the failed publication. */
  index = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(index == 1);

  assert(dmx_rx_pool_abort_active_isr(&pool, index));
  assert(pool.buffers[index].state == DMX_RX_BUFFER_FREE);
  assert(pool.dropped_dmx == 2);
  assert(pool.dropped_total == 2);

  assert(!dmx_rx_pool_abort_active_isr(&pool, index));

  /* Invalid metadata must free the active ISR buffer and count a drop. */
  dmx_rx_frame_metadata_t zero_size = metadata(0, 0x00);
  dmx_rx_frame_metadata_t oversized =
      metadata(DMX_RX_POOL_BUFFER_SIZE + 1u, 0x00);

  const dmx_rx_frame_metadata_t *invalid_metadata[] = {
      NULL,
      &zero_size,
      &oversized,
  };

  for (size_t i = 0;
       i < sizeof(invalid_metadata) / sizeof(invalid_metadata[0]); ++i) {
    index = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
    assert(index == 1);
    assert(!dmx_rx_pool_publish_isr(&pool, index, invalid_metadata[i]));
    assert(pool.buffers[index].state == DMX_RX_BUFFER_FREE);
  }

  assert(pool.dropped_dmx == 5);
  assert(pool.dropped_total == 5);
}

static void test_refinement_abort_does_not_count_drop(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 93));

  uint32_t drops_before = pool.dropped_total;

  uint8_t index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(index != DMX_RX_POOL_INVALID_INDEX);

  assert(dmx_rx_pool_abort_active_refinement(&pool, index));

  assert(pool.buffers[index].state == DMX_RX_BUFFER_FREE);
  assert(pool.dropped_total == drops_before);
  assert(pool.dropped_dmx == 0);

  /* A second abort of the same buffer must fail. */
  assert(!dmx_rx_pool_abort_active_refinement(&pool, index));
  assert(pool.dropped_total == drops_before);
}

static void test_isr_refinement_abort_does_not_count_drop(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 94));

  uint32_t drops_before = pool.dropped_total;

  uint8_t index =
      dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(index != DMX_RX_POOL_INVALID_INDEX);

  assert(dmx_rx_pool_abort_active_refinement_isr(&pool, index));

  assert(pool.buffers[index].state == DMX_RX_BUFFER_FREE);
  assert(pool.dropped_total == drops_before);
  assert(pool.dropped_dmx == 0);

  /* A second abort of the same buffer must fail. */
  assert(!dmx_rx_pool_abort_active_refinement_isr(&pool, index));
  assert(pool.dropped_total == drops_before);
}

static void test_sequence_counter_exhaustion(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 100));

  dmx_rx_frame_metadata_t info = metadata_for_kind(DMX_RX_FRAME_KIND_DMX);

  /* Step 1: Reserve and publish one DMX frame with normal low sequence */
  uint8_t first_index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(first_index != DMX_RX_POOL_INVALID_INDEX);
  uint64_t first_sequence = pool.buffers[first_index].metadata.sequence;
  assert(first_sequence == 1);  /* First sequence after pool init */
  assert(pool.dropped_dmx == 0);
  assert(pool.dropped_total == 0);

  assert(dmx_rx_pool_publish(&pool, first_index, &info));
  assert(pool.buffers[first_index].metadata.sequence == first_sequence);

  /* Step 2: Set next_sequence to UINT64_MAX - 1
   * This simulates reaching near exhaustion during system lifetime.
   * In production, this would result from many prior frames. */
  pool.next_sequence = UINT64_MAX - 1;

  /* Step 3: Reserve and publish second DMX frame; should get sequence UINT64_MAX - 1 */
  uint8_t second_index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(second_index != DMX_RX_POOL_INVALID_INDEX);
  assert(pool.buffers[second_index].metadata.sequence == UINT64_MAX - 1);
  assert(pool.dropped_dmx == 0);
  assert(pool.dropped_total == 0);

  assert(dmx_rx_pool_publish(&pool, second_index, &info));
  uint64_t second_sequence = pool.buffers[second_index].metadata.sequence;
  assert(second_sequence == UINT64_MAX - 1);

  /* Step 4: Try to reserve when next_sequence is now UINT64_MAX
   * This reserve should fail due to exhaustion check */
  uint8_t failed_index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(failed_index == DMX_RX_POOL_INVALID_INDEX);
  assert(pool.dropped_dmx == 1);
  assert(pool.dropped_total == 1);

  /* Step 5: Acquire both READY frames and verify their sequences are preserved */
  dmx_rx_lease_t lease;

  /* Acquire first frame (oldest) */
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.index == first_index);
  assert(lease.metadata.sequence == first_sequence);
  assert(dmx_rx_pool_release(&pool, &lease));

  /* Acquire second frame (newest, before exhaustion) */
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.index == second_index);
  assert(lease.metadata.sequence == second_sequence);
  assert(dmx_rx_pool_release(&pool, &lease));

  /* Step 6: Verify further reserves continue to fail */
  uint8_t final_index = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(final_index == DMX_RX_POOL_INVALID_INDEX);
  assert(pool.dropped_dmx == 2);
  assert(pool.dropped_total == 2);

  /* Step 7: Verify no more frames are available to acquire */
  assert(!dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
}

static void test_response_metadata_and_reserved_capacity(void) {
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 101));
  dmx_rx_frame_metadata_t dm = metadata_for_kind(DMX_RX_FRAME_KIND_DMX);
  dmx_rx_frame_metadata_t rd = metadata_for_kind(DMX_RX_FRAME_KIND_RDM);
  uint8_t first = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  uint8_t second = dmx_rx_pool_reserve(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(first == 1 && second == 2);
  assert(dmx_rx_pool_publish(&pool, first, &dm));
  assert(dmx_rx_pool_publish(&pool, second, &dm));
  const uint64_t boundary = pool.next_sequence;
  uint8_t response = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(response == 0);
  rd.start_observed_us = 1200;
  rd.completion_observed_us = 2500;
  assert(dmx_rx_pool_publish_isr(&pool, response, &rd));
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
  assert(lease.metadata.sequence == boundary);
  assert(lease.metadata.start_observed_us == 1200);
  assert(lease.metadata.completion_observed_us == 2500);
  assert(dmx_rx_pool_release(&pool, &lease));
  assert(!dmx_rx_pool_release(&pool, &lease));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.index == first && lease.metadata.sequence < boundary);
  assert(dmx_rx_pool_release(&pool, &lease));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.index == second && lease.metadata.sequence < boundary);
  assert(dmx_rx_pool_release(&pool, &lease));
  assert(pool.dropped_total == 0);
}

int main(void) {
  test_response_metadata_and_reserved_capacity();
  test_reserved_policy_and_rdm_fallback();
  test_dmx_ring_fifo_and_independent_leases();
  test_ring_wraparound_fifo();
  test_rdm_ring_fifo_and_kind_isolation();
  test_generation_double_release_and_stale_handle();
  test_owner_epoch_and_reinitialization();
  test_same_epoch_reinitialization_and_zero_epoch();
  test_incarnation_uniqueness_across_pools();
  test_invalid_kinds_and_indices();
  test_invalid_metadata_abort_and_drop_counts();
  test_maximum_frame_size();
  test_dropped_before_metadata_is_preserved();
  test_frame_kind_start_code_consistency();
  test_rdm_fallback_for_buffer_states();
  test_invalid_state_transitions_and_repeated_operations();
  test_active_and_ready_exhaustion_recovery();
  test_all_buffers_unavailable_drops_rdm();

  test_refinement_abort_does_not_count_drop();
  test_isr_refinement_abort_does_not_count_drop();

  test_sequence_counter_exhaustion();

  test_isr_invalid_inputs();
  test_isr_reserve_publish_and_acquire();
  test_isr_rdm_reservation_and_fallback();
  test_isr_abort_and_invalid_publish();

  puts("RX pool tests passed");
  return 0;
}
