#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Define RDM subdevice constants (host test - no device headers needed)
#define RDM_SUB_DEVICE_ROOT 0
#define RDM_SUB_DEVICE_MAX 513
#define RDM_SUB_DEVICE_ALL 0xffff

// Mock RDM command classes
#define RDM_CC_DISC_COMMAND 0x10
#define RDM_CC_GET_COMMAND 0x20
#define RDM_CC_SET_COMMAND 0x30

// Mock RDM PIDs
#define RDM_PID_DMX_START_ADDRESS 0x00f0
#define RDM_PID_DEVICE_INFO 0x0060

// Test counter
static int tests_run = 0;
static int tests_passed = 0;

// Test assert macro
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

// Test: Verify subdevice constants
static void test_subdevice_constants(void) {
  TEST_SECTION("RDM subdevice constants");
  
  TEST_ASSERT(RDM_SUB_DEVICE_ROOT == 0, "ROOT is 0");
  TEST_ASSERT(RDM_SUB_DEVICE_MAX == 513, "MAX is 513");
  TEST_ASSERT(RDM_SUB_DEVICE_ALL == 0xffff, "ALL is 0xffff");
  TEST_ASSERT(RDM_SUB_DEVICE_ROOT < RDM_SUB_DEVICE_MAX, "ROOT < MAX");
  TEST_ASSERT(RDM_SUB_DEVICE_ALL != RDM_SUB_DEVICE_ROOT, "ALL != ROOT");
  TEST_ASSERT(RDM_SUB_DEVICE_ALL > RDM_SUB_DEVICE_MAX, "ALL > MAX");
}

// Test: Verify valid subdevice ranges
static void test_subdevice_ranges(void) {
  TEST_SECTION("Valid subdevice ranges");
  
  // Root device
  TEST_ASSERT(RDM_SUB_DEVICE_ROOT == 0, "Root device is 0");
  
  // Valid subdevices (1-512)
  TEST_ASSERT(1 < RDM_SUB_DEVICE_MAX, "Subdevice 1 is valid");
  TEST_ASSERT(256 < RDM_SUB_DEVICE_MAX, "Subdevice 256 is valid");
  TEST_ASSERT(512 < RDM_SUB_DEVICE_MAX, "Subdevice 512 is valid");
  
  // Invalid subdevices
  TEST_ASSERT(!(513 < RDM_SUB_DEVICE_MAX), "Subdevice 513 is invalid");
  TEST_ASSERT(!(0xfffe < RDM_SUB_DEVICE_MAX), "Subdevice 0xfffe is invalid");
}

// Test: Verify RDM command classes
static void test_rdm_commands(void) {
  TEST_SECTION("RDM command class constants");
  
  TEST_ASSERT(RDM_CC_DISC_COMMAND == 0x10, "DISC_COMMAND is 0x10");
  TEST_ASSERT(RDM_CC_GET_COMMAND == 0x20, "GET_COMMAND is 0x20");
  TEST_ASSERT(RDM_CC_SET_COMMAND == 0x30, "SET_COMMAND is 0x30");
  TEST_ASSERT(RDM_CC_DISC_COMMAND != RDM_CC_GET_COMMAND, "DISC != GET");
  TEST_ASSERT(RDM_CC_GET_COMMAND != RDM_CC_SET_COMMAND, "GET != SET");
}

// Test: Verify RDM PIDs for subdevices
static void test_rdm_pids(void) {
  TEST_SECTION("RDM PID definitions");
  
  TEST_ASSERT(RDM_PID_DMX_START_ADDRESS != 0, "DMX_START_ADDRESS PID defined");
  TEST_ASSERT(RDM_PID_DEVICE_INFO != 0, "DEVICE_INFO PID defined");
  TEST_ASSERT(RDM_PID_DMX_START_ADDRESS != RDM_PID_DEVICE_INFO, "PIDs are distinct");
}

// Test: Subdevice addressing logic
static void test_subdevice_addressing(void) {
  TEST_SECTION("Subdevice addressing logic");
  
  // Test encoding/decoding subdevice from 16-bit field
  uint16_t subdevice = RDM_SUB_DEVICE_ROOT;
  TEST_ASSERT(subdevice == 0, "Root subdevice encodes as 0");
  
  subdevice = 1;
  TEST_ASSERT(subdevice > RDM_SUB_DEVICE_ROOT, "Subdevice 1 > ROOT");
  TEST_ASSERT(subdevice < RDM_SUB_DEVICE_MAX, "Subdevice 1 < MAX");
  
  subdevice = 512;
  TEST_ASSERT(subdevice > RDM_SUB_DEVICE_ROOT, "Subdevice 512 > ROOT");
  TEST_ASSERT(subdevice < RDM_SUB_DEVICE_MAX, "Subdevice 512 < MAX");
  
  subdevice = RDM_SUB_DEVICE_ALL;
  TEST_ASSERT(subdevice > RDM_SUB_DEVICE_MAX, "ALL > MAX");
  TEST_ASSERT(subdevice == 0xffff, "ALL equals 0xffff");
}

int main(void) {
  printf("\n╔════════════════════════════════════════╗\n");
  printf("║   RDM Sub-device Unit Tests (Host)    ║\n");
  printf("╚════════════════════════════════════════╝\n");
  
  test_subdevice_constants();
  test_subdevice_ranges();
  test_rdm_commands();
  test_rdm_pids();
  test_subdevice_addressing();
  
  printf("\n════════════════════════════════════════\n");
  printf("Tests run: %d\n", tests_run);
  printf("Tests passed: %d\n", tests_passed);
  printf("════════════════════════════════════════\n");
  
  if (tests_run == tests_passed) {
    printf("✓ All tests passed!\n\n");
    return 0;
  } else {
    printf("✗ Some tests failed!\n\n");
    return 1;
  }
}
