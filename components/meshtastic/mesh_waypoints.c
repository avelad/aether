#include "mesh_waypoints.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

/* The waypoint table belongs in PSRAM, not the boot DMA reservation. */
EXT_RAM_BSS_ATTR static mesh_wp_t s_wps[MESH_WPS_MAX];
static int s_count;

typedef struct {
    uint32_t id;
    uint32_t until_s;
} tomb_t;
static tomb_t s_tomb[MESH_WPS_TOMB_MAX];
static int s_tomb_n, s_tomb_next;

static uint32_t s_rev;
static void bump(void)
{
    s_rev++;
}
uint32_t mesh_wps_revision(void)
{
    return s_rev;
}

void mesh_wps_clear(void)
{
    memset(s_wps, 0, sizeof s_wps);
    memset(s_tomb, 0, sizeof s_tomb);
    s_count = s_tomb_n = s_tomb_next = 0;
    bump();
}

int mesh_wps_count(void)
{
    return s_count;
}

mesh_wp_t *mesh_wps_at(int i)
{
    return (i < 0 || i >= s_count) ? NULL : &s_wps[i];
}

static int index_of(uint32_t id)
{
    if (id == 0) {
        return -1;
    }
    for (int i = 0; i < s_count; i++) {
        if (s_wps[i].id == id) {
            return i;
        }
    }
    return -1;
}

mesh_wp_t *mesh_wps_find(uint32_t id)
{
    const int i = index_of(id);
    return i < 0 ? NULL : &s_wps[i];
}

bool mesh_wp_clock_ok(uint32_t now_s)
{
    return now_s >= MESH_WP_CLOCK_MIN;
}

bool mesh_wp_active(const mesh_wp_t *w, uint32_t now_s)
{
    if (!w) {
        return false;
    }
    if (w->expire_s == 0) {
        return true;
    }
    if (w->expire_s <= 1) {
        return false;               /* a retraction */
    }
    return !mesh_wp_clock_ok(now_s) || w->expire_s > now_s;
}

int mesh_wps_active_count(uint32_t now_s)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        if (mesh_wp_active(&s_wps[i], now_s)) {
            n++;
        }
    }
    return n;
}

int mesh_wps_unseen_count(uint32_t now_s)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        if (s_wps[i].unseen && mesh_wp_active(&s_wps[i], now_s)) {
            n++;
        }
    }
    return n;
}

bool mesh_wp_can_modify(const mesh_wp_t *w, uint32_t self)
{
    return w && (w->locked_to == 0 || w->locked_to == self);
}

/* ------------------------------------------------------------ tombstones -- */

static bool tomb_live(const tomb_t *t, uint32_t now_s)
{
    return t->until_s == 0 || !mesh_wp_clock_ok(now_s) || t->until_s > now_s;
}

bool mesh_wps_tombstoned(uint32_t id, uint32_t now_s)
{
    for (int i = 0; i < s_tomb_n; i++) {
        if (s_tomb[i].id == id && tomb_live(&s_tomb[i], now_s)) {
            return true;
        }
    }
    return false;
}

static void tomb_add(uint32_t id, uint32_t old_expire_s, uint32_t now_s)
{
    /* Until the waypoint would have gone anyway; 30 days when it never would.
     * Without a clock there is no "until": 0 keeps it until the ring wraps. */
    uint32_t until = 0;
    if (mesh_wp_clock_ok(now_s)) {
        until = (old_expire_s > 1 && old_expire_s > now_s) ? old_expire_s : now_s + MESH_WP_TOMB_S;
    }
    for (int i = 0; i < s_tomb_n; i++) {
        if (s_tomb[i].id == id) {
            s_tomb[i].until_s = until;
            return;
        }
    }
    if (s_tomb_n < MESH_WPS_TOMB_MAX) {
        s_tomb[s_tomb_n++] = (tomb_t){id, until};
    } else {
        s_tomb[s_tomb_next] = (tomb_t){id, until};
        s_tomb_next = (s_tomb_next + 1) % MESH_WPS_TOMB_MAX;
    }
}

static void tomb_remove(uint32_t id)
{
    for (int i = 0; i < s_tomb_n; i++) {
        if (s_tomb[i].id != id) {
            continue;
        }
        s_tomb[i] = s_tomb[--s_tomb_n];
        if (s_tomb_next >= s_tomb_n) {
            s_tomb_next = 0;
        }
        return;
    }
}

/* ---------------------------------------------------------------- table -- */

static void remove_at(int i)
{
    memmove(&s_wps[i], &s_wps[i + 1], sizeof(mesh_wp_t) * (size_t)(s_count - i - 1));
    s_count--;
}

static void move_to_front(int i)
{
    if (i <= 0) {
        return;
    }
    mesh_wp_t tmp = s_wps[i];
    memmove(&s_wps[1], &s_wps[0], sizeof(mesh_wp_t) * (size_t)i);
    s_wps[0] = tmp;
}

/* Room for one more at the front, or false. Expired go first, then the least
 * recently changed unarmed pin somebody else sent. Own pins and armed zones
 * are protected from eviction by incoming definitions. */
static bool make_room(uint32_t now_s)
{
    if (s_count < MESH_WPS_MAX) {
        return true;
    }
    int victim = -1;
    for (int i = s_count - 1; i >= 0; i--) {
        if (!mesh_wp_active(&s_wps[i], now_s)) {
            victim = i;
            break;
        }
    }
    if (victim < 0) {
        for (int i = s_count - 1; i >= 0; i--) {
            if (s_wps[i].from != 0 && !(s_wps[i].alerts & MESH_GF_ENABLED)) {
                victim = i;
                break;
            }
        }
    }
    if (victim < 0) {
        return false;
    }
    remove_at(victim);
    return true;
}

static void insert_front(const mesh_wp_t *w)
{
    memmove(&s_wps[1], &s_wps[0], sizeof(mesh_wp_t) * (size_t)s_count);
    s_wps[0] = *w;
    s_count++;
}

static bool valid_position(int32_t lat, int32_t lon)
{
    return lat >= -900000000 && lat <= 900000000 && lon >= -1800000000 && lon <= 1800000000;
}

bool mesh_wp_has_area(const mesh_wp_t *w)
{
    return w && (w->radius_m || w->has_box);
}

bool mesh_wp_geometry_valid(const mesh_wp_t *w)
{
    if (!w || (!w->box_only && !valid_position(w->lat, w->lon))) {
        return false;
    }
    if (w->box_only && (!w->has_box || w->radius_m)) {
        return false;
    }
    if (w->has_box &&
        (!valid_position(w->box.south, w->box.west) || !valid_position(w->box.north, w->box.east) ||
            w->box.west >= w->box.east || w->box.south >= w->box.north)) {
        return false;
    }
    return true;
}

bool mesh_wps_set_alerts(uint32_t id, uint8_t alerts, mesh_gf_target_t target)
{
    mesh_wp_t *w = mesh_wps_find(id);
    if (!w || target > MESH_GF_OTHERS || (alerts & ~15u)) {
        return false;
    }
    if ((alerts & MESH_GF_ENABLED) &&
        (!mesh_wp_has_area(w) || !mesh_wp_geometry_valid(w) || !(alerts & (MESH_GF_ENTER | MESH_GF_EXIT)))) {
        return false;
    }
    w->alerts = alerts;
    w->target = target;
    bump();
    return true;
}

bool mesh_wps_set_profile(uint32_t id, uint32_t profile)
{
    mesh_wp_t *w = mesh_wps_find(id);
    if (!w || w->profile == profile) {
        return false;
    }
    w->profile = profile;
    bump();
    return true;
}

bool mesh_wps_set_channel_name(uint32_t id, const char *name)
{
    mesh_wp_t *w = mesh_wps_find(id);
    if (!w) {
        return false;
    }
    snprintf(w->source_channel, sizeof w->source_channel, "%s", name ? name : "");
    mesh_text_sanitize(w->source_channel);
    bump();
    return true;
}

/* A codepoint we could not draw is worse than the default. */
static uint32_t sane_icon(uint32_t cp)
{
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return 0;
    }
    return cp;
}

static bool same_content(const mesh_wp_t *a, const mesh_wp_t *b)
{
    return a->lat == b->lat && a->lon == b->lon && a->expire_s == b->expire_s &&
           a->locked_to == b->locked_to && a->icon == b->icon && strcmp(a->name, b->name) == 0 &&
           strcmp(a->desc, b->desc) == 0 && a->radius_m == b->radius_m && a->has_box == b->has_box &&
           a->box_only == b->box_only &&
           (!a->has_box || (a->box.west == b->box.west && a->box.east == b->box.east &&
                               a->box.south == b->box.south && a->box.north == b->box.north));
}

mesh_wp_rx_t mesh_wps_receive(
    const mesh_waypoint_t *w, uint32_t from, uint32_t self, uint8_t channel, uint32_t now_s)
{
    if (!w || w->id == 0 || ((!w->has_lat || !w->has_lon) && !w->has_box) ||
        (w->has_lat && w->has_lon && !valid_position(w->latitude_i, w->longitude_i))) {
        return MESH_WP_RX_INVALID;
    }
    if (from == 0) {
        return MESH_WP_RX_INVALID;
    }
    if (from == self) {
        return MESH_WP_RX_IGNORED;   /* our own, repeated back */
    }

    uint32_t expire = w->expire;
    if (expire >= MESH_WP_EXPIRE_NEVER) {
        expire = 0;
    }

    /* THE PACKET'S OWN LOCK: it may only claim one that names its sender. */
    if (w->locked_to != 0 && w->locked_to != from) {
        return MESH_WP_RX_LOCKED;
    }

    const int at = index_of(w->id);
    if (at >= 0 && s_wps[at].local_only) {
        return MESH_WP_RX_IGNORED;
    }
    /* AND THE STORED ONE'S: this is the half that stops a replayed id with
     * locked_to = 0 from unlocking, or taking over, somebody else's pin. */
    if (at >= 0 && !mesh_wp_can_modify(&s_wps[at], from)) {
        return MESH_WP_RX_LOCKED;
    }

    if (mesh_wps_tombstoned(w->id, now_s)) {
        return MESH_WP_RX_IGNORED;
    }

    /* A retraction: expire = 1 (what both clients send), or any time already
     * past when we know what time it is. */
    const bool retract = expire != 0 && (expire <= 1 || (mesh_wp_clock_ok(now_s) && expire <= now_s));
    if (retract) {
        if (at < 0) {
            return MESH_WP_RX_IGNORED;
        }
        tomb_add(w->id, s_wps[at].expire_s, now_s);
        remove_at(at);
        bump();
        return MESH_WP_RX_DELETED;
    }

    mesh_wp_t n;
    memset(&n, 0, sizeof n);
    n.id = w->id;
    n.lat = w->latitude_i;
    n.lon = w->longitude_i;
    n.radius_m = w->geofence_radius;
    n.has_box = w->has_box;
    n.box = w->box;
    n.box_only = !w->has_lat || !w->has_lon;
    if (n.box_only) {
        n.lat = (int32_t)(((int64_t)n.box.south + n.box.north) / 2);
        n.lon = (int32_t)(((int64_t)n.box.west + n.box.east) / 2);
    }
    n.alerts = MESH_GF_DEFAULT;
    if (!valid_position(n.lat, n.lon)) {
        return MESH_WP_RX_INVALID;
    }
    n.expire_s = expire;
    n.locked_to = w->locked_to;
    n.icon = sane_icon(w->icon);
    snprintf(n.name, sizeof n.name, "%s", w->name);
    snprintf(n.desc, sizeof n.desc, "%s", w->description);
    mesh_text_sanitize(n.name);
    mesh_text_sanitize(n.desc);
    n.from = from;
    n.channel = channel;
    n.changed_s = mesh_wp_clock_ok(now_s) ? now_s : 0;
    n.unseen = true;

    if (at >= 0) {
        if (same_content(&s_wps[at], &n)) {
            return MESH_WP_RX_IGNORED;
        }
        n.alerts = s_wps[at].alerts;
        n.target = s_wps[at].target;
        n.profile = s_wps[at].profile;
        snprintf(n.source_channel, sizeof n.source_channel, "%s", s_wps[at].source_channel);
        if (!mesh_wp_has_area(&n) || !mesh_wp_geometry_valid(&n)) {
            n.alerts &= ~MESH_GF_ENABLED;
        }
        s_wps[at] = n;
        move_to_front(at);
        bump();
        return MESH_WP_RX_UPDATED;
    }
    if (!make_room(now_s)) {
        return MESH_WP_RX_IGNORED;
    }
    insert_front(&n);
    bump();
    return MESH_WP_RX_NEW;
}

bool mesh_wps_has_room(uint32_t id, uint32_t now_s)
{
    if (index_of(id) >= 0 || s_count < MESH_WPS_MAX) {
        return true;
    }
    for (int i = 0; i < s_count; i++) {
        if (!mesh_wp_active(&s_wps[i], now_s) ||
            (s_wps[i].from != 0 && !(s_wps[i].alerts & MESH_GF_ENABLED))) {
            return true;
        }
    }
    return false;
}

bool mesh_wps_put_local(const mesh_wp_t *w, uint32_t now_s)
{
    if (!w || w->id == 0 || !mesh_wp_geometry_valid(w)) {
        return false;
    }
    mesh_wp_t n = *w;
    if (!mesh_wp_has_area(&n)) {
        n.alerts &= ~MESH_GF_ENABLED;
    }
    n.icon = sane_icon(n.icon);
    n.from = 0;
    n.unseen = false;
    n.changed_s = mesh_wp_clock_ok(now_s) ? now_s : 0;
    mesh_text_sanitize(n.name);
    mesh_text_sanitize(n.desc);
    n.name[sizeof n.name - 1] = '\0';
    n.desc[sizeof n.desc - 1] = '\0';

    const int at = index_of(n.id);
    if (at >= 0) {
        s_wps[at] = n;
        move_to_front(at);
    } else {
        if (!make_room(now_s)) {
            return false;
        }
        insert_front(&n);
    }
    tomb_remove(n.id);
    bump();
    return true;
}

bool mesh_wps_delete(uint32_t id, uint32_t now_s)
{
    const int at = index_of(id);
    if (at < 0) {
        return false;
    }
    tomb_add(id, s_wps[at].expire_s, now_s);
    remove_at(at);
    bump();
    return true;
}

bool mesh_wps_set_tx(uint32_t pkt_id, mesh_wp_tx_t state)
{
    if (pkt_id == 0) {
        return false;
    }
    for (int i = 0; i < s_count; i++) {
        mesh_wp_t *w = &s_wps[i];
        if (w->pkt_id != pkt_id || w->from != 0) {
            continue;
        }
        bool ok = false;
        switch (state) {
        case MESH_WP_TX_SENT:
            ok = (w->tx == MESH_WP_TX_QUEUED);
            break;
        case MESH_WP_TX_REPEATED:
        case MESH_WP_TX_FAILED:
            ok = (w->tx == MESH_WP_TX_QUEUED || w->tx == MESH_WP_TX_SENT);
            break;
        default:
            break;
        }
        if (!ok) {
            return false;
        }
        w->tx = state;
        bump();
        return true;
    }
    return false;
}

int mesh_wps_fail_queued(void)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        if (s_wps[i].from == 0 && s_wps[i].tx == MESH_WP_TX_QUEUED) {
            s_wps[i].tx = MESH_WP_TX_FAILED;
            n++;
        }
    }
    if (n) {
        bump();
    }
    return n;
}

bool mesh_wps_set_dm(uint32_t id, uint32_t node)
{
    mesh_wp_t *w = mesh_wps_find(id);
    if (!w || w->dm_node == node) {
        return false;
    }
    w->dm_node = node;
    bump();
    return true;
}

bool mesh_wps_mark_seen(uint32_t id)
{
    bool any = false;
    for (int i = 0; i < s_count; i++) {
        if ((id == 0 || s_wps[i].id == id) && s_wps[i].unseen) {
            s_wps[i].unseen = false;
            any = true;
        }
    }
    if (any) {
        bump();
    }
    return any;
}

int mesh_wps_prune(uint32_t now_s)
{
    if (!mesh_wp_clock_ok(now_s)) {
        return 0;   /* no clock, no verdict */
    }
    int removed = 0;
    for (int i = s_count - 1; i >= 0; i--) {
        if (s_wps[i].expire_s != 0 && s_wps[i].expire_s <= now_s) {
            remove_at(i);
            removed++;
        }
    }
    for (int i = s_tomb_n - 1; i >= 0; i--) {
        if (!tomb_live(&s_tomb[i], now_s)) {
            s_tomb[i] = s_tomb[--s_tomb_n];
        }
    }
    if (s_tomb_next >= s_tomb_n) {
        s_tomb_next = 0;
    }
    if (removed) {
        bump();
    }
    return removed;
}

/* ----------------------------------------------------------- persistence -- */

size_t mesh_wps_format(char *out, size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    size_t used = 0;
    int n = snprintf(out, cap, "# waypoints v2\n");
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    used = (size_t)n;
    for (int i = 0; i < s_count; i++) {
        const mesh_wp_t *w = &s_wps[i];
        char dm[9] = "";
        if (w->dm_node) {
            snprintf(dm, sizeof dm, "%08x", (unsigned)w->dm_node);
        }
        n = snprintf(out + used, cap - used, "W %08x %d %d %u %08x %08x %u %u %08x %u %u %u%s%s\t%s\t%s\n",
            (unsigned)w->id, (int)w->lat, (int)w->lon, (unsigned)w->expire_s, (unsigned)w->locked_to,
            (unsigned)w->from, (unsigned)w->channel, (unsigned)w->changed_s, (unsigned)w->pkt_id,
            (unsigned)w->tx, w->unseen ? 1u : 0u, (unsigned)w->icon, w->dm_node ? " d" : "",
            w->dm_node ? dm : "", w->name, w->desc);
        /* Never a partial line: a cut description would load as a shorter one. */
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
        n = snprintf(out + used, cap - used, "G %08x %u %u %u %d %d %d %d %u %u %u %08x\t%s\n",
            (unsigned)w->id, (unsigned)w->radius_m, w->has_box, w->box_only, (int)w->box.west,
            (int)w->box.south, (int)w->box.east, (int)w->box.north, (unsigned)w->alerts, (unsigned)w->target,
            w->local_only, (unsigned)w->profile, w->source_channel);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
    }
    for (int i = 0; i < s_tomb_n; i++) {
        n = snprintf(
            out + used, cap - used, "T %08x %u\n", (unsigned)s_tomb[i].id, (unsigned)s_tomb[i].until_s);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
    }
    return used;
}

/* "G": the geofence settings of a waypoint already loaded. */
static bool geofence_line(const char *line)
{
    unsigned id;
    unsigned radius;
    unsigned box;
    unsigned box_only;
    unsigned alerts;
    unsigned target;
    unsigned local;
    unsigned profile;
    int west;
    int south;
    int east;
    int north;
    int consumed = 0;
    if (sscanf(line, "G %8x %u %u %u %d %d %d %d %u %u %u %8x%n", &id, &radius, &box, &box_only, &west,
            &south, &east, &north, &alerts, &target, &local, &profile, &consumed) != 12 ||
        box > 1 || box_only > 1 || local > 1 || alerts > 15 || target > MESH_GF_OTHERS) {
        return false;
    }
    mesh_wp_t *held = mesh_wps_find(id);
    if (!held) {
        return false;
    }
    mesh_wp_t n = *held;
    n.radius_m = radius;
    n.has_box = box;
    n.box_only = box_only;
    n.box = (mesh_box_t){west, south, east, north};
    n.alerts = alerts;
    n.target = (mesh_gf_target_t)target;
    n.local_only = local;
    n.profile = profile;
    if (line[consumed] == '\t') {
        snprintf(n.source_channel, sizeof n.source_channel, "%s", line + consumed + 1);
        mesh_text_sanitize(n.source_channel);
    }
    if (!mesh_wp_geometry_valid(&n) || !mesh_wp_has_area(&n) || !(alerts & (MESH_GF_ENTER | MESH_GF_EXIT))) {
        n.alerts &= ~MESH_GF_ENABLED;
    }
    *held = n;
    return true;
}
/* "T": a deleted waypoint's tombstone. */
static bool tomb_line(const char *line)
{
    unsigned id = 0;
    unsigned until = 0;
    if (sscanf(line, "T %8x %u", &id, &until) != 2 || id == 0) {
        return false;
    }
    if (s_tomb_n < MESH_WPS_TOMB_MAX) {
        s_tomb[s_tomb_n++] = (tomb_t){id, until};
    }
    return true;
}
/* Name and description after the fixed fields, through the packet's limits:
 * a file is not more trustworthy than a packet, somebody could have edited it. */
static void waypoint_text(mesh_wp_t *w, const char *name)
{
    const char *tab = strchr(name, '\t');
    const size_t nlen = tab ? (size_t)(tab - name) : strlen(name);
    snprintf(w->name, sizeof w->name, "%.*s", (int)nlen, name);
    if (tab) {
        snprintf(w->desc, sizeof w->desc, "%s", tab + 1);
    }
    mesh_text_sanitize(w->name);
    mesh_text_sanitize(w->desc);
}
/* "W": a waypoint. */
static bool waypoint_line(const char *line, bool restart)
{
    unsigned id;
    unsigned expire;
    unsigned locked;
    unsigned from;
    unsigned channel;
    unsigned changed;
    unsigned pkt;
    unsigned tx;
    unsigned unseen;
    unsigned icon;
    int lat;
    int lon;
    int consumed = 0;
    unsigned dm_node = 0;
    if (sscanf(line, "W %8x %d %d %u %8x %8x %u %u %8x %u %u %u%n", &id, &lat, &lon, &expire, &locked, &from,
            &channel, &changed, &pkt, &tx, &unseen, &icon, &consumed) != 12) {
        return false;
    }
    /* The private-destination token, written only when there is one, so a
     * file with none reads exactly as it always did. */
    int used_dm = 0;
    if (consumed > 0 && line[consumed] == ' ' && line[consumed + 1] == 'd' &&
        sscanf(line + consumed + 2, "%8x%n", &dm_node, &used_dm) == 1 && used_dm > 0) {
        consumed += 2 + used_dm;
    }
    if (consumed <= 0 || line[consumed] != '\t' || id == 0 || !valid_position(lat, lon) ||
        tx > MESH_WP_TX_FAILED || s_count >= MESH_WPS_MAX || index_of(id) >= 0) {
        return false;
    }
    mesh_wp_t *w = &s_wps[s_count];
    memset(w, 0, sizeof *w);
    w->alerts = MESH_GF_DEFAULT;
    w->id = id;
    w->lat = lat;
    w->lon = lon;
    w->expire_s = expire;
    w->locked_to = locked;
    w->from = from;
    w->channel = (uint8_t)(channel > 255 ? 0 : channel);
    w->dm_node = dm_node;
    w->changed_s = changed;
    w->pkt_id = pkt;
    w->tx = (mesh_wp_tx_t)tx;
    w->unseen = unseen != 0;
    w->icon = sane_icon(icon);
    waypoint_text(w, line + consumed + 1);
    /* SENDING when the power went is not still sending. */
    if (restart && w->tx == MESH_WP_TX_QUEUED) {
        w->tx = MESH_WP_TX_FAILED;
    }
    if (w->from != 0) {
        w->tx = MESH_WP_TX_NONE;
    }
    s_count++;
    return true;
}
static bool store_line(const char *line, bool restart)
{
    switch (line[0]) {
    case 'G':
        return geofence_line(line);
    case 'T':
        return tomb_line(line);
    case 'W':
        return waypoint_line(line, restart);
    default:
        return false;
    }
}
static int parse(const char *text, int *bad_lines, bool restart)
{
    mesh_wps_clear();
    if (bad_lines) {
        *bad_lines = 0;
    }
    if (!text) {
        return 0;
    }
    int bad = 0;
    const char *p = text;
    while (*p) {
        char line[384];
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        const bool too_long = len >= sizeof line;
        if (too_long) {
            len = sizeof line - 1;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? nl + 1 : p + strlen(p);
        if (line[0] != '\0' && line[0] != '#' && (too_long || !store_line(line, restart))) {
            bad++;
        }
    }
    if (bad_lines) {
        *bad_lines = bad;
    }
    bump();
    return s_count;
}

int mesh_wps_parse(const char *text, int *bad_lines)
{
    return parse(text, bad_lines, true);
}
int mesh_wps_restore(const char *text)
{
    return parse(text, NULL, false);
}

#ifndef MESH_WPS_NO_STORE
#include "board.h"
#include "os_storage.h"

bool mesh_wps_load(uint32_t now_s)
{
    mesh_wps_clear();
    if (!board_sd_mounted()) {
        return false;
    }
    FILE *f = fopen(MESH_WPS_PATH, "r");
    if (!f) {
        f = fopen(MESH_WPS_PATH ".bak", "r");
    }
    if (f == NULL) {
        return false;                    /* none yet is not an error */
    }
    char *text = malloc(MESH_WPS_TEXT_MAX);
    if (!text) {
        fclose(f);
        return false;
    }
    const size_t n = fread(text, 1, MESH_WPS_TEXT_MAX - 1, f);
    fclose(f);
    text[n] = '\0';
    mesh_wps_parse(text, NULL);
    free(text);
    mesh_wps_prune(now_s);
    return true;
}

bool mesh_wps_save(void)
{
    if (!board_sd_mounted()) {
        return false;
    }
    if (!os_storage_ensure_parent(MESH_WPS_PATH)) {
        return false;
    }
    char *text = malloc(MESH_WPS_TEXT_MAX);
    if (!text) {
        return false;
    }
    const size_t n = mesh_wps_format(text, MESH_WPS_TEXT_MAX);
    if (n == 0) {
        free(text);
        return false;
    }
    const char *tmp = MESH_WPS_PATH ".tmp";
    FILE *f = fopen(tmp, "w");
    if (f == NULL) {
        free(text);
        return false;
    }
    const size_t w = fwrite(text, 1, n, f);
    free(text);
    const bool ok = (fclose(f) == 0) && (w == n);
    if (!ok) {
        remove(tmp);
        return false;
    }
    /* FAT cannot rename over an existing file. Keep the committed definition
     * as a recovery copy throughout the two renames; load also accepts it. */
    FILE *current = fopen(MESH_WPS_PATH, "r");
    if (current) {
        fclose(current);
        if (remove(MESH_WPS_PATH ".bak") != 0 && errno != ENOENT) {
            remove(tmp);
            return false;
        }
        if (rename(MESH_WPS_PATH, MESH_WPS_PATH ".bak") != 0) {
            remove(tmp);
            return false;
        }
    } else if (errno != ENOENT) {
        remove(tmp);
        return false;
    }
    if (rename(tmp, MESH_WPS_PATH) == 0) {
        return true;
    }
    rename(MESH_WPS_PATH ".bak", MESH_WPS_PATH);
    return false;
}
#endif
