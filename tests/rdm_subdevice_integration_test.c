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

// Mock RDM Response codes
#define RDM_RESPONSE_TYPE_ACK 0x00
#define RDM_RESPONSE_TYPE_NACK 0x01

// Mock RDM NACKs
#define RDM_NR_SUB_DEVICE_OUT_OF_RANGE 0x0003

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

// Mock device structure
typedef struct {
  uint16_t device_num;
  uint8_t mute_flag;
  uint8_t is_registered;
} mock_device_t;

// Mock device list
static mock_device_t devices[514];  // 0 = root, 1-512 = subdevices
static int device_count = 1;  // Root device always exists

// Initialize mock device list
static void init_devices(void) {
  memset(devices, 0, sizeof(devices));
  devices[0].device_num = RDM_SUB_DEVICE_ROOT;
  devices[0].is_registered = 1;
  devices[0].mute_flag = 0;
  device_count = 1;
}

// Register a subdevice
static int register_subdevice(uint16_t subdevice) {
  if (subdevice == 0 || subdevice == RDM_SUB_DEVICE_ALL) return 0;
  if (subdevice >= RDM_SUB_DEVICE_MAX) return 0;
  if (devices[subdevice].is_registered) return 1;
  
  devices[subdevice].device_num = subdevice;
  devices[subdevice].is_registered = 1;
  devices[subdevice].mute_flag = 0;
  device_count++;
  return 1;
}

// Check if subdevice exists
static int subdevice_exists(uint16_t subdevice) {
  if (subdevice == RDM_SUB_DEVICE_ROOT) return 1;
  if (subdevice == RDM_SUB_DEVICE_ALL) return 0;  // ALL is not an actual device
  if (subdevice >= RDM_SUB_DEVICE_MAX) return 0;
  return devices[subdevice].is_registered;
}

// Get response for invalid subdevice
static int get_subdevice_error(uint16_t subdevice, uint8_t command_class) {
  if (subdevice == RDM_SUB_DEVICE_ALL) {
    // GET to ALL is an error; SET to ALL is allowed
    if (command_class == RDM_CC_GET_COMMAND) {
      return RDM_NR_SUB_DEVICE_OUT_OF_RANGE;
    }
    return 0;  // No error for SET
  }
  
  if (!subdevice_exists(subdevice)) {
    return RDM_NR_SUB_DEVICE_OUT_OF_RANGE;
  }
  
  return 0;  // No error
}

// Test: Root device always exists
static void test_root_device_exists(void) {
  TEST_SECTION("Root device functionality");
  
  init_devices();
  
  TEST_ASSERT(subdevice_exists(RDM_SUB_DEVICE_ROOT), "Root device exists");
  TEST_ASSERT(!subdevice_exists(1), "Subdevice 1 does not exist initially");
  TEST_ASSERT(!subdevice_exists(512), "Subdevice 512 does not exist initially");
  TEST_ASSERT(!subdevice_exists(RDM_SUB_DEVICE_ALL), "ALL is not a device");
}

// Test: Subdevice registration
static void test_subdevice_registration(void) {
  TEST_SECTION("Subdevice registration");
  
  init_devices();
  
  TEST_ASSERT(!subdevice_exists(1), "Subdevice 1 not registered initially");
  TEST_ASSERT(register_subdevice(1), "Register subdevice 1");
  TEST_ASSERT(subdevice_exists(1), "Subdevice 1 exists after registration");
  
  TEST_ASSERT(register_subdevice(256), "Register subdevice 256");
  TEST_ASSERT(subdevice_exists(256), "Subdevice 256 exists");
  
  TEST_ASSERT(register_subdevice(512), "Register subdevice 512");
  TEST_ASSERT(subdevice_exists(512), "Subdevice 512 exists");
  
  TEST_ASSERT(device_count == 4, "Device count is 4 (root + 3 subdevices)");
}

// Test: Invalid subdevice registration
static void test_invalid_subdevice_registration(void) {
  TEST_SECTION("Invalid subdevice registration");
  
  init_devices();
  
  TEST_ASSERT(!register_subdevice(0), "Cannot register root (0)");
  TEST_ASSERT(!register_subdevice(513), "Cannot register out-of-range (513)");
  TEST_ASSERT(!register_subdevice(0xfffe), "Cannot register invalid (0xfffe)");
  TEST_ASSERT(!register_subdevice(RDM_SUB_DEVICE_ALL), "Cannot register ALL");
  
  TEST_ASSERT(device_count == 1, "Only root device registered");
}

// Test: ALL_SUBDEVICES handling for GET
static void test_all_subdevices_get(void) {
  TEST_SECTION("ALL_SUBDEVICES GET handling");
  
  init_devices();
  register_subdevice(1);
  register_subdevice(2);
  
  int error = get_subdevice_error(RDM_SUB_DEVICE_ALL, RDM_CC_GET_COMMAND);
  TEST_ASSERT(error == RDM_NR_SUB_DEVICE_OUT_OF_RANGE,
              "GET to ALL returns RDM_NR_SUB_DEVICE_OUT_OF_RANGE");
}

// Test: ALL_SUBDEVICES handling for SET
static void test_all_subdevices_set(void) {
  TEST_SECTION("ALL_SUBDEVICES SET handling");
  
  init_devices();
  register_subdevice(1);
  register_subdevice(2);
  
  int error = get_subdevice_error(RDM_SUB_DEVICE_ALL, RDM_CC_SET_COMMAND);
  TEST_ASSERT(error == 0, "SET to ALL is allowed (no error)");
}

// Test: Invalid subdevice error handling
static void test_invalid_subdevice_error(void) {
  TEST_SECTION("Invalid subdevice error handling");
  
  init_devices();
  
  int error = get_subdevice_error(1, RDM_CC_GET_COMMAND);
  TEST_ASSERT(error == RDM_NR_SUB_DEVICE_OUT_OF_RANGE,
              "GET to unregistered subdevice 1 returns error");
  
  register_subdevice(1);
  error = get_subdevice_error(1, RDM_CC_GET_COMMAND);
  TEST_ASSERT(error == 0, "GET to registered subdevice 1 succeeds");
  
  error = get_subdevice_error(2, RDM_CC_GET_COMMAND);
  TEST_ASSERT(error == RDM_NR_SUB_DEVICE_OUT_OF_RANGE,
              "GET to unregistered subdevice 2 returns error");
}

// Test: Multiple subdevices
static void test_multiple_subdevices(void) {
  TEST_SECTION("Multiple subdevices");
  
  init_devices();
  
  // Register multiple subdevices
  for (int i = 1; i <= 10; i++) {
    TEST_ASSERT(register_subdevice(i), "Register subdevice");
  }
  
  TEST_ASSERT(device_count == 11, "Device count is 11 (root + 10)");
  
  // Verify all exist
  for (int i = 1; i <= 10; i++) {
    TEST_ASSERT(subdevice_exists(i), "Subdevice exists");
  }
  
  // Verify unregistered don't exist
  TEST_ASSERT(!subdevice_exists(11), "Subdevice 11 does not exist");
  TEST_ASSERT(!subdevice_exists(512), "Subdevice 512 does not exist");
}

// Test: Boundary conditions
static void test_boundary_conditions(void) {
  TEST_SECTION("Boundary conditions");
  
  init_devices();
  
  TEST_ASSERT(subdevice_exists(0), "Root (0) exists");
  TEST_ASSERT(!subdevice_exists(513), "Out-of-range (513) invalid");
  TEST_ASSERT(!subdevice_exists(0xffff), "ALL (0xffff) invalid as device");
  
  TEST_ASSERT(register_subdevice(1), "Min valid subdevice (1)");
  TEST_ASSERT(register_subdevice(512), "Max valid subdevice (512)");
  TEST_ASSERT(!register_subdevice(513), "Above max (513) invalid");
}

int main(void) {
  printf("\n╔════════════════════════════════════════════════╗\n");
  printf("║   RDM Sub-device Integration Tests (Host)     ║\n");
  printf("╚════════════════════════════════════════════════╝\n");
  
  test_root_device_exists();
  test_subdevice_registration();
  test_invalid_subdevice_registration();
  test_all_subdevices_get();
  test_all_subdevices_set();
  test_invalid_subdevice_error();
  test_multiple_subdevices();
  test_boundary_conditions();
  
  printf("\n════════════════════════════════════════════════\n");
  printf("Tests run: %d\n", tests_run);
  printf("Tests passed: %d\n", tests_passed);
  printf("════════════════════════════════════════════════\n");
  
  if (tests_run == tests_passed) {
    printf("✓ All tests passed!\n\n");
    return 0;
  } else {
    printf("✗ Some tests failed!\n\n");
    return 1;
  }
}
