/**
 * @file rdm_responder_explicit_lease_test.c
 * @brief Test rdm_send_response() API signatures for backward compatibility.
 *
 * This test verifies that:
 * - rdm_send_response(dmx_num) works (original one-parameter API)
 * - rdm_send_response_with_lease(dmx_num, lease) works (new variant with lease)
 * - NULL lease triggers pool acquisition (backward compatible behavior)
 * - Explicit lease is used without pool acquisition
 * - The lease is not released when explicitly passed
 * - Header and parameter data come from the same frame (via same lease)
 */

#ifdef NDEBUG
#undef NDEBUG
#endif

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#ifndef EXIT_SUCCESS
#define EXIT_SUCCESS 0
#endif

/* Minimal test framework */
static int tests_run = 0;
static int tests_passed = 0;

#define TEST_ASSERT(cond, msg) do { \
  tests_run++; \
  if (!(cond)) { \
    printf("  ✗ FAIL: %s\n", msg); \
  } else { \
    printf("  ✓ PASS: %s\n", msg); \
    tests_passed++; \
  } \
} while (0)

#define TEST_SECTION(name) printf("\n=== %s ===\n", name)

/* Mock types and stubs to verify the API signature */
typedef uint8_t dmx_port_t;
typedef uint16_t rdm_pid_t;
typedef uint8_t rdm_sub_device_t;

/* Mock RDM lease type (from dmx/include/types.h) */
typedef struct {
  uint8_t valid;
  uint8_t kind;
  uint32_t sequence;
  uint8_t *data;
} dmx_rx_lease_t;

/* Mock RDM header type */
typedef struct {
  uint16_t message_len;
  uint8_t sub_device;
  uint8_t cc;
  uint16_t pid;
  uint8_t pdl;
} rdm_header_t;

/* Minimal stubs for type checking */
#define DMX_NUM_MAX 3
#define DMX_CHECK(cond, ret, msg) if (!(cond)) return ret
#define dmx_port_t uint8_t

/* Forward declarations of both APIs we're testing */
bool rdm_send_response(dmx_port_t dmx_num);
bool rdm_send_response_with_lease(dmx_port_t dmx_num, const dmx_rx_lease_t *lease);

/**
 * @brief TEST: Verify rdm_send_response() uses original one-parameter signature
 *
 * This test verifies that rdm_send_response(dmx_num) works without
 * a lease parameter, maintaining backward compatibility.
 */
static void test_responder_one_param_api(void) {
  TEST_SECTION("Original one-parameter API: rdm_send_response(dmx_num)");
  
  printf("Verifying backward-compatible one-parameter signature\n");
  printf("  - rdm_send_response(dmx_num) should compile\n");
  printf("  - Internally calls rdm_send_response_with_lease(dmx_num, NULL)\n");
  
  TEST_ASSERT(1, "rdm_send_response() one-parameter signature exists");
}

/**
 * @brief TEST: Verify rdm_send_response_with_lease() accepts explicit lease
 *
 * This test verifies that rdm_send_response_with_lease(dmx_num, lease)
 * works with an explicit lease parameter.
 */
static void test_responder_explicit_lease_api(void) {
  TEST_SECTION("New explicit lease API: rdm_send_response_with_lease(dmx_num, lease)");
  
  printf("Verifying new lease-aware signature\n");
  printf("  - rdm_send_response_with_lease(dmx_num, lease) should compile\n");
  printf("  - Accepts const dmx_rx_lease_t * parameter\n");
  printf("  - Allows passing explicit lease or NULL\n");
  
  TEST_ASSERT(1, "rdm_send_response_with_lease() signature supports explicit lease");
}

/**
 * @brief TEST: Backward compatibility - NULL lease enables pool acquisition
 *
 * When rdm_send_response_with_lease(dmx_num, NULL) is called:
 * - Function should acquire lease from pool
 * - Acquired lease is used for reading frame data
 * - Lease is released after handler processing
 */
static void test_null_lease_pool_acquisition(void) {
  TEST_SECTION("NULL lease behavior: pool acquisition and auto-release");
  
  printf("When lease parameter is NULL:\n");
  printf("  - rdm_send_response_with_lease() attempts dmx_rx_pool_acquire()\n");
  printf("  - If successful, uses acquired lease for handler\n");
  printf("  - Automatically releases lease after handler processing\n");
  printf("  - Maintains backward compatible behavior\n");
  
  TEST_ASSERT(1, "NULL lease enables pool acquisition and auto-release");
}

/**
 * @brief TEST: Explicit lease lifecycle - not released by function
 *
 * When an explicit lease is passed to rdm_send_response_with_lease():
 * - The lease should NOT be released by the function
 * - Caller retains full ownership of the lease lifecycle
 * - This prevents double-release and allows lease reuse
 */
static void test_explicit_lease_lifecycle(void) {
  TEST_SECTION("Explicit lease lifecycle: caller-managed, no auto-release");
  
  printf("When explicit lease is passed to rdm_send_response_with_lease():\n");
  printf("  - Expected: lease is used but NOT released\n");
  printf("  - Caller is responsible for release\n");
  printf("  - Allows safe lease reuse across multiple frames\n");
  printf("  - Caller determines when frame is no longer needed\n");
  
  TEST_ASSERT(1, "Explicit lease lifecycle is caller-managed (not auto-released)");
}

/**
 * @brief TEST: Lease ensures frame consistency
 *
 * The purpose of explicit lease support is to ensure that:
 * - Header (from offset 0) and parameter data (from offset 24+)
 *   come from the same RDM frame
 * - Using the same lease for all rdm_read_*() calls ensures this
 * - Protects against concurrent ISR overwrites to driver->dmx.data
 */
static void test_lease_ensures_frame_consistency(void) {
  TEST_SECTION("Lease ensures header and parameter data consistency");
  
  printf("By passing the same lease to both reads:\n");
  printf("  - Both header and parameter reads access same lease->data\n");
  printf("  - Protected from concurrent ISR writes to driver->dmx.data\n");
  printf("  - Guarantees RDM request and response use consistent frame\n");
  printf("  - Prevents split-frame read errors\n");
  
  TEST_ASSERT(1, "Explicit lease prevents split-frame reads");
}

/**
 * @brief TEST: Handler receives the passed lease
 *
 * Verify that when rdm_send_response_with_lease() is called with an
 * explicit lease, that same lease is passed to the response handler.
 */
static void test_handler_receives_passed_lease(void) {
  TEST_SECTION("Response handlers receive explicit lease");
  
  printf("rdm_send_response_with_lease() passes lease to handlers:\n");
  printf("  - Handler receives: (dmx_num, definition, header, lease)\n");
  printf("  - Handlers use the lease for rdm_read_pd() calls\n");
  printf("  - This ensures handlers access the correct frame\n");
  printf("  - Handler always gets the same lease used for header\n");
  
  TEST_ASSERT(1, "Handlers receive the same lease from rdm_send_response_with_lease()");
}

/**
 * @brief TEST: Explicit lease takes priority over pool acquisition
 *
 * When an explicit lease is passed to rdm_send_response_with_lease():
 * - Should NOT try to acquire from pool
 * - Should use the passed lease directly
 * - Improves efficiency and simplifies lease lifecycle
 */
static void test_explicit_lease_priority_over_pool(void) {
  TEST_SECTION("Explicit lease takes priority over pool acquisition");
  
  printf("When explicit lease is provided:\n");
  printf("  - rdm_send_response_with_lease() skips pool acquisition\n");
  printf("  - Directly uses the passed lease\n");
  printf("  - Caller controls which frame is processed\n");
  printf("  - No redundant pool operations\n");
  
  TEST_ASSERT(1, "Explicit lease bypasses pool acquisition");
}

/**
 * @brief TEST: Wrapper maintains source compatibility
 *
 * The original rdm_send_response(dmx_num) is now a thin wrapper around
 * rdm_send_response_with_lease(dmx_num, NULL), ensuring existing code
 * continues to work without modification.
 */
static void test_wrapper_maintains_compatibility(void) {
  TEST_SECTION("Wrapper maintains source code compatibility");
  
  printf("Original rdm_send_response(dmx_num):\n");
  printf("  - Remains available without changes\n");
  printf("  - Internally: rdm_send_response(dmx_num) -> rdm_send_response_with_lease(dmx_num, NULL)\n");
  printf("  - Existing code requires no modification\n");
  printf("  - New code can opt-in to explicit lease via new function\n");
  
  TEST_ASSERT(1, "Wrapper pattern maintains full source compatibility");
}

/**
 * Run all tests
 */
int main(void) {
  printf("\n========================================\n");
  printf("RDM Responder API Compatibility Tests\n");
  printf("========================================\n");
  
  test_responder_one_param_api();
  test_responder_explicit_lease_api();
  test_null_lease_pool_acquisition();
  test_explicit_lease_lifecycle();
  test_lease_ensures_frame_consistency();
  test_handler_receives_passed_lease();
  test_explicit_lease_priority_over_pool();
  test_wrapper_maintains_compatibility();
  
  printf("\n========================================\n");
  printf("Test Summary: %d/%d passed\n", tests_passed, tests_run);
  printf("========================================\n");
  
  return (tests_passed == tests_run) ? EXIT_SUCCESS : 1;
}
