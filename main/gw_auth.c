#include "gw_auth.h"
#include "gw_config.h"

#include "esp_log.h"
#include "mbedtls/base64.h"

#include <string.h>

static const char *TAG = "AUTH";

static void send_401(httpd_req_t *req)
{
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate",
                       "Basic realm=\"Modbus Gateway\"");
    httpd_resp_send(req, "Unauthorized", HTTPD_RESP_USE_STRLEN);
}

bool gw_auth_check(httpd_req_t *req)
{
    if (!gw_config.auth_enabled) return true;

    size_t hlen = httpd_req_get_hdr_value_len(req, "Authorization");
    if (hlen == 0) { send_401(req); return false; }

    char header[256];
    if (hlen >= sizeof(header)) { send_401(req); return false; }
    if (httpd_req_get_hdr_value_str(req, "Authorization",
                                    header, sizeof(header)) != ESP_OK) {
        send_401(req); return false;
    }
    if (strncmp(header, "Basic ", 6) != 0) { send_401(req); return false; }

    unsigned char dec[128]; size_t dlen = 0;
    if (mbedtls_base64_decode(dec, sizeof(dec) - 1, &dlen,
                              (const unsigned char *)(header + 6),
                              strlen(header + 6)) != 0) {
        send_401(req); return false;
    }
    dec[dlen] = '\0';

    char *colon = strchr((char *)dec, ':');
    if (!colon) { send_401(req); return false; }
    *colon = '\0';
    const char *user = (const char *)dec;
    const char *pass = colon + 1;

    if (strcmp(user, gw_config.auth_user) == 0 &&
        strcmp(pass, gw_config.auth_pass) == 0) {
        return true;
    }
    ESP_LOGW(TAG, "auth fail user=%s", user);
    send_401(req);
    return false;
}
