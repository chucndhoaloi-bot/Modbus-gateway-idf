#ifndef UART_RS485_H
#define UART_RS485_H

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>

/** UART port used by the RS-485 / Modbus RTU side. */
#define UART_PORT_NUM   UART_NUM_2

/** Apply UART parameters from gw_config and install the driver. */
esp_err_t init_uart_rs485(void);

/** Pretty-print a hex buffer to the log (used by RTU/TCP frame tracing). */
void print_hex_buffer(const char *label, const uint8_t *buf, size_t len);

/** TX↔RX loopback test — only meaningful with TX shorted to RX. */
int uart_loopback_test(void);

#endif /* UART_RS485_H */
