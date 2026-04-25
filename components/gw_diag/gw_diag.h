#ifndef GW_DIAG_H
#define GW_DIAG_H

#include "modbus_rtu.h"
#include "esp_err.h"

#include <stdbool.h>
#include <stdint.h>

#define DIAG_MAX_SLAVES         32
#define DIAG_ERROR_LOG_SIZE     16
#define DIAG_ONLINE_TIMEOUT_MS  30000
#define DIAG_SCAN_TIMEOUT_MS    300

typedef struct {
    uint32_t requests;
    uint32_t responses_ok;
    uint32_t timeouts;
    uint32_t crc_errors;
    uint32_t exceptions;
    uint32_t address_mismatch;
    int64_t  last_seen_us;
    int64_t  last_error_us;
    uint8_t  last_error_type;
    uint8_t  last_exception_code;
} slave_stats_t;

typedef struct {
    int64_t  timestamp_us;
    uint8_t  slave_addr;
    uint8_t  function_code;
    uint8_t  error_type;
    uint8_t  exception_code;
    uint16_t transaction_id;
} error_log_entry_t;

typedef struct {
    error_log_entry_t entries[DIAG_ERROR_LOG_SIZE];
    uint8_t head;
    uint8_t count;
} error_log_t;

typedef struct {
    uint8_t  address;
    bool     present;
    uint8_t  result;
    uint8_t  exception_code;
    int      rtt_ms;
} scan_result_t;

esp_err_t diag_init(void);

void diag_update_slave(uint8_t address, rtu_result_t result, uint8_t exc);
void diag_log_error(uint8_t slave_addr, uint8_t fc, rtu_result_t error_type,
                    uint8_t exc, uint16_t transaction_id);

bool diag_is_slave_online(uint8_t address);

int  diag_scan(uint8_t start_addr, uint8_t end_addr,
               scan_result_t *results, int max_results);

void diag_print_status(void);
void diag_print_stats(void);
void diag_print_slaves(void);
void diag_print_slave_detail(uint8_t address);
void diag_print_errors(void);
void diag_print_udp(void);
void diag_print_scan(const scan_result_t *results, int count);

void diag_reset(void);
void diag_handle_command(const char *cmd);

/* Read-only access for the web /api/diag handler. */
const slave_stats_t *diag_get_slave_stats(uint8_t address);
const error_log_t   *diag_get_error_log(void);

#endif /* GW_DIAG_H */
