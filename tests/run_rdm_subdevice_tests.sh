#!/bin/sh
set -eu

echo "======================================"
echo "RDM Sub-device Tests"
echo "======================================"
echo ""

# Test 1: Basic RDM subdevice constants
echo "Building and running: RDM Sub-device Constants Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  tests/rdm_subdevice_test.c \
  -o /tmp/esp_dmx_rdm_subdevice_test

/tmp/esp_dmx_rdm_subdevice_test
echo ""

# Test 2: RDM subdevice integration tests
echo "Building and running: RDM Sub-device Integration Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  tests/rdm_subdevice_integration_test.c \
  -o /tmp/esp_dmx_rdm_subdevice_integration_test

/tmp/esp_dmx_rdm_subdevice_integration_test
echo ""

# Test 3: Production responder dispatch for sub-device addressing
echo "Building and running: Production RDM Responder Sub-device Dispatch Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Itests \
  -Isrc \
  tests/rdm_responder_subdevice_dispatch_test.c \
  -o /tmp/esp_dmx_rdm_responder_subdevice_dispatch_test

/tmp/esp_dmx_rdm_responder_subdevice_dispatch_test
echo ""

# Test 4: Production ALL-SET handler and explicit parameter-copy behavior
echo "Building and running: Production RDM ALL-SET Storage Test..."
cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Itests \
  -Isrc \
  tests/rdm_responder_all_set_test.c \
  -o /tmp/esp_dmx_rdm_responder_all_set_test

/tmp/esp_dmx_rdm_responder_all_set_test
echo ""

echo "======================================"
echo "Building and running: per-port sub-device index..."
cc -std=c11 -Wall -Wextra -Werror -pedantic -DDMX_HOST_TEST=1 \
  -Itests -Isrc tests/rdm_subdevice_index_test.c -o /tmp/esp_dmx_index_test
/tmp/esp_dmx_index_test
echo "All RDM Sub-device tests passed!"
echo "======================================"
