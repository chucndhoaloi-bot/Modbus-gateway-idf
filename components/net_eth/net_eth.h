#ifndef ETHERNET_INIT_H
#define ETHERNET_INIT_H

#include "esp_err.h"
#include <stdbool.h>

/** true while Ethernet PHY link is up. */
extern bool eth_connected;

/** true once we have an IPv4 address (DHCP success or static IP applied). */
extern bool eth_got_ip;

/**
 * Bring the WT32-ETH01 Ethernet stack up. Reads gw_config (DHCP / static IP).
 * Must be called AFTER esp_netif_init() and esp_event_loop_create_default().
 */
esp_err_t init_ethernet(void);

#endif /* ETHERNET_INIT_H */
