
#!/bin/sh
set -eu

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -DDMX_RX_POOL_HOST_TEST=1 \
  -Isrc src/dmx/rx_pool.c tests/rx_pool_test.c \
  -o /tmp/esp_dmx_rx_pool_test

/tmp/esp_dmx_rx_pool_test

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
