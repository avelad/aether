/*
 * The messages, and whether they arrived.
 *
 * ONE FILE FOR EVERY CONVERSATION, on the microSD beside the node list. LoRa
 * traffic is rare — a busy Spanish channel is a few messages an hour, not a few
 * a second — so a single file with a conversation key per line stays small,
 * loads in one read, and makes "delete this conversation" a rewrite rather than
 * a directory walk.
 *
 * THE STATE IS THE POINT. M4's gate is "a message with no ack is visibly
 * unacknowledged", and that needs three outgoing states rather than two:
 * SENDING while retries remain, DELIVERED when somebody acknowledged it, and
 * UNACKED when they ran out. "Sent" alone would be a lie — on a mesh, leaving
 * the antenna is not arriving.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Upstream Data.payload has a 233-byte decode budget. Outgoing text has a
 * smaller, envelope-dependent budget; storage must still retain received text. */
#define MESH_TEXT_MAX      234
#define MESH_MSGS_MAX      300
#define MESH_MSGS_PATH     "/sdcard/Meshtastic/messages.txt"

/* Same cutoff as the node list and the Calendar: a month. */
#define MESH_MSG_STALE_S   (30u * 24u * 3600u)

typedef enum {
    MESH_MSG_RECEIVED = 0,  /* somebody else's */
    MESH_MSG_SENDING,       /* ours, still trying */
    MESH_MSG_DELIVERED,     /* ours, acknowledged */
    MESH_MSG_UNACKED,       /* ours, retries exhausted — say so, do not hide it */
} mesh_msg_state_t;

/* Which thread a message belongs to. A channel message is keyed by its slot; a
 * direct message by the OTHER node, whichever direction it went, so a
 * conversation reads as one thread rather than two half-threads. */
/* DETECTION_SENSOR_APP (port 10) is TEXT, not a protobuf: the firmware's
 * DetectionSensorModule sends "<name> detected" when its pin triggers and
 * "<name> state: 0|1" as a heartbeat on a timer, a BEL appended to the first
 * when send_bell is set. The two are worth telling apart: an event is news, a
 * heartbeat is a sensor saying it is still alive, and a heartbeat every few
 * minutes that counted as unread would bury the event it is guarding. */
typedef enum {
    MESH_SENSOR_NONE = 0,   /* an ordinary message */
    MESH_SENSOR_EVENT,      /* "Motion detected", or anything not a heartbeat */
    MESH_SENSOR_STATE,      /* "Motion state: 1" -- stored, never unread */
} mesh_sensor_t;

typedef enum {
    MESH_PAGE_ACK_NONE = 0,
    MESH_PAGE_ACK_QUEUED,
    MESH_PAGE_ACK_DELIVERED,
    MESH_PAGE_ACK_FAILED,
} mesh_page_ack_t;

/* Which of the two a sensor's text is. A heartbeat is " state: " and digits at
 * the end; everything else -- "detected" or a firmware's own wording -- is an
 * event. `*state` gets the number when it is a heartbeat and is not NULL. */
mesh_sensor_t mesh_sensor_classify(const char *text, int *state);

typedef struct {
    bool     dm;
    uint8_t  channel;   /* when !dm */
    uint32_t node;      /* when dm */
    /* The radio profile (mesh_config_profile_id()) the conversation's messages
     * went over. A channel slot means nothing without it: slot 0 on LongFast
     * and slot 0 on MediumFast are different channels with different peers, so
     * a channel conversation is the pair. Zero means "the active profile" in
     * every call that takes a conversation, so a caller that only ever deals
     * with what the radio is tuned to never has to say which one that is.
     * A direct conversation is the node alone; for its messages this records
     * where each one travelled and takes no part in matching. */
    uint32_t profile;
} mesh_conv_t;

typedef struct {
    uint32_t         id;        /* packet id — the key an ack is matched on */
    mesh_conv_t      conv;
    uint32_t         from;      /* 0 when it is ours */
    uint32_t         time_s;
    mesh_msg_state_t state;
    uint8_t          tries;
    int8_t           hops;      /* -1 unknown, as everywhere else */
    uint32_t         reply_id;  /* packet being quoted or reacted to */
    /* A waypoint shared in this direct conversation, 0 for an ordinary message.
     * The message is what carries the delivery state, the retries and the
     * unread mark; the pin itself lives in mesh_waypoints, so this is only the
     * link, and it may point at a pin that has since expired or been deleted. */
    uint32_t         wp_id;
    bool             reaction;
    bool             signature_verified;
    uint8_t          ack_proof; /* mesh_ack_proof_t; never a human read receipt */
    /* Sent as a critical alert: Meshtastic's ALERT_APP (port 11), or text that
     * carries an ASCII BEL, which is how stock nodes ring their alert bell. The
     * BEL itself is not kept in `text`. */
    bool             alert;
    uint8_t          sensor;    /* mesh_sensor_t: from a detection sensor */
    bool             paging;
    bool             page_confirmed; /* never set by reading or a routing ACK */
    bool             page_silenced;
    bool             page_notified; /* transient; rebuilt once after restoring */
    bool             page_late; /* transient display deadline, not wire expiry */
    uint8_t          page_ack_state; /* incoming: delivery of our human receipt */
    uint32_t         page_confirmed_s;
    uint32_t         page_ack_id;
    char             text[MESH_TEXT_MAX];
} mesh_hist_t;
/* Named for the history rather than for a message: mesh_msg.h already has
 * mesh_msg_t for a frame taken off the air. One is what arrived; this is what
 * we kept. The collision was a compile error rather than a silent one, which is
 * the good kind. */

void mesh_msgs_clear(void);
int  mesh_msgs_count(void);
bool mesh_msgs_can_add(void); /* unresolved pages are never evicted */

/* A number that changes whenever anything a list would draw has changed — a
 * message arriving, one of ours being acknowledged or refused, a conversation
 * being marked read. Meaningless on its own; the point is only that it differs.
 *
 * This exists so a screen can poll without doing work: rebuilding a list every
 * tick to see whether it moved is exactly the pattern that froze the node
 * search, so views compare this instead and rebuild only on a change. */
uint32_t mesh_msgs_revision(void);
mesh_hist_t *mesh_msgs_at(int index);        /* oldest first */

/* Record an incoming message. Returns NULL only if `text` is NULL. The ring is
 * full-drops-oldest: on a device that has been listening for a month the
 * interesting messages are the recent ones, and refusing new traffic to keep
 * old traffic would be the wrong way round. */
mesh_hist_t *mesh_msgs_add_rx(const mesh_conv_t *conv, uint32_t from, uint32_t id,
                             uint32_t now_s, int hops, const char *text);
mesh_hist_t *mesh_msgs_add_rx_ref(const mesh_conv_t *conv, uint32_t from, uint32_t id,
                                 uint32_t now_s, int hops, const char *text,
                                 uint32_t reply_id, bool reaction);

/* Record one of ours, in MESH_MSG_SENDING. */
mesh_hist_t *mesh_msgs_add_tx(const mesh_conv_t *conv, uint32_t id,
                             uint32_t now_s, const char *text);
mesh_hist_t *mesh_msgs_add_tx_ref(const mesh_conv_t *conv, uint32_t id,
                                 uint32_t now_s, const char *text,
                                 uint32_t reply_id, bool reaction);
const mesh_hist_t *mesh_msgs_find(const mesh_conv_t *conv, uint32_t id);
/* Direction is part of a page's identity: two peers may choose the same id. */
mesh_hist_t *mesh_msgs_page_find(uint32_t peer, uint32_t id, bool outgoing);
/* Notify views after editing page metadata under the service's mutex. */
void mesh_msgs_changed(void);
bool mesh_msgs_page_ack(uint32_t peer, uint32_t ack_id, bool delivered);

/* An acknowledgement arrived for this packet id. Returns false when no message
 * of ours is waiting on it — which is the ordinary answer for a duplicate ack,
 * and must not be treated as an error. */
bool mesh_msgs_ack(uint32_t id);
bool mesh_msgs_set_ack_proof(uint32_t id, unsigned proof);
void mesh_msgs_set_signature(uint32_t from, uint32_t id);

/* The mesh reported it could not deliver this one — a Routing packet with a
 * non-zero error. Moves it straight to MESH_MSG_UNACKED instead of leaving it
 * spinning until the retries expire. Same return convention as the ack. */
bool mesh_msgs_nak(uint32_t id);

/* Another attempt went out. Returns the number of tries so far.
 *
 * When it reaches a positive `max_tries` the message becomes UNACKED. Pass
 * zero when the service owns a final ACK window after the last transmission. */
int mesh_msgs_retried(uint32_t id, int max_tries);

/* Forget messages older than `older_than_s`, returning how many went.
 *
 * A clock that jumped backwards prunes nothing, for the same reason as the node
 * list: wall-clock timestamps in the future would otherwise make everything
 * look ancient and empty the history in one call. */
int mesh_msgs_prune(uint32_t now_s, uint32_t older_than_s);

/* Forget one conversation and its read mark. Returns how many messages went. */
int mesh_msgs_forget(const mesh_conv_t *conv);

/* Received messages after the persisted reading position. */
int  mesh_msgs_unread(const mesh_conv_t *conv);
void mesh_msgs_mark_read(const mesh_conv_t *conv, uint32_t now_s);
/* Advance through this received message, never backwards. Returns true on change. */
bool mesh_msgs_mark_read_through(const mesh_conv_t *conv, uint32_t id, uint32_t from);

bool mesh_conv_same(const mesh_conv_t *a, const mesh_conv_t *b);

/* THE ACTIVE RADIO PROFILE, as the history sees it.
 *
 * Set from the configuration whenever it is loaded or saved
 * (mesh_config_load(), mesh_config_save()). A message stored with profile 0
 * -- from a file written before profiles were recorded -- is adopted by the
 * first profile set, which is the one that file's messages were received on. */
void     mesh_msgs_set_profile(uint32_t profile);
uint32_t mesh_msgs_profile(void);
/* A direct conversation, or a channel on the active profile. */
bool     mesh_conv_active(const mesh_conv_t *conv);

/* Messages kept for one channel slot of one profile, reactions excluded. */
int  mesh_msgs_channel_count(uint32_t profile, uint8_t channel);
/* Move a profile's channel messages and read marks to new slots: `map[old]` is
 * the new slot, or 0xFF to forget that slot's history. Slots at or past `n`
 * stay where they are. One pass, so a permutation never collides with itself. */
void mesh_msgs_remap_channels(uint32_t profile, const uint8_t *map, int n);
/* Forget every channel message and read mark of one profile. Direct messages
 * stay: the conversation is the person, not the radio it went over. */
int  mesh_msgs_forget_profile(uint32_t profile);

/* Text form, for the card. Pure, so it is testable with no card and no board.
 *
 * A message can contain a newline — the keyboard has a newline key — so text is
 * escaped on the way out. A raw newline would split one message into two, the
 * second of which would fail to parse and be silently dropped. */
size_t mesh_msgs_format(char *out, size_t cap);
int    mesh_msgs_parse(const char *text, int *bad);

bool mesh_msgs_load(uint32_t now_s);
bool mesh_msgs_save(void);

#ifdef __cplusplus
}
#endif
