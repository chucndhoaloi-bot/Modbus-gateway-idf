idf_component_register(
    SRCS         "gw_util.c"
    INCLUDE_DIRS "."
    REQUIRES     log
    PRIV_REQUIRES modbus_gateway_core
)
