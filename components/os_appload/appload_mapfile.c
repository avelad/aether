/*
 * A layer's file: "AEMP", version 1, a byte of zero, the number of points
 * (16 bits), and for each one latitude and longitude in 1e-7 degrees, the
 * time heard (64 bits), colour and symbol (32 bits each), and five strings
 * -- id, name, kind, via, detail -- each behind its length in a byte. Little
 * endian. What an app received over the air ends up in these strings, so
 * both directions clean them.
 */
#include "appload_mapfile.h"

#include <math.h>
#include <string.h>

#define VERSION 1u
#define HEADER  8u
#define FIXED   24u /* a point's bytes before its strings */

static void put32(uint8_t *b, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        b[i] = (uint8_t)(v >> (8 * i));
    }
}

static uint32_t get32(const uint8_t *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* The bytes of the character at `s`, 0 when it is not valid UTF-8. */
static size_t utf8_len(const uint8_t *s, size_t left)
{
    if (s[0] < 0x80) {
        return 1;
    }
    size_t n = 0;
    uint32_t cp = 0;
    if ((s[0] & 0xE0) == 0xC0) {
        n = 2;
        cp = s[0] & 0x1Fu;
    } else if ((s[0] & 0xF0) == 0xE0) {
        n = 3;
        cp = s[0] & 0x0Fu;
    } else if ((s[0] & 0xF8) == 0xF0) {
        n = 4;
        cp = s[0] & 0x07u;
    }
    if (n == 0 || n > left) {
        return 0;
    }
    for (size_t i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            return 0;
        }
        cp = cp << 6 | (s[i] & 0x3Fu);
    }
    static const uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
    return cp < least[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000) ? 0 : n;
}

void appload_map_text(const char *in, size_t in_cap, char *out, size_t cap)
{
    const uint8_t *s = (const uint8_t *)in;
    size_t o = 0;
    for (size_t i = 0; i < in_cap && s[i];) {
        size_t n = utf8_len(s + i, in_cap - i);
        const bool drawn = n > 1 || (n == 1 && s[i] >= 0x20 && s[i] != 0x7F) || s[i] == '\n';
        if (n == 0) {
            n = 1;
        }
        if (o + (drawn ? n : 1) >= cap) {
            break;
        }
        if (drawn) {
            memcpy(out + o, s + i, n);
            o += n;
        } else {
            out[o++] = '?';
        }
        i += n;
    }
    out[o] = '\0';
}

static bool place_ok(double lat, double lon)
{
    return isfinite(lat) && isfinite(lon) && fabs(lat) <= 90.0 && fabs(lon) <= 180.0;
}

size_t appload_mapfile_encode(const os_map_point_t *points, size_t count, size_t point_size, uint8_t *out,
    size_t cap, size_t *kept)
{
    *kept = 0;
    if (cap < HEADER) {
        return 0;
    }
    size_t at = HEADER;
    for (size_t i = 0; i < count; i++) {
        /* An app built against a shorter or longer point than this one. */
        os_map_point_t p = {0};
        memcpy(&p, (const uint8_t *)points + i * point_size, point_size < sizeof p ? point_size : sizeof p);
        if (!p.id[0] || !place_ok(p.lat, p.lon)) {
            continue;
        }
        if (cap - at < FIXED) {
            return 0;
        }
        uint8_t *b = out + at;
        put32(b, (uint32_t)(int32_t)lround(p.lat * 1e7));
        put32(b + 4, (uint32_t)(int32_t)lround(p.lon * 1e7));
        put32(b + 8, (uint32_t)p.heard);
        put32(b + 12, (uint32_t)((uint64_t)p.heard >> 32));
        put32(b + 16, p.color);
        put32(b + 20, (uint32_t)p.symbol);
        at += FIXED;
        const struct {
            const char *s;
            size_t cap;
        } text[] = {{p.id, sizeof p.id}, {p.name, sizeof p.name}, {p.kind, sizeof p.kind},
            {p.via, sizeof p.via}, {p.detail, sizeof p.detail}};
        for (size_t k = 0; k < sizeof text / sizeof text[0]; k++) {
            char clean[sizeof p.detail];
            appload_map_text(text[k].s, text[k].cap, clean, text[k].cap);
            const size_t n = strlen(clean);
            if (cap - at < n + 1) {
                return 0;
            }
            out[at] = (uint8_t)n;
            memcpy(out + at + 1, clean, n);
            at += n + 1;
        }
        (*kept)++;
    }
    memcpy(out, "AEMP", 4);
    out[4] = VERSION;
    out[5] = 0;
    out[6] = (uint8_t)*kept;
    out[7] = (uint8_t)(*kept >> 8);
    return at;
}

size_t appload_mapfile_count(const uint8_t *in, size_t len)
{
    return len >= HEADER && memcmp(in, "AEMP", 4) == 0 && in[4] == VERSION ? (size_t)in[6] | (size_t)in[7] << 8 : 0;
}

size_t appload_mapfile_decode(const uint8_t *in, size_t len, os_map_point_t *points, size_t max)
{
    const size_t count = appload_mapfile_count(in, len);
    size_t at = HEADER;
    size_t n = 0;
    for (size_t i = 0; i < count && n < max; i++) {
        if (len - at < FIXED) {
            return 0;
        }
        const uint8_t *b = in + at;
        at += FIXED;
        os_map_point_t p = {0};
        p.lat = (double)(int32_t)get32(b) / 1e7;
        p.lon = (double)(int32_t)get32(b + 4) / 1e7;
        p.heard = (int64_t)((uint64_t)get32(b + 12) << 32 | get32(b + 8));
        p.color = get32(b + 16) & 0xFFFFFFu;
        const uint32_t symbol = get32(b + 20);
        p.symbol = symbol <= OS_MAP_WARNING ? (os_map_symbol_t)symbol : OS_MAP_DOT;
        const struct {
            char *s;
            size_t cap;
        } text[] = {{p.id, sizeof p.id}, {p.name, sizeof p.name}, {p.kind, sizeof p.kind},
            {p.via, sizeof p.via}, {p.detail, sizeof p.detail}};
        for (size_t k = 0; k < sizeof text / sizeof text[0]; k++) {
            if (at >= len || len - at - 1 < in[at]) {
                return 0;
            }
            const size_t s = in[at];
            appload_map_text((const char *)in + at + 1, s, text[k].s, text[k].cap);
            at += s + 1;
        }
        if (p.id[0] && place_ok(p.lat, p.lon)) {
            points[n++] = p;
        }
    }
    return n;
}
