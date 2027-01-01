#!/usr/bin/env bash
set -euo pipefail

root=${1:?pass the Windows repositories root as a WSL path}
rev=${2:?pass ESP-DMX HEAD from Windows PowerShell}
work=${3:?pass an empty native /tmp directory}
python=${ESPHOME_TEST_PYTHON:-"$HOME/venvs/esphome/bin/python"}
[[ -t 0 && "$(realpath "$work")" == /tmp/* && -d "$work" && -z "$(ls -A "$work")" ]]
mkdir -p "$work/library" "$work/esphome" "$work/ESP-DMX_v5-next_r137_package" "$work/host-tmp" "$work/logs"
ln -s esphome "$work/ESPHome_fork_v5-next"
tar -C "$root/esp_dmx_v5-next" -cf - CMakeLists.txt src tests examples/provider_contracts docs/r1.67cd-validate.sh |
  tar -C "$work/library" -xf -
tar -C "$root/ESPHome_fork_v5-next" --exclude=.esphome --exclude=__pycache__ \
  -cf - esphome script tests pyproject.toml | tar -C "$work/esphome" -xf -
tar -C "$root/ESP-DMX_v5-next_r137_package" -cf - tests |
  tar -C "$work/ESP-DMX_v5-next_r137_package" -xf -

export TMPDIR="$work/host-tmp" ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 DMX_HOST_REVISION="$rev"
cd "$work/library"
pids=()
(set -x; python3 -u tests/r138_adapters.py) > "$work/logs/adapters.log" 2>&1 &
pids+=("$!")
for cc in gcc clang; do
  (set -x; BUILD_DIR="$work/$cc-network" CC="$cc" sh -x tests/isr_regression/run_tests.sh "$PWD" native-network) \
    > "$work/logs/network-$cc.log" 2>&1 &
  pids+=("$!")
done
(
  DMX_CAMPAIGN_STAGE=isolation bash docs/r1.67cd-validate.sh "$work" "$rev"
  for cc in gcc clang; do
    for pair in network:52 firmware:53 gateway:54; do
      name=${pair%:*} profile=${pair#*:}
      (set -x; "$cc" -std=c11 -Wall -Wextra -Werror -I src -c "examples/provider_contracts/$name.c" \
        -o "$work/isolation-$cc-$profile/example-$name.o") > "$work/logs/example-$name-$cc.log" 2>&1
    done
    (set -x; "$work/isolation-$cc-all/standalone_contracts") > "$work/logs/contracts-$cc.log" 2>&1
    grep -q ' T v53_product_recover_abort$' "$work/isolation-$cc-53/symbols.txt"
  done
) > "$work/logs/isolation-driver.log" 2>&1 &
pids+=("$!")
(
  set -x
  cd "$work/esphome"
  export PYTHONPATH=.
  "$python" script/cpp_unit_test.py dmx ota
) > "$work/logs/esphome-host.log" 2>&1 &
pids+=("$!")
(
  set -x
  cd "$work/esphome"
  export PYTHONPATH=. ESPHOME_DATA_DIR="$work/yaml-data" ESPHOME_BUILD_PATH="$work/yaml-build"
  for profile in r138-off r138-on r180-ethernet r182-api-response; do
    "$python" -m esphome compile --only-generate "tests/components/dmx/$profile.yaml"
  done
  grep -F 'ESP_DMX_ENABLE_V52_NETWORK' "$ESPHOME_BUILD_PATH/dmx-r138-on/CMakeLists.txt"
  grep -F 'forward_read(ingress, token,' "$ESPHOME_BUILD_PATH/dmx-r182-api-response/src/main.cpp"
  grep -F 'SUPPORTS_RESPONSE_ONLY' "$ESPHOME_BUILD_PATH/dmx-r182-api-response/src/main.cpp"
  if grep -Eq 'ESP_DMX_ENABLE_V5[1-4]_' "$ESPHOME_BUILD_PATH/dmx-r138-off/CMakeLists.txt" ||
     grep -q 'ESP_DMX_ENABLE_V52_NETWORK_SET' "$ESPHOME_BUILD_PATH/dmx-r138-on/CMakeLists.txt"; then
    exit 1
  fi
) > "$work/logs/yaml.log" 2>&1 &
pids+=("$!")

rc=0
for pid in "${pids[@]}"; do wait "$pid" || rc=1; done
printf 'Raw evidence: %s\n' "$work"
exit "$rc"
