/* Ethernet bring-up for WT32-ETH01 (LAN8720 PHY, RMII external 50 MHz clock).
 * Phase 0.1 base + Phase 0.7 static-IP support + Phase 1.1 link-state vars.
 */
#include "ethernet_init.h"
#include "gw_config.h"

#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_mac.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ETH";

bool eth_connected = false;
bool eth_got_ip    = false;

static esp_netif_t *s_eth_netif = NULL;

static void eth_event_handler(void *arg, esp_event_base_t event_base,
                              int32_t event_id, void *event_data)
{
    (void)arg; (void)event_base; (void)event_data;
    switch (event_id) {
    case ETHERNET_EVENT_START:
        ESP_LOGI(TAG, "Ethernet started");
        break;
    case ETHERNET_EVENT_STOP:
        ESP_LOGI(TAG, "Ethernet stopped");
        eth_connected = false;
        eth_got_ip    = false;
        break;
    case ETHERNET_EVENT_CONNECTED:
        ESP_LOGI(TAG, "Ethernet link UP");
        eth_connected = true;
        break;
    case ETHERNET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "Ethernet link DOWN");
        eth_connected = false;
        eth_got_ip    = false;
        break;
    default:
        break;
    }
}

static void ip_event_handler(void *arg, esp_event_base_t event_base,
                             int32_t event_id, void *event_data)
{
    (void)arg; (void)event_base;
    if (event_id == IP_EVENT_ETH_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Got IP : " IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "Mask   : " IPSTR, IP2STR(&event->ip_info.netmask));
        ESP_LOGI(TAG, "Gateway: " IPSTR, IP2STR(&event->ip_info.gw));
        eth_got_ip = true;
    }
}

esp_err_t init_ethernet(void)
{
    /* Default ETH netif config. */
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    s_eth_netif = esp_netif_new(&netif_cfg);
    if (s_eth_netif == NULL) {
        ESP_LOGE(TAG, "esp_netif_new failed");
        return ESP_FAIL;
    }

    /* MAC config — WT32-ETH01 uses MDC=23, MDIO=18 and external 50 MHz clock on GPIO0. */
    eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
    eth_esp32_emac_config_t emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_cfg.smi_mdc_gpio_num  = 23;
    emac_cfg.smi_mdio_gpio_num = 18;
    emac_cfg.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    emac_cfg.clock_config.rmii.clock_gpio = EMAC_CLK_IN_GPIO; /* GPIO0 */
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_cfg);

    /* PHY config: LAN8720 at address 1, no reset GPIO available on WT32-ETH01. */
    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.phy_addr      = 1;
    phy_cfg.reset_gpio_num = -1;
    esp_eth_phy_t *phy = esp_eth_phy_new_lan87xx(&phy_cfg);

    esp_eth_config_t eth_cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_eth_handle_t eth_handle = NULL;
    ESP_ERROR_CHECK(esp_eth_driver_install(&eth_cfg, &eth_handle));

    esp_eth_netif_glue_handle_t glue = esp_eth_new_netif_glue(eth_handle);
    ESP_ERROR_CHECK(esp_netif_attach(s_eth_netif, glue));

    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID,
                                               &eth_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP,
                                               &ip_event_handler, NULL));

    ESP_ERROR_CHECK(esp_eth_start(eth_handle));

    /* Static IP path (DHCP off). */
    if (!gw_config.dhcp_enabled) {
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_netif_dhcpc_stop(s_eth_netif);

        esp_netif_ip_info_t ip_info = {0};
        ip_info.ip.addr      = esp_ip4addr_aton(gw_config.ip_addr);
        ip_info.netmask.addr = esp_ip4addr_aton(gw_config.ip_mask);
        ip_info.gw.addr      = esp_ip4addr_aton(gw_config.ip_gw);
        ESP_ERROR_CHECK(esp_netif_set_ip_info(s_eth_netif, &ip_info));
        ESP_LOGI(TAG, "Static IP set: %s / %s / gw %s",
                 gw_config.ip_addr, gw_config.ip_mask, gw_config.ip_gw);
        eth_got_ip = true;
    }

    ESP_LOGI(TAG, "Ethernet init complete");
    return ESP_OK;
}
