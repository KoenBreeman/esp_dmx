#pragma once

#include "dmx/include/types.h"
#include "rdm/include/types.h"

typedef enum {
  RDM_RX_INVALID,
  RDM_RX_VALID,
  RDM_RX_BAD_CHECKSUM,
} rdm_uart_rx_result_t;

/* UART ISR-only: staging data is private to the ISR until teardown. */
rdm_uart_rx_result_t rdm_read_header_isr(dmx_port_t port, size_t frame_size,
                                         rdm_header_t *header);
