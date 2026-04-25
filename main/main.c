/* main.c — Phase 1.1 final entry point.
 * Brings up NVS → config → OTA rollback check → WDT → netif/event loop →
 * Ethernet → UART/RS485 → diagnostics → RTU queue/worker → TCP accept →
 * UDP server (if enabled) → HTTP server → health monitor → console.
 */
#include "ethernet_init.h"
#include "uart_rs485.h"
#include "gateway.h"
#include "gw_config.h"
#include "gw_diag.h"
#include "gw_ota.h"
#include "gw_health.h"
#include "web_server.h"
#include "udp_server.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "MAIN";

/* Task handles consumed by health monitor / shutdown logic. */
TaskHandle_t rtu_worker_handle = NULL;
TaskHandle_t tcp_accept_handle = NULL;
TaskHandle_t udp_server_handle = NULL;
TaskHandle_t console_handle    = NULL;

static httpd_handle_t web_server_handle = NULL;

void app_main(void)
{
    /* ── NVS ── */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS reset & re-init");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    /* ── Config ── */
    config_load();
    config_print();

    /* ── OTA rollback check (Phase 1.1) ── */
    ota_check_rollback();

    /* ── Watchdog (Phase 1.1) ── */
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms     = (uint32_t)gw_config.wdt_timeout_s * 1000U,
        .idle_core_mask = 0,
        .trigger_panic  = true,
    };
    esp_task_wdt_reconfigure(&wdt_cfg);
    ESP_LOGI(TAG, "WDT configured: %us", gw_config.wdt_timeout_s);

    /* ── Network stack ── */
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* ── Ethernet + UART ── */
    init_ethernet();
    init_uart_rs485();

    /* ── Diagnostics ── */
    diag_init();

    /* ── Lifecycle ── */
    gw_lifecycle.shutdown_sem = xSemaphoreCreateBinary();

    /* ── Wait for IP (best effort, ≤10 s) ── */
    ESP_LOGI(TAG, "Waiting for IP ...");
    for (int i = 0; i < 100 && !eth_got_ip; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, eth_got_ip ? "IP acquired" : "No IP — continuing");

    /* ── RTU queue + worker ── */
    rtu_queue = xQueueCreate(gw_config.queue_depth,
                             sizeof(gw_queued_request_t *));
    xTaskCreatePinnedToCore(rtu_worker_task, "rtu_wkr", 8192, NULL, 5,
                            &rtu_worker_handle, tskNO_AFFINITY);

    /* ── TCP accept ── */
    xTaskCreatePinnedToCore(tcp_accept_task, "tcp_acc", 4096, NULL, 4,
                            &tcp_accept_handle, tskNO_AFFINITY);

    /* ── UDP (if enabled) ── */
    if (gw_config.udp_enabled) {
        xTaskCreatePinnedToCore(udp_server_task, "udp_svr", 4096, NULL, 4,
                                &udp_server_handle, tskNO_AFFINITY);
    }

    /* ── HTTP / web UI ── */
    web_server_handle = start_webserver();

    /* ── Health monitor ── */
    xTaskCreatePinnedToCore(health_monitor_task, "health", 4096, NULL, 2,
                            NULL, tskNO_AFFINITY);

    /* ── Serial console ── */
    xTaskCreatePinnedToCore(config_console_task, "console", 4096, NULL, 2,
                            &console_handle, tskNO_AFFINITY);

    ESP_LOGI(TAG, "=== Modbus Gateway fully started ===");
}
