/* Diagnostics & per-slave bookkeeping.
 * Phase 0.8 base + Phase 0.9 udp counters in printer + Phase 1.1 read accessors.
 */
#include "gw_diag.h"
#include "gateway.h"
#include "gw_config.h"
#include "modbus_rtu.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "DIAG";

static slave_stats_t s_slaves[DIAG_MAX_SLAVES];
static error_log_t   s_log;
static int64_t       s_boot_us;

esp_err_t diag_init(void)
{
    memset(s_slaves, 0, sizeof(s_slaves));
    memset(&s_log,    0, sizeof(s_log));
    s_boot_us = esp_timer_get_time();

    if (uart_bus_mutex == NULL) {
        uart_bus_mutex = xSemaphoreCreateMutex();
        if (uart_bus_mutex == NULL) {
            ESP_LOGE(TAG, "uart mutex create failed");
            return ESP_FAIL;
        }
    }
    ESP_LOGI(TAG, "diagnostics initialised");
    return ESP_OK;
}

void diag_update_slave(uint8_t addr, rtu_result_t r, uint8_t exc)
{
    if (addr < 1 || addr > DIAG_MAX_SLAVES) return;
    slave_stats_t *s = &s_slaves[addr - 1];
    int64_t now = esp_timer_get_time();

    s->requests++;
    switch (r) {
    case RTU_OK:
        s->responses_ok++;
        s->last_seen_us = now;
        break;
    case RTU_EXCEPTION:
        s->exceptions++;
        s->last_seen_us = now;
        s->last_error_type = (uint8_t)RTU_EXCEPTION;
        s->last_exception_code = exc;
        s->last_error_us = now;
        break;
    case RTU_TIMEOUT:
        s->timeouts++;
        s->last_error_type = (uint8_t)RTU_TIMEOUT;
        s->last_error_us = now;
        break;
    case RTU_CRC_ERROR:
        s->crc_errors++;
        s->last_error_type = (uint8_t)RTU_CRC_ERROR;
        s->last_error_us = now;
        break;
    case RTU_ADDRESS_MISMATCH:
        s->address_mismatch++;
        s->last_error_type = (uint8_t)RTU_ADDRESS_MISMATCH;
        s->last_error_us = now;
        break;
    default:
        break;
    }
}

void diag_log_error(uint8_t addr, uint8_t fc, rtu_result_t r, uint8_t exc,
                    uint16_t txid)
{
    if (r == RTU_OK) return;
    error_log_entry_t *e = &s_log.entries[s_log.head];
    e->timestamp_us   = esp_timer_get_time();
    e->slave_addr     = addr;
    e->function_code  = fc;
    e->error_type     = (uint8_t)r;
    e->exception_code = exc;
    e->transaction_id = txid;
    s_log.head  = (s_log.head + 1) % DIAG_ERROR_LOG_SIZE;
    if (s_log.count < DIAG_ERROR_LOG_SIZE) s_log.count++;
}

bool diag_is_slave_online(uint8_t addr)
{
    if (addr < 1 || addr > DIAG_MAX_SLAVES) return false;
    int64_t last = s_slaves[addr - 1].last_seen_us;
    if (last == 0) return false;
    return (esp_timer_get_time() - last) <
           ((int64_t)DIAG_ONLINE_TIMEOUT_MS * 1000);
}

const slave_stats_t *diag_get_slave_stats(uint8_t addr)
{
    if (addr < 1 || addr > DIAG_MAX_SLAVES) return NULL;
    return &s_slaves[addr - 1];
}

const error_log_t *diag_get_error_log(void) { return &s_log; }

/* ---- printers ---- */

void diag_print_status(void)
{
    int64_t now = esp_timer_get_time();
    uint32_t uptime_s = (uint32_t)((now - s_boot_us) / 1000000LL);
    int online = 0;
    for (int i = 0; i < DIAG_MAX_SLAVES; i++) {
        if (diag_is_slave_online(i + 1)) online++;
    }
    printf("\r\n=== Diag status ===\r\n");
    printf("  uptime:        %lu s\r\n", (unsigned long)uptime_s);
    printf("  free heap:     %u\r\n", (unsigned)esp_get_free_heap_size());
    printf("  online slaves: %d\r\n", online);
    printf("  requests:      %lu\r\n",
           (unsigned long)gw_stats.requests_total);
    printf("  ok:            %lu\r\n",
           (unsigned long)gw_stats.responses_ok);
}

void diag_print_stats(void) { gw_log_stats(); }

void diag_print_slaves(void)
{
    printf("\r\n=== Slaves ===\r\n");
    printf("  ADDR  REQ   OK   TO   CRC  EXC  ONLINE\r\n");
    for (int i = 0; i < DIAG_MAX_SLAVES; i++) {
        const slave_stats_t *s = &s_slaves[i];
        if (s->requests == 0) continue;
        printf("  %3d  %4lu %4lu %4lu %4lu %4lu  %s\r\n",
               i + 1,
               (unsigned long)s->requests,
               (unsigned long)s->responses_ok,
               (unsigned long)s->timeouts,
               (unsigned long)s->crc_errors,
               (unsigned long)s->exceptions,
               diag_is_slave_online(i + 1) ? "yes" : "no");
    }
}

void diag_print_slave_detail(uint8_t addr)
{
    if (addr < 1 || addr > DIAG_MAX_SLAVES) {
        printf("addr out of range\r\n");
        return;
    }
    const slave_stats_t *s = &s_slaves[addr - 1];
    printf("\r\n=== Slave %u ===\r\n", addr);
    printf("  requests:           %lu\r\n", (unsigned long)s->requests);
    printf("  ok:                 %lu\r\n", (unsigned long)s->responses_ok);
    printf("  timeouts:           %lu\r\n", (unsigned long)s->timeouts);
    printf("  crc errors:         %lu\r\n", (unsigned long)s->crc_errors);
    printf("  exceptions:         %lu\r\n", (unsigned long)s->exceptions);
    printf("  addr mismatches:    %lu\r\n", (unsigned long)s->address_mismatch);
    printf("  last error type:    %u\r\n", s->last_error_type);
    printf("  last exception:     0x%02X\r\n", s->last_exception_code);
    printf("  online:             %s\r\n",
           diag_is_slave_online(addr) ? "yes" : "no");
}

void diag_print_errors(void)
{
    printf("\r\n=== Recent errors (%u) ===\r\n", s_log.count);
    int idx;
    for (int i = 0; i < s_log.count; i++) {
        idx = (s_log.head + DIAG_ERROR_LOG_SIZE - s_log.count + i) %
              DIAG_ERROR_LOG_SIZE;
        const error_log_entry_t *e = &s_log.entries[idx];
        printf("  [%lld ms]  slave=%u FC=0x%02X type=%u exc=0x%02X txid=0x%04X\r\n",
               (long long)(e->timestamp_us / 1000),
               e->slave_addr, e->function_code,
               e->error_type, e->exception_code, e->transaction_id);
    }
}

void diag_print_udp(void)
{
    printf("\r\n=== UDP stats ===\r\n");
    printf("  requests:  %lu\r\n", (unsigned long)gw_stats.udp_requests_total);
    printf("  ok:        %lu\r\n", (unsigned long)gw_stats.udp_responses_ok);
    printf("  error:     %lu\r\n", (unsigned long)gw_stats.udp_responses_error);
    printf("  parse:     %lu\r\n", (unsigned long)gw_stats.udp_parse_errors);
    printf("  sendto:    %lu\r\n", (unsigned long)gw_stats.udp_sendto_errors);
}

void diag_print_scan(const scan_result_t *r, int n)
{
    printf("\r\n=== Scan results ===\r\n");
    for (int i = 0; i < n; i++) {
        printf("  addr %3u : %s",
               r[i].address, r[i].present ? "PRESENT" : "absent");
        if (r[i].present) {
            printf("  rtt=%d ms result=%u",
                   r[i].rtt_ms, r[i].result);
            if (r[i].exception_code) {
                printf(" exc=0x%02X", r[i].exception_code);
            }
        }
        printf("\r\n");
    }
}

/* ---- scan ---- */
int diag_scan(uint8_t start_addr, uint8_t end_addr,
              scan_result_t *out, int max_results)
{
    if (start_addr < 1) start_addr = 1;
    if (end_addr > DIAG_MAX_SLAVES) end_addr = DIAG_MAX_SLAVES;
    if (max_results <= 0) return 0;

    /* The simplest probe: FC03 read 1 register at address 0. We piggyback on
     * the same RTU plumbing the worker uses, so we serialise via the bus
     * mutex from gateway.c. */

    uint8_t tx[8];
    uint8_t rx[RTU_FRAME_MAX];
    rtu_response_t rresp;
    int idx = 0;

    if (xSemaphoreTake(uart_bus_mutex, pdMS_TO_TICKS(5000)) != pdTRUE) {
        ESP_LOGE(TAG, "scan: mutex timeout");
        return 0;
    }
    for (uint8_t a = start_addr; a <= end_addr && idx < max_results; a++) {
        size_t n = build_fc03_request(a, 0, 1, tx);
        send_rtu_frame(tx, n);
        int got = recv_rtu_frame(rx, sizeof(rx),
                                 DIAG_SCAN_TIMEOUT_MS, 5);
        scan_result_t *r = &out[idx++];
        r->address = a;
        if (got == 0) {
            r->present = false;
            r->result  = (uint8_t)RTU_TIMEOUT;
            r->rtt_ms  = -1;
            continue;
        }
        rtu_result_t v = validate_rtu_response(rx, got, a, &rresp);
        r->present = (v == RTU_OK || v == RTU_EXCEPTION);
        r->result  = (uint8_t)v;
        r->exception_code = rresp.exception_code;
        r->rtt_ms  = 0;
    }
    xSemaphoreGive(uart_bus_mutex);
    return idx;
}

/* ---- console ---- */
void diag_reset(void)
{
    memset(s_slaves, 0, sizeof(s_slaves));
    memset(&s_log,    0, sizeof(s_log));
    gw_stats_reset();
    printf("diag reset\r\n");
}

void diag_handle_command(const char *cmd)
{
    if (!cmd) return;
    if      (!strcmp(cmd, "status"))   diag_print_status();
    else if (!strcmp(cmd, "stats"))    diag_print_stats();
    else if (!strcmp(cmd, "slaves"))   diag_print_slaves();
    else if (!strcmp(cmd, "errors"))   diag_print_errors();
    else if (!strcmp(cmd, "udp"))      diag_print_udp();
    else if (!strcmp(cmd, "reset"))    diag_reset();
    else if (!strncmp(cmd, "slave ", 6))
        diag_print_slave_detail((uint8_t)atoi(cmd + 6));
    else if (!strncmp(cmd, "scan", 4)) {
        uint8_t start = 1, end = DIAG_MAX_SLAVES;
        const char *p = cmd + 4;
        while (*p == ' ') p++;
        if (*p) start = (uint8_t)atoi(p);
        const char *sp = strchr(p, ' ');
        if (sp) end = (uint8_t)atoi(sp + 1);
        scan_result_t out[DIAG_MAX_SLAVES];
        int n = diag_scan(start, end, out, DIAG_MAX_SLAVES);
        diag_print_scan(out, n);
    }
    else printf("Usage: diag {status|stats|slaves|slave N|errors|udp|scan [s] [e]|reset}\r\n");
}
