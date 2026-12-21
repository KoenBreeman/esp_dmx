#ifdef NDEBUG
#undef NDEBUG
#endif

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dmx/include/device.h"
#include "dmx/include/driver.h"
#include "dmx/include/parameter.h"
#include "dmx/include/service.h"
#include "rdm/include/driver.h"
#include "rdm/responder/include/dmx_setup.h"
#include "rdm/responder/include/utils.h"

static const rdm_parameter_definition_t *registered_definition;

static rdm_dmx_personality_description_t response;
static uint8_t requested_personality;

static size_t response_length;
static int ack_count;
static int nack_count;
static rdm_nr_t last_nack_reason;
static bool fail_read_pd;
static bool return_null_description;
static const char *override_description;

static void *registered_data;
static size_t registered_data_size;
static int registered_data_type;
static dmx_device_num_t registered_device_num;

static const char *const descriptions[] = {
    "Compact",
    "Extended fixture personality",
};

static const size_t footprints[] = {8, 24};

bool dmx_driver_guard_acquire(dmx_port_t port, dmx_driver_guard_t *guard) {
  guard->port = port;
  return true;
}

void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  (void)guard;
}

bool dmx_driver_is_installed(dmx_port_t port) {
  return port == 0;
}

bool dmx_parameter_exists(dmx_port_t port, rdm_sub_device_t sub_device,
                          rdm_pid_t pid) {
  (void)port;
  (void)sub_device;
  (void)pid;

  return false;
}

bool dmx_parameter_add(dmx_port_t port, dmx_device_num_t device_num,
                       rdm_pid_t pid, int type, void *data, size_t size) {
  (void)port;
  (void)pid;

  registered_device_num = device_num;
  registered_data_type = type;
  registered_data = data;
  registered_data_size = size;

  return true;
}

bool rdm_definition_set(dmx_port_t port, rdm_sub_device_t sub_device,
                        rdm_pid_t pid,
                        const rdm_parameter_definition_t *definition) {
  (void)port;
  (void)sub_device;
  (void)pid;

  registered_definition = definition;

  return true;
}

bool rdm_callback_set(dmx_port_t port, rdm_sub_device_t sub_device,
                      rdm_pid_t pid, rdm_callback_t callback, void *context) {
  (void)port;
  (void)sub_device;
  (void)pid;
  (void)callback;
  (void)context;

  return true;
}

size_t rdm_read_pd(dmx_port_t port, const dmx_rx_lease_t *lease,
                   const char *format, void *destination, size_t size) {
  (void)port;
  (void)lease;

  if (fail_read_pd || strcmp(format, "b$") != 0 ||
      size < sizeof(requested_personality)) {
    return 0;
  }

  *(uint8_t *)destination = requested_personality;

  return sizeof(requested_personality);
}

/* Host-only compatibility bridge for the production lease-aware reader. */
size_t rdm_read_pd_with_lease(dmx_port_t port, const dmx_rx_lease_t *lease,
                              const char *format, void *destination, size_t size) {
  return rdm_read_pd(port, lease, format, destination, size);
}

uint8_t dmx_get_personality_count(dmx_port_t port) {
  (void)port;

  return (uint8_t)(sizeof(descriptions) / sizeof(descriptions[0]));
}

size_t dmx_get_footprint(dmx_port_t port, uint8_t personality_num) {
  (void)port;

  if (personality_num == 0 ||
      personality_num > sizeof(footprints) / sizeof(footprints[0])) {
    return 0;
  }

  return footprints[personality_num - 1];
}

const char *dmx_get_personality_description(dmx_port_t port,
                                            uint8_t personality_num) {
  (void)port;

  if (return_null_description || personality_num == 0 ||
      personality_num > sizeof(descriptions) / sizeof(descriptions[0])) {
    return NULL;
  }

  if (override_description != NULL) {
    return override_description;
  }

  return descriptions[personality_num - 1];
}

size_t rdm_write_ack(dmx_port_t port, const rdm_header_t *header,
                     const char *format, const void *pd, size_t pdl) {
  (void)port;
  (void)header;

  assert(strcmp(format, "bwa") == 0);
  assert(pdl == sizeof(response));

  memcpy(&response, pd, sizeof(response));

  response_length = pdl;
  ack_count++;

  return pdl;
}

size_t rdm_write_nack_reason(dmx_port_t port, const rdm_header_t *header,
                             rdm_nr_t reason) {
  (void)port;
  (void)header;

  last_nack_reason = reason;
  nack_count++;

  return 1;
}

/* Sanitizer instrumentation can retain unrelated registration callbacks.
 * These paths are outside this fixture and must never be invoked. */
uint8_t dmx_get_current_personality(dmx_port_t port) {
  (void)port;
  abort();
}

bool dmx_sub_device_exists(dmx_port_t port, dmx_device_num_t sd) {
  (void)port; (void)sd;
  abort();
}

dmx_parameter_t *dmx_parameter_get_entry(dmx_port_t port, dmx_device_num_t sd,
                                        rdm_pid_t pid) {
  (void)port; (void)sd; (void)pid;
  abort();
}

bool rdm_subdevice_parameter_clone(dmx_port_t port, rdm_sub_device_t sub,
                                   rdm_pid_t pid) {
  (void)port; (void)sub; (void)pid;
  abort();
}

size_t dmx_parameter_copy(dmx_port_t port, rdm_sub_device_t sub,
                          rdm_pid_t pid, void *destination, size_t size) {
  (void)port; (void)sub; (void)pid; (void)destination; (void)size;
  abort();
}

size_t dmx_parameter_set(dmx_port_t port, rdm_sub_device_t sub,
                         rdm_pid_t pid, const void *value, size_t size) {
  (void)port; (void)sub; (void)pid; (void)value; (void)size;
  abort();
}

size_t rdm_simple_response_handler(dmx_port_t port,
    const rdm_parameter_definition_t *definition, const rdm_header_t *header,
    const dmx_rx_lease_t *lease) {
  (void)port; (void)definition; (void)header; (void)lease;
  abort();
}

static void check_personality_response(uint8_t personality_num) {
  rdm_header_t header = {.pdl = 1};

  header.sub_device = RDM_SUB_DEVICE_ROOT;
  requested_personality = personality_num;
  fail_read_pd = false;

  memset(&response, 0xA5, sizeof(response));

  response_length = 0;
  ack_count = 0;
  nack_count = 0;

  const size_t written = registered_definition->get.handler(
      0, registered_definition, &header, NULL);

  assert(written == sizeof(response));
  assert(response_length == sizeof(response));
  assert(ack_count == 1);
  assert(nack_count == 0);

  assert(response.personality_num == personality_num);
  assert(response.footprint == footprints[personality_num - 1]);

  const char *expected = descriptions[personality_num - 1];
  const size_t text_length = strlen(expected);

  assert(memcmp(response.description, expected, text_length) == 0);

  for (size_t i = text_length; i < sizeof(response.description); ++i) {
    assert(response.description[i] == '\0');
  }
}

static void check_nack(uint8_t personality_num,
                       rdm_sub_device_t sub_device,
                       bool read_failure, uint8_t pdl,
                       rdm_nr_t expected_reason) {
  rdm_header_t header = {.pdl = 1};

  header.sub_device = sub_device;
  header.pdl = pdl;
  requested_personality = personality_num;
  fail_read_pd = read_failure;

  response_length = 0;
  ack_count = 0;
  nack_count = 0;

  const size_t written = registered_definition->get.handler(
      0, registered_definition, &header, NULL);

  assert(written == 1);
  assert(ack_count == 0);
  assert(response_length == 0);
  assert(nack_count == 1);
  assert(last_nack_reason == expected_reason);

  fail_read_pd = false;
}

int main(void) {
  rdm_dmx_personality_description_t registered[2] = {
      {
          .personality_num = 1,
          .footprint = 8,
          .description = "Compact",
      },
      {
          .personality_num = 2,
          .footprint = 24,
          .description = "Extended fixture personality",
      },
  };

  assert(rdm_register_dmx_personality_description(
      0, registered, 2, NULL, NULL));

  /* Registration checks. */
  assert(registered_definition != NULL);
  assert(registered_definition->get.handler != NULL);
  assert(registered_data == registered);
  assert(registered_data_size == sizeof(registered));
  assert(registered_device_num == RDM_SUB_DEVICE_ROOT);
  assert(registered_data_type == DMX_PARAMETER_TYPE_DYNAMIC);

  /* Successful GET responses. */
  check_personality_response(1);
  check_personality_response(2);

  /* Personality number zero is out of range. */
  check_nack(0, RDM_SUB_DEVICE_ROOT, false, 1,
             RDM_NR_DATA_OUT_OF_RANGE);

  /* Personality number above the registered count is out of range. */
  check_nack(3, RDM_SUB_DEVICE_ROOT, false, 1,
             RDM_NR_DATA_OUT_OF_RANGE);

  /* Personality descriptions are only available on the root sub-device. */
  check_nack(1, (rdm_sub_device_t)(RDM_SUB_DEVICE_ROOT + 1), false, 1,
             RDM_NR_DATA_OUT_OF_RANGE);

  /* A failed request-PD read must return a format-error NACK. */
  check_nack(1, RDM_SUB_DEVICE_ROOT, true, 1,
             RDM_NR_FORMAT_ERROR);

  check_nack(1, RDM_SUB_DEVICE_ROOT, false, 0, RDM_NR_FORMAT_ERROR);
  check_nack(1, RDM_SUB_DEVICE_ROOT, false, 2, RDM_NR_FORMAT_ERROR);

  /* A NULL description must produce a zero-filled description field. */
  {
    rdm_header_t header = {.pdl = 1};
    header.sub_device = RDM_SUB_DEVICE_ROOT;
    requested_personality = 1;
    fail_read_pd = false;
    return_null_description = true;
    memset(&response, 0xA5, sizeof(response));
    response_length = 0;
    ack_count = 0;
    nack_count = 0;

    const size_t written = registered_definition->get.handler(
        0, registered_definition, &header, NULL);

    assert(written == sizeof(response));
    assert(ack_count == 1);
    assert(nack_count == 0);
    assert(response.personality_num == 1);
    assert(response.footprint == footprints[0]);
    for (size_t i = 0; i < sizeof(response.description); ++i) {
      assert(response.description[i] == '\0');
    }
    return_null_description = false;
  }

  /* Exactly 33 bytes: bounded copy without requiring a source terminator. */
  {
    char exact_limit[RDM_ASCII_SIZE_MAX];
    memset(exact_limit, 'X', sizeof(exact_limit));
    override_description = exact_limit;
    requested_personality = 1;
    memset(&response, 0xA5, sizeof(response));
    ack_count = 0;
    nack_count = 0;

    rdm_header_t header = {.pdl = 1};
    header.sub_device = RDM_SUB_DEVICE_ROOT;
    const size_t written = registered_definition->get.handler(
        0, registered_definition, &header, NULL);

    assert(written == sizeof(response));
    assert(ack_count == 1 && nack_count == 0);
    for (size_t i = 0; i < sizeof(response.description); ++i) {
      assert(response.description[i] == 'X');
    }
  }

  /* Longer descriptions must be truncated to the 33-byte field. */
  {
    char long_description[RDM_ASCII_SIZE_MAX + 15];
    memset(long_description, 'Y', sizeof(long_description));
    override_description = long_description;
    requested_personality = 1;
    memset(&response, 0xA5, sizeof(response));
    ack_count = 0;
    nack_count = 0;

    rdm_header_t header = {.pdl = 1};
    header.sub_device = RDM_SUB_DEVICE_ROOT;
    const size_t written = registered_definition->get.handler(
        0, registered_definition, &header, NULL);

    assert(written == sizeof(response));
    assert(ack_count == 1 && nack_count == 0);
    for (size_t i = 0; i < sizeof(response.description); ++i) {
      assert(response.description[i] == 'Y');
    }
  }
  override_description = NULL;

  puts("RDM personality description response tests passed.");

  return 0;
}
