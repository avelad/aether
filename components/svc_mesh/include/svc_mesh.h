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
#include "mesh_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* What the radio actually is, not what we hoped: "SX1262", "LR2021"
     * (present but not driven yet), or "none". */
    const char *radio;
    bool        configured;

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

    uint32_t    airtime_ms;     /* transmitted this rolling hour, for the 10% budget */
    uint32_t    airtime_limit_ms; /* the budget itself: 10% of an hour */
    float       channel_util_pct; /* all LoRa activity heard, last minute */
} svc_mesh_stats_t;

void svc_mesh_start(void);
bool svc_mesh_running(void);

/* Re-read the configuration and retune. Called when Settings changes a preset
 * or a channel, because a preset that does not reach the radio is a setting
 * that lies. */
void svc_mesh_reconfigure(void);

void svc_mesh_stats(svc_mesh_stats_t *out);

/* Notification preferences are independent of the radio configuration.
 * Direct messages share one switch; channels have one switch per slot. */
bool svc_mesh_alert_muted(const mesh_conv_t *conv);
void svc_mesh_alert_set_muted(const mesh_conv_t *conv, bool muted);
void svc_mesh_refresh_notifications(void);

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
    SVC_MESH_TX_NO_RADIO,     /* switched off, or no SX1262 */
    SVC_MESH_TX_BUSY,         /* queue full */
    SVC_MESH_TX_DUTY_SPENT,   /* the 10% hour is gone */
    SVC_MESH_TX_NO_CHANNEL,   /* channel slot disabled or no longer configured */
    SVC_MESH_TX_NO_KEY,       /* direct message cannot be sealed for this peer */
    SVC_MESH_TX_TOO_LONG,
} svc_mesh_tx_t;

/* Send a text message to a channel or a node. The message is recorded in the
 * history immediately so it appears in the thread the moment it is typed. */
svc_mesh_tx_t svc_mesh_send_text(const mesh_conv_t *conv, const char *text);
svc_mesh_tx_t svc_mesh_send_text_ref(const mesh_conv_t *conv, const char *text,
                                     uint32_t reply_id, bool reaction);
bool svc_mesh_can_dm(uint32_t node);

/* Announce who we are: our NodeInfo, broadcast to the primary channel.
 *
 * WHY IT IS ALSO WORTH SENDING FOR OUR OWN SAKE. A node list fills from other
 * people's NODEINFO packets, which a stock node broadcasts every few hours, so
 * a listener that never speaks learns names very slowly. Announcing ourselves
 * is what makes us appear on everybody else's screen. */
svc_mesh_tx_t svc_mesh_announce(void);

/* Ask one node who it is.
 *
 * Send an empty directed NODEINFO_APP with want_response set, as official
 * clients do. Broadcast requests are refused to avoid a reply storm. */
svc_mesh_tx_t svc_mesh_request_nodeinfo(uint32_t node);

/* When a node detail lacks a name or role, request identity only for a node
 * heard in the last five minutes. Repeated opens within one minute reuse the
 * request; nameless details show that one was already sent. */
bool svc_mesh_request_recent_nodeinfo(uint32_t node);

#ifdef AETHER_SIM
/* Advance one pending DM to its timeout without waiting for real airtime. */
void svc_mesh_test_expire_dm(uint32_t id);
/* Age the active traceroute without a 30-second UI test delay. */
void svc_mesh_test_age_trace(uint32_t seconds);
/* Make the measured battery report due in the simulator. */
void svc_mesh_test_due_telemetry(void);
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

/* Something outside the service changed stored state — the app marking a
 * conversation read is the case this exists for. The write is deferred to the
 * service's own tick rather than done here, so a UI callback never puts a
 * filesystem between two packets. */
void svc_mesh_touch(void);

#ifdef __cplusplus
}
#endif
