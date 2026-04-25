#ifndef MODBUS_RTU_H
#define MODBUS_RTU_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define RTU_FRAME_MAX 256

typedef enum {
    RTU_OK = 0,
    RTU_TIMEOUT,
    RTU_CRC_ERROR,
    RTU_EXCEPTION,
    RTU_INVALID_FRAME,
    RTU_ADDRESS_MISMATCH,
} rtu_result_t;

typedef struct {
    uint8_t raw[RTU_FRAME_MAX];
    size_t  len;
} rtu_frame_t;

typedef struct {
    rtu_frame_t  frame;
    rtu_result_t result;
    uint8_t      slave_addr;
    uint8_t      function_code;
    uint8_t      exception_code;
    const uint8_t *pdu;
    size_t       pdu_len;
} rtu_response_t;

/* CRC16 Modbus (poly 0xA001, init 0xFFFF). */
uint16_t modbus_crc16(const uint8_t *data, size_t len);

/* Build common request frames. Returns total frame length (incl. CRC). */
size_t build_fc03_request(uint8_t slave_addr, uint16_t reg_addr,
                          uint16_t quantity, uint8_t *out_buf);
size_t build_fc05_request(uint8_t slave_addr, uint16_t coil_addr,
                          bool state, uint8_t *out_buf);
size_t build_fc06_request(uint8_t slave_addr, uint16_t reg_addr,
                          uint16_t value, uint8_t *out_buf);

/* Send a frame via UART2. Caller has already filled the CRC. */
void send_rtu_frame(const uint8_t *frame, size_t len);

/* Two-stage receive: response_timeout for first byte, inter_byte_timeout
 * after that. Returns number of bytes read (0 on timeout). */
int recv_rtu_frame(uint8_t *buf, size_t max_len,
                   uint32_t response_timeout_ms,
                   uint32_t inter_byte_timeout_ms);

/* Validate raw RTU response against the expected slave address. */
rtu_result_t validate_rtu_response(const uint8_t *frame, size_t len,
                                   uint8_t expected_addr,
                                   rtu_response_t *resp_out);

#endif /* MODBUS_RTU_H */
