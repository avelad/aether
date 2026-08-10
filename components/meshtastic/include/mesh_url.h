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

/* Longest URL we will build or accept. Eight channels with 32-byte keys and
 * 11-byte names, base64'd, plus the LoRa config and the prefix. */
#define MESH_URL_MAX 512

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

#ifdef __cplusplus
}
#endif
