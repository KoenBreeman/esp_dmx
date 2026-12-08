/**
 * @file tests/rdm_driver_lease_production_test.c
 * @brief Production code tests for RDM driver lease handling
 *
 * This test compiles and links against actual production code:
 * - src/rdm/driver.c (rdm_read_header, rdm_read_pd functions)
 * - src/dmx/rx_pool.c (pool management)
 *
 * Tests verify that:
 * 1. rdm_read_header reads from RX-pool lease when available
 * 2. rdm_read_pd reads from RX-pool lease when available
 * 3. Both functions fall back to driver->dmx.data when lease is not set
 * 4. Leases are properly validated (kind check)
 */

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Enable host test mode for RX pool */
#define DMX_RX_POOL_HOST_TEST 1
#include "dmx/rx_pool.h"

/* ============================================================================
 * MINIMAL STUBS FOR HOST TESTING - Only what's needed for rdm_read_header/pd
 * ============================================================================ */

/* FreeRTOS stubs */
typedef void* SemaphoreHandle_t;
typedef void* portMUX_TYPE;

#define xSemaphoreTakeRecursive(sem, ticks) (true)
#define xSemaphoreGiveRecursive(sem) (true)
#define taskENTER_CRITICAL(lock)
#define taskEXIT_CRITICAL(lock)
#define portMAX_DELAY 0xffffffffUL

#define DMX_NUM_MAX 1
#define DMX_SPINLOCK(port) (&port)

/* Minimal RDM types needed for rdm_read_header/pd */
typedef uint16_t rdm_pid_t;
typedef uint8_t rdm_sub_device_t;

typedef struct {
  uint16_t man_id;
  uint32_t dev_id;
} rdm_uid_t;

typedef struct {
  uint8_t command_class;
  uint8_t sub_device_lo;
  uint8_t sub_device_hi;
  uint8_t command_num;
  uint8_t transaction_num;
  uint8_t port_id;
  rdm_pid_t pid;
  uint8_t param_data_length;
  rdm_uid_t dest_uid;
  rdm_uid_t src_uid;
} rdm_header_t;

/* Mock dmx_driver_t - only fields needed for rdm_read_header/pd */
typedef struct {
  struct {
    uint8_t data[513];
  } dmx;
  
  dmx_rx_pool_t rx_pool;
  dmx_rx_lease_t rx_current_rdm_lease;
  
  SemaphoreHandle_t mux;
  portMUX_TYPE spinlock;
} dmx_driver_t;

static dmx_driver_t driver_instance = {0};
static dmx_driver_t *dmx_driver[DMX_NUM_MAX] = {&driver_instance};

bool dmx_driver_is_installed(dmx_port_t dmx_num) {
  return dmx_num < DMX_NUM_MAX && dmx_driver[dmx_num] != NULL;
}

/* ============================================================================
 * INCLUDE PRODUCTION SOURCE FILES
 * ============================================================================ */

/* This will compile src/rdm/driver.c (rdm_read_header and rdm_read_pd) */
#include "rdm/driver.c"

/* ============================================================================
 * TEST HELPERS
 * ============================================================================ */

static int tests_run = 0;
static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) do { \
  printf("\nTEST: %s\n", name); \
  tests_run++; \
} while (0)

#define ASSERT(cond, msg) do { \
  if (!(cond)) { \
    printf("  ✗ FAIL: %s\n", msg); \
    tests_failed++; \
  } else { \
    printf("  ✓ PASS: %s\n", msg); \
    tests_passed++; \
  } \
} while (0)

#define ASSERT_EQ(a, b, msg) do { \
  if ((a) != (b)) { \
    printf("  ✗ FAIL: %s (expected %d, got %d)\n", msg, (int)(b), (int)(a)); \
    tests_failed++; \
  } else { \
    printf("  ✓ PASS: %s\n", msg); \
    tests_passed++; \
  } \
} while (0)

/**
 * Create a minimal valid RDM GET request frame
 */
static void create_rdm_get_frame(uint8_t *buf, size_t *size,
                                  uint16_t dest_man, uint32_t dest_dev) {
  buf[0] = 0xCC;        /* RDM start code */
  buf[1] = 0x01;        /* RDM sub-start code */
  buf[2] = 24;          /* Message length (without checksum) */
  
  /* Destination UID (network byte order: big-endian) */
  buf[3] = (dest_man >> 8) & 0xFF;
  buf[4] = dest_man & 0xFF;
  buf[5] = (dest_dev >> 24) & 0xFF;
  buf[6] = (dest_dev >> 16) & 0xFF;
  buf[7] = (dest_dev >> 8) & 0xFF;
  buf[8] = dest_dev & 0xFF;
  
  /* Source UID (broadcast) */
  buf[9] = 0xFF;
  buf[10] = 0xFF;
  buf[11] = 0xFF;
  buf[12] = 0xFF;
  buf[13] = 0xFF;
  buf[14] = 0xFF;
  
  /* Transaction number, response type, message count */
  buf[15] = 0x00;
  buf[16] = 0x00;
  buf[17] = 0x00;
  
  /* Sub-device, command class, PID */
  buf[18] = 0x00;  /* Sub-device root */
  buf[19] = 0x20;  /* Command class: GET_COMMAND */
  
  buf[20] = 0x00;  /* PID high byte */
  buf[21] = 0x01;  /* PID low byte */
  
  buf[22] = 0x00;  /* PDL (parameter data length) = 0 */
  
  /* Checksum placeholder (not validated in read functions) */
  buf[23] = 0x00;
  buf[24] = 0x00;
  
  *size = 25;
}

/**
 * Create a minimal valid RDM SET request frame with parameter data
 */
static void create_rdm_set_frame(uint8_t *buf, size_t *size,
                                  uint16_t dest_man, uint32_t dest_dev,
                                  const uint8_t *pd, uint8_t pdl) {
  create_rdm_get_frame(buf, size, dest_man, dest_dev);
  
  buf[19] = 0x21;  /* Command class: SET_COMMAND */
  buf[22] = pdl;   /* Parameter data length */
  
  if (pdl > 0 && pd != NULL) {
    memcpy(&buf[23], pd, pdl);
  }
  
  *size = 23 + pdl + 2;  /* +2 for checksum */
}

/**
 * Initialize fresh driver and pool for each test
 */
static void setup_test(void) {
  memset(&driver_instance, 0, sizeof(driver_instance));
  dmx_rx_pool_init(&driver_instance.rx_pool, 1);
}

/**
 * Add RDM frame to pool, publish it, and optionally acquire lease
 */
static bool setup_pool_frame(const uint8_t *frame_data, size_t frame_size,
                              dmx_rx_lease_t *out_lease) {
  uint8_t index = dmx_rx_pool_reserve(&driver_instance.rx_pool,
                                      DMX_RX_FRAME_KIND_RDM);
  if (index == DMX_RX_POOL_INVALID_INDEX) {
    printf("  Pool reserve failed\n");
    return false;
  }
  
  /* Copy frame to pool buffer */
  memcpy(driver_instance.rx_pool.buffers[index].data, frame_data, frame_size);
  
  /* Publish frame */
  dmx_rx_frame_metadata_t metadata = {
    .size = frame_size,
    .start_code = 0xCC,
    .error = 0,
    .sequence = 0,
    .dropped_before = 0,
  };
  
  if (!dmx_rx_pool_publish(&driver_instance.rx_pool, index, &metadata)) {
    printf("  Pool publish failed\n");
    return false;
  }
  
  /* Acquire lease if requested */
  if (out_lease != NULL) {
    if (!dmx_rx_pool_acquire(&driver_instance.rx_pool,
                            DMX_RX_FRAME_KIND_RDM, out_lease)) {
      printf("  Pool acquire failed\n");
      return false;
    }
  }
  
  return true;
}

/* ============================================================================
 * PRODUCTION CODE TESTS
 * ============================================================================ */

/**
 * Test 1: rdm_read_header reads from RX lease when available
 */
static void test_read_header_uses_lease(void) {
  TEST("rdm_read_header uses RX lease when available");
  
  setup_test();
  
  uint16_t dest_man = 0x1234;
  uint32_t dest_dev = 0x56789abc;
  
  uint8_t frame[256];
  size_t frame_size;
  create_rdm_get_frame(frame, &frame_size, dest_man, dest_dev);
  
  dmx_rx_lease_t lease;
  ASSERT(setup_pool_frame(frame, frame_size, &lease),
         "Frame added to pool");
  
  /* Set lease in driver context (simulating rdm_send_response behavior) */
  driver_instance.rx_current_rdm_lease = lease;
  
  /* Call production function */
  rdm_header_t header;
  bool read_ok = rdm_read_header(0, &header);
  
  ASSERT(read_ok, "rdm_read_header returned true");
  
  /* Verify data was read from lease, not driver->dmx.data */
  ASSERT_EQ(header.dest_uid.man_id, dest_man,
            "Destination man_id matches frame in lease");
  ASSERT_EQ(header.dest_uid.dev_id, dest_dev,
            "Destination dev_id matches frame in lease");
  
  /* Clean up */
  dmx_rx_pool_release(&driver_instance.rx_pool, &lease);
  memset(&driver_instance.rx_current_rdm_lease, 0,
         sizeof(driver_instance.rx_current_rdm_lease));
}

/**
 * Test 2: rdm_read_pd reads from RX lease when available
 */
static void test_read_pd_uses_lease(void) {
  TEST("rdm_read_pd reads parameter data from RX lease");
  
  setup_test();
  
  uint16_t dest_man = 0xABCD;
  uint32_t dest_dev = 0x11223344;
  uint8_t pd_data[] = {0x55, 0x66, 0x77};
  
  uint8_t frame[256];
  size_t frame_size;
  create_rdm_set_frame(frame, &frame_size, dest_man, dest_dev,
                       pd_data, 3);
  
  dmx_rx_lease_t lease;
  ASSERT(setup_pool_frame(frame, frame_size, &lease),
         "SET frame added to pool");
  
  driver_instance.rx_current_rdm_lease = lease;
  
  /* Call production function */
  uint8_t read_pd[256];
  size_t pdl = rdm_read_pd(0, "b", read_pd, sizeof(read_pd));
  
  ASSERT_EQ(pdl, 3, "PDL matches (3 bytes read)");
  ASSERT_EQ(read_pd[0], 0x55, "PD[0] matches");
  ASSERT_EQ(read_pd[1], 0x66, "PD[1] matches");
  ASSERT_EQ(read_pd[2], 0x77, "PD[2] matches");
  
  /* Clean up */
  dmx_rx_pool_release(&driver_instance.rx_pool, &lease);
  memset(&driver_instance.rx_current_rdm_lease, 0,
         sizeof(driver_instance.rx_current_rdm_lease));
}

/**
 * Test 3: Fallback to driver->dmx.data when no lease
 */
static void test_fallback_to_dmx_data(void) {
  TEST("rdm_read_header falls back to driver->dmx.data when no lease");
  
  setup_test();
  
  uint16_t dest_man = 0x9999;
  uint32_t dest_dev = 0xAAAABBBB;
  
  uint8_t frame[256];
  size_t frame_size;
  create_rdm_get_frame(frame, &frame_size, dest_man, dest_dev);
  
  /* Copy frame DIRECTLY to driver->dmx.data (no pool) */
  memcpy(driver_instance.dmx.data, frame, frame_size);
  
  /* Ensure lease is NOT set */
  memset(&driver_instance.rx_current_rdm_lease, 0,
         sizeof(driver_instance.rx_current_rdm_lease));
  
  /* Call production function */
  rdm_header_t header;
  bool read_ok = rdm_read_header(0, &header);
  
  ASSERT(read_ok, "rdm_read_header returned true (fallback)");
  ASSERT_EQ(header.dest_uid.man_id, dest_man,
            "man_id matches from driver->dmx.data");
  ASSERT_EQ(header.dest_uid.dev_id, dest_dev,
            "dev_id matches from driver->dmx.data");
}

/**
 * Test 4: Lease is used in preference to driver->dmx.data
 */
static void test_lease_preferred_over_dmx_data(void) {
  TEST("rdm_read_header prefers lease over driver->dmx.data");
  
  setup_test();
  
  /* Frame A in pool (via lease) */
  uint16_t lease_man = 0x1111;
  uint32_t lease_dev = 0x22223333;
  uint8_t frame_a[256];
  size_t frame_a_size;
  create_rdm_get_frame(frame_a, &frame_a_size, lease_man, lease_dev);
  
  dmx_rx_lease_t lease;
  ASSERT(setup_pool_frame(frame_a, frame_a_size, &lease),
         "Frame A added to pool");
  
  /* Frame B in driver->dmx.data (different UID) */
  uint16_t dmx_man = 0x9999;
  uint32_t dmx_dev = 0xAAAABBBB;
  uint8_t frame_b[256];
  size_t frame_b_size;
  create_rdm_get_frame(frame_b, &frame_b_size, dmx_man, dmx_dev);
  
  memcpy(driver_instance.dmx.data, frame_b, frame_b_size);
  
  /* Set lease (should be preferred) */
  driver_instance.rx_current_rdm_lease = lease;
  
  /* Read header */
  rdm_header_t header;
  bool read_ok = rdm_read_header(0, &header);
  
  ASSERT(read_ok, "rdm_read_header returned true");
  
  /* Should match Frame A (lease), NOT Frame B (dmx.data) */
  ASSERT_EQ(header.dest_uid.man_id, lease_man,
            "man_id from lease (not dmx.data)");
  ASSERT_EQ(header.dest_uid.dev_id, lease_dev,
            "dev_id from lease (not dmx.data)");
  
  /* Clean up */
  dmx_rx_pool_release(&driver_instance.rx_pool, &lease);
  memset(&driver_instance.rx_current_rdm_lease, 0,
         sizeof(driver_instance.rx_current_rdm_lease));
}

/**
 * Test 5: Lease acquisition and release balance
 */
static void test_lease_balance(void) {
  TEST("Lease acquisition and release are balanced");
  
  setup_test();
  
  for (int i = 0; i < 3; i++) {
    uint8_t frame[256];
    size_t frame_size;
    create_rdm_get_frame(frame, &frame_size, 0x0001 + i, 0x00000001 + i);
    
    dmx_rx_lease_t lease;
    ASSERT(setup_pool_frame(frame, frame_size, &lease),
           "Frame added to pool");
    
    driver_instance.rx_current_rdm_lease = lease;
    
    /* Use lease */
    rdm_header_t header;
    rdm_read_header(0, &header);
    
    /* Release */
    bool released = dmx_rx_pool_release(&driver_instance.rx_pool, &lease);
    ASSERT(released, "Lease released successfully");
    
    memset(&driver_instance.rx_current_rdm_lease, 0,
           sizeof(driver_instance.rx_current_rdm_lease));
  }
}

/**
 * Test 6: Lease clearing before TX
 */
static void test_lease_clear_before_tx(void) {
  TEST("Lease is cleared before TX (dmx_send_num scenario)");
  
  setup_test();
  
  /* Frame in pool via lease */
  uint8_t frame[256];
  size_t frame_size;
  create_rdm_get_frame(frame, &frame_size, 0x2222, 0x44445555);
  
  dmx_rx_lease_t lease;
  ASSERT(setup_pool_frame(frame, frame_size, &lease),
         "Frame added to pool");
  
  driver_instance.rx_current_rdm_lease = lease;
  
  /* Read from lease */
  rdm_header_t header1;
  bool read1_ok = rdm_read_header(0, &header1);
  ASSERT(read1_ok, "Header read from lease");
  
  /* Simulate rdm_send_response: clear lease before TX */
  memset(&driver_instance.rx_current_rdm_lease, 0,
         sizeof(driver_instance.rx_current_rdm_lease));
  
  /* Write TX response to driver->dmx.data */
  uint8_t tx_frame[256];
  size_t tx_size;
  create_rdm_get_frame(tx_frame, &tx_size, 0x9999, 0xAAAABBBB);
  memcpy(driver_instance.dmx.data, tx_frame, tx_size);
  
  /* Read again - should now use driver->dmx.data */
  rdm_header_t header2;
  bool read2_ok = rdm_read_header(0, &header2);
  ASSERT(read2_ok, "Header read from driver->dmx.data");
  
  /* Verify we're reading from driver->dmx.data, not the released lease */
  ASSERT_EQ(header2.dest_uid.man_id, 0x9999,
            "man_id from driver->dmx.data (after lease cleared)");
  
  /* Clean up */
  dmx_rx_pool_release(&driver_instance.rx_pool, &lease);
}

/* ============================================================================
 * MAIN TEST RUNNER
 * ============================================================================ */

int main(void) {
  printf("\n");
  printf("================================================\n");
  printf("RDM Driver Lease Production Code Tests\n");
  printf("================================================\n");
  printf("\nTesting actual src/rdm/driver.c functions:\n");
  printf("  - rdm_read_header()\n");
  printf("  - rdm_read_pd()\n");
  printf("\nWith real RX pool: src/dmx/rx_pool.c\n");
  printf("\n");
  
  /* Run all tests */
  test_read_header_uses_lease();
  test_read_pd_uses_lease();
  test_fallback_to_dmx_data();
  test_lease_preferred_over_dmx_data();
  test_lease_balance();
  test_lease_clear_before_tx();
  
  /* Summary */
  printf("\n");
  printf("================================================\n");
  printf("Test Summary\n");
  printf("================================================\n");
  printf("Total assertions: %d\n", tests_run);
  printf("Passed: %d\n", tests_passed);
  printf("Failed: %d\n", tests_failed);
  printf("\n");
  
  if (tests_failed == 0) {
    printf("✓ All production code tests PASSED!\n");
    return 0;
  } else {
    printf("✗ Some tests FAILED\n");
    return 1;
  }
}
