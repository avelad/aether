#include "mesh_beacon.h"

/* Runtime state belongs to the mesh mutex. A persisted authorization is
 * checked against both the saved offer and the radio actually listening. */
static struct {
    bool enabled, authorized, queued;
    uint32_t revision, interval_s;
    svc_mesh_beacon_state_t state;
    int64_t next_us, sent_us;
    uint8_t binding[32], payload[160];
    size_t size;
} s_beacon_tx;

static uint32_t beacon_remaining(int64_t deadline, int64_t now)
{
    return deadline > now ? (uint32_t)((deadline - now + 999999LL) / 1000000LL) : 0;
}

void svc_mesh_beacon_configure(const mesh_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    mesh_beacon_t offer;
    uint8_t binding[32] = {0};
    uint8_t active[32];
    uint8_t payload[160] = {0};
    const bool valid = mesh_beacon_interval_valid(cfg->beacon_interval_s) && mesh_beacon_authorized(cfg) &&
                       mesh_beacon_binding(cfg, cfg->beacon_channel, binding) &&
                       mesh_beacon_offer(cfg, cfg->beacon_channel, &offer);
    const size_t size = valid ? mesh_beacon_encode(&offer, payload, sizeof payload) : 0;
    lock();
    const bool authorized = size && s_beacon_cfg_ok &&
                            mesh_beacon_binding(&s_beacon_cfg, cfg->beacon_channel, active) &&
                            !memcmp(binding, active, sizeof binding);
    if (!s_beacon_tx.revision || s_beacon_tx.enabled != cfg->beacon_enabled ||
        s_beacon_tx.authorized != authorized || s_beacon_tx.interval_s != cfg->beacon_interval_s ||
        s_beacon_tx.size != size || memcmp(s_beacon_tx.binding, binding, sizeof binding) != 0 ||
        memcmp(s_beacon_tx.payload, payload, size) != 0) {
        s_beacon_tx.revision++;
        s_beacon_tx.enabled = cfg->beacon_enabled;
        s_beacon_tx.authorized = authorized;
        s_beacon_tx.interval_s = cfg->beacon_interval_s;
        memcpy(s_beacon_tx.binding, binding, sizeof binding);
        memcpy(s_beacon_tx.payload, payload, sizeof payload);
        s_beacon_tx.size = size;
        s_beacon_tx.queued = false;
        s_beacon_tx.state = SVC_MESH_BEACON_IDLE;
        const int64_t now = esp_timer_get_time();
        s_beacon_tx.next_us = now + (int64_t)cfg->beacon_interval_s * 1000000LL;
        for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
            if (s_flight[i].token && s_flight[i].item.beacon) {
                mesh_phy()->withdraw(s_flight[i].token);
            }
        }
    }
    unlock();
}

static bool beacon_current_locked(const txq_item_t *it)
{
    return s_beacon_tx.authorized && it->beacon_revision == s_beacon_tx.revision &&
           (!it->automatic || s_beacon_tx.enabled);
}

static void beacon_down_locked(void)
{
    s_beacon_tx.revision++;
    s_beacon_tx.authorized = false;
    if (s_beacon_tx.queued) {
        s_beacon_tx.state = SVC_MESH_BEACON_FAILED;
    }
    s_beacon_tx.queued = false;
}

static void beacon_finished(const txq_item_t *it, bool ok, bool transmitted)
{
    lock();
    const int64_t now = esp_timer_get_time();
    /* Even a canceled job may already have keyed up. Its airtime counts,
     * including when the user edited the invitation during that TX. */
    if (transmitted) {
        s_beacon_tx.sent_us = now;
    }
    if (it->beacon_revision == s_beacon_tx.revision) {
        s_beacon_tx.queued = false;
        s_beacon_tx.state = ok ? SVC_MESH_BEACON_SENT : SVC_MESH_BEACON_FAILED;
        s_beacon_tx.next_us = now + (transmitted ? (int64_t)s_beacon_tx.interval_s * 1000000LL : 60000000LL);
    }
    unlock();
}

static svc_mesh_tx_t beacon_queue_locked(bool automatic)
{
    if (!s_configured || s_want_reconfigure || os_airplane() || !os_radio_on(OS_RADIO_MESH)) {
        return SVC_MESH_TX_NO_RADIO;
    }
    if (!s_beacon_tx.authorized) {
        return SVC_MESH_TX_NOT_ALLOWED;
    }
    if (s_beacon_tx.queued) {
        return SVC_MESH_TX_BUSY;
    }
    /* An obsolete frame can already be on air. Consume its result before
     * accepting a replacement, so the global hourly floor includes it. */
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        if (s_flight[i].token && s_flight[i].item.beacon) {
            return SVC_MESH_TX_BUSY;
        }
    }
    const int64_t now = esp_timer_get_time();
    if (s_beacon_tx.sent_us && now - s_beacon_tx.sent_us < (int64_t)MESH_BEACON_INTERVAL_MIN * 1000000LL) {
        return SVC_MESH_TX_COOLDOWN;
    }
    txq_item_t it = {.beacon = true,
        .beacon_revision = s_beacon_tx.revision,
        .automatic = automatic,
        .id = esp_random(),
        .wp_len = s_beacon_tx.size};
    memcpy(it.wp_payload, s_beacon_tx.payload, it.wp_len);
    const svc_mesh_tx_t result = txq_push_locked(&it);
    if (result == SVC_MESH_TX_OK) {
        s_beacon_tx.queued = true;
        s_beacon_tx.state = SVC_MESH_BEACON_QUEUED;
    }
    return result;
}

svc_mesh_tx_t svc_mesh_beacon_send(void)
{
    lock();
    const svc_mesh_tx_t result = beacon_queue_locked(false);
    unlock();
    return result;
}

void svc_mesh_beacon_snapshot(svc_mesh_beacon_tx_t *out)
{
    if (!out) {
        return;
    }
    lock();
    const int64_t now = esp_timer_get_time();
    *out = (svc_mesh_beacon_tx_t){.enabled = s_beacon_tx.enabled,
        .authorized = s_beacon_tx.authorized,
        .queued = s_beacon_tx.queued,
        .state = s_beacon_tx.state,
        .cooldown_s =
            s_beacon_tx.sent_us
                ? beacon_remaining(s_beacon_tx.sent_us + (int64_t)MESH_BEACON_INTERVAL_MIN * 1000000LL, now)
                : 0,
        .next_s = beacon_remaining(s_beacon_tx.next_us, now)};
    unlock();
}

static void beacon_tick(void)
{
    if (!routine_allowed()) {
        return;
    }
    lock();
    if (s_beacon_tx.enabled && s_beacon_tx.authorized && !s_beacon_tx.queued &&
        esp_timer_get_time() >= s_beacon_tx.next_us) {
        beacon_queue_locked(true);
    }
    unlock();
}

#ifdef AETHER_SIM
void svc_mesh_test_beacon_due(bool clear_cooldown)
{
    lock();
    s_beacon_tx.next_us = 0;
    if (clear_cooldown) {
        s_beacon_tx.sent_us = 0;
    }
    unlock();
}
#endif
