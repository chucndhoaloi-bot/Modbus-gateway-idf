#include "gw_util.h"
#include "gateway.h"

#include "esp_log.h"
#include <stdio.h>

void gw_util_log_hex(const char *tag, const char *prefix,
                     const uint8_t *data, size_t len)
{
    if (len == 0) {
        ESP_LOGI(tag, "%s (0 bytes)", prefix);
        return;
    }
    char hex[3 * 64 + 1];
    size_t shown = (len > 64) ? 64 : len;
    for (size_t i = 0; i < shown; i++) {
        sprintf(&hex[i * 3], "%02X ", data[i]);
    }
    if (len > 64) {
        ESP_LOGI(tag, "%s (%d bytes, first 64): %s...",
                 prefix, (int)len, hex);
    } else {
        ESP_LOGI(tag, "%s (%d bytes): %s", prefix, (int)len, hex);
    }
}

const char *gw_result_to_str(int r) { return gw_result_str((gw_result_t)r); }

const char *gw_error_type_to_str(int t)
{
    switch (t) {
    case 0: return "NONE";
    case 1: return "TIMEOUT";
    case 2: return "CRC_ERROR";
    case 3: return "EXCEPTION";
    case 4: return "INVALID_FRAME";
    case 5: return "ADDRESS_MISMATCH";
    default: return "UNKNOWN";
    }
}
