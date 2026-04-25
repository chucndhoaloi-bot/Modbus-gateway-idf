#ifndef GW_OTA_H
#define GW_OTA_H

#include "esp_http_server.h"

typedef enum {
    OTA_IDLE = 0,
    OTA_IN_PROGRESS,
    OTA_SUCCESS,
    OTA_FAILED
} ota_state_t;

typedef struct {
    ota_state_t state;
    size_t      total_size;
    size_t      received;
    uint8_t     progress_pct;
    char        error_msg[64];
} ota_status_t;

extern ota_status_t ota_status;

esp_err_t handler_post_ota(httpd_req_t *req);
esp_err_t handler_get_ota_status(httpd_req_t *req);

void ota_check_rollback(void);

#endif /* GW_OTA_H */
