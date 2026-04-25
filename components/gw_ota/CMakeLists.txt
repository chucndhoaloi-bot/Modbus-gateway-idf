idf_component_register(
    SRCS         "gw_ota.c"
    INCLUDE_DIRS "."
    REQUIRES     esp_http_server app_update log
    PRIV_REQUIRES gw_auth gw_config json esp_timer esp_system
)
