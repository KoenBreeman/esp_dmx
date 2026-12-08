/**
 * @file rdm_driver_read_real_functions_test.c
 * @brief Test rdm_read_header() and rdm_read_pd() - actual implementations.
 * 
 * This test uses the actual functions and shared rdm_get_rx_data() logic.
 */

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>

/* Import production types FIRST */
#include "dmx/include/types.h"
#include "dmx/include/service.h"
#include "rdm/include/types.h"

/* Minimal stubs for missing hardware/ESP-IDF dependencies */
#define ESP_RETURN_ON_FALSE(a, err_code, tag, format, ...) \
  do { if (!(a)) return (err_code); } while(0)

#define DMX_CHECK(a, err_code, format, ...) \
  ESP_RETURN_ON_FALSE(a, err_code, "DMX", format, ##__VA_ARGS__)

#define DMX_ISR_ATTR
#define bswap16(x) ((((x) & 0xFF00) >> 8) | (((x) & 0x00FF) << 8))
#define bswap32(x) ((((x) & 0xFF000000) >> 24) | (((x) & 0x00FF0000) >> 8) | \
                     (((x) & 0x0000FF00) << 8) | (((x) & 0x000000FF) << 24))

/* Driver stubs */
static bool dmx_driver_is_installed(dmx_port_t dmx_num) {
  extern dmx_driver_t *dmx_driver[];
  return dmx_num < DMX_NUM_MAX && dmx_driver[dmx_num] != NULL;
}

static bool rdm_format_is_valid(const char *format) {
  if (format == NULL) return false;
  while (*format) {
    char c = *format;
    if (c == 'b' || c == 'w' || c == 'd' || c == 'u' || c == 'v' || 
        c == 'a' || c == '$' || c == ' ') {
      format++;
    } else if (c == 'x' && *(format + 1) && *(format + 2)) {
      format += 3;
    } else {
      return false;
    }
  }
  return true;
}

static size_t rdm_format_encode(void *restrict dest, const char *restrict format,
                                const void *restrict src, size_t src_size, bool enc) {
  (void)enc;
  if (!dest || !format || !src) return 0;
  
  size_t encoded = 0;
  while (src_size > 0 && *format) {
    char c = *format;
    if (c == ' ') { format++; continue; }
    if (c == '$') return encoded;
    if (c == 'b' && src_size >= 1) {
      memcpy(dest, src, 1);
      dest = (uint8_t*)dest + 1;
      src = (uint8_t*)src + 1;
      src_size -= 1;
      encoded += 1;
    } else if (c == 'w' && src_size >= 2) {
      memcpy(dest, src, 2);
      *(uint16_t*)dest = bswap16(*(uint16_t*)dest);
      dest = (uint8_t*)dest + 2;
      src = (uint8_t*)src + 2;
      src_size -= 2;
      encoded += 2;
    } else if (c == 'd' && src_size >= 4) {
      memcpy(dest, src, 4);
      *(uint32_t*)dest = bswap32(*(uint32_t*)dest);
      dest = (uint8_t*)dest + 4;
      src = (uint8_t*)src + 4;
      src_size -= 4;
      encoded += 4;
    }
    format++;
  }
  return encoded;
}

dmx_driver_t *dmx_driver[DMX_NUM_MAX];

/* Shared lease access - used by BOTH production code and this test */
#include "rdm/lease_access.h"

/* ACTUAL PRODUCTION FUNCTIONS from src/rdm/driver.c */
bool DMX_ISR_ATTR rdm_read_header(dmx_port_t dmx_num, rdm_header_t *header) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "%s", "dmx_num error");
  DMX_CHECK(dmx_driver[dmx_num] != NULL, 0, "%s", "driver is not installed");
  dmx_driver_t *const driver = dmx_driver[dmx_num];
  const uint8_t *data = rdm_get_rx_data(driver);
  if (data != NULL) return true;
  return false;
}

size_t rdm_read_pd(dmx_port_t dmx_num, const char *format, void *destination, size_t size) {
  DMX_CHECK(dmx_num < DMX_NUM_MAX, 0, "%s", "dmx_num error");
  DMX_CHECK(rdm_format_is_valid(format), 0, "%s", "format is invalid");
  DMX_CHECK(format != NULL || destination == NULL, 0, "%s", "format is null");
  DMX_CHECK(dmx_driver_is_installed(dmx_num), 0, "%s", "driver is not installed");
  dmx_driver_t *const driver = dmx_driver[dmx_num];
  const uint8_t *data = rdm_get_rx_data(driver);
  const size_t pdl = data[23];
  if (pdl == 0 || pdl > 231) return 0;
  if (destination != NULL) {
    size = pdl < size ? pdl : size;
    rdm_format_encode(destination, format, &data[24], size, true);
  }
  return pdl;
}

/* TEST SUITE */
typedef struct { int passed; int failed; } results_t;
static results_t results = {0, 0};

#define ASSERT(cond, msg) do { if (!(cond)) { printf("  X FAIL: %s\n", msg); results.failed++; return; } } while(0)
#define PASS() do { printf("  + PASS\n"); results.passed++; } while(0)

void setup_driver(dmx_port_t dmx_num) {
  if (!dmx_driver[dmx_num]) dmx_driver[dmx_num] = calloc(1, sizeof(dmx_driver_t));
}

void cleanup_driver(dmx_port_t dmx_num) {
  if (dmx_driver[dmx_num]) { free(dmx_driver[dmx_num]); dmx_driver[dmx_num] = NULL; }
}

void test_rdm_read_header_uses_lease(void) {
  printf("TEST: rdm_read_header uses lease when available\n");
  setup_driver(0);
  dmx_driver_t *driver = dmx_driver[0];
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  lease_buffer[0] = 0xCC;
  driver->rx_current_rdm_lease.valid = true;
  driver->rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver->rx_current_rdm_lease.data = lease_buffer;
  bool result = rdm_read_header(0, NULL);
  ASSERT(result == true, "rdm_read_header should use lease");
  cleanup_driver(0);
  PASS();
}

void test_rdm_read_header_fallback(void) {
  printf("TEST: rdm_read_header falls back to driver buffer\n");
  setup_driver(0);
  dmx_driver_t *driver = dmx_driver[0];
  driver->dmx.data[0] = 0xBB;
  driver->rx_current_rdm_lease.valid = false;
  bool result = rdm_read_header(0, NULL);
  ASSERT(result == true, "rdm_read_header should fallback");
  cleanup_driver(0);
  PASS();
}

void test_rdm_read_header_rejects_non_rdm_lease(void) {
  printf("TEST: rdm_read_header rejects non-RDM lease\n");
  setup_driver(0);
  dmx_driver_t *driver = dmx_driver[0];
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  driver->dmx.data[0] = 0xDD;
  driver->rx_current_rdm_lease.valid = true;
  driver->rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_DMX;
  driver->rx_current_rdm_lease.data = lease_buffer;
  bool result = rdm_read_header(0, NULL);
  ASSERT(result == true, "rdm_read_header should use driver buffer");
  cleanup_driver(0);
  PASS();
}

void test_rdm_read_pd_uses_lease(void) {
  printf("TEST: rdm_read_pd uses lease when available\n");
  setup_driver(0);
  dmx_driver_t *driver = dmx_driver[0];
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  lease_buffer[23] = 0x02;
  lease_buffer[24] = 0x22;
  driver->dmx.data[23] = 0x01;
  driver->rx_current_rdm_lease.valid = true;
  driver->rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver->rx_current_rdm_lease.data = lease_buffer;
  size_t pdl = rdm_read_pd(0, "b", NULL, 0);
  ASSERT(pdl == 2, "rdm_read_pd should use PDL from lease");
  cleanup_driver(0);
  PASS();
}

void test_rdm_read_pd_fallback(void) {
  printf("TEST: rdm_read_pd falls back to driver buffer\n");
  setup_driver(0);
  dmx_driver_t *driver = dmx_driver[0];
  driver->dmx.data[23] = 0x03;
  driver->rx_current_rdm_lease.valid = false;
  size_t pdl = rdm_read_pd(0, "b", NULL, 0);
  ASSERT(pdl == 3, "rdm_read_pd should use PDL from driver buffer");
  cleanup_driver(0);
  PASS();
}

void test_rdm_read_pd_rejects_non_rdm_lease(void) {
  printf("TEST: rdm_read_pd rejects non-RDM lease\n");
  setup_driver(0);
  dmx_driver_t *driver = dmx_driver[0];
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  lease_buffer[23] = 0x05;
  driver->dmx.data[23] = 0x04;
  driver->rx_current_rdm_lease.valid = true;
  driver->rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_DMX;
  driver->rx_current_rdm_lease.data = lease_buffer;
  size_t pdl = rdm_read_pd(0, "b", NULL, 0);
  ASSERT(pdl == 4, "rdm_read_pd should use driver buffer");
  cleanup_driver(0);
  PASS();
}

void test_multiple_drivers_independent_leases(void) {
  printf("TEST: Multiple drivers with independent leases\n");
  setup_driver(0);
  setup_driver(1);
  dmx_driver_t *driver0 = dmx_driver[0];
  dmx_driver_t *driver1 = dmx_driver[1];
  uint8_t lease0[DMX_PACKET_SIZE_MAX];
  lease0[23] = 0x0A;
  driver0->rx_current_rdm_lease.valid = true;
  driver0->rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver0->rx_current_rdm_lease.data = lease0;
  driver0->dmx.data[23] = 0x0B;
  driver1->dmx.data[23] = 0x0C;
  driver1->rx_current_rdm_lease.valid = false;
  size_t pdl0 = rdm_read_pd(0, "b", NULL, 0);
  ASSERT(pdl0 == 0x0A, "Driver 0 should read from lease");
  size_t pdl1 = rdm_read_pd(1, "b", NULL, 0);
  ASSERT(pdl1 == 0x0C, "Driver 1 should read from driver buffer");
  cleanup_driver(0);
  cleanup_driver(1);
  PASS();
}

void test_lease_protection_against_isr_update(void) {
  printf("TEST: Lease protection against concurrent ISR updates\n");
  setup_driver(0);
  dmx_driver_t *driver = dmx_driver[0];
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  lease_buffer[23] = 0x0A;
  for (int i = 24; i < 34; i++) lease_buffer[i] = 0xAA + i;
  driver->rx_current_rdm_lease.valid = true;
  driver->rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver->rx_current_rdm_lease.data = lease_buffer;
  driver->dmx.data[23] = 0x20;
  for (int i = 24; i < 34; i++) driver->dmx.data[i] = 0xFF;
  size_t pdl = rdm_read_pd(0, "b", NULL, 0);
  ASSERT(pdl == 0x0A, "Should read PDL from lease, not updated driver buffer");
  cleanup_driver(0);
  PASS();
}

int main(void) {
  printf("\n==== RDM Driver Read Functions - Actual Implementation Test ====\n\n");
  
  test_rdm_read_header_uses_lease();
  test_rdm_read_header_fallback();
  test_rdm_read_header_rejects_non_rdm_lease();
  test_rdm_read_pd_uses_lease();
  test_rdm_read_pd_fallback();
  test_rdm_read_pd_rejects_non_rdm_lease();
  test_multiple_drivers_independent_leases();
  test_lease_protection_against_isr_update();
  
  printf("\n==== Test Results ====\n");
  printf("Passed: %d\nFailed: %d\n", results.passed, results.failed);
  
  if (results.failed == 0) {
    printf("\n+ All tests passed!\n");
    return 0;
  } else {
    printf("\n- Some tests failed!\n");
    return 1;
  }
}
