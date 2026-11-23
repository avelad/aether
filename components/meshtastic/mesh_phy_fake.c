#include "mesh_phy_fake.h"
#ifdef AETHER_SIM
#include "esp_timer.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t s_access_mutex;
#define ACCESS_LOCK()                                      \
    do {                                                   \
        if (s_access_mutex)                                \
            xSemaphoreTake(s_access_mutex, portMAX_DELAY); \
    } while (0)
#define ACCESS_UNLOCK()                     \
    do {                                    \
        if (s_access_mutex)                 \
            xSemaphoreGive(s_access_mutex); \
    } while (0)
#else
#define ACCESS_LOCK()   ((void)0)
#define ACCESS_UNLOCK() ((void)0)
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAKE_MAX_PKT  256
#define FAKE_MAX_SENT 128   /* was 32; the waypoint tests alone send more */

static mesh_phy_rx_cb_t s_rx_cb;
static void *s_rx_user;
static mesh_radio_cfg_t s_cfg;
static bool s_listen_only;
static bool s_configured;
static unsigned s_configure_failures;

static uint8_t s_sent[FAKE_MAX_SENT][FAKE_MAX_PKT];
static size_t s_sent_len[FAKE_MAX_SENT];
static int s_sent_n;

/* Airtime is modelled rather than measured: enough for a duty-cycle test to
 * have something to add up, and honestly not the real thing. */
static uint32_t s_airtime_ms;
static uint32_t s_channel_air_ms;

static mesh_access_t s_access;
static bool s_access_initialized;
static uint64_t s_fake_ms;
static mesh_cad_result_t s_cad_result = MESH_CAD_STARTED;
static uint64_t fake_now(void)
{
#ifdef AETHER_SIM
    return (uint64_t)esp_timer_get_time() / 1000;
#else
    return s_fake_ms;
#endif
}
static uint32_t fake_packet_airtime(size_t len)
{
    return (uint32_t)len * 8u;
}
static void fake_cancel(void);
static bool fake_configure(const mesh_radio_cfg_t *cfg)
{
    if (!cfg) {
        return false;
    }
#ifdef AETHER_SIM
    if (!s_access_mutex) {
        s_access_mutex = xSemaphoreCreateMutex();
    }
#endif
    ACCESS_LOCK();
    if (s_configure_failures) {
        s_configure_failures--;
        ACCESS_UNLOCK();
        return false;
    }
    ACCESS_UNLOCK();
    if (!s_access_initialized) {
        mesh_access_init(&s_access);
        s_access_initialized = true;
    }
    s_cfg = *cfg;
    s_configured = true;
    return true;
}

static bool fake_send(const uint8_t *buf, size_t len)
{
    if (s_listen_only || !s_configured || !buf || len == 0 || len > FAKE_MAX_PKT) {
        return false;
    }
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

static mesh_cad_result_t fake_access(void *ctx, const uint8_t *buf, size_t len, uint32_t timeout)
{
    (void)ctx;
    (void)timeout;
    if (s_cad_result != MESH_CAD_STARTED) {
        return s_cad_result;
    }
    return fake_send(buf, len) ? MESH_CAD_STARTED : MESH_CAD_FAULT;
}
static bool fake_budget(void *ctx, uint32_t ms)
{
    (void)ctx;
    (void)ms;
    return true;
}
static void fake_charge(void *ctx, uint32_t ms)
{
    (void)ctx;
    (void)ms;
} /* fake_send accounts it */
static void fake_cancel_cad(void *ctx)
{
    (void)ctx;
}
static const mesh_access_ops_t ACCESS_OPS = {
    .access = fake_access, .budget = fake_budget, .charge = fake_charge, .cancel_cad = fake_cancel_cad};
static bool fake_submit(uint32_t token, const uint8_t *buf, size_t len, uint8_t priority)
{
    if (!s_configured) {
        return false;
    }
    ACCESS_LOCK();
    const bool ok = !s_listen_only && mesh_access_submit(&s_access, token, buf, len, priority,
                                          fake_packet_airtime(len), fake_now());
    ACCESS_UNLOCK();
    return ok;
}
static bool fake_result(uint32_t token, mesh_access_job_t *out, bool consume)
{
    ACCESS_LOCK();
    if (!s_listen_only) {
        mesh_access_tick(&s_access, &ACCESS_OPS, fake_now(), 0, 1, 0);
    }
    if (s_access.active >= 0 && s_access.jobs[s_access.active].state == MESH_ACCESS_TX) {
        mesh_access_complete(&s_access, true);
    }
    const bool ok = mesh_access_result(&s_access, token, out, consume);
    ACCESS_UNLOCK();
    return ok;
}
static bool fake_withdraw(uint32_t token)
{
    ACCESS_LOCK();
    const bool ok = mesh_access_withdraw(&s_access, &ACCESS_OPS, token);
    ACCESS_UNLOCK();
    return ok;
}
static void fake_congestion_control(bool enabled)
{
    (void)enabled;
}
static void fake_cancel(void)
{
    ACCESS_LOCK();
    mesh_access_cancel(&s_access, &ACCESS_OPS);
    ACCESS_UNLOCK();
}
void mesh_phy_fake_cad(mesh_cad_result_t result)
{
    ACCESS_LOCK();
    s_cad_result = result;
    ACCESS_UNLOCK();
}
void mesh_phy_fake_advance(uint32_t ms)
{
    s_fake_ms += ms;
}
void mesh_phy_fake_fail_configure(unsigned count)
{
    ACCESS_LOCK();
    s_configure_failures = count;
    ACCESS_UNLOCK();
}
static void fake_listen_only(bool enabled)
{
    ACCESS_LOCK();
    s_listen_only = enabled;
    if (enabled) {
        mesh_access_cancel(&s_access, &ACCESS_OPS);
    }
    ACCESS_UNLOCK();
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
    if (done) {
        return;
    }
    done = true;
    const char *e = getenv("AETHER_MESH_AIRTIME");
    if (!e) {
        return;
    }
    unsigned long tx = 0, ch = 0;
    if (sscanf(e, "%lu,%lu", &tx, &ch) >= 1) {
        s_airtime_ms = (uint32_t)tx;
        s_channel_air_ms = (uint32_t)ch;
    }
}
#else
static void fake_env_airtime(void)
{
}
#endif

static uint32_t fake_airtime_ms(void)
{
    fake_env_airtime();
    return s_airtime_ms;
}
static float fake_channel_utilization_pct(void)
{
    fake_env_airtime();
    const float pct = (float)s_channel_air_ms / 600.0f;
    return pct > 100.0f ? 100.0f : pct;
}
static float fake_air_util_tx_pct(void)
{
    return (float)s_airtime_ms / 36000.0f;
}

/* The same +22 the real parts stop at, so a clamp being tested on the host is
 * the clamp that ships. */
static int8_t fake_max_power_dbm(void)
{
    return 22;
}

static const mesh_phy_t PHY = {
    .configure = fake_configure,
    .send = fake_send,
    .submit = fake_submit,
    .result = fake_result,
    .cancel = fake_cancel,
    .packet_airtime_ms = fake_packet_airtime,
    .withdraw = fake_withdraw,
    .congestion_control = fake_congestion_control,
    .set_rx_handler = fake_set_rx_handler,
    .listen_only = fake_listen_only,
    .airtime_ms = fake_airtime_ms,
    .channel_utilization_pct = fake_channel_utilization_pct,
    .air_util_tx_pct = fake_air_util_tx_pct,
    .max_power_dbm = fake_max_power_dbm,
};

const mesh_phy_t *mesh_phy(void)
{
    return &PHY;
}

/* --- the test-facing half ------------------------------------------------- */

void mesh_phy_fake_receive(const uint8_t *buf, size_t len, int rssi, float snr)
{
    s_channel_air_ms += (uint32_t)len * 8u;
    if (s_rx_cb && buf && len) {
        s_rx_cb(buf, len, rssi, snr, 0, s_rx_user);
    }
}

const uint8_t *mesh_phy_fake_sent(int index, size_t *len_out)
{
    if (index < 0 || index >= s_sent_n) {
        return NULL;
    }
    if (len_out) {
        *len_out = s_sent_len[index];
    }
    return s_sent[index];
}

int mesh_phy_fake_sent_count(void)
{
    return s_sent_n;
}

void mesh_phy_fake_reset(void)
{
    mesh_access_init(&s_access);
    s_access_initialized = true;
    s_cad_result = MESH_CAD_STARTED;
    s_fake_ms = 0;
    s_sent_n = 0;
    s_airtime_ms = 0;
    s_channel_air_ms = 0;
    s_configured = false;
    s_listen_only = false;
    s_configure_failures = 0;
    s_rx_cb = NULL;
    s_rx_user = NULL;
    memset(&s_cfg, 0, sizeof s_cfg);
}

const mesh_radio_cfg_t *mesh_phy_fake_cfg(void)
{
    return &s_cfg;
}
