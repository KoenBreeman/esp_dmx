#!/bin/sh
# Targeted persistence host validation; BUILD_DIR must be outside the repository.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
R=$(cd "${1:?repository root required}" && pwd)
B=${BUILD_DIR:?set BUILD_DIR to an existing external build directory}
B=$(cd "$B" && pwd)
CC=${CC:-gcc}
export ASAN_OPTIONS="${ASAN_OPTIONS:-halt_on_error=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}"

python3 "$HERE/tools/extract_isr.py" "$R" "$B/isr_extract.inc" "$B/lifecycle_extract.inc"
compile() {
  "$CC" -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter \
    -Wno-sign-compare -Wno-missing-field-initializers -fsanitize=address,undefined \
    -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -DDMX_RX_POOL_HOST_TEST=1 -DESP_IDF_VERSION_MAJOR=5 \
    -DDMX_TEST_V51_NATIVE=1 -DDMX_TEST_V51_R166=1 \
    -DESP_DMX_V51_SESSION=1 -DESP_DMX_V51_METADATA=1 \
    -DESP_DMX_V51_CONTROLS=1 -DESP_DMX_V51_TAGS=1 -DESP_DMX_V51_DIAGNOSTICS=1 \
    -ffunction-sections -fdata-sections \
    -I "$HERE/mocks" -I "$B" -I "$HERE/host" -I "$HERE/tests" \
    -I "$R/tests/rx_runtime_mocks" -I "$R/tests" -I "$R/src" \
    -I "$R/src/dmx/include" -I "$R/src/rdm/include" -I "$R" \
    -include "$R/tests/assert.h" -include "$HERE/mocks/host_compat.h" "$@"
}

compile -fno-inline -c "$R/src/dmx/io.c" -o "$B/responder_io.o"
"${OBJCOPY:-objcopy}" --weaken-symbol=dmx_send_num_with_reason \
  --weaken-symbol=dmx_wait_sent "$B/responder_io.o"
compile -Wl,--gc-sections -no-pie \
  "$HERE/tests/test_persistence_r167a.c" "$B/responder_io.o" \
  "$R/src/rdm/responder.c" "$R/src/rdm/responder/utils.c" "$R/src/dmx/service.c" \
  "$R/src/dmx/parameter.c" "$R/src/dmx/device.c" \
  "$R/src/rdm/responder/dmx_setup.c" "$R/src/rdm/responder/product_info.c" \
  "$R/src/rdm/responder/device_control.c" "$R/src/rdm/responder/discovery.c" \
  "$R/src/rdm/responder/sensor_parameter.c" "$R/src/rdm/responder/queue_status.c" \
  "$R/src/rdm/responder/rdm_info.c" "$R/src/rdm/v51/rdm_v51_wire.c" \
  "$R/src/rdm/v51/rdm_v51_shapes.c" "$R/src/rdm/v51/rdm_v51_controls.c" \
  "$R/src/rdm/v51/rdm_v51_optional.c" "$R/src/rdm/v51/rdm_v51_providers.c" \
  "$R/src/rdm/v51/rdm_v51_responder.c" "$HERE/host/host_mocks.c" \
  "$R/src/dmx/rx_pool.c" "$R/src/rdm/driver.c" -o "$B/persistence"

"$B/persistence" "${2:-}"
