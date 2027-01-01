#!/usr/bin/env bash
set -euo pipefail

root=${1:?Windows repositories root mounted in WSL}
work=${2:?empty native directory under /tmp}
[[ -t 0 && "$(realpath "$work")" == /tmp/* && -d "$work" && -z "$(ls -A "$work")" ]]
python=${ESPHOME_TEST_PYTHON:-"$HOME/venvs/esphome/bin/python"}
library=$work/esp_dmx_v5-next
product=$work/ESPHome_fork_v5-next
historical=$work/ESP-DMX_v5-next_r137_package
mkdir -p "$library" "$product" "$historical" "$work/logs"
tar -C "$root/esp_dmx_v5-next" -cf - CMakeLists.txt src tests examples |
  tar -C "$library" -xf -
tar -C "$root/ESPHome_fork_v5-next" --exclude=.esphome --exclude=__pycache__ \
  -cf - esphome tests/components/dmx pyproject.toml | tar -C "$product" -xf -
tar -C "$root/ESP-DMX_v5-next_r137_package" -cf - tests/mocks | tar -C "$historical" -xf -

export ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1
cd "$library"
(set -x; python3 -u tests/r138_adapters.py) > "$work/logs/adapters.log" 2>&1 &
pids=("$!")
for cc in gcc clang; do
  (
    set -x
    flags=(-std=c11 -O1 -g -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined
           -fno-sanitize-recover=all -fno-pie -no-pie)
    "$cc" "${flags[@]}" -I src tests/v51_retry.c src/rdm/v51/rdm_v51_{transaction,wire,shapes}.c -o "$work/$cc-retry"
    "$work/$cc-retry"
    "$cc" "${flags[@]}" -I src/rdm/v53 tests/v53_snapshot.c src/rdm/v53/rdm_v53_transfer.c -o "$work/$cc-ftc"
    "$work/$cc-ftc"
    "$cc" -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -DDMX_RX_POOL_HOST_TEST=1 -DESP_IDF_VERSION_MAJOR=5 \
      -I src -I src/dmx/include -I src/rdm/include -I tests/isr_regression/mocks \
      -I tests/rx_runtime_mocks -I tests/driver_semaphore_test_mocks -I tests \
      '-D__XSTRING(x)=__STRING(x)' \
      examples/r197-98/idf/main/standard_responder.c
  ) > "$work/logs/portable-$cc.log" 2>&1 &
  pids+=("$!")
  (
    set -x
    for profile in v51 controller v52 v53 v54 combined; do
      out="$work/isolation-$cc-$profile"
      cmake -DR198_PROFILE="$profile" -C examples/r197-98/profiles.cmake \
        -S tests/release_isolation -B "$out" -DCMAKE_C_COMPILER="$cc"
      cmake --build "$out" --parallel 2
      "$out/isolation_probe"
      if [[ "$profile" == combined ]]; then "$out/standalone_contracts"; fi
      for version in 51 52 53 54; do
        expected=false
        if [[ "$profile" == "v$version" || "$profile" == combined ||
              "$version" == 51 && "$profile" =~ ^(controller|v52|v54)$ ]]; then expected=true; fi
        if grep -Eq "/v${version}/.*[.]c|ESP_DMX_V${version}_" "$out/selection.txt"; then
          "$expected"
        else
          ! "$expected" || exit 1
        fi
      done
      printf 'PASS %s %s\n' "$cc" "$profile"
    done
  ) > "$work/logs/isolation-$cc.log" 2>&1 &
  pids+=("$!")
done
(
  set -x
  cd "$product"
  export PYTHONPATH=. ESPHOME_DATA_DIR="$work/yaml-data" ESPHOME_BUILD_PATH="$work/yaml-build"
  for spec in 'esp32dev:GPIO17:GPIO16:GPIO4' 'esp32-s3-devkitc-1:GPIO17:GPIO18:GPIO16'; do
    IFS=: read -r board tx rx rts <<< "$spec"
    for retries in 0 1; do
      "$python" -m esphome -s board "$board" -s tx "$tx" -s rx "$rx" -s rts "$rts" \
        -s retries "$retries" -s esp_dmx_source "$library" compile --only-generate \
        "$library/examples/r197-98/controller.yaml"
      grep -F "$library" "$ESPHOME_BUILD_PATH/r194-controller/src/idf_component.yml"
      grep -E "configure\\([^,]+, 0, 2000, $retries\\)" "$ESPHOME_BUILD_PATH/r194-controller/src/main.cpp"
    done
    "$python" -m esphome -s board "$board" -s tx "$tx" -s rx "$rx" -s rts "$rts" \
      -s esp_dmx_source "$library" compile --only-generate "$library/examples/r194-96/responder.yaml"
    grep -F "$library" "$ESPHOME_BUILD_PATH/r195-responder/src/idf_component.yml"
  done
  if "$python" -m esphome -s retries 4 -s esp_dmx_source "$library" config \
     "$library/examples/r197-98/controller.yaml" > "$work/logs/yaml-invalid-count.log" 2>&1; then
    exit 1
  fi
  grep -F immediate_get_retries "$work/logs/yaml-invalid-count.log"
  sed '/type: address_sensor/a\        immediate_get_retries: 1' tests/components/dmx/r176-gateway.yaml > "$work/gateway-invalid.yaml"
  if "$python" -m esphome config "$work/gateway-invalid.yaml" > "$work/logs/yaml-invalid-gateway.log" 2>&1; then
    exit 1
  fi
  grep -F 'Immediate GET retries require a direct controller binding' "$work/logs/yaml-invalid-gateway.log"
) > "$work/logs/yaml.log" 2>&1 &
pids+=("$!")
rc=0
for pid in "${pids[@]}"; do wait "$pid" || rc=1; done
printf 'Raw logs: %s\n' "$work/logs"
exit "$rc"
