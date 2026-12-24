/* Exercises the production simple responder handler with host storage stubs. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/include/uid.h"
#include "rdm/responder/include/utils.h"

#define TEST_PORT 0
#define TEST_PID 0x2345
#define DEVICE_COUNT RDM_SUB_DEVICE_MAX

static dmx_driver_t test_driver;
dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {&test_driver};
const char *TAG = "rdm-all-set-test";

bool dmx_driver_guard_acquire(dmx_port_t port,
                              dmx_driver_guard_t *guard) {
  if (port >= DMX_NUM_MAX || dmx_driver[port] == NULL) {
    return false;
  }
  guard->driver = dmx_driver[port];
  guard->port = port;
  return true;
}

void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  if (guard != NULL) {
    guard->driver = NULL;
  }
}

static dmx_parameter_t parameters[DEVICE_COUNT][2];
static bool devices[DEVICE_COUNT];
static dmx_device_t nodes[DEVICE_COUNT];
static dmx_parameter_t *entries[DEVICE_COUNT][2];

bool dmx_rdm_request_is_recent(const dmx_rx_lease_t *lease) {
  (void)lease;
  return true;
}
static size_t parameter_counts[DEVICE_COUNT];
static uint8_t request_data[2] = {0xA5, 0x5A};
static size_t read_size = sizeof(request_data);
static unsigned int set_calls;
static unsigned int fail_on_set_call;
static unsigned int fail_clone_device = DEVICE_COUNT;
static unsigned int mutation_count;
static rdm_nr_t written_nack;
static const rdm_parameter_definition_t shared_definition;

static size_t test_handler(dmx_port_t port,
                           const rdm_parameter_definition_t *definition,
                           const rdm_header_t *header,
                           const dmx_rx_lease_t *lease) {
  return rdm_simple_response_handler(port, definition, header, lease);
}

static const rdm_parameter_definition_t shared_definition = {
    .pid_cc = RDM_CC_GET_SET,
    .ds = RDM_DS_NOT_DEFINED,
    .get = {.request = {.format = NULL},
            .response = {.format = NULL},
            .handler = test_handler},
    .set = {.request = {.format = "bb"},
            .response = {.format = NULL},
            .handler = rdm_simple_response_handler},
    .pdl_size = 2,
    .units = RDM_UNITS_NONE,
    .prefix = RDM_PREFIX_NONE,
};

static bool fail_index_realloc;

static void *test_index_realloc(void *ptr, size_t size) {
  return fail_index_realloc ? NULL : realloc(ptr, size);
}

#define realloc test_index_realloc
#include "../src/rdm/responder/utils.c"
#undef realloc

bool dmx_driver_is_installed(dmx_port_t port) { return port == TEST_PORT; }
const rdm_uid_t *rdm_uid_get(dmx_port_t port) {
  (void)port;
  return &test_driver.uid;
}
uint8_t rdm_queue_size(dmx_port_t port) { (void)port; return 0; }
bool rdm_format_is_valid(const char *format) { (void)format; return true; }
size_t rdm_read_pd_with_lease(dmx_port_t port, const dmx_rx_lease_t *lease,
                   const char *format, void *destination, size_t size) {
  (void)port;
  (void)lease;
  (void)format;
  if (read_size == 0 || read_size > size) return 0;
  memcpy(destination, request_data, read_size);
  return read_size;
}
size_t rdm_write(dmx_port_t port, const rdm_header_t *header,
                 const char *format, const void *data) {
  (void)port;
  (void)header;
  if (format != NULL && data != NULL && strcmp(format, "w") == 0) {
    memcpy(&written_nack, data, sizeof(uint16_t));
  }
  return header->response_type == RDM_RESPONSE_TYPE_ACK ? 26 : 28;
}

bool dmx_sub_device_exists(dmx_port_t port, dmx_device_num_t device) {
  (void)port;
  return device < DEVICE_COUNT && (device == RDM_SUB_DEVICE_ROOT || devices[device]);
}
bool dmx_parameter_exists(dmx_port_t port, rdm_sub_device_t device,
                          rdm_pid_t pid) {
  return dmx_parameter_get_entry(port, device, pid) != NULL;
}
dmx_parameter_t *dmx_parameter_get_entry(dmx_port_t port,
                                         dmx_device_num_t device,
                                         rdm_pid_t pid) {
  (void)port;
  if (device >= DEVICE_COUNT) return NULL;
  for (size_t i = 0; i < parameter_counts[device]; ++i) {
    if (parameters[device][i].pid == pid) return &parameters[device][i];
  }
  return NULL;
}
static void sync_registry(void) {
  dmx_device_t *tail = &test_driver.device.root;
  for (size_t sd = 0; sd < DEVICE_COUNT; ++sd) {
    if (sd != 0 && !devices[sd]) continue;
    if (sd != 0) {
      tail->next = &nodes[sd];
      tail = tail->next;
    }
    tail->num = sd;
    tail->parameters = entries[sd];
    tail->parameter_count = parameter_counts[sd];
    tail->parameter_capacity = 2;
    for (size_t i = 0; i < parameter_counts[sd]; ++i) {
      entries[sd][i] = &parameters[sd][i];
    }
  }
  tail->next = NULL;
}
bool dmx_parameter_add(dmx_port_t port, dmx_device_num_t device, rdm_pid_t pid,
                       int type, void *data, size_t size) {
  (void)port;
  assert(device < DEVICE_COUNT && parameter_counts[device] < 2);
  if (device == fail_clone_device) return false;
  dmx_parameter_t *entry = &parameters[device][parameter_counts[device]++];
  memset(entry, 0, sizeof(*entry));
  entry->pid = pid;
  entry->size = size;
  entry->type = type;
  if (type == DMX_PARAMETER_TYPE_DYNAMIC ||
      type == DMX_PARAMETER_TYPE_NON_VOLATILE) {
    if (size != 0) {
      entry->data = malloc(size);
      if (entry->data == NULL) return false;
      if (data != NULL) memcpy(entry->data, data, size);
      else memset(entry->data, 0, size);
    }
  } else if (type == DMX_PARAMETER_TYPE_STATIC) {
    entry->data = data;
  }
  devices[device] = true;
  sync_registry();
  return true;
}
size_t dmx_parameter_size(dmx_port_t port, rdm_sub_device_t device,
                          rdm_pid_t pid) {
  dmx_parameter_t *entry = dmx_parameter_get_entry(port, device, pid);
  return entry == NULL ? 0 : entry->size;
}
void *dmx_parameter_get_data(dmx_port_t port, rdm_sub_device_t device,
                             rdm_pid_t pid) {
  dmx_parameter_t *entry = dmx_parameter_get_entry(port, device, pid);
  return entry == NULL ? NULL : entry->data;
}
size_t dmx_parameter_set(dmx_port_t port, rdm_sub_device_t device,
                         rdm_pid_t pid, const void *source, size_t size) {
  ++set_calls;
  if (set_calls == fail_on_set_call) return 0;
  dmx_parameter_t *entry = dmx_parameter_get_entry(port, device, pid);
  if (entry == NULL || entry->data == NULL || source == NULL ||
      size > entry->size) return 0;
  memcpy(entry->data, source, size);
  ++mutation_count;
  return size;
}

static void reset(void) {
  for (size_t i = 0; i < DEVICE_COUNT; ++i) {
    for (size_t j = 0; j < parameter_counts[i]; ++j) {
      dmx_parameter_t *entry = &parameters[i][j];
      if (entry->type == DMX_PARAMETER_TYPE_DYNAMIC ||
          entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE ||
          entry->type == DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED) free(entry->data);
    }
  }
  free(test_driver.rdm.supported.sub_pids);
  memset(nodes, 0, sizeof(nodes));
  memset(parameters, 0, sizeof(parameters));
  memset(devices, 0, sizeof(devices));
  memset(parameter_counts, 0, sizeof(parameter_counts));
  memset(&test_driver, 0, sizeof(test_driver));
  test_driver.mux = &test_driver;
  test_driver.is_enabled = true;
  set_calls = fail_on_set_call = mutation_count = 0;
  written_nack = 0;
  read_size = sizeof(request_data);
}

static void add_parameter(uint16_t device, uint8_t *data, size_t size,
                          int type) {
  assert(dmx_parameter_add(TEST_PORT, device, TEST_PID, type, data, size));
  assert(rdm_definition_set(TEST_PORT, device, TEST_PID, &shared_definition));
}

static size_t all_set(void) {
  const rdm_header_t header = {
      .sub_device = RDM_SUB_DEVICE_ALL,
      .pid = TEST_PID,
      .cc = RDM_CC_SET_COMMAND,
      .pdl = sizeof(request_data),
  };
  sync_registry();
  const dmx_rx_lease_t lease = {.valid = true, .kind = DMX_RX_FRAME_KIND_RDM,
      .metadata = {.sequence = 1, .completion_observed_us = 1}};
  test_driver.rx_request_sequence = 1;
  test_driver.rx_request_observed_us = 1;
  return rdm_set_all_locked(TEST_PORT, &test_driver, &header, &lease, false);
}

int main(void) {
  reset();
  uint8_t original[2] = {4, 5};
  add_parameter(0, original, sizeof original, DMX_PARAMETER_TYPE_STATIC);
  rdm_header_t direct = {.cc = RDM_CC_SET_COMMAND, .pid = TEST_PID, .pdl = 2};
  fail_on_set_call = 1;
  assert(rdm_simple_response_handler(0, &shared_definition, &direct, NULL) == 28);
  assert(written_nack == RDM_NR_HARDWARE_FAULT && !mutation_count);
  assert(original[0] == 4 && original[1] == 5);
  direct.cc = RDM_CC_GET_COMMAND;
  assert(rdm_simple_response_handler(0, &shared_definition, &direct, NULL) == 28);
  assert(written_nack == RDM_NR_FORMAT_ERROR);
  direct.cc = RDM_CC_SET_COMMAND;
  rdm_parameter_definition_t fixed_word = shared_definition;
  fixed_word.set.request.format = "w$";
  direct.pdl = 1;
  assert(rdm_simple_response_handler(0, &fixed_word, &direct, NULL) == 28);
  assert(written_nack == RDM_NR_FORMAT_ERROR && set_calls == 1);
  rdm_parameter_definition_t label = shared_definition;
  label.set.request.format = "a";
  read_size = 1;
  assert(rdm_simple_response_handler(0, &label, &direct, NULL) == 26);
  assert(original[0] == request_data[0] && original[1] == 0);
  direct.pdl = read_size = 0;
  assert(rdm_simple_response_handler(0, &label, &direct, NULL) == 26);
  assert(original[0] == 0);

  reset();
  original[0] = 4;
  original[1] = 5;
  add_parameter(0, original, sizeof original, DMX_PARAMETER_TYPE_STATIC);
  uint8_t before[2] = {7, 9};
  add_parameter(1, before, sizeof before, DMX_PARAMETER_TYPE_DYNAMIC);
  devices[2] = true;
  fail_clone_device = 2;
  assert(all_set() == 28 && written_nack == RDM_NR_ALL_CALL_SET_FAIL);
  assert(!memcmp(parameters[1][0].data, before, sizeof before));
  assert(original[0] == 4 && original[1] == 5 && !parameter_counts[2]);
  fail_clone_device = DEVICE_COUNT;
  add_parameter(2, before, sizeof before, DMX_PARAMETER_TYPE_NON_VOLATILE);
  assert(all_set() == 26 && mutation_count == 0);
  assert(!memcmp(parameters[1][0].data, request_data, sizeof before));
  assert(!memcmp(parameters[2][0].data, request_data, sizeof before));
  assert(test_driver.device.parameter_count.staged == 1);
  assert(test_driver.device.value_generation == 1);
  assert(original[0] == 4 && original[1] == 5);
  /* STATIC root cloning owns a new mutable copy, and ALL-SET never writes root. */
  reset();
  uint8_t static_root[2] = {1, 2};
  add_parameter(RDM_SUB_DEVICE_ROOT, static_root, sizeof(static_root),
                DMX_PARAMETER_TYPE_STATIC);
  devices[2] = true;
  assert(rdm_subdevice_parameter_clone(TEST_PORT, 2, TEST_PID));
  dmx_parameter_t *clone = dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID);
  assert(clone != NULL && clone->data != static_root &&
         clone->type == DMX_PARAMETER_TYPE_DYNAMIC);
  assert(dmx_parameter_set(TEST_PORT, 2, TEST_PID, request_data,
                           sizeof(request_data)) == sizeof(request_data));
  assert(static_root[0] == 1 && static_root[1] == 2);

  /* Other parameter ownership types keep independent/missing storage semantics. */
  reset();
  uint8_t root_data[2] = {3, 4};
  add_parameter(RDM_SUB_DEVICE_ROOT, root_data, sizeof(root_data),
                DMX_PARAMETER_TYPE_DYNAMIC);
  devices[2] = true;
  assert(rdm_subdevice_parameter_clone(TEST_PORT, 2, TEST_PID));
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->data != root_data);
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->type ==
         DMX_PARAMETER_TYPE_DYNAMIC);

  reset();
  add_parameter(RDM_SUB_DEVICE_ROOT, root_data, sizeof(root_data),
                DMX_PARAMETER_TYPE_NON_VOLATILE);
  devices[2] = true;
  assert(rdm_subdevice_parameter_clone(TEST_PORT, 2, TEST_PID));
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->type ==
         DMX_PARAMETER_TYPE_NON_VOLATILE);
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->data != root_data);

  reset();
  add_parameter(RDM_SUB_DEVICE_ROOT, root_data, sizeof(root_data),
                DMX_PARAMETER_TYPE_NON_VOLATILE);
  dmx_parameter_get_entry(TEST_PORT, RDM_SUB_DEVICE_ROOT, TEST_PID)->type =
      DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED;
  test_driver.device.parameter_count.staged = 1;
  devices[2] = true;

  fail_index_realloc = true;
  assert(!rdm_subdevice_parameter_clone(TEST_PORT, 2, TEST_PID));
  assert(!dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID));
  assert(parameter_counts[2] == 0);
  assert(test_driver.device.parameter_count.staged == 1);
  assert(test_driver.rdm.supported.sub_count == 0);
  assert(test_driver.rdm.supported.sub_capacity == 0);
  assert(test_driver.rdm.supported.sub_pids == NULL);

  fail_index_realloc = false;
  assert(rdm_subdevice_parameter_clone(TEST_PORT, 2, TEST_PID));
  assert(test_driver.rdm.supported.sub_count == 1);
  assert(test_driver.rdm.supported.sub_pids[0].pid == TEST_PID);
  assert(test_driver.rdm.supported.sub_pids[0].devices == 1);
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->definition ==
         &shared_definition);
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->type ==
         DMX_PARAMETER_TYPE_NON_VOLATILE_STAGED);
  assert(test_driver.device.parameter_count.staged == 2);
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->data != root_data);

  reset();
  assert(dmx_parameter_add(TEST_PORT, RDM_SUB_DEVICE_ROOT, TEST_PID,
                           DMX_PARAMETER_TYPE_NULL, NULL, 0));
  assert(rdm_definition_set(TEST_PORT, RDM_SUB_DEVICE_ROOT, TEST_PID,
                            &shared_definition));
  devices[2] = true;
  assert(rdm_subdevice_parameter_clone(TEST_PORT, 2, TEST_PID));
  assert(dmx_parameter_get_entry(TEST_PORT, 2, TEST_PID)->data == NULL);

  /* STATIC aliases are not transaction participants. */
  reset();
  uint8_t aliased_root[2] = {4, 5};
  add_parameter(0, aliased_root, sizeof aliased_root, DMX_PARAMETER_TYPE_STATIC);
  add_parameter(1, aliased_root, sizeof aliased_root, DMX_PARAMETER_TYPE_STATIC);
  assert(all_set() == 28 && written_nack == RDM_NR_ALL_CALL_SET_FAIL);
  assert(aliased_root[0] == 4 && aliased_root[1] == 5 && !mutation_count);

  reset();
  return 0;
}
