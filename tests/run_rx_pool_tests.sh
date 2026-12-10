
#!/bin/sh
set -eu

echo "======================================"
echo "RX Pool Tests"
echo "======================================"
echo ""

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -Isrc src/dmx/rx_pool.c tests/rx_pool_test.c \
  -o /tmp/esp_dmx_rx_pool_test

/tmp/esp_dmx_rx_pool_test

cc -std=c11 -Wall -Wextra -Werror -pedantic -pthread \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -Isrc src/dmx/rx_pool.c tests/driver_lease_concurrency_test.c \
  -o /tmp/esp_dmx_driver_lease_concurrency_test

/tmp/esp_dmx_driver_lease_concurrency_test

cc -std=c11 -Wall -Wextra -Werror -pedantic -pthread \
  -Isrc tests/driver_delete_gate_test.c \
  -o /tmp/esp_dmx_driver_delete_gate_test

/tmp/esp_dmx_driver_delete_gate_test

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -DDMX_RX_POOL_TEST_FIRST_INCARNATION=18446744073709551614ULL \
  -Isrc src/dmx/rx_pool.c tests/rx_pool_incarnation_overflow_test.c \
  -o /tmp/esp_dmx_rx_pool_incarnation_overflow_test

/tmp/esp_dmx_rx_pool_incarnation_overflow_test

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -DDMX_RX_POOL_TEST_FIRST_GENERATION=18446744073709551613ULL \
  -Isrc src/dmx/rx_pool.c tests/rx_pool_generation_overflow_test.c \
  -o /tmp/esp_dmx_rx_pool_generation_overflow_test

/tmp/esp_dmx_rx_pool_generation_overflow_test

echo ""
echo "======================================"
echo "UART BREAK Variable-Length DMX Tests"
echo "======================================"
echo ""

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -Isrc src/dmx/rx_pool.c tests/uart_break_dmx_variable_length_test.c \
  -o /tmp/esp_dmx_uart_break_dmx_variable_length_test

/tmp/esp_dmx_uart_break_dmx_variable_length_test

echo ""
echo "======================================"
echo "UART ISR Type Refinement Tests"
echo "======================================"
echo ""

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -Isrc src/dmx/rx_pool.c tests/uart_isr_type_refinement_test.c \
  -o /tmp/esp_dmx_uart_isr_type_refinement_test

/tmp/esp_dmx_uart_isr_type_refinement_test

echo ""
echo "======================================"
echo "RDM Sub-device Tests"
echo "======================================"
echo ""

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  tests/rdm_subdevice_test.c \
  -o /tmp/esp_dmx_rdm_subdevice_test

/tmp/esp_dmx_rdm_subdevice_test

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_HOST_TEST=1 \
  -Isrc \
  tests/rdm_subdevice_integration_test.c \
  -o /tmp/esp_dmx_rdm_subdevice_integration_test

/tmp/esp_dmx_rdm_subdevice_integration_test

echo ""
echo "======================================"
echo "All tests passed!"
echo "======================================"

