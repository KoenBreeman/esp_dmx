#!/bin/bash

# Run RDM driver lease production code tests
# Tests real src/rdm/driver.c functions with actual src/dmx/rx_pool.c

set -e

echo "Building RDM driver lease production code tests..."

gcc \
  -std=c99 \
  -Wall -Wextra -Werror \
  -Wno-unused-parameter \
  -Wno-missing-braces \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -Isrc \
  -Itests/freertos \
  -Itests \
  -o tests/bin/rdm_driver_lease_production_test \
  tests/rdm_driver_lease_production_test.c \
  src/dmx/rx_pool.c

echo "Running tests..."
tests/bin/rdm_driver_lease_production_test
