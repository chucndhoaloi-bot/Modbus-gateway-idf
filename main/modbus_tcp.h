#ifndef MODBUS_TCP_H
#define MODBUS_TCP_H

#include <stdint.h>
#include <stddef.h>

#define MBTCP_MAX_ADU_LEN  260   /* 7 MBAP + 253 PDU */
#define MBTCP_MBAP_LEN     7
#define MBTCP_MAX_PDU_LEN  253
#define MBTCP_DEFAULT_PORT 502

typedef enum {
    MBTCP_PARSE_OK = 0,
    MBTCP_PARSE_TOO_SHORT,
    MBTCP_PARSE_BAD_PROTOCOL,
    MBTCP_PARSE_BAD_LENGTH,
    MBTCP_PARSE_INCOMPLETE,
} mbtcp_parse_result_t;

typedef struct {
    uint16_t transaction_id;
    uint16_t protocol_id;
    uint16_t length;
    uint8_t  unit_id;
    uint8_t  pdu[MBTCP_MAX_PDU_LEN];
    size_t   pdu_len;
} mbtcp_request_t;

int  start_tcp_server(uint16_t port);
int  tcp_accept_client(int server_fd);
int  recv_full_frame(int client_fd, uint8_t *buf, size_t max_len);

mbtcp_parse_result_t parse_mbtcp_request(const uint8_t *buf, size_t buf_len,
                                         mbtcp_request_t *req_out);

size_t build_mbtcp_response(uint16_t transaction_id, uint8_t unit_id,
                            const uint8_t *pdu, size_t pdu_len,
                            uint8_t *out_buf);

/* Build a Modbus TCP exception (FC | 0x80, exc_code) — Phase 1.1. */
size_t build_mbtcp_exception(uint16_t transaction_id, uint8_t unit_id,
                             uint8_t original_fc, uint8_t exception_code,
                             uint8_t *out_buf);

const char *mbtcp_parse_result_str(mbtcp_parse_result_t r);

#endif /* MODBUS_TCP_H */
