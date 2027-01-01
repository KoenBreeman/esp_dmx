#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "sdkconfig.h"
#include "dmx/rx_pool.h"
#include "dmx/include/service.h"
#include "rdm/responder.h"

/* Keep the actual driver, UART ISR and responder in the final ELF without
 * installing a driver or touching hardware in this build-only probe. */
static bool (*volatile install_probe)(dmx_port_t, const dmx_config_t *,
                                      const dmx_personality_t *, int) =
    dmx_driver_install;
static bool (*volatile index_probe)(dmx_port_t, size_t) =
    dmx_sub_device_set_index_capacity;
static bool (*volatile send_probe)(dmx_port_t) = rdm_send_response;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
static bool (*volatile pop_probe)(dmx_port_t, rdm_response_trace_t *,
                                  uint32_t *) = rdm_response_trace_pop;
#endif

/* Read from the linked ELF so the sizes use the target ABI. */
const uint32_t dmx_ci_layout[] = {
    CONFIG_DMX_RDM_TRACE_DEPTH, sizeof(dmx_driver_t),
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
    sizeof(rdm_response_trace_t), sizeof(((dmx_driver_t *)0)->trace),
#else
    0, 0,
#endif
};

/* Helper to create valid DMX metadata for testing. */
static dmx_rx_frame_metadata_t dmx_metadata(size_t size) {
  return (dmx_rx_frame_metadata_t){
      .size = size,
      .start_code = 0x00,  /* DMX start code */
      .error = 0,
      .sequence = 0,
      .dropped_before = 0,
  };
}

/* Helper to create valid RDM metadata for testing. */
static dmx_rx_frame_metadata_t rdm_metadata(void) {
  return (dmx_rx_frame_metadata_t){
      .size = 26,
      .start_code = 0xcc,  /* RDM start code */
      .error = 0,
      .sequence = 0,
      .dropped_before = 0,
  };
}

void app_main(void) {
  (void)install_probe;
  (void)index_probe;
  (void)send_probe;
#if CONFIG_DMX_RDM_TRACE_DEPTH > 0
  (void)pop_probe;
#endif
  const volatile uint32_t *layout = dmx_ci_layout;
  printf("Trace depth %" PRIu32 ", driver bytes %" PRIu32 "\n",
         layout[0], layout[1]);
  printf("Testing RX Pool ISR functions in ESP-IDF build context...\n");

  /* Initialize a pool with epoch 0 for the test application. */
  dmx_rx_pool_t pool;
  if (!dmx_rx_pool_init(&pool, 0)) {
    printf("ERROR: dmx_rx_pool_init failed\n");
    return;
  }
  printf("Pool initialized successfully\n");

  /* Test 1: dmx_rx_pool_reserve_isr with DMX kind.
   * In a real ISR, the caller would hold portMUX via taskENTER_CRITICAL_ISR().
   * Here we call the ISR function directly since we're in task context.
   */
  uint8_t dmx_index = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  if (dmx_index == DMX_RX_POOL_INVALID_INDEX) {
    printf("ERROR: dmx_rx_pool_reserve_isr failed for DMX\n");
    return;
  }
  printf("Reserved DMX buffer at index %d\n", dmx_index);
  if (pool.buffers[dmx_index].state != DMX_RX_BUFFER_ACTIVE) {
    printf("ERROR: DMX buffer state is not ACTIVE after reserve\n");
    return;
  }

  /* Test 2: dmx_rx_pool_reserve_isr with RDM kind.
   * RDM prefers buffer 0.
   */
  uint8_t rdm_index = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_RDM);
  if (rdm_index == DMX_RX_POOL_INVALID_INDEX) {
    printf("ERROR: dmx_rx_pool_reserve_isr failed for RDM\n");
    return;
  }
  printf("Reserved RDM buffer at index %d\n", rdm_index);
  if (pool.buffers[rdm_index].state != DMX_RX_BUFFER_ACTIVE) {
    printf("ERROR: RDM buffer state is not ACTIVE after reserve\n");
    return;
  }

  /* Test 3: dmx_rx_pool_publish_isr with valid DMX metadata.
   * Transition the first reserved buffer to READY state.
   */
  dmx_rx_frame_metadata_t dmx_info = dmx_metadata(65);
  if (!dmx_rx_pool_publish_isr(&pool, dmx_index, &dmx_info)) {
    printf("ERROR: dmx_rx_pool_publish_isr failed for DMX index %d\n",
           dmx_index);
    return;
  }
  printf("Published DMX buffer at index %d\n", dmx_index);
  if (pool.buffers[dmx_index].state != DMX_RX_BUFFER_READY) {
    printf("ERROR: DMX buffer state is not READY after publish\n");
    return;
  }

  /* Test 4: dmx_rx_pool_publish_isr with valid RDM metadata.
   * Transition the second reserved buffer to READY state.
   */
  dmx_rx_frame_metadata_t rdm_info = rdm_metadata();
  if (!dmx_rx_pool_publish_isr(&pool, rdm_index, &rdm_info)) {
    printf("ERROR: dmx_rx_pool_publish_isr failed for RDM index %d\n",
           rdm_index);
    return;
  }
  printf("Published RDM buffer at index %d\n", rdm_index);
  if (pool.buffers[rdm_index].state != DMX_RX_BUFFER_READY) {
    printf("ERROR: RDM buffer state is not READY after publish\n");
    return;
  }

  /* Test 5: Reserve another buffer for abort testing. */
  uint8_t abort_index = dmx_rx_pool_reserve_isr(&pool, DMX_RX_FRAME_KIND_DMX);
  if (abort_index == DMX_RX_POOL_INVALID_INDEX) {
    printf("ERROR: dmx_rx_pool_reserve_isr failed for abort test\n");
    return;
  }
  printf("Reserved buffer at index %d for abort test\n", abort_index);
  if (pool.buffers[abort_index].state != DMX_RX_BUFFER_ACTIVE) {
    printf("ERROR: Buffer state is not ACTIVE after reserve for abort test\n");
    return;
  }

  /* Test 6: dmx_rx_pool_abort_active_isr to discard the active buffer.
   * This transitions the buffer from ACTIVE to FREE.
   */
  if (!dmx_rx_pool_abort_active_isr(&pool, abort_index)) {
    printf("ERROR: dmx_rx_pool_abort_active_isr failed for index %d\n",
           abort_index);
    return;
  }
  printf("Aborted buffer at index %d\n", abort_index);
  if (pool.buffers[abort_index].state != DMX_RX_BUFFER_FREE) {
    printf("ERROR: Buffer state is not FREE after abort\n");
    return;
  }

  printf("\nAll ISR function tests passed successfully!\n");
  printf("DMX dropped: %" PRIu32 ", RDM dropped: %" PRIu32 ", Total dropped: %" PRIu32 "\n",
         pool.dropped_dmx, pool.dropped_rdm, pool.dropped_total);
}
