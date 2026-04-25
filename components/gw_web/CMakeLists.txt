idf_component_register(
    SRCS            "gw_web.c"
    INCLUDE_DIRS    "."
    EMBED_FILES     "web/index.html"
                    "web/style.css"
                    "web/app.js"
    EMBED_TXTFILES  "certs/server.crt"
                    "certs/server.key"
    REQUIRES        esp_http_server esp_https_server log
    PRIV_REQUIRES   gw_auth gw_config gw_diag gw_health gw_ota
                    modbus_gateway_core net_eth json esp_timer esp_system
)
