#include "dns_ptr.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

static uint16_t u16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static bool reverse_name(const char *ip, char out[64])
{
    unsigned octets[4];
    for (unsigned i = 0; i < 4; ++i) {
        unsigned value = 0;
        unsigned digits = 0;
        while (*ip >= '0' && *ip <= '9') {
            value = value * 10 + (unsigned)(*ip++ - '0');
            if (++digits > 3 || value > 255) {
                return false;
            }
        }
        if (!digits || (i < 3 ? *ip != '.' : *ip != '\0')) {
            return false;
        }
        octets[i] = value;
        if (i < 3) {
            ++ip;
        }
    }
    snprintf(out, 64, "%u.%u.%u.%u.in-addr.arpa", octets[3], octets[2], octets[1], octets[0]);
    return true;
}

size_t netscan_ptr_query(const char *ip, uint16_t id, uint8_t *p, size_t cap)
{
    char reverse[64];
    if (!reverse_name(ip, reverse) || cap < 12) {
        return 0;
    }
    memset(p, 0, 12);
    p[0] = id >> 8;
    p[1] = id;
    p[2] = 1;
    p[5] = 1; /* RD, one question */
    size_t n = 12;
    for (const char *s = reverse; *s;) {
        const char *dot = strchr(s, '.');
        size_t len = dot ? (size_t)(dot - s) : strlen(s);
        if (n + len + 1 > cap) {
            return 0;
        }
        p[n++] = (uint8_t)len;
        memcpy(p + n, s, len);
        n += len;
        s += len;
        if (*s) {
            ++s;
        }
    }
    if (n + 5 > cap) {
        return 0;
    }
    p[n++] = 0;
    p[n++] = 0;
    p[n++] = 12;
    p[n++] = 0;
    p[n++] = 1;
    return n;
}

/* Bound both the expanded name and pointer traversal. A cycle, reserved label
 * encoding, truncated label or name that would be clipped is not a name. */
static bool read_name(const uint8_t *p, size_t len, size_t *cursor, char *out, size_t cap)
{
    size_t pos = *cursor;
    size_t end = 0;
    size_t used = 0;
    unsigned steps = 0;
    bool jumped = false;
    while (pos < len && ++steps <= 128) {
        uint8_t n = p[pos++];
        if ((n & 0xc0) == 0xc0) {
            if (pos >= len) {
                return false;
            }
            size_t offset = ((size_t)(n & 0x3f) << 8) | p[pos++];
            if (offset < 12 || offset >= pos - 2) {
                return false;
            }
            if (!jumped) {
                end = pos;
            }
            jumped = true;
            pos = offset;
            continue;
        }
        if (n & 0xc0) {
            return false;
        }
        if (!n) {
            if (used >= cap) {
                return false;
            }
            out[used] = 0;
            *cursor = jumped ? end : pos;
            return true;
        }
        if (pos + n > len || used + n + (used ? 1 : 0) >= cap) {
            return false;
        }
        if (used) {
            out[used++] = '.';
        }
        for (unsigned i = 0; i < n; ++i) {
            uint8_t c = p[pos++];
            if (c <= 32 || c >= 127 || c == '.') {
                return false;
            }
            out[used++] = (char)c;
        }
    }
    return false;
}

bool netscan_ptr_answer(const uint8_t *p, size_t len, const char *ip, uint16_t id, char *out, size_t cap)
{
    if (!cap) {
        return false;
    }
    out[0] = 0;
    char expected[64];
    char owner[256];
    if (len < 12 || u16(p) != id || (u16(p + 2) & 0xfa0f) != 0x8000 || u16(p + 4) != 1 ||
        !reverse_name(ip, expected)) {
        return false;
    }
    size_t pos = 12;
    if (!read_name(p, len, &pos, owner, sizeof owner) || strcasecmp(owner, expected) != 0 || pos + 4 > len ||
        u16(p + pos) != 12 || u16(p + pos + 2) != 1) {
        return false;
    }
    pos += 4;
    for (unsigned i = 0; i < u16(p + 6); ++i) {
        if (!read_name(p, len, &pos, owner, sizeof owner) || pos + 10 > len) {
            return false;
        }
        uint16_t type = u16(p + pos);
        uint16_t cls = u16(p + pos + 2);
        uint16_t size = u16(p + pos + 8);
        pos += 10;
        if (size > len - pos) {
            return false;
        }
        if (type == 12 && cls == 1 && !strcasecmp(owner, expected)) {
            size_t end = pos;
            char name[256];
            if (!read_name(p, len, &end, name, sizeof name) || end != pos + size || !name[0]) {
                return false;
            }
            if (strlen(name) >= cap) {
                continue;
            }
            memcpy(out, name, strlen(name) + 1);
            return true;
        }
        pos += size;
    }
    return false;
}
