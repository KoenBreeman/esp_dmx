#pragma once
#include "dmx/include/types.h"
enum {
  DMX_INTR_RX_FIFO_OVERFLOW = 0x01, DMX_INTR_RX_FRAMING_ERR = 0x02,
  DMX_INTR_RX_ERR = 0x03, DMX_INTR_RX_BREAK = 0x04, DMX_INTR_RX_DATA = 0x08,
  DMX_INTR_RX_ALL = 0x0f, DMX_INTR_TX_DATA = 0x10, DMX_INTR_TX_DONE = 0x20,
  DMX_INTR_TX_ALL = 0x30,
};
int dmx_uart_get_interrupt_status(dmx_port_t);
void dmx_uart_clear_interrupt(dmx_port_t, int);
void dmx_uart_enable_interrupt(dmx_port_t, int);
void dmx_uart_disable_interrupt(dmx_port_t, int);
uint32_t dmx_uart_get_rxfifo_len(dmx_port_t);
void dmx_uart_read_rxfifo(dmx_port_t, uint8_t *, int *);
void dmx_uart_rxfifo_reset(dmx_port_t);
void dmx_uart_set_rts(dmx_port_t, int);
int dmx_uart_get_rts(dmx_port_t);
void dmx_uart_write_txfifo(dmx_port_t, const void *, int *);
void dmx_uart_invert_tx(dmx_port_t, int);
void dmx_uart_txfifo_reset(dmx_port_t dmx_num);
