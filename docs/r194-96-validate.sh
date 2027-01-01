#!/usr/bin/env bash
set -euo pipefail

root=${1:?pass the Windows repositories root as a WSL path}
rev=${2:?pass ESP-DMX HEAD from Windows PowerShell}
work=${3:?pass an empty native /tmp directory}
python=${ESPHOME_TEST_PYTHON:-"$HOME/venvs/esphome/bin/python"}
[[ -t 0 && "$(realpath "$work")" == /tmp/* && -d "$work" && -z "$(ls -A "$work")" ]]
mkdir -p "$work/library" "$work/esphome" "$work/host-tmp" "$work/logs"
tar -C "$root/esp_dmx_v5-next" -cf - CMakeLists.txt src tests docs/r1.67cd-validate.sh \
  examples/provider_contracts examples/r194-96 |
  tar -C "$work/library" -xf -
export DMX_HOST_REVISION="$rev" TMPDIR="$work/host-tmp"
cd "$work/library"
pids=()
for cc in gcc clang; do
  (
    set -x
    flags=(-std=c11 -O1 -g -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined
           -fno-sanitize-recover=all -fno-pie -I src)
    "$cc" "${flags[@]}" -no-pie tests/v51_retry.c src/rdm/v51/rdm_v51_{transaction,wire,shapes}.c -o "$work/retry-$cc"
    "$work/retry-$cc"
    "$cc" "${flags[@]}" -c examples/r194-96/controller.c -o "$work/example-$cc.o"
    BUILD_DIR="$work/native-$cc" CC="$cc" sh -x tests/isr_regression/run_tests.sh "$PWD" r19495
    BUILD_DIR="$work/packed-$cc" CC="$cc" sh -x tests/isr_regression/run_tests.sh "$PWD" native-v51-r165
  ) > "$work/logs/controller-$cc.log" 2>&1 &
  pids+=("$!")
  (set -x; "$cc" -std=c11 -O1 -g -Wall -Wextra -Werror -pedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-pie -no-pie -I src/rdm/v53 \
    tests/v53_snapshot.c src/rdm/v53/rdm_v53_transfer.c -o "$work/ftc-$cc"; "$work/ftc-$cc") \
    > "$work/logs/ftc-$cc.log" 2>&1 &
  pids+=("$!")
done
(
  set -x
  tar -C "$root/ESPHome_fork_v5-next" --exclude=.esphome --exclude=__pycache__ \
    -cf - esphome pyproject.toml | tar -C "$work/esphome" -xf -
  cd "$work/esphome"
  export PYTHONPATH=. ESPHOME_DATA_DIR="$work/yaml-data" ESPHOME_BUILD_PATH="$work/yaml-build"
  for node in controller responder; do
    case "$node" in
      controller) project=r194-controller ;;
      responder) project=r195-responder ;;
    esac
    for spec in 'esp32dev:GPIO17:GPIO16:GPIO4' 'esp32-s3-devkitc-1:GPIO17:GPIO18:GPIO16'; do
      IFS=: read -r board tx rx rts <<< "$spec"
      "$python" -m esphome -s board "$board" -s tx "$tx" -s rx "$rx" -s rts "$rts" \
        -s esp_dmx_source "$work/library" compile --only-generate "$work/library/examples/r194-96/$node.yaml"
      grep -F "$work/library" "$ESPHOME_BUILD_PATH/$project/src/idf_component.yml"
    done
  done
) > "$work/logs/yaml.log" 2>&1 &
pids+=("$!")
(set -x; DMX_CAMPAIGN_STAGE=isolation bash docs/r1.67cd-validate.sh "$work" "$rev") \
  > "$work/logs/isolation.log" 2>&1 &
pids+=("$!")
rc=0
for pid in "${pids[@]}"; do wait "$pid" || rc=1; done
printf 'Raw evidence: %s\n' "$work"
exit "$rc"
