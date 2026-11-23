#include "ident_cache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ident_t s_e[IDENT_MAX];
static int s_n;

void ident_cache_clear(void)
{
    memset(s_e, 0, sizeof s_e);
    s_n = 0;
}
int ident_cache_count(void)
{
    return s_n;
}

ident_t *ident_cache_at(int index)
{
    return (index >= 0 && index < s_n) ? &s_e[index] : NULL;
}

ident_t *ident_cache_find(const uint8_t addr[6])
{
    if (addr == NULL) {
        return NULL;
    }
    for (int i = 0; i < s_n; i++) {
        if (memcmp(s_e[i].addr, addr, 6) == 0) {
            return &s_e[i];
        }
    }
    return NULL;
}

/* Copy only when there is something to copy. A second walk that failed to read
 * a field must leave the field the first walk got — the alternative is that
 * retrying makes things worse, which nobody expects. */
static void set_if(char *dst, size_t cap, const char *src)
{
    if (src == NULL || src[0] == '\0') {
        return;
    }
    snprintf(dst, cap, "%s", src);
}

/* The stalest by last confirmation. Not by walk time: a device walked in
 * January and heard this morning is live, and one walked yesterday and never
 * heard again is not. */
static int stalest(void)
{
    int worst = 0;
    for (int i = 1; i < s_n; i++) {
        if (s_e[i].confirmed_at_s < s_e[worst].confirmed_at_s) {
            worst = i;
        }
    }
    return worst;
}

ident_t *ident_cache_put(const uint8_t addr[6], uint32_t now_s, const char *manufacturer, const char *model,
    const char *serial, const char *firmware, const char *hardware, bool has_battery, uint8_t battery)
{
    if (addr == NULL) {
        return NULL;
    }

    ident_t *e = ident_cache_find(addr);
    if (e == NULL) {
        if (s_n < IDENT_MAX) {
            e = &s_e[s_n++];
        } else {
            e = &s_e[stalest()];
        }
        memset(e, 0, sizeof *e);
        memcpy(e->addr, addr, 6);
    }

    set_if(e->manufacturer, sizeof e->manufacturer, manufacturer);
    set_if(e->model, sizeof e->model, model);
    set_if(e->serial, sizeof e->serial, serial);
    set_if(e->firmware, sizeof e->firmware, firmware);
    set_if(e->hardware, sizeof e->hardware, hardware);

    if (has_battery) {
        e->has_battery = true;
        e->battery = battery > 100 ? 100 : battery;
        e->battery_at_s = now_s;
    }
    e->walked_at_s = now_s;
    e->confirmed_at_s = now_s;
    return e;
}

void ident_cache_touch(const uint8_t addr[6], uint32_t now_s)
{
    ident_t *e = ident_cache_find(addr);
    if (e != NULL) {
        e->confirmed_at_s = now_s;
    }
}

bool ident_cache_forget(const uint8_t addr[6])
{
    ident_t *e = ident_cache_find(addr);
    if (e == NULL) {
        return false;
    }
    *e = s_e[--s_n];
    memset(&s_e[s_n], 0, sizeof s_e[s_n]);
    return true;
}

uint32_t ident_battery_age_s(const ident_t *e, uint32_t now_s)
{
    if (e == NULL || !e->has_battery) {
        return UINT32_MAX;
    }
    /* A reading stamped in the future means the clock moved, not that the
     * reading is from tomorrow. Reporting 0 says "just now", which is wrong by
     * at most the size of the clock step; reporting the unsigned difference
     * would say "136 years" and look like corruption. */
    if (e->battery_at_s > now_s) {
        return 0;
    }
    return now_s - e->battery_at_s;
}

/* --- the file ----------------------------------------------------------- */

/* Tab-separated, one device per line, in the order the struct declares. Tabs
 * and not spaces because every one of these fields is a manufacturer's free
 * text and "Nordic Semiconductor ASA" has spaces in it. A tab does not appear
 * in a Device Information string in practice, and any that did is stripped on
 * the way in rather than trusted. */
#define IDENT_TEXT_MAX (IDENT_MAX * 200 + 128)

static void put_clean(char *out, size_t cap, const char *src)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < cap; i++) {
        /* A tab would split one device into two fields; a newline would split
         * it into two lines, and the second would fail to parse and vanish. */
        out[j++] = (src[i] == '\t' || src[i] == '\n' || src[i] == '\r') ? ' ' : src[i];
    }
    out[j] = '\0';
}

size_t ident_cache_format(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    int n = snprintf(out, cap,
        "# Aether BLE identity cache. Read once over GATT, kept so\n"
        "# it never has to be read again -- see ident_cache.h.\n"
        "# addr\twalked\tconfirmed\tbatt\tbatt_at\tmanuf\tmodel\tserial\tfw\thw\n");
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    size_t used = (size_t)n;

    for (int i = 0; i < s_n; i++) {
        const ident_t *e = &s_e[i];
        char mf[IDENT_STR_MAX], md[IDENT_STR_MAX], sr[IDENT_STR_MAX];
        char fw[IDENT_STR_MAX], hw[IDENT_STR_MAX];
        put_clean(mf, sizeof mf, e->manufacturer);
        put_clean(md, sizeof md, e->model);
        put_clean(sr, sizeof sr, e->serial);
        put_clean(fw, sizeof fw, e->firmware);
        put_clean(hw, sizeof hw, e->hardware);

        n = snprintf(out + used, cap - used, "%02x%02x%02x%02x%02x%02x\t%u\t%u\t%d\t%u\t%s\t%s\t%s\t%s\t%s\n",
            e->addr[0], e->addr[1], e->addr[2], e->addr[3], e->addr[4], e->addr[5], (unsigned)e->walked_at_s,
            (unsigned)e->confirmed_at_s, e->has_battery ? (int)e->battery : -1, (unsigned)e->battery_at_s, mf,
            md, sr, fw, hw);
        /* Never a partial line: a truncated last entry would load as a device
         * with somebody else's serial number. */
        if (n < 0 || (size_t)n >= cap - used) {
            return 0;
        }
        used += (size_t)n;
    }
    return used;
}

/* Copy up to the next tab or end of line. Returns the position after it. */
static const char *take(const char *p, char *out, size_t cap)
{
    size_t j = 0;
    while (*p && *p != '\t' && *p != '\n' && *p != '\r') {
        if (j + 1 < cap) {
            out[j++] = *p;
        }
        p++;
    }
    out[j] = '\0';
    return (*p == '\t') ? p + 1 : p;
}

int ident_cache_parse(const char *text, int *bad_out)
{
    ident_cache_clear();
    if (bad_out) {
        *bad_out = 0;
    }
    if (text == NULL) {
        return 0;
    }

    int bad = 0;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        const size_t len = eol ? (size_t)(eol - p) : strlen(p);

        if (len == 0 || p[0] == '#') {
            p += len + (eol ? 1 : 0);
            continue;
        }
        if (s_n >= IDENT_MAX) {
            break;
        }

        char line[512];
        const size_t take_n = len < sizeof line - 1 ? len : sizeof line - 1;
        memcpy(line, p, take_n);
        line[take_n] = '\0';
        p += len + (eol ? 1 : 0);

        ident_t e;
        memset(&e, 0, sizeof e);
        char fld[64];
        const char *q = take(line, fld, sizeof fld);

        unsigned b[6];
        if (sscanf(fld, "%2x%2x%2x%2x%2x%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
            bad++;
            continue;
        }
        for (int i = 0; i < 6; i++) {
            e.addr[i] = (uint8_t)b[i];
        }

        q = take(q, fld, sizeof fld);
        e.walked_at_s = (uint32_t)strtoul(fld, NULL, 10);
        q = take(q, fld, sizeof fld);
        e.confirmed_at_s = (uint32_t)strtoul(fld, NULL, 10);
        q = take(q, fld, sizeof fld);
        const long batt = strtol(fld, NULL, 10);
        /* -1 is the file's way of writing "no reading". Anything outside 0..100
         * is a corrupt line, not a battery: clamping would invent a level. */
        if (batt >= 0 && batt <= 100) {
            e.has_battery = true;
            e.battery = (uint8_t)batt;
        } else if (batt != -1) {
            bad++;
            continue;
        }
        q = take(q, fld, sizeof fld);
        e.battery_at_s = (uint32_t)strtoul(fld, NULL, 10);

        q = take(q, e.manufacturer, sizeof e.manufacturer);
        q = take(q, e.model, sizeof e.model);
        q = take(q, e.serial, sizeof e.serial);
        q = take(q, e.firmware, sizeof e.firmware);
        (void)take(q, e.hardware, sizeof e.hardware);

        s_e[s_n++] = e;
    }
    if (bad_out) {
        *bad_out = bad;
    }
    return s_n;
}

/* --- storage ------------------------------------------------------------ */

#include "os_store.h"

bool ident_cache_load(void)
{
    ident_cache_clear();
    if (!os_store_ready()) {
        return false;
    }

    static char text[IDENT_TEXT_MAX];
    const int n = os_store_read(IDENT_PATH, text, sizeof text - 1);
    if (n < 0) {
        return false;              /* no file yet is not an error */
    }
    text[n] = '\0';
    ident_cache_parse(text, NULL);
    return true;
}

bool ident_cache_save(void)
{
    if (!os_store_ready()) {
        return false;
    }
    static char text[IDENT_TEXT_MAX];
    const size_t n = ident_cache_format(text, sizeof text);
    if (n == 0) {
        return false;
    }
    return os_store_write(IDENT_PATH, text, n);
}
