/*
 * Configuration: identity, defaults, and the round trip through text.
 *
 * The gate for M3 is "config survives a reboot", and a reboot is exactly
 * format-then-parse. But a round trip alone would pass on a config that saves
 * and loads its own private nonsense, so the identity rule and the defaults are
 * pinned against the firmware, and the parser is checked against text nobody
 * from this project wrote.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_config.h"
#include "mesh_presets.h"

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

/* RFC 7748 Alice public key; CRC independently checked with Python zlib. */
static const uint8_t PUBLIC_KEY[32] = {0x85, 0x20, 0xf0, 0x09, 0x89, 0x30, 0xa7, 0x54, 0x74, 0x8b, 0x7d, 0xdc,
    0xb4, 0x3e, 0xf7, 0x5a, 0x0d, 0xbf, 0x3a, 0x0d, 0x26, 0x38, 0x1a, 0xf4, 0xeb, 0xa4, 0xa9, 0x8e, 0xaa,
    0x9b, 0x4e, 0x6a};
static void test_node_num(void)
{
    CHECK(mesh_node_id(PUBLIC_KEY) == 0x8a62558cu, "public-key node identity");
    CHECK(mesh_node_id(NULL) == 0, "missing key has no identity");
}

static void test_adopt_identity(void)
{
    mesh_config_t c;
    mesh_config_defaults(&c, 0x28b51a3c);
    CHECK(mesh_config_adopt_identity(&c, PUBLIC_KEY), "adoption failed");
    CHECK(c.node_num == 0x8a62558c && c.previous_node_num == 0x28b51a3c, "identity migration");
    CHECK(!strcmp(c.short_name, "558c") && !strcmp(c.long_name, "Meshtastic 558c"),
        "default names follow identity");
    CHECK(mesh_config_adopt_identity(&c, PUBLIC_KEY) && c.previous_node_num == 0x28b51a3c,
        "migration is idempotent");
    snprintf(c.long_name, sizeof c.long_name, "Refugio Norte");
    CHECK(mesh_config_adopt_identity(&c, PUBLIC_KEY) && !strcmp(c.long_name, "Refugio Norte"),
        "chosen name survives");
    CHECK(!mesh_config_adopt_identity(&c, NULL), "missing key refused");
}

static void test_defaults(void)
{
    printf("config: a new device matches Meshtastic's own defaults\n");

    mesh_config_t c;
    mesh_config_defaults(&c, 0x28B51A3Cu);

    /* NodeDB::installDefaultOwner(): "Meshtastic %04x" and "%04x". */
    CHECK(strcmp(c.long_name, "Meshtastic 1a3c") == 0, "long name is \"%s\"", c.long_name);
    CHECK(strcmp(c.short_name, "1a3c") == 0, "short name is \"%s\"", c.short_name);

    CHECK(strcmp(c.preset, "LongFast") == 0, "the default preset is LongFast");
    CHECK(strcmp(mesh_config_display_name(&c), "LongFast") == 0,
        "a standard preset remains its own display name");
    CHECK(mesh_config_frequency_hz(&c) == 869525000, "default radio frequency should be 869525000 Hz");
    /* LongMod is the display name hashed by Meshtastic for enum 7. */
    snprintf(c.preset, sizeof c.preset, "%s", "LongMod");
    CHECK(mesh_config_frequency_hz(&c) == 869587500, "LongMod should tune slot 2, 869587500 Hz, got %u",
        (unsigned)mesh_config_frequency_hz(&c));
    CHECK(mesh_config_apply_community(&c, "SFNarrow"), "SFNarrow profile should apply");
    c.override_freq_hz = 869618000;
    CHECK(mesh_config_frequency_hz(&c) == 869618000, "explicit frequency must win over a slot");
    c.override_freq_hz = 868000000;
    CHECK(mesh_config_frequency_hz(&c) == 0, "an out-of-band frequency must not be tuned");
    c.override_freq_hz = 0;
    c.slot = 0;
    snprintf(c.preset, sizeof c.preset, "%s", "LongFast");
    c.community_profile[0] = '\0';
    c.use_preset = true;

    /* The one that matters most, and the one a refactor could quietly flip. */
    CHECK(!c.position_enabled, "position broadcasting must default to OFF");
    CHECK(c.channels[0].position_precision == MESH_POS_PRECISION_OFF,
        "position precision must default to off, got %u", c.channels[0].position_precision);
    /* Aligned to the real device: 7200 s, not the 900 that was invented here. */
    CHECK(c.position_interval_s == 7200, "plain timer is %u s, expected 7200", c.position_interval_s);
    /* The floor is 1800 s, the community guide's minimum for a mobile node.
     * Smart position stays ON: the guide says disable it, but the floor already
     * gets its result — at most one position every half hour — and keeps the
     * part that beats a timer, which is that a node sitting still says nothing. */
    CHECK(c.position_smart && c.position_min_distance_m == 100 && c.position_min_interval_s == 1800,
        "smart position defaults should be on, 100 m, 1800 s");
    CHECK(c.hop_limit == 3, "the default hop limit should be 3, got %u", c.hop_limit);

    /* Three bits on the wire. A config asking for 9 must clamp, not smear into
     * the neighbouring flag bits when the header is packed. */
    mesh_config_t big;
    CHECK(mesh_config_parse("hops = 9\n", &big, NULL), "parse failed");
    CHECK(big.hop_limit == MESH_HOP_MAX, "hops 9 should clamp to %u, got %u", MESH_HOP_MAX, big.hop_limit);

    /* Channel 0 on a fresh device is the public default: empty name, PSK 1,
     * and the stock preset display name used for hashing. */
    mesh_config_t defaults;
    mesh_config_defaults(&defaults, 0x28B51A3Cu);
    CHECK(defaults.channels[0].enabled, "channel 0 should be on");
    CHECK(defaults.channels[0].name[0] == '\0', "channel 0's name is stored empty");
    CHECK(defaults.channels[0].psk_len == 1 && defaults.channels[0].psk[0] == 0x01,
        "channel 0 should carry PSK index 1");
    CHECK(defaults.channels[0].key_len == 16, "which expands to AES-128");
    CHECK(strcmp(mesh_channel_effective_name(&defaults.channels[0]), "LongFast") == 0,
        "channel 0 must hash as LongFast, not as \"\"");
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        CHECK(!defaults.channels[i].enabled, "channel %d should be off", i);
    }
}

static void test_community_profiles(void)
{
    printf("config: community profiles keep modem, channel and privacy separate\n");
    mesh_config_t c;
    mesh_config_defaults(&c, 0x28B51A3Cu);
    c.position_enabled = true;
    c.channels[0].position_precision = 12;
    c.position_interval_s = 777;
    c.channels[1].enabled = true;
    snprintf(c.channels[1].name, sizeof c.channels[1].name, "%s", "Spare");
    c.channels[1].psk[0] = 0x02;
    c.channels[1].psk_len = 1;
    CHECK(mesh_config_apply_community(&c, "Medium24"), "Medium24 profile should apply");
    CHECK(c.region == MESH_REGION_LORA_24 && c.use_preset && strcmp(c.preset, "MediumSlow") == 0 &&
              strcmp(c.community_profile, "Medium24") == 0,
        "Medium24 region, modem enum and visible profile were conflated");
    CHECK(strcmp(mesh_config_display_name(&c), "Medium24") == 0,
        "the community profile, not its modem preset, is the display name");
    CHECK(mesh_config_bandwidth_hz(&c) == 812500 && mesh_config_spread_factor(&c) == 10 &&
              mesh_config_coding_rate(&c) == 5 && mesh_config_frequency_hz(&c) == 2482000000u,
        "Medium24's modem parameters or frequency changed");
    CHECK(c.hop_limit == 3 && strcmp(c.channels[0].name, "Medium24") == 0 && c.channels[0].psk_len == 1 &&
              c.channels[0].psk[0] == 0x01,
        "Medium24 primary channel or hop limit changed");
    CHECK(c.channels[1].enabled && strcmp(c.channels[1].name, "Spare") == 0 && c.channels[1].psk_len == 1 &&
              c.channels[1].psk[0] == 0x02,
        "applying a community profile changed a secondary channel or its key");
    CHECK(c.position_enabled && c.channels[0].position_precision == 0 && c.position_interval_s == 777,
        "replacing the primary channel must not transfer its position consent");

    CHECK(mesh_config_apply_community(&c, "SFNarrow"), "SFNarrow profile should apply");
    CHECK(c.region == MESH_REGION_EU_868 && !c.use_preset && c.bandwidth_hz == 62500 &&
              c.spread_factor == 7 && c.coding_rate == 5 && c.slot == 4 &&
              strcmp(c.preset, "LongFast") == 0 && strcmp(c.community_profile, "SFNarrow") == 0,
        "SFNarrow must stay an explicit community modem over the canonical LongFast placeholder");
    CHECK(strcmp(mesh_config_display_name(&c), "SFNarrow") == 0,
        "SFNarrow display name must not fall back to LongFast");
    CHECK(strcmp(c.channels[0].name, "SFNarrow") == 0 &&
              strcmp(mesh_channel_effective_name(&c.channels[0]), "SFNarrow") == 0,
        "SFNarrow's channel name must remain explicit for channel hashing");
    c.override_freq_hz = 869618000u;
    CHECK(mesh_config_apply_community(&c, "SFNarrow") && c.override_freq_hz == 869618000u,
        "reapplying SFNarrow replaced an imported explicit frequency");
}

/* The gate: a reboot is format then parse. */
static void test_round_trip(void)
{
    printf("config: everything survives being written and read back\n");

    mesh_config_t a;
    mesh_config_defaults(&a, 0x28B51A3Cu);
    CHECK(mesh_config_apply_community(&a, "SFNarrow"), "SFNarrow profile should apply before persistence");
    a.slot = 4;
    a.override_freq_hz = 869618000;
    a.hop_limit = 5;
    a.position_enabled = true;
    a.channels[0].position_precision = 13;
    a.position_interval_s = 600;
    a.position_smart = false;
    a.position_min_distance_m = 250;
    a.position_min_interval_s = 120;
    snprintf(a.long_name, sizeof a.long_name, "%s", "Refugio Norte");
    snprintf(a.short_name, sizeof a.short_name, "%s", "RfNo");

    /* A second channel with a real 16-byte key, so the base64 path carries
     * something that is not one byte. */
    a.channels[1].enabled = true;
    snprintf(a.channels[1].name, sizeof a.channels[1].name, "%s", "Ruta");
    for (int i = 0; i < 16; i++) {
        a.channels[1].psk[i] = (uint8_t)(0x10 + i);
    }
    a.channels[1].psk_len = 16;
    /* The preset changed above, and an empty channel name hashes the PRESET
     * name — so every channel has to be re-derived. Forgetting this is the bug
     * mesh_config_reprepare() exists to make hard. */
    mesh_config_reprepare(&a);

    char text[4096];
    size_t n = mesh_config_format(&a, text, sizeof text);
    CHECK(n > 0, "format produced nothing");

    mesh_config_t b;
    int bad = 0;
    CHECK(mesh_config_parse(text, &b, &bad), "parse failed");
    CHECK(bad == 0, "%d lines of our own output did not parse", bad);

    CHECK(b.node_num == a.node_num, "node number lost");
    CHECK(strcmp(b.long_name, a.long_name) == 0, "long name lost: \"%s\"", b.long_name);
    CHECK(strcmp(b.short_name, a.short_name) == 0, "short name lost");
    CHECK(strstr(text, "role =") == NULL, "fixed role must not be serialized");
    CHECK(strcmp(b.preset, "LongFast") == 0 && !b.use_preset &&
              strcmp(b.community_profile, "SFNarrow") == 0 && b.region == MESH_REGION_EU_868,
        "region/modem/community profile were not kept separate");
    CHECK(b.bandwidth_hz == 62500 && b.spread_factor == 7 && b.coding_rate == 5,
        "SFNarrow custom modem parameters were lost");
    CHECK(b.slot == 4, "slot lost");
    CHECK(b.override_freq_hz == 869618000 && mesh_config_frequency_hz(&b) == 869618000,
        "explicit frequency lost or ignored");
    CHECK(strstr(text, "tx =") == NULL, "TX power is fixed and must not be serialized");
    CHECK(b.hop_limit == 5, "hop limit lost");
    CHECK(b.position_enabled && b.channels[0].position_precision == 13, "position settings lost");
    CHECK(b.position_interval_s == 600, "position interval lost");
    CHECK(!b.position_smart, "smart position came back ON after being turned off");
    CHECK(b.position_min_distance_m == 250 && b.position_min_interval_s == 120,
        "the smart-position thresholds were lost");

    CHECK(b.channels[1].enabled, "channel 1 lost");
    CHECK(strcmp(b.channels[1].name, "Ruta") == 0, "channel 1 name lost");
    CHECK(b.channels[1].psk_len == 16, "channel 1 PSK is %zu bytes", b.channels[1].psk_len);
    CHECK(memcmp(b.channels[1].psk, a.channels[1].psk, 16) == 0, "channel 1 PSK did not survive base64");
    /* And the derived values must be rebuilt, not left zero — a channel that
     * loads with a stale hash matches nothing and looks like a dead radio. */
    CHECK(b.channels[1].hash == a.channels[1].hash, "channel 1's hash was not recomputed on load");
    CHECK(b.channels[0].hash == a.channels[0].hash, "channel 0's hash was not recomputed on load");
}

/* The coupling that the round-trip test found: an empty channel name resolves
 * to the preset's name, so changing the preset changes the default channel's
 * hash. Surprising enough to deserve its own test. */
static void test_preset_changes_default_channel_hash(void)
{
    printf("config: changing the preset changes the default channel's hash\n");

    mesh_config_t c;
    mesh_config_defaults(&c, 0x28B51A3Cu);
    const uint8_t was = c.channels[0].hash;
    CHECK(strcmp(mesh_channel_effective_name(&c.channels[0]), "LongFast") == 0,
        "setup: channel 0 should start on LongFast");

    CHECK(mesh_config_apply_community(&c, "SFNarrow"), "SFNarrow profile should apply");

    CHECK(strcmp(mesh_channel_effective_name(&c.channels[0]), "SFNarrow") == 0,
        "the default channel did not follow the preset");
    CHECK(c.channels[0].hash != was, "the hash did not change with the preset — it would match nothing");

    /* A channel with its OWN name is unaffected: the preset only fills in for
     * an empty one. */
    snprintf(c.channels[0].name, sizeof c.channels[0].name, "%s", "Ruta");
    mesh_config_reprepare(&c);
    const uint8_t named = c.channels[0].hash;
    snprintf(c.preset, sizeof c.preset, "%s", "LongFast");
    c.community_profile[0] = '\0';
    c.use_preset = true;
    mesh_config_reprepare(&c);
    CHECK(c.channels[0].hash == named, "a named channel must not move when the preset changes");
}

/* Text this project did not write. */
static void test_foreign_text(void)
{
    printf("config: hand-written and future files load\n");

    const char *text =
        "# somebody's notes\n"
        "\n"
        "  role   =   mute  \n"          /* whitespace everywhere */
        "preset = SFNarrow\n"
        "future_key = 42\n"              /* from a later version */
        "tx = 17\n"                      /* retired: power is the PA ceiling */
        "ch0.name = \n"
        "ch0.psk = AQ==\n"               /* padded */
        "ch2.name = Emergencia\n"
        "ch2.psk = AQ\n"                 /* unpadded — both turn up in the wild */
        "ch2.future = whatever\n";

    mesh_config_t c;
    int bad = -1;
    CHECK(mesh_config_parse(text, &c, &bad), "parse failed");
    CHECK(bad == 0, "%d lines rejected; unknown keys must be ignored", bad);
    CHECK(c.channels[2].enabled && strcmp(c.channels[2].name, "Emergencia") == 0, "channel 2 not read");
    CHECK(c.channels[2].psk_len == 1 && c.channels[2].psk[0] == 0x01, "unpadded base64 was not accepted");
    CHECK(c.channels[0].psk_len == 1, "padded base64 was not accepted");
    CHECK(c.region == MESH_REGION_EU_868 && !c.use_preset && strcmp(c.community_profile, "SFNarrow") == 0 &&
              c.slot == 4,
        "legacy SFNarrow config must migrate to EU_868 custom modem fields");

    /* A broken line is counted and skipped, not fatal: refusing the whole
     * configuration over one bad line would strand a device. */
    const char *broken =
        "this line has no equals sign\n"
        "ch1.psk = not!base64!\n"
        "preset = LongFast\n";
    CHECK(mesh_config_parse(broken, &c, &bad), "a broken line made the load fail");
    CHECK(bad == 2, "expected 2 bad lines, got %d", bad);
    CHECK(strcmp(c.preset, "LongFast") == 0, "a good line after the bad one was lost");

    /* An empty file is a working configuration, not a broken one. */
    CHECK(mesh_config_parse("", &c, &bad), "an empty config should load");
    CHECK(!c.position_enabled, "an empty config should be the defaults");
}

static void test_legacy_region_migration(void)
{
    const char *legacy =
        "node = 0x12345678\nlong = Old node\nshort = Old\n"
        "preset = SFNarrow\nslot = 4\nfreq_hz = 869618000\n"
        "pos = off\nch0.name = Main\nch0.psk = AQ==\n"
        "ch1.name = Spare\nch1.psk = Ag==\n";
    mesh_config_t c;
    CHECK(mesh_config_parse(legacy, &c, NULL), "legacy config parse");
    CHECK(c.region == MESH_REGION_EU_868, "legacy no-region file migrates to EU_868");
    CHECK(c.override_freq_hz == 869618000 && mesh_config_frequency_hz(&c) == 869618000,
        "legacy explicit frequency was changed");
    CHECK(
        c.node_num == 0x12345678u && strcmp(c.long_name, "Old node") == 0 && strcmp(c.short_name, "Old") == 0,
        "legacy identity was changed");
    CHECK(!c.position_enabled && c.channels[0].enabled && c.channels[1].enabled &&
              strcmp(c.channels[0].name, "Main") == 0 && strcmp(c.channels[1].name, "Spare") == 0 &&
              c.channels[0].psk[0] == 1 && c.channels[1].psk[0] == 2,
        "legacy channels, keys or position changed");
}

/* Position off and precision 0 are one fact. Two switches for one fact is how a
 * device ends up broadcasting a location its owner turned off. */
static void test_position_cannot_disagree(void)
{
    printf("config: position off wins over any precision left behind\n");

    const char *text = "pos = off\npos_bits = 32\n";
    mesh_config_t c;
    CHECK(mesh_config_parse(text, &c, NULL), "parse failed");
    CHECK(!c.position_enabled, "position should be off");
    CHECK(c.channels[0].position_precision == MESH_POS_PRECISION_OFF,
        "precision %u survived with broadcasting off", c.channels[0].position_precision);

    const char *silly = "pos = on\npos_bits = 200\n";
    CHECK(mesh_config_parse(silly, &c, NULL), "parse failed");
    CHECK(c.channels[0].position_precision == 0, "invalid precision must fail closed, got %u",
        c.channels[0].position_precision);
}

static void test_never_truncates(void)
{
    printf("config: a buffer that is too small yields nothing, not half a config\n");

    mesh_config_t c;
    mesh_config_defaults(&c, 0x28B51A3Cu);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        c.channels[i].enabled = true;
        c.channels[i].psk_len = 32;
        memset(c.channels[i].psk, (uint8_t)(0x40 + i), 32);
        snprintf(c.channels[i].name, sizeof c.channels[i].name, "ch%hhu", (unsigned char)i);
        mesh_channel_prepare(&c.channels[i]);
    }

    char small[200];
    CHECK(mesh_config_format(&c, small, sizeof small) == 0,
        "a truncated config must return 0 — it would load as a valid one "
        "missing channels");

    /* The case above stops in the HEADER, so it never reaches the channel
     * loop — a negative control showed the loop's own bounds check could be
     * deleted without failing anything. Size a buffer to fit the header and
     * nothing else, which is the truncation that would actually be dangerous:
     * a config that loads cleanly with channels missing. */
    mesh_config_t bare;
    mesh_config_defaults(&bare, 0x28B51A3Cu);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        bare.channels[i].enabled = false;
    }
    char probe[4096];
    const size_t header_len = mesh_config_format(&bare, probe, sizeof probe);
    CHECK(header_len > 0, "a config with no channels should still format");

    for (size_t cap = header_len + 1; cap < header_len + 40; cap++) {
        char buf[4096];
        memset(buf, 0x7F, sizeof buf);
        const size_t got = mesh_config_format(&c, buf, cap);
        CHECK(got == 0,
            "a %zu-byte buffer returned %zu bytes instead of "
            "refusing — the channels cannot fit",
            cap, got);
        if (got != 0) {
            break;
        }
    }

    char big[4096];
    size_t n = mesh_config_format(&c, big, sizeof big);
    CHECK(n > 0, "all full local channels should fit in 4 KB");
    mesh_config_t back;
    mesh_config_parse(big, &back, NULL);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        CHECK(back.channels[i].psk_len == 32, "channel %d lost its 32-byte key", i);
        CHECK(back.channels[i].key_len == 32, "channel %d should be AES-256", i);
    }
}

/* The X25519 identity. Stored as hex, and the failure that matters is a partial
 * one: half a key is not a key, and adopting one means every peer encrypts to
 * an identity nobody can decrypt to. */
static void test_pkc_key(void)
{
    printf("mesh_config: pkc key\n");
    mesh_config_t a, b;
    mesh_config_defaults(&a, 0x1a3c5e70);
    CHECK(!a.has_pkc_key, "a fresh config has no key yet");

    for (int i = 0; i < 32; i++) {
        a.pkc_private[i] = (uint8_t)(0xA0 + i);
    }
    a.has_pkc_key = true;

    static char text[4096];
    CHECK(mesh_config_format(&a, text, sizeof text) > 0, "formatted");
    int bad = 0;
    CHECK(mesh_config_parse(text, &b, &bad), "parsed back");
    CHECK(b.has_pkc_key, "the key came back");
    CHECK(memcmp(b.pkc_private, a.pkc_private, 32) == 0, "byte for byte");

    /* A config written before keys existed still loads, without one. */
    CHECK(mesh_config_parse("node = 5\nlong = x\n", &b, &bad), "an older config loads");
    CHECK(!b.has_pkc_key, "and simply has no key");

    /* Truncated and malformed keys are refused rather than half-read. */
    CHECK(mesh_config_parse("node = 5\npkc_key = a0a1a2\n", &b, &bad), "a short key still parses the file");
    CHECK(!b.has_pkc_key, "but the key itself is refused");
    CHECK(mesh_config_parse("node = 5\npkc_key = zz"
                            "00000000000000000000000000000000000000000000000000000000000000\n",
              &b, &bad),
        "a non-hex key parses the file");
    CHECK(!b.has_pkc_key, "and is refused too");
}

static void test_status(void)
{
    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x10203040u);
    CHECK(cfg.status[0] == '\0', "no status by default");
    mesh_config_set_status(&cfg, "  Cumbre\talcanzada  ");
    CHECK(strcmp(cfg.status, "Cumbre alcanzada") == 0, "status cleaned: \"%s\"", cfg.status);
    char text[4096];
    const size_t n = mesh_config_format(&cfg, text, sizeof text);
    CHECK(n > 0 && strstr(text, "status = Cumbre alcanzada\n"), "status written");
    mesh_config_t back;
    CHECK(mesh_config_parse(text, &back, NULL) && strcmp(back.status, cfg.status) == 0, "status reloads");
    /* 79 ASCII and a two-byte character: 81 bytes, so the "ñ" goes whole. */
    char lng[96];
    memset(lng, 'a', 79);
    strcpy(lng + 79, "ñ");
    mesh_config_set_status(&cfg, lng);
    CHECK(strlen(cfg.status) == 79, "cut on a character boundary: %zu", strlen(cfg.status));
    mesh_config_set_status(&cfg, "   ");
    CHECK(cfg.status[0] == '\0', "blank clears");
    CHECK(mesh_config_format(&cfg, text, sizeof text) > 0 && !strstr(text, "status"),
        "no status line when empty");
}

static void test_channel_key_input(void)
{
    /* Literal RFC 4648 encodings of ASCII A..P and bytes 0..31. */
    static const uint8_t ascii[] = "ABCDEFGHIJKLMNOP";
    static const char key32[] = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=";
    uint8_t key[32];
    CHECK(mesh_config_psk_parse("AQ==", key) == 1 && key[0] == 1, "default shorthand");
    CHECK(mesh_config_psk_parse("AQ", key) == 1 && key[0] == 1, "unpadded shorthand");
    CHECK(mesh_config_psk_parse("  QUJDREVGR0hJSktMTU5PUA==\n", key) == 16 && !memcmp(key, ascii, 16),
        "Base64 exact bytes");
    CHECK(mesh_config_psk_parse("base64:QUJDREVGR0hJSktMTU5PUA", key) == 16 && !memcmp(key, ascii, 16),
        "optional prefix and padding");
    CHECK(mesh_config_psk_parse("4142434445464748494A4B4C4D4E4F50", key) == 16 && !memcmp(key, ascii, 16),
        "bare hex");
    CHECK(mesh_config_psk_parse("0x4142434445464748494a4b4c4d4e4f50", key) == 16 && !memcmp(key, ascii, 16),
        "prefixed hex");
    CHECK(mesh_config_psk_parse(key32, key) == 32, "AES-256 input");
    for (int i = 0; i < 32; i++) {
        CHECK(key[i] == i, "AES-256 byte %d", i);
    }
    CHECK(mesh_config_psk_parse("0x000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F", key) ==
              32,
        "AES-256 hex input");
    for (int i = 0; i < 32; i++) {
        CHECK(key[i] == i, "hex byte %d", i);
    }
    char encoded[45];
    CHECK(mesh_config_psk_format(ascii, 16, encoded, sizeof encoded) == 24 &&
              !strcmp(encoded, "QUJDREVGR0hJSktMTU5PUA=="),
        "canonical export");
    CHECK(mesh_config_psk_format(key, 32, encoded, sizeof encoded) == 44 && !strcmp(encoded, key32),
        "canonical AES-256 export");
    static const char *bad[] = {"", " ", "A", "A===", "AR==", "AQ=", "A=Q=", "AQ==x",
        "AQ====", "A Q==", "Zm9v", "0x01z1", "0x123", "0x001122", "https://meshtastic.org/e/#AQ=="};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memset(key, 0xa5, sizeof key);
        CHECK(mesh_config_psk_parse(bad[i], key) < 0, "reject malformed/weak key %s", bad[i]);
        for (int j = 0; j < 32; j++) {
            CHECK(key[j] == 0xa5, "failure leaves output untouched");
        }
    }
}

static void test_telemetry(void)
{
    mesh_config_t c, restored;
    int bad = -1;
    CHECK(mesh_config_parse("long = Existing node\n", &c, &bad), "configuration without telemetry loads");
    CHECK(!c.telemetry_enabled && c.telemetry_interval_s == 1800 && c.telemetry_fields == 31,
        "missing telemetry is opt-in with five selected device fields and no power report");
    const char *intervals[] = {"900", "1800", "3600", "7200", "14400", "21600", "43200", "86400"};
    for (unsigned i = 0; i < sizeof intervals / sizeof *intervals; i++) {
        char text[128];
        snprintf(
            text, sizeof text, "telemetry = on\ntelemetry_every = %s\ntelemetry_fields = 32\n", intervals[i]);
        mesh_config_parse(text, &c, &bad);
        CHECK(!bad && c.telemetry_enabled && c.telemetry_fields == 32 &&
                  c.telemetry_interval_s == strtoul(intervals[i], NULL, 10),
            "accept offered interval %s", intervals[i]);
    }
    mesh_config_parse("telemetry = on\ntelemetry_fields = 0\n", &c, &bad);
    CHECK(!bad && c.telemetry_enabled && !c.telemetry_fields, "empty selection stays empty");
    const char *invalid[] = {
        "0", "5", "65536", "-1800", "1800x", "4294969096", "", "999999999999999999999999"};
    for (unsigned i = 0; i < sizeof invalid / sizeof *invalid; i++) {
        char text[128];
        snprintf(text, sizeof text, "telemetry_every = %s\n", invalid[i]);
        mesh_config_parse(text, &c, &bad);
        CHECK(
            bad == 1 && c.telemetry_interval_s == 1800, "invalid interval %s preserves default", invalid[i]);
    }
    mesh_config_parse("telemetry = on\ntelemetry_fields = 256\n", &c, &bad);
    CHECK(bad == 1 && !c.telemetry_fields,
        "unknown field bits fail closed rather than publish another selection");
    c.telemetry_enabled = true;
    c.telemetry_fields = 48;
    c.telemetry_interval_s = 86400;
    char saved[6144];
    CHECK(mesh_config_format(&c, saved, sizeof saved) && mesh_config_parse(saved, &restored, &bad),
        "telemetry persists");
    CHECK(!bad && restored.telemetry_enabled && restored.telemetry_fields == 48 &&
              restored.telemetry_interval_s == 86400,
        "24-hour interval and independent fields survive persistence");
    const uint32_t profile = mesh_config_profile_id(&c);
    c.telemetry_fields = 63;
    CHECK(mesh_config_profile_id(&c) == profile,
        "telemetry edits do not create a different radio/history profile");
    CHECK(mesh_config_apply_community(&c, "SFNarrow") && c.telemetry_fields == 63 && c.telemetry_enabled &&
              c.telemetry_interval_s == 86400,
        "radio profile selection preserves node-wide telemetry preferences");
    memset(c.long_name, 'A', sizeof c.long_name - 1);
    c.long_name[sizeof c.long_name - 1] = 0;
    memset(c.status, 'A', sizeof c.status - 1);
    c.status[sizeof c.status - 1] = 0;
    c.has_pkc_key = true;
    memset(c.pkc_private, 0xa5, sizeof c.pkc_private);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        c.channels[i].enabled = c.channels[i].use_aead = true;
        c.channels[i].psk_len = 32;
        memset(c.channels[i].psk, i + 1, 32);
        memset(c.channels[i].name, 'A', sizeof c.channels[i].name - 1);
        c.channels[i].name[sizeof c.channels[i].name - 1] = 0;
    }
    CHECK(mesh_config_format(&c, saved, sizeof saved) && mesh_config_parse(saved, &restored, &bad) && !bad &&
              restored.channels[31].enabled && restored.channels[31].use_aead &&
              restored.telemetry_fields == 63,
        "full-size identity, status, 32 channel keys and telemetry fit the config store buffer");
}

int main(void)
{
    mesh_config_t access_defaults;
    mesh_config_defaults(&access_defaults, 0);
    CHECK(access_defaults.congestion_control && access_defaults.adaptive_hops &&
              !access_defaults.telemetry_enabled,
        "adaptive metadata defaults do not enable telemetry");
    mesh_config_parse("adaptive_hops = off\ncongestion_control = off\n", &access_defaults, NULL);
    CHECK(!access_defaults.congestion_control && !access_defaults.adaptive_hops,
        "radio policy switches parse independently");

    printf("mesh_config: persistence\n");
    test_node_num();
    test_defaults();
    test_community_profiles();
    test_pkc_key();
    test_adopt_identity();
    test_round_trip();
    test_preset_changes_default_channel_hash();
    test_legacy_region_migration();
    test_foreign_text();
    test_position_cannot_disagree();
    test_never_truncates();
    test_status();
    test_channel_key_input();
    test_telemetry();

    if (fails) {
        printf("mesh_config: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_config: all checks passed\n");
    return 0;
}
