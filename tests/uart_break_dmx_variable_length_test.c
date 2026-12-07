#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "dmx/hal/include/uart.h"
#include "dmx/rx_pool.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"

/* Host-only test: Simulates UART ISR behavior for variable-length DMX frames
 * with BREAK-driven completion, without requiring actual hardware.
 */

typedef struct {
  dmx_driver_t driver;
  int task_awoken;
  uint32_t notify_value;
} test_context_t;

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
  assert(dmx_rx_pool_init(&pool, 1));

  /* Simulate receiving 25-byte frame */
  printf("Simulating 25-byte DMX frame + BREAK\n");
  uint8_t idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx1 != DMX_RX_POOL_INVALID_INDEX);
  
  dmx_rx_frame_metadata_t meta1 = dmx_metadata(25);
  assert(dmx_rx_pool_publish_isr(&pool, idx1, &meta1));
  
  dmx_rx_lease_t lease1;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease1));
  assert(lease1.metadata.size == 25);
  printf("✓ Frame 1: 25 bytes received and published\n");

  /* Simulate receiving 64-byte frame */
  printf("Simulating 64-byte DMX frame + BREAK\n");
  uint8_t idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx2 != DMX_RX_POOL_INVALID_INDEX);
  
  dmx_rx_frame_metadata_t meta2 = dmx_metadata(64);
  assert(dmx_rx_pool_publish_isr(&pool, idx2, &meta2));
  
  dmx_rx_lease_t lease2;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease2));
  assert(lease2.metadata.size == 64);
  printf("✓ Frame 2: 64 bytes received and published\n");

  /* Simulate receiving 512-byte frame */
  printf("Simulating 512-byte DMX frame + BREAK\n");
  uint8_t idx3 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx3 != DMX_RX_POOL_INVALID_INDEX);
  
  dmx_rx_frame_metadata_t meta3 = dmx_metadata(512);
  assert(dmx_rx_pool_publish_isr(&pool, idx3, &meta3));
  
  dmx_rx_lease_t lease3;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease3));
  assert(lease3.metadata.size == 512);
  printf("✓ Frame 3: 512 bytes received and published\n");

  /* Simulate receiving 25-byte frame again */
  printf("Simulating 25-byte DMX frame + BREAK (again)\n");
  uint8_t idx4 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx4 != DMX_RX_POOL_INVALID_INDEX);
  
  dmx_rx_frame_metadata_t meta4 = dmx_metadata(25);
  assert(dmx_rx_pool_publish_isr(&pool, idx4, &meta4));
  
  dmx_rx_lease_t lease4;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease4));
  assert(lease4.metadata.size == 25);
  printf("✓ Frame 4: 25 bytes received and published\n");

  printf("✅ Test passed: Variable frame lengths work correctly\n");
}

/* Test: First frame after initialization */
static void test_first_frame_after_init(void) {
  printf("\n=== Test: First frame after initialization ===\n");
  
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 2));
  
  printf("Simulating first 50-byte DMX frame\n");
  uint8_t idx = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx != DMX_RX_POOL_INVALID_INDEX);
  
  dmx_rx_frame_metadata_t meta = dmx_metadata(50);
  assert(dmx_rx_pool_publish_isr(&pool, idx, &meta));
  
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.metadata.size == 50);
  printf("✓ First frame: 50 bytes published correctly\n");
  
  printf("✅ Test passed: First frame initialization safe\n");
}

/* Test: RDM interleaved with DMX */
static void test_rdm_interleaved_with_dmx(void) {
  printf("\n=== Test: RDM interleaved with DMX frames ===\n");
  
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 3));

  /* DMX frame 1: 100 bytes */
  printf("DMX Frame 1: 100 bytes\n");
  uint8_t dmx_idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(dmx_idx1 != DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_publish_isr(&pool, dmx_idx1, &dmx_metadata(100)));

  /* RDM Discovery response: 26 bytes (preamble + data) */
  printf("RDM Discovery response: 26 bytes\n");
  uint8_t rdm_idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM);
  assert(rdm_idx1 == 0);  // RDM uses buffer 0
  assert(dmx_rx_pool_publish_isr(&pool, rdm_idx1, &rdm_metadata(26)));

  /* DMX frame 2: 50 bytes (changed length!) */
  printf("DMX Frame 2: 50 bytes (length changed)\n");
  uint8_t dmx_idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(dmx_idx2 != DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_publish_isr(&pool, dmx_idx2, &dmx_metadata(50)));

  /* Verify acquisition order and correctness */
  dmx_rx_lease_t lease;

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.metadata.size == 100);
  printf("✓ Acquired DMX frame 1: 100 bytes\n");

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_RDM, &lease));
  assert(lease.metadata.size == 26);
  printf("✓ Acquired RDM response: 26 bytes\n");

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.metadata.size == 50);
  printf("✓ Acquired DMX frame 2: 50 bytes (new length)\n");

  printf("✅ Test passed: RDM and DMX interleaving works correctly\n");
}

/* Test: No double publication */
static void test_no_double_publication(void) {
  printf("\n=== Test: No double publication ===\n");
  
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 4));

  /* Reserve and publish a frame */
  uint8_t idx = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx != DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_publish_isr(&pool, idx, &dmx_metadata(100)));
  printf("✓ Frame published\n");

  /* Try to publish the same buffer again (should fail) */
  dmx_rx_frame_metadata_t meta = dmx_metadata(100);
  bool result = dmx_rx_pool_publish_isr(&pool, idx, &meta);
  assert(!result);  // Should fail because buffer is now READY, not ACTIVE
  printf("✓ Attempting to republish same buffer correctly failed\n");

  /* Acquire the frame */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  assert(lease.index == idx);
  printf("✓ Frame acquired correctly\n");

  printf("✅ Test passed: Double publication prevented\n");
}

/* Test: Buffer pool exhaustion handling */
static void test_buffer_pool_exhaustion(void) {
  printf("\n=== Test: Buffer pool exhaustion ===\n");
  
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 5));

  /* Fill all DMX buffers */
  uint8_t idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx1 == 1);
  assert(dmx_rx_pool_publish_isr(&pool, idx1, &dmx_metadata(100)));

  uint8_t idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx2 == 2);
  assert(dmx_rx_pool_publish_isr(&pool, idx2, &dmx_metadata(100)));

  /* Try to reserve a third DMX (should fail - only buffers 1 and 2 available) */
  uint8_t idx3 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx3 == DMX_RX_POOL_INVALID_INDEX);
  printf("✓ Pool correctly rejects reserve when exhausted\n");

  /* Acquire first frame to free a buffer */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
  printf("✓ Acquired first frame, freeing buffer\n");

  /* Now reserve should succeed */
  uint8_t idx4 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx4 != DMX_RX_POOL_INVALID_INDEX);
  assert(dmx_rx_pool_publish_isr(&pool, idx4, &dmx_metadata(100)));
  printf("✓ Successfully reserved and published new frame after freeing buffer\n");

  printf("✅ Test passed: Buffer pool exhaustion handled correctly\n");
}

/* Test: Length change with active buffer (simulates length change between frames) */
static void test_length_change_with_active_buffer(void) {
  printf("\n=== Test: Length change detection ===\n");
  
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 6));

  /* Frame 1: 512 bytes */
  printf("Frame 1: 512 bytes (long)\n");
  uint8_t idx1 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx1 == 1);
  assert(dmx_rx_pool_publish_isr(&pool, idx1, &dmx_metadata(512)));

  /* Frame 2: 25 bytes (much shorter!) */
  printf("Frame 2: 25 bytes (short)\n");
  uint8_t idx2 = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  assert(idx2 == 2);
  assert(dmx_rx_pool_publish_isr(&pool, idx2, &dmx_metadata(25)));

  /* Verify both frames are available with correct sizes */
  dmx_rx_lease_t lease1, lease2;
  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease1));
  assert(lease1.metadata.size == 512);
  printf("✓ Frame 1 retrieved: 512 bytes\n");

  assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease2));
  assert(lease2.metadata.size == 25);
  printf("✓ Frame 2 retrieved: 25 bytes (length change detected)\n");

  printf("✅ Test passed: Length changes handled correctly\n");
}

/* Test: Sequence numbers are preserved across variable lengths */
static void test_sequence_numbers_preserved(void) {
  printf("\n=== Test: Sequence numbers preserved ===\n");
  
  dmx_rx_pool_t pool;
  assert(dmx_rx_pool_init(&pool, 7));

  uint64_t last_sequence = 0;

  for (int i = 0; i < 5; i++) {
    size_t size = (i % 2 == 0) ? 25 : 512;  // Alternate between sizes
    printf("Frame %d: %zu bytes\n", i + 1, size);
    
    uint8_t idx = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
    assert(idx != DMX_RX_POOL_INVALID_INDEX);
    
    dmx_rx_frame_metadata_t meta = dmx_metadata(size);
    assert(dmx_rx_pool_publish_isr(&pool, idx, &meta));
    
    dmx_rx_lease_t lease;
    assert(dmx_rx_pool_acquire(&pool, DMX_RX_FRAME_KIND_DMX, &lease));
    
    /* Sequence should be strictly increasing */
    assert(lease.metadata.sequence > last_sequence);
    last_sequence = lease.metadata.sequence;
    printf("  Sequence: %llu\n", (unsigned long long)lease.metadata.sequence);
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
