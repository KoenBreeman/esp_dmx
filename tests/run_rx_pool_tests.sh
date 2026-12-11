
#!/bin/sh
set -eu

echo "======================================"
echo "ESP-DMX Host Tests"
echo "======================================"
echo ""

# Resolve repository root from this script's location
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
BUILD_DIR="${TMPDIR:-/tmp}/esp_dmx_host_tests"

# Configure all host tests
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"
cmake "$SCRIPT_DIR"

# Build all test executables
cmake --build .

# Run the complete test suite
ctest --output-on-failure

echo ""
echo "======================================"
echo "All tests passed!"
echo "======================================"
