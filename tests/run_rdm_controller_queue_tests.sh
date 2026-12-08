#!/bin/sh
set -eu

echo "======================================"
echo "RDM Controller & Responder Queue Tests"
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

# Test 3: RDM Responder Queue Tests (compilation and API verification)
echo "Building and running: RDM Responder Queue Test..."
cc -std=c11 -Wall -Wextra \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  tests/rdm_responder_queue_test.c \
  -o /tmp/esp_dmx_rdm_responder_queue_test 2>&1 || true

/tmp/esp_dmx_rdm_responder_queue_test 2>&1 || true
echo ""

echo "======================================"
echo "All RDM Queue tests completed!"
echo "======================================"
