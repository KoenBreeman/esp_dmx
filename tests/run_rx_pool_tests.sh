
#!/bin/sh
set -eu

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -Isrc src/dmx/rx_pool.c tests/rx_pool_test.c \
  -o /tmp/esp_dmx_rx_pool_test

/tmp/esp_dmx_rx_pool_test
