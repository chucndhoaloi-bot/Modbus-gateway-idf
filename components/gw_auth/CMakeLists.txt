idf_component_register(
    SRCS         "gw_auth.c"
    INCLUDE_DIRS "."
    REQUIRES     esp_http_server log
    PRIV_REQUIRES gw_config mbedtls
)
