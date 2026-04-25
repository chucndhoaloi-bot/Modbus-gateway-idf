/* Modbus/TCP server primitives.
 * Phase 0.3 base + Phase 1.1 build_mbtcp_exception().
 */
#include "modbus_tcp.h"
#include "uart_rs485.h"

#include "esp_log.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

static const char *TAG = "TCP";

const char *mbtcp_parse_result_str(mbtcp_parse_result_t r)
{
    switch (r) {
    case MBTCP_PARSE_OK:           return "OK";
    case MBTCP_PARSE_TOO_SHORT:    return "TOO_SHORT";
    case MBTCP_PARSE_BAD_PROTOCOL: return "BAD_PROTOCOL";
    case MBTCP_PARSE_BAD_LENGTH:   return "BAD_LENGTH";
    case MBTCP_PARSE_INCOMPLETE:   return "INCOMPLETE";
    default:                       return "UNKNOWN";
    }
}

int start_tcp_server(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (fd < 0) {
        ESP_LOGE(TAG, "socket() errno=%d", errno);
        return -1;
    }
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "bind() errno=%d", errno);
        close(fd);
        return -1;
    }
    if (listen(fd, 4) < 0) {
        ESP_LOGE(TAG, "listen() errno=%d", errno);
        close(fd);
        return -1;
    }
    ESP_LOGI(TAG, "TCP server listening on :%u", port);
    return fd;
}

int tcp_accept_client(int server_fd)
{
    struct sockaddr_in cli; socklen_t alen = sizeof(cli);
    int cfd = accept(server_fd, (struct sockaddr *)&cli, &alen);
    if (cfd < 0) {
        ESP_LOGW(TAG, "accept() errno=%d", errno);
        return -1;
    }
    ESP_LOGI(TAG, "Client %s:%u connected",
             inet_ntoa(cli.sin_addr), (unsigned)ntohs(cli.sin_port));
    return cfd;
}

int recv_full_frame(int client_fd, uint8_t *buf, size_t max_len)
{
    int total = 0;
    /* Read MBAP first (7 bytes). */
    while (total < MBTCP_MBAP_LEN) {
        int n = recv(client_fd, buf + total, MBTCP_MBAP_LEN - total, 0);
        if (n <= 0) return n;
        total += n;
    }
    /* Read remainder per length field. */
    uint16_t length = ((uint16_t)buf[4] << 8) | buf[5];
    int expected = 6 + length;
    if (expected > (int)max_len) {
        ESP_LOGE(TAG, "Frame too big (%d > %d)", expected, (int)max_len);
        return -1;
    }
    while (total < expected) {
        int n = recv(client_fd, buf + total, expected - total, 0);
        if (n <= 0) return n;
        total += n;
    }
    return total;
}

mbtcp_parse_result_t parse_mbtcp_request(const uint8_t *buf, size_t buf_len,
                                         mbtcp_request_t *req_out)
{
    memset(req_out, 0, sizeof(*req_out));
    if (buf_len < MBTCP_MBAP_LEN) return MBTCP_PARSE_TOO_SHORT;

    req_out->transaction_id = ((uint16_t)buf[0] << 8) | buf[1];
    req_out->protocol_id    = ((uint16_t)buf[2] << 8) | buf[3];
    req_out->length         = ((uint16_t)buf[4] << 8) | buf[5];
    req_out->unit_id        = buf[6];

    if (req_out->protocol_id != 0x0000) return MBTCP_PARSE_BAD_PROTOCOL;
    if (req_out->length < 2 || req_out->length > 254)
        return MBTCP_PARSE_BAD_LENGTH;

    size_t expected = 6 + req_out->length;
    if (buf_len < expected) return MBTCP_PARSE_INCOMPLETE;

    req_out->pdu_len = req_out->length - 1; /* minus unit_id */
    if (req_out->pdu_len > MBTCP_MAX_PDU_LEN) {
        return MBTCP_PARSE_BAD_LENGTH;
    }
    memcpy(req_out->pdu, &buf[7], req_out->pdu_len);
    return MBTCP_PARSE_OK;
}

size_t build_mbtcp_response(uint16_t txid, uint8_t unit_id,
                            const uint8_t *pdu, size_t pdu_len,
                            uint8_t *out)
{
    uint16_t length = (uint16_t)(1 + pdu_len);
    out[0] = (uint8_t)(txid >> 8);
    out[1] = (uint8_t)(txid & 0xFF);
    out[2] = 0x00;
    out[3] = 0x00;
    out[4] = (uint8_t)(length >> 8);
    out[5] = (uint8_t)(length & 0xFF);
    out[6] = unit_id;
    memcpy(&out[7], pdu, pdu_len);
    return 7 + pdu_len;
}

size_t build_mbtcp_exception(uint16_t txid, uint8_t unit_id,
                             uint8_t fc, uint8_t exc, uint8_t *out)
{
    out[0] = (uint8_t)(txid >> 8);
    out[1] = (uint8_t)(txid & 0xFF);
    out[2] = 0x00;
    out[3] = 0x00;
    out[4] = 0x00;
    out[5] = 0x03;        /* unit_id + FC + exc */
    out[6] = unit_id;
    out[7] = fc | 0x80;
    out[8] = exc;
    return 9;
}
