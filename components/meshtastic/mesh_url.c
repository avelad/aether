#include "mesh_url.h"

#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

#include "mesh_presets.h"
#include "mesh_proto.h"
#include "board_lora_caps.h"

/* A config now carries 32 channel entries. Keep copy-on-write join buffers in
 * PSRAM so QR invitation previews do not stack two full configs on the UI. */
EXT_RAM_BSS_ATTR static mesh_config_t s_url_join_next;
EXT_RAM_BSS_ATTR static mesh_config_t s_beacon_join_next;
EXT_RAM_BSS_ATTR static mesh_url_t s_beacon_join_url;

/* base64url: the standard alphabet with - and _ in place of + and /, and no
 * padding. Meshtastic's own links are written this way, but plenty of tools
 * paste the padded standard form, so DECODING accepts both and encoding emits
 * the unpadded url-safe one. */
static const char B64U[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int b64u_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
}

static int b64u_decode(const char *s, uint8_t *out, size_t cap)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (; *s; s++) {
        if (*s == '=') continue;
        const int v = b64u_value(*s);
        if (v < 0) return -1;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o >= cap) return -1;
            out[o++] = (uint8_t)((acc >> bits) & 0xFF);
        }
    }
    return (int)o;
}

static size_t b64u_encode(const uint8_t *in, size_t n, char *out, size_t cap)
{
    const size_t need = (n * 8 + 5) / 6;
    if (need + 1 > cap) return 0;
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        acc = (acc << 8) | in[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out[o++] = B64U[(acc >> bits) & 0x3F];
        }
    }
    if (bits > 0) out[o++] = B64U[(acc << (6 - bits)) & 0x3F];
    out[o] = '\0';
    return o;
}

/* --- ModemPreset enum <-> our table ---
 *
 * config.proto v2.7.26. LONG_SLOW (1) and VERY_LONG_SLOW (2) are marked
 * deprecated upstream; LONG_SLOW still has a case in modemPresetToParams(), so a
 * link carrying it still means something and is mapped. The 500 kHz presets are
 * mapped too, so a link built on one can be RECOGNISED and then refused with a
 * reason, rather than silently misread. */
static const struct { uint32_t id; const char *name; } PRESET_ENUM[] = {
    {0,  "LongFast"},
    {1,  "LongSlow"},        /* deprecated upstream, still decodable */
    {3,  "MediumSlow"},
    {4,  "MediumFast"},
    {5,  "ShortSlow"},
    {6,  "ShortFast"},
    {7,  "LongMod"},
    {8,  "ShortTurbo"},
    {9,  "LongTurbo"},
    {10, "LiteFast"},
    {11, "LiteSlow"},
    {12, "NarrowFast"},
    {13, "NarrowSlow"},
    {16, "MediumTurbo"},
};
#define PRESET_ENUM_COUNT ((int)(sizeof PRESET_ENUM / sizeof *PRESET_ENUM))

uint32_t mesh_url_bandwidth_hz(uint32_t code)
{
    /* bwCodeToKHz(), MeshRadio.h v2.7.26.54e0d8d. The six special cases are the
     * fractional bandwidths, which cannot be written as an integer kHz -- that
     * is the whole reason a code exists rather than a number. */
    switch (code) {
        case 0:    return 0;
        case 31:   return 31250;
        case 62:   return 62500;
        case 200:  return 203125;
        case 400:  return 406250;
        case 800:  return 812500;
        case 1600: return 1625000;
        default:   return code * 1000u;   /* a plain kHz value */
    }
}

const char *mesh_url_preset_name(uint32_t modem_preset)
{
    for (int i = 0; i < PRESET_ENUM_COUNT; i++) {
        if (PRESET_ENUM[i].id != modem_preset) continue;
        return mesh_preset_by_name(PRESET_ENUM[i].name) ? PRESET_ENUM[i].name : NULL;
    }
    return NULL;
}

/* Returns the enum id, or -1 for a preset Meshtastic has no value for.
 *
 * -1 is the SFNarrow case and it is not an edge: a community preset is
 * `use_preset = false` with hand-entered parameters, which is exactly why our
 * table carries full parameters instead of an enum. Returning LONG_FAST for it
 * -- which an earlier version of this did -- means sharing an SFNarrow
 * configuration hands the other person LongFast, and neither of you finds out
 * except by not hearing each other. */
static int preset_enum_of(const char *name)
{
    for (int i = 0; i < PRESET_ENUM_COUNT; i++) {
        if (strcmp(PRESET_ENUM[i].name, name) == 0) return (int)PRESET_ENUM[i].id;
    }
    return -1;
}

/* The inverse of mesh_url_bandwidth_hz(): what goes in the `bandwidth` field.
 * The fractional widths have codes; everything else is plain kHz. */
static uint32_t bandwidth_code_of(uint32_t hz)
{
    switch (hz) {
        case 31250:   return 31;
        case 62500:   return 62;
        case 203125:  return 200;
        case 406250:  return 400;
        case 812500:  return 800;
        case 1625000: return 1600;
        default:      return hz / 1000u;
    }
}

/* --- decode --- */

static bool parse_channel(const uint8_t *buf, size_t len, mesh_channel_t *ch)
{
    memset(ch, 0, sizeof *ch);

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t f;
    uint8_t w;
    while (mesh_pb_tag(&r, &f, &w)) {
        const uint8_t *p;
        size_t n;
        uint64_t v;
        switch (f) {
            case 2:                                     /* psk */
                if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &n)) return false;
                if (n > MESH_KEY_MAX) return false;
                memcpy(ch->psk, p, n);
                ch->psk_len = n;
                break;
            case 3:                                     /* name */
                if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &n)) return false;
                if (n >= MESH_CHANNEL_NAME_MAX) return false;
                memcpy(ch->name, p, n);
                ch->name[n] = '\0';
                break;
            case 4:                                     /* id */
                if (w != MESH_PB_I32) return false;
                { uint32_t id; if (!mesh_pb_fixed32(&r, &id)) return false; }
                break;
            case 8:                                     /* authenticated encryption */
                if (w != MESH_PB_VARINT || !mesh_pb_varint(&r, &v)) return false;
                ch->use_aead = v != 0;
                break;
            case 5: case 6:                             /* uplink/downlink: MQTT */
                if (w != MESH_PB_VARINT || !mesh_pb_varint(&r, &v)) return false;
                break;
            default:
                if (!mesh_pb_skip(&r, w)) return false;
                break;
        }
    }
    if (!mesh_pb_ok(&r)) return false;

    ch->enabled = true;
    return true;
}

static bool parse_lora(const uint8_t *buf, size_t len, mesh_url_t *out)
{
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t f;
    uint8_t w;
    while (mesh_pb_tag(&r, &f, &w)) {
        uint64_t v;
        uint32_t f32;
        switch (f) {
            case 1: case 2: case 3: case 4: case 5: case 7: case 8: case 11:
                if (w != MESH_PB_VARINT || !mesh_pb_varint(&r, &v)) return false;
                if (f == 1)       out->use_preset = (v != 0);
                else if (f == 2)  out->modem_preset = (uint32_t)v;
                else if (f == 3)  out->bandwidth_code = (uint32_t)v;
                else if (f == 4)  out->spread_factor = (uint8_t)v;
                else if (f == 5)  out->coding_rate = (uint8_t)v;
                else if (f == 7)  out->region = (uint32_t)v;
                else if (f == 8)  out->hop_limit = (uint8_t)v;
                else              out->slot = (uint8_t)v;
                break;
            case 14:                                    /* override_frequency */
                if (w != MESH_PB_I32 || !mesh_pb_fixed32(&r, &f32)) return false;
                memcpy(&out->override_freq_mhz, &f32, sizeof f32);
                break;
            default:
                if (!mesh_pb_skip(&r, w)) return false;
                break;
        }
    }
    if (!mesh_pb_ok(&r)) return false;
    out->has_lora = true;
    return true;
}

bool mesh_url_decode(const char *url, mesh_url_t *out)
{
    if (url == NULL || out == NULL) return false;
    memset(out, 0, sizeof *out);

    /* A QR sometimes carries the whole link and sometimes just the fragment.
     * Both mean the same thing, so both are accepted; anything with a '#' is
     * taken from after it. */
    const char *frag = strchr(url, '#');
    frag = frag ? frag + 1 : url;
    if (*frag == '\0') return false;
    if (strlen(frag) > MESH_URL_MAX) return false;

    /* "?add=true" may sit inside the fragment, after the payload, or as an
     * ordinary query before it — MeshtasticChannelURL.swift accepts both, so a
     * link from either place has to work here. Look at the whole string for the
     * flag, and cut the payload at the first '?'. */
    out->add_only = strstr(url, "add=true") != NULL;

    char payload[MESH_URL_MAX + 1];
    size_t plen = 0;
    for (const char *p = frag; *p && *p != '?' && plen < MESH_URL_MAX; p++) {
        payload[plen++] = *p;
    }
    payload[plen] = '\0';
    if (plen == 0) return false;

    uint8_t blob[2048];
    const int n = b64u_decode(payload, blob, sizeof blob);
    if (n <= 0) return false;

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, blob, (size_t)n);
    uint32_t f;
    uint8_t w;
    while (mesh_pb_tag(&r, &f, &w)) {
        const uint8_t *p;
        size_t len;
        if (f == 1) {                                   /* a channel */
            if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &len)) return false;
            /* More channels than there are slots is not something to truncate
             * quietly: the sender's list would be silently cut. */
            if (out->channel_count >= MESH_CHANNEL_SLOTS) return false;
            if (!parse_channel(p, len, &out->channels[out->channel_count])) return false;
            out->channel_count++;
        } else if (f == 2) {                            /* the LoRa config */
            if (w != MESH_PB_BYTES || !mesh_pb_bytes(&r, &p, &len)) return false;
            if (!parse_lora(p, len, out)) return false;
        } else if (!mesh_pb_skip(&r, w)) {
            return false;
        }
    }
    if (!mesh_pb_ok(&r)) return false;
    if (out->channel_count == 0) return false;          /* a set with no channels */

    /* Derive each channel's key and hash. The preset name matters: a channel
     * whose name is empty hashes the preset's, so it has to be the SENDER's
     * preset, not ours. */
    const char *preset = out->has_lora && out->use_preset
                             ? mesh_url_preset_name(out->modem_preset) : NULL;
    for (int i = 0; i < out->channel_count; i++) {
        out->channels[i].preset_name = preset;
        if (!mesh_channel_prepare(&out->channels[i])) return false;
    }
    return true;
}

/* --- encode --- */

size_t mesh_url_encode(const mesh_config_t *cfg, bool add_only, char *out, size_t cap)
{
    if (cfg == NULL || out == NULL) return 0;

    uint8_t blob[2048];
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, blob, sizeof blob);

    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        const mesh_channel_t *c = &cfg->channels[i];
        if (!c->enabled) continue;

        /* A submessage is written to a scratch buffer and then put as bytes:
         * protobuf length-prefixes nested messages, so the length has to be
         * known before the tag is written. */
        uint8_t sub[64];
        mesh_pb_writer_t sw;
        mesh_pb_writer_init(&sw, sub, sizeof sub);
        if (c->psk_len) mesh_pb_put_bytes(&sw, 2, c->psk, c->psk_len);
        if (c->name[0]) mesh_pb_put_bytes(&sw, 3, (const uint8_t *)c->name,
                                          strlen(c->name));
        if (c->use_aead) mesh_pb_put_varint(&sw, 8, 1);
        if (!mesh_pb_writer_ok(&sw)) return 0;
        mesh_pb_put_bytes(&w, 1, sub, sw.len);
    }

    /* The LoRa config goes in ONLY when this link replaces the receiver's
     * configuration. In add mode its absence is the promise: their radio
     * settings are not ours to change. Meshtastic-Apple's own test asserts
     * hasLoraConfig is false for an add link. */
    if (!add_only) {
        uint8_t lora[64];
        mesh_pb_writer_t lw;
        mesh_pb_writer_init(&lw, lora, sizeof lora);
        const int pe = preset_enum_of(cfg->preset);
        if (cfg->use_preset) {
            if (pe < 0) return 0;
            mesh_pb_put_varint(&lw, 1, 1);                  /* use_preset */
            if (pe) mesh_pb_put_varint(&lw, 2, (uint64_t)pe);
        } else {
            /* Meshtastic community profiles carry explicit modem parameters. */
            const uint32_t bw = cfg->bandwidth_hz;
            if (!bw || cfg->spread_factor < 5 || cfg->spread_factor > 12 ||
                cfg->coding_rate < 5 || cfg->coding_rate > 8) return 0;
            mesh_pb_put_varint(&lw, 1, 0);                  /* use_preset = off */
            mesh_pb_put_varint(&lw, 3, bandwidth_code_of(bw));
            mesh_pb_put_varint(&lw, 4, cfg->spread_factor);
            mesh_pb_put_varint(&lw, 5, cfg->coding_rate);
        }
        mesh_pb_put_varint(&lw, 7, cfg->region ? cfg->region : MESH_REGION_EU_868);
        if (cfg->hop_limit) mesh_pb_put_varint(&lw, 8, cfg->hop_limit);
        if (cfg->slot) mesh_pb_put_varint(&lw, 11, cfg->slot);  /* channel_num */
        if (cfg->override_freq_hz) {
            const float mhz = (float)((double)cfg->override_freq_hz / 1000000.0);
            uint32_t bits;
            memcpy(&bits, &mhz, sizeof bits);
            mesh_pb_put_fixed32(&lw, 14, bits);
        }
        if (!mesh_pb_writer_ok(&lw)) return 0;
        mesh_pb_put_bytes(&w, 2, lora, lw.len);
    }

    if (!mesh_pb_writer_ok(&w)) return 0;

    const size_t plen = strlen(MESH_URL_PREFIX);
    if (plen + 1 > cap) return 0;
    memcpy(out, MESH_URL_PREFIX, plen);
    const size_t n = b64u_encode(blob, w.len, out + plen, cap - plen);
    if (n == 0) return 0;                                   /* never truncate */

    size_t total = plen + n;
    if (add_only) {
        const char *q = "?add=true";
        const size_t qn = strlen(q);
        if (total + qn + 1 > cap) return 0;
        memcpy(out + total, q, qn + 1);
        total += qn;
    }
    return total;
}

/* --- joining --- */

static int slot_for(const mesh_config_t *cfg, const char *name)
{
    /* A channel we already have, by name: update rather than duplicate. Slot 0
     * is included in the search because re-scanning the code that set up your
     * primary should refresh it, not add a second copy beside it. */
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (cfg->channels[i].enabled &&
            strcmp(cfg->channels[i].name, name) == 0) return i;
    }
    /* Otherwise the first free slot ABOVE zero: slot 0 is the primary and is
     * not somebody else's to take. */
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        if (!cfg->channels[i].enabled) return i;
    }
    return -1;
}

bool mesh_url_join(const mesh_url_t *u, mesh_config_t *cfg, int *placed)
{
    if (u == NULL || cfg == NULL) return false;
    if (placed) *placed = 0;
    if (u->channel_count == 0) return false;

    /* Check the whole radio change before touching the channel list. A QR for
     * another region or an unsupported custom modem must not replace keys and
     * leave us listening on the previous frequency. */
    const mesh_preset_t *target = NULL;
    uint32_t override_hz = 0;
    const uint8_t target_region = u->region ? (uint8_t)u->region : MESH_REGION_EU_868;
    if (!u->add_only && u->has_lora) {
        if (!mesh_region_by_code(target_region)) return false;
        if (!board_lora_prepare_region(target_region)) return false;
        if (u->use_preset) {
            target = mesh_preset_by_name(mesh_url_preset_name(u->modem_preset));
            if (!mesh_region_preset_allowed(target_region, target)) return false;
            if (target_region == MESH_REGION_LORA_24 && target->wide_bandwidth_hz > 812500u) return false;
        } else {
            const uint32_t hz = mesh_url_bandwidth_hz(u->bandwidth_code);
            if (!hz || u->spread_factor < 5 || u->spread_factor > 12 ||
                u->coding_rate < 5 || u->coding_rate > 8) return false;
            /* The LR2021 driver/controller pair has no 1625 kHz enum. */
            if (target_region == MESH_REGION_LORA_24 && hz == 1625000u) return false;
        }
        if (u->use_preset && !target) return false;
        const uint32_t bw = u->use_preset ? mesh_preset_bandwidth_for_region(target, target_region)
                                          : mesh_url_bandwidth_hz(u->bandwidth_code);
        uint32_t frequency_hz = 0;
        if (u->override_freq_mhz != 0.0f) {
            const double hz = (double)u->override_freq_mhz * 1000000.0;
            if (hz < 1.0 || hz > 4294967295.0) return false;
            override_hz = (uint32_t)(hz + 0.5);
            if (!mesh_region_channel_fits(target_region, bw, override_hz)) return false;
            frequency_hz = override_hz;
        } else {
            const mesh_region_t *r = mesh_region_by_code(target_region);
            const uint32_t count = mesh_region_slot_count(target_region, bw);
            if (!r || !count) return false;
            uint8_t slot = u->slot;
            if (!slot) {
                if (r->default_slot) slot = r->default_slot;
                else {
                    const char *hash_name = u->channels[0].name[0]
                        ? u->channels[0].name : (target ? target->name : "Custom");
                    slot = (uint8_t)(mesh_preset_name_hash(hash_name) % count + 1u);
                }
            }
            frequency_hz = mesh_region_freq_hz(target_region, bw, slot);
            if (!frequency_hz || !mesh_region_channel_fits(target_region, bw, frequency_hz)) return false;
        }
        if (!board_lora_supports_bandwidth(frequency_hz, bw)) return false;
    }

    mesh_config_t *next = &s_url_join_next;
    *next = *cfg;
    int n = 0;

    if (!u->add_only) {
        /* Replace: their list becomes ours, in their order, and slot 0 is
         * theirs to set because that is what the link says. */
        for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
            memset(&next->channels[i], 0, sizeof next->channels[i]);
        }
        for (int i = 0; i < u->channel_count && i < MESH_CHANNEL_SLOTS; i++) {
            next->channels[i] = u->channels[i];
            next->channels[i].position_precision = 0;
            n++;
        }
        /* And the radio, when the link carried one. */
        if (u->has_lora) {
            next->region = target_region;
            next->use_preset = u->use_preset;
            next->community_profile[0] = '\0';
            if (u->use_preset) {
                snprintf(next->preset, sizeof next->preset, "%s", target->name);
                next->bandwidth_hz = 0;
                next->spread_factor = 0;
                next->coding_rate = 0;
            } else {
                snprintf(next->preset, sizeof next->preset, "%s", "LongFast");
                next->bandwidth_hz = mesh_url_bandwidth_hz(u->bandwidth_code);
                next->spread_factor = u->spread_factor;
                next->coding_rate = u->coding_rate;
            }
            if (u->hop_limit) next->hop_limit = u->hop_limit;
            next->slot = u->slot;
            next->override_freq_hz = override_hz;
        }
    } else {
        /* Add: the primary and the radio settings are untouched. */
        for (int i = 0; i < u->channel_count; i++) {
            const int slot = slot_for(next, u->channels[i].name);
            if (slot < 0) continue;               /* full; say so, do not evict */
            next->channels[slot] = u->channels[i];
            next->channels[slot].position_precision = 0;
            n++;
        }
    }

    if (n == 0) return false;
    /* The incoming channels carried the SENDER'S preset name for hashing. Ours
     * is what they must hash against now, so every cached hash is rebuilt. */
    mesh_config_reprepare(next);
    if (!u->add_only && u->has_lora && !mesh_config_frequency_hz(next)) return false;
    if (!u->add_only && u->has_lora &&
        !board_lora_supports_frequency(mesh_config_frequency_hz(next), mesh_config_bandwidth_hz(next))) return false;
    if (!u->add_only && u->has_lora) {
        if (next->region == MESH_REGION_EU_868 && !next->use_preset &&
            next->bandwidth_hz == 62500 && next->spread_factor == 7 && next->coding_rate == 5 && next->slot == 4) {
            snprintf(next->community_profile, sizeof next->community_profile, "%s", "SFNarrow");
        } else if (next->region == MESH_REGION_LORA_24 && next->use_preset &&
                   strcmp(next->preset, "MediumSlow") == 0 && next->override_freq_hz == 2482000000u &&
                   next->channels[0].enabled && strcmp(next->channels[0].name, "Medium24") == 0 &&
                   next->channels[0].psk_len == 1 && next->channels[0].psk[0] == 0x01) {
            snprintf(next->community_profile, sizeof next->community_profile, "%s", "Medium24");
        }
    }
    mesh_config_reprepare(next);
    *cfg = *next;
    if (placed) *placed = n;
    return true;
}

/* --- mesh beacons ----------------------------------------------------------- */

bool mesh_beacon_decode(const uint8_t *buf, size_t len, mesh_beacon_t *out)
{
    if (out == NULL) return false;
    memset(out, 0, sizeof *out);
    if (buf == NULL && len) return false;
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t f;
    uint8_t w;
    while (mesh_pb_tag(&r, &f, &w)) {
        const uint8_t *p;
        size_t n;
        uint64_t v;
        if ((f == 1 || f == 2) && w == MESH_PB_BYTES) {
            if (!mesh_pb_bytes(&r, &p, &n)) goto bad;
            if (f == 1) {
                if (n >= sizeof out->message) {
                    n = sizeof out->message - 1;
                    while (n && (p[n] & 0xC0u) == 0x80u) n--;   /* never mid-character */
                }
                memcpy(out->message, p, n);
                out->message[n] = '\0';
                mesh_text_sanitize(out->message);
            } else {
                if (!parse_channel(p, n, &out->channel)) goto bad;
                out->has_channel = true;
            }
        } else if (f >= 3 && f <= 5 && w == MESH_PB_VARINT) {
            if (!mesh_pb_varint(&r, &v) || v > UINT32_MAX) goto bad;
            if (f == 3) out->region = (uint32_t)v;
            else if (f == 4) { out->preset = (uint32_t)v; out->has_preset = true; }
            else out->slot = (uint32_t)v;
        } else if (!mesh_pb_skip(&r, w)) {
            goto bad;
        }
    }
    if (mesh_pb_ok(&r)) return true;
bad:
    memset(out, 0, sizeof *out);
    return false;
}

/* The same channel: the name it hashes under and the key it decrypts with.
 * Same name, different key is a different mesh. */
static bool same_channel(const mesh_channel_t *a, const char *a_fallback,
                         const mesh_channel_t *b, const char *b_fallback)
{
    const char *na = a->name[0] ? a->name : a_fallback;
    const char *nb = b->name[0] ? b->name : b_fallback;
    return na && nb && strcmp(na, nb) == 0 && a->use_aead == b->use_aead && a->psk_len == b->psk_len &&
           memcmp(a->psk, b->psk, a->psk_len) == 0;
}

void mesh_beacon_plan(const mesh_beacon_t *b, const mesh_config_t *cfg,
                      mesh_beacon_plan_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof *out);
    out->option = MESH_BEACON_UNSUPPORTED;
    if (b == NULL || cfg == NULL) return;

    const uint8_t our_region = cfg->region ? cfg->region : MESH_REGION_EU_868;
    const uint32_t our_bw = mesh_config_bandwidth_hz(cfg);
    const uint8_t our_sf = mesh_config_spread_factor(cfg), our_cr = mesh_config_coding_rate(cfg);
    const char *our_name = cfg->use_preset ? cfg->preset : "Custom";
    out->our_modem = cfg->community_profile[0] ? cfg->community_profile : our_name;
    out->our_freq_hz = mesh_config_frequency_hz(cfg);
    if (!b->has_channel) { out->option = MESH_BEACON_TEXT_ONLY; return; }

    const uint8_t region = b->region ? (uint8_t)b->region : our_region;
    const mesh_region_t *r = mesh_region_by_code(region);
    out->region = region;
    if (r == NULL) return;

    /* No preset offered: the offer rides the modem it was heard on, which is
     * ours -- the Android and iOS reading of an absent field. */
    uint32_t bw;
    uint8_t sf, cr;
    const char *hash_name;
    if (b->has_preset || cfg->use_preset) {
        const mesh_preset_t *p = b->has_preset
            ? mesh_preset_by_name(mesh_url_preset_name(b->preset))
            : mesh_preset_by_name(cfg->preset);
        if (p == NULL || !mesh_region_preset_allowed(region, p)) return;
        bw = mesh_preset_bandwidth_for_region(p, region);
        sf = p->spread_factor;
        cr = p->coding_rate;
        hash_name = p->name;
        out->modem = p->name;
    } else {
        bw = our_bw; sf = our_sf; cr = our_cr;
        hash_name = "Custom";
        out->modem = out->our_modem;
    }
    const uint32_t count = mesh_region_slot_count(region, bw);
    if (count == 0) return;
    uint8_t slot;
    if (b->slot >= 1 && b->slot <= count) {
        slot = (uint8_t)b->slot;
        out->slot = slot;
    } else if (r->default_slot) {
        slot = r->default_slot;
    } else {
        /* Derived the way any node on that channel derives it. Our own pin
         * describes where WE sit, never where they do. */
        const char *name = b->channel.name[0] ? b->channel.name : hash_name;
        slot = (uint8_t)(mesh_preset_name_hash(name) % count + 1u);
    }
    out->freq_hz = mesh_region_freq_hz(region, bw, slot);
    if (out->freq_hz == 0 || !mesh_region_channel_fits(region, bw, out->freq_hz)) {
        out->freq_hz = 0;
        return;
    }

    if (region != our_region || out->freq_hz != out->our_freq_hz ||
        bw != our_bw || sf != our_sf || cr != our_cr) {
        out->option = MESH_BEACON_SWITCH;
        return;
    }
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (cfg->channels[i].enabled &&
            same_channel(&cfg->channels[i], our_name, &b->channel, hash_name)) {
            out->option = MESH_BEACON_JOINED;
            return;
        }
    }
    out->option = MESH_BEACON_ADD;
}

bool mesh_beacon_join(const mesh_beacon_t *b, const mesh_beacon_plan_t *plan,
                      mesh_config_t *cfg)
{
    if (b == NULL || plan == NULL || cfg == NULL || !b->has_channel) return false;
    if (plan->option != MESH_BEACON_ADD && plan->option != MESH_BEACON_SWITCH) return false;

    mesh_url_t *u = &s_beacon_join_url;
    mesh_config_t *next = &s_beacon_join_next;
    memset(u, 0, sizeof *u);
    u->channels[0] = b->channel;
    u->channels[0].preset_name = NULL; /* reprepared against the radio it lands on */
    u->channels[0].enabled = true;
    u->channel_count = 1;
    if (plan->option == MESH_BEACON_ADD) {
        u->add_only = true;
    } else {
        u->add_only = false;
        u->has_lora = true;
        u->region = plan->region;
        if (b->has_preset) {
            u->use_preset = true;
            u->modem_preset = b->preset;
        } else if (cfg->use_preset) {
            const mesh_preset_t *p = mesh_preset_by_name(cfg->preset);
            if (p == NULL || p->modem_enum < 0) return false;
            u->use_preset = true;
            u->modem_preset = (uint32_t)p->modem_enum;
        } else {                       /* riding our custom modem */
            u->bandwidth_code = bandwidth_code_of(mesh_config_bandwidth_hz(cfg));
            u->spread_factor = mesh_config_spread_factor(cfg);
            u->coding_rate = mesh_config_coding_rate(cfg);
        }
        u->slot = plan->slot;           /* 0: derived, as the plan derived it */
    }
    *next = *cfg;
    int placed = 0;
    if (!mesh_url_join(u, next, &placed) || placed != 1) return false;
    if (plan->option == MESH_BEACON_SWITCH) {
        next->position_enabled = false;
        for (unsigned i = 0; i < MESH_CHANNEL_SLOTS; i++) next->channels[i].position_precision = 0;
    }
    *cfg = *next;
    return true;
}
