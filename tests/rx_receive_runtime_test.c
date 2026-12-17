/* Production io.c and rx_pool.c, with deterministic FreeRTOS/hardware edges.
 * This is not a hardware timing test or a model of actual concurrent cores. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "esp_idf_version.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"

static dmx_driver_t driver;
dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {&driver};
const char *TAG = "rx-runtime";
static struct sem { unsigned count, max; } dm, rd, mixed, request;
static int mutex_depth, guards, leases, task_id, other_task;
static bool mutex_busy, registry_fail, disable_on_take;
static unsigned positive_waits;
static TickType_t ticks;
static int64_t micros;
static int rts;
static void (*on_wait)(void);

TaskHandle_t xTaskGetCurrentTaskHandle(void) { return &task_id; }
void vTaskSetTimeOutState(TimeOut_t *state) { state->dummy = ticks; }
BaseType_t xTaskCheckForTimeOut(TimeOut_t *state, TickType_t *remaining) {
  const TickType_t elapsed = ticks - state->dummy;
  state->dummy = ticks;
  if (*remaining == portMAX_DELAY) return pdFALSE;
  if (elapsed >= *remaining) { *remaining = 0; return pdTRUE; }
  *remaining -= elapsed;
  return pdFALSE;
}
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t mux, TickType_t wait) {
  assert(mux == &mutex_depth);
  (void)wait;
  if (mutex_busy) return pdFALSE;
  ++mutex_depth;
  return pdTRUE;
}
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t mux) {
  assert(mux == &mutex_depth && mutex_depth > 0);
  --mutex_depth;
  return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t handle) {
  struct sem *s = handle;
  assert(s == &dm || s == &rd || s == &mixed || s == &request);
  if (s->count == s->max) return pdFALSE;
  ++s->count;
  return pdTRUE;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t handle, TickType_t wait) {
  struct sem *s = handle;
  assert(s == &dm || s == &rd || s == &mixed || s == &request);
  if (wait > 0) {
    ++positive_waits;
    assert(mutex_depth == 0);
    if (!s->count && on_wait) {
      void (*hook)(void) = on_wait;
      on_wait = NULL;
      hook();
    }
  }
  if (!s->count) { ticks += wait; return pdFALSE; }
  --s->count;
  if (disable_on_take && s == &dm) {
    disable_on_take = false;
    driver.is_enabled = false;
  }
  return pdTRUE;
}
bool dmx_driver_guard_acquire(dmx_port_t p, dmx_driver_guard_t *guard) {
  assert(p == 0);
  guard->driver = &driver;
  guard->port = p;
  ++guards;
  return true;
}
void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  assert(guard->driver == &driver && guards > 0);
  guard->driver = NULL;
  --guards;
}
bool dmx_driver_lease_acquired(dmx_port_t p) {
  assert(p == 0);
  if (registry_fail) return false;
  ++leases;
  return true;
}
void dmx_driver_lease_released(dmx_port_t p) {
  assert(p == 0 && leases > 0);
  --leases;
}
bool dmx_driver_is_installed(dmx_port_t p) { return p == 0; }
bool dmx_driver_is_enabled(dmx_port_t p) { return p == 0 && driver.is_enabled; }
int dmx_uart_get_rts(dmx_port_t p) { assert(p == 0); return rts; }
void dmx_uart_set_rts(dmx_port_t p, int level) { assert(p == 0); rts = level; }
int64_t dmx_timer_get_micros_since_boot(void) { return micros; }
/* This fixture deliberately stores the command class at byte 1, not at
 * the wire offset. Both entry points share that same synthetic decoder.
 * Wire-format validation is covered by the production ISR regression suite. */
bool rdm_read_header_from_data(const uint8_t *data, size_t size,
                               rdm_header_t *header) {
  if (data == NULL || header == NULL || size < 2 || data[0] != RDM_SC) {
    return false;
  }
  memset(header, 0, sizeof(*header));
  header->cc = data[1];
  return true;
}
bool rdm_read_header_with_lease(dmx_port_t p, const dmx_rx_lease_t *lease,
                                rdm_header_t *header) {
  assert(p == 0 && lease && lease->valid);
  return rdm_read_header_from_data(lease->data, lease->metadata.size, header);
}
static void reset(void) {
  assert(!guards && !leases && !mutex_depth);
  memset(&driver, 0, sizeof(driver));
  assert(dmx_rx_pool_init(&driver.rx_pool, 1));
  dm = rd = (struct sem){0, DMX_RX_POOL_BUFFER_COUNT};
  mixed = request = (struct sem){0, 1};
  driver.mux = &mutex_depth;
  driver.rx_dmx_ready = &dm;
  driver.rx_rdm_ready = &rd;
  driver.rx_mixed_ready = &mixed;
  driver.rx_request_ready = &request;
  driver.is_enabled = true;
  mutex_busy = registry_fail = disable_on_take = false;
  ticks = positive_waits = 0;
  micros = 10000;
  rts = 1;
  on_wait = NULL;
}
static void publish(bool is_rdm, size_t size, uint8_t value, bool current) {
  const dmx_rx_frame_kind_t kind = is_rdm ? DMX_RX_FRAME_KIND_RDM : DMX_RX_FRAME_KIND_DMX;
  const uint8_t idx = dmx_rx_pool_reserve_isr(&driver.rx_pool, kind);
  assert(idx != DMX_RX_POOL_INVALID_INDEX && size >= 2);
  dmx_rx_buffer_t *b = &driver.rx_pool.buffers[idx];
  memset(b->data, value, size);
  b->data[0] = is_rdm ? RDM_SC : 0;
  if (is_rdm) b->data[1] = RDM_CC_GET_COMMAND;
  dmx_rx_frame_metadata_t meta = { .size = size, .start_code = b->data[0],
      .error = DMX_OK, .start_observed_us = micros - 1000,
      .completion_observed_us = micros };
  assert(dmx_rx_pool_publish_isr(&driver.rx_pool, idx, &meta));
  if (current) {
    driver.rx_request_sequence = b->metadata.sequence;
    driver.rx_request_observed_us = b->metadata.completion_observed_us;
  }
  assert(xSemaphoreGive(is_rdm ? &rd : &dm));
  (void)xSemaphoreGive(&mixed);
  if (is_rdm) (void)xSemaphoreGive(&request);
}
static void assert_balanced(void) {
  assert(dm.count == driver.rx_pool.dmx_ready.count);
  assert(rd.count == driver.rx_pool.rdm_ready.count);
  assert(!guards && !leases && !mutex_depth);
}
static void test_burst_and_snapshot(void) {
  reset();
  publish(false, 13, 0x11, false);
  publish(false, 513, 0x22, false);
  assert(mixed.count == 1 && dm.count == 2);
  dmx_packet_t packet;
  uint8_t data[513];
  assert(dmx_receive(0, &packet, 20) == 13 && !packet.is_rdm);
  assert(dmx_read(0, data, sizeof(data)) == 13 && data[12] == 0x11);
  assert(dmx_receive(0, &packet, 20) == 513);
  assert(dmx_read(0, data, sizeof(data)) == 513 && data[512] == 0x22);
  assert(!positive_waits);
  publish(false, 24, 0x33, false);
  assert(dmx_read(0, data, sizeof(data)) == 513 && data[512] == 0x22);
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 24);
  assert_balanced();
  puts("PASS: coalesced wake, variable frames, FIFO and stable snapshot");
}
static void test_mixed_priority(void) {
  reset();
  publish(false, 24, 0x33, false);
  publish(true, 26, 0x44, true);
  dmx_packet_t packet;
  assert(dmx_receive(0, &packet, 20) == 26 && packet.is_rdm);
  assert(driver.rx_pending_rdm_valid && driver.rx_pending_rdm_data[2] == 0x44);
  assert(dmx_receive(0, &packet, 20) == 24 && !packet.is_rdm);
  assert(!driver.rx_pending_rdm_valid && !positive_waits);
  assert_balanced();
  puts("PASS: legacy mixed receive prioritizes RDM then drains DMX");
}
static void test_controller_isolation(void) {
  reset();
  publish(false, 200, 0x51, false);
  publish(true, 26, 0x52, true);
  driver.controller_owner = &other_task;
  mutex_busy = true;
  dmx_packet_t packet;
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 200);
  dmx_rx_lease_t lease;
  assert(!dmx_rdm_pool_acquire(0, &lease, 0));
  assert(rd.count == 1 && !positive_waits);
  assert_balanced();
  puts("PASS: ready DMX independent of busy mutex and foreign controller");
}
static void test_registry_and_disable(void) {
  reset();
  publish(false, 13, 0x61, false);
  registry_fail = true;
  dmx_packet_t packet;
  assert(!dmx_receive_dmx(0, &packet, 513, 0));
  assert(dm.count == 0 && driver.rx_pool.dmx_ready.count == 0);
  assert_balanced();
  registry_fail = false;
  publish(false, 13, 0x62, false);
  disable_on_take = true;
  assert(!dmx_receive_dmx(0, &packet, 513, 0));
  assert(dm.count == 1);
  driver.is_enabled = true;
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 13);
  assert_balanced();
  puts("PASS: registry failure drops token; disable restores token");
}
static void test_rdm_burst(void) {
  reset();
  publish(true, 26, 0x71, false);
  publish(true, 26, 0x72, false);
  publish(true, 26, 0x73, true);
  assert(rd.count == 3 && request.count == 1);
  assert(rdm_receive_request(0, 0));
  assert(driver.rx_pending_rdm_valid && driver.rx_pending_rdm_data[2] == 0x73);
  assert(!positive_waits && !rd.count);
  assert_balanced();
  puts("PASS: zero-wait RDM drains stale burst to latest current request");
}
static void publish_on_wait(void) { publish(false, 24, 0x81, false); }
static void test_wakeup(void) {
  reset();
  on_wait = publish_on_wait;
  dmx_packet_t packet;
  assert(dmx_receive(0, &packet, 20) == 24);
  assert(positive_waits == 1 && ticks == 0);
  assert_balanced();
  puts("PASS: publication at wait boundary, no simulated tick delay");
}
/* A binary hint left by a previous direct receive may already be set.
 * The consumer must recheck the queue, then wait for the next publication. */
static void publish_mixed_burst_on_wait(void) {
  publish(false, 13, 0x91, false);
  publish(false, 24, 0x92, false);
}
static void test_mixed_stale_hint_and_burst(void) {
  reset();
  dmx_packet_t packet;
  publish(false, 13, 0x90, false);
  assert(dmx_receive(0, &packet, 20) == 13);
  assert(mixed.count == 1 && dm.count == 0);
  on_wait = publish_mixed_burst_on_wait;
  assert(dmx_receive(0, &packet, 20) == 13);
  assert(dmx_receive(0, &packet, 20) == 24);
  assert(positive_waits == 2 && ticks == 0);
  assert_balanced();
  puts("PASS: stale mixed hint followed by coalesced burst at wait boundary");
}
static void publish_request_burst_on_wait(void) {
  publish(true, 26, 0xa1, false);
  publish(true, 26, 0xa2, false);
  publish(true, 26, 0xa3, true);
}
static void test_request_stale_hint_and_burst(void) {
  reset();
  publish(true, 26, 0xa0, true);
  assert(rdm_receive_request(0, 0));
  assert(request.count == 1 && rd.count == 0);
  on_wait = publish_request_burst_on_wait;
  assert(rdm_receive_request(0, 20));
  assert(driver.rx_pending_rdm_valid && driver.rx_pending_rdm_data[2] == 0xa3);
  assert(positive_waits == 2 && ticks == 0 && rd.count == 0);
  assert_balanced();
  puts("PASS: stale RDM hint, coalesced request burst and queue-first drain");
}

static void test_stress(void) {
  reset();
  dmx_packet_t packet;
  for (unsigned i = 0; i < 10000; ++i) {
    const uint8_t value = (uint8_t)i;
    publish(false, 13 + i % 501, value, false);
    publish(true, 26, value, true);
    assert(dmx_receive_dmx(0, &packet, 513, 0) == 13 + i % 501);
    assert(rdm_receive_request(0, 0));
    assert(driver.rx_pending_rdm_data[2] == value);
    assert_balanced();
  }
  assert(!positive_waits && !dm.count && !rd.count);
  puts("PASS: 10000 mixed bursts, no simulated tick delay or token/lease leakage");
}
static void test_idle_timeout(void) {
  reset();
  dmx_packet_t packet;
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
  assert(!positive_waits && !ticks);
  assert(dmx_receive(0, &packet, 20) == 0);
  assert(positive_waits == 1 && ticks == 20);
  assert_balanced();
  puts("PASS: zero-wait is nonblocking; empty mixed receive respects timeout");
}
int main(void) {
  test_burst_and_snapshot();
  test_mixed_priority();
  test_controller_isolation();
  test_registry_and_disable();
  test_wakeup();
  test_rdm_burst();
  test_idle_timeout();
  test_mixed_stale_hint_and_burst();
  test_request_stale_hint_and_burst();
  test_stress();
  return 0;
}
