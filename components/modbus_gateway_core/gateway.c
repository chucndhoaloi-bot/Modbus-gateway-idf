/* RTU↔TCP gateway core: queue, worker, accept/client tasks.
 * Phase 0.4 + 0.5 (retry & exceptions) + 0.6 (queue, multi-client) +
 * 0.8 (diag hooks) + 1.1 (lifecycle, atomic client count, named tasks).
 */
#include "gateway.h"
#include "rs485.h"
#include "modbus_rtu.h"
#include "modbus_tcp.h"
#include "gw_config.h"
/* Forward decls — gw_diag depends on us (gw_stats), so we cannot REQUIRE it
 * without a cycle. Symbols resolve at final link. */
#include "modbus_rtu.h"  /* rtu_result_t */
extern void diag_update_slave(uint8_t address, rtu_result_t result, uint8_t exc);
extern void diag_log_error(uint8_t slave_addr, uint8_t fc, rtu_result_t err,
                           uint8_t exc, uint16_t txid);

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static const char *TAG = "GW";

QueueHandle_t      rtu_queue       = NULL;
SemaphoreHandle_t  uart_bus_mutex  = NULL;
gw_stats_t         gw_stats        = {0};
gw_lifecycle_t     gw_lifecycle    = { .shutdown_requested = false,
                                       .shutdown_sem       = NULL };

static volatile int active_client_count = 0;

int  gw_get_active_clients(void) { return __atomic_load_n(&active_client_count, __ATOMIC_RELAXED); }
void gw_increment_clients(void)  { __atomic_fetch_add(&active_client_count, 1, __ATOMIC_RELAXED); }
void gw_decrement_clients(void)  { __atomic_fetch_sub(&active_client_count, 1, __ATOMIC_RELAXED); }

/* -------- helpers -------- */

const char *gw_result_str(gw_result_t r)
{
    switch (r) {
    case GW_OK:               return "OK";
    case GW_SLAVE_EXCEPTION:  return "SLAVE_EXCEPTION";
    case GW_TIMEOUT:          return "TIMEOUT";
    case GW_CRC_ERROR:        return "CRC_ERROR";
    case GW_INVALID_FRAME:    return "INVALID_FRAME";
    case GW_CLIENT_GONE:      return "CLIENT_GONE";
    case GW_ADDRESS_MISMATCH: return "ADDRESS_MISMATCH";
    case GW_QUEUE_FULL:       return "QUEUE_FULL";
    case GW_PENDING:          return "PENDING";
    default:                  return "UNKNOWN";
    }
}

void gw_log_stats(void)
{
    ESP_LOGI(TAG, "stats: req=%lu ok=%lu to=%lu crc=%lu exc=%lu inv=%lu retry=%lu disc=%lu qfull=%lu qhwm=%lu",
             (unsigned long)gw_stats.requests_total,
             (unsigned long)gw_stats.responses_ok,
             (unsigned long)gw_stats.responses_timeout,
             (unsigned long)gw_stats.responses_crc_error,
             (unsigned long)gw_stats.responses_exception,
             (unsigned long)gw_stats.responses_invalid,
             (unsigned long)gw_stats.retries_total,
             (unsigned long)gw_stats.client_disconnects,
             (unsigned long)gw_stats.queue_full_count,
             (unsigned long)gw_stats.queue_high_watermark);
}

void gw_stats_reset(void) { memset(&gw_stats, 0, sizeof(gw_stats)); }

size_t gw_tcp_to_rtu(uint8_t unit_id, const uint8_t *pdu, size_t pdu_len,
                     uint8_t *rtu_buf)
{
    rtu_buf[0] = unit_id;
    memcpy(&rtu_buf[1], pdu, pdu_len);
    size_t data_len = 1 + pdu_len;
    uint16_t crc = modbus_crc16(rtu_buf, data_len);
    rtu_buf[data_len]     = (uint8_t)(crc & 0xFF);
    rtu_buf[data_len + 1] = (uint8_t)(crc >> 8);
    return data_len + 2;
}

size_t gw_rtu_to_pdu(const uint8_t *rtu_frame, size_t rtu_len, uint8_t *pdu_buf)
{
    /* rtu_frame: [addr][PDU][CRClo][CRChi]  -> drop addr + CRC. */
    size_t pdu_len = rtu_len - 3;
    memcpy(pdu_buf, &rtu_frame[1], pdu_len);
    return pdu_len;
}

size_t gw_build_exception_pdu(uint8_t original_fc, uint8_t exc_code,
                              uint8_t *pdu_buf)
{
    pdu_buf[0] = original_fc | 0x80;
    pdu_buf[1] = exc_code;
    return 2;
}

gw_result_t gw_safe_send(int fd, const uint8_t *buf, size_t len)
{
    int sent = send(fd, buf, len, 0);
    if (sent < 0) {
        ESP_LOGW(TAG, "send errno=%d", errno);
        return GW_CLIENT_GONE;
    }
    if ((size_t)sent != len) {
        ESP_LOGW(TAG, "partial send %d/%d", sent, (int)len);
        return GW_CLIENT_GONE;
    }
    return GW_OK;
}

/* -------- one RTU transaction (single attempt) -------- */
static rtu_result_t do_rtu_transaction(const uint8_t *rtu_frame, size_t rtu_len,
                                       uint8_t expected_addr,
                                       uint8_t *rtu_rx_buf, int *rtu_rx_len_out,
                                       rtu_response_t *resp_out)
{
    uart_flush_input(UART_PORT_NUM);
    send_rtu_frame(rtu_frame, rtu_len);

    int n = recv_rtu_frame(rtu_rx_buf, RTU_FRAME_MAX,
                           gw_config.response_timeout_ms,
                           gw_config.inter_byte_timeout_ms);
    *rtu_rx_len_out = n;
    if (n == 0) return RTU_TIMEOUT;
    return validate_rtu_response(rtu_rx_buf, n, expected_addr, resp_out);
}

/* -------- process one queued request (with retry + diag) -------- */
static void process_queued_request(gw_queued_request_t *qr)
{
    uint8_t  rtu_tx_buf[RTU_FRAME_MAX];
    uint8_t  rtu_rx_buf[RTU_FRAME_MAX];
    rtu_response_t rtu_resp;

    qr->request_fc = qr->pdu[0];
    __atomic_fetch_add(&gw_stats.requests_total, 1, __ATOMIC_RELAXED);

    ESP_LOGI(TAG, "process txid=0x%04X unit=%u FC=0x%02X len=%u",
             qr->transaction_id, qr->unit_id, qr->request_fc,
             (unsigned)qr->pdu_len);

    size_t rtu_tx_len = gw_tcp_to_rtu(qr->unit_id, qr->pdu, qr->pdu_len,
                                      rtu_tx_buf);

    int64_t start_us = esp_timer_get_time();
    int64_t budget_us =
        (int64_t)(gw_config.response_timeout_ms + gw_config.retry_delay_ms) *
        (1 + gw_config.max_retries) * 1000;
    int64_t deadline_us = start_us + budget_us;

    rtu_result_t last = RTU_TIMEOUT;
    int rx_len = 0;

    if (xSemaphoreTake(uart_bus_mutex, pdMS_TO_TICKS(5000)) != pdTRUE) {
        ESP_LOGE(TAG, "UART mutex acquire timeout");
        last = RTU_TIMEOUT;
        goto fail_no_mutex;
    }

    for (int attempt = 0; attempt <= gw_config.max_retries; attempt++) {
        if (esp_timer_get_time() > deadline_us) {
            ESP_LOGW(TAG, "deadline exceeded, abort retries");
            break;
        }
        if (attempt > 0) {
            vTaskDelay(pdMS_TO_TICKS(gw_config.retry_delay_ms));
            __atomic_fetch_add(&gw_stats.retries_total, 1, __ATOMIC_RELAXED);
        }
        last = do_rtu_transaction(rtu_tx_buf, rtu_tx_len, qr->unit_id,
                                  rtu_rx_buf, &rx_len, &rtu_resp);

        diag_update_slave(qr->unit_id, last,
                          (last == RTU_EXCEPTION) ? rtu_resp.exception_code : 0);

        if (last == RTU_OK) {
            qr->response_pdu_len = gw_rtu_to_pdu(rtu_rx_buf, rx_len,
                                                 qr->response_pdu);
            qr->result = GW_OK;
            __atomic_fetch_add(&gw_stats.responses_ok, 1, __ATOMIC_RELAXED);
            xSemaphoreGive(uart_bus_mutex);
            goto done;
        }
        if (last == RTU_EXCEPTION) {
            qr->response_pdu_len = gw_rtu_to_pdu(rtu_rx_buf, rx_len,
                                                 qr->response_pdu);
            qr->exception_code = rtu_resp.exception_code;
            qr->result = GW_SLAVE_EXCEPTION;
            __atomic_fetch_add(&gw_stats.responses_exception, 1, __ATOMIC_RELAXED);
            xSemaphoreGive(uart_bus_mutex);
            goto done;
        }
        /* TIMEOUT, CRC_ERROR, INVALID_FRAME, ADDRESS_MISMATCH → retry */
    }
    xSemaphoreGive(uart_bus_mutex);

fail_no_mutex:
    /* Map last failure into stats / gw_result. */
    switch (last) {
    case RTU_CRC_ERROR:
        __atomic_fetch_add(&gw_stats.responses_crc_error, 1, __ATOMIC_RELAXED);
        qr->result = GW_CRC_ERROR;
        break;
    case RTU_INVALID_FRAME:
        __atomic_fetch_add(&gw_stats.responses_invalid, 1, __ATOMIC_RELAXED);
        qr->result = GW_INVALID_FRAME;
        break;
    case RTU_ADDRESS_MISMATCH:
        qr->result = GW_ADDRESS_MISMATCH;
        break;
    case RTU_TIMEOUT:
    default:
        __atomic_fetch_add(&gw_stats.responses_timeout, 1, __ATOMIC_RELAXED);
        qr->result = GW_TIMEOUT;
        break;
    }

    /* Build a Modbus exception PDU (0x0B) so the client gets a defined error. */
    qr->response_pdu_len = gw_build_exception_pdu(qr->request_fc,
                                                  GW_EXCEPTION_GATEWAY_TARGET,
                                                  qr->response_pdu);
    diag_log_error(qr->unit_id, qr->request_fc, last, qr->exception_code,
                   qr->transaction_id);

done:
    if (gw_config.inter_frame_delay_ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(gw_config.inter_frame_delay_ms));
    }
    int total_ms = (int)((esp_timer_get_time() - start_us) / 1000);
    ESP_LOGI(TAG, "done txid=0x%04X result=%s in %d ms",
             qr->transaction_id, gw_result_str(qr->result), total_ms);
}

/* -------- RTU worker -------- */
void rtu_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "RTU worker started");
    esp_task_wdt_add(NULL);

    while (1) {
        gw_queued_request_t *qr = NULL;
        if (xQueueReceive(rtu_queue, &qr, pdMS_TO_TICKS(1000)) != pdTRUE) {
            esp_task_wdt_reset();
            if (gw_lifecycle.shutdown_requested) {
                ESP_LOGI(TAG, "RTU worker shutting down");
                if (gw_lifecycle.shutdown_sem)
                    xSemaphoreGive(gw_lifecycle.shutdown_sem);
                esp_task_wdt_delete(NULL);
                vTaskDelete(NULL);
            }
            continue;
        }

        UBaseType_t pending = uxQueueMessagesWaiting(rtu_queue);
        if (pending + 1 > gw_stats.queue_high_watermark) {
            gw_stats.queue_high_watermark = pending + 1;
        }

        if (qr->cancelled) {
            qr->result = GW_CLIENT_GONE;
        } else {
            process_queued_request(qr);
        }

        esp_task_wdt_reset();
        if (qr->caller_task != NULL) {
            xTaskNotifyGive(qr->caller_task);
        }
    }
}

/* -------- TCP client (per-connection) -------- */
void tcp_client_task(void *arg)
{
    int client_fd = (int)(intptr_t)arg;
    uint8_t  rx_buf[MBTCP_MAX_ADU_LEN];
    uint8_t  tx_buf[MBTCP_MAX_ADU_LEN];
    mbtcp_request_t req;
    gw_queued_request_t qr;
    bool pending = false;

    while (!gw_lifecycle.shutdown_requested) {
        int n = recv_full_frame(client_fd, rx_buf, sizeof(rx_buf));
        if (n <= 0) {
            ESP_LOGI(TAG, "client closed (n=%d)", n);
            break;
        }
        print_hex_buffer("TCP_RX", rx_buf, n);

        mbtcp_parse_result_t pr = parse_mbtcp_request(rx_buf, n, &req);
        if (pr != MBTCP_PARSE_OK) {
            ESP_LOGE(TAG, "MBAP parse: %s", mbtcp_parse_result_str(pr));
            continue;
        }

        memset(&qr, 0, sizeof(qr));
        qr.transaction_id = req.transaction_id;
        qr.unit_id        = req.unit_id;
        memcpy(qr.pdu, req.pdu, req.pdu_len);
        qr.pdu_len        = req.pdu_len;
        qr.request_fc     = req.pdu[0];
        qr.transport_type = TRANSPORT_TCP;
        qr.client_fd      = client_fd;
        qr.caller_task    = xTaskGetCurrentTaskHandle();

        gw_queued_request_t *qr_ptr = &qr;
        if (xQueueSend(rtu_queue, &qr_ptr,
                       pdMS_TO_TICKS(gw_config.queue_send_timeout_ms))
            != pdTRUE) {
            ESP_LOGW(TAG, "queue full, reject txid=0x%04X", qr.transaction_id);
            __atomic_fetch_add(&gw_stats.queue_full_count, 1, __ATOMIC_RELAXED);
            size_t tlen = build_mbtcp_exception(req.transaction_id, req.unit_id,
                                                req.pdu[0],
                                                GW_EXCEPTION_GATEWAY_PATH,
                                                tx_buf);
            gw_safe_send(client_fd, tx_buf, tlen);
            continue;
        }
        pending = true;
        uint32_t notified = ulTaskNotifyTake(pdTRUE,
                                             pdMS_TO_TICKS(gw_config.notify_wait_timeout_ms));
        pending = false;
        if (notified == 0) {
            ESP_LOGE(TAG, "notify timeout (worker stuck?)");
            continue;
        }
        if (qr.cancelled) break;

        size_t tlen = build_mbtcp_response(qr.transaction_id, qr.unit_id,
                                           qr.response_pdu, qr.response_pdu_len,
                                           tx_buf);
        print_hex_buffer("TCP_TX", tx_buf, tlen);

        if (gw_safe_send(client_fd, tx_buf, tlen) == GW_CLIENT_GONE) {
            break;
        }
    }

    if (pending) {
        qr.cancelled = true;
        ulTaskNotifyTake(pdTRUE,
                         pdMS_TO_TICKS(gw_config.notify_wait_timeout_ms));
    }

    close(client_fd);
    gw_decrement_clients();
    __atomic_fetch_add(&gw_stats.client_disconnects, 1, __ATOMIC_RELAXED);
    ESP_LOGI(TAG, "client task ended, active=%d", gw_get_active_clients());
    vTaskDelete(NULL);
}

/* -------- TCP accept -------- */
void tcp_accept_task(void *arg)
{
    (void)arg;
    int server_fd = start_tcp_server(gw_config.tcp_port);
    if (server_fd < 0) {
        ESP_LOGE(TAG, "TCP listen failed; accept task exits");
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "TCP accept started, max_clients=%u", gw_config.max_clients);

    while (!gw_lifecycle.shutdown_requested) {
        int cfd = tcp_accept_client(server_fd);
        if (cfd < 0) continue;

        if (gw_get_active_clients() >= gw_config.max_clients) {
            ESP_LOGW(TAG, "max_clients reached, rejecting");
            close(cfd);
            continue;
        }
        gw_increment_clients();

        char name[16];
        snprintf(name, sizeof(name), "tcp_cli_%d", gw_get_active_clients());
        if (xTaskCreate(tcp_client_task, name, 6144,
                        (void *)(intptr_t)cfd, 4, NULL) != pdPASS) {
            ESP_LOGE(TAG, "client task create failed");
            close(cfd);
            gw_decrement_clients();
        }
    }
    close(server_fd);
    vTaskDelete(NULL);
}
