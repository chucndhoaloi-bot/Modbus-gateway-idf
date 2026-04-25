/* Phase 0.9 — UDP server reusing the same RTU queue. */
#include "udp_server.h"
#include "modbus_tcp.h"
#include "gateway.h"
#include "gw_config.h"
/* gw_diag is consumer of modbus_gateway_core (gw_stats), so we cannot include
 * its header from here without a build-order cycle. */
#include "rs485.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

static const char *TAG = "UDP";

static int start_udp_server(uint16_t port)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "socket() errno=%d", errno);
        return -1;
    }
    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "bind(:%u) errno=%d", port, errno);
        close(sock);
        return -1;
    }
    ESP_LOGI(TAG, "UDP server listening on :%u", port);
    return sock;
}

void udp_server_task(void *param)
{
    (void)param;
    if (!gw_config.udp_enabled) {
        ESP_LOGW(TAG, "UDP disabled, task exiting");
        vTaskDelete(NULL);
        return;
    }

    int sock = start_udp_server(gw_config.udp_port);
    if (sock < 0) { vTaskDelete(NULL); return; }

    uint8_t rx_buf[260];
    uint8_t tx_buf[260];

    uint32_t deadline_ms =
        (gw_config.response_timeout_ms + gw_config.retry_delay_ms)
        * (1 + gw_config.max_retries) + 2000;

    while (!gw_lifecycle.shutdown_requested) {
        struct sockaddr_in cli;
        socklen_t addr_len = sizeof(cli);
        int n = recvfrom(sock, rx_buf, sizeof(rx_buf), 0,
                         (struct sockaddr *)&cli, &addr_len);
        if (n <= 0) {
            if (n < 0) ESP_LOGW(TAG, "recvfrom errno=%d", errno);
            continue;
        }
        print_hex_buffer("UDP_RX", rx_buf, n);
        gw_stats.udp_requests_total++;

        mbtcp_request_t req;
        if (parse_mbtcp_request(rx_buf, n, &req) != MBTCP_PARSE_OK) {
            ESP_LOGW(TAG, "MBAP parse error, drop datagram");
            gw_stats.udp_parse_errors++;
            continue;
        }

        gw_queued_request_t qr;
        memset(&qr, 0, sizeof(qr));
        qr.transaction_id  = req.transaction_id;
        qr.unit_id         = req.unit_id;
        memcpy(qr.pdu, req.pdu, req.pdu_len);
        qr.pdu_len         = req.pdu_len;
        qr.request_fc      = req.pdu[0];
        qr.transport_type  = TRANSPORT_UDP;
        qr.client_fd       = -1;
        qr.udp_client_addr = cli;
        qr.udp_socket_fd   = sock;
        qr.caller_task     = xTaskGetCurrentTaskHandle();
        qr.result          = GW_PENDING;

        gw_queued_request_t *qr_ptr = &qr;
        if (xQueueSend(rtu_queue, &qr_ptr,
                       pdMS_TO_TICKS(gw_config.queue_send_timeout_ms))
            != pdTRUE) {
            ESP_LOGW(TAG, "queue full, drop UDP datagram");
            gw_stats.udp_responses_error++;
            continue;
        }

        uint32_t got = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(deadline_ms));
        int tx_len = 0;
        if (got == 0) {
            tx_len = build_mbtcp_exception(qr.transaction_id, qr.unit_id,
                                           qr.request_fc, 0x0B, tx_buf);
            gw_stats.udp_responses_error++;
        } else if (qr.result == GW_OK || qr.result == GW_SLAVE_EXCEPTION) {
            tx_len = build_mbtcp_response(qr.transaction_id, qr.unit_id,
                                          qr.response_pdu, qr.response_pdu_len,
                                          tx_buf);
            if (qr.result == GW_OK) gw_stats.udp_responses_ok++;
            else                    gw_stats.udp_responses_error++;
        } else {
            tx_len = build_mbtcp_exception(qr.transaction_id, qr.unit_id,
                                           qr.request_fc, 0x0B, tx_buf);
            gw_stats.udp_responses_error++;
        }

        if (tx_len > 0) {
            print_hex_buffer("UDP_TX", tx_buf, tx_len);
            int sent = sendto(sock, tx_buf, tx_len, 0,
                              (struct sockaddr *)&cli, addr_len);
            if (sent < 0) {
                ESP_LOGW(TAG, "sendto errno=%d", errno);
                gw_stats.udp_sendto_errors++;
            }
        }
    }
    close(sock);
    vTaskDelete(NULL);
}
