/* Production registry, two independent host ports, deterministic allocation failure. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include "dmx/include/service.h"

dmx_driver_t *dmx_driver[DMX_NUM_MAX];
static unsigned guards;
static bool fail_alloc, fail_block, fail_data;
static unsigned allocs, live_blocks, fail_at;
static bool fail_table, fail_fallback;
/* Track requested bytes without changing allocator layout or ASan redzones.
 * Dense bookkeeping is test-only and does not count towards registry bytes. */
static struct {
  void *ptr;
  size_t size;
} allocations[4096];
static size_t live_bytes, peak_bytes;
static unsigned realloc_calls;

static void record_peak(void) {
  if (live_bytes > peak_bytes) peak_bytes = live_bytes;
}

static unsigned allocation_index(void *ptr) {
  for (unsigned i = 0; i < live_blocks; ++i)
    if (allocations[i].ptr == ptr) return i;
  abort();
}

static void *track(void *ptr, size_t size) {
  if (ptr) {
    assert(live_blocks < sizeof allocations / sizeof allocations[0]);
    allocations[live_blocks].ptr = ptr;
    allocations[live_blocks++].size = size;
    live_bytes += size;
    record_peak();
  }
  return ptr;
}
static void test_free(void *ptr) {
  if (ptr) {
    unsigned i = allocation_index(ptr);
    live_bytes -= allocations[i].size;
    allocations[i] = allocations[--live_blocks];
  }
  free(ptr);
}
static void *test_realloc(void *ptr, size_t size) {
  ++realloc_calls;
  if (fail_table) return NULL;
  assert(size);
  const bool first = ptr == NULL;
  unsigned i = first ? 0 : allocation_index(ptr);
  void *result = realloc(ptr, size);
  if (!result) return NULL;
  if (first) return track(result, size);
  live_bytes -= allocations[i].size;
  allocations[i].ptr = result;
  allocations[i].size = size;
  live_bytes += size;
  record_peak();
  return result;
}
static void *test_malloc(size_t size) {
  ++allocs;
  return fail_data ? NULL : track(malloc(size), size);
}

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
  ++allocs;
  if (fail_block && size > sizeof(dmx_parameter_t)) return NULL;
  if (fail_fallback && allocs == 3) return NULL;
  return fail_alloc || allocs == fail_at ? NULL : track(calloc(count, size), count * size);
}
/* Match the host semaphore mock (int ticks) and discard ESP logging. */
#undef portMAX_DELAY
#define portMAX_DELAY (-1)
#undef DMX_ERR
#define DMX_ERR(...) ((void)0)
#define free test_free
#define realloc test_realloc
#define malloc test_malloc
#define calloc test_calloc
#include "../src/dmx/service.c"
#undef calloc
#undef malloc
#undef realloc
#undef free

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

static void storage_test(void) {
  uint8_t input[] = {7, 9, 3, 5, 6};
  assert(dmx_device_add(0, 1));
  for (size_t n = 0; n <= 5; ++n) {
    allocs = 0;
    assert(dmx_parameter_add(0, 1, 0x8100 + n, DMX_PARAMETER_TYPE_DYNAMIC, input, n));
    assert(allocs == (n > 4 ? 2U : 1U));  /* excludes table realloc */
    dmx_parameter_t *p = dmx_parameter_get_entry(0, 1, 0x8100 + n);
    assert(p && p->data_in_block == (n != 0 && n <= 4));
    if (n == 0) {
      assert(!p->data);
    } else {
      assert(p->data != input && memcmp(input, p->data, n) == 0);
      assert((uintptr_t)p->data % _Alignof(max_align_t) == 0);
    }
  }
  /* Fill the remaining slots, then fail data allocation after table growth. */
  dmx_device_t *device = dmx_device_get(0, 1);
  for (size_t i = device->parameter_count; i < device->parameter_capacity; ++i)
    assert(dmx_parameter_add(0, 1, 0x8100 + i, DMX_PARAMETER_TYPE_NULL, NULL, 0));
  const size_t count = device->parameter_count;
  const unsigned before = live_blocks;
  dmx_parameter_t *first = device->parameters[0];
  fail_block = true;
  fail_data = true;
  assert(!dmx_parameter_add(0, 1, 0x8120, DMX_PARAMETER_TYPE_DYNAMIC, input, 2));
  assert(!dmx_parameter_get_entry(0, 1, 0x8120));
  assert(device->parameter_count == count && device->parameters[0] == first);
  assert(live_blocks == before);
  fail_data = false;
  assert(dmx_parameter_add(0, 1, 0x8120, DMX_PARAMETER_TYPE_DYNAMIC, input, 2));
  dmx_parameter_t *fallback = dmx_parameter_get_entry(0, 1, 0x8120);
  assert(fallback && !fallback->data_in_block && !memcmp(input, fallback->data, 2));
  assert(device->parameter_count == count + 1);
  fail_block = false;
  assert(dmx_parameter_add(0, 1, 0x8121, DMX_PARAMETER_TYPE_STATIC, input, 2));
  assert(dmx_parameter_get_entry(0, 1, 0x8121)->data == input);
  assert(dmx_parameter_add(0, 1, 0x8122, DMX_PARAMETER_TYPE_NON_VOLATILE, input, 2));
  assert(!dmx_parameter_get_entry(0, 1, 0x8122)->data_in_block);
  assert(dmx_parameter_get_entry(0, 1, 0x8120) == fallback);
  assert(dmx_device_remove(0, 1));
}

static void failed_first_parameter(unsigned capacity) {
  dmx_driver_t *d = dmx_driver[0];
  uint16_t input = 42;
  const rdm_pid_t pid = 0x8100;
  assert(dmx_sub_device_set_index_capacity(0, capacity));
  assert(dmx_device_add(0, 1));
  dmx_device_t *left = dmx_device_get(0, 1);
  enum { DEVICE, RESERVE, GROW, ENTRY, DATA, FALLBACK };
  for (int step = DEVICE; step <= FALLBACK; ++step) {
    const unsigned before = live_blocks;
    d->device.parameter_count.sub_devices = step == RESERVE ? 4 : 0;
    allocs = 0;
    fail_table = step == RESERVE || step == GROW;
    fail_at = step == DEVICE ? 1 : step >= ENTRY ? 2 : 0;
    fail_data = step == DATA;
    const int type = step == ENTRY ? DMX_PARAMETER_TYPE_NULL
                                   : DMX_PARAMETER_TYPE_DYNAMIC;
    /* Fail both combined and fallback entry allocation in the last case. */
    fail_fallback = step == FALLBACK;
    assert(!dmx_parameter_add(0, 2, pid, type, &input, sizeof input));
    fail_table = fail_data = fail_fallback = false;
    fail_at = 0;
    assert(!dmx_device_get(0, 2));
    assert(!left->next && d->device.root.next == left);
    if (capacity >= 2) assert(!d->device.index[1]);
    assert(live_blocks == before && !guards);
    assert(dmx_parameter_add(0, 2, pid, DMX_PARAMETER_TYPE_DYNAMIC,
                             &input, sizeof input));
    dmx_parameter_t *p = dmx_parameter_get_entry(0, 2, pid);
    assert(p && !memcmp(p->data, &input, sizeof input));
    assert(dmx_device_remove(0, 2) && live_blocks == before);
  }
  /* Explicitly created empty devices belong to the caller. */
  allocs = 0;
  fail_at = 1;
  assert(!dmx_parameter_add(0, 1, pid, DMX_PARAMETER_TYPE_NULL, NULL, 0));
  fail_at = 0;
  assert(dmx_device_get(0, 1) == left && !left->parameter_count);
  verify(0);
  assert(dmx_device_remove(0, 1));
  assert(dmx_sub_device_set_index_capacity(0, 0));
  assert(!live_blocks && !guards);
}

/* Exercise the same sizes on root and sub-device storage. Only small
 * dynamic sub-device values may share the entry allocation. */
static void storage_matrix(void) {
  dmx_driver_t *d = dmx_driver[0];
  const int types[] = {DMX_PARAMETER_TYPE_DYNAMIC, DMX_PARAMETER_TYPE_NON_VOLATILE,
                       DMX_PARAMETER_TYPE_STATIC, DMX_PARAMETER_TYPE_NULL};
  uint8_t bytes[5] = {1, 2, 3, 4, 5};
  for (unsigned num = 0; num <= 1; ++num) {
    for (size_t t = 0; t < sizeof types / sizeof types[0]; ++t) {
      for (size_t n = 0; n <= sizeof bytes; ++n) {
        const int type = types[t];
        const bool owned = type == DMX_PARAMETER_TYPE_DYNAMIC ||
                           type == DMX_PARAMETER_TYPE_NON_VOLATILE;
        const bool embedded = num && type == DMX_PARAMETER_TYPE_DYNAMIC && n && n <= 4;
        const size_t size = type == DMX_PARAMETER_TYPE_NULL ? 0 : n;
        void *input = type == DMX_PARAMETER_TYPE_NULL ? NULL : bytes;
        if (type == DMX_PARAMETER_TYPE_NULL && n) continue;
        assert(dmx_parameter_add(0, num, 0x8101, type, input, size));
        dmx_parameter_t *p = dmx_parameter_get_entry(0, num, 0x8101);
        assert(p && p->size == size && p->type == type);
        assert(p->data_in_block == embedded);
        assert(live_blocks == 2U + num + (owned && size && !embedded));
        if (owned && size) {
          assert(p->data && p->data != bytes && !memcmp(p->data, bytes, size));
          assert((uintptr_t)p->data % _Alignof(max_align_t) == 0);
        } else {
          assert(p->data == (type == DMX_PARAMETER_TYPE_STATIC ? bytes : NULL));
        }
        if (num) {
          assert(dmx_device_remove(0, num));
        } else {
          dmx_device_destroy_contents(&d->device.root);
        }
        assert(!live_blocks && !guards);
      }
    }
  }
}

static void growth_failure(void) {
  dmx_driver_t *d = dmx_driver[0];
  uint16_t value = 17;
  assert(dmx_device_add(0, 1));
  dmx_device_t *node = dmx_device_get(0, 1);
  assert(node);
  for (unsigned i = 0; i < 17; ++i) {
    const rdm_pid_t pid = 0x8200 + i;
    if (i && node->parameter_count == node->parameter_capacity) {
      const unsigned before = live_blocks;
      dmx_parameter_t **table = node->parameters;
      fail_table = true;
      assert(!dmx_parameter_add(0, 1, pid, DMX_PARAMETER_TYPE_DYNAMIC, &value, sizeof value));
      fail_table = false;
      assert(node->parameters == table && node->parameter_capacity == i);
      assert(node->parameter_count == i && !dmx_parameter_get_entry(0, 1, pid));
      assert(d->device.root.next == node && live_blocks == before && !guards);
      for (unsigned j = 0; j < i; ++j) {
        dmx_parameter_t *old = dmx_parameter_get_entry(0, 1, 0x8200 + j);
        assert(old && !memcmp(old->data, &value, sizeof value));
      }
    }
    assert(dmx_parameter_add(0, 1, pid, DMX_PARAMETER_TYPE_DYNAMIC, &value, sizeof value));
  }
  assert(dmx_device_remove(0, 1));
  assert(!live_blocks && !guards);
}

static void registration_cycles(void) {
  const size_t capacities[] = {0, 104, 512};
  const unsigned addresses[] = {1, 104, 105, 512};
  uint8_t zeros[5] = {0};
  for (unsigned i = 0; i < 1024; ++i) {
    const unsigned port = i % 2;
    const unsigned num = addresses[(i / 2) % 4];
    const size_t cap = capacities[(i / 8) % 3];
    dmx_driver_t *d = dmx_driver[port];
    assert(dmx_sub_device_set_index_capacity(port, cap));
    for (unsigned sd = 1; sd < num; ++sd) assert(dmx_device_add(port, sd));
    assert(dmx_parameter_add(port, num, 0x8300, DMX_PARAMETER_TYPE_DYNAMIC, NULL, 2));
    assert(dmx_parameter_add(port, num, 0x8301, DMX_PARAMETER_TYPE_NON_VOLATILE, NULL, 5));
    dmx_parameter_t *small = dmx_parameter_get_entry(port, num, 0x8300);
    dmx_parameter_t *nvs = dmx_parameter_get_entry(port, num, 0x8301);
    assert(small && small->data_in_block && !memcmp(small->data, zeros, 2));
    assert(nvs && !nvs->data_in_block && !memcmp(nvs->data, zeros, 5));
    /* Model a staged value without requiring the NVS backend on the host. */
    nvs->type = DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
    ++d->device.parameter_count.staged;
    assert(dmx_device_remove(port, num));
    assert(!d->device.parameter_count.staged && !dmx_device_get(port, num));
    for (unsigned sd = num - 1; sd; --sd) assert(dmx_device_remove(port, sd));
    assert(!d->device.root.next && live_blocks == (cap != 0));
    assert(dmx_sub_device_set_index_capacity(port, 0));
    assert(!live_blocks && !guards);
  }
}

/* ESPHome-shaped registry only: 11 root entries, a root prototype per
 * channel, and two entries per sub-device. Root payloads and ESPHome objects
 * are intentionally not included. Test the current 8-slot reserve and a
 * hypothetical 4-entry reserve, without changing production defaults. */
static void scale_registry(unsigned count, unsigned capacity, bool indexed,
                           unsigned dynamic_count) {
  dmx_driver_t *d = dmx_driver[0];
  dmx_device_t *root = &d->device.root;
  uint16_t values[512];
  assert(!live_blocks && !live_bytes && !guards);
  assert(!root->next && !root->parameters && !d->device.index);
  peak_bytes = 0;
  d->device.parameter_count.sub_devices = capacity;
  /* Model driver installation's exact initial root reservation. */
  root->parameter_capacity = 32 + count;
  root->parameters = test_calloc(root->parameter_capacity, sizeof(*root->parameters));
  assert(root->parameters);
  for (unsigned i = 0; i < 11; ++i)
    assert(dmx_parameter_add(0, 0, 0x7000 + i, DMX_PARAMETER_TYPE_NULL, NULL, 0));
  const size_t root_base = live_bytes;

  assert(dmx_sub_device_set_index_capacity(0, indexed ? count : 0));
  for (unsigned sd = 1; sd <= count; ++sd) {
    const rdm_pid_t pid = 0x8000 + sd;
    values[sd - 1] = sd;
    const int type = sd <= dynamic_count ? DMX_PARAMETER_TYPE_DYNAMIC
                                         : DMX_PARAMETER_TYPE_STATIC;
    assert(dmx_parameter_add(0, sd, pid, type, &values[sd - 1], sizeof(uint16_t)));
    assert(dmx_parameter_add(0, sd, RDM_PID_SUPPORTED_PARAMETERS, DMX_PARAMETER_TYPE_NULL, NULL, 0));
    assert(dmx_parameter_add(0, 0, pid, DMX_PARAMETER_TYPE_NULL, NULL, 0));
  }
  assert(root->parameter_count == 11 + count);
  verify(0);
  const size_t full = live_bytes;
  const unsigned full_blocks = live_blocks;
  /* 3 entries plus device and pointer array per channel, and the index. */
  assert(full_blocks == 12 + count * 5 + (unsigned)indexed);
  const size_t align = _Alignof(max_align_t);
  const size_t entry = sizeof(dmx_parameter_t);
  const size_t aligned_entry = ((entry + align - 1) / align) * align;
  const size_t slots = capacity > 4 ? capacity : 4;
  assert(full - root_base ==
         count * (3 * entry + sizeof(dmx_device_t) +
                  slots * sizeof(dmx_parameter_t *)) +
         dynamic_count * (aligned_entry + sizeof(uint16_t) - entry) +
         (indexed ? count * sizeof(dmx_device_t *) : 0));
  const unsigned before_allocs = allocs, before_realloc = realloc_calls;
  for (unsigned sd = 1; sd <= count; ++sd) {
    const rdm_pid_t pid = 0x8000 + sd;
    dmx_parameter_t *p = dmx_parameter_get_entry(0, sd, pid);
    assert(p && p->size == sizeof(uint16_t));
    assert(p->data_in_block == (sd <= dynamic_count));
    assert((p->data == &values[sd - 1]) == (sd > dynamic_count));
    assert(!memcmp(p->data, &values[sd - 1], sizeof(uint16_t)));
    assert(dmx_device_get(0, sd)->parameter_count == 2);
    assert(dmx_parameter_get_entry(0, sd, RDM_PID_SUPPORTED_PARAMETERS));
    assert(dmx_parameter_get_entry(0, 0, pid));
    assert(dmx_parameter_add(0, sd, pid, p->type, NULL, 0));
    assert(dmx_parameter_get_entry(0, sd, pid) == p);
  }
  assert(allocs == before_allocs && realloc_calls == before_realloc);
  assert(live_bytes == full && live_blocks == full_blocks);

  /* Reject middle removal, then rebuild a tail range with root prototypes
   * intact. Check index consistency, failure rollback and identical footprint. */
  assert(!dmx_device_remove(0, 2));
  for (unsigned sd = count; sd >= count / 2; --sd) {
    assert(dmx_device_remove(0, sd));
    assert(!dmx_device_get(0, sd));
    assert(!dmx_parameter_get_entry(0, sd, 0x8000 + sd));
  }
  verify(0);
  /* Fail an implicit re-creation with the populated registry still live. */
  const unsigned missing = count / 2;
  const size_t partial_bytes = live_bytes;
  const unsigned partial_blocks = live_blocks;
  fail_table = true;
  assert(!dmx_parameter_add(0, missing, 0x8000 + missing,
                            DMX_PARAMETER_TYPE_DYNAMIC, NULL, sizeof(uint16_t)));
  fail_table = false;
  assert(!dmx_device_get(0, missing));
  assert(live_bytes == partial_bytes && live_blocks == partial_blocks);
  verify(0);
  for (unsigned sd = missing; sd <= count; ++sd) {
    const int type = sd <= dynamic_count ? DMX_PARAMETER_TYPE_DYNAMIC
                                         : DMX_PARAMETER_TYPE_STATIC;
    assert(dmx_parameter_add(0, sd, 0x8000 + sd, type, &values[sd - 1], sizeof(uint16_t)));
    assert(dmx_parameter_add(0, sd, RDM_PID_SUPPORTED_PARAMETERS, DMX_PARAMETER_TYPE_NULL, NULL, 0));
    dmx_parameter_t *p = dmx_parameter_get_entry(0, sd, 0x8000 + sd);
    assert(p && !memcmp(p->data, &values[sd - 1], sizeof(uint16_t)));
  }
  verify(0);
  assert(live_blocks == full_blocks && live_bytes == full);
  const size_t measured_peak = peak_bytes;
  for (unsigned sd = count; sd > 0; --sd)
    assert(dmx_device_remove(0, sd));
  assert(!root->next);
  assert(dmx_sub_device_set_index_capacity(0, 0));
  assert(live_bytes == root_base + count * entry);
  dmx_device_destroy_contents(root);
  assert(!root->parameters && !live_blocks && !live_bytes && !guards);
  d->device.parameter_count.sub_devices = 0;
  printf("22N registry: count=%u reserve=%u index=%u dynamic=%u "
         "requested=%zu baseline=%zu peak=%zu blocks=%u cleanup=0\n",
         count, capacity, (unsigned)indexed, dynamic_count,
         full, root_base, measured_peak, full_blocks);
}

static void scale_matrix(void) {
  const unsigned counts[] = {104, 256, 512};
  for (unsigned i = 0; i < sizeof counts / sizeof counts[0]; ++i) {
    const unsigned count = counts[i];
    for (unsigned sparse = 0; sparse <= 1; ++sparse) {
      bool present[513] = {false};
      for (unsigned j = 0; j < count; ++j) {
        unsigned address = sparse ? 1 + j * 511 / (count - 1) : j + 1;
        if (sparse) {
          /* Legacy fixture for fallback lookup, bypassing public registration. */
          dmx_device_t *node = dmx_device_create(0, address);
          assert(node);
          dmx_device_link(dmx_driver[0], node);
        } else {
          assert(dmx_device_add(0, address));
        }
        present[address] = true;
      }
      const unsigned capacities[] = {0, 104, 512};
      for (unsigned k = 0; k < sizeof capacities / sizeof *capacities; ++k) {
        assert(dmx_sub_device_set_index_capacity(0, capacities[k]));
        for (unsigned addr = 1; addr <= 512; ++addr) {
          dmx_device_t *found = dmx_device_get(0, addr);
          assert((found != NULL) == present[addr]);
          if (found) assert(found->num == addr);
        }
      }
      for (unsigned addr = 512; addr > 0; --addr)
        if (present[addr]) assert(dmx_device_remove(0, addr));
      assert(dmx_sub_device_set_index_capacity(0, 0));
      assert(!live_bytes && !live_blocks && !guards);
    }
    for (unsigned indexed = 0; indexed <= 1; ++indexed) {
      scale_registry(count, 8, indexed, 4);
      scale_registry(count, 8, indexed, count);
      scale_registry(count, 4, indexed, 4);
    }
  }
}

/* Exercise the production sensor registration path with the registry above.
 * Only the surrounding driver, metadata setters and wire I/O are mocked. */
#include "../src/rdm/responder/sensor_parameter.c"

bool dmx_driver_is_installed(dmx_port_t port) {
  return dmx_driver_is_accessible(port);
}
bool dmx_parameter_exists(dmx_port_t port, rdm_sub_device_t sub, rdm_pid_t pid) {
  return dmx_parameter_get_entry(port, sub, pid) != NULL;
}
void *dmx_parameter_get_data(dmx_port_t port, rdm_sub_device_t sub, rdm_pid_t pid) {
  dmx_parameter_t *p = dmx_parameter_get_entry(port, sub, pid);
  return p ? p->data : NULL;
}
bool rdm_definition_set(dmx_port_t port, rdm_sub_device_t sub, rdm_pid_t pid,
                        const rdm_parameter_definition_t *definition) {
  dmx_parameter_t *p = dmx_parameter_get_entry(port, sub, pid);
  if (!p) return false;
  p->definition = definition;
  return true;
}
bool rdm_callback_set(dmx_port_t port, rdm_sub_device_t sub, rdm_pid_t pid,
                      rdm_callback_t cb, void *context) {
  dmx_parameter_t *p = dmx_parameter_get_entry(port, sub, pid);
  if (!p) return false;
  p->callback = cb;
  p->context = context;
  return true;
}
size_t rdm_read_pd_with_lease(dmx_port_t port, const dmx_rx_lease_t *lease,
                              const char *format, void *pd, size_t size) {
  (void)port; (void)lease; (void)format; (void)pd; (void)size;
  abort();
}
size_t rdm_write_ack(dmx_port_t port, const rdm_header_t *header,
                     const char *format, const void *pd, size_t size) {
  (void)port; (void)header; (void)format; (void)pd; (void)size;
  abort();
}
size_t rdm_write_nack_reason(dmx_port_t port, const rdm_header_t *header,
                             rdm_nr_t reason) {
  (void)port; (void)header;
  assert(reason == RDM_NR_FORMAT_ERROR);
  return 28;
}

static void repeated_registration(void) {
  dmx_device_t *root = &dmx_driver[0]->device.root;
  uint16_t original = 123, replacement = 456;
  const rdm_pid_t pid = 0x8100;
  assert(dmx_parameter_add(0, 1, pid, DMX_PARAMETER_TYPE_DYNAMIC, &original, 2));
  dmx_parameter_t *p = dmx_parameter_get_entry(0, 1, pid);
  assert(p && p->data_in_block);
  void *data = p->data;
  const unsigned before = allocs;
  assert(dmx_parameter_add(0, 1, pid, DMX_PARAMETER_TYPE_DYNAMIC, &replacement, 2));
  assert(dmx_parameter_add(0, 1, pid, DMX_PARAMETER_TYPE_STATIC, &replacement, 2));
  assert(dmx_parameter_add(0, 1, pid, DMX_PARAMETER_TYPE_NULL, NULL, 0));
  assert(allocs == before && dmx_device_get(0, 1)->parameter_count == 1);
  assert(p == dmx_parameter_get_entry(0, 1, pid) && data == p->data);
  assert(p->type == DMX_PARAMETER_TYPE_DYNAMIC && p->size == 2 && p->data_in_block);
  assert(!memcmp(data, &original, 2));
  assert(dmx_device_remove(0, 1));

  assert(rdm_register_sensor_value(0, 2, NULL, &original));
  assert(rdm_register_sensor_definition(0, NULL, NULL));
  rdm_sensor_definition_t def = {.num = 1, .type = 3};
  assert(rdm_sensor_definition_add(0, 0, &def));
  assert(rdm_sensor_set(0, 0, 1, 42));
  p = dmx_parameter_get_entry(0, 0, RDM_PID_SENSOR_VALUE);
  assert(p && p->context == &original);
  data = p->data;
  const unsigned blocks = live_blocks;
  assert(!rdm_register_sensor_value(0, 1, NULL, &replacement));
  assert(!rdm_register_sensor_value(0, 3, NULL, &replacement));
  assert(p->data == data && p->context == &original && rdm_sensor_get_count(0, 0) == 2);
  assert(rdm_register_sensor_value(0, 2, NULL, &replacement));
  assert(p->context == &replacement && p->data == data && live_blocks == blocks);
  rdm_sensor_value_t value;
  assert(rdm_sensor_get(0, 0, 1, &value) == sizeof value);
  assert(value.present_value == 42 && value.sensor_num == 1);
  memset(&def, 0, sizeof def);
  assert(rdm_sensor_definition_get(0, 0, 1, &def));
  assert(def.num == 1 && def.type == 3);
  dmx_device_destroy_contents(root);

  /* Even an exact byte count cannot make borrowed storage writable. */
  uint8_t external[sizeof(rdm_sensors_t) + sizeof(rdm_sensor_value_t)] = {0};
  assert(dmx_parameter_add(0, 0, RDM_PID_SENSOR_VALUE, DMX_PARAMETER_TYPE_STATIC,
                           external, sizeof external));
  assert(!rdm_register_sensor_value(0, 1, NULL, NULL));
  assert(external[0] == 0);
  dmx_device_destroy_contents(root);
  assert(!guards && !live_blocks);
}

int main(void) {
  rdm_parameter_definition_t sensor_definition = {0};
  rdm_header_t malformed = {.cc = RDM_CC_GET_COMMAND, .pdl = 2};
  assert(rdm_rhd_get_sensor_definition(0, &sensor_definition, &malformed, NULL) == 28);
  assert(rdm_rhd_get_set_sensor_value(0, &sensor_definition, &malformed, NULL) == 28);
  malformed.cc = RDM_CC_SET_COMMAND;
  malformed.pdl = 0;
  assert(rdm_rhd_set_record_sensors(0, &sensor_definition, &malformed, NULL) == 28);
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
  repeated_registration();
  scale_matrix();
  storage_matrix();
  growth_failure();
  registration_cycles();
  failed_first_parameter(0);
  failed_first_parameter(4);
  failed_first_parameter(7);
  storage_test();
  assert(!dmx_device_add(0, 512));
  for (unsigned sd = 1; sd < 104; ++sd) assert(dmx_device_add(0, sd));
  fail_alloc = true;
  assert(!dmx_sub_device_set_index_capacity(0, 512));
  assert(!a.device.index && !a.device.index_capacity);
  verify(0);
  fail_alloc = false;
  assert(dmx_sub_device_set_index_capacity(0, 104));
  assert(dmx_sub_device_set_index_capacity(1, 512));
  for (unsigned sd = 1; sd <= 512; ++sd) assert(dmx_device_add(1, sd));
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
  assert(dmx_device_remove(0, 105));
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
    while (d->device.tail)
      assert(dmx_device_remove(port, d->device.tail->num));
    verify(port);
    assert(dmx_sub_device_set_index_capacity(port, 0));
    dmx_driver[port] = NULL;
  }
  assert(!guards && !live_blocks && !live_bytes);
  return 0;
}
