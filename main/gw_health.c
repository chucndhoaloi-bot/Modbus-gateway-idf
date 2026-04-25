#include "gw_health.h"
#include "gw_config.h"
#include "gateway.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "HEALTH";

extern TaskHandle_t rtu_worker_handle;
extern TaskHandle_t tcp_accept_handle;
extern TaskHandle_t udp_server_handle;
extern TaskHandle_t console_handle;

void health_get_snapshot(health_snapshot_t *snap)
{
    snap->free_heap = esp_get_free_heap_size();
    snap->min_heap  = esp_get_minimum_free_heap_size();
    snap->uptime_s  = (uint32_t)(esp_timer_get_time() / 1000000LL);
    snap->rtu_worker_stack_hwm = rtu_worker_handle ?
        uxTaskGetStackHighWaterMark(rtu_worker_handle) : 0;
    snap->tcp_accept_stack_hwm = tcp_accept_handle ?
        uxTaskGetStackHighWaterMark(tcp_accept_handle) : 0;
    snap->udp_server_stack_hwm = udp_server_handle ?
        uxTaskGetStackHighWaterMark(udp_server_handle) : 0;
    snap->console_stack_hwm    = console_handle ?
        uxTaskGetStackHighWaterMark(console_handle) : 0;
}

void health_monitor_task(void *param)
{
    (void)param;
    esp_task_wdt_add(NULL);

    uint32_t prev_min_heap   = 0;
    uint32_t leak_baseline   = 0;
    int64_t  leak_baseline_us = 0;

    ESP_LOGI(TAG, "health monitor started, interval=%us",
             gw_config.health_log_interval_s);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(gw_config.health_log_interval_s * 1000));
        esp_task_wdt_reset();

        health_snapshot_t s;
        health_get_snapshot(&s);

        ESP_LOGI(TAG, "uptime=%lus heap=%lu min=%lu",
                 (unsigned long)s.uptime_s,
                 (unsigned long)s.free_heap,
                 (unsigned long)s.min_heap);
        ESP_LOGI(TAG, "stack hwm: rtu=%u tcp=%u udp=%u console=%u",
                 s.rtu_worker_stack_hwm, s.tcp_accept_stack_hwm,
                 s.udp_server_stack_hwm, s.console_stack_hwm);

        if (s.free_heap < 30000) ESP_LOGW(TAG, "low heap: %lu",
                                          (unsigned long)s.free_heap);
        if (s.rtu_worker_stack_hwm > 0 && s.rtu_worker_stack_hwm < 256)
            ESP_LOGW(TAG, "rtu_worker stack low (%u)", s.rtu_worker_stack_hwm);

        int64_t now = esp_timer_get_time();
        if (leak_baseline_us == 0) {
            leak_baseline    = s.min_heap;
            leak_baseline_us = now;
        } else if (now - leak_baseline_us >= 3600000000LL) {
            if (leak_baseline > s.min_heap &&
                (leak_baseline - s.min_heap) > 1024) {
                ESP_LOGW(TAG, "possible leak: min_heap dropped %lu in 1h",
                         (unsigned long)(leak_baseline - s.min_heap));
            }
            leak_baseline    = s.min_heap;
            leak_baseline_us = now;
        }
        if (prev_min_heap > 0 && s.min_heap < prev_min_heap &&
            (prev_min_heap - s.min_heap) > 512) {
            ESP_LOGW(TAG, "min_heap dropped %lu",
                     (unsigned long)(prev_min_heap - s.min_heap));
        }
        prev_min_heap = s.min_heap;
    }
}
