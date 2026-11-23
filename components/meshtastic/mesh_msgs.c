#include "mesh_msgs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

EXT_RAM_BSS_ATTR static mesh_hist_t s_msgs[MESH_MSGS_MAX];
static int s_count;

/* How far each conversation was read, so "unread" is a count and not a
 * flag somebody has to remember to clear. Leave room for every local channel
 * and a useful set of direct conversations. */
#define READ_MARKS 56
static struct {
    mesh_conv_t conv;
    uint32_t at_s, at_id;
} s_read[READ_MARKS];
static int s_read_n;

/* WHAT CHANGED, COUNTED. The screen cannot poll this store cheaply -- comparing
 * message lists every tick is the sort of work that made the node search freeze
 * for three seconds. One number, bumped by anything that alters what a list
 * would draw, lets a view rebuild only when there is something new to draw. It
 * only has to differ, never to mean anything, so wrapping is harmless. */
static uint32_t s_rev;

/* The profile a conversation with profile 0 means; see mesh_conv_t. */
static uint32_t s_profile;

static uint32_t conv_profile(const mesh_conv_t *c)
{
    return c->profile ? c->profile : s_profile;
}

static void bump(void)
{
    s_rev++;
}
void mesh_msgs_changed(void)
{
    bump();
}

uint32_t mesh_msgs_revision(void)
{
    return s_rev;
}

bool mesh_conv_same(const mesh_conv_t *a, const mesh_conv_t *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a->dm != b->dm) {
        return false;
    }
    if (a->dm) {
        return a->node == b->node;
    }
    return a->channel == b->channel && conv_profile(a) == conv_profile(b);
}

bool mesh_conv_active(const mesh_conv_t *conv)
{
    return conv != NULL && (conv->dm || conv_profile(conv) == s_profile);
}

uint32_t mesh_msgs_profile(void)
{
    return s_profile;
}

/* Messages from a file written before the profile was recorded arrived on the
 * profile that was active then, which is the first one set after loading. */
static void adopt_profile(void)
{
    if (!s_profile) {
        return;
    }
    bool changed = false;
    for (int i = 0; i < s_count; i++) {
        if (!s_msgs[i].conv.profile) {
            s_msgs[i].conv.profile = s_profile;
            changed = true;
        }
    }
    for (int i = 0; i < s_read_n; i++) {
        if (!s_read[i].conv.profile) {
            s_read[i].conv.profile = s_profile;
            changed = true;
        }
    }
    if (changed) {
        bump();
    }
}

void mesh_msgs_set_profile(uint32_t profile)
{
    if (profile == s_profile) {
        adopt_profile();
        return;
    }
    s_profile = profile;
    adopt_profile();
    bump();          /* which channel conversations are live has changed */
}

int mesh_msgs_channel_count(uint32_t profile, uint8_t channel)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        const mesh_hist_t *m = &s_msgs[i];
        if (!m->conv.dm && !m->reaction && m->conv.channel == channel && conv_profile(&m->conv) == profile) {
            n++;
        }
    }
    return n;
}

void mesh_msgs_remap_channels(uint32_t profile, const uint8_t *map, int n)
{
    if (map == NULL || n <= 0) {
        return;
    }
    int w = 0;
    for (int r = 0; r < s_count; r++) {
        mesh_hist_t *m = &s_msgs[r];
        if (!m->conv.dm && conv_profile(&m->conv) == profile && m->conv.channel < n) {
            if (map[m->conv.channel] == 0xFF) {
                continue;
            }
            m->conv.channel = map[m->conv.channel];
        }
        if (w != r) {
            s_msgs[w] = s_msgs[r];
        }
        w++;
    }
    for (int i = w; i < s_count; i++) {
        memset(&s_msgs[i], 0, sizeof s_msgs[i]);
    }
    s_count = w;
    w = 0;
    for (int r = 0; r < s_read_n; r++) {
        mesh_conv_t *c = &s_read[r].conv;
        if (!c->dm && conv_profile(c) == profile && c->channel < n) {
            if (map[c->channel] == 0xFF) {
                continue;
            }
            c->channel = map[c->channel];
        }
        if (w != r) {
            s_read[w] = s_read[r];
        }
        w++;
    }
    for (int i = w; i < s_read_n; i++) {
        memset(&s_read[i], 0, sizeof s_read[i]);
    }
    s_read_n = w;
    bump();
}

int mesh_msgs_forget_profile(uint32_t profile)
{
    uint8_t map[256];
    memset(map, 0xFF, sizeof map);
    const int before = s_count;
    mesh_msgs_remap_channels(profile, map, (int)sizeof map);
    return before - s_count;
}

void mesh_msgs_clear(void)
{
    memset(s_msgs, 0, sizeof s_msgs);
    memset(s_read, 0, sizeof s_read);
    s_count = 0;
    s_read_n = 0;
}

int mesh_msgs_count(void)
{
    return s_count;
}

static bool page_protected(const mesh_hist_t *m)
{
    return m->paging && (!m->page_confirmed || (m->from && m->page_ack_state != MESH_PAGE_ACK_DELIVERED));
}

bool mesh_msgs_can_add(void)
{
    if (s_count < MESH_MSGS_MAX) {
        return true;
    }
    for (int i = 0; i < s_count; i++) {
        if (!page_protected(&s_msgs[i])) {
            return true;
        }
    }
    return false;
}

mesh_hist_t *mesh_msgs_at(int i)
{
    return (i < 0 || i >= s_count) ? NULL : &s_msgs[i];
}

/* Oldest first, so appending is the common case and the display order is the
 * storage order. Full drops the oldest: on a device listening for a month the
 * interesting messages are the recent ones, and refusing new traffic to keep
 * old traffic would be the wrong way round. */
static mesh_hist_t *append(void)
{
    if (s_count == MESH_MSGS_MAX) {
        int drop = 0;
        while (drop < s_count && page_protected(&s_msgs[drop])) {
            drop++;
        }
        if (drop == s_count) {
            return NULL;
        }
        memmove(&s_msgs[drop], &s_msgs[drop + 1], sizeof(mesh_hist_t) * (s_count - drop - 1));
        s_count--;
    }
    mesh_hist_t *m = &s_msgs[s_count++];
    memset(m, 0, sizeof *m);
    m->hops = -1;
    bump();          /* every add_rx and add_tx comes through here */
    return m;
}

static mesh_hist_t *add(const mesh_conv_t *conv, uint32_t from, uint32_t id, uint32_t now_s, int hops,
    const char *text, mesh_msg_state_t state)
{
    if (conv == NULL || text == NULL) {
        return NULL;
    }
    mesh_hist_t *m = append();
    if (!m) {
        return NULL;
    }
    m->conv = *conv;
    m->conv.profile = conv_profile(conv);
    m->from = from;
    m->id = id;
    m->time_s = now_s;
    m->state = state;
    m->hops = (hops < 0) ? -1 : (int8_t)hops;
    snprintf(m->text, sizeof m->text, "%s", text);
    return m;
}

mesh_hist_t *mesh_msgs_add_rx(
    const mesh_conv_t *conv, uint32_t from, uint32_t id, uint32_t now_s, int hops, const char *text)
{
    return mesh_msgs_add_rx_ref(conv, from, id, now_s, hops, text, 0, false);
}

mesh_hist_t *mesh_msgs_add_rx_ref(const mesh_conv_t *conv, uint32_t from, uint32_t id, uint32_t now_s,
    int hops, const char *text, uint32_t reply_id, bool reaction)
{
    mesh_hist_t *m = add(conv, from, id, now_s, hops, text, MESH_MSG_RECEIVED);
    if (m) {
        m->reply_id = reply_id;
        m->reaction = reaction;
    }
    return m;
}

mesh_hist_t *mesh_msgs_add_tx(const mesh_conv_t *conv, uint32_t id, uint32_t now_s, const char *text)
{
    return mesh_msgs_add_tx_ref(conv, id, now_s, text, 0, false);
}

mesh_hist_t *mesh_msgs_add_tx_ref(
    const mesh_conv_t *conv, uint32_t id, uint32_t now_s, const char *text, uint32_t reply_id, bool reaction)
{
    mesh_hist_t *m = add(conv, 0, id, now_s, -1, text, MESH_MSG_SENDING);
    if (m) {
        m->reply_id = reply_id;
        m->reaction = reaction;
    }
    if (m) {
        m->tries = 1;
    }
    return m;
}

const mesh_hist_t *mesh_msgs_find(const mesh_conv_t *conv, uint32_t id)
{
    if (!conv || !id) {
        return NULL;
    }
    for (int i = s_count - 1; i >= 0; i--) {
        if (s_msgs[i].id == id && mesh_conv_same(&s_msgs[i].conv, conv)) {
            return &s_msgs[i];
        }
    }
    return NULL;
}

mesh_hist_t *mesh_msgs_page_find(uint32_t peer, uint32_t id, bool outgoing)
{
    for (int i = s_count - 1; i >= 0; i--) {
        mesh_hist_t *m = &s_msgs[i];
        if (m->paging && m->id == id && m->conv.dm && m->conv.node == peer &&
            (outgoing ? m->from == 0 : m->from == peer)) {
            return m;
        }
    }
    return NULL;
}

bool mesh_msgs_page_ack(uint32_t peer, uint32_t ack_id, bool delivered)
{
    for (int i = s_count - 1; i >= 0; i--) {
        mesh_hist_t *m = &s_msgs[i];
        if (!m->paging || !m->from || !m->page_confirmed || m->conv.node != peer ||
            m->page_ack_id != ack_id ||
            (m->page_ack_state != MESH_PAGE_ACK_QUEUED &&
                !(delivered && m->page_ack_state == MESH_PAGE_ACK_FAILED))) {
            continue;
        }
        m->page_ack_state = delivered ? MESH_PAGE_ACK_DELIVERED : MESH_PAGE_ACK_FAILED;
        m->page_notified = false;
        bump();
        return true;
    }
    return false;
}

bool mesh_msgs_set_ack_proof(uint32_t id, unsigned proof)
{
    if (proof > 3) {
        return false;
    }
    for (int i = s_count - 1; i >= 0; i--) {
        mesh_hist_t *m = &s_msgs[i];
        if (m->from || m->id != id || !m->conv.dm) {
            continue;
        }
        if (m->ack_proof == 1 || m->ack_proof == proof) {
            return false;
        }
        m->ack_proof = (uint8_t)proof;
        bump();
        return true;
    }
    return false;
}

void mesh_msgs_set_signature(uint32_t from, uint32_t id)
{
    for (int i = s_count - 1; i >= 0; i--) {
        mesh_hist_t *m = &s_msgs[i];
        if (m->from == from && m->id == id && !m->signature_verified) {
            m->signature_verified = true;
            bump();
            return;
        }
    }
}

bool mesh_msgs_ack(uint32_t id)
{
    for (int i = s_count - 1; i >= 0; i--) {
        if (s_msgs[i].id != id) {
            continue;
        }
        /* Only ours, and only while it is still waiting. A duplicate ack for
         * something already delivered is ordinary mesh noise, not an error, and
         * must not resurrect a message that was already given up on either --
         * that would make the screen flicker between states. */
        if (s_msgs[i].from != 0) {
            continue;
        }
        if (s_msgs[i].state != MESH_MSG_SENDING) {
            return false;
        }
        s_msgs[i].state = MESH_MSG_DELIVERED;
        bump();
        return true;
    }
    return false;
}

bool mesh_msgs_nak(uint32_t id)
{
    /* The mesh said it could not deliver this. That is a fact, and a worse one
     * to hide than to show: without it the message sat in SENDING until the
     * retries ran out, which is minutes of spinner for something already
     * refused. Same guards as the ack -- ours, and only while still waiting. */
    for (int i = s_count - 1; i >= 0; i--) {
        if (s_msgs[i].id != id) {
            continue;
        }
        if (s_msgs[i].from != 0) {
            continue;
        }
        if (s_msgs[i].state != MESH_MSG_SENDING) {
            return false;
        }
        s_msgs[i].state = MESH_MSG_UNACKED;
        bump();
        return true;
    }
    return false;
}

int mesh_msgs_retried(uint32_t id, int max_tries)
{
    for (int i = s_count - 1; i >= 0; i--) {
        if (s_msgs[i].id != id || s_msgs[i].from != 0) {
            continue;
        }
        if (s_msgs[i].state != MESH_MSG_SENDING) {
            return s_msgs[i].tries;
        }
        s_msgs[i].tries++;
        bump();
        /* A spinner that never stops is a worse answer than "this did not get
         * through". */
        if (max_tries > 0 && s_msgs[i].tries >= (uint8_t)max_tries) {
            s_msgs[i].state = MESH_MSG_UNACKED;
        }
        return s_msgs[i].tries;
    }
    return 0;
}

int mesh_msgs_prune(uint32_t now_s, uint32_t older_than_s)
{
    if (older_than_s == 0) {
        return 0;
    }
    int removed = 0;
    int w = 0;
    for (int r = 0; r < s_count; r++) {
        bool stale = false;
        /* Only look backwards: a timestamp in the future means the clock moved,
         * not that the message is old. */
        if (now_s >= s_msgs[r].time_s) {
            stale = !page_protected(&s_msgs[r]) && (now_s - s_msgs[r].time_s) > older_than_s;
        }
        if (stale) {
            removed++;
            continue;
        }
        if (w != r) {
            s_msgs[w] = s_msgs[r];
        }
        w++;
    }
    for (int i = w; i < s_count; i++) {
        memset(&s_msgs[i], 0, sizeof s_msgs[i]);
    }
    s_count = w;
    return removed;
}

int mesh_msgs_forget(const mesh_conv_t *conv)
{
    if (conv == NULL) {
        return 0;
    }
    int removed = 0;
    int w = 0;
    for (int r = 0; r < s_count; r++) {
        if (mesh_conv_same(&s_msgs[r].conv, conv)) {
            removed++;
            continue;
        }
        if (w != r) {
            s_msgs[w] = s_msgs[r];
        }
        w++;
    }
    for (int i = w; i < s_count; i++) {
        memset(&s_msgs[i], 0, sizeof s_msgs[i]);
    }
    s_count = w;
    bool mark_removed = false;
    for (int i = 0; i < s_read_n; i++) {
        if (!mesh_conv_same(&s_read[i].conv, conv)) {
            continue;
        }
        memmove(&s_read[i], &s_read[i + 1], (s_read_n - i - 1) * sizeof s_read[0]);
        memset(&s_read[--s_read_n], 0, sizeof s_read[0]);
        mark_removed = true;
        break;
    }
    if (removed > 0 || mark_removed) {
        bump();
    }
    return removed;
}

static int read_mark_index(const mesh_conv_t *conv)
{
    for (int i = 0; i < s_read_n; i++) {
        if (mesh_conv_same(&s_read[i].conv, conv)) {
            return i;
        }
    }
    return -1;
}

void mesh_msgs_mark_read(const mesh_conv_t *conv, uint32_t now_s)
{
    if (conv == NULL) {
        return;
    }
    uint32_t last_id = 0;
    for (int i = s_count - 1; i >= 0; i--) {
        if (s_msgs[i].state == MESH_MSG_RECEIVED && !s_msgs[i].reaction &&
            mesh_conv_same(&s_msgs[i].conv, conv)) {
            last_id = s_msgs[i].id;
            break;
        }
    }
    int i = read_mark_index(conv);
    if (i < 0 && s_read_n < READ_MARKS) {
        i = s_read_n++;
        s_read[i].conv = *conv;
        s_read[i].conv.profile = conv_profile(conv);
    }
    if (i < 0) {
        return;
    }
    /* When the thread is empty, a message arriving later in this same second
     * still counts as new. With a last packet id, position in the history is
     * exact even when many messages share a wall-clock second. */
    uint32_t at_s;
    if (last_id) {
        at_s = now_s;
    } else if (now_s) {
        at_s = now_s - 1;
    } else {
        at_s = 0;
    }
    if (s_read[i].at_s != at_s || s_read[i].at_id != last_id) {
        s_read[i].at_s = at_s;
        s_read[i].at_id = last_id;
        bump();
    }
    /* Out of marks: the conversation simply keeps counting from zero, which
     * over-reports rather than under-reports. Missing a message is worse than
     * seeing a badge that is too big. */
}

bool mesh_msgs_mark_read_through(const mesh_conv_t *conv, uint32_t id, uint32_t from)
{
    if (conv == NULL) {
        return false;
    }
    int target = -1;
    int remaining = 0;
    for (int j = 0; j < s_count; j++) {
        const mesh_hist_t *m = &s_msgs[j];
        if (!mesh_conv_same(&m->conv, conv) || m->state != MESH_MSG_RECEIVED || m->reaction ||
            m->sensor == MESH_SENSOR_STATE) {
            continue;
        }
        if (m->id == id && m->from == from) {
            target = j;
            remaining = 0;
        } else if (target >= 0) {
            remaining++;
        }
    }
    if (target < 0 || remaining >= mesh_msgs_unread(conv)) {
        return false;
    }
    int i = read_mark_index(conv);
    if (i < 0 && s_read_n < READ_MARKS) {
        i = s_read_n++;
        s_read[i].conv = *conv;
        s_read[i].conv.profile = conv_profile(conv);
    }
    if (i < 0) {
        return false;
    }
    s_read[i].at_s = s_msgs[target].time_s;
    s_read[i].at_id = id;
    bump();
    return true;
}

mesh_sensor_t mesh_sensor_classify(const char *text, int *state)
{
    if (text == NULL) {
        return MESH_SENSOR_EVENT;
    }
    const size_t n = strlen(text);
    size_t d = n;
    while (d > 0 && text[d - 1] >= '0' && text[d - 1] <= '9') {
        d--;
    }
    static const char tag[] = " state: ";
    const size_t tl = sizeof tag - 1;
    if (d < n && n - d <= 6 && d >= tl && memcmp(text + d - tl, tag, tl) == 0) {
        if (state) {
            *state = atoi(text + d);
        }
        return MESH_SENSOR_STATE;
    }
    return MESH_SENSOR_EVENT;
}

int mesh_msgs_unread(const mesh_conv_t *conv)
{
    if (conv == NULL) {
        return 0;
    }
    const int ri = read_mark_index(conv);
    const uint32_t since = ri < 0 ? 0 : s_read[ri].at_s;
    const uint32_t last_id = ri < 0 ? 0 : s_read[ri].at_id;
    bool marker_present = false;
    if (last_id) {
        for (int i = 0; i < s_count; i++) {
            if (s_msgs[i].id == last_id && s_msgs[i].state == MESH_MSG_RECEIVED &&
                mesh_conv_same(&s_msgs[i].conv, conv)) {
                marker_present = true;
                break;
            }
        }
    }
    bool after_id = !marker_present;
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        if (s_msgs[i].state != MESH_MSG_RECEIVED || s_msgs[i].reaction ||
            s_msgs[i].sensor == MESH_SENSOR_STATE) {
            continue;
        }
        if (!mesh_conv_same(&s_msgs[i].conv, conv)) {
            continue;
        }
        if (marker_present && !after_id) {
            if (s_msgs[i].id == last_id) {
                after_id = true;
            }
            continue;
        }
        if (marker_present || s_msgs[i].time_s > since) {
            n++;
        }
    }
    return n;
}

/* --- the card ------------------------------------------------------------ */

/* A message can contain a newline: the keyboard has one, and a note pasted into
 * a channel will carry them. Escaped rather than rejected, because refusing to
 * store a message somebody successfully sent would be the worst of both. */
static void escape(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 2 < cap; p++) {
        if (*p == '\n') {
            out[o++] = '\\';
            out[o++] = 'n';
        } else if (*p == '\\') {
            out[o++] = '\\';
            out[o++] = '\\';
        } else {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
}

static void unescape(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 1 < cap; p++) {
        if (*p == '\\' && p[1] == 'n') {
            out[o++] = '\n';
            p++;
        } else if (*p == '\\' && p[1] == '\\') {
            out[o++] = '\\';
            p++;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
}

/* The conversation is one token: "c3" for a channel, "d5a111d02" for a
 * direct, each followed by "@" and the radio profile in hex when there is one.
 * One field rather than two keeps the line shape fixed. */
static void conv_token(const mesh_conv_t *c, char *out, size_t cap)
{
    int n = c->dm ? snprintf(out, cap, "d%08x", (unsigned)c->node) : snprintf(out, cap, "c%u", c->channel);
    if (n > 0 && (size_t)n < cap && c->profile) {
        snprintf(out + n, cap - (size_t)n, "@%08x", (unsigned)c->profile);
    }
}

static bool conv_parse(const char *t, mesh_conv_t *c)
{
    memset(c, 0, sizeof *c);
    char *end = NULL;
    if (t[0] == 'd') {
        c->dm = true;
        c->node = (uint32_t)strtoul(t + 1, &end, 16);
    } else if (t[0] == 'c') {
        c->dm = false;
        c->channel = (uint8_t)strtoul(t + 1, &end, 10);
    } else {
        return false;
    }
    if (end && *end == '@') {
        c->profile = (uint32_t)strtoul(end + 1, NULL, 16);
    }
    return true;
}

/* Optional tokens between the fixed fields and the text, each recognised by
 * its own prefix, so a line written before a token existed still parses:
 * "v2:reply:reaction", "wp:id" for a shared waypoint, "al:1" for an alert,
 * "sn:1|2" for a detection sensor, then paging and security.
 *
 * A message whose OWN text begins with one of those prefixes would be read
 * back as that token -- and anybody on the mesh can send that text -- so it
 * always gets an explicit, empty token in front. */
static void msg_tokens(const mesh_hist_t *m, char *out, size_t cap)
{
    size_t used = 0;
    out[0] = '\0';
    if (m->reply_id || m->reaction || !strncmp(m->text, "v2:", 3)) {
        used += (size_t)snprintf(
            out + used, cap - used, "v2:%08x:%u ", (unsigned)m->reply_id, m->reaction ? 1u : 0u);
    }
    if (m->wp_id || !strncmp(m->text, "wp:", 3)) {
        used += (size_t)snprintf(out + used, cap - used, "wp:%08x ", (unsigned)m->wp_id);
    }
    if (m->alert || !strncmp(m->text, "al:", 3)) {
        used += (size_t)snprintf(out + used, cap - used, "al:%u ", m->alert ? 1u : 0u);
    }
    if (m->sensor || !strncmp(m->text, "sn:", 3)) {
        used += (size_t)snprintf(out + used, cap - used, "sn:%u ", (unsigned)m->sensor);
    }
    if (m->paging || !strncmp(m->text, "pg:", 3)) {
        used += (size_t)snprintf(out + used, cap - used, "pg:%u:%u:%u:%u:%u:%08x ", m->paging ? 1u : 0u,
            m->page_confirmed ? 1u : 0u, m->page_silenced ? 1u : 0u, m->page_ack_state,
            (unsigned)m->page_confirmed_s, (unsigned)m->page_ack_id);
    }
    if (m->signature_verified || m->ack_proof || !strncmp(m->text, "au:", 3)) {
        snprintf(out + used, cap - used, "au:%u:%u ", m->signature_verified ? 1u : 0u, m->ack_proof);
    }
}
/* WHERE THE READING GOT TO.
 *
 * The unread count is "received later than this mark". With the marks only
 * in RAM, opening the app after a restart would re-count every message
 * ever received as new: the badge back with the same number, on a
 * conversation that had been read, with nothing having arrived.
 *
 * Written first so a truncated file still carries them -- a lost message is
 * a lost message, but a lost mark makes every remaining one shout. */
static bool read_marks_format(char *out, size_t cap, size_t *used)
{
    for (int i = 0; i < s_read_n; i++) {
        char conv[32];
        conv_token(&s_read[i].conv, conv, sizeof conv);
        int n = snprintf(out + *used, cap - *used, "r %s %u %08x\n", conv, (unsigned)s_read[i].at_s,
            (unsigned)s_read[i].at_id);
        if (n < 0 || (size_t)n >= cap - *used) {
            return false;
        }
        *used += (size_t)n;
    }
    return true;
}
size_t mesh_msgs_format(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    int n = snprintf(out, cap,
        "# Aether Meshtastic messages.\n"
        "# paging-v1\n"
        "# security-v1\n"
        "# id conv from time state tries hops [v2:reply:reaction] text\n"
        "# r conv time   -- how far this conversation was read\n");
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    size_t used = (size_t)n;
    if (!read_marks_format(out, cap, &used)) {
        return 0;
    }
    for (int i = 0; i < s_count; i++) {
        const mesh_hist_t *m = &s_msgs[i];
        char esc[MESH_TEXT_MAX * 2 + 4];
        escape(m->text, esc, sizeof esc);
        char conv[32];
        conv_token(&m->conv, conv, sizeof conv);
        char tokens[160];
        msg_tokens(m, tokens, sizeof tokens);
        n = snprintf(out + used, cap - used, "%08x %s %08x %u %d %u %d %s%s\n", (unsigned)m->id, conv,
            (unsigned)m->from, (unsigned)m->time_s, (int)m->state, m->tries, (int)m->hops, tokens, esc);
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;   /* never truncate */
        }
        used += (size_t)n;
    }
    return used;
}

/* A read mark rather than a message. Distinguished by the leading "r ",
 * which no message line can produce: an id is eight hex digits. */
static bool read_mark_parse(const char *line)
{
    char rconv[32] = {0};
    unsigned at = 0;
    unsigned id = 0;
    mesh_conv_t rc;
    if (sscanf(line + 2, "%31s %u %x", rconv, &at, &id) != 3 || !conv_parse(rconv, &rc)) {
        return false;
    }
    if (s_read_n < READ_MARKS) {
        s_read[s_read_n].conv = rc;
        s_read[s_read_n].at_s = at;
        s_read[s_read_n].at_id = id;
        s_read_n++;
    }
    return true;
}
static const char *paging_token(mesh_hist_t *m, const char *body)
{
    unsigned page = 0;
    unsigned confirmed = 0;
    unsigned silenced = 0;
    unsigned ackstate = 0;
    unsigned at = 0;
    unsigned ack = 0;
    int meta_len = 0;
    if (sscanf(body, "pg:%u:%u:%u:%u:%u:%8x %n", &page, &confirmed, &silenced, &ackstate, &at, &ack,
            &meta_len) != 6 ||
        meta_len <= 0 || page > 1 || confirmed > 1 || silenced > 1 || ackstate > MESH_PAGE_ACK_FAILED) {
        return body;
    }
    m->paging = page != 0;
    m->page_confirmed = confirmed != 0;
    /* Old success receipts are history, not new notifications on every
     * boot. Incoming unresolved pages are announced quietly. */
    m->page_notified = m->paging && !m->from && m->page_confirmed;
    /* A restart never starts yesterday's sound again. */
    m->page_silenced = m->paging || silenced != 0;
    m->page_ack_state = (uint8_t)ackstate;
    if (m->paging && m->from && m->page_confirmed && (!ack || !ackstate)) {
        m->page_ack_state = MESH_PAGE_ACK_FAILED;
    }
    m->page_confirmed_s = at;
    m->page_ack_id = ack;
    return body + meta_len;
}
/* The optional tokens msg_tokens() writes, in its order; returns the text. */
static const char *msg_tokens_parse(
    mesh_hist_t *m, const char *body, bool paging_tokens, bool security_tokens)
{
    unsigned a = 0;
    unsigned b = 0;
    int meta_len = 0;
    if (sscanf(body, "v2:%8x:%u %n", &a, &b, &meta_len) == 2 && meta_len > 0 && b <= 1) {
        m->reply_id = a;
        m->reaction = b != 0;
        body += meta_len;
    }
    meta_len = 0;
    if (sscanf(body, "wp:%8x %n", &a, &meta_len) == 1 && meta_len > 0) {
        m->wp_id = a;
        body += meta_len;
    }
    meta_len = 0;
    if (sscanf(body, "al:%u %n", &a, &meta_len) == 1 && meta_len > 0 && a <= 1) {
        m->alert = a != 0;
        body += meta_len;
    }
    meta_len = 0;
    if (sscanf(body, "sn:%u %n", &a, &meta_len) == 1 && meta_len > 0 && a <= MESH_SENSOR_STATE) {
        m->sensor = (uint8_t)a;
        body += meta_len;
    }
    if (paging_tokens) {
        body = paging_token(m, body);
    }
    meta_len = 0;
    if (security_tokens && sscanf(body, "au:%u:%u %n", &a, &b, &meta_len) == 2 && meta_len > 0 && a <= 1 &&
        b <= 3) {
        m->signature_verified = a != 0;
        m->ack_proof = (uint8_t)b;
        body += meta_len;
    }
    return body;
}
static bool msg_line_parse(const char *line, bool paging_tokens, bool security_tokens)
{
    unsigned id = 0;
    unsigned from = 0;
    unsigned when = 0;
    unsigned tries = 0;
    char conv[32] = {0};
    int state = 0;
    int hops = -1;
    int consumed = 0;
    mesh_conv_t c;
    if (sscanf(line, "%8x %31s %8x %u %d %u %d %n", &id, conv, &from, &when, &state, &tries, &hops,
            &consumed) != 7 ||
        !conv_parse(conv, &c) || state < MESH_MSG_RECEIVED || state > MESH_MSG_UNACKED) {
        return false;
    }
    mesh_hist_t *m = append();
    if (!m) {
        return false;
    }
    m->id = id;
    m->conv = c;
    m->from = from;
    m->time_s = when;
    m->state = (mesh_msg_state_t)state;
    m->tries = (uint8_t)tries;
    m->hops = (hops < 0) ? -1 : (int8_t)hops;
    if (consumed > 0) {
        const char *body = msg_tokens_parse(m, line + consumed, paging_tokens, security_tokens);
        unescape(body, m->text, sizeof m->text);
    }
    /* A message left SENDING when the device was switched off is not still
     * being retried -- nothing is retrying it. Reloading it as SENDING
     * would show a spinner that can never finish. */
    if (m->state == MESH_MSG_SENDING) {
        m->state = MESH_MSG_UNACKED;
    }
    if (m->paging && !m->from && m->page_confirmed) {
        m->state = MESH_MSG_DELIVERED;
    }
    return true;
}
int mesh_msgs_parse(const char *text, int *bad_lines)
{
    mesh_msgs_clear();
    if (bad_lines) {
        *bad_lines = 0;
    }
    if (text == NULL) {
        return 0;
    }

    int bad = 0;
    bool paging_tokens = false;
    bool security_tokens = false;
    const char *p = text;
    while (*p) {
        char line[MESH_TEXT_MAX * 2 + 192];
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len >= sizeof line) {
            len = sizeof line - 1;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? nl + 1 : p + strlen(p);
        paging_tokens = paging_tokens || !strcmp(line, "# paging-v1");
        security_tokens = security_tokens || !strcmp(line, "# security-v1");
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        bool ok = line[0] == 'r' && line[1] == ' ' ? read_mark_parse(line)
                                                   : msg_line_parse(line, paging_tokens, security_tokens);
        bad += !ok;
    }

    adopt_profile();
    if (bad_lines) {
        *bad_lines = bad;
    }
    return s_count;
}

#ifndef MESH_MSGS_NO_STORE
#include "board.h"
#include "os_storage.h"

#define MSGS_TEXT_MAX (MESH_MSGS_MAX * (MESH_TEXT_MAX * 2 + 192) + 2048)

bool mesh_msgs_load(uint32_t now_s)
{
    mesh_msgs_clear();
    if (!board_sd_mounted()) {
        return false;
    }

    FILE *f = fopen(MESH_MSGS_PATH, "r");
    if (f == NULL) {
        return false;
    }
    EXT_RAM_BSS_ATTR static char text[MSGS_TEXT_MAX];
    const size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = '\0';

    mesh_msgs_parse(text, NULL);
    if (now_s != 0) {
        mesh_msgs_prune(now_s, MESH_MSG_STALE_S);
    }
    return true;
}

bool mesh_msgs_save(void)
{
    if (!board_sd_mounted()) {
        return false;
    }
    /* Same as the node list: /sdcard/Meshtastic does not create itself, and a
     * save that fails at fopen() has nobody to tell. */
    if (!os_storage_ensure_parent(MESH_MSGS_PATH)) {
        return false;
    }
    EXT_RAM_BSS_ATTR static char text[MSGS_TEXT_MAX];
    const size_t n = mesh_msgs_format(text, sizeof text);
    if (n == 0) {
        return false;
    }

    const char *tmp = MESH_MSGS_PATH ".tmp";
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
    remove(MESH_MSGS_PATH);
    return rename(tmp, MESH_MSGS_PATH) == 0;
}
#endif
