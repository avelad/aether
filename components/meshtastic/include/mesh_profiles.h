/*
 * The channel sets of the radio profiles that are not in use.
 *
 * A channel belongs to the mesh it was set up on, and that mesh is a radio
 * profile (mesh_config_profile_id()): the people on #Familia are on LongFast,
 * and moving the radio to MediumFast does not bring them along. So a profile
 * switch puts the outgoing profile's channels away here, exactly as they were,
 * and brings back the incoming profile's -- or, the first time, its defaults.
 * Nothing is deleted by a switch; only "forget this profile" deletes.
 *
 * WHAT IS KEPT. Every channel a person configured, with or without messages,
 * because a private channel's key cannot be got back from the air. The
 * untouched default primary (mesh_config_default_primary()) is kept only when
 * it has messages: without them there is nothing to lose, the next switch back
 * recreates it, and a profile tried for a minute does not linger in the list.
 *
 * Internal flash, /store/mesh_profiles.cfg, the same `key = value` text as
 * mesh.cfg with one "[profile]" section per kept profile. Only the radio and
 * the channels: the identity and its private key stay in mesh.cfg alone.
 *
 * One owner: the UI task. Settings, the app and a scanned code all switch
 * through mesh_config_save(), which calls mesh_profiles_switch().
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_PROFILES_PATH "/store/mesh_profiles.cfg"
/* Profiles kept at once. A ninth evicts the one put away longest ago, which is
 * the one least likely to come back. */
#define MESH_PROFILES_MAX  8

int                  mesh_profiles_count(void);
const mesh_config_t *mesh_profiles_at(int index);
const mesh_config_t *mesh_profiles_find(uint32_t id);

/* `cfg` is about to replace `before` and is on a different profile.
 *
 * `before`'s channels are kept under its profile. Then, when `cfg` carries the
 * same channels as `before` (a radio change, from Settings or from here), its
 * channels become the incoming profile's kept set, or its defaults; when it
 * brought channels of its own (a QR code that replaces the configuration),
 * those stay and the kept set is merged in behind them -- the same channel
 * once, the rest in free slots, their history moved with them. The incoming
 * profile then leaves this store: it is the live configuration now.
 *
 * Persists the store. Returns false only when that write failed. */
bool mesh_profiles_switch(const mesh_config_t *before, mesh_config_t *cfg);
/* Keep an explicitly selected primary and merge existing private channels;
 * fail before mutation when the merged set cannot fit. */
bool mesh_profiles_switch_selected(const mesh_config_t *before, mesh_config_t *cfg);

/* The configuration that moves `cfg` onto kept profile `id`: `cfg` with that
 * profile's radio settings. Pass it to mesh_config_save(), which swaps the
 * channels. False when no such profile is kept. */
bool mesh_profiles_activate(uint32_t id, const mesh_config_t *cfg, mesh_config_t *next);

/* Delete a kept profile, its channel history with it. Direct messages stay. */
bool mesh_profiles_forget(uint32_t id);

/* Whether a kept channel is worth anything: configured by a person, or
 * holding messages. The untouched default primary with no messages is not. */
bool mesh_profiles_channel_kept(const mesh_config_t *profile, int slot, uint32_t id);

/* Text form, pure, for the host tests. */
size_t mesh_profiles_format(char *out, size_t cap);
bool   mesh_profiles_parse(const char *text);
void   mesh_profiles_clear(void);

bool mesh_profiles_load(void);
bool mesh_profiles_save(void);

#ifdef __cplusplus
}
#endif
