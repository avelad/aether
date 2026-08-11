#include "svc_net.h"

#include <stdio.h>

#include <string.h>

#include "board.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"

#include "os_setup.h"
#include "esp_sntp.h"
#include "os_time.h"
#include <time.h>

/* LilyGO T-Display-P4 IP101 RMII pins (driver `t_display_p4::gpio::ip101`).
 * The IP101 supplies the 50 MHz clock; the P4 takes it as EXT_IN on GPIO50.
 * PHY reset is on the XL9535 expander, pulsed via board_eth_reset(). */
#define ETH_MDC      31
#define ETH_MDIO     52
#define ETH_REF_CLK  50
#define ETH_TX_EN    49
#define ETH_TXD0     34
#define ETH_TXD1     35
#define ETH_CRS_DV   28
#define ETH_RXD0     29
#define ETH_RXD1     30

static const char *TAG = "svc_net";

static bool          s_available;
static bool          s_sntp_started;

static void sntp_synced_cb(struct timeval *tv)
{
    os_time_set_utc(tv ? (int64_t)tv->tv_sec : (int64_t)time(NULL));
}
static net_status_t  s_status;
static esp_netif_t  *s_netif;

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id;
    ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
    esp_ip4addr_ntoa(&ev->ip_info.ip, s_status.ip, sizeof(s_status.ip));
    esp_ip4addr_ntoa(&ev->ip_info.gw, s_status.gw, sizeof(s_status.gw));
    esp_ip4addr_ntoa(&ev->ip_info.netmask, s_status.netmask, sizeof(s_status.netmask));
    s_status.connected = true;
    s_status.backend   = NET_BACKEND_ETH;
    ESP_LOGI(TAG, "ethernet up: %s", s_status.ip);

    if (!s_sntp_started) {
        /* Persist every SNTP result to the RTC, so the next boot needs no
         * time source at all — not the network, not the GNSS. */
        esp_sntp_set_time_sync_notification_cb(sntp_synced_cb);
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_init();
        s_sntp_started = true;
    }
}

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)data;
    if (id == ETHERNET_EVENT_DISCONNECTED) {
        s_status.connected = false;
        s_status.backend   = NET_BACKEND_NONE;
        s_status.ip[0] = '\0';
    }
}

bool svc_net_start(void)
{
    if (!board_eth_reset()) return false;  /* base board only */

    esp_err_t e = esp_netif_init();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    s_netif = esp_netif_new(&netif_cfg);
    if (s_netif == NULL) return false;

    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_esp32_emac_config_t emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_cfg.smi_gpio.mdc_num = ETH_MDC;
    emac_cfg.smi_gpio.mdio_num = ETH_MDIO;
    emac_cfg.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    emac_cfg.clock_config.rmii.clock_gpio = ETH_REF_CLK;
    emac_cfg.emac_dataif_gpio.rmii.tx_en_num = ETH_TX_EN;
    emac_cfg.emac_dataif_gpio.rmii.txd0_num = ETH_TXD0;
    emac_cfg.emac_dataif_gpio.rmii.txd1_num = ETH_TXD1;
    emac_cfg.emac_dataif_gpio.rmii.crs_dv_num = ETH_CRS_DV;
    emac_cfg.emac_dataif_gpio.rmii.rxd0_num = ETH_RXD0;
    emac_cfg.emac_dataif_gpio.rmii.rxd1_num = ETH_RXD1;
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_config);

    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = ESP_ETH_PHY_ADDR_AUTO;
    phy_config.reset_gpio_num = -1;  /* reset is done via board_eth_reset() */
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_config);
    if (mac == NULL || phy == NULL) return false;

    esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
    esp_eth_handle_t eth = NULL;
    if (esp_eth_driver_install(&eth_config, &eth) != ESP_OK) {
        ESP_LOGW(TAG, "no Ethernet PHY");
        return false;
    }
    if (esp_netif_attach(s_netif, esp_eth_new_netif_glue(eth)) != ESP_OK) return false;

    /* The name the user gave this device at first boot is the name it should
     * answer to on the network -- that was the stated reason for asking, and
     * until now it was collected and never used. DHCP and mDNS both pick it up.
     * Sanitised because a hostname is not free-form text. */
    char host[32];
    const char *want = os_setup_device_name();
    size_t n = 0;
    for (const char *p = want; *p && n + 1 < sizeof(host); p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok && c == ' ') c = '-', ok = true;
        if (ok) host[n++] = c;
    }
    host[n] = '\0';
    if (n > 0) esp_netif_set_hostname(s_netif, host);

    esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_got_ip, NULL);

    if (esp_eth_start(eth) != ESP_OK) return false;

    s_available = true;
    ESP_LOGI(TAG, "Ethernet started");
    return true;
}

bool svc_net_available(void) { return s_available; }

void svc_net_get(net_status_t *out)
{
    if (out != NULL) *out = s_status;

    /* Wired wins. Only if there is no cable does the radio's address show. */
    if (!out->connected) svc_net_wifi_status(out);
}

