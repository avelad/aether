/*
 * Meshtastic configuration, and where it lives.
 *
 * Internal flash (`/store/mesh.cfg`), beside contacts and the calendar, because
 * it must survive a missing microSD and a reflash. The *data* — messages, the
 * node database, positions — goes to the card; see docs/apps/MESHTASTIC.md §7.
 *
 * The format is text, one `key = value` per line, PSKs in base64 exactly as
 * every Meshtastic app shows them. Not a protobuf blob: this file is the one
 * thing a person may need to read or repair by hand when a radio will not talk
 * to the mesh, and "AQ==" beside a channel name is a diagnosis where 0x01 in a
 * hex dump is a puzzle.
 *
 * PARSING IS DELIBERATELY SEPARATE FROM FILE I/O. mesh_config_parse() and
 * mesh_config_format() are pure string functions with no dependency on
 * os_store, which is what lets them be tested on a host with no board, the same
 * shape vcard and ical already use here.
 *
 * UNKNOWN KEYS ARE IGNORED, not fatal. A config written by a later version of
 * this firmware must still load, minus whatever it gained.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_msg.h"
#include "mesh_router.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_CONFIG_PATH "/store/mesh.cfg"

/* Meshtastic 2.8 NodeInfoLite: 24 useful UTF-8 bytes plus the terminator.
 * User on the wire remains readable up to its 40-byte buffer. */
#define MESH_LONG_NAME_MAX  25
#define MESH_SHORT_NAME_MAX 5
#define MESH_RADIO_NAME_MAX 20

/* Position precision is a number of BITS kept in the latitude and longitude
 * that go out in a position packet, not a distance. Zero means no position is
 * sent at all; 32 means the full value. Anything between masks off low bits,
 * which is what makes a deliberately coarse choice possible — "findable to
 * within a kilometre" rather than "findable to within ten metres".
 *
 * The exact ladder of bits-to-distance the phone apps show has NOT been
 * verified against the firmware and must be before it is put on a screen. */
#define MESH_POS_PRECISION_OFF   0
#define MESH_POS_PRECISION_EXACT 32

enum {
    MESH_TELEM_BATTERY = 1u << 0,
    MESH_TELEM_VOLTAGE = 1u << 1,
    MESH_TELEM_CHANNEL = 1u << 2,
    MESH_TELEM_AIRTIME = 1u << 3,
    MESH_TELEM_UPTIME = 1u << 4,
    MESH_TELEM_CURRENT = 1u << 5,
    MESH_TELEM_DEVICE = 31,
    MESH_TELEM_ALL = 63,
};
#define MESH_TELEMETRY_INTERVAL_COUNT   8
#define MESH_TELEMETRY_INTERVAL_DEFAULT 1800u
extern const uint32_t mesh_telemetry_intervals_s[MESH_TELEMETRY_INTERVAL_COUNT];
bool mesh_telemetry_interval_valid(uint32_t seconds);

#define MESH_BEACON_TX_MESSAGE_MAX 61 /* nanopb configuration: 60 UTF-8 bytes */
#define MESH_BEACON_INTERVAL_COUNT 7
#define MESH_BEACON_INTERVAL_MIN   3600u
#define MESH_BEACON_CHANNEL_NONE   UINT8_MAX
extern const uint32_t mesh_beacon_intervals_s[MESH_BEACON_INTERVAL_COUNT];
bool mesh_beacon_interval_valid(uint32_t seconds);

typedef struct {
    /* Identity is CRC-32 of the persistent X25519 public key. The previous ID
     * repairs locks on locally owned waypoints when their card is mounted. */
    uint32_t node_num;
    uint32_t previous_node_num;
    uint8_t signature_policy; /* mesh_signature_policy_t; Compatible by default */
    char long_name[MESH_LONG_NAME_MAX];
    char short_name[MESH_SHORT_NAME_MAX];
    /* What we tell the mesh about ourselves (NODE_STATUS_APP): one sentence,
     * 80 bytes, empty for none. Beside the names because it travels like them
     * and is read on other people's screens like them. */
    char status[MESH_STATUS_MAX];

    /* Radio state is persisted independently: region, standard modem preset,
     * and optional community profile. A custom modem carries its own values. */
    uint8_t region;                 /* canonical Meshtastic RegionCode */
    char preset[MESH_RADIO_NAME_MAX];
    char community_profile[MESH_RADIO_NAME_MAX];
    bool use_preset;
    uint32_t bandwidth_hz;           /* used only when use_preset is false */
    uint8_t spread_factor;
    uint8_t coding_rate;
    uint8_t slot;
    uint32_t override_freq_hz;     /* 0 = derive from preset/slot */
    uint8_t hop_limit;             /* 0-7 — three bits on the wire, not a policy */

    bool congestion_control;
    bool adaptive_hops;

    /* Position. OFF by default and never turned on as a side effect of
     * anything — see docs/apps/MESHTASTIC.md §6. */
    bool position_enabled;
    /* The plain timer. 7200 s to match what a real T-Deck ships with — a
     * device that spends most of its life stationary. */
    uint16_t position_interval_s;
    /* Smart position: send on movement instead of only on the clock. The floor
     * is what stops a brisk walk transmitting continuously. Observed defaults,
     * not chosen ones. */
    bool position_smart;
    uint16_t position_min_distance_m;
    uint16_t position_min_interval_s;

    /* Node-wide opt-in, independent of radio profiles and position sharing.
     * DeviceMetrics carries the first five fields; current uses PowerMetrics
     * channel 1, in mA, in a separate packet. */
    bool telemetry_enabled;
    uint8_t telemetry_fields;
    uint32_t telemetry_interval_s;

    /* Explicit invitation opt-in. The binding covers the offered channel,
     * primary transport channel and radio, so edits require fresh consent. */
    bool beacon_enabled;
    uint8_t beacon_channel;
    uint32_t beacon_interval_s;
    char beacon_message[MESH_BEACON_TX_MESSAGE_MAX];
    uint8_t beacon_binding[32];

    /* --- the identity that makes a direct message direct ------------------
     *
     * X25519. Generated once, on the first boot that has an RNG, and then never
     * again: the public half is what every other node keys a DM to us on, so
     * regenerating it silently makes every peer's stored copy wrong and their
     * messages undecodable — with no error anywhere, because a DM we cannot
     * decrypt is indistinguishable from one meant for somebody else.
     *
     * STORED IN PLAIN TEXT, in /store/mesh.cfg, like the Wi-Fi passwords and by
     * the same decision (ARCHITECTURE §7.8). Anyone who can read the flash can
     * read this key and then read every direct message ever sent to this node.
     * That is worse than a Wi-Fi password and it is written here so nobody has
     * to discover it.
     *
     * The public half is derived rather than stored — one source of truth, and
     * a stored pair can disagree with itself. */
    bool has_pkc_key;
    uint8_t pkc_private[32];

    mesh_channel_t channels[MESH_CHANNEL_SLOTS];
} mesh_config_t;

/* CRC-32/ISO-HDLC of the 32-byte X25519 public key (Meshtastic 2.8 identity). */
uint32_t mesh_node_id(const uint8_t public_key[32]);

/* Aether's defaults for a node that has never been configured: fixed CLIENT_MUTE,
 * LongFast, position off, the default channel on slot 0, and the names it would
 * pick for itself ("Meshtastic a1b2" / "a1b2"). `node_num` may be 0, in which
 * case the names are left empty for the caller to fill once it has a key. */
void mesh_config_defaults(mesh_config_t *cfg, uint32_t node_num);

/* Human-facing radio profile name. Community names take precedence over the
 * canonical modem preset name; this is presentation-only and must never feed
 * hashes, modem configuration or Meshtastic QR encoding. */
const char *mesh_config_display_name(const mesh_config_t *cfg);

/* WHICH RADIO PROFILE THIS IS, as one number.
 *
 * A radio profile is what decides who can hear you: the region, the modem
 * (a standard preset, a community profile or custom parameters) and an
 * explicitly pinned slot or frequency. Two configurations with the same id are
 * on the same mesh; switching between ids is what keeps a channel set
 * (mesh_profiles.h) and tags the message history (mesh_conv_t.profile).
 * Never 0. The derived frequency slot is deliberately left out: it follows
 * the primary channel's name, and the channels are what a profile owns. */
uint32_t mesh_config_profile_id(const mesh_config_t *cfg);

/* "LongFast · EU_868": what a person calls the profile. */
void mesh_config_profile_label(const mesh_config_t *cfg, char *out, size_t cap);

/* The primary channel a profile starts with: a community profile's own
 * channel, or Meshtastic's default (empty name, key AQ==). */
void mesh_config_default_primary(const mesh_config_t *cfg, mesh_channel_t *out);

/* Same name and key: the parts a person configured, not the derived cache. */
bool mesh_channel_same(const mesh_channel_t *a, const mesh_channel_t *b);

/* Adopt the public-key identity, preserving chosen names and the private key. */
bool mesh_config_adopt_identity(mesh_config_t *cfg, const uint8_t public_key[32]);
/* Establish and save a key/ID before either the UI or the radio publishes it.
 * Failure leaves the caller's configuration untouched. */
bool mesh_config_ensure_identity(mesh_config_t *cfg);

/* Set our status from what somebody typed: leading and trailing blanks go,
 * control characters become spaces and the cut at 80 bytes is never inside a
 * UTF-8 character. NULL or blank clears it. */
void mesh_config_set_status(mesh_config_t *cfg, const char *text);

/* Channel PSKs entered by a person: Base64 (optionally "base64:") or hex
 * (optionally "0x"). Accept the Meshtastic one-byte shorthand and full
 * 16/32-byte keys; reject malformed or weak-length input. Returns bytes or -1.
 * These are shared channel keys, never the node's X25519 private key. */
int mesh_config_psk_parse(const char *text, uint8_t out[MESH_KEY_MAX]);
size_t mesh_config_psk_format(const uint8_t *key, size_t size, char *out, size_t cap);

/* Re-derive every channel's cached key and hash from the current preset.
 *
 * MUST be called after changing `preset` or any channel's name or PSK. It is
 * not housekeeping: a channel whose stored name is empty hashes the PRESET's
 * name, so switching from LongFast to SFNarrow changes the default channel's
 * hash — and a channel left with a stale hash silently matches nothing. The
 * radio then looks dead rather than misconfigured.
 *
 * mesh_config_parse() calls this, so a freshly loaded config is always
 * consistent; it is the in-memory edits that need it. */
void mesh_config_reprepare(mesh_config_t *cfg);

/* The frequency the radio must use. Returns 0 for an invalid preset, slot or
 * explicit frequency, so Settings and the PHY cannot silently disagree. */
uint32_t mesh_config_frequency_hz(const mesh_config_t *cfg);
uint32_t mesh_config_bandwidth_hz(const mesh_config_t *cfg);
uint8_t mesh_config_spread_factor(const mesh_config_t *cfg);
uint8_t mesh_config_coding_rate(const mesh_config_t *cfg);
bool mesh_config_apply_community(mesh_config_t *cfg, const char *name);

/* Parse a config file. Returns false only if `text` or `cfg` is NULL — a file
 * with unreadable lines loads what it can, because refusing the whole
 * configuration over one bad line would strand a device with no way back.
 * `*bad_lines` (optional) receives how many were skipped, so a caller can say
 * so rather than pretending the load was clean. */
bool mesh_config_parse(const char *text, mesh_config_t *cfg, int *bad_lines);

/* Render to text. Returns the length written, or 0 if it did not fit — never a
 * truncated config, which would load as a valid one missing channels. */
size_t mesh_config_format(const mesh_config_t *cfg, char *out, size_t cap);

/* Load from / save to MESH_CONFIG_PATH. Returns false if the store is
 * unavailable or the write failed; a caller that ignores that will believe a
 * setting was kept when it was not. */
bool mesh_config_load(mesh_config_t *cfg);
/* SAVING A DIFFERENT RADIO PROFILE SWAPS THE CHANNEL SET.
 *
 * When `cfg` is on another profile than the stored file, the outgoing
 * profile's channels are kept (mesh_profiles_switch()) and `cfg`'s channels
 * are replaced by the incoming profile's kept set or its defaults -- or, when
 * the caller brought channels of its own (a QR code), merged with it. So
 * `cfg` may come back changed, and is what was written. Every path that
 * changes the radio goes through here, so none of them can skip it. */
bool mesh_config_save(mesh_config_t *cfg);
/* Retain the chosen primary, merge saved private channels, and keep the
 * outgoing profile. Fails before a switch when the merged set cannot fit. */
bool mesh_config_save_selected_channels(mesh_config_t *cfg);

/* Position permissions fail closed; broadcasts use the first allowed slot.
 * A PKI request without channel context is evaluated against the primary. */
uint8_t mesh_config_position_precision(const mesh_config_t *cfg, int channel);
int mesh_config_position_channel(const mesh_config_t *cfg);

#ifdef __cplusplus
}
#endif
