/*
 * The content-line format, lifted out of vcard.c unchanged.
 *
 * Every comment below was written against a real failure. They are kept
 * verbatim because the reasoning is what stops the next person "simplifying"
 * the folding test back into a bug.
 */
#include "dirfmt.h"

#include <string.h>

static char up(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

bool dirfmt_ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        if (up(*a) != up(*b)) {
            return false;
        }
    }
    return *a == *b;
}

bool dirfmt_ihas(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (!n) {
        return true;
    }
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && up(hay[i]) == up(needle[i])) {
            i++;
        }
        if (i == n) {
            return true;
        }
    }
    return false;
}

/* --- decoding ------------------------------------------------------------- */

static int hexval(char c)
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

void dirfmt_decode_qp(char *s)
{
    char *w = s;
    for (const char *r = s; *r;) {
        if (*r == '=' && hexval(r[1]) >= 0 && hexval(r[2]) >= 0) {
            *w++ = (char)(hexval(r[1]) * 16 + hexval(r[2]));
            r += 3;
        } else if (*r == '_') {          /* only legal in headers, but seen */
            *w++ = ' ';
            r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

void dirfmt_decode_b64(char *s)
{
    static const char *A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *w = s;
    unsigned acc = 0;
    int bits = 0;
    for (const char *r = s; *r; r++) {
        const char *p = (*r == '=') ? NULL : strchr(A, *r);
        if (!p || !*r) {
            continue;
        }
        acc = (acc << 6) | (unsigned)(p - A);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            *w++ = (char)((acc >> bits) & 0xff);
        }
    }
    *w = '\0';
}

void dirfmt_unescape(char *s)
{
    char *w = s;
    for (const char *r = s; *r;) {
        if (*r != '\\' || !r[1]) {
            *w++ = *r++;
            continue;
        }
        r++;
        switch (*r) {
        case 'n':
        case 'N':
            *w++ = '\n';
            break;
        default:
            *w++ = *r;
            break;   /* \, \; \\ and anything else */
        }
        r++;
    }
    *w = '\0';
}

void dirfmt_component(const char *value, int idx, char *out, size_t max)
{
    int at = 0;
    size_t o = 0;
    out[0] = '\0';
    for (const char *r = value; *r; r++) {
        if (*r == '\\' && r[1]) {
            if (at == idx && o + 2 < max) {
                out[o++] = *r;
                out[o++] = r[1];
            }
            r++;
            continue;
        }
        if (*r == ';') {
            if (++at > idx) {
                break;
            }
            continue;
        }
        if (at == idx && o + 1 < max) {
            out[o++] = *r;
        }
    }
    out[o] = '\0';
    dirfmt_unescape(out);
}

bool dirfmt_escape(const char *s, char *out, size_t max)
{
    size_t w = 0;
    for (const char *r = s; *r; r++) {
        if (w + 3 >= max) {
            out[w] = '\0';
            return false;
        }
        if (*r == '\\' || *r == ',' || *r == ';') {
            out[w++] = '\\';
        } else if (*r == '\n') {
            out[w++] = '\\';
            out[w++] = 'n';
            continue;
        } else if (*r == '\r') {
            continue;
        }
        out[w++] = *r;
    }
    out[w] = '\0';
    return true;
}

/* --- the logical-line reader ---------------------------------------------- */

/* One physical line, without its terminator. Returns false at the end. */
static bool phys_line(dirfmt_reader_t *r, const char **s, size_t *n)
{
    if (r->p >= r->end) {
        return false;
    }
    const char *start = r->p;
    while (r->p < r->end && *r->p != '\n' && *r->p != '\r') {
        r->p++;
    }
    *s = start;
    *n = (size_t)(r->p - start);
    if (r->p < r->end && *r->p == '\r') {
        r->p++;
    }
    if (r->p < r->end && *r->p == '\n') {
        r->p++;
    }
    return true;
}

bool dirfmt_line(dirfmt_reader_t *r, char *buf, size_t max, bool *trunc)
{
    const char *s;
    size_t n;
    size_t o = 0;
    if (!phys_line(r, &s, &n)) {
        return false;
    }
    if (n >= max) {
        n = max - 1;
        if (trunc) {
            *trunc = true;
        }
    }
    memcpy(buf, s, n);
    o = n;
    buf[o] = '\0';

    for (;;) {
        /* A QP soft break: this line ends with `=` and the property said so.
         * The continuation is not indented, which is why it has to be settled
         * before the folding test below rather than after it. */
        bool qp = o > 0 && buf[o - 1] == '=' && dirfmt_ihas(buf, "QUOTED-PRINTABLE");
        dirfmt_reader_t save = *r;
        if (!phys_line(r, &s, &n)) {
            break;
        }

        if (qp) {
            o--;                                   /* drop the `=` */
        } else if (n > 0 && (s[0] == ' ' || s[0] == '\t')) {
            s++;
            n--;                              /* folding: one char goes */
        } else {
            *r = save;                             /* neither: put it back */
            break;
        }
        if (o + n >= max) {
            n = (o < max - 1) ? max - 1 - o : 0;
            if (trunc) {
                *trunc = true;
            }
        }
        memcpy(buf + o, s, n);
        o += n;
        buf[o] = '\0';
    }
    return true;
}

bool dirfmt_split(char *line, char **name, char **params, char **value)
{
    char *colon = strchr(line, ':');
    if (!colon) {
        return false;
    }
    *colon = '\0';
    *value = colon + 1;

    char *semi = strchr(line, ';');
    if (semi) {
        *semi = '\0';
        *params = semi + 1;
    } else {
        *params = colon;
    }

    char *dot = strchr(line, '.');
    *name = dot ? dot + 1 : line;
    return true;
}
