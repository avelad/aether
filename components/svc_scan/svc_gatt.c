#include "svc_gatt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static gatt_result_t s_r;
static uint32_t      s_seq;
static bool          s_busy;

/* ---------------------------------------------------------------- helpers */

static void set_err(gatt_err_t e, const char *text)
{
    s_r.err = e;
    snprintf(s_r.err_text, sizeof s_r.err_text, "%s", text ? text : "");
}

/* A characteristic value arrives as hex. Most of the ones worth showing are
 * UTF-8 strings; the rest stay hex. Deciding by content rather than by UUID
 * means an unknown vendor characteristic that happens to hold text still reads
 * as text, and a "string" full of binary does not turn the screen into noise. */
static void decode_value(const char *hex, char *out, size_t cap)
{
    size_t n = strlen(hex) / 2;
    if (n == 0) { out[0] = '\0'; return; }

    /* Try text first. */
    size_t w = 0;
    bool printable = true;
    for (size_t i = 0; i < n && w + 1 < cap; i++) {
        unsigned v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) { printable = false; break; }
        if (v == 0) continue;                       /* trailing NULs are common */
        if (v < 0x20 || v == 0x7f) { printable = false; break; }
        out[w++] = (char)v;
    }
    /* At least TWO characters before calling it text. A single printable byte
     * is almost always a number: battery level 50 is 0x32, which is the ASCII
     * '2', and the GATT tree duly showed "2" for a device on 50 %. */
    if (printable && w > 1) { out[w] = '\0'; return; }

    /* Otherwise the raw bytes, truncated to fit. */
    w = 0;
    for (size_t i = 0; i < n && w + 3 < cap; i++) {
        unsigned v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) break;
        w += (size_t)snprintf(out + w, cap - w, "%02x", v);
    }
    out[w] = '\0';
}

static void copy_field(char *dst, size_t cap, const char *val)
{
    snprintf(dst, cap, "%s", val);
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
    FILE *f = fopen(path, "w");
    if (!f) return;
    if (arg) fprintf(f, "REQ\t%u\t%s\t%s\n", (unsigned)s_seq, verb, arg);
    else     fprintf(f, "REQ\t%u\t%s\n", (unsigned)s_seq, verb);
    fclose(f);
}

static bool field(const char *line, int idx, char *buf, size_t cap)
{
    const char *p = line;
    for (int i = 0; i < idx; i++) {
        p = strchr(p, '\t');
        if (!p) return false;
        p++;
    }
    const char *end = strchr(p, '\t');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    while (len && (p[len - 1] == '\n' || p[len - 1] == '\r')) len--;
    if (len >= cap) len = cap - 1;
    memcpy(buf, p, len);
    buf[len] = '\0';
    return true;
}

static int find_svc(const char *uuid)
{
    for (uint8_t i = 0; i < s_r.svc_count; i++)
        if (strcmp(s_r.svc[i].uuid, uuid) == 0) return i;
    return -1;
}

static void note_known(const char *name, const char *decoded, const char *hex)
{
    if      (!strcmp(name, "manufacturer")) copy_field(s_r.manufacturer, GATT_VAL_LEN, decoded);
    else if (!strcmp(name, "model"))        copy_field(s_r.model,        GATT_VAL_LEN, decoded);
    else if (!strcmp(name, "serial"))       copy_field(s_r.serial,       GATT_VAL_LEN, decoded);
    else if (!strcmp(name, "firmware"))     copy_field(s_r.firmware,     GATT_VAL_LEN, decoded);
    else if (!strcmp(name, "hardware"))     copy_field(s_r.hardware,     GATT_VAL_LEN, decoded);
    else if (!strcmp(name, "software"))     copy_field(s_r.software,     GATT_VAL_LEN, decoded);
    else if (!strcmp(name, "battery")) {
        /* One byte, 0-100. It arrives as hex, and reading it as text would turn
         * 87 % into whatever 0x57 happens to be. */
        unsigned v = 0;
        if (sscanf(hex, "%2x", &v) == 1 && v <= 100) {
            s_r.has_battery = true;
            s_r.battery = (uint8_t)v;
        }
    }
}

static void read_gatt(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s.gatt", feed_base());
    FILE *f = fopen(path, "r");
    if (!f) return;

    gatt_result_t r = {0};
    memcpy(r.addr, s_r.addr, 6);
    memcpy(r.live_uuid, s_r.live_uuid, sizeof r.live_uuid);
    r.state = GATT_IDLE;

    gatt_result_t save = s_r;
    s_r = r;

    char line[768], f1[64], f2[GATT_UUID_LEN], f3[GATT_UUID_LEN], f4[256];
    bool mine = false;

    while (fgets(line, sizeof line, f)) {
        if (line[0] != 'G') continue;
        if (!field(line, 1, f1, sizeof f1)) continue;
        if ((uint32_t)atoi(f1) != s_seq) continue;    /* an older request */
        mine = true;
        if (!field(line, 2, f1, sizeof f1)) continue;

        if (!strcmp(f1, "state")) {
            field(line, 3, f2, sizeof f2);
            if      (!strcmp(f2, "connecting"))  s_r.state = GATT_CONNECTING;
            else if (!strcmp(f2, "discovering")) s_r.state = GATT_DISCOVERING;
            else if (!strcmp(f2, "reading"))     s_r.state = GATT_READING;
            else if (!strcmp(f2, "done"))        s_r.state = GATT_DONE;
            else if (!strcmp(f2, "live"))        s_r.state = GATT_LIVE;
            else if (!strcmp(f2, "failed"))      s_r.state = GATT_FAILED;
            else if (!strcmp(f2, "cancelled"))   s_r.state = GATT_CANCELLED;
        } else if (!strcmp(f1, "svc")) {
            if (s_r.svc_count < GATT_MAX_SVC && field(line, 3, f2, sizeof f2)) {
                snprintf(s_r.svc[s_r.svc_count].uuid, GATT_UUID_LEN, "%s", f2);
                s_r.svc[s_r.svc_count].first_chr = s_r.chr_count;
                s_r.svc_count++;
            }
        } else if (!strcmp(f1, "chr")) {
            if (s_r.chr_count < GATT_MAX_CHR &&
                field(line, 3, f2, sizeof f2) && field(line, 4, f3, sizeof f3)) {
                int si = find_svc(f2);
                gatt_chr_t *c = &s_r.chr[s_r.chr_count];
                snprintf(c->uuid, GATT_UUID_LEN, "%s", f3);
                c->svc = (uint8_t)(si < 0 ? 0 : si);
                c->props = 0;
                if (field(line, 5, f4, sizeof f4)) {
                    if (strchr(f4, 'R')) c->props |= GATT_PROP_READ;
                    if (strchr(f4, 'W')) c->props |= GATT_PROP_WRITE;
                    if (strchr(f4, 'N')) c->props |= GATT_PROP_NOTIFY;
                }
                s_r.chr_count++;
                if (si >= 0) s_r.svc[si].chr_count++;
            }
        } else if (!strcmp(f1, "val")) {
            if (field(line, 3, f2, sizeof f2) && field(line, 5, f4, sizeof f4)) {
                char dec[GATT_VAL_LEN];
                decode_value(f4, dec, sizeof dec);
                char name[64];
                field(line, 4, name, sizeof name);
                note_known(name, dec, f4);
                for (uint8_t i = 0; i < s_r.chr_count; i++) {
                    if (strcmp(s_r.chr[i].uuid, f2) == 0) {
                        s_r.chr[i].has_value = true;
                        snprintf(s_r.chr[i].value, GATT_VAL_LEN, "%s", dec);
                        break;
                    }
                }
                if (strcmp(s_r.live_uuid, f2) == 0) {
                    snprintf(s_r.live_value, GATT_VAL_LEN, "%s", dec);
                    s_r.live_updates++;
                }
            }
        } else if (!strcmp(f1, "readerr")) {
            field(line, 3, f2, sizeof f2);
            field(line, 4, f4, sizeof f4);
            /* The common refusal, and the one worth naming on screen. */
            if (strstr(f4, "uthenticat") || strstr(f4, "ncryption") ||
                strstr(f4, "uthoriz")) s_r.auth_refused = true;
            for (uint8_t i = 0; i < s_r.chr_count; i++)
                if (strcmp(s_r.chr[i].uuid, f2) == 0) { s_r.chr[i].read_failed = true; break; }
        } else if (!strcmp(f1, "progress")) {
            if (field(line, 3, f2, sizeof f2)) s_r.read_done  = (uint8_t)atoi(f2);
            if (field(line, 4, f3, sizeof f3)) s_r.read_total = (uint8_t)atoi(f3);
        } else if (!strcmp(f1, "err")) {
            field(line, 3, f2, sizeof f2);
            field(line, 4, f4, sizeof f4);
            if      (!strcmp(f2, "gone"))     set_err(GATT_ERR_GONE, f4);
            else if (!strcmp(f2, "connect"))  set_err(GATT_ERR_CONNECT, f4);
            else if (!strcmp(f2, "timeout"))  set_err(GATT_ERR_TIMEOUT, f4);
            else if (!strcmp(f2, "discover")) set_err(GATT_ERR_DISCOVER, f4);
            else if (!strcmp(f2, "dropped"))  set_err(GATT_ERR_DROPPED, f4);
            else                              set_err(GATT_ERR_OTHER, f4);
        }
    }
    fclose(f);

    /* A refused read is more informative than whatever generic error followed
     * it: "it wants pairing" is actionable, "link lost" is not. */
    if (s_r.auth_refused && s_r.err != GATT_ERR_AUTH)
        set_err(GATT_ERR_AUTH, "insufficient authentication");

    if (!mine) s_r = save;      /* the bridge has not answered this one yet */
}

bool svc_gatt_available(void) { return true; }

#else  /* ESP_PLATFORM */

/* The board has no request channel until the C6 link carries one. The UI asks
 * before offering the button, so nothing pretends to be possible. */
bool svc_gatt_available(void) { return false; }

#endif

/* ------------------------------------------------------------------- API */

void svc_gatt_request(const uint8_t addr[6])
{
    if (!addr) return;
    memset(&s_r, 0, sizeof s_r);
    memcpy(s_r.addr, addr, 6);
    s_r.state = GATT_CONNECTING;
    s_seq++;
    s_busy = true;

#ifndef ESP_PLATFORM
    char hex[16];
    snprintf(hex, sizeof hex, "%02x%02x%02x%02x%02x%02x",
             addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
    write_cmd("connect", hex);
#else
    set_err(GATT_ERR_OTHER, "no link");
    s_r.state = GATT_FAILED;
    s_busy = false;
#endif
}

void svc_gatt_live(const char *chr_uuid)
{
    if (!chr_uuid || s_r.state != GATT_DONE) return;
    snprintf(s_r.live_uuid, sizeof s_r.live_uuid, "%s", chr_uuid);
    s_r.live_value[0] = '\0';
    s_r.live_updates = 0;
    s_r.state = GATT_LIVE;
#ifndef ESP_PLATFORM
    s_seq++;
    write_cmd("live", chr_uuid);
#endif
}

void svc_gatt_cancel(void)
{
#ifndef ESP_PLATFORM
    s_seq++;
    write_cmd("cancel", NULL);
#endif
    s_busy = false;
    if (s_r.state == GATT_CONNECTING || s_r.state == GATT_DISCOVERING ||
        s_r.state == GATT_READING    || s_r.state == GATT_LIVE)
        s_r.state = GATT_CANCELLED;
    s_r.live_uuid[0] = '\0';
}

void svc_gatt_poll(uint32_t now_ms)
{
    (void)now_ms;
#ifndef ESP_PLATFORM
    if (s_r.state == GATT_IDLE) return;
    read_gatt();
#endif
    if (s_r.state == GATT_DONE || s_r.state == GATT_FAILED ||
        s_r.state == GATT_CANCELLED) s_busy = false;
}

const gatt_result_t *svc_gatt_result(void) { return &s_r; }
uint32_t svc_gatt_seq(void) { return s_seq; }
bool svc_gatt_busy(void) { return s_busy; }
