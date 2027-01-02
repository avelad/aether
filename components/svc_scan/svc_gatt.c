#include "svc_gatt.h"

#include "rid_link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef ESP_PLATFORM
#include <time.h>
#endif

/* THE PROTOCOL SAYS THESE NUMBERS ARE THE SAME ONES. Both firmwares compile
 * rid_link, so this is where that is checked rather than believed: insert a
 * state in the middle of gatt_state_t and the build stops here, instead of the
 * screen quietly reporting "reading" for a walk that has finished. */
_Static_assert((int)RID_LINK_GATT_ST_IDLE == (int)GATT_IDLE, "gatt state drift");
_Static_assert((int)RID_LINK_GATT_ST_DONE == (int)GATT_DONE, "gatt state drift");
_Static_assert((int)RID_LINK_GATT_ST_LIVE == (int)GATT_LIVE, "gatt state drift");
_Static_assert((int)RID_LINK_GATT_ST_CANCELLED == (int)GATT_CANCELLED, "gatt state drift");
_Static_assert((int)RID_LINK_GATT_ER_AUTH == (int)GATT_ERR_AUTH, "gatt error drift");
_Static_assert((int)RID_LINK_GATT_ER_OTHER == (int)GATT_ERR_OTHER, "gatt error drift");
_Static_assert(RID_LINK_GATT_PROP_NOTIFY == GATT_PROP_NOTIFY, "gatt prop drift");
_Static_assert(RID_LINK_GATT_MAX_SVC == GATT_MAX_SVC, "the wire may not describe a bigger tree");
_Static_assert(RID_LINK_GATT_MAX_CHR == GATT_MAX_CHR, "the wire may not describe a bigger tree");
_Static_assert(RID_LINK_GATT_TEXT_MAX >= GATT_UUID_LEN - 1, "a 128-bit UUID must fit a record");

static gatt_result_t s_r;
static uint32_t s_seq;
static bool s_busy;
static bool s_accept;
static uint8_t s_addr_type;
#ifndef ESP_PLATFORM
static uint32_t s_wait_since;
#endif

/* A restarted simulator must not adopt the bridge's previous answer.
 * A deterministic base is reserved for isolated recorded-data tests. */
static void sequence_init(void)
{
#ifndef ESP_PLATFORM
    static bool initialized;
    if (initialized) {
        return;
    }
    initialized = true;
    const char *base = getenv("AETHER_GATT_SEQUENCE_BASE");
    if (base) {
        s_seq = (uint32_t)strtoul(base, NULL, 10);
    } else {
        struct timespec now = {0};
        timespec_get(&now, TIME_UTC);
        s_seq = (uint32_t)now.tv_sec ^ (uint32_t)now.tv_nsec;
    }
#endif
}

/* ---------------------------------------------------------------- helpers */

static void set_err(gatt_err_t e, const char *text)
{
    s_r.err = e;
    /* A PRECISION, NOT A PLAIN %s. The failure text comes off the link and may
     * be exactly as long as this field, and a bare "%s" there is a truncation
     * the compiler is right to refuse: what is wanted is "as much as fits". */
    snprintf(s_r.err_text, sizeof s_r.err_text, "%.*s", (int)(sizeof s_r.err_text - 1), text ? text : "");
}

/* A characteristic value arrives as hex. Most of the ones worth showing are
 * UTF-8 strings; the rest stay hex. Deciding by content rather than by UUID
 * means an unknown vendor characteristic that happens to hold text still reads
 * as text, and a "string" full of binary does not turn the screen into noise. */
static void decode_value(const char *hex, char *out, size_t cap)
{
    size_t n = strlen(hex) / 2;
    if (n == 0) {
        out[0] = '\0';
        return;
    }

    /* Try text first. */
    size_t w = 0;
    bool printable = true;
    for (size_t i = 0; i < n && w + 1 < cap; i++) {
        unsigned v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) {
            printable = false;
            break;
        }
        if (v == 0) {
            continue;                       /* trailing NULs are common */
        }
        if (v < 0x20 || v == 0x7f) {
            printable = false;
            break;
        }
        out[w++] = (char)v;
    }
    /* At least TWO characters before calling it text. A single printable byte
     * is almost always a number: battery level 50 is 0x32, which is the ASCII
     * '2', and the GATT tree duly showed "2" for a device on 50 %. */
    if (printable && w > 1) {
        out[w] = '\0';
        return;
    }

    /* Otherwise the raw bytes, truncated to fit. */
    w = 0;
    for (size_t i = 0; i < n && w + 3 < cap; i++) {
        unsigned v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) {
            break;
        }
        w += (size_t)snprintf(out + w, cap - w, "%02x", v);
    }
    out[w] = '\0';
}

/* A live packet, from its hex. */
static void take_live(const char *hex)
{
    unsigned v = 0;
    s_r.live_len = 0;
    while (s_r.live_len < GATT_LIVE_LEN && sscanf(hex + (size_t)s_r.live_len * 2, "%2x", &v) == 1) {
        s_r.live_data[s_r.live_len++] = (uint8_t)v;
    }
    s_r.live_updates++;
}

static void copy_field(char *dst, size_t cap, const char *val)
{
    snprintf(dst, cap, "%s", val);
}

/* KEYED ON THE UUID, NOT ON A NAME. The bridge sends a name alongside; the
 * co-processor does not, and should not -- a chip that forwards raw
 * advertisements has no business deciding which characteristic is a "model".
 * The UUID is what both sources genuinely have, so it is what this reads, and
 * the two paths cannot drift into recognising different devices. */
static void note_known(const char *uuid, const char *decoded, const char *hex)
{
    if (!strcmp(uuid, "2A29")) {
        copy_field(s_r.manufacturer, GATT_VAL_LEN, decoded);
    } else if (!strcmp(uuid, "2A24")) {
        copy_field(s_r.model, GATT_VAL_LEN, decoded);
    } else if (!strcmp(uuid, "2A25")) {
        copy_field(s_r.serial, GATT_VAL_LEN, decoded);
    } else if (!strcmp(uuid, "2A26")) {
        copy_field(s_r.firmware, GATT_VAL_LEN, decoded);
    } else if (!strcmp(uuid, "2A27")) {
        copy_field(s_r.hardware, GATT_VAL_LEN, decoded);
    } else if (!strcmp(uuid, "2A28")) {
        copy_field(s_r.software, GATT_VAL_LEN, decoded);
    } else if (!strcmp(uuid, "2A19")) {
        /* One byte, 0-100. It arrives as hex, and reading it as text would turn
         * 87 % into whatever 0x57 happens to be. */
        unsigned v = 0;
        if (sscanf(hex, "%2x", &v) == 1 && v <= 100) {
            s_r.has_battery = true;
            s_r.battery = (uint8_t)v;
        }
    }
}

/* ------------------------------------------------------------- host source */
#ifndef ESP_PLATFORM

static const char *feed_base(void)
{
    const char *p = getenv("AETHER_SCAN_FEED");
    return p ? p : "/tmp/aether_scan_feed.txt";
}

static void write_cmd(const char *verb, const char *arg)
{
    char path[512];
    snprintf(path, sizeof path, "%s.cmd", feed_base());
    char temporary[520];
    snprintf(temporary, sizeof temporary, "%s.tmp", path);
    FILE *f = fopen(temporary, "w");
    if (!f) {
        return;
    }
    if (arg) {
        fprintf(f, "REQ\t%u\t%s\t%s\n", (unsigned)s_seq, verb, arg);
    } else {
        fprintf(f, "REQ\t%u\t%s\n", (unsigned)s_seq, verb);
    }
    if (fclose(f) == 0) {
        rename(temporary, path);
    } else {
        remove(temporary);
    }
}

static int find_svc(const char *uuid)
{
    for (uint8_t i = 0; i < s_r.svc_count; i++) {
        if (strcmp(s_r.svc[i].uuid, uuid) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_chr(const char *uuid)
{
    for (uint8_t i = 0; i < s_r.chr_count; i++) {
        if (strcmp(s_r.chr[i].uuid, uuid) == 0) {
            return i;
        }
    }
    return -1;
}

static bool field(const char *line, int idx, char *buf, size_t cap)
{
    const char *p = line;
    for (int i = 0; i < idx; i++) {
        p = strchr(p, '\t');
        if (!p) {
            return false;
        }
        p++;
    }
    const char *end = strchr(p, '\t');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    while (len && (p[len - 1] == '\n' || p[len - 1] == '\r')) {
        len--;
    }
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(buf, p, len);
    buf[len] = '\0';
    return true;
}

static void read_gatt(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s.gatt", feed_base());
    FILE *f = fopen(path, "r");
    if (!f) {
        return;
    }

    /* A walk's file holds the whole answer, so it is read from nothing. A live
     * one holds only its own packets: the tree is the walk's. */
    gatt_result_t save = s_r;
    if (s_r.live_uuid[0]) {
        s_r.live_updates = 0;
    } else {
        s_r = (gatt_result_t){.state = GATT_IDLE};
        memcpy(s_r.addr, save.addr, 6);
    }

    char line[768], f1[64], f2[GATT_UUID_LEN], f3[GATT_UUID_LEN], f4[256];
    bool mine = false;

    while (fgets(line, sizeof line, f)) {
        if (line[0] != 'G') {
            continue;
        }
        if (!field(line, 1, f1, sizeof f1)) {
            continue;
        }
        if ((uint32_t)strtoul(f1, NULL, 10) != s_seq) {
            continue;    /* an older request */
        }
        mine = true;
        if (!field(line, 2, f1, sizeof f1)) {
            continue;
        }

        if (!strcmp(f1, "state")) {
            field(line, 3, f2, sizeof f2);
            if (!strcmp(f2, "connecting")) {
                s_r.state = GATT_CONNECTING;
            } else if (!strcmp(f2, "discovering")) {
                s_r.state = GATT_DISCOVERING;
            } else if (!strcmp(f2, "reading")) {
                s_r.state = GATT_READING;
            } else if (!strcmp(f2, "done")) {
                s_r.state = GATT_DONE;
            } else if (!strcmp(f2, "live")) {
                s_r.state = GATT_LIVE;
            } else if (!strcmp(f2, "failed")) {
                s_r.state = GATT_FAILED;
            } else if (!strcmp(f2, "cancelled")) {
                s_r.state = GATT_CANCELLED;
            }
        } else if (!strcmp(f1, "svc")) {
            if (s_r.svc_count < GATT_MAX_SVC && field(line, 3, f2, sizeof f2)) {
                snprintf(s_r.svc[s_r.svc_count].uuid, GATT_UUID_LEN, "%s", f2);
                s_r.svc[s_r.svc_count].first_chr = s_r.chr_count;
                s_r.svc_count++;
            }
        } else if (!strcmp(f1, "chr")) {
            if (s_r.chr_count < GATT_MAX_CHR && field(line, 3, f2, sizeof f2) &&
                field(line, 4, f3, sizeof f3)) {
                int si = find_svc(f2);
                gatt_chr_t *c = &s_r.chr[s_r.chr_count];
                snprintf(c->uuid, GATT_UUID_LEN, "%s", f3);
                c->svc = (uint8_t)(si < 0 ? 0 : si);
                c->props = 0;
                if (field(line, 5, f4, sizeof f4)) {
                    if (strchr(f4, 'R')) {
                        c->props |= GATT_PROP_READ;
                    }
                    if (strchr(f4, 'W')) {
                        c->props |= GATT_PROP_WRITE;
                    }
                    if (strchr(f4, 'N')) {
                        c->props |= GATT_PROP_NOTIFY;
                    }
                }
                s_r.chr_count++;
                if (si >= 0) {
                    s_r.svc[si].chr_count++;
                }
            }
        } else if (!strcmp(f1, "val") && s_r.live_uuid[0]) {
            if (field(line, 3, f2, sizeof f2) && !strcmp(f2, s_r.live_uuid) &&
                field(line, 5, f4, sizeof f4)) {
                take_live(f4);
            }
        } else if (!strcmp(f1, "val")) {
            if (field(line, 3, f2, sizeof f2) && field(line, 5, f4, sizeof f4)) {
                char dec[GATT_VAL_LEN];
                decode_value(f4, dec, sizeof dec);
                note_known(f2, dec, f4);
                const int ci = find_chr(f2);
                if (ci >= 0) {
                    s_r.chr[ci].has_value = true;
                    snprintf(s_r.chr[ci].value, GATT_VAL_LEN, "%s", dec);
                }
            }
        } else if (!strcmp(f1, "readerr")) {
            field(line, 3, f2, sizeof f2);
            field(line, 4, f4, sizeof f4);
            /* The common refusal, and the one worth naming on screen. */
            if (strstr(f4, "uthenticat") || strstr(f4, "ncryption") || strstr(f4, "uthoriz")) {
                s_r.auth_refused = true;
            }
            const int ci = find_chr(f2);
            if (ci >= 0) {
                s_r.chr[ci].read_failed = true;
            }
        } else if (!strcmp(f1, "progress")) {
            if (field(line, 3, f2, sizeof f2)) {
                s_r.read_done = (uint8_t)atoi(f2);
            }
            if (field(line, 4, f3, sizeof f3)) {
                s_r.read_total = (uint8_t)atoi(f3);
            }
        } else if (!strcmp(f1, "err")) {
            field(line, 3, f2, sizeof f2);
            field(line, 4, f4, sizeof f4);
            if (!strcmp(f2, "gone")) {
                set_err(GATT_ERR_GONE, f4);
            } else if (!strcmp(f2, "connect")) {
                set_err(GATT_ERR_CONNECT, f4);
            } else if (!strcmp(f2, "timeout")) {
                set_err(GATT_ERR_TIMEOUT, f4);
            } else if (!strcmp(f2, "discover")) {
                set_err(GATT_ERR_DISCOVER, f4);
            } else if (!strcmp(f2, "dropped")) {
                set_err(GATT_ERR_DROPPED, f4);
            } else {
                set_err(GATT_ERR_OTHER, f4);
            }
        }
    }
    fclose(f);

    /* A refused read is more informative than whatever generic error followed
     * it: "it wants pairing" is actionable, "link lost" is not. */
    if (!s_r.live_uuid[0] && s_r.auth_refused && s_r.err != GATT_ERR_AUTH) {
        set_err(GATT_ERR_AUTH, "insufficient authentication");
    }

    if (!mine) {
        s_r = save;      /* the bridge has not answered this one yet */
    }
}

bool svc_gatt_available(void)
{
    return true;
}

#else  /* ESP_PLATFORM */

/* -------------------------------------------------------------- the link
 *
 * The co-processor streams the walk in pieces and this folds them into the
 * same gatt_result_t the bridge fills. INCREMENTAL, not rebuilt: the host
 * source can re-read its whole file every tick because the file holds the
 * whole answer, and a stream does not -- a record arrives once and is gone.
 *
 * Everything here runs on the UI task. svc_scan's link task appends records to
 * the observation ring and drain_link() hands them over from svc_scan_poll(),
 * which is the same thread that reads s_r to draw with. */
#include "scan_table.h"
#include "svc_scan.h"
#include "coproc.h"

/* HOW LONG SILENCE IS ALLOWED TO LAST.
 *
 * The co-processor times its own steps out and says so, and its error is the
 * better one -- "it would not answer" beats "nothing happened". This is for
 * when there is no co-processor to produce an error: a link that dropped
 * mid-walk, or a chip running firmware older than the request class, which
 * answers "unknown request 0x06" into its own log and nothing to this end.
 * Without it that screen sits on "Connecting" for as long as somebody looks
 * at it.
 *
 * Longer than the far side's own limits (8 s to connect, 6 s a step) so its
 * account of the failure arrives first whenever it can. */
#define LINK_SILENCE_MS 12000

static uint32_t s_records;      /* bumped by every piece that arrives */
static uint32_t s_heard_at;     /* when the count last changed */
static uint32_t s_heard_n;

bool svc_gatt_available(void)
{
    return coproc_is_up();
}

static void gatt_send(uint8_t op, const void *arg, size_t len)
{
    if (!svc_scan_link_request(op, arg, len) && op != RID_LINK_REQ_GATT_CANCEL) {
        set_err(GATT_ERR_OTHER, "the radio request could not be queued");
        s_r.state = GATT_FAILED;
        s_busy = s_accept = false;
    }
}

void svc_gatt_ingest(const rid_link_gatt_t *g)
{
    if (!g || !s_accept) {
        return;
    }

    /* A SEQUENCE NUMBER IS THE WHOLE DEFENCE against a walk's answers landing
     * in the next walk's device. The wire carries one byte of it; that is 256
     * walks between collisions, and a record that old has crossed a link whose
     * far end reboots in under two seconds. */
    if (g->seq != (uint8_t)s_seq) {
        return;
    }
    s_records++;

    char text[RID_LINK_GATT_TEXT_MAX + 1];
    const uint8_t n = g->len > RID_LINK_GATT_TEXT_MAX ? RID_LINK_GATT_TEXT_MAX : g->len;
    if (n) {
        memcpy(text, g->text, n);
    }
    text[n] = '\0';

    switch (g->kind) {
    case RID_LINK_GATT_STATE:
        if (g->a > GATT_CANCELLED) {
            return;
        }
        s_r.state = (gatt_state_t)g->a;
        if (g->b != GATT_ERR_NONE) {
            set_err((gatt_err_t)g->b, text);
        }
        break;

    case RID_LINK_GATT_SVC:
        if (s_r.svc_count >= GATT_MAX_SVC) {
            return;
        }
        snprintf(s_r.svc[s_r.svc_count].uuid, GATT_UUID_LEN, "%.*s", GATT_UUID_LEN - 1, text);
        s_r.svc[s_r.svc_count].first_chr = s_r.chr_count;
        s_r.svc[s_r.svc_count].chr_count = 0;
        s_r.svc_count++;
        break;

    case RID_LINK_GATT_CHR: {
        if (s_r.chr_count >= GATT_MAX_CHR) {
            return;
        }
        gatt_chr_t *c = &s_r.chr[s_r.chr_count];
        memset(c, 0, sizeof *c);
        snprintf(c->uuid, GATT_UUID_LEN, "%.*s", GATT_UUID_LEN - 1, text);
        c->svc = g->b < s_r.svc_count ? g->b : 0;
        c->props = g->props;
        /* THE FIRST CHARACTERISTIC FIXES first_chr, NOT THE SERVICE RECORD.
         * The co-processor lists every service before any characteristic, so
         * setting it when the service arrived left it 0 for all of them. The
         * characteristics do arrive in service order, so each run is whole. */
        if (g->b < s_r.svc_count) {
            if (s_r.svc[g->b].chr_count == 0) {
                s_r.svc[g->b].first_chr = (uint8_t)s_r.chr_count;
            }
            s_r.svc[g->b].chr_count++;
        }
        s_r.chr_count++;
        break;
    }

    case RID_LINK_GATT_VAL: {
        if (g->a >= s_r.chr_count) {
            return;
        }
        gatt_chr_t *c = &s_r.chr[g->a];
        if (g->b & RID_LINK_GATT_V_HAS) {
            char dec[GATT_VAL_LEN];
            decode_value(text, dec, sizeof dec);
            c->has_value = true;
            snprintf(c->value, GATT_VAL_LEN, "%s", dec);
            note_known(c->uuid, dec, text);
        } else {
            c->read_failed = true;
            if (g->b & RID_LINK_GATT_V_AUTH) {
                s_r.auth_refused = true;
            }
        }
        break;
    }

    case RID_LINK_GATT_LIVE: {
        if (g->a >= s_r.chr_count) {
            return;
        }
        if (strcmp(s_r.chr[g->a].uuid, s_r.live_uuid) != 0) {
            return;
        }
        take_live(text);
        break;
    }

    case RID_LINK_GATT_PROG:
        s_r.read_done = g->a;
        s_r.read_total = g->b;
        break;

    default:
        break;
    }

    /* Same rule as the bridge's: a refused read is more informative than
     * whatever generic failure followed it. */
    if (!s_r.live_uuid[0] && s_r.auth_refused && s_r.err != GATT_ERR_AUTH) {
        set_err(GATT_ERR_AUTH, "insufficient authentication");
    }
}

#endif

/* ------------------------------------------------------------------- API */

void svc_gatt_request(const uint8_t addr[6], uint8_t addr_type)
{
    if (!addr) {
        return;
    }
    sequence_init();
    if (s_busy) {
        svc_gatt_cancel();
    }
    memset(&s_r, 0, sizeof s_r);
    memcpy(s_r.addr, addr, 6);
    s_addr_type = addr_type;
    s_r.state = GATT_CONNECTING;
    s_seq++;
    s_busy = true;
    s_accept = true;
#ifdef ESP_PLATFORM
    s_records = s_heard_n = 0;
    s_heard_at = 0;             /* armed on the first poll, which owns the clock */
#endif

#ifndef ESP_PLATFORM
    /* The bridge finds the device by address: CoreBluetooth never discloses an
     * address type, or an address at all. */
    s_wait_since = 0;
    (void)s_addr_type;
    char hex[16];
    snprintf(
        hex, sizeof hex, "%02x%02x%02x%02x%02x%02x", addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
    write_cmd("connect", hex);
#else
    /* THE TYPE IS NOT COSMETIC. A connection to a random address made as a
     * public one goes to a device that does not exist: the same six bytes mean
     * different things depending on it, and the failure is a timeout rather
     * than a refusal, so it looks like the device is simply gone.
     *
     * TRANSLATED HERE, because the table's vocabulary is richer than the
     * radio's. scan_addr_type_t distinguishes static from resolvable from
     * non-resolvable because tracker detection needs to (§11.9.5); a Bluetooth
     * controller has exactly two kinds, public and random, and everything that
     * is not public is random. */
    uint8_t arg[8] = {
        (uint8_t)s_seq,
        (uint8_t)(addr_type == SCAN_ADDR_PUBLIC ? 0 : 1),
    };
    memcpy(arg + 2, addr, 6);
    gatt_send(RID_LINK_REQ_GATT_CONNECT, arg, sizeof arg);
#endif
}

void svc_gatt_live(const char *chr_uuid)
{
    if (!chr_uuid || s_busy || (s_r.state != GATT_DONE && !s_r.live_uuid[0])) {
        return;
    }
    if (strcmp(s_r.live_uuid, chr_uuid) != 0) {
        snprintf(s_r.live_uuid, sizeof s_r.live_uuid, "%s", chr_uuid);
        s_r.live_len = 0;
    }
    s_r.live_updates = 0;
    s_r.err = GATT_ERR_NONE;
    s_r.err_text[0] = '\0';
    s_r.state = GATT_CONNECTING;
    s_seq++;
    s_busy = s_accept = true;
#ifndef ESP_PLATFORM
    s_wait_since = 0;
    write_cmd("live", chr_uuid);
#else
    s_records = s_heard_n = 0;
    s_heard_at = 0;
    uint8_t arg[1 + GATT_UUID_LEN];
    arg[0] = (uint8_t)s_seq;
    size_t n = strlen(chr_uuid);
    if (n > GATT_UUID_LEN - 1) {
        n = GATT_UUID_LEN - 1;
    }
    memcpy(arg + 1, chr_uuid, n);
    gatt_send(RID_LINK_REQ_GATT_LIVE, arg, n + 1);
#endif
}

void svc_gatt_cancel(void)
{
    if (s_r.state == GATT_IDLE || s_r.state == GATT_CANCELLED) {
        return;
    }
    s_accept = false;
#ifndef ESP_PLATFORM
    s_seq++;
    write_cmd("cancel", NULL);
#else
    /* Sent whatever this end believes, because the two ends can disagree: the
     * screen closing is exactly when a record saying "done" may still be in
     * flight, and a co-processor left holding a connection is a radio that
     * never goes back to listening. */
    const uint8_t arg = 0;
    gatt_send(RID_LINK_REQ_GATT_CANCEL, &arg, 1);
    s_seq++;
#endif
    s_busy = false;
    if (s_r.state == GATT_CONNECTING || s_r.state == GATT_DISCOVERING || s_r.state == GATT_READING ||
        s_r.state == GATT_LIVE) {
        s_r.state = GATT_CANCELLED;
    }
}

void svc_gatt_live_stop(void)
{
    if (!s_r.live_uuid[0]) {
        return;
    }
    svc_gatt_cancel();
    s_r.live_uuid[0] = '\0';
    s_r.live_len = 0;
    s_r.live_updates = 0;
    s_r.state = GATT_DONE;
    set_err(s_r.auth_refused ? GATT_ERR_AUTH : GATT_ERR_NONE,
        s_r.auth_refused ? "insufficient authentication" : NULL);
}

void svc_gatt_poll(uint32_t now_ms)
{
    (void)now_ms;
#ifndef ESP_PLATFORM
    if (!s_accept) {
        return;
    }
    gatt_result_t previous = s_r;
    read_gatt();
    if (!s_wait_since || memcmp(&previous, &s_r, sizeof s_r)) {
        s_wait_since = now_ms;
    } else if (s_busy && s_r.state != GATT_LIVE && (uint32_t)(now_ms - s_wait_since) > 25000) {
        svc_gatt_cancel();
        set_err(GATT_ERR_TIMEOUT, "the Bluetooth bridge did not answer");
        s_r.state = GATT_FAILED;
    }
#else
    /* THE RECORDS COME IN ON THE SCANNER'S RING, so draining it is how a walk
     * makes progress. Doing it here rather than relying on whichever app
     * timer happens to be alive means the screen that asked for the walk is
     * the one that advances it -- and it advances between being told to
     * redraw and redrawing, in that order, on the same tick. Polling the
     * scanner more often is what every app with a list already does. */
    svc_scan_poll(now_ms);

    /* A sensor may be quiet for as long as it likes: only its link can be lost. */
    if (s_r.state == GATT_LIVE) {
        if (!coproc_is_up()) {
            set_err(GATT_ERR_DROPPED, "the co-processor is gone");
            s_r.state = GATT_FAILED;
        }
    } else if (s_busy) {
        if (s_records != s_heard_n) {
            s_heard_n = s_records;
            s_heard_at = now_ms;
        } else if (s_heard_at == 0) {
            s_heard_at = now_ms;
        } else if ((uint32_t)(now_ms - s_heard_at) > LINK_SILENCE_MS) {
            set_err(GATT_ERR_TIMEOUT, "the co-processor did not answer");
            svc_gatt_cancel();
            s_r.state = GATT_FAILED;
        }
    }
#endif
    if (s_r.state == GATT_DONE || s_r.state == GATT_FAILED || s_r.state == GATT_CANCELLED) {
        s_busy = false;
        s_accept = false;
    }
}

void svc_gatt_discard(void)
{
    svc_gatt_cancel();
    memset(&s_r, 0, sizeof s_r);
    s_busy = s_accept = false;
}

const gatt_result_t *svc_gatt_result(void)
{
    return &s_r;
}
uint32_t svc_gatt_seq(void)
{
    sequence_init();
    return s_seq;
}
bool svc_gatt_busy(void)
{
    return s_busy;
}
