#pragma once
#include "dmx/hal/include/uart.h"
bool dmx_uart_isr_quiesce(dmx_port_t p);

bool dmx_timer_init(dmx_port_t dmx_num, void *isr_context, int isr_flags);

bool dmx_timer_deinit(dmx_port_t dmx_num);
