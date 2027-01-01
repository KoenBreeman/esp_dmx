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
# WSL reads a Windows worktree's absolute gitdir as a relative Linux path.
if [ -n "${DMX_HOST_REVISION:-}" ]; then
  revision=$DMX_HOST_REVISION
elif [ -f "$R/.git" ] && command -v wslpath >/dev/null && grep -Eq '^gitdir: [A-Za-z]:/' "$R/.git"; then
  gitdir_path=$(wslpath -u "$(sed -n 's/^gitdir: //p' "$R/.git")")
  revision=$(git --git-dir="$gitdir_path" --work-tree="$R" rev-parse HEAD)
else
  revision=$(git -C "$R" rev-parse HEAD)
fi
echo "esp_dmx @ $revision ($CC)"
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
# Same production IO object, registry and dispatcher as test_responder_set.
build_responder_io() {
  compile "$@" -fno-inline -c "$R/src/dmx/io.c" -o "$B/responder_io.o" &&
   "${OBJCOPY:-objcopy}" --weaken-symbol=dmx_send_num_with_reason --weaken-symbol=dmx_wait_sent "$B/responder_io.o"
}
run_responder_set() {
  responder_utils="$R/src/rdm/responder/utils.c"
  fixture="$HERE/tests/test_responder_set.c"
  if [ "${focus:-}" = native-identify ]; then
    fixture="$HERE/tests/test_identify_dispatch.c"
  elif [ "${focus:-}" = native-network ]; then
    fixture="$HERE/tests/test_network_dispatch.c"
  fi
  if [ "$1" = native_v51_on ] && [ "${focus:-}" = native-v51-r166 ] && [ -n "${DMX_HOST_COMMIT_LIB:-}" ]; then
    fixture="$HERE/tests/commit_fixture.c"
  fi
  set -- "$@" "$fixture" "$B/responder_io.o" \
    "$R/src/rdm/responder.c" "$responder_utils" "$R/src/dmx/service.c" \
    "$R/src/dmx/parameter.c" "$R/src/dmx/device.c" \
    "$R/src/rdm/responder/dmx_setup.c" "$R/src/rdm/responder/product_info.c" \
    "$R/src/rdm/responder/device_control.c" "$R/src/rdm/responder/discovery.c" \
    "$R/src/rdm/responder/sensor_parameter.c"
  if [ "${focus:-}" = native-identify ] && [ -n "${DMX_HOST_IDENTIFY_LIB:-}" ]; then
    shift
    compile "$@" "$HERE/host/host_mocks.c" "$R/src/dmx/rx_pool.c" "$R/src/rdm/driver.c" \
      -DDMX_HOST_IDENTIFY_LINKED=1 -fno-sanitize=all -nostdlib -r -no-pie \
      -ffunction-sections -fdata-sections -fPIC -o "$B/identify.o"
    "${OBJCOPY:-objcopy}" -G native_identify_begin -G native_identify_set -G native_identify_timeout \
      -G native_identify_get -G native_identify_end -G native_identify_unlocked \
      -G v51_identify_ops_init -G v51_identify_bank_init \
      -G rdm_subdevice_parameter_clone -G rdm_v51_register_identify_bank \
      -G rdm_v51_identify_bind -G rdm_v51_identify_take -G rdm_v51_identify_finish \
      -G rdm_v51_identify_expiry_take -G rdm_v51_identify_rolled_back -G rdm_v51_identify_quiesce \
      "$B/identify.o" "$DMX_HOST_IDENTIFY_LIB"
  elif [ "$fixture" = "$HERE/tests/commit_fixture.c" ]; then
    shift
    compile "$@" "$HERE/host/host_mocks.c" "$R/src/dmx/rx_pool.c" "$R/src/rdm/driver.c" \
      -nostdlib -r -no-pie -ffunction-sections -fdata-sections -fPIC -o "$B/commit.o"
    # Keep the fixture's real parameter registry private. The ESPHome SDK
    # already owns unrelated sensor tests' inline copies of those C symbols.
    "${OBJCOPY:-objcopy}" -G dmx_parameter_commit -G rdm_v51_register_uart_comms \
      -G rdm_v51_register_unit_number -G native_commit_start -G native_commit_write \
      -G native_commit_attempts -G native_commit_last -G native_commit_value \
      -G native_commit_staged -G native_commit_recover -G native_commit_end \
      "$B/commit.o" "$DMX_HOST_COMMIT_LIB"
  else
    run "$@"
  fi
}

if [ "${2:-}" = r19495 ]; then
  run controller_raw_loss "$HERE/tests/test_controller_pdl.c" "$R/src/rdm/controller/utils.c"
  build_responder_io -ffunction-sections -fdata-sections -fno-pie
  run_responder_set subdevice_address -Wl,--gc-sections -fno-pie -no-pie \
    -ffunction-sections -fdata-sections
  exit "$rc"
fi

if [ "${2:-}" = native-network ]; then
  focus=$2
  for mode in read_only writable; do
    set -- -DDMX_TEST_REAL_QUEUE=1 -DESP_DMX_V52_NETWORK=1 -ffunction-sections
    if [ "$mode" = writable ]; then
      set -- "$@" -DESP_DMX_V52_NETWORK_SET=1
    fi
    build_responder_io "$@"
    run_responder_set "native_network_$mode" -Wl,--gc-sections -no-pie "$@" \
      "$R/src/rdm/responder/rdm_info.c" "$R/src/rdm/responder/queue_status.c" \
      "$R/src/rdm/v52/rdm_v52_ipv4.c" "$R/src/rdm/v52/rdm_v52_owner.c"
  done
  exit "$rc"
fi

if [ "${2:-}" = native-v51 ] || [ "${2:-}" = native-v51-r164 ] || [ "${2:-}" = native-v51-r165 ] || [ "${2:-}" = native-v51-r166 ] || [ "${2:-}" = native-identify ]; then
  focus=$2
  for mode in off on; do
    if [ "$focus" = native-identify ] && [ -n "${DMX_HOST_IDENTIFY_LIB:-}" ]; then
      [ "$mode" = on ] || continue
    fi
    set -- -DDMX_TEST_V51_NATIVE=1 -ffunction-sections
    if [ "$focus" = native-v51-r166 ] || [ "$focus" = native-identify ]; then
      set -- "$@" -DDMX_TEST_V51_R166=1
    elif [ "$focus" = native-v51-r165 ]; then
      set -- "$@" -DDMX_TEST_V51_R165=1
    elif [ "$focus" = native-v51-r164 ]; then
      set -- "$@" -DDMX_TEST_V51_R164=1
    fi
    if [ "$mode" = on ]; then
      set -- "$@" -DDMX_TEST_REAL_QUEUE=1 -DESP_DMX_V51_SESSION=1 -DESP_DMX_V51_METADATA=1 \
        -DESP_DMX_V51_CONTROLS=1 -DESP_DMX_V51_TAGS=1 -DESP_DMX_V51_DIAGNOSTICS=1
    fi
    if [ "$focus" = native-v51-r166 ] && [ -n "${DMX_HOST_COMMIT_LIB:-}" ]; then
      [ "$mode" = on ] || continue
      set -- "$@" -fPIC -ffunction-sections -fdata-sections
    fi
    if [ "$focus" = native-identify ] && [ -n "${DMX_HOST_IDENTIFY_LIB:-}" ]; then
      build_responder_io "$@" -fPIC -fno-sanitize=all
    else
      build_responder_io "$@"
    fi
    if [ "$mode" = on ]; then
      set -- "$@" "$R/src/rdm/responder/queue_status.c" \
        "$R/src/rdm/v51/rdm_v51_wire.c" "$R/src/rdm/v51/rdm_v51_shapes.c" \
        "$R/src/rdm/v51/rdm_v51_controls.c" "$R/src/rdm/v51/identify_operation.c" "$R/src/rdm/v51/rdm_v51_optional.c" \
        "$R/src/rdm/v51/rdm_v51_providers.c" "$R/src/rdm/v51/rdm_v51_responder.c"
    fi
    if [ "$focus" = native-identify ] && [ -n "${DMX_HOST_IDENTIFY_LIB:-}" ]; then
      run_responder_set native_v51_on "$@" "$R/src/rdm/responder/rdm_info.c"
      continue
    fi
    if [ "$mode" = on ] && [ "$focus" = native-v51-r166 ] && [ -n "${DMX_HOST_COMMIT_LIB:-}" ]; then
      run_responder_set native_v51_on "$@" "$R/src/rdm/responder/rdm_info.c"
      continue
    fi
    run_responder_set "native_v51_$mode" -Wl,--gc-sections -no-pie "$@" "$R/src/rdm/responder/rdm_info.c"
  done
  exit "$rc"
fi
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
if build_responder_io; then
  responder_test="$HERE/tests/test_responder_overflow.c"
  responder_info="$R/src/rdm/responder/rdm_info.c"
  responder_utils="$R/src/rdm/responder/utils.c"
  run_responder_set test_responder_set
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
