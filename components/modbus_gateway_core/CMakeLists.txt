idf_component_register(
    SRCS         "gateway.c"
                 "udp_server.c"
    INCLUDE_DIRS "."
    REQUIRES     freertos lwip modbus_proto log esp_timer
    PRIV_REQUIRES rs485 gw_config esp_system
)
