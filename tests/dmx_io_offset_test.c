
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dmx/include/driver.h"
#include "dmx/include/service.h"
#include "dmx/hal/include/uart.h"
#include "rdm/include/driver.h"

#define TEST_PORT 0

#define CHECK(condition)                                                   \
  do {                                                                     \
    if (!(condition)) {                                                    \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      return false;                                                        \
    }                                                                      \
  } while (0)

dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {0};

static dmx_driver_t test_driver;
static unsigned int active_guards;

bool dmx_driver_guard_acquire(dmx_port_t port,
                              dmx_driver_guard_t *guard) {
  if (port >= DMX_NUM_MAX || dmx_driver[port] == NULL) {
    return false;
  }

  guard->driver = dmx_driver[port];
  guard->port = port;
  active_guards++;
  return true;
}

void dmx_driver_guard_release(dmx_driver_guard_t *guard) {
  if (guard != NULL && guard->driver != NULL) {
    guard->driver = NULL;
    active_guards--;
  }
}

bool dmx_driver_is_installed(dmx_port_t port) {
  return port < DMX_NUM_MAX && dmx_driver[port] != NULL;
}

int dmx_uart_get_rts(dmx_port_t port) {
  (void)port;
  return 0;
}

void dmx_uart_set_rts(dmx_port_t port, int level) {
  (void)port;
  (void)level;
}

bool rdm_read_header_from_data(const uint8_t *data, size_t size,
                               rdm_header_t *header) {
  (void)data; (void)size; (void)header;
  return false;
}

static void setup_driver(void) {
  memset(&test_driver, 0, sizeof(test_driver));
  test_driver.dmx.status = DMX_STATUS_IDLE;
  test_driver.mux = (SemaphoreHandle_t)&test_driver;
  test_driver.rx_snapshot_size = DMX_PACKET_SIZE_MAX;
  dmx_driver[TEST_PORT] = &test_driver;
  active_guards = 0;

  for (size_t i = 0; i < DMX_PACKET_SIZE_MAX; i++) {
    test_driver.dmx.data[i] = (uint8_t)(i ^ 0xff);
    test_driver.rx_snapshot_data[i] = (uint8_t)i;
  }
}

static bool test_read_offset(void) {
  setup_driver();

  uint8_t destination[10] = {0};
  CHECK(dmx_read_offset(TEST_PORT, 0, destination, 10) == 10);
  CHECK(memcmp(destination, test_driver.rx_snapshot_data, 10) == 0);
  CHECK(active_guards == 0);
  return true;
}

static bool test_read_last_byte(void) {
  setup_driver();

  uint8_t value = 0;
  CHECK(dmx_read_offset(TEST_PORT, DMX_PACKET_SIZE_MAX - 1,
                        &value, 1) == 1);
  CHECK(value == test_driver.rx_snapshot_data[DMX_PACKET_SIZE_MAX - 1]);
  return true;
}

static bool test_read_clamps_size(void) {
  setup_driver();

  uint8_t destination[4] = {0xAA, 0xAA, 0xAA, 0xAA};
  CHECK(dmx_read_offset(TEST_PORT, DMX_PACKET_SIZE_MAX - 1,
                        destination, sizeof(destination)) == 1);
  CHECK(destination[0] == test_driver.rx_snapshot_data[DMX_PACKET_SIZE_MAX - 1]);
  CHECK(destination[1] == 0xAA);
  return true;
}

static bool test_read_invalid_offsets(void) {
  setup_driver();

  uint8_t value = 0;
  CHECK(dmx_read_offset(TEST_PORT, DMX_PACKET_SIZE_MAX, &value, 1) == 0);
  CHECK(dmx_read_offset(TEST_PORT, SIZE_MAX, &value, 1) == 0);
  return true;
}

static bool test_read_size_max(void) {
  setup_driver();

  uint8_t destination[DMX_PACKET_SIZE_MAX];
  memset(destination, 0, sizeof(destination));

  CHECK(dmx_read_offset(TEST_PORT, 0, destination, SIZE_MAX) ==
        DMX_PACKET_SIZE_MAX);
  CHECK(memcmp(destination, test_driver.rx_snapshot_data,
               DMX_PACKET_SIZE_MAX) == 0);
  return true;
}

static bool test_read_zero_size(void) {
  setup_driver();

  uint8_t value = 0xAA;
  CHECK(dmx_read_offset(TEST_PORT, 0, &value, 0) == 0);
  CHECK(value == 0xAA);
  return true;
}

static bool test_write_offset(void) {
  setup_driver();

  const uint8_t source[] = {10, 20, 30, 40};
  CHECK(dmx_write_offset(TEST_PORT, 5, source, sizeof(source)) ==
        sizeof(source));
  CHECK(memcmp(&test_driver.dmx.data[5], source, sizeof(source)) == 0);
  uint8_t received[sizeof(source)] = {0};
  CHECK(dmx_read_offset(TEST_PORT, 5, received, sizeof(received)) == sizeof(received));
  CHECK(memcmp(received, &test_driver.rx_snapshot_data[5], sizeof(received)) == 0);
  CHECK(memcmp(received, source, sizeof(received)) != 0);
  CHECK(active_guards == 0);
  return true;
}

static bool test_write_last_byte(void) {
  setup_driver();

  const uint8_t value = 0xE7;
  CHECK(dmx_write_offset(TEST_PORT, DMX_PACKET_SIZE_MAX - 1,
                         &value, 1) == 1);
  CHECK(test_driver.dmx.data[DMX_PACKET_SIZE_MAX - 1] == value);
  return true;
}

static bool test_write_clamps_size(void) {
  setup_driver();

  const uint8_t source[] = {0xA1, 0xB2, 0xC3, 0xD4};
  CHECK(dmx_write_offset(TEST_PORT, DMX_PACKET_SIZE_MAX - 1,
                         source, sizeof(source)) == 1);
  CHECK(test_driver.dmx.data[DMX_PACKET_SIZE_MAX - 1] == source[0]);
  return true;
}

static bool test_write_invalid_offsets(void) {
  setup_driver();

  const uint8_t value = 0x55;
  CHECK(dmx_write_offset(TEST_PORT, DMX_PACKET_SIZE_MAX, &value, 1) == 0);
  CHECK(dmx_write_offset(TEST_PORT, SIZE_MAX, &value, 1) == 0);
  return true;
}

static bool test_write_size_max(void) {
  setup_driver();

  uint8_t source[DMX_PACKET_SIZE_MAX];
  for (size_t i = 0; i < sizeof(source); i++) {
    source[i] = (uint8_t)(255U - (unsigned int)(i & 0xFFU));
  }

  CHECK(dmx_write_offset(TEST_PORT, 0, source, SIZE_MAX) ==
        DMX_PACKET_SIZE_MAX);
  CHECK(memcmp(test_driver.dmx.data, source, sizeof(source)) == 0);
  return true;
}

static bool test_write_zero_size(void) {
  setup_driver();

  const uint8_t value = 0x55;
  const uint8_t original = test_driver.dmx.data[0];

  CHECK(dmx_write_offset(TEST_PORT, 0, &value, 0) == 0);
  CHECK(test_driver.dmx.data[0] == original);
  return true;
}

int main(void) {
  struct test_case {
    const char *name;
    bool (*run)(void);
  };

  const struct test_case tests[] = {
      {"read offset", test_read_offset},
      {"read last byte", test_read_last_byte},
      {"read clamps size", test_read_clamps_size},
      {"read invalid offsets", test_read_invalid_offsets},
      {"read SIZE_MAX", test_read_size_max},
      {"read zero size", test_read_zero_size},
      {"write offset", test_write_offset},
      {"write last byte", test_write_last_byte},
      {"write clamps size", test_write_clamps_size},
      {"write invalid offsets", test_write_invalid_offsets},
      {"write SIZE_MAX", test_write_size_max},
      {"write zero size", test_write_zero_size},
  };

  size_t failures = 0;

  for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
    if (tests[i].run()) {
      printf("PASS: %s\n", tests[i].name);
    } else {
      fprintf(stderr, "FAIL: %s\n", tests[i].name);
      failures++;
    }
  }

  dmx_driver[TEST_PORT] = NULL;

  if (failures != 0 || active_guards != 0) {
    fprintf(stderr, "%zu failure(s), %u active guard(s)\n",
            failures, active_guards);
    return EXIT_FAILURE;
  }

  printf("All DMX I/O offset tests passed.\n");
  return EXIT_SUCCESS;
}
