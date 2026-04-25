idf_component_register(
    SRCS "main.c"
         "ethernet_init.c"
         "uart_rs485.c"
         "modbus_rtu.c"
         "modbus_tcp.c"
         "gateway.c"
         "gw_config.c"
         "gw_diag.c"
         "udp_server.c"
         "web_server.c"
         "gw_ota.c"
         "gw_auth.c"
         "gw_health.c"
         "gw_util.c"
    INCLUDE_DIRS "."
    EMBED_FILES  "web/index.html"
                 "web/style.css"
                 "web/app.js"
    REQUIRES     driver
                 nvs_flash
                 esp_eth
                 esp_netif
                 esp_event
                 esp_wifi
                 esp_http_server
                 app_update
                 esp_https_ota
                 mbedtls
                 json
                 lwip
                 esp_timer
                 esp_system
                 freertos
)
