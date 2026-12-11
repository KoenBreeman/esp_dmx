#pragma once

#include "dmx/include/types.h"

void dmx_uart_set_rts(dmx_port_t dmx_num, int level);

int dmx_uart_get_rts(dmx_port_t dmx_num);
