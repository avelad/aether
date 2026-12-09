/*
 * Radio profiles: a switch keeps the channels it leaves and brings back the
 * ones it returns to, and the history follows the profile it was heard on.
 *
 * The expectations are the behaviour a person can check by hand on a stock
 * Meshtastic node: the default channel's displayed name is the PRESET's name
 * (Channels::getName()), so LongFast's default channel reads "LongFast" and
 * MediumFast's reads "MediumFast" -- two different channels. Everything else is
 * the contract in mesh_profiles.h, checked through the public API only.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_config.h"
#include "mesh_msgs.h"
#include "mesh_presets.h"
#include "mesh_profiles.h"

static int fails;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
            fails++;                                      \
        }                                                 \
    } while (0)

/* What mesh_config_save() does around the file write. */
static void save_as(mesh_config_t *stored, mesh_config_t *next)
{
    if (mesh_config_profile_id(stored) != mesh_config_profile_id(next)) {
        mesh_profiles_switch(stored, next);
    }
    *stored = *next;
    mesh_msgs_set_profile(mesh_config_profile_id(next));
}

static void set_preset(mesh_config_t *c, const char *preset)
{
    snprintf(c->preset, sizeof c->preset, "%s", preset);
    c->community_profile[0] = '\0';
    c->use_preset = true;
    c->bandwidth_hz = c->spread_factor = c->coding_rate = 0;
    c->slot = 0;
    c->override_freq_hz = 0;
    mesh_config_reprepare(c);
}

static void add_channel(mesh_config_t *c, int slot, const char *name, uint8_t key)
{
    mesh_channel_t *ch = &c->channels[slot];
    memset(ch, 0, sizeof *ch);
    ch->enabled = true;
    snprintf(ch->name, sizeof ch->name, "%s", name);
    memset(ch->psk, key, 16);
    ch->psk_len = 16;
    mesh_config_reprepare(c);
}

static void heard(uint8_t slot, uint32_t id, const char *text)
{
    const mesh_conv_t c = {.dm = false, .channel = slot};
    mesh_msgs_add_rx(&c, 0x11223344, id, 1000 + id, 1, text);
}

static void reset(mesh_config_t *stored)
{
    mesh_profiles_clear();
    mesh_msgs_clear();
    mesh_config_defaults(stored, 0x01020304);
    mesh_msgs_set_profile(mesh_config_profile_id(stored));
}

static void test_ids(void)
{
    printf("profiles: the id names the mesh, not the channels\n");
    mesh_config_t a, b;
    mesh_config_defaults(&a, 1);
    b = a;
    CHECK(mesh_config_profile_id(&a) == mesh_config_profile_id(&b), "same config, same id");
    add_channel(&b, 1, "Familia", 0x42);
    CHECK(mesh_config_profile_id(&a) == mesh_config_profile_id(&b), "a channel does not change the id");
    set_preset(&b, "MediumFast");
    CHECK(mesh_config_profile_id(&a) != mesh_config_profile_id(&b), "another preset is another profile");
    b = a;
    b.region = MESH_REGION_EU_433;
    CHECK(mesh_config_profile_id(&a) != mesh_config_profile_id(&b), "another region is another profile");
    b = a;
    b.override_freq_hz = 869500000u;
    CHECK(mesh_config_profile_id(&a) != mesh_config_profile_id(&b), "a pinned frequency is another profile");
    b = a;
    CHECK(mesh_config_apply_community(&b, "SFNarrow"), "SFNarrow applies");
    CHECK(mesh_config_profile_id(&a) != mesh_config_profile_id(&b), "a community profile is its own");
    char label[48];
    mesh_config_profile_label(&a, label, sizeof label);
    CHECK(strcmp(label, "LongFast \302\267 EU_868") == 0, "label '%s'", label);
    mesh_config_profile_label(&b, label, sizeof label);
    CHECK(strcmp(label, "SFNarrow \302\267 EU_868") == 0, "label '%s'", label);
}

static void test_switch_and_back(void)
{
    printf("profiles: LongFast -> MediumFast keeps LongFast's channels, and back restores them\n");
    mesh_config_t stored, next;
    reset(&stored);
    add_channel(&stored, 1, "Familia", 0x42);
    const uint32_t longfast = mesh_config_profile_id(&stored);
    heard(0, 1, "hola LongFast");
    heard(0, 2, "otra");

    next = stored;
    set_preset(&next, "MediumFast");
    const uint32_t medium = mesh_config_profile_id(&next);
    save_as(&stored, &next);

    CHECK(stored.channels[0].enabled && stored.channels[0].name[0] == '\0' &&
              stored.channels[0].psk_len == 1 && stored.channels[0].psk[0] == 1,
        "the new profile starts with the default primary");
    CHECK(!stored.channels[1].enabled, "Familia does not follow the radio to MediumFast");
    CHECK(strcmp(mesh_channel_effective_name(&stored.channels[0]), "MediumFast") == 0,
        "live default channel reads '%s'", mesh_channel_effective_name(&stored.channels[0]));

    const mesh_config_t *kept = mesh_profiles_find(longfast);
    CHECK(kept != NULL && mesh_profiles_count() == 1, "LongFast is kept");
    if (kept) {
        CHECK(strcmp(mesh_channel_effective_name(&kept->channels[0]), "LongFast") == 0,
            "the kept default channel is still called '%s'", mesh_channel_effective_name(&kept->channels[0]));
        CHECK(kept->channels[1].enabled && strcmp(kept->channels[1].name, "Familia") == 0 &&
                  kept->channels[1].psk_len == 16 && kept->channels[1].psk[0] == 0x42,
            "Familia is kept with its key");
        CHECK(kept->node_num == 0 && !kept->has_pkc_key, "no identity in the kept set");
    }

    const mesh_conv_t live0 = {.dm = false, .channel = 0};
    const mesh_conv_t old0 = {.dm = false, .channel = 0, .profile = longfast};
    CHECK(mesh_msgs_channel_count(medium, 0) == 0, "MediumFast's channel 0 has no history");
    CHECK(mesh_msgs_channel_count(longfast, 0) == 2, "LongFast's history stays LongFast's");
    CHECK(!mesh_conv_active(&old0) && mesh_conv_active(&live0), "only the live profile is active");
    CHECK(!mesh_conv_same(&live0, &old0), "slot 0 here and slot 0 there are different conversations");
    CHECK(mesh_msgs_unread(&old0) == 2 && mesh_msgs_unread(&live0) == 0, "unread counts stay apart");

    next = stored;
    set_preset(&next, "LongFast");
    save_as(&stored, &next);
    CHECK(stored.channels[1].enabled && strcmp(stored.channels[1].name, "Familia") == 0,
        "switching back brings Familia back in its slot");
    CHECK(mesh_profiles_find(longfast) == NULL, "the live profile leaves the store");
    CHECK(
        mesh_profiles_find(medium) == NULL, "MediumFast had only an untouched, silent default: nothing kept");
    CHECK(mesh_msgs_unread(&live0) == 2, "LongFast's messages are live again");
}

static void test_default_with_messages(void)
{
    printf("profiles: the default channel is kept only with messages\n");
    mesh_config_t stored, next;
    reset(&stored);
    const uint32_t longfast = mesh_config_profile_id(&stored);
    next = stored;
    set_preset(&next, "MediumFast");
    save_as(&stored, &next);
    CHECK(mesh_profiles_find(longfast) == NULL, "silent default: not kept");

    heard(0, 7, "en MediumFast");
    const uint32_t medium = mesh_config_profile_id(&stored);
    next = stored;
    set_preset(&next, "LongFast");
    save_as(&stored, &next);
    const mesh_config_t *kept = mesh_profiles_find(medium);
    CHECK(kept != NULL && kept->channels[0].enabled, "a default with a message is kept");
}

static void test_community_does_not_overwrite(void)
{
    printf("profiles: applying a community profile keeps the primary it replaces\n");
    mesh_config_t stored, next;
    reset(&stored);
    snprintf(stored.channels[0].name, sizeof stored.channels[0].name, "Casa");
    stored.channels[0].psk_len = 16;
    memset(stored.channels[0].psk, 0x33, 16);
    mesh_config_reprepare(&stored);
    add_channel(&stored, 2, "Familia", 0x42);
    const uint32_t longfast = mesh_config_profile_id(&stored);

    next = stored;
    CHECK(mesh_config_apply_community(&next, "SFNarrow"), "SFNarrow applies");
    save_as(&stored, &next);
    CHECK(strcmp(stored.channels[0].name, "SFNarrow") == 0 && !stored.channels[2].enabled,
        "SFNarrow starts with its own primary only");
    const mesh_config_t *kept = mesh_profiles_find(longfast);
    CHECK(kept && strcmp(kept->channels[0].name, "Casa") == 0 && kept->channels[0].psk[0] == 0x33,
        "the replaced primary is kept, key and all");
    CHECK(kept && kept->channels[2].enabled, "and the secondary with it");
}

static void test_qr_merges(void)
{
    printf("profiles: a code that brings channels merges the kept ones behind them\n");
    mesh_config_t stored, next;
    reset(&stored);
    add_channel(&stored, 1, "Familia", 0x42);
    const uint32_t longfast = mesh_config_profile_id(&stored);
    heard(1, 21, "en Familia");
    next = stored;
    set_preset(&next, "MediumFast");
    save_as(&stored, &next);

    /* A replacing code for LongFast: its own primary and one channel in slot 1. */
    next = stored;
    set_preset(&next, "LongFast");
    memset(next.channels, 0, sizeof next.channels);
    add_channel(&next, 0, "Club", 0x55);
    add_channel(&next, 1, "Ruta", 0x66);
    save_as(&stored, &next);
    CHECK(strcmp(stored.channels[0].name, "Club") == 0 && strcmp(stored.channels[1].name, "Ruta") == 0,
        "the code's channels keep their slots");
    int familia = -1;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (stored.channels[i].enabled && strcmp(stored.channels[i].name, "Familia") == 0) {
            familia = i;
        }
    }
    CHECK(familia >= 2, "Familia comes back in a free slot (%d)", familia);
    if (familia >= 0) {
        CHECK(mesh_msgs_channel_count(longfast, (uint8_t)familia) == 1, "its history moved with it");
        CHECK(mesh_msgs_channel_count(longfast, 1) == 0, "Ruta does not inherit Familia's messages");
    }
}

static void test_text_round_trip(void)
{
    printf("profiles: the store survives text, without the identity\n");
    mesh_config_t stored, next;
    reset(&stored);
    stored.has_pkc_key = true;
    memset(stored.pkc_private, 0xAB, 32);
    add_channel(&stored, 3, "Familia", 0x42);
    stored.channels[3].position_precision = 13;
    const uint32_t longfast = mesh_config_profile_id(&stored);
    next = stored;
    set_preset(&next, "MediumFast");
    save_as(&stored, &next);

    static char text[65536];
    const size_t n = mesh_profiles_format(text, sizeof text);
    CHECK(n > 0 && strstr(text, "ch3.pos_bits = 13\n"), "writes the channel-specific position permission");
    CHECK(strstr(text, "pkc_key") == NULL && strstr(text, "long =") == NULL && strstr(text, "node =") == NULL,
        "no identity in the store text");
    CHECK(mesh_profiles_parse(text) && mesh_profiles_count() == 1, "parses");
    const mesh_config_t *kept = mesh_profiles_find(longfast);
    CHECK(kept != NULL, "same profile id after the round trip");
    if (kept) {
        CHECK(!kept->channels[0].enabled, "a silent default left behind stays left behind");
        CHECK(kept->channels[3].enabled && strcmp(kept->channels[3].name, "Familia") == 0 &&
                  kept->channels[3].psk[15] == 0x42 && kept->channels[3].position_precision == 13,
            "Familia, key and position permission intact");
    }
    mesh_profiles_clear();
}

static void test_history_text(void)
{
    printf("profiles: messages carry their profile through the card\n");
    mesh_msgs_clear();
    mesh_msgs_set_profile(0x1234abcd);
    heard(0, 5, "uno");
    const mesh_conv_t dm = {.dm = true, .node = 0x55667788};
    mesh_msgs_add_rx(&dm, 0x55667788, 6, 1006, 0, "directo");
    static char text[16384];
    CHECK(mesh_msgs_format(text, sizeof text) > 0, "formats");
    CHECK(strstr(text, " c0@1234abcd ") != NULL, "channel token carries the profile");
    CHECK(strstr(text, " d55667788@1234abcd ") != NULL, "direct token records where it went");

    mesh_msgs_set_profile(0x0badf00d);
    mesh_msgs_parse(text, NULL);
    CHECK(mesh_msgs_channel_count(0x1234abcd, 0) == 1, "parsed under its own profile");
    const mesh_conv_t live0 = {.dm = false, .channel = 0};
    CHECK(mesh_msgs_unread(&live0) == 0, "not under the live one");
    CHECK(mesh_msgs_unread(&dm) == 1, "a direct conversation matches across profiles");

    /* A file from before profiles were recorded belongs to the first one set. */
    const char *legacy = "# old\n00000009 c0 11223344 2000 0 0 1 viejo\n";
    mesh_msgs_set_profile(0);
    mesh_msgs_parse(legacy, NULL);
    mesh_msgs_set_profile(0x0badf00d);
    CHECK(mesh_msgs_channel_count(0x0badf00d, 0) == 1, "legacy lines adopt the loaded profile");
    mesh_msgs_set_profile(0x77777777);
    CHECK(mesh_msgs_channel_count(0x0badf00d, 0) == 1, "and keep it after the next switch");
}

static void test_selected_primary_keeps_private_channels(void)
{
    mesh_profiles_clear();
    mesh_msgs_clear();
    mesh_config_t old;
    mesh_config_defaults(&old, 123);
    add_channel(&old, 0, "Private", 0x42);
    mesh_config_t other = old;
    set_preset(&other, "MediumFast");
    CHECK(mesh_profiles_switch(&old, &other), "private LongFast is retained");
    mesh_config_t chosen;
    mesh_config_defaults(&chosen, 123);
    CHECK(mesh_profiles_switch_selected(&other, &chosen),
        "selected public primary can merge a saved private channel");
    CHECK(chosen.channels[0].psk_len == 1 && chosen.channels[0].psk[0] == 1 &&
              !strcmp(chosen.channels[1].name, "Private") && chosen.channels[1].psk[0] == 0x42,
        "observed public primary stays primary; existing private key moves to a secondary slot");
    mesh_config_t same;
    mesh_config_defaults(&same, 123);
    add_channel(&old, 0, "Private2", 0x35);
    CHECK(mesh_profiles_switch_selected(&old, &same) && same.channels[0].psk_len == 1 &&
              !strcmp(same.channels[1].name, "Private2"),
        "a selected public channel on the same RF profile retains its private primary as secondary");
    mesh_profiles_clear();
    mesh_config_defaults(&old, 123);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        char name[16];
        snprintf(name, sizeof name, "Private%hhu", (unsigned char)i);
        add_channel(&old, i, name, (uint8_t)(i + 2));
    }
    other = old;
    set_preset(&other, "MediumFast");
    CHECK(mesh_profiles_switch(&old, &other), "full private profile retained");
    mesh_config_defaults(&chosen, 123);
    const int before = mesh_profiles_count();
    CHECK(!mesh_profiles_switch_selected(&other, &chosen) && mesh_profiles_count() == before &&
              mesh_profiles_find(mesh_config_profile_id(&old)),
        "insufficient merge capacity fails without dropping saved private keys");
}

int main(void)
{
    test_ids();
    test_selected_primary_keeps_private_channels();
    test_switch_and_back();
    test_default_with_messages();
    test_community_does_not_overwrite();
    test_qr_merges();
    test_text_round_trip();
    test_history_text();
    if (fails) {
        printf("mesh_profiles: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_profiles: all passed\n");
    return 0;
}
