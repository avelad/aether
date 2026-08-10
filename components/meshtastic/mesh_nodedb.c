#include "mesh_nodedb.h"

#include <stdio.h>
#include <string.h>

static mesh_node_t s_nodes[MESH_NODES_MAX];
static int         s_count;

void mesh_nodedb_clear(void)
{
    memset(s_nodes, 0, sizeof s_nodes);
    s_count = 0;
}

int mesh_nodedb_count(void) { return s_count; }

mesh_node_t *mesh_nodedb_at(int index)
{
    if (index < 0 || index >= s_count) return NULL;
    return &s_nodes[index];
}

mesh_node_t *mesh_nodedb_find(uint32_t num)
{
    for (int i = 0; i < s_count; i++) {
        if (s_nodes[i].num == num) return &s_nodes[i];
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
    if (a->favourite != b->favourite) return a->favourite;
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
 * Never a favourite. A favourite that vanished the moment the mesh got busy
 * would be the opposite of pinned, and on a 107-node mesh "busy" is normal.
 * Returns -1 when everything is a favourite, in which case the new node is
 * simply not recorded -- which is honest, and rarer than filling the table with
 * strangers and losing the nodes somebody chose.
 */
static int victim(void)
{
    int worst = -1;
    for (int i = 0; i < s_count; i++) {
        if (s_nodes[i].favourite) continue;
        if (worst < 0 || s_nodes[i].last_heard_s < s_nodes[worst].last_heard_s) {
            worst = i;
        }
    }
    return worst;
}

mesh_node_t *mesh_nodedb_heard(uint32_t num, uint32_t now_s,
                               int16_t rssi, float snr, int hops)
{
    /* Node 0 and the broadcast address are not nodes. Letting either into the
     * list would put a permanent phantom at the top of it. */
    if (num == 0 || num == MESH_NODE_BROADCAST) return NULL;

    mesh_node_t *n = mesh_nodedb_find(num);

    if (n == NULL) {
        int slot;
        if (s_count < MESH_NODES_MAX) {
            slot = s_count++;
        } else {
            slot = victim();
            if (slot < 0) return NULL;      /* all favourites; keep them */
        }
        memset(&s_nodes[slot], 0, sizeof s_nodes[slot]);
        s_nodes[slot].num = num;
        s_nodes[slot].hops = -1;
        n = &s_nodes[slot];
    }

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
     * read as "unknown" and hide the bug. A negative control found that the
     * lower guard alone was a no-op, since (int8_t)(-1) is already -1. */
    n->hops = (hops < 0) ? -1 : (int8_t)((hops > MESH_HOP_MAX) ? MESH_HOP_MAX : hops);

    move_to_place((int)(n - s_nodes));
    /* The entry moved, so find it again rather than returning a stale pointer
     * into the array -- which is the sort of thing that works until the table
     * has two entries in it. */
    return mesh_nodedb_find(num);
}

int mesh_nodedb_prune(uint32_t now_s, uint32_t older_than_s)
{
    if (older_than_s == 0) return 0;      /* "never forget" is a legal setting */

    int removed = 0;
    int w = 0;
    for (int r = 0; r < s_count; r++) {
        const mesh_node_t *n = &s_nodes[r];

        bool stale = false;
        if (!n->favourite) {
            /* Only look backwards. A timestamp in the future means the clock
             * moved, not that the node is old, and treating it as age would
             * empty the whole list on one SNTP step. */
            if (now_s >= n->last_heard_s) {
                stale = (now_s - n->last_heard_s) > older_than_s;
            }
        }

        if (stale) { removed++; continue; }
        if (w != r) s_nodes[w] = s_nodes[r];
        w++;
    }

    /* The survivors kept their relative order, which was already the display
     * order, so nothing needs re-sorting. */
    for (int i = w; i < s_count; i++) memset(&s_nodes[i], 0, sizeof s_nodes[i]);
    s_count = w;
    return removed;
}

bool mesh_nodedb_set_favourite(uint32_t num, bool on)
{
    mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL) return false;
    if (n->favourite == on) return true;
    n->favourite = on;
    move_to_place((int)(n - s_nodes));
    return true;
}

const char *mesh_nodedb_name(const mesh_node_t *n, char *buf, size_t cap)
{
    if (n == NULL || buf == NULL || cap == 0) return "";
    if (n->long_name[0]) return n->long_name;
    if (n->short_name[0]) return n->short_name;
    /* Meshtastic's own way of writing a node that has not introduced itself,
     * so it can be read out loud against somebody else's screen. */
    snprintf(buf, cap, "!%08x", (unsigned)n->num);
    return buf;
}
