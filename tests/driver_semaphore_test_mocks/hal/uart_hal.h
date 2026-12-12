#pragma once

#define UART_INTR_RXFIFO_OVF    (1U << 0)
#define UART_INTR_PARITY_ERR    (1U << 1)
#define UART_INTR_FRAM_ERR      (1U << 2)
#define UART_INTR_BRK_DET       (1U << 3)
#define UART_INTR_RXFIFO_FULL   (1U << 4)
#define UART_INTR_TXFIFO_EMPTY  (1U << 5)
#define UART_INTR_TX_DONE       (1U << 6)