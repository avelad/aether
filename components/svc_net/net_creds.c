#include "net_creds.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os_store.h"

static net_cred_t s_e[NET_CREDS_MAX];
static int        s_n;

void net_creds_clear(void) { memset(s_e, 0, sizeof s_e); s_n = 0; }
int  net_creds_count(void) { return s_n; }

const net_cred_t *net_creds_at(int index)
{
    return (index >= 0 && index < s_n) ? &s_e[index] : NULL;
}

const net_cred_t *net_creds_find(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') return NULL;
    for (int i = 0; i < s_n; i++)
        if (strcmp(s_e[i].ssid, ssid) == 0) return &s_e[i];
    return NULL;
}

bool net_creds_put(const char *ssid, const char *password,
                   const char *identity, const char *username, uint32_t now_s)
{
    if (ssid == NULL || ssid[0] == '\0') return false;

    net_cred_t *e = NULL;
    for (int i = 0; i < s_n; i++)
        if (strcmp(s_e[i].ssid, ssid) == 0) { e = &s_e[i]; break; }

    if (e == NULL) {
        if (s_n < NET_CREDS_MAX) {
            e = &s_e[s_n++];
        } else {
            /* Oldest out. Not least-recently-joined: we do not track joins, and
             * inventing a number to sort by would be worse than the honest
             * "the one you added longest ago". */
            int oldest = 0;
            for (int i = 1; i < s_n; i++)
                if (s_e[i].saved_at_s < s_e[oldest].saved_at_s) oldest = i;
            e = &s_e[oldest];
        }
        memset(e, 0, sizeof *e);
        snprintf(e->ssid, sizeof e->ssid, "%s", ssid);
    }
    /* NOTE THAT THE MEMSET IS INSIDE THE BRANCH, and that autoconnect depends
     * on it being there. Re-saving a network -- which the join screen does on
     * every attempt, right or wrong -- must not quietly untick a box somebody
     * ticked. A password that changed is the same network, and so is its
     * choice about rejoining. */

    snprintf(e->password, sizeof e->password, "%s", password ? password : "");
    snprintf(e->identity, sizeof e->identity, "%s", identity ? identity : "");
    snprintf(e->username, sizeof e->username, "%s", username ? username : "");
    e->saved_at_s = now_s;
    return true;
}

bool net_creds_set_auto(const char *ssid, bool on)
{
    if (ssid == NULL) return false;
    for (int i = 0; i < s_n; i++) {
        if (strcmp(s_e[i].ssid, ssid) != 0) continue;
        s_e[i].autoconnect = on;
        return true;
    }
    return false;
}

bool net_creds_auto(const char *ssid)
{
    const net_cred_t *c = net_creds_find(ssid);
    return c != NULL && c->autoconnect;
}

bool net_creds_forget(const char *ssid)
{
    if (ssid == NULL) return false;
    for (int i = 0; i < s_n; i++) {
        if (strcmp(s_e[i].ssid, ssid) != 0) continue;
        s_e[i] = s_e[--s_n];
        /* Wiped, not just unlinked. The slot is about to be reused and a
         * password left in it would be written out on the next save. */
        memset(&s_e[s_n], 0, sizeof s_e[s_n]);
        return true;
    }
    return false;
}

/* --- the file ----------------------------------------------------------- */

#define CREDS_TEXT_MAX (NET_CREDS_MAX * 240 + 256)

static void put_clean(char *out, size_t cap, const char *src)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < cap; i++)
        out[j++] = (src[i] == '\t' || src[i] == '\n' || src[i] == '\r') ? ' ' : src[i];
    out[j] = '\0';
}

size_t net_creds_format(char *out, size_t cap)
{
    if (out == NULL || cap == 0) return 0;
    int n = snprintf(out, cap,
                     "# Aether saved Wi-Fi networks.\n"
                     "#\n"
                     "# THESE PASSWORDS ARE IN PLAIN TEXT. NVS encryption is the\n"
                     "# prerequisite and it needs a board -- see net_creds.h and\n"
                     "# ARCHITECTURE 7.8. Anyone who can read this flash can read them.\n"
                     "#\n"
                     "# ssid\tsaved\tpassword\tidentity\tusername\tauto\n");
    if (n < 0 || (size_t)n >= cap) return 0;
    size_t used = (size_t)n;

    for (int i = 0; i < s_n; i++) {
        char ss[NET_SSID_MAX], pw[NET_PASS_MAX];
        char id[NET_IDENT_MAX], un[NET_IDENT_MAX];
        put_clean(ss, sizeof ss, s_e[i].ssid);
        put_clean(pw, sizeof pw, s_e[i].password);
        put_clean(id, sizeof id, s_e[i].identity);
        put_clean(un, sizeof un, s_e[i].username);

        /* `auto` LAST, AND THAT IS WHAT MAKES OLD RECORDS SAFE. take() yields an
         * empty string for a field that is not there, which reads as 0, which
         * is off -- so a device that saved its networks before this existed
         * keeps them and rejoins none of them. */
        n = snprintf(out + used, cap - used, "%s\t%u\t%s\t%s\t%s\t%u\n",
                     ss, (unsigned)s_e[i].saved_at_s, pw, id, un,
                     s_e[i].autoconnect ? 1u : 0u);
        if (n < 0 || (size_t)n >= cap - used) return 0;   /* never a partial line */
        used += (size_t)n;
    }
    return used;
}

static const char *take(const char *p, char *out, size_t cap)
{
    size_t j = 0;
    while (*p && *p != '\t' && *p != '\n' && *p != '\r') {
        if (j + 1 < cap) out[j++] = *p;
        p++;
    }
    out[j] = '\0';
    return (*p == '\t') ? p + 1 : p;
}

int net_creds_parse(const char *text, int *bad_out)
{
    net_creds_clear();
    if (bad_out) *bad_out = 0;
    if (text == NULL) return 0;

    int bad = 0;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        const size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len == 0 || p[0] == '#') { p += len + (eol ? 1 : 0); continue; }
        if (s_n >= NET_CREDS_MAX) break;

        char line[512];
        const size_t take_n = len < sizeof line - 1 ? len : sizeof line - 1;
        memcpy(line, p, take_n);
        line[take_n] = '\0';
        p += len + (eol ? 1 : 0);

        net_cred_t e;
        memset(&e, 0, sizeof e);
        const char *q = take(line, e.ssid, sizeof e.ssid);
        /* An entry with no SSID is not a network. */
        if (e.ssid[0] == '\0') { bad++; continue; }

        char fld[32];
        q = take(q, fld, sizeof fld);
        e.saved_at_s = (uint32_t)strtoul(fld, NULL, 10);
        q = take(q, e.password, sizeof e.password);
        q = take(q, e.identity, sizeof e.identity);
        q = take(q, e.username, sizeof e.username);
        (void)take(q, fld, sizeof fld);
        e.autoconnect = (fld[0] == '1');

        s_e[s_n++] = e;
    }
    if (bad_out) *bad_out = bad;
    return s_n;
}

/* ==========================================================================
 * Where they are kept
 *
 * NVS, AS ONE BLOB OF THE SAME TEXT. The format above does not change and
 * neither do its tests: what moved is only which store holds the bytes.
 *
 * WHY MOVE AT ALL, GIVEN IT IS STILL NOT ENCRYPTED. Because it is the half of
 * the debt that can be paid without burning anything. Encrypted NVS is a
 * Kconfig option plus one eFuse key block; with the passwords already inside
 * NVS, turning it on later is a rebuild. With them in a LittleFS file it would
 * have been a data migration on a device somebody is using, written at the
 * moment we least want to be writing one. The eFuse decision is deferred on
 * purpose -- see the note at the top of this file's header -- and this is the
 * work that decision does not block.
 *
 * ONE BLOB RATHER THAN SIXTEEN ENTRIES, which is the less NVS-shaped of the two
 * and the right one here. Sixteen entries would put the storage layer in charge
 * of a table the format layer already owns -- and the parser, the formatter and
 * their host tests are the part of this file that has actually been proven.
 * ========================================================================== */

#ifndef NET_CREDS_NO_STORE
#include "nvs.h"
#include "nvs_flash.h"

#define CREDS_NS  "aether"
#define CREDS_KEY "wifi"

bool net_creds_load(void)
{
    net_creds_clear();

    static char text[CREDS_TEXT_MAX];
    nvs_handle_t h;
    if (nvs_open(CREDS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof text - 1;
        const esp_err_t rc = nvs_get_blob(h, CREDS_KEY, text, &n);
        nvs_close(h);
        if (rc == ESP_OK) {
            text[n] = '\0';
            net_creds_parse(text, NULL);
            return true;
        }
    }

    /* NOTHING IN NVS: look where they used to live, once.
     *
     * A device that has been joining networks has a /store/wifi.txt full of
     * them, and losing somebody's saved passwords because the storage moved is
     * exactly the kind of upgrade nobody forgives. Read it, write it where it
     * belongs now, and delete it -- so the plaintext file does not linger after
     * the thing that reads it has stopped looking. */
    if (!os_store_ready()) return false;
    const int n = os_store_read(NET_CREDS_PATH, text, sizeof text - 1);
    if (n < 0) return false;              /* nothing saved anywhere is not an error */
    text[n] = '\0';
    net_creds_parse(text, NULL);
    if (net_creds_save()) os_store_remove(NET_CREDS_PATH);
    return true;
}

bool net_creds_save(void)
{
    static char text[CREDS_TEXT_MAX];
    const size_t n = net_creds_format(text, sizeof text);
    if (n == 0) return false;

    nvs_handle_t h;
    if (nvs_open(CREDS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    const esp_err_t rc = nvs_set_blob(h, CREDS_KEY, text, n);
    if (rc == ESP_OK) nvs_commit(h);
    nvs_close(h);
    return rc == ESP_OK;
}
#endif  /* !NET_CREDS_NO_STORE */
