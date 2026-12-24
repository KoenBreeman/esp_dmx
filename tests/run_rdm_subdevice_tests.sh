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
  -Isrc/dmx/include -Isrc/rdm/include tests/rdm_responder_all_set_test.c tests/rdm_driver_accessible_stub.c \
  -o /tmp/esp_dmx_rdm_responder_all_set_test

/tmp/esp_dmx_rdm_responder_all_set_test
echo ""

echo "======================================"
echo "Building and running: per-port sub-device index..."
cc -std=c11 -Wall -Wextra -Werror -pedantic -DDMX_HOST_TEST=1 \
  -Itests -Isrc tests/rdm_subdevice_index_test.c -o /tmp/esp_dmx_index_test
/tmp/esp_dmx_index_test
# Run leak checks on Linux Actions runners. Local hosts can opt in.
sanitize=${DMX_INDEX_SANITIZE:-auto}
if [ "$sanitize" = 1 ] || { [ "$sanitize" = auto ] &&
     [ "${GITHUB_ACTIONS:-}" = true ] && [ "${RUNNER_OS:-}" = Linux ]; }; then
  echo "Checking registry lifetime with ASan, UBSan and leak detection..."
  scratch=$(mktemp -d "${TMPDIR:-/tmp}/esp_dmx_index.XXXXXX")
  trap 'rm -f "$scratch/index" && rmdir "$scratch"' EXIT
  cc -std=c11 -g -O1 -Wall -Wextra -Werror -pedantic -DDMX_HOST_TEST=1 \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -Itests -Isrc tests/rdm_subdevice_index_test.c -o "$scratch/index"
  ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}detect_leaks=1" "$scratch/index"
fi
echo "All RDM Sub-device tests passed!"
echo "======================================"
