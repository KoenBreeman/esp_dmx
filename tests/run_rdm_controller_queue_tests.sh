#!/bin/sh
set -eu

# Use fresh binaries and fail the workflow on every compile or test failure.
build_dir=$(mktemp -d "${TMPDIR:-/tmp}/esp_dmx_queue.XXXXXX")
trap 'rm -rf "$build_dir"' 0
trap 'exit 1' HUP INT TERM

echo 'Building and running: RDM Controller Queue API Test...'
cc -std=c11 -Wall -Wextra -Werror -DDMX_HOST_TEST=1 \
  -Isrc -Itests tests/rdm_controller_queue_test.c \
  -o "$build_dir/controller_api"
timeout 15s "$build_dir/controller_api"

echo 'Building and running: RDM Controller Queue Integration Test...'
cc -std=c11 -Wall -Wextra -Werror -DDMX_HOST_TEST=1 \
  -Itests/driver_semaphore_test_mocks -Itests -Isrc -include tests/assert.h \
  tests/rdm_controller_queue_integration_test.c src/rdm/controller/queue.c \
  -o "$build_dir/controller_integration"
timeout 15s "$build_dir/controller_integration"

echo 'Building and running: Production RDM Responder Queue Test...'
cc -std=c11 -Wall -Wextra -Werror -pedantic -DDMX_HOST_TEST=1 \
  -Itests/driver_semaphore_test_mocks -Itests -Isrc \
  -include tests/assert.h \
  tests/rdm_responder_queue_test.c src/rdm/responder/queue_status.c \
  -o "$build_dir/responder_queue"
timeout 15s "$build_dir/responder_queue"

echo 'All RDM queue tests passed!'
