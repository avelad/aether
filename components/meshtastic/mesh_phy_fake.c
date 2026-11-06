#include "mesh_phy_fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAKE_MAX_PKT   256
#define FAKE_MAX_SENT   128   /* was 32; the waypoint tests alone send more */

static mesh_phy_rx_cb_t s_rx_cb;
static void            *s_rx_user;
static mesh_radio_cfg_t s_cfg;
static bool             s_configured;

static uint8_t s_sent[FAKE_MAX_SENT][FAKE_MAX_PKT];
static size_t  s_sent_len[FAKE_MAX_SENT];
static int     s_sent_n;

/* Airtime is modelled rather than measured: enough for a duty-cycle test to
 * have something to add up, and honestly not the real thing. */
static uint32_t s_airtime_ms;
static uint32_t s_channel_air_ms;

static bool fake_configure(const mesh_radio_cfg_t *cfg)
{
    if (!cfg) return false;
    s_cfg = *cfg;
    s_configured = true;
    return true;
}

static bool fake_send(const uint8_t *buf, size_t len)
{
    if (!s_configured || !buf || len == 0 || len > FAKE_MAX_PKT) return false;
    if (s_sent_n < FAKE_MAX_SENT) {
        memcpy(s_sent[s_sent_n], buf, len);
        s_sent_len[s_sent_n] = len;
        s_sent_n++;
    }
    /* A crude but monotonic model, so a budget has something to spend. */
    s_airtime_ms += (uint32_t)len * 8u;
    s_channel_air_ms += (uint32_t)len * 8u;
    return true;
}

static void fake_set_rx_handler(mesh_phy_rx_cb_t fn, void *user)
{
    s_rx_user = user;
    s_rx_cb = fn;
}

#ifdef AETHER_SIM
/* AETHER_MESH_AIRTIME="<tx ms>,<channel ms in the last minute>" presets both
 * counters, so the Settings airtime rows can be looked at in any state without
 * transmitting for an hour. Read once, the first time either is asked for. */
static void fake_env_airtime(void)
{
    static bool done;
    if (done) return;
    done = true;
    const char *e = getenv("AETHER_MESH_AIRTIME");
    if (!e) return;
    unsigned long tx = 0, ch = 0;
    if (sscanf(e, "%lu,%lu", &tx, &ch) >= 1) {
        s_airtime_ms = (uint32_t)tx;
        s_channel_air_ms = (uint32_t)ch;
    }
}
#else
static void fake_env_airtime(void) {}
#endif

static uint32_t fake_airtime_ms(void) { fake_env_airtime(); return s_airtime_ms; }
static float fake_channel_utilization_pct(void)
{
    fake_env_airtime();
    const float pct = (float)s_channel_air_ms / 600.0f;
    return pct > 100.0f ? 100.0f : pct;
}
static float fake_air_util_tx_pct(void) { return (float)s_airtime_ms / 36000.0f; }

/* The same +22 the real parts stop at, so a clamp being tested on the host is
 * the clamp that ships. */
static int8_t fake_max_power_dbm(void) { return 22; }

static const mesh_phy_t PHY = {
    .configure      = fake_configure,
    .send           = fake_send,
    .set_rx_handler = fake_set_rx_handler,
    .airtime_ms     = fake_airtime_ms,
    .channel_utilization_pct = fake_channel_utilization_pct,
    .air_util_tx_pct = fake_air_util_tx_pct,
    .max_power_dbm  = fake_max_power_dbm,
};

const mesh_phy_t *mesh_phy(void) { return &PHY; }

/* --- the test-facing half ------------------------------------------------- */

void mesh_phy_fake_receive(const uint8_t *buf, size_t len, int rssi, float snr)
{
    s_channel_air_ms += (uint32_t)len * 8u;
    if (s_rx_cb && buf && len) s_rx_cb(buf, len, rssi, snr, 0, s_rx_user);
}

const uint8_t *mesh_phy_fake_sent(int index, size_t *len_out)
{
    if (index < 0 || index >= s_sent_n) return NULL;
    if (len_out) *len_out = s_sent_len[index];
    return s_sent[index];
}

int mesh_phy_fake_sent_count(void) { return s_sent_n; }

void mesh_phy_fake_reset(void)
{
    s_sent_n = 0;
    s_airtime_ms = 0;
    s_channel_air_ms = 0;
    s_configured = false;
    s_rx_cb = NULL;
    s_rx_user = NULL;
    memset(&s_cfg, 0, sizeof s_cfg);
}

const mesh_radio_cfg_t *mesh_phy_fake_cfg(void) { return &s_cfg; }
