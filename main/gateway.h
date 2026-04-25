#ifndef GATEWAY_H
#define GATEWAY_H

#include "modbus_tcp.h"
#include "modbus_rtu.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_err.h"

#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>

/* ──────────────────────────────────────────────────────────
 * Result codes used by the gateway task pipeline.
 * ────────────────────────────────────────────────────────── */
typedef enum {
    GW_OK = 0,
    GW_SLAVE_EXCEPTION,
    GW_TIMEOUT,
    GW_CRC_ERROR,
    GW_INVALID_FRAME,
    GW_CLIENT_GONE,
    GW_ADDRESS_MISMATCH,
    GW_QUEUE_FULL,
    GW_PENDING,
} gw_result_t;

const char *gw_result_str(gw_result_t r);

/* ──────────────────────────────────────────────────────────
 * Transport (Phase 0.9 — UDP support).
 * ────────────────────────────────────────────────────────── */
typedef enum {
    TRANSPORT_TCP = 0,
    TRANSPORT_UDP = 1,
} gw_transport_t;

/* ──────────────────────────────────────────────────────────
 * Aggregate stats (used by /api/diag and console "diag stats").
 * ────────────────────────────────────────────────────────── */
typedef struct {
    uint32_t requests_total;
    uint32_t responses_ok;
    uint32_t responses_timeout;
    uint32_t responses_crc_error;
    uint32_t responses_exception;
    uint32_t responses_invalid;
    uint32_t retries_total;
    uint32_t client_disconnects;
    uint32_t queue_full_count;
    uint32_t queue_high_watermark;

    /* UDP */
    uint32_t udp_requests_total;
    uint32_t udp_responses_ok;
    uint32_t udp_responses_error;
    uint32_t udp_parse_errors;
    uint32_t udp_sendto_errors;
} gw_stats_t;

extern gw_stats_t gw_stats;

void gw_log_stats(void);
void gw_stats_reset(void);

/* ──────────────────────────────────────────────────────────
 * Queued request — owned by the producer task (TCP / UDP),
 * worker fills the response and signals via task notify.
 * ────────────────────────────────────────────────────────── */
typedef struct {
    /* Producer-filled */
    uint16_t       transaction_id;
    uint8_t        unit_id;
    uint8_t        pdu[MBTCP_MAX_PDU_LEN];
    size_t         pdu_len;
    uint8_t        request_fc;

    gw_transport_t transport_type;
    int            client_fd;            /* TCP: socket fd. UDP: -1.   */
    int            udp_socket_fd;        /* UDP: shared sendto socket. */
    struct sockaddr_in udp_client_addr;  /* UDP: peer.                 */

    TaskHandle_t   caller_task;
    volatile bool  cancelled;

    /* Worker-filled */
    gw_result_t    result;
    uint8_t        response_pdu[MBTCP_MAX_PDU_LEN];
    size_t         response_pdu_len;
    uint8_t        exception_code;
} gw_queued_request_t;

/* Single FIFO RTU request queue. Created by main before tasks start. */
extern QueueHandle_t rtu_queue;

/* UART bus mutex — exported for potential console-side scan helpers. */
extern SemaphoreHandle_t uart_bus_mutex;

/* ──────────────────────────────────────────────────────────
 * Lifecycle (graceful shutdown / reboot — Phase 1.1).
 * ────────────────────────────────────────────────────────── */
typedef struct {
    volatile bool      shutdown_requested;
    SemaphoreHandle_t  shutdown_sem;
} gw_lifecycle_t;

extern gw_lifecycle_t gw_lifecycle;

/* ──────────────────────────────────────────────────────────
 * Active client tracking (atomic).
 * ────────────────────────────────────────────────────────── */
int  gw_get_active_clients(void);
void gw_increment_clients(void);
void gw_decrement_clients(void);

/* ──────────────────────────────────────────────────────────
 * Frame translation helpers.
 * ────────────────────────────────────────────────────────── */
#define GW_EXCEPTION_GATEWAY_TARGET 0x0B
#define GW_EXCEPTION_GATEWAY_PATH   0x0A

size_t gw_tcp_to_rtu(uint8_t unit_id, const uint8_t *pdu, size_t pdu_len,
                     uint8_t *rtu_buf);
size_t gw_rtu_to_pdu(const uint8_t *rtu_frame, size_t rtu_len, uint8_t *pdu_buf);
size_t gw_build_exception_pdu(uint8_t original_fc, uint8_t exc_code,
                              uint8_t *pdu_buf);

gw_result_t gw_safe_send(int client_fd, const uint8_t *buf, size_t len);

/* ──────────────────────────────────────────────────────────
 * Tasks.
 * ────────────────────────────────────────────────────────── */
void rtu_worker_task(void *arg);
void tcp_accept_task(void *arg);     /* arg = (int)server_fd */
void tcp_client_task(void *arg);     /* arg = (int)client_fd */

#endif /* GATEWAY_H */
