#!/bin/sh
set -eu

echo "======================================"
echo "RDM Responder Production Code Tests"
echo "======================================"
echo ""
echo "Compiling and linking against actual production code:"
echo "  - src/rdm/driver.c (rdm_read_header, rdm_read_pd)"
echo "  - src/dmx/rx_pool.c (pool management)"
echo "  - Minimal stubs for FreeRTOS and hardware"
echo ""

gcc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  -Itests \
  src/dmx/rx_pool.c \
  src/rdm/driver.c \
  tests/rdm_responder_production_test.c \
  -o /tmp/esp_dmx_rdm_responder_production_test \
  2>&1

echo "✓ Compilation successful"
echo ""

echo "Running tests..."
/tmp/esp_dmx_rdm_responder_production_test

echo ""
echo "======================================"
echo "Tests completed successfully!"
echo "======================================"
