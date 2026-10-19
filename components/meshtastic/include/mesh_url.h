/*
 * Channel URLs — the thing behind a Meshtastic QR code.
 *
 *     https://meshtastic.org/e/#<base64url of a ChannelSet protobuf>
 *     https://meshtastic.org/e/#<payload>?add=true
 *
 * TWO MODES, AND THE DIFFERENCE IS THE WHOLE POINT OF THE JOIN SCREEN.
 * Without `add`, the link REPLACES the receiver's channel list and its radio
 * settings — that is how somebody hands you a whole configuration. With
 * `?add=true` it adds channels and carries NO LoRa config, so joining a friend's
 * group does not silently move your radio onto their preset.
 *
 * Both were read out of Meshtastic-Apple's MeshtasticChannelURL.swift and its
 * tests rather than guessed: the query may sit INSIDE the fragment (after the
 * payload) or as an ordinary URL query, and the parser accepts either, so we
 * accept either too.
 *
 * This is the best-value integration in the phase: the camera already reads QR
 * codes (C2) and we already generate them (C1), so joining somebody's channel
 * is a decode away and sharing ours is an encode.
 *
 * WHAT A CHANNEL URL ACTUALLY CONTAINS, and it is more than people expect:
 * every channel's NAME and its PSK, plus the whole LoRa configuration — preset,
 * region, hop limit, frequency slot. That is why sharing one is not like
 * sharing a network name. Whoever photographs the code is in the channel and
 * can read everything on it. The sharing screen has to say so on the screen.
 *
 * Field numbers are pinned against meshtastic/protobufs v2.7.26:
 *   ChannelSet      1 repeated ChannelSettings, 2 Config.LoRaConfig
 *   ChannelSettings 2 psk, 3 name, 4 id, 5 uplink, 6 downlink, 7 module
 *   LoRaConfig      1 use_preset, 2 modem_preset, 3 bandwidth, 4 spread_factor,
 *                   5 coding_rate, 7 region, 8 hop_limit, 11 channel_num,
 *                   14 override_frequency
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "mesh_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_URL_PREFIX "https://meshtastic.org/e/#"

/* Longest URL we will build or accept. Thirty-two channels with 32-byte keys
 * and 11-byte names, base64'd, plus the LoRa config and the prefix. */
#define MESH_URL_MAX 2304

/* What a decoded URL yielded. Channels are in the order they appeared, which is
 * the order the sender had them in — slot 0 is their PRIMARY. */
typedef struct {
    mesh_channel_t channels[MESH_CHANNEL_SLOTS];
    int            channel_count;

    /* True for "?add=true": these channels are to be ADDED to what the receiver
     * already has, and the radio settings are theirs to keep. False means the
     * sender is handing over a whole configuration, which is a different and
     * much larger thing to agree to — the join screen must say which. */
    bool add_only;

    /* From the LoRaConfig, when present. `has_lora` is false for a URL that
     * carried channels only, in which case none of these mean anything and the
     * receiver keeps its own radio settings. */
    bool     has_lora;
    bool     use_preset;
    uint32_t modem_preset;      /* the raw enum; mesh_url_preset_name() maps it */
    /* The BANDWIDTH CODE, not kilohertz, and the difference is not cosmetic.
     * bwCodeToKHz() in MeshRadio.h maps 31 -> 31.25, 62 -> 62.5, 200 -> 203.125,
     * 400 -> 406.25, 800 -> 812.5, 1600 -> 1625; anything else is taken as
     * plain kHz. A real T-Deck running SFNarrow shows "62" in its bandwidth
     * field, which is 62.5 kHz — reading it as 62 000 Hz would be off by 800
     * parts per thousand and decode nothing.
     *
     * Only meaningful when use_preset is false. */
    uint32_t bandwidth_code;
    uint8_t  spread_factor;
    uint8_t  coding_rate;
    uint32_t region;            /* RegionCode; 3 is EU_868 */
    uint8_t  hop_limit;
    uint8_t  slot;              /* channel_num, 1-based as the firmware stores it */
    float    override_freq_mhz; /* 0 when not overridden */
} mesh_url_t;

/* Decode a channel URL. Accepts the full https:// form and a bare fragment,
 * because a QR code sometimes carries one and sometimes the other, and both
 * mean the same thing.
 *
 * Returns false on anything malformed. A URL is somebody else's data arriving
 * through a camera, so this refuses rather than salvages: a half-parsed channel
 * would join the wrong thing silently. */
bool mesh_url_decode(const char *url, mesh_url_t *out);

/* Build a URL that shares `cfg`'s channels.
 *
 * `add_only` picks the mode, and it is not cosmetic: false emits the LoRa
 * config too, so whoever scans it takes on our whole radio configuration; true
 * appends "?add=true" and OMITS the LoRa config, which is what "join my
 * channel" ought to mean. The sharing screen has to offer the choice, because
 * only the sender knows which they meant.
 *
 * Returns the length written, or 0 if it did not fit — never a truncated URL,
 * which would scan cleanly and decode to the wrong channel. */
size_t mesh_url_encode(const mesh_config_t *cfg, bool add_only, char *out, size_t cap);

/* Our preset table's name for a ModemPreset enum value, or NULL if we do not
 * carry that preset. NULL is the honest answer for a link built on a preset
 * this device cannot use — the two 500 kHz ones cannot work in EU868 at all. */
const char *mesh_url_preset_name(uint32_t modem_preset);

/* A bandwidth code in Hz, following bwCodeToKHz(). Returns 0 for code 0.
 * Exposed because a link with use_preset off carries the code, and every other
 * bandwidth in this project is in Hz. */
uint32_t mesh_url_bandwidth_hz(uint32_t code);

/* Merge a decoded link into a configuration.
 *
 * THE RULE THAT MATTERS: in add mode the PRIMARY CHANNEL IS NEVER TOUCHED, and
 * neither are the radio settings. Somebody sharing their group channel is not
 * offering to reconfigure your device, and a join that quietly moved your
 * primary would take you off the mesh you were already on — with no symptom but
 * silence.
 *
 * Add mode places each incoming channel in the first free slot ABOVE zero. A
 * channel whose name already exists is updated in place rather than duplicated,
 * because scanning a friend's code twice should not fill your list.
 *
 * Replace mode does what it says: the whole channel list and, if the link
 * carried one, the radio configuration. That is the mode that needs a
 * confirmation in front of it.
 *
 * `*placed` (optional) receives how many channels were actually written, which
 * is what a screen should report — "joined 1 of 3, no free slots" is the honest
 * answer when the list is full.
 *
 * Returns false if there was nothing to do: no channels, or add mode with every
 * slot taken. */
bool mesh_url_join(const mesh_url_t *u, mesh_config_t *cfg, int *placed);

/* --- mesh beacons (MESH_BEACON_APP, port 37) -------------------------------
 *
 * meshtastic.MeshBeacon, mesh_beacon.proto (firmware 2.8):
 *
 *   string message = 1;                                   welcome text
 *   ChannelSettings offer_channel = 2;                    name + PSK, to join
 *   Config.LoRaConfig.RegionCode offer_region = 3;        0 = not offered
 *   optional Config.LoRaConfig.ModemPreset offer_preset = 4;
 *   optional uint32 offer_frequency_slot = 5;             1-based, 0 = absent
 *
 * A node in beacon mode broadcasts one zero-hop, at most hourly, possibly on a
 * preset other than the one it advertises, so we hear only the beacons sent
 * where we already listen. The offer is ADVISORY: nothing is applied without a
 * person saying so. Here because it is a ChannelSettings and a preset, which
 * is what this file already reads for QR links -- and a beacon is joined
 * through mesh_url_join(), the same rules a scanned code goes through. */
#define MESH_BEACON_MSG_MAX 101   /* "Max 100 bytes enforced by firmware on send" */

typedef struct {
    char           message[MESH_BEACON_MSG_MAX];
    bool           has_channel;
    mesh_channel_t channel;       /* name and PSK; enabled when present */
    uint32_t       region;        /* RegionCode, 0 when not offered */
    bool           has_preset;    /* LONG_FAST is 0 and still an offer */
    uint32_t       preset;
    uint32_t       slot;          /* 0 when not advertised */
} mesh_beacon_t;

/* False only on malformed input. The message is a stranger's text: control
 * characters become spaces and the cut is never inside a UTF-8 character. */
bool mesh_beacon_decode(const uint8_t *buf, size_t len, mesh_beacon_t *out);

/* WHAT JOINING WOULD MEAN, and there is only ever one answer -- which is why
 * the invitation has one button and not two. Every channel on a Meshtastic
 * radio shares the primary's radio: region, modem and frequency (a slot that is
 * a hash of the primary's name unless pinned). So the offered channel can be
 * ADDED only when the mesh it belongs to is on exactly our frequency and modem;
 * anywhere else, joining means moving the whole radio. Mirrors the Android
 * client's beaconJoinOption(), itself after the iOS one, but compares the
 * radios the two configurations resolve to rather than their names, so a
 * community profile and a region's pinned slot compare as what they are. */
typedef enum {
    MESH_BEACON_TEXT_ONLY = 0,    /* no channel offered: a welcome, nothing to join */
    MESH_BEACON_JOINED,           /* that channel, on that radio, is already ours */
    MESH_BEACON_ADD,              /* our radio: a free slot takes it, no retune */
    MESH_BEACON_SWITCH,           /* elsewhere: the radio moves, channels replaced */
    MESH_BEACON_UNSUPPORTED,      /* a region or modem we cannot express */
} mesh_beacon_join_t;

typedef struct {
    mesh_beacon_join_t option;
    uint8_t     region;           /* the offered mesh's; ours when not offered */
    const char *modem;            /* its preset name, or "Custom" riding ours */
    uint32_t    freq_hz;          /* the frequency it resolves to, 0 unknown */
    uint8_t     slot;             /* the advertised slot, 0 when derived */
    const char *our_modem;
    uint32_t    our_freq_hz;
} mesh_beacon_plan_t;

/* Pure: reads the tables and the configuration, touches no hardware. Whether
 * THIS radio can tune there is asked when joining, by mesh_url_join(). */
void mesh_beacon_plan(const mesh_beacon_t *b, const mesh_config_t *cfg,
                      mesh_beacon_plan_t *out);

/* Apply the plan to the configuration: ADD is mesh_url_join() in add mode,
 * SWITCH in replace mode with the offered region, modem and slot -- and with
 * position sharing switched off, because the primary becomes a stranger's
 * channel and our location goes out on the primary. False, with `cfg`
 * untouched, when the plan is not ADD or SWITCH or the join refused (a full
 * channel list, a region or bandwidth this radio cannot use). */
bool mesh_beacon_join(const mesh_beacon_t *b, const mesh_beacon_plan_t *plan,
                      mesh_config_t *cfg);

#ifdef __cplusplus
}
#endif
