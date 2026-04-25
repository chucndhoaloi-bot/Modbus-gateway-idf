/* Modbus RTU primitives: CRC, request builders, send/recv, validate.
 * Phase 0.2 base + Phase 0.5 validate (with expected-address check) +
 * Phase 1.1 build_fc03/build_fc05/build_fc06.
 */
#include "modbus_rtu.h"
#include "uart_rs485.h"

#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <string.h>

static const char *TAG = "RTU";

uint16_t modbus_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x0001) ? ((crc >> 1) ^ 0xA001) : (crc >> 1);
        }
    }
    return crc;
}

static void append_crc(uint8_t *buf, size_t data_len)
{
    uint16_t crc = modbus_crc16(buf, data_len);
    buf[data_len]     = (uint8_t)(crc & 0xFF);          /* LO */
    buf[data_len + 1] = (uint8_t)((crc >> 8) & 0xFF);   /* HI */
}

size_t build_fc03_request(uint8_t slave, uint16_t reg, uint16_t qty, uint8_t *o)
{
    o[0] = slave;
    o[1] = 0x03;
    o[2] = (uint8_t)(reg >> 8);
    o[3] = (uint8_t)(reg & 0xFF);
    o[4] = (uint8_t)(qty >> 8);
    o[5] = (uint8_t)(qty & 0xFF);
    append_crc(o, 6);
    return 8;
}

size_t build_fc05_request(uint8_t slave, uint16_t coil, bool state, uint8_t *o)
{
    o[0] = slave;
    o[1] = 0x05;
    o[2] = (uint8_t)(coil >> 8);
    o[3] = (uint8_t)(coil & 0xFF);
    o[4] = state ? 0xFF : 0x00;
    o[5] = 0x00;
    append_crc(o, 6);
    return 8;
}

size_t build_fc06_request(uint8_t slave, uint16_t reg, uint16_t v, uint8_t *o)
{
    o[0] = slave;
    o[1] = 0x06;
    o[2] = (uint8_t)(reg >> 8);
    o[3] = (uint8_t)(reg & 0xFF);
    o[4] = (uint8_t)(v >> 8);
    o[5] = (uint8_t)(v & 0xFF);
    append_crc(o, 6);
    return 8;
}

void send_rtu_frame(const uint8_t *frame, size_t len)
{
    print_hex_buffer("RTU_TX", frame, len);
    uart_write_bytes(UART_PORT_NUM, (const char *)frame, len);
    ESP_ERROR_CHECK(uart_wait_tx_done(UART_PORT_NUM, pdMS_TO_TICKS(100)));
}

int recv_rtu_frame(uint8_t *buf, size_t max_len,
                   uint32_t response_timeout_ms,
                   uint32_t inter_byte_timeout_ms)
{
    uart_flush_input(UART_PORT_NUM);

    /* Stage 1: wait for the first byte. */
    int got = uart_read_bytes(UART_PORT_NUM, &buf[0], 1,
                              pdMS_TO_TICKS(response_timeout_ms));
    if (got <= 0) {
        ESP_LOGW(TAG, "RTU response timeout");
        return 0;
    }
    /* Stage 2: drain the rest with inter-byte timeout. */
    int total = 1;
    while (total < (int)max_len) {
        got = uart_read_bytes(UART_PORT_NUM, &buf[total], 1,
                              pdMS_TO_TICKS(inter_byte_timeout_ms));
        if (got <= 0) break;
        total += got;
    }
    print_hex_buffer("RTU_RX", buf, total);
    return total;
}

rtu_result_t validate_rtu_response(const uint8_t *frame, size_t len,
                                   uint8_t expected_addr,
                                   rtu_response_t *out)
{
    memset(out, 0, sizeof(*out));
    if (len > sizeof(out->frame.raw)) {
        len = sizeof(out->frame.raw);
    }
    memcpy(out->frame.raw, frame, len);
    out->frame.len = len;

    if (len < 4) {
        out->result = RTU_INVALID_FRAME;
        ESP_LOGE(TAG, "Frame too short (%d bytes)", (int)len);
        return RTU_INVALID_FRAME;
    }
    uint16_t recv_crc = (uint16_t)frame[len - 2] |
                        ((uint16_t)frame[len - 1] << 8);
    uint16_t calc_crc = modbus_crc16(frame, len - 2);
    if (recv_crc != calc_crc) {
        out->result = RTU_CRC_ERROR;
        ESP_LOGE(TAG, "CRC mismatch recv=0x%04X calc=0x%04X",
                 recv_crc, calc_crc);
        return RTU_CRC_ERROR;
    }

    out->slave_addr    = frame[0];
    out->function_code = frame[1];
    out->pdu           = &frame[1];
    out->pdu_len       = len - 3; /* drop addr + CRC */

    if (frame[0] != expected_addr) {
        out->result = RTU_ADDRESS_MISMATCH;
        ESP_LOGW(TAG, "Address mismatch expect=%u got=%u",
                 expected_addr, frame[0]);
        return RTU_ADDRESS_MISMATCH;
    }
    if (frame[1] & 0x80) {
        out->exception_code = frame[2];
        out->result = RTU_EXCEPTION;
        ESP_LOGW(TAG, "Slave exception FC=0x%02X code=0x%02X",
                 frame[1], frame[2]);
        return RTU_EXCEPTION;
    }
    out->result = RTU_OK;
    return RTU_OK;
}
