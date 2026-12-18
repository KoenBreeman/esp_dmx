/* Production registry, two independent host ports, deterministic allocation failure. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdlib.h>
#include "dmx/include/service.h"

dmx_driver_t *dmx_driver[DMX_NUM_MAX];
static unsigned guards;
static bool fail_alloc;

bool dmx_driver_is_accessible(dmx_port_t port) {
  return port < DMX_NUM_MAX && dmx_driver[port] != NULL;
}
bool dmx_driver_guard_acquire(dmx_port_t port, dmx_driver_guard_t *guard) {
  if (!dmx_driver_is_accessible(port)) return false;
  guard->driver = dmx_driver[port];
  guard->port = port;
  ++guards;
  return true;
}
void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  if (guard->driver) {
    assert(guards);
    --guards;
    guard->driver = NULL;
  }
}
static void *test_calloc(size_t count, size_t size) {
  return fail_alloc ? NULL : calloc(count, size);
}
/* Match the host semaphore mock (int ticks) and discard ESP logging. */
#undef portMAX_DELAY
#define portMAX_DELAY (-1)
#undef DMX_ERR
#define DMX_ERR(...) ((void)0)
#define calloc test_calloc
#include "../src/dmx/service.c"
#undef calloc

static void verify(unsigned port) {
  dmx_driver_t *d = dmx_driver[port];
  dmx_device_t *p = &d->device.root;
  for (unsigned i = 0; i < RDM_SUB_DEVICE_MAX; ++i) {
    dmx_device_t *expected = p && p->num == i ? p : NULL;
    assert(dmx_device_get(port, i) == expected);
    if (expected) p = p->next;
  }
  assert(!p && !guards);
}

int main(void) {
  dmx_driver_t a = {0}, b = {0};
  assert(!dmx_sub_device_set_index_capacity(0, 4));
  dmx_driver[0] = &a;
  dmx_driver[1] = &b;
  b.mux = (SemaphoreHandle_t)&b;
  assert(!dmx_sub_device_set_index_capacity(0, 4));  /* No mutex. */
  a.mux = (SemaphoreHandle_t)&a;
  assert(!dmx_sub_device_set_index_capacity(DMX_NUM_MAX, 1));
  assert(!dmx_sub_device_set_index_capacity(0, RDM_SUB_DEVICE_MAX));
  assert(!dmx_sub_device_set_index_capacity(0, SIZE_MAX));
  assert(dmx_device_add(0, 512));
  assert(dmx_device_add(0, 1));
  fail_alloc = true;
  assert(!dmx_sub_device_set_index_capacity(0, 512));
  assert(!a.device.index && !a.device.index_capacity);
  verify(0);
  fail_alloc = false;
  assert(dmx_sub_device_set_index_capacity(0, 104));
  assert(dmx_sub_device_set_index_capacity(1, 512));
  assert(dmx_device_add(1, 1));
  assert(dmx_device_add(1, 512));
  assert(dmx_device_get(0, 1) != dmx_device_get(1, 1));
  assert(dmx_parameter_add(0, 104, 0x8001, DMX_PARAMETER_TYPE_NULL, NULL, 0));
  assert(dmx_parameter_get_entry(0, 104, 0x8001));
  assert(dmx_device_add(0, 105));
  assert(!dmx_device_add(0, 104));
  verify(0);
  verify(1);
  dmx_device_t **original = a.device.index;
  fail_alloc = true;
  assert(dmx_sub_device_set_index_capacity(0, 104));
  assert(!dmx_sub_device_set_index_capacity(0, 512));
  assert(!dmx_device_add(0, 42));
  assert(a.device.index == original && a.device.index_capacity == 104);
  fail_alloc = false;
  verify(0);
  assert(dmx_sub_device_set_index_capacity(0, 512));
  verify(0);
  rdm_header_t request = {.sub_device = 104};
  rdm_queue_t q = {.active_request = &request};
  a.rdm.queue = &q;
  assert(!dmx_device_remove(0, 104));
  verify(0);
  a.rdm.queue = NULL;
  assert(dmx_device_remove(0, 104));
  assert(!dmx_device_get(0, 104));
  assert(dmx_device_add(0, 104));
  assert(!dmx_parameter_get_entry(0, 104, 0x8001));
  assert(dmx_sub_device_set_index_capacity(0, 1));
  verify(0);
  assert(dmx_sub_device_set_index_capacity(0, 0));
  assert(!a.device.index && !a.device.index_capacity);
  verify(0);
  verify(1);
  for (unsigned port = 0; port < 2; ++port) {
    dmx_driver_t *d = dmx_driver[port];
    while (d->device.root.next)
      assert(dmx_device_remove(port, d->device.root.next->num));
    verify(port);
    assert(dmx_sub_device_set_index_capacity(port, 0));
    dmx_driver[port] = NULL;
  }
  assert(!guards);
  return 0;
}
