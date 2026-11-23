#include "svc_mesh.h"

#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <errno.h>

#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mesh_config.h"
#include "mesh_profiles.h"
#include <time.h>

#include "mesh_msg.h"
#include "mesh_msgs.h"
#include "mesh_paging.h"
#include "mesh_waypoints.h"
#include "mesh_geofence.h"
#include "mesh_nodedb.h"
#include "mesh_packet.h"
#include "mesh_phy.h"
#include "mesh_air_policy.h"
#include "mesh_history.h"
#include "os_store.h"
#include "os_time.h"
#include "os_power.h"
#include "os_ui.h"
#include "mesh_pkc.h"
#include "mesh_security.h"
#include "mesh_presets.h"
#include "mesh_position.h"
#include "mesh_crypt.h"
#include "svc_gnss.h"
#include "esp_random.h"
#include "mesh_router.h"
#include "mesh_url.h"
#include "os_notify.h"
#include "os_storage.h"
#include "os_i18n.h"
#include "os_svc.h"
#include "nvs.h"
#include "esp_attr.h"

#include "svc_mesh_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

static const char *TAG = "svc_mesh";

#define POLL_MS                500
#define NODE_PRUNE_INTERVAL_US (3600LL * 1000000LL)
#define DM_MAX_ATTEMPTS        3
#define DM_PENDING_SLOTS       16
#define POSITION_RETRY_US      (30LL * 1000000LL)
#define TELEMETRY_FIRST_US     (60LL * 1000000LL)
#define TELEMETRY_RETRY_US     (5LL * 60 * 1000000LL)
/* Our status (NODE_STATUS_APP) on the firmware's own schedule: two minutes
 * after the radio comes up, then every twelve hours (StatusMessageModule).
 * A change goes out at once rather than waiting half a day. */
#define STATUS_FIRST_US    (2LL * 60 * 1000000LL)
#define STATUS_INTERVAL_US (12LL * 3600 * 1000000LL)
#define STATUS_RETRY_US    (5LL * 60 * 1000000LL)

/* Meshtastic's own RF constants, and neither is ours to choose.
 *
 * 0x2B is the LoRa sync word every Meshtastic node uses -- NOT LoRaWAN's 0x34,
 * and not the SX126x default of 0x12. The Semtech driver expands the byte into
 * the two register nibbles exactly as RadioLib does, which is what the stock
 * firmware calls, so this passes through unchanged. A wrong sync word is not a
 * degraded link: it is silence. */
#define MESH_SYNC_WORD 0x2B
#define MESH_PREAMBLE  16

static SemaphoreHandle_t s_lock, s_kick;
static TaskHandle_t s_task;
static bool s_configured;
EXT_RAM_BSS_ATTR static mesh_router_t s_router;
static mesh_radio_cfg_t s_radio;
static char s_preset[24];
/* mesh_config_profile_id() of what the radio is tuned to: where a peer was
 * heard, for the warning on a direct chat with somebody who has moved on. */
static uint32_t s_radio_profile;
static const char *s_radio_name = "none";
static bool s_want_reconfigure;
EXT_RAM_BSS_ATTR static mesh_discovery_t s_discovery;
static svc_mesh_discovery_t s_discovery_state;
static mesh_radio_cfg_t s_discovery_home_radio;
static int64_t s_discovery_started_us, s_discovery_deadline_us, s_discovery_retry_us;
static bool s_discovery_cancel, s_discovery_error;
static bool s_tx_preparing;
static bool discovery_receive(const uint8_t *buf, size_t len, int rssi, float snr);

/* THE CHANNELS, CACHED. The receive path must never touch storage:
 * mesh_config_load() puts 4096 bytes of config text on the stack, which is what
 * crashed the supervisor task an hour ago, and doing it per packet would be
 * worse than that. Copied once when the radio is tuned, read-only after. */
EXT_RAM_BSS_ATTR static mesh_channel_t s_channels[MESH_CHANNEL_SLOTS];
static size_t s_channel_n;

/* WRITTEN BY THE RADIO TASK, READ BY THE SCREEN, AND DELIBERATELY UNLOCKED.
 *
 * Guarding these with the mutex the receive path holds would make the Settings
 * screen slow on a busy mesh -- the LVGL task blocked on a radio -- and set up
 * a deadlock: the UI takes the LVGL lock and then the mesh lock, while a
 * notification from the receive path takes the mesh lock and then the LVGL
 * lock. Opposite order, two tasks, one hang.
 *
 * There is exactly one writer for each of these and the reader is a display.
 * The worst a torn read can do is show a counter one behind for one frame. */
static volatile uint32_t s_heard, s_malformed, s_decoded;
static volatile int s_last_rssi_v;
static volatile float s_last_snr_v;
static volatile int64_t s_last_heard_v;
static volatile bool s_dirty;
static bool s_geofence_hold;
static TaskHandle_t s_geofence_task;
static struct {
    uint32_t token, id;
    uint8_t alerts;
    mesh_gf_target_t target;
    mesh_wp_t local;
    bool local_save, pending, done;
    svc_mesh_tx_t result;
} s_geofence_save;
static bool s_history_loaded, s_history_loading;
static volatile bool s_page_flush;
static int64_t s_page_save_retry_us;
static struct {
    uint32_t peer;
    int64_t at_us;
} s_page_sent[8];
static int64_t s_node_prune_us;
static int64_t s_whois_last_us;
EXT_RAM_BSS_ATTR static struct {
    uint32_t node;
    int64_t at_us;
} s_whois_recent[64];
static unsigned s_whois_next;
static uint32_t s_alert_mask;
static uint32_t s_alert_mask_hi;
static bool s_alert_loaded;
static bool s_summary_note;
static char s_single_note_ref[16];

/* Eight service slots and four prepared PHY slots. One slot in each queue
 * remains available to ACKs/alerts. Serialized frames survive CAD/backoff;
 * retries preserve the original header, signature and ciphertext. */
#define TXQ_SLOTS 8

typedef struct {
    mesh_conv_t conv;
    uint32_t id;
    char text[MESH_TEXT_MAX];
    uint32_t reply_id;
    bool reaction;
    bool alert;         /* ALERT_APP, with a BEL for stock alert bells */
    bool paging, page_ack;
    uint32_t page_id;
    bool query, query_reply;
    svc_mesh_query_kind_t query_kind;
    uint32_t query_request_id;
    bool nodeinfo;      /* an announcement rather than a text message */
    bool nodeinfo_request; /* directed identity exchange */
    uint32_t nodeinfo_reply_id;
    bool position;
    bool telemetry;
    bool beacon;
    uint32_t beacon_revision;
    bool telemetry_power;
    uint32_t telemetry_revision;
    bool status;        /* our NODE_STATUS, the sentence in `text` */
    mesh_device_metrics_t metrics;
    mesh_power_metrics_t power_metrics;
    bool automatic;
    int64_t queued_us;
    bool retry;
    int32_t latitude_i, longitude_i;
    int32_t raw_latitude_i, raw_longitude_i;
    uint8_t precision_bits;
    uint8_t position_channel; /* authorization context, also for PKI replies */
    uint32_t to;            /* 0 = broadcast */
    bool want_response; /* "and tell me who YOU are" */
    /* AN ACKNOWLEDGEMENT WE OWE SOMEBODY. The other half of want_ack, and the
     * half this service went without: acks were decoded and never sent, so
     * every direct message anyone sent US stayed unacknowledged on their
     * screen for ever and was retried until they gave up. */
    bool ack;
    uint32_t ack_id;        /* the packet id being acknowledged */
    bool ack_pkc;       /* it arrived sealed, so the reply is too */
    bool trace;
    bool trace_reply;
    uint32_t trace_request_id;
    uint8_t trace_reply_hops;
    uint8_t trace_payload[MESH_MAX_PAYLOAD_LEN];
    size_t trace_payload_len;
    /* A waypoint, already encoded when it was queued: the radio task never
     * reads the store, so an edit that lands while it waits cannot change what
     * this packet says. The full Data/cipher budget is checked before queueing. */
    bool waypoint;
    uint8_t wp_payload[MESH_MAX_PAYLOAD_LEN];
    size_t wp_len;
} txq_item_t;

EXT_RAM_BSS_ATTR static txq_item_t s_txq[TXQ_SLOTS];
static int s_txq_head, s_txq_count;
EXT_RAM_BSS_ATTR static struct {
    txq_item_t item;
    uint8_t frame[MESH_MAX_LORA_LEN];
    size_t frame_len;
    mesh_header_t header;
    int64_t deadline_us;
    uint8_t attempts;
    bool active, queued;
} s_dm_pending[DM_PENDING_SLOTS];
EXT_RAM_BSS_ATTR static struct {
    txq_item_t item;
    mesh_header_t header;
    uint32_t token, ack_ms;
} s_flight[MESH_ACCESS_SLOTS];
static uint32_t s_next_token;
static bool s_congestion_control, s_adaptive_hops;
EXT_RAM_BSS_ATTR static mesh_air_policy_t s_air_policy;
static unsigned s_online_nodes;
static uint32_t s_effective_telemetry_s, s_effective_position_s;
static mesh_access_state_t s_last_tx_state;
static uint32_t s_expired_tx;
static bool s_waiting_channel;
static int64_t s_nodeinfo_next_us;
static bool s_nodeinfo_queued;
static uint32_t s_identity_reply_pending;
static int64_t s_identity_reply_us;
static struct {
    uint32_t peer;
    int64_t sent_us;
} s_identity_replies[16];
static int64_t s_air_tick_us;
static void lock(void);
static void unlock(void);
static uint32_t effective_interval(uint32_t base)
{
    return mesh_air_policy_interval(
        base, s_online_nodes, s_radio.spread_factor, s_radio.bandwidth_hz, s_congestion_control);
}
static bool routine_allowed(void)
{
    return mesh_air_policy_polite(mesh_phy()->channel_utilization_pct(), mesh_phy()->airtime_ms(),
        mesh_region_duty_limit_ms(s_radio.region), s_congestion_control);
}
static void history_begin(const mesh_config_t *cfg);
static void history_tick(void);
static void history_before_down(void);
static uint32_t s_node_num;
static bool s_position_enabled, s_position_queued, s_position_ever_sent;
static bool s_position_gnss_held;
static uint8_t s_position_precision;
static int s_position_channel = -1;
static uint32_t s_mesh_time_candidate;
static int64_t s_mesh_time_heard_us;
static mesh_pos_when_t s_position_when;
static int32_t s_position_last_lat, s_position_last_lon;
static uint32_t s_position_last_s;
static int64_t s_position_retry_after_us;
/* DeviceMetrics and PowerMetrics have independent deadlines, so a refused
 * power report never repeats an already-sent device report. Protected by s_lock. */
static struct {
    bool enabled;
    uint8_t fields;
    uint32_t interval_s, revision;
    int64_t next_us[2], sent_us[2];
    bool queued[2];
} s_telemetry;
static void air_policy_tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - s_air_tick_us < 10000000LL) {
        return;
    }
    s_air_tick_us = now;
    const uint32_t wall = (uint32_t)time(NULL);
    unsigned online = 0;
    for (int i = 0; i < mesh_nodedb_count(); i++) {
        const mesh_node_t *n = mesh_nodedb_at(i);
        if (n && n->heard_profile == s_radio_profile && n->heard_frequency_hz == s_radio.freq_hz &&
            n->last_heard_s && wall >= n->last_heard_s && wall - n->last_heard_s < 7200u) {
            online++;
        }
    }
    lock();
    s_online_nodes = online;
    mesh_air_policy_tick(&s_air_policy, (uint64_t)now / 1000u, mesh_phy()->channel_utilization_pct());
    s_effective_telemetry_s = effective_interval(s_telemetry.interval_s);
    s_effective_position_s = effective_interval(s_position_when.max_interval_s);
    unlock();
}
#ifdef AETHER_SIM
static bool s_telemetry_test_hold;
#endif
/* MESH BEACONS HEARD (port 37): the invitations, newest replacing the oldest.
 * A beacon repeats at most hourly and only reaches its neighbours, so a
 * handful is a whole valley. `s_beacon_cfg` is the configuration the radio was
 * built from -- what an offer is compared with to know whether it is news. */
#define BEACON_SLOTS 8
EXT_RAM_BSS_ATTR static svc_mesh_beacon_t s_beacons[BEACON_SLOTS];
EXT_RAM_BSS_ATTR static mesh_config_t s_beacon_cfg;
static bool s_beacon_cfg_ok;

/* Written by Settings through svc_mesh_set_status() and read by the radio
 * task, so under the service lock. `s_status_clear` is one empty status still
 * owed to the mesh: proto3's "" is how a node takes its sentence back, and
 * without it everybody who heard the last one keeps showing it. */
static char s_status[MESH_STATUS_MAX];
static bool s_status_clear, s_status_queued;
/* An edit not yet in a packet. Set by svc_mesh_set_status(), cleared when the
 * packet is queued: a send that finishes with it still clear schedules the
 * next repeat; one that finishes with it set leaves the newer text due. */
static bool s_status_dirty;
static int64_t s_status_next_us, s_status_sent_us;
static svc_mesh_trace_t s_trace;
static int64_t s_trace_sent_us;
#define TRACE_TIMEOUT_US (30LL * 1000000LL)

static void trace_expire_locked(void)
{
    if (s_trace.state == SVC_MESH_TRACE_WAITING && s_trace_sent_us > 0 &&
        esp_timer_get_time() - s_trace_sent_us >= TRACE_TIMEOUT_US) {
        s_trace.state = SVC_MESH_TRACE_TIMEOUT;
        s_trace.revision++;
    }
}

/* WHAT A TRANSMIT NEEDS, CACHED. Calling mesh_config_load() on every packet
 * would put CONFIG_TEXT_MAX -- 4096 bytes -- on the stack of a task that is
 * sensitive to exactly that. Nothing in
 * here changes between packets, so it is read once when the radio is tuned. */
static uint8_t s_hop_limit;
static mesh_signature_policy_t s_signature_policy;
/* OUR IDENTITY FOR DIRECT MESSAGES. The private half is read once here and
 * never leaves; the public half is derived rather than stored so the two can
 * never disagree. Without a key there are no direct messages: a DM sealed with
 * the channel key is refused upstream. */
static bool s_has_key;
static uint8_t s_pkc_priv[32];
static uint8_t s_pkc_pub[32];
static char s_long_name[MESH_LONG_NAME_MAX];
static char s_short_name[MESH_SHORT_NAME_MAX];   /* node list or history changed since the last save */

/* Defined with the rest of the transmit path further down; the receive path
 * needs it to answer a "who are you". */
static svc_mesh_tx_t txq_push(const txq_item_t *it);
static svc_mesh_tx_t txq_push_locked(const txq_item_t *it);

static const uint8_t QUERY_VARIANTS[SVC_MESH_QUERY_COUNT] = {0, 2, 3, 4, 5, 7, 11, 8, 6, 9};
static svc_mesh_query_t s_queries[SVC_MESH_QUERY_COUNT];
static int64_t s_query_deadline[SVC_MESH_QUERY_COUNT], s_query_last[SVC_MESH_QUERY_COUNT];
static int64_t s_query_reply_last[SVC_MESH_QUERY_COUNT];
static uint32_t s_query_revision;
static struct {
    mesh_header_t header;
    int8_t channel;
    uint8_t kind, hops;
} s_query_answers[4];
static unsigned s_query_answer_head, s_query_answer_count;
#ifdef AETHER_SIM
static bool s_query_test_hold_completion;
#endif
static void route_rx_ready_locked(uint32_t request_id);
static bool position_item_allowed(const txq_item_t *it);
static void route_tx_outcome_locked(unsigned slot, const mesh_access_job_t *result);
static void query_answers_tick(void);
EXT_RAM_BSS_ATTR static mesh_telemetry_report_t s_rx_telemetry;
static void query_received(const mesh_header_t *h, const mesh_data_t *d, int variant, bool valid);
static void query_answer(const mesh_header_t *h, const mesh_msg_t *msg, int kind);
static void query_finished(const txq_item_t *it, bool ok);
static bool beacon_current_locked(const txq_item_t *it);
static void beacon_finished(const txq_item_t *it, bool ok, bool transmitted);
static void beacon_down_locked(void);
static void beacon_tick(void);
static bool query_reply_allowed(const txq_item_t *it);

static bool request_nodeinfo_throttled(uint32_t node, bool global_limit)
{
    const mesh_node_t *known = mesh_nodedb_find(node);
    if (!known || known->long_name[0] || known->short_name[0]) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    const int64_t cooldown_us = global_limit ? 600000000LL : 60000000LL;
    lock();
    if (global_limit && s_whois_last_us && now - s_whois_last_us < 30000000LL) {
        unlock();
        return false;
    }
    for (size_t i = 0; i < sizeof s_whois_recent / sizeof s_whois_recent[0]; i++) {
        if (s_whois_recent[i].node == node && now - s_whois_recent[i].at_us < cooldown_us) {
            unlock();
            /* In node detail, "Preguntado" also covers a request already
             * queued or sent in the last minute. Passive traffic stays quiet. */
            return !global_limit;
        }
    }
    txq_item_t request = {0};
    request.nodeinfo = request.nodeinfo_request = true;
    request.want_response = true;
    request.to = node;
    request.id = esp_random();
    if (txq_push_locked(&request) != SVC_MESH_TX_OK) {
        unlock();
        return false;
    }
    s_whois_last_us = now;
    const size_t slot = s_whois_next % (sizeof s_whois_recent / sizeof s_whois_recent[0]);
    s_whois_recent[slot].node = node;
    s_whois_recent[slot].at_us = now;
    s_whois_next++;
    unlock();
    ESP_LOGI(TAG, "NodeInfo requested from !%08x", (unsigned)node);
    return true;
}

/* Unknown text senders deserve a name request, but a busy channel must not
 * turn our handheld into a request generator. */
static void request_unknown_sender(uint32_t node)
{
    request_nodeinfo_throttled(node, true);
}

/* WHO HAS ALREADY HAD OUR KEY THIS BOOT. Small on purpose: it is an
 * optimisation, not a record, and the cost of forgetting is one extra packet.
 * Oldest is evicted, so a long conversation with two people cannot push each
 * other out repeatedly. */
#define GREET_SLOTS 8
static uint32_t s_greeted[GREET_SLOTS];
static uint8_t s_greet_next;

static bool greeted(uint32_t node)
{
    for (int i = 0; i < GREET_SLOTS; i++) {
        if (s_greeted[i] == node) {
            return true;
        }
    }
    return false;
}

static void greet_remember(uint32_t node)
{
    s_greeted[s_greet_next] = node;
    s_greet_next = (uint8_t)((s_greet_next + 1u) % GREET_SLOTS);
}

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}
static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void telemetry_reschedule_locked(int64_t now)
{
    for (int i = 0; i < 2; i++) {
        s_telemetry.queued[i] = false;
        const int64_t floor = s_telemetry.sent_us[i] + (int64_t)s_telemetry.interval_s * 1000000LL;
        s_telemetry.next_us[i] = now + TELEMETRY_FIRST_US;
        if (s_telemetry.sent_us[i] && floor > s_telemetry.next_us[i]) {
            s_telemetry.next_us[i] = floor;
        }
    }
}

void svc_mesh_telemetry_configure(const mesh_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    const uint8_t fields = cfg->telemetry_fields & MESH_TELEM_ALL;
    const uint32_t interval = mesh_telemetry_interval_valid(cfg->telemetry_interval_s)
                                  ? cfg->telemetry_interval_s
                                  : MESH_TELEMETRY_INTERVAL_DEFAULT;
    lock();
    if (s_telemetry.enabled != cfg->telemetry_enabled || s_telemetry.fields != fields ||
        s_telemetry.interval_s != interval) {
        s_telemetry.enabled = cfg->telemetry_enabled;
        s_telemetry.fields = fields;
        s_telemetry.interval_s = interval;
        s_telemetry.revision++;
        telemetry_reschedule_locked(esp_timer_get_time());
        for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
            if (s_flight[i].token &&
                (s_flight[i].item.telemetry || (s_flight[i].item.query && s_flight[i].item.query_reply &&
                                                   s_flight[i].item.query_kind != SVC_MESH_QUERY_POSITION))) {
                mesh_phy()->withdraw(s_flight[i].token);
            }
        }
    }
    unlock();
}

static void telemetry_finished(const txq_item_t *it, bool sent)
{
    const unsigned kind = it->telemetry_power ? 1u : 0u;
    const int64_t now = esp_timer_get_time();
    lock();
    if (sent) {
        s_telemetry.sent_us[kind] = now;
    }
    if (it->telemetry_revision == s_telemetry.revision) {
        s_telemetry.queued[kind] = false;
        s_telemetry.next_us[kind] =
            now +
            (sent ? (int64_t)effective_interval(s_telemetry.interval_s) * 1000000LL : TELEMETRY_RETRY_US);
    } else if (sent) {
        /* An in-flight frame can finish after a UI edit. Honour its actual
         * airtime without overwriting the new selection's pending state. */
        const int64_t floor = now + (int64_t)s_telemetry.interval_s * 1000000LL;
        if (floor > s_telemetry.next_us[kind]) {
            s_telemetry.next_us[kind] = floor;
        }
    }
    unlock();
}

static int pending_find(uint32_t id)
{
    for (int i = 0; i < DM_PENDING_SLOTS; i++) {
        if (s_dm_pending[i].active && s_dm_pending[i].item.id == id) {
            return i;
        }
    }
    return -1;
}

static bool page_packet_id_used(uint32_t id)
{
    if (!id || pending_find(id) >= 0) {
        return true;
    }
    for (int i = 0; i < mesh_msgs_count(); i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m && (m->id == id || (m->paging && m->page_ack_id == id))) {
            return true;
        }
    }
    return false;
}

static void pending_finish(uint32_t id)
{
    lock();
    const int i = pending_find(id);
    if (i >= 0) {
        s_dm_pending[i].active = false;
    }
    unlock();
}

static void pending_tick(void)
{
    const int64_t now = esp_timer_get_time();
    lock();
    for (int i = 0; i < DM_PENDING_SLOTS; i++) {
        if (!s_dm_pending[i].active || s_dm_pending[i].queued || s_dm_pending[i].deadline_us == 0 ||
            now < s_dm_pending[i].deadline_us) {
            continue;
        }
        if (s_dm_pending[i].attempts >= DM_MAX_ATTEMPTS) {
            if (mesh_msgs_nak(s_dm_pending[i].item.id)) {
                s_dirty = true;
            }
            if (mesh_msgs_page_ack(s_dm_pending[i].item.conv.node, s_dm_pending[i].item.id, false)) {
                s_page_flush = true;
            }
            s_dm_pending[i].active = false;
            continue;
        }
        txq_item_t retry = s_dm_pending[i].item;
        retry.retry = true;
        if (txq_push_locked(&retry) == SVC_MESH_TX_OK) {
            s_dm_pending[i].queued = true;
            s_dm_pending[i].deadline_us = 0;
        }
    }
    unlock();
}

#ifdef AETHER_SIM
void svc_mesh_test_age_identity(uint32_t global_seconds, uint32_t peer_seconds)
{
    lock();
    if (s_identity_reply_us) {
        s_identity_reply_us -= (int64_t)global_seconds * 1000000LL;
    }
    for (unsigned i = 0; i < 16; i++) {
        if (s_identity_replies[i].peer) {
            s_identity_replies[i].sent_us -= (int64_t)peer_seconds * 1000000LL;
        }
    }
    unlock();
}
void svc_mesh_test_expire_dm(uint32_t id)
{
    lock();
    const int i = pending_find(id);
    if (i >= 0 && !s_dm_pending[i].queued) {
        s_dm_pending[i].deadline_us = esp_timer_get_time() - 1;
    }
    unlock();
}
#endif

static void alert_load(void)
{
    if (s_alert_loaded) {
        return;
    }
    s_alert_loaded = true;
    nvs_handle_t h;
    if (nvs_open("mesh_alert", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "muted", &v) == ESP_OK) {
            s_alert_mask = (uint32_t)v;
        }
        if (nvs_get_i32(h, "muted_hi", &v) == ESP_OK) {
            s_alert_mask_hi = (uint32_t)v;
        }
        nvs_close(h);
    }
}

static uint32_t alert_bit(const mesh_conv_t *conv, bool *high)
{
    if (high) {
        *high = false;
    }
    if (!conv) {
        return 0;
    }
    /* Keep the original low mask layout so upgrades preserve channel 0-7 and
     * direct-message mute settings. New local channels use a second mask. */
    if (conv->dm) {
        return 1u << 8;
    }
    if (conv->channel < 8) {
        return 1u << conv->channel;
    }
    if (conv->channel < MESH_CHANNEL_SLOTS) {
        if (high) {
            *high = true;
        }
        return 1u << (conv->channel - 8u);
    }
    return 0;
}

bool svc_mesh_alert_muted(const mesh_conv_t *conv)
{
    alert_load();
    bool high;
    const uint32_t bit = alert_bit(conv, &high);
    const uint32_t mask = high ? s_alert_mask_hi : s_alert_mask;
    return (mask & bit) != 0;
}

static void note_ref(const mesh_conv_t *conv, char out[16])
{
    if (conv->dm) {
        snprintf(out, 16, "d%08x", (unsigned)conv->node);
    } else {
        snprintf(out, 16, "c%u", conv->channel);
    }
}

static void refresh_notes(bool interrupt);
static void beacon_note(const svc_mesh_beacon_t *e);
static void refresh_wp_notes(bool interrupt);

void svc_mesh_alert_set_muted(const mesh_conv_t *conv, bool muted)
{
    bool high;
    const uint32_t bit = alert_bit(conv, &high);
    if (!bit) {
        return;
    }
    alert_load();
    uint32_t *mask = high ? &s_alert_mask_hi : &s_alert_mask;
    if (muted) {
        *mask |= bit;
    } else {
        *mask &= ~bit;
    }
    nvs_handle_t h;
    if (nvs_open("mesh_alert", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, high ? "muted_hi" : "muted", (int32_t)*mask);
        nvs_commit(h);
        nvs_close(h);
    }
    refresh_notes(false);
}

static void note_preview(const mesh_hist_t *m, char *title, size_t title_cap, char *body, size_t body_cap)
{
    const mesh_node_t *sender = mesh_nodedb_find(m->from);
    char fallback[48];
    char who[48];
    if (sender) {
        snprintf(who, sizeof who, "%s", mesh_nodedb_name(sender, fallback, sizeof fallback));
    } else {
        snprintf(who, sizeof who, "!%08x", (unsigned)m->from);
    }
    if (m->conv.dm) {
        snprintf(title, title_cap, "%s", who);
        snprintf(body, body_cap, "%s", m->text);
    } else {
        const uint8_t ci = m->conv.channel;
        const char *name = ci < s_channel_n ? mesh_channel_effective_name(&s_channels[ci]) : "?";
        snprintf(title, title_cap, "%s", name);
        snprintf(body, body_cap, "%s: %s", who, m->text);
    }
}

static void note_append_line(char *body, size_t cap, const char *line)
{
    size_t used = strlen(body);
    if (used >= cap - 1) {
        return;
    }
    if (used) {
        body[used++] = '\n';
    }
    /* Keep three readable previews within one shade card. Do not cut a UTF-8
     * character in half when a sender or message is longer than one line. */
    size_t n = strlen(line);
    if (n > 64) {
        n = 64;
        while (n && ((unsigned char)line[n] & 0xc0u) == 0x80u) {
            n--;
        }
    }
    if (n > cap - used - 1) {
        n = cap - used - 1;
    }
    while (n && ((unsigned char)line[n] & 0xc0u) == 0x80u) {
        n--;
    }
    for (size_t i = 0; i < n; i++) {
        body[used + i] = (line[i] == '\n' || line[i] == '\r') ? ' ' : line[i];
    }
    body[used + n] = '\0';
}

/* --- critical alerts -------------------------------------------------------
 *
 * The service files the message; whoever registered (the app) does the ringing.
 * ONE RING A MINUTE PER SENDER: a node that sends ten alerts in a row has ten
 * marked messages, and one ringing screen. */
#define ALERT_RING_GAP_US (60LL * 1000000LL)
static void (*s_alert_handler)(const svc_mesh_alert_t *a);
static struct {
    uint32_t from;
    int64_t at_us;
} s_alert_last[8];

void svc_mesh_set_alert_handler(void (*fn)(const svc_mesh_alert_t *a))
{
    s_alert_handler = fn;
}

static void alert_raise(const mesh_hist_t *m)
{
    if (s_alert_handler == NULL) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    int slot = -1;
    int oldest = 0;
    for (int i = 0; i < (int)(sizeof s_alert_last / sizeof s_alert_last[0]); i++) {
        if (s_alert_last[i].from == m->from) {
            slot = i;
            break;
        }
        if (s_alert_last[i].at_us < s_alert_last[oldest].at_us) {
            oldest = i;
        }
    }
    if (slot >= 0 && s_alert_last[slot].at_us != 0 && now - s_alert_last[slot].at_us < ALERT_RING_GAP_US) {
        return;
    }
    if (slot < 0) {
        slot = oldest;
    }
    s_alert_last[slot].from = m->from;
    s_alert_last[slot].at_us = now;
    svc_mesh_alert_t a;
    memset(&a, 0, sizeof a);
    a.conv = m->conv;
    a.from = m->from;
    a.id = m->id;
    a.time_s = m->time_s;
    a.hops = m->hops;
    snprintf(a.text, sizeof a.text, "%s", m->text);
    s_alert_handler(&a);
}

/* Written from the LVGL task, read from the radio task: its own small lock,
 * because the service mutex is already held around some of the paths that
 * notify. A spinlock on the device; the simulator has no portMUX. */
#ifdef ESP_PLATFORM
static portMUX_TYPE s_view_lock = portMUX_INITIALIZER_UNLOCKED;
#define VIEW_LOCK()   portENTER_CRITICAL(&s_view_lock)
#define VIEW_UNLOCK() portEXIT_CRITICAL(&s_view_lock)
#else
#include <pthread.h>
static pthread_mutex_t s_view_lock = PTHREAD_MUTEX_INITIALIZER;
#define VIEW_LOCK()   pthread_mutex_lock(&s_view_lock)
#define VIEW_UNLOCK() pthread_mutex_unlock(&s_view_lock)
#endif
static bool s_viewing;
static mesh_conv_t s_view;

void svc_mesh_set_viewing(const mesh_conv_t *conv)
{
    VIEW_LOCK();
    s_viewing = conv != NULL;
    if (conv) {
        s_view = *conv;
    }
    VIEW_UNLOCK();
}

static bool being_viewed(const mesh_conv_t *conv)
{
    VIEW_LOCK();
    const bool v = s_viewing && mesh_conv_same(&s_view, conv);
    VIEW_UNLOCK();
    return v;
}

typedef struct {
    mesh_conv_t conv;
    int unread, seen;
} note_conv_t;
/* A received message a notification can speak for. Alerts have their own
 * ringing screen and their own notice. */
static bool note_counts(const mesh_hist_t *m)
{
    return m && m->state == MESH_MSG_RECEIVED && !m->reaction && !m->alert && !m->paging &&
           m->sensor != MESH_SENSOR_STATE;
}
static int note_conv_index(const note_conv_t *convs, int count, const mesh_conv_t *conv)
{
    for (int j = 0; j < count; j++) {
        if (mesh_conv_same(&convs[j].conv, conv)) {
            return j;
        }
    }
    return -1;
}
/* The conversations with unread messages, newest first; returns how many,
 * with the messages they hold unread in *total. */
static int notes_collect(note_conv_t *convs, int *total)
{
    int count = 0;
    *total = 0;
    for (int i = mesh_msgs_count() - 1; i >= 0; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        /* Muted, or on screen in front of somebody reading it. */
        if (!note_counts(m) || svc_mesh_alert_muted(&m->conv) || being_viewed(&m->conv)) {
            continue;
        }
        if (note_conv_index(convs, count, &m->conv) >= 0) {
            continue;
        }
        const int unread = mesh_msgs_unread(&m->conv);
        if (unread <= 0) {
            continue;
        }
        convs[count++] = (note_conv_t){.conv = m->conv, .unread = unread};
        *total += unread;
    }
    return count;
}
/* Up to three of the newest unread messages, as lines of the body. A single
 * conversation's notice takes its title from the message. */
static void notes_rows(
    note_conv_t *convs, int count, char *title, size_t title_len, char *body, size_t body_len)
{
    int shown = 0;
    for (int i = mesh_msgs_count() - 1; i >= 0 && shown < 3; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!note_counts(m)) {
            continue;
        }
        const int j = note_conv_index(convs, count, &m->conv);
        if (j < 0 || convs[j].seen++ >= convs[j].unread) {
            continue;
        }
        char row_title[48];
        char preview[MESH_TEXT_MAX + 56];
        char line[MESH_TEXT_MAX + 108];
        note_preview(m, row_title, sizeof row_title, preview, sizeof preview);
        if (count == 1) {
            snprintf(title, title_len, "%s", row_title);
            snprintf(line, sizeof line, "%s", preview);
        } else {
            snprintf(line, sizeof line, "%s · %s", row_title, preview);
        }
        note_append_line(body, body_len, line);
        shown++;
    }
}
static void note_post(bool interrupt, const char *title, const char *body, const char *ref)
{
    if (interrupt) {
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, title, body, ref);
    } else {
        os_notify_post_ref_quiet("meshtastic", OS_NOTE_INFO, title, body, ref);
    }
}
static void refresh_notes(bool interrupt)
{
    note_conv_t *convs = malloc(sizeof(note_conv_t) * MESH_MSGS_MAX);
    if (!convs) {
        return;
    }
    int total;
    const int count = notes_collect(convs, &total);

    if (count != 1 && s_single_note_ref[0]) {
        os_notify_drop_ref("meshtastic", s_single_note_ref);
        s_single_note_ref[0] = '\0';
    }
    if (count < 2 && s_summary_note) {
        os_notify_drop_ref("meshtastic", "all");
        s_summary_note = false;
    }
    if (count == 0) {
        free(convs);
        return;
    }
    char ref[16];
    char title[48];
    char body[OS_NOTE_BODY_LEN] = {0};
    if (count >= 2) {
        snprintf(body, sizeof body, T(T_UNREAD_CONVERSATIONS), total, count);
        snprintf(title, sizeof title, "Meshtastic");
        snprintf(ref, sizeof ref, "all");
    } else {
        note_ref(&convs[0].conv, ref);
        if (total > 1) {
            snprintf(body, sizeof body, T(T_UNREAD_MESSAGES), total);
        }
    }
    notes_rows(convs, count, title, sizeof title, body, sizeof body);
    free(convs);
    if (count >= 2) {
        note_post(interrupt, title, body, ref);
        s_summary_note = true;
        return;
    }
    if (s_single_note_ref[0] && strcmp(s_single_note_ref, ref) != 0) {
        os_notify_drop_ref("meshtastic", s_single_note_ref);
    }
    snprintf(s_single_note_ref, sizeof s_single_note_ref, "%s", ref);
    note_post(interrupt, title, body, ref);
}

/* --- waypoint notifications ------------------------------------------------
 *
 * One waypoint that has not been looked at posts its own line and opens its
 * detail; two or more collapse into a single summary that opens the Pins tab --
 * the rule messages follow. Nothing is posted for a waypoint that EXPIRES (the
 * store only ever reports new or changed ones), a muted channel stays silent,
 * and a retraction takes the line down. The titles start with the pushpin so
 * they can never collide with a text notification, which os_notify_update()
 * would otherwise merge on app id and title. */
static char s_wp_note_ref[16];
static bool s_wp_summary;

void svc_mesh_fmt_distance(char *out, size_t cap, uint32_t m)
{
    /* Metres below a kilometre, then one decimal, with the language's own
     * separator: English uses a point, the other five a comma. */
    const char sep = os_i18n_lang() == 0 ? '.' : ',';
    if (m < 1000) {
        snprintf(out, cap, "%u m", (unsigned)m);
    } else if (m < 100000) {
        snprintf(out, cap, "%u%c%u km", (unsigned)(m / 1000), sep, (unsigned)((m % 1000) / 100));
    } else {
        snprintf(out, cap, "%u km", (unsigned)(m / 1000));
    }
}

/* N NE E SE S SW W NW. West is O (oeste, ouest) in four of the six languages
 * and NE/NW/SW/SE become NO/SO in the ones that spell east O or Ost. */
static const char *compass_name(uint16_t deg)
{
    static const int directions[] = {T_COMPASS_N, T_COMPASS_NE, T_COMPASS_E, T_COMPASS_SE, T_COMPASS_S,
        T_COMPASS_SW, T_COMPASS_W, T_COMPASS_NW};
    const char *en = mesh_position_compass8(deg);
    for (int i = 0; i < 8; i++) {
        if (strcmp(en, T_STR[OS_LANG_EN][directions[i]]) == 0) {
            return T(directions[i]);
        }
    }
    return en;
}

bool svc_mesh_fmt_relative(char *out, size_t cap, int32_t lat, int32_t lon)
{
    if (cap) {
        out[0] = '\0';
    }
    int32_t mlat;
    int32_t mlon;
    if (!svc_mesh_own_position(&mlat, &mlon)) {
        return false;
    }
    char dist[24];
    const uint32_t m = mesh_position_distance_m(mlat, mlon, lat, lon);
    svc_mesh_fmt_distance(dist, sizeof dist, m);
    /* Below what a consumer GNSS fix can resolve a bearing is noise. */
    if (m < 20) {
        snprintf(out, cap, "%s", dist);
        return true;
    }
    const uint16_t b = mesh_position_bearing_deg(mlat, mlon, lat, lon);
    snprintf(out, cap, "%s \xC2\xB7 %03u\xC2\xB0 %s", dist, (unsigned)b, compass_name(b));
    return true;
}

static void span_text(char *out, size_t cap, uint32_t s)
{
    if (s < 3600) {
        snprintf(out, cap, "%u min", (unsigned)(s < 60 ? 1 : s / 60));
    } else if (s < 86400) {
        snprintf(out, cap, "%u h", (unsigned)(s / 3600));
    } else {
        snprintf(out, cap, "%u d", (unsigned)(s / 86400));
    }
}

void svc_mesh_fmt_span(char *out, size_t cap, uint32_t s)
{
    span_text(out, cap, s);
}

void svc_mesh_fmt_age(char *out, size_t cap, uint32_t age_s)
{
    char span[16];
    span_text(span, sizeof span, age_s);
    snprintf(out, cap, T(T_AGE), span);
}

void svc_mesh_fmt_expiry(char *out, size_t cap, uint32_t expire_s, uint32_t now_s)
{
    if (expire_s == 0) {
        snprintf(out, cap, "%s", T(T_NO_EXPIRY));
        return;
    }
    if (!mesh_wp_clock_ok(now_s)) {
        snprintf(out, cap, "%s", T(T_NO_EXPIRY));
        return;
    }
    if (expire_s <= now_s) {
        snprintf(out, cap, "%s", T(T_EXPIRED));
        return;
    }
    char span[16];
    span_text(span, sizeof span, expire_s - now_s);
    snprintf(out, cap, T(T_EXPIRES_IN), span);
}

const char *svc_mesh_channel_name(uint8_t slot, char *buf, size_t cap)
{
    if (slot < s_channel_n && s_channels[slot].enabled) {
        const char *name = mesh_channel_effective_name(&s_channels[slot]);
        snprintf(buf, cap, "#%s", name[0] ? name : "?");
    } else {
        snprintf(buf, cap, "Ch %u", (unsigned)slot);
    }
    return buf;
}

static void refresh_wp_notes(bool interrupt)
{
    const uint32_t now = (uint32_t)time(NULL);
    int n = 0;
    mesh_wp_t newest;
    memset(&newest, 0, sizeof newest);
    lock();
    for (int i = 0; i < mesh_wps_count(); i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (!w || !w->unseen || !mesh_wp_active(w, now)) {
            continue;
        }
        const mesh_conv_t conv = {.dm = false, .channel = w->channel};
        if (svc_mesh_alert_muted(&conv)) {
            continue;
        }
        if (n++ == 0) {
            newest = *w;             /* index 0 changed last */
        }
    }
    unlock();

    if (n == 0) {
        if (s_wp_note_ref[0]) {
            os_notify_drop_ref("meshtastic", s_wp_note_ref);
        }
        if (s_wp_summary) {
            os_notify_drop_ref("meshtastic", "wall");
        }
        s_wp_note_ref[0] = '\0';
        s_wp_summary = false;
        return;
    }
    char title[OS_NOTE_TITLE_LEN];
    char body[OS_NOTE_BODY_LEN];
    char ref[16];
    if (n >= 2) {
        snprintf(title, sizeof title, "\xF0\x9F\x93\x8D Waypoints");
        snprintf(body, sizeof body, T(T_NEW_WAYPOINTS), n);
        snprintf(ref, sizeof ref, "wall");
        if (s_wp_note_ref[0]) {
            os_notify_drop_ref("meshtastic", s_wp_note_ref);
            s_wp_note_ref[0] = '\0';
        }
        if (interrupt) {
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, title, body, ref);
        } else {
            os_notify_post_ref_quiet("meshtastic", OS_NOTE_INFO, title, body, ref);
        }
        s_wp_summary = true;
        return;
    }
    const mesh_node_t *from = mesh_nodedb_find(newest.from);
    char who[48];
    char fb[48];
    char dist[24] = "";
    if (from) {
        snprintf(who, sizeof who, "%s", mesh_nodedb_name(from, fb, sizeof fb));
    } else {
        snprintf(who, sizeof who, "!%08x", (unsigned)newest.from);
    }
    int32_t lat;
    int32_t lon;
    if (svc_mesh_own_position(&lat, &lon)) {
        svc_mesh_fmt_distance(dist, sizeof dist, mesh_position_distance_m(lat, lon, newest.lat, newest.lon));
    }
    char ch[48];
    svc_mesh_channel_name(newest.channel, ch, sizeof ch);
    snprintf(title, sizeof title, "\xF0\x9F\x93\x8D %.42s", ch);
    snprintf(
        body, sizeof body, "%s%s%s%s%s", newest.name, dist[0] ? " \xC2\xB7 " : "", dist, " \xC2\xB7 ", who);
    snprintf(ref, sizeof ref, "w%08x", (unsigned)newest.id);
    if (s_wp_summary) {
        os_notify_drop_ref("meshtastic", "wall");
        s_wp_summary = false;
    }
    if (s_wp_note_ref[0] && strcmp(s_wp_note_ref, ref) != 0) {
        os_notify_drop_ref("meshtastic", s_wp_note_ref);
    }
    snprintf(s_wp_note_ref, sizeof s_wp_note_ref, "%s", ref);
    if (interrupt) {
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, title, body, ref);
    } else {
        os_notify_post_ref_quiet("meshtastic", OS_NOTE_INFO, title, body, ref);
    }
}

void svc_mesh_refresh_notifications(void)
{
    refresh_notes(false);
    refresh_wp_notes(false);
}

void svc_mesh_chat_open(uint32_t node)
{
    const mesh_node_t *n = mesh_nodedb_find(node);
    if (n && n->has_chat) {
        return;
    }
    if (mesh_nodedb_set_chat(node, true)) {
        s_dirty = true;
    }
}

void svc_mesh_history_load(void)
{
    if (!board_sd_mounted()) {
        return;
    }
    /* The app may open while the service is restoring. Claim the load without
     * making the UI wait on card I/O; revisions refresh its initial empty view. */
    lock();
    if (s_history_loaded || s_history_loading) {
        unlock();
        return;
    }
    s_history_loading = true;
    unlock();
    /* Old files have no chat marker. Restore the unpruned history first so a
     * silent correspondent keeps their identity and key during migration. */
    if (mesh_nodedb_count() == 0) {
        mesh_nodedb_load(0);
    }
    if (mesh_msgs_count() == 0) {
        mesh_msgs_load(0);
    }
    for (int i = 0; i < mesh_msgs_count(); i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m && m->paging && m->from && m->page_confirmed && m->page_ack_state == MESH_PAGE_ACK_QUEUED) {
            s_page_flush = true;
        }
    }
    /* Protect known correspondents before creating missing ones: otherwise a
     * full legacy table could evict the next chat's key during migration. */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < mesh_msgs_count(); i++) {
            const mesh_hist_t *m = mesh_msgs_at(i);
            if (!m || !m->conv.dm || m->reaction) {
                continue;
            }
            const bool known = mesh_nodedb_find(m->conv.node) != NULL;
            if (known == (pass == 0)) {
                svc_mesh_chat_open(m->conv.node);
            }
        }
    }
    const uint32_t now = (uint32_t)time(NULL);
    if (mesh_wp_clock_ok(now)) {
        const int gone = mesh_nodedb_prune(now, MESH_NODE_STALE_S);
        const int messages = mesh_msgs_prune(now, MESH_MSG_STALE_S);
        if (gone || messages) {
            s_dirty = true;
        }
        s_node_prune_us = esp_timer_get_time();
    }
    lock();
    s_history_loaded = true;
    s_history_loading = false;
    unlock();
}

bool svc_mesh_history_loading(void)
{
    lock();
    const bool loading = s_history_loading;
    unlock();
    return loading;
}

void svc_mesh_nodes_prune(void)
{
    lock();
    const bool loading = s_history_loading;
    unlock();
    if (loading) {
        return;
    }
    const uint32_t now = (uint32_t)time(NULL);
    if (!mesh_wp_clock_ok(now)) {
        return;
    }
    const int gone = mesh_nodedb_prune(now, MESH_NODE_STALE_S);
    if (gone) {
        s_dirty = true;
        ESP_LOGI(TAG, "forgot %d stale node(s); favourites and direct chats kept", gone);
    }
}

static void node_prune_tick(void)
{
    const int64_t now_us = esp_timer_get_time();
    if (s_node_prune_us && now_us - s_node_prune_us < NODE_PRUNE_INTERVAL_US) {
        return;
    }
    if (!mesh_wp_clock_ok((uint32_t)time(NULL))) {
        return;
    }
    svc_mesh_nodes_prune();
    s_node_prune_us = now_us;
}

#ifdef AETHER_SIM
void svc_mesh_test_due_node_prune(void)
{
    s_node_prune_us = 0;
}
#endif

/* --- what arrives off the air --------------------------------------------- */

/* NOTIFICATIONS WAIT UNTIL THE PACKET HAS BEEN HANDLED. The receive handler
 * runs on mesh_rx, whose stack is 6144 bytes, and on_rx_packet() alone takes
 * about 1.7 KB of it. A notice posted from inside it would stack
 * refresh_notes(), os_notify, NVS, the audio cue and printf on top of that
 * frame, which is enough to overflow the task. So the packet handler only
 * records what is due, and on_rx() posts it once that frame is gone -- on the
 * same task and in the same order, so the notices themselves do not change.
 * Only mesh_rx touches these. */
enum {
    NOTE_MSGS = 1,
    NOTE_MSGS_LOUD = 2,
    NOTE_WPS = 4,
    NOTE_WPS_LOUD = 8,
    NOTE_BEACON = 16
};
static uint8_t s_rx_notes;
EXT_RAM_BSS_ATTR static svc_mesh_beacon_t s_rx_beacon_note;

static void defer_notes(bool interrupt)
{
    s_rx_notes |= NOTE_MSGS | (interrupt ? NOTE_MSGS_LOUD : 0);
}
static void defer_wp_notes(bool interrupt)
{
    s_rx_notes |= NOTE_WPS | (interrupt ? NOTE_WPS_LOUD : 0);
}
static void defer_beacon_note(const svc_mesh_beacon_t *e)
{
    s_rx_beacon_note = *e;
    s_rx_notes |= NOTE_BEACON;
}

/* One received packet, as the handlers below see it. */
typedef struct {
    mesh_header_t h;
    mesh_msg_t msg;
    int rssi;
    float snr;
    mesh_rx_t verdict;
    uint32_t now_s;
    int hops;
    bool aead;
    bool verified_signature;
    bool have_signer;
    uint8_t signer_key[32];
} rx_t;

/* What a header alone tells: our own packet relayed back, and a neighbour's
 * hop distance. */
static void rx_header_heard(const mesh_header_t *h, const uint8_t *buf, size_t len)
{
    if (h->from == s_node_num) {
        lock();
        route_rx_ready_locked(h->id);
        mesh_router_echo(&s_router, h, buf + MESH_HEADER_LEN, len - MESH_HEADER_LEN,
            (uint32_t)(esp_timer_get_time() / 1000000LL));
        unlock();
    }
    if (!h->via_mqtt && h->from != s_node_num && h->from != MESH_NODE_BROADCAST && h->from) {
        const int hops = mesh_header_hops_away(h);
        lock();
        mesh_air_policy_heard(&s_air_policy, h->from, (uint8_t)(hops < 0 ? 0 : hops));
        unlock();
    }

    /* The same sixteen bytes, arriving -- comparing the two is what found
     * the relay_node byte. */
    char hex[64];
    for (int i = 0; i < 16 && i < (int)len; i++) {
        snprintf(hex + i * 3, sizeof hex - i * 3, "%02x ", buf[i]);
    }
    ESP_LOGD(TAG, "   RX hdr [%s] from=!%08x ch=%02x hop=%u/%u", hex, (unsigned)h->from, h->channel,
        h->hop_limit, h->hop_start);
}

/* Try the channels we hold keys for. Failing is the NORMAL outcome for
 * traffic on somebody else's channel -- mesh_msg.h says so in as many words
 * -- so it is counted, not complained about.
 *
 * A CHANNEL BYTE OF ZERO MEANS "SEALED TO A PERSON", and it is tried first
 * for the same reason upstream tries it first: no channel hashes to zero,
 * so there is nothing to confuse it with. Only for traffic addressed to
 * us -- a sealed message to somebody else is undecryptable by design, and
 * failing to open it is the correct outcome, not an error.
 *
 * Falls through to the channel path on failure, which is what carries a
 * node that has not learned our key yet. */
static bool rx_open(rx_t *r, const uint8_t *buf, size_t len, uint8_t *scratch, size_t cap)
{
    if (r->h.channel == 0 && r->h.to == s_node_num && s_has_key) {
        uint8_t their_pub[32];
        uint8_t shared[32];
        if (mesh_nodedb_pkc(r->h.from, their_pub) && mesh_pkc_shared(s_pkc_priv, their_pub, shared)) {
            const bool opened = mesh_msg_parse_pkc(buf, len, shared, scratch, cap, &r->msg);
            memset(shared, 0, sizeof shared);
            if (opened) {
                return true;
            }
        }
    }
    return mesh_msg_parse(buf, len, s_channels, s_channel_n, scratch, cap, &r->msg);
}

/* Reject before deduplication, acknowledgements, history or notifications. */
static bool rx_admit(const rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    const bool user_text = d->portnum == MESH_PORT_TEXT_MESSAGE || d->portnum == MESH_PORT_ALERT;
    if (user_text && r->h.to != MESH_NODE_BROADCAST && r->h.to != s_node_num) {
        return false;
    }
    if (d->portnum == MESH_PORT_TEXT_MESSAGE && r->h.to == s_node_num && r->msg.channel >= 0) {
        return false;
    }
    if (d->portnum == MESH_PORT_NODEINFO && d->payload_len) {
        mesh_user_t identity;
        if (!mesh_user_decode(d->payload, d->payload_len, &identity)) {
            return false;
        }
    }
    return true;
}

/* A signed NodeInfo carries its signer's key: it must be the sender's own,
 * and the one we know for them if we know one. */
static bool rx_nodeinfo_signer(rx_t *r)
{
    mesh_user_t identity;
    if (!mesh_user_decode(r->msg.data.payload, r->msg.data.payload_len, &identity) ||
        identity.public_key_len != 32 || mesh_node_id(identity.public_key) != r->h.from ||
        (r->have_signer && memcmp(r->signer_key, identity.public_key, 32) != 0)) {
        return false;
    }
    if (!r->have_signer) {
        memcpy(r->signer_key, identity.public_key, 32);
        r->have_signer = true;
    }
    return true;
}

static bool rx_signature_ok(rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    r->aead = r->msg.channel >= 0 && s_channels[r->msg.channel].use_aead;
    if (r->h.from == s_node_num) {
        memcpy(r->signer_key, s_pkc_pub, 32);
        r->have_signer = s_has_key;
    } else {
        r->have_signer = mesh_nodedb_pkc(r->h.from, r->signer_key);
    }
    if (d->portnum == MESH_PORT_TRACEROUTE || !d->signature_len) {
        return !mesh_signature_required(s_signature_policy, r->aead, r->msg.channel < 0, d->portnum);
    }
    if (d->portnum == MESH_PORT_NODEINFO && !rx_nodeinfo_signer(r)) {
        return false;
    }
    if (!r->have_signer) {
        return !mesh_signature_required(s_signature_policy, r->aead, r->msg.channel < 0, d->portnum);
    }
    if (!mesh_verify(r->signer_key, &r->h, d)) {
        return false;
    }
    r->verified_signature = true;
    return true;
}

/* OUR OWN PACKET, REPEATED BY SOMEBODY. Nothing ever took a message out of
 * MESH_MSG_SENDING, so every message we sent said "sending, attempt 1" for
 * ever -- whether or not it had gone out.
 *
 * A broadcast is never acknowledged in this protocol, so there is no ack to
 * wait for. What there IS, and what means something, is hearing our own
 * packet come back through a relaying neighbour: it left the antenna and at
 * least one node thought it worth repeating. That is what this marks, and
 * it is the strongest claim the air can support.
 *
 * NOT FOR A DIRECT MESSAGE. That one does get a real ack, from the person
 * it was for, and a relay repeating it says nothing about whether they have
 * it: with a stock T-Deck unable to transmit, a relay's echo turned "sending"
 * into "delivered" while the retries went on underneath. Stock clients keep
 * the two apart too -- Android shows an echo as an implicit ack, not as
 * received. So a direct message waits for its ack or runs out of attempts. */
static void rx_echo_ours(const mesh_header_t *h)
{
    if (h->to == MESH_NODE_BROADCAST && mesh_msgs_ack(h->id)) {
        s_dirty = true;
    }
    /* Kept apart from SENT for a waypoint: this is the only evidence a
     * broadcast reached anybody. */
    lock();
    const bool changed = mesh_wps_set_tx(h->id, MESH_WP_TX_REPEATED);
    unlock();
    if (changed) {
        s_dirty = true;
    }
}

/* Link measurements from duplicates still matter, but only after decoding.
 * A header from another channel identifies a transmitter, not a peer we
 * can query; putting it in NodeDB offers a NodeInfo request that the
 * transmitter cannot hear on our channel. */
static void rx_link(const rx_t *r, int agc_step)
{
    const mesh_header_t *h = &r->h;
    lock();
    mesh_router_neighbor(&s_router, h, (uint32_t)(esp_timer_get_time() / 1000000LL));
    if (h->hop_start && r->hops >= 0 && r->hops <= 7 && !h->via_mqtt && h->from != s_node_num) {
        mesh_air_policy_validate_heard(&s_air_policy, h->from, (uint8_t)r->hops);
    }
    unlock();
    if (h->from == s_node_num) {
        return;
    }
    mesh_node_t *heard = mesh_nodedb_heard(h->from, r->now_s, (int16_t)r->rssi, r->snr, r->hops);
    if (!heard) {
        return;
    }
    heard->heard_profile = s_radio_profile;
    heard->heard_frequency_hz = s_radio.freq_hz;
    heard->agc_step = (uint8_t)agc_step;
    if (r->verified_signature) {
        mesh_nodedb_set_pkc(h->from, r->signer_key);
        mesh_nodedb_set_signer(h->from);
    }
}

/* THE ACKNOWLEDGEMENT WE OWE THEM.
 *
 * want_ack has two halves and this service only had one: acks were decoded
 * so our own messages could leave SENDING, and none were ever sent, so
 * every direct message anybody sent US sat unacknowledged on their screen
 * and was retried until they gave up. On a T-Deck that is a message stuck
 * amber for ever.
 *
 * SENT FOR DUPLICATES TOO, deliberately. A duplicate means they did not
 * hear our first ack -- staying quiet because we have seen the content
 * before is exactly how a retry loop never ends. It is the cheapest packet
 * on the mesh and it is the one they are waiting for.
 *
 * Never for a broadcast: want_ack on one asks everybody in earshot to
 * answer at once. Never for a Routing packet: acknowledging an
 * acknowledgement does not terminate. */
static void rx_ack_owed(const rx_t *r)
{
    const mesh_header_t *h = &r->h;
    if (!h->want_ack || h->to != s_node_num || r->msg.data.portnum == MESH_PORT_ROUTING) {
        return;
    }
    txq_item_t a;
    memset(&a, 0, sizeof a);
    a.ack = true;
    a.ack_id = h->id;
    a.trace_reply_hops = mesh_router_reply_hops(h, r->msg.data.has_bitfield, s_hop_limit);
    a.to = h->from;
    a.id = esp_random();
    /* Sealed if theirs was. msg.channel is -1 exactly when the PKC path
     * opened it, and the channel it came in on is the one to answer on. */
    a.ack_pkc = (r->msg.channel < 0);
    a.conv.dm = true;
    a.conv.node = h->from;
    if (!a.ack_pkc && r->msg.channel >= 0) {
        a.conv.dm = false;
        a.conv.channel = (uint8_t)r->msg.channel;
    }
    txq_push(&a);
}
static void page_confirmed_locked(mesh_hist_t *m, uint32_t now_s)
{
    if (!m || m->page_confirmed) {
        return;
    }
    m->page_confirmed = true;
    m->page_confirmed_s = now_s;
    /* The human receipt also proves the page reached this peer. */
    m->state = MESH_MSG_DELIVERED;
    const int pending = pending_find(m->id);
    if (pending >= 0) {
        s_dm_pending[pending].active = false;
    }
    mesh_msgs_changed();
    s_page_flush = s_dirty = true;
}
static void page_received_locked(const rx_t *r, const mesh_paging_packet_t *p, mesh_hist_t *m)
{
    if (!m) {
        const mesh_conv_t conv = {.dm = true, .node = r->h.from};
        const mesh_node_t *peer = mesh_nodedb_find(r->h.from);
        const bool trusted = peer && peer->favourite;
        m = mesh_msgs_add_rx(&conv, r->h.from, p->id, r->now_s, r->hops, p->text);
        if (m) {
            m->paging = true;
            m->page_silenced = !trusted;
            svc_mesh_chat_open(r->h.from);
            s_page_flush = s_dirty = true;
        }
    } else if (m->page_confirmed && m->page_ack_state == MESH_PAGE_ACK_FAILED) {
        /* The existing, explicitly confirmed receipt is safe to retry. */
        m->page_ack_state = MESH_PAGE_ACK_QUEUED;
        mesh_msgs_changed();
        s_page_flush = true;
    }
}
/* Private paging is handled for duplicates too: after a human has confirmed,
 * a repeated page can recover a lost receipt without asking them again.
 * Channel-encrypted and broadcast lookalikes can never ring or confirm.
 * True when the packet was a page, and so needs nothing else. */
static bool rx_paging(const rx_t *r)
{
    if (r->msg.data.portnum != MESH_PAGING_PORT || r->verdict == MESH_RX_OURS) {
        return false;
    }
    mesh_paging_packet_t p;
    if (r->h.to != s_node_num || r->msg.channel >= 0 ||
        !mesh_paging_decode(r->msg.data.payload, r->msg.data.payload_len, &p)) {
        return true;
    }
    lock();
    mesh_hist_t *m = mesh_msgs_page_find(r->h.from, p.id, p.kind == MESH_PAGING_CONFIRM);
    if (p.kind == MESH_PAGING_CONFIRM) {
        page_confirmed_locked(m, r->now_s);
    } else if (p.id == r->h.id) {
        page_received_locked(r, &p, m);
    }
    unlock();
    return true;
}

static void nodeinfo_store(const rx_t *r)
{
    const mesh_header_t *h = &r->h;
    mesh_user_t u;
    const mesh_node_t *known_identity = mesh_nodedb_find(h->from);
    const bool identity_allowed = r->verified_signature || r->aead ||
                                  s_signature_policy == MESH_SIGNATURE_COMPATIBLE || !known_identity ||
                                  !known_identity->xeddsa_signer;
    if (!identity_allowed || !mesh_user_decode(r->msg.data.payload, r->msg.data.payload_len, &u)) {
        return;
    }
    query_received(h, &r->msg.data, -1, true);
    if (u.long_name[0] || u.short_name[0]) {
        mesh_nodedb_set_user(h->from, u.long_name, u.short_name, u.hw_model);
    }
    /* Proto3 omits the default enum value: an actual User without field 7
     * advertises CLIENT (0). An empty NodeInfo request has no User and must
     * not invent a role for its sender. */
    if (u.id[0] || u.long_name[0] || u.short_name[0] || u.hw_model || u.public_key_len || u.has_role) {
        mesh_nodedb_set_role(h->from, u.has_role ? u.role : 0);
        mesh_nodedb_set_messageable(h->from, u.has_is_unmessagable, u.is_unmessagable);
    } else if (u.has_is_unmessagable) {
        mesh_nodedb_set_messageable(h->from, true, u.is_unmessagable);
    }

    /* THE PUBLIC KEY, WHICH WAS DECODED AND THROWN AWAY.
     *
     * mesh_user_decode() reads field 8 and nothing stored it, so every
     * direct message said "we do not know their public key" and fell back
     * to channel encryption -- readable by everyone on the channel. The
     * warning was correct; what was missing was the reason for it to stop
     * appearing. */
    if (u.public_key_len == 32) {
        mesh_nodedb_set_pkc(h->from, u.public_key);
    }
    defer_notes(false);

    /* ANSWERING IS HALF THE MECHANISM. A node that asks who we are and gets
     * nothing back keeps us as "!a0e1c2ca" for ever, and we would be the
     * badly-behaved node on somebody else's screen. Addressed back to the
     * asker rather than broadcast: they are the one who wants it. */
    ESP_LOGD(TAG, "   node !%08x is \"%s\" (%s)", (unsigned)h->from, u.long_name, u.short_name);
}
/* At most one identity reply a minute, and one per peer in twelve hours. */
static bool identity_reply_allowed_locked(uint32_t peer)
{
    const int64_t now = esp_timer_get_time();
    if (s_identity_reply_pending || (s_identity_reply_us && now - s_identity_reply_us < 60000000LL)) {
        return false;
    }
    for (unsigned i = 0; i < 16; i++) {
        if (s_identity_replies[i].peer == peer && now - s_identity_replies[i].sent_us < 43200000000LL) {
            return false;
        }
    }
    return true;
}
/* Official clients request identity with an EMPTY NODEINFO_APP. Answer
 * directed requests even when there is no User to decode; never answer
 * broadcast requests and create a response storm. */
static void nodeinfo_reply(const rx_t *r)
{
    const mesh_header_t *h = &r->h;
    if (!r->msg.data.want_response || !h->id || h->to != s_node_num || !h->from ||
        h->from == MESH_NODE_BROADCAST || h->from == s_node_num) {
        return;
    }
    txq_item_t reply = {0};
    reply.nodeinfo = true;
    reply.to = h->from;
    reply.id = esp_random();
    if (!reply.id) {
        reply.id = 1;
    }
    reply.nodeinfo_reply_id = h->id;
    reply.trace_reply_hops = mesh_router_reply_hops(h, r->msg.data.has_bitfield, s_hop_limit);
    lock();
    if (identity_reply_allowed_locked(h->from) && txq_push_locked(&reply) == SVC_MESH_TX_OK) {
        s_identity_reply_pending = reply.id;
    }
    unlock();
}
static void rx_nodeinfo(const rx_t *r)
{
    nodeinfo_store(r);
    nodeinfo_reply(r);
}

/* A position from a node with a real clock sets ours while we have none. */
static bool position_sets_time(const rx_t *r, const mesh_pos_t *pos)
{
    const mesh_header_t *h = &r->h;
    return pos->time_s && (pos->location_source == 2 || pos->location_source == 3) && r->msg.channel == 0 &&
           r->verdict == MESH_RX_ACCEPT && !h->via_mqtt && h->from && h->from != s_node_num &&
           h->from != MESH_NODE_BROADCAST && (h->to == s_node_num || h->to == MESH_NODE_BROADCAST) &&
           os_time_source() == OS_TIME_NONE;
}
static void position_store(const rx_t *r, const mesh_pos_t *pos)
{
    const mesh_header_t *h = &r->h;
    mesh_nodedb_set_position(h->from, pos->latitude_i, pos->longitude_i, pos->has_altitude, pos->altitude_m);
    query_received(h, &r->msg.data, 0, true);
    if (h->from != s_node_num) {
        const mesh_node_t *n = mesh_nodedb_find(h->from);
        lock();
        mesh_gf_position(h->from, false, n && n->favourite, s_radio_profile, pos->latitude_i,
            pos->longitude_i, pos->precision_bits, pos->time_s, (uint64_t)esp_timer_get_time() / 1000,
            r->now_s);
        unlock();
    }
    ESP_LOGD(TAG, "   pos !%08x %+.5f, %+.5f%s", (unsigned)h->from, pos->latitude_i / 1e7,
        pos->longitude_i / 1e7, pos->has_altitude ? " (with altitude)" : "");
}
static void rx_position(const rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    mesh_pos_t pos = {0};
    if (d->payload_len && !mesh_pos_decode(d->payload, d->payload_len, &pos)) {
        return;
    }
    if (position_sets_time(r, &pos)) {
        lock();
        if (s_configured && !s_mesh_time_candidate) {
            s_mesh_time_candidate = pos.time_s;
            s_mesh_time_heard_us = esp_timer_get_time();
        }
        unlock();
        if (s_kick) {
            xSemaphoreGive(s_kick);
        }
    }
    if (d->want_response && r->h.to == s_node_num && !d->request_id) {
        query_answer(&r->h, &r->msg, SVC_MESH_QUERY_POSITION);
    }
    if (pos.has_latlon && pos.latitude_i >= -900000000 && pos.latitude_i <= 900000000 &&
        pos.longitude_i >= -1800000000 && pos.longitude_i <= 1800000000) {
        position_store(r, &pos);
    }
}

/* One sentence about themselves. Shown where their name is shown; never a
 * notification -- it is not a message to anybody. */
static void rx_status(const rx_t *r)
{
    char st[MESH_STATUS_MAX];
    if (mesh_status_decode(r->msg.data.payload, r->msg.data.payload_len, st)) {
        mesh_nodedb_set_status(r->h.from, st, r->now_s);
        ESP_LOGD(TAG, "   status !%08x: \"%s\"", (unsigned)r->h.from, st);
    }
}

static void rx_telemetry(const rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    if (!mesh_telemetry_decode(d->payload, d->payload_len, &s_rx_telemetry)) {
        return;
    }
    if (d->want_response && r->h.to == s_node_num && !d->request_id) {
        for (int kind = 1; kind < SVC_MESH_QUERY_COUNT; kind++) {
            if (QUERY_VARIANTS[kind] == s_rx_telemetry.variant) {
                query_answer(&r->h, &r->msg, kind);
            }
        }
    }
    const bool empty_request = d->want_response && !d->request_id && !s_rx_telemetry.has_fields;
    const bool has_readings = !empty_request && (s_rx_telemetry.count || s_rx_telemetry.text[0]);
    if (has_readings) {
        lock();
        mesh_telemetry_store(r->h.from, r->now_s, &s_rx_telemetry);
        s_query_revision++;
        unlock();
        query_received(&r->h, d, s_rx_telemetry.variant, true);
    }
    mesh_device_metrics_t metrics;
    mesh_environment_metrics_t env;
    mesh_power_metrics_t power;
    if (mesh_device_metrics_decode(d->payload, d->payload_len, &metrics)) {
        mesh_nodedb_set_metrics(r->h.from, &metrics);
    } else if (mesh_environment_metrics_decode(d->payload, d->payload_len, &env)) {
        mesh_nodedb_set_environment(r->h.from, &env, r->now_s);
    } else if (mesh_power_metrics_decode(d->payload, d->payload_len, &power)) {
        mesh_nodedb_set_power(r->h.from, &power);
    }
}
/* An SNR as a route records it: quarter-dB steps, in a signed byte. */
static int32_t route_snr_q4(float snr)
{
    int32_t q4 = (int32_t)(snr * 4.0f);
    if (q4 < -127) {
        q4 = -127;
    }
    if (q4 > 127) {
        q4 = 127;
    }
    return q4;
}
/* We are an endpoint even though CLIENT_MUTE never relays. Echo the route
 * gathered on the outward trip and its final received SNR; relays will add
 * the return path themselves. */
static void trace_reply(const rx_t *r, mesh_route_t *route)
{
    if (route->snr_towards_count < MESH_ROUTE_MAX_HOPS) {
        route->snr_towards[route->snr_towards_count++] = route_snr_q4(r->snr);
    }
    txq_item_t reply;
    memset(&reply, 0, sizeof reply);
    reply.trace = reply.trace_reply = true;
    reply.to = r->h.from;
    reply.id = esp_random();
    reply.trace_request_id = r->h.id;
    reply.trace_reply_hops = r->h.hop_start > s_hop_limit ? r->h.hop_start : s_hop_limit;
    reply.trace_payload_len = mesh_route_encode(route, reply.trace_payload, sizeof reply.trace_payload);
    if (reply.trace_payload_len > 0 || (route->route_count == 0 && route->snr_towards_count == 0)) {
        txq_push(&reply);
    }
}
static void trace_result(const rx_t *r, mesh_route_t *route)
{
    const uint32_t rid = r->msg.data.request_id;
    lock();
    if (s_trace.state == SVC_MESH_TRACE_WAITING && s_trace.target == r->h.from && s_trace.request_id == rid) {
        if (route->snr_back_count < MESH_ROUTE_MAX_HOPS) {
            route->snr_back[route->snr_back_count++] = route_snr_q4(r->snr);
        }
        s_trace.route = *route;
        s_trace.return_hops = (int8_t)r->hops;
        s_trace.state = SVC_MESH_TRACE_RECEIVED;
        s_trace.revision++;
        ESP_LOGI(TAG, "traceroute reply !%08x for %08x received", (unsigned)r->h.from, (unsigned)rid);
    } else {
        ESP_LOGI(TAG, "unmatched traceroute reply !%08x for %08x (target !%08x, request %08x, state %d)",
            (unsigned)r->h.from, (unsigned)rid, (unsigned)s_trace.target, (unsigned)s_trace.request_id,
            (int)s_trace.state);
    }
    unlock();
}
static void rx_traceroute(const rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    mesh_route_t route;
    if (!mesh_route_decode(d->payload, d->payload_len, &route)) {
        ESP_LOGW(TAG, "invalid traceroute from !%08x, id %08x", (unsigned)r->h.from, (unsigned)d->request_id);
        return;
    }
    query_received(&r->h, d, -1, true);
    if (r->h.to == s_node_num && d->request_id == 0 && d->want_response && r->h.from != s_node_num) {
        trace_reply(r, &route);
    } else if (r->h.to == s_node_num && d->request_id != 0) {
        trace_result(r, &route);
    }
}

static const char *waypoint_rx_label(mesh_wp_rx_t res)
{
    switch (res) {
    case MESH_WP_RX_NEW:
        return "new";
    case MESH_WP_RX_UPDATED:
        return "updated";
    case MESH_WP_RX_DELETED:
        return "retracted";
    case MESH_WP_RX_LOCKED:
        return "REFUSED (locked)";
    case MESH_WP_RX_INVALID:
        return "invalid";
    default:
        return "ignored";
    }
}
/* SHARED WITH US, IN A CHAT. The pin is stored like any other, and the news
 * is the MESSAGE: it lands in that conversation, is counted unread and
 * notifies the way text does. Saying it a second time as a waypoint
 * notification would be one event announced twice, so the pin arrives
 * already seen. A pin we refused (locked to somebody else) still gets its
 * line, linked to nothing rather than to a copy that is not theirs. */
static void waypoint_in_chat(const rx_t *r, const mesh_waypoint_t *w, mesh_wp_rx_t res)
{
    const bool taken = res == MESH_WP_RX_NEW || res == MESH_WP_RX_UPDATED;
    lock();
    const bool held = mesh_wps_find(w->id) != NULL;
    mesh_wps_mark_seen(w->id);
    /* The way back, for an edit: to whoever sent it. Only for the version we
     * actually took from them. */
    if (held && taken) {
        mesh_wps_set_dm(w->id, r->h.from);
    }
    unlock();
    char text[MESH_TEXT_MAX];
    snprintf(text, sizeof text, "\xF0\x9F\x93\x8D %s", w->name);
    const mesh_conv_t conv = {.dm = true, .channel = 0, .node = r->h.from};
    mesh_hist_t *m = mesh_msgs_add_rx_ref(&conv, r->h.from, r->h.id, r->now_s, r->hops, text, 0, false);
    if (m) {
        svc_mesh_chat_open(r->h.from);
    }
    if (m && held && res != MESH_WP_RX_LOCKED) {
        m->wp_id = w->id;
    }
    request_unknown_sender(r->h.from);
    defer_notes(true);
}
static void rx_waypoint(const rx_t *r)
{
    const mesh_header_t *h = &r->h;
    /* Broadcast, or addressed to us. A waypoint addressed to somebody else
     * that we happened to decrypt is not ours to show. */
    if (h->to != MESH_NODE_BROADCAST && h->to != s_node_num) {
        return;
    }
    const bool direct = (h->to == s_node_num);
    mesh_waypoint_t w;
    if (!mesh_waypoint_decode(r->msg.data.payload, r->msg.data.payload_len, &w)) {
        ESP_LOGW(TAG, "invalid waypoint from !%08x", (unsigned)h->from);
        return;
    }
    const uint8_t ch = (uint8_t)(r->msg.channel < 0 ? 0 : r->msg.channel);
    /* The store is written from here, from the radio task and from the UI's
     * send/delete, so all three go through the service lock. */
    lock();
    const mesh_wp_rx_t res = mesh_wps_receive(&w, h->from, s_node_num, ch, r->now_s);
    const bool taken = res == MESH_WP_RX_NEW || res == MESH_WP_RX_UPDATED;
    if (taken) {
        mesh_wps_set_profile(w.id, s_radio_profile);
        char name[24];
        svc_mesh_channel_name(ch, name, sizeof name);
        mesh_wps_set_channel_name(w.id, direct ? "" : name);
    }
    unlock();
    const char *label = waypoint_rx_label(res);
    (void)label; /* ESP_LOGD compiles out in release and simulator builds. */
    ESP_LOGD(TAG, "   waypoint %08x \"%s\" from !%08x%s: %s", (unsigned)w.id, w.name, (unsigned)h->from,
        direct ? " (direct)" : "", label);
    if (direct && res != MESH_WP_RX_INVALID && res != MESH_WP_RX_DELETED && w.expire != 1) {
        waypoint_in_chat(r, &w, res);
    } else if (taken) {
        request_unknown_sender(h->from);
        defer_wp_notes(true);
    } else if (res == MESH_WP_RX_DELETED) {
        defer_wp_notes(false);
    }
}

/* Not NUL-terminated on the wire, and not necessarily printable either --
 * it is bytes until proven otherwise. Cut on a character boundary; the BEL
 * is a signal, not something to draw: taken out, and reported. */
static bool payload_text(const mesh_data_t *d, char text[MESH_TEXT_MAX])
{
    size_t n = d->payload_len;
    if (n >= MESH_TEXT_MAX) {
        n = MESH_TEXT_MAX - 1;
        while (n && (d->payload[n] & 0xc0) == 0x80) {
            n--;
        }
    }
    memcpy(text, d->payload, n);
    text[n] = '\0';
    bool bell = false;
    size_t k = 0;
    for (size_t i = 0; text[i]; i++) {
        if (text[i] == '\a') {
            bell = true;
            continue;
        }
        text[k++] = text[i];
    }
    text[k] = '\0';
    return bell;
}
/* The conversation a text belongs to: the sender's for a direct message,
 * the channel's otherwise. */
static mesh_conv_t rx_conv(const rx_t *r)
{
    const bool dm = (r->h.to != MESH_NODE_BROADCAST);
    return (mesh_conv_t){
        .dm = dm,
        .channel = dm || r->msg.channel < 0 ? 0 : (uint8_t)r->msg.channel,
        .node = dm ? r->h.from : 0,
    };
}
/* ALERT_APP is text on another port, meant for critical alerts: the Android
 * app raises it as a critical notification. A text that carries an ASCII
 * BEL is the other form -- stock nodes ring their alert bell on it -- so
 * both are filed as the same thing: a message marked as an alert, which
 * rings (alert_raise) even when muted. */
static void rx_text(const rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    char text[MESH_TEXT_MAX];
    const bool bell = payload_text(d, text);
    const bool reaction = d->emoji != 0;
    const bool alert = !reaction && (bell || d->portnum == MESH_PORT_ALERT);
    mesh_conv_t conv = rx_conv(r);
    mesh_hist_t *m =
        mesh_msgs_add_rx_ref(&conv, r->h.from, r->h.id, r->now_s, r->hops, text, d->reply_id, reaction);
    if (m && conv.dm && r->h.to == s_node_num) {
        svc_mesh_chat_open(r->h.from);
    }
    if (m && alert) {
        m->alert = true;
        alert_raise(m);
    }
    request_unknown_sender(r->h.from);

    defer_notes(!reaction);
    ESP_LOGD(TAG, "   %s from !%08x%s: \"%s\"", alert ? "alert" : "text", (unsigned)r->h.from,
        conv.dm ? " (direct)" : "", text);
}

/* The slot a beacon is kept in: its own if heard before, else the oldest. */
static int beacon_slot_locked(uint32_t id, bool *fresh)
{
    int oldest = 0;
    *fresh = true;
    for (int i = 0; i < BEACON_SLOTS; i++) {
        if (s_beacons[i].id == id) {
            *fresh = false;
            return i;
        }
        if (s_beacons[i].heard_s < s_beacons[oldest].heard_s) {
            oldest = i;
        }
    }
    return oldest;
}
/* AN INVITATION FROM A NEARBY MESH. Zero-hop and at most hourly, so what
 * arrives was sent by a neighbour. Kept for the app, and announced once --
 * not on every repeat, and not at all when it offers the channel we are
 * already on. Nothing is applied here: the offer is advisory, and joining is
 * a person's decision. */
static void rx_beacon(const rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    mesh_beacon_t b;
    if (!mesh_beacon_decode(d->payload, d->payload_len, &b) || (!b.message[0] && !b.has_channel)) {
        return;
    }
    uint32_t id = 5381u ^ r->h.from;
    for (size_t i = 0; i < d->payload_len; i++) {
        id = id * 33u + d->payload[i];
    }
    if (id == 0) {
        id = 1;
    }
    mesh_beacon_plan_t plan = {0};
    bool fresh;
    lock();
    if (s_beacon_cfg_ok) {
        mesh_beacon_plan(&b, &s_beacon_cfg, &plan);
    }
    svc_mesh_beacon_t *e = &s_beacons[beacon_slot_locked(id, &fresh)];
    e->id = id;
    e->from = r->h.from;
    e->heard_s = r->now_s;
    e->rssi = (int16_t)r->rssi;
    e->snr = r->snr;
    e->beacon = b;
    unlock();
    request_unknown_sender(r->h.from);
    if (fresh && plan.option != MESH_BEACON_JOINED) {
        defer_beacon_note(e);
    }
    ESP_LOGI(TAG, "beacon %08x from !%08x: \"%s\" offer %s (plan %d)", (unsigned)id, (unsigned)r->h.from,
        b.message, b.has_channel ? b.channel.name : "-", (int)plan.option);
}

/* A DETECTION SENSOR: text, from the firmware's DetectionSensorModule --
 * "Motion detected", or "Motion state: 1" as a heartbeat. Filed in its
 * conversation as the apps do, marked so the thread can show it as a
 * sensor's and not a person's. An event notifies like a message, and rings
 * as an alert when the sensor sends a BEL; a heartbeat is stored and nothing
 * more, or a sensor reporting every few minutes would keep the conversation
 * permanently unread. The sender refuses to transmit on the public default
 * channel, so these only ever come over a private one. */
static void rx_sensor(const rx_t *r)
{
    char text[MESH_TEXT_MAX];
    const bool bell = payload_text(&r->msg.data, text);
    const mesh_sensor_t kind = mesh_sensor_classify(text, NULL);
    mesh_conv_t conv = rx_conv(r);
    if (conv.dm && r->h.to != s_node_num) {
        return;
    }
    mesh_hist_t *m = mesh_msgs_add_rx_ref(&conv, r->h.from, r->h.id, r->now_s, r->hops, text, 0, false);
    if (m && conv.dm) {
        svc_mesh_chat_open(r->h.from);
    }
    if (m) {
        m->sensor = (uint8_t)kind;
        if (bell && kind == MESH_SENSOR_EVENT) {
            m->alert = true;
            alert_raise(m);
        }
    }
    request_unknown_sender(r->h.from);
    defer_notes(kind == MESH_SENSOR_EVENT);
    ESP_LOGD(TAG, "   sensor %s from !%08x: \"%s\"", kind == MESH_SENSOR_STATE ? "state" : "event",
        (unsigned)r->h.from, text);
}
static void query_refused(uint32_t rid, uint32_t from, uint32_t err)
{
    lock();
    for (int k = 0; k < SVC_MESH_QUERY_COUNT; k++) {
        if (s_queries[k].state == SVC_MESH_QUERY_WAITING && s_queries[k].request_id == rid &&
            s_queries[k].target == from) {
            s_queries[k].state = SVC_MESH_QUERY_FAILED;
            s_queries[k].routing_error = err;
            s_queries[k].revision = ++s_query_revision;
        }
    }
    unlock();
}
/* The direct message we sent with this id, if it is still in the history. */
static const mesh_hist_t *sent_dm(uint32_t rid)
{
    for (int mi = 0; mi < mesh_msgs_count(); mi++) {
        const mesh_hist_t *m = mesh_msgs_at(mi);
        if (m && !m->from && m->id == rid && m->conv.dm) {
            return m;
        }
    }
    return NULL;
}
/* 2.8.2 proofs are advisory: keep transport compatibility while recording
 * only a valid proof as verified delivery. */
static void ack_proof(const rx_t *r, uint32_t rid, uint32_t peer, const mesh_hist_t *sent)
{
    uint8_t peer_key[32];
    uint8_t shared[32];
    const bool have_key =
        s_has_key && mesh_nodedb_pkc(peer, peer_key) && mesh_pkc_shared(s_pkc_priv, peer_key, shared);
    const mesh_ack_proof_t proof = mesh_ack_verify(
        have_key ? shared : NULL, r->h.from, r->h.to, rid, r->msg.data.payload, r->msg.data.payload_len);
    memset(shared, 0, sizeof shared);
    if (sent && mesh_msgs_set_ack_proof(rid, proof)) {
        s_dirty = true;
    }
}
static bool page_sent(uint32_t rid)
{
    for (int i = 0; i < mesh_msgs_count(); i++) {
        const mesh_hist_t *candidate = mesh_msgs_at(i);
        if (candidate && candidate->paging && !candidate->from && candidate->id == rid) {
            return true;
        }
    }
    return false;
}
/* The message settled by an acknowledgement or a refusal. A refusal is
 * information the sender is owed. Leaving it in SENDING until the retries
 * run out would show a spinner for a message the mesh has already given up
 * on. */
static void delivery_settle(uint32_t rid, uint32_t from, uint32_t err)
{
    if (err == 0) {
        if (mesh_msgs_ack(rid)) {
            pending_finish(rid);
            s_dirty = true;
        }
        ESP_LOGI(TAG, "ack for %08x from !%08x", (unsigned)rid, (unsigned)from);
    } else {
        if (mesh_msgs_nak(rid)) {
            pending_finish(rid);
            s_dirty = true;
        }
        ESP_LOGW(TAG, "delivery failed for %08x, routing error %lu", (unsigned)rid, (unsigned long)err);
    }
}
/* THE OTHER HALF OF want_ack, AND THE REASON A DIRECT MESSAGE NEVER STOPPED
 * SAYING "SENDING".
 *
 * tx_one() clears a broadcast the moment the radio reports TX_DONE, because
 * nobody acknowledges a broadcast and that is the most that can honestly be
 * claimed about one. A direct message asks for an acknowledgement, so it was
 * deliberately left in MESH_MSG_SENDING until one arrived -- and nothing here
 * ever looked for one. The spinner was correct about our knowledge and wrong
 * about the message.
 *
 * The acknowledgement is a Routing packet addressed back to us whose
 * Data.request_id is the id we sent. Not the packet id: that one is the
 * ack's own. */
static void rx_routing(const rx_t *r)
{
    const mesh_data_t *d = &r->msg.data;
    if (r->h.to != s_node_num) {
        return; /* somebody else's delivery */
    }
    uint32_t err = 0;
    if (!mesh_routing_decode(d->payload, d->payload_len, &err)) {
        return;
    }
    const uint32_t rid = d->request_id;
    if (rid == 0) {
        return;
    }
    if (!err) {
        query_received(&r->h, d, -1, true);
    } else {
        query_refused(rid, r->h.from, err);
    }

    const mesh_hist_t *sent = sent_dm(rid);
    const int pending_ack = pending_find(rid);
    uint32_t expected_peer = sent ? sent->conv.node : 0;
    if (!expected_peer && pending_ack >= 0) {
        expected_peer = s_dm_pending[pending_ack].item.conv.node;
    }
    if (expected_peer && pending_ack >= 0 && r->h.from == expected_peer) {
        ack_proof(r, rid, expected_peer, sent);
    }

    /* A routing ACK can settle transport only. A sealed receipt for our
     * human-confirmation packet is matched to the exact peer as well. */
    if (r->msg.channel < 0 && mesh_msgs_page_ack(r->h.from, rid, err == 0)) {
        pending_finish(rid);
        s_page_flush = s_dirty = true;
    }
    const mesh_hist_t *page = mesh_msgs_page_find(r->h.from, rid, true);
    if (page_sent(rid) && (!page || r->msg.channel >= 0)) {
        return;
    }

    lock();
    if (s_trace.state == SVC_MESH_TRACE_WAITING && s_trace.request_id == rid && err) {
        s_trace.state = SVC_MESH_TRACE_FAILED;
        s_trace.routing_error = err;
        s_trace.revision++;
    }
    unlock();

    if (expected_peer && r->h.from != expected_peer) {
        return;
    }
    delivery_settle(rid, r->h.from, err);
}

static void rx_content(const rx_t *r)
{
    switch (r->msg.data.portnum) {
    case MESH_PORT_NODEINFO:
        rx_nodeinfo(r);
        break;
    case MESH_PORT_POSITION:
        rx_position(r);
        break;
    case MESH_PORT_NODE_STATUS:
        rx_status(r);
        break;
    case MESH_PORT_TELEMETRY:
        rx_telemetry(r);
        break;
    case MESH_PORT_TRACEROUTE:
        rx_traceroute(r);
        break;
    case MESH_PORT_WAYPOINT:
        rx_waypoint(r);
        break;
    case MESH_PORT_ALERT:
    case MESH_PORT_TEXT_MESSAGE:
        rx_text(r);
        break;
    case MESH_PORT_MESH_BEACON:
        rx_beacon(r);
        break;
    case MESH_PORT_DETECTION_SENSOR:
        rx_sensor(r);
        break;
    case MESH_PORT_ROUTING:
        rx_routing(r);
        break;
    default:
        ESP_LOGD(TAG, "   port %lu, %ub payload, slot %d", (unsigned long)r->msg.data.portnum,
            (unsigned)r->msg.data.payload_len, r->msg.channel);
        break;
    }
}

static void __attribute__((noinline)) on_rx_packet(
    const uint8_t *buf, size_t len, int rssi, float snr, int agc_step, void *user)
{
    if (discovery_receive(buf, len, rssi, snr)) {
        return;
    }
    (void)user;
    if (!s_configured) {
        return;
    }
    rx_t r;
    memset(&r, 0, sizeof r);
    r.rssi = rssi;
    r.snr = snr;

    s_last_rssi_v = rssi;
    s_last_snr_v = snr;
    s_last_heard_v = esp_timer_get_time();

    /* A packet the radio decoded cleanly can still be somebody else's network,
     * or our own coding rate being wrong. Counted apart rather than dropped
     * quietly: the two counts side by side are the first real diagnostic this
     * radio has ever been able to offer. */
    if (!mesh_header_unpack(buf, len, &r.h)) {
        s_malformed++;
        return;
    }
    s_heard++;
    rx_header_heard(&r.h, buf, len);

    /* ONE DEBUG LINE PER PACKET, off the wire, so the decode can be checked
     * against what is actually flying rather than against a counter. At
     * ESP_LOGD it compiles out of a normal build entirely, so a busy mesh
     * costs nothing. It runs on the PHY's receive task, never on the LVGL one.
     * The user-facing readout is the live rows in Settings > Meshtastic. */
    static const char *const VERDICT[] = {"dup", "ours", "accept"};
    (void)VERDICT; /* ESP_LOGD compiles out in release and simulator builds. */

    uint8_t scratch[MESH_MAX_PAYLOAD_LEN];
    if (!rx_open(&r, buf, len, scratch, sizeof scratch) || !rx_admit(&r) || !rx_signature_ok(&r)) {
        return;
    }
    s_decoded++;

    /* This handheld records packets it has seen but never relays them. */
    lock();
    r.verdict = mesh_router_rx(&s_router, &r.h);
    unlock();
    if (r.verdict == MESH_RX_OURS) {
        rx_echo_ours(&r.h);
    }

    /* LOGD, AND WORTH KNOWING WHY NOTHING PRINTS: CONFIG_LOG_MAXIMUM_LEVEL is
     * 3, so this is compiled out entirely rather than merely filtered. An
     * empty log is a fact about the build and not about the radio -- which
     * cost a wrong conclusion once already. */
    ESP_LOGD(TAG,
        "rx !%08x -> !%08x id %08x ch %02x hop %u/%u%s%s  %ub  "
        "%d dBm SNR %.1f  %s  DECRYPTED",
        (unsigned)r.h.from, (unsigned)r.h.to, (unsigned)r.h.id, r.h.channel, r.h.hop_limit, r.h.hop_start,
        r.h.want_ack ? " ack" : "", r.h.via_mqtt ? " mqtt" : "", (unsigned)(len - MESH_HEADER_LEN), rssi,
        (double)snr, r.verdict <= MESH_RX_ACCEPT ? VERDICT[r.verdict] : "?");
    r.now_s = (uint32_t)time(NULL);
    r.hops = mesh_header_hops_away(&r.h);
    rx_link(&r, agc_step);
    rx_ack_owed(&r);
    if (rx_paging(&r)) {
        return;
    }

    /* OURS is an echo of something we sent: evidence that it was repeated, handled
     * above, and never content -- processing it would file our own message as
     * one we received. */
    if (r.verdict != MESH_RX_DUPLICATE && r.verdict != MESH_RX_OURS) {
        rx_content(&r);
        if (r.verified_signature) {
            mesh_msgs_set_signature(r.h.from, r.h.id);
        }
        s_dirty = true;
    }
}

static void on_rx(const uint8_t *buf, size_t len, int rssi, float snr, int agc_step, void *user)
{
    on_rx_packet(buf, len, rssi, snr, agc_step, user);
    const uint8_t due = s_rx_notes;
    s_rx_notes = 0;
    if (due & NOTE_MSGS) {
        refresh_notes(due & NOTE_MSGS_LOUD);
    }
    if (due & NOTE_WPS) {
        refresh_wp_notes(due & NOTE_WPS_LOUD);
    }
    if (due & NOTE_BEACON) {
        beacon_note(&s_rx_beacon_note);
    }
}

/* --- tuning --------------------------------------------------------------- */

/* Resolve what Settings holds into what the radio is told. Returns false when
 * the configuration names a preset that no longer exists, which is a state a
 * firmware update can produce and which must not silently become LongFast. */
static bool build_radio_cfg(void)
{
    EXT_RAM_BSS_ATTR static mesh_config_t cfg;
    if (!mesh_config_load(&cfg)) {
        mesh_config_defaults(&cfg, 0);
    }
    if (!mesh_config_ensure_identity(&cfg)) {
        ESP_LOGW(TAG, "could not save the public-key mesh identity");
        return false;
    }

    const mesh_preset_t *p = mesh_preset_by_name(cfg.preset);
    if (!p) {
        ESP_LOGW(TAG, "unknown preset '%s'", cfg.preset);
        return false;
    }

    /* The same resolver Settings uses, including an explicit frequency from a
     * replacement QR. Zero means the configuration cannot be tuned safely. */
    s_radio.freq_hz = mesh_config_frequency_hz(&cfg);
    if (!s_radio.freq_hz) {
        ESP_LOGW(TAG, "invalid frequency for preset '%s'", cfg.preset);
        return false;
    }
    s_radio.region = cfg.region ? cfg.region : MESH_REGION_EU_868;
    s_radio.bandwidth_hz = mesh_config_bandwidth_hz(&cfg);
    s_radio.spread_factor = mesh_config_spread_factor(&cfg);
    s_radio.coding_rate = mesh_config_coding_rate(&cfg);
    s_radio.preamble_len = s_radio.region == MESH_REGION_LORA_24 ? 12 : MESH_PREAMBLE;
    s_radio.sync_word = MESH_SYNC_WORD;
    s_radio.boosted_rx_gain = true;
    s_radio.tx_power_dbm = board_lora_max_power_dbm_for_frequency(s_radio.freq_hz);
    snprintf(s_preset, sizeof s_preset, "%s", cfg.community_profile[0] ? cfg.community_profile : p->name);
    s_radio_profile = mesh_config_profile_id(&cfg);
    lock();
    s_online_nodes = 0;
    s_air_tick_us = 0;
    unlock();
    s_congestion_control = cfg.congestion_control;
    s_adaptive_hops = cfg.adaptive_hops;
    mesh_phy()->congestion_control(cfg.congestion_control);

    /* Keys and hashes derived before the copy: the preset name is what an empty
     * channel name hashes as, so it has to reach every channel first. The
     * preset_name pointer is into the static preset table, so it survives. */
    mesh_config_reprepare(&cfg);
    lock();
    s_beacon_cfg = cfg;
    s_beacon_cfg_ok = true;
    unlock();
    s_channel_n = MESH_CHANNEL_SLOTS;
    int enabled_channels = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        s_channels[i] = cfg.channels[i];
        if (cfg.channels[i].enabled) {
            enabled_channels++;
        }
    }
    ESP_LOGI(TAG, "%d channel(s) with keys", enabled_channels);

    /* RFC 7748 KNOWN-ANSWER TEST, KEPT, AND SILENT UNLESS IT FAILS.
     *
     * A round trip against ourselves proves nothing here -- both ends would
     * make the same mistake and agree perfectly. X25519 mixes byte orders
     * between mbedtls and the wire, and getting that wrong yields a shared
     * secret that is self-consistent and useless against anybody else -- which
     * is exactly the failure this had, in both directions, for a whole
     * afternoon. Pinned to the standard's own numbers instead. One scalar
     * multiplication per boot, and nothing on the console unless the answer
     * ever stops matching. */
    {
        static const uint8_t A_PRIV[32] = {0x77, 0x07, 0x6d, 0x0a, 0x73, 0x18, 0xa5, 0x7d, 0x3c, 0x16, 0xc1,
            0x72, 0x51, 0xb2, 0x66, 0x45, 0xdf, 0x4c, 0x2f, 0x87, 0xeb, 0xc0, 0x99, 0x2a, 0xb1, 0x77, 0xfb,
            0xa5, 0x1d, 0xb9, 0x2c, 0x2a};
        static const uint8_t A_PUB[32] = {0x85, 0x20, 0xf0, 0x09, 0x89, 0x30, 0xa7, 0x54, 0x74, 0x8b, 0x7d,
            0xdc, 0xb4, 0x3e, 0xf7, 0x5a, 0x0d, 0xbf, 0x3a, 0x0d, 0x26, 0x38, 0x1a, 0xf4, 0xeb, 0xa4, 0xa9,
            0x8e, 0xaa, 0x9b, 0x4e, 0x6a};
        uint8_t got[32];
        const bool ok = mesh_pkc_public(A_PRIV, got) && memcmp(got, A_PUB, 32) == 0;
        if (!ok) {
            ESP_LOGE(TAG, "X25519 fails RFC 7748 — direct messages will not work");
        }
    }

    s_has_key = cfg.has_pkc_key && mesh_pkc_public(cfg.pkc_private, s_pkc_pub);
    if (s_has_key) {
        memcpy(s_pkc_priv, cfg.pkc_private, 32);
    } else {
        memset(s_pkc_priv, 0, sizeof s_pkc_priv);
    }

    s_node_num = cfg.node_num;
    s_hop_limit = cfg.hop_limit;
    s_signature_policy = (mesh_signature_policy_t)cfg.signature_policy;
    svc_mesh_telemetry_configure(&cfg);
    svc_mesh_beacon_configure(&cfg);
    s_position_enabled = cfg.position_enabled;
    s_position_channel = mesh_config_position_channel(&cfg);
    s_position_precision =
        s_position_channel >= 0 ? mesh_config_position_precision(&cfg, s_position_channel) : 0;
    s_position_when = (mesh_pos_when_t){
        .smart = cfg.position_smart,
        .min_distance_m = cfg.position_min_distance_m,
        .min_interval_s = cfg.position_min_interval_s,
        .max_interval_s = cfg.position_interval_s,
    };
    snprintf(s_long_name, sizeof s_long_name, "%s", cfg.long_name);
    snprintf(s_short_name, sizeof s_short_name, "%s", cfg.short_name);
    lock();
    snprintf(s_status, sizeof s_status, "%s", cfg.status);
    unlock();
    lock();
    mesh_router_init(&s_router, cfg.node_num);
    mesh_telemetry_clear();
    s_query_revision++;
    unlock();
    history_begin(&cfg);

    /* What we already knew, so a reboot does not empty the node list. */
    svc_mesh_history_load();
    svc_mesh_waypoints_load();
    if (cfg.previous_node_num) {
        bool changed = false;
        for (int i = 0; i < mesh_wps_count(); i++) {
            mesh_wp_t *w = mesh_wps_at(i);
            if (w && !w->from && w->locked_to == cfg.previous_node_num) {
                w->locked_to = cfg.node_num;
                changed = true;
            }
        }
        if (changed && !mesh_wps_save()) {
            ESP_LOGW(TAG, "could not save migrated waypoint ownership");
            return false;
        }
    }
    return true;
}

static void radio_down(void)
{
    lock();
    s_identity_reply_pending = 0;
    unlock();
    if (!s_configured) {
        return;
    }
    history_before_down();
    s_configured = false;
    if (s_position_gnss_held) {
        svc_gnss_release();
        s_position_gnss_held = false;
    }
    s_position_queued = false;
    lock();
    s_mesh_time_candidate = 0;
    mesh_gf_suspend(false);
    beacon_down_locked();
    s_telemetry.revision++;
    s_query_answer_count = 0;
    s_query_answer_head = 0;
    for (int k = 0; k < SVC_MESH_QUERY_COUNT; k++) {
        if (s_queries[k].state == SVC_MESH_QUERY_QUEUED || s_queries[k].state == SVC_MESH_QUERY_WAITING) {
            s_queries[k].state = SVC_MESH_QUERY_FAILED;
        }
        s_queries[k].revision = ++s_query_revision;
        s_query_deadline[k] = 0;
    }
    s_telemetry.queued[0] = s_telemetry.queued[1] = false;
    unlock();
    s_status_queued = false;
    mesh_phy()->cancel();
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        if (s_flight[i].token) {
            mesh_access_job_t outcome;
            if (mesh_phy()->result(s_flight[i].token, &outcome, true) && s_flight[i].item.beacon) {
                beacon_finished(&s_flight[i].item, false, outcome.transmitted);
            }
            s_flight[i].token = 0;
        }
    }
    mesh_phy()->set_rx_handler(NULL, NULL);
    board_lora_stop();
    s_radio_name = "none";
    lock();
    while (s_txq_count > 0) {
        const txq_item_t *it = &s_txq[s_txq_head];
        if (!it->ack && !it->nodeinfo && !it->trace && !it->telemetry && !it->beacon && !it->status &&
            !(it->waypoint && !it->conv.dm) && mesh_msgs_nak(it->id)) {
            s_dirty = true;
        }
        s_txq_head = (s_txq_head + 1) % TXQ_SLOTS;
        s_txq_count--;
    }
    for (int i = 0; i < DM_PENDING_SLOTS; i++) {
        if (s_dm_pending[i].active && mesh_msgs_nak(s_dm_pending[i].item.id)) {
            s_dirty = true;
        }
        s_dm_pending[i].active = false;
        if (mesh_msgs_page_ack(s_dm_pending[i].item.conv.node, s_dm_pending[i].item.id, false)) {
            s_page_flush = true;
        }
    }
    if (s_trace.state == SVC_MESH_TRACE_QUEUED || s_trace.state == SVC_MESH_TRACE_WAITING) {
        s_trace.state = SVC_MESH_TRACE_FAILED;
        s_trace.revision++;
    }
    /* Waypoints still waiting for the air did not leave. */
    if (mesh_wps_fail_queued()) {
        s_dirty = true;
    }
    unlock();
    ESP_LOGI(TAG, "radio off");
}

static bool radio_up(void)
{
    if (!build_radio_cfg()) {
        return false;
    }

    mesh_phy()->set_rx_handler(on_rx, NULL);
    if (!mesh_phy()->configure(&s_radio)) {
        ESP_LOGW(TAG, "radio would not configure");
        return false;
    }
    s_configured = true;
    /* Named from what came up rather than from the schematic: V1 is sold
     * with either an SX1262 or an LR2021 on the same footprint. */
    switch (board_lora_kind()) {
    case BOARD_LORA_LR2021:
        s_radio_name = "LR2021";
        break;
    default:
        s_radio_name = "SX1262";
        break;
    }

    /* THE ANTENNA IS LEFT AS IT IS. Which one the radio uses is a session
     * choice made in Settings › Antennas and shared with every app on this
     * radio, so switching Meshtastic off and on keeps it. The safety rule --
     * every boot lands on the internal antenna, never on a remembered external
     * one -- belongs to the board (board.h, THE SKY13453 SELECTS AN ANTENNA). */

    /* ANNOUNCE WHEN LISTENING STARTS.
     *
     * An earlier tranche kept every transmission behind a tap, on the argument
     * that the person holding the device decides when it first speaks. Asked
     * for and overruled, and the reasoning holds: a mesh node that never says
     * who it is stays "!a0e1c2ca" on everybody else's screen for ever, and one
     * NodeInfo after enabling or retuning shares our current identity.
     *
     * Still gated on the mesh radio being switched on -- this only runs at all
     * once should_run() says so -- so a device with Meshtastic off is silent. */
    s_nodeinfo_next_us = 0;
    s_nodeinfo_queued = false;
    s_position_ever_sent = false;
    s_position_retry_after_us = 0;
    lock();
    telemetry_reschedule_locked(esp_timer_get_time());
    unlock();
    s_status_next_us = esp_timer_get_time() + STATUS_FIRST_US;

    /* The stack high-water mark is not reported here: the deepest call this
     * task makes is a direct message being sealed (an X25519 exchange), so
     * tx_one() reports it where it is true. */
    ESP_LOGI(TAG, "listening: %s, %lu Hz, BW %lu, SF%u, CR4/%u", s_preset, (unsigned long)s_radio.freq_hz,
        (unsigned long)s_radio.bandwidth_hz, s_radio.spread_factor, s_radio.coding_rate);
    return true;
}

/* --- transmitting --------------------------------------------------------- */

/* The channel a conversation belongs to. A direct message still rides a
 * channel -- Meshtastic has no separate DM path in v1, the addressing is in the
 * header -- so both cases resolve to a channel we hold a key for. */
static const mesh_channel_t *conv_channel(const mesh_conv_t *conv)
{
    if (s_channel_n == 0) {
        return NULL;
    }
    if (conv->dm) {
        return s_channels[0].enabled ? &s_channels[0] : NULL;
    }
    const int slot = conv->channel;
    if (slot < 0 || (size_t)slot >= s_channel_n) {
        return NULL;
    }
    return s_channels[slot].enabled ? &s_channels[slot] : NULL;
}

static bool peer_declines(const txq_item_t *it)
{
    return it->conv.dm && !it->ack && !it->nodeinfo && !it->trace && !it->query && !it->page_ack &&
           !mesh_nodedb_messageable(it->conv.node);
}

static void tx_failed(const txq_item_t *it)
{
    if (it->nodeinfo_reply_id) {
        lock();
        if (s_identity_reply_pending == it->id) {
            s_identity_reply_pending = 0;
        }
        unlock();
    }
    if (it->beacon) {
        beacon_finished(it, false, false);
        return;
    }
    if (it->query) {
        query_finished(it, false);
        return;
    }
    if (it->trace && !it->trace_reply) {
        lock();
        if (s_trace.request_id == it->id && s_trace.state == SVC_MESH_TRACE_QUEUED) {
            s_trace.state = SVC_MESH_TRACE_FAILED;
            s_trace.revision++;
        }
        unlock();
    }
    if (it->nodeinfo && it->automatic) {
        s_nodeinfo_queued = false;
        s_nodeinfo_next_us = esp_timer_get_time() + TELEMETRY_RETRY_US;
    }
    if (it->page_ack && mesh_msgs_page_ack(it->conv.node, it->id, false)) {
        s_page_flush = true;
    }
    if (it->status) {
        s_status_queued = false;
        s_status_next_us = esp_timer_get_time() + STATUS_RETRY_US;
        return;
    }
    if (it->telemetry) {
        telemetry_finished(it, false);
        return;
    }
    if (it->position) {
        s_position_queued = false;
        s_position_retry_after_us = esp_timer_get_time() + POSITION_RETRY_US;
    }
    if (it->conv.dm && !it->ack && !it->nodeinfo && !it->trace && !it->telemetry && !it->query) {
        lock();
        const int i = pending_find(it->id);
        if (i >= 0) {
            s_dm_pending[i].active = false;
        }
        unlock();
    }
    if (it->waypoint && !it->conv.dm) {
        lock();
        const bool changed = mesh_wps_set_tx(it->id, MESH_WP_TX_FAILED);
        unlock();
        if (changed) {
            s_dirty = true;
        }
        return;
    }
    if (!it->ack && !it->nodeinfo && !it->trace && !it->position && !it->telemetry && mesh_msgs_nak(it->id)) {
        s_dirty = true;
    }
}

/* Serialize one queued item. Runs on the mesh task, never on the UI. */
typedef enum {
    TX_GO,
    TX_DROP,
    TX_FAIL
} tx_gate_t;
static bool own_query_current(const txq_item_t *it)
{
    lock();
    const bool current = s_queries[it->query_kind].request_id == it->id &&
                         s_queries[it->query_kind].state == SVC_MESH_QUERY_QUEUED;
    unlock();
    return current;
}
static bool telemetry_current(const txq_item_t *it)
{
    lock();
    const bool current = s_telemetry.enabled && it->telemetry_revision == s_telemetry.revision;
    unlock();
    return current;
}
static bool own_trace(const txq_item_t *it)
{
    return it->trace && !it->trace_reply;
}
/* Whether a queued item is still worth sending: what it answers or announces
 * may have changed while it waited. */
static tx_gate_t tx_gate(const txq_item_t *it)
{
    if (peer_declines(it)) {
        return TX_FAIL;
    }
    if (it->beacon) {
        lock();
        const bool current = beacon_current_locked(it);
        unlock();
        if (!current) {
            return TX_DROP;
        }
    }
    if (it->query && !(it->query_reply ? query_reply_allowed(it) : own_query_current(it))) {
        return TX_DROP;
    }
    if (it->telemetry && !telemetry_current(it)) {
        return TX_DROP;
    }
    if (it->position && !position_item_allowed(it)) {
        return TX_FAIL;
    }
    if (it->retry) {
        lock();
        const bool active = pending_find(it->id) >= 0;
        unlock();
        if (!active) {
            return TX_DROP; /* An ACK arrived while this retry was queued. */
        }
    }
    if (own_trace(it)) {
        lock();
        const bool current = s_trace.state == SVC_MESH_TRACE_QUEUED && s_trace.request_id == it->id &&
                             s_trace.target == it->to;
        unlock();
        if (!current) {
            return TX_DROP;
        }
    }
    return TX_GO;
}
/* Our traceroute failed before it reached the air. */
static void trace_unsent(const txq_item_t *it, bool only_queued)
{
    if (!own_trace(it)) {
        return;
    }
    lock();
    if ((!only_queued || s_trace.state == SVC_MESH_TRACE_QUEUED) && s_trace.request_id == it->id) {
        s_trace.state = SVC_MESH_TRACE_FAILED;
        s_trace.revision++;
    }
    unlock();
}
static void tx_header(const txq_item_t *it, const mesh_channel_t *ch, mesh_header_t *h)
{
    memset(h, 0, sizeof *h);
    h->from = s_node_num;
    h->id = it->id;
    h->channel = ch->hash;

    lock();
    h->hop_limit = s_hop_limit;
    if (it->automatic && (it->position || it->telemetry || it->nodeinfo)) {
        h->hop_limit = mesh_air_policy_hops(&s_air_policy, s_hop_limit, s_adaptive_hops);
    }
    unlock();
    if (it->beacon) {
        h->hop_limit = 0;
    }
    if ((it->trace_reply || it->query_reply || it->ack || (it->nodeinfo && it->nodeinfo_reply_id)) &&
        it->trace_reply_hops <= MESH_HOP_MAX) {
        h->hop_limit = it->trace_reply_hops;
    }
    h->hop_start = h->hop_limit;

    /* RELAY_NODE: THE ONE BYTE OURS DID NOT SET.
     *
     * Comparing sixteen transmitted header bytes against three captured off the
     * air, everything matched -- broadcast address, channel hash 0x20, the
     * flags byte decoding to the right hop counts -- except byte 15. Every real
     * packet carried a non-zero value there and every one of ours carried zero.
     *
     * It is the low byte of whoever put this hop on the air, which for a packet
     * we originate is ours. Zero means "unset", and a stock node reading that
     * has nothing to route by. This is the only difference between our packets
     * and the mesh's, so it is the first thing to correct -- whether it is the
     * whole reason the T-Deck stayed silent is a question the next test
     * answers, not this comment. */
    h->relay_node = (uint8_t)(s_node_num & 0xFFu);
}
/* A retry goes out as the frame first built for it, byte for byte. */
static size_t tx_cached_frame(const txq_item_t *it, mesh_header_t *h, uint8_t *frame)
{
    size_t n = 0;
    lock();
    const int pending = pending_find(it->id);
    if (pending >= 0 && s_dm_pending[pending].frame_len) {
        n = s_dm_pending[pending].frame_len;
        memcpy(frame, s_dm_pending[pending].frame, n);
        *h = s_dm_pending[pending].header;
    }
    unlock();
    return n;
}
static bool data_paging(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d, uint8_t *payload)
{
    mesh_paging_packet_t p = {
        .kind = it->page_ack ? MESH_PAGING_CONFIRM : MESH_PAGING_PAGE, .id = it->page_id};
    if (!it->page_ack) {
        const size_t text_len = strlen(it->text);
        if (text_len >= sizeof p.text) {
            return false;
        }
        memcpy(p.text, it->text, text_len + 1);
    }
    d->portnum = MESH_PAGING_PORT;
    d->payload_len = mesh_paging_encode(&p, payload, MESH_MAX_PAYLOAD_LEN);
    if (!d->payload_len) {
        return false;
    }
    d->payload = payload;
    h->to = it->conv.node;
    h->want_ack = true;
    return true;
}
/* A broadcast on the primary channel, never acknowledged: what the firmware
 * sends, so a stock node files it the same way. */
static bool data_status(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d, uint8_t *payload)
{
    d->portnum = MESH_PORT_NODE_STATUS;
    size_t len = 0;
    if (!mesh_status_encode(it->text, payload, MESH_MAX_PAYLOAD_LEN, &len)) {
        return false;
    }
    d->payload = len ? payload : NULL;
    d->payload_len = len;
    h->to = MESH_NODE_BROADCAST;
    return true;
}
static bool data_telemetry(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d, uint8_t *payload)
{
    d->portnum = MESH_PORT_TELEMETRY;
    const uint32_t wall_s = (uint32_t)time(NULL);
    const uint32_t valid_time = wall_s > 1700000000u ? wall_s : 0;
    const size_t len =
        it->telemetry_power
            ? mesh_power_metrics_encode(&it->power_metrics, valid_time, payload, MESH_MAX_PAYLOAD_LEN)
            : mesh_device_metrics_encode(&it->metrics, valid_time, payload, MESH_MAX_PAYLOAD_LEN);
    if (!len) {
        return false;
    }
    d->payload = payload;
    d->payload_len = len;
    h->to = MESH_NODE_BROADCAST;
    return true;
}
static bool data_position(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d, uint8_t *payload)
{
    d->portnum = MESH_PORT_POSITION;
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, payload, MESH_MAX_PAYLOAD_LEN);
    mesh_pb_put_fixed32(&w, 1, (uint32_t)it->latitude_i);
    mesh_pb_put_fixed32(&w, 2, (uint32_t)it->longitude_i);
    mesh_pb_put_varint(&w, 23, it->precision_bits); /* precision_bits; 11 is PDOP */
    if (!mesh_pb_writer_ok(&w)) {
        return false;
    }
    d->payload = payload;
    d->payload_len = w.len;
    h->to = MESH_NODE_BROADCAST;
    return true;
}
/* EVERY NodeInfo carries our User, the identity query included, as Android's
 * requestUserInfo() does: a stock node files whatever User a NodeInfo
 * carries under the sender, so an empty query would tell a stranger we have
 * no name and no key. */
static bool data_nodeinfo(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d, uint8_t *payload)
{
    d->portnum = MESH_PORT_NODEINFO;
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, payload, MESH_MAX_PAYLOAD_LEN);
    char id[16];
    snprintf(id, sizeof id, "!%08x", (unsigned)s_node_num);
    mesh_pb_put_bytes(&w, 1, (const uint8_t *)id, strlen(id));
    mesh_pb_put_bytes(&w, 2, (const uint8_t *)s_long_name, strlen(s_long_name));
    mesh_pb_put_bytes(&w, 3, (const uint8_t *)s_short_name, strlen(s_short_name));
    mesh_pb_put_varint(&w, 7, 1); /* fixed CLIENT_MUTE role */
    if (s_has_key) {
        mesh_pb_put_bytes(&w, 8, s_pkc_pub, sizeof s_pkc_pub);
    }
    if (!mesh_pb_writer_ok(&w)) {
        return false;
    }
    d->payload = payload;
    d->payload_len = w.len;
    d->want_response = it->want_response;
    d->request_id = it->nodeinfo_reply_id;
    h->to = it->to ? it->to : MESH_NODE_BROADCAST;
    h->want_ack = it->nodeinfo_request;
    return true;
}
static void data_beacon(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d)
{
    d->portnum = MESH_PORT_MESH_BEACON;
    d->payload = it->wp_payload;
    d->payload_len = it->wp_len;
    h->to = MESH_NODE_BROADCAST;
    h->want_ack = false;
}
static void data_query(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d)
{
    d->portnum = it->query_kind == SVC_MESH_QUERY_POSITION ? MESH_PORT_POSITION : MESH_PORT_TELEMETRY;
    d->payload = it->trace_payload;
    d->payload_len = it->trace_payload_len;
    d->want_response = !it->query_reply;
    d->request_id = it->query_reply ? it->query_request_id : 0;
    h->to = it->to;
    h->want_ack = !it->query_reply;
}
static void data_trace(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d)
{
    d->portnum = MESH_PORT_TRACEROUTE;
    d->payload = it->trace_payload_len ? it->trace_payload : NULL;
    d->payload_len = it->trace_payload_len;
    d->want_response = !it->trace_reply;
    d->request_id = it->trace_reply ? it->trace_request_id : 0;
    h->to = it->to;
    d->dest = h->to; /* RouteDiscovery requires Data.dest as well as header.to */
    d->source = s_node_num;
    h->want_ack = true;
}
/* Routing with error_reason NONE. Proto3 does not serialise a zero, so the
 * Routing message is EMPTY and the whole content of the reply is
 * Data.request_id -- which is the id of their packet, not ours. */
static void data_ack(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d)
{
    d->portnum = MESH_PORT_ROUTING;
    d->payload = NULL;
    d->payload_len = 0;
    d->request_id = it->ack_id;
    h->to = it->to;
    h->want_ack = false; /* acknowledging an acknowledgement never ends */
}
/* A broadcast, unencrypted beyond the channel's own key, and never want_ack:
 * on a broadcast that flag only drives the SENDER's own retransmission
 * (ReliableRouter.cpp), which this handheld does not run. What we can
 * honestly report is "repeated by a neighbour", and MESH_RX_OURS supplies
 * it.
 *
 * SHARED IN A DIRECT CHAT: addressed, sealed to their key by the generic
 * path below, and it DOES ask for an acknowledgement -- it is a direct
 * message in every respect but its port, so it rides the same retry and
 * delivery machinery. */
static void data_waypoint(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d)
{
    d->portnum = MESH_PORT_WAYPOINT;
    d->payload = it->wp_payload;
    d->payload_len = it->wp_len;
    h->to = it->conv.dm ? it->conv.node : MESH_NODE_BROADCAST;
    h->want_ack = it->conv.dm;
}
/* A CRITICAL ALERT, both ways a receiver can know it: on ALERT_APP, which the
 * Android app raises as a critical notification, and with an ASCII BEL in
 * the text, which is what makes a stock node ring its alert bell
 * (MeshService::isAlertPayload). The BEL lives only on the air; the history
 * keeps the text without it. */
static void data_alert(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d)
{
    static char alert_payload[MESH_TEXT_MAX + 1];
    snprintf(alert_payload, sizeof alert_payload, "%s\a", it->text);
    d->portnum = MESH_PORT_ALERT;
    d->payload = (const uint8_t *)alert_payload;
    d->payload_len = strlen(alert_payload);
    d->reply_id = it->reply_id;
    h->to = it->conv.dm ? it->conv.node : MESH_NODE_BROADCAST;
    h->want_ack = it->conv.dm;
}
static void data_text(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d)
{
    d->portnum = MESH_PORT_TEXT_MESSAGE;
    d->payload = (const uint8_t *)it->text;
    d->payload_len = strlen(it->text);
    d->reply_id = it->reply_id;
    d->emoji = it->reaction ? 1 : 0;
    h->to = it->conv.dm ? it->conv.node : MESH_NODE_BROADCAST;
    /* Only a direct message asks for an acknowledgement. A broadcast that
     * wanted one would ask everybody in earshot at once, which is how a
     * channel gets flooded by its own politeness. */
    h->want_ack = it->conv.dm;
}
/* The Data an item carries, and the header fields that follow from it.
 * False when it would not encode. */
static bool tx_data(const txq_item_t *it, mesh_header_t *h, mesh_data_t *d, uint8_t *payload)
{
    memset(d, 0, sizeof *d);
    bool ok = true;
    if (it->beacon) {
        data_beacon(it, h, d);
    } else if (it->query) {
        data_query(it, h, d);
    } else if (it->paging) {
        ok = data_paging(it, h, d, payload);
    } else if (it->status) {
        ok = data_status(it, h, d, payload);
    } else if (it->telemetry) {
        ok = data_telemetry(it, h, d, payload);
    } else if (it->position) {
        ok = data_position(it, h, d, payload);
    } else if (it->trace) {
        data_trace(it, h, d);
    } else if (it->ack) {
        data_ack(it, h, d);
    } else if (it->nodeinfo) {
        ok = data_nodeinfo(it, h, d, payload);
    } else if (it->waypoint) {
        data_waypoint(it, h, d);
    } else if (it->alert) {
        data_alert(it, h, d);
    } else {
        data_text(it, h, d);
    }
    /* Presence distinguishes zero-hop traffic from pre-hop firmware. Bit 1
     * mirrors want_response; MQTT forwarding is not opted in. Sign these bytes. */
    d->has_bitfield = true;
    d->bitfield = d->want_response ? 2u : 0u;
    return ok;
}
/* An acknowledgement sealed to the peer carries a delivery proof. */
static void ack_attach_proof(const mesh_header_t *h, mesh_data_t *d, uint8_t *payload)
{
    uint8_t ack_pub[32];
    uint8_t ack_shared[32];
    if (!mesh_nodedb_pkc(h->to, ack_pub) || !mesh_pkc_shared(s_pkc_priv, ack_pub, ack_shared)) {
        return;
    }
    size_t proof_len = 0;
    if (mesh_ack_attach(
            ack_shared, h->from, h->to, d->request_id, payload, &proof_len, MESH_MAX_PAYLOAD_LEN)) {
        d->payload = payload;
        d->payload_len = proof_len;
    }
    memset(ack_shared, 0, sizeof ack_shared);
}
/* Signs when the policy asks for it; false when it asked and could not. */
static bool tx_sign(const mesh_channel_t *ch, const mesh_header_t *h, mesh_data_t *d, uint8_t signature[64])
{
    if (!s_has_key || !mesh_should_sign(s_signature_policy, ch->use_aead, h, d)) {
        return true;
    }
    mesh_data_t candidate = *d;
    candidate.signature = signature;
    candidate.signature_len = 64;
    uint8_t sizing[MESH_MAX_PAYLOAD_LEN];
    if (!mesh_data_encode(&candidate, sizing, sizeof sizing)) {
        return false;
    }
    uint8_t signing_random[32];
    esp_fill_random(signing_random, sizeof signing_random);
    if (!mesh_sign(s_pkc_priv, h, d, signing_random, signature)) {
        return false;
    }
    d->signature = signature;
    d->signature_len = 64;
    memset(signing_random, 0, sizeof signing_random);
    return true;
}
/* The frame itself. 0 when it would not build. */
static size_t tx_seal(const txq_item_t *it, const mesh_channel_t *ch, const mesh_header_t *h,
    const mesh_data_t *d, uint8_t *frame, size_t cap, bool *pkc)
{
    uint8_t their_pub[32];
    *pkc = s_has_key && !it->nodeinfo && !it->trace && (it->ack ? it->ack_pkc : it->conv.dm) &&
           mesh_nodedb_pkc(h->to, their_pub);
    if (it->paging && !*pkc) {
        return 0;
    }
    if (!*pkc) {
        return mesh_msg_build(ch, h, d, frame, cap);
    }
    size_t n = 0;
    uint8_t shared[32];
    if (mesh_pkc_shared(s_pkc_priv, their_pub, shared)) {
        n = mesh_msg_build_pkc(shared, h, d, esp_random(), frame, cap);
        memset(shared, 0, sizeof shared);
    }
    if (n == 0) {
        ESP_LOGW(TAG, "tx: could not seal to !%08x", (unsigned)h->to);
    }
    return n;
}
/* THE DEEPEST THIS TASK EVER GOES is the build when `pkc` is set: an X25519
 * exchange and an AES seal, on top of everything the caller is already
 * holding. Measured right after it, once, because a margin measured anywhere
 * shallower is a margin that has not met the case that overflows.
 *
 * Reported rather than asserted: a stack that is fine today and 200 bytes
 * short after a library update should show up in a boot log, not as a
 * reboot nobody can explain. */
static void stack_report(bool pkc)
{
#ifdef ESP_PLATFORM
    static bool reported;
    if (!reported) {
        reported = true;
        ESP_LOGI(TAG, "stack headroom after a %s: %u bytes", pkc ? "sealed send" : "send",
            (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
    }
#else
    (void)pkc;
#endif
}
/* A new frame: payload, signature, seal. 0 after tx_failed(). */
static size_t tx_build(
    const txq_item_t *it, const mesh_channel_t *ch, mesh_header_t *h, uint8_t *frame, size_t cap)
{
    uint8_t payload[MESH_MAX_PAYLOAD_LEN];
    mesh_data_t d;
    if (!tx_data(it, h, &d, payload)) {
        tx_failed(it);
        return 0;
    }

    /* A DIRECT MESSAGE GOES TO THE PERSON, NOT THE CHANNEL -- and not because
     * it is nicer, but because upstream drops the alternative. A text message
     * that decrypts with a channel key and is addressed to that node hits
     * "Rejecting legacy DM" in Router.cpp and is thrown away; that is why
     * broadcasts arrived and every direct message vanished.
     *
     * Both halves are needed: our private key, and theirs from their NodeInfo.
     * A NodeInfo is never sent this way -- it is what CARRIES the public key,
     * so encrypting it to a key the other end has not got yet would be a
     * chicken and egg with no way in. */
    if (it->ack && s_has_key) {
        ack_attach_proof(h, &d, payload);
    }
    uint8_t signature[64] = {0};
    if (!tx_sign(ch, h, &d, signature)) {
        tx_failed(it);
        return 0;
    }
    bool pkc = false;
    const size_t n = tx_seal(it, ch, h, &d, frame, cap, &pkc);
    if (n == 0) {
        /* IT DOES NOT GO BACK IN THE QUEUE, AND IT DOES NOT DISAPPEAR EITHER.
         *
         * The caller popped this entry before calling; a packet that could not
         * even be built cannot enter the timed radio retry loop. Left in
         * MESH_MSG_SENDING it would look, for ever, like a message still in
         * flight, waiting for an acknowledgement of something that never left
         * the device.
         *
         * The cause is usually external and transient -- the hardware AES
         * accelerator failing to allocate its DMA descriptors when internal
         * RAM is short (see CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL in
         * sdkconfig.defaults) -- which is exactly why saying so matters.
         *
         * UNACKED is what the message list already draws for "we tried and it
         * did not land", and a person can send it again. An ack or a NodeInfo
         * has no record to mark: neither is a message anybody is waiting on. */
        tx_failed(it);
        if (!it->paging || pkc) {
            trace_unsent(it, true);
            ESP_LOGW(TAG, "tx: would not build");
        }
        return 0;
    }
    stack_report(pkc);
    return n;
}
/* A direct message keeps the frame it first went out as, for its retries. */
static void pending_frame(const txq_item_t *it, mesh_header_t *h, uint8_t *frame, size_t *n)
{
    if (!it->conv.dm || it->ack || it->nodeinfo || it->trace || it->telemetry || it->query) {
        return;
    }
    lock();
    const int pending = pending_find(it->id);
    if (pending >= 0) {
        if (it->retry && s_dm_pending[pending].frame_len) {
            *n = s_dm_pending[pending].frame_len;
            memcpy(frame, s_dm_pending[pending].frame, *n);
            *h = s_dm_pending[pending].header;
        } else {
            memcpy(s_dm_pending[pending].frame, frame, *n);
            s_dm_pending[pending].frame_len = *n;
            s_dm_pending[pending].header = *h;
        }
    }
    unlock();
}
/* An addressed packet takes the next hop the router knows, except on its
 * last attempt, which floods in case the route went stale. */
static void tx_route(const txq_item_t *it, mesh_header_t *h, uint8_t *frame, size_t n)
{
    if (!h->to || h->to == MESH_NODE_BROADCAST) {
        return;
    }
    lock();
    const int pending = pending_find(it->id);
    const bool fallback = it->retry && pending >= 0 && s_dm_pending[pending].attempts >= DM_MAX_ATTEMPTS - 1;
    if (fallback) {
        mesh_router_forget_route(&s_router, h->to);
    }
    h->next_hop =
        fallback ? 0 : mesh_router_next_hop(&s_router, h->to, (uint32_t)(esp_timer_get_time() / 1000000LL));
    frame[14] = h->next_hop;
    mesh_router_track(&s_router, h, frame + MESH_HEADER_LEN, n - MESH_HEADER_LEN,
        (uint32_t)(esp_timer_get_time() / 1000000LL));
    unlock();
}
static uint8_t tx_priority(const txq_item_t *it)
{
    if (it->ack || it->page_ack) {
        return 0;
    }
    if (it->alert) {
        return 1;
    }
    if (it->automatic || it->beacon) {
        return 3;
    }
    return 2;
}
/* Rechecked under the lock that hands the frame to the radio: the item may
 * have gone stale while it was encoded and signed. */
static tx_gate_t tx_gate_locked(const txq_item_t *it)
{
    if (peer_declines(it)) {
        return TX_FAIL;
    }
    if (it->beacon && !beacon_current_locked(it)) {
        return TX_DROP;
    }
    if ((it->telemetry || (it->query && it->query_reply && it->query_kind != SVC_MESH_QUERY_POSITION)) &&
        (!s_telemetry.enabled || it->telemetry_revision != s_telemetry.revision)) {
        return TX_DROP;
    }
    return TX_GO;
}
static void tx_submit(const txq_item_t *it, const mesh_header_t *h, const uint8_t *frame, size_t n)
{
    unsigned slot = 0;
    while (slot < MESH_ACCESS_SLOTS && s_flight[slot].token) {
        slot++;
    }
    uint32_t token = ++s_next_token;
    if (!token) {
        token = ++s_next_token;
    }
    const uint8_t priority = tx_priority(it);
    lock();
    const tx_gate_t gate = tx_gate_locked(it);
    if (gate == TX_DROP) {
        unlock();
        return;
    }
    if (gate == TX_FAIL || slot == MESH_ACCESS_SLOTS || !mesh_phy()->submit(token, frame, n, priority)) {
        unlock();
        tx_failed(it);
        return;
    }
    s_flight[slot].item = *it;
    s_flight[slot].header = *h;
    s_flight[slot].ack_ms = mesh_access_ack_ms(mesh_phy()->packet_airtime_ms(n),
        mesh_access_slot_ms(s_radio.spread_factor, s_radio.bandwidth_hz, s_radio.freq_hz >= 2400000000u),
        mesh_phy()->channel_utilization_pct(), h->hop_start);
    s_flight[slot].token = token;
    unlock();
}
static void tx_one(const txq_item_t *it)
{
    const tx_gate_t gate = tx_gate(it);
    if (gate != TX_GO) {
        if (gate == TX_FAIL) {
            tx_failed(it);
        }
        return;
    }
    const mesh_channel_t *ch = conv_channel(&it->conv);
    if (ch == NULL) {
        tx_failed(it);
        trace_unsent(it, false);
        return;
    }

    mesh_header_t h;
    uint8_t frame[MESH_MAX_LORA_LEN];
    tx_header(it, ch, &h);
    size_t n = it->retry ? tx_cached_frame(it, &h, frame) : 0;
    if (!n) {
        n = tx_build(it, ch, &h, frame, sizeof frame);
        if (!n) {
            return;
        }
    }

    /* Builders normalize wire fields (PKI uses channel zero). Track exactly
     * the header on air, including when restoring a cached retry. */
    if (!mesh_header_unpack(frame, n, &h)) {
        tx_failed(it);
        return;
    }
    if (it->telemetry && !telemetry_current(it)) {
        return; /* Selection changed while encoding/signing. */
    }
    pending_frame(it, &h, frame, &n);
    tx_route(it, &h, frame, n);
    tx_submit(it, &h, frame, n);
}

/* Only actual RF completion changes delivery state or starts an ACK timer. */
/* An identity reply went out: no other for a minute, nor to this peer for
 * twelve hours. */
static void identity_reply_done(const txq_item_t *it, uint32_t peer, bool transmitted)
{
    lock();
    if (s_identity_reply_pending == it->id) {
        s_identity_reply_pending = 0;
    }
    if (transmitted) {
        const int64_t now = esp_timer_get_time();
        s_identity_reply_us = now;
        unsigned slot = 0;
        for (unsigned i = 0; i < 16; i++) {
            if (s_identity_replies[i].peer == peer) {
                slot = i;
                break;
            }
            if (s_identity_replies[i].sent_us < s_identity_replies[slot].sent_us) {
                slot = i;
            }
        }
        s_identity_replies[slot].peer = peer;
        s_identity_replies[slot].sent_us = now;
    }
    unlock();
}
static void status_done(const txq_item_t *it, bool ok)
{
    const int64_t now = esp_timer_get_time();
    lock();
    s_status_queued = false;
    if (ok) {
        s_status_sent_us = now;
        /* The clear is paid only if nothing new was typed meanwhile. */
        if (it->text[0] == '\0' && s_status[0] == '\0') {
            s_status_clear = false;
        }
    }
    /* An edit while this was in the queue stays due; otherwise the next
     * repeat. (Testing next_us for 0 would resend the same status on every
     * pass: nothing moves it off 0 when it is queued.) */
    if (!s_status_dirty || !ok) {
        s_status_next_us = now + (ok ? STATUS_INTERVAL_US : STATUS_RETRY_US);
    }
    unlock();
}
static void position_done(const txq_item_t *it, bool ok)
{
    s_position_queued = false;
    s_position_retry_after_us = esp_timer_get_time() + POSITION_RETRY_US;
    if (ok) {
        s_position_ever_sent = true;
        s_position_last_lat = it->raw_latitude_i;
        s_position_last_lon = it->raw_longitude_i;
        s_position_last_s = (uint32_t)(esp_timer_get_time() / 1000000LL);
    }
}
/* A direct message waits for its ack from the moment it left; one that never
 * left is refused now. */
static void dm_done(const txq_item_t *it, bool transmitted, uint32_t ack_ms)
{
    if (!it->conv.dm || it->ack || it->nodeinfo || it->trace || it->telemetry || it->query) {
        return;
    }
    lock();
    const int i = pending_find(it->id);
    if (i >= 0) {
        s_dm_pending[i].queued = false;
        if (transmitted) {
            s_dm_pending[i].attempts++;
            s_dm_pending[i].deadline_us = esp_timer_get_time() + (int64_t)ack_ms * 1000LL;
            if (it->retry) {
                mesh_msgs_retried(it->id, 0);
                s_dirty = true;
            }
        } else {
            if (mesh_msgs_nak(it->id)) {
                s_dirty = true;
            }
            if (mesh_msgs_page_ack(it->conv.node, it->id, false)) {
                s_page_flush = true;
            }
            s_dm_pending[i].active = false;
        }
    }
    unlock();
}
static void trace_done(const txq_item_t *it, bool ok)
{
    if (!own_trace(it)) {
        return;
    }
    lock();
    if (s_trace.state == SVC_MESH_TRACE_QUEUED && s_trace.request_id == it->id && s_trace.target == it->to) {
        s_trace.state = ok ? SVC_MESH_TRACE_WAITING : SVC_MESH_TRACE_FAILED;
        s_trace_sent_us = ok ? esp_timer_get_time() : 0;
        s_trace.revision++;
    }
    unlock();
}
/* A completed broadcast is sent, not delivered. DMs remain pending until
 * their recipient acknowledges them or the final response window ends. */
static void broadcast_done(const txq_item_t *it, const mesh_header_t *h, bool ok)
{
    if (it->waypoint && !it->conv.dm) {
        /* SENT is a claim about our radio; REPEATED will follow if a
         * neighbour puts it back on the air. */
        lock();
        const bool changed = mesh_wps_set_tx(it->id, ok ? MESH_WP_TX_SENT : MESH_WP_TX_FAILED);
        unlock();
        if (changed) {
            s_dirty = true;
        }
    } else if (ok && !it->nodeinfo && !it->ack && !it->trace && !it->telemetry && !it->status &&
               h->to == MESH_NODE_BROADCAST) {
        mesh_msgs_ack(it->id);
        s_dirty = true;
    }
}
static void tx_finished(
    const txq_item_t *it, const mesh_header_t *header, bool ok, bool transmitted, uint32_t ack_ms)
{
    if (it->beacon) {
        beacon_finished(it, ok, transmitted);
        return;
    }
    const mesh_header_t h = *header;
    if (it->nodeinfo_reply_id) {
        identity_reply_done(it, h.to, transmitted);
    }
    if (it->nodeinfo && it->automatic) {
        s_nodeinfo_queued = false;
        s_nodeinfo_next_us = esp_timer_get_time() +
                             (ok ? (int64_t)effective_interval(10800u) * 1000000LL : TELEMETRY_RETRY_US);
    }
    if (transmitted) {
        lock();
        mesh_router_sent(&s_router, &h);
        mesh_router_transmitted(&s_router, h.id, (uint32_t)(esp_timer_get_time() / 1000000LL));
        unlock();
    }
    if (it->query) {
        query_finished(it, ok);
        return;
    }
    if (it->telemetry) {
        telemetry_finished(it, ok);
    }
    if (it->status) {
        status_done(it, ok);
    }
    if (it->position) {
        position_done(it, ok);
    }
    dm_done(it, transmitted, ack_ms);
    trace_done(it, ok);
    broadcast_done(it, &h, ok);
}

/* An item in flight that no longer means anything: withdrawn rather than
 * sent. Takes the service lock. */
static bool flight_obsolete(const txq_item_t *item)
{
    lock();
    const bool telemetry =
        item->telemetry || (item->query && item->query_reply && item->query_kind != SVC_MESH_QUERY_POSITION);
    const bool obsolete =
        peer_declines(item) ||
        (telemetry && (!s_telemetry.enabled || item->telemetry_revision != s_telemetry.revision)) ||
        (item->position && !position_item_allowed(item)) ||
        (item->query && item->query_reply && item->query_kind == SVC_MESH_QUERY_POSITION &&
            !query_reply_allowed(item)) ||
        (item->beacon && !beacon_current_locked(item)) ||
        (item->query && !item->query_reply && s_queries[item->query_kind].request_id != item->id) ||
        (item->retry && pending_find(item->id) < 0);
    unlock();
    return obsolete;
}
/* An automatic item withdrawn to be rebuilt fresh is due again at once. */
static void flight_refresh(const txq_item_t *item)
{
    if (item->position) {
        s_position_retry_after_us = 0;
    }
    if (item->nodeinfo) {
        s_nodeinfo_next_us = 0;
    }
    if (item->telemetry) {
        lock();
        s_telemetry.next_us[item->telemetry_power ? 1 : 0] = 0;
        unlock();
    }
}
/* One slot's outcome, once the radio has a final one. */
static void flight_done(unsigned i, mesh_access_job_t *result, bool expired, bool refresh, bool obsolete)
{
    const txq_item_t *item = &s_flight[i].item;
    if (expired && result->state == MESH_ACCESS_CANCELED) {
        result->state = MESH_ACCESS_EXPIRED;
    }
    lock();
    s_last_tx_state = result->state;
    if (result->state == MESH_ACCESS_EXPIRED) {
        s_expired_tx++;
    }
    unlock();
    ESP_LOGI(TAG, "tx id %08x: state=%u transmitted=%u", (unsigned)s_flight[i].header.id,
        (unsigned)result->state, result->transmitted);
    s_flight[i].ack_ms = mesh_access_ack_ms(result->air_ms,
        mesh_access_slot_ms(s_radio.spread_factor, s_radio.bandwidth_hz, s_radio.freq_hz >= 2400000000u),
        mesh_phy()->channel_utilization_pct(), s_flight[i].header.hop_start);
    tx_finished(item, &s_flight[i].header, result->state == MESH_ACCESS_SENT, result->transmitted,
        s_flight[i].ack_ms);
    if (refresh && !obsolete && result->state == MESH_ACCESS_CANCELED) {
        flight_refresh(item);
    }
    lock();
    s_flight[i].token = 0;
    unlock();
}
/* One slot in flight; true while it waits for the channel. */
static bool flight_poll(unsigned i)
{
    const txq_item_t *item = &s_flight[i].item;
#ifdef AETHER_SIM
    if (s_query_test_hold_completion && item->query && !item->query_reply) {
        mesh_access_job_t retained;
        mesh_phy()->result(s_flight[i].token, &retained, false);
        return false;
    }
#endif
    const bool obsolete = flight_obsolete(item);
    const int64_t queued = item->queued_us;
    const bool expired = queued && esp_timer_get_time() - queued >= (int64_t)MESH_ACCESS_WAIT_MS * 1000;
    const bool refresh = item->automatic && queued && esp_timer_get_time() - queued >= 30000000LL;
    if (obsolete || expired || refresh) {
        mesh_phy()->withdraw(s_flight[i].token);
    }
    mesh_access_job_t result;
    const bool waiting = mesh_phy()->result(s_flight[i].token, &result, false) &&
                         result.state > MESH_ACCESS_FREE && result.state < MESH_ACCESS_TX;
    lock();
    const bool terminal =
        mesh_phy()->result(s_flight[i].token, &result, true) && result.state >= MESH_ACCESS_SENT;
    if (terminal) {
        route_tx_outcome_locked(i, &result);
    }
    unlock();
    if (terminal) {
        flight_done(i, &result, expired, refresh, obsolete);
    }
    return waiting;
}
static void tx_results(void)
{
    bool waiting = false;
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        if (s_flight[i].token && flight_poll(i)) {
            waiting = true;
        }
    }
    lock();
    s_waiting_channel = waiting;
    unlock();
}
static unsigned flight_available(void)
{
    unsigned free = 0;
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        if (!s_flight[i].token) {
            free++;
        }
    }
    return free;
}
static bool tx_dispatch_ready(void)
{
    const unsigned free = flight_available();
    if (!free) {
        return false;
    }
    if (free > 1) {
        return true;
    }
    /* Reserve one hardware queue slot so routine/manual traffic cannot
     * monopolize the radio while an ACK or alert waits in the service queue. */
    bool urgent = false;
    lock();
    for (int i = 0; i < s_txq_count; i++) {
        const txq_item_t *it = &s_txq[(s_txq_head + i) % TXQ_SLOTS];
        if (it->ack || it->page_ack || it->alert) {
            urgent = true;
        }
    }
    unlock();
    return urgent;
}

static svc_mesh_tx_t txq_push_locked(const txq_item_t *it)
{
    if (!s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    if (s_discovery_state.active) {
        return SVC_MESH_TX_BUSY;
    }
    if (mesh_phy()->airtime_ms() >= mesh_region_duty_limit_ms(s_radio.region)) {
        return SVC_MESH_TX_DUTY_SPENT;
    }
    /* Routine reports with the same kind replace an older queued snapshot. */
    for (int i = 0; it->automatic && i < s_txq_count; i++) {
        txq_item_t *old = &s_txq[(s_txq_head + i) % TXQ_SLOTS];
        if (old->automatic && old->position == it->position && old->nodeinfo == it->nodeinfo &&
            old->beacon == it->beacon && old->telemetry == it->telemetry &&
            old->telemetry_power == it->telemetry_power) {
            *old = *it;
            old->queued_us = esp_timer_get_time();
            return SVC_MESH_TX_OK;
        }
    }
    if (s_txq_count >= TXQ_SLOTS ||
        (s_txq_count >= TXQ_SLOTS - 1 && !it->ack && !it->page_ack && !it->alert)) {
        return SVC_MESH_TX_BUSY;
    }
    s_txq[(s_txq_head + s_txq_count) % TXQ_SLOTS] = *it;
    s_txq[(s_txq_head + s_txq_count) % TXQ_SLOTS].queued_us = esp_timer_get_time();
    s_txq_count++;
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
    return SVC_MESH_TX_OK;
}

static svc_mesh_tx_t txq_push(const txq_item_t *it)
{
    lock();
    const svc_mesh_tx_t result = txq_push_locked(it);
    unlock();
    return result;
}

#include "mesh_discovery_service.inc"
#include "mesh_beacon_tx.inc"
#include "mesh_history_service.inc"

svc_mesh_tx_t svc_mesh_send_text(const mesh_conv_t *conv, const char *text)
{
    return svc_mesh_send_text_ref(conv, text, 0, false);
}

static svc_mesh_tx_t send_text(
    const mesh_conv_t *conv, const char *text, uint32_t reply_id, bool reaction, bool alert, bool paging);

svc_mesh_tx_t svc_mesh_send_text_ref(
    const mesh_conv_t *conv, const char *text, uint32_t reply_id, bool reaction)
{
    return send_text(conv, text, reply_id, reaction, false, false);
}

svc_mesh_tx_t svc_mesh_send_alert(const mesh_conv_t *conv, const char *text)
{
    /* Room for the BEL that goes out with it. */
    if (text && strlen(text) + 1 >= MESH_TEXT_MAX) {
        return SVC_MESH_TX_TOO_LONG;
    }
    return send_text(conv, text, 0, false, true, false);
}

svc_mesh_tx_t svc_mesh_send_page(const mesh_conv_t *conv, const char *text)
{
    if (!conv || !conv->dm) {
        return SVC_MESH_TX_NOT_ALLOWED;
    }
    mesh_paging_packet_t p = {.kind = MESH_PAGING_PAGE, .id = 1};
    if (!text || strlen(text) >= sizeof p.text) {
        return SVC_MESH_TX_TOO_LONG;
    }
    snprintf(p.text, sizeof p.text, "%s", text);
    uint8_t wire[MESH_PAGING_HEADER + MESH_PAGING_TEXT_MAX];
    if (!mesh_paging_encode(&p, wire, sizeof wire)) {
        return SVC_MESH_TX_TOO_LONG;
    }
    return send_text(conv, text, 0, false, false, true);
}

static size_t text_limit(const mesh_conv_t *conv, uint32_t reply_id, bool reaction, bool alert, bool paging)
{
    const mesh_channel_t *ch = conv ? conv_channel(conv) : NULL;
    if (!ch) {
        return 0;
    }
    uint8_t payload[MESH_MAX_PAYLOAD_LEN] = {0};
    uint8_t plain[MESH_MAX_PAYLOAD_LEN];
    uint8_t signature[64] = {0};
    const mesh_header_t h = {.from = s_node_num, .to = conv->dm ? conv->node : MESH_NODE_BROADCAST};
    uint32_t portnum = MESH_PORT_TEXT_MESSAGE;
    if (paging) {
        portnum = MESH_PAGING_PORT;
    } else if (alert) {
        portnum = MESH_PORT_ALERT;
    }
    mesh_data_t d = {.portnum = portnum,
        .payload = payload,
        .reply_id = reply_id,
        .emoji = reaction ? 1u : 0u,
        .has_bitfield = true};
    if (s_has_key && mesh_should_sign(s_signature_policy, ch->use_aead, &h, &d)) {
        d.signature = signature;
        d.signature_len = sizeof signature;
    }
    size_t overhead;
    if (conv->dm) {
        overhead = MESH_PKC_OVERHEAD;
    } else if (ch->use_aead) {
        overhead = MESH_AEAD_TAG_LEN;
    } else {
        overhead = 0;
    }
    size_t extra;
    if (paging) {
        extra = MESH_PAGING_HEADER;
    } else if (alert) {
        extra = 1u;
    } else {
        extra = 0u;
    }
    size_t low = 0;
    size_t high = paging ? MESH_PAGING_TEXT_MAX - 1u : MESH_TEXT_MAX - 1u;
    while (low < high) {
        const size_t middle = (low + high + 1) / 2;
        d.payload_len = middle + extra;
        if (d.payload_len <= 233 && mesh_data_encode(&d, plain, sizeof plain - overhead)) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    const size_t limit = low;
    return limit;
}

size_t svc_mesh_text_limit(const mesh_conv_t *conv, uint32_t reply_id, bool reaction, bool alert)
{
    lock();
    const size_t limit = text_limit(conv, reply_id, reaction, alert, false);
    unlock();
    return limit;
}

static svc_mesh_tx_t send_check(
    const mesh_conv_t *conv, const char *text, uint32_t reply_id, bool reaction, bool alert, bool paging)
{
    if (conv == NULL || text == NULL || text[0] == '\0') {
        return SVC_MESH_TX_TOO_LONG;
    }
    if ((reaction && reply_id == 0) || strlen(text) >= MESH_TEXT_MAX) {
        return SVC_MESH_TX_TOO_LONG;
    }
    if (conv->dm && !mesh_nodedb_messageable(conv->node)) {
        return SVC_MESH_TX_UNMESSAGEABLE;
    }
    if (conv->dm && !svc_mesh_can_dm(conv->node)) {
        return SVC_MESH_TX_NO_KEY;
    }
    /* A channel of a kept profile is not on the air: its slot number belongs
     * to a channel of the live profile, and sending there would put the words
     * in front of the wrong people. */
    if (!mesh_conv_active(conv) || !conv_channel(conv)) {
        return SVC_MESH_TX_NO_CHANNEL;
    }
    if (strlen(text) > text_limit(conv, reply_id, reaction, alert, paging)) {
        return SVC_MESH_TX_TOO_LONG;
    }
    return SVC_MESH_TX_OK;
}
/* THEY CANNOT READ US UNTIL THEY HAVE OUR KEY, and one broadcast at boot is a
 * thin way to deliver it -- a node that was transmitting at that moment, or
 * powered on afterwards, never got it. Upstream only attempts a PKI decode
 * when it holds a public key for BOTH ends, so the message is not merely
 * unreadable, it is refused.
 *
 * So a direct message to somebody we have not greeted this session is
 * preceded by our NodeInfo, addressed to them and asking for theirs back.
 * That is the same exchange Meshtastic uses, it costs one small packet per
 * correspondent per boot, and the queue is FIFO so the key lands first.
 *
 * Bounded and self-healing: the list is small and forgetting somebody only
 * means greeting them again. */
static void greet_first(const mesh_conv_t *conv)
{
    if (!conv->dm || conv->node == 0 || greeted(conv->node)) {
        return;
    }
    txq_item_t hello;
    memset(&hello, 0, sizeof hello);
    hello.nodeinfo = true;
    hello.to = conv->node;
    hello.want_response = true;
    hello.id = esp_random();
    if (txq_push(&hello) == SVC_MESH_TX_OK) {
        greet_remember(conv->node);
    }
}
/* The slot that records a page to this peer: its own, or the oldest. -1 when
 * the peer was paged less than thirty seconds ago. */
static int page_slot_locked(uint32_t peer)
{
    const int64_t now = esp_timer_get_time();
    int page_slot = 0;
    for (int i = 0; i < 8; i++) {
        if (s_page_sent[i].peer == peer) {
            return now - s_page_sent[i].at_us < 30000000LL ? -1 : i;
        }
        if (s_page_sent[i].at_us < s_page_sent[page_slot].at_us) {
            page_slot = i;
        }
    }
    return page_slot;
}
/* A direct message gets an id no pending one uses, and a retry slot; -1
 * when all are taken. */
static int dm_slot_locked(txq_item_t *it)
{
    while (pending_find(it->id) >= 0 || (it->paging && page_packet_id_used(it->id))) {
        it->id = esp_random();
        if (it->id == 0) {
            it->id = 1;
        }
    }
    for (int i = 0; i < DM_PENDING_SLOTS; i++) {
        if (!s_dm_pending[i].active) {
            return i;
        }
    }
    return -1;
}
/* The history and retry slot exist before the mesh task can pop the item. */
static void sent_record_locked(const txq_item_t *it, int page_slot, int pending_slot)
{
    mesh_hist_t *sent =
        mesh_msgs_add_tx_ref(&it->conv, it->id, (uint32_t)time(NULL), it->text, it->reply_id, it->reaction);
    if (sent && it->conv.dm) {
        svc_mesh_chat_open(it->conv.node);
    }
    if (sent) {
        sent->alert = it->alert;
        sent->paging = it->paging;
    }
    if (it->paging) {
        s_page_flush = true;
        s_page_sent[page_slot].peer = it->conv.node;
        s_page_sent[page_slot].at_us = esp_timer_get_time();
    }
    if (pending_slot >= 0) {
        s_dm_pending[pending_slot].frame_len = 0;
        s_dm_pending[pending_slot].item = *it;
        s_dm_pending[pending_slot].deadline_us = 0;
        s_dm_pending[pending_slot].attempts = 0;
        s_dm_pending[pending_slot].queued = true;
        s_dm_pending[pending_slot].active = true;
    }
}
static svc_mesh_tx_t send_text(
    const mesh_conv_t *conv, const char *text, uint32_t reply_id, bool reaction, bool alert, bool paging)
{
    const svc_mesh_tx_t check = send_check(conv, text, reply_id, reaction, alert, paging);
    if (check != SVC_MESH_TX_OK) {
        return check;
    }
    greet_first(conv);

    txq_item_t it;
    memset(&it, 0, sizeof it);
    it.conv = *conv;
    it.id = esp_random();
    if (it.id == 0) {
        it.id = 1;
    }
    snprintf(it.text, sizeof it.text, "%s", text);
    it.reply_id = reply_id;
    it.reaction = reaction;
    it.alert = alert;
    it.paging = paging;

    lock();
    if (!mesh_msgs_can_add()) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    const int page_slot = paging ? page_slot_locked(conv->node) : 0;
    const int pending_slot = conv->dm ? dm_slot_locked(&it) : -1;
    if (page_slot < 0 || (conv->dm && pending_slot < 0)) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    if (paging) {
        it.page_id = it.id;
    }
    const svc_mesh_tx_t r = txq_push_locked(&it);
    if (r != SVC_MESH_TX_OK) {
        unlock();
        return r;
    }
    sent_record_locked(&it, page_slot, pending_slot);
    unlock();
    s_dirty = true;
    return SVC_MESH_TX_OK;
}

bool svc_mesh_can_dm(uint32_t node)
{
    return s_configured && node != 0 && node != s_node_num && s_has_key && mesh_nodedb_has_pkc(node) &&
           mesh_nodedb_messageable(node);
}

bool svc_mesh_page_snapshot(uint32_t peer, uint32_t id, bool outgoing, mesh_hist_t *out)
{
    if (!out) {
        return false;
    }
    lock();
    const mesh_hist_t *m = mesh_msgs_page_find(peer, id, outgoing);
    if (m) {
        *out = *m;
    }
    unlock();
    return m != NULL;
}

bool svc_mesh_page_next(mesh_hist_t *out)
{
    if (!out) {
        return false;
    }
    lock();
    bool found = false;
    for (int i = 0; i < mesh_msgs_count(); i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m && m->paging && m->from && !m->page_confirmed && !m->page_silenced) {
            *out = *m;
            found = true;
            break;
        }
    }
    unlock();
    return found;
}

void svc_mesh_page_silence(uint32_t peer, uint32_t id)
{
    lock();
    mesh_hist_t *m = mesh_msgs_page_find(peer, id, false);
    if (m && !m->page_silenced) {
        m->page_silenced = true;
        mesh_msgs_changed();
        s_page_flush = s_dirty = true;
    }
    unlock();
}

svc_mesh_tx_t svc_mesh_page_confirm(uint32_t peer, uint32_t id)
{
    if (!s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    if (!s_has_key || !mesh_nodedb_has_pkc(peer)) {
        return SVC_MESH_TX_NO_KEY;
    }
    lock();
    mesh_hist_t *m = mesh_msgs_page_find(peer, id, false);
    if (!m) {
        unlock();
        return SVC_MESH_TX_NO_SUCH;
    }
    if (!m->page_confirmed || m->page_ack_state == MESH_PAGE_ACK_FAILED) {
        uint32_t ack_id;
        do {
            ack_id = esp_random();
        } while (page_packet_id_used(ack_id));
        m->page_confirmed = m->page_silenced = true;
        if (!m->page_confirmed_s) {
            m->page_confirmed_s = (uint32_t)time(NULL);
        }
        m->page_ack_id = ack_id;
        m->page_ack_state = MESH_PAGE_ACK_QUEUED;
        m->page_notified = false;
        mesh_msgs_changed();
        s_page_flush = s_dirty = true;
    }
    unlock();
    return SVC_MESH_TX_OK;
}

/* Save the user's explicit intent BEFORE any receipt reaches the transmit
 * queue. A full queue or a missing card cannot turn a button into a false
 * delivery claim. After reboot, queued intents resume with the same packet id. */
static void paging_tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (s_page_flush) {
        if (now < s_page_save_retry_us) {
            return;
        }
        s_page_flush = false;
        if (!mesh_msgs_save()) {
            s_page_flush = true;
            s_page_save_retry_us = now + 5000000LL;
            return;
        }
        s_page_save_retry_us = 0;
    }
    lock();
    for (int i = 0; i < mesh_msgs_count() && !s_page_flush; i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!m || !m->paging || !m->from || !m->page_confirmed || m->page_ack_state != MESH_PAGE_ACK_QUEUED ||
            !m->page_ack_id || pending_find(m->page_ack_id) >= 0) {
            continue;
        }
        int slot = -1;
        for (int j = 0; j < DM_PENDING_SLOTS; j++) {
            if (!s_dm_pending[j].active) {
                slot = j;
                break;
            }
        }
        if (slot < 0) {
            break;
        }
        txq_item_t it = {
            .conv = m->conv, .id = m->page_ack_id, .page_id = m->id, .paging = true, .page_ack = true};
        if (txq_push_locked(&it) != SVC_MESH_TX_OK) {
            break;
        }
        s_dm_pending[slot].frame_len = 0;
        s_dm_pending[slot].item = it;
        s_dm_pending[slot].attempts = 0;
        s_dm_pending[slot].deadline_us = 0;
        s_dm_pending[slot].active = s_dm_pending[slot].queued = true;
    }
    unlock();
}

/* --- waypoints ------------------------------------------------------------ */

uint32_t svc_mesh_node_num(void)
{
    return s_node_num;
}

bool svc_mesh_own_position(int32_t *lat, int32_t *lon)
{
    if (!svc_gnss_enabled() || !svc_gnss_recent_fix(60000)) {
        return false;
    }
    gnss_state_t fix;
    svc_gnss_state(&fix);
    if (!fix.valid || fix.fix == GNSS_FIX_NONE || !isfinite(fix.lat) || !isfinite(fix.lon) ||
        fabs(fix.lat) > 90.0 || fabs(fix.lon) > 180.0) {
        return false;
    }
    if (lat) {
        *lat = (int32_t)llround(fix.lat * 1e7);
    }
    if (lon) {
        *lon = (int32_t)llround(fix.lon * 1e7);
    }
    return true;
}

/* Loaded once, and only when the card is there to load from: a device that
 * asked before the card mounted must be able to ask again, and one that has
 * loaded must never reload over what the radio has heard since. */
void svc_mesh_waypoints_load(void)
{
    static bool loaded;
    if (!board_sd_mounted()) {
        return;
    }
    lock();
    if (!loaded) {
        loaded = true;
        mesh_wps_load((uint32_t)time(NULL));
    }
    unlock();
}

static bool wp_build_item(
    const mesh_wp_t *w, uint32_t expire_wire, uint32_t locked_to, uint32_t pkt_id, txq_item_t *it)
{
    mesh_waypoint_t wire;
    memset(&wire, 0, sizeof wire);
    wire.id = w->id;
    wire.has_lat = wire.has_lon = !w->box_only;
    wire.latitude_i = w->lat;
    wire.longitude_i = w->lon;
    wire.expire = expire_wire;
    wire.locked_to = locked_to;
    wire.icon = w->icon;
    wire.geofence_radius = w->radius_m;
    wire.has_box = w->has_box;
    wire.box = w->box;
    snprintf(wire.name, sizeof wire.name, "%s", w->name);
    snprintf(wire.description, sizeof wire.description, "%s", w->desc);

    memset(it, 0, sizeof *it);
    it->waypoint = true;
    it->conv = (mesh_conv_t){.dm = false, .channel = w->channel};
    it->id = pkt_id;
    it->wp_len = mesh_waypoint_encode(&wire, it->wp_payload, sizeof it->wp_payload);
    return it->wp_len != 0;
}

uint32_t svc_mesh_profile(void)
{
    return s_radio_profile;
}

#ifdef AETHER_SIM
void svc_mesh_test_geofence_reset(void)
{
    lock();
    mesh_wps_clear();
    mesh_gf_clear();
    unlock();
}

void svc_mesh_test_geofence_position(uint32_t node, int32_t lat, int32_t lon)
{
    lock();
    mesh_gf_position(node, false, true, s_radio_profile, lat, lon, 32, 0,
        (uint64_t)esp_timer_get_time() / 1000, (uint32_t)time(NULL));
    unlock();
}
#endif

uint32_t svc_mesh_geofence_save_request(
    const mesh_wp_t *local, uint32_t id, uint8_t alerts, mesh_gf_target_t target)
{
    lock();
    if (s_geofence_save.pending) {
        unlock();
        return 0;
    }
    s_geofence_save.token++;
    if (!s_geofence_save.token) {
        s_geofence_save.token++;
    }
    s_geofence_save.id = id;
    s_geofence_save.alerts = alerts;
    s_geofence_save.target = target;
    s_geofence_save.local_save = local != NULL;
    if (local) {
        s_geofence_save.local = *local;
    }
    s_geofence_save.pending = true;
    s_geofence_save.done = false;
    const uint32_t token = s_geofence_save.token;
    unlock();
    return token;
}

bool svc_mesh_geofence_save_result(uint32_t token, svc_mesh_tx_t *result, mesh_wp_t *local)
{
    lock();
    const bool ready = token && token == s_geofence_save.token && s_geofence_save.done;
    if (ready) {
        if (result) {
            *result = s_geofence_save.result;
        }
        if (local) {
            *local = s_geofence_save.local;
        }
    }
    unlock();
    return ready;
}

svc_mesh_tx_t svc_mesh_waypoint_save_local(mesh_wp_t *w)
{
    if (!w || !mesh_wp_geometry_valid(w)) {
        return SVC_MESH_TX_NO_POSITION;
    }
    if (!board_sd_mounted()) {
        return SVC_MESH_TX_BUSY;
    }
    const uint32_t now = (uint32_t)time(NULL);
    lock();
    const mesh_wp_t *held = mesh_wps_find(w->id);
    /* Published definitions keep their destination. */
    if (held && !held->local_only) {
        unlock();
        return SVC_MESH_TX_NOT_ALLOWED;
    }
    if (w->id == 0) {
        do {
            w->id = esp_random();
        } while (w->id <= 255 || mesh_wps_find(w->id) || mesh_wps_tombstoned(w->id, now));
    }
    char *backup = malloc(MESH_WPS_TEXT_MAX);
    if (!backup || !mesh_wps_format(backup, MESH_WPS_TEXT_MAX)) {
        free(backup);
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    w->local_only = true;
    w->dm_node = 0;
    if (!held && !w->profile) {
        w->profile = s_radio_profile;
    }
    w->tx = MESH_WP_TX_NONE;
    w->pkt_id = 0;
    w->locked_to = 0;
    const bool ok = mesh_wps_put_local(w, now) && mesh_wps_save();
    if (!ok) {
        mesh_wps_restore(backup);
    }
    free(backup);
    unlock();
    return ok ? SVC_MESH_TX_OK : SVC_MESH_TX_BUSY;
}

bool svc_mesh_geofence_alerts(uint32_t id, uint8_t alerts, mesh_gf_target_t target)
{
    if (!board_sd_mounted()) {
        return false;
    }
    lock();
    const mesh_wp_t *held = mesh_wps_find(id);
    if (!held) {
        unlock();
        return false;
    }
    const uint8_t old_alerts = held->alerts;
    const mesh_gf_target_t old_target = held->target;
    const bool ok = mesh_wps_set_alerts(id, alerts, target) && mesh_wps_save();
    if (!ok) {
        mesh_wps_set_alerts(id, old_alerts, old_target);
    }
    unlock();
    return ok;
}

void svc_mesh_geofence_summary(uint32_t id, mesh_gf_summary_t *out)
{
    lock();
    mesh_gf_summary(id, (uint64_t)esp_timer_get_time() / 1000, out);
    unlock();
}

int svc_mesh_geofence_positions(uint32_t id, int start, mesh_gf_watch_t *out, int cap)
{
    lock();
    const int total = mesh_gf_watches(id, (uint64_t)esp_timer_get_time() / 1000, start, out, cap);
    unlock();
    return total;
}

int svc_mesh_geofence_history(uint32_t id, mesh_gf_event_t *out, int cap)
{
    if (!out || cap <= 0) {
        return 0;
    }
    int n = 0;
    lock();
    for (int i = 0; i < mesh_gf_history_count() && n < cap; i++) {
        mesh_gf_event_t event;
        if (mesh_gf_history_at(i, &event) && (!id || event.zone == id)) {
            out[n++] = event;
        }
    }
    unlock();
    return n;
}

/* Use the actual Data envelope, signature policy and cipher overhead. A zone
 * must fit intact; geometry and required signatures are never silently dropped. */
static bool wp_fits(const txq_item_t *it, bool direct)
{
    const mesh_channel_t *ch = direct ? &s_channels[0] : conv_channel(&it->conv);
    if (!ch) {
        return false;
    }
    uint8_t signature[64] = {0};
    uint8_t plain[MESH_MAX_PAYLOAD_LEN];
    mesh_header_t h = {.from = s_node_num, .to = direct ? it->conv.node : MESH_NODE_BROADCAST};
    mesh_data_t d = {.portnum = MESH_PORT_WAYPOINT,
        .payload = it->wp_payload,
        .payload_len = it->wp_len,
        .has_bitfield = true};
    if (s_has_key && mesh_should_sign(s_signature_policy, ch->use_aead, &h, &d)) {
        d.signature = signature;
        d.signature_len = sizeof signature;
    }
    size_t overhead;
    if (direct) {
        overhead = MESH_PKC_OVERHEAD;
    } else if (ch->use_aead) {
        overhead = MESH_AEAD_TAG_LEN;
    } else {
        overhead = 0;
    }
    return mesh_data_encode(&d, plain, sizeof plain - overhead) != 0;
}

static svc_mesh_tx_t wp_queue(const mesh_wp_t *w, uint32_t expire_wire, uint32_t locked_to, uint32_t pkt_id)
{
    txq_item_t it;
    if (!wp_build_item(w, expire_wire, locked_to, pkt_id, &it)) {
        return SVC_MESH_TX_TOO_LONG;
    }
    if (!wp_fits(&it, false)) {
        return SVC_MESH_TX_TOO_LONG;
    }
    return txq_push_locked(&it);
}

svc_mesh_tx_t svc_mesh_waypoint_send(mesh_wp_t *w)
{
    if (!w) {
        return SVC_MESH_TX_TOO_LONG;
    }
    if (!s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    /* A pin needs a place. (0,0) is a real spot in the Gulf of Guinea and never
     * what a person meant: it is what an unset position looks like. */
    if (!mesh_wp_geometry_valid(w) || (!mesh_wp_has_area(w) && !w->lat && !w->lon)) {
        return SVC_MESH_TX_NO_POSITION;
    }
    if (w->name[0] == '\0' || strlen(w->name) >= MESH_WP_NAME_MAX || strlen(w->desc) >= MESH_WP_DESC_MAX) {
        return SVC_MESH_TX_TOO_LONG;
    }
    const mesh_conv_t conv = {.dm = false, .channel = w->channel};
    if (!conv_channel(&conv)) {
        return SVC_MESH_TX_NO_CHANNEL;
    }

    const uint32_t now = (uint32_t)time(NULL);
    lock();
    const mesh_wp_t *held = w->id ? mesh_wps_find(w->id) : NULL;
    if (held && !mesh_wp_can_modify(held, s_node_num)) {
        unlock();
        return SVC_MESH_TX_NOT_ALLOWED;
    }
    if (w->id == 0) {
        /* Above 255 as iOS does, and never one we hold or have deleted. */
        do {
            w->id = esp_random();
        } while (w->id <= 255 || mesh_wps_find(w->id) || mesh_wps_tombstoned(w->id, now));
    }
    if (!mesh_wps_has_room(w->id, now)) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    uint32_t pkt = esp_random();
    if (pkt == 0) {
        pkt = 1;
    }
    w->locked_to = w->locked_to ? s_node_num : 0;
    const svc_mesh_tx_t r = wp_queue(w, w->expire_s ? w->expire_s : MESH_WP_EXPIRE_NEVER, w->locked_to, pkt);
    if (r != SVC_MESH_TX_OK) {
        unlock();
        return r;
    }
    w->from = 0;
    w->local_only = false;
    w->profile = s_radio_profile;
    svc_mesh_channel_name(w->channel, w->source_channel, sizeof w->source_channel);
    w->dm_node = 0;                 /* out on a channel, whatever it was before */
    w->pkt_id = pkt;
    w->tx = MESH_WP_TX_QUEUED;
    mesh_wps_put_local(w, now);     /* room was checked above */
    unlock();
    s_dirty = true;
    return SVC_MESH_TX_OK;
}

/* Is there already a direct conversation with this node? */
static bool have_direct_chat(uint32_t node)
{
    const mesh_node_t *n = mesh_nodedb_find(node);
    if (n && n->has_chat) {
        return true;
    }
    for (int i = mesh_msgs_count() - 1; i >= 0; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m && m->conv.dm && m->conv.node == node) {
            return true;
        }
    }
    return false;
}

/* The checks every private send shares. Not under the lock. */
static svc_mesh_tx_t direct_checks(uint32_t node)
{
    if (!s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    /* Only a person we already talk to: a private pin is a message, and it
     * appears in that conversation. Enforced here as well as by the screens, so
     * no caller can open a chat with somebody by handing them a pin. */
    if (node == 0 || node == MESH_NODE_BROADCAST || !have_direct_chat(node)) {
        return SVC_MESH_TX_NO_CHAT;
    }
    if (!mesh_nodedb_messageable(node)) {
        return SVC_MESH_TX_UNMESSAGEABLE;
    }
    if (!svc_mesh_can_dm(node)) {
        return SVC_MESH_TX_NO_KEY;
    }
    const mesh_conv_t conv = {.dm = true, .node = node};
    if (!conv_channel(&conv)) {
        return SVC_MESH_TX_NO_CHANNEL;
    }
    return SVC_MESH_TX_OK;
}

/* Queue `pin` to `node`, sealed, and record the message that carries its delivery
 * state. Called with the service lock held; leaves it held. */
static svc_mesh_tx_t direct_queue_locked(const mesh_wp_t *pin, uint32_t node, uint32_t lock_to, uint32_t now)
{
    const mesh_conv_t conv = {.dm = true, .node = node};
    if (!greeted(node)) {
        txq_item_t hello;
        memset(&hello, 0, sizeof hello);
        hello.nodeinfo = true;
        hello.to = node;
        hello.want_response = true;
        hello.id = esp_random();
        if (txq_push_locked(&hello) == SVC_MESH_TX_OK) {
            greet_remember(node);
        }
    }
    txq_item_t it;
    uint32_t pkt = esp_random();
    while (pkt == 0 || pending_find(pkt) >= 0) {
        pkt = esp_random();
    }
    int pending_slot = -1;
    for (int i = 0; i < DM_PENDING_SLOTS; i++) {
        if (!s_dm_pending[i].active) {
            pending_slot = i;
            break;
        }
    }
    if (pending_slot < 0) {
        return SVC_MESH_TX_BUSY;
    }
    if (!wp_build_item(pin, pin->expire_s ? pin->expire_s : MESH_WP_EXPIRE_NEVER, lock_to, pkt, &it)) {
        return SVC_MESH_TX_TOO_LONG;
    }
    it.conv = conv;
    if (!wp_fits(&it, true)) {
        return SVC_MESH_TX_TOO_LONG;
    }
    const svc_mesh_tx_t r = txq_push_locked(&it);
    if (r != SVC_MESH_TX_OK) {
        return r;
    }

    /* The message that carries the delivery state, exactly as text does. */
    char text[MESH_TEXT_MAX];
    snprintf(text, sizeof text, "\xF0\x9F\x93\x8D %s", pin->name);
    mesh_hist_t *m = mesh_msgs_add_tx_ref(&conv, pkt, now, text, 0, false);
    if (m) {
        m->wp_id = pin->id;
    }
    s_dm_pending[pending_slot].frame_len = 0;
    s_dm_pending[pending_slot].item = it;
    s_dm_pending[pending_slot].deadline_us = 0;
    s_dm_pending[pending_slot].attempts = 0;
    s_dm_pending[pending_slot].queued = true;
    s_dm_pending[pending_slot].active = true;
    return SVC_MESH_TX_OK;
}

svc_mesh_tx_t svc_mesh_waypoint_share(uint32_t id, uint32_t node)
{
    const svc_mesh_tx_t chk = direct_checks(node);
    if (chk != SVC_MESH_TX_OK) {
        return chk;
    }

    const uint32_t now = (uint32_t)time(NULL);
    lock();
    const mesh_wp_t *held = mesh_wps_find(id);
    if (!held || !mesh_wp_active(held, now)) {
        unlock();
        return SVC_MESH_TX_NO_SUCH;
    }
    /* Their copy is keyed on the same id, so it is the same pin. The lock only
     * survives when it is ours to assert: a packet that names somebody else as
     * owner is refused at the far end, so a pin locked to another node goes as an
     * open copy (and is ignored by anybody who already holds the locked one). */
    const mesh_wp_t pin = *held;
    const svc_mesh_tx_t r =
        direct_queue_locked(&pin, node, pin.locked_to == s_node_num ? s_node_num : 0, now);
    unlock();
    if (r == SVC_MESH_TX_OK) {
        s_dirty = true;
    }
    return r;
}

svc_mesh_tx_t svc_mesh_waypoint_publish(uint32_t id, uint8_t channel)
{
    if (!s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    const uint32_t now = (uint32_t)time(NULL);
    lock();
    const mesh_wp_t *held = mesh_wps_find(id);
    if (!held || !mesh_wp_active(held, now)) {
        unlock();
        return SVC_MESH_TX_NO_SUCH;
    }
    mesh_wp_t copy = *held;
    copy.channel = channel;
    uint32_t pkt = esp_random();
    if (!pkt) {
        pkt = 1;
    }
    const svc_mesh_tx_t result = wp_queue(&copy, copy.expire_s ? copy.expire_s : MESH_WP_EXPIRE_NEVER,
        copy.locked_to == s_node_num ? s_node_num : 0, pkt);
    unlock();
    return result;
}

svc_mesh_tx_t svc_mesh_waypoint_send_to(mesh_wp_t *w, uint32_t node)
{
    if (!w) {
        return SVC_MESH_TX_TOO_LONG;
    }
    if (!mesh_wp_geometry_valid(w) || (!mesh_wp_has_area(w) && !w->lat && !w->lon)) {
        return SVC_MESH_TX_NO_POSITION;
    }
    if (w->name[0] == '\0' || strlen(w->name) >= MESH_WP_NAME_MAX || strlen(w->desc) >= MESH_WP_DESC_MAX) {
        return SVC_MESH_TX_TOO_LONG;
    }
    const svc_mesh_tx_t chk = direct_checks(node);
    if (chk != SVC_MESH_TX_OK) {
        return chk;
    }

    const uint32_t now = (uint32_t)time(NULL);
    lock();
    const mesh_wp_t *held = w->id ? mesh_wps_find(w->id) : NULL;
    if (held && !mesh_wp_can_modify(held, s_node_num)) {
        unlock();
        return SVC_MESH_TX_NOT_ALLOWED;
    }
    if (w->id == 0) {
        do {
            w->id = esp_random();
        } while (w->id <= 255 || mesh_wps_find(w->id) || mesh_wps_tombstoned(w->id, now));
    }
    if (!mesh_wps_has_room(w->id, now)) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    w->locked_to = w->locked_to ? s_node_num : 0;
    w->from = 0;
    /* OURS, AND NEVER ON A CHANNEL: there is no broadcast to track, so it has no
     * transmit state of its own -- the message in the chat carries the delivery. */
    w->tx = MESH_WP_TX_NONE;
    w->pkt_id = 0;
    w->dm_node = node;              /* so an edit goes back to the same person */
    w->local_only = false;
    w->profile = s_radio_profile;
    const svc_mesh_tx_t r = direct_queue_locked(w, node, w->locked_to, now);
    if (r != SVC_MESH_TX_OK) {
        unlock();
        return r;
    }
    mesh_wps_put_local(w, now);      /* room was checked above */
    unlock();
    s_dirty = true;
    return SVC_MESH_TX_OK;
}

svc_mesh_tx_t svc_mesh_waypoint_delete(uint32_t id, bool everyone)
{
    const uint32_t now = (uint32_t)time(NULL);
    lock();
    const mesh_wp_t *held = mesh_wps_find(id);
    if (!held) {
        unlock();
        return SVC_MESH_TX_OK;
    }
    if (everyone) {
        if (!mesh_wp_can_modify(held, s_node_num)) {
            unlock();
            return SVC_MESH_TX_NOT_ALLOWED;
        }
        const mesh_conv_t conv = {.dm = false, .channel = held->channel};
        if (!conv_channel(&conv)) {
            unlock();
            return SVC_MESH_TX_NO_CHANNEL;
        }
        if (!s_configured) {
            unlock();
            return SVC_MESH_TX_NO_RADIO;
        }
        uint32_t pkt = esp_random();
        if (pkt == 0) {
            pkt = 1;
        }
        /* The same id with expire = 1: what iOS sends, and what every client
         * reads as a retraction. Nothing is deleted here if it cannot be queued
         * -- "for everyone" that reached nobody would be a lie. */
        const svc_mesh_tx_t r = wp_queue(held, 1, held->locked_to, pkt);
        if (r != SVC_MESH_TX_OK) {
            unlock();
            return r;
        }
    }
    mesh_wps_delete(id, now);
    unlock();
    s_dirty = true;
    refresh_wp_notes(false);
    return SVC_MESH_TX_OK;
}

void svc_mesh_waypoint_seen(uint32_t id)
{
    lock();
    const bool any = mesh_wps_mark_seen(id);
    unlock();
    if (any) {
        s_dirty = true;
        refresh_wp_notes(false);
    }
    char ref[16];
    if (id) {
        snprintf(ref, sizeof ref, "w%08x", (unsigned)id);
    } else {
        snprintf(ref, sizeof ref, "wall");
    }
    os_notify_drop_ref("meshtastic", ref);
}

void svc_mesh_touch(void)
{
    s_dirty = true;
}

svc_mesh_tx_t svc_mesh_announce(void)
{
    txq_item_t it;
    memset(&it, 0, sizeof it);
    it.nodeinfo = true;
    it.id = esp_random();
    return txq_push(&it);
}

static void nodeinfo_tick(void)
{
    if (s_nodeinfo_queued || esp_timer_get_time() < s_nodeinfo_next_us || !routine_allowed()) {
        return;
    }
    txq_item_t it = {.nodeinfo = true, .automatic = true, .id = esp_random()};
    if (txq_push(&it) == SVC_MESH_TX_OK) {
        s_nodeinfo_queued = true;
    }
}

static void position_tick(void)
{
    const bool want_gnss = s_position_enabled && s_position_channel >= 0 && svc_gnss_enabled();
    if (want_gnss && !s_position_gnss_held) {
        svc_gnss_acquire();
        s_position_gnss_held = true;
    } else if (!want_gnss && s_position_gnss_held) {
        svc_gnss_release();
        s_position_gnss_held = false;
    }
    if (!routine_allowed() || !want_gnss || !svc_gnss_recent_fix(5000) || s_position_queued ||
        s_position_precision == 0 || s_position_precision > 32 ||
        esp_timer_get_time() < s_position_retry_after_us) {
        return;
    }

    gnss_state_t fix;
    svc_gnss_state(&fix);
    if (!fix.valid || fix.fix == GNSS_FIX_NONE || !isfinite(fix.lat) || !isfinite(fix.lon) ||
        fabs(fix.lat) > 90.0 || fabs(fix.lon) > 180.0) {
        return;
    }
    const int32_t lat = (int32_t)llround(fix.lat * 1e7);
    const int32_t lon = (int32_t)llround(fix.lon * 1e7);
    const uint32_t now_s = (uint32_t)(esp_timer_get_time() / 1000000LL);
    mesh_pos_when_t when = s_position_when;
    const uint32_t maximum = effective_interval(when.max_interval_s);
    const uint32_t minimum = effective_interval(when.min_interval_s);
    when.max_interval_s = maximum;
    when.min_interval_s = minimum;
    if (!mesh_position_should_send(&when, s_position_ever_sent, s_position_last_lat, s_position_last_lon,
            s_position_last_s, lat, lon, now_s)) {
        return;
    }

    txq_item_t it = {0};
    it.position = it.automatic = true;
    it.conv.channel = it.position_channel = (uint8_t)s_position_channel;
    it.id = esp_random();
    it.raw_latitude_i = lat;
    it.raw_longitude_i = lon;
    it.latitude_i = mesh_position_truncate(lat, s_position_precision);
    it.longitude_i = mesh_position_truncate(lon, s_position_precision);
    it.precision_bits = s_position_precision;
    if (txq_push(&it) == SVC_MESH_TX_OK) {
        s_position_queued = true;
    }
}

/* The device metrics the selected fields ask for, from what can be read.
 * A battery reading is NULL when it could not be read. */
static void device_metrics_fill(
    mesh_device_metrics_t *m, uint8_t fields, const board_battery_t *bat, int64_t now)
{
    if ((fields & MESH_TELEM_BATTERY) && bat) {
        if (!bat->present && bat->external) {
            m->has_battery = true;
            m->battery_level = 101;
        } else if (bat->present && bat->percent >= 0 && bat->percent <= 100) {
            m->has_battery = true;
            m->battery_level = (uint32_t)bat->percent;
        }
    }
    if ((fields & MESH_TELEM_VOLTAGE) && bat && bat->present && bat->voltage_mv > 0) {
        m->has_voltage = true;
        m->voltage = bat->voltage_mv / 1000.0f;
    }
    if (fields & MESH_TELEM_CHANNEL) {
        m->has_channel_utilization = true;
        m->channel_utilization = mesh_phy()->channel_utilization_pct();
    }
    if (fields & MESH_TELEM_AIRTIME) {
        m->has_air_util_tx = true;
        m->air_util_tx = mesh_phy()->air_util_tx_pct();
    }
    if (fields & MESH_TELEM_UPTIME) {
        m->has_uptime = true;
        m->uptime_seconds = (uint32_t)(now / 1000000LL);
    }
}
/* Queue one kind of report (0 device, 1 power), or retry later when there
 * is nothing to say or no room. */
static void telemetry_queue(
    unsigned kind, uint8_t fields, uint32_t revision, const board_battery_t *bat, int64_t now)
{
    txq_item_t it = {.telemetry = true,
        .automatic = true,
        .telemetry_power = kind != 0,
        .telemetry_revision = revision,
        .id = esp_random()};
    bool available;
    if (kind) {
        if (bat && bat->present && bat->current_ma >= 0) {
            it.power_metrics.has_current = true;
            it.power_metrics.current_ma = (float)bat->current_ma;
        }
        available = it.power_metrics.has_current;
    } else {
        device_metrics_fill(&it.metrics, fields, bat, now);
        available = it.metrics.has_battery || it.metrics.has_voltage || it.metrics.has_channel_utilization ||
                    it.metrics.has_air_util_tx || it.metrics.has_uptime;
    }
    lock();
    if (revision == s_telemetry.revision) {
        if (available && txq_push_locked(&it) == SVC_MESH_TX_OK) {
            s_telemetry.queued[kind] = true;
        } else {
            s_telemetry.next_us[kind] = now + TELEMETRY_RETRY_US;
        }
    }
    unlock();
}
static void telemetry_tick(void)
{
    if (!routine_allowed()) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    lock();
    const uint8_t fields = s_telemetry.fields;
    const uint32_t revision = s_telemetry.revision;
    const bool due[2] = {
        s_telemetry.enabled && (fields & MESH_TELEM_DEVICE) && !s_telemetry.queued[0] &&
            now >= s_telemetry.next_us[0],
        s_telemetry.enabled && (fields & MESH_TELEM_CURRENT) && !s_telemetry.queued[1] &&
            now >= s_telemetry.next_us[1],
    };
    unlock();
    if (!due[0] && !due[1]) {
        return;
    }
    board_battery_t bat;
    const bool have_bat = board_battery_read(&bat);
    for (unsigned kind = 0; kind < 2; kind++) {
        if (due[kind]) {
            telemetry_queue(kind, fields, revision, have_bat ? &bat : NULL, now);
        }
    }
}

#include "mesh_queries.inc"

#ifdef AETHER_SIM
void svc_mesh_test_due_telemetry(void)
{
    lock();
    s_telemetry.next_us[0] = s_telemetry.next_us[1] = 0;
    unlock();
}
void svc_mesh_test_telemetry_inspect(bool queued[2], uint32_t next_s[2])
{
    const int64_t now = esp_timer_get_time();
    lock();
    for (int i = 0; i < 2; i++) {
        queued[i] = s_telemetry.queued[i];
        next_s[i] = s_telemetry.next_us[i] > now ? (uint32_t)((s_telemetry.next_us[i] - now) / 1000000LL) : 0;
    }
    unlock();
}
void svc_mesh_test_telemetry_hold(bool hold)
{
    lock();
    s_telemetry_test_hold = hold;
    unlock();
}
void svc_mesh_test_ack_state(uint32_t id, unsigned *attempts, bool *timer, bool expire)
{
    lock();
    const int i = pending_find(id);
    if (attempts) {
        *attempts = i >= 0 ? s_dm_pending[i].attempts : 0;
    }
    if (timer) {
        *timer = i >= 0 && s_dm_pending[i].deadline_us > 0;
    }
    if (expire && i >= 0 && s_dm_pending[i].deadline_us > 0) {
        s_dm_pending[i].deadline_us = esp_timer_get_time() - 1;
    }
    unlock();
}
void svc_mesh_test_due_status(void)
{
    s_status_next_us = 0;
}
#endif

static void status_tick(void)
{
    const int64_t now = esp_timer_get_time();
    txq_item_t it = {0};
    lock();
    if (s_status_queued || now < s_status_next_us) {
        unlock();
        return;
    }
    if (s_status[0] == '\0' && !s_status_clear) {
        /* Nothing to say: asleep until svc_mesh_set_status() wakes it. */
        s_status_next_us = INT64_MAX;
        unlock();
        return;
    }
    snprintf(it.text, sizeof it.text, "%s", s_status);
    s_status_dirty = false;
    unlock();
    it.status = true;
    it.id = esp_random();
    if (txq_push(&it) == SVC_MESH_TX_OK) {
        s_status_queued = true;
    } else {
        s_status_next_us = now + STATUS_RETRY_US;
    }
}

/* The banner for a beacon: who invites, to what, in their words. */
static void beacon_note(const svc_mesh_beacon_t *e)
{
    char title[48];
    char body[OS_NOTE_BODY_LEN];
    char ref[16];
    if (e->beacon.has_channel && e->beacon.channel.name[0]) {
        snprintf(title, sizeof title, "%s · %s", T(T_BEACON_TITLE), e->beacon.channel.name);
    } else {
        snprintf(title, sizeof title, "%s", T(T_BEACON_TITLE));
    }
    if (e->beacon.message[0]) {
        snprintf(body, sizeof body, "%s", e->beacon.message);
    } else {
        snprintf(
            body, sizeof body, T(T_BEACON_INVITE), e->beacon.channel.name[0] ? e->beacon.channel.name : "—");
    }
    snprintf(ref, sizeof ref, "b%08x", (unsigned)e->id);
    os_notify_post_ref("meshtastic", OS_NOTE_INFO, title, body, ref);
}

bool svc_mesh_beacon_get(uint32_t id, svc_mesh_beacon_t *out)
{
    if (out == NULL || id == 0) {
        return false;
    }
    bool found = false;
    lock();
    for (int i = 0; i < BEACON_SLOTS && !found; i++) {
        if (s_beacons[i].id == id) {
            *out = s_beacons[i];
            found = true;
        }
    }
    unlock();
    return found;
}

void svc_mesh_set_status(const char *status)
{
    if (status == NULL) {
        status = "";
    }
    lock();
    if (strcmp(s_status, status) != 0) {
        if (status[0] == '\0' && s_status[0] != '\0') {
            s_status_clear = true;
        }
        if (status[0] != '\0') {
            s_status_clear = false;
        }
        snprintf(s_status, sizeof s_status, "%s", status);
        s_status_next_us = 0;          /* a change is news: now, not in 12 h */
        s_status_dirty = true;
    }
    unlock();
}

void svc_mesh_status_info(svc_mesh_status_info_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof *out);
    const int64_t now = esp_timer_get_time();
    lock();
    if (s_status_sent_us > 0) {
        out->sent = true;
        out->ago_s = (uint32_t)((now - s_status_sent_us) / 1000000LL);
    }
    out->on_air = s_configured;
    out->pending =
        s_configured && (s_status_queued || s_status_next_us <= now) && (s_status[0] || s_status_clear);
    if (s_configured && s_status[0] && !out->pending && s_status_next_us != INT64_MAX) {
        out->next_s = (uint32_t)((s_status_next_us - now) / 1000000LL);
    }
    unlock();
}

svc_mesh_tx_t svc_mesh_trace_start(uint32_t node)
{
    if (node == 0 || node == MESH_NODE_BROADCAST || node == s_node_num) {
        return SVC_MESH_TX_TOO_LONG;
    }
    mesh_conv_t primary = {.channel = 0};
    if (!conv_channel(&primary)) {
        return SVC_MESH_TX_NO_CHANNEL;
    }
    txq_item_t it;
    memset(&it, 0, sizeof it);
    it.trace = true;
    it.to = node;
    it.id = esp_random();
    if (it.id == 0) {
        it.id = 1;
    }
    if (!s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    if (mesh_phy()->airtime_ms() >= mesh_region_duty_limit_ms(s_radio.region)) {
        return SVC_MESH_TX_DUTY_SPENT;
    }
    lock();
    if (s_txq_count >= TXQ_SLOTS - 1) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    const mesh_node_t *known = mesh_nodedb_find(node);
    if ((!known || (!known->long_name[0] && !known->short_name[0])) && s_txq_count + 2 < TXQ_SLOTS) {
        /* Deliver our public identity before tracing an unknown peer. Some
         * stock peers need our key before they can address a response to us.
         * The trace remains the next queued packet and still works if the
         * queue had room only for that one packet. */
        txq_item_t hello = {0};
        hello.nodeinfo = true;
        hello.want_response = true;
        hello.to = node;
        hello.id = esp_random();
        hello.queued_us = esp_timer_get_time();
        s_txq[(s_txq_head + s_txq_count) % TXQ_SLOTS] = hello;
        s_txq_count++;
    }
    const uint32_t rev = s_trace.revision + 1;
    memset(&s_trace, 0, sizeof s_trace);
    s_trace.state = SVC_MESH_TRACE_QUEUED;
    s_trace.target = node;
    s_trace.request_id = it.id;
    s_trace.revision = rev;
    s_trace.return_hops = -1;
    s_trace_sent_us = 0;
    it.queued_us = esp_timer_get_time();
    s_txq[(s_txq_head + s_txq_count) % TXQ_SLOTS] = it;
    s_txq_count++;
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
    unlock();
    return SVC_MESH_TX_OK;
}

void svc_mesh_trace_snapshot(svc_mesh_trace_t *out)
{
    if (!out) {
        return;
    }
    lock();
    trace_expire_locked();
    *out = s_trace;
    out->seconds_remaining = 0;
    if (out->state == SVC_MESH_TRACE_WAITING && s_trace_sent_us > 0) {
        const int64_t elapsed = esp_timer_get_time() - s_trace_sent_us;
        if (elapsed < TRACE_TIMEOUT_US) {
            out->seconds_remaining = (uint8_t)((TRACE_TIMEOUT_US - elapsed + 999999LL) / 1000000LL);
        }
    }
    unlock();
}

#ifdef AETHER_SIM
void svc_mesh_test_age_trace(uint32_t seconds)
{
    lock();
    if (s_trace.state == SVC_MESH_TRACE_WAITING) {
        s_trace_sent_us = esp_timer_get_time() - (int64_t)seconds * 1000000LL;
    }
    unlock();
}
#endif

svc_mesh_tx_t svc_mesh_request_nodeinfo(uint32_t node)
{
    if (node == 0 || node == MESH_NODE_BROADCAST || node == s_node_num) {
        return SVC_MESH_TX_TOO_LONG;
    }
    txq_item_t it;
    memset(&it, 0, sizeof it);
    it.nodeinfo = true;
    it.nodeinfo_request = true;
    it.want_response = true;
    it.to = node;
    it.id = esp_random();
    return txq_push(&it);
}

bool svc_mesh_request_recent_nodeinfo(uint32_t node)
{
    const mesh_node_t *known = mesh_nodedb_find(node);
    const uint32_t now = (uint32_t)time(NULL);
    if (!known || !known->last_heard_s || now < known->last_heard_s || now - known->last_heard_s >= 300) {
        ESP_LOGD(TAG, "skip automatic NodeInfo !%08x: not heard in 5 minutes", (unsigned)node);
        return false;
    }
    return request_nodeinfo_throttled(node, false);
}

/* --- the supervisor ------------------------------------------------------- */

static bool should_run(void)
{
    return !os_airplane() && os_radio_on(OS_RADIO_MESH);
}

/* THE CHANNEL NAMES, WITHOUT THE RADIO. build_radio_cfg() fills s_channels only
 * when the radio comes up, so with Meshtastic switched off the map card and the
 * notification would say "Ch 0" for a channel called #LongFast. Read once here,
 * on this task (which is sized for mesh_config_load()) and before the loop. */
static void channel_names_prime(void)
{
    EXT_RAM_BSS_ATTR static mesh_config_t cfg;
    if (!mesh_config_load(&cfg)) {
        mesh_config_defaults(&cfg, 0);
    }
    mesh_config_reprepare(&cfg);
    s_radio_profile = mesh_config_profile_id(&cfg);
    lock();
    s_online_nodes = 0;
    s_air_tick_us = 0;
    unlock();
    s_congestion_control = cfg.congestion_control;
    s_adaptive_hops = cfg.adaptive_hops;
    mesh_phy()->congestion_control(cfg.congestion_control);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        s_channels[i] = cfg.channels[i];
    }
    s_channel_n = MESH_CHANNEL_SLOTS;
}

#define GEOFENCE_EVENTS "/sdcard/Meshtastic/geofence-events.txt"

static void geofence_history_load(void)
{
    static bool loaded;
    if (loaded || !board_sd_mounted()) {
        return;
    }
    loaded = true;
    FILE *f = fopen(GEOFENCE_EVENTS, "r");
    if (!f) {
        f = fopen(GEOFENCE_EVENTS ".bak", "r");
    }
    if (!f) {
        return;
    }
    char line[160];
    while (fgets(line, sizeof line, f)) {
        unsigned zone;
        unsigned node;
        unsigned profile;
        unsigned stamp;
        unsigned self;
        unsigned entered;
        int lat;
        int lon;
        if (sscanf(line, "%x %x %x %u %d %d %u %u", &zone, &node, &profile, &stamp, &lat, &lon, &self,
                &entered) != 8 ||
            !zone || self > 1 || entered > 1 || lat < -900000000 || lat > 900000000 || lon < -1800000000 ||
            lon > 1800000000) {
            continue;
        }
        const mesh_gf_event_t e = {.zone = zone,
            .node = node,
            .profile = profile,
            .time_s = stamp,
            .lat = lat,
            .lon = lon,
            .self = self,
            .entered = entered};
        lock();
        mesh_gf_history_restore(&e);
        unlock();
    }
    fclose(f);
}

static void geofence_history_save(void)
{
    if (!board_sd_mounted() || !os_storage_ensure_parent(GEOFENCE_EVENTS)) {
        return;
    }
    FILE *f = fopen(GEOFENCE_EVENTS ".tmp", "w");
    if (!f) {
        return;
    }
    bool ok = true;
    for (int i = MESH_GF_HISTORY - 1; i >= 0; i--) {
        mesh_gf_event_t e;
        lock();
        const bool found = mesh_gf_history_at(i, &e);
        unlock();
        if (!found) {
            continue;
        }
        if (fprintf(f, "%08x %08x %08x %u %d %d %u %u\n", (unsigned)e.zone, (unsigned)e.node,
                (unsigned)e.profile, (unsigned)e.time_s, (int)e.lat, (int)e.lon, e.self, e.entered) < 0) {
            ok = false;
        }
    }
    if (fclose(f) != 0) {
        ok = false;
    }
    if (ok) {
        FILE *current = fopen(GEOFENCE_EVENTS, "r");
        if (current) {
            fclose(current);
            if (remove(GEOFENCE_EVENTS ".bak") != 0 && errno != ENOENT) {
                ok = false;
            }
            if (ok && rename(GEOFENCE_EVENTS, GEOFENCE_EVENTS ".bak") != 0) {
                ok = false;
            }
        } else if (errno != ENOENT) {
            ok = false;
        }
        if (ok && rename(GEOFENCE_EVENTS ".tmp", GEOFENCE_EVENTS) != 0) {
            rename(GEOFENCE_EVENTS ".bak", GEOFENCE_EVENTS);
            ok = false;
        }
    }
    if (!ok) {
        remove(GEOFENCE_EVENTS ".tmp");
    }
}

static void geofence_tick(void)
{
    const uint32_t now = (uint32_t)time(NULL);
    const uint64_t ms = (uint64_t)esp_timer_get_time() / 1000;
    svc_mesh_waypoints_load();
    geofence_history_load();
    lock();
    mesh_gf_tick(ms, now);
    const bool want = mesh_gf_wants_self(now) && svc_gnss_enabled() && board_sd_mounted();
    unlock();
    if (want != s_geofence_hold) {
        if (want) {
            svc_gnss_acquire();
        } else {
            svc_gnss_release();
            lock();
            mesh_gf_suspend(true);
            unlock();
        }
        s_geofence_hold = want;
    }
    bool fresh = false;
    if (want && svc_gnss_recent_fix(MESH_GF_SELF_AGE_MS)) {
        gnss_state_t gps;
        svc_gnss_state(&gps);
        if (gps.valid && gps.fix != GNSS_FIX_NONE && isfinite(gps.lat) && isfinite(gps.lon) &&
            fabs(gps.lat) <= 90 && fabs(gps.lon) <= 180) {
            fresh = true;
            lock();
            /* Local monitoring never enables position broadcasts. HDOP is not
             * a metre-valued accuracy estimate, so it is not passed as one. */
            mesh_gf_position(s_node_num, true, true, s_radio_profile, (int32_t)llround(gps.lat * 1e7),
                (int32_t)llround(gps.lon * 1e7), 0, 0, ms, now);
            unlock();
        }
    }
    if (!fresh) {
        lock();
        mesh_gf_suspend(true);
        unlock();
    }
    bool changed = false;
    mesh_gf_event_t e;
    for (;;) {
        mesh_wp_t zone;
        lock();
        const bool found = mesh_gf_pop(&e);
        const mesh_wp_t *w = found ? mesh_wps_find(e.zone) : NULL;
        const bool live = w && mesh_wp_active(w, now) && (w->alerts & MESH_GF_ENABLED);
        if (live) {
            zone = *w;
        }
        unlock();
        if (!found) {
            break;
        }
        changed = true;
        if (!live) {
            continue;
        }
        char body[OS_NOTE_BODY_LEN];
        char ref[16];
        char who[48];
        char fallback[32];
        const mesh_node_t *node = e.self ? NULL : mesh_nodedb_find(e.node);
        if (node) {
            snprintf(who, sizeof who, "%s", mesh_nodedb_name(node, fallback, sizeof fallback));
        } else {
            snprintf(who, sizeof who, "!%08x", (unsigned)e.node);
        }
        if (e.self) {
            snprintf(body, sizeof body, T(e.entered ? T_GF_SELF_ENTER : T_GF_SELF_EXIT), zone.name);
        } else {
            snprintf(body, sizeof body, T(e.entered ? T_GF_ENTER : T_GF_EXIT), who, zone.name);
        }
        snprintf(ref, sizeof ref, "g%08x", (unsigned)e.zone);
        /* Normal notifications follow the shell's sound/silence policy. */
        os_notify_drop_ref("meshtastic", ref);
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, zone.name, body, ref);
    }
    if (changed) {
        geofence_history_save();
    }
}

static void geofence_task(void *arg)
{
    (void)arg;
    for (;;) {
        lock();
        const bool pending = s_geofence_save.pending;
        const bool local = s_geofence_save.local_save;
        mesh_wp_t draft = s_geofence_save.local;
        const uint32_t id = s_geofence_save.id;
        const uint8_t alerts = s_geofence_save.alerts;
        const mesh_gf_target_t target = s_geofence_save.target;
        unlock();
        if (pending) {
            svc_mesh_tx_t result;
            if (local) {
                result = svc_mesh_waypoint_save_local(&draft);
            } else if (svc_mesh_geofence_alerts(id, alerts, target)) {
                result = SVC_MESH_TX_OK;
            } else {
                result = SVC_MESH_TX_BUSY;
            }
            lock();
            s_geofence_save.local = draft;
            s_geofence_save.result = result;
            s_geofence_save.pending = false;
            s_geofence_save.done = true;
            unlock();
        }
        geofence_tick();
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

static void radio_follow(bool want)
{
    if (want && (!s_configured || s_want_reconfigure)) {
        s_want_reconfigure = false;
        if (s_configured) {
            radio_down();
        }
        radio_up();
    } else if (!want && s_configured) {
        radio_down();
    }
}
/* Apply a received fallback off the RX/LVGL tasks. A concurrent RTC, GNSS or
 * Internet update wins inside os_time's serialized setter. */
static void mesh_time_apply(void)
{
    lock();
    const uint32_t mesh_time = s_mesh_time_candidate;
    const int64_t mesh_time_heard = s_mesh_time_heard_us;
    s_mesh_time_candidate = 0;
    unlock();
    if (mesh_time && esp_timer_get_time() - mesh_time_heard <= 5000000LL && os_time_set_mesh_utc(mesh_time)) {
        ESP_LOGI(TAG, "clock initialized from mesh; awaiting a local authoritative source");
    }
}
/* The queued item that goes first: the most urgent, the oldest among equals. */
static int txq_best_locked(void)
{
    int best = 0;
    for (int i = 1; i < s_txq_count; i++) {
        const txq_item_t *a = &s_txq[(s_txq_head + i) % TXQ_SLOTS];
        const txq_item_t *b = &s_txq[(s_txq_head + best) % TXQ_SLOTS];
        if (tx_priority(a) < tx_priority(b)) {
            best = i;
        }
    }
    return best;
}
/* Preparation is bounded to one item per pass; radio waits and completions
 * are owned by the asynchronous PHY scheduler. False when a simulator test
 * holds the queue. */
static bool tx_dispatch(void)
{
    lock();
#ifdef AETHER_SIM
    if (s_telemetry_test_hold && s_txq[s_txq_head].telemetry) {
        unlock();
        return false;
    }
#endif
    const int best = txq_best_locked();
    txq_item_t it = s_txq[(s_txq_head + best) % TXQ_SLOTS];
    for (int i = best; i + 1 < s_txq_count; i++) {
        s_txq[(s_txq_head + i) % TXQ_SLOTS] = s_txq[(s_txq_head + i + 1) % TXQ_SLOTS];
    }
    s_txq_count--;
    s_tx_preparing = true;
    unlock();
    if (it.queued_us && esp_timer_get_time() - it.queued_us > (int64_t)MESH_ACCESS_WAIT_MS * 1000) {
        lock();
        s_last_tx_state = MESH_ACCESS_EXPIRED;
        s_expired_tx++;
        unlock();
        tx_failed(&it);
    } else {
        tx_one(&it);
    }
    lock();
    s_tx_preparing = false;
    unlock();
    return true;
}
/* SAVED FROM HERE, NOT FROM THE RECEIVE PATH. Writing flash inside the radio
 * callback would put a filesystem in the way of the next packet, and a busy
 * mesh would rewrite the same file several times a second. A minute's worth
 * of node list is a cheap thing to lose. */
static void save_tick(int64_t *next_save_us)
{
    if (!s_dirty || esp_timer_get_time() < *next_save_us) {
        return;
    }
    *next_save_us = esp_timer_get_time() + 60000000LL;
    s_dirty = false;
    mesh_nodedb_save();
    mesh_msgs_save();
    lock();
    const int gone = mesh_wps_prune((uint32_t)time(NULL));
    unlock();
    lock();
    mesh_wps_save();
    unlock();
    if (gone) {
        refresh_wp_notes(false);
    }
}
static void routine_ticks(void)
{
    tx_results();
    air_policy_tick();
    pending_tick();
    paging_tick();
    nodeinfo_tick();
    position_tick();
    telemetry_tick();
    beacon_tick();
    status_tick();
    query_answers_tick();
}
static void mesh_task(void *arg)
{
    (void)arg;
    int64_t next_save_us = 0;
    channel_names_prime();
    /* WHICH CHIP, BEFORE ANYBODY SWITCHES IT ON. Settings offers the regions
     * and profiles the fitted radio supports, and board_lora_kind() only knows
     * after board_lora_start(), so starting the radio only when Meshtastic
     * comes on would leave the region list empty after a factory reset
     * (Meshtastic off). Identified once here, off the UI task (the
     * probe walks SX1262 then LR2021 over SPI); the chip is left asleep, which
     * is where radio_down() leaves it anyway. Settings refreshes when the
     * answer arrives (mesh_air_tick watches board_lora_kind()). */
    board_lora_start();
    for (;;) {
        svc_mesh_history_load();
        node_prune_tick();
        const bool want = should_run();
        discovery_tick(want);
        if (svc_mesh_discovery_active()) {
            xSemaphoreTake(s_kick, pdMS_TO_TICKS(100));
            continue;
        }
        radio_follow(want);
        mesh_time_apply();
        history_tick();
        if (s_configured) {
            routine_ticks();
        }
        if (s_configured && s_txq_count > 0 && tx_dispatch_ready() && !tx_dispatch()) {
            vTaskDelay(pdMS_TO_TICKS(POLL_MS));
            continue;
        }
        save_tick(&next_save_us);
        xSemaphoreTake(
            s_kick, pdMS_TO_TICKS(flight_available() == MESH_ACCESS_SLOTS && !s_txq_count ? POLL_MS : 50));
    }
}

void svc_mesh_start(void)
{
    if (s_task) {
        return;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_kick) {
        s_kick = xSemaphoreCreateBinary();
    }
    if (!s_lock || !s_kick) {
        ESP_LOGE(TAG, "cannot allocate mesh synchronization");
        return;
    }
    /* Configuration parsing, queued packet snapshots and the crypto call chain
     * share this stack. Reserve 16 KB in internal RAM; packet/history tables
     * remain in PSRAM. The TX diagnostic reports the measured low-water mark.
     * This task stays below LVGL while card writes block it. */
    xTaskCreatePinnedToCore(mesh_task, "mesh", 16384, NULL, 3, &s_task, 1);
    /* Independent of blocking LoRa airtime and of either app's lifetime. */
    xTaskCreatePinnedToCore(geofence_task, "geofence", 6144, NULL, 3, &s_geofence_task, 1);
}

bool svc_mesh_running(void)
{
    return s_configured;
}

void svc_mesh_reconfigure(void)
{
    s_want_reconfigure = true;
    if (s_kick) {
        xSemaphoreGive(s_kick);
    }
}

bool svc_mesh_channel_remove(uint8_t slot)
{
    if (slot == 0 || slot >= MESH_CHANNEL_SLOTS) {
        return false;
    }
    EXT_RAM_BSS_ATTR static mesh_config_t next;
    mesh_config_load(&next);
    memset(&next.channels[slot], 0, sizeof next.channels[0]);
    mesh_config_reprepare(&next);
    if (!mesh_config_save(&next)) {
        return false;
    }
    const mesh_conv_t conv = {.channel = slot};
    mesh_msgs_forget(&conv);
    char ref[16];
    snprintf(ref, sizeof ref, "c%u", (unsigned)slot);
    os_notify_drop_ref("meshtastic", ref);
    svc_mesh_alert_set_muted(&conv, false);
    /* Persist the deletion now; the service retries on its next save if the
     * card is temporarily unavailable. */
    mesh_msgs_save();
    svc_mesh_touch();
    svc_mesh_reconfigure();
    return true;
}

void svc_mesh_air_configure(const mesh_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    lock();
    s_congestion_control = cfg->congestion_control;
    s_adaptive_hops = cfg->adaptive_hops;
    s_hop_limit = cfg->hop_limit > MESH_HOP_MAX ? MESH_HOP_MAX : cfg->hop_limit;
    unlock();
    mesh_phy()->congestion_control(cfg->congestion_control);
}
uint32_t svc_mesh_effective_interval(uint32_t base)
{
    lock();
    const uint32_t result = effective_interval(base);
    unlock();
    return result;
}

void svc_mesh_stats(svc_mesh_stats_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->radio = s_radio_name;
    out->configured = s_configured;
    out->discovering = svc_mesh_discovery_active();
    snprintf(out->preset, sizeof out->preset, "%s", s_preset);
    out->freq_hz = s_radio.freq_hz;
    out->bandwidth_hz = s_radio.bandwidth_hz;
    out->spread_factor = s_radio.spread_factor;
    out->coding_rate = s_radio.coding_rate;
    out->tx_power_dbm = s_radio.tx_power_dbm;
    out->heard = s_heard;
    out->malformed = s_malformed;
    out->last_rssi = s_last_rssi_v;
    out->last_snr = s_last_snr_v;
    out->last_heard_us = s_last_heard_v;
    out->airtime_ms = mesh_phy()->airtime_ms();
    out->airtime_limit_ms = mesh_region_duty_limit_ms(s_radio.region);
    out->channel_util_pct = mesh_phy()->channel_utilization_pct();
    out->tx_util_pct = mesh_phy()->air_util_tx_pct();
    lock();
    out->waiting_channel = s_configured && s_waiting_channel;
    out->last_tx_state = (uint8_t)s_last_tx_state;
    out->expired_tx = s_expired_tx;
    out->automatic_hops = mesh_air_policy_hops(&s_air_policy, s_hop_limit, s_adaptive_hops);
    out->maximum_hops = s_hop_limit;
    out->hops_warm = s_air_policy.warm;
    out->congested = s_air_policy.congested;
    out->online_nodes = s_online_nodes;
    out->effective_telemetry_s = s_effective_telemetry_s;
    out->effective_position_s = s_effective_position_s;
    unlock();
}
