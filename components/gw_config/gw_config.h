#ifndef GW_CONFIG_H
#define GW_CONFIG_H

#include "esp_err.h"

#include <stdint.h>
#include <stdbool.h>

#define CONFIG_VERSION    3
#define CONFIG_NAMESPACE  "gateway"

typedef struct {
    /* ── Network ── */
    char     ip_addr[16];
    char     ip_mask[16];
    char     ip_gw[16];
    uint8_t  dhcp_enabled;
    uint16_t tcp_port;

    /* ── Serial / RTU ── */
    uint32_t baud_rate;
    uint8_t  parity;        /* 0 = none, 1 = odd, 2 = even */
    uint8_t  stop_bits;     /* 1 or 2 */
    uint8_t  data_bits;     /* 7 or 8 */

    /* ── Gateway / RTU transaction ── */
    uint32_t response_timeout_ms;
    uint32_t inter_byte_timeout_ms;
    uint8_t  max_retries;
    uint32_t retry_delay_ms;
    uint32_t inter_frame_delay_ms;

    /* ── Multi-client / queue ── */
    uint8_t  max_clients;
    uint8_t  queue_depth;
    uint32_t queue_send_timeout_ms;
    uint32_t notify_wait_timeout_ms;

    /* ── UDP (Phase 0.9) ── */
    uint8_t  udp_enabled;
    uint16_t udp_port;

    /* ── Auth (Phase 1.1) ── */
    uint8_t  auth_enabled;
    char     auth_user[32];
    char     auth_pass[32];

    /* ── Hardening (Phase 1.1) ── */
    uint16_t wdt_timeout_s;
    uint16_t health_log_interval_s;

    /* ── Phase B.3 — force-change-password ── */
    uint8_t  must_change_password;   /* 1 after factory reset / fresh flash */
} gw_config_t;

/* Phase B.3 helpers exposed for the web layer's password handler. */
bool gw_config_is_strong_password(const char *pw, const char *user);
esp_err_t gw_config_set_password(const char *new_pass);

extern gw_config_t gw_config;

void       config_set_defaults(void);
esp_err_t  config_load(void);
esp_err_t  config_save(void);
esp_err_t  config_reset(void);
void       config_print(void);
bool       config_validate(const char **error_msg);
esp_err_t  config_set_field(const char *key, const char *value);

/* Long-running serial console (config get/set, diag commands). */
void config_console_task(void *arg);

#endif /* GW_CONFIG_H */
