#!/bin/sh
set -eu

echo "======================================"
echo "RDM Lease Integration Tests"
echo "======================================"
echo ""

# Test 1: Mock lease flow test
echo "Building and running: RDM Lease Integration Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  -Itests \
  tests/rdm_lease_integration_test.c \
  -o /tmp/esp_dmx_rdm_lease_integration_test

/tmp/esp_dmx_rdm_lease_integration_test
echo ""

# Test 2: Production lease behavior test
echo "Building and running: RDM Production Lease Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  -Itests \
  tests/rdm_production_lease_test.c \
  -o /tmp/esp_dmx_rdm_production_lease_test

/tmp/esp_dmx_rdm_production_lease_test
echo ""

# Test 3: RDM driver read functions test
echo "Building and running: RDM Driver Read Functions Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -Isrc \
  -Itests \
  tests/rdm_driver_read_functions_test.c \
  -o /tmp/esp_dmx_rdm_driver_read_functions_test

/tmp/esp_dmx_rdm_driver_read_functions_test
echo ""

# Test 4: RDM driver read real functions test (actual production implementations)
echo "Building and running: RDM Driver Read Real Functions Test..."
cc -std=c99 -Wall -Wextra -pedantic \
  -Isrc \
  -Itests \
  tests/rdm_driver_read_real_functions_test.c \
  -o /tmp/esp_dmx_rdm_driver_read_real_functions_test

/tmp/esp_dmx_rdm_driver_read_real_functions_test
echo ""

echo "======================================"
echo "All RDM Lease tests passed!"
echo "======================================"
