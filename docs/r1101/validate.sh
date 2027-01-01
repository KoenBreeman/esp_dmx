#!/bin/sh
set -eu
export PYTHONDONTWRITEBYTECODE=1
cd "${1:-.}"
export R1101_TEST_ORIGINAL="$PWD/original"
sh -n portainer-probe.sh
IDF_COMPONENT_REGISTRY_URL='https://user:DO-NOT-REPORT@invalid.example/?token=DO-NOT-REPORT' \
    sh portainer-probe.sh > probe.json
python3 -B - <<'PY'
import ast
import json
from pathlib import Path
for source in Path(".").glob("*.py"):
    ast.parse(source.read_bytes(), str(source))
probe = Path("probe.json").read_text()
assert "DO-NOT-REPORT" not in probe
assert json.loads(probe)["component_mirror"]["IDF_COMPONENT_REGISTRY_URL"]["locations"] == [
    {"status": "nonlocal or unsafe value redacted"}]
print("Probe shell syntax, JSON, credential redaction and Python syntax: OK")
PY
python3 -B -m unittest -v test_runner

# Test Ninja regeneration suppression without a compiler or ESP-IDF project.
mkdir cmake-input
printf '%s\n' 'cmake_minimum_required(VERSION 3.20)' \
    'project(Graph NONE)' 'add_custom_target(fixture ALL COMMAND ${CMAKE_COMMAND} -E echo fixture)' \
    > cmake-input/CMakeLists.txt
cmake -S cmake-input -B cmake-output -G Ninja
grep -q RERUN_CMAKE cmake-output/build.ninja
cmake -S cmake-input -B cmake-output -DCMAKE_SUPPRESS_REGENERATION=ON
if grep -q RERUN_CMAKE cmake-output/build.ninja; then
    printf '%s\n' 'CMake regeneration not suppressed' >&2
    exit 1
fi
ninja -C cmake-output -n all
printf '%s\n' 'No-language CMake/Ninja graph regeneration check: OK'
