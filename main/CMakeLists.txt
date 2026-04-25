idf_component_register(
    SRCS         "main.c"
    INCLUDE_DIRS "."
    REQUIRES     freertos
                 nvs_flash
                 esp_event
                 esp_netif
                 esp_system
                 esp_task_wdt
                 log
                 net_eth
                 rs485
                 gw_config
                 gw_diag
                 gw_health
                 gw_ota
                 gw_web
                 modbus_gateway_core
)
