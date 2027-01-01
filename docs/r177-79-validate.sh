#!/usr/bin/env bash
set -euo pipefail

root=${1:?pass the Windows repositories root as a WSL path}
rev=${2:?pass the ESP-DMX HEAD from Windows PowerShell}
work=${3:?pass an empty native /tmp directory}
python=${ESPHOME_TEST_PYTHON:-"$HOME/venvs/esphome/bin/python"}
[[ "$(realpath "$work")" == /tmp/* && -d "$work" && -z "$(ls -A "$work")" ]]
mkdir -p "$work/library" "$work/esphome" "$work/ESP-DMX_v5-next_r137_package" "$work/host-tmp" "$work/logs"
ln -s esphome "$work/ESPHome_fork_v5-next"
tar -C "$root/esp_dmx_v5-next" -cf - CMakeLists.txt src tests docs/r1.67cd-validate.sh |
  tar -C "$work/library" -xf -
tar -C "$root/ESPHome_fork_v5-next" --exclude=.esphome --exclude=__pycache__ \
  -cf - esphome script tests pyproject.toml | tar -C "$work/esphome" -xf -
tar -C "$root/ESP-DMX_v5-next_r137_package" -cf - tests |
  tar -C "$work/ESP-DMX_v5-next_r137_package" -xf -

export TMPDIR="$work/host-tmp" ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1
cd "$work/library"
pids=()
(set -x; gcc --version; clang --version; python3 -u tests/r174_mutation_boundary.py) > "$work/logs/network.log" 2>&1 &
pids+=("$!")
(set -x; gcc --version; clang --version; python3 -u tests/r138_adapters.py) > "$work/logs/adapters.log" 2>&1 &
pids+=("$!")
DMX_CAMPAIGN_STAGE=isolation bash docs/r1.67cd-validate.sh "$work" "$rev" &
pids+=("$!")
(
  set -x
  cd "$work/esphome"
  export PYTHONPATH=. ESPHOME_DATA_DIR="$work/yaml-data" ESPHOME_BUILD_PATH="$work/yaml-build"
  "$python" --version
  "$python" script/cpp_unit_test.py dmx ota
  for test in r138-on r138-off r179-api-ingress; do
    "$python" -m esphome compile --only-generate "tests/components/dmx/$test.yaml"
  done
  grep -F 'configure_inventory(1,' "$ESPHOME_BUILD_PATH/dmx-r179-api-ingress/src/main.cpp"
  grep -F 'forward_read(ingress,' "$ESPHOME_BUILD_PATH/dmx-r179-api-ingress/src/main.cpp"
  grep -F 'ESP_DMX_ENABLE_V54_INVENTORY_CORE' "$ESPHOME_BUILD_PATH/dmx-r179-api-ingress/CMakeLists.txt"
  grep -F 'ESP_DMX_ENABLE_V52_NETWORK' "$ESPHOME_BUILD_PATH/dmx-r138-on/CMakeLists.txt"
  if grep -Eq 'ESP_DMX_ENABLE_V5[1-4]_' "$ESPHOME_BUILD_PATH/dmx-r138-off/CMakeLists.txt" ||
     grep -q 'ESP_DMX_ENABLE_V52_NETWORK_SET' "$ESPHOME_BUILD_PATH/dmx-r138-on/CMakeLists.txt"; then
    echo "Unexpected network feature selection" >&2
    exit 1
  fi
  sed '/^  id: downstream_dmx/a\  autonomous_tx: true' tests/components/dmx/r179-api-ingress.yaml \
    > tests/components/dmx/r179-conflict.yaml
  if "$python" -m esphome config tests/components/dmx/r179-conflict.yaml > "$work/logs/gateway-conflict.log" 2>&1; then
    echo "Gateway unexpectedly allowed autonomous TX" >&2
    exit 1
  fi
  grep -F 'RDM controller requires legacy TX' "$work/logs/gateway-conflict.log"
) > "$work/logs/esphome.log" 2>&1 &
pids+=("$!")
rc=0
for pid in "${pids[@]}"; do wait "$pid" || rc=1; done
printf 'Raw evidence: %s\n' "$work"
exit "$rc"
