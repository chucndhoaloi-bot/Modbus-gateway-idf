idf_component_register(
    SRCS         "gw_config.c"
    INCLUDE_DIRS "."
    REQUIRES     nvs_flash log
    PRIV_REQUIRES driver gw_util
)
