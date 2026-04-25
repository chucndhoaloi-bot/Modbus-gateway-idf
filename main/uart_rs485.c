/* RS-485 UART init — pin choice avoids RMII pins on WT32-ETH01.
 * Phase 0.1 base + Phase 0.7 (config-driven baud / parity / stop / data bits).
 */
#include "uart_rs485.h"
#include "gw_config.h"

#include "driver/uart.h"
#include "esp_log.h"

#include <stdio.h>

static const char *TAG = "UART";

#define BUF_SIZE   512

/* WT32-ETH01 free GPIOs that can drive UART2: GPIO4 (TX) / GPIO5 (RX) work
 * with most cheap MAX485 / auto-direction RS485 modules. */
#define TXD_PIN    4
#define RXD_PIN    5

esp_err_t init_uart_rs485(void)
{
    uart_config_t uart_config = {
        .baud_rate = (int)gw_config.baud_rate,
        .data_bits = (gw_config.data_bits == 7) ? UART_DATA_7_BITS
                                                : UART_DATA_8_BITS,
        .parity    = (gw_config.parity == 1) ? UART_PARITY_ODD :
                     (gw_config.parity == 2) ? UART_PARITY_EVEN
                                             : UART_PARITY_DISABLE,
        .stop_bits = (gw_config.stop_bits == 2) ? UART_STOP_BITS_2
                                                : UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_param_config(UART_PORT_NUM, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(UART_PORT_NUM, TXD_PIN, RXD_PIN,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART_PORT_NUM, BUF_SIZE * 2,
                                        BUF_SIZE * 2, 0, NULL, 0));

    ESP_LOGI(TAG, "UART%d ready: %lu baud %d%c%d  TX=GPIO%d RX=GPIO%d",
             UART_PORT_NUM,
             (unsigned long)gw_config.baud_rate,
             gw_config.data_bits,
             (gw_config.parity == 0) ? 'N' :
             (gw_config.parity == 1) ? 'O' : 'E',
             gw_config.stop_bits, TXD_PIN, RXD_PIN);
    return ESP_OK;
}

void print_hex_buffer(const char *label, const uint8_t *buf, size_t len)
{
    char line[3 * 64 + 1];
    size_t shown = (len > 64) ? 64 : len;
    for (size_t i = 0; i < shown; i++) {
        sprintf(&line[i * 3], "%02X ", buf[i]);
    }
    if (len > 64) {
        ESP_LOGI("HEX", "%s (%d bytes, first 64): %s...",
                 label, (int)len, line);
    } else {
        ESP_LOGI("HEX", "%s (%d bytes): %s", label, (int)len, line);
    }
}

int uart_loopback_test(void)
{
    const uint8_t tx[] = {0xDE, 0xAD, 0xBE, 0xEF, 0x55};
    uint8_t rx[16] = {0};

    uart_flush_input(UART_PORT_NUM);
    uart_write_bytes(UART_PORT_NUM, tx, sizeof(tx));
    ESP_ERROR_CHECK(uart_wait_tx_done(UART_PORT_NUM, pdMS_TO_TICKS(100)));
    print_hex_buffer("LOOPBACK TX", tx, sizeof(tx));

    int got = uart_read_bytes(UART_PORT_NUM, rx, sizeof(tx),
                              pdMS_TO_TICKS(500));
    if (got <= 0) {
        ESP_LOGE(TAG, "Loopback FAIL: no data");
        return 0;
    }
    print_hex_buffer("LOOPBACK RX", rx, got);
    if (got == (int)sizeof(tx) &&
        memcmp(tx, rx, sizeof(tx)) == 0) {
        ESP_LOGI(TAG, "Loopback OK");
        return 1;
    }
    ESP_LOGE(TAG, "Loopback FAIL: data mismatch");
    return 0;
}
