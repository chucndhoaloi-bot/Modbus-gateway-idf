/* HTTP server with embedded web UI + JSON config / status / OTA APIs.
 * Phase 1.0 base + Phase 1.1 auth + OTA endpoints.
 */
#include "gw_web.h"
#include "net_eth.h"
#include "gw_auth.h"
#include "gw_config.h"
#include "gw_diag.h"
#include "gw_health.h"
#include "gw_ota.h"
#include "gateway.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_https_server.h"
#include "cJSON.h"

#include <string.h>
#include <stdio.h>
#include <stdbool.h>

static const char *TAG = "WEB";

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");
extern const uint8_t style_css_start[]  asm("_binary_style_css_start");
extern const uint8_t style_css_end[]    asm("_binary_style_css_end");
extern const uint8_t app_js_start[]     asm("_binary_app_js_start");
extern const uint8_t app_js_end[]       asm("_binary_app_js_end");

/* TLS server cert + private key, embedded as text via EMBED_TXTFILES. */
extern const uint8_t srv_crt_start[]    asm("_binary_server_crt_start");
extern const uint8_t srv_crt_end[]      asm("_binary_server_crt_end");
extern const uint8_t srv_key_start[]    asm("_binary_server_key_start");
extern const uint8_t srv_key_end[]      asm("_binary_server_key_end");

/* ---------- helpers ---------- */

/* Phase B.3 — Reject API access while the operator hasn't set a real
 * admin password yet. Return true if the response was already sent and
 * the caller must bail out. */
static bool reject_if_locked(httpd_req_t *req)
{
    if (!gw_config.must_change_password) return false;
    httpd_resp_set_status(req, "423 Locked");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req,
        "{\"error\":\"must_change_password\","
        "\"msg\":\"Set a new admin password before using the API.\"}");
    return true;
}

/* Phase B.3 — combined guard: HTTP Basic Auth + lock check.
 * Used by every handler EXCEPT /api/status (UI needs to read the flag)
 * and POST /api/config/password (the only way out of locked state). */
static bool gw_auth_and_unlock(httpd_req_t *req)
{
    if (!gw_auth_check(req))   return false;   /* response already sent */
    if (reject_if_locked(req)) return false;
    return true;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *json = cJSON_PrintUnformatted(root);
    if (!json) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "json error");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, strlen(json));
    free(json);
    cJSON_Delete(root);
    return ESP_OK;
}

static int read_post_body(httpd_req_t *req, char *buf, size_t cap)
{
    if (req->content_len <= 0)              return 0;
    if ((size_t)req->content_len >= cap) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
        return -1;
    }
    int got = httpd_req_recv(req, buf, req->content_len);
    if (got <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "recv failed");
        return -1;
    }
    buf[got] = '\0';
    return got;
}

/* ---------- static asset handlers ---------- */

static esp_err_t h_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, (const char *)index_html_start,
                           index_html_end - index_html_start);
}
static esp_err_t h_css(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/css");
    return httpd_resp_send(req, (const char *)style_css_start,
                           style_css_end - style_css_start);
}
static esp_err_t h_js(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/javascript");
    return httpd_resp_send(req, (const char *)app_js_start,
                           app_js_end - app_js_start);
}

/* ---------- /api/status ---------- */

static esp_err_t h_status(httpd_req_t *req)
{
    if (!gw_auth_check(req)) return ESP_OK;
    cJSON *r = cJSON_CreateObject();

    cJSON_AddNumberToObject(r, "uptime_s",  (double)(esp_timer_get_time() / 1000000LL));
    cJSON_AddNumberToObject(r, "free_heap", (double)esp_get_free_heap_size());
    cJSON_AddNumberToObject(r, "min_heap",  (double)esp_get_minimum_free_heap_size());
    cJSON_AddBoolToObject(  r, "eth_link",  eth_connected);
    cJSON_AddBoolToObject(  r, "eth_got_ip",eth_got_ip);
    cJSON_AddStringToObject(r, "eth_ip",    gw_config.ip_addr);
    cJSON_AddNumberToObject(r, "tcp_port",  gw_config.tcp_port);
    cJSON_AddNumberToObject(r, "udp_port",  gw_config.udp_port);
    cJSON_AddBoolToObject(  r, "udp_enabled", gw_config.udp_enabled);
    cJSON_AddNumberToObject(r, "active_clients", gw_get_active_clients());
    cJSON_AddNumberToObject(r, "requests_total", (double)gw_stats.requests_total);
    cJSON_AddNumberToObject(r, "responses_ok",   (double)gw_stats.responses_ok);

    health_snapshot_t snap;
    health_get_snapshot(&snap);
    cJSON_AddNumberToObject(r, "rtu_stack_hwm",     snap.rtu_worker_stack_hwm);
    cJSON_AddNumberToObject(r, "tcp_stack_hwm",     snap.tcp_accept_stack_hwm);
    cJSON_AddNumberToObject(r, "udp_stack_hwm",     snap.udp_server_stack_hwm);
    cJSON_AddNumberToObject(r, "console_stack_hwm", snap.console_stack_hwm);

    /* Phase B.3 — UI uses this to drive the lock-overlay. */
    cJSON_AddBoolToObject(r, "must_change_password",
                          gw_config.must_change_password);

    return send_json(req, r);
}

/* ---------- /api/config/password (Phase B.3) ---------- */

static esp_err_t h_post_password(httpd_req_t *req)
{
    if (!gw_auth_check(req)) return ESP_OK;
    /* DO NOT call reject_if_locked here — this is the unlock path. */

    char buf[160];
    int n = read_post_body(req, buf, sizeof(buf));
    if (n < 0) return ESP_OK;        /* response already sent by helper */
    if (n == 0) {                    /* Content-Length: 0 — explicit error */
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "empty body, expected {\"new_pass\":\"...\"}");
        return ESP_OK;
    }

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid JSON");
        return ESP_OK;
    }
    cJSON *np = cJSON_GetObjectItem(root, "new_pass");
    if (!cJSON_IsString(np) || np->valuestring == NULL) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing new_pass");
        return ESP_OK;
    }

    esp_err_t err = gw_config_set_password(np->valuestring);
    cJSON_Delete(root);

    if (err == ESP_ERR_INVALID_ARG) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req,
            "{\"error\":\"weak_password\","
            "\"msg\":\"\\u22658 chars, not equal to user, not in common list.\"}");
        return ESP_OK;
    }
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "config_save failed");
        return ESP_OK;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"ok\":true}");
    ESP_LOGW(TAG, "admin password updated; must_change_password cleared");
    return ESP_OK;
}

/* ---------- /api/config ---------- */

static esp_err_t h_get_config(httpd_req_t *req)
{
    if (!gw_auth_and_unlock(req)) return ESP_OK;
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject  (r, "dhcp_enabled", gw_config.dhcp_enabled);
    cJSON_AddStringToObject(r, "ip",   gw_config.ip_addr);
    cJSON_AddStringToObject(r, "mask", gw_config.ip_mask);
    cJSON_AddStringToObject(r, "gw",   gw_config.ip_gw);
    cJSON_AddNumberToObject(r, "tcp_port",  gw_config.tcp_port);
    cJSON_AddNumberToObject(r, "baud",      (double)gw_config.baud_rate);
    cJSON_AddNumberToObject(r, "parity",    gw_config.parity);
    cJSON_AddNumberToObject(r, "stop_bits", gw_config.stop_bits);
    cJSON_AddNumberToObject(r, "data_bits", gw_config.data_bits);
    cJSON_AddNumberToObject(r, "rtu_timeout_ms",  (double)gw_config.response_timeout_ms);
    cJSON_AddNumberToObject(r, "byte_timeout_ms", (double)gw_config.inter_byte_timeout_ms);
    cJSON_AddNumberToObject(r, "max_retries",     gw_config.max_retries);
    cJSON_AddNumberToObject(r, "retry_delay_ms",  (double)gw_config.retry_delay_ms);
    cJSON_AddNumberToObject(r, "frame_delay_ms",  (double)gw_config.inter_frame_delay_ms);
    cJSON_AddNumberToObject(r, "max_clients",     gw_config.max_clients);
    cJSON_AddNumberToObject(r, "queue_depth",     gw_config.queue_depth);
    cJSON_AddBoolToObject  (r, "udp_enabled",     gw_config.udp_enabled);
    cJSON_AddNumberToObject(r, "udp_port",        gw_config.udp_port);
    cJSON_AddBoolToObject  (r, "auth_enabled",    gw_config.auth_enabled);
    cJSON_AddStringToObject(r, "auth_user",       gw_config.auth_user);
    cJSON_AddNumberToObject(r, "wdt_timeout_s",   gw_config.wdt_timeout_s);
    cJSON_AddNumberToObject(r, "health_log_interval_s",
                            gw_config.health_log_interval_s);
    return send_json(req, r);
}

#define MAYBE_STR(json, key, dst) do {                                 \
    cJSON *_it = cJSON_GetObjectItem(json, key);                       \
    if (_it && cJSON_IsString(_it))                                    \
        strncpy(dst, _it->valuestring, sizeof(dst) - 1);               \
} while (0)

#define MAYBE_NUM(json, key, dst, type) do {                           \
    cJSON *_it = cJSON_GetObjectItem(json, key);                       \
    if (_it && cJSON_IsNumber(_it))                                    \
        dst = (type)_it->valuedouble;                                  \
} while (0)

#define MAYBE_BOOL(json, key, dst) do {                                \
    cJSON *_it = cJSON_GetObjectItem(json, key);                       \
    if (_it && cJSON_IsBool(_it))                                      \
        dst = cJSON_IsTrue(_it) ? 1 : 0;                               \
} while (0)

static esp_err_t h_post_config(httpd_req_t *req)
{
    if (!gw_auth_and_unlock(req)) return ESP_OK;
    char body[1024];
    int n = read_post_body(req, body, sizeof(body));
    if (n < 0) return ESP_FAIL;

    cJSON *root = cJSON_Parse(body);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid JSON");
        return ESP_FAIL;
    }

    gw_config_t old = gw_config;

    MAYBE_BOOL(root, "dhcp_enabled", gw_config.dhcp_enabled);
    MAYBE_STR (root, "ip",           gw_config.ip_addr);
    MAYBE_STR (root, "mask",         gw_config.ip_mask);
    MAYBE_STR (root, "gw",           gw_config.ip_gw);
    MAYBE_NUM (root, "tcp_port",     gw_config.tcp_port,         uint16_t);
    MAYBE_NUM (root, "baud",         gw_config.baud_rate,        uint32_t);
    MAYBE_NUM (root, "parity",       gw_config.parity,           uint8_t);
    MAYBE_NUM (root, "stop_bits",    gw_config.stop_bits,        uint8_t);
    MAYBE_NUM (root, "data_bits",    gw_config.data_bits,        uint8_t);
    MAYBE_NUM (root, "rtu_timeout_ms",  gw_config.response_timeout_ms,   uint32_t);
    MAYBE_NUM (root, "byte_timeout_ms", gw_config.inter_byte_timeout_ms, uint32_t);
    MAYBE_NUM (root, "max_retries",     gw_config.max_retries,           uint8_t);
    MAYBE_NUM (root, "retry_delay_ms",  gw_config.retry_delay_ms,        uint32_t);
    MAYBE_NUM (root, "frame_delay_ms",  gw_config.inter_frame_delay_ms,  uint32_t);
    MAYBE_NUM (root, "max_clients",     gw_config.max_clients,           uint8_t);
    MAYBE_NUM (root, "queue_depth",     gw_config.queue_depth,           uint8_t);
    MAYBE_BOOL(root, "udp_enabled",     gw_config.udp_enabled);
    MAYBE_NUM (root, "udp_port",        gw_config.udp_port,              uint16_t);
    MAYBE_BOOL(root, "auth_enabled",    gw_config.auth_enabled);
    MAYBE_STR (root, "auth_user",       gw_config.auth_user);
    /* Phase B.3 — auth_pass deliberately NOT settable here: would let an
     * authenticated client revert to a weak default and bypass
     * gw_config_is_strong_password(). Use POST /api/config/password. */
    MAYBE_NUM (root, "wdt_timeout_s",   gw_config.wdt_timeout_s,         uint16_t);
    MAYBE_NUM (root, "health_log_interval_s",
               gw_config.health_log_interval_s, uint16_t);

    cJSON_Delete(root);

    const char *err = NULL;
    if (!config_validate(&err)) {
        gw_config = old;
        cJSON *r = cJSON_CreateObject();
        cJSON_AddBoolToObject(r, "ok", false);
        cJSON_AddStringToObject(r, "error", err ? err : "invalid");
        return send_json(req, r);
    }

    if (config_save() != ESP_OK) {
        gw_config = old;
        cJSON *r = cJSON_CreateObject();
        cJSON_AddBoolToObject(r, "ok", false);
        cJSON_AddStringToObject(r, "error", "save failed");
        return send_json(req, r);
    }

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddStringToObject(r, "message",
                            "Config saved. Reboot to apply.");
    return send_json(req, r);
}

/* ---------- /api/reboot ---------- */

static void reboot_cb(void *arg) { (void)arg; esp_restart(); }

static esp_err_t h_post_reboot(httpd_req_t *req)
{
    if (!gw_auth_and_unlock(req)) return ESP_OK;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true,\"message\":\"Rebooting in 1s\"}",
                    HTTPD_RESP_USE_STRLEN);
    esp_timer_handle_t t;
    const esp_timer_create_args_t a = { .callback = reboot_cb,
                                        .name     = "reboot_tmr" };
    esp_timer_create(&a, &t);
    esp_timer_start_once(t, 1000000);
    return ESP_OK;
}

/* ---------- /api/stats ---------- */

static esp_err_t h_stats(httpd_req_t *req)
{
    if (!gw_auth_and_unlock(req)) return ESP_OK;
    cJSON *r = cJSON_CreateObject();
    cJSON_AddNumberToObject(r, "requests_total",       (double)gw_stats.requests_total);
    cJSON_AddNumberToObject(r, "responses_ok",         (double)gw_stats.responses_ok);
    cJSON_AddNumberToObject(r, "responses_timeout",    (double)gw_stats.responses_timeout);
    cJSON_AddNumberToObject(r, "responses_crc_error",  (double)gw_stats.responses_crc_error);
    cJSON_AddNumberToObject(r, "responses_exception",  (double)gw_stats.responses_exception);
    cJSON_AddNumberToObject(r, "responses_invalid",    (double)gw_stats.responses_invalid);
    cJSON_AddNumberToObject(r, "retries_total",        (double)gw_stats.retries_total);
    cJSON_AddNumberToObject(r, "client_disconnects",   (double)gw_stats.client_disconnects);
    cJSON_AddNumberToObject(r, "queue_full_count",     (double)gw_stats.queue_full_count);
    cJSON_AddNumberToObject(r, "queue_high_watermark", (double)gw_stats.queue_high_watermark);
    cJSON_AddNumberToObject(r, "udp_requests_total",   (double)gw_stats.udp_requests_total);
    cJSON_AddNumberToObject(r, "udp_responses_ok",     (double)gw_stats.udp_responses_ok);
    cJSON_AddNumberToObject(r, "udp_responses_error",  (double)gw_stats.udp_responses_error);
    cJSON_AddNumberToObject(r, "udp_parse_errors",     (double)gw_stats.udp_parse_errors);
    cJSON_AddNumberToObject(r, "udp_sendto_errors",    (double)gw_stats.udp_sendto_errors);
    return send_json(req, r);
}

static esp_err_t h_post_stats_reset(httpd_req_t *req)
{
    if (!gw_auth_and_unlock(req)) return ESP_OK;
    gw_stats_reset();
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    return send_json(req, r);
}

/* ---------- /api/diag/* ---------- */

static esp_err_t h_diag_slaves(httpd_req_t *req)
{
    if (!gw_auth_and_unlock(req)) return ESP_OK;
    cJSON *r = cJSON_CreateArray();
    for (int i = 1; i <= DIAG_MAX_SLAVES; i++) {
        const slave_stats_t *s = diag_get_slave_stats(i);
        if (!s || s->requests == 0) continue;
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "address", i);
        cJSON_AddNumberToObject(item, "requests",     (double)s->requests);
        cJSON_AddNumberToObject(item, "ok",           (double)s->responses_ok);
        cJSON_AddNumberToObject(item, "timeouts",     (double)s->timeouts);
        cJSON_AddNumberToObject(item, "crc_errors",   (double)s->crc_errors);
        cJSON_AddNumberToObject(item, "exceptions",   (double)s->exceptions);
        cJSON_AddBoolToObject  (item, "online",       diag_is_slave_online(i));
        cJSON_AddItemToArray(r, item);
    }
    return send_json(req, r);
}

static esp_err_t h_diag_errors(httpd_req_t *req)
{
    if (!gw_auth_and_unlock(req)) return ESP_OK;
    const error_log_t *log = diag_get_error_log();
    cJSON *r = cJSON_CreateArray();
    int idx;
    for (int i = 0; i < log->count; i++) {
        idx = (log->head + DIAG_ERROR_LOG_SIZE - log->count + i) %
              DIAG_ERROR_LOG_SIZE;
        const error_log_entry_t *e = &log->entries[idx];
        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "ts_ms",          (double)(e->timestamp_us / 1000));
        cJSON_AddNumberToObject(it, "slave",          e->slave_addr);
        cJSON_AddNumberToObject(it, "fc",             e->function_code);
        cJSON_AddNumberToObject(it, "type",           e->error_type);
        cJSON_AddNumberToObject(it, "exception",      e->exception_code);
        cJSON_AddNumberToObject(it, "transaction_id", e->transaction_id);
        cJSON_AddItemToArray(r, it);
    }
    return send_json(req, r);
}

/* ---------- registration ---------- */

#define URI(P, M, H) static const httpd_uri_t uri_##H = { .uri = P, .method = M, .handler = H, .user_ctx = NULL }

URI("/",                HTTP_GET, h_index);
URI("/style.css",       HTTP_GET, h_css);
URI("/app.js",          HTTP_GET, h_js);
URI("/api/status",      HTTP_GET, h_status);
URI("/api/config",          HTTP_GET, h_get_config);
URI("/api/config",          HTTP_POST, h_post_config);
URI("/api/config/password", HTTP_POST, h_post_password);
URI("/api/reboot",          HTTP_POST, h_post_reboot);
URI("/api/stats",       HTTP_GET, h_stats);
URI("/api/stats/reset", HTTP_POST, h_post_stats_reset);
URI("/api/diag/slaves", HTTP_GET, h_diag_slaves);
URI("/api/diag/errors", HTTP_GET, h_diag_errors);
URI("/api/ota",         HTTP_POST, handler_post_ota);
URI("/api/ota/status",  HTTP_GET,  handler_get_ota_status);

/* ---------- HTTP -> HTTPS redirect (port 80) ---------- */

static esp_err_t h_redirect(httpd_req_t *req)
{
    char host[64] = "";
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) {
        snprintf(host, sizeof(host), "%s", "modbus-gw.local");
    }
    /* Strip any :port suffix from Host so we don't redirect to :80. */
    char *colon = strchr(host, ':');
    if (colon) *colon = '\0';

    char loc[160];
    snprintf(loc, sizeof(loc), "https://%s%s", host, req->uri);
    httpd_resp_set_status(req, "301 Moved Permanently");
    httpd_resp_set_hdr(req, "Location", loc);
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static const httpd_uri_t uri_redirect = {
    .uri      = "/*",
    .method   = HTTP_GET,
    .handler  = h_redirect,
    .user_ctx = NULL,
};

static httpd_handle_t start_redirect_server(void)
{
    httpd_config_t cfg     = HTTPD_DEFAULT_CONFIG();
    cfg.server_port        = 80;
    cfg.ctrl_port          = 32767;             /* avoid clash with TLS one */
    cfg.max_uri_handlers   = 1;
    cfg.uri_match_fn       = httpd_uri_match_wildcard;
    cfg.stack_size         = 4096;

    httpd_handle_t s = NULL;
    if (httpd_start(&s, &cfg) != ESP_OK) {
        ESP_LOGW(TAG, "redirect server failed to start");
        return NULL;
    }
    httpd_register_uri_handler(s, &uri_redirect);
    ESP_LOGI(TAG, "HTTP redirect server up on :80 -> :443");
    return s;
}

/* ---------- HTTPS main server (port 443) ---------- */

static httpd_handle_t s_redirect_server = NULL;

httpd_handle_t start_webserver(void)
{
    httpd_ssl_config_t cfg  = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.servercert          = srv_crt_start;
    cfg.servercert_len      = srv_crt_end - srv_crt_start;
    cfg.prvtkey_pem         = srv_key_start;
    cfg.prvtkey_len         = srv_key_end - srv_key_start;
    cfg.port_secure         = 443;
    cfg.transport_mode      = HTTPD_SSL_TRANSPORT_SECURE;

    /* 14 handlers today; Phase B.4-B.6 will add allowlist / rate-limit /
     * CSRF endpoints. Keep headroom so httpd_register_uri_handler() never
     * silently fails with ESP_ERR_HTTPD_HANDLERS_FULL. */
    cfg.httpd.max_uri_handlers = 24;
    cfg.httpd.stack_size       = 10240;
    cfg.httpd.recv_wait_timeout = 30;
    cfg.httpd.send_wait_timeout = 30;
    cfg.httpd.max_open_sockets  = 4;

    httpd_handle_t s = NULL;
    if (httpd_ssl_start(&s, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "httpd_ssl_start failed");
        return NULL;
    }

    httpd_register_uri_handler(s, &uri_h_index);
    httpd_register_uri_handler(s, &uri_h_css);
    httpd_register_uri_handler(s, &uri_h_js);
    httpd_register_uri_handler(s, &uri_h_status);
    httpd_register_uri_handler(s, &uri_h_get_config);
    httpd_register_uri_handler(s, &uri_h_post_config);
    httpd_register_uri_handler(s, &uri_h_post_password);
    httpd_register_uri_handler(s, &uri_h_post_reboot);
    httpd_register_uri_handler(s, &uri_h_stats);
    httpd_register_uri_handler(s, &uri_h_post_stats_reset);
    httpd_register_uri_handler(s, &uri_h_diag_slaves);
    httpd_register_uri_handler(s, &uri_h_diag_errors);
    httpd_register_uri_handler(s, &uri_handler_post_ota);
    httpd_register_uri_handler(s, &uri_handler_get_ota_status);

    ESP_LOGI(TAG, "HTTPS server up on :443");

    s_redirect_server = start_redirect_server();
    return s;
}

void stop_webserver(httpd_handle_t s)
{
    if (s) httpd_ssl_stop(s);
    if (s_redirect_server) {
        httpd_stop(s_redirect_server);
        s_redirect_server = NULL;
    }
}
