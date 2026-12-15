
#pragma once

#include "dmx/include/types.h"

#define DMX_INTR_TX_ALL 0x03
#define DMX_INTR_RX_ALL 0x1c

int dmx_uart_get_interrupt_status(dmx_port_t dmx_num);
uint32_t dmx_uart_get_rxfifo_len(dmx_port_t dmx_num);

void dmx_uart_set_rts(dmx_port_t dmx_num, int level);
int dmx_uart_get_rts(dmx_port_t dmx_num);
void dmx_uart_write_txfifo(dmx_port_t dmx_num, const void *buf, int *size);
void dmx_uart_enable_interrupt(dmx_port_t dmx_num, int mask);
void dmx_uart_invert_tx(dmx_port_t dmx_num, int invert);
