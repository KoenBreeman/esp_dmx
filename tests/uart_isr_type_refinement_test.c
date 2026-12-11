#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "dmx/rx_pool.h"

/* Host-only test: Verifies that UART ISR correctly handles type refinement
 * when the startcode indicates a different frame type than the initially
 * reserved buffer type (e.g., BREAK reserves DMX buffer, but 0xCC startcode
 * indicates RDM type). Tests that:
 * 1. Already-received startcode byte is NOT lost when switching buffer types
 * 2. Data offset is synchronized correctly in the new buffer
 * 3. Complete frame with all bytes is preserved in the correct buffer
 */

#define DMX_OK 0
#define RDM_SC 0xCC
#define RDM_SUB_SC 0x01

typedef struct {
  dmx_rx_pool_t pool;
  uint8_t fallback_buffer[513];
  int fallback_head;
  uint8_t active_index;
  uint8_t progress;
  uint8_t last_progress;
  int frame_kind;  // 0=unset, 1=DMX, 2=RDM (tracks intended type after refinement)
} mock_isr_context_t;

#define DMX_PROGRESS_IN_BREAK  1
#define DMX_PROGRESS_IN_DATA   2
#define DMX_PROGRESS_COMPLETE  3

static void simulate_break_detection(mock_isr_context_t *ctx) {
  printf("  BREAK detected\n");
  
  /* Simulate ISR BREAK handling: always reserve DMX buffer first */
  ctx->fallback_head = 0;
  ctx->last_progress = ctx->progress;
  ctx->progress = DMX_PROGRESS_IN_BREAK;
  ctx->frame_kind = 0;
  
  /* Reserve pool buffer for new frame (initially as DMX, may refine to RDM) */
  ctx->active_index = dmx_rx_pool_reserve_isr(&ctx->pool, DMX_RX_FRAME_KIND_DMX);
  if (ctx->active_index == DMX_RX_POOL_INVALID_INDEX) {
    printf("  ERROR: Failed to reserve buffer after BREAK\n");
    return;
  }
  printf("  ✓ Reserved DMX buffer index %d immediately\n", ctx->active_index);
}

static void simulate_data_received(mock_isr_context_t *ctx, const uint8_t *data,
                                   size_t len) {
  /* Simulate ISR data handling: copy to both fallback and active pool buffer */
  if (ctx->progress == DMX_PROGRESS_IN_BREAK ||
      ctx->progress == DMX_PROGRESS_IN_DATA) {
    if (ctx->progress == DMX_PROGRESS_IN_BREAK) {
      ctx->progress = DMX_PROGRESS_IN_DATA;
      printf("    Transitioning to IN_DATA\n");
    }
    
    if (ctx->fallback_head + len <= 513) {
      memcpy(&ctx->fallback_buffer[ctx->fallback_head], data, len);
      
      if (ctx->active_index != DMX_RX_POOL_INVALID_INDEX) {
        uint8_t *pool_buf = ctx->pool.buffers[ctx->active_index].data;
        memcpy(&pool_buf[ctx->fallback_head], data, len);
      }
      
      ctx->fallback_head += len;
    }
  }
}

static void simulate_type_refinement_dmx_to_rdm(mock_isr_context_t *ctx) {
  printf("  Type refinement: DMX -> RDM (startcode 0x%02x indicates RDM)\n", RDM_SC);

  if (ctx->active_index == DMX_RX_POOL_INVALID_INDEX) {
    printf("  ERROR: No active buffer for type refinement\n");
    return;
  }

  /* Save the number of bytes already received */
  size_t bytes_received = (size_t)ctx->fallback_head;

  printf("    Bytes already received: %zu (including 0xCC startcode)\n",
         bytes_received);

  uint32_t drops_before = ctx->pool.dropped_total;

  /* Abort wrong-type DMX buffer without counting a dropped frame */
  assert(dmx_rx_pool_abort_active_refinement_isr(
      &ctx->pool, ctx->active_index));
  printf("    ✓ Aborted wrong-type DMX buffer without counting a drop\n");

  /* Reserve the correct-type RDM buffer */
  uint8_t new_index = dmx_rx_pool_reserve_isr(
      &ctx->pool, DMX_RX_FRAME_KIND_RDM);

  if (new_index == DMX_RX_POOL_INVALID_INDEX) {
    printf("  ERROR: Failed to reserve RDM buffer after type refinement\n");
    ctx->active_index = DMX_RX_POOL_INVALID_INDEX;
    return;
  }

  /* Copy already-received bytes from the fallback buffer.
   * This preserves the startcode and any early RDM data.
   */
  assert(bytes_received <= DMX_RX_POOL_BUFFER_SIZE);

  memcpy(ctx->pool.buffers[new_index].data,
         ctx->fallback_buffer,
         bytes_received);

  /* Successful type refinement must not count as a dropped frame */
  assert(ctx->pool.dropped_total == drops_before);

  ctx->active_index = new_index;
  ctx->frame_kind = 2;  // RDM

  printf("    ✓ Reserved RDM buffer index %d\n", new_index);
  printf("    ✓ Copied %zu already-received bytes from fallback buffer\n",
         bytes_received);
}

static bool simulate_completion_and_publish(mock_isr_context_t *ctx,
                                             uint8_t start_code,
                                             dmx_rx_frame_kind_t kind) {
  if (ctx->progress != DMX_PROGRESS_IN_DATA) {
    return false;
  }
  
  printf("  Publishing completed %s frame\n",
         kind == DMX_RX_FRAME_KIND_RDM ? "RDM" : "DMX");
  printf("    Frame size: %d bytes (including startcode)\n", ctx->fallback_head);
  printf("    Startcode: 0x%02x\n", start_code);
  
  /* Prepare metadata */
  dmx_rx_frame_metadata_t metadata = {
      .size = ctx->fallback_head,
      .start_code = start_code,
      .error = DMX_OK,
      .sequence = 0,
      .dropped_before = 0,
  };
  
  /* Publish to pool */
  if (ctx->active_index != DMX_RX_POOL_INVALID_INDEX) {
    bool result =
        dmx_rx_pool_publish_isr(&ctx->pool, ctx->active_index, &metadata);
    if (result) {
      printf("    ✓ Successfully published to pool\n");
      ctx->progress = DMX_PROGRESS_COMPLETE;
      ctx->active_index = DMX_RX_POOL_INVALID_INDEX;
    } else {
      printf("    ERROR: Failed to publish to pool\n");
    }
    return result;
  }
  
  return false;
}

/* Test the critical bug scenario: BREAK -> RDM startcode -> type refinement -> more data
 * This test MUST verify that:
 * 1. The 0xCC startcode is NOT lost when type changes from DMX to RDM
 * 2. All subsequent data is at correct offsets in the new RDM buffer
 * 3. The complete RDM packet is reconstructable
 */
static void test_type_refinement_rdm_startcode_preserved(void) {
  printf("\n=== CRITICAL TEST: Type refinement with RDM startcode preservation ===\n");
  printf("Scenario: BREAK -> 0xCC(RDM) -> Type refinement -> Payload -> Publish\n");
  printf("Expected: Startcode 0xCC at offset 0, complete packet in RDM buffer\n");
  
  mock_isr_context_t ctx = {0};
  
  assert(dmx_rx_pool_init(&ctx.pool, 2));
  
  /* Step 1: BREAK detected - reserve DMX buffer (before knowing packet type) */
  simulate_break_detection(&ctx);
  uint8_t dmx_buffer_index = ctx.active_index;
  assert(dmx_buffer_index != DMX_RX_POOL_INVALID_INDEX);
  printf("✓ Step 1: DMX buffer %d reserved after BREAK\n", dmx_buffer_index);
  
  /* Step 2: RDM startcode (0xCC) arrives - copy to current DMX buffer */
  uint8_t rdm_startcode = RDM_SC;  // 0xCC
  simulate_data_received(&ctx, &rdm_startcode, 1);
  printf("✓ Step 2: Startcode 0x%02x received and copied to both buffers\n", rdm_startcode);
  
  /* Verify startcode is in the DMX buffer (before type refinement) */
  uint8_t *dmx_buf = ctx.pool.buffers[dmx_buffer_index].data;
  assert(dmx_buf[0] == RDM_SC);
  printf("  ✓ Verified: 0xCC at offset 0 in DMX buffer before type refinement\n");
  
  /* Step 3: Type refinement detected: startcode 0xCC indicates RDM, not DMX
   * This triggers buffer type change and copy of already-received bytes */
  simulate_type_refinement_dmx_to_rdm(&ctx);
  uint8_t rdm_buffer_index = ctx.active_index;
  assert(rdm_buffer_index != DMX_RX_POOL_INVALID_INDEX);
  printf("✓ Step 3: Type refined to RDM, new buffer %d reserved\n", rdm_buffer_index);
  
  /* CRITICAL: Verify startcode was copied to new RDM buffer */
  uint8_t *rdm_buf = ctx.pool.buffers[rdm_buffer_index].data;
  assert(rdm_buf[0] == RDM_SC);
  printf("  ✓ CRITICAL: Startcode 0xCC preserved at offset 0 in new RDM buffer\n");
  
  /* Step 4: RDM Sub-startcode arrives at offset 1 */
  uint8_t rdm_sub_sc = RDM_SUB_SC;  // 0x01
  simulate_data_received(&ctx, &rdm_sub_sc, 1);
  assert(rdm_buf[1] == RDM_SUB_SC);
  printf("✓ Step 4: Sub-startcode 0x%02x received at offset 1\n", rdm_sub_sc);
  
  /* Step 5: RDM message length (3 bytes for minimal RDM header) */
  uint8_t rdm_msg_len = 24;  // Typical RDM message length
  simulate_data_received(&ctx, &rdm_msg_len, 1);
  assert(rdm_buf[2] == rdm_msg_len);
  printf("✓ Step 5: Message length 0x%02x received at offset 2\n", rdm_msg_len);
  
  /* Step 6: Rest of RDM packet (UID, PID, etc.) */
  uint8_t rdm_rest[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                        0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10,
                        0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0xAB};  // CRC high
  simulate_data_received(&ctx, rdm_rest, sizeof(rdm_rest));
  printf("✓ Step 6: Received %zu additional RDM bytes\n", sizeof(rdm_rest));
  
  /* Verify complete packet in RDM buffer without gaps */
  size_t expected_total = 1 + 1 + 1 + sizeof(rdm_rest);  // SC + Sub-SC + Len + Rest
  assert((size_t)ctx.fallback_head == expected_total);
  printf("  ✓ Total received: %zu bytes (1 SC + 1 Sub-SC + 1 Len + %zu payload)\n",
         expected_total, sizeof(rdm_rest));
  
  /* Step 7: Publish the complete RDM frame */
  assert(simulate_completion_and_publish(&ctx, rdm_startcode,
                                           DMX_RX_FRAME_KIND_RDM));
  printf("✓ Step 7: RDM frame published to pool\n");
  
  /* Step 8: Task context verifies the complete RDM packet */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_RDM, &lease));
  printf("✓ Step 8: RDM frame acquired from pool\n");
  
  /* CRITICAL VERIFICATION: Check all bytes are present and correct */
  assert(lease.metadata.size == expected_total);
  printf("  ✓ Frame size correct: %zu bytes\n", lease.metadata.size);
  
  assert(lease.data[0] == RDM_SC);
  printf("  ✓ Startcode at offset 0: 0x%02x\n", lease.data[0]);
  
  assert(lease.data[1] == RDM_SUB_SC);
  printf("  ✓ Sub-startcode at offset 1: 0x%02x\n", lease.data[1]);
  
  assert(lease.data[2] == rdm_msg_len);
  printf("  ✓ Message length at offset 2: 0x%02x\n", lease.data[2]);
  
  assert(memcmp(&lease.data[3], rdm_rest, sizeof(rdm_rest)) == 0);
  printf("  ✓ Payload matches at offsets 3-%zu\n", 2 + sizeof(rdm_rest));
  
  /* Release */
  assert(dmx_rx_pool_release(&ctx.pool, &lease));
  
  printf("\n✅ TEST PASSED: Type refinement preserves startcode and all data\n");
  printf("   The RX pool safely handles DMX -> RDM type change mid-frame\n");
}

/* Verify that normal DMX reception (no type refinement) still works */
static void test_normal_dmx_still_works(void) {
  printf("\n=== Test: Normal DMX reception (no type refinement) ===\n");
  
  mock_isr_context_t ctx = {0};
  uint8_t dmx_start_code = 0x00;
  uint8_t dmx_slots[] = {0x01, 0x02, 0x03, 0x04, 0x05};
  
  assert(dmx_rx_pool_init(&ctx.pool, 1));
  
  /* BREAK -> DMX startcode (0x00) -> data -> publish */
  simulate_break_detection(&ctx);
  simulate_data_received(&ctx, &dmx_start_code, 1);
  simulate_data_received(&ctx, dmx_slots, sizeof(dmx_slots));
  
  assert(simulate_completion_and_publish(&ctx, dmx_start_code,
                                           DMX_RX_FRAME_KIND_DMX));
  
  /* Verify DMX frame */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_DMX, &lease));
  
  assert(lease.metadata.size == 1 + sizeof(dmx_slots));
  assert(lease.data[0] == dmx_start_code);
  assert(memcmp(&lease.data[1], dmx_slots, sizeof(dmx_slots)) == 0);
  printf("  ✓ Normal DMX reception unaffected\n");
  
  assert(dmx_rx_pool_release(&ctx.pool, &lease));
  printf("✅ Test passed: Normal DMX still works\n");
}

int main(void) {
  printf("╔════════════════════════════════════════════════════════════╗\n");
  printf("║  UART ISR Type Refinement Tests                           ║\n");
  printf("║  (Critical RDM startcode preservation)                    ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");
  
  test_type_refinement_rdm_startcode_preserved();
  test_normal_dmx_still_works();
  
  printf("\n╔════════════════════════════════════════════════════════════╗\n");
  printf("║  ✅ ALL CRITICAL TESTS PASSED                              ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");
  
  return 0;
}
