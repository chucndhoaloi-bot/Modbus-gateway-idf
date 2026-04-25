idf_component_register(
    SRCS         "gw_health.c"
    INCLUDE_DIRS "."
    REQUIRES     freertos esp_timer log
    PRIV_REQUIRES gw_config esp_system modbus_gateway_core esp_task_wdt
)
