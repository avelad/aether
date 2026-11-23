#include "mesh_profiles.h"

#include <stdio.h>
#include <string.h>

#include "mesh_msgs.h"

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

/* Oldest put away first, so eviction takes index 0. */
EXT_RAM_BSS_ATTR static mesh_config_t s_kept[MESH_PROFILES_MAX];
static int s_n;
static bool s_loaded;

/* Text big enough for every profile with every slot filled. */
#define PROFILES_TEXT_MAX (MESH_PROFILES_MAX * (512 + MESH_CHANNEL_SLOTS * 128))

/* Loaded on first use. A store that was not mounted yet leaves it unloaded,
 * so the next call tries again rather than treating the kept sets as none. */
static void ensure_loaded(void)
{
#ifndef MESH_PROFILES_NO_STORE
    if (!s_loaded) {
        mesh_profiles_load();
    }
#else
    s_loaded = true;
#endif
}

void mesh_profiles_clear(void)
{
    memset(s_kept, 0, sizeof s_kept);
    s_n = 0;
    s_loaded = true;
}

int mesh_profiles_count(void)
{
    ensure_loaded();
    return s_n;
}

const mesh_config_t *mesh_profiles_at(int index)
{
    ensure_loaded();
    return index >= 0 && index < s_n ? &s_kept[index] : NULL;
}

static int index_of(uint32_t id)
{
    for (int i = 0; i < s_n; i++) {
        if (mesh_config_profile_id(&s_kept[i]) == id) {
            return i;
        }
    }
    return -1;
}

const mesh_config_t *mesh_profiles_find(uint32_t id)
{
    ensure_loaded();
    const int i = index_of(id);
    return i < 0 ? NULL : &s_kept[i];
}

static void remove_at(int i)
{
    if (i < 0 || i >= s_n) {
        return;
    }
    memmove(&s_kept[i], &s_kept[i + 1], (size_t)(s_n - i - 1) * sizeof s_kept[0]);
    memset(&s_kept[--s_n], 0, sizeof s_kept[0]);
}

bool mesh_profiles_channel_kept(const mesh_config_t *profile, int slot, uint32_t id)
{
    if (profile == NULL || slot < 0 || slot >= MESH_CHANNEL_SLOTS) {
        return false;
    }
    const mesh_channel_t *c = &profile->channels[slot];
    if (!c->enabled) {
        return false;
    }
    if (slot == 0) {
        mesh_channel_t d;
        mesh_config_default_primary(profile, &d);
        if (mesh_channel_same(c, &d) && mesh_msgs_channel_count(id, 0) == 0) {
            return false;
        }
    }
    return true;
}

/* Did the caller bring channels of its own, or only move the radio? A radio
 * move from Settings leaves the channels as they were -- except that applying a
 * community profile also writes that profile's own primary, which is its
 * default and so still "only the radio". */
static bool brought_own(const mesh_config_t *before, const mesh_config_t *cfg)
{
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        if (!mesh_channel_same(&before->channels[i], &cfg->channels[i])) {
            return true;
        }
    }
    if (mesh_channel_same(&before->channels[0], &cfg->channels[0])) {
        return false;
    }
    mesh_channel_t d;
    mesh_config_default_primary(cfg, &d);
    return !mesh_channel_same(&cfg->channels[0], &d);
}

static int slot_holding(const mesh_config_t *cfg, const mesh_channel_t *c)
{
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (cfg->channels[i].enabled && mesh_channel_same(&cfg->channels[i], c)) {
            return i;
        }
    }
    return -1;
}

static int free_slot(const mesh_config_t *cfg)
{
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        if (!cfg->channels[i].enabled) {
            return i;
        }
    }
    return -1;
}

/* Whether cfg has room for every enabled channel of `from` it lacks. Slot 0
 * counts as room only when `primary` says it may take one. */
static bool merge_fits(const mesh_config_t *cfg, const mesh_channel_t *from, bool primary)
{
    unsigned free = primary && !cfg->channels[0].enabled ? 1 : 0;
    unsigned missing = 0;
    for (unsigned i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        if (!cfg->channels[i].enabled) {
            free++;
        }
    }
    for (unsigned i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (from[i].enabled && slot_holding(cfg, &from[i]) < 0) {
            missing++;
        }
    }
    return missing <= free;
}
/* Add `from`'s channels to cfg where missing, and move profile `id`'s
 * history to the slots they now occupy. A channel with no room is left out,
 * and its history goes with it. */
static void merge_channels(mesh_config_t *cfg, const mesh_channel_t *from, uint32_t id, bool primary)
{
    uint8_t map[MESH_CHANNEL_SLOTS];
    memset(map, 0xff, sizeof map);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        const mesh_channel_t *c = &from[i];
        if (!c->enabled) {
            continue;
        }
        int j = slot_holding(cfg, c);
        if (j < 0) {
            j = (primary && i == 0 && !cfg->channels[0].enabled) ? 0 : free_slot(cfg);
            if (j < 0) {
                continue;
            }
            cfg->channels[j] = *c;
        }
        map[i] = (uint8_t)j;
    }
    mesh_msgs_remap_channels(id, map, MESH_CHANNEL_SLOTS);
}
/* Put the outgoing set away: the radio and the channels, nothing that
 * identifies this node. */
static void profile_keep(const mesh_config_t *before, uint32_t out_id)
{
    EXT_RAM_BSS_ATTR static mesh_config_t keep;
    keep = *before;
    keep.node_num = 0;
    keep.previous_node_num = 0;
    keep.signature_policy = 0;
    keep.long_name[0] = keep.short_name[0] = keep.status[0] = '\0';
    keep.has_pkc_key = false;
    memset(keep.pkc_private, 0, sizeof keep.pkc_private);
    int kept = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (mesh_profiles_channel_kept(before, i, out_id)) {
            kept++;
        } else {
            memset(&keep.channels[i], 0, sizeof keep.channels[i]);
        }
    }
    remove_at(index_of(out_id));
    if (kept) {
        if (s_n == MESH_PROFILES_MAX) {
            mesh_msgs_forget_profile(mesh_config_profile_id(&s_kept[0]));
            remove_at(0);
        }
        s_kept[s_n++] = keep;
    }
}
static bool profiles_switch(const mesh_config_t *before, mesh_config_t *cfg, bool selected_channels)
{
    if (before == NULL || cfg == NULL) {
        return false;
    }
    ensure_loaded();
    const uint32_t out_id = mesh_config_profile_id(before);
    const uint32_t in_id = mesh_config_profile_id(cfg);
    if (out_id == in_id) {
        if (!selected_channels) {
            return true;
        }
        if (!merge_fits(cfg, before->channels, false)) {
            return false;
        }
        merge_channels(cfg, before->channels, in_id, false);
        mesh_config_reprepare(cfg);
        return true;
    }
    const bool own = selected_channels || brought_own(before, cfg);
    /* A chosen public primary must not replace a saved private key. Count
     * merge capacity before mutating either profile or its history. */
    const int incoming = index_of(in_id);
    if (selected_channels && incoming >= 0 && !merge_fits(cfg, s_kept[incoming].channels, true)) {
        return false;
    }
    profile_keep(before, out_id);

    /* Bring the incoming one back. */
    const int k = index_of(in_id);
    if (!own) {
        memset(cfg->channels, 0, sizeof cfg->channels);
        if (k >= 0) {
            memcpy(cfg->channels, s_kept[k].channels, sizeof cfg->channels);
        }
        if (!cfg->channels[0].enabled) {
            mesh_config_default_primary(cfg, &cfg->channels[0]);
        }
    } else if (k >= 0) {
        merge_channels(cfg, s_kept[k].channels, in_id, true);
    }
    remove_at(k);
    mesh_config_reprepare(cfg);
    return mesh_profiles_save();
}

bool mesh_profiles_switch(const mesh_config_t *before, mesh_config_t *cfg)
{
    return profiles_switch(before, cfg, false);
}
bool mesh_profiles_switch_selected(const mesh_config_t *before, mesh_config_t *cfg)
{
    return profiles_switch(before, cfg, true);
}

bool mesh_profiles_activate(uint32_t id, const mesh_config_t *cfg, mesh_config_t *next)
{
    const mesh_config_t *p = mesh_profiles_find(id);
    if (p == NULL || cfg == NULL || next == NULL) {
        return false;
    }
    *next = *cfg;
    next->region = p->region;
    memcpy(next->preset, p->preset, sizeof next->preset);
    memcpy(next->community_profile, p->community_profile, sizeof next->community_profile);
    next->use_preset = p->use_preset;
    next->bandwidth_hz = p->bandwidth_hz;
    next->spread_factor = p->spread_factor;
    next->coding_rate = p->coding_rate;
    next->slot = p->slot;
    next->override_freq_hz = p->override_freq_hz;
    mesh_config_reprepare(next);
    return true;
}

bool mesh_profiles_forget(uint32_t id)
{
    ensure_loaded();
    const int i = index_of(id);
    if (i < 0) {
        return false;
    }
    remove_at(i);
    mesh_msgs_forget_profile(id);
    return mesh_profiles_save();
}

/* ---------------------------------------------------------------- text --- */

size_t mesh_profiles_format(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    int n = snprintf(out, cap,
        "# Aether Meshtastic: channels of the radio profiles not in use.\n"
        "# One [profile] per profile; keys as in mesh.cfg.\n");
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    size_t used = (size_t)n;
    for (int p = 0; p < s_n; p++) {
        const mesh_config_t *c = &s_kept[p];
        /* "ch0.off" first: a set kept without its default primary must load
         * without one, not with the parser's default in its place. */
        n = snprintf(out + used, cap - used,
            "[profile]\nch0.off = 1\nregion = %u\npreset = %s\ncommunity = %s\n"
            "use_preset = %s\nbw_hz = %u\nsf = %u\ncr = %u\nslot = %u\nfreq_hz = %u\n",
            (unsigned)c->region, c->preset, c->community_profile, c->use_preset ? "true" : "false",
            (unsigned)c->bandwidth_hz, (unsigned)c->spread_factor, (unsigned)c->coding_rate,
            (unsigned)c->slot, (unsigned)c->override_freq_hz);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
        for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
            const mesh_channel_t *ch = &c->channels[i];
            if (!ch->enabled) {
                continue;
            }
            char b64[64] = "";
            if (ch->psk_len && mesh_config_psk_format(ch->psk, ch->psk_len, b64, sizeof b64) == 0) {
                return 0;                       /* a key we cannot write down */
            }
            n = snprintf(out + used, cap - used,
                "ch%d.name = %s\nch%d.psk = %s\nch%d.aead = %s\nch%d.pos_bits = %u\n", i, ch->name, i, b64, i,
                ch->use_aead ? "true" : "false", i, (unsigned)ch->position_precision);
            if (n < 0 || (size_t)n >= cap - used) {
                return 0;   /* never truncate */
            }
            used += (size_t)n;
        }
    }
    return used;
}

bool mesh_profiles_parse(const char *text)
{
    mesh_profiles_clear();
    if (text == NULL) {
        return false;
    }
    EXT_RAM_BSS_ATTR static char section[512 + MESH_CHANNEL_SLOTS * 128];
    const char *p = strstr(text, "[profile]");
    while (p && s_n < MESH_PROFILES_MAX) {
        p += strlen("[profile]");
        const char *next = strstr(p, "[profile]");
        size_t len = next ? (size_t)(next - p) : strlen(p);
        if (len >= sizeof section) {
            len = sizeof section - 1;
        }
        memcpy(section, p, len);
        section[len] = '\0';
        mesh_config_t *c = &s_kept[s_n];
        mesh_config_parse(section, c, NULL);
        c->node_num = 0;
        bool any = false;
        for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
            any = any || c->channels[i].enabled;
        }
        /* A profile with no channel left is nothing to bring back; two
         * sections for one profile keep the later one. */
        if (any) {
            const int dup = index_of(mesh_config_profile_id(c));
            if (dup >= 0) {
                s_kept[dup] = *c;
                memset(c, 0, sizeof *c);
            } else {
                s_n++;
            }
        }
        p = next;
    }
    return true;
}

/* ---------------------------------------------------------------- files -- */

#ifndef MESH_PROFILES_NO_STORE
#include "os_store.h"

EXT_RAM_BSS_ATTR static char s_text[PROFILES_TEXT_MAX];

bool mesh_profiles_load(void)
{
    mesh_profiles_clear();
    if (!os_store_ready()) {
        s_loaded = false;
        return false;
    }
    const int n = os_store_read(MESH_PROFILES_PATH, s_text, sizeof s_text - 1);
    if (n <= 0) {
        return false;          /* none kept yet: an empty store */
    }
    s_text[n] = '\0';
    return mesh_profiles_parse(s_text);
}

bool mesh_profiles_save(void)
{
    if (!os_store_ready()) {
        return false;
    }
    const size_t n = mesh_profiles_format(s_text, sizeof s_text);
    if (n == 0) {
        return false;
    }
    return os_store_write(MESH_PROFILES_PATH, s_text, n);
}
#else
bool mesh_profiles_load(void)
{
    return true;
}
bool mesh_profiles_save(void)
{
    return true;
}
#endif
