#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "dmx/rx_pool.h"

/* Host-only test: Simulates RDM packet reception, lease acquisition,
 * and correct use/release lifecycle. Verifies that leased buffers
 * maintain data integrity and prevent double-release.
 */

#define RDM_SC 0xcc
#define DMX_OK 0

typedef struct {
  dmx_rx_pool_t pool;
  uint8_t fallback_buffer[513];
  int fallback_head;
  uint8_t active_index;
} mock_rdm_context_t;

static void simulate_rdm_packet_in_pool(mock_rdm_context_t *ctx,
                                        const uint8_t *rdm_data,
                                        size_t rdm_len, uint8_t start_code) {
  printf("  Simulating RDM packet (%zu bytes, SC: 0x%02x)\n", rdm_len,
         start_code);
  
  /* Reserve RDM buffer (ISR context) */
  ctx->active_index = dmx_rx_pool_reserve_isr(&ctx->pool, DMX_RX_FRAME_KIND_RDM);
  assert(ctx->active_index != DMX_RX_POOL_INVALID_INDEX);
  printf("    Reserved buffer index %d (preferentially buffer 0 for RDM)\n",
         ctx->active_index);
  
  assert(dmx_idx != DMX_RX_POOL_INVALID_INDEX);
  assert(rdm_idx != DMX_RX_POOL_INVALID_INDEX);

  /* Copy to both fallback and pool buffer (ISR simulation) */
  memcpy(ctx->fallback_buffer, rdm_data, rdm_len);
  uint8_t *pool_buf = ctx->pool.buffers[ctx->active_index].data;
  memcpy(pool_buf, rdm_data, rdm_len);
  
  /* Publish the frame (ISR context) */
  dmx_rx_frame_metadata_t metadata = {
      .size = rdm_len,
      .start_code = start_code,
      .error = DMX_OK,
      .sequence = 0,
      .dropped_before = 0,
  };
  
  assert(dmx_rx_pool_publish_isr(&ctx->pool, ctx->active_index, &metadata));
  printf("    ✓ Published to pool\n");
  ctx->active_index = DMX_RX_POOL_INVALID_INDEX;
}

static void test_rdm_lease_basic_lifecycle(void) {
  printf("\n=== Test: RDM lease basic lifecycle ===\n");
  
  mock_rdm_context_t ctx = {0};
  uint8_t rdm_packet[] = {RDM_SC, 0xcc, 0x20, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00};  // 26 bytes
  
  assert(dmx_rx_pool_init(&ctx.pool, 1));
  
  /* Simulate RDM reception */
  simulate_rdm_packet_in_pool(&ctx, rdm_packet, sizeof(rdm_packet), RDM_SC);
  
  /* Task context: acquire the RDM lease */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &lease));
  printf("  ✓ Acquired RDM lease\n");
  assert(lease.metadata.size == sizeof(rdm_packet));
  printf("  ✓ Lease contains correct size\n");
  
  /* Verify data in lease is accessible and correct */
  assert(lease.data[0] == RDM_SC);
  printf("  ✓ Lease data accessible with correct startcode\n");
  
  /* Process RDM (would call rdm_read_header here using lease.data) */
  printf("  Simulating RDM processing via lease.data...\n");
  for (size_t i = 0; i < sizeof(rdm_packet); i++) {
    if (lease.data[i] != rdm_packet[i]) {
      printf("    ERROR: Data mismatch at index %zu\n", i);
      assert(false);
    }
  }
  printf("  ✓ RDM data processed correctly from lease\n");
  
  /* Release the lease */
  assert(dmx_rx_pool_release(&ctx.pool, &lease));
  printf("  ✓ Lease released successfully\n");
  
  /* Verify lease is now invalid */
  assert(!lease.valid);
  printf("  ✓ Lease marked invalid after release\n");
  
  printf("✅ Test passed: RDM lease lifecycle correct\n");
}

static void test_rdm_lease_prevents_double_release(void) {
  printf("\n=== Test: RDM lease prevents double-release ===\n");
  
  mock_rdm_context_t ctx = {0};
  uint8_t rdm_packet[] = {RDM_SC, 0xcc, 0x20, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00};  // 26 bytes
  
  assert(dmx_rx_pool_init(&ctx.pool, 1));
  
  /* Simulate RDM reception */
  simulate_rdm_packet_in_pool(&ctx, rdm_packet, sizeof(rdm_packet), RDM_SC);
  
  /* Acquire the lease */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &lease));
  
  /* First release succeeds */
  assert(dmx_rx_pool_release(&ctx.pool, &lease));
  printf("  ✓ First release succeeded\n");
  
  /* Second release MUST fail (lease is now invalid) */
  bool second_release_result = dmx_rx_pool_release(&ctx.pool, &lease);
  assert(!second_release_result);
  printf("  ✓ Second release correctly rejected (lease.valid = false)\n");
  
  printf("✅ Test passed: Double-release prevented\n");
}

static void test_rdm_lease_multiple_frames(void) {
  printf("\n=== Test: RDM lease with multiple frames and reuse ===\n");
  
  mock_rdm_context_t ctx = {0};
  uint8_t rdm_packet1[] = {RDM_SC, 0xcc, 0x20, 0x00, 0x00, 0x00, 0x00,
                           0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                           0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                           0x00, 0x00, 0x00, 0x00, 0x00};
  uint8_t rdm_packet2[] = {RDM_SC, 0xcc, 0x20, 0xFF, 0xFF, 0xFF, 0xFF,
                           0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                           0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                           0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  
  assert(dmx_rx_pool_init(&ctx.pool, 2));
  
  /* First RDM packet */
  printf("  First RDM packet\n");
  simulate_rdm_packet_in_pool(&ctx, rdm_packet1, sizeof(rdm_packet1), RDM_SC);
  
  dmx_rx_lease_t lease1;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &lease1));
  printf("    Acquired first lease at index %d\n", lease1.index);
  
  /* Verify first packet data */
  assert(lease1.data[3] == 0x00);
  printf("    ✓ First packet data correct (byte 3 = 0x00)\n");
  
  /* Second RDM packet (uses different buffer if available) */
  printf("  Second RDM packet\n");
  simulate_rdm_packet_in_pool(&ctx, rdm_packet2, sizeof(rdm_packet2), RDM_SC);
  
  dmx_rx_lease_t lease2;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &lease2));
  printf("    Acquired second lease at index %d\n", lease2.index);
  
  /* Verify second packet data */
  assert(lease2.data[3] == 0xFF);
  printf("    ✓ Second packet data correct (byte 3 = 0xFF)\n");
  
  /* Release leases in order */
  assert(dmx_rx_pool_release(&ctx.pool, &lease1));
  printf("    ✓ Released first lease\n");
  
  assert(dmx_rx_pool_release(&ctx.pool, &lease2));
  printf("    ✓ Released second lease\n");
  
  /* Verify no leaks and no cross-contamination */
  printf("  Verifying no memory leaks or cross-contamination\n");
  dmx_rx_lease_t lease3;
  assert(!dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &lease3));
  printf("    ✓ No unexpected frames remain in pool\n");
  
  printf("✅ Test passed: Multiple RDM leases managed correctly\n");
}

static void test_rdm_lease_error_handling(void) {
  printf("\n=== Test: RDM lease error handling ===\n");
  
  mock_rdm_context_t ctx = {0};
  uint8_t rdm_packet[] = {RDM_SC, 0xcc, 0x20, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00};
  
  assert(dmx_rx_pool_init(&ctx.pool, 1));
  
  /* Simulate RDM reception */
  simulate_rdm_packet_in_pool(&ctx, rdm_packet, sizeof(rdm_packet), RDM_SC);
  
  /* Acquire the lease */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &lease));
  
  /* Try to release with NULL pool (should fail) */
  dmx_rx_lease_t bad_lease = lease;
  bad_lease.owner = NULL;
  assert(!dmx_rx_pool_release(&ctx.pool, &bad_lease));
  printf("  ✓ Rejected release with NULL owner\n");
  
  /* Try to release with invalid generation (should fail) */
  bad_lease = lease;
  bad_lease.generation = 0xDEADBEEF;
  assert(!dmx_rx_pool_release(&ctx.pool, &bad_lease));
  printf("  ✓ Rejected release with invalid generation\n");
  
  /* Original lease should still be valid */
  assert(lease.valid);
  printf("  ✓ Original lease still valid\n");
  
  /* Release the original lease */
  assert(dmx_rx_pool_release(&ctx.pool, &lease));
  printf("  ✓ Original lease released successfully\n");
  
  printf("✅ Test passed: Error handling works correctly\n");
}

static void test_rdm_data_isolation_from_dmx(void) {
  printf("\n=== Test: RDM data isolated from DMX in pool ===\n");
  
  mock_rdm_context_t ctx = {0};
  uint8_t dmx_packet[] = {0x00, 0x01, 0x02, 0x03, 0x04};  // DMX (5 bytes)
  uint8_t rdm_packet[] = {RDM_SC, 0xcc, 0x20, 0xFF, 0xFF, 0xFF, 0xFF,
                          0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                          0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                          0xFF, 0xFF, 0xFF, 0xFF, 0xFF};  // RDM (26 bytes)
  
  assert(dmx_rx_pool_init(&ctx.pool, 2));
  
  /* Reserve DMX and RDM buffers */
  uint8_t dmx_idx = dmx_rx_pool_reserve_isr(&ctx.pool, DMX_RX_FRAME_KIND_DMX);
  uint8_t rdm_idx = dmx_rx_pool_reserve_isr(&ctx.pool, DMX_RX_FRAME_KIND_RDM);
  memcpy(ctx.pool.buffers[dmx_idx].data, dmx_packet, sizeof(dmx_packet));
  memcpy(ctx.pool.buffers[rdm_idx].data, rdm_packet, sizeof(rdm_packet));
  
  printf("  DMX buffer index: %d, RDM buffer index: %d\n", dmx_idx, rdm_idx);
  assert(dmx_idx != rdm_idx);
  printf("  ✓ Different buffers allocated for DMX and RDM\n");
  
  /* Publish DMX */
  dmx_rx_frame_metadata_t dmx_meta = {
      .size = sizeof(dmx_packet),
      .start_code = 0x00,
      .error = DMX_OK,
  };
  assert(dmx_rx_pool_publish_isr(&ctx.pool, dmx_idx, &dmx_meta));
  printf("  ✓ DMX frame published\n");
  
  /* Publish RDM */
  dmx_rx_frame_metadata_t rdm_meta = {
      .size = sizeof(rdm_packet),
      .start_code = RDM_SC,
      .error = DMX_OK,
  };
  assert(dmx_rx_pool_publish_isr(&ctx.pool, rdm_idx, &rdm_meta));
  printf("  ✓ RDM frame published\n");
  
  /* Acquire both leases */
  dmx_rx_lease_t dmx_lease;
  dmx_rx_lease_t rdm_lease;
  
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_DMX, &dmx_lease));
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &rdm_lease));
  printf("  ✓ Both leases acquired\n");
  
  /* Verify data isolation */
  assert(dmx_lease.data[0] == 0x00);
  assert(rdm_lease.data[0] == RDM_SC);
  printf("  ✓ Startcodes correct and isolated\n");
  
  /* Verify no cross-contamination */
  for (size_t i = 0; i < 5; i++) {
    assert(dmx_lease.data[i] == dmx_packet[i]);
  }
  for (size_t i = 0; i < 26; i++) {
    assert(rdm_lease.data[i] == rdm_packet[i]);
  }
  printf("  ✓ Data content completely isolated\n");
  
  /* Release both */
  assert(dmx_rx_pool_release(&ctx.pool, &dmx_lease));
  assert(dmx_rx_pool_release(&ctx.pool, &rdm_lease));
  printf("  ✓ Both leases released\n");
  
  printf("✅ Test passed: RDM and DMX data properly isolated\n");
}

int main(void) {
  printf("╔════════════════════════════════════════════════════════════╗\n");
  printf("║  RDM Lease and RX Pool Safety Tests                       ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");
  
  test_rdm_lease_basic_lifecycle();
  test_rdm_lease_prevents_double_release();
  test_rdm_lease_multiple_frames();
  test_rdm_lease_error_handling();
  test_rdm_data_isolation_from_dmx();
  
  printf("\n╔════════════════════════════════════════════════════════════╗\n");
  printf("║  ✅ ALL TESTS PASSED                                       ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");
  
  return 0;
}
