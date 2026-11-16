/*
 * svc_mesh — owns the LoRa radio and turns what it hears into mesh traffic.
 *
 * The piece M2 was missing. mesh_phy has a radio behind it now and the stack
 * above knows how to decode; this is what connects the two and reconciles both
 * with the radio gate, so switching Meshtastic off in the control centre stops
 * a receiver rather than only a preference.
 *
 * It receives and transmits on the selected Meshtastic channel. The service
 * owns airtime limits, retries, identity exchange and the radio lifecycle;
 * svc_mesh_stats() exposes the actual link state to the UI.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "mesh_msgs.h"
#include "mesh_discovery.h"
#include "mesh_url.h"
#include "mesh_proto.h"
#include "mesh_telemetry.h"
#include "mesh_waypoints.h"
#include "mesh_geofence.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* What the radio actually is, not what we hoped: "SX1262", "LR2021",
     * or "none". */
    const char *radio;
    bool        configured;
    bool        discovering;

    /* What it was tuned to. Frequency in Hz because 869.61875 MHz is not round. */
    char        preset[24];
    uint32_t    freq_hz;
    uint32_t    bandwidth_hz;
    uint8_t     spread_factor;
    uint8_t     coding_rate;
    int8_t      tx_power_dbm;   /* what leaves the antenna, after the PA clamp */

    /* What it has heard. `malformed` is not noise to be hidden: a rising count
     * beside a rising `heard` is a wrong coding rate or a foreign network, and
     * telling them apart is most of what a first field test is for. */
    uint32_t    heard;
    uint32_t    malformed;
    int         last_rssi;
    float       last_snr;
    int64_t     last_heard_us;  /* esp_timer, 0 when nothing yet */

    uint32_t    airtime_ms;     /* packet airtime transmitted in the rolling hour */
    uint32_t    airtime_limit_ms; /* active regional rolling-hour budget */
    float       channel_util_pct; /* all LoRa activity heard, last minute */
    float tx_util_pct;
    bool waiting_channel, hops_warm, congested;
    uint8_t last_tx_state, automatic_hops, maximum_hops;
    uint32_t expired_tx, online_nodes, effective_telemetry_s, effective_position_s;
} svc_mesh_stats_t;

void svc_mesh_start(void);
bool svc_mesh_running(void);

/* Re-read the configuration and retune. Called when Settings changes a preset
 * or a channel, because a preset that does not reach the radio is a setting
 * that lies. */
void svc_mesh_reconfigure(void);

/* Apply already-saved node-wide telemetry settings without retuning the radio.
 * Pending reports from a different selection are discarded before TX. */
void svc_mesh_telemetry_configure(const mesh_config_t *cfg);

/* Remove a secondary channel from this device: its slot is cleared and saved,
 * its conversation, unread mark and notifications go, its alert switch is
 * reset so a channel later added to the slot does not inherit it, and the
 * radio is reconfigured. One place, so Settings and the conversation's own
 * information screen cannot drift apart. The primary channel (slot 0) cannot
 * be removed: false, as for a slot out of range or a save that failed --
 * nothing is changed then. */
bool svc_mesh_channel_remove(uint8_t slot);

void svc_mesh_stats(svc_mesh_stats_t *out);
void svc_mesh_air_configure(const mesh_config_t *cfg);
uint32_t svc_mesh_effective_interval(uint32_t base_s);

/* Notification preferences are independent of the radio configuration.
 * Direct messages share one switch; channels have one switch per slot. */
bool svc_mesh_alert_muted(const mesh_conv_t *conv);
void svc_mesh_alert_set_muted(const mesh_conv_t *conv, bool muted);
void svc_mesh_refresh_notifications(void);

/* Restore nodes and messages together, once the card is available. Migrate
 * existing direct chats before pruning either store; never reload live data. */
void svc_mesh_history_load(void);
/* True while another task is restoring card history. */
bool svc_mesh_history_loading(void);
/* Apply the shared 30-day policy with a valid clock, deferring the card write.
 * Safe to request when opening Maps; skips an in-progress legacy migration. */
void svc_mesh_nodes_prune(void);
/* Keep this peer until its direct conversation is explicitly deleted. */
void svc_mesh_chat_open(uint32_t node);

/* The conversation a person is reading right now -- open, on top, with the
 * screen on and unlocked -- or NULL. Its messages are not notified: they are
 * already on screen. The app owns the "right now" and must clear it (NULL)
 * the moment that stops being true, or a message would go unannounced. */
void svc_mesh_set_viewing(const mesh_conv_t *conv);


/* --- transmitting ---------------------------------------------------------
 *
 * QUEUED, NOT SENT. The caller is the UI task and a transmit blocks for the
 * packet's whole airtime -- a couple of hundred milliseconds at SF7, seconds at
 * SF12 -- so this hands the message to the radio task and returns. What the
 * screen shows is the message in MESH_MSG_SENDING, which is the truth: it is
 * ours, it is not out yet, and nobody has acknowledged it.
 *
 * Returns false when the queue is full, the radio is not up, or the duty-cycle
 * budget is spent. Each of those is worth a different thing on screen, so the
 * caller gets a reason rather than a bare failure. */
typedef enum {
    SVC_MESH_TX_OK = 0,
    SVC_MESH_TX_NO_RADIO,     /* switched off, or no LoRa radio */
    SVC_MESH_TX_BUSY,         /* queue full */
    SVC_MESH_TX_DUTY_SPENT,   /* the 10% hour is gone */
    SVC_MESH_TX_NO_CHANNEL,   /* channel slot disabled or not configured */
    SVC_MESH_TX_NO_KEY,       /* direct message cannot be sealed for this peer */
    SVC_MESH_TX_TOO_LONG,
    SVC_MESH_TX_NOT_ALLOWED,  /* a waypoint locked to another node */
    SVC_MESH_TX_NO_POSITION,  /* a waypoint needs a place */
    SVC_MESH_TX_NO_SUCH,      /* no such (active) waypoint */
    SVC_MESH_TX_NO_CHAT,      /* no direct conversation with that node yet */
    SVC_MESH_TX_COOLDOWN,
    SVC_MESH_TX_UNMESSAGEABLE, /* peer explicitly declines user messages */
} svc_mesh_tx_t;

typedef enum {
    SVC_MESH_DISCOVERY_IDLE, SVC_MESH_DISCOVERY_READY,
    SVC_MESH_DISCOVERY_TUNING, SVC_MESH_DISCOVERY_LISTENING,
    SVC_MESH_DISCOVERY_RESTORING, SVC_MESH_DISCOVERY_DONE,
    SVC_MESH_DISCOVERY_STOPPED, SVC_MESH_DISCOVERY_FAILED,
} svc_mesh_discovery_state_t;
typedef struct {
    svc_mesh_discovery_state_t state;
    uint32_t generation, revision, selected, dwell_s, remaining_s;
    unsigned count, current;
    bool active, restored;
    svc_mesh_tx_t start_error;
    char home[MESH_RADIO_NAME_MAX];
} svc_mesh_discovery_t;
/* Called from the UI owner of stored profiles. Temporary retunes never save. */
svc_mesh_tx_t svc_mesh_discovery_prepare(void);
svc_mesh_tx_t svc_mesh_discovery_start(uint32_t selected, uint32_t dwell_s);
void svc_mesh_discovery_stop(void);
void svc_mesh_discovery_snapshot(svc_mesh_discovery_t *out);
bool svc_mesh_discovery_item(unsigned index, mesh_discovery_target_t *target, mesh_discovery_result_t *result);
unsigned svc_mesh_discovery_rank(uint8_t out[MESH_DISCOVERY_MAX]);
bool svc_mesh_discovery_config(unsigned index, uint32_t generation, const mesh_config_t *latest, mesh_config_t *out);
bool svc_mesh_discovery_active(void);
#ifdef AETHER_SIM
void svc_mesh_test_discovery_due(void);
#endif

typedef enum {
    SVC_MESH_BEACON_IDLE, SVC_MESH_BEACON_QUEUED,
    SVC_MESH_BEACON_SENT, SVC_MESH_BEACON_FAILED,
} svc_mesh_beacon_state_t;
typedef struct {
    bool enabled, authorized, queued;
    svc_mesh_beacon_state_t state;
    uint32_t cooldown_s, next_s;
} svc_mesh_beacon_tx_t;
/* Configure from an already-saved opt-in. No retune and no implicit send. */
void svc_mesh_beacon_configure(const mesh_config_t *cfg);
svc_mesh_tx_t svc_mesh_beacon_send(void);
void svc_mesh_beacon_snapshot(svc_mesh_beacon_tx_t *out);

/* Send a text message to a channel or a node. The message is recorded in the
 * history immediately so it appears in the thread the moment it is typed. */
/* UTF-8 byte budget, including the current signature and cipher envelope. */
size_t svc_mesh_text_limit(const mesh_conv_t *conv, uint32_t reply_id, bool reaction, bool alert);
svc_mesh_tx_t svc_mesh_send_text(const mesh_conv_t *conv, const char *text);
svc_mesh_tx_t svc_mesh_send_text_ref(const mesh_conv_t *conv, const char *text,
                                     uint32_t reply_id, bool reaction);

/* --- critical alerts --------------------------------------------------------
 *
 * Send `text` as a critical alert: on ALERT_APP (port 11), which the Android
 * app raises as a critical notification, with an ASCII BEL appended so a stock
 * node rings its alert bell. The history keeps it marked as an alert, without
 * the BEL. Same refusals as svc_mesh_send_text_ref(), and TOO_LONG one byte
 * sooner, for the BEL. */
svc_mesh_tx_t svc_mesh_send_alert(const mesh_conv_t *conv, const char *text);

/* An alert that arrived -- on ALERT_APP, or as text carrying a BEL. Handed to
 * the registered handler ON THE RADIO TASK, at most once a minute per sender;
 * the message itself is always filed, marked. Muting does not stop it: it is
 * an alert. */
typedef struct {
    mesh_conv_t conv;
    uint32_t    from, id, time_s;
    int8_t      hops;
    char        text[MESH_TEXT_MAX];
} svc_mesh_alert_t;
void svc_mesh_set_alert_handler(void (*fn)(const svc_mesh_alert_t *a));
bool svc_mesh_can_dm(uint32_t node);

/* Aether private paging v1. Direct, PKC-only; routing and human receipts are
 * separate. Confirmation queues a durable intent; only the mesh task writes
 * the card and transmits it. No LVGL callback performs storage or radio I/O. */
svc_mesh_tx_t svc_mesh_send_page(const mesh_conv_t *conv, const char *text);
svc_mesh_tx_t svc_mesh_page_confirm(uint32_t peer, uint32_t id);
void svc_mesh_page_silence(uint32_t peer, uint32_t id);
bool svc_mesh_page_next(mesh_hist_t *out);
bool svc_mesh_page_snapshot(uint32_t peer, uint32_t id, bool outgoing, mesh_hist_t *out);

/* Announce who we are: our NodeInfo, broadcast to the primary channel.
 *
 * WHY IT IS ALSO WORTH SENDING FOR OUR OWN SAKE. A node list fills from other
 * people's NODEINFO packets, which a stock node broadcasts every few hours, so
 * a listener that never speaks learns names very slowly. Announcing ourselves
 * is what makes us appear on everybody else's screen. */
svc_mesh_tx_t svc_mesh_announce(void);

/* A mesh beacon heard (MESH_BEACON_APP): who sent it, how loud, and its
 * offer. `id` names it in the notification ("b%08x") the app opens it from;
 * the same beacon repeated keeps its id. */
typedef struct {
    uint32_t      id;
    uint32_t      from;
    uint32_t      heard_s;
    int16_t       rssi;
    float         snr;
    mesh_beacon_t beacon;
} svc_mesh_beacon_t;
bool svc_mesh_beacon_get(uint32_t id, svc_mesh_beacon_t *out);

/* Our status (NODE_STATUS_APP), already saved in the config by the caller.
 * A change is broadcast on the primary channel straight away, then every 12
 * hours as the firmware does; clearing it sends one empty status so the mesh
 * forgets the last sentence. Nothing is sent while the radio is off. */
void svc_mesh_set_status(const char *status);

typedef struct {
    bool     on_air;        /* the radio is up, so the schedule is running */
    bool     sent;          /* sent at least once since boot */
    uint32_t ago_s;         /* since the last send, when `sent` */
    bool     pending;       /* due now or waiting in the queue */
    uint32_t next_s;        /* until the next repeat; 0 when not scheduled */
} svc_mesh_status_info_t;
void svc_mesh_status_info(svc_mesh_status_info_t *out);

/* Ask one node who it is.
 *
 * Send an empty directed NODEINFO_APP with want_response set, as official
 * clients do. Broadcast requests are refused to avoid a reply storm. */
svc_mesh_tx_t svc_mesh_request_nodeinfo(uint32_t node);

/* Queries are directed, rate-limited, and matched to source, request ID and
 * variant. A radio ACK does not complete a data query. Sharing remains opt-in. */
typedef enum {
    SVC_MESH_QUERY_POSITION, SVC_MESH_QUERY_DEVICE, SVC_MESH_QUERY_ENVIRONMENT,
    SVC_MESH_QUERY_AIR, SVC_MESH_QUERY_POWER, SVC_MESH_QUERY_HEALTH,
    SVC_MESH_QUERY_SOIL, SVC_MESH_QUERY_HOST, SVC_MESH_QUERY_LOCAL,
    SVC_MESH_QUERY_TRAFFIC, SVC_MESH_QUERY_COUNT
} svc_mesh_query_kind_t;
typedef enum {
    SVC_MESH_QUERY_IDLE, SVC_MESH_QUERY_QUEUED, SVC_MESH_QUERY_WAITING,
    SVC_MESH_QUERY_RECEIVED, SVC_MESH_QUERY_TIMEOUT, SVC_MESH_QUERY_FAILED
} svc_mesh_query_state_t;
typedef struct {
    svc_mesh_query_state_t state;
    uint32_t target, request_id, revision, routing_error, cooldown_s;
} svc_mesh_query_t;
svc_mesh_tx_t svc_mesh_query_start(uint32_t node, svc_mesh_query_kind_t kind);
void svc_mesh_query_snapshot(uint32_t node, svc_mesh_query_kind_t kind, svc_mesh_query_t *out);
bool svc_mesh_telemetry_snapshot(uint32_t node, uint8_t variant, mesh_telemetry_report_t *out);
uint32_t svc_mesh_query_revision(void);
#ifdef AETHER_SIM
void svc_mesh_test_expire_queries(void);
void svc_mesh_test_hold_query_completion(bool hold);
#endif

/* When a node detail lacks a name or role, request identity only for a node
 * heard in the last five minutes. Repeated opens within one minute reuse the
 * request; nameless details show that one was already sent. */
bool svc_mesh_request_recent_nodeinfo(uint32_t node);

#ifdef AETHER_SIM
/* Checkpoints use an isolated test clock; the host clock is never changed. */
void svc_mesh_test_history_clock(bool trusted, uint64_t utc);
void svc_mesh_test_history_flush(void);
void svc_mesh_test_history_state(unsigned *candidates, unsigned *samples, bool *restored,
    uint32_t *reads, uint32_t *writes);
void svc_mesh_test_beacon_due(bool clear_cooldown);
/* Advance one pending DM to its timeout without waiting for real airtime. */
void svc_mesh_test_expire_dm(uint32_t id);
void svc_mesh_test_age_identity(uint32_t global_seconds, uint32_t peer_seconds);
/* Age the active traceroute without a 30-second UI test delay. */
void svc_mesh_test_age_trace(uint32_t seconds);
/* Make the measured battery report due in the simulator. */
void svc_mesh_test_due_telemetry(void);
/* Inspect scheduling and hold queued telemetry for deterministic cancellation tests. */
void svc_mesh_test_telemetry_inspect(bool queued[2], uint32_t next_s[2]);
void svc_mesh_test_telemetry_hold(bool hold);
/* Make our status due now. */
void svc_mesh_test_due_status(void);
void svc_mesh_test_ack_state(uint32_t id, unsigned *attempts, bool *timer, bool expire);
/* Run the hourly node-maintenance path without an hour-long simulator wait. */
void svc_mesh_test_due_node_prune(void);
/* Seed map/zone UI fixtures through the same locked evaluator as radio RX. */
void svc_mesh_test_geofence_position(uint32_t node, int32_t lat, int32_t lon);
void svc_mesh_test_geofence_reset(void);
#endif

typedef enum {
    SVC_MESH_TRACE_IDLE,
    SVC_MESH_TRACE_QUEUED,
    SVC_MESH_TRACE_WAITING,
    SVC_MESH_TRACE_RECEIVED,
    SVC_MESH_TRACE_TIMEOUT,
    SVC_MESH_TRACE_FAILED,
} svc_mesh_trace_state_t;

typedef struct {
    svc_mesh_trace_state_t state;
    uint32_t target;
    uint32_t request_id;
    uint32_t revision;
    uint32_t routing_error;
    uint8_t seconds_remaining; /* 30-second response window, zero when done */
    int8_t return_hops;  /* -1 when the sender did not set hop_start */
    mesh_route_t route;
} svc_mesh_trace_t;

/* Traceroute uses the primary channel, as Meshtastic does. A single active
 * request is kept; a retry replaces it, and late replies cannot replace the
 * newer result because source and request id must both match. */
svc_mesh_tx_t svc_mesh_trace_start(uint32_t node);
void svc_mesh_trace_snapshot(svc_mesh_trace_t *out);

/* --- waypoints -------------------------------------------------------------
 *
 * Shared pins, broadcast on one channel (docs/PHASE6-MESHTASTIC.md, v2 status).
 * The store is mesh_waypoints; this is what puts a change on the air.
 *
 * CREATE OR EDIT. `w->id` 0 makes a new waypoint (an id above 255, as iOS does,
 * so a small id from another client is never ours by accident). `w->channel`
 * picks the channel; `w->locked_to`, when non-zero, is forced to OUR node number
 * -- a pin cannot be locked to somebody else from here, and the store would
 * refuse it on the way back in anyway. The version is recorded QUEUED before
 * the radio task can pop it, the way text is, and moves to SENT when it leaves
 * the antenna and REPEATED when a neighbour puts it back on the air.
 *
 * Refused, with a reason a screen can say: no radio, queue full, airtime spent,
 * no such channel, no position, or NOT_ALLOWED when the held pin is locked to
 * another node. Nothing is stored on a refusal. */
svc_mesh_tx_t svc_mesh_waypoint_send(mesh_wp_t *w);
/* Local save never queues a radio packet. Alerts are receiver preferences. */
svc_mesh_tx_t svc_mesh_waypoint_save_local(mesh_wp_t *w);
bool svc_mesh_geofence_alerts(uint32_t id, uint8_t alerts, mesh_gf_target_t target);
void svc_mesh_geofence_summary(uint32_t id, mesh_gf_summary_t *out);
int svc_mesh_geofence_positions(uint32_t id, int start, mesh_gf_watch_t *out, int cap);
int svc_mesh_geofence_history(uint32_t id, mesh_gf_event_t *out, int cap);
uint32_t svc_mesh_profile(void);
/* UI saves run on the background worker. A nonzero token identifies a request;
 * result is available only after the card accepted it (or rollback finished). */
uint32_t svc_mesh_geofence_save_request(const mesh_wp_t *local, uint32_t id,
                                       uint8_t alerts, mesh_gf_target_t target);
bool svc_mesh_geofence_save_result(uint32_t token, svc_mesh_tx_t *result, mesh_wp_t *local);

/* Delete. `everyone` sends the same id again with expire = 1 and needs a radio;
 * it is refused (and nothing is deleted) when the pin is locked to somebody else
 * or the radio cannot take it. Without `everyone` the pin is only forgotten
 * here, and its id remembered so the next rebroadcast does not bring it back. */
svc_mesh_tx_t svc_mesh_waypoint_delete(uint32_t id, bool everyone);

/* Share a waypoint we hold with somebody we already have a DIRECT conversation
 * with. It goes sealed to their key, with an acknowledgement and the same retries
 * as a direct message, and it appears in that thread as a message linked to the
 * pin (`wp_id`) -- so it carries the delivery state, the unread mark and the
 * notification the way text does. Refused with NO_CHAT when there is no such
 * conversation (a share never starts one), NO_KEY without their public key, and
 * NO_SUCH when the pin is gone or expired. The receiver stores it as any other
 * waypoint. It cannot be retracted by broadcast. */
svc_mesh_tx_t svc_mesh_waypoint_share(uint32_t id, uint32_t node);
svc_mesh_tx_t svc_mesh_waypoint_publish(uint32_t id, uint8_t channel);

/* CREATE a waypoint and send it ONLY to somebody we already have a direct
 * conversation with -- no channel is involved, nothing is broadcast. It is kept
 * as our own pin (so it is on our map and in our Pins), but it has no transmit
 * state: the message in that chat carries the delivery. `w->id` 0 makes a new
 * one. The same refusals as a share (NO_CHAT, NO_KEY) plus those of a send
 * (NO_POSITION, TOO_LONG for no name, NOT_ALLOWED for a pin locked to another
 * node). Nothing is stored on a refusal. */
svc_mesh_tx_t svc_mesh_waypoint_send_to(mesh_wp_t *w, uint32_t node);

/* Looked at: one waypoint, or all with 0. Clears its notification too. */
void svc_mesh_waypoint_seen(uint32_t id);

/* Our position, when there is a fresh fix: 1e-7 degrees, what waypoints and
 * distances use. False with no fix. */
bool svc_mesh_own_position(int32_t *lat, int32_t *lon);
uint32_t svc_mesh_node_num(void);

/* --- presentation shared by the map and the app ---------------------------
 *
 * Six-language text for a place: kept in ONE table here because the map card,
 * the Pins tab, the detail view and the notification all say the same things,
 * and four copies of six languages is how one of them ends up in the wrong
 * decimal separator. */
void svc_mesh_fmt_distance(char *out, size_t cap, uint32_t metres);      /* 760 m, 3,2 km */
/* "3,2 km · 041° NE" from our own fix; false (and empty) when there is none. */
bool svc_mesh_fmt_relative(char *out, size_t cap, int32_t lat, int32_t lon);
void svc_mesh_fmt_age(char *out, size_t cap, uint32_t age_s);            /* 2 h ago */
void svc_mesh_fmt_span(char *out, size_t cap, uint32_t s);               /* 12 min, 11 h, 3 d */
/* "Expires in 5 h", "No expiry" or "Expired". */
void svc_mesh_fmt_expiry(char *out, size_t cap, uint32_t expire_s, uint32_t now_s);
/* The channel's name as the node list shows it, or "Ch N" when unknown. */
const char *svc_mesh_channel_name(uint8_t slot, char *buf, size_t cap);

/* Read the waypoint file, once, when the card is there. Idempotent: every screen
 * that draws waypoints calls it, and none of them can reload over live state. */
void svc_mesh_waypoints_load(void);

/* Something outside the service changed stored state — the app marking a
 * conversation read is the case this exists for. The write is deferred to the
 * service's own tick rather than done here, so a UI callback never puts a
 * filesystem between two packets. */
void svc_mesh_touch(void);

#ifdef __cplusplus
}
#endif
