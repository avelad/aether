/*
 * Channel URLs.
 *
 * The decode side is checked against a byte string built by hand from the
 * protobuf spec and the field numbers in meshtastic/protobufs v2.7.26 — not
 * against our own encoder. This is data arriving through a camera from somebody
 * else's device, so "we agree with ourselves" is worth nothing.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_url.h"
#include "mesh_presets.h"

static bool fake_lr2021 = true;

bool board_lora_prepare_region(uint8_t region)
{
    if (region == MESH_REGION_LORA_24) {
        return fake_lr2021;
    }
    return mesh_region_by_code(region) != NULL;
}

bool board_lora_supports_region(uint8_t region)
{
    return board_lora_prepare_region(region);
}

bool board_lora_supports_frequency(uint32_t freq_hz, uint32_t bandwidth_hz)
{
    if (!bandwidth_hz) {
        return false;
    }
    if (freq_hz >= 2400000000u) {
        return fake_lr2021 && freq_hz + bandwidth_hz / 2u <= 2483500000u;
    }
    return (freq_hz >= 430000000u && freq_hz <= 440000000u) ||
           (freq_hz >= 863000000u && freq_hz <= 870000000u);
}

bool board_lora_supports_bandwidth(uint32_t freq_hz, uint32_t bandwidth_hz)
{
    if (freq_hz >= 2400000000u) {
        return fake_lr2021 && (bandwidth_hz == 406250u || bandwidth_hz == 812500u);
    }
    return bandwidth_hz == 31250u || bandwidth_hz == 41700u || bandwidth_hz == 62500u ||
           bandwidth_hz == 125000u || bandwidth_hz == 250000u || bandwidth_hz == 500000u;
}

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

/* base64url, unpadded — what the encoder emits and what the tests below feed
 * back in. Written here too so a bug in the codec's own base64 cannot hide by
 * being symmetric. */
static const char *B64U = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static void to_url(const uint8_t *blob, size_t n, char *out)
{
    size_t o = 0;
    strcpy(out, MESH_URL_PREFIX);
    o = strlen(out);
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        acc = (acc << 8) | blob[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out[o++] = B64U[(acc >> bits) & 0x3F];
        }
    }
    if (bits) {
        out[o++] = B64U[(acc << (6 - bits)) & 0x3F];
    }
    out[o] = '\0';
}

/* Independent QR payload decoder used to compare complete export vectors with
 * bytes written from the protobuf field numbers and scalar encodings. */
static int from_url(const char *url, uint8_t *out, size_t cap)
{
    const char *p = strchr(url, '#');
    p = p ? p + 1 : url;
    uint32_t acc = 0;
    unsigned bits = 0;
    size_t n = 0;
    for (; *p && *p != '?'; p++) {
        const char *digit = strchr(B64U, *p);
        if (!digit) {
            return -1;
        }
        acc = (acc << 6) | (uint32_t)(digit - B64U);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n == cap) {
                return -1;
            }
            out[n++] = (uint8_t)(acc >> bits);
        }
    }
    return (int)n;
}

static bool set_sfnarrow(mesh_config_t *cfg)
{
    return mesh_config_apply_community(cfg, "SFNarrow");
}

/* A ChannelSet with one channel (PSK "AQ==", no name) and a LoRaConfig saying
 * use_preset with LONG_FAST on EU_868. Every byte hand-computed:
 *
 *   field 1 (channel), bytes: 0x0A len
 *     field 2 (psk), bytes:   0x12 0x01 0x01
 *   field 2 (lora), bytes:    0x12 len
 *     field 1 use_preset=1:   0x08 0x01
 *     field 7 region=3:       0x38 0x03
 */
static void test_decode_hand_built(void)
{
    printf("url: a hand-built ChannelSet decodes\n");

    const uint8_t blob[] = {
        0x0A,
        0x03,
        0x12,
        0x01,
        0x01,
        0x12,
        0x04,
        0x08,
        0x01,
        0x38,
        0x03,
    };
    char url[MESH_URL_MAX];
    to_url(blob, sizeof blob, url);

    mesh_url_t u;
    CHECK(mesh_url_decode(url, &u), "decode failed for %s", url);
    CHECK(u.channel_count == 1, "channel count %d", u.channel_count);
    CHECK(u.channels[0].psk_len == 1 && u.channels[0].psk[0] == 0x01, "the PSK did not survive");
    CHECK(u.channels[0].key_len == 16, "PSK index 1 should expand to AES-128");
    CHECK(u.channels[0].name[0] == '\0', "the name should be empty");
    CHECK(u.has_lora && u.use_preset, "the LoRa config was not read");
    CHECK(u.region == 3, "region %u, expected 3 (EU_868)", u.region);
    CHECK(u.modem_preset == 0, "preset %u, expected 0 (LONG_FAST)", u.modem_preset);

    /* An empty channel name hashes the SENDER's preset, not ours. */
    CHECK(strcmp(mesh_channel_effective_name(&u.channels[0]), "LongFast") == 0,
        "an unnamed channel should resolve to the sender's preset, got \"%s\"",
        mesh_channel_effective_name(&u.channels[0]));

    /* A bare fragment means the same thing — a QR carries either form. */
    const char *frag = strchr(url, '#') + 1;
    mesh_url_t v;
    CHECK(mesh_url_decode(frag, &v), "a bare fragment was refused");
    CHECK(v.channel_count == 1 && v.channels[0].hash == u.channels[0].hash,
        "the fragment decoded differently from the full URL");
}

static void test_named_channel(void)
{
    printf("url: a named channel with a real key\n");

    /* field 1 len 21:
     *   field 2 psk, 16 bytes of 0x41..0x50
     *   field 3 name "Ruta"  */
    uint8_t blob[64];
    size_t o = 0;
    blob[o++] = 0x0A;
    blob[o++] = 0x18;
    blob[o++] = 0x12;
    blob[o++] = 0x10;
    for (int i = 0; i < 16; i++) {
        blob[o++] = (uint8_t)(0x41 + i);
    }
    blob[o++] = 0x1A;
    blob[o++] = 0x04;
    memcpy(blob + o, "Ruta", 4);
    o += 4;

    char url[MESH_URL_MAX];
    to_url(blob, o, url);

    mesh_url_t u;
    CHECK(mesh_url_decode(url, &u), "decode failed");
    CHECK(u.channel_count == 1, "channel count %d", u.channel_count);
    CHECK(strcmp(u.channels[0].name, "Ruta") == 0, "name \"%s\"", u.channels[0].name);
    CHECK(u.channels[0].psk_len == 16, "psk len %zu", u.channels[0].psk_len);
    CHECK(u.channels[0].psk[0] == 0x41 && u.channels[0].psk[15] == 0x50, "the key bytes did not survive");
    CHECK(!u.has_lora, "there was no LoRa config in this URL");
    /* With no LoRa config there is no sender preset, so a NAMED channel is
     * unaffected — it hashes its own name. */
    CHECK(u.channels[0].hash == mesh_channel_hash("Ruta", u.channels[0].key, u.channels[0].key_len),
        "a named channel hashed something other than its name");
}

static void test_round_trip(void)
{
    printf("url: our own config shares and comes back\n");

    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x5A111D02u);
    CHECK(set_sfnarrow(&cfg), "SFNarrow profile should apply");
    cfg.override_freq_hz = 869618000u;
    cfg.hop_limit = 5;
    cfg.channels[1].enabled = true;
    snprintf(cfg.channels[1].name, sizeof cfg.channels[1].name, "%s", "Ruta");
    for (int i = 0; i < 16; i++) {
        cfg.channels[1].psk[i] = (uint8_t)(0x20 + i);
    }
    cfg.channels[1].psk_len = 16;
    mesh_config_reprepare(&cfg);

    char url[MESH_URL_MAX];
    const size_t n = mesh_url_encode(&cfg, false, url, sizeof url);
    CHECK(n > 0, "encode produced nothing");
    CHECK(strncmp(url, MESH_URL_PREFIX, strlen(MESH_URL_PREFIX)) == 0,
        "the URL does not start with the Meshtastic prefix");
    /* base64url must not contain the standard alphabet's + or / or padding,
     * which would break the moment somebody put the link in a query string.
     * Checked on the FRAGMENT only — the prefix legitimately contains slashes. */
    for (const char *p = strchr(url, '#') + 1; *p; p++) {
        CHECK(*p != '+' && *p != '/' && *p != '=', "the fragment is not url-safe: found '%c'", *p);
    }

    mesh_url_t u;
    CHECK(mesh_url_decode(url, &u), "our own URL did not decode");
    CHECK(u.channel_count == 2, "channel count %d, expected 2", u.channel_count);
    CHECK(u.channels[1].psk_len == 16 && memcmp(u.channels[1].psk, cfg.channels[1].psk, 16) == 0,
        "the second channel's key did not survive");
    CHECK(strcmp(u.channels[1].name, "Ruta") == 0, "the second channel's name");
    CHECK(u.hop_limit == 5, "hop limit %u", u.hop_limit);
    CHECK(u.slot == 4, "slot %u", u.slot);
    CHECK(u.region == 3, "region %u", u.region);
    CHECK(!u.use_preset && u.bandwidth_code == 62 && u.spread_factor == 7 && u.coding_rate == 5,
        "SFNarrow must export its explicit 62.5 kHz/SF7/CR4/5 modem fields");
    CHECK(u.override_freq_mhz > 869.6179f && u.override_freq_mhz < 869.6181f,
        "SFNarrow's explicit 869.618 MHz override was not exported");
}

static void test_sfnarrow_wire_vector(void)
{
    printf("url: SFNarrow exports use_preset=false and preserves explicit frequency\n");
    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x5A111D02u);
    CHECK(set_sfnarrow(&cfg), "SFNarrow profile should apply");
    cfg.override_freq_hz = 869618000u;
    char url[MESH_URL_MAX];
    CHECK(mesh_url_encode(&cfg, false, url, sizeof url) > 0, "encode failed");

    const uint8_t expected[] = {
        0x0A,
        0x0D,
        0x12,
        0x01,
        0x01,
        0x1A,
        0x08,
        'S',
        'F',
        'N',
        'a',
        'r',
        'r',
        'o',
        'w',
        0x12,
        0x13,
        0x08,
        0x00,
        0x18,
        0x3E,
        0x20,
        0x07,
        0x28,
        0x05,
        0x38,
        0x03,
        0x40,
        0x03,
        0x58,
        0x04,
        0x75,
        0x8D,
        0x67,
        0x59,
        0x44,
    };
    uint8_t actual[64];
    const int n = from_url(url, actual, sizeof actual);
    CHECK(n == (int)sizeof expected && memcmp(actual, expected, sizeof expected) == 0,
        "SFNarrow QR bytes differ from the independent protobuf vector");
}

static void test_medium24_wire_vector(void)
{
    printf("url: Medium24 exports the standard modem enum with its frequency override\n");
    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x5A111D02u);
    CHECK(mesh_config_apply_community(&cfg, "Medium24"), "Medium24 profile should apply");
    CHECK(cfg.region == MESH_REGION_LORA_24 && cfg.use_preset && strcmp(cfg.preset, "MediumSlow") == 0 &&
              cfg.override_freq_hz == 2482000000u,
        "Medium24 must remain a community profile over MEDIUM_SLOW");
    CHECK(cfg.hop_limit == 3 && cfg.channels[0].enabled && strcmp(cfg.channels[0].name, "Medium24") == 0 &&
              cfg.channels[0].psk_len == 1 && cfg.channels[0].psk[0] == 0x01,
        "Medium24 primary channel does not match the profile");

    char url[MESH_URL_MAX];
    CHECK(mesh_url_encode(&cfg, false, url, sizeof url) > 0, "encode failed");
    /* Hand-computed protobuf: primary channel + use_preset=1, MEDIUM_SLOW=3,
     * LORA_24=13, hop limit 3 and float 2482.0 MHz (little-endian fixed32). */
    const uint8_t expected[] = {
        0x0A,
        0x0D,
        0x12,
        0x01,
        0x01,
        0x1A,
        0x08,
        'M',
        'e',
        'd',
        'i',
        'u',
        'm',
        '2',
        '4',
        0x12,
        0x0D,
        0x08,
        0x01,
        0x10,
        0x03,
        0x38,
        0x0D,
        0x40,
        0x03,
        0x75,
        0x00,
        0x20,
        0x1B,
        0x45,
    };
    uint8_t actual[64];
    const int n = from_url(url, actual, sizeof actual);
    CHECK(n == (int)sizeof expected && memcmp(actual, expected, sizeof expected) == 0,
        "Medium24 QR bytes differ from the independent protobuf vector");

    mesh_url_t decoded;
    CHECK(mesh_url_decode(url, &decoded), "Medium24 export did not decode");
    CHECK(decoded.use_preset && decoded.modem_preset == 3 && decoded.region == 13 &&
              decoded.override_freq_mhz == 2482.0f && decoded.hop_limit == 3,
        "Medium24 QR does not carry use_preset, MEDIUM_SLOW, LORA_24, 2482 MHz and hop limit 3");

    mesh_config_t before = cfg;
    fake_lr2021 = false;
    int placed = -1;
    CHECK(!mesh_url_join(&decoded, &cfg, &placed), "non-LR2021 hardware accepted LORA_24");
    CHECK(placed == 0 && memcmp(&cfg, &before, sizeof cfg) == 0,
        "unsupported LORA_24 import partially changed channels or keys");
    fake_lr2021 = true;

    /* The enum exists and is decodable, but the LR2021/controller does not
     * support the 1625 kHz wide-LoRa mode used by Turbo presets. */
    mesh_url_t turbo = decoded;
    turbo.modem_preset = 8;
    before = cfg;
    CHECK(!mesh_url_join(&turbo, &cfg, &placed), "LORA_24 ShortTurbo was accepted");
    CHECK(placed == 0 && memcmp(&cfg, &before, sizeof cfg) == 0,
        "rejected LORA_24 Turbo import changed the saved configuration");
}

/* The 500 kHz presets exist in the enum and cannot work here. A link built on
 * one must be RECOGNISED and refused with a reason, not silently misread as
 * something else. */
static void test_preset_we_cannot_run(void)
{
    printf("url: a preset this region cannot use is named, not guessed\n");

    CHECK(mesh_url_preset_name(0) != NULL, "LONG_FAST should map");
    CHECK(strcmp(mesh_url_preset_name(0), "LongFast") == 0, "LONG_FAST name");
    CHECK(strcmp(mesh_url_preset_name(7), "LongMod") == 0,
        "LONG_MODERATE should map to Meshtastic's canonical display name");
    CHECK(strcmp(mesh_url_preset_name(8), "ShortTurbo") == 0,
        "ShortTurbo must remain a canonical, decodable modem enum");
    CHECK(strcmp(mesh_url_preset_name(9), "LongTurbo") == 0,
        "LongTurbo must remain a canonical, decodable modem enum");
    CHECK(mesh_url_preset_name(99) == NULL, "an unknown enum value must not map");
    /* Deprecated upstream but still decodable, because its parameters are still
     * in modemPresetToParams(). */
    CHECK(mesh_url_preset_name(1) != NULL, "LONG_SLOW still interoperates");
}

static void test_malformed(void)
{
    printf("url: rubbish from a camera is refused, not salvaged\n");

    mesh_url_t u;
    CHECK(!mesh_url_decode(NULL, &u), "NULL");
    CHECK(!mesh_url_decode("", &u), "empty");
    CHECK(!mesh_url_decode(MESH_URL_PREFIX, &u), "prefix with no payload");
    CHECK(!mesh_url_decode("https://meshtastic.org/e/#!!!!", &u), "non-base64 characters were accepted");
    CHECK(!mesh_url_decode("https://example.com/nothing", &u),
        "a URL with no fragment and no protobuf was accepted");

    /* Valid base64 that is not a ChannelSet. */
    CHECK(!mesh_url_decode("https://meshtastic.org/e/#AAAA", &u),
        "field 0 is illegal protobuf and must be refused");

    /* A ChannelSet with a LoRa config and no channels is not a channel to
     * join. */
    const uint8_t nochan[] = {0x12, 0x02, 0x08, 0x01};
    char url[MESH_URL_MAX];
    to_url(nochan, sizeof nochan, url);
    CHECK(!mesh_url_decode(url, &u), "a set with no channels was accepted");

    /* A name longer than the field must be refused, not truncated into a
     * different channel. */
    uint8_t longname[40];
    size_t o = 0;
    longname[o++] = 0x0A;
    longname[o++] = 0x12;
    longname[o++] = 0x1A;
    longname[o++] = 0x10;
    for (int i = 0; i < 16; i++) {
        longname[o++] = 'x';
    }
    to_url(longname, o, url);
    CHECK(!mesh_url_decode(url, &u), "an over-long channel name was truncated");
}

/* THE ONE VECTOR IN THIS PROJECT THAT ANOTHER PROJECT PRODUCED.
 *
 * Lifted from Meshtastic-Apple's MeshtasticChannelURLTests.swift. Everything
 * else in the Meshtastic work here is checked against the SOURCE that makes
 * packets and links; this is a link an entirely different implementation
 * actually emitted, which is the only kind of evidence that catches a mistake
 * we and our own tests share.
 *
 * Decoded by hand to know what to expect:
 *   0A 03 12 01 01           field 1 channel, len 3: field 2 psk = {0x01}
 *   12 06 08 01 40 03 48 01  field 2 lora, len 6: use_preset=1, hop_limit=3,
 *                            tx_enabled=1
 */
static void test_foreign_vector(void)
{
    printf("url: a link emitted by Meshtastic-Apple\n");

    const char *url = "https://meshtastic.org/e/#CgMSAQESBggBQANIAQ";

    mesh_url_t u;
    CHECK(mesh_url_decode(url, &u), "the official client's URL did not decode");
    CHECK(!u.add_only, "no ?add= means replace mode");
    CHECK(u.channel_count == 1, "channel count %d, expected 1", u.channel_count);
    CHECK(u.channels[0].psk_len == 1 && u.channels[0].psk[0] == 0x01, "the PSK should be index 1");
    CHECK(u.channels[0].key_len == 16, "which expands to the default AES-128 key");
    CHECK(u.channels[0].name[0] == '\0', "the channel is unnamed");
    CHECK(u.has_lora, "the LoRa config should be present in replace mode");
    CHECK(u.use_preset, "use_preset should be set");
    CHECK(u.modem_preset == 0, "preset %u, expected LONG_FAST", u.modem_preset);
    CHECK(u.hop_limit == 3, "hop limit %u, expected 3", u.hop_limit);
    /* No region field in this vector, so it must stay unset rather than being
     * invented. */
    CHECK(u.region == 0, "region %u should be unset, not guessed", u.region);
}

/* Add mode: the channels come, the radio settings do not. */
static void test_add_mode(void)
{
    printf("url: ?add=true adds channels and leaves the radio alone\n");

    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x5A111D02u);
    CHECK(set_sfnarrow(&cfg), "SFNarrow profile should apply");
    cfg.channels[1].enabled = true;
    snprintf(cfg.channels[1].name, sizeof cfg.channels[1].name, "%s", "Ruta");
    cfg.channels[1].psk[0] = 0x02;
    cfg.channels[1].psk_len = 1;
    mesh_config_reprepare(&cfg);

    char add[MESH_URL_MAX], rep[MESH_URL_MAX];
    CHECK(mesh_url_encode(&cfg, true, add, sizeof add) > 0, "add encode failed");
    CHECK(mesh_url_encode(&cfg, false, rep, sizeof rep) > 0, "replace encode failed");

    CHECK(strstr(add, "?add=true") != NULL, "add mode must carry ?add=true: %s", add);
    CHECK(strstr(rep, "?add=") == NULL, "replace mode must not carry the query");

    mesh_url_t ua, ur;
    CHECK(mesh_url_decode(add, &ua), "add URL did not decode");
    CHECK(mesh_url_decode(rep, &ur), "replace URL did not decode");

    CHECK(ua.add_only, "the add flag was lost");
    CHECK(!ur.add_only, "replace mode came back as add");

    /* The promise of add mode, asserted: no radio settings travel with it. */
    CHECK(!ua.has_lora, "an add link must NOT carry a LoRa config");
    CHECK(ur.has_lora, "a replace link must carry one");

    /* Both carry the same channels. */
    CHECK(ua.channel_count == ur.channel_count && ua.channel_count == 2,
        "channels differ between modes: %d vs %d", ua.channel_count, ur.channel_count);
    CHECK(strcmp(ua.channels[1].name, "Ruta") == 0, "add mode lost the name");

    /* SFNarrow carries its community channel name explicitly; add mode keeps
     * that channel while omitting radio settings. */
    CHECK(strcmp(mesh_channel_effective_name(&ua.channels[0]), "SFNarrow") == 0,
        "the add link lost SFNarrow's explicit channel name, got \"%s\"",
        mesh_channel_effective_name(&ua.channels[0]));

    /* The flag is also accepted as an ordinary query, which is the other form
     * the official parser takes. */
    char q[MESH_URL_MAX];
    snprintf(q, sizeof q, "https://meshtastic.org/e/?add=true#CgMSAQESBggBQANIAQ");
    mesh_url_t uq;
    CHECK(mesh_url_decode(q, &uq), "query-form add URL did not decode");
    CHECK(uq.add_only, "the add flag was missed when it sat before the fragment");
}

/* The bandwidth field is a CODE. A real T-Deck Plus running SFNarrow shows 62
 * in that box, and 62 means 62.5 kHz — reading it as 62 000 Hz would put the
 * radio 800 ppt off and decode nothing. Screenshots of that device are what
 * prompted this test. */
static void test_bandwidth_code(void)
{
    printf("url: bandwidth is a code, not kilohertz\n");

    CHECK(mesh_url_bandwidth_hz(62) == 62500, "code 62 is 62.5 kHz, got %u Hz", mesh_url_bandwidth_hz(62));
    CHECK(mesh_url_bandwidth_hz(31) == 31250, "code 31");
    CHECK(mesh_url_bandwidth_hz(200) == 203125, "code 200 is 203.125 kHz");
    CHECK(mesh_url_bandwidth_hz(400) == 406250, "code 400 is 406.25 kHz");
    CHECK(mesh_url_bandwidth_hz(800) == 812500, "code 800 is 812.5 kHz");
    CHECK(mesh_url_bandwidth_hz(1600) == 1625000, "code 1600 is 1625 kHz");

    /* Everything else is plain kHz, which is how 125 and 250 arrive. */
    CHECK(mesh_url_bandwidth_hz(125) == 125000, "code 125 is plain kHz");
    CHECK(mesh_url_bandwidth_hz(250) == 250000, "code 250 is plain kHz");
    CHECK(mesh_url_bandwidth_hz(0) == 0, "code 0 means unset");

    /* The trap, asserted directly: the naive reading. */
    CHECK(mesh_url_bandwidth_hz(62) != 62000, "code 62 must not be read as 62 kHz");
}

/* M3's gate: "a scanned channel QR joins the right slot without touching the
 * primary". */
static void test_join(void)
{
    printf("url: joining puts a channel in a free slot and leaves slot 0 alone\n");

    mesh_config_t mine;
    mesh_config_defaults(&mine, 0x5A111D02u);
    CHECK(set_sfnarrow(&mine), "SFNarrow profile should apply");
    mesh_config_reprepare(&mine);
    const uint8_t primary_hash = mine.channels[0].hash;
    const size_t primary_psk = mine.channels[0].psk_len;

    /* Somebody shares one channel in ADD mode. */
    mesh_config_t theirs;
    mesh_config_defaults(&theirs, 0x11112222u);
    snprintf(theirs.preset, sizeof theirs.preset, "%s", "LongFast");
    theirs.channels[0].enabled = false;          /* share only the named one */
    theirs.channels[1].enabled = true;
    snprintf(theirs.channels[1].name, sizeof theirs.channels[1].name, "%s", "Ruta");
    for (int i = 0; i < 16; i++) {
        theirs.channels[1].psk[i] = (uint8_t)(0x60 + i);
    }
    theirs.channels[1].psk_len = 16;
    mesh_config_reprepare(&theirs);

    char url[MESH_URL_MAX];
    CHECK(mesh_url_encode(&theirs, true, url, sizeof url) > 0, "encode failed");

    mesh_url_t u;
    CHECK(mesh_url_decode(url, &u), "decode failed");

    int placed = 0;
    CHECK(mesh_url_join(&u, &mine, &placed), "join failed");
    CHECK(placed == 1, "placed %d channels, expected 1", placed);

    /* THE GATE. */
    CHECK(mine.channels[0].hash == primary_hash, "the primary channel's hash moved during an add-mode join");
    CHECK(mine.channels[0].psk_len == primary_psk, "the primary's key changed");
    CHECK(strcmp(mine.community_profile, "SFNarrow") == 0 && strcmp(mine.preset, "LongFast") == 0,
        "an add-mode join changed SFNarrow's community profile or modem");

    CHECK(mine.channels[1].enabled && strcmp(mine.channels[1].name, "Ruta") == 0,
        "the new channel did not land in slot 1");
    CHECK(mine.channels[1].psk_len == 16, "the new channel's key was lost");
    /* And it hashes against OUR preset now, not theirs. */
    CHECK(mine.channels[1].preset_name == NULL,
        "the joined channel kept a community profile as a modem preset");

    /* Scanning the same code again updates in place rather than filling the
     * list with copies. */
    CHECK(mesh_url_join(&u, &mine, &placed) && placed == 1, "second join failed");
    int used = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (mine.channels[i].enabled) {
            used++;
        }
    }
    CHECK(used == 2, "re-scanning duplicated the channel: %d slots used", used);

    /* A full list refuses rather than evicting somebody. */
    mesh_config_t full;
    mesh_config_defaults(&full, 1);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        full.channels[i].enabled = true;
        snprintf(full.channels[i].name, sizeof full.channels[i].name, "c%hhu", (unsigned char)i);
        full.channels[i].psk[0] = 0x01;
        full.channels[i].psk_len = 1;
    }
    mesh_config_reprepare(&full);
    CHECK(!mesh_url_join(&u, &full, &placed), "a full list should refuse");
    CHECK(placed == 0, "a refused join still placed %d", placed);
    CHECK(strcmp(full.channels[0].name, "c0") == 0, "the primary was evicted");
}

/* Replace mode is the other half, and it is a much bigger thing to agree to. */
static void test_join_replace(void)
{
    printf("url: replace mode takes the whole list and the radio with it\n");

    mesh_config_t mine;
    mesh_config_defaults(&mine, 0x5A111D02u);
    mine.hop_limit = 3;

    mesh_config_t theirs;
    mesh_config_defaults(&theirs, 0x11112222u);
    CHECK(set_sfnarrow(&theirs), "SFNarrow profile should apply");
    theirs.override_freq_hz = 869618000;
    theirs.hop_limit = 5;
    mesh_config_reprepare(&theirs);

    char url[MESH_URL_MAX];
    mesh_url_encode(&theirs, false, url, sizeof url);
    mesh_url_t u;
    CHECK(mesh_url_decode(url, &u), "decode failed");
    CHECK(!u.add_only, "this should be a replace link");

    int placed = 0;
    CHECK(mesh_url_join(&u, &mine, &placed), "join failed");
    CHECK(strcmp(mine.community_profile, "SFNarrow") == 0 && strcmp(mine.preset, "LongFast") == 0,
        "replace mode should retain SFNarrow as a community profile over LongFast");
    CHECK(mine.hop_limit == 5, "replace mode should have taken the hop limit");
    CHECK(mine.slot == 4, "replace mode should have taken the slot");
    CHECK(u.override_freq_mhz > 869.6179f && u.override_freq_mhz < 869.6181f,
        "full QR lost its explicit frequency");
    CHECK(mine.override_freq_hz >= 869617950 && mine.override_freq_hz <= 869618050 &&
              mesh_config_frequency_hz(&mine) == mine.override_freq_hz,
        "replace mode did not tune to the QR frequency: %u Hz", mine.override_freq_hz);

    /* Add-mode QR may carry fields from another generator; it must keep this
     * device's radio settings, including the explicit frequency. */
    mesh_url_t add = u;
    add.add_only = true;
    add.override_freq_mhz = 869.50000f;
    CHECK(mesh_url_join(&add, &mine, &placed), "add-mode join failed");
    CHECK(mesh_config_frequency_hz(&mine) == mine.override_freq_hz, "add mode changed the radio frequency");

    /* An out-of-band replacement must not touch even the first channel. */
    mesh_url_t bad = u;
    bad.override_freq_mhz = 868.0f;
    const uint32_t before = mine.override_freq_hz;
    CHECK(!mesh_url_join(&bad, &mine, &placed), "out-of-band QR was accepted");
    CHECK(mine.override_freq_hz == before && mine.channels[0].enabled, "a refused QR mutated the config");
}

/* MESH_BEACON_APP. The wire vectors are MeshBeacon messages built from the
 * upstream mesh_beacon.proto with protoc and serialized by Google's protobuf
 * library -- not by anything in this tree. */
static const uint8_t BEACON_TEXT[] = {0x0a, 0x13, 0x42, 0x69, 0x65, 0x6e, 0x76, 0x65, 0x6e, 0x69, 0x64, 0x6f,
    0x20, 0x61, 0x20, 0x4f, 0x72, 0x64, 0x65, 0x73, 0x61};
/* "Únete a Pirineo", channel Pirineo with PSK 01..10, EU_868, MEDIUM_FAST, slot 4. */
static const uint8_t BEACON_SWITCH[] = {0x0a, 0x10, 0xc3, 0x9a, 0x6e, 0x65, 0x74, 0x65, 0x20, 0x61, 0x20,
    0x50, 0x69, 0x72, 0x69, 0x6e, 0x65, 0x6f, 0x12, 0x1b, 0x12, 0x10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
    0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x1a, 0x07, 0x50, 0x69, 0x72, 0x69, 0x6e,
    0x65, 0x6f, 0x18, 0x03, 0x20, 0x04, 0x28, 0x04};
/* Channel Refugio, PSK 01..10, offer_preset LONG_FAST -- which is 0, and
 * present: an `optional` field says so by being on the wire. */
static const uint8_t BEACON_LONGFAST[] = {0x12, 0x1b, 0x12, 0x10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x1a, 0x07, 0x52, 0x65, 0x66, 0x75, 0x67, 0x69,
    0x6f, 0x20, 0x00};

static void test_beacon_decode(void)
{
    printf("beacon: decoded from protobuf-serialized vectors\n");
    mesh_beacon_t b;
    CHECK(mesh_beacon_decode(BEACON_TEXT, sizeof BEACON_TEXT, &b) &&
              !strcmp(b.message, "Bienvenido a Ordesa") && !b.has_channel && !b.has_preset,
        "text-only beacon");
    CHECK(mesh_beacon_decode(BEACON_SWITCH, sizeof BEACON_SWITCH, &b), "full offer decodes");
    CHECK(!strcmp(b.message, "Únete a Pirineo") && b.has_channel && !strcmp(b.channel.name, "Pirineo") &&
              b.channel.psk_len == 16 && b.channel.psk[0] == 1 && b.channel.psk[15] == 16 && b.region == 3 &&
              b.has_preset && b.preset == 4 && b.slot == 4,
        "offer fields");
    CHECK(mesh_beacon_decode(BEACON_LONGFAST, sizeof BEACON_LONGFAST, &b) && b.has_preset && b.preset == 0 &&
              b.region == 0 && b.slot == 0,
        "LONG_FAST is 0 and still an offered preset");
    CHECK(!mesh_beacon_decode(BEACON_SWITCH, sizeof BEACON_SWITCH - 3, &b) && !b.has_channel,
        "a truncated beacon is refused and leaves nothing");
    CHECK(mesh_beacon_decode(NULL, 0, &b) && b.message[0] == '\0' && !b.has_channel,
        "an empty beacon is valid and offers nothing");
}

static void test_beacon_plan(void)
{
    printf("beacon: add, switch, joined -- one answer, never two\n");
    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x10203040u);             /* EU_868 LongFast, default primary */
    mesh_beacon_t b;
    mesh_beacon_plan_t plan;

    mesh_beacon_decode(BEACON_TEXT, sizeof BEACON_TEXT, &b);
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_TEXT_ONLY, "no channel, nothing to join");

    /* EU_868 is 250 kHz wide: a 250 kHz modem has one slot, so the advertised
     * slot 4 is out of range and the frequency is the band's only one. The
     * modem still differs, which is what makes this a switch. */
    mesh_beacon_decode(BEACON_SWITCH, sizeof BEACON_SWITCH, &b);
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_SWITCH && !strcmp(plan.modem, "MediumFast") && plan.region == 3 &&
              plan.slot == 0 && plan.freq_hz == 869525000u && !strcmp(plan.our_modem, "LongFast") &&
              plan.our_freq_hz == 869525000u,
        "another modem is a switch, got %d %s %u", plan.option, plan.modem ? plan.modem : "-",
        (unsigned)plan.freq_hz);

    mesh_beacon_decode(BEACON_LONGFAST, sizeof BEACON_LONGFAST, &b);
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_ADD, "our modem and frequency add, got %d", plan.option);

    /* Our own primary, offered back: nothing to do. */
    memset(&b, 0, sizeof b);
    b.has_channel = true;
    b.channel = cfg.channels[0];
    b.has_preset = true;                                   /* LONG_FAST */
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_JOINED, "the channel we are on is joined, got %d", plan.option);
    b.has_preset = false;
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_JOINED, "absent preset selects EU_868 default LongFast");

    b.region = 1;                                          /* US: not a region we carry */
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_UNSUPPORTED, "an unknown region is refused");
    b.region = 3;
    b.has_preset = true;
    b.preset = 8;       /* SHORT_TURBO, 500 kHz */
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_UNSUPPORTED, "a modem the region cannot run is refused");

    /* mesh_beacon.proto: no preset means the advertised region's default,
     * independent of the receiver's custom radio. EU_868 LongFast has one slot. */
    mesh_config_t narrow = cfg;
    CHECK(mesh_config_apply_community(&narrow, "SFNarrow"), "SFNarrow applies");
    memset(&b, 0, sizeof b);
    b.has_channel = true;
    snprintf(b.channel.name, sizeof b.channel.name, "Refugio");
    b.channel.psk_len = 1;
    b.channel.psk[0] = 1;
    b.region = 3;
    b.slot = 4;
    mesh_beacon_plan(&b, &narrow, &plan);
    CHECK(plan.option == MESH_BEACON_SWITCH && plan.freq_hz == 869525000u &&
              !strcmp(plan.modem, "LongFast") && !strcmp(plan.our_modem, "SFNarrow"),
        "regional default is LongFast, got %d %u", plan.option, (unsigned)plan.freq_hz);
    CHECK(mesh_beacon_join(&b, &plan, &narrow) && narrow.use_preset && !strcmp(narrow.preset, "LongFast") &&
              mesh_config_frequency_hz(&narrow) == 869525000u,
        "join applies the default radio, not the receiving custom modem");
    b.region = 259;
    mesh_beacon_plan(&b, &cfg, &plan);
    CHECK(plan.option == MESH_BEACON_UNSUPPORTED, "region must not wrap to EU_868");
}

static void test_beacon_join(void)
{
    printf("beacon: joining goes through mesh_url_join\n");
    mesh_config_t cfg;
    mesh_config_defaults(&cfg, 0x10203040u);
    cfg.position_enabled = true;
    cfg.channels[0].position_precision = 16;
    mesh_beacon_t b;
    mesh_beacon_plan_t plan;

    mesh_beacon_decode(BEACON_LONGFAST, sizeof BEACON_LONGFAST, &b);
    mesh_beacon_plan(&b, &cfg, &plan);
    mesh_config_t added = cfg;
    CHECK(mesh_beacon_join(&b, &plan, &added) && added.channels[1].enabled &&
              !strcmp(added.channels[1].name, "Refugio") && added.channels[1].psk_len == 16 &&
              !strcmp(added.preset, "LongFast") && added.region == cfg.region &&
              mesh_config_frequency_hz(&added) == mesh_config_frequency_hz(&cfg) &&
              added.channels[0].psk_len == cfg.channels[0].psk_len && added.position_enabled,
        "add: a free slot, radio and primary untouched");
    mesh_beacon_plan(&b, &added, &plan);
    CHECK(plan.option == MESH_BEACON_JOINED, "and afterwards it reads as joined");

    mesh_config_t full = cfg;
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        full.channels[i] = cfg.channels[0];
        snprintf(full.channels[i].name, sizeof full.channels[i].name, "c%hhu", (unsigned char)i);
        full.channels[i].enabled = true;
    }
    mesh_beacon_plan(&b, &full, &plan);
    mesh_config_t before = full;
    CHECK(plan.option == MESH_BEACON_ADD && !mesh_beacon_join(&b, &plan, &full) &&
              !memcmp(&before, &full, sizeof full),
        "add into a full list refuses, evicts nobody and changes nothing");

    mesh_beacon_decode(BEACON_SWITCH, sizeof BEACON_SWITCH, &b);
    mesh_beacon_plan(&b, &cfg, &plan);
    mesh_config_t moved = cfg;
    moved.channels[2] = cfg.channels[0];
    snprintf(moved.channels[2].name, sizeof moved.channels[2].name, "Viejo");
    CHECK(mesh_beacon_join(&b, &plan, &moved) && !strcmp(moved.preset, "MediumFast") && moved.use_preset &&
              moved.region == 3 && !strcmp(moved.channels[0].name, "Pirineo") && !moved.channels[2].enabled &&
              !moved.position_enabled && moved.channels[0].position_precision == MESH_POS_PRECISION_OFF &&
              mesh_config_frequency_hz(&moved) == plan.freq_hz,
        "switch: their modem and primary on the planned frequency; ours gone; position off");
    mesh_beacon_plan(&b, &moved, &plan);
    CHECK(plan.option == MESH_BEACON_JOINED, "and afterwards it reads as joined, got %d", plan.option);

    plan.option = MESH_BEACON_JOINED;
    CHECK(!mesh_beacon_join(&b, &plan, &moved), "nothing to join is not a join");
}

int main(void)
{
    printf("mesh_url: channel links, against protobufs v2.7.26\n");
    test_foreign_vector();
    test_decode_hand_built();
    test_add_mode();
    test_named_channel();
    test_round_trip();
    test_sfnarrow_wire_vector();
    test_medium24_wire_vector();
    test_bandwidth_code();
    test_preset_we_cannot_run();
    test_join();
    test_join_replace();
    test_malformed();
    test_beacon_decode();
    test_beacon_plan();
    test_beacon_join();

    if (fails) {
        printf("mesh_url: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_url: all checks passed\n");
    return 0;
}
