#!/bin/sh
set -eu

echo "======================================"
echo "RDM Controller Queue Tests"
echo "======================================"
echo ""

# Test 1: RDM Controller Queue API Tests (basic)
echo "Building and running: RDM Controller Queue API Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  tests/rdm_controller_queue_test.c \
  src/rdm/controller/queue.c \
  -o /tmp/esp_dmx_rdm_controller_queue_test

/tmp/esp_dmx_rdm_controller_queue_test
echo ""

# Test 2: RDM Controller Queue Integration Tests
echo "Building and running: RDM Controller Queue Integration Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  tests/rdm_controller_queue_integration_test.c \
  src/rdm/controller/queue.c \
  -o /tmp/esp_dmx_rdm_controller_queue_integration_test

/tmp/esp_dmx_rdm_controller_queue_integration_test
echo ""

echo "======================================"
echo "All RDM Controller Queue tests passed!"
echo "======================================"
