/*
 * The strings a scanner recognises.
 *
 * Separate from the encoder because they have nothing to do with QR: the same
 * text goes into a barcode, an NFC tag or the clipboard unchanged. When the
 * reader arrives it will parse these same formats, and it will live beside this
 * file rather than inside the decoder for the same reason.
 *
 * Every function returns the length it WANTED, the way snprintf does, so a
 * caller can tell "it fitted" from "it was cut off" instead of finding out from
 * a symbol that scans to half a password.
 */
#include "codes.h"

#include <stdio.h>
#include <string.h>

/* Appends `s` with the characters the format reserves escaped by a backslash.
 * Advances *n by what it wanted to write whether or not it fitted. */
static void esc(char *out, size_t cap, size_t *n, const char *s, const char *specials)
{
    for (; s && *s; s++) {
        if (strchr(specials, *s)) {
            if (*n + 1 < cap) {
                out[*n] = '\\';
            }
            (*n)++;
        }
        if (*n + 1 < cap) {
            out[*n] = *s;
        }
        (*n)++;
    }
}

static void lit(char *out, size_t cap, size_t *n, const char *s)
{
    for (; s && *s; s++) {
        if (*n + 1 < cap) {
            out[*n] = *s;
        }
        (*n)++;
    }
}

size_t codes_payload_wifi(
    char *out, size_t cap, const char *ssid, const char *password, const char *security, bool hidden)
{
    /* The reserved set is the one every phone's parser assumes: the field
     * separators, and the backslash that escapes them. A network called
     * "Bar;Grill" is not hypothetical. */
    static const char *SPEC = "\\;,:\"";
    size_t n = 0;
    if (cap) {
        out[0] = '\0';
    }

    lit(out, cap, &n, "WIFI:T:");
    lit(out, cap, &n, security && *security ? security : "nopass");
    lit(out, cap, &n, ";S:");
    esc(out, cap, &n, ssid, SPEC);
    if (password && *password) {
        lit(out, cap, &n, ";P:");
        esc(out, cap, &n, password, SPEC);
    }
    if (hidden) {
        lit(out, cap, &n, ";H:true");
    }
    lit(out, cap, &n, ";;");

    if (cap) {
        out[n < cap ? n : cap - 1] = '\0';
    }
    return n;
}

size_t codes_payload_geo(char *out, size_t cap, double lat, double lon)
{
    /* Six decimals is about 11 cm, past what any consumer GNSS knows and well
     * past what this one does. More digits would only claim precision the fix
     * does not have. */
    int n = snprintf(out, cap, "geo:%.6f,%.6f", lat, lon);
    return n < 0 ? 0 : (size_t)n;
}

size_t codes_payload_mecard(char *out, size_t cap, const char *family, const char *given, const char *tel,
    const char *email, const char *org)
{
    static const char *SPEC = "\\;:,";
    size_t n = 0;
    if (cap) {
        out[0] = '\0';
    }

    lit(out, cap, &n, "MECARD:N:");
    esc(out, cap, &n, family ? family : "", SPEC);
    if (given && *given) {
        lit(out, cap, &n, ",");
        esc(out, cap, &n, given, SPEC);
    }
    lit(out, cap, &n, ";");

    if (tel && *tel) {
        lit(out, cap, &n, "TEL:");
        esc(out, cap, &n, tel, SPEC);
        lit(out, cap, &n, ";");
    }
    if (email && *email) {
        lit(out, cap, &n, "EMAIL:");
        esc(out, cap, &n, email, SPEC);
        lit(out, cap, &n, ";");
    }
    if (org && *org) {
        lit(out, cap, &n, "ORG:");
        esc(out, cap, &n, org, SPEC);
        lit(out, cap, &n, ";");
    }

    lit(out, cap, &n, ";");
    if (cap) {
        out[n < cap ? n : cap - 1] = '\0';
    }
    return n;
}
