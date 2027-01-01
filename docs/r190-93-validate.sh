#!/usr/bin/env bash
set -euo pipefail

root=${1:?pass the Windows repositories root as a WSL path}
rev=${2:?pass ESP-DMX HEAD from Windows PowerShell}
work=${3:?pass an empty native /tmp directory}
python=${ESPHOME_TEST_PYTHON:-"$HOME/venvs/esphome/bin/python"}
[[ -t 0 && "$(realpath "$work")" == /tmp/* && -d "$work" && -z "$(ls -A "$work")" ]]
mkdir -p "$work/library" "$work/esphome" "$work/history" "$work/host-tmp" "$work/logs"
tar -C "$root/esp_dmx_v5-next" -cf - CMakeLists.txt src tests examples/provider_contracts docs/r1.67cd-validate.sh |
  tar -C "$work/library" -xf -
tar -C "$root/ESP-DMX_v5-next_r137_package" -cf - tests | tar -C "$work/history" -xf -

export TMPDIR="$work/host-tmp" ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 DMX_HOST_REVISION="$rev"
cd "$work/library"
pids=()
for cc in gcc clang; do
  (set -x; BUILD_DIR="$work/$cc-network" CC="$cc" sh -x tests/isr_regression/run_tests.sh "$PWD" native-network) \
    > "$work/logs/network-$cc.log" 2>&1 &
  pids+=("$!")
  (set -x; "$cc" -std=c11 -O1 -g -Wall -Wextra -Werror -pedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-pie -no-pie -I src/rdm/v53 \
    tests/v53_snapshot.c src/rdm/v53/rdm_v53_transfer.c -o "$work/ftc-$cc"; "$work/ftc-$cc") \
    > "$work/logs/ftc-$cc.log" 2>&1 &
  pids+=("$!")
  (set -x; CC="$cc" bash "$work/history/tests/run_inventory.sh" "$PWD"
   CC="$cc" bash "$work/history/tests/run_controller_inventory.sh" "$PWD") \
    > "$work/logs/inventory-$cc.log" 2>&1 &
  pids+=("$!")
done
(set -x; DMX_CAMPAIGN_STAGE=isolation bash docs/r1.67cd-validate.sh "$work" "$rev") \
  > "$work/logs/isolation-driver.log" 2>&1 &
pids+=("$!")
(
  set -x
  tar -C "$root/ESPHome_fork_v5-next" --exclude=.esphome --exclude=__pycache__ \
    -cf - esphome tests/components/dmx tests/components/ethernet/common-lan8720.yaml pyproject.toml |
    tar -C "$work/esphome" -xf -
  cd "$work/esphome"
  export PYTHONPATH=. ESPHOME_DATA_DIR="$work/yaml-data" ESPHOME_BUILD_PATH="$work/yaml-build"
  for profile in r138-on r180-ethernet; do
    "$python" -m esphome compile --only-generate "tests/components/dmx/$profile.yaml"
  done
  grep -F ESP_DMX_ENABLE_V52_NETWORK "$ESPHOME_BUILD_PATH/dmx-r138-on/CMakeLists.txt"
  if grep -q ESP_DMX_ENABLE_V52_NETWORK_SET "$ESPHOME_BUILD_PATH/dmx-r138-on/CMakeLists.txt"; then
    exit 1
  fi
) > "$work/logs/yaml.log" 2>&1 &
pids+=("$!")

rc=0
for pid in "${pids[@]}"; do wait "$pid" || rc=1; done
printf 'Raw evidence: %s\n' "$work"
exit "$rc"
