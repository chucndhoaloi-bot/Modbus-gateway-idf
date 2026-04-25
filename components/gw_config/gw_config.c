/* Persistent configuration in NVS + a tiny serial console.
 * Phase 0.7 base + Phase 0.9 UDP fields + Phase 1.1 auth + watchdog fields.
 */
#include "gw_config.h"
/* Forward decl to avoid component-level cycle gw_config <-> gw_diag.
 * gw_diag links into gw_diag component which itself depends on gw_config. */
extern void diag_handle_command(const char *cmd);

#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>     /* strcasecmp */

static const char *TAG = "CFG";

gw_config_t gw_config;

void config_set_defaults(void)
{
    memset(&gw_config, 0, sizeof(gw_config));

    /* Network */
    strcpy(gw_config.ip_addr, "192.168.1.50");
    strcpy(gw_config.ip_mask, "255.255.255.0");
    strcpy(gw_config.ip_gw,   "192.168.1.1");
    gw_config.dhcp_enabled = 1;
    gw_config.tcp_port     = 502;

    /* Serial */
    gw_config.baud_rate = 9600;
    gw_config.parity    = 0;
    gw_config.stop_bits = 1;
    gw_config.data_bits = 8;

    /* RTU */
    gw_config.response_timeout_ms   = 1000;
    gw_config.inter_byte_timeout_ms = 5;
    gw_config.max_retries           = 2;
    gw_config.retry_delay_ms        = 50;
    gw_config.inter_frame_delay_ms  = 5;

    /* Queue */
    gw_config.max_clients            = 4;
    gw_config.queue_depth            = 8;
    gw_config.queue_send_timeout_ms  = 100;
    gw_config.notify_wait_timeout_ms = 10000;

    /* UDP */
    gw_config.udp_enabled = 1;
    gw_config.udp_port    = 502;

    /* Auth */
    gw_config.auth_enabled = 1;
    strcpy(gw_config.auth_user, "admin");
    strcpy(gw_config.auth_pass, "admin");

    /* Hardening */
    gw_config.wdt_timeout_s         = 10;
    gw_config.health_log_interval_s = 60;

    /* Phase B.3 — operator MUST set a real password before any API works. */
    gw_config.must_change_password  = 1;
}

static void nvs_get_str_safe(nvs_handle_t h, const char *k,
                             char *out, size_t cap)
{
    size_t len = cap;
    esp_err_t err = nvs_get_str(h, k, out, &len);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "read '%s': %s", k, esp_err_to_name(err));
    }
}

esp_err_t config_load(void)
{
    config_set_defaults();

    nvs_handle_t h;
    esp_err_t err = nvs_open(CONFIG_NAMESPACE, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "NVS namespace empty, saving defaults");
        return config_save();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open: %s", esp_err_to_name(err));
        return err;
    }

    uint8_t version = 0;
    nvs_get_u8(h, "cfg_ver", &version);
    /* Phase B.3 / Flag 3 — when CONFIG_VERSION bumps we still load every
     * key that *does* exist in NVS so user-tuned network / serial /
     * username settings survive a firmware upgrade. Only fields the new
     * firmware introduces will fall back to config_set_defaults() values
     * (e.g. must_change_password defaults to 1, which deliberately
     * re-prompts the operator after the upgrade). */
    bool migrating = (version != CONFIG_VERSION);
    if (migrating) {
        ESP_LOGW(TAG, "Config version %u → %u, migrating (keeping existing fields)",
                 version, CONFIG_VERSION);
    }

    nvs_get_u8(h,  "dhcp",        &gw_config.dhcp_enabled);
    nvs_get_str_safe(h, "ip",      gw_config.ip_addr, sizeof(gw_config.ip_addr));
    nvs_get_str_safe(h, "mask",    gw_config.ip_mask, sizeof(gw_config.ip_mask));
    nvs_get_str_safe(h, "gw",      gw_config.ip_gw,   sizeof(gw_config.ip_gw));
    nvs_get_u16(h, "tcp_port",    &gw_config.tcp_port);
    nvs_get_u32(h, "baud",        &gw_config.baud_rate);
    nvs_get_u8(h,  "parity",      &gw_config.parity);
    nvs_get_u8(h,  "stop_bits",   &gw_config.stop_bits);
    nvs_get_u8(h,  "data_bits",   &gw_config.data_bits);
    nvs_get_u32(h, "rtu_timeout", &gw_config.response_timeout_ms);
    nvs_get_u32(h, "byte_to",     &gw_config.inter_byte_timeout_ms);
    nvs_get_u8(h,  "retries",     &gw_config.max_retries);
    nvs_get_u32(h, "retry_dly",   &gw_config.retry_delay_ms);
    nvs_get_u32(h, "frame_dly",   &gw_config.inter_frame_delay_ms);
    nvs_get_u8(h,  "max_cli",     &gw_config.max_clients);
    nvs_get_u8(h,  "q_depth",     &gw_config.queue_depth);
    nvs_get_u32(h, "q_send_to",   &gw_config.queue_send_timeout_ms);
    nvs_get_u32(h, "notify_to",   &gw_config.notify_wait_timeout_ms);
    nvs_get_u8(h,  "udp_en",      &gw_config.udp_enabled);
    nvs_get_u16(h, "udp_port",    &gw_config.udp_port);
    nvs_get_u8(h,  "auth_en",     &gw_config.auth_enabled);
    nvs_get_str_safe(h, "auth_u",  gw_config.auth_user, sizeof(gw_config.auth_user));
    nvs_get_str_safe(h, "auth_p",  gw_config.auth_pass, sizeof(gw_config.auth_pass));
    nvs_get_u16(h, "wdt_to",      &gw_config.wdt_timeout_s);
    nvs_get_u16(h, "hlt_intv",    &gw_config.health_log_interval_s);
    nvs_get_u8(h,  "must_chg",    &gw_config.must_change_password);

    nvs_close(h);

    if (migrating) {
        /* Force re-prompt of password policy on every major bump. */
        gw_config.must_change_password = 1;
        ESP_LOGW(TAG, "Migrated config; persisting with new version");
        return config_save();
    }
    ESP_LOGI(TAG, "Config loaded (v%d)", CONFIG_VERSION);
    return ESP_OK;
}

esp_err_t config_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open RW: %s", esp_err_to_name(err));
        return err;
    }

    nvs_set_u8(h,  "cfg_ver",    CONFIG_VERSION);
    nvs_set_u8(h,  "dhcp",       gw_config.dhcp_enabled);
    nvs_set_str(h, "ip",         gw_config.ip_addr);
    nvs_set_str(h, "mask",       gw_config.ip_mask);
    nvs_set_str(h, "gw",         gw_config.ip_gw);
    nvs_set_u16(h, "tcp_port",   gw_config.tcp_port);
    nvs_set_u32(h, "baud",       gw_config.baud_rate);
    nvs_set_u8(h,  "parity",     gw_config.parity);
    nvs_set_u8(h,  "stop_bits",  gw_config.stop_bits);
    nvs_set_u8(h,  "data_bits",  gw_config.data_bits);
    nvs_set_u32(h, "rtu_timeout",gw_config.response_timeout_ms);
    nvs_set_u32(h, "byte_to",    gw_config.inter_byte_timeout_ms);
    nvs_set_u8(h,  "retries",    gw_config.max_retries);
    nvs_set_u32(h, "retry_dly",  gw_config.retry_delay_ms);
    nvs_set_u32(h, "frame_dly",  gw_config.inter_frame_delay_ms);
    nvs_set_u8(h,  "max_cli",    gw_config.max_clients);
    nvs_set_u8(h,  "q_depth",    gw_config.queue_depth);
    nvs_set_u32(h, "q_send_to",  gw_config.queue_send_timeout_ms);
    nvs_set_u32(h, "notify_to",  gw_config.notify_wait_timeout_ms);
    nvs_set_u8(h,  "udp_en",     gw_config.udp_enabled);
    nvs_set_u16(h, "udp_port",   gw_config.udp_port);
    nvs_set_u8(h,  "auth_en",    gw_config.auth_enabled);
    nvs_set_str(h, "auth_u",     gw_config.auth_user);
    nvs_set_str(h, "auth_p",     gw_config.auth_pass);
    nvs_set_u16(h, "wdt_to",     gw_config.wdt_timeout_s);
    nvs_set_u16(h, "hlt_intv",   gw_config.health_log_interval_s);
    nvs_set_u8(h,  "must_chg",   gw_config.must_change_password);

    err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "commit: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "Config saved");
    }
    return err;
}

esp_err_t config_reset(void)
{
    config_set_defaults();
    return config_save();
}

/* ─────────────────────────────────────────────────────────────────────
 *  Phase B.3 — password helpers.
 * ───────────────────────────────────────────────────────────────────── */

static const char *k_weak_passwords[] = {
    "admin", "password", "12345678", "qwerty", "letmein",
    "modbus", "gateway", "rs485", "operator", "service",
    NULL,
};

bool gw_config_is_strong_password(const char *pw, const char *user)
{
    if (!pw) return false;
    size_t n = strlen(pw);
    if (n < 8 || n > 31)              return false;
    if (user && strcmp(pw, user) == 0) return false;
    for (int i = 0; k_weak_passwords[i]; i++) {
        if (strcasecmp(pw, k_weak_passwords[i]) == 0) return false;
    }
    return true;
}

esp_err_t gw_config_set_password(const char *new_pass)
{
    if (!gw_config_is_strong_password(new_pass, gw_config.auth_user)) {
        return ESP_ERR_INVALID_ARG;
    }
    strncpy(gw_config.auth_pass, new_pass, sizeof(gw_config.auth_pass) - 1);
    gw_config.auth_pass[sizeof(gw_config.auth_pass) - 1] = '\0';
    gw_config.must_change_password = 0;
    return config_save();
}

void config_print(void)
{
    ESP_LOGI(TAG, "===== Gateway config =====");
    ESP_LOGI(TAG, "  DHCP=%s IP=%s mask=%s gw=%s TCP=%u UDP=%s:%u",
             gw_config.dhcp_enabled ? "yes" : "no",
             gw_config.ip_addr, gw_config.ip_mask, gw_config.ip_gw,
             gw_config.tcp_port,
             gw_config.udp_enabled ? "on" : "off",
             gw_config.udp_port);
    ESP_LOGI(TAG, "  Serial: %lu %d%c%d  rsp=%lums byte=%lums retries=%u",
             (unsigned long)gw_config.baud_rate,
             gw_config.data_bits,
             gw_config.parity == 0 ? 'N' : (gw_config.parity == 1 ? 'O' : 'E'),
             gw_config.stop_bits,
             (unsigned long)gw_config.response_timeout_ms,
             (unsigned long)gw_config.inter_byte_timeout_ms,
             gw_config.max_retries);
    ESP_LOGI(TAG, "  Queue: depth=%u clients=%u",
             gw_config.queue_depth, gw_config.max_clients);
    ESP_LOGI(TAG, "  Auth: %s user=%s",
             gw_config.auth_enabled ? "on" : "off",
             gw_config.auth_user);
    ESP_LOGI(TAG, "  WDT timeout=%us  health log=%us",
             gw_config.wdt_timeout_s, gw_config.health_log_interval_s);
    ESP_LOGI(TAG, "==========================");
}

bool config_validate(const char **err_msg)
{
    if (gw_config.tcp_port == 0)        { *err_msg = "tcp_port == 0"; return false; }
    if (gw_config.baud_rate < 1200)     { *err_msg = "baud_rate too low"; return false; }
    if (gw_config.parity > 2)           { *err_msg = "parity must be 0/1/2"; return false; }
    if (gw_config.stop_bits != 1 && gw_config.stop_bits != 2)
                                        { *err_msg = "stop_bits must be 1 or 2"; return false; }
    if (gw_config.data_bits != 7 && gw_config.data_bits != 8)
                                        { *err_msg = "data_bits must be 7 or 8"; return false; }
    if (gw_config.max_clients == 0)     { *err_msg = "max_clients == 0"; return false; }
    if (gw_config.queue_depth == 0)     { *err_msg = "queue_depth == 0"; return false; }
    if (gw_config.udp_enabled > 1)      { *err_msg = "udp_enabled must be 0/1"; return false; }
    if (gw_config.udp_port == 0)        { *err_msg = "udp_port == 0"; return false; }
    if (gw_config.auth_enabled > 1)     { *err_msg = "auth_enabled must be 0/1"; return false; }
    if (gw_config.wdt_timeout_s < 3)    { *err_msg = "wdt_timeout_s < 3"; return false; }
    return true;
}

esp_err_t config_set_field(const char *key, const char *value)
{
    if (!key || !value) return ESP_ERR_INVALID_ARG;

    if      (!strcmp(key, "dhcp"))        gw_config.dhcp_enabled = (uint8_t)atoi(value);
    else if (!strcmp(key, "ip"))          strncpy(gw_config.ip_addr, value, sizeof(gw_config.ip_addr) - 1);
    else if (!strcmp(key, "mask"))        strncpy(gw_config.ip_mask, value, sizeof(gw_config.ip_mask) - 1);
    else if (!strcmp(key, "gw"))          strncpy(gw_config.ip_gw,   value, sizeof(gw_config.ip_gw)   - 1);
    else if (!strcmp(key, "tcp_port"))    gw_config.tcp_port = (uint16_t)atoi(value);
    else if (!strcmp(key, "baud"))        gw_config.baud_rate = (uint32_t)atol(value);
    else if (!strcmp(key, "parity"))      gw_config.parity = (uint8_t)atoi(value);
    else if (!strcmp(key, "stop_bits"))   gw_config.stop_bits = (uint8_t)atoi(value);
    else if (!strcmp(key, "data_bits"))   gw_config.data_bits = (uint8_t)atoi(value);
    else if (!strcmp(key, "rtu_timeout")) gw_config.response_timeout_ms = (uint32_t)atol(value);
    else if (!strcmp(key, "byte_to"))     gw_config.inter_byte_timeout_ms = (uint32_t)atol(value);
    else if (!strcmp(key, "retries"))     gw_config.max_retries = (uint8_t)atoi(value);
    else if (!strcmp(key, "retry_dly"))   gw_config.retry_delay_ms = (uint32_t)atol(value);
    else if (!strcmp(key, "frame_dly"))   gw_config.inter_frame_delay_ms = (uint32_t)atol(value);
    else if (!strcmp(key, "max_cli"))     gw_config.max_clients = (uint8_t)atoi(value);
    else if (!strcmp(key, "q_depth"))     gw_config.queue_depth = (uint8_t)atoi(value);
    else if (!strcmp(key, "udp_en"))      gw_config.udp_enabled = (uint8_t)atoi(value);
    else if (!strcmp(key, "udp_port"))    gw_config.udp_port = (uint16_t)atoi(value);
    else if (!strcmp(key, "auth_en"))     gw_config.auth_enabled = (uint8_t)atoi(value);
    else if (!strcmp(key, "auth_user"))   strncpy(gw_config.auth_user, value, sizeof(gw_config.auth_user) - 1);
    else if (!strcmp(key, "auth_pass")) {
        /* Phase B.3 — even on the local serial console, route password
         * changes through the strong-password validator and clear
         * must_change_password atomically. NVS commit happens inside. */
        return gw_config_set_password(value);
    }
    else if (!strcmp(key, "wdt_to"))      gw_config.wdt_timeout_s = (uint16_t)atoi(value);
    else if (!strcmp(key, "hlt_intv"))    gw_config.health_log_interval_s = (uint16_t)atoi(value);
    else if (!strcmp(key, "must_chg")) {
        /* Phase B.3 — physical-console rescue: allow ONLY clearing the
         * lock (set to 0). Re-arming via console would be footgun. To
         * lock the device again, run "reset" (factory defaults). */
        if (strcmp(value, "0") != 0) return ESP_ERR_INVALID_ARG;
        gw_config.must_change_password = 0;
    }
    else                                  return ESP_ERR_NOT_FOUND;
    return ESP_OK;
}

/* ---------- Tiny line-based serial console ---------- */

static int read_line(char *buf, size_t cap)
{
    size_t pos = 0;
    while (pos + 1 < cap) {
        uint8_t ch;
        int n = uart_read_bytes(UART_NUM_0, &ch, 1, pdMS_TO_TICKS(100));
        if (n <= 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            putchar('\n'); fflush(stdout);
            buf[pos] = '\0';
            return (int)pos;
        }
        if (ch == 0x7F || ch == 0x08) {
            if (pos > 0) { pos--; printf("\b \b"); fflush(stdout); }
            continue;
        }
        if (ch >= 0x20 && ch < 0x7F) {
            buf[pos++] = (char)ch;
            putchar(ch); fflush(stdout);
        }
    }
    buf[pos] = '\0';
    return (int)pos;
}

static void cmd_help(void)
{
    printf("Commands:\r\n");
    printf("  help                       - this message\r\n");
    printf("  show                       - print current config\r\n");
    printf("  set <key> <value>          - set a config field (then 'save')\r\n");
    printf("    e.g. set auth_pass <strong-pw>   (validated, clears must_chg)\r\n");
    printf("    e.g. set must_chg 0              (rescue: clear lock only)\r\n");
    printf("  save                       - persist config to NVS\r\n");
    printf("  reset                      - reset to defaults + save\r\n");
    printf("  reboot                     - reboot the gateway\r\n");
    printf("  diag <cmd>                 - run diagnostic (status|stats|slaves|errors|udp|scan)\r\n");
}

void config_console_task(void *arg)
{
    (void)arg;
    char line[160];
    printf("\r\n=== Modbus Gateway console — type 'help' ===\r\n> ");
    fflush(stdout);

    for (;;) {
        if (read_line(line, sizeof(line)) <= 0) {
            printf("> "); fflush(stdout);
            continue;
        }
        if (!strcmp(line, "help"))               cmd_help();
        else if (!strcmp(line, "show"))          config_print();
        else if (!strcmp(line, "save"))          config_save();
        else if (!strcmp(line, "reset"))         config_reset();
        else if (!strcmp(line, "reboot"))        esp_restart();
        else if (!strncmp(line, "set ", 4)) {
            char *sp = strchr(line + 4, ' ');
            if (!sp) {
                printf("usage: set <key> <value>\r\n");
            } else {
                *sp = '\0';
                esp_err_t err = config_set_field(line + 4, sp + 1);
                printf("set %s = %s -> %s\r\n",
                       line + 4, sp + 1,
                       err == ESP_OK ? "OK"
                       : err == ESP_ERR_NOT_FOUND ? "unknown key"
                       : "invalid arg");
            }
        }
        else if (!strncmp(line, "diag ", 5))     diag_handle_command(line + 5);
        else if (!strcmp(line, "diag"))          diag_handle_command("status");
        else printf("Unknown command. Type 'help'.\r\n");

        printf("> "); fflush(stdout);
    }
}
