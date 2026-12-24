#!/bin/sh
# Production ISR/consumer/controller host regression. Not a hardware test.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
R=$(cd "${1:-$HERE/../..}" && pwd)
CC=${CC:-gcc}
if [ -n "${BUILD_DIR:-}" ]; then
  B=$BUILD_DIR
  mkdir -p "$B"
else
  B=$(mktemp -d "${TMPDIR:-/tmp}/esp_dmx_isr_regression.XXXXXX")
  trap 'rm -rf -- "$B"' EXIT
fi
B=$(cd "$B" && pwd)
export ASAN_OPTIONS="${ASAN_OPTIONS:-halt_on_error=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}"
echo "esp_dmx @ $(git -C "$R" rev-parse HEAD) ($CC)"
python3 "$HERE/tools/extract_isr.py" "$R" "$B/isr_extract.inc" "$B/lifecycle_extract.inc"
compile() {
  "$CC" -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter \
    -Wno-sign-compare -Wno-missing-field-initializers -fsanitize=address,undefined \
    -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -DDMX_RX_POOL_HOST_TEST=1 -DESP_IDF_VERSION_MAJOR=5 \
    -I "$HERE/mocks" -I "$B" -I "$HERE/host" -I "$HERE/tests" \
    -I "$R/tests/rx_runtime_mocks" -I "$R/tests" -I "$R/src" \
    -I "$R/src/dmx/include" -I "$R/src/rdm/include" -I "$R" \
    -include "$R/tests/assert.h" -include "$HERE/mocks/host_compat.h" "$@"
}
rc=0
run() {
  name=$1; shift
  echo "== $name"
  if compile "$@" "$HERE/host/host_mocks.c" "$R/src/dmx/rx_pool.c" \
      "$R/src/rdm/driver.c" -o "$B/$name"; then
    "$B/$name" || rc=1
  else
    rc=1
  fi
}
run test_isr_regression "$HERE/tests/test_isr_regression.c"
run test_auto_tx -DDMX_EXPERIMENTAL_TX_HOST=1 -DDMX_TEST_TX_SPACING=1 \
  "$HERE/tests/test_auto_tx.c" "$R/src/dmx/io.c" "$R/src/rdm/controller/utils.c"

# Exercise production timer, send path and UART ISR together.
for timer_idf in 5 6; do
    run "test_tx_spacing_integration_idf${timer_idf}" \
        -UESP_IDF_VERSION_MAJOR \
        -DESP_IDF_VERSION_MAJOR="${timer_idf}" \
        -DDMX_TEST_REAL_TIMER=1 \
        -DDMX_TEST_TX_SPACING=1 \
        -DIRAM_ATTR= \
        -include "$HERE/host/timer_integration.h" \
        "$HERE/tests/test_tx_spacing_integration.c" \
        "$HERE/host/timer_hardware.c" \
        "$R/src/dmx/hal/timer.c" \
        "$R/src/dmx/io.c"
done
run test_rx_consumer_io "$HERE/tests/test_rx_consumer_io.c" "$R/src/dmx/io.c"
run test_broadcast_dispatch "$HERE/tests/test_broadcast_dispatch.c" "$R/src/dmx/io.c" "$R/src/rdm/responder.c"
for depth in 1 2 32 64; do
  run "test_response_trace_$depth" "-DCONFIG_DMX_RDM_TRACE_DEPTH=$depth" \
    -DDMX_TEST_TX_SPACING=1 "$HERE/tests/test_broadcast_dispatch.c" \
    "$R/src/dmx/io.c" "$R/src/rdm/responder.c"
done
run test_controller_pdl "$HERE/tests/test_controller_pdl.c" "$R/src/rdm/controller/utils.c"
run test_controller_dub "$HERE/tests/test_controller_dub.c" "$R/src/rdm/controller/utils.c" \
  "$R/src/rdm/controller/queue.c" "$R/src/rdm/controller/product_info.c"
# Claude's bus model: real io.c receive path and discovery algorithm; only
# the two hardware-facing TX functions are replaced by the simulator.
if compile -fno-inline -c "$R/src/dmx/io.c" -o "$B/discovery_io.o" &&
   "${OBJCOPY:-objcopy}" --weaken-symbol=dmx_send_num --weaken-symbol=dmx_wait_sent "$B/discovery_io.o"; then
  run test_discovery_review "$HERE/tests/test_discovery_review.c" "$B/discovery_io.o" \
    "$R/src/rdm/controller/utils.c" "$R/src/rdm/controller/discovery.c"
else
  rc=1
fi
# Disable asserts only in the production controller TU; keep test assertions.
if compile -DNDEBUG -include "$HERE/mocks/noassert.h" -c \
    "$R/src/rdm/controller/utils.c" -o "$B/utils_ndebug.o"; then
  run test_controller_pdl_ndebug "$HERE/tests/test_controller_pdl.c" "$B/utils_ndebug.o"
else
  rc=1
fi
# Fix 16: production registry, encoder, handler, consumer and dispatcher,
# replacing only hardware-facing TX start and completion.
if compile -fno-inline -c "$R/src/dmx/io.c" -o "$B/responder_io.o" &&
   "${OBJCOPY:-objcopy}" --weaken-symbol=dmx_send_num_with_reason --weaken-symbol=dmx_wait_sent "$B/responder_io.o"; then
  responder_test="$HERE/tests/test_responder_overflow.c"
  responder_info="$R/src/rdm/responder/rdm_info.c"
  responder_utils="$R/src/rdm/responder/utils.c"
  run test_responder_set "$HERE/tests/test_responder_set.c" "$B/responder_io.o" \
    "$R/src/rdm/responder.c" "$responder_utils" "$R/src/dmx/service.c" \
    "$R/src/dmx/parameter.c" "$R/src/dmx/device.c" \
    "$R/src/rdm/responder/dmx_setup.c" "$R/src/rdm/responder/product_info.c" \
    "$R/src/rdm/responder/device_control.c" "$R/src/rdm/responder/discovery.c" \
    "$R/src/rdm/responder/sensor_parameter.c"
  run test_fix22u "$HERE/tests/test_fix22u.c" "$B/responder_io.o" \
    "$R/src/rdm/responder.c" "$responder_info" "$responder_utils" \
    "$R/src/dmx/service.c" "$R/src/dmx/parameter.c"
  run test_responder_overflow "$responder_test" "$B/responder_io.o" \
    "$R/src/rdm/responder.c" "$responder_info" "$responder_utils" \
    "$R/src/dmx/service.c" "$R/src/dmx/parameter.c"
  run test_responder_queue_runtime "$HERE/tests/test_responder_queue_runtime.c" "$B/responder_io.o" \
    "$R/src/rdm/responder.c" "$R/src/rdm/responder/queue_status.c" "$responder_utils" \
    "$R/src/dmx/service.c" "$R/src/dmx/parameter.c"
  if compile -DNDEBUG -include "$HERE/mocks/noassert.h" -c \
      "$responder_utils" -o "$B/responder_utils_ndebug.o"; then
    run test_responder_overflow_ndebug "$responder_test" "$B/responder_io.o" \
      "$R/src/rdm/responder.c" "$responder_info" "$B/responder_utils_ndebug.o" \
      "$R/src/dmx/service.c" "$R/src/dmx/parameter.c"
  else
    rc=1
  fi
else
  rc=1
fi
exit "$rc"
