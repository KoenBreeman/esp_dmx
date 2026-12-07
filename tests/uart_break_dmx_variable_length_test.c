#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "dmx/rx_pool.h"

/* Host-only test: Simulates UART ISR behavior for variable-length DMX frames
 * with BREAK-driven completion, without requiring actual hardware.
 */

/* RDM start code value */
#define RDM_SC 0xcc
#define DMX_OK 0

static dmx_rx_frame_metadata_t dmx_metadata(size_t size) {
  dmx_rx_frame_metadata_t result = {
      .size = size,
      .start_code = 0x00,  // DMX null start code
      .error = DMX_OK,
      .sequence = 0,
      .dropped_before = 0,
  };
  return result;
}

static dmx_rx_frame_metadata_t rdm_metadata(size_t size) {
  dmx_rx_frame_metadata_t result = {
      .size = size,
      .start_code = RDM_SC,  // RDM start code
      .error = DMX_OK,
      .sequence = 0,
      .dropped_before = 0,
  };
  return result;
}

/* Test: Variable frame lengths 25 -> 64 -> 512 -> 25 slots */
static void test_variable_dmx_frame_lengths(void) {
  printf("\n=== Test: Variable DMX frame lengths ===\n");
  
  dmx_rx_pool_t pool;
  uint8_t idx1, idx2, idx3, idx4;
  dmx_rx_lease_t lease1, lease2, lease3, lease4;
  dmx_rx_frame_metadata_t meta1, meta2, meta3, meta4;

  assert(dmx_rx_pool_init(&pool, 0));

  /* Simulate receiving 25-byte frame */
  printf("Simulating 25-byte DMX frame + BREAK\n");
  idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx1 != DMX_RX_POOL_INVALID_INDEX);
  meta1 = dmx_metadata(25);
  assert(dmx_rx_pool_publish_isr(&pool, idx1, &meta1));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease1));
  assert(lease1.metadata.size == 25);
  printf("✓ Frame 1: 25 bytes received and published\n");
  assert(dmx_rx_pool_release(&lease1));

  /* Simulate receiving 64-byte frame */
  printf("Simulating 64-byte DMX frame + BREAK\n");
  idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx2 != DMX_RX_POOL_INVALID_INDEX);
  meta2 = dmx_metadata(64);
  assert(dmx_rx_pool_publish_isr(&pool, idx2, &meta2));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease2));
  assert(lease2.metadata.size == 64);
  printf("✓ Frame 2: 64 bytes received and published\n");
  assert(dmx_rx_pool_release(&lease2));

  /* Simulate receiving 512-byte frame */
  printf("Simulating 512-byte DMX frame + BREAK\n");
  idx3 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx3 != DMX_RX_POOL_INVALID_INDEX);
  meta3 = dmx_metadata(512);
  assert(dmx_rx_pool_publish_isr(&pool, idx3, &meta3));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease3));
  assert(lease3.metadata.size == 512);
  printf("✓ Frame 3: 512 bytes received and published\n");
  assert(dmx_rx_pool_release(&lease3));

  /* Simulate receiving 25-byte frame again */
  printf("Simulating 25-byte DMX frame + BREAK (again)\n");
  idx4 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx4 != DMX_RX_POOL_INVALID_INDEX);
  meta4 = dmx_metadata(25);
  assert(dmx_rx_pool_publish_isr(&pool, idx4, &meta4));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease4));
  assert(lease4.metadata.size == 25);
  printf("✓ Frame 4: 25 bytes received and published\n");
  assert(dmx_rx_pool_release(&lease4));

  printf("✅ Test passed: Variable frame lengths work correctly\n");
}

/* Test: First frame after initialization */
static void test_first_frame_after_init(void) {
  printf("\n=== Test: First frame after initialization ===\n");
  
  dmx_rx_pool_t pool;
  uint8_t idx;
  dmx_rx_lease_t lease;
  dmx_rx_frame_metadata_t meta;

  assert(dmx_rx_pool_init(&pool, 1));
  
  printf("Simulating first 50-byte DMX frame\n");
  idx = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx != DMX_RX_POOL_INVALID_INDEX);
  meta = dmx_metadata(50);
  assert(dmx_rx_pool_publish_isr(&pool, idx, &meta));
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.metadata.size == 50);
  printf("✓ First frame: 50 bytes published correctly\n");
  assert(dmx_rx_pool_release(&lease));
  
  printf("✅ Test passed: First frame initialization safe\n");
}

/* Test: RDM interleaved with DMX */
static void test_rdm_interleaved_with_dmx(void) {
  printf("\n=== Test: RDM interleaved with DMX frames ===\n");
  
  dmx_rx_pool_t pool;
  uint8_t dmx_idx1, dmx_idx2, rdm_idx1;
  dmx_rx_lease_t lease;
  dmx_rx_frame_metadata_t meta_dmx1, meta_dmx2, meta_rdm1;

  assert(dmx_rx_pool_init(&pool, 2));

  /* DMX frame 1: 100 bytes */
  printf("DMX Frame 1: 100 bytes\n");
  dmx_idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(dmx_idx1 != DMX_RX_POOL_INVALID_INDEX);
  meta_dmx1 = dmx_metadata(100);
  assert(dmx_rx_pool_publish_isr(&pool, dmx_idx1, &meta_dmx1));

  /* RDM Discovery response: 26 bytes (preamble + data) */
  printf("RDM Discovery response: 26 bytes\n");
  rdm_idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(rdm_idx1 == 0);
  meta_rdm1 = rdm_metadata(26);
  assert(dmx_rx_pool_publish_isr(&pool, rdm_idx1, &meta_rdm1));

  /* DMX frame 2: 50 bytes (changed length!) */
  printf("DMX Frame 2: 50 bytes (length changed)\n");
  dmx_idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(dmx_idx2 != DMX_RX_POOL_INVALID_INDEX);
  meta_dmx2 = dmx_metadata(50);
  assert(dmx_rx_pool_publish_isr(&pool, dmx_idx2, &meta_dmx2));

  /* Verify acquisition order and correctness */
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.metadata.size == 100);
  printf("✓ Acquired DMX frame 1: 100 bytes\n");
  assert(dmx_rx_pool_release(&lease));

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
  assert(lease.metadata.size == 26);
  printf("✓ Acquired RDM response: 26 bytes\n");
  assert(dmx_rx_pool_release(&lease));

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.metadata.size == 50);
  printf("✓ Acquired DMX frame 2: 50 bytes (new length)\n");
  assert(dmx_rx_pool_release(&lease));

  printf("✅ Test passed: RDM and DMX interleaving works correctly\n");
}

/* Test: No double publication */
static void test_no_double_publication(void) {
  printf("\n=== Test: No double publication ===\n");
  
  dmx_rx_pool_t pool;
  uint8_t idx;
  dmx_rx_lease_t lease;
  dmx_rx_frame_metadata_t meta;
  bool result;

  assert(dmx_rx_pool_init(&pool, 3));

  /* Reserve and publish a frame */
  idx = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx != DMX_RX_POOL_INVALID_INDEX);
  meta = dmx_metadata(100);
  assert(dmx_rx_pool_publish_isr(&pool, idx, &meta));
  printf("✓ Frame published\n");

  /* Try to publish the same buffer again (should fail) */
  meta = dmx_metadata(100);
  result = dmx_rx_pool_publish_isr(&pool, idx, &meta);
  assert(!result);
  printf("✓ Attempting to republish same buffer correctly failed\n");

  /* Acquire the frame */
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.index == idx);
  printf("✓ Frame acquired correctly\n");
  assert(dmx_rx_pool_release(&lease));

  printf("✅ Test passed: Double publication prevented\n");
}

/* Test: Buffer pool exhaustion handling */
static void test_buffer_pool_exhaustion(void) {
  printf("\n=== Test: Buffer pool exhaustion ===\n");
  
  dmx_rx_pool_t pool;
  uint8_t idx1, idx2, idx3, idx4;
  dmx_rx_lease_t lease;
  dmx_rx_frame_metadata_t meta1, meta2, meta4;

  assert(dmx_rx_pool_init(&pool, 4));

  /* Fill all DMX buffers */
  idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx1 == 1);
  meta1 = dmx_metadata(100);
  assert(dmx_rx_pool_publish_isr(&pool, idx1, &meta1));

  idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx2 == 2);
  meta2 = dmx_metadata(100);
  assert(dmx_rx_pool_publish_isr(&pool, idx2, &meta2));

  /* Try to reserve a third DMX (should fail - only buffers 1 and 2 available) */
  idx3 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx3 == DMX_RX_POOL_INVALID_INDEX);
  printf("✓ Pool correctly rejects reserve when exhausted\n");

  /* Acquire first frame to free a buffer */
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  printf("✓ Acquired first frame, freeing buffer\n");
  assert(dmx_rx_pool_release(&lease));

  /* Now reserve should succeed */
  idx4 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx4 != DMX_RX_POOL_INVALID_INDEX);
  meta4 = dmx_metadata(100);
  assert(dmx_rx_pool_publish_isr(&pool, idx4, &meta4));
  printf("✓ Successfully reserved and published new frame after freeing buffer\n");

  printf("✅ Test passed: Buffer pool exhaustion handled correctly\n");
}

/* Test: Length change with active buffer (simulates length change between frames) */
static void test_length_change_with_active_buffer(void) {
  printf("\n=== Test: Length change detection ===\n");
  
  dmx_rx_pool_t pool;
  uint8_t idx1, idx2;
  dmx_rx_lease_t lease1, lease2;
  dmx_rx_frame_metadata_t meta1, meta2;

  assert(dmx_rx_pool_init(&pool, 5));

  /* Frame 1: 512 bytes */
  printf("Frame 1: 512 bytes (long)\n");
  idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx1 == 1);
  meta1 = dmx_metadata(512);
  assert(dmx_rx_pool_publish_isr(&pool, idx1, &meta1));

  /* Frame 2: 25 bytes (much shorter!) */
  printf("Frame 2: 25 bytes (short)\n");
  idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx2 == 2);
  meta2 = dmx_metadata(25);
  assert(dmx_rx_pool_publish_isr(&pool, idx2, &meta2));

  /* Verify both frames are available with correct sizes */
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease1));
  assert(lease1.metadata.size == 512);
  printf("✓ Frame 1 retrieved: 512 bytes\n");
  assert(dmx_rx_pool_release(&lease1));

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease2));
  assert(lease2.metadata.size == 25);
  printf("✓ Frame 2 retrieved: 25 bytes (length change detected)\n");
  assert(dmx_rx_pool_release(&lease2));

  printf("✅ Test passed: Length changes handled correctly\n");
}

/* Test: Sequence numbers are preserved across variable lengths */
static void test_sequence_numbers_preserved(void) {
  printf("\n=== Test: Sequence numbers preserved ===\n");
  
  dmx_rx_pool_t pool;
  uint64_t last_sequence;
  int i;
  size_t size;
  uint8_t idx;
  dmx_rx_frame_metadata_t meta;
  dmx_rx_lease_t lease;

  assert(dmx_rx_pool_init(&pool, 6));

  last_sequence = 0;

  for (i = 0; i < 5; i = i + 1) {
    size = (i % 2 == 0) ? 25 : 512;
    printf("Frame %d: %zu bytes\n", i + 1, size);
    
    idx = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
    assert(idx != DMX_RX_POOL_INVALID_INDEX);
    
    meta = dmx_metadata(size);
    assert(dmx_rx_pool_publish_isr(&pool, idx, &meta));
    
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
    
    assert(lease.metadata.sequence > last_sequence);
    last_sequence = lease.metadata.sequence;
    printf("  Sequence: %llu\n", (unsigned long long)lease.metadata.sequence);
    
    assert(dmx_rx_pool_release(&lease));
  }

  printf("✅ Test passed: Sequence numbers strictly increasing across variable lengths\n");
}

int main(void) {
  printf("╔════════════════════════════════════════════════════════════╗\n");
  printf("║  UART BREAK-Driven Variable-Length DMX Frame Tests        ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");

  test_variable_dmx_frame_lengths();
  test_first_frame_after_init();
  test_rdm_interleaved_with_dmx();
  test_no_double_publication();
  test_buffer_pool_exhaustion();
  test_length_change_with_active_buffer();
  test_sequence_numbers_preserved();

  printf("\n╔════════════════════════════════════════════════════════════╗\n");
  printf("║  ✅ ALL TESTS PASSED                                       ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");

  return 0;
}
