#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "dmx/rx_pool.h"

/* Host-only test: Verifies that UART ISR frame handling preserves first bytes
 * and startcode by reserving pool buffers immediately after BREAK detection.
 */

#define DMX_OK 0

typedef struct {
  dmx_rx_pool_t pool;
  uint8_t fallback_buffer[513];
  int fallback_head;
  uint8_t active_index;
  uint8_t progress;
  uint8_t last_progress;
} mock_isr_context_t;

#define DMX_PROGRESS_IN_BREAK  1
#define DMX_PROGRESS_IN_DATA   2
#define DMX_PROGRESS_COMPLETE  3

static void simulate_break_detection(mock_isr_context_t *ctx) {
  printf("  BREAK detected\n");
  
  /* Simulate ISR BREAK handling: reserve buffer immediately */
  ctx->fallback_head = 0;
  ctx->last_progress = ctx->progress;
  ctx->progress = DMX_PROGRESS_IN_BREAK;
  
  /* Reserve pool buffer for new frame (MUST happen before data arrives) */
  ctx->active_index = dmx_rx_pool_reserve_isr(&ctx->pool, DMX_RX_FRAME_KIND_DMX);
  if (ctx->active_index == DMX_RX_POOL_INVALID_INDEX) {
    printf("  ERROR: Failed to reserve buffer after BREAK\n");
    return;
  }
  printf("  ✓ Reserved buffer index %d immediately\n", ctx->active_index);
}

static void simulate_data_received(mock_isr_context_t *ctx, const uint8_t *data,
                                   size_t len) {
  printf("  Data received: %zu bytes\n", len);
  
  /* Simulate ISR data handling */
  if (ctx->progress == DMX_PROGRESS_IN_BREAK ||
      ctx->progress == DMX_PROGRESS_IN_DATA) {
    if (ctx->progress == DMX_PROGRESS_IN_BREAK) {
      ctx->progress = DMX_PROGRESS_IN_DATA;
      printf("    Transitioning to IN_DATA\n");
    }
    
    /* Copy to fallback buffer */
    if (ctx->fallback_head + len <= 513) {
      memcpy(&ctx->fallback_buffer[ctx->fallback_head], data, len);
      
      /* Copy to pool buffer if reserved */
      if (ctx->active_index != DMX_RX_POOL_INVALID_INDEX) {
        uint8_t *pool_buf = ctx->pool.buffers[ctx->active_index].data;
        memcpy(&pool_buf[ctx->fallback_head], data, len);
        printf("    ✓ Copied %zu bytes to both fallback and pool buffer at offset %d\n",
               len, ctx->fallback_head);
      }
      
      ctx->fallback_head += len;
    }
  }
}

static bool simulate_dmx_completion_and_publish(mock_isr_context_t *ctx,
                                                 uint8_t start_code) {
  if (ctx->progress != DMX_PROGRESS_IN_DATA) {
    return false;
  }
  
  printf("  Publishing completed DMX frame\n");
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

static void test_first_bytes_preserved_after_break(void) {
  printf("\n=== Test: First bytes preserved after BREAK ===\n");
  
  mock_isr_context_t ctx = {0};
  uint8_t frame_data[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05};
  
  assert(dmx_rx_pool_init(&ctx.pool, 1));
  
  /* Simulate BREAK detection */
  simulate_break_detection(&ctx);
  assert(ctx.active_index != DMX_RX_POOL_INVALID_INDEX);
  
  /* Simulate first bytes arriving immediately after BREAK */
  simulate_data_received(&ctx, frame_data, sizeof(frame_data));
  
  /* Verify data in pool buffer (simulating ISR copies to both buffers) */
  uint8_t *pool_buf = ctx.pool.buffers[ctx.active_index].data;
  assert(memcmp(pool_buf, frame_data, sizeof(frame_data)) == 0);
  printf("  ✓ First bytes correctly copied to pool buffer\n");
  
  /* Verify startcode (first byte) is preserved */
  assert(pool_buf[0] == 0x00);
  printf("  ✓ Startcode (0x00) preserved at offset 0\n");
  
  printf("✅ Test passed: First bytes preserved after BREAK\n");
}

static void test_complete_dmx_frame_lifecycle(void) {
  printf("\n=== Test: Complete DMX frame lifecycle ===\n");
  
  mock_isr_context_t ctx = {0};
  uint8_t start_code = 0x00;
  uint8_t slots[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
  
  assert(dmx_rx_pool_init(&ctx.pool, 2));
  
  /* BREAK detected */
  simulate_break_detection(&ctx);
  assert(ctx.active_index != DMX_RX_POOL_INVALID_INDEX);
  
  /* Startcode arrives */
  simulate_data_received(&ctx, &start_code, 1);
  
  /* Slots arrive */
  simulate_data_received(&ctx, slots, sizeof(slots));
  
  /* Frame complete (BREAK detected again) - publish */
  assert(simulate_dmx_completion_and_publish(&ctx, start_code));
  
  /* Acquire the frame */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_DMX, &lease));
  
  /* Verify frame content */
  assert(lease.metadata.size == 1 + sizeof(slots));  // startcode + slots
  assert(lease.metadata.start_code == start_code);
  printf("  ✓ Frame acquired with correct size (%zu bytes) and startcode\n",
         lease.metadata.size);
  
  /* Verify data integrity */
  assert(lease.data[0] == start_code);
  assert(memcmp(&lease.data[1], slots, sizeof(slots)) == 0);
  printf("  ✓ Frame data integrity verified\n");
  
  /* Release */
  assert(dmx_rx_pool_release(&ctx.pool, &lease));
  
  printf("✅ Test passed: Complete DMX frame lifecycle preserved\n");
}

static void test_buffer_reuse_across_frames(void) {
  printf("\n=== Test: Buffer reuse across variable-length frames ===\n");
  
  mock_isr_context_t ctx = {0};
  uint8_t start_code = 0x00;
  size_t frame_sizes[] = {25, 100, 50};
  
  assert(dmx_rx_pool_init(&ctx.pool, 3));
  
  for (size_t frame_num = 0; frame_num < 3; frame_num++) {
    printf("Frame %zu: %zu bytes\n", frame_num + 1, frame_sizes[frame_num]);
    
    /* BREAK detected - reserve buffer */
    simulate_break_detection(&ctx);
    uint8_t frame_index = ctx.active_index;
    
    /* Send frame data (startcode + slots) */
    for (size_t slot = 0; slot < frame_sizes[frame_num]; slot++) {
      uint8_t byte_data[] = {start_code + slot};
      simulate_data_received(&ctx, byte_data, 1);
    }
    
    /* Complete frame */
    assert(simulate_dmx_completion_and_publish(&ctx, start_code));
    
    /* Acquire, verify, and release */
    dmx_rx_lease_t lease;
    assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_DMX, &lease));
    assert(lease.metadata.size == frame_sizes[frame_num]);

    for (size_t i = 0; i < frame_sizes[frame_num]; i++) {
      assert(lease.data[i] == (uint8_t)(start_code + i));
    }

    assert(lease.data[0] == start_code);
    assert(lease.data[frame_sizes[frame_num] - 1] ==
           (uint8_t)(start_code + frame_sizes[frame_num] - 1));

    printf("  ✓ Frame %zu acquired with size %zu and intact data\n",
           frame_num + 1, lease.metadata.size);
    assert(dmx_rx_pool_release(&ctx.pool, &lease));
  }
  
  printf("✅ Test passed: Buffer reuse preserves integrity across frames\n");
}

static void test_no_data_loss_in_pool_buffer(void) {
  printf("\n=== Test: No data loss between ISR and task context ===\n");
  
  mock_isr_context_t ctx = {0};
  uint8_t start_code = 0x00;
  uint8_t test_pattern[] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
  
  assert(dmx_rx_pool_init(&ctx.pool, 1));
  
  /* ISR simulation: BREAK + data + publish */
  simulate_break_detection(&ctx);
  simulate_data_received(&ctx, test_pattern, sizeof(test_pattern));
  assert(simulate_dmx_completion_and_publish(&ctx, start_code));
  
  /* Task context: acquire and verify exact bytes */
  dmx_rx_lease_t lease;
  assert(dmx_rx_pool_acquire(&ctx.pool, DMX_RX_FRAME_KIND_DMX, &lease));
  
  for (size_t i = 0; i < sizeof(test_pattern); i++) {
    if (lease.data[i] != test_pattern[i]) {
      printf("  ERROR: Byte mismatch at index %zu: expected 0x%02x, got 0x%02x\n",
             i, test_pattern[i], lease.data[i]);
      assert(false);
    }
  }
  printf("  ✓ All %zu bytes match exactly\n", sizeof(test_pattern));
  
  assert(dmx_rx_pool_release(&ctx.pool, &lease));
  printf("✅ Test passed: No data loss between ISR and task\n");
}

int main(void) {
  printf("╔════════════════════════════════════════════════════════════╗\n");
  printf("║  UART ISR First-Bytes Preservation Tests                  ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");
  
  test_first_bytes_preserved_after_break();
  test_complete_dmx_frame_lifecycle();
  test_buffer_reuse_across_frames();
  test_no_data_loss_in_pool_buffer();
  
  printf("\n╔════════════════════════════════════════════════════════════╗\n");
  printf("║  ✅ ALL TESTS PASSED                                       ║\n");
  printf("╚════════════════════════════════════════════════════════════╝\n");
  
  return 0;
}
