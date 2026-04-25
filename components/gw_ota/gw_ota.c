#include "gw_ota.h"
#include "gw_auth.h"
#include "gw_config.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "cJSON.h"

#include <string.h>
#include <stdbool.h>

static const char *TAG = "OTA";

ota_status_t ota_status = {
    .state = OTA_IDLE,
    .total_size = 0,
    .received = 0,
    .progress_pct = 0,
    .error_msg = ""
};

static void ota_reboot_cb(void *arg)
{
    (void)arg;
    ESP_LOGW(TAG, "Reboot after OTA");
    esp_restart();
}

static void schedule_reboot(uint64_t after_us)
{
    esp_timer_handle_t t;
    const esp_timer_create_args_t a = {
        .callback = ota_reboot_cb,
        .name = "ota_reboot",
    };
    esp_timer_create(&a, &t);
    esp_timer_start_once(t, after_us);
}

/* Phase B.3 — mirrors gw_auth_and_unlock() in gw_web.c.
 * Combined HTTP Basic Auth + must_change_password lock check.
 * Returns true iff caller may proceed. Otherwise the response was
 * already emitted (401 from auth, or 423 Locked here). */
static bool ota_auth_and_unlock(httpd_req_t *req)
{
    if (!gw_auth_check(req)) return false;
    if (gw_config.must_change_password) {
        httpd_resp_set_status(req, "423 Locked");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req,
            "{\"error\":\"must_change_password\","
            "\"msg\":\"Set a new admin password before using OTA.\"}");
        return false;
    }
    return true;
}

esp_err_t handler_post_ota(httpd_req_t *req)
{
    if (!ota_auth_and_unlock(req)) return ESP_OK;

    if (ota_status.state == OTA_IN_PROGRESS) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "OTA in progress");
        return ESP_FAIL;
    }
    ota_status.state        = OTA_IN_PROGRESS;
    ota_status.total_size   = req->content_len;
    ota_status.received     = 0;
    ota_status.progress_pct = 0;
    ota_status.error_msg[0] = '\0';

    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        ota_status.state = OTA_FAILED;
        strncpy(ota_status.error_msg, "no OTA partition",
                sizeof(ota_status.error_msg));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "no OTA partition");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Target: %s @ 0x%lx (%lu B)", part->label,
             (unsigned long)part->address, (unsigned long)part->size);

    esp_ota_handle_t h;
    esp_err_t err = esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h);
    if (err != ESP_OK) {
        ota_status.state = OTA_FAILED;
        snprintf(ota_status.error_msg, sizeof(ota_status.error_msg),
                 "ota_begin: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            ota_status.error_msg);
        return ESP_FAIL;
    }

    char buf[1024];
    int remaining = req->content_len;
    bool ok = true;
    uint8_t last_logged = 0;

    while (remaining > 0) {
        int chunk = remaining > (int)sizeof(buf) ? (int)sizeof(buf) : remaining;
        int n = httpd_req_recv(req, buf, chunk);
        if (n <= 0) {
            if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
            ok = false;
            strncpy(ota_status.error_msg, "recv failed",
                    sizeof(ota_status.error_msg));
            break;
        }
        if (esp_ota_write(h, buf, n) != ESP_OK) {
            ok = false;
            strncpy(ota_status.error_msg, "ota_write failed",
                    sizeof(ota_status.error_msg));
            break;
        }
        remaining -= n;
        ota_status.received += n;
        if (ota_status.total_size) {
            ota_status.progress_pct =
                (uint8_t)((ota_status.received * 100) / ota_status.total_size);
        }
        esp_task_wdt_reset();
        if (ota_status.progress_pct >= last_logged + 10) {
            ESP_LOGI(TAG, "OTA %u%% (%d / %d)",
                     ota_status.progress_pct,
                     (int)ota_status.received, (int)ota_status.total_size);
            last_logged = ota_status.progress_pct;
        }
    }
    if (!ok) {
        esp_ota_abort(h);
        ota_status.state = OTA_FAILED;
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            ota_status.error_msg);
        return ESP_FAIL;
    }
    err = esp_ota_end(h);
    if (err != ESP_OK) {
        ota_status.state = OTA_FAILED;
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            /* Phase B.2: signed-image scheme is enabled and the uploaded
             * binary failed signature/hash verification. */
            snprintf(ota_status.error_msg, sizeof(ota_status.error_msg),
                     "image signature invalid (rebuild with correct key)");
        } else {
            snprintf(ota_status.error_msg, sizeof(ota_status.error_msg),
                     "ota_end: %s", esp_err_to_name(err));
        }
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            ota_status.error_msg);
        return ESP_FAIL;
    }
    err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        ota_status.state = OTA_FAILED;
        snprintf(ota_status.error_msg, sizeof(ota_status.error_msg),
                 "set_boot: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            ota_status.error_msg);
        return ESP_FAIL;
    }
    ota_status.state = OTA_SUCCESS;
    ota_status.progress_pct = 100;
    ESP_LOGI(TAG, "OTA OK: %d B written", (int)ota_status.received);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddStringToObject(r, "message", "OTA OK, rebooting in 2 s");
    cJSON_AddNumberToObject(r, "size", (double)ota_status.received);
    char *json = cJSON_PrintUnformatted(r);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, strlen(json));
    free(json);
    cJSON_Delete(r);

    schedule_reboot(2000000ULL);
    return ESP_OK;
}

esp_err_t handler_get_ota_status(httpd_req_t *req)
{
    if (!ota_auth_and_unlock(req)) return ESP_OK;
    cJSON *r = cJSON_CreateObject();
    const char *st = "unknown";
    switch (ota_status.state) {
    case OTA_IDLE:        st = "idle"; break;
    case OTA_IN_PROGRESS: st = "in_progress"; break;
    case OTA_SUCCESS:     st = "success"; break;
    case OTA_FAILED:      st = "failed"; break;
    }
    cJSON_AddStringToObject(r, "state", st);
    cJSON_AddNumberToObject(r, "total_size",   (double)ota_status.total_size);
    cJSON_AddNumberToObject(r, "received",     (double)ota_status.received);
    cJSON_AddNumberToObject(r, "progress_pct", ota_status.progress_pct);
    if (ota_status.error_msg[0])
        cJSON_AddStringToObject(r, "error", ota_status.error_msg);
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running) cJSON_AddStringToObject(r, "running_partition", running->label);

    char *json = cJSON_PrintUnformatted(r);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, strlen(json));
    free(json);
    cJSON_Delete(r);
    return ESP_OK;
}

void ota_check_rollback(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) return;
    ESP_LOGI(TAG, "Running from %s @ 0x%lx",
             running->label, (unsigned long)running->address);

    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(running, &st) == ESP_OK &&
        st == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "Pending-verify image: marking valid");
        esp_ota_mark_app_valid_cancel_rollback();
    }
}
