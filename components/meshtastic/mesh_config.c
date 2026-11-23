#include "mesh_config.h"
#include "mesh_utf8.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "mesh_presets.h"

/* Big enough for 32 channels with 32-byte keys and every scalar, with room
 * to grow. The store is 6 MB; this is not the thing to economise on. */
#define CONFIG_TEXT_MAX 6144

const uint32_t mesh_telemetry_intervals_s[MESH_TELEMETRY_INTERVAL_COUNT] = {
    900,
    1800,
    3600,
    7200,
    14400,
    21600,
    43200,
    86400,
};

bool mesh_telemetry_interval_valid(uint32_t seconds)
{
    for (size_t i = 0; i < MESH_TELEMETRY_INTERVAL_COUNT; i++) {
        if (mesh_telemetry_intervals_s[i] == seconds) {
            return true;
        }
    }
    return false;
}

const uint32_t mesh_beacon_intervals_s[MESH_BEACON_INTERVAL_COUNT] = {
    3600,
    10800,
    21600,
    43200,
    86400,
    172800,
    259200,
};

bool mesh_beacon_interval_valid(uint32_t seconds)
{
    for (size_t i = 0; i < MESH_BEACON_INTERVAL_COUNT; i++) {
        if (mesh_beacon_intervals_s[i] == seconds) {
            return true;
        }
    }
    return false;
}

/* ---------------------------------------------------------------- base64 -- */
/*
 * Local rather than shared with components/dirfmt, whose decoder works in place
 * on a C string and therefore cannot carry a PSK: key bytes contain 0x00 and a
 * NUL-terminated result would truncate at the first one.
 */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_encode(const uint8_t *in, size_t n, char *out, size_t cap)
{
    const size_t need = ((n + 2) / 3) * 4;
    if (need + 1 > cap) {
        return 0;
    }

    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t a = in[i];
        const uint32_t b = (i + 1 < n) ? in[i + 1] : 0;
        const uint32_t c = (i + 2 < n) ? in[i + 2] : 0;
        const uint32_t v = (a << 16) | (b << 8) | c;
        out[o++] = B64[(v >> 18) & 0x3F];
        out[o++] = B64[(v >> 12) & 0x3F];
        out[o++] = (i + 1 < n) ? B64[(v >> 6) & 0x3F] : '=';
        out[o++] = (i + 2 < n) ? B64[v & 0x3F] : '=';
    }
    out[o] = '\0';
    return o;
}

static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

/* Returns the byte count, or -1 if the text is not base64. Padding is optional
 * on input: "AQ" and "AQ==" both give one byte, because both turn up in the
 * wild and rejecting the first would reject a config somebody pasted. */
static int b64_decode(const char *s, uint8_t *out, size_t cap)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;

    for (; *s; s++) {
        if (*s == '=' || *s == ' ' || *s == '\t') {
            continue;
        }
        const int v = b64_value(*s);
        if (v < 0) {
            return -1;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o >= cap) {
                return -1;
            }
            out[o++] = (uint8_t)((acc >> bits) & 0xFF);
        }
    }
    return (int)o;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int mesh_config_psk_parse(const char *text, uint8_t out[MESH_KEY_MAX])
{
    if (!text || !out) {
        return -1;
    }
    while (isspace((unsigned char)*text)) {
        text++;
    }
    size_t len = strlen(text);
    while (len && isspace((unsigned char)text[len - 1])) {
        len--;
    }
    bool hex = len >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    if (hex) {
        text += 2;
        len -= 2;
    } else if (len >= 7 && !strncmp(text, "base64:", 7)) {
        text += 7;
        len -= 7;
    } else if (len == 32 || len == 64) {
        hex = true;
        for (size_t i = 0; i < len; i++) {
            if (hex_value(text[i]) < 0) {
                hex = false;
            }
        }
    }
    uint8_t key[MESH_KEY_MAX];
    if (hex) {
        if (len != 2 && len != 32 && len != 64) {
            return -1;
        }
        for (size_t i = 0; i < len; i += 2) {
            const int a = hex_value(text[i]);
            const int b = hex_value(text[i + 1]);
            if (a < 0 || b < 0) {
                return -1;
            }
            key[i / 2] = (uint8_t)((a << 4) | b);
        }
        memcpy(out, key, len / 2);
        return (int)(len / 2);
    }
    if (!len || len > 44) {
        return -1;
    }
    char encoded[45];
    char canonical[45];
    memcpy(encoded, text, len);
    encoded[len] = '\0';
    const int count = b64_decode(encoded, key, sizeof key);
    if (count != 1 && count != 16 && count != 32) {
        return -1;
    }
    const size_t full = b64_encode(key, (size_t)count, canonical, sizeof canonical);
    size_t bare = full;
    while (bare && canonical[bare - 1] == '=') {
        bare--;
    }
    /* Compare to the canonical encoding: misplaced padding, ignored whitespace
     * and nonzero trailing bits must never silently change a pasted key. */
    if ((len != bare && len != full) || memcmp(encoded, canonical, len) != 0) {
        return -1;
    }
    memcpy(out, key, (size_t)count);
    return count;
}

size_t mesh_config_psk_format(const uint8_t *key, size_t size, char *out, size_t cap)
{
    if (!key || !out || (size != 1 && size != 16 && size != 32)) {
        return 0;
    }
    return b64_encode(key, size, out, cap);
}

/* ------------------------------------------------------------- identity -- */

uint32_t mesh_node_id(const uint8_t public_key[32])
{
    if (!public_key) {
        return 0;
    }
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < 32; i++) {
        crc ^= public_key[i];
        for (unsigned b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc ^ UINT32_MAX;
}

void mesh_config_defaults(mesh_config_t *cfg, uint32_t node_num)
{
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof *cfg);

    cfg->node_num = node_num;
    if (node_num != 0) {
        /* The names Meshtastic gives itself, from NodeDB::installDefaultOwner. */
        snprintf(cfg->long_name, sizeof cfg->long_name, "Meshtastic %04x", (unsigned)(node_num & 0xFFFF));
        snprintf(cfg->short_name, sizeof cfg->short_name, "%04x", (unsigned)(node_num & 0xFFFF));
    }

    /* This handheld is always CLIENT_MUTE; role is not configurable. */
    cfg->region = MESH_REGION_EU_868;
    snprintf(cfg->preset, sizeof cfg->preset, "%s", "LongFast");
    cfg->use_preset = true;
    cfg->slot = 0;                     /* derive from the channel name */
    cfg->override_freq_hz = 0;
    cfg->congestion_control = cfg->adaptive_hops = true;
    cfg->hop_limit = 3;                /* Meshtastic's default */

    /* Off, and never turned on as a side effect of anything else. */
    cfg->position_enabled = false;
    cfg->position_interval_s = 7200;        /* the real device's default */
    cfg->position_smart = true;             /* movement beats a timer */
    cfg->position_min_distance_m = 100;
    /* Thirty minutes, not five.
     *
     * The floor is what stops smart position turning a walk into a broadcast
     * every few hundred metres, and the community guide's number for a mobile
     * node is 1800 s. Their advice is to disable smart position outright; the
     * floor gets the same result — at most one position every half hour — while
     * keeping the part that is strictly better than a timer, which is that a
     * node sitting still says nothing at all. */
    cfg->position_min_interval_s = 1800;

    cfg->telemetry_enabled = false;
    cfg->telemetry_fields = MESH_TELEM_DEVICE;
    cfg->telemetry_interval_s = MESH_TELEMETRY_INTERVAL_DEFAULT;
    cfg->beacon_channel = MESH_BEACON_CHANNEL_NONE;
    cfg->beacon_interval_s = MESH_BEACON_INTERVAL_MIN;

    /* Channel 0: the public default. Empty name, PSK index 1 — which is the
     * published key, so this channel is readable by anyone. */
    cfg->channels[0].enabled = true;
    cfg->channels[0].name[0] = '\0';
    cfg->channels[0].preset_name = "LongFast";
    cfg->channels[0].psk[0] = 0x01;
    cfg->channels[0].psk_len = 1;
    mesh_config_reprepare(cfg);
}

bool mesh_config_adopt_identity(mesh_config_t *cfg, const uint8_t public_key[32])
{
    if (!cfg || !public_key) {
        return false;
    }
    const uint32_t n = mesh_node_id(public_key);
    if (n < 4 || n == MESH_NODE_BROADCAST) {
        return false;
    }
    const uint32_t previous = cfg->node_num;
    if (previous == n) {
        return true;
    }
    char old_long[40];
    char old_short[5];
    snprintf(old_long, sizeof old_long, "Meshtastic %04x", (unsigned)(previous & 0xffff));
    snprintf(old_short, sizeof old_short, "%04x", (unsigned)(previous & 0xffff));
    if (!cfg->long_name[0] || !strcmp(cfg->long_name, old_long)) {
        snprintf(cfg->long_name, sizeof cfg->long_name, "Meshtastic %04x", (unsigned)(n & 0xffff));
    }
    if (!cfg->short_name[0] || !strcmp(cfg->short_name, old_short)) {
        snprintf(cfg->short_name, sizeof cfg->short_name, "%04x", (unsigned)(n & 0xffff));
    }
    if (previous && !cfg->previous_node_num) {
        cfg->previous_node_num = previous;
    }
    cfg->node_num = n;
    return true;
}

void mesh_config_reprepare(mesh_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    /* An empty channel name resolves to Meshtastic's display name only when
     * use_preset is true. Custom modems hash as "Custom"; their visible
     * community profile is not a modem preset and must never be substituted. */
    const mesh_preset_t *pre = cfg->use_preset ? mesh_preset_by_name(cfg->preset) : NULL;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        cfg->channels[i].preset_name = pre ? pre->name : NULL;
        if (cfg->channels[i].enabled) {
            mesh_channel_prepare(&cfg->channels[i]);
        }
    }
}

const char *mesh_config_display_name(const mesh_config_t *cfg)
{
    if (cfg == NULL) {
        return "";
    }
    if (cfg->community_profile[0]) {
        const mesh_community_profile_t *profile = mesh_community_profile_by_name(cfg->community_profile);
        if (profile && (uint8_t)profile->region == cfg->region) {
            return profile->name;
        }
    }
    return cfg->preset[0] ? cfg->preset : "";
}

static const mesh_community_profile_t *active_community(const mesh_config_t *cfg)
{
    if (!cfg->community_profile[0]) {
        return NULL;
    }
    const mesh_community_profile_t *p = mesh_community_profile_by_name(cfg->community_profile);
    return p && (uint8_t)p->region == cfg->region ? p : NULL;
}

uint32_t mesh_config_profile_id(const mesh_config_t *cfg)
{
    if (cfg == NULL) {
        return 1;
    }
    char name[48];
    const mesh_community_profile_t *community = active_community(cfg);
    if (community) {
        snprintf(name, sizeof name, "%s", community->name);
    } else if (cfg->use_preset) {
        snprintf(name, sizeof name, "%s", cfg->preset);
    } else {
        snprintf(name, sizeof name, "Custom-%u-%u-%u", (unsigned)cfg->bandwidth_hz,
            (unsigned)cfg->spread_factor, (unsigned)cfg->coding_rate);
    }
    char key[96];
    snprintf(key, sizeof key, "%u|%s|%u|%u", (unsigned)(cfg->region ? cfg->region : MESH_REGION_EU_868), name,
        (unsigned)cfg->slot, (unsigned)cfg->override_freq_hz);
    const uint32_t h = mesh_preset_name_hash(key);
    return h ? h : 1u;
}

void mesh_config_profile_label(const mesh_config_t *cfg, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (cfg == NULL) {
        return;
    }
    const mesh_region_t *r = mesh_region_by_code(cfg->region ? cfg->region : MESH_REGION_EU_868);
    const char *name = mesh_config_display_name(cfg);
    if (!cfg->community_profile[0] && !cfg->use_preset) {
        name = "Custom";
    }
    snprintf(out, cap, "%s \302\267 %s", name, r ? r->name : "");
}

void mesh_config_default_primary(const mesh_config_t *cfg, mesh_channel_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->enabled = true;
    out->psk[0] = 0x01;
    out->psk_len = 1;
    const mesh_community_profile_t *community = cfg ? active_community(cfg) : NULL;
    if (community && community->primary_channel) {
        snprintf(out->name, sizeof out->name, "%s", community->primary_channel);
        out->psk[0] = community->primary_psk;
    }
}

bool mesh_channel_same(const mesh_channel_t *a, const mesh_channel_t *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a->enabled != b->enabled) {
        return false;
    }
    if (!a->enabled) {
        return true;
    }
    return strcmp(a->name, b->name) == 0 && a->use_aead == b->use_aead && a->psk_len == b->psk_len &&
           memcmp(a->psk, b->psk, a->psk_len) == 0;
}

uint32_t mesh_config_bandwidth_hz(const mesh_config_t *cfg)
{
    if (!cfg) {
        return 0;
    }
    if (!cfg->use_preset) {
        return cfg->bandwidth_hz;
    }
    const mesh_preset_t *p = mesh_preset_by_name(cfg->preset);
    return mesh_preset_bandwidth_for_region(p, cfg->region);
}

uint8_t mesh_config_spread_factor(const mesh_config_t *cfg)
{
    if (!cfg) {
        return 0;
    }
    if (!cfg->use_preset) {
        return cfg->spread_factor;
    }
    const mesh_preset_t *p = mesh_preset_by_name(cfg->preset);
    return p ? p->spread_factor : 0;
}

uint8_t mesh_config_coding_rate(const mesh_config_t *cfg)
{
    if (!cfg) {
        return 0;
    }
    if (!cfg->use_preset) {
        return cfg->coding_rate;
    }
    const mesh_preset_t *p = mesh_preset_by_name(cfg->preset);
    return p ? p->coding_rate : 0;
}

uint32_t mesh_config_frequency_hz(const mesh_config_t *cfg)
{
    if (!cfg) {
        return 0;
    }
    const uint8_t region = cfg->region ? cfg->region : MESH_REGION_EU_868;
    const uint32_t bw = mesh_config_bandwidth_hz(cfg);
    if (!bw) {
        return 0;
    }
    if (cfg->use_preset && !mesh_region_preset_allowed(region, mesh_preset_by_name(cfg->preset))) {
        return 0;
    }
    if (!cfg->use_preset &&
        (cfg->spread_factor < 5 || cfg->spread_factor > 12 || cfg->coding_rate < 5 || cfg->coding_rate > 8)) {
        return 0;
    }
    if (cfg->override_freq_hz) {
        if (!mesh_region_channel_fits(region, bw, cfg->override_freq_hz)) {
            return 0;
        }
        return cfg->override_freq_hz;
    }
    const mesh_region_t *r = mesh_region_by_code(region);
    const uint32_t count = mesh_region_slot_count(region, bw);
    if (!r || !count) {
        return 0;
    }
    uint8_t slot = cfg->slot;
    if (!slot) {
        if (r->default_slot) {
            slot = r->default_slot;
        } else {
            const char *fallback_name = cfg->use_preset ? cfg->preset : "Custom";
            const char *name = cfg->channels[0].name[0] ? cfg->channels[0].name : fallback_name;
            slot = (uint8_t)(mesh_preset_name_hash(name) % count + 1u);
        }
    }
    const uint32_t frequency = mesh_region_freq_hz(region, bw, slot);
    return mesh_region_channel_fits(region, bw, frequency) ? frequency : 0;
}

bool mesh_config_apply_community(mesh_config_t *cfg, const char *name)
{
    if (!cfg || !name) {
        return false;
    }
    const mesh_community_profile_t *p = mesh_community_profile_by_name(name);
    if (!p) {
        return false;
    }
    const mesh_preset_t *modem = mesh_preset_by_name(p->modem_preset);
    if (!modem) {
        return false;
    }

    mesh_config_t next = *cfg;
    next.region = (uint8_t)p->region;
    snprintf(next.preset, sizeof next.preset, "%s", modem->name);
    snprintf(next.community_profile, sizeof next.community_profile, "%s", p->name);
    next.use_preset = p->use_preset;
    next.bandwidth_hz = p->bandwidth_hz;
    next.spread_factor = p->spread_factor;
    next.coding_rate = p->coding_rate;
    next.slot = p->slot;
    next.override_freq_hz = p->override_freq_hz;
    if (!p->override_freq_hz && cfg->override_freq_hz && cfg->region == (uint8_t)p->region) {
        const uint32_t profile_bw =
            p->use_preset ? mesh_preset_bandwidth_for_region(modem, (uint8_t)p->region) : p->bandwidth_hz;
        if (mesh_region_channel_fits((uint8_t)p->region, profile_bw, cfg->override_freq_hz)) {
            next.override_freq_hz = cfg->override_freq_hz;
        }
    }
    if (p->hop_limit) {
        next.hop_limit = p->hop_limit;
    }
    if (p->primary_channel) {
        mesh_channel_t *primary = &next.channels[0];
        const uint8_t position_bits =
            primary->enabled && !primary->use_aead &&
                    !strcmp(mesh_channel_effective_name(primary), p->primary_channel) &&
                    primary->psk_len == 1 && primary->psk[0] == p->primary_psk
                ? primary->position_precision
                : 0;
        memset(primary, 0, sizeof *primary);
        primary->position_precision = position_bits;
        primary->enabled = true;
        snprintf(primary->name, sizeof primary->name, "%s", p->primary_channel);
        primary->psk[0] = p->primary_psk;
        primary->psk_len = 1;
    }
    mesh_config_reprepare(&next);
    if (!mesh_config_frequency_hz(&next)) {
        return false;
    }
    *cfg = next;
    return true;
}

/* ------------------------------------------------------------- parsing --- */

void mesh_config_set_status(mesh_config_t *cfg, const char *text)
{
    if (cfg == NULL) {
        return;
    }
    char *d = cfg->status;
    d[0] = '\0';
    if (text == NULL) {
        return;
    }
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    size_t n = strlen(text);
    if (n >= MESH_STATUS_MAX) {
        /* Never inside a character: an emoji cut in half is not 80 bytes of
         * status, it is 78 and a replacement glyph on somebody else's screen. */
        n = MESH_STATUS_MAX - 1;
        while (n && ((unsigned char)text[n] & 0xC0u) == 0x80u) {
            n--;
        }
    }
    memcpy(d, text, n);
    d[n] = '\0';
    mesh_text_sanitize(d);          /* one line in the file, one on the air */
    while (n && d[n - 1] == ' ') {
        d[--n] = '\0';
    }
}

static void trim(char *s)
{
    char *p = s;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) {
        s[--n] = '\0';
    }
}

static bool key_is(const char *key, const char *want)
{
    return strcmp(key, want) == 0;
}

/* "ch3.psk" -> index 3, tail "psk". Returns -1 if the key is not a channel. */
static int channel_key(const char *key, const char **tail)
{
    if (strncmp(key, "ch", 2) != 0) {
        return -1;
    }
    const char *p = key + 2;
    if (*p < '0' || *p > '9') {
        return -1;
    }
    unsigned idx = 0;
    do {
        const unsigned digit = (unsigned)(*p - '0');
        if (idx > (MESH_CHANNEL_SLOTS - 1u - digit) / 10u) {
            return -1;
        }
        idx = idx * 10u + digit;
        p++;
    } while (*p >= '0' && *p <= '9');
    if (*p != '.' || idx >= MESH_CHANNEL_SLOTS) {
        return -1;
    }
    *tail = p + 1;
    return (int)idx;
}

/* The private key travels as 64 hex characters. Base64 like the PSKs would have
 * been consistent, but a key is not something anybody retypes and hex is the
 * form every other tool prints one in when something has gone wrong. */
static void hex_out(char *out, const uint8_t *in, size_t n)
{
    static const char D[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = D[in[i] >> 4];
        out[i * 2 + 1] = D[in[i] & 15];
    }
    out[n * 2] = '\0';
}

static bool hex_in(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int hi = -1;
        int lo = -1;
        const char a = s[i * 2];
        const char b = s[i * 2 + 1];
        if (a >= '0' && a <= '9') {
            hi = a - '0';
        } else if (a >= 'a' && a <= 'f') {
            hi = a - 'a' + 10;
        } else if (a >= 'A' && a <= 'F') {
            hi = a - 'A' + 10;
        }
        if (b >= '0' && b <= '9') {
            lo = b - '0';
        } else if (b >= 'a' && b <= 'f') {
            lo = b - 'a' + 10;
        } else if (b >= 'A' && b <= 'F') {
            lo = b - 'A' + 10;
        }
        /* A short or malformed key is refused WHOLE. Half a key is not a key,
         * and accepting one means adopting an identity nobody can decrypt to. */
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

typedef struct {
    int bad;
    bool region_seen;
    bool beacon_bad;
    uint8_t primary_precision;
    bool primary_position_seen;
} cfg_parse_t;
static bool flag_on(const char *val)
{
    return key_is(val, "true") || key_is(val, "on") || key_is(val, "1");
}
/* A plain decimal, nothing after it. */
static bool decimal_value(const char *val, unsigned long *value)
{
    char *end;
    *value = strtoul(val, &end, 10);
    return isdigit((unsigned char)val[0]) && !*end;
}
static void channel_line(mesh_config_t *cfg, int ch, const char *tail, const char *val, cfg_parse_t *st)
{
    mesh_channel_t *c = &cfg->channels[ch];
    unsigned long bits;
    if (key_is(tail, "name")) {
        snprintf(c->name, sizeof c->name, "%s", val);
        c->enabled = true;
    } else if (key_is(tail, "psk")) {
        const int n = b64_decode(val, c->psk, sizeof c->psk);
        if (n < 0) {
            st->bad++;
            return;
        }
        c->psk_len = (size_t)n;
        c->enabled = true;
    } else if (key_is(tail, "pos_bits")) {
        c->position_precision = 0;
        if (ch == 0) {
            st->primary_position_seen = true;
        }
        if (!decimal_value(val, &bits) || bits > 32) {
            st->bad++;
        } else {
            c->position_precision = (uint8_t)bits;
        }
    } else if (key_is(tail, "aead")) {
        c->use_aead = flag_on(val);
    } else if (key_is(tail, "off")) {
        c->enabled = false;
    }
    /* Any other channel key is from a later version. Not an error. */
}
static bool identity_line(mesh_config_t *cfg, const char *key, const char *val)
{
    if (key_is(key, "node")) {
        cfg->node_num = (uint32_t)strtoul(val, NULL, 0);
    } else if (key_is(key, "previous_node")) {
        cfg->previous_node_num = (uint32_t)strtoul(val, NULL, 0);
    } else if (key_is(key, "signatures")) {
        if (!strcmp(val, "0")) {
            cfg->signature_policy = 0;
        } else {
            cfg->signature_policy = !strcmp(val, "1") ? 1 : 2;
        }
    } else if (key_is(key, "pkc_key")) {
        cfg->has_pkc_key = hex_in(val, cfg->pkc_private, 32);
    } else if (key_is(key, "long")) {
        mesh_utf8_copy(cfg->long_name, sizeof cfg->long_name, val);
    } else if (key_is(key, "short")) {
        mesh_utf8_copy(cfg->short_name, sizeof cfg->short_name, val);
    } else if (key_is(key, "status")) {
        mesh_config_set_status(cfg, val);
    } else {
        return false;
    }
    return true;
}
/* "tx" was a power setting the radio never applied; the service always
 * transmits at the fitted PA's ceiling. An old file's line is ignored like
 * any other unknown key. */
static bool radio_line(mesh_config_t *cfg, const char *key, const char *val, cfg_parse_t *st)
{
    if (key_is(key, "region")) {
        cfg->region = (uint8_t)strtoul(val, NULL, 10);
        st->region_seen = true;
    } else if (key_is(key, "preset")) {
        snprintf(cfg->preset, sizeof cfg->preset, "%s", val);
    } else if (key_is(key, "community")) {
        snprintf(cfg->community_profile, sizeof cfg->community_profile, "%s", val);
    } else if (key_is(key, "use_preset")) {
        cfg->use_preset = flag_on(val);
    } else if (key_is(key, "bw_hz")) {
        cfg->bandwidth_hz = (uint32_t)strtoul(val, NULL, 10);
    } else if (key_is(key, "sf")) {
        cfg->spread_factor = (uint8_t)strtoul(val, NULL, 10);
    } else if (key_is(key, "cr")) {
        cfg->coding_rate = (uint8_t)strtoul(val, NULL, 10);
    } else if (key_is(key, "slot")) {
        cfg->slot = (uint8_t)strtoul(val, NULL, 10);
    } else if (key_is(key, "freq_hz")) {
        cfg->override_freq_hz = (uint32_t)strtoul(val, NULL, 10);
    } else if (key_is(key, "congestion_control")) {
        cfg->congestion_control = key_is(val, "on");
    } else if (key_is(key, "adaptive_hops")) {
        cfg->adaptive_hops = key_is(val, "on");
    } else if (key_is(key, "hops")) {
        cfg->hop_limit = (uint8_t)strtoul(val, NULL, 10);
    } else {
        return false;
    }
    return true;
}
static bool position_line(mesh_config_t *cfg, const char *key, const char *val, cfg_parse_t *st)
{
    unsigned long bits;
    if (key_is(key, "pos")) {
        cfg->position_enabled = key_is(val, "on");
    } else if (key_is(key, "pos_bits")) {
        bool valid = decimal_value(val, &bits) && bits <= 32;
        st->primary_precision = valid ? (uint8_t)bits : 0;
        st->bad += !valid;
    } else if (key_is(key, "pos_every")) {
        cfg->position_interval_s = (uint16_t)strtoul(val, NULL, 10);
    } else if (key_is(key, "pos_smart")) {
        cfg->position_smart = key_is(val, "on");
    } else if (key_is(key, "pos_move")) {
        cfg->position_min_distance_m = (uint16_t)strtoul(val, NULL, 10);
    } else if (key_is(key, "pos_floor")) {
        cfg->position_min_interval_s = (uint16_t)strtoul(val, NULL, 10);
    } else {
        return false;
    }
    return true;
}
static void beacon_number(mesh_config_t *cfg, bool interval, const char *val, cfg_parse_t *st)
{
    unsigned long value;
    if (!decimal_value(val, &value) || value > UINT32_MAX ||
        (interval ? !mesh_beacon_interval_valid((uint32_t)value)
                  : (value >= MESH_CHANNEL_SLOTS && value != MESH_BEACON_CHANNEL_NONE))) {
        st->bad++;
        st->beacon_bad = true;
        cfg->beacon_enabled = false;
        cfg->beacon_channel = MESH_BEACON_CHANNEL_NONE;
    } else if (interval) {
        cfg->beacon_interval_s = (uint32_t)value;
    } else {
        cfg->beacon_channel = (uint8_t)value;
    }
}
static void telemetry_number(mesh_config_t *cfg, bool interval, const char *val, cfg_parse_t *st)
{
    unsigned long value;
    if (!decimal_value(val, &value) || value > UINT32_MAX ||
        (interval ? !mesh_telemetry_interval_valid((uint32_t)value) : value > MESH_TELEM_ALL)) {
        st->bad++;
        if (!interval) {
            cfg->telemetry_fields = 0; /* Invalid selection must not publish defaults. */
        }
    } else if (interval) {
        cfg->telemetry_interval_s = (uint32_t)value;
    } else {
        cfg->telemetry_fields = (uint8_t)value;
    }
}
static void broadcast_line(mesh_config_t *cfg, const char *key, const char *val, cfg_parse_t *st)
{
    if (key_is(key, "beacon")) {
        cfg->beacon_enabled = key_is(val, "on");
    } else if (key_is(key, "beacon_message")) {
        mesh_utf8_copy(cfg->beacon_message, sizeof cfg->beacon_message, val);
    } else if (key_is(key, "beacon_binding")) {
        if (!hex_in(val, cfg->beacon_binding, sizeof cfg->beacon_binding)) {
            memset(cfg->beacon_binding, 0, sizeof cfg->beacon_binding);
            st->bad++;
            st->beacon_bad = true;
        }
    } else if (key_is(key, "beacon_every") || key_is(key, "beacon_channel")) {
        beacon_number(cfg, key_is(key, "beacon_every"), val, st);
    } else if (key_is(key, "telemetry")) {
        cfg->telemetry_enabled = key_is(val, "on");
    } else if (key_is(key, "telemetry_every") || key_is(key, "telemetry_fields")) {
        telemetry_number(cfg, key_is(key, "telemetry_every"), val, st);
    }
    /* else: a key from a later version. Ignored on purpose. */
}
static void config_line(mesh_config_t *cfg, char *line, cfg_parse_t *st)
{
    char *eq = strchr(line, '=');
    if (eq == NULL) {
        st->bad++;
        return;
    }
    *eq = '\0';
    char *key = line;
    char *val = eq + 1;
    trim(key);
    trim(val);
    if (key[0] == '\0') {
        st->bad++;
        return;
    }
    const char *tail;
    const int ch = channel_key(key, &tail);
    if (ch >= 0) {
        channel_line(cfg, ch, tail, val, st);
    } else if (!identity_line(cfg, key, val) && !radio_line(cfg, key, val, st) &&
               !position_line(cfg, key, val, st)) {
        broadcast_line(cfg, key, val, st);
    }
}
/* What the whole file implies once every line is read. */
static void config_settle(mesh_config_t *cfg, const cfg_parse_t *st)
{
    /* Files written before region persistence were EU_868. This migration only
     * fills the missing region; the channel list, keys and explicit frequency
     * remain byte-for-byte as parsed. */
    if (!st->region_seen) {
        cfg->region = MESH_REGION_EU_868;
    }
    if (strcmp(cfg->preset, "SFNarrow") == 0) {
        snprintf(cfg->community_profile, sizeof cfg->community_profile, "%s", "SFNarrow");
        snprintf(cfg->preset, sizeof cfg->preset, "%s", "LongFast");
        cfg->use_preset = false;
        cfg->bandwidth_hz = 62500;
        cfg->spread_factor = 7;
        cfg->coding_rate = 5;
        if (!cfg->slot) {
            cfg->slot = 4;
        }
    } else if (strcmp(cfg->preset, "LongModerate") == 0) {
        /* Older experimental builds wrote the enum's long name instead of
         * Meshtastic's display name, which participates in channel hashing. */
        snprintf(cfg->preset, sizeof cfg->preset, "%s", "LongMod");
    }
    /* A device-wide file authorizes only its primary channel, and only when
     * sharing was on. Explicit channel settings always take precedence. */
    if (!st->primary_position_seen && cfg->position_enabled) {
        cfg->channels[0].position_precision = st->primary_precision;
    }
    if (cfg->hop_limit > MESH_HOP_MAX) {
        cfg->hop_limit = MESH_HOP_MAX;
    }
    if (st->beacon_bad || cfg->beacon_channel >= MESH_CHANNEL_SLOTS ||
        !cfg->channels[cfg->beacon_channel].enabled) {
        cfg->beacon_enabled = false;
    }
}
bool mesh_config_parse(const char *text, mesh_config_t *cfg, int *bad_lines)
{
    if (text == NULL || cfg == NULL) {
        return false;
    }

    /* Start from the defaults so a config missing a key gets a sane value
     * rather than a zero, and so an empty file is a working configuration. */
    mesh_config_defaults(cfg, 0);
    cfg_parse_t st = {0};

    const char *p = text;
    while (*p) {
        char line[256];
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len >= sizeof line) {
            len = sizeof line - 1;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? nl + 1 : p + strlen(p);

        trim(line);
        if (line[0] != '\0' && line[0] != '#') {
            config_line(cfg, line, &st);
        }
    }
    config_settle(cfg, &st);
    mesh_config_reprepare(cfg);

    if (bad_lines) {
        *bad_lines = st.bad;
    }
    return true;
}

size_t mesh_config_format(const mesh_config_t *cfg, char *out, size_t cap)
{
    if (cfg == NULL || out == NULL || cap == 0) {
        return 0;
    }

    char b64[64];
    int n = snprintf(out, cap,
        "# Aether Meshtastic configuration.\n"
        "# Data lives on the microSD; this is the part that must survive it.\n"
        "node = %u\nprevious_node = %u\nsignatures = %u\n"
        "long = %s\n"
        "short = %s\n"
        "region = %u\n"
        "preset = %s\n"
        "community = %s\n"
        "use_preset = %s\n"
        "bw_hz = %u\n"
        "sf = %u\n"
        "cr = %u\n"
        "slot = %u\n"
        "freq_hz = %u\n"
        "hops = %u\ncongestion_control = %s\nadaptive_hops = %s\n"
        "pos = %s\n"
        "pos_every = %u\n"
        "pos_smart = %s\n"
        "pos_move = %u\n"
        "pos_floor = %u\n"
        "telemetry = %s\ntelemetry_every = %u\ntelemetry_fields = %u\n",
        (unsigned)cfg->node_num, (unsigned)cfg->previous_node_num, (unsigned)cfg->signature_policy,
        cfg->long_name, cfg->short_name, (unsigned)cfg->region, cfg->preset, cfg->community_profile,
        cfg->use_preset ? "true" : "false", (unsigned)cfg->bandwidth_hz, (unsigned)cfg->spread_factor,
        (unsigned)cfg->coding_rate, (unsigned)cfg->slot, (unsigned)cfg->override_freq_hz,
        (unsigned)cfg->hop_limit, cfg->congestion_control ? "on" : "off", cfg->adaptive_hops ? "on" : "off",
        cfg->position_enabled ? "on" : "off", (unsigned)cfg->position_interval_s,
        cfg->position_smart ? "on" : "off", (unsigned)cfg->position_min_distance_m,
        (unsigned)cfg->position_min_interval_s, cfg->telemetry_enabled ? "on" : "off",
        (unsigned)cfg->telemetry_interval_s, (unsigned)(cfg->telemetry_fields & MESH_TELEM_ALL));

    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    size_t used = (size_t)n;

    char binding[65];
    hex_out(binding, cfg->beacon_binding, sizeof cfg->beacon_binding);
    char beacon_message[MESH_BEACON_TX_MESSAGE_MAX];
    mesh_utf8_copy(beacon_message, sizeof beacon_message, cfg->beacon_message);
    n = snprintf(out + used, cap - used,
        "beacon = %s\nbeacon_every = %u\nbeacon_channel = %u\nbeacon_binding = %s\nbeacon_message = %s\n",
        cfg->beacon_enabled ? "on" : "off", (unsigned)cfg->beacon_interval_s, (unsigned)cfg->beacon_channel,
        binding, beacon_message);
    if (n < 0 || (size_t)n >= cap - used) {
        return 0;
    }
    used += (size_t)n;

    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        const mesh_channel_t *c = &cfg->channels[i];
        if (!c->enabled) {
            continue;
        }
        if (b64_encode(c->psk, c->psk_len, b64, sizeof b64) == 0 && c->psk_len > 0) {
            return 0;                          /* a key we cannot write down */
        }
        n = snprintf(out + used, cap - used,
            "ch%d.name = %s\nch%d.psk = %s\nch%d.aead = %s\nch%d.pos_bits = %u\n", i, c->name, i,
            c->psk_len ? b64 : "", i, c->use_aead ? "true" : "false", i, (unsigned)c->position_precision);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;   /* never truncate */
        }
        used += (size_t)n;
    }

    /* Only when there is one: an absent key is an empty status, and a file
     * written before the key existed loads the same way. */
    if (cfg->status[0]) {
        n = snprintf(out + used, cap - used, "status = %s\n", cfg->status);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
    }

    /* Last, and only when there is one. A config written before this existed
     * has no key line and must still load — which it does, because an unknown
     * key is ignored and a missing one leaves has_pkc_key false. */
    if (cfg->has_pkc_key) {
        char hex[65];
        hex_out(hex, cfg->pkc_private, 32);
        n = snprintf(out + used, cap - used, "pkc_key = %s\n", hex);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
    }
    return used;
}

/* ---------------------------------------------------------------- files -- */

#ifndef MESH_CONFIG_NO_STORE
#include "os_store.h"
#include "mesh_msgs.h"
#include "mesh_profiles.h"
#include "mesh_beacon.h"

bool mesh_config_load(mesh_config_t *cfg)
{
    if (cfg == NULL) {
        return false;
    }

    /* A device with no config file yet is not an error — it is a new device,
     * and it gets the defaults. */
    mesh_config_defaults(cfg, 0);
    if (!os_store_ready()) {
        return false;
    }

    char *text = malloc(CONFIG_TEXT_MAX);
    if (!text) {
        return false;
    }
    const int n = os_store_read(MESH_CONFIG_PATH, text, CONFIG_TEXT_MAX - 1);
    if (n <= 0) {
        free(text);
        return false;
    }
    text[n] = '\0';

    const bool ok = mesh_config_parse(text, cfg, NULL);
    free(text);
    if (ok) {
        mesh_msgs_set_profile(mesh_config_profile_id(cfg));
    }
    return ok;
}

static bool mesh_config_save_impl(mesh_config_t *cfg, bool selected_channels)
{
    if (cfg == NULL || !os_store_ready()) {
        return false;
    }

    /* In PSRAM rather than on the caller's stack: a whole configuration is a
     * few kilobytes and this runs on the UI task. */
    mesh_config_t *before = calloc(1, sizeof *before);
    if (before == NULL) {
        return false;
    }
    if (mesh_config_load(before) &&
        (selected_channels || mesh_config_profile_id(before) != mesh_config_profile_id(cfg))) {
        const bool switched = selected_channels ? mesh_profiles_switch_selected(before, cfg)
                                                : mesh_profiles_switch(before, cfg);
        if (!switched) {
            free(before);
            return false;
        }
    }
    free(before);

    if (!mesh_beacon_authorized(cfg)) {
        cfg->beacon_enabled = false;
        memset(cfg->beacon_binding, 0, sizeof cfg->beacon_binding);
    }

    /* Full 32-channel configurations plus invitation metadata fit without
     * consuming several kilobytes of the caller's UI or supervisor stack. */
    char *text = malloc(CONFIG_TEXT_MAX);
    if (!text) {
        return false;
    }
    const size_t n = mesh_config_format(cfg, text, CONFIG_TEXT_MAX);
    if (n == 0) {
        free(text);
        return false;
    }

    const bool ok = os_store_write(MESH_CONFIG_PATH, text, n);
    free(text);
    if (ok) {
        mesh_msgs_set_profile(mesh_config_profile_id(cfg));
    }
    return ok;
}
bool mesh_config_save(mesh_config_t *cfg)
{
    return mesh_config_save_impl(cfg, false);
}
bool mesh_config_save_selected_channels(mesh_config_t *cfg)
{
    return mesh_config_save_impl(cfg, true);
}
#endif

uint8_t mesh_config_position_precision(const mesh_config_t *cfg, int channel)
{
    if (!cfg || !cfg->position_enabled || channel < 0 || channel >= MESH_CHANNEL_SLOTS) {
        return 0;
    }
    const mesh_channel_t *ch = &cfg->channels[channel];
    return mesh_channel_position_precision(ch, ch->position_precision);
}
int mesh_config_position_channel(const mesh_config_t *cfg)
{
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (mesh_config_position_precision(cfg, i)) {
            return i;
        }
    }
    return -1;
}
