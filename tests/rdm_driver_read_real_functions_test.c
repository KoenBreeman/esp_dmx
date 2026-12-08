/**
 * @file rdm_driver_read_real_functions_test.c
 * @brief Test rdm_get_rx_data() - the shared lease-access logic.
 * 
 * This test verifies the core lease-selection logic that is shared by
 * rdm_read_header() and rdm_read_pd() in production code.
 * 
 * The shared logic is in src/rdm/lease_access.h (rdm_get_rx_data).
 * Tests verify:
 * - Lease is used when valid and RDM type
 * - Fallback to driver buffer when lease invalid or non-RDM
 * - Lease data is protected from ISR updates to driver buffer
 * - Sequential frame processing maintains isolation
 */

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <assert.h>

/* Import production types and declarations */
#include "dmx/include/types.h"
#include "dmx/include/service.h"
#include "rdm/include/types.h"
#include "rdm/include/driver.h"

/* Stub missing ESP-IDF attributes */
#define IRAM_ATTR
#define DMX_ISR_ATTR IRAM_ATTR

/* Shared lease-access logic from production code */
#include "../../src/rdm/lease_access.h"

/* TEST SUITE */
typedef struct { int passed; int failed; } results_t;
static results_t results = {0, 0};

#define ASSERT(cond, msg) do { if (!(cond)) { printf("  X FAIL: %s\n", msg); results.failed++; return; } } while(0)
#define PASS() do { printf("  + PASS\n"); results.passed++; } while(0)

/**
 * Test 1: rdm_get_rx_data() uses lease when available and valid RDM type
 */
void test_rdm_get_rx_data_uses_lease_when_valid(void) {
  printf("TEST: rdm_get_rx_data() uses lease when valid\n");
  dmx_driver_t driver = {0};
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  lease_buffer[0] = 0xCC;
  
  driver.rx_current_rdm_lease.valid = true;
  driver.rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver.rx_current_rdm_lease.data = lease_buffer;
  
  driver.dmx.data[0] = 0xBB;
  
  const uint8_t *data = rdm_get_rx_data(&driver);
  ASSERT(data == lease_buffer, "Should use lease data");
  ASSERT(data[0] == 0xCC, "Should read lease byte");
  PASS();
}

/**
 * Test 2: rdm_get_rx_data() falls back to driver buffer when lease invalid
 */
void test_rdm_get_rx_data_fallback_when_no_lease(void) {
  printf("TEST: rdm_get_rx_data() falls back to driver buffer\n");
  dmx_driver_t driver = {0};
  driver.dmx.data[0] = 0xDD;
  driver.rx_current_rdm_lease.valid = false;
  
  const uint8_t *data = rdm_get_rx_data(&driver);
  ASSERT(data == driver.dmx.data, "Should fall back to driver buffer");
  ASSERT(data[0] == 0xDD, "Should read driver buffer byte");
  PASS();
}

/**
 * Test 3: rdm_get_rx_data() falls back when lease is non-RDM type
 */
void test_rdm_get_rx_data_fallback_non_rdm_lease(void) {
  printf("TEST: rdm_get_rx_data() falls back for non-RDM lease\n");
  dmx_driver_t driver = {0};
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  lease_buffer[0] = 0xAA;
  
  driver.dmx.data[0] = 0xEE;
  driver.rx_current_rdm_lease.valid = true;
  driver.rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_DMX;  /* Non-RDM */
  driver.rx_current_rdm_lease.data = lease_buffer;
  
  const uint8_t *data = rdm_get_rx_data(&driver);
  ASSERT(data == driver.dmx.data, "Should fall back for non-RDM lease");
  ASSERT(data[0] == 0xEE, "Should read driver buffer byte");
  PASS();
}

/**
 * Test 4: Lease data is protected from concurrent ISR updates
 */
void test_rdm_get_rx_data_lease_isolation(void) {
  printf("TEST: Lease data isolated from driver buffer changes\n");
  dmx_driver_t driver = {0};
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  
  /* Initialize lease with specific pattern */
  for (int i = 0; i < 100; i++) {
    lease_buffer[i] = 0xAA + (i & 0xFF);
  }
  
  driver.rx_current_rdm_lease.valid = true;
  driver.rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver.rx_current_rdm_lease.data = lease_buffer;
  
  /* Simulate ISR updating driver buffer */
  for (int i = 0; i < 100; i++) {
    driver.dmx.data[i] = 0xFF;
  }
  
  /* Verify lease data is unchanged */
  const uint8_t *data = rdm_get_rx_data(&driver);
  ASSERT(data == lease_buffer, "Should still use lease");
  ASSERT(data[0] == 0xAA, "Lease data unchanged");
  ASSERT(data[50] == (uint8_t)(0xAA + 50), "Lease data unchanged");
  PASS();
}

/**
 * Test 5: Multiple sequential frame processing
 * - First frame uses lease
 * - Second frame arrives, ISR updates driver buffer
 * - First frame still protected by its lease
 */
void test_rdm_get_rx_data_sequential_frames(void) {
  printf("TEST: Sequential frame processing with lease protection\n");
  dmx_driver_t driver = {0};
  
  /* Frame 1: RDM lease */
  uint8_t lease1[DMX_PACKET_SIZE_MAX];
  lease1[23] = 0x0A;  /* PDL = 10 */
  for (int i = 24; i < 34; i++) lease1[i] = (uint8_t)(0xAA + (i & 0xFF));
  
  driver.rx_current_rdm_lease.valid = true;
  driver.rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver.rx_current_rdm_lease.data = lease1;
  
  /* Verify frame 1 is accessible */
  const uint8_t *data1 = rdm_get_rx_data(&driver);
  ASSERT(data1[23] == 0x0A, "Frame 1 PDL correct");
  
  /* Simulate ISR receiving frame 2 (non-RDM) in driver buffer */
  driver.dmx.data[23] = 0x20;  /* Different PDL */
  for (int i = 24; i < 54; i++) driver.dmx.data[i] = 0xFF;
  
  /* Frame 1 lease still valid, should not use driver buffer */
  const uint8_t *data1_still = rdm_get_rx_data(&driver);
  ASSERT(data1_still == lease1, "Frame 1 still uses its lease");
  ASSERT(data1_still[23] == 0x0A, "Frame 1 PDL unchanged");
  
  PASS();
}

/**
 * Test 6: Lease becomes invalid, then driver buffer is used
 */
void test_rdm_get_rx_data_lease_invalidation(void) {
  printf("TEST: Switching from lease to driver buffer\n");
  dmx_driver_t driver = {0};
  uint8_t lease_buffer[DMX_PACKET_SIZE_MAX];
  lease_buffer[0] = 0x11;
  
  /* Initially using lease */
  driver.rx_current_rdm_lease.valid = true;
  driver.rx_current_rdm_lease.kind = DMX_RX_FRAME_KIND_RDM;
  driver.rx_current_rdm_lease.data = lease_buffer;
  driver.dmx.data[0] = 0x22;
  
  const uint8_t *data1 = rdm_get_rx_data(&driver);
  ASSERT(data1[0] == 0x11, "Initially using lease");
  
  /* Lease invalidated (e.g., returned to pool) */
  driver.rx_current_rdm_lease.valid = false;
  
  const uint8_t *data2 = rdm_get_rx_data(&driver);
  ASSERT(data2 == driver.dmx.data, "Now using driver buffer");
  ASSERT(data2[0] == 0x22, "Reading from driver buffer");
  
  PASS();
}

int main(void) {
  printf("\n==== RDM rdm_get_rx_data() Lease-Access Logic Test ====\n\n");
  
  test_rdm_get_rx_data_uses_lease_when_valid();
  test_rdm_get_rx_data_fallback_when_no_lease();
  test_rdm_get_rx_data_fallback_non_rdm_lease();
  test_rdm_get_rx_data_lease_isolation();
  test_rdm_get_rx_data_sequential_frames();
  test_rdm_get_rx_data_lease_invalidation();
  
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
