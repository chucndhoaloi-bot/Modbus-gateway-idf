idf_component_register(
    SRCS         "modbus_rtu.c"
                 "modbus_tcp.c"
    INCLUDE_DIRS "."
    REQUIRES     driver lwip log esp_timer
    PRIV_REQUIRES rs485 gw_config
)
