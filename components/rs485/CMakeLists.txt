idf_component_register(
    SRCS         "rs485.c"
    INCLUDE_DIRS "."
    REQUIRES     driver log
    PRIV_REQUIRES gw_config
)
