idf_component_register(
    SRCS         "net_eth.c"
    INCLUDE_DIRS "."
    REQUIRES     esp_eth esp_netif esp_event log
    PRIV_REQUIRES gw_config driver
)
