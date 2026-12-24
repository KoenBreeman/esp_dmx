#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#define DMX_TEST_RX_INSTALL 1
#define main semaphore_cases
#include "driver_semaphore_allocation_test.c"
#undef main

static pthread_barrier_t barrier;
static uint8_t output[513];
static unsigned stage;
static bool replay;
static size_t snapshot_bytes;
static void pause_at(unsigned point) {
  if (stage == point) {
    pthread_barrier_wait(&barrier);
    pthread_barrier_wait(&barrier);
  }
}
void *__real_memcpy(void *, const void *, size_t);
void *__wrap_memcpy(void *dst, const void *src, size_t n) {
  if (dmx_driver[0] && dst == dmx_driver[0]->rx_snapshot_data) snapshot_bytes += n;
  if (dst == output) pause_at(2);
  void *result = __real_memcpy(dst, src, n);
  if (dst == output) pause_at(3);
  return result;
}
BaseType_t __real_xSemaphoreTake(SemaphoreHandle_t, TickType_t);
BaseType_t __wrap_xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait) {
  if (sem == dmx_driver[0]->rx_dmx_ready) pause_at(1);
  BaseType_t taken = __real_xSemaphoreTake(sem, wait);
  if (!replay && taken && sem == dmx_driver[0]->rx_dmx_ready) pause_at(5);
  return taken;
}
void __real_dmx_driver_lease_released(dmx_port_t);
void __wrap_dmx_driver_lease_released(dmx_port_t p) {
  pause_at(4);
  __real_dmx_driver_lease_released(p);
}
bool dmx_timer_stop(dmx_port_t p) { (void)p; return true; }
int dmx_uart_get_rts(dmx_port_t p) { (void)p; return 1; }
void dmx_uart_disable_interrupt(dmx_port_t p, int m) { (void)p; (void)m; }
void dmx_uart_clear_interrupt(dmx_port_t p, int m) { (void)p; (void)m; }
void dmx_uart_rxfifo_reset(dmx_port_t p) { (void)p; }
void dmx_uart_txfifo_reset(dmx_port_t p) { (void)p; }
static void *receive(void *unused) {
  (void)unused;
  dmx_packet_t packet;
  if (stage == 5) {
    assert(dmx_receive_dmx_into(0, output, sizeof output, 0, &packet, 1) == DMX_RX_EMPTY);
    assert(output[512] == 19);
    return NULL;
  }
  assert(dmx_receive_dmx_into(0, output, sizeof output, 0, &packet, 1) == DMX_RX_COPIED);
  assert(packet.size == sizeof output && output[512] == 71);
  return NULL;
}
static void publish(dmx_rx_pool_t *pool) {
  uint8_t i = dmx_rx_pool_reserve_isr(pool, DMX_RX_FRAME_KIND_DMX);
  assert(i != DMX_RX_POOL_INVALID_INDEX);
  memset(pool->buffers[i].data, 71, sizeof output);
  pool->buffers[i].data[0] = 0;
  dmx_rx_frame_metadata_t meta = {.size = sizeof output, .error = DMX_OK};
  assert(dmx_rx_pool_publish_isr(pool, i, &meta));
}
int main(void) {
  assert(!pthread_barrier_init(&barrier, NULL, 2));
  for (stage = 1; stage <= 5; ++stage) {
    dmx_config_t cfg = {.rx_dmx_only = stage == 3};
    allocation_attempts = allocated_mask = deleted_mask = 0;
    assert(dmx_driver_install(0, &cfg, NULL, 0));
    dmx_rx_pool_t *pool = &dmx_driver[0]->rx_pool;
    publish(pool);
    snapshot_bytes = 0;
    output[512] = 19;
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, receive, NULL));
    pthread_barrier_wait(&barrier);
    assert(!dmx_driver_delete(0));
    // Before publication readers still see the initial empty snapshot.
    assert(dmx_read_slot(0, 512) == (stage == 4 ? 71 : -1));
    assert(dmx_driver_disable(0));
    assert(!dmx_driver_delete(0));
    if (stage != 5) assert(dmx_driver_enable(0));
    if (stage == 2 || stage == 3) {
      for (unsigned n = 1; n < DMX_RX_POOL_BUFFER_COUNT - (unsigned)!pool->dmx_only; ++n) publish(pool);
      const uint64_t before = pool->dropped_dmx;
      assert(dmx_rx_pool_reserve_isr(pool, DMX_RX_FRAME_KIND_DMX) == DMX_RX_POOL_INVALID_INDEX);
      assert(pool->dropped_dmx == before + 1);
    }
    pthread_barrier_wait(&barrier);
    assert(!pthread_join(thread, NULL));
    if (stage == 5) {
      assert(!snapshot_bytes && dmx_driver_enable(0));
      replay = true;
      dmx_packet_t packet;
      assert(dmx_receive_dmx_into(0, output, sizeof output, 0, &packet, 0) == DMX_RX_COPIED);
    }
    assert(snapshot_bytes == 513 && dmx_read_slot(0, 512) == 71);
    assert(dmx_driver_delete(0));
    printf("PASS stage %u snapshot bytes %zu\n", stage, snapshot_bytes);
  }
  pthread_barrier_destroy(&barrier);
  return 0;
}
