#include "svc_net.h"

#include <stdio.h>

#include <string.h>

#include "board.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "os_setup.h"
#include "os_svc.h"
#include "esp_sntp.h"
#include "os_time.h"
#include <time.h>

/* LilyGO T-Display-P4 IP101 RMII pins (driver `t_display_p4::gpio::ip101`).
 * The IP101 supplies the 50 MHz clock; the P4 takes it as EXT_IN on GPIO50.
 * PHY reset is on the XL9535 expander, pulsed via board_eth_reset(). */
#define ETH_MDC     31
#define ETH_MDIO    52
#define ETH_REF_CLK 50
#define ETH_TX_EN   49
#define ETH_TXD0    34
#define ETH_TXD1    35
#define ETH_CRS_DV  28
#define ETH_RXD0    29
#define ETH_RXD1    30

static const char *TAG = "svc_net";

static bool s_available;
static bool s_sntp_started;
/* Kept beyond svc_net_start(). Everything the Ethernet
 * screen shows -- the negotiated speed, the duplex mode, and the toggle that
 * stops the driver -- goes through this handle. */
static esp_eth_handle_t s_eth;
static volatile bool s_eth_running;   /* written by eth_worker() */
/* What eth_uninstall() has to give back, in the order it gives it back. */
static esp_eth_mac_t *s_mac;
static esp_eth_phy_t *s_phy;
static esp_eth_netif_glue_handle_t s_glue;
/* Held while the driver is being installed, started or torn down, and by
 * anyone touching it through s_eth -- see eth_worker(). */
static SemaphoreHandle_t s_eth_mx;
static volatile bool s_eth_worker_up, s_eth_kick;
static portMUX_TYPE s_eth_spin = portMUX_INITIALIZER_UNLOCKED;

static void sntp_synced_cb(struct timeval *tv)
{
    os_time_set_utc(tv ? (int64_t)tv->tv_sec : (int64_t)time(NULL));
}
static net_status_t s_status;
static esp_netif_t *s_netif;

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
    esp_ip4addr_ntoa(&ev->ip_info.ip, s_status.ip, sizeof(s_status.ip));
    esp_ip4addr_ntoa(&ev->ip_info.gw, s_status.gw, sizeof(s_status.gw));
    esp_ip4addr_ntoa(&ev->ip_info.netmask, s_status.netmask, sizeof(s_status.netmask));
    s_status.connected = true;
    s_status.backend = NET_BACKEND_ETH;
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
    (void)arg;
    (void)base;
    (void)data;
    if (id == ETHERNET_EVENT_DISCONNECTED) {
        /* All of it. Clearing the flag and the address but leaving the mask,
         * the router and the DNS behind meant the Ethernet screen kept showing
         * three quarters of a connection that had ended. */
        memset(&s_status, 0, sizeof s_status);
    }
}

/* THE RMII PINS AS A POWER-ON LEAVES THEM, before the PHY comes out of reset.
 *
 * The IP101 latches its configuration straps -- auto-negotiation among them --
 * from these pins when its reset is released. A power-on leaves them with no
 * pulls and nothing driving; uninstalling the EMAC does not (it resets them to
 * GPIO with the pull-up on), and a software reset of the P4 does not reset the
 * IO mux, so after "Ethernet off, then restart" the boot released the PHY into
 * pull-ups. MEASURED on V1 with gpio_dump_io_configuration() at this line:
 * POWERON -- Pullup 0, IOMUX func 0, on all nine; SW_CPU_RESET after an
 * uninstall -- Pullup 1, GPIO func. The PHY then came up with BMCR 0x2100
 * (auto-negotiation off) where it should read 0x3100, refused to have it
 * switched back on, and the link never rose. Floating them first makes every
 * boot look like a power-on to the PHY.
 *
 * V1 only, derived the way board.cpp derives BOARD_IS_BASE (which is local to
 * it): the other two P4 boards have no PHY on these pins, and on V2 GPIO 30
 * and 31 are the CC1101's GDO0 and chip select -- floating them there would
 * take the sub-GHz radio down with a socket that does not exist. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define SVC_NET_HAS_PHY 1
#else
#define SVC_NET_HAS_PHY 0
#endif

static void eth_pins_float(void)
{
#if SVC_NET_HAS_PHY
    static const int PINS[] = {
        ETH_MDC, ETH_MDIO, ETH_REF_CLK, ETH_TX_EN, ETH_TXD0, ETH_TXD1, ETH_CRS_DV, ETH_RXD0, ETH_RXD1};
    for (size_t i = 0; i < sizeof PINS / sizeof PINS[0]; i++) {
        gpio_set_direction(PINS[i], GPIO_MODE_DISABLE);
        gpio_set_pull_mode(PINS[i], GPIO_FLOATING);
    }
#endif
}

/* --- installing the driver, and giving it all back ---------------------- */

/* THE NETIF'S DRIVER WHILE THERE IS NONE. The netif outlives the driver -- it
 * carries the hostname, mDNS knows it as ETH_DEF, and net_hosted asks for it
 * every second -- but after eth_uninstall() its hooks would point into a glue
 * that has been freed. esp_netif calls the multicast hook without checking it
 * (esp_netif_lwip.c, the IGMP filter path), and stopping the driver MEASURED
 * exactly such a call ("Failed to remove multicast filter for IPv4"). So it is
 * handed these instead: nothing to send through, nothing to filter. */
static esp_err_t idle_transmit(void *h, void *buf, size_t len)
{
    (void)h;
    (void)buf;
    (void)len;
    return ESP_FAIL;
}
static void idle_free_rx(void *h, void *buf)
{
    (void)h;
    free(buf);
}
static esp_err_t idle_mac_filter(void *h, const uint8_t *mac, size_t len, bool add)
{
    (void)h;
    (void)mac;
    (void)len;
    (void)add;
    return ESP_OK;
}

/* Everything esp_eth allocated, in reverse: the glue holds a reference to the
 * driver and the driver refuses to go while one is held. Safe on a partial
 * install -- every step checks what exists. */
static void eth_uninstall(void)
{
    if (s_eth != NULL) {
        esp_eth_stop(s_eth);   /* refused when already stopped; harmless */
    }
    if (s_glue != NULL) {
        esp_eth_del_netif_glue(s_glue);
        s_glue = NULL;
        static const esp_netif_driver_ifconfig_t IDLE = {
            .handle = (void *)&IDLE,   /* non-NULL: esp_netif reads NULL as "no driver yet" */
            .transmit = idle_transmit,
            .driver_free_rx_buffer = idle_free_rx,
            .driver_set_mac_filter = idle_mac_filter,
        };
        esp_netif_set_driver_config(s_netif, &IDLE);
    }
    if (s_eth != NULL) {
        if (esp_eth_driver_uninstall(s_eth) != ESP_OK) {
            ESP_LOGW(TAG, "Ethernet driver would not uninstall");
        }
        s_eth = NULL;
    }
    if (s_mac != NULL) {
        s_mac->del(s_mac);
        s_mac = NULL;
    }
    if (s_phy != NULL) {
        s_phy->del(s_phy);
        s_phy = NULL;
    }
    s_eth_running = false;
    eth_pins_float();   /* not left pulled up for the next reset -- see above */
}

/* THE DRIVER EXISTS ONLY WHILE ETHERNET IS SWITCHED ON. Its DMA buffers are
 * internal RAM the driver insists on (30 x 768 B, sdkconfig.defaults.t_display_p4)
 * plus its receive task's stack, and with the toggle off nothing is going to
 * arrive into them. They cannot instead be taken when traffic starts: frames
 * arrive unannounced, and a ring that is not there when a burst lands is the
 * dropped-frame problem those buffers were sized to fix. */
static bool eth_install(void)
{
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
    s_mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_config);

    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = ESP_ETH_PHY_ADDR_AUTO;
    phy_config.reset_gpio_num = -1;  /* reset is done via board_eth_reset() */
    s_phy = esp_eth_phy_new_ip101(&phy_config);
    if (s_mac == NULL || s_phy == NULL) {
        eth_uninstall();
        return false;
    }

    esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(s_mac, s_phy);
    if (esp_eth_driver_install(&eth_config, &s_eth) != ESP_OK) {
        ESP_LOGW(TAG, "no Ethernet PHY");
        s_eth = NULL;
        eth_uninstall();
        return false;
    }
    s_glue = esp_eth_new_netif_glue(s_eth);
    if (s_glue == NULL || esp_netif_attach(s_netif, s_glue) != ESP_OK) {
        eth_uninstall();
        return false;
    }
    return true;
}

/* Sanitised because a hostname is not free-form text. */
void svc_net_hostname(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    size_t n = 0;
    for (const char *p = os_setup_device_name(); *p && n + 1 < cap; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok && c == ' ') {
            c = '-', ok = true;
        }
        if (ok) {
            out[n++] = c;
        }
    }
    out[n] = '\0';
}

bool svc_net_start(void)
{
    eth_pins_float();
    if (!board_eth_reset()) {
        return false;  /* base board only */
    }

    esp_err_t e = esp_netif_init();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        return false;
    }
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        return false;
    }

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    s_netif = esp_netif_new(&netif_cfg);
    if (s_netif == NULL) {
        return false;
    }

    /* The name the user gave this device at first boot is the name it should
     * answer to on the network -- that is the stated reason for asking. DHCP
     * and mDNS both pick it up. */
    char host[32];
    svc_net_hostname(host, sizeof host);
    if (host[0]) {
        esp_netif_set_hostname(s_netif, host);
    }

    esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_got_ip, NULL);

    /* AVAILABLE MEANS THE BOARD HAS THE SOCKET -- board_eth_reset() answered
     * above -- not that the driver is installed this minute. */
    s_eth_mx = xSemaphoreCreateMutex();
    if (s_eth_mx == NULL) {
        return false;
    }
    s_available = true;

    /* THE PREFERENCE DECIDES WHETHER IT EVER STARTS. A device switched off here
     * and rebooted must come back off; starting the driver and stopping it a
     * second later would bring the PHY up, take a DHCP lease and hand it back,
     * which is visible on somebody's router. And switched off, it is not even
     * installed: see eth_install(). */
    if (!svc_net_eth_enabled()) {
        ESP_LOGI(TAG, "Ethernet switched off; driver not installed");
        return true;
    }
    if (!eth_install()) {
        return false;
    }
    if (esp_eth_start(s_eth) != ESP_OK) {
        return false;
    }
    s_eth_running = true;
    ESP_LOGI(TAG, "Ethernet started");
    return true;
}

/* --- the wired half, on its own ----------------------------------------- */

esp_netif_t *svc_net_eth_netif(void)
{
    return s_eth_running ? s_netif : NULL;
}

bool svc_net_eth_enabled(void)
{
    return os_svc_enabled(OS_SVC_ETH, OS_SVC_ETH_DFLT);
}

/* THE TOGGLE'S WORK, OFF THE UI TASK. Installing waits on the PHY -- its reset
 * and the auto-negotiation esp_eth's PHY layer polls with vTaskDelay -- and
 * MEASURED 2.4-2.8 s per switch-on on V1, all of it on the LVGL task when the
 * toggle did it in place. So the toggle records the preference and this task
 * makes the hardware match it, re-reading the preference until it stops
 * changing: somebody flicking the switch twice during an install gets the
 * state they left it in, not the one they started with. */
static void eth_worker(void *arg)
{
    (void)arg;
    for (;;) {
        const bool want = svc_net_eth_enabled();
        if (want != s_eth_running) {
            xSemaphoreTake(s_eth_mx, portMAX_DELAY);
            if (want) {
                const bool ok = (s_eth != NULL || eth_install()) && esp_eth_start(s_eth) == ESP_OK;
                if (!ok) {
                    eth_uninstall();
                }
                s_eth_running = ok;
            } else {
                s_eth_running = false;      /* before the free: readers check it first */
                eth_uninstall();
                /* The address goes with it. Leaving the last one on screen under
                 * a switch that now reads "off" is the screen telling a lie
                 * about the hardware. */
                memset(&s_status, 0, sizeof s_status);
            }
            xSemaphoreGive(s_eth_mx);
            if (want == s_eth_running) {
                continue;   /* look again: it may have moved */
            }
            /* no PHY answered: fall through rather than spin on it */
        }
        /* Done -- unless the toggle moved between that look and this line. */
        taskENTER_CRITICAL(&s_eth_spin);
        const bool again = s_eth_kick;
        s_eth_kick = false;
        if (!again) {
            s_eth_worker_up = false;
        }
        taskEXIT_CRITICAL(&s_eth_spin);
        if (!again) {
            break;
        }
    }
    vTaskDelete(NULL);
}

void svc_net_eth_enable(bool on)
{
    os_svc_set_enabled(OS_SVC_ETH, on);
    if (!s_available || s_eth_mx == NULL) {
        return;
    }

    taskENTER_CRITICAL(&s_eth_spin);
    const bool running = s_eth_worker_up;
    if (running) {
        s_eth_kick = true;          /* it will look again before it leaves */
    } else {
        s_eth_worker_up = true;
    }
    taskEXIT_CRITICAL(&s_eth_spin);
    if (running) {
        return;
    }

    if (xTaskCreate(eth_worker, "eth_toggle", 4096, NULL, 3, NULL) != pdPASS) {
        s_eth_worker_up = false;
    }
}

bool svc_net_eth_status(net_status_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!s_available || !s_eth_running) {
        return false;
    }

    *out = s_status;
    out->backend = NET_BACKEND_ETH;

    /* ONLY WITH A LINK. ETH_CMD_G_SPEED answers whatever the PHY's register
     * holds, which with no cable is its reset default -- ten megabits, half
     * duplex, said with complete confidence. A screen quoting a negotiated
     * speed for a negotiation that never happened is worse than a blank.
     *
     * ASKED OF THE PHY, NOT REMEMBERED. Auto-negotiation settles again every
     * time a cable is plugged in, and it does not have to settle on the same
     * answer -- a different switch, a damaged pair, and 100 becomes 10. */
    if (!out->connected) {
        return true;
    }

    /* NOT WAITED FOR. The toggle's worker holds this for seconds while the PHY
     * negotiates, and this is read from the UI task and from net_hosted's
     * worker; a status without the speed for that moment beats either of them
     * stalling, and beats reading a driver that is being freed. */
    if (s_eth_mx != NULL && xSemaphoreTake(s_eth_mx, 0) == pdTRUE) {
        if (s_eth != NULL && s_eth_running) {
            eth_speed_t sp;
            if (esp_eth_ioctl(s_eth, ETH_CMD_G_SPEED, &sp) == ESP_OK) {
                out->speed_mbps = (sp == ETH_SPEED_100M) ? 100 : 10;
            }
            eth_duplex_t dx;
            if (esp_eth_ioctl(s_eth, ETH_CMD_G_DUPLEX_MODE, &dx) == ESP_OK) {
                out->full_duplex = (dx == ETH_DUPLEX_FULL);
            }
        }
        xSemaphoreGive(s_eth_mx);
    }

    esp_netif_dns_info_t dns;
    if (s_netif && esp_netif_get_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK) {
        esp_ip4addr_ntoa(&dns.ip.u_addr.ip4, out->dns, sizeof out->dns);
    }
    return true;
}

bool svc_net_available(void)
{
    return s_available;
}

void svc_net_get(net_status_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof *out);

    /* Wired wins -- see the header. Only if there is no cable does the radio's
     * address show. */
    if (svc_net_eth_status(out) && out->connected) {
        return;
    }
    memset(out, 0, sizeof *out);
    svc_net_wifi_status(out);
}
