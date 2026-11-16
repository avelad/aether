/*
 * The node database: who is out there, and what we know about them.
 *
 * Everything here is learned from packets — nothing is configured. A node
 * appears the moment we hear anything from it, even before it has told us its
 * name, and the list has to be honest about that: `!a4f2c8d1` with no name is a
 * real entry, not a broken one.
 *
 * WHERE IT LIVES: the microSD, with the messages. A real Spanish mesh had 107
 * nodes in its list; that is data, and data goes on the card (§7). The
 * configuration stays in flash, so a device with no card still knows who it is
 * — it just does not remember who anybody else is.
 *
 * WHAT "LAST HEARD" MEANS. The clock. Not a packet counter, because the useful
 * question is "is this node still there" and the answer decays with time
 * whether or not anything else is talking.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded in-memory database, persisted on the microSD. */
#define MESH_NODES_MAX      2048
#define MESH_NODEDB_TEXT_MAX (MESH_NODES_MAX * 240 + 1)
#define MESH_NODEDB_PATH    "/sdcard/Meshtastic/nodes.txt"
/* Statuses in a file of their own: 80 bytes of somebody's sentence would more
 * than double the longest line of nodes.txt, and most nodes publish none. */
#define MESH_NODEDB_STATUS_PATH "/sdcard/Meshtastic/status.txt"

typedef struct {
    uint32_t num;                          /* the identity everyone keys on */
    char     long_name[MESH_LONG_NAME_MAX];
    char     short_name[MESH_SHORT_NAME_MAX];
    char     hw_model[20];                 /* decimal HardwareModel ID; resolved for display */
    bool     has_role;
    uint8_t  role;                         /* DeviceConfig.Role from their User */
    bool     has_is_unmessagable, is_unmessagable;

    /* Link, from the last packet heard. */
    int16_t  rssi_dbm;
    float    snr_db;
    uint8_t  agc_step;                     /* receiver gain step, 1..13; 0 = not reported. Not stored */
    int8_t   hops;                         /* -1 when the sender sent no hop_start */
    uint8_t  relay_low_byte;               /* who repeated it, ambiguously */

    /* Position, if they broadcast one. `has_pos` is not the same as being at
     * (0,0): null island is a real place and a node with no position must not
     * be drawn there. */
    bool     has_pos;
    int32_t  lat;                          /* 1e-7 degrees */
    int32_t  lon;
    int32_t  altitude_m;

    /* Telemetry, if they send it. */
    bool     has_battery;
    uint8_t  battery_pct;
    float    voltage;
    bool     has_voltage, has_channel_utilization, has_air_util_tx;
    float    channel_utilization, air_util_tx;
    bool     has_uptime, has_current;
    uint32_t uptime_seconds;
    float    current_ma;               /* PowerMetrics channel 1 */

    /* Weather, from EnvironmentMetrics telemetry (a community station's
     * BME280/BMP280/SHT). Each reading is independent: a BMP280 has no
     * humidity. `env_heard_s` is OUR clock when the last reading arrived, so
     * the screen can say how old it is — a temperature from yesterday is not
     * the temperature. In memory only, like voltage: the next report (half an
     * hour by default) refills it after a reboot. */
    bool     has_temperature, has_relative_humidity, has_barometric_pressure;
    float    temperature_c, relative_humidity, barometric_pressure_hpa;
    uint32_t env_heard_s;

    /* Their X25519 public key, from NodeInfo. Without it a direct message to
     * this node falls back to channel encryption — which on the default channel
     * means everybody reads it — so `has_pkc` is not a detail, it is the
     * difference between private and not. The node list says so.
     *
     * NEVER OVERWRITTEN once set, except by a key that arrives with a newer
     * NodeInfo. A node's key does not change in normal operation, so a DIFFERENT
     * key from the same number is either that node reset and lost its identity
     * or somebody standing in the middle — and the two look identical from
     * here. Taking the new one silently would make the second case free. */
    bool     has_pkc;
    bool     xeddsa_signer; /* learned from a verified signature; persisted */
    uint8_t  pkc_public[32];

    /* Their status (NODE_STATUS_APP), as they last published it; empty for
     * none. `status_s` is OUR clock when it arrived: a stock node repeats it
     * only every 12 hours, so "3 h ago" is part of what it means. PERSISTED
     * (status.txt), or a reboot would hide it for up to half a day. */
    char     status[MESH_STATUS_MAX];
    uint32_t status_s;

    uint32_t last_heard_s;                 /* wall clock, seconds */
    bool     favourite;                    /* pinned to the top; see below */
    bool     encrypted;                    /* the packet we heard was encrypted */
    bool     has_chat;                     /* kept until the direct chat is deleted */
    /* The radio profile (mesh_config_profile_id()) we last heard them on, 0
     * when not known. A direct message only reaches somebody on the same
     * profile, so a peer last heard on another one is worth a warning. */
    uint32_t heard_frequency_hz; /* live RF observation, not restored from storage */
    uint32_t heard_profile;
} mesh_node_t;

/* How long a node can go unheard before it is forgotten.
 *
 * One month, the same cutoff the Calendar's prune uses — a device that has not
 * been heard in a month is not on this mesh any more, and a list of a hundred
 * of those is a list nobody can read. Kept as a constant rather than tuned per
 * mesh because the number that matters is "longer than a holiday, shorter than
 * a season". */
#define MESH_NODE_STALE_S (30u * 24u * 3600u)

/* Forget nodes not heard for `older_than_s`, and return how many went.
 *
 * NEVER a favourite or a saved direct chat, just like full-table eviction. Pinning
 * a node means "keep telling me about this one", and a month of silence from a
 * repeater somebody depends on is exactly when they want to see that it has
 * gone quiet — not to have the evidence deleted.
 *
 * A CLOCK THAT WENT BACKWARDS PRUNES NOTHING. `last_heard_s` is wall clock, so
 * an SNTP step or a GNSS fix correcting the RTC can put every timestamp in the
 * future; unsigned arithmetic would then make every node look ancient and empty
 * the list in one call. A node whose last-heard is after `now_s` is treated as
 * heard now.
 *
 * Returns the number removed, which is what a screen should report — "forgot 34
 * nodes" is information, and a list that silently shrinks is not. */
int mesh_nodedb_prune(uint32_t now_s, uint32_t older_than_s);

/* Reset to empty. */
void mesh_nodedb_clear(void);

/* Note that we heard from a node, creating its entry if this is the first time.
 *
 * Returns the entry, or NULL when the table is full AND every slot is either a
 * favourite or a saved direct chat. Otherwise it evicts the stalest ordinary
 * node, preserving the identities and keys the person chose to keep.
 *
 * Only the link fields are touched here. Names, position and telemetry arrive
 * in their own packets and have their own calls, because a node heard through a
 * relay tells us nothing new about its battery. */
mesh_node_t *mesh_nodedb_heard(uint32_t num, uint32_t now_s,
                               int16_t rssi, float snr, int hops);

/* Look one up without creating it. */
mesh_node_t *mesh_nodedb_find(uint32_t num);

/* How many entries, and indexed access in the list's own order — favourites
 * first, then by last heard, newest first. The order is computed on insert
 * rather than on read: a list that re-sorts while somebody is scrolling it
 * moves the row under their thumb. */
int          mesh_nodedb_count(void);
uint32_t     mesh_nodedb_revision(void); /* displayed identities changed */
mesh_node_t *mesh_nodedb_at(int index);

/* Pin or unpin. Returns false if there is no such node.
 *
 * A favourite stays at the top even when it has not been heard for days, which
 * is precisely when it is worth seeing — sorting purely by last-heard buries
 * the one node somebody actually cares about under a hundred that happened to
 * speak more recently. */
/* Names and hardware, from a NODEINFO packet.
 *
 * SEPARATE FROM mesh_nodedb_heard() ON PURPOSE, and the header above already
 * said why: a node heard through a relay tells us nothing new about who it is.
 * These two calls were described there from the start and never written, which
 * is why a decoded NodeInfo had nowhere to go and the node list stayed empty
 * however much traffic the radio decoded.
 *
 * Creates the entry if it does not exist -- learning a name is learning a node.
 * Returns false when the table is full of protected nodes or the ID is invalid. */
bool mesh_nodedb_set_user(uint32_t num, const char *long_name,
                          const char *short_name, uint32_t hw_model);
void mesh_nodedb_set_messageable(uint32_t num, bool present, bool unmessagable);
bool mesh_nodedb_messageable(uint32_t num);
bool mesh_nodedb_set_role(uint32_t num, uint32_t role);

/* Position, from a POSITION packet. `lat`/`lon` are Meshtastic's 1e-7 degrees.
 * Altitude is only stored when the sender sent one: a node that reports no
 * altitude is not at sea level. */
bool mesh_nodedb_set_position(uint32_t num, int32_t lat, int32_t lon,
                              bool has_alt, int32_t alt_m);
bool mesh_nodedb_set_metrics(uint32_t num, const mesh_device_metrics_t *metrics);
bool mesh_nodedb_set_power(uint32_t num, const mesh_power_metrics_t *metrics);
/* Readings outside what the atmosphere does (-90..+70 °C, 0..100 %,
 * 300..1100 hPa) are a broken sensor or a bad packet and are dropped one by
 * one; the rest of the reading still lands. False when nothing usable arrived
 * or the table is full of protected nodes. */
bool mesh_nodedb_set_environment(uint32_t num, const mesh_environment_metrics_t *env,
                                 uint32_t now_s);

bool mesh_nodedb_set_favourite(uint32_t num, bool on);

/* A direct chat outlives its messages (bounded history and 30-day expiry).
 * Saved in nodes.txt, independent of favourites. Opening or exchanging a DM
 * keeps the node and its key until the person explicitly deletes the chat.
 * Opening may create an unknown node without claiming it was heard. */
bool mesh_nodedb_set_chat(uint32_t num, bool open);

/* Their status, from a NODE_STATUS packet. An empty one CLEARS what we held:
 * that is how a node takes its sentence back. Does not create the entry -- the
 * packet that carried it already did. False when there is no such node. */
bool mesh_nodedb_set_status(uint32_t num, const char *status, uint32_t now_s);

/* Record a node's public key, learned from its NodeInfo.
 *
 * Returns true when the key was stored, false when there is no such node OR
 * when this node already has a DIFFERENT key — the caller is expected to treat
 * that second case as worth telling somebody about, because the innocent
 * explanation (a factory reset) and the alarming one (an impostor on the
 * number) produce exactly the same bytes. */
bool mesh_nodedb_set_pkc(uint32_t num, const uint8_t pub[32]);

/* Does a direct message to this node get encrypted to THEM, or only to the
 * channel? The one question the DM screen needs answered. */
bool mesh_nodedb_set_signer(uint32_t num);
bool mesh_nodedb_has_pkc(uint32_t num);

/* Their public key, copied out. False when the node is unknown or has never
 * published one — in which case a direct message to them cannot be sealed, and
 * upstream would refuse it if we sent it on a channel key instead. */
bool mesh_nodedb_pkc(uint32_t num, uint8_t out[32]);

/* --- the card ------------------------------------------------------------ */

/* Render the table to text, and read it back. Pure string functions, like
 * mesh_config's, so the format can be tested with no card and no board.
 *
 * Text and not a binary dump: a node list that will not load is the kind of
 * thing somebody wants to look at, and two hundred lines of `num name hops` can
 * be read in any editor. It also survives a truncated write — a half-written
 * line is one lost node, where a truncated struct array is a lost file.
 *
 * mesh_nodedb_format() returns the length, or 0 if it did not fit.
 * mesh_nodedb_parse() replaces the whole table and returns how many loaded;
 * unreadable lines are skipped and counted in `*bad`, never fatal. */
size_t mesh_nodedb_format(char *out, size_t cap);
int    mesh_nodedb_parse(const char *text, int *bad);

/* The statuses, the same way: `num heard text` per line, for nodes already in
 * the table. Parse after mesh_nodedb_parse(); a line for a node that is not in
 * the table (pruned, evicted) is dropped. Format returns the length -- the
 * header alone when nobody has a status -- or 0 if it did not fit. */
size_t mesh_nodedb_status_format(char *out, size_t cap);
int    mesh_nodedb_status_parse(const char *text);

/* Load from and save to MESH_NODEDB_PATH on the microSD.
 *
 * Load PRUNES as it goes, which is the natural moment: the file is the only
 * place a month-old node can survive a reboot, so cleaning on the way in means
 * nothing stale ever reaches the list. `now_s` is the wall clock; pass 0 to
 * skip pruning when the clock is not yet trustworthy — a device that has not
 * had a GNSS fix or an SNTP sync since boot would otherwise decide every node
 * is ancient.
 *
 * Both return false when the card is absent, which is a state and not an error:
 * the configuration lives in flash and the device still knows who it is. */
bool mesh_nodedb_load(uint32_t now_s);
bool mesh_nodedb_save(void);

/* The display name, never NULL and never empty: the long name if we have one,
 * else the short name, else "!7c3d19af" — Meshtastic's own way of writing a
 * node that has not introduced itself. */
const char *mesh_nodedb_name(const mesh_node_t *n, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif
