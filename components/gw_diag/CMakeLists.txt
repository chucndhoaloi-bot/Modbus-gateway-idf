idf_component_register(
    SRCS         "gw_diag.c"
    INCLUDE_DIRS "."
    REQUIRES     modbus_proto log esp_timer modbus_gateway_core
    PRIV_REQUIRES rs485 gw_config gw_util freertos
)
