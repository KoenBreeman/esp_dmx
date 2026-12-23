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
static unsigned positive_waits, mutex_attempts;
static void (*on_mutex_acquired)(void);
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
  ++mutex_attempts;
  if (mutex_busy) return pdFALSE;
  ++mutex_depth;
  if (on_mutex_acquired) {
    void (*hook)(void) = on_mutex_acquired;
    on_mutex_acquired = NULL;
    hook();
  }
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
  if (disable_on_take && (s == &dm || s == &rd)) {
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
  ticks = positive_waits = mutex_attempts = 0;
  on_mutex_acquired = NULL;
  micros = 10000;
  rts = 1;
  on_wait = NULL;
}
static void publish(bool is_rdm, size_t size, uint8_t value, bool current) {
  const dmx_rx_frame_kind_t kind = is_rdm ? DMX_RX_FRAME_KIND_RDM : DMX_RX_FRAME_KIND_DMX;
  const uint8_t idx = dmx_rx_pool_reserve_isr(&driver.rx_pool, kind);
  assert(idx != DMX_RX_POOL_INVALID_INDEX && size >= (is_rdm ? 2u : 1u));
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
/* Deterministic state changes at the probe/take boundary, not real cores. */
static void turnaround_becomes_rx(void) { rts = 1; }
static void turnaround_starts_tx(void) { driver.dmx.status = DMX_STATUS_SENDING; }
static void turnaround_claims_controller(void) { driver.controller_owner = &other_task; }
static void turnaround_claims_discovery(void) { driver.discovery_owner = &other_task; }
static void turnaround_disables(void) { driver.is_enabled = false; }

static void test_empty_dmx_turnaround_gate(void) {
  dmx_packet_t packet;
  reset();
  driver.dmx.head = 24;
  driver.dmx.progress = DMX_PROGRESS_IN_DATA;
  for (unsigned i = 0; i < 1000; ++i) {
    assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
  }
  assert(mutex_attempts == 0 && !positive_waits && !ticks);
  assert(driver.dmx.head == 24 && driver.dmx.progress == DMX_PROGRESS_IN_DATA);
  assert(rts == 1);
  /* A pending RDM request must survive an empty DMX poll. */
  publish(true, 26, 0x71, true);
  assert(rdm_receive_request(0, 0));
  const uint64_t sequence = driver.rx_pending_rdm_lease.metadata.sequence;
  mutex_attempts = 0;
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
  assert(mutex_attempts == 0 && driver.rx_pending_rdm_valid);
  assert(driver.rx_pending_rdm_lease.metadata.sequence == sequence);
  assert_balanced();

  /* A physical TX-to-RX transition still needs both locks. */
  reset();
  rts = 0;
  driver.dmx.status = DMX_STATUS_IDLE;
  driver.dmx.head = 24;
  driver.dmx.progress = DMX_PROGRESS_COMPLETE;
  driver.rx_dmx_at_capacity = true;
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
  assert(mutex_attempts == 1 && rts == 1);
  assert(!driver.rx_dmx_at_capacity && driver.dmx.progress == DMX_PROGRESS_STALE);
  assert(driver.dmx.head == DMX_HEAD_WAITING_FOR_BREAK);
  assert_balanced();

  /* No turnaround or mutex attempt when ownership or active TX forbids it. */
  for (unsigned mode = 0; mode < 3; ++mode) {
    reset();
    rts = 0;
    driver.dmx.status = DMX_STATUS_IDLE;
    if (mode == 0) driver.controller_owner = &other_task;
    if (mode == 1) driver.discovery_owner = &other_task;
    if (mode == 2) driver.dmx.status = DMX_STATUS_SENDING;
    assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
    assert(mutex_attempts == 0 && rts == 0);
    assert_balanced();
  }

  /* A failed mutex take must not change direction; next poll can retry. */
  reset();
  rts = 0;
  driver.dmx.status = DMX_STATUS_IDLE;
  mutex_busy = true;
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
  assert(mutex_attempts == 1 && rts == 0);
  mutex_busy = false;
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
  assert(mutex_attempts == 2 && rts == 1);
  assert_balanced();

  /* Revalidation after acquisition is mandatory. Inject each change after
   * the initial probe and before the production code's second check. */
  void (*const changes[])(void) = {
      turnaround_becomes_rx, turnaround_starts_tx, turnaround_claims_controller,
      turnaround_claims_discovery, turnaround_disables};
  for (unsigned i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i) {
    reset();
    rts = 0;
    driver.dmx.status = DMX_STATUS_IDLE;
    driver.dmx.head = 24;
    driver.dmx.progress = DMX_PROGRESS_COMPLETE;
    driver.rx_dmx_at_capacity = true;
    on_mutex_acquired = changes[i];
    assert(dmx_receive_dmx(0, &packet, 513, 0) == 0);
    assert(mutex_attempts == 1 && on_mutex_acquired == NULL);
    assert(rts == (i == 0 ? 1 : 0));
    assert(driver.dmx.head == 24 && driver.dmx.progress == DMX_PROGRESS_COMPLETE);
    assert(driver.rx_dmx_at_capacity);
    assert_balanced();
  }

  /* Blocking DMX receive still respects one timeout budget. */
  reset();
  assert(dmx_receive_dmx(0, &packet, 513, 1) == 0);
  assert(ticks == 1 && positive_waits == 1 && mutex_attempts == 0);
  assert_balanced();
  puts("PASS: empty DMX poll avoids bus mutex; turnaround revalidates ownership and direction");
}

/* Defensive fault injection at the exact token/acquire boundary. Real
 * disable is serialized by driver.c; these are not real multicore schedules. */
static void test_rdm_token_recovery(void) {
  for (unsigned owner = 0; owner < 2; ++owner) {
    reset();
    if (owner) driver.controller_owner = xTaskGetCurrentTaskHandle();
    publish(true, 26, 0x71, true);
    dmx_rx_lease_t l;
    disable_on_take = true;
    assert(!dmx_rdm_pool_acquire(0, &l, 0));
    assert(!driver.is_enabled && !disable_on_take && !l.valid);
    assert(rd.count == 1 && driver.rx_pool.rdm_ready.count == 1);
    assert_balanced();
    driver.is_enabled = true;
    assert(dmx_rdm_pool_acquire(0, &l, 0));
    assert(l.metadata.size == 26 && l.data[2] == 0x71);
    assert(dmx_pool_release_lease(0, &l));
    assert(!rd.count && !driver.rx_pool.rdm_ready.count);
    assert_balanced();

    publish(true, 26, 0x72, true);
    registry_fail = true;
    assert(!dmx_rdm_pool_acquire(0, &l, 0));
    assert(!l.valid && !rd.count && !driver.rx_pool.rdm_ready.count);
    assert_balanced();
    registry_fail = false;
    publish(true, 26, 0x73, true);
    assert(dmx_rdm_pool_acquire(0, &l, 0));
    assert(l.data[2] == 0x73 && dmx_pool_release_lease(0, &l));
    assert_balanced();
  }
  /* A deliberately inconsistent token without a READY frame must not be
   * recycled indefinitely. A subsequent real publication still works. */
  reset();
  assert(xSemaphoreGive(&rd));
  dmx_rx_lease_t l;
  assert(!dmx_rdm_pool_acquire(0, &l, 0));
  assert(!rd.count && !l.valid);
  assert_balanced();
  publish(true, 26, 0x74, true);
  assert(dmx_rdm_pool_acquire(0, &l, 0));
  assert(l.data[2] == 0x74 && dmx_pool_release_lease(0, &l));
  assert_balanced();
  puts("PASS: RDM token restoration, registry-failure and stale-token recovery");
}

static void test_into(void) {
  reset();
  uint8_t out[515];
  dmx_packet_t packet;
  memset(out, 0x5a, sizeof(out));
  assert(dmx_receive_dmx_into(0, out, 1, 0, &packet, 0) == DMX_RX_EMPTY);
  assert(!mutex_attempts);
  publish(false, 25, 1, false);
  assert(dmx_receive_dmx(0, &packet, 513, 0) == 25);
  publish(false, 513, 2, false);
  assert(dmx_receive_dmx_into(0, out, 0, 0, &packet, 0) == DMX_RX_FAILED);
  assert(dmx_receive_dmx_into(0, out, 2, 256, &packet, 0) == DMX_RX_FAILED);
  assert(dm.count == 1 && dmx_read(0, out, 1) == 1);
  out[0] = 0xa5;
  disable_on_take = true;
  for (int i = 0; i < 3; ++i) {
    assert(dmx_receive_dmx_into(0, out, 1, 0, &packet, 0) == DMX_RX_EMPTY);
    assert(dm.count == 1 && out[0] == 0xa5);
  }
  driver.is_enabled = true;
  assert(dmx_receive_dmx_into(0, out + 1, 2, 0, &packet, 0) == DMX_RX_COPIED);
  assert(packet.size == 513 && out[2] == 2 && out[3] == 0x5a);
  uint8_t snapshot[513];
  assert(dmx_read(0, snapshot, sizeof(snapshot)) == 513 && snapshot[512] == 2);
  assert(dmx_read_slot(0, 512) == 2);
  publish(true, 26, 0x77, true);
  const size_t sizes[] = {513, 512, 25, 2, 1, 1};
  for (size_t i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i) {
    publish(false, sizes[i], 11 + i, false);
    assert(dmx_receive_dmx_into(0, out + 1, SIZE_MAX, 0, &packet, 0) == DMX_RX_COPIED);
    assert((size_t)packet.size == sizes[i] && out[513] == 11 && out[514] == 0x5a);
    assert(dmx_read(0, snapshot, sizeof(snapshot)) == sizes[i]);
    assert(dmx_read_slot(0, sizes[i]) == -1);
    assert(!memcmp(snapshot, out + 1, sizes[i]));
    assert_balanced();
  }
  assert(rd.count == 1);
  publish(false, 2, 55, false);
  assert(dmx_receive_dmx_into(0, out + 1, 2, 1, &packet, 0) == DMX_RX_REJECTED);
  assert(packet.err == DMX_OK && out[2] == 14);
  assert(dmx_read_offset(0, 1, snapshot, 512) == 1 && snapshot[0] == 55);
  publish(false, 2, 56, false);
  driver.rx_pool.buffers[driver.rx_pool.dmx_ready.indices[driver.rx_pool.dmx_ready.head]].metadata.error = DMX_ERR_TIMEOUT;
  assert(dmx_receive_dmx_into(0, out + 1, 2, 0, &packet, 0) == DMX_RX_REJECTED);
  assert(packet.err == DMX_ERR_TIMEOUT && out[2] == 14);
  assert(dmx_read(0, snapshot, 513) == 2 && snapshot[1] == 56);
  assert(dmx_receive_dmx_into(0, out, 513, 0, &packet, 0) == DMX_RX_EMPTY);
  assert(dmx_read_slot(0, 1) == 56);
  dmx_rx_lease_t rdm = {0};
  assert(dmx_rdm_pool_acquire(0, &rdm, 0) && rdm.data[2] == 0x77);
  assert(dmx_pool_release_lease(0, &rdm) && dmx_read_slot(0, 1) == 56);
  publish(false, 2, 57, false);
  assert(dmx_receive_dmx(0, &packet, 2, 0) == 2 && dmx_read(0, out, 2) == 2 && out[1] == 57);
  assert_balanced();
}

int main(void) {
  test_into();
  test_rdm_token_recovery();
  test_empty_dmx_turnaround_gate();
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
