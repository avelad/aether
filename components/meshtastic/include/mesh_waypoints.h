/*
 * Waypoints: places people pin on the mesh, and whether they are still valid.
 *
 * Shared definitions and receiver-local preferences are stored separately.
 * Meshtastic 2.8 WaypointStore clears incoming notification flags and preserves
 * existing receiver preferences. This store applies the same trust boundary.
 *
 *  - the newest packet for an `id` wins (the id is the waypoint's, not the
 *    packet's);
 *  - `expire` 0 or INT32_MAX means never; a time in the past means gone;
 *  - deleting for everybody is the same id sent again with `expire = 1`;
 *  - `locked_to` names the ONLY node allowed to change it, and that has to be
 *    enforced twice: against the packet ("a locked waypoint may only be
 *    created or updated by its owner") and against what is already stored.
 *    Checking only the packet lets anybody take a locked waypoint over by
 *    replaying its id with `locked_to = 0` or their own number -- Android's
 *    handler carries a paragraph on exactly that, and the negative control
 *    for it is in test_mesh_waypoints.c.
 *
 * ORDER IS RECENCY. Index 0 is the waypoint that changed last. The order is
 * decided when something changes, never when it is read, for the reason the
 * node list gives: rows must not move under a thumb.
 *
 * TOMBSTONES. "Delete for me" must survive the next rebroadcast, or the pin is
 * back on the map a minute later. An id is remembered until its own expiry
 * (30 days when it had none). They also cover a delete that came from the mesh:
 * a straggler copy of the version that was just retracted must not resurrect it.
 *
 * NO CLOCK, NO EXPIRY. Wall-clock time can be absent at boot. Without a valid
 * one nothing is called expired -- except an explicit `expire == 1`, which is a
 * delete and needs no clock. A clock that steps BACKWARDS prunes nothing, the
 * node list's rule, for the same reason.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_WPS_MAX      64
#define MESH_WPS_TOMB_MAX 64
#define MESH_WPS_PATH     "/sdcard/Meshtastic/waypoints.txt"

/* Earlier than this is not a wall clock, it is a device that never synced. */
#define MESH_WP_CLOCK_MIN 1700000000u
/* How long a tombstone lasts when the waypoint had no expiry of its own. */
#define MESH_WP_TOMB_S    (30u * 24u * 3600u)

/* Where a waypoint of OURS stands. Three steps and a failure, because -- as
 * with text -- "sent" is a claim about our radio and "repeated" is the only
 * evidence a broadcast reached anybody: a neighbour put our packet back on the
 * air. Unlike text, the two are kept apart here. */
typedef enum {
    MESH_WP_TX_NONE = 0,   /* somebody else's */
    MESH_WP_TX_QUEUED,
    MESH_WP_TX_SENT,       /* left our antenna */
    MESH_WP_TX_REPEATED,   /* and a neighbour repeated it */
    MESH_WP_TX_FAILED,
} mesh_wp_tx_t;

enum {
    MESH_GF_ENABLED = 1, MESH_GF_ENTER = 2, MESH_GF_EXIT = 4,
    MESH_GF_FAVOURITES = 8,
    MESH_GF_DEFAULT = MESH_GF_ENTER | MESH_GF_EXIT | MESH_GF_FAVOURITES,
};
typedef enum { MESH_GF_BOTH, MESH_GF_SELF, MESH_GF_OTHERS } mesh_gf_target_t;

typedef struct {
    uint32_t id;
    int32_t  lat, lon;            /* 1e-7 degrees */
    uint32_t expire_s;            /* 0 = never; otherwise Unix seconds */
    uint32_t locked_to;           /* 0 = open */
    uint32_t icon;                /* codepoint; 0 = pushpin */
    char     name[MESH_WP_NAME_MAX];
    char     desc[MESH_WP_DESC_MAX];
    uint32_t from;                /* sender of the version we hold; 0 = us */
    uint8_t  channel;
    /* Where it was sent, when that was ONE PERSON rather than a channel: the node
     * it went to, or -- for a pin somebody sent us privately -- the node it came
     * from. 0 means it went out on `channel`. Editing a pin resends it to the same
     * place, so this is what "the same place" means for a private one. */
    uint32_t dm_node;
    uint32_t changed_s;           /* wall clock, 0 when there was none */
    uint32_t pkt_id;              /* our last packet for it, to match its state */
    mesh_wp_tx_t tx;
    bool     unseen;              /* arrived or changed, not looked at yet */
    uint32_t radius_m;
    bool has_box, box_only;       /* box-only imports have no wire centre */
    mesh_box_t box;
    uint8_t alerts;              /* local only: MESH_GF_*; master defaults off */
    mesh_gf_target_t target;
    bool local_only;
    uint32_t profile;            /* provenance; 0 means unknown, never inferred */
    char source_channel[24];     /* name at reception/publication, not a live slot */
} mesh_wp_t;

bool mesh_wp_has_area(const mesh_wp_t *w);
bool mesh_wp_geometry_valid(const mesh_wp_t *w);
bool mesh_wps_set_alerts(uint32_t id, uint8_t alerts, mesh_gf_target_t target);
bool mesh_wps_set_profile(uint32_t id, uint32_t profile);
bool mesh_wps_set_channel_name(uint32_t id, const char *name);

void mesh_wps_clear(void);
int  mesh_wps_count(void);              /* held, expired ones included */
mesh_wp_t *mesh_wps_at(int index);      /* index 0 = changed last */
mesh_wp_t *mesh_wps_find(uint32_t id);
/* Bumped by anything a list would draw differently. */
uint32_t mesh_wps_revision(void);

bool mesh_wp_clock_ok(uint32_t now_s);
/* Still on the map: never expires, or expires in the future, or there is no
 * clock to say otherwise. */
bool mesh_wp_active(const mesh_wp_t *w, uint32_t now_s);
int  mesh_wps_active_count(uint32_t now_s);
int  mesh_wps_unseen_count(uint32_t now_s);   /* active and unseen */

/* May `self` change or retract this? Open, or locked to us. */
bool mesh_wp_can_modify(const mesh_wp_t *w, uint32_t self);

typedef enum {
    MESH_WP_RX_NEW,
    MESH_WP_RX_UPDATED,
    MESH_WP_RX_DELETED,    /* an expiry in the past retracted one we held */
    MESH_WP_RX_IGNORED,    /* ours, identical, tombstoned or already gone */
    MESH_WP_RX_LOCKED,     /* refused: its owner is somebody else */
    MESH_WP_RX_INVALID,    /* no id, no usable position */
} mesh_wp_rx_t;

/* One decoded waypoint heard from `from`. `self` is our node number, so our own
 * packet coming back through a repeater is not stored a second time. */
mesh_wp_rx_t mesh_wps_receive(const mesh_waypoint_t *w, uint32_t from,
                              uint32_t self, uint8_t channel, uint32_t now_s);

/* Our own version -- created or edited here. Replaces the held one with the same
 * id and moves it to the front. False when the table is full of waypoints that
 * are ours or still active, and nothing could be evicted. */
bool mesh_wps_put_local(const mesh_wp_t *w, uint32_t now_s);

/* Would put_local() succeed for this id? True when it is already held, there is
 * a free slot, or something could be evicted. Lets a caller queue the packet
 * first and record it second, without a half-done change to undo. */
bool mesh_wps_has_room(uint32_t id, uint32_t now_s);

/* Note that a pin we hold was exchanged privately with `node`. */
bool mesh_wps_set_dm(uint32_t id, uint32_t node);

/* Forget it, and remember the id so it does not come back. False if unknown. */
bool mesh_wps_delete(uint32_t id, uint32_t now_s);
bool mesh_wps_tombstoned(uint32_t id, uint32_t now_s);

/* Progress of the packet `pkt_id` we sent. Monotonic: QUEUED -> SENT ->
 * REPEATED, or FAILED from QUEUED/SENT; a late duplicate cannot walk it back.
 * True when something changed. */
bool mesh_wps_set_tx(uint32_t pkt_id, mesh_wp_tx_t state);
/* The radio went down with these still waiting. Returns how many. */
int  mesh_wps_fail_queued(void);

/* Looked at: one id, or all when id is 0. True when anything was unseen. */
bool mesh_wps_mark_seen(uint32_t id);

/* Drop what has expired (only with a real clock) and the tombstones that ran
 * out. Returns the number of waypoints removed. */
int  mesh_wps_prune(uint32_t now_s);

/* Persistence: one line per waypoint, newest first, then the tombstones. */
size_t mesh_wps_format(char *out, size_t cap);
int    mesh_wps_parse(const char *text, int *bad_lines);
int    mesh_wps_restore(const char *text); /* in-process rollback, keeps queued TX */
bool   mesh_wps_load(uint32_t now_s);
bool   mesh_wps_save(void);
#define MESH_WPS_TEXT_MAX (MESH_WPS_MAX * 512 + MESH_WPS_TOMB_MAX * 32 + 64)

#ifdef __cplusplus
}
#endif
