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
            .handler = test_handler},
    .pdl_size = 2,
    .units = RDM_UNITS_NONE,
    .prefix = RDM_PREFIX_NONE,
};

#include "../src/rdm/responder/utils.c"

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
    written_nack = *(const rdm_nr_t *)data;
  }
  return header->response_type == RDM_RESPONSE_TYPE_ACK ? 24 : 26;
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
  memset(parameters, 0, sizeof(parameters));
  memset(devices, 0, sizeof(devices));
  memset(parameter_counts, 0, sizeof(parameter_counts));
  memset(&test_driver, 0, sizeof(test_driver));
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
  return rdm_simple_response_handler(TEST_PORT, &shared_definition, &header,
                                     NULL);
}

int main(void) {
  reset();
  uint8_t original[2] = {4, 5};
  add_parameter(0, original, sizeof original, DMX_PARAMETER_TYPE_STATIC);
  rdm_header_t direct = {.cc = RDM_CC_SET_COMMAND, .pid = TEST_PID, .pdl = 2};
  fail_on_set_call = 1;
  assert(rdm_simple_response_handler(0, &shared_definition, &direct, NULL) == 26);
  assert(written_nack == RDM_NR_HARDWARE_FAULT && !mutation_count);
  assert(original[0] == 4 && original[1] == 5);
  direct.cc = RDM_CC_GET_COMMAND;
  assert(rdm_simple_response_handler(0, &shared_definition, &direct, NULL) == 26);
  assert(written_nack == RDM_NR_FORMAT_ERROR);
  direct.cc = RDM_CC_SET_COMMAND;
  rdm_parameter_definition_t fixed_word = shared_definition;
  fixed_word.set.request.format = "w$";
  direct.pdl = 1;
  assert(rdm_simple_response_handler(0, &fixed_word, &direct, NULL) == 26);
  assert(written_nack == RDM_NR_FORMAT_ERROR && set_calls == 1);
  rdm_parameter_definition_t label = shared_definition;
  label.set.request.format = "a";
  read_size = 1;
  assert(rdm_simple_response_handler(0, &label, &direct, NULL) == 24);
  assert(original[0] == request_data[0] && original[1] == 0);
  direct.pdl = read_size = 0;
  assert(rdm_simple_response_handler(0, &label, &direct, NULL) == 24);
  assert(original[0] == 0);

  reset();
  add_parameter(0, original, sizeof original, DMX_PARAMETER_TYPE_STATIC);
  devices[2] = devices[3] = devices[4] = true;
  fail_clone_device = 3;
  assert(all_set() == 26 && written_nack == RDM_NR_HARDWARE_FAULT);
  assert(mutation_count == 2 && !memcmp(original, request_data, sizeof original));
  assert(!memcmp(parameters[2][0].data, request_data, sizeof original));
  assert(!parameter_counts[3] && !parameter_counts[4]);
  fail_clone_device = DEVICE_COUNT;
  assert(all_set() == 24 && mutation_count == 6);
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
  assert(rdm_subdevice_parameter_clone(TEST_PORT, 2, TEST_PID));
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

  /* Sparse subdevices update independently; root and unimplemented PIDs are untouched. */
  reset();
  uint8_t root_static[2] = {8, 9};
  uint8_t first[2] = {0, 0};
  uint8_t third[2] = {0, 0};
  add_parameter(RDM_SUB_DEVICE_ROOT, root_static, sizeof(root_static),
                DMX_PARAMETER_TYPE_STATIC);
  add_parameter(1, first, sizeof(first), DMX_PARAMETER_TYPE_STATIC);
  add_parameter(3, third, sizeof(third), DMX_PARAMETER_TYPE_STATIC);
  devices[2] = true; /* Does not implement this PID and has no storage. */
  assert(dmx_parameter_add(TEST_PORT, 2, TEST_PID,
                         DMX_PARAMETER_TYPE_NULL, NULL, 0));
  assert(all_set() == 24);
  assert(first[0] == request_data[0] && third[0] == request_data[0]);
  assert(root_static[0] == request_data[0]);
  assert(root_static[1] == request_data[1]);
  assert(mutation_count == 3);

  /* Even an externally aliased STATIC subdevice is rejected before root changes. */
  reset();
  uint8_t aliased_root[2] = {4, 5};
  add_parameter(RDM_SUB_DEVICE_ROOT, aliased_root, sizeof(aliased_root),
                DMX_PARAMETER_TYPE_STATIC);
  add_parameter(1, aliased_root, sizeof(aliased_root), DMX_PARAMETER_TYPE_STATIC);
  assert(all_set() == 26 && written_nack == RDM_NR_HARDWARE_FAULT);
  assert(aliased_root[0] == 4 && aliased_root[1] == 5 && mutation_count == 0);

  /* Known storage errors are rejected before the first write. */
  reset();
  uint8_t root_ok[2] = {7, 7};
  uint8_t first_ok[2] = {0, 0};
  add_parameter(RDM_SUB_DEVICE_ROOT, root_ok, sizeof(root_ok),
                DMX_PARAMETER_TYPE_STATIC);
  add_parameter(1, first_ok, sizeof(first_ok), DMX_PARAMETER_TYPE_DYNAMIC);
  devices[3] = true;
  assert(dmx_parameter_add(TEST_PORT, 3, TEST_PID,
                           DMX_PARAMETER_TYPE_NULL, NULL, sizeof(request_data)));
  assert(rdm_definition_set(TEST_PORT, 3, TEST_PID, &shared_definition));
  assert(all_set() == 26 && written_nack == RDM_NR_HARDWARE_FAULT);
  assert(mutation_count == 0 && first_ok[0] == 0 && root_ok[0] == 7);

  /* An unexpected later write failure is NACKed; earlier writes are not rolled back. */
  reset();
  uint8_t root_late[2] = {6, 6};
  uint8_t earlier[2] = {0, 0};
  uint8_t later[2] = {0, 0};
  add_parameter(RDM_SUB_DEVICE_ROOT, root_late, sizeof(root_late),
                DMX_PARAMETER_TYPE_STATIC);
  add_parameter(1, earlier, sizeof(earlier), DMX_PARAMETER_TYPE_DYNAMIC);
  add_parameter(3, later, sizeof(later), DMX_PARAMETER_TYPE_DYNAMIC);
    fail_on_set_call = 3;
  assert(all_set() == 26 && written_nack == RDM_NR_HARDWARE_FAULT);

  uint8_t *earlier_data =
      dmx_parameter_get_data(TEST_PORT, 1, TEST_PID);
  uint8_t *later_data =
      dmx_parameter_get_data(TEST_PORT, 3, TEST_PID);

  assert(earlier_data != NULL && later_data != NULL);
  assert(earlier_data[0] == request_data[0]);
  assert(later_data[0] == 0);
  assert(root_late[0] == request_data[0] && mutation_count == 2);
  return 0;
}
