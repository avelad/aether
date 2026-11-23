#include "mesh_nodedb.h"
#include "mesh_utf8.h"

#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <math.h>

static mesh_node_t s_nodes[MESH_NODES_MAX];
static int s_count;
static uint32_t s_revision;

uint32_t mesh_nodedb_revision(void)
{
    return s_revision;
}

void mesh_nodedb_clear(void)
{
    memset(s_nodes, 0, sizeof s_nodes);
    s_count = 0;
    s_revision++;
}

int mesh_nodedb_count(void)
{
    return s_count;
}

mesh_node_t *mesh_nodedb_at(int index)
{
    if (index < 0 || index >= s_count) {
        return NULL;
    }
    return &s_nodes[index];
}

mesh_node_t *mesh_nodedb_find(uint32_t num)
{
    for (int i = 0; i < s_count; i++) {
        if (s_nodes[i].num == num) {
            return &s_nodes[i];
        }
    }
    return NULL;
}

/* Where an entry belongs: favourites first, then most recently heard.
 *
 * Computed on insert rather than on read. A list that re-sorts itself while
 * somebody is scrolling moves the row out from under their thumb, and on a mesh
 * where a packet arrives every few seconds that would be constant.
 */
static bool sorts_before(const mesh_node_t *a, const mesh_node_t *b)
{
    if (a->favourite != b->favourite) {
        return a->favourite;
    }
    return a->last_heard_s > b->last_heard_s;
}

static void move_to_place(int from)
{
    mesh_node_t tmp = s_nodes[from];

    /* Up. */
    int i = from;
    while (i > 0 && sorts_before(&tmp, &s_nodes[i - 1])) {
        s_nodes[i] = s_nodes[i - 1];
        i--;
    }
    /* Down. */
    while (i < s_count - 1 && sorts_before(&s_nodes[i + 1], &tmp)) {
        s_nodes[i] = s_nodes[i + 1];
        i++;
    }
    s_nodes[i] = tmp;
}

/* The entry to throw away when the table is full.
 *
 * Never a favourite or a node with a saved direct chat. Losing one when the
 * mesh gets busy would discard the identity and key of somebody we talk to.
 * Returns -1 when everything is protected, in which case the new node is
 * simply not recorded -- which is honest, and rarer than filling the table with
 * strangers and losing the nodes somebody chose.
 */
static int victim(void)
{
    int worst = -1;
    for (int i = 0; i < s_count; i++) {
        if (s_nodes[i].favourite || s_nodes[i].has_chat) {
            continue;
        }
        if (worst < 0 || s_nodes[i].last_heard_s < s_nodes[worst].last_heard_s) {
            worst = i;
        }
    }
    return worst;
}

mesh_node_t *mesh_nodedb_heard(uint32_t num, uint32_t now_s, int16_t rssi, float snr, int hops)
{
    /* Node 0 and the broadcast address are not nodes. Letting either into the
     * list would put a permanent phantom at the top of it. */
    if (num == 0 || num == MESH_NODE_BROADCAST) {
        return NULL;
    }

    mesh_node_t *n = mesh_nodedb_find(num);
    bool newly_heard = false;

    if (n == NULL) {
        int slot;
        if (s_count < MESH_NODES_MAX) {
            slot = s_count++;
        } else {
            slot = victim();
            if (slot < 0) {
                return NULL;      /* all protected; keep them */
            }
        }
        memset(&s_nodes[slot], 0, sizeof s_nodes[slot]);
        s_nodes[slot].num = num;
        s_nodes[slot].hops = -1;
        n = &s_nodes[slot];
        newly_heard = true;
    }

    /* The app watches this revision. A new header-only node must appear while
     * the list is open; fresh link measurements matter too, but redrawing on
     * every packet would make a busy mesh constantly rebuild the list. */
    int new_hops;
    if (hops < 0) {
        new_hops = -1;
    } else if (hops > MESH_HOP_MAX) {
        new_hops = MESH_HOP_MAX;
    } else {
        new_hops = hops;
    }
    const bool display_changed = newly_heard || n->hops != new_hops ||
                                 abs((int)n->rssi_dbm - (int)rssi) >= 5 || fabsf(n->snr_db - snr) >= 2.0f ||
                                 (now_s >= n->last_heard_s && now_s - n->last_heard_s >= 30);

    n->last_heard_s = now_s;
    n->rssi_dbm = rssi;
    n->snr_db = snr;
    /* Two ends, and only one of them is obvious.
     *
     * Below: -1 means the sender did not tell us, and that has to survive.
     * Showing 0 would claim a direct neighbour, which is a stronger statement
     * than "we do not know" and is wrong for every relayed packet from old
     * firmware.
     *
     * Above: hop counts are three bits on the wire, so anything past 7 is a
     * caller's arithmetic gone wrong rather than a distant node. Clamping it is
     * not tidiness -- a bare (int8_t) cast turns 200 into -56, which would then
     * read as "unknown" and hide the bug. The lower guard alone is a no-op,
     * since (int8_t)(-1) is already -1. */
    int8_t hop_count;
    if (hops < 0) {
        hop_count = -1;
    } else {
        hop_count = (int8_t)((hops > MESH_HOP_MAX) ? MESH_HOP_MAX : hops);
    }
    n->hops = hop_count;

    move_to_place((int)(n - s_nodes));
    if (display_changed) {
        s_revision++;
    }
    /* The entry moved, so find it again rather than returning a stale pointer
     * into the array -- which is the sort of thing that works until the table
     * has two entries in it. */
    return mesh_nodedb_find(num);
}

int mesh_nodedb_prune(uint32_t now_s, uint32_t older_than_s)
{
    if (older_than_s == 0) {
        return 0;      /* "never forget" is a legal setting */
    }

    int removed = 0;
    int w = 0;
    for (int r = 0; r < s_count; r++) {
        const mesh_node_t *n = &s_nodes[r];

        bool stale = false;
        if (!n->favourite && !n->has_chat) {
            /* Only look backwards. A timestamp in the future means the clock
             * moved, not that the node is old, and treating it as age would
             * empty the whole list on one SNTP step. */
            if (now_s >= n->last_heard_s) {
                stale = (now_s - n->last_heard_s) > older_than_s;
            }
        }

        if (stale) {
            removed++;
            continue;
        }
        if (w != r) {
            s_nodes[w] = s_nodes[r];
        }
        w++;
    }

    /* The survivors kept their relative order, which was already the display
     * order, so nothing needs re-sorting. */
    for (int i = w; i < s_count; i++) {
        memset(&s_nodes[i], 0, sizeof s_nodes[i]);
    }
    s_count = w;
    if (removed) {
        s_revision++;
    }
    return removed;
}

/* Shared by the two setters below: find the node, or make room for it. A name
 * or a position arriving for somebody we have not heard from directly is still
 * worth keeping -- it came over the air, so they exist. */
static mesh_node_t *ensure(uint32_t num)
{
    if (num == 0 || num == MESH_NODE_BROADCAST) {
        return NULL;
    }
    mesh_node_t *n = mesh_nodedb_find(num);
    if (n != NULL) {
        return n;
    }

    int slot;
    if (s_count < MESH_NODES_MAX) {
        slot = s_count++;
    } else {
        slot = victim();
        if (slot < 0) {
            return NULL;
        }
    }
    memset(&s_nodes[slot], 0, sizeof s_nodes[slot]);
    s_nodes[slot].num = num;
    s_nodes[slot].hops = -1;
    return &s_nodes[slot];
}

bool mesh_nodedb_set_user(uint32_t num, const char *long_name, const char *short_name, uint32_t hw_model)
{
    mesh_node_t *n = ensure(num);
    if (n == NULL) {
        return false;
    }
    char before_long[MESH_LONG_NAME_MAX];
    char before_short[MESH_SHORT_NAME_MAX];
    char before_hw[sizeof n->hw_model];
    memcpy(before_long, n->long_name, sizeof before_long);
    memcpy(before_short, n->short_name, sizeof before_short);
    memcpy(before_hw, n->hw_model, sizeof before_hw);

    /* An empty name does not overwrite one we already have. Some firmwares send
     * a NodeInfo with only the short name filled in, and taking that literally
     * would blank a name that took a relay to reach us. */
    if (long_name != NULL && long_name[0] != '\0') {
        mesh_utf8_copy(n->long_name, sizeof n->long_name, long_name);
    }
    if (short_name != NULL && short_name[0] != '\0') {
        mesh_utf8_copy(n->short_name, sizeof n->short_name, short_name);
    }
    if (hw_model != 0) {
        snprintf(n->hw_model, sizeof n->hw_model, "%lu", (unsigned long)hw_model);
    }
    if (memcmp(before_long, n->long_name, sizeof before_long) != 0 ||
        memcmp(before_short, n->short_name, sizeof before_short) != 0 ||
        memcmp(before_hw, n->hw_model, sizeof before_hw) != 0) {
        s_revision++;
    }
    return true;
}

void mesh_nodedb_set_messageable(uint32_t num, bool present, bool unmessagable)
{
    mesh_node_t *n = ensure(num);
    if (!n) {
        return;
    }
    unmessagable = present && unmessagable;
    if (n->has_is_unmessagable != present || n->is_unmessagable != unmessagable) {
        n->has_is_unmessagable = present;
        n->is_unmessagable = unmessagable;
        s_revision++;
    }
}

bool mesh_nodedb_messageable(uint32_t num)
{
    const mesh_node_t *n = mesh_nodedb_find(num);
    return !n || !n->has_is_unmessagable || !n->is_unmessagable;
}

bool mesh_nodedb_set_role(uint32_t num, uint32_t role)
{
    if (role > 255) {
        return false;
    }
    mesh_node_t *n = ensure(num);
    if (n == NULL) {
        return false;
    }
    if (!n->has_role || n->role != role) {
        n->has_role = true;
        n->role = (uint8_t)role;
        s_revision++;
    }
    return true;
}

bool mesh_nodedb_set_position(uint32_t num, int32_t lat, int32_t lon, bool has_alt, int32_t alt_m)
{
    mesh_node_t *n = ensure(num);
    if (n == NULL) {
        return false;
    }

    const bool changed = !n->has_pos || n->lat != lat || n->lon != lon || (has_alt && n->altitude_m != alt_m);

    n->lat = lat;
    n->lon = lon;
    n->has_pos = true;
    if (has_alt) {
        n->altitude_m = alt_m;
    }
    if (changed) {
        s_revision++;
    }
    return true;
}

bool mesh_nodedb_set_metrics(uint32_t num, const mesh_device_metrics_t *metrics)
{
    if (!metrics) {
        return false;
    }
    mesh_node_t *n = ensure(num);
    if (!n) {
        return false;
    }
    if (metrics->has_battery) {
        n->has_battery = true;
        n->battery_pct = (uint8_t)(metrics->battery_level > 100 ? 101 : metrics->battery_level);
    }
    if (metrics->has_voltage && isfinite(metrics->voltage) && metrics->voltage >= 0) {
        n->voltage = metrics->voltage;
        n->has_voltage = true;
    }
    if (metrics->has_channel_utilization && isfinite(metrics->channel_utilization) &&
        metrics->channel_utilization >= 0 && metrics->channel_utilization <= 100) {
        n->channel_utilization = metrics->channel_utilization;
        n->has_channel_utilization = true;
    }
    if (metrics->has_air_util_tx && isfinite(metrics->air_util_tx) && metrics->air_util_tx >= 0 &&
        metrics->air_util_tx <= 100) {
        n->air_util_tx = metrics->air_util_tx;
        n->has_air_util_tx = true;
    }
    if (metrics->has_uptime) {
        n->uptime_seconds = metrics->uptime_seconds;
        n->has_uptime = true;
    }
    s_revision++;
    return true;
}

bool mesh_nodedb_set_power(uint32_t num, const mesh_power_metrics_t *metrics)
{
    if (!metrics) {
        return false;
    }
    mesh_node_t *n = ensure(num);
    if (!n) {
        return false;
    }
    if (metrics->has_voltage && isfinite(metrics->voltage) && metrics->voltage >= 0) {
        n->voltage = metrics->voltage;
        n->has_voltage = true;
    }
    if (metrics->has_current && isfinite(metrics->current_ma)) {
        n->current_ma = metrics->current_ma;
        n->has_current = true;
    }
    s_revision++;
    return true;
}

bool mesh_nodedb_set_environment(uint32_t num, const mesh_environment_metrics_t *env, uint32_t now_s)
{
    if (!env) {
        return false;
    }
    const bool t = env->has_temperature && isfinite(env->temperature) && env->temperature >= -90.0f &&
                   env->temperature <= 70.0f;
    const bool rh = env->has_relative_humidity && isfinite(env->relative_humidity) &&
                    env->relative_humidity >= 0.0f && env->relative_humidity <= 100.0f;
    const bool p = env->has_barometric_pressure && isfinite(env->barometric_pressure) &&
                   env->barometric_pressure >= 300.0f && env->barometric_pressure <= 1100.0f;
    if (!t && !rh && !p) {
        return false;
    }
    mesh_node_t *n = ensure(num);
    if (!n) {
        return false;
    }
    if (t) {
        n->temperature_c = env->temperature;
        n->has_temperature = true;
    }
    if (rh) {
        n->relative_humidity = env->relative_humidity;
        n->has_relative_humidity = true;
    }
    if (p) {
        n->barometric_pressure_hpa = env->barometric_pressure;
        n->has_barometric_pressure = true;
    }
    n->env_heard_s = now_s;
    s_revision++;
    return true;
}

bool mesh_nodedb_set_favourite(uint32_t num, bool on)
{
    mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL) {
        return false;
    }
    if (n->favourite == on) {
        return true;
    }
    n->favourite = on;
    move_to_place((int)(n - s_nodes));
    return true;
}

bool mesh_nodedb_set_chat(uint32_t num, bool open)
{
    mesh_node_t *n = open ? ensure(num) : mesh_nodedb_find(num);
    if (!n) {
        return false;
    }
    if (n->has_chat != open) {
        n->has_chat = open;
        s_revision++;
    }
    return true;
}

bool mesh_nodedb_set_status(uint32_t num, const char *status, uint32_t now_s)
{
    mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL) {
        return false;
    }
    if (status == NULL) {
        status = "";
    }
    n->status_s = status[0] ? now_s : 0;
    if (strcmp(n->status, status) == 0) {
        return true;
    }
    snprintf(n->status, sizeof n->status, "%s", status);
    s_revision++;
    return true;
}

const char *mesh_nodedb_name(const mesh_node_t *n, char *buf, size_t cap)
{
    if (n == NULL || buf == NULL || cap == 0) {
        return "";
    }
    if (n->long_name[0]) {
        return n->long_name;
    }
    if (n->short_name[0]) {
        return n->short_name;
    }
    /* Meshtastic's own way of writing a node that has not introduced itself,
     * so it can be read out loud against somebody else's screen. */
    snprintf(buf, cap, "!%08x", (unsigned)n->num);
    return buf;
}

/* --- the card ------------------------------------------------------------ */

/* One line per node, space separated, name last because it can contain spaces
 * and emoji. Numbers are hex where they are identities and decimal where they
 * are quantities, which is how they read on every other screen in this OS. */
bool mesh_nodedb_set_pkc(uint32_t num, const uint8_t pub[32])
{
    if (pub == NULL) {
        return false;
    }
    mesh_node_t *e = mesh_nodedb_find(num);
    if (e == NULL) {
        return false;
    }

    /* An all-zero key is not a key. A node that sends one has not generated an
     * identity yet, and storing it would claim we can encrypt to somebody who
     * cannot decrypt. */
    uint8_t any = 0;
    for (int i = 0; i < 32; i++) {
        any = (uint8_t)(any | pub[i]);
    }
    if (any == 0) {
        return false;
    }

    if (e->has_pkc) {
        /* Same key again is the normal case — NodeInfo repeats. A different one
         * is refused; see the header for why silence would be the wrong
         * answer. */
        return memcmp(e->pkc_public, pub, 32) == 0;
    }
    memcpy(e->pkc_public, pub, 32);
    e->has_pkc = true;
    s_revision++;
    return true;
}

bool mesh_nodedb_set_signer(uint32_t num)
{
    mesh_node_t *e = mesh_nodedb_find(num);
    if (!e || !e->has_pkc) {
        return false;
    }
    if (!e->xeddsa_signer) {
        e->xeddsa_signer = true;
        s_revision++;
    }
    return true;
}

bool mesh_nodedb_has_pkc(uint32_t num)
{
    const mesh_node_t *e = mesh_nodedb_find(num);
    return e != NULL && e->has_pkc;
}

bool mesh_nodedb_pkc(uint32_t num, uint8_t out[32])
{
    if (out == NULL) {
        return false;
    }
    const mesh_node_t *e = mesh_nodedb_find(num);
    if (e == NULL || !e->has_pkc) {
        return false;
    }
    /* Copied rather than handed out by pointer: the table is compacted when it
     * fills, so an entry's address is not a thing a caller may keep. */
    memcpy(out, e->pkc_public, 32);
    return true;
}

static void hex_out(char *out, const unsigned char *bytes, size_t n)
{
    static const char D[] = "0123456789abcdef";
    for (size_t k = 0; k < n; k++) {
        out[k * 2] = D[bytes[k] >> 4];
        out[k * 2 + 1] = D[bytes[k] & 15];
    }
    out[n * 2] = '\0';
}
size_t mesh_nodedb_format(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }

    int n = snprintf(out, cap,
        "# Aether Meshtastic node list. Learned from packets.\n"
        "# security-v1\n"
        "# capabilities-v1\n"
        "# num heard hops rssi fav lat lon batt key role [hardware] [short] [chat] name\n");
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    size_t used = (size_t)n;

    for (int i = 0; i < s_count; i++) {
        const mesh_node_t *e = &s_nodes[i];
        /* The short name in hex: it may hold a space or an emoji, and the name
         * that ends the line is the long one only. Writing the display name
         * there instead lost every short name on reboot and turned a node that
         * never introduced itself into one named "!0f18702b" -- which read as
         * introduced, so it was never asked again. */
        char shorthex[2 * MESH_SHORT_NAME_MAX + 4] = "";
        if (e->short_name[0]) {
            memcpy(shorthex, " @S", 3);
            hex_out(shorthex + 3, (const unsigned char *)e->short_name, strlen(e->short_name));
        }

        /* The public key, or "-" for none.
         *
         * PERSISTED, and that is not optional: without it every reboot forgets
         * every peer's key, and the next direct message silently falls back to
         * channel encryption — readable by everyone, with nothing on screen
         * having changed. A privacy downgrade nobody is told about is the worst
         * shape a bug of this kind can take. */
        char key[70] = "-";
        if (e->has_pkc) {
            hex_out(key, e->pkc_public, 32);
        }

        /* "@P<profile> " after the chat flag, only when known. */
        char prof[16] = "";
        if (e->heard_profile) {
            snprintf(prof, sizeof prof, "@P%08x ", (unsigned)e->heard_profile);
        }
        const char *signer = "";
        if (e->xeddsa_signer) {
            signer = "@V1 ";
        } else if (!strncmp(e->long_name, "@V", 2)) {
            signer = "@V0 ";
        }
        n = snprintf(out + used, cap - used, "%08x %u %d %d %d %d %d %u %s @R%d%s%s%s @C%d %s@U%d %s%s\n",
            (unsigned)e->num, (unsigned)e->last_heard_s, (int)e->hops, (int)e->rssi_dbm, e->favourite ? 1 : 0,
            e->has_pos ? (int)e->lat : 0, e->has_pos ? (int)e->lon : 0, e->has_battery ? e->battery_pct : 0,
            key, e->has_role ? (int)e->role : -1, e->hw_model[0] ? " @H" : "", e->hw_model, shorthex,
            e->has_chat ? 1 : 0, signer, e->has_is_unmessagable ? (int)e->is_unmessagable : -1, prof,
            e->long_name);
        /* Never a partial line: a truncated last entry would load as a node
         * with somebody else's name. */
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
    }
    return used;
}

static int nibble(int c)
{
    return (c <= '9') ? c - '0' : (c | 32) - 'a' + 10;
}
/* The key column, added after the format shipped. A file written before it
 * simply has the name here instead — 64 hex characters followed by a space
 * is specific enough to tell apart, and anything else is a name and is left
 * to the code after it. */
static const char *key_column(const char *k, uint8_t pkc[32], bool *have_pkc)
{
    if (k[0] == '-' && k[1] == ' ') {
        return k + 2;
    }
    for (int c = 0; c < 64; c++) {
        if (!isxdigit((unsigned char)k[c])) {
            return k;
        }
    }
    if (k[64] != ' ') {
        return k;
    }
    for (int c = 0; c < 32; c++) {
        pkc[c] = (uint8_t)((nibble(k[c * 2]) << 4) | nibble(k[c * 2 + 1]));
    }
    *have_pkc = true;
    return k + 65;
}
/* Optional role marker; old node files go straight from key to name. */
static const char *role_token(mesh_node_t *e, const char *t)
{
    if (strncmp(t, "@R", 2) != 0) {
        return t;
    }
    char *end = NULL;
    long role = strtol(t + 2, &end, 10);
    if (!end || *end != ' ' || role < -1 || role > 255) {
        return t;
    }
    if (role >= 0) {
        e->has_role = true;
        e->role = (uint8_t)role;
    }
    return end + 1;
}
/* Newer files carry the numeric model after the optional role. Keep old
 * files readable: without @H, the remaining text is the name. */
static const char *model_token(mesh_node_t *e, const char *t)
{
    if (strncmp(t, "@H", 2) != 0) {
        return t;
    }
    char *end = NULL;
    unsigned long long model = strtoull(t + 2, &end, 10);
    if (end <= t + 2 || *end != ' ' || !model || model > UINT32_MAX) {
        return t;
    }
    snprintf(e->hw_model, sizeof e->hw_model, "%lu", (unsigned long)model);
    return end + 1;
}
/* The short name, hex, when the file is new enough to carry one. */
static const char *short_token(mesh_node_t *e, const char *t)
{
    if (strncmp(t, "@S", 2) != 0) {
        return t;
    }
    const char *h = t + 2;
    size_t k = 0;
    while (isxdigit((unsigned char)h[0]) && isxdigit((unsigned char)h[1]) && k < sizeof e->short_name - 1) {
        e->short_name[k++] = (char)((nibble(h[0]) << 4) | nibble(h[1]));
        h += 2;
    }
    e->short_name[k] = '\0';
    while (*h && *h != ' ') {
        h++;
    }
    return h + (*h == ' ');
}
/* "@<letter>0 " or "@<letter>1 ": the flag, or -1 when absent. */
static int flag_token(const char *t, char letter)
{
    return t[0] == '@' && t[1] == letter && (t[2] == '0' || t[2] == '1') && t[3] == ' ' ? t[2] - '0' : -1;
}
/* Chat, signer and messageability flags, then where it was last heard. */
static const char *flag_tokens(mesh_node_t *e, const char *t, bool security_tokens, bool capability_tokens)
{
    /* A saved chat is independent of the messages file and favourites. */
    int flag = flag_token(t, 'C');
    if (flag >= 0) {
        e->has_chat = flag;
        t += 4;
    }
    flag = security_tokens ? flag_token(t, 'V') : -1;
    if (flag >= 0) {
        e->xeddsa_signer = e->has_pkc && flag;
        t += 4;
    }
    flag = capability_tokens ? flag_token(t, 'U') : -1;
    if (capability_tokens && !strncmp(t, "@U-1 ", 5)) {
        t += 5;
    } else if (flag >= 0) {
        e->has_is_unmessagable = true;
        e->is_unmessagable = flag;
        t += 4;
    }
    /* Where they were last heard, when the file is new enough to say. */
    if (t[0] == '@' && t[1] == 'P') {
        char *end = NULL;
        const unsigned long prof = strtoul(t + 2, &end, 16);
        if (end && *end == ' ' && end - (t + 2) == 8) {
            e->heard_profile = (uint32_t)prof;
            t = end + 1;
        }
    }
    return t;
}
static bool node_line(const char *line, bool security_tokens, bool capability_tokens)
{
    unsigned num = 0;
    unsigned heard = 0;
    unsigned batt = 0;
    int hops = -1;
    int rssi = 0;
    int fav = 0;
    int lat = 0;
    int lon = 0;
    int consumed = 0;
    if (sscanf(line, "%8x %u %d %d %d %d %d %u %n", &num, &heard, &hops, &rssi, &fav, &lat, &lon, &batt,
            &consumed) != 8) {
        return false;
    }
    uint8_t pkc[32];
    bool have_pkc = false;
    const char *t = consumed > 0 ? key_column(line + consumed, pkc, &have_pkc) : NULL;

    /* Straight through mesh_nodedb_heard() so the ordering, the reserved
     * numbers and the hop clamp are the same rules on the way in from the
     * card as on the way in from the air. A file is not more trustworthy
     * than a packet -- it is a packet somebody could have edited. */
    mesh_node_t *e = mesh_nodedb_heard(num, heard, (int16_t)rssi, 0.0f, hops);
    if (e == NULL) {
        return false;
    }
    e->favourite = (fav != 0);
    if (lat != 0 || lon != 0) {
        e->has_pos = true;
        e->lat = lat;
        e->lon = lon;
    }
    if (batt > 0 && batt <= 101) {
        e->has_battery = true;
        e->battery_pct = (uint8_t)batt;
    }
    if (have_pkc) {
        memcpy(e->pkc_public, pkc, 32);
        e->has_pkc = true;
    }
    if (t) {
        t = flag_tokens(
            e, short_token(e, model_token(e, role_token(e, t))), security_tokens, capability_tokens);
        /* An older file wrote "!<num>" for a node with no name. That is not a
         * name, and taking it as one hid the node from every NodeInfo request. */
        char self_id[12];
        snprintf(self_id, sizeof self_id, "!%08x", num);
        if (*t && strcmp(t, self_id) != 0) {
            mesh_utf8_copy(e->long_name, sizeof e->long_name, t);
        }
    }
    /* The favourite flag changed after the insert placed it, so its slot
     * may be wrong until it is put back. */
    mesh_nodedb_set_favourite(num, e->favourite);
    return true;
}
int mesh_nodedb_parse(const char *text, int *bad_lines)
{
    mesh_nodedb_clear();
    if (bad_lines) {
        *bad_lines = 0;
    }
    if (text == NULL) {
        return 0;
    }

    int bad = 0;
    bool security_tokens = false;
    bool capability_tokens = false;
    const char *p = text;
    while (*p) {
        char line[240];
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len >= sizeof line) {
            len = sizeof line - 1;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? nl + 1 : p + strlen(p);
        security_tokens = security_tokens || !strcmp(line, "# security-v1");
        capability_tokens = capability_tokens || !strcmp(line, "# capabilities-v1");
        if (line[0] != '\0' && line[0] != '#' && !node_line(line, security_tokens, capability_tokens)) {
            bad++;
        }
    }

    if (bad_lines) {
        *bad_lines = bad;
    }
    return s_count;
}

size_t mesh_nodedb_status_format(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    int n = snprintf(out, cap, "# Aether Meshtastic node statuses. num heard text\n");
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    size_t used = (size_t)n;
    for (int i = 0; i < s_count; i++) {
        const mesh_node_t *e = &s_nodes[i];
        if (e->status[0] == '\0') {
            continue;
        }
        n = snprintf(
            out + used, cap - used, "%08x %u %s\n", (unsigned)e->num, (unsigned)e->status_s, e->status);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;   /* never a partial line */
        }
        used += (size_t)n;
    }
    return used;
}

int mesh_nodedb_status_parse(const char *text)
{
    if (text == NULL) {
        return 0;
    }
    int loaded = 0;
    const char *p = text;
    while (*p) {
        char line[24 + MESH_STATUS_MAX];
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len >= sizeof line) {
            len = sizeof line - 1;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? nl + 1 : p + strlen(p);
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }

        unsigned num = 0;
        unsigned heard = 0;
        int consumed = 0;
        if (sscanf(line, "%8x %u %n", &num, &heard, &consumed) != 2 || consumed <= 0) {
            continue;
        }
        mesh_node_t *e = mesh_nodedb_find(num);
        if (e == NULL || line[consumed] == '\0') {
            continue;
        }
        /* Through the same cut the radio path makes: a file is no more
         * trustworthy than a packet. */
        size_t n = strlen(line + consumed);
        if (n >= sizeof e->status) {
            n = sizeof e->status - 1;
            while (n && ((unsigned char)line[consumed + n] & 0xC0u) == 0x80u) {
                n--;
            }
        }
        memcpy(e->status, line + consumed, n);
        e->status[n] = '\0';
        for (char *c = e->status; *c; c++) {
            if ((unsigned char)*c < 0x20 || *c == 0x7f) {
                *c = ' ';
            }
        }
        e->status_s = heard;
        loaded++;
    }
    if (loaded) {
        s_revision++;
    }
    return loaded;
}

#ifndef MESH_NODEDB_NO_STORE
#include "board.h"
#include "os_storage.h"
#include "os_store.h"

/* Big enough for MESH_NODES_MAX lines at their longest. */
#define NODEDB_TEXT_MAX MESH_NODEDB_TEXT_MAX

bool mesh_nodedb_load(uint32_t now_s)
{
    mesh_nodedb_clear();
    if (!board_sd_mounted()) {
        return false;
    }

    FILE *f = fopen(MESH_NODEDB_PATH, "r");
    if (f == NULL) {
        return false;                 /* no file yet is not an error */
    }

    /* Short-lived large allocations can use PSRAM on the device, rather than
     * reserving two full-database buffers in internal BSS permanently. */
    char *text = malloc(NODEDB_TEXT_MAX);
    if (!text) {
        fclose(f);
        return false;
    }
    const size_t n = fread(text, 1, NODEDB_TEXT_MAX - 1, f);
    fclose(f);
    text[n] = '\0';

    mesh_nodedb_parse(text, NULL);

    /* The statuses, onto the nodes just loaded. Reusing the buffer: the node
     * text is parsed and done with. */
    FILE *sf = fopen(MESH_NODEDB_STATUS_PATH, "r");
    if (sf != NULL) {
        const size_t sn = fread(text, 1, NODEDB_TEXT_MAX - 1, sf);
        fclose(sf);
        text[sn] = '\0';
        mesh_nodedb_status_parse(text);
    }
    free(text);

    /* Cleaned on the way in, which is the natural moment: the file is the only
     * place a month-old node survives a reboot. Skipped when the clock is not
     * trustworthy yet, or a device that has not synced since boot would decide
     * everybody is ancient. */
    if (now_s != 0) {
        mesh_nodedb_prune(now_s, MESH_NODE_STALE_S);
    }
    return true;
}

/* Write and rename, never in place. The node list is rewritten often and a
 * power cut during a rewrite would otherwise take the whole file -- the same
 * rule os_store_write follows on the internal partition (§7). */
static bool write_replace(const char *path, const char *text, size_t n)
{
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (f == NULL) {
        return false;
    }
    const size_t w = fwrite(text, 1, n, f);
    const bool ok = (fclose(f) == 0) && (w == n);
    if (!ok) {
        remove(tmp);
        return false;
    }
    remove(path);
    return rename(tmp, path) == 0;
}

bool mesh_nodedb_save(void)
{
    if (!board_sd_mounted()) {
        return false;
    }

    /* /sdcard/Meshtastic does not create itself. Camera, Notes, Tiles,
     * Screenshots and the Recorder all ensure their directory and this never
     * did, so every save here failed at fopen() -- silently, because a save
     * that returns false has nobody to tell. It only showed once something
     * finally had a node to write: three learned off the air, none of them
     * there after a reboot. */
    if (!os_storage_ensure_parent(MESH_NODEDB_PATH)) {
        return false;
    }

    char *text = malloc(NODEDB_TEXT_MAX);
    if (!text) {
        return false;
    }
    size_t n = mesh_nodedb_format(text, NODEDB_TEXT_MAX);
    bool ok = n != 0 && write_replace(MESH_NODEDB_PATH, text, n);
    n = mesh_nodedb_status_format(text, NODEDB_TEXT_MAX);
    ok = n != 0 && write_replace(MESH_NODEDB_STATUS_PATH, text, n) && ok;
    free(text);
    return ok;
}
#endif
